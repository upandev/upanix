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

#include <Apic.h>
#include <map.h>
#include <vector.h>
#include <Processor.h>

class ProcessorManager {
private:
  static ProcessorManager* _instance;
  explicit ProcessorManager(Apic& apic);
  ~ProcessorManager() = default;

public:
  typedef upan::map<uint32_t, Processor*> ProcessorMap;

  ProcessorManager(const ProcessorManager&)=delete;
  ProcessorManager& operator=(const ProcessorManager&)=delete;

  static bool isInitialized() { return _instance != nullptr; }
  static ProcessorManager& instance();

  Apic& apic() { return _apic; }
  void initAPs();
  void apMain();

  typedef enum {
    IPI_REQUEST_NA,
    IPI_REQUEST_TEST,
    IPI_REQUEST_FLUSH_TLB,
  } IPI_REQUEST_TYPE;

  void sendIPIRequest(IPI_REQUEST_TYPE requestType);
  IPI_REQUEST_TYPE getIPIRequestType() { return _ipiRequestType.get(); }

  const ProcessorMap& getProcessors() const { return _processors; }
  Processor& getProcessor(uint32_t id) const;
  Processor& getCurrentProcessor() const;
  int getCpuId() const;

private:
  Apic& _apic;
  ProcessorMap _processors;
  upan::vector<uintptr_t> _apGDTs;
  //use atomic set/get as the write and read of this variable is happing across different CPUs
  upan::atomic::integral<IPI_REQUEST_TYPE> _ipiRequestType;
  upan::spinmutex _ipiRequestMutex;
};