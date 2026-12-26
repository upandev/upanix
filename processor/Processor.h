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

#include <stdint.h>
#include <Global.h>
#include <Apic.h>
#include <InterruptHandlers.h>
#include <SchedulableProcess.h>

class ProcessManager;
class Processor {
  public:
    typedef struct {
      uint32_t _reserved1;

      uint64_t _rsp0;
      uint64_t _rsp1;
      uint64_t _rsp2;

      uint64_t _reserved2;

      uint64_t _ist1;
      uint64_t _ist2;
      uint64_t _ist3;
      uint64_t _ist4;
      uint64_t _ist5;
      uint64_t _ist6;
      uint64_t _ist7;

      uint64_t _reserved3;
      uint16_t _reserved4;
      uint16_t _ioMapBase;
    } PACKED TaskState64;

    typedef struct {
      uint16_t _limit;
      uint64_t _base;
    } PACKED DTRegister;

  public:
    Processor(int seqId, uint32_t id, Apic& apic);

    uint32_t id() const { return _id; }
    bool isKernelMode() { return _kernelMode.get(); }
    pid_t getCurrentProcessId() { return _currentProcessId.get(); }

    bool setKernelMode(bool val) { return _kernelMode.swap(val); }
    void setCurrentProcessId(pid_t pid) { _currentProcessId.set(pid); }
    uint64_t timerTicks() const;

    void contextSwitch(TaskContext& taskContext);
    bool enableTaskSwitch();
    bool disableTaskSwitch();
    bool isTaskSwitchEnabled() { return _taskSwitch.get(); }
    void schedule(upan::shared_ptr<SchedulableProcess> process);

    void createScheduleRunner();
    int scheduleRunnerPid() const { return _scheduleRunnerPid; }
    void queueForCleanup(const upan::shared_ptr<SchedulableProcess>& process);
    void cleanupProcesses();

    void clearIPIRequestCompleted();
    bool isIPIRequestCompleted();
    void handleIPIRequest();
    bool isReady() const { return _ready; }

    virtual bool isBSP() const = 0;
    virtual void init() = 0;
    virtual void main() = 0;
    const TaskState64& tss() const { return *_tss; }

  protected:
    class KernelModeGuard {
    public:
      explicit KernelModeGuard(Processor& processor) : _processor(processor) {
        _restoreValue = _processor.setKernelMode(true);
      }
      ~KernelModeGuard() {
        _processor.setKernelMode(_restoreValue);
      }
    private:
      Processor& _processor;
      bool _restoreValue;
    };

    bool enableSSE();
    void LIDT();
    void LTR();
    void incTimerTick();

  protected:
    const int _seqId;
    const uint32_t _id;
    Apic& _apic;
    TaskState64* _tss;
    upan::spinmutex _processorMutex;
    upan::spinmutex _cleanupMutex;
    upan::atomic::integral<bool> _kernelMode;
    upan::atomic::integral<bool> _taskSwitch;
    upan::atomic::integral<pid_t> _currentProcessId;
    int _scheduleRunnerPid;
    alignas(8) uint64_t _timerTicks;

    ProcessManager& _pm;
    typedef upan::list<upan::shared_ptr<SchedulableProcess>> ProcessList;
    ProcessList _processSchedulerList;
    ProcessList _cleanupProcessList;
    ProcessList::list_iterator _processSchedulerIt;
    upan::atomic::integral<bool> _ipiRequestCompleted;
    bool _ready;
};
