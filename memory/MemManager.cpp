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
#include <MemManager.h>
#include <ProcessManager.h>
#include <DMM.h>
#include <KernelService.h>
#include <MultiBoot.h>
#include <mutex.h>
#include <exception.h>
#include <stdlib.h>
#include <IrqLockGuard.h>
#include <ProcessorManager.h>

void MemManager::PageFaultHandler(TaskContext& taskContext) {
	uint64_t faultyAddress ;
  __asm__ __volatile__("movq %%cr2, %0" : "=rm"(faultyAddress) : ) ;

	if (iskernel()) {
    printf("\n Page Fault in Kernel! FIX THIS !!! @ %lx", faultyAddress);
    __asm__ __volatile__ ("HLT");
    while(true);
  }

  try {
    const int pid = ProcessManager::Instance().GetCurProcId();
    SchedulableProcess* raw = nullptr;
    {
      auto process = ProcessManager::Instance().GetSchedulableProcess(pid);
      if (process.isEmpty()) {
        printf("\n No active process found for pid: %d", pid);
        ProcessManager_Exit(0);
      }
      raw = process.get();
    }

    if (raw && !raw->handlePageFault(taskContext, faultyAddress)) {
      ProcessManager_Exit(0);
    }
  } catch(const upan::exception& e) {
    KLog::exception(e);
    ProcessManager_Exit(0);
  }
}

MemManager::MemManager() : RAM_SIZE(MultiBoot::Instance().GetRamSize()) {
  KC::MConsole().Message("\n MemManager Init\n", ' ');
  if(BuildRawPageMap()) {
    if(BuildPageTable()) {
      if (BuildPagePoolMap()) {
        if (MarkACPIInfoRegionAsAllocated()) {
          Mem_FlushTLB();
          KC::MConsole().LoadMessage("Memory Manager Initialization", Success);
          return;
        }
      }
    }
  }

  KC::MConsole().Message("\n *********** KERNEL PANIC ************ \n", '$') ;
  while(1) ;
}

void MemManager::PrintInitStatus() const {
  printf("\n\tRAM SIZE = %lu", RAM_SIZE) ;
  printf("\n\tNo. of Pages = %d", _noOfPages) ;
  printf("\n\tNo. of Resv Pages = %d\n", _kernelReservedPages) ;
}

bool MemManager::MarkACPIInfoRegionAsAllocated() {
  auto acpiMmap = MultiBoot::Instance().GetACPIInfoMemMap();
  if (!acpiMmap) {
    return true;
  }

  const uint32_t noOfPages = ((acpiMmap->length + PAGE_SIZE) / PAGE_SIZE) - 1;
  uint32_t addr = acpiMmap->addr;

  ReturnCode markPageRetCode = Success;
  for(int i = 0; i < noOfPages; ++i) {
    markPageRetCode = MarkPageAsAllocated(addr / PAGE_SIZE, markPageRetCode);
    if (markPageRetCode != Success) {
      return false;
    }
    addr += PAGE_SIZE;
  }

  return true;
}

void MemManager::InitPage(uint64_t pageNum) {
  memset((void*)(pageNum * PAGE_SIZE), 0, PAGE_SIZE);
}

bool MemManager::BuildRawPageMap() {
  _pageMap = (uintptr_t*)MEM_PAGE_MAP_START;
  _pageMapSize = (((RAM_SIZE / PAGE_SIZE) / 8) / sizeof(uint64_t)) ;
  _kernelReservedMapSize = (((MEM_KERNEL_RESV_SIZE / PAGE_SIZE) / 8) / sizeof(uint64_t));
  _kernelReservedPages = MEM_KERNEL_RESV_SIZE / PAGE_SIZE;
  _kernelHeapMapSize = (MEM_KERNEL_HEAP_SIZE / PAGE_SIZE) / 8 / 8;

  if((_pageMapSize * 8) > (MEM_PAGE_MAP_END - MEM_PAGE_MAP_START)) {
    KC::MConsole().Message("\n Mem Page Map Size InSufficient\n", 'A') ;
    return false ;
  }

  for(uint32_t i = 0; i < _pageMapSize; ++i) {
    _pageMap[i] = 0;
  }

  for(uint32_t i = 0; i < _kernelReservedMapSize; ++i) {
    _pageMap[i] = UINT64_MAX;
  }

  return true ;
}	

