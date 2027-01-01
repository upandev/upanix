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
#include <ProcessManager.h>
#include <FileSystem.h>
#include <IrqManager.h>
#include <PIT.h>
#include <KernelService.h>
#include <ProcessConstants.h>
#include <KernelUtil.h>
#include <syscalldefs.h>
#include <KernelProcess.h>
#include <UserThread.h>
#include <KernelRootProcess.h>
#include <ProcessStat.h>
#include <PortCom.h>
#include <TscClock.h>
#include <IrqGuard.h>
#include <ProcessorManager.h>
#include <IrqLockGuard.h>

int ProcessManager::_upanixKernelProcessID = NO_PROCESS_ID;

ProcessManager::ProcessManager() : _nextPid(0) {
  KC::MConsole().LoadMessage("Process Manager Initialization", Success);
}

upan::shared_ptr<AutonomousProcess> ProcessManager::GetThreadParentProcess(int pid) {
  auto parent = GetSchedulableProcess(pid);
  if (!parent.isEmpty()) {
    auto autonomousProcess = parent.cast<AutonomousProcess>();
    if (!autonomousProcess.isEmpty()) {
      return autonomousProcess;
    }

    auto thread = parent.cast<Thread>();
    if (!thread.isEmpty()) {
      return thread->threadParent();
    }
  }

  syslog(LOG_ERR, "parent of a thread can be either a AutonomousProcess or another Thread");
  return {};
}

upan::shared_ptr<Process> ProcessManager::GetProcess(int pid) {
  if (pid == NO_PROCESS_ID) {
    return KernelRootProcess::Instance().self();
  }
  return GetSchedulableProcess(pid).cast<Process>();
}

//This function is a utility that assumes that a ProcessAddressSpace entry always exists for current (active) process
//Caller should take care of cases when ProcessID = NO_PROCESS_ID - which is usually the case before kernel scheduler is initialized
Process& ProcessManager::GetCurrentProcess() {
  //IrqGuard will ensure there is no task switch on the current processor - which in turn will ensure that
  //the shared_ptr in this function scope held for a narrow period before returning the raw pointer
  //will not be left dangling (without stack unwinding) in an edge where there is an interrupt
  //before returning the raw pointer where the current is terminated due to a signal or other reason
  //and hence would never get scheduled again.
  IrqGuard g;
  //can't call iskernel() because it calls this function
  if (!ProcessorManager::isInitialized()) {
    return KernelRootProcess::Instance();
  }

  auto& curProcessor = ProcessorManager::instance().getCurrentProcessor();
  auto pid = curProcessor.getCurrentProcessId();
  if (curProcessor.isKernelMode() || pid == NO_PROCESS_ID) {
    return KernelRootProcess::Instance();
  }

  auto& process = *GetSchedulableProcess(GetCurrentProcessID()).cast<Process>();
  if (process.isKernelRootMode()) {
    return KernelRootProcess::Instance();
  }
  return process;
}

upan::shared_ptr<SchedulableProcess> ProcessManager::GetSchedulableProcess(int pid) {
  IrqLockGuard g(_processMapMutex);
  auto it = _processMap.find(pid);
  if (it == _processMap.end()) {
    return {};
  }
  return it->second;
}

void ProcessManager::AddToProcessMap(const upan::shared_ptr<SchedulableProcess>& process) {
  IrqLockGuard g(_processMapMutex);
  if(_processMap.size() + 1 > MAX_NO_PROCESS)
    throw upan::exception(XLOC, "Max process limit reached!");
  _processMap.insert(ProcessMap::value_type(process->processID(), process));
}

void ProcessManager::RemoveFromProcessMap(pid_t pid) {
  IrqLockGuard g(_processMapMutex);
  _processMap.erase(pid);
}

void ProcessManager::Sleep(uint64_t duration) // in micro Seconds
{
	if(DoPollWait()) {
    TscClock::instance().busyWait(duration);
		return ;
	}

  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    p.stateInfo().sleepTsc(TscClock::instance().rdtsc(duration));
    p.setStatus(WAIT_SLEEP);
  }
  p.yield();
}

