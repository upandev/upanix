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

#include <SchedulableProcess.h>

class Thread;

class AutonomousProcess : public SchedulableProcess {
public:
  AutonomousProcess(const upan::string& name, int parentID, bool forkChild, bool isFGProcess);

  upan::shared_ptr<SchedulableProcess> forSchedule(upan::shared_ptr<SchedulableProcess>& self) override;
  bool isThread() const override { return false; }

  void Destroy() override;
  void Cleanup() override;
  void DestroyThreads();
  void addToThreadScheduler(upan::shared_ptr<SchedulableProcess>& thread);
  void dispatchKeyboardData(const upanui::KeyboardData& data) override;
  void dispatchMouseData(const upanui::MouseData& mouseData) override;

  UIType getUIType() override {
    return _uiType;
  }

  void setupAsTtyProcess() override;
  void setupAsRedirectTtyProcess() override;
  void setupAsGuiProcess(int fdList[]) override;

  bool isGuiBase() const override {
    return _isGuiBase;
  }

  void setGuiBase(bool v) override;

  MouseCursorType mouseCursorType() const override { return _mouseCursorType; }
  void setMouseCursorType(MouseCursorType type) override { _mouseCursorType = type; }

  void setSignalAction(SIGNAL signo, const struct sigaction* newact, struct sigaction* oldact) override;
  upan::option<struct sigaction> getSignalAction(SIGNAL signo) override;

  IODescriptorTable& iodTable() override {
    return _iodTable;
  }

  upan::shared_ptr<ProcessGroup> getProcessGroup() const override;
  void setProcessGroup(const upan::shared_ptr<ProcessGroup>& processGroup) override;

  void setSID() override;
  upan::shared_ptr<FSTerminalDevice> controllingTerminal() override;
  upan::shared_ptr<FSTerminalDevice> ownerControllingTerminal() override {
    return _terminalDevice;
  }
  void setControllingTerminal(upan::shared_ptr<FSTerminalDevice> terminalDevice) override {
    _terminalDevice = terminalDevice;
  }

  time_t setAlarm(uint32_t seconds) override;
  bool hasAlarmExpired() override;

  void onWaitChild(SchedulableProcess& waitingProcess) override;
  bool hasChildProcess() const override;
  void addChildProcessID(int pid) override;
  void removeChildProcessID(int pid) override;

protected:
  void sendKeyboardDataToControllingTerminal(const upanui::KeyboardData& data);

private:
  typedef upan::list<upan::shared_ptr<SchedulableProcess>> ThreadSchedulerList;
  ThreadSchedulerList _threadSchedulerList;
  ThreadSchedulerList::iterator _nextThreadIt;
  UIType _uiType;
  IODescriptor::Ptr _uiKeyboardEventStreamFD;
  IODescriptor::Ptr _uiMouseEventStreamFD;
  bool _isGuiBase;
  MouseCursorType _mouseCursorType;
  upan::spinmutex _childProcessIDsMutex;
  ProcessIDs _childProcessIDs;

  typedef upan::map<SIGNAL, struct sigaction> SIGNAL_ACTION_MAP;
  SIGNAL_ACTION_MAP _signalHandler;
  upan::spinmutex _signalHandlerMutex;
  IODescriptorTable _iodTable;
  upan::shared_ptr<FSTerminalDevice> _terminalDevice;

  uint64_t _alarmExpiry;
  upan::spinmutex _alarmMutex;

  upan::shared_ptr<SchedulableProcess> _curScheduledThread;
  upan::spinmutex _threadSchedulerMutex;
  upan::shared_ptr<ProcessGroup> _processGroup;
  upan::mutex _processGroupMutex;
};