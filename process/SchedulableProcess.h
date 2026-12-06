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

#include <mosstd.h>
#include <set.h>
#include <map.h>
#include <option.h>
#include <uniq_ptr.h>
#include <atomicop.h>
#include <FileOperations.h>
#include <ProcessConstants.h>
#include <IODescriptorTable.h>
#include <ProcessGroup.h>
#include <Process.h>
#include <InterruptHandlers.h>
#include <ThreadLocalStorage.h>
#include <ProcessSignal.h>
#include <signal.h>
#include <ProcessStat.h>

class SchedulableProcess : public Process {
public:
  SchedulableProcess(const upan::string& name, int parentID, bool isFGProcess);
  virtual ~SchedulableProcess() = 0;

  bool isCoreProcess() const override {
    return false;
  }

  //thread synchronization mutex
  virtual upan::option<upan::mutex&> pageAllocMutex() {
    return upan::option<upan::mutex&>::empty();
  }

  virtual upan::shared_ptr<SchedulableProcess> forSchedule(upan::shared_ptr<SchedulableProcess>& self) {
    throw upan::exception(XLOC, "forSchedule unsupported");
  }

  bool isFGProcessGroup() const override {
    return _processGroup->IsFGProcessGroup();
  }

  void Load(TaskContext& taskState);
  void Store(const TaskContext& taskState);
  void Release();
  virtual void Destroy() = 0;
  virtual void Cleanup() = 0;
  void switchPageTable() const;
  bool handlePageFault(TaskContext& taskContext, uint64_t faultyAddress);

  FILE_USER_TYPE fileUserType(const FileNode&) const override;
  bool hasFilePermission(const FileNode&, int mode) const override;

  uint64_t getProcessBase() const override { return _processBase; }
  upan::string name() const { return _name; }

  int processID() const override { return _processID; }
  int parentProcessID() const override { return _parentProcessID; }
  int mainThreadID() const override { return _processID; }
  int processSpaceID() const override { return isThread() ? _parentProcessID : _processID; }

  void setParentProcessID(int parentProcessID) { _parentProcessID = parentProcessID; }

  PROCESS_STATUS status() const override { return _status.get(); }
  PROCESS_STATUS setStatus(PROCESS_STATUS status) override {
    return _status.swap(status);
  }

  int driveID() const override { return _driveID; }
  void setDriveID(int driveID) override { _driveID = driveID; }

  int userID() const override { return _userID; }

  ProcessGroup* processGroup() override { return _processGroup; }
  void setProcessGroup(ProcessGroup* processGroup) override { _processGroup = processGroup; }

  void captureTime(ProcessStat::CaptureMode mode) override {
    _processStat.captureTime(mode);
  }
  ProcessStateInfo& stateInfo() override { return _stateInfo; }
  ProcessStat& processStat() override { return _processStat; }

  FileNodeRef pwd() const override { return _pwd; }
  void pwd(const FileNodeRef& pwd) { _pwd = pwd; }

  void yield() override;
  bool CanPreempt();

  void getRUsage(RUSAGE_ID who, struct rusage& ru) override;
  //each process and thread have their own signal mask and signal queue
  sigset_t signalMask() const;
  void addSigMask(const sigset_t& sigMask, SIGNAL signo);
  void removeSigMask(const sigset_t& sigMask, SIGNAL signo);
  void maskSignal(SIG_MASKING_TYPE how, const sigset_t *set, sigset_t *oldset) override;
  void queueSignal(SIGNAL signo, const union sigval* value);
  upan::option<Signal> getSignal();

  //signal handlers are common across the process and its threads
  virtual upan::option<struct sigaction> getSignalAction(SIGNAL signo) = 0;
  virtual void setupSignalStackFrame(const struct sigaction& action, const Signal& signal) = 0;
  void setSignalRestoreContext(SignalTaskContext& signalTaskContext) { _signalRestoreContext = signalTaskContext; }

  bool isKernelRootMode() const override { return _kernelRootMode; }
  void setKernelRootMode(bool v) override { _kernelRootMode = v; }

  void prepareToRun();
  void deliverPendingSignal();
  void applyDefaultSignalAction(const Signal& signal);
  const TaskContext& taskContext() const { return _taskContext; }

  const ThreadLocalStorage& tls() const { return *_tls; }
  int tlsBlockId() const { return _tlsBlockId; }

private:
  void AllocateInterruptStackSpace();
  void SwitchInterruptStack();
  void DeallocateInterruptStackSpace();
  bool WakeupProcessOnInterrupt();

protected:
  virtual void onLoad() = 0;
  virtual void DeallocateResources() = 0;
  void Deallocate();
  void DeallocateTLS();
  void releaseLocks();

  class Common {
  public:
    static void SetStackPDTable(uint64_t* pml4Table, uint64_t value);
    static void SwitchStack(uint64_t* pml4Table, uint64_t stackPDAddress);
    static uint64_t AllocateStackSpace();
    static void DeAllocateStackSpace(uint64_t stackPDAddress);

    static uint64_t CalculateSignalFrameRSP(uint64_t rsp, bool hasSiginfo);
    static void initSignalFrame(SchedulableProcess& process, uint64_t rsp, const struct sigaction& action, const Signal& signal);
    static void SetupSignalStackFrame(SchedulableProcess& process, uint64_t stackPDAddress, const struct sigaction& action, const Signal& signal);
    static void SetupKernelSignalStackFrame(SchedulableProcess& process, uint64_t stackTop, const struct sigaction& action, const Signal& signal);
  };

protected:
  upan::string _name;
  int _processID;
  int _parentProcessID;
  bool _kernelRootMode;
  uint64_t _processBase;
  mutable upan::atomic::integral<PROCESS_STATUS> _status;
  int _driveID;
  int _userID;
  uint64_t _runTick;
  ProcessStateInfo& _stateInfo;
  TaskContext _taskContext;
  FileNodeRef _pwd;
  //this is managed like a shared_ptr
  ProcessGroup* _processGroup;

  upan::uniq_ptr<ThreadLocalStorage> _tls;
  int _tlsBlockId;
  upan::vector<uintptr_t> _ist2StackPages;
  upan::vector<uintptr_t> _ist3StackPages;

  sigset_t _sigMask;
  mutable upan::spinmutex _sigMaskMutex;
  static constexpr int MAX_ACTIVE_SIGNALS = 10;

  upan::queue<Signal> _signalQueue;
  upan::spinmutex _signalQueueMutex;
  SignalTaskContext _signalRestoreContext;

  uint64_t _pageFaultRSPBackup;
  ProcessStat _processStat;
  bool _isDestroyed;
};