void ProcessManager::WaitOnInterrupt(const IRQ& irq) {
	if(DoPollWait()) {
		KernelUtil::WaitOnInterrupt(irq);
		return;
	}

  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    p.stateInfo().Irq(&irq);
    p.setStatus(WAIT_INT);
  }
  p.yield();
}

void ProcessManager::WaitOnInterruptWithTimeout(const IRQ& irq, uint64_t timeout)
{
  if(DoPollWait())
  {
    KernelUtil::WaitOnInterrupt(irq);
    return;
  }

  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    p.stateInfo().Irq(&irq);
    p.stateInfo().sleepTsc(TscClock::instance().rdtsc(timeout));
    p.setStatus(WAIT_INT_WITH_TIMEOUT);
  }
  p.yield();
}

void ProcessManager::WaitForEvent() {
  if(DoPollWait()) {
    auto& p = GetCurrentProcess();
    while(!p.stateInfo().IsEventCompleted()) {
      __asm__ __volatile__("pause") ;
      __asm__ __volatile__("nop") ;
    }
    return;
  }

  auto& p = GetCurrentProcess();
  if (p.stateInfo().IsEventCompleted()) {
    return;
  }
  p.setStatus(WAIT_EVENT);
  p.yield();
}

int ProcessManager::WaitOnChild(int iChildProcessID, int& exitStatus) {
	if(GetCurProcId() < 0) {
    return -1;
  }

	if(iChildProcessID < 0 || iChildProcessID >= MAX_NO_PROCESS)
		return -1;

  auto& p = GetCurrentProcess();
  {
    IrqLockGuard g(_processStateInfoMutex);
    if (iChildProcessID == 0) {
      if (!p.hasChildProcess()) {
        return -1;
      }
    } else {
      auto childProcess = GetSchedulableProcess(iChildProcessID);
      if (childProcess.isEmpty()
          || childProcess->parentProcessID() != p.mainThreadID()
          || (childProcess->isThread() && childProcess.cast<Thread>()->isJoinable() == false)) {
        return -1;
      }
    }
    p.stateInfo().WaitChildProcId(iChildProcessID);
    p.setStatus(WAIT_CHILD);
  }
  p.yield();
  exitStatus = p.stateInfo().getChildExitStatus();
  return p.stateInfo().WaitChildProcId();
}

void ProcessManager::WaitOnLock(upan::atomic::integral<int>* waitLock, int oldVal, int newVal) {
  if(GetCurProcId() < 0)
    return ;

  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    upan::atomic::integral<int>* convertedWaitLock = waitLock;
    if (!p.isKernelProcess()) {
      convertedWaitLock = (upan::atomic::integral<int>*)MemManager::Instance().GetFlatAddress(p.pml4Table(), (uint64_t)waitLock);
    }
    p.stateInfo().WaitOnLock(convertedWaitLock, oldVal, newVal);
    p.setStatus(WAIT_LOCK);
  }
  p.yield();
}

void ProcessManager::WaitOnQueue(int id, pthread_mutex_t &waitmtx, time_t timeout, bool isKernelSpace, bool periodicWakeup) {
  if(GetCurProcId() < 0)
    return ;

  //isKernelSpace = true => condition_variable used in kernel code that includes syscall code that is executed by user processes/threads
  //In this space, the mutex and condition_variables are shared across processes/threads. Therefore, we need to use a global WaitQueueMap. The Space here is NO_PROCESS_ID => global
  //For condition_variables used within a user process/thread, the mutex and condition_variables are shared within the process and its threads.
  //Therefore, the WaitQueue is local to that particular process. The space here is the PID of the main thread

  auto& p = GetCurrentProcess();
  {
    IrqLockGuard g(_waitQueueMutex);
    const int spaceId = isKernelSpace ? NO_PROCESS_ID : p.processSpaceID();
    _processWaitQueueMap[spaceId][id].push_back(p.processID());
    p.stateInfo().WaitQueueId(id);
    p.stateInfo().WaitQueueSpaceId(spaceId);
    if (timeout) {
      p.stateInfo().sleepTsc(TscClock::instance().rdtsc(timeout));
    } else {
      p.stateInfo().sleepTsc(0);
    }
    p.stateInfo().rwLockWakeupTsc(periodicWakeup ? TscClock::instance().rdtsc(1000000) : 0); // 1 second
    p.setStatus(WAIT_QUEUE);
    pthread_mutex_unlock(&waitmtx);
  }
  p.yield();
}

