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

#include <Thread.h>

class UserProcess;

class UserThread : public Thread {
public:
  UserThread(const upan::shared_ptr<AutonomousProcess>& parent, uintptr_t threadCaller, uintptr_t entryAddress, void* arg, bool joinable);

  bool isKernelProcess() const override {
    return false;
  }

  void onLoad() override;

  void MapDLLPagesToProcess(uint32_t noOfPagesForDLL, const upan::string& dllName) override {
    return _parent->MapDLLPagesToProcess(noOfPagesForDLL, dllName);
  }

  const ELFInfo& getELFInfo() const override {
    return _parent->getELFInfo();
  }

  upan::option<DLLInfo&> getDLLInfo(const upan::string& dllName) override {
    return _parent->getDLLInfo(dllName);
  }
  upan::option<DLLInfo&> getDLLInfo(int id) override {
    return _parent->getDLLInfo(id);
  }

  DMM& dmm() const override {
    return _parent->dmm();
  }

  upan::option<upan::mutex&> pageAllocMutex() override {
    return _parent->pageAllocMutex();
  }

  upan::option<upan::mutex&> dllMutex() override {
    return _parent->dllMutex();
  }

private:
  void DeallocateResources() override;
  void setupSignalStackFrame(const struct sigaction& action, const Signal& signal) override;

private:
  uint64_t _stackPDAddress;
};
