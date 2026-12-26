/*
 *	Upanix - An x86 based Operating System
 *  Copyright (C) 2011 'Prajwala Prabhakar' 'srinivasa.prajwal@gmail.com'
 *
 *  I am making my contributions/submissions to this project solely in
 *  my personal capacity and am not conveying any rights to any
 *  intellectual property of any third parties.
 *                                                                          
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *                                                                          
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *                                                                          
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/
 */

#include <ProcessorManager.h>
#include <BootstrapProcessor.h>
#include <ApplicationProcessor.h>
#include <Acpi.h>
#include <TscClock.h>

ProcessorManager* ProcessorManager::_instance = nullptr;

ProcessorManager& ProcessorManager::instance() {
  if (!_instance) {
    if (!Apic::IsAvailable()) {
      throw upan::exception(XLOC, "APIC not available");
    }
    _instance = new ProcessorManager(*new Apic());
  }
  return *_instance;
}

ProcessorManager::ProcessorManager(Apic& apic) : _apic(apic), _ipiRequestType(IPI_REQUEST_NA) {
  const uint32_t bspApicId = _apic.GetLocalApicID();

  const auto& cpus = Acpi::Instance().GetMadt().GetLocalApics();
  printf("\n CPU discovery: %u enabled logical CPUs", cpus.size());

  bool bspFound = false;
  int seqId = 0;
  for (const auto& cpu : cpus) {
    const bool isBsp = cpu.Id() == bspApicId;
    bspFound |= isBsp;

    auto processor = isBsp ? (Processor*)(new BootstrapProcessor(seqId, cpu.Id(), _apic)) : new ApplicationProcessor(seqId, cpu.Id(), _apic);
    seqId++;
    _processors.insert(ProcessorMap::value_type(cpu.Id(), processor));

    printf("\nAPIC ID %u: %s", cpu.Id(), isBsp ? "bootstrap CPU, executing" : "discovered, not started by Upanix");
  }

  if (!bspFound) {
    printf("\nCPU discovery: executing APIC ID %u missing from MADT", bspApicId);
  }
}

void ProcessorManager::initAPs() {
  for (auto& p : _processors) {
    p.second->init();
  }
}

extern "C"
void _ap_main() {
  ProcessorManager::instance().apMain();
}

void ProcessorManager::apMain() {
  getCurrentProcessor().main();
}

Processor& ProcessorManager::getProcessor(uint32_t id) const {
  auto it = _processors.find(id);
  if (it == _processors.end()) {
    throw upan::exception(XLOC, "Processor %d not found", _apic.GetLocalApicID());
  }
  return *it->second;
}

Processor& ProcessorManager::getCurrentProcessor() const {
  return getProcessor(_apic.GetLocalApicID());
}

int ProcessorManager::getCpuId() const {
  return _apic.GetLocalApicID();
}

void ProcessorManager::sendIPIRequest(IPI_REQUEST_TYPE requestType) {
  upan::spinmutex_guard g(_ipiRequestMutex);
  for (auto& p : _processors) {
    p.second->clearIPIRequestCompleted();
  }

  _ipiRequestType.set(requestType);
  for (auto& p : _processors) {
    auto& processor = *p.second;
    if (!processor.isReady()) {
      KLog::warn("\nProcessor %d is not ready - IPI request %d not sent", processor.id(), requestType);
      continue;
    }

    if (processor.id() == getCurrentProcessor().id()) {
      processor.handleIPIRequest();
    } else {
      if (!_apic.apSendFixedIPI(processor.id(), 0xF0)) {
        KLog::error("\nFailed to send IPI to processor %d", p.first);
      } else {
        int i = 0;
        while (!processor.isIPIRequestCompleted()) {
          __asm__ __volatile__("pause");
          ++i;
          if (i == 20) {
            KLog::error("\nIPI for requestType:%d was not processed by CPU %d", requestType, p.first);
            break;
          }
          TscClock::instance().busyWait(1000);
        }
      }
    }
  }
  _ipiRequestType.set(IPI_REQUEST_NA);
}