void ProcessManager::WaitDequeue(int id, bool all, bool isKernelSpace) {
  if(GetCurProcId() < 0)
    return ;

  auto& p = GetCurrentProcess();
  {
    IrqLockGuard g(_waitQueueMutex);
    const int spaceId = isKernelSpace ? NO_PROCESS_ID : p.processSpaceID();
    auto& wq = _processWaitQueueMap[spaceId][id];
    if (all) { wq.clear(); }
    else {
      while (!wq.empty()) {
        auto pid = wq.front();
        wq.pop_front();
        auto wp = GetProcess(pid);
        if (!wp.isEmpty() && wp->status() != TERMINATED && wp->status() != RELEASED) {
          break;
        }
      }
    }
  }
}

void ProcessManager::WaitOnIODescriptor(int fd, IODescriptorTable::IO_OP_TYPES waitType, time_t timeoutInMicroSeconds) {
  upan::vector<IODescriptorTable::io_descriptor> waitIODescriptors;
  IODescriptorTable::io_descriptor waitIODescriptor;
  auto& p = GetCurrentProcess();
  waitIODescriptor._desc = p.iodTable().get(fd);
  waitIODescriptor._ioType = waitType;
  waitIODescriptors.push_back(waitIODescriptor);
  WaitOnIODescriptors(waitIODescriptors, timeoutInMicroSeconds);
}

void ProcessManager::WaitOnTerminalIO(const upan::string& path, FSTerminalDevice::TERMINAL_IO_TYPES waitType, time_t timeoutInMicroSeconds) {
  if(GetCurProcId() < 0)
    return;

  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    FSTerminalDevice::WaitInfo waitInfo;
    waitInfo._path = path;
    waitInfo._waitType = waitType;
    p.stateInfo().SetTerminalIOWaitInfo(waitInfo);
    p.stateInfo().setError(ProcessStateInfo::NO_ERROR);
    if (timeoutInMicroSeconds) {
      p.stateInfo().sleepTsc(TscClock::instance().rdtsc(timeoutInMicroSeconds));
    } else {
      p.stateInfo().sleepTsc(0);
    }
    p.setStatus(WAIT_TERMINAL_IO);
  }
  p.yield();
}

void ProcessManager::WaitOnIODescriptors(const upan::vector<IODescriptorTable::io_descriptor>& waitIODescriptors, time_t timeoutInMicroSeconds) {
  if(GetCurProcId() < 0)
    return ;

  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    p.stateInfo().SetIODescriptors(waitIODescriptors);
    p.stateInfo().setError(ProcessStateInfo::NO_ERROR);
    if (timeoutInMicroSeconds) {
      p.stateInfo().sleepTsc(TscClock::instance().rdtsc(timeoutInMicroSeconds));
    } else {
      p.stateInfo().sleepTsc(0);
    }
    p.setStatus(WAIT_IO_DESCRIPTORS);
  }
  p.yield();
}

bool ProcessManager::IsAlive(int pid) {
  if (pid < 0) { //this happens for locks held by CPUs
    return true;
  }
  bool isAlive = false;
  auto m = [&](upan::shared_ptr<SchedulableProcess> process) {
    isAlive = !process.isEmpty() && process->status() != PROCESS_STATUS::TERMINATED && process->status() != PROCESS_STATUS::RELEASED;
  };
  applyOnProcess(pid, m);
  return isAlive;
}

