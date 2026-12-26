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

#include <Processor.h>
#include <IDT.h>
#include <Cpu.h>
#include <ProcessConstants.h>
#include <KernelRootProcess.h>
#include <IrqLockGuard.h>
#include <ProcessManager.h>
#include <ProcessorManager.h>

Processor::Processor(int seqId, uint32_t id, Apic& apic) : _seqId(seqId), _id(id), _apic(apic), _tss(nullptr),
  _kernelMode(true), _taskSwitch(false),
  _currentProcessId(NO_PROCESS_ID), _scheduleRunnerPid(NO_PROCESS_ID),
  _timerTicks(0), _pm(ProcessManager::Instance()),
  _processSchedulerIt(_processSchedulerList.end()), _ipiRequestCompleted(false), _ready(false) {
}

bool Processor::enableSSE() {
  uint64_t result = 0;
  // Test if the CPU supports the CPUID-Command
  __asm__ __volatile__("pushfq;"
                       "pushfq;"
                       "popq %%rax;"
                       "movq %%rax, %%rcx;"
                       "xorq $0x200000, %%rax;"
                       "pushq %%rax;"
                       "popfq;"
                       "pushfq;"
                       "popq %%rax;"
                       "xorq %%rcx, %%rax;"
                       "shrq $21, %%rax;"
                       "popfq;"
                       "movq %%rax, %0;" : "=r"(result) : : "rax", "rcx", "memory");
  if((result & 1u) == 0) {
    return false;
  }

  if (Cpu::HasSupport(CF_SSE) && Cpu::HasSupport(CF_SSE2)) {
    printf("\n SSE/SSE2 is supported.");
    __asm__ __volatile__("mov %%cr0, %%rax;"
                         "and $0xFFFB, %%ax;" // clear coprocessor emulation CR0.EM
                         "or $0x2, %%ax;" // set coprocessor monitoring CR0.MP
                         "mov %%rax, %%cr0;"
                         "mov %%cr4, %%rax;"
                         "or $0x600, %%ax;" // set CR4.OSFXSR and CR4.OSXMMEXCPT
                         "mov %%rax, %%cr4;" : : : );
    printf("\n SSE/SSE2 enabled");

    if (Cpu::HasSupport(CF_SSE3))
      printf("\n SSE3 is supported");

    if (Cpu::HasSupport(CF_SSE41))
      printf("\n SSE41 supported");

    if (Cpu::HasSupport(CF_SSE42))
      printf("\n SSE42 supported");

    if (Cpu::HasSupport(CF_SSSE3))
      printf("\n SSSE3 supported");

    if(Cpu::HasSupport(CF_FPU)) {
      //set NE flag
      __asm__ __volatile__("mov %%cr0, %%rax;"
                           "or $0x20, %%ax;"
                           "mov %%rax, %%cr0;" : : : );
      printf("\n Builtin FPU found");
    }
  } else {
    printf("\n SSE/SSE2 is not supported!!");
    return false;
  }
  return true;
}

void Processor::LIDT() {
  DTRegister IDTR;
  IDTR._limit = IDT::MAX_IDT_ENTRIES * sizeof(IDT::IDTEntry) - 1;
  IDTR._base = IDT_BASE_ADDR;

  __asm__ __volatile__("LIDT (%0)" : : "r"(&IDTR) : "memory");
  printf("\n IDT loaded for processor: %d", _id);
}

void Processor::LTR() {
  memset(_tss, 0, sizeof(TaskState64));
  _tss->_ioMapBase = 103;
  //seqId + 1 -> because it's the BASE + STACK_SIZE to get the STACK TOP
  _tss->_rsp0 = MEM_KERNEL_RING0_STACK_BASE + (_seqId + 1) * MAX_KERNEL_STACK_SIZE;
  _tss->_ist1 = MEM_IST1_STACK_BASE + (_seqId + 1) * MAX_IST_STACK_SIZE;
  _tss->_ist2 = MEM_IST2_STACK_BASE + (_seqId + 1) * MAX_IST_STACK_SIZE;
  _tss->_ist3 = MEM_IST3_STACK_BASE + (_seqId + 1) * MAX_IST_STACK_SIZE;
  _tss->_ist4 = MEM_IST4_STACK_BASE + (_seqId + 1) * MAX_IST_STACK_SIZE;

  __asm__ __volatile__("mov %0, %%ax;"
                       "ltr %%ax;" : : "m"(SYS_TSS_SELECTOR) :);
}

void Processor::incTimerTick() {
  __atomic_fetch_add(&_timerTicks, uint64_t(1), __ATOMIC_RELAXED);
}

uint64_t Processor::timerTicks() const {
  return __atomic_load_n(&_timerTicks, __ATOMIC_RELAXED);
}

