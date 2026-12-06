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

#include <SchedulableProcess.h>
#include <UserManager.h>
#include <ProcessGroup.h>
#include <ProcessManager.h>
#include <DMM.h>
#include <Cpu.h>
#include <StorageDriveManager.h>
#include <KernelRootProcess.h>
#include <StorageDrive.h>
#include <FSDeviceManager.h>
#include <IrqLockGuard.h>
#include <ProcessorManager.h>

SchedulableProcess::SchedulableProcess(const upan::string& name, int parentID, bool isFGProcess)
  : _name(name), _kernelRootMode(false), _status(NEW), _stateInfo(*new ProcessStateInfo()),
    _processGroup(nullptr), _tlsBlockId(-1), _signalQueue(MAX_ACTIVE_SIGNALS), _isDestroyed(false) {
  _processID = ProcessManager::Instance().getNextProcessID();
  _parentProcessID = parentID;

  auto parentProcess = ProcessManager::Instance().GetSchedulableProcess(parentID);

  if(parentProcess.isEmpty()) {
    _driveID = CURRENT_DRIVE;
    StorageDriveManager::Instance().GetRootDrive().ifPresent([&](StorageDrive& drive) {
      _driveID = drive.Id();
      if (drive.Mounted()) {
        _pwd = drive.fileSystem().root();
      }
    });
    _processGroup = new ProcessGroup(isFGProcess);
    sigemptyset(&_sigMask);
  } else {
    _driveID = parentProcess->_driveID;
    _pwd = parentProcess->pwd();
    _processGroup = parentProcess->_processGroup;
    _sigMask = parentProcess->signalMask();
  }

  _processGroup->AddProcess();
  if(isFGProcess)
    _processGroup->PutOnFGProcessList(_processID);

  AllocateInterruptStackSpace();
}

SchedulableProcess::~SchedulableProcess() {
  delete &_stateInfo;
}

void SchedulableProcess::Release() {
  setStatus(RELEASED);
}

void SchedulableProcess::yield() {
  do {
    YIELD_THROUGH_INTERRUPT;
  } while (status() != RUN);
}

bool SchedulableProcess::CanPreempt() {
  return TscClock::instance().duration(_runTick) >= 4000;
}

void SchedulableProcess::Load(TaskContext& taskContext) {
  _runTick = TscClock::instance().rdtsc();
  _tls->switchSpace();
  SwitchInterruptStack();
  onLoad();

  //switch thread-local space
  //don't deallocate page-table entries for thread-local space for kernel processes as it is shared across all kernel processes
//  auto ptTable = MemManager::Instance().GetPTTable(pml4Table(), upan::thread_context::SHARED_ADDRESS);
//  auto ptIndex = PT_INDEX(upan::thread_context::SHARED_ADDRESS);
//  ptTable[ptIndex] = (_threadContextPageNumber * PAGE_SIZE) | (isKernelProcess() ? 0x3 : 0x7);

  taskContext = _taskContext;
  const auto mode = (taskContext.interruptState.cs & 0x3) == 0x3 ? ProcessStat::CaptureMode::USER_MODE : ProcessStat::CaptureMode::KERNEL_MODE;
  captureTime(mode);
}

void SchedulableProcess::DeallocateTLS() {
  if (!_tls.isEmpty()) {
    _tls->deallocate();
    _tls.reset(nullptr);
  }

  if (_tlsBlockId >= 0) {
    tlsBlockAllocator().deallocate(_tlsBlockId);
    _tlsBlockId = -1;
  }
}

void SchedulableProcess::Deallocate() {
  DeallocateInterruptStackSpace();
  DeallocateTLS();
  DeallocateResources();
}

