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

#include <ThreadLocalStorage.h>
#include <MemManager.h>
#include <TscClock.h>
#include <Cpu.h>
#include <SchedulableProcess.h>

ThreadLocalStorage::ThreadLocalStorage(int pid, int tlsBlockId, bool isThread, uint64_t* pml4Table,
                                       const ThreadLocalSpace& tlsp, uint8_t pageFlag)
                                       : _pml4Table(pml4Table), _tlsp(tlsp), _pageFlag(pageFlag) {
  _tlsBase = (PROCESS_TLS_BASE + tlsBlockId * PROCESS_TLS_BLOCK_SIZE) + PROCESS_TLS_BLOCK_SIZE - PAGE_SIZE;
  MemManager::Instance().AllocateAddressSpace(pml4Table, _pageFlag, _tlsBase, PAGE_SIZE);
  _tcb = reinterpret_cast<ThreadControlBlock*>(MemManager::Instance().GetFlatAddress(pml4Table, _tlsBase));

  //when thread locals that are statically compiled and loaded as part of binary are accessed with fs register as the base
  //fs should be set to _tlsBase and the value at that address i.e. fs:00 should also point to the same
  //base address (self) relative to which the thread local variable offsets are calculated by the linker
  _tcb->_self = _tlsBase;
  _tcb->_tlms._pid = pid;
  _tcb->_tlms._is_thread = isThread;
  if (pid != NO_PROCESS_ID) {
    initTscFields();
  }
  //the size of dtv itself is used as the generation-id
  _tcb->_dtv[0] = 0;

  update();
}

ThreadLocalStorage::ThreadLocalStorage(const upan::shared_ptr<SchedulableProcess>& parent, int pid, int tlsBlockId, uint64_t* pml4Table,
                                       const ThreadLocalSpace& tlsp, uint8_t pageFlag)
                                       : _pml4Table(pml4Table), _tlsp(tlsp), _pageFlag(pageFlag) {
  const uint64_t tlsBlockStartAddress = (PROCESS_TLS_BASE + tlsBlockId * PROCESS_TLS_BLOCK_SIZE);
  _tlsBase = tlsBlockStartAddress + PROCESS_TLS_BLOCK_SIZE - PAGE_SIZE;

  //parent and child share same tlsBlockId and hence they have same TLS virtual address space
  for (uint64_t address = tlsBlockStartAddress; address < (tlsBlockStartAddress + PROCESS_TLS_BLOCK_SIZE); address += PAGE_SIZE) {
    auto parentRealAddress = MemManager::Instance().GetFlatAddress(parent->pml4Table(), address);
    if (parentRealAddress != 0) {
      auto childRealAddress = MemManager::Instance().getAllocatedPageAddress(_pml4Table, pageFlag, address);
      memcpy((uint8_t*)childRealAddress, (uint8_t*)parentRealAddress, PAGE_SIZE);
    }
  }

  _tcb = reinterpret_cast<ThreadControlBlock*>(MemManager::Instance().GetFlatAddress(pml4Table, _tlsBase));

  //when thread locals that are statically compiled and loaded as part of binary are accessed with fs register as the base
  //fs should be set to _tlsBase and the value at that address i.e. fs:00 should also point to the same
  //base address (self) relative to which the thread local variable offsets are calculated by the linker
  _tcb->_self = _tlsBase;
  _tcb->_tlms._pid = pid;
  _tcb->_tlms._is_thread = false;
  initTscFields();
}

void ThreadLocalStorage::deallocate() {
  auto tlsBlockBase = _tlsBase + PAGE_SIZE - PROCESS_TLS_BLOCK_SIZE;
  MemManager::Instance().DeallocateAddressSpace(_pml4Table, tlsBlockBase, PROCESS_TLS_BLOCK_SIZE);
}

void ThreadLocalStorage::update() {
  auto& dtv = _tlsp.getDTV();

  if ((int)_tcb->_dtv[0] == dtv.size()) {
    return;
  }

  uint64_t offset = 0;
  for (int i = 0; i < (int)_tcb->_dtv[0]; ++i) {
    offset += dtv[i].total_len;
  }

  for (int i = (int)_tcb->_dtv[0]; i < dtv.size(); ++i) {
    offset += dtv[i].total_len;
    allocate(i, offset, dtv[i]);
  }
  _tcb->_dtv[0] = dtv.size();
}

void ThreadLocalStorage::allocate(int index, uint64_t offset, const ThreadLocalSpace::dtv_entry& dtv) {
  if (index + 1 == MAX_DTV_SIZE) {
    throw upan::exception(XLOC, "TLS is out-of-memory - count cap reached");
  }

  if (offset > (PROCESS_TLS_BLOCK_SIZE - (4 KB))) {
    throw upan::exception(XLOC, "TLS is out-of-memory - alloc cap reached");
  }

  uint64_t address = _tlsBase - offset;
  _tcb->_dtv[index + 1] = address;

  //initialize the tdata section
  auto remaining_len = dtv.init_len;
  while (remaining_len > 0) {
    const auto copy_offset = PAGE_OFFSET(address);

    auto copy_len = PAGE_SIZE - copy_offset;
    if (copy_len > remaining_len) copy_len = remaining_len;

    const auto copy_address = MemManager::Instance().getAllocatedPageAddress(_pml4Table, _pageFlag, address) + copy_offset;

    memcpy((uint8_t*)copy_address, dtv.init_image + dtv.init_len - remaining_len, copy_len);
    remaining_len -= copy_len;
    address += copy_len;
  }

  remaining_len = dtv.total_len - dtv.init_len;
  while (remaining_len > 0) {
    const auto copy_offset = PAGE_OFFSET(address);

    auto copy_len = PAGE_SIZE - copy_offset;
    if (copy_len > remaining_len) copy_len = remaining_len;

    const auto copy_address = MemManager::Instance().getAllocatedPageAddress(_pml4Table, _pageFlag, address) + copy_offset;

    memset((uint8_t*)copy_address, 0, copy_len);
    remaining_len -= copy_len;
    address += copy_len;
  }
}

void ThreadLocalStorage::switchSpace() {
  update();
  Cpu::MSRwrite(MSR_FS_BASE, _tlsBase);
}

void ThreadLocalStorage::initTscFields() {
  _tcb->_tlms._bootTime = TscClock::instance().bootTime();
  _tcb->_tlms._bootTsc = TscClock::instance().bootTsc();
  _tcb->_tlms._tscFreq = TscClock::instance().frequencyHz();
}