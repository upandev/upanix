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

#include <AutonomousProcess.h>
#include <Thread.h>
#include <StreamBufferDescriptor.h>
#include <ProcessManager.h>
#include <GraphicsVideo.h>
#include <FSDeviceManager.h>
#include <TscClock.h>
#include <ProcessorManager.h>
#include <IrqLockGuard.h>

AutonomousProcess::AutonomousProcess(const upan::string& name, int parentID, bool forkChild, bool isFGProcess)
  : SchedulableProcess(name, parentID), _nextThreadIt(_threadSchedulerList.begin()),
    _uiType(Process::UIType::NA), _uiKeyboardEventStreamFD(nullptr), _uiMouseEventStreamFD(nullptr),
    _isGuiBase(false), _mouseCursorType(MOUSECURSOR_NORMAL), _iodTable(_processID),
    _alarmExpiry(0), _curScheduledThread(nullptr), _processGroup(nullptr) {

  auto parentProcess = ProcessManager::Instance().GetSchedulableProcess(parentID);

  if(parentProcess.isEmpty()) {
    _processGroup.reset(new ProcessGroup(isFGProcess));
  } else {
    _processGroup = parentProcess->getProcessGroup();
  }

  if(isFGProcess) {
    _processGroup->addToFGProcessList(_processID);
  }

  ProcessManager::Instance().GetProcess(parentID).orThrow(
          XLOC, "failed to create process as parent process not found")->iodTable().initChildIODTable(_iodTable, forkChild);
}

upan::shared_ptr<SchedulableProcess> AutonomousProcess::forSchedule(upan::shared_ptr<SchedulableProcess>& self) {
  if (_status.get() == TERMINATED || _status.get() == RELEASED || _status.get() == STOPPED) {
    _curScheduledThread = {};
    return self;
  }

  //no context switch if status == WAIT_KERNEL_SERVICE_FORK
  if (!_curScheduledThread.isEmpty()) {
    if (_curScheduledThread->status() == WAIT_KERNEL_SERVICE_FORK) {
      return _curScheduledThread;
    }
  } else {
    if (_status.get() == WAIT_KERNEL_SERVICE_FORK) {
      return self;
    }
  }

  IrqLockGuard g(_threadSchedulerMutex);
  if (_nextThreadIt == _threadSchedulerList.end()) {
    _nextThreadIt = _threadSchedulerList.begin();
    _curScheduledThread = {};
    return self;
  }

  while (_nextThreadIt != _threadSchedulerList.end()) {
    auto curThreadIt = _nextThreadIt++;
    auto thread = *curThreadIt;

    if (thread->status() == RELEASED || thread->status() == TERMINATED) {
      if (!thread.cast<Thread>()->isJoinable() || thread->status() == RELEASED) {
        _threadSchedulerList.erase(curThreadIt);
        ProcessManager::Instance().RemoveFromProcessMap(thread->processID());
        ProcessorManager::instance().getCurrentProcessor().queueForCleanup(thread);
      }
    } else {
      _curScheduledThread = thread;
      return thread;
    }
  }

  _curScheduledThread = {};
  return self;
}

void AutonomousProcess::addToThreadScheduler(upan::shared_ptr<SchedulableProcess>& thread) {
  IrqLockGuard g(_threadSchedulerMutex);
  _threadSchedulerList.push_back(thread);
  thread->setStatus(RUN);
}