void SchedulableProcess::SwitchInterruptStack() {
  auto mapISTAddressSpace = [](uint64_t* pml4Table, uint64_t stackTop, const upan::vector<uintptr_t>& istStackPages) {
    auto istVirtualAddress = stackTop - istStackPages.size() * PAGE_SIZE;
    for(auto istRealAddress : istStackPages) {
      MemManager::Instance().MapAddressSpace(pml4Table, 0x7, istVirtualAddress, istRealAddress, PAGE_SIZE);
      istVirtualAddress += PAGE_SIZE;
    }
  };
  const auto& tss = ProcessorManager::instance().getCurrentProcessor().tss();
  mapISTAddressSpace(pml4Table(), tss._ist2, _ist2StackPages);
  mapISTAddressSpace(pml4Table(), tss._ist3, _ist3StackPages);
}

void SchedulableProcess::AllocateInterruptStackSpace() {
  //Allocate stack space for Interrupts
  //Timer uses IST1 -> it's the same stack space per CPU
  //Page Fault uses IST2 -> it's a separate stack space per CPU per process/thread
  //All other interrupts use IST3 -> it's a separate stack space per CPU per process/thread
  //Not used by syscall because syscall has its own stack management
  for (int i = 0; i < (MAX_IST_STACK_SIZE / PAGE_SIZE); ++i) {
    _ist2StackPages.push_back(MemManager::Instance().AllocatePhysicalPage() * PAGE_SIZE);
    _ist3StackPages.push_back(MemManager::Instance().AllocatePhysicalPage() * PAGE_SIZE);
  }
}

void SchedulableProcess::DeallocateInterruptStackSpace() {
  for(auto pageAddress : _ist2StackPages) {
    MemManager::Instance().DeAllocatePhysicalPage(pageAddress / PAGE_SIZE);
  }
  _ist2StackPages.clear();

  for(auto pageAddress : _ist3StackPages) {
    MemManager::Instance().DeAllocatePhysicalPage(pageAddress / PAGE_SIZE);
  }
  _ist3StackPages.clear();
}

void SchedulableProcess::switchPageTable() const {
  Cpu::SetRegValue(Cpu::CR3, (uint64_t)pml4Table());
}

void SchedulableProcess::Store(const TaskContext& taskContext) {
  _taskContext = taskContext;
  captureTime(ProcessStat::CaptureMode::NA);
}

FILE_USER_TYPE SchedulableProcess::fileUserType(const FileNode &node) const
{
  if(isKernelProcess() || _userID == ROOT_USER_ID || node.UserID() == _userID)
    return USER_OWNER ;

  return USER_OTHERS ;
}

bool SchedulableProcess::hasFilePermission(const FileNode& node, int mode) const {
  if (mode == F_OK) {
    return true;
  }

  const uint16_t perm = FILE_PERM(node.Attribute());
  bool hasRead, hasWrite, hasExecutable;
  switch(fileUserType(node)) {
    case FILE_USER_TYPE::USER_OWNER:
      hasRead = HAS_READ_PERM(G_OWNER(perm));
      hasWrite = HAS_WRITE_PERM(G_OWNER(perm));
      hasExecutable = HAS_EXE_PERM(G_OWNER(perm));
      break;

    case FILE_USER_TYPE::USER_OTHERS:
      hasRead = HAS_READ_PERM(G_OTHERS(perm));
      hasWrite = HAS_WRITE_PERM(G_OTHERS(perm));
      hasExecutable = HAS_EXE_PERM(G_OTHERS(perm));
      break;

    default:
      return false;
  }

  bool hasAccess = false;
  if(mode & R_OK) {
    hasAccess |= hasRead;
  }

  if(mode & W_OK) {
    hasAccess |= hasWrite;
  }

  if (mode & X_OK) {
    hasAccess |= hasExecutable;
  }

  return hasAccess;
}

void SchedulableProcess::Common::SetStackPDTable(uint64_t *pml4Table, uint64_t value) {
  auto pml4Index = PML4_INDEX(PROCESS_STACK_BASE - 1);
  auto pdpTable = PAGE_TABLE(pml4Table, pml4Index);
  auto pdpIndex = PDP_INDEX(PROCESS_STACK_BASE - 1);
  pdpTable[pdpIndex] = value;
}

