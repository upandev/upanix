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
# include <KernelService.h>
# include <DMM.h>
# include <UserManager.h>
# include <GenericUtil.h>
# include <MemManager.h>
# include <file_util.h>
# include <SystemUtil.h>

KernelService::ProcessExec::ProcessExec(const upan::string& szFile, const char** argv, const char** envp) : _szFile(szFile) {
  if (argv) {
    for(int i = 0; argv[i]; ++i) {
      _argv.push_back(argv[i]);
    }
  }

  if (envp) {
    for(int i = 0; envp[i]; ++i) {
      _envp.push_back(envp[i]);
    }
  }
}

void KernelService::ProcessExec::Execute() {
  auto srcPAS = ProcessManager::Instance().GetSchedulableProcess(GetRequestProcessID());
  if (srcPAS.isEmpty()) {
    syslog(LOG_ERR, "ProcessExec: Process %d not found", GetRequestProcessID());
    _newPid = -1;
    return;
  }
  auto& curProc = ProcessManager::Instance().GetCurrentProcess();

  const int curDriveId = curProc.driveID();
  const FileNodeRef curPwd = curProc.pwd();

  curProc.setDriveID(srcPAS->driveID());
  curProc.pwd(srcPAS->pwd());

  _newPid = ProcessManager::Instance().Create(_szFile.c_str(), GetRequestProcessID(), true, DERIVE_FROM_PARENT, _argv, _envp);

  curProc.setDriveID(curDriveId);
  curProc.pwd(curPwd);
}

void KernelService::ProcessFork::Execute() {
  auto& curProc = ProcessManager::Instance().GetCurrentProcess();

  const int curDriveId = curProc.driveID();
  const FileNodeRef curPwd = curProc.pwd();

  auto forkingParent = ProcessManager::Instance().GetSchedulableProcess(getParentPid());
  if (forkingParent.isEmpty()) {
    _newPid = -1;
    syslog(LOG_ERR, "Forking Process %d not found", getParentPid());
    return;
  }

  auto mainParent = ProcessManager::Instance().GetThreadParentProcess(getParentPid()).cast<UserProcess>();
  if (mainParent.isEmpty()) {
    _newPid = -1;
    syslog(LOG_ERR, "Forking Process %d is not a user-process - can't fork", getParentPid());
    return;
  }

  curProc.setDriveID(forkingParent->driveID());
  curProc.pwd(forkingParent->pwd());

  while(!forkingParent->stateInfo().isForkReady()) {
    if (forkingParent->status() == PROCESS_STATUS::TERMINATED || forkingParent->status() == PROCESS_STATUS::RELEASED) {
      _newPid = -1;
      syslog(LOG_ERR, "Forking Process %d is terminated", getParentPid());
      curProc.setDriveID(curDriveId);
      curProc.pwd(curPwd);
      return;
    }
  }
  _newPid = ProcessManager::Instance().Fork(mainParent, forkingParent);

  curProc.setDriveID(curDriveId);
  curProc.pwd(curPwd);
}

void KernelService::ThreadExec::Execute() {
  _threadID = ProcessManager::Instance().CreateThreadTask(GetRequestProcessID(), _threadCaller,
                                                          _entryAddress, _arg,
                                                          _joinable);
}

void KernelService::ProcessGUIFramebufferAllocate::Execute() {
  _userProcess.allocateGUIFramebuffer();
}

void KernelService::SystemReboot::Execute() {
  SystemUtil_Reboot();
}

int KernelService::RequestProcessExec(const upan::string& fileName, const char** argv, const char** envp) {
  upan::string fullPath = fileName;
  if (fileName.find('/') < 0) {
    const auto& r = upan::file_path::resolve(fileName, PATH_ENV, BIN_PATH);
    if (r.isEmpty()) {
      throw upan::exception(XLOC, "Executable file not found: %s", fileName.c_str());
    }
    fullPath = r.value();
	}
	
	auto pRequest = new KernelService::ProcessExec(fullPath, argv, envp);

	AddRequest(pRequest) ;
  ProcessManager::Instance().WaitOnKernelService();

	int iNewProcId = pRequest->getNewPid() ;

	delete pRequest ;

	return iNewProcId ;
}

int KernelService::RequestFork() {
  const auto parentPid = ProcessManager::Instance().GetCurProcId();
  auto pRequest = new KernelService::ProcessFork(parentPid);
  AddRequest(pRequest);

  ProcessManager::Instance().WaitOnKernelServiceFork();

  // The fork path must ensure that the child does not reference any kernel resources
  // belonging to the parent, especially the process pointer, to avoid treating parent
  // resources as if they belonged to the child.

  if (ProcessManager::Instance().GetCurProcId() == parentPid) {
    auto newPid = pRequest->getNewPid();
    delete pRequest;
    return newPid;
  } else {
    return 0;
  }
}

int KernelService::RequestThreadExec(uintptr_t threadCaller, uintptr_t entryAddresss, void* arg, bool joinable) {
  auto pRequest = new KernelService::ThreadExec(threadCaller, entryAddresss, arg, joinable);

  AddRequest(pRequest) ;
  ProcessManager::Instance().WaitOnKernelService();

  int threadID = pRequest->GetThreadID();
  delete pRequest;
  return threadID;
}

void KernelService::RequestProcessGUIFramebufferAllocate(UserProcess& userProcess) {
  auto request = new KernelService::ProcessGUIFramebufferAllocate(userProcess);
  AddRequest(request);
  ProcessManager::Instance().WaitOnKernelService();
  delete request;
}

void KernelService::RequestSystemReboot() {
  AddRequest(new KernelService::SystemReboot());
}

void KernelService::AddRequest(Request* pRequest)
{
  upan::mutex_guard g(m_mutexQRequest);
	m_qRequest.push_back(pRequest) ;
}

KernelService::Request* KernelService::GetRequest()
{
  upan::mutex_guard g(m_mutexQRequest);

	Request* pRequest = NULL;
  if(!m_qRequest.empty())
  {
    pRequest = m_qRequest.front();
    m_qRequest.pop_front();
  }

	return pRequest ;
}

[[noreturn]] void KernelService::Server(KernelService* pService)
{
  while(true)
	{
		Request* request = pService->GetRequest() ;
		if(!request) {
			ProcessManager::Instance().Sleep(10000) ;
			continue ;
		}

		auto& process = ProcessManager::Instance().GetCurrentProcess();
		auto ksProcessGroup = process.getProcessGroup();
    auto requestProcess = ProcessManager::Instance().GetSchedulableProcess(request->GetRequestProcessID());
    if (requestProcess.isEmpty()) {
      syslog(LOG_ERR, "KernelService: Request-Process %d not found", request->GetRequestProcessID());
      delete request;
      continue;
    }

    process.setProcessGroup(requestProcess->getProcessGroup());
    request->Execute() ;
    process.setProcessGroup(ksProcessGroup);
    requestProcess->stateInfo().KernelServiceComplete(true);
	}
}

int KernelService::Spawn() {
	static const char* szKS = "kers-" ;
	static int iID = 0 ;

  upan::string szName(szKS);
  szName += upan::string::to_string(iID);
	++iID;

	upan::vector<uintptr_t> params;
	params.push_back((uintptr_t)this);
	int pid = ProcessManager::Instance().CreateKernelProcess(szName, (uintptr_t) &(KernelService::Server),
                                                          ProcessManager::GetCurrentProcessID(), false, true, params);
	if(pid < 0) {
		throw upan::exception(XLOC, "Failed to create Kernel Service Process %s", szName.c_str()) ;
	}

	return pid;
}