bool ProcessManager::IsChildAlive(int iChildProcessID) {
	if(iChildProcessID < 0 || iChildProcessID >= MAX_NO_PROCESS)
    return false;
  bool isChildAlive = false;
  auto m = [&](upan::shared_ptr<SchedulableProcess> process) {
    isChildAlive = !process.isEmpty() && process->parentProcessID() == ProcessManager::GetCurrentProcessID();
  };
  applyOnProcess(iChildProcessID, m);
  return isChildAlive;
}

int ProcessManager::CreateKernelProcess(const upan::string& name, const uintptr_t uiTaskAddress, int iParentProcessID,
                                        bool isFGProcess, bool isCoreProcess, const upan::vector<uintptr_t>& params) {
  try {
    if (iParentProcessID != NO_PROCESS_ID) {
      auto parent = GetThreadParentProcess(iParentProcessID);
      if (parent.isEmpty()) {
        return -1;
      }
      iParentProcessID = parent->processID();
    }
    upan::shared_ptr<SchedulableProcess> newPAS(new KernelProcess(name, uiTaskAddress, iParentProcessID, isFGProcess, isCoreProcess, params));
    int pid = newPAS->processID();
    ProcessorManager::instance().getCurrentProcessor().schedule(newPAS);
    return pid;
  } catch(upan::exception& ex) {
    ex.Print();
  }
	return -1;
}

int ProcessManager::Create(const upan::string& name, int iParentProcessID, byte bIsFGProcess, int iUserID,
                           const upan::vector<upan::string>& argv,
                           const upan::vector<upan::string>& envp) {
  try {
    if (iParentProcessID != NO_PROCESS_ID) {
      auto parent = GetThreadParentProcess(iParentProcessID);
      if (parent.isEmpty()) {
        return -1;
      }
      iParentProcessID = parent->processID();
    }
    upan::shared_ptr<SchedulableProcess> process(new UserProcess(name, iParentProcessID, iUserID, bIsFGProcess, argv, envp));
    int pid = process->processID();
    ProcessorManager::instance().getCurrentProcessor().schedule(process);
    return pid;
  }
  catch(const upan::exception& e) {
    e.Print();
  }
  return -1;
}

int ProcessManager::Fork(upan::shared_ptr<UserProcess>& mainParent, upan::shared_ptr<SchedulableProcess>& forkingParent) {
  try {
    upan::shared_ptr<SchedulableProcess> child(new UserProcess(mainParent, forkingParent));
    int pid = child->processID();
    ProcessorManager::instance().getCurrentProcessor().schedule(child);
    return pid;
  }
  catch(const upan::exception& e) {
    e.Print();
  }
  return -1;
}

upan::shared_ptr<SchedulableProcess> ProcessManager::CreateThread(upan::shared_ptr<AutonomousProcess>& parent,
                                                                  uintptr_t threadCaller,
                                                                  uintptr_t entryAddress,
                                                                  void* arg, bool joinable) {
  if (parent->isKernelProcess()) {
    return upan::shared_ptr<SchedulableProcess>(new KernelThread(parent, threadCaller, entryAddress, arg, joinable));
  } else {
    return upan::shared_ptr<SchedulableProcess>(new UserThread(parent, threadCaller, entryAddress, arg, joinable));
  }
}

//TODO:
//1: Lock Env Page access
//2: Lock FileDescriptor Table access
//3: Lock process heap access
//4: DLL service
int ProcessManager::CreateThreadTask(int parentID, uintptr_t threadCaller, uintptr_t threadEntryAddress, void* arg, bool joinable) {
  try {
    auto parent = ProcessManager::Instance().GetThreadParentProcess(parentID);
    if (parent.isEmpty()) {
      return -1;
    }
    auto thread = CreateThread(parent, threadCaller, threadEntryAddress, arg, joinable);
    int threadID = thread->processID();
    AddToProcessMap(thread);
    parent->addToThreadScheduler(thread);
    return threadID;
  } catch(const upan::exception& e) {
    e.Print();
  }
  return -1;
}

