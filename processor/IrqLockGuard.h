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

#include <IrqGuard.h>
#include <spinmutex.h>

// Mask local IRQs before acquiring the spinlock so an interrupt or scheduler
// tick cannot preempt the holder and try to take the same lock. A contending
// CPU spins with its own IRQs masked. Never yield or block while waiting for
// or holding the lock.
class IrqLockGuard {
public:
  explicit IrqLockGuard(upan::spinmutex& lock) : _lock(lock) {
    // _irqGuard has already disabled local interrupts.
    _lock.lock();
  }

  explicit IrqLockGuard(const upan::spinmutex& lock) : IrqLockGuard(const_cast<upan::spinmutex&>(lock)) {
  }

  ~IrqLockGuard() {
    _lock.unlock();
    // _irqGuard is destroyed afterward, restoring interrupt state.
  }

  IrqLockGuard& operator=(const IrqLockGuard&) = delete;
private:
  IrqGuard _irqGuard;
  upan::spinmutex& _lock;
};