bool MemManager::BuildPagePoolMap() {
  _kernelPagePoolMap = (uint64_t*)MEM_KERNEL_PAGE_POOL_MAP_START;
  _kernelPagePoolMapSize = MEM_KERNEL_PAGE_POOL_SIZE / PAGE_SIZE / 8 / sizeof(uint64_t);
  _kernelPagePoolStartPage = MEM_KERNEL_PAGE_POOL_START / PAGE_SIZE;

  if((_kernelPagePoolMapSize * sizeof(uint64_t)) > (MEM_KERNEL_PAGE_POOL_MAP_END - MEM_KERNEL_PAGE_POOL_MAP_START)) {
    KC::MConsole().Message("\n Mem Page Pool Map Size InSufficient\n", 'A') ;
    return false ;
  }

  for(uint32_t i = 0; i < _kernelPagePoolMapSize; ++i) {
    _kernelPagePoolMap[i] = 0;
  }

  return true;
}

bool MemManager::BuildPageTable() {
  _noOfPages = RAM_SIZE / PAGE_SIZE;

  const auto noOfPTTableEntries = _noOfPages;
	if (noOfPTTableEntries > MEM_PT_SIZE) {
    KC::MConsole().Message("\n PT table size insufficient\n", 'A') ;
    return false ;
	}

  const auto noOfInitPages = I_DIVIDE_AND_CEIL(MEM_INIT_PAGE_MAP_SIZE, PAGE_SIZE);
	for (uint32_t i = noOfInitPages; i < noOfPTTableEntries; ++i) {
	  MEM_PT_TABLE[i] = (i * PAGE_SIZE) | 0x3;
	}

  for (uint32_t i = noOfPTTableEntries; i < MEM_PT_SIZE; ++i) {
    MEM_PT_TABLE[i] = 0x0;
  }

  const auto noOfPTs = I_DIVIDE_AND_CEIL(noOfPTTableEntries, ENTRIES_PER_PAGE_TABLE);
  if (noOfPTs > MEM_PD_SIZE) {
    KC::MConsole().Message("\n PD table size insufficient\n", 'A') ;
    return false ;
  }

  const auto noOfInitPTs = I_DIVIDE_AND_CEIL(noOfInitPages, ENTRIES_PER_PAGE_TABLE);
  for (uint32_t i = noOfInitPTs; i < noOfPTs; ++i) {
    MEM_PD_TABLE[i] = ((uint64_t)MEM_PT_TABLE + i * PAGE_SIZE) | 0x3;
  }

  for (uint32_t i = noOfPTs; i < MEM_PD_SIZE; ++i) {
    MEM_PD_TABLE[i] = 0x0;
  }

  const auto noOfPDs = I_DIVIDE_AND_CEIL(noOfPTs, ENTRIES_PER_PAGE_TABLE);
  if (noOfPDs > MEM_PDP_SIZE) {
    KC::MConsole().Message("\n PDP table size insufficient\n", 'A') ;
    return false ;
  }

  const auto noOfInitPDs = I_DIVIDE_AND_CEIL(noOfInitPTs, ENTRIES_PER_PAGE_TABLE);
  for (uint32_t i = noOfInitPDs; i < noOfPDs; ++i) {
    MEM_PDP_TABLE[i] = ((uint64_t)MEM_PD_TABLE + i * PAGE_SIZE) | 0x3;
  }

  for (uint32_t i = noOfPDs; i < MEM_PDP_SIZE; ++i) {
    MEM_PDP_TABLE[i] = 0x0;
  }

  const auto noOfPDPs = I_DIVIDE_AND_CEIL(noOfPDs, ENTRIES_PER_PAGE_TABLE);
  if (noOfPDPs > MEM_PML4_SIZE) {
    KC::MConsole().Message("\n PML4 table size insufficient\n", 'A') ;
    return false ;
  }

  const auto noOfInitPDPs = I_DIVIDE_AND_CEIL(noOfInitPDs, ENTRIES_PER_PAGE_TABLE);
  for (uint32_t i = noOfInitPDPs; i < noOfPDPs; ++i) {
    MEM_PML4_TABLE[i] = ((uint64_t)MEM_PDP_TABLE + i * PAGE_SIZE) | 0x3;
  }

  for (uint32_t i = noOfPDPs; i < MEM_PML4_SIZE; ++i) {
    MEM_PML4_TABLE[i] = 0x0;
  }

  _kernelStackBlocks.reset();

	return true;
}