PS* ProcessManager::GetProcList(unsigned& uiListSize) {
  ProcessMap processMapCopy;
  {
    IrqLockGuard g(_processMapMutex);
    processMapCopy = _processMap;
  }
  uiListSize = processMapCopy.size();

  PS* procList;
  auto& process = GetCurrentProcess() ;

  procList = (PS*)process.dmm().allocate(sizeof(PS) * uiListSize);

  auto it = processMapCopy.begin();
  for(int i = 0; it != processMapCopy.end(); ++i, ++it) {
    SchedulableProcess& p = *it->second;

    procList[i].pid = p.processID();
    procList[i].status = p.status() ;
    procList[i].iParentProcessID = p.parentProcessID() ;
    procList[i].iProcessGroupID = p.getProcessGroup()->id();
    procList[i].iUserID = p.userID() ;

    procList[i].pname = (char*)process.dmm().allocate(p.name().length() + 1);
    strcpy(procList[i].pname, p.name().c_str()) ;
  }

  return procList;
}

void ProcessManager::FreeProcListMem(PS* procList, unsigned uiListSize) {
  auto& process = GetCurrentProcess();

	for(auto i = 0; i < uiListSize; i++) {
    process.dmm().free((uintptr_t)procList[i].pname) ;
	}

  process.dmm().free((uintptr_t)procList);
}

void ProcessManager_Exit(int exitStatus) {
  if (iskernel()) {
    __asm__ __volatile__("HLT");
  }

  auto& p = ProcessManager::Instance().GetCurrentProcess();
  p.stateInfo().setExitStatusNormal(exitStatus);
  p.setStatus(TERMINATED);
  p.yield();
}

int ProcessManager::GetCurProcId() {
	return iskernel() ? NO_PROCESS_ID : ProcessManager::GetCurrentProcessID();
}

void ProcessManager::WaitOnKernelService() {
	if(GetCurProcId() < 0) {
    return;
  }

  auto& p = GetCurrentProcess();
  {
    IrqLockGuard g(_processStateInfoMutex);
    if (!p.stateInfo().IsKernelServiceComplete()) {
      p.stateInfo().KernelServiceComplete(false);
    }
    p.setStatus(WAIT_KERNEL_SERVICE);
  }
  p.yield();
}

void ProcessManager::WaitOnKernelServiceFork() {
  if(GetCurProcId() < 0)
    return ;

  {
    auto& p = GetCurrentProcess();
    IrqGuard g;
    p.setStatus(WAIT_KERNEL_SERVICE_FORK);
  }
  // When a child process is forked, yielding via a timer interrupt (int 0x20) from the parent
  // should not involve looping on a check that waits for the process to enter the RUN state.
  // This is because the child resumes execution from the same yield point,
  // where the process pointer still refers to the parent.
  // As a result, the state check is performed on the parent instead of the child.
  // Since the parent remains in the KERNEL_SERVICE_FORK state (i.e., not RUN),
  // the child ends up stuck in the yield loop.
  YIELD_THROUGH_INTERRUPT;
}

bool ProcessManager::DoPollWait() {
  if (iskernel()) {
    return true;
  }

  return !ProcessorManager::instance().getCurrentProcessor().isTaskSwitchEnabled();
}

bool ProcessManager::ConditionalWait(const volatile uint32_t* registry, uint32_t bitPos, bool waitfor) {
	if(bitPos > 31) {
    return false;
  }
  const uint32_t value = 1 << bitPos;

	for (int i = 0; i < 100; ++i) {
    const bool res = ((*registry) & value) ? true : false;
    if(res == waitfor) {
      return true;
    }
		Sleep(10000); //10 ms
	}

	return false ;
}