// 1. KernelProcess can have child processes of type either KernelProcess or UserProcess or KernelThread
// 2. UserProcess can have a child UserProcess or UserThread
// 3. If a parent process (Kernel or User) is terminated then
//   a. all terminated child processes are released and all non-terminated child processes are redirected to the parent of the current process
//   b. all child threads are destroyed and released
void AutonomousProcess::Destroy() {
  try {
    if (_isDestroyed) return;
    _isDestroyed = true;
    captureTime(ProcessStat::CaptureMode::NA);

    DestroyThreads();

    // child processes of this process (if any) will be redirected to the parent of the current process
    auto parentProcess = ProcessManager::Instance().GetSchedulableProcess(_parentProcessID);
    parentProcess.ifPresent([this](upan::shared_ptr<SchedulableProcess>& p) { p->processStat().addChildRUsage(_processStat.childrenRUsage()); });

    {
      IrqLockGuard g(_childProcessIDsMutex);
      for(auto pid : _childProcessIDs) {
        ProcessManager::Instance().GetSchedulableProcess(pid).ifPresent([&parentProcess](upan::shared_ptr<SchedulableProcess>& p) {
          if (p->status() == TERMINATED) {
            p->Release();
          } else {
            parentProcess.ifPresent([&p](upan::shared_ptr<SchedulableProcess>& pp) {
              p->setParentProcessID(pp->processID());
              pp->addChildProcessID(p->processID());
            });
          }
        });
      }
    }

    releaseLocks();

    if(_parentProcessID == NO_PROCESS_ID) {
      Release();
    } else {
      if (!parentProcess.isEmpty()) {
        auto signalHandler = parentProcess->getSignalAction(SIGCHLD);
        if (signalHandler.isEmpty() || isignoreaction(&signalHandler.value()) || isdefaultaction(&signalHandler.value())) {
          Release();
        } else {
          union sigval sigval {_processID };
          ProcessManager::Instance().SendSignal(_parentProcessID, SIGCHLD, &sigval);
          if (signalHandler.value().sa_flags & SA_NOCLDWAIT) {
            Release();
          }
        }
      }
    }
  } catch (const upan::exception& e) {
    syslog(LOG_ERR, "process %d destroy failed: %s", _processID, e.ErrorMsg().c_str());
  } catch (...) {
    syslog(LOG_ERR, "unknown error while destroying process: %d", _processID);
  }
}

void AutonomousProcess::Cleanup() {
  try {
    // Deallocate Resources
    Deallocate();

    // Release From Process Group
    getProcessGroup()->removeFromFGProcessList(_processID);

    if (!ownerControllingTerminal().isEmpty()) {
      FSDeviceManager::Instance().removeDevice(ownerControllingTerminal()->path());
    }
  } catch (const upan::exception& e) {
    syslog(LOG_ERR, "process %d cleanup failed: %s", _processID, e.ErrorMsg().c_str());
  } catch (...) {
    syslog(LOG_ERR, "unknown error while cleaning up process: %d", _processID);
  }
}

void AutonomousProcess::DestroyThreads() {
  IrqLockGuard g(_threadSchedulerMutex);
  // child threads should be destroyed
  // threads must be destroyed before dealing with child processes because
  // child processes if any of a thread will be redirected to current process (main thread)
  for(auto t : _threadSchedulerList) {
    if (t->status() != TERMINATED && t->status() != RELEASED) {
      t->stateInfo().setExitStatusNormal(0);
      t->Destroy();
    }
    t->Release();
    ProcessManager::Instance().RemoveFromProcessMap(t->processID());
    ProcessorManager::instance().getCurrentProcessor().queueForCleanup(t);
  }
  _threadSchedulerList.clear();
}

void AutonomousProcess::sendKeyboardDataToControllingTerminal(const upanui::KeyboardData& data) {
  const auto ch = (uint8_t)upanui::KeyboardMapper::Instance().resolveKey(data);
  if (ch == Keyboard_CTRL_C) {
    kill(_processID, SIGINT);
  } else if (ch != Keyboard_NA_CHAR) {
    iodTable().get(IODescriptorTable::TERMINAL_MASTER)->write((void*)&ch, 1);
  }
}

void AutonomousProcess::dispatchKeyboardData(const upanui::KeyboardData& data) {
  switch (_uiType) {
    case Process::REDIRECT_TTY:
    case Process::TTY:
      sendKeyboardDataToControllingTerminal(data);
      break;

    case Process::GUI: {
      if (ownerControllingTerminal().isEmpty()) {
        const auto ch = (uint8_t) upanui::KeyboardMapper::Instance().resolveKey(data);
        if (ch == Keyboard_CTRL_C) {
          kill(_processID, SIGINT);
        } else {
          _uiKeyboardEventStreamFD->write((void*) &data, sizeof(upanui::KeyboardData));
        }
      } else {
        sendKeyboardDataToControllingTerminal(data);
      }
    }
    break;

    case Process::NA:
      break;
  }
}

