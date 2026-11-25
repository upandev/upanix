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

#include <Global.h>
#include <mosstd.h>
#include <list.h>
#include <map.h>
#include <option.h>
#include <MemConstants.h>
#include <FileSystem.h>
#include <ElfSectionHeader.h>
#include <PIC.h>
#include <mutex.h>
#include <UserProcess.h>
#include <dtime.h>
#include <PIT.h>
#include <FSTerminalDevice.h>
#include <sys/resource.h>
#include <IrqGuard.h>

void ProcessManager_Exit(int exitStatus);

class AutonomousProcess;

class ProcessManager {
  private:
    ProcessManager();

    typedef upan::list<int> WaitQueue;
  public:
    static ProcessManager& Instance()
    {
      static ProcessManager instance;
      return instance;
    }

    upan::shared_ptr<Process> GetProcess(int pid);
    upan::shared_ptr<SchedulableProcess> GetSchedulableProcess(int pid);
    //use this when you don't want to keep the ownership of shared_ptr particularly when yielding
    Process& GetCurrentProcess();
    upan::shared_ptr<AutonomousProcess> GetThreadParentProcess(int pid);

    PS* GetProcList(unsigned& uiListSize);
    void FreeProcListMem(PS* procList, unsigned uiListSize);
    void AddToProcessMap(const upan::shared_ptr<SchedulableProcess>& process);
    void RemoveFromProcessMap(pid_t pid);
    void Sleep(uint64_t duration);
    void WaitOnInterrupt(const IRQ&);
    void WaitOnInterruptWithTimeout(const IRQ& irq, uint64_t timeout);
    int GetCurProcId();
    bool IsAlive(int pid);
    bool IsChildAlive(int iChildProcessID);
    int CreateKernelProcess(const upan::string& name, const uintptr_t uiTaskAddress, int iParentProcessID,
                            bool isFGProcess, bool isCoreProcess, const upan::vector<uintptr_t>& params);
    int Create(const upan::string& name, int iParentProcessID, byte bIsFGProcess, int iUserID,
               const upan::vector<upan::string>& argv,
               const upan::vector<upan::string>& envp);
    int Fork(upan::shared_ptr<UserProcess>& mainParent, upan::shared_ptr<SchedulableProcess>& forkingParent);
    upan::shared_ptr<SchedulableProcess> CreateThread(const upan::shared_ptr<AutonomousProcess>& parent, uintptr_t threadCaller, uintptr_t entryAddress, void* arg, bool joinable);
    int CreateThreadTask(int parentID, uintptr_t threadCaller, uintptr_t threadEntryAddress, void* arg, bool joinable);
    int WaitOnChild(int iChildProcessID, int& exitStatus);
    void WaitOnLock(upan::atomic::integral<int>* waitLock, int oldVal, int newVal);
    void WaitOnQueue(int id, pthread_mutex_t &waitmtx, time_t timeout, bool isKernelSpace, bool periodicWakeup);
    void WaitDequeue(int id, bool all, bool isKernelSpace);
    void WaitOnIODescriptor(int fd, IODescriptorTable::IO_OP_TYPES waitType, time_t timeoutInMicroSeconds);
    void WaitOnTerminalIO(const upan::string& path, FSTerminalDevice::TERMINAL_IO_TYPES waitType, time_t timeoutInMicroSeconds);
    void WaitOnIODescriptors(const upan::vector<IODescriptorTable::io_descriptor>& waitIODescriptors, time_t timeoutInMicroSeconds);
    void WaitOnKernelService();
    void WaitOnKernelServiceFork();
    bool ConditionalWait(const volatile unsigned* registry, unsigned bitPos, bool waitfor);
    void WaitForEvent();
    void EventCompleted(int pid);
    void closeAllFiles(StorageDrive& storageDrive);
    void updateAllIODescriptorRedirections(pid_t pid, int srcFD, const IODescriptor::Ptr& targetDesc);

    static pid_t GetCurrentProcessID();

    static int UpanixKernelProcessID() {
      return _upanixKernelProcessID;
    }
    static void setUpanixKernelProcessID(int pid) {
      _upanixKernelProcessID = pid;
    }

    void SendSignal(pid_t pid, SIGNAL signo, const union sigval* value);
    void SignalReturn(SignalTaskContext& signalContext);

    WaitQueue& getWaitQueue(int spaceId, int queueId) {
      return _processWaitQueueMap[spaceId][queueId];
    }

    upan::spinmutex& getWaitQueueMutex() {
      return _waitQueueMutex;
    }

    void stopUserProcesses();
    void stopKernelProcesses();

    time_t SetAlarm(uint32_t seconds);
    int getNextProcessID() {
      return _nextPid.inc();
    }


    template <typename LAMBDA>
    void applyOnProcess(int pid, LAMBDA& lambda) {
      //IRQ guard to ensure the local shared_ptr handle is not abandoned in case if
      //the current process is interrupted and then terminated (kill signal) without resuming this code
      IrqGuard g;
      lambda(GetSchedulableProcess(pid));
    }
private:
    void stopProcesses(upan::function<bool, SchedulableProcess&> stopCondition);
    bool DoPollWait();

    typedef upan::map<int, WaitQueue> WaitQueueMap;
    typedef upan::map<int, WaitQueueMap> ProcessWaitQueueMap;
    ProcessWaitQueueMap _processWaitQueueMap;

    typedef upan::map<int, upan::shared_ptr<SchedulableProcess>> ProcessMap;
    ProcessMap _processMap;

    //This is required even before initializing the ProcessManager for fetching
    static int _upanixKernelProcessID;
    upan::spinmutex _waitQueueMutex;
    upan::spinmutex _processMapMutex;
    upan::spinmutex _processStateInfoMutex;
    upan::atomic::integral<int> _nextPid;
};
