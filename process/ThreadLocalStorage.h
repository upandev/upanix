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
#pragma once

#include <stdlib.h>
#include <shared_ptr.h>
#include <ThreadLocalSpace.h>

class SchedulableProcess;
class ThreadLocalStorage {
public:
  ThreadLocalStorage(int pid, int tlsBlockId, bool isThread, uint64_t* pml4Table, const ThreadLocalSpace& tlsp, uint8_t pageFlag);
  ThreadLocalStorage(const upan::shared_ptr<SchedulableProcess>& parent, int pid, int tlsBlockId, uint64_t* pml4Table, const ThreadLocalSpace& tlsp, uint8_t pageFlag);
  ~ThreadLocalStorage() = default;

  void update();
  void switchSpace();
  void initTscFields();
  uint64_t getTLSBase() const { return _tlsBase; }
  void deallocate();

private:
  void allocate(int index, uint64_t offset, const ThreadLocalSpace::dtv_entry& dtv);

  static const int MAX_DTV_SIZE = 200;
  typedef struct {
    uint64_t _self;
    _thread_local_meta_space _tlms;
    uint64_t _dtv[MAX_DTV_SIZE];
  } PACKED ThreadControlBlock;

private:
  uint64_t* _pml4Table;
  ThreadControlBlock* _tcb;
  const ThreadLocalSpace& _tlsp;
  uint64_t _tlsBase;
  const uint8_t _pageFlag;
};