void MemManager::KernelPageTableMmap(const uint64_t vAddr, const uint64_t pAddr, const uint32_t pageFlag) {
  auto pdpTable = PAGE_TABLE(MEM_PML4_TABLE, PML4_INDEX(vAddr));
  auto pdTable = PAGE_TABLE(pdpTable, PDP_INDEX(vAddr));
  auto ptTable = PAGE_TABLE(pdTable, PD_INDEX(vAddr));
  // This page is a Read Only area for user process. 0x3 => 011 => Supervisor, Read/Write, Present Bit
  ptTable[PT_INDEX(vAddr)] = (pAddr & ~0xFFF) | pageFlag;
}

uint64_t* MemManager::getPTTable(uint64_t* pml4Table, uintptr_t virtualAddress) {
  auto pml4Index = PML4_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pml4Table, pml4Index)) {
    return nullptr;
  }

  auto pdpTable = PAGE_TABLE(pml4Table, pml4Index);
  auto pdpIndex = PDP_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdpTable, pdpIndex)) {
    return nullptr;
  }

  auto pdTable = PAGE_TABLE(pdpTable, pdpIndex);
  auto pdIndex = PD_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdTable, pdIndex)) {
    return nullptr;
  }
  return PAGE_TABLE(pdTable, pdIndex);
}

uint64_t* MemManager::allocatePTTable(uint64_t* pml4Table, uintptr_t virtualAddress) {
  auto pml4Index = PML4_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pml4Table, pml4Index)) {
    auto pdpPage = AllocatePhysicalPage();
    pml4Table[pml4Index] = (pdpPage * PAGE_SIZE) | 0x7;
  }

  auto pdpTable = PAGE_TABLE(pml4Table, pml4Index);
  auto pdpIndex = PDP_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdpTable, pdpIndex)) {
    auto pdPage = AllocatePhysicalPage();
    pdpTable[pdpIndex] = (pdPage * PAGE_SIZE) | 0x7;
  }

  auto pdTable = PAGE_TABLE(pdpTable, pdpIndex);
  auto pdIndex = PD_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdTable, pdIndex)) {
    auto ptPage = AllocatePhysicalPage();
    pdTable[pdIndex] = (ptPage * PAGE_SIZE) | 0x7;
  }
  return PAGE_TABLE(pdTable, pdIndex);
}

uint64_t MemManager::AllocateVirtualAddressRaw(uint64_t* pml4Table, uint32_t pageConfig, uintptr_t virtualAddress) {
  IrqLockGuard g(_allocMutex);
  auto ptTable = allocatePTTable(pml4Table, virtualAddress);
  auto ptIndex = PT_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(ptTable, ptIndex)) {
    ptTable[ptIndex] = AllocatePhysicalPage() * PAGE_SIZE | pageConfig;
  }
  return ptTable[ptIndex];
}

uint64_t MemManager::AllocateVirtualAddress(uint64_t* pml4Table, uint32_t pageConfig, uintptr_t virtualAddress) {
  return AllocateVirtualAddressRaw(pml4Table, pageConfig, virtualAddress) & PAGE_MASK;
}

void MemManager::AllocateAddressSpace(uint64_t* pml4Table, uint32_t pageConfig, uintptr_t virtualAddress, uintptr_t size) {
  IrqLockGuard g(_allocMutex);
  for(const auto maxVirtualAddress = virtualAddress + size; virtualAddress < maxVirtualAddress; virtualAddress += PAGE_SIZE) {
    auto ptTable = allocatePTTable(pml4Table, virtualAddress);
    auto ptIndex = PT_INDEX(virtualAddress);
    if (!PAGE_IS_PRESENT(ptTable, ptIndex)) {
      ptTable[ptIndex] = AllocatePhysicalPage() * PAGE_SIZE | pageConfig;
    }
  }
}

void MemManager::AllocateAndCopyAddressSpace(uint64_t* pml4Table, uint64_t* srcPML4Table, uint32_t pageConfig, uintptr_t virtualAddress, uintptr_t size) {
  IrqLockGuard g(_allocMutex);
  for(const auto maxVirtualAddress = virtualAddress + size; virtualAddress < maxVirtualAddress; virtualAddress += PAGE_SIZE) {
    auto flatAddress = GetFlatAddress(srcPML4Table, virtualAddress);
    if (flatAddress == NULL) {
      continue;
    }
    auto ptTable = allocatePTTable(pml4Table, virtualAddress);
    auto ptIndex = PT_INDEX(virtualAddress);
    if (!PAGE_IS_PRESENT(ptTable, ptIndex)) {
      auto pageAddress = AllocatePhysicalPage() * PAGE_SIZE;
      memcpy((uint8_t*)pageAddress, (uint8_t*)(flatAddress), PAGE_SIZE);
      ptTable[ptIndex] = pageAddress | pageConfig;
    }
  }
}