void SchedulableProcess::Common::SwitchStack(uint64_t* pml4Table, uint64_t stackPDAddress) {
  SetStackPDTable(pml4Table, (stackPDAddress & PAGE_MASK) | 0x7);
}

uint64_t SchedulableProcess::Common::AllocateStackSpace() {
  //pre-allocate process stack - user (the initial space for start-args) + call-gate
  //further expansion of user stack beyond initial space for start-args will happen as part of regular page fault handling flow
  const uint64_t stackPDAddress = MemManager::Instance().AllocatePhysicalPage() * PAGE_SIZE;
  const uint64_t processSyscallReserveSpaceBase = PROCESS_STACK_BASE - PROCESS_SYSCALL_RESERVE_SPACE;
  MemManager::Instance().AllocatePDAddressSpace((uint64_t*)stackPDAddress, 0x7, processSyscallReserveSpaceBase, PROCESS_SYSCALL_RESERVE_SPACE);
  const uint64_t processStackBase = PROCESS_STACK_TOP_ADDRESS - PROCESS_INIT_STACK_SIZE;
  MemManager::Instance().AllocatePDAddressSpace((uint64_t*)stackPDAddress, 0x7, processStackBase, PROCESS_INIT_STACK_SIZE);

  return stackPDAddress;
}

void SchedulableProcess::Common::DeAllocateStackSpace(uint64_t stackPDAddress) {
  MemManager::Instance().DeallocatePDAddressSpace((uint64_t*)stackPDAddress);
}

uint64_t SchedulableProcess::Common::CalculateSignalFrameRSP(uint64_t rsp, bool hasSiginfo) {
  rsp = upan::align_down(rsp, 16);
  rsp -= 128; //skip red-zone
  if (hasSiginfo) {
    rsp -= sizeof(siginfo_t);
  }
  rsp -= sizeof(SignalTaskContext);
  rsp -= sizeof(uint64_t); //the signal restorer address
  return rsp;
}

void SchedulableProcess::Common::initSignalFrame(SchedulableProcess& process, uint64_t rsp, const struct sigaction& action, const Signal& signal) {
  TaskContext& taskContext = process._taskContext;

  auto signalFrame = (uint8_t*)rsp;
  int framePos = 0;

  memcpy(signalFrame, (void*)&action.sa_restorer, sizeof(uint64_t));
  framePos += sizeof(uint64_t);

  SignalTaskContext signalTaskContext { taskContext, signal.signo(), process.status(), process.signalMask() };
  memcpy(signalFrame + framePos, (void*)&signalTaskContext, sizeof(SignalTaskContext));
  framePos += sizeof(SignalTaskContext);

  if (action.sa_flags & SA_SIGINFO) {
    siginfo_t siginfo;
    siginfo.si_signo = signal.signo();
    siginfo.si_value = signal.value();
    switch(signal.signo()) {
      //TODO: set other info fields based on the signal
      default: //no-op
      break;
    }

    memcpy(signalFrame + framePos, (void*)&siginfo, sizeof(siginfo_t));
    taskContext.rsi = rsp + framePos;

    taskContext.interruptState.rip = (uint64_t)action.sa_sigaction;
  } else {
    taskContext.interruptState.rip = (uint64_t)action.sa_handler;
  }

  taskContext.rdi = signal.signo();
  taskContext.rdx = 0;

  taskContext.interruptState.rsp = rsp;
  taskContext.interruptState.rflags = 0x202;
}

