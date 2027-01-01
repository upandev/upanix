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
#include <ProcessGroup.h>
#include <ProcessManager.h>

upan::atomic::integral<int> ProcessGroup::_idSeq(0);
upan::atomic::integral<int> ProcessGroup::_fgProcessGroupId(0);

ProcessGroup::ProcessGroup(bool isFGProcessGroup) : _id(_idSeq.inc()) {
  if(isFGProcessGroup) {
    _fgProcessGroupId.set(_id);
  }
}

void ProcessGroup::addToFGProcessList(pid_t processId) {
  upan::mutex_guard g(_fgPrrocessListMutex);
  _fgProcessList.push_front(processId);
}

bool ProcessGroup::isOnFGProcessList(pid_t processId) {
  upan::mutex_guard g(_fgPrrocessListMutex);
  auto i = upan::find_if( _fgProcessList.begin(), _fgProcessList.end(), [processId](int i){ return i == processId; });
  return i != _fgProcessList.end();
}

void ProcessGroup::removeFromFGProcessList(pid_t processId) {
  upan::mutex_guard g(_fgPrrocessListMutex);
  _fgProcessList.erase(processId);
}

void ProcessGroup::switchToFGGroup() {
  _fgProcessGroupId.set(_id);
}

bool ProcessGroup::isFGProcessGroup() const {
	return _fgProcessGroupId.get() == _id;
}

int ProcessGroup::getFGProcessID() const {
  upan::mutex_guard g(_fgPrrocessListMutex);
  if(_fgProcessList.empty()) {
    return NO_PROCESS_ID;
  }
  return *_fgProcessList.begin();
}

bool ProcessGroup::isFGProcess(pid_t processId) const {
  auto fgProcessId = getFGProcessID();
  return fgProcessId == processId && fgProcessId != NO_PROCESS_ID;
}