void MemManager::DeallocateAddressSpace(uint64_t* pml4Table, uintptr_t virtualAddress, uintptr_t size) {
  // Callers guarantee prior accesses have completed and reserve this virtual
  // range until TLB is flushed across all CPUs finish. Under that contract, clearing PTEs and
  // releasing physical pages together under _allocMutex is safe.
  {
    IrqLockGuard g(_allocMutex);
    const auto maxVirtualAddress = virtualAddress + size;
    for(; virtualAddress < maxVirtualAddress; virtualAddress += PAGE_SIZE) {
      auto ptTable = getPTTable(pml4Table, virtualAddress);
      if (ptTable != nullptr) {
        auto ptIndex = PT_INDEX(virtualAddress);
        if (PAGE_IS_PRESENT(ptTable, ptIndex)) {
          DeallocatePhysicalPage(PAGE_NUMBER(ptTable, ptIndex));
          ptTable[ptIndex] = 0;
        }
      }
    }
  }

  // Complete flushTLB after the PTE changes, outside _allocMutex, with IRQs
  // enabled: a CPU spinning for this _allocMutex (IRQ-masked lock) cannot handle its IPI.
  // Finish this before releasing the virtual range for reuse. Fresh allocations (absent->present)
  // don't require flushTLB once prior removal is complete.
  ProcessorManager::instance().sendIPIRequest(ProcessorManager::IPI_REQUEST_FLUSH_TLB);
}

void MemManager::DeallocateAddressSpace(uint64_t* pml4Table) {
  for(int pml4Index = 0; pml4Index < ENTRIES_PER_PAGE_TABLE; ++pml4Index) {
    if (PAGE_IS_PRESENT(pml4Table, pml4Index)) {
      auto pdpTable = PAGE_TABLE(pml4Table, pml4Index);
      for(int pdpIndex = 0; pdpIndex < ENTRIES_PER_PAGE_TABLE; ++pdpIndex) {
        if (PAGE_IS_PRESENT(pdpTable, pdpIndex)) {
          auto pdTable = PAGE_TABLE(pdpTable, pdpIndex);
          for(int pdIndex = 0; pdIndex < ENTRIES_PER_PAGE_TABLE; ++pdIndex) {
            if (PAGE_IS_PRESENT(pdTable, pdIndex)) {
              auto ptTable = PAGE_TABLE(pdTable, pdIndex);
              for(int ptIndex = 0; ptIndex < ENTRIES_PER_PAGE_TABLE; ++ptIndex) {
                if (PAGE_IS_PRESENT(ptTable, ptIndex)) {
                  DeallocatePhysicalPage(PAGE_NUMBER(ptTable, ptIndex));
                  ptTable[ptIndex] = 0;
                }
              }
              DeallocatePhysicalPage(PAGE_NUMBER(pdTable, pdIndex));
              pdTable[pdIndex] = 0;
            }
          }
          DeallocatePhysicalPage((uint64_t)pdTable / PAGE_SIZE);
          pdpTable[pdpIndex] = 0;
        }
      }
      DeallocatePhysicalPage(PAGE_NUMBER(pml4Table, pml4Index));
      pml4Table[pml4Index] = 0;
    }
  }
  DeallocatePhysicalPage((uint64_t)pml4Table / PAGE_SIZE);
}

void MemManager::MapAddressSpace(uint64_t* pml4Table,
                                 uint32_t pageConfig,
                                 uintptr_t virtualAddress,
                                 uintptr_t realAddress,
                                 uintptr_t size) {
  IrqLockGuard g(_allocMutex);
  const auto maxVirtualAddress = virtualAddress + size;
  for(; virtualAddress < maxVirtualAddress; virtualAddress += PAGE_SIZE, realAddress += PAGE_SIZE) {
    auto ptTable = allocatePTTable(pml4Table, virtualAddress);
    auto ptIndex = PT_INDEX(virtualAddress);
    ptTable[ptIndex] = realAddress | pageConfig;
  }
}

