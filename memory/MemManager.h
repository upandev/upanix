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

#include <bitset.h>
#include <Global.h>
#include <MemConstants.h>
#include <ProcessConstants.h>
#include <ReturnHandler.h>
#include <InterruptHandlers.h>
#include <spinmutex.h>

extern "C" {
	void Mem_FlushTLB() ;
	void Mem_FlushTLBPage(unsigned uiPageNumber) ;
}

class MemManager {
private:
	MemManager();
public:
	static MemManager& Instance()
	{
		static MemManager instance;
		return instance;
	}
	void PrintInitStatus() const;
	ReturnCode MarkPageAsAllocated(unsigned uiPageNumber, ReturnCode prevRetCode) ;
	uint64_t AllocatePhysicalPage();
	void DeAllocatePhysicalPage(uint64_t uiPageNumber) ;
	unsigned AllocatePageForKernel();
	void DeAllocatePageForKernel(unsigned pageNumber);

	uintptr_t GetFlatAddress(uint64_t* pml4Table, uintptr_t virtualAddress) ;
	uintptr_t GetFlatAddressFromPD(uint64_t* pdTable, uintptr_t virtualAddress);
	uintptr_t GetFlatPDAddress(const uint64_t* pml4Table, uintptr_t virtualAddress);
	void DisplayPageAllocationStats() ;

	static void KernelPageTableMmap(const uint64_t vAddr, const uint64_t pAddr, const uint32_t pageFlag);
	uint64_t* GetPTTable(uint64_t* pml4Table, uintptr_t virtualAddress);
	uint64_t* GetPTTableFromPD(uint64_t* pdTable, uintptr_t virtualAddress);

	void AllocateAddressSpace(uint64_t* pml4Table, uint32_t pageConfig, uintptr_t virtualAddress, uintptr_t size);
	void AllocateAndCopyAddressSpace(uint64_t* pml4Table, uint64_t* srcPML4Table, uint32_t pageConfig, uintptr_t virtualAddress, uintptr_t size);
	void AllocatePDAddressSpace(uint64_t* pdTable, uint32_t pageConfig, uintptr_t virtualAddress, uintptr_t size);
	void DeallocateAddressSpace(uint64_t* pml4Table, uintptr_t virtualAddress, uintptr_t size);
	void DeallocateAddressSpace(uint64_t* pml4Table);
	void DeallocatePDAddressSpace(uint64_t* pdTable);

	void MapAddressSpace(uint64_t* pml4Table, uint32_t pageConfig, uintptr_t virtualAddress, uintptr_t realAddress, uintptr_t size);
	void UnMapAddressSpace(uint64_t* pml4Table, uintptr_t virtualAddress, uintptr_t size);

	static void InitPage(uint64_t uiPage) ;
	static void PageFaultHandler(TaskContext& taskContext) ;

	uint64_t GetRamSize() { return RAM_SIZE; }

	uint64_t AllocateKernelStackSpace();
	void DeallocateKernelStackSpace(uint64_t kernelStackBase);

	int AllocateKernelTLSBlock();
	void DeallocateKernelTLSBlock(int tlsBlockId);

	static unsigned GetProcessSizeInPages(unsigned uiSizeInBytes) {
		return ((uiSizeInBytes - 1) / PAGE_SIZE) + 1 ;
	}

	static uint64_t GetCeilAlignedAddress(uint64_t uiAddress, unsigned uiAlign);

private:
	bool BuildRawPageMap() ;
	bool BuildPagePoolMap();
	bool BuildPageTable() ;
	bool MarkACPIInfoRegionAsAllocated();

	uint64_t VirtualKernelStackBaseFromBlockId(int blockId);
	int AllocateKernelStackBlock();
	void DeallocateKernelStackBlock(int stackBlockId);

private:
	uint32_t _noOfPages ;
	uint32_t _kernelReservedPages ;
	uint32_t _kernelHeapMapSize ;

	uint64_t* _pageMap ;
	uint32_t _pageMapSize ;

	uint64_t* _kernelPagePoolMap;
	uint64_t _kernelPagePoolMapSize;
	uint64_t _kernelPagePoolStartPage;

	uint32_t _kernelReservedMapSize ;

	upan::mutex _kernelStackMutex;
	upan::bitset<NO_OF_KERNEL_STACK_BLOCKS> _kernelStackBlocks;

	upan::mutex _kernelTLSMutex;
	upan::bitset<NO_OF_KERNEL_TLS_BLOCKS> _kernelTLSBlocks;

	upan::mutex _kernelPagePoolMutex;
	upan::mutex _pageMapMutex;
	upan::mutex _allocMutex;

	const uint64_t RAM_SIZE;
};