void SchedulableProcess::Common::SetupSignalStackFrame(SchedulableProcess& process, uint64_t stackPDAddress,
                                                       const struct sigaction& action, const Signal& signal) {
  TaskContext& taskContext = process._taskContext;
  const uint64_t rsp = CalculateSignalFrameRSP(taskContext.interruptState.rsp, action.sa_flags & SA_SIGINFO);

  if ((PROCESS_STACK_TOP_ADDRESS - rsp) >= PROCESS_STACK_SIZE) {
    throw upan::exception(XLOC, "out of stack space - can't allocate signal frame");
  }

  const uint64_t signalFrameSize = taskContext.interruptState.rsp - rsp;
  if (signalFrameSize > PAGE_SIZE) {
    throw upan::exception(XLOC, "signal frame size (%d) > PAGE_SIZE - can't allocate signal frame", signalFrameSize);
  }

  auto ptTable = MemManager::Instance().GetPTTableFromPD((uint64_t*)stackPDAddress, rsp);
  const auto ptIndex = PT_INDEX(rsp);

  if (!PAGE_IS_PRESENT(ptTable, ptIndex)) {
    auto page = MemManager::Instance().AllocatePhysicalPage();
    ptTable[ptIndex] = (page * PAGE_SIZE) | 0x7;
  }

  process.switchPageTable();
  SwitchStack(process.pml4Table(), stackPDAddress);
  //auto signalFrame = (uint8_t*)MemManager::Instance().GetFlatAddressFromPD((uint64_t*)stackPDAddress, rsp);
  initSignalFrame(process, rsp, action, signal);
  KernelRootProcess::Instance().switchPageTable();

  taskContext.interruptState.cs = USER_CODE_SELECTOR | 0x3;
  taskContext.interruptState.ss = USER_DATA_SELECTOR | 0x3;
}

void SchedulableProcess::Common::SetupKernelSignalStackFrame(SchedulableProcess& process, uint64_t stackTop,
                                                             const struct sigaction& action, const Signal& signal) {
  TaskContext& taskContext = process._taskContext;
  const uint64_t rsp = CalculateSignalFrameRSP(taskContext.interruptState.rsp, action.sa_flags & SA_SIGINFO);

  if ((stackTop - rsp) >= PROCESS_KERNEL_STACK_SIZE) {
    throw upan::exception(XLOC, "out of stack space - can't allocate signal frame");
  }

  initSignalFrame(process, rsp, action, signal);

  taskContext.interruptState.cs = SYS_CODE_SELECTOR;
  taskContext.interruptState.ss = SYS_DATA_SELECTOR;
}

extern __volatile__ uint64_t SYS_CALL_ID;
//extern void _print_last_dynamic_symbol();