void Processor::clearIPIRequestCompleted() {
  _ipiRequestCompleted.set(false);
}

bool Processor::isIPIRequestCompleted() {
  return _ipiRequestCompleted.get();
}

void Processor::handleIPIRequest() {
  const auto requestType = ProcessorManager::instance().getIPIRequestType();
  switch (requestType) {
    case ProcessorManager::IPI_REQUEST_FLUSH_TLB:
      Mem_FlushTLB();
      KLog::info("AP %d TLB flushed", id());
      break;

    case ProcessorManager::IPI_REQUEST_TEST:
      printf("\n AP %d: Ready: %d, IPI Interrupt Handler", id(), _ready);
      break;

    default:
      break;
  }
  _ipiRequestCompleted.set(true);
}

void Processor::contextSwitch(TaskContext& taskContext) {
  incTimerTick();
  if (!isBSP()) {
    return;
  }
  KernelModeGuard kernelModeGuard(*this);
  KernelRootProcess::Instance().switchPageTable();
  IrqLockGuard g(_processorMutex);

  auto currentProcess = _pm.GetSchedulableProcess(getCurrentProcessId());
  if (!currentProcess.isEmpty()) {
    if (currentProcess->status() == PROCESS_STATUS::RUN
        && (!isTaskSwitchEnabled() || !currentProcess->CanPreempt())) {
      currentProcess->switchPageTable();
      return;
    } else if (currentProcess->status() == TERMINATED) {
      currentProcess->Destroy();
    } else {
      if (currentProcess->status() == PROCESS_STATUS::WAIT_KERNEL_SERVICE_FORK) {
        currentProcess->stateInfo().setForkReady(true);
      }
      currentProcess->Store(taskContext);
    }
    enableTaskSwitch();
  }

  if (isTaskSwitchEnabled()) {
    while (!_processSchedulerList.empty()) {
      if (_processSchedulerIt == _processSchedulerList.end()) {
        _processSchedulerIt = _processSchedulerList.begin();
      }

      auto curProc = *_processSchedulerIt;
      auto process = curProc->forSchedule(curProc);
      setCurrentProcessId(process->processID());
      process->prepareToRun();
      process->deliverPendingSignal();

      if (process->status() == PROCESS_STATUS::TERMINATED || process->status() == RELEASED) {
        process->Destroy();
      }

      if (process->status() == PROCESS_STATUS::RUN) {
        process->Load(taskContext);
        process->switchPageTable();
        ++_processSchedulerIt;
        break;
      } else if (!process->isThread() && process->status() == RELEASED) {
        _processSchedulerList.erase(_processSchedulerIt++);
        _pm.RemoveFromProcessMap(process->processID());
        queueForCleanup(process);
      } else {
        ++_processSchedulerIt;
      }
    }
  }
}

//return true if it was previously disabled and now enabled
bool Processor::enableTaskSwitch() {
  return _taskSwitch.swap(true) == false;
}

//return true if it was previously enabled and now disabled
bool Processor::disableTaskSwitch() {
  return _taskSwitch.swap(false) == true;
}

void Processor::schedule(upan::shared_ptr<SchedulableProcess> process) {
  IrqLockGuard g(_processorMutex);
  _pm.AddToProcessMap(process);
  process->setStatus(RUN);
  _processSchedulerList.push_back(process);
}

[[noreturn]] void schedule_runner_process(Processor* processor) {
  while(true) {
    try {
      processor->cleanupProcesses();
      ProcessManager::Instance().Sleep(0);
    } catch(const upan::exception& e) {
      syslog(LOG_ERR, "process cleanup error: %s", e.ErrorMsg().c_str() );
    }
  }
}

void Processor::createScheduleRunner() {
  char name[64];
  sprintf(name, ".sr.cpu%d", _id);

  upan::vector<uintptr_t> params;
  params.push_back((uintptr_t)this);
  _scheduleRunnerPid = ProcessManager::Instance().CreateKernelProcess(name, (uintptr_t) &schedule_runner_process,
                                                                      getCurrentProcessId(),
                                                                      false,true,
                                                                      params);
}

void Processor::queueForCleanup(const upan::shared_ptr<SchedulableProcess>& process) {
  IrqLockGuard g(_cleanupMutex);
  _cleanupProcessList.push_back(process);
}

void Processor::cleanupProcesses() {
  ProcessList cleanupProcessCopy;
  {
    if (!_cleanupProcessList.empty()) {
      IrqLockGuard g(_cleanupMutex);
      cleanupProcessCopy = _cleanupProcessList;
      _cleanupProcessList.clear();
    } else {
      return;
    }
  }
  for(auto process : cleanupProcessCopy) {
    process->Cleanup();
  }
}