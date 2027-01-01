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
#include <mutex.h>
#include <list.h>

class ProcessGroup
{
  public:
    explicit ProcessGroup(bool isFGProcessGroup);
    ~ProcessGroup() = default;

    int id() const { return _id; }
    bool isFGProcess(pid_t processId) const;
    bool isFGProcessGroup() const;

    void addToFGProcessList(pid_t processId);
    void removeFromFGProcessList(pid_t processId);
    bool isOnFGProcessList(pid_t processId);
    void switchToFGGroup();
    int getFGProcessID() const;

  private:
    int               _id;
    upan::list<pid_t> _fgProcessList;
    upan::mutex       _fgPrrocessListMutex;

    static upan::atomic::integral<int> _idSeq;
    static upan::atomic::integral<pid_t> _fgProcessGroupId;
};