bool SchedulableProcess::handlePageFault(TaskContext& taskContext, uint64_t faultyAddress) {
  KernelRootProcess::Instance().switchPageTable();

  const auto virtualPageNo = faultyAddress / PAGE_SIZE;
  if (isKernelProcess()) {
    printf("\n Page Fault in Kernel! FIX THIS !!!");
    printf("\n Page Fault Address/Page: %llx / %u", faultyAddress, virtualPageNo);
    __asm__ __volatile__ ("HLT");
    while (true);
  }

  bool permittedAddressAccess = false;
  //This space is for process Stack - page fault here should be only while expanding stack and not for Heap (DMM is OFF)
  if (faultyAddress >= (PROCESS_STACK_TOP_ADDRESS - PROCESS_STACK_SIZE)
      && faultyAddress < PROCESS_STACK_TOP_ADDRESS
      && !dmm().isDmmFlag()) {
    permittedAddressAccess = true;
  } //page fault in heap while allocating memory (DMM is ON)
  else if (faultyAddress >= PROCESS_HEAP_START_ADDRESS
           && faultyAddress < (PROCESS_HEAP_START_ADDRESS + PROCESS_HEAP_SIZE)
           && dmm().isDmmFlag()) {
    permittedAddressAccess = true;
  }

  if (!permittedAddressAccess) {
    union sigval value;
    value.sival_ptr = (void*)faultyAddress;
    queueSignal(SIGSEGV, &value);

    printf("\n Segmentation Fault @ Address: 0x%llx", faultyAddress);
    printf("\n RIP: 0x%llx", _taskContext.interruptState.rip);
    printf("\n Sys Call Id: %lu", SYS_CALL_ID);
    printf("\n PID: %d, DMM Flag: %d", _processID, dmm().isDmmFlag());
    //_print_last_dynamic_symbol();
    switchPageTable();

    //move the process to Preempted state, that will make sure SIGSEGV is delivered before executing the user space code again
    setStatus(PREEMPTED);
    //switch stack to user process stack - as the signal frame has to be constructed on the user-stack only
    __asm__ __volatile__("mov %%rsp, %0;"
                         "mov %1, %%rsp;"
                         : "=m"(_pageFaultRSPBackup)
                         : "r"(taskContext.interruptState.rsp)
                         : "rsp");
    __asm__ __volatile__("int $0x20");
    __asm__ __volatile__("mov %0, %%rsp;" : : "m"(_pageFaultRSPBackup) : "rsp");
    return true;
  }

  auto ptTable = MemManager::Instance().GetPTTable(pml4Table(), faultyAddress);
  const auto ptIndex = PT_INDEX(faultyAddress);
  auto address = ptTable[ptIndex];

  if ((address & 0x1) == 0) {
    auto page = MemManager::Instance().AllocatePhysicalPage();
    ptTable[ptIndex] = (page * PAGE_SIZE) | 0x7;
  } else if ((address & 0x7) == 0x7) {
    // we are good - page is already allocated - possibly because of a page fault on same address/page area from another thread.
  } else {
    /* Crash the Process... With SegFault Or OutOfMemory Error*/
    printf("\n Segmentation/Permission Fault @ Address: 0x%llx", faultyAddress);
    switchPageTable();
    return false;
  }

  switchPageTable();
  return true;
}

sigset_t SchedulableProcess::signalMask() const {
  IrqLockGuard g(_sigMaskMutex);
  return _sigMask;
}

void SchedulableProcess::addSigMask(const sigset_t& sigMask, SIGNAL signo) {
  IrqLockGuard g(_sigMaskMutex);
  _sigMask = sigMask;
  sigaddset(&_sigMask, signo);
}

void SchedulableProcess::removeSigMask(const sigset_t& sigMask, SIGNAL signo) {
  IrqLockGuard g(_sigMaskMutex);
  _sigMask = sigMask;
  sigdelset(&_sigMask, signo);
}

void SchedulableProcess::maskSignal(SIG_MASKING_TYPE how, const sigset_t* set, sigset_t* oldset) {
  IrqLockGuard g(_sigMaskMutex);
  if (oldset) {
    *oldset = _sigMask;
  }

  switch(how) {
    case SIG_BLOCK: {
      if (set) {
        for(int i = 0; i < _NSIG_WORDS; ++i) {
          _sigMask.__val[i] |= set->__val[i];
        }
      }
    }
    break;

    case SIG_UNBLOCK: {
      if (set) {
        for(int i = 0; i < _NSIG_WORDS; ++i) {
          _sigMask.__val[i] &= ~(set->__val[i]);
        }
      }
    }
    break;

    case SIG_SETMASK: {
      _sigMask = *set;
    }
    break;

    default:
      throw upan::exception(XLOC, "invalid signal masking type: %d", how);
  }
}

//this is always called via ProcessManager::SendSignal - which locks context switch to protect the queue access across context switches
void SchedulableProcess::queueSignal(SIGNAL signo, const union sigval* value) {
  IrqLockGuard g(_signalQueueMutex);
  if (_signalQueue.full()) {
    throw upan::exception(XLOC, "signal queue is full - can't deliver signal %d", signo);
  }
  _signalQueue.push_back({signo, value});
}

upan::option<Signal> SchedulableProcess::getSignal() {
  IrqLockGuard g(_signalQueueMutex);
  if (_signalQueue.empty()) {
    return upan::option<Signal>::empty();
  }
  auto signal = _signalQueue.front();
  _signalQueue.pop_front();
  return upan::option<Signal>(signal);
}

bool SchedulableProcess::WakeupProcessOnInterrupt() {
  const IRQ& irq = *_stateInfo.Irq();

  if(irq == StdIRQ::Instance().NO_IRQ)
    return true;

  return irq.Consume();
}

void SchedulableProcess::prepareToRun() {
  bool interruptedBySignal = false;
  if (_status.get() == SIGNAL_RETURN) {
    interruptedBySignal = true;
    const auto signo = _signalRestoreContext._signal;

    _taskContext = _signalRestoreContext._context;
    removeSigMask(_signalRestoreContext._sigMask, signo);
    setStatus(_signalRestoreContext._processStatus);

    if (_status.get() == STOPPED && signo == SIGCONT) {
      setStatus(RUN);
    }
  }

  if (!isThread() && hasAlarmExpired()) {
    queueSignal(SIGALARM, nullptr);
  }

  switch(_status.get()) {
    case PREEMPTED:
      setStatus(RUN);
      break;

    case RELEASED:
      break;

    case TERMINATED: {
      if (_parentProcessID == ProcessManager::UpanixKernelProcessID()) {
        Release();
      }
    }
    break;

    case WAIT_SLEEP: {
      if(TscClock::instance().rdtsc() >= _stateInfo.sleepTsc()
         || _processID == ProcessorManager::instance().getCurrentProcessor().scheduleRunnerPid())
      {
        _stateInfo.sleepTsc(0);
        _stateInfo.setError(ProcessStateInfo::NO_ERROR);
        setStatus(RUN);
      } else if (interruptedBySignal) {
        _stateInfo.sleepTsc(_stateInfo.sleepTsc() - TscClock::instance().rdtsc());
        _stateInfo.setError(ProcessStateInfo::INTERRUPTED);
        setStatus(RUN);
      }
    }
    break ;

    case WAIT_INT: {
      if (WakeupProcessOnInterrupt()) {
        setStatus(RUN);
      }
    }
    break;

    case WAIT_INT_WITH_TIMEOUT: {
      if (WakeupProcessOnInterrupt()) {
        setStatus(RUN);
      } else {
        if (TscClock::instance().rdtsc() >= _stateInfo.sleepTsc()) {
          _stateInfo.sleepTsc(0);
          setStatus(RUN);
        }
      }
    }
    break;

    case WAIT_EVENT: {
      if(_stateInfo.IsEventCompleted()) {
        setStatus(RUN);
      }
    }
    break;

    case WAIT_IO_DESCRIPTORS: {
      const auto& result = iodTable().selectCheck(_stateInfo.GetIODescriptors());
      if (!result.empty()) {
        _stateInfo.SetIODescriptors(result);
        _stateInfo.setError(ProcessStateInfo::NO_ERROR);
        setStatus(RUN);
      } else {
        if (_stateInfo.sleepTsc() && TscClock::instance().rdtsc() >= _stateInfo.sleepTsc()) {
          _stateInfo.sleepTsc(0);
          _stateInfo.setError(ProcessStateInfo::TIMEOUT);
          setStatus(RUN);
        } else if (interruptedBySignal) {
          _stateInfo.sleepTsc(0);
          _stateInfo.setError(ProcessStateInfo::INTERRUPTED);
          setStatus(RUN);
        }
      }
    }
    break;

    case WAIT_TERMINAL_IO: {
      const auto& waitInfo = _stateInfo.GetTerminalIOWaitInfo();
      const auto& terminalDevice = FSDeviceManager::Instance().getTerminalDevice(waitInfo._path);
      if (terminalDevice.isEmpty()) {
        _stateInfo.sleepTsc(0);
        _stateInfo.setError(ProcessStateInfo::NO_ERROR);
        setStatus(RUN);
      } else if (terminalDevice->isReady(waitInfo._waitType)) {
        _stateInfo.sleepTsc(0);
        _stateInfo.setError(ProcessStateInfo::NO_ERROR);
        setStatus(RUN);
      } else if (_stateInfo.sleepTsc() && TscClock::instance().rdtsc() >= _stateInfo.sleepTsc()) {
        _stateInfo.sleepTsc(0);
        _stateInfo.setError(ProcessStateInfo::TIMEOUT);
        setStatus(RUN);
      } else if (interruptedBySignal) {
        _stateInfo.sleepTsc(0);
        _stateInfo.setError(ProcessStateInfo::INTERRUPTED);
        setStatus(RUN);
      }
    }
    break;

    case WAIT_CHILD: {
      _stateInfo.setError(ProcessStateInfo::NO_ERROR);
      if(_stateInfo.WaitChildProcId() < 0) {
        _stateInfo.WaitChildProcId(NO_PROCESS_ID);
        setStatus(RUN);
      } else {
        if (_stateInfo.WaitChildProcId() == 0) {
          if (childProcessIDs().empty()) {
            _stateInfo.WaitChildProcId(-1);
            _stateInfo.setError(ProcessStateInfo::OTHER);
            setStatus(RUN);
          } else {
            for(auto pid : childProcessIDs()) {
              ProcessManager::Instance().GetSchedulableProcess(pid).ifPresent([&](upan::shared_ptr<SchedulableProcess>& childProcess) {
                if (childProcess->status() == TERMINATED && childProcess->parentProcessID() == mainThreadID()) {
                  _stateInfo.WaitChildProcId(childProcess->processID());
                  removeChildProcessID(childProcess->processID());
                  childProcess->Release();
                  setStatus(RUN);
                }
              });
              if (_status.get() == RUN) {
                break;
              }
            }
          }
        } else {
          auto childProcess = ProcessManager::Instance().GetSchedulableProcess(_stateInfo.WaitChildProcId());
          if (childProcess.isEmpty() || childProcess->parentProcessID() != mainThreadID()) {
            removeChildProcessID(_stateInfo.WaitChildProcId());
            _stateInfo.WaitChildProcId(-1);
            _stateInfo.setError(ProcessStateInfo::OTHER);
            setStatus(RUN);
          } else if (childProcess->status() == TERMINATED &&
                     childProcess->parentProcessID() == mainThreadID()) {
            _stateInfo.setChildExitStatus(childProcess->stateInfo().getExitStatus());
            childProcess->Release();
            removeChildProcessID(_stateInfo.WaitChildProcId());
            setStatus(RUN);
          }
        }

        if (_status.get() != RUN && interruptedBySignal) {
          _stateInfo.WaitChildProcId(-1);
          _stateInfo.setError(ProcessStateInfo::INTERRUPTED);
          setStatus(RUN);
        }
      }
    }
    break;

    case WAIT_LOCK: {
      if(_stateInfo.IsWaitOnLockCompleted()) {
        setStatus(RUN);
      }
    }
    break;

    case WAIT_QUEUE: {
      IrqLockGuard guard(ProcessManager::Instance().getWaitQueueMutex());
      auto& q = ProcessManager::Instance().getWaitQueue(_stateInfo.WaitQueueSpaceId(), _stateInfo.WaitQueueId());
      auto item = upan::find(q.begin(), q.end(), _processID);
      if (item == q.end()) {
        _stateInfo.WaitQueueId(0);
        _stateInfo.WaitQueueSpaceId(NO_PROCESS_ID);
        _stateInfo.setError(ProcessStateInfo::NO_ERROR);
        setStatus(RUN);
      } else {
        if (_stateInfo.sleepTsc() && TscClock::instance().rdtsc() >= _stateInfo.sleepTsc()) {
          q.erase(item);
          _stateInfo.sleepTsc(0);
          _stateInfo.setError(ProcessStateInfo::TIMEOUT);
          setStatus(RUN);
        } else if (interruptedBySignal) {
          q.erase(item);
          _stateInfo.sleepTsc(0);
          _stateInfo.setError(ProcessStateInfo::INTERRUPTED);
          setStatus(RUN);
        } else if (_stateInfo.rwLockWakeupTsc() && TscClock::instance().rdtsc() >= _stateInfo.rwLockWakeupTsc()) {
          q.erase(item);
          _stateInfo.sleepTsc(0);
          _stateInfo.rwLockWakeupTsc(0);
          _stateInfo.WaitQueueId(0);
          _stateInfo.WaitQueueSpaceId(NO_PROCESS_ID);
          _stateInfo.setError(ProcessStateInfo::NO_ERROR);
          setStatus(RUN);
        }
      }
    }
    break;

    case WAIT_KERNEL_SERVICE:
    case WAIT_KERNEL_SERVICE_FORK: {
      if(_stateInfo.IsKernelServiceComplete()) {
        _stateInfo.KernelServiceComplete(false);
        _stateInfo.setForkReady(false);
        setStatus(RUN);
      }
    }
    break;

    case STOPPED:
    case RUN:
      break;
  }
}

void SchedulableProcess::applyDefaultSignalAction(const Signal& signal) {
  switch(signal.defaultActionType()) {
    case Signal::SA_TERMINATE: {
      if (isCoreProcess()) {
        KLog::warn("Can't terminate core process: %s (%d)", _name.c_str(), _processID);
      } else {
        _stateInfo.setExitStatusSignaled(signal.signo());
        setStatus(TERMINATED);
      }
    }
    break;

    case Signal::SA_IGNORE:
      syslog(LOG_INFO, "Ignoring signal %d sent to process: %d", signal.signo(), _processID);
      break;

    case Signal::SA_STOP:
      _stateInfo.setExitStatusStopped(signal.signo());
      setStatus(STOPPED);
      break;

    case Signal::SA_CONTINUE:
      _stateInfo.setExitStatusContinued();
      setStatus(RUN);
      break;
  }
}

void SchedulableProcess::deliverPendingSignal() {
  if (_status.get() == TERMINATED || _status.get() == RELEASED) {
    return;
  }

  auto signalOpt = getSignal();
  if (signalOpt.isEmpty()) {
    return;
  }
  const auto& signal = signalOpt.value();

  if (signal.isMaskable()) {
    auto sigMask = signalMask();
    if (!sigismember(&sigMask, signal.signo())) {
      auto handlerOpt = getSignalAction(signal.signo());
      if (handlerOpt.isEmpty() || isdefaultaction(&handlerOpt.value())) {
        applyDefaultSignalAction(signal);
      } else {
        auto& handler = handlerOpt.value();
        if (isignoreaction(&handler) || (_status.get() == STOPPED && signal.signo() != SIGCONT)) {
          return;
        }

        try {
          setupSignalStackFrame(handler, signal);
          addSigMask(handler.sa_mask, signal.signo());
          setStatus(RUN);
        } catch (upan::exception& e) {
          KLog::critical("Signal delivery failed for process: %d. Reason: %s", _processID, e.ErrorMsg().c_str());
          _stateInfo.setExitStatusNormal(-1);
          setStatus(TERMINATED);
        }
      }
    }
  } else {
    applyDefaultSignalAction(signal);
  }
}

void SchedulableProcess::releaseLocks() {
  dmm().releaseLocks(_processID);
  pageAllocMutex().ifPresent([this](upan::mutex& m) { m.release(_processID); });
}

void SchedulableProcess::getRUsage(RUSAGE_ID who, struct rusage& ru) {
  if (who == RUSAGE_SELF) {
    ru = processStat().rusage();
  } else if (who == RUSAGE_CHILDREN) {
    ru = processStat().childrenRUsage();
  } else {
    throw upan::exception(XLOC, "invalid rusage id: %d", who);
  }
}