void ProcessManager::EventCompleted(int pid) {
  auto m = [&](upan::shared_ptr<SchedulableProcess> process) {
    if (!process.isEmpty()) {
      process->stateInfo().EventCompleted();
    } else if (pid == NO_PROCESS_ID) {
      KernelRootProcess::Instance().stateInfo().EventCompleted();
    }
  };
  applyOnProcess(pid, m);
}

void ProcessManager::closeAllFiles(StorageDrive& storageDrive) {
  ProcessMap processMapCopy;
  {
    IrqLockGuard g(_processMapMutex);
    processMapCopy = _processMap;
  }
  for (auto& process : processMapCopy) {
    if (!process.second->isThread()) {
      process.second->iodTable().closeAllFiles(storageDrive);
    }
  }
}

void ProcessManager::updateAllIODescriptorRedirections(pid_t pid, int srcFD, const IODescriptor::Ptr& targetDesc) {
  auto process = GetProcess(pid).orThrow(XLOC, upan::error("failed to find process with pid %d", pid).Msg());
  process->iodTable().updateRedirections(srcFD, targetDesc);
  if (pid == NO_PROCESS_ID) {
    ProcessMap processMapCopy;
    {
      IrqLockGuard g(_processMapMutex);
      processMapCopy = _processMap;
    }
    for (auto& p : processMapCopy) {
      if (!p.second->isThread()) {
        p.second->iodTable().updateRedirections(srcFD, targetDesc);
      }
    }
  }
}

void ProcessManager::SendSignal(pid_t pid, SIGNAL signo, const union sigval* value) {
  auto m = [&](upan::shared_ptr<SchedulableProcess> process) {
    if (!process.isEmpty()) {
      process->queueSignal(signo, value);
    }
  };
  applyOnProcess(pid, m);
}

void ProcessManager::SignalReturn(SignalTaskContext& signalTaskContext) {
  //don't put this under process-switch lock because the process will resume on a completely different RIP after signal return
  auto& p = GetCurrentProcess();
  {
    IrqGuard g;
    dynamic_cast<SchedulableProcess&>(p).setSignalRestoreContext(signalTaskContext);
    p.setStatus(SIGNAL_RETURN);
  }
  p.yield();
}

void ProcessManager::stopProcesses(upan::function<bool, SchedulableProcess&> stopCondition) {
  ProcessMap processMapCopy;
  {
    IrqLockGuard g(_processMapMutex);
    processMapCopy = _processMap;
  }

  for (auto& e: processMapCopy) {
    auto process = e.second;
    if (stopCondition(*process)) {
      printf("\n sending SIGTERM to %s (%d)", process->name().c_str(), process->processID());
      SendSignal(process->processID(), SIGTERM, nullptr);
    }
  }

  printf("\n waiting for all processes to terminate...");
  millisleep(100);
  for (int i = 0; i < 20; ++i) {
    for (auto& e: processMapCopy) {
      auto process = e.second;
      if (stopCondition(*process)) {
        millisleep(100);
        continue;
      }
    }
  }

  for (auto& e: processMapCopy) {
    auto process = e.second;
    if (stopCondition(*process) && (process->status() != TERMINATED && process->status() != RELEASED)) {
      printf("\n force terminating %s (%d)", process->name().c_str(), process->processID());
      process->stateInfo().setExitStatusNormal(0);
      process->setStatus(TERMINATED);
    }
  }
}

void ProcessManager::stopUserProcesses() {
  stopProcesses([](SchedulableProcess& process) { return !process.isKernelProcess() && !process.isThread(); });
}

void ProcessManager::stopKernelProcesses() {
  stopProcesses([](SchedulableProcess& process) { return process.isKernelProcess() && !process.isCoreProcess() && !process.isThread(); });
}

time_t ProcessManager::SetAlarm(uint32_t seconds) {
  return GetCurrentProcess().setAlarm(seconds);
}

pid_t ProcessManager::GetCurrentProcessID() {
  return ProcessorManager::instance().getCurrentProcessor().getCurrentProcessId();
}