void AutonomousProcess::dispatchMouseData(const upanui::MouseData& mouseData) {
  if (_uiType == Process::GUI) {
    _uiMouseEventStreamFD->write((void*)&mouseData, sizeof(upanui::MouseData));
  }
}

void AutonomousProcess::setupAsTtyProcess() {
  if (_uiType != Process::UIType::NA) {
    throw upan::exception(XLOC, "Process %d is already initialized with UIType %d", _processID, _uiType);
  }
  iodTable().setupStreamedStdio();
  _uiType = Process::UIType::TTY;
}

void AutonomousProcess::setupAsRedirectTtyProcess() {
  if (_uiType != Process::UIType::NA) {
    throw upan::exception(XLOC, "Process %d is already initialized with UIType %d", _processID, _uiType);
  }
  _uiType = Process::UIType::REDIRECT_TTY;
}

void AutonomousProcess::setupAsGuiProcess(int fdList[]) {
  if (_uiType != Process::UIType::NA) {
    throw upan::exception(XLOC, "Process %d is already initialized with UIType %d", _processID, _uiType);
  }

  _uiType = Process::UIType::GUI;
  _uiKeyboardEventStreamFD = iodTable().allocate([&](int fd) {
    return new StreamBufferDescriptor(_processID, fd, 4096, O_NONBLOCK | O_RDWR);
  });

  _uiMouseEventStreamFD = iodTable().allocate([&](int fd) {
    return new StreamBufferDescriptor(_processID, fd, 4096, O_NONBLOCK | O_RDWR);
  });

  fdList[0] = _uiKeyboardEventStreamFD->id();
  fdList[1] = _uiMouseEventStreamFD->id();
}

void AutonomousProcess::setGuiBase(bool val) {
  if (getGuiFrame().isEmpty()) {
    throw upan::exception(XLOC, "can not set non-GUI process as GUI base");
  }

  if (_isGuiBase == val) {
    return;
  }

  _isGuiBase = val;
  if (_isGuiBase) {
    GraphicsVideo::Instance().addGuiBase(_processID);
  } else {
    GraphicsVideo::Instance().removeGuiBase(_processID);
  }
  getGuiFrame().value().touch();
}

//this is always called via ProcessManager::SetSignalAction - which locks context switch to protect the action map access across context switches
void AutonomousProcess::setSignalAction(SIGNAL signo, const struct sigaction* newact, struct sigaction* oldact) {
  IrqLockGuard g(_signalHandlerMutex);
  const Signal signal(signo);
  if (!signal.isMaskable()) {
    if (newact && isignoreaction(newact)) {
      throw upan::exception(XLOC, "can't register signal handler for non-maskable signal: %d", signo);
    }
  }

  if (newact) {
    if ((newact->sa_flags & SA_SIGINFO) && !(uint64_t) newact->sa_sigaction) {
      throw upan::exception(XLOC, "sa_sigaction must be set for if SA_SIGINFO flag is set for signal: %d", signo);
    }
    if (!(uint64_t) newact->sa_sigaction && !(uint64_t) newact->sa_handler) {
      throw upan::exception(XLOC, "sa_handler must be set for signal: %d", signo);
    }
  }
  auto i = _signalHandler.find(signo);
  if (i != _signalHandler.end()) {
    if (oldact) {
      *oldact = i->second;
    }

    if (!newact) {
      _signalHandler.erase(i);
    } else {
      i->second = *newact;
    }
  } else {
    if (oldact) {
      oldact->sa_flags = 0;
      oldact->sa_handler = nullptr;
      sigemptyset(&oldact->sa_mask);
    }

    if (newact) {
      _signalHandler.insert(SIGNAL_ACTION_MAP::value_type(signo, *newact));
    }
  }
}

upan::option<struct sigaction> AutonomousProcess::getSignalAction(SIGNAL signo) {
  IrqLockGuard g(_signalHandlerMutex);
  auto i = _signalHandler.find(signo);
  if (i == _signalHandler.end()) {
    return upan::option<struct sigaction>::empty();
  }
  return upan::option<struct sigaction>(i->second);
}

void AutonomousProcess::setSID() {
  {
    upan::mutex_guard g(_processGroupMutex);
    if (!_processGroup.isEmpty()) {
      auto isFGProcess = _processGroup->isOnFGProcessList(_processID);
      auto isFGProcessGroup = _processGroup->isFGProcessGroup();

      if (isFGProcess) {
        _processGroup->removeFromFGProcessList(_processID);
      }

      _processGroup.reset(new ProcessGroup(isFGProcessGroup));
      if (isFGProcess) {
        _processGroup->addToFGProcessList(_processID);
      }
    }
  }

  if (!_terminalDevice.isEmpty()) {
    FSDeviceManager::Instance().removeDevice(_terminalDevice->path());
    _terminalDevice.reset(nullptr);
  }
}

upan::shared_ptr<FSTerminalDevice> AutonomousProcess::controllingTerminal() {
  if (_terminalDevice.isEmpty()) {
    auto parentProcess =  ProcessManager::Instance().GetProcess(_parentProcessID);
    if (parentProcess.isEmpty()) {
      return {};
    }
    return parentProcess->controllingTerminal();
  }
  return _terminalDevice;
}

time_t AutonomousProcess::setAlarm(uint32_t seconds) {
  IrqLockGuard g(_alarmMutex);
  const time_t r = _alarmExpiry ? TscClock::instance().duration(_alarmExpiry) / 1000000 : 0;
  if (seconds) {
    _alarmExpiry = TscClock::instance().rdtsc(seconds * 1000000ULL);
  } else {
    _alarmExpiry = 0;
  }
  return r;
}

bool AutonomousProcess::hasAlarmExpired() {
  IrqLockGuard g(_alarmMutex);
  if (_alarmExpiry && TscClock::instance().rdtsc() > _alarmExpiry) {
    _alarmExpiry = 0;
    return true;
  }
  return false;
}

upan::shared_ptr<ProcessGroup> AutonomousProcess::getProcessGroup() const {
  upan::mutex_guard g(_processGroupMutex);
  return _processGroup;
}

void AutonomousProcess::setProcessGroup(const upan::shared_ptr<ProcessGroup>& processGroup) {
  upan::mutex_guard g(_processGroupMutex);
  _processGroup = processGroup;
}

void AutonomousProcess::onWaitChild(SchedulableProcess& waitingProcess) {
  IrqLockGuard g(_childProcessIDsMutex);

  if (_childProcessIDs.empty()) {
    waitingProcess.stateInfo().WaitChildProcId(-1);
    waitingProcess.stateInfo().setError(ProcessStateInfo::OTHER);
    waitingProcess.setStatus(RUN);
  } else {
    for(auto pid : _childProcessIDs) {
      ProcessManager::Instance().GetSchedulableProcess(pid).ifPresent([&](upan::shared_ptr<SchedulableProcess>& childProcess) {
        if (childProcess->status() == TERMINATED && childProcess->parentProcessID() == mainThreadID()) {
          waitingProcess.stateInfo().WaitChildProcId(childProcess->processID());
          removeChildProcessID(childProcess->processID());
          childProcess->Release();
          waitingProcess.setStatus(RUN);
        }
      });
      if (waitingProcess.status() == RUN) {
        break;
      }
    }
  }
}

bool AutonomousProcess::hasChildProcess() const {
  IrqLockGuard g(_childProcessIDsMutex);
  return !_childProcessIDs.empty();
}

void AutonomousProcess::addChildProcessID(int pid) {
  IrqLockGuard g(_childProcessIDsMutex);
  _childProcessIDs.insert(pid);
}

void AutonomousProcess::removeChildProcessID(int pid) {
  IrqLockGuard g(_childProcessIDsMutex);
  _childProcessIDs.erase(pid);
}
