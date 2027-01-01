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
#include <AutonomousProcess.h>

class Thread : public SchedulableProcess {
public:
  Thread(const upan::shared_ptr<AutonomousProcess>& parent, bool joinable);

  bool isThread() const override { return true; }
  void Destroy() override;
  void Cleanup() override;
  bool isJoinable() const { return _joinable; }

  IODescriptorTable& iodTable() override {
    return _parent->iodTable();
  }

  upan::shared_ptr<AutonomousProcess> threadParent() {
    return _parent;
  }

  upan::option<RootFrame&> getGuiFrame() override {
    return _parent->getGuiFrame();
  }

  void initGuiFrame() override {
    _parent->initGuiFrame();
  }

  void dispatchKeyboardData(const upanui::KeyboardData& data) override {
    _parent->dispatchKeyboardData(data);
  }

  void dispatchMouseData(const upanui::MouseData& mouseData) override {
    _parent->dispatchMouseData(mouseData);
  }

  UIType getUIType() override {
    return _parent->getUIType();
  }

  void setupAsTtyProcess() override {
    _parent->setupAsTtyProcess();
  }

  void setupAsRedirectTtyProcess() override {
    _parent->setupAsRedirectTtyProcess();
  }

  void setupAsGuiProcess(int fdList[]) override {
    return _parent->setupAsGuiProcess(fdList);
  }

  bool isGuiBase() const override {
    return _parent->isGuiBase();
  }

  void setGuiBase(bool v) override {
    _parent->setGuiBase(v);
  }

  uint64_t* pml4Table() const override {
    return _parent->pml4Table();
  }

  MouseCursorType mouseCursorType() const override {
    return _parent->mouseCursorType();
  }

  void setMouseCursorType(MouseCursorType type) override {
    _parent->setMouseCursorType(type);
  }

  void setSignalAction(SIGNAL signo, const struct sigaction* newact, struct sigaction* oldact) override {
    _parent->setSignalAction(signo, newact, oldact);
  }

  upan::option<struct sigaction> getSignalAction(SIGNAL signo) override {
    return _parent->getSignalAction(signo);
  }

  int mainThreadID() const override { return _parent->mainThreadID(); }

  void setSID() override {
    _parent->setSID();
  }

  upan::shared_ptr<FSTerminalDevice> controllingTerminal() override {
    return _parent->controllingTerminal();
  }

  upan::shared_ptr<FSTerminalDevice> ownerControllingTerminal() override {
    return _parent->ownerControllingTerminal();
  }

  void setControllingTerminal(upan::shared_ptr<FSTerminalDevice> terminalDevice) override {
    _parent->setControllingTerminal(terminalDevice);
  }

  time_t setAlarm(uint32_t seconds) override {
    return _parent->setAlarm(seconds);
  }

  bool hasAlarmExpired() override {
    return _parent->hasAlarmExpired();
  }

  TLSBlockAllocator& tlsBlockAllocator() override {
    return _parent->tlsBlockAllocator();
  }

  upan::shared_ptr<ProcessGroup> getProcessGroup() const override {
    return _parent->getProcessGroup();
  }
  void setProcessGroup(const upan::shared_ptr<ProcessGroup>& processGroup) override {
    _parent->setProcessGroup(processGroup);
  }

  void onWaitChild(SchedulableProcess& waitingProcess) override { _parent->onWaitChild(waitingProcess); }
  bool hasChildProcess() const override { return _parent->hasChildProcess(); }
  void addChildProcessID(int pid) override { _parent->addChildProcessID(pid); }
  void removeChildProcessID(int pid) override { _parent->removeChildProcessID(pid); }

protected:
  upan::shared_ptr<AutonomousProcess> _parent;
  bool _joinable;


};