void MemManager::UnMapAddressSpace(uint64_t* pml4Table, uintptr_t virtualAddress, uintptr_t size) {
  IrqLockGuard g(_allocMutex);
  const auto maxVirtualAddress = virtualAddress + size;
  for(; virtualAddress < maxVirtualAddress; virtualAddress += PAGE_SIZE) {
    auto ptTable = getPTTable(pml4Table, virtualAddress);
    if (ptTable != nullptr) {
      auto ptIndex = PT_INDEX(virtualAddress);
      if (PAGE_IS_PRESENT(ptTable, ptIndex)) {
        ptTable[ptIndex] = 0;
      }
    }
  }
}

uint64_t MemManager::AllocateKernelStackSpace() {
  const int stackBlockId = AllocateKernelStackBlock();
  const uint64_t kernelStackBase =  PROCESS_KERNEL_STACK_BASE + stackBlockId * PROCESS_KERNEL_STACK_SIZE;
  AllocateAddressSpace(MEM_PML4_TABLE, 0x3, kernelStackBase, PROCESS_KERNEL_STACK_SIZE);
  return kernelStackBase + PROCESS_KERNEL_STACK_SIZE; //stack top
}

void MemManager::DeallocateKernelStackSpace(uint64_t kernelStackTop) {
  const uint64_t kernelStackBase = kernelStackTop - PROCESS_KERNEL_STACK_SIZE;
  const int stackBlockId = (int)(kernelStackBase - PROCESS_KERNEL_STACK_BASE) / PROCESS_KERNEL_STACK_SIZE;
  DeallocateAddressSpace(MEM_PML4_TABLE, kernelStackBase, PROCESS_KERNEL_STACK_SIZE);
  DeallocateKernelStackBlock(stackBlockId);
}

int MemManager::AllocateKernelStackBlock() {
  upan::mutex_guard g(_kernelStackMutex);
  try {
    return _kernelStackBlocks.allocate();
  } catch (const upan::exception& e) {
    syslog(LOG_ERR, "%s", e.ErrorMsg().c_str());
    throw upan::exception(XLOC, "No free stack blocks available for kernel process");
  }
}

void MemManager::DeallocateKernelStackBlock(int stackBlockId) {
  upan::mutex_guard g(_kernelStackMutex);
  _kernelStackBlocks.set(stackBlockId, false);
}

ReturnCode MemManager::MarkPageAsAllocated(unsigned uiPageNumber, ReturnCode prevRetCode) {
  IrqLockGuard g(_pageMapMutex);
  unsigned uiPageMapIndex = uiPageNumber / 64;
  //MEM IO addresses may fall beyond actual ram size - no need to mark such pages as allocated
  if (uiPageMapIndex >= _pageMapSize)
    return Success;
  unsigned uiPageBitIndex = uiPageNumber % 64;
  unsigned uiCurVal = (_pageMap[uiPageMapIndex] >> uiPageBitIndex) & 0x1;
  if (uiCurVal) {
    if (prevRetCode == Success) {
      printf("\n Error: Page: %u is already marked as allocated", uiPageNumber);
    }
    return Failure;
  }
  _pageMap[uiPageMapIndex] |= (uint64_t(0x1) << uiPageBitIndex);
  return Success;
}

uint64_t MemManager::AllocatePhysicalPage() {
  IrqLockGuard g(_pageMapMutex);
	for(auto pageMapPosition = _kernelReservedMapSize; pageMapPosition < _pageMapSize; ++pageMapPosition) {
		if((_pageMap[pageMapPosition] & UINT64_MAX) != UINT64_MAX) {
      auto pageMapEntry = _pageMap[pageMapPosition];
			for(auto pageOffset = 0; pageOffset < 64; ++pageOffset) {
				if((pageMapEntry & 0x1) == 0x0) {
          _pageMap[pageMapPosition] |= (uint64_t(0x1) << pageOffset);
          uint64_t pageNumber = (pageMapPosition * 64) + pageOffset;
          memset((void*)(pageNumber * PAGE_SIZE), 0, PAGE_SIZE);
          return pageNumber;
				}
        pageMapEntry >>= 1;
			}
		}
	}
  throw upan::exception(XLOC, "Out of memory pages!");
}

void MemManager::DeallocatePhysicalPage(uint64_t pageNumber)  {
  IrqLockGuard g(_pageMapMutex);
	const auto pageMapPosition = pageNumber / 64;
	const auto pageOffset = pageNumber % 64;
  _pageMap[pageMapPosition] = _pageMap[pageMapPosition] & ~(uint64_t(0x1) << pageOffset);
}

unsigned MemManager::AllocatePageForKernel() {
  upan::mutex_guard g(_kernelPagePoolMutex);
  for(auto i = 0; i < _kernelPagePoolMapSize; ++i) {
    if((_kernelPagePoolMap[i] & UINT64_MAX) != UINT64_MAX) {
      auto pageMapEntry = _kernelPagePoolMap[i];
      for(auto pageOffset = 0; pageOffset < 64; ++pageOffset) {
        if((pageMapEntry & 0x1) == 0x0) {
          _kernelPagePoolMap[i] |= (uint64_t(0x1) << pageOffset);
          return (i * 64) + pageOffset + _kernelPagePoolStartPage;
        }
        pageMapEntry >>= 1;
      }
    }
  }
  throw upan::exception(XLOC, "Out of memory pages in kernel pool!");
}

void MemManager::DeAllocatePageForKernel(uint32_t pageNumber) {
  upan::mutex_guard g(_kernelPagePoolMutex);
  pageNumber -= _kernelPagePoolStartPage;
  const auto pageMapPosition = pageNumber / 64;
  const auto pageOffset = pageNumber % 64;
  _kernelPagePoolMap[pageMapPosition] = _kernelPagePoolMap[pageMapPosition] & ~(uint64_t(0x1) << pageOffset);
}

uintptr_t MemManager::GetFlatAddress(uint64_t* pml4Table, uintptr_t virtualAddress) {
  const auto pml4Index = PML4_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pml4Table, pml4Index)) {
    return NULL;
  }

  auto pdpTable = PAGE_TABLE(pml4Table, pml4Index);
  const auto pdpIndex = PDP_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdpTable, pdpIndex)) {
    return NULL;
  }

  auto pdTable = PAGE_TABLE(pdpTable, pdpIndex);
  return GetFlatAddressFromPD(pdTable, virtualAddress);
}

uintptr_t MemManager::GetFlatAddressFromPD(uint64_t* pdTable, uintptr_t virtualAddress) {
  const auto pdIndex = PD_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdTable, pdIndex)) {
    return NULL;
  }

  auto ptTable = PAGE_TABLE(pdTable, pdIndex);
  const auto ptIndex = PT_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(ptTable, ptIndex)) {
    return NULL;
  }

  return PAGE_ADDRESS(ptTable, ptIndex) + PAGE_INDEX(virtualAddress);
}

uintptr_t MemManager::GetFlatPDAddress(const uint64_t* pml4Table, uintptr_t virtualAddress) {
  const auto pml4Index = PML4_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pml4Table, pml4Index)) {
    return NULL;
  }

  auto pdpTable = PAGE_TABLE(pml4Table, pml4Index);
  const auto pdpIndex = PDP_INDEX(virtualAddress);
  if (!PAGE_IS_PRESENT(pdpTable, pdpIndex)) {
    return NULL;
  }

  return PAGE_ADDRESS(pdpTable, pdpIndex);
}

uint64_t MemManager::GetCeilAlignedAddress(uint64_t uiAddress, unsigned uiAlign) {
  while(true) {
    if((uiAddress % uiAlign) == 0)
      return uiAddress;
    uiAddress++;
  }
  return 0;
}

void MemManager::DisplayPageAllocationStats() {
	uint32_t freePageCount = 0 ;
  uint32_t allocPageCount = 0 ;
	for(auto pageMapPosition = _kernelReservedMapSize; pageMapPosition < _pageMapSize; ++pageMapPosition) {
		if((_pageMap[pageMapPosition] & UINT64_MAX) != UINT64_MAX) {
      auto pageMapEntry = _pageMap[pageMapPosition] ;
			for(auto pageOffset = 0; pageOffset < 64; ++pageOffset) {
				if((pageMapEntry & 0x1) == 0x0) {
				  ++freePageCount;
        } else {
				  ++allocPageCount;
				}
        pageMapEntry >>= 1 ;
			}
		}
	}
	printf("\n Free Page Count = %u", freePageCount);
  printf("\n Alloc Page Count = %u\n", allocPageCount);
}