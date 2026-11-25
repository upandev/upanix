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

#include <mutex.h>
#include <Apic.h>
#include <Cpu.h>
#include <Acpi.h>
#include <PIC.h>
#include <MemConstants.h>
#include <MemManager.h>
#include <Bit.h>
#include <PCIBusHandler.h>
#include <PortCom.h>
#include <PIT.h>
#include <Pat.h>
#include <TscClock.h>
#include <IrqGuard.h>

#define IA32_APIC_BASE_MSR          0x1B
#define IA32_APIC_BASE_BSP          0x100
#define IA32_APIC_BASE_MSR_ENABLE   0x800

// IO APIC
/* Offset der memory-mapped Register */
#define IOAPIC_IOREGSEL      0
#define IOAPIC_IOWIN         4

#define IOAPIC_ID            0x00
#define IOAPIC_VERSION       0x01
#define IOAPIC_ARBITRATIONID 0x02

static const uint32_t APIC_INTERRUPTDISABLED = 0x10000;
static const uint32_t APIC_LEVEL = (1U << 13);
static const uint32_t APIC_LOW = (1U << 15);
static const uint32_t TMR_PERIODIC = (1U << 17);
static const uint32_t APIC_SW_ENABLE = (1U << 8);
static const uint32_t APIC_NMI = (1U << 10);
static const uint32_t APIC_EXT_INT = (1U << 8) | (1U << 9) | (1U << 10);

extern "C" {
  void _timer_interrupt_handler();
}

bool Apic::IsAvailable() {
  // We need MSR (to initialize APIC) and (obviously) APIC
  return Cpu::HasSupport(CF_MSR)
         && Cpu::HasSupport(CF_APIC)
         // Ensure that I/O-APIC is available - this is the case if its address was found in the ACPI tables
         && Acpi::Instance().GetMadt().GetIoApics().size() > 0;
}

Apic::Apic() : _apicBase(nullptr), _ioApicBase(nullptr) {
  // Local APIC, cf. Intel manual 3A, chapter 10
  _phyApicBase = Cpu::MSRread(IA32_APIC_BASE_MSR) & ~0xFFFUL; // read APIC base address (ignore bit0-11)
  Cpu::MSRwrite(IA32_APIC_BASE_MSR, (_phyApicBase | IA32_APIC_BASE_BSP | IA32_APIC_BASE_MSR_ENABLE)); // enable APIC, Bootstrap Processor
  _apicBase = MmapBase(MMAP_APIC_BASE, _phyApicBase);

  uint64_t phyIoApicBase = (*Acpi::Instance().GetMadt().GetIoApics().begin()).Address();
  _ioApicBase = MmapBase(MMAP_IOAPIC_BASE, phyIoApicBase);

  printf("\n APIC VBase: %x, IO APID VBase: %x", MMAP_APIC_BASE, MMAP_IOAPIC_BASE);
  printf("\n APIC Base: %x, IO APIC Base: %x", _phyApicBase, phyIoApicBase);
  printf("\n MADT APIC Base: %x", Acpi::Instance().GetMadt().LocalApicAddress());
}

void Apic::initialize() {
  IrqGuard g;

  uint8_t ioApicMaxIndexRedirTab = Bit::Byte3(IoApicRead(IOAPIC_VERSION)); // bit16-23 // Maximum Redirection Entry  ReadOnly
  for(int i = 0; i < 16; ++i) {
    // Remap ISA IRQs (edge/hi)
    RemapVector(i, i + IRQ_BASE, false /*edge*/, false /*high*/, true/*enabled, except #2*/);
  }

  auto& irqABCD = PCIBusHandler::Instance().IrqABCD();
  if (ioApicMaxIndexRedirTab >= 19 && !irqABCD.empty())
  {
    auto mappedIrq = irqABCD.begin();
    for(uint8_t i = 16; i < 20 && i < ioApicMaxIndexRedirTab && mappedIrq != irqABCD.end(); ++i, ++mappedIrq)
    {
      const auto& irq = *mappedIrq;
      // 0x80 is default value in P2I bridge device; 0, 1, 2, 13 are not allowed.
      bool disabled = (irq == 0x80 || irq == 0 || irq == 1 || irq == 2 || irq == 13);
      disabled = true;

      /// TODO: what is correct? level/low or edge/high
      /*
      // Remap PCI lines A#, B#, C#, D# (level/low)
      ioapic_remapVector(i, mapped + IRQ_BASE, true, true, disabled); // bochs: PIRQA# set to 0x0b, PIRQC# set to 0x0b
      */

      // Remap PCI lines A#, B#, C#, D# (edge/high)
      RemapVector(i, irq + IRQ_BASE, false, false, disabled); // bochs: PIRQA# set to 0x0b, PIRQC# set to 0x0b
    }
  }

  auto& irqEFGH = PCIBusHandler::Instance().IrqEFGH();
  if (ioApicMaxIndexRedirTab >= 23 && !irqEFGH.empty())
  {
    auto mappedIrq = irqEFGH.begin();
    for (uint8_t i = 20; i < 24 && mappedIrq != irqEFGH.end(); ++i, ++mappedIrq)
    {
      const auto& irq = *mappedIrq;
      // Remap motherboard interrupts 20/21, general purpose interrupt 22, INTIN23 or SMI# (dependant on mask bit)
      // Could also be E#, F#, G#, H# from PCI
      // 0x80 is default value in P2I bridge device; 0, 1, 2, 13 are not allowed.
      bool disabled = (irq == 0x80 || irq == 0 || irq == 1 || irq == 2 || irq == 13);
      disabled = true;

      /// TODO: what is correct? level/low or edge/high
      // Remap PCI lines E#, F#, G#, H# (level/low)
      RemapVector(i, irq + IRQ_BASE, true, true, disabled);
    }
  }

  /////////////////////////////////////////////////
  // Local APIC, cf. Intel manual 3A, chapter 10

  _apicBase[APIC_DFR] =  0xFFFFFFFF;             // Put the APIC into flat delivery mode

  _apicBase[APIC_LDR] &= 0x00FFFFFF;             // LDR mask
  uint8_t logicalApicID = 0;                     // Logical APIC ID
  _apicBase[APIC_LDR] |= logicalApicID<<24;      // LDR

  _apicBase[APIC_TASKPRIORITY] = 0;

  _apicBase[APIC_LINT0] = APIC_EXT_INT | (1U << 15); // Enable normal external Interrupts // binary 1000 0111 0000 0000
  _apicBase[APIC_LINT1] = APIC_NMI;               // Enable NMI Processing
  _apicBase[APIC_ERROR] = APIC_INTERRUPTDISABLED; // Disable Error Interrupts
  _apicBase[APIC_THERMALSENSOR] = APIC_INTERRUPTDISABLED; // Disable thermal sensor interrupts
  _apicBase[APIC_PERFORMANCECOUNTER] = APIC_NMI;  // Enable NMI Processing

  // Local APIC timer
  _apicBase[APIC_TIMER_DIVIDECONFIG] = 0x03; // Set up divide value to 16
  _apicBase[APIC_TIMER] = TMR_PERIODIC | (IRQ_BASE + StdIRQ::Instance().TIMER_IRQ.GetIRQNo()); // Enable timer interrupts, 32, IRQ0
  _apicBase[APIC_TIMER_INITCOUNT] = 0xFFFFFFFF; // Set initial counter -> starts timer

  _apicBase[APIC_SPURIOUSINTERRUPT] = APIC_SW_ENABLE | (IRQ_BASE + 7); // Enable APIC. Spurious: 39, IRQ7 (bit0-7)

  // repeat
  _apicBase[APIC_LINT0] = APIC_EXT_INT | (1U << 15); // Enable normal external Interrupts // binär 1000 0111 0000 0000
  _apicBase[APIC_LINT1] = APIC_NMI; // Enable NMI Processing

  // we use PIT (counter 2) for determining correct APIC timer init counter value
  uint16_t partOfSecond = 20; // 50 ms
  PortCom_SendByte(PIT_COUNTER_2_CTRLPORT, (PortCom_ReceiveByte(PIT_COUNTER_2_CTRLPORT) & 0xFD) | 1);
  PortCom_SendByte(PIT_MODE_PORT, PIT_COUNTER_2 | PIT_RW_LO_HI_MODE | PIT_MODE0 | SIXTEEN_BIT_BINARY); // Mode 0 is important!
  uint32_t val = TIMECOUNTER_i8254_FREQU / partOfSecond;
  PortCom_SendByte(PIT_COUNTER_2_PORT, Bit::Byte1(val)); //LSB
  PortCom_SendByte(PIT_COUNTER_2_PORT, Bit::Byte2(val)); //MSB

  // start PIT counting and APIC timer
  val = PortCom_ReceiveByte(PIT_COUNTER_2_CTRLPORT) & 0xFE;
  PortCom_SendByte(PIT_COUNTER_2_CTRLPORT, val);
  PortCom_SendByte(PIT_COUNTER_2_CTRLPORT, val | 1);
  _apicBase[APIC_TIMER_INITCOUNT] = 0xFFFFFFFF;

  // PIT timer at zero?
  while (!(PortCom_ReceiveByte(PIT_COUNTER_2_CTRLPORT) & (1U << 5))) {
    __asm__ __volatile__("pause");
  }
  _apicBase[APIC_TIMER] = APIC_INTERRUPTDISABLED; // if yes, stop APIC timer

  // calculate value for APIC timer
  val = (((0xFFFFFFFF - _apicBase[APIC_TIMER_CURRENTCOUNT]) + 1) / INT_PER_SEC) * partOfSecond;

  // setting divide value register again and set timer
  _apicBase[APIC_TIMER_DIVIDECONFIG] = 0x03;
  _apicBase[APIC_TIMER] = TMR_PERIODIC | (IRQ_BASE + StdIRQ::Instance().TIMER_IRQ.GetIRQNo());

  // set APIC timer init value
  _apicBase[APIC_TIMER_INITCOUNT] = (val < 16 ? 16 : val);

  IrqManager::Instance().RegisterIRQ(StdIRQ::Instance().TIMER_IRQ, (uintptr_t)&_timer_interrupt_handler);
  IrqManager::Instance().EnableIRQ(StdIRQ::Instance().TIMER_IRQ);
}

uint32_t* Apic::MmapBase(uint64_t vAddr, uint64_t pAddr) {
  const auto uc = Pat::Instance().pageTableFlag(Cpu::MEM_TYPE::UNCACHEABLE);
  uint32_t pageFlag = 0x3;
  if (uc >= 0) {
    printf("\n PAT (strong) Uncacheable (UC) flag: 0x%x", uc);
    pageFlag |= uc;
  }
  MemManager::KernelPageTableMmap(vAddr, pAddr, pageFlag);
	Mem_FlushTLB();
  return (uint32_t*)(vAddr + (pAddr % PAGE_SIZE));
}

// read IO APIC register
uint32_t Apic::IoApicRead(uint8_t index)
{
  _ioApicBase[IOAPIC_IOREGSEL] = index;
  return _ioApicBase[IOAPIC_IOWIN];
}

// write IO APIC register
void Apic::IoApicWrite(uint8_t index, uint32_t val)
{
  _ioApicBase[IOAPIC_IOREGSEL] = index;
  _ioApicBase[IOAPIC_IOWIN] = val;
}

void Apic::RemapVector(uint8_t vector, uint32_t mapped, bool level /*f:edge t:level*/, bool low /*f:high t:low*/, bool disabled)
{
  // INTEL 82093AA I/O ADVANCED PROGRAMMABLE INTERRUPT CONTROLLER (IOAPIC)
  // 3.2.4. IOREDTBL[23:0]I/O REDIRECTION TABLE REGISTERS

  // 63:56 Destination FieldR/W:
  // If the Destination Mode of this entry is Physical Mode (bit 11=0), bits [59:56] contain an APIC ID
  // If Logical Mode is selected (bit 11=1), the Destination Field potentially defines a set of processors.
  // Bits [63:56] of the Destination Field specify the logical destination address.
  // 55:17 Reserved.
  // 16 Interrupt MaskR/W: 1: masked
  // 15 Trigger ModeR/W: 1: Level sensitive, 0: Edge sensitive
  // 14 Remote IRRRO.
  // 13 Interrupt Input Pin Polarity (INTPOL)R/W: 0: High active, 1: Low active
  // 12 Delivery Status (DELIVS)RO.
  // 11 Destination Mode (DESTMOD)R/W: 0: Physical Mode, 1: Logical Mode
  // 10:8 Delivery Mode (DELMOD)R/W: 000: Fixed, 010: SMI, 100: NMI, 101: INIT, 111: ExtINT
  // 7:0 Interrupt Vector (INTVEC)R/W: Vector values range from 10h to FEh.

  if(disabled)
    mapped |= APIC_INTERRUPTDISABLED;

  if(level)
    mapped |= APIC_LEVEL;

  if(low)
    mapped |= APIC_LOW;

  IoApicWrite(0x10 + vector * 2, mapped);
  IoApicWrite(0x11 + vector * 2, uint32_t(GetLocalApicID()) << 24);
}

uint8_t Apic::GetLocalApicID() const
{
  return (uint8_t)((_apicBase[APIC_APICID] >> 24) & 0xFF);
}

uint8_t Apic::GetIOApicID()
{
  return ((IoApicRead(IOAPIC_ID) >> 24) & 0xF);
}

void Apic::SendEOI(const IRQ&)
{
  _apicBase[APIC_EOI] = 0;
}

void Apic::EnableIRQ(const IRQ& irq)
{
  IrqGuard g;
  uint32_t entry = 0x10 + irq.GetIRQNo() * 2;
  uint32_t ivalue = IoApicRead(entry);
  ivalue &= ~(APIC_INTERRUPTDISABLED);
  IoApicWrite(entry, ivalue);
}

void Apic::DisableIRQ(const IRQ& irq)
{
  IrqGuard g;
  uint32_t entry = 0x10 + irq.GetIRQNo() * 2;
  uint32_t ivalue = IoApicRead(entry);
  ivalue |= APIC_INTERRUPTDISABLED;
  IoApicWrite(entry, ivalue);
}

bool Apic::IsIRQEnabled(const IRQ& irq) {
  IrqGuard g;
  uint32_t entry = 0x10 + irq.GetIRQNo() * 2;
  return (IoApicRead(entry) & APIC_INTERRUPTDISABLED) == 0;
}

bool Apic::waitForIcrIdle() const {
  constexpr uint32_t DELIVERY_PENDING = 1u << 12;

  //wait for 1000 micro seconds
  for (int i = 0; ((_apicBase[APIC_ICRL] & DELIVERY_PENDING) != 0); ++i) {
    if (i == 10) {
      return false;
    }
    TscClock::instance().busyWait(100);
    __asm__ __volatile__("pause");
  }

  return true;
}

bool Apic::apSendInit(uint32_t targetApicId) {
  IrqGuard guard;

  if (!waitForIcrIdle()) {
    return false;
  }
  // Target one CPU using physical destination mode.
  _apicBase[APIC_ICRH] = targetApicId << 24;

  // INIT: delivery mode INIT, level assert, edge trigger.
  // Destination shorthand is zero: use the explicit target.
  _apicBase[APIC_ICRL] = 0x00004500u;

  return waitForIcrIdle();
}

bool Apic::apSendSIPI(uint32_t targetApicId, uint8_t startupVector) {
  IrqGuard guard;

  if (!waitForIcrIdle()) {
    return false;
  }

  _apicBase[APIC_ICRH] = uint32_t(targetApicId) << 24;
  _apicBase[APIC_ICRL] = 0x00004600u | startupVector;

  return waitForIcrIdle();
}

bool Apic::apSendFixedIPI(uint32_t targetApicId, uint8_t vector) {
  // xAPIC physical destinations use an 8-bit APIC ID.
  // 0xFF is the broadcast destination.
  if (targetApicId >= 0xFFu || vector < 0x20u) {
    return false;
  }

  // Prevent a local interrupt handler from interleaving ICR writes.
  // This restores the sender's previous interrupt-enable state.
  IrqGuard guard;

  if (!waitForIcrIdle()) {
    return false;
  }

  // ICR high: destination APIC ID occupies bits 31:24.
  _apicBase[APIC_ICRH] = targetApicId << 24;

  constexpr uint32_t LEVEL_ASSERT = 1u << 14;

  // Writing ICR low sends the IPI:
  // bits  7:0  = vector
  // bits 10:8  = 000: fixed delivery
  // bit     11 = 0: physical destination
  // bit     14 = 1: assert (ignored for edge-triggered fixed delivery)
  // bit     15 = 0: edge trigger
  // bits 19:18 = 00: explicit destination, no shorthand
  _apicBase[APIC_ICRL] = LEVEL_ASSERT | uint32_t(vector);

  return waitForIcrIdle();
}

bool Apic::initAPLocalApic() {
  // Called on the AP. Leave maskable interrupts disabled.
  __asm__ __volatile__("cli" ::: "memory");

  const uint64_t baseMsr = Cpu::MSRread(IA32_APIC_BASE_MSR);

  constexpr uint64_t X2APIC_ENABLE = 1ULL << 10;
  constexpr uint64_t BASE_ADDRESS_MASK = 0x000FFFFFFFFFF000ULL;

  // This routine is for APs in hardware-enabled xAPIC mode.
  // Reject unexpected state instead of changing modes here.
  if ((baseMsr & IA32_APIC_BASE_BSP) != 0 ||
      (baseMsr & X2APIC_ENABLE) != 0 ||
      (baseMsr & IA32_APIC_BASE_MSR_ENABLE) == 0 ||
      (baseMsr & BASE_ADDRESS_MASK) != _phyApicBase) {
    printf("\n Error: Unexpected state of APIC: baseMsr=0x%llx", baseMsr);
    return false;
  }

  const uint32_t version = _apicBase[APIC_APICVERSION];
  const uint32_t maxLvt = (version >> 16) & 0xFFu;

  // Require the integrated Local APIC layout used by this sample.
  if ((version & 0xFFu) < 0x10u || maxLvt < 3u) {
    printf("\n Error: APIC version %u or max LVT %u not supported", version, maxLvt);
    return false;
  }

  // Mask errors first. Give the entry a valid vector even while masked.
  _apicBase[APIC_ERROR] = APIC_INTERRUPTDISABLED | 0xFEu;

  // Mask sources without changing their other configuration bits.
  const auto maskEntry = [this](APIC_REG_INDEX index) {
    _apicBase[index] = _apicBase[index] | APIC_INTERRUPTDISABLED;
  };

  maskEntry(APIC_TIMER);
  _apicBase[APIC_TIMER_INITCOUNT] = 0;

  maskEntry(APIC_LINT0);
  maskEntry(APIC_LINT1);

  if (maxLvt >= 4u) {
    maskEntry(APIC_PERFORMANCECOUNTER);
  }
  if (maxLvt >= 5u) {
    maskEntry(APIC_THERMALSENSOR);
  }
  if (maxLvt >= 6u) {
    maskEntry(APIC_CMCI);
  }

  // No task-priority restriction on future fixed-delivery IPIs.
  _apicBase[APIC_TASKPRIORITY] = 0;

  // Set spurious vector 0xFF and software-enable this Local APIC.
  const uint32_t oldSvr = _apicBase[APIC_SPURIOUSINTERRUPT];
  _apicBase[APIC_SPURIOUSINTERRUPT] = (oldSvr & ~0xFFu) | 0xFFu | APIC_SW_ENABLE;

  // Read back to check the vector and software-enable bit.
  const uint32_t svr = _apicBase[APIC_SPURIOUSINTERRUPT];
  return (svr & 0x1FFu) == 0x1FFu;
}

bool Apic::initAPTimer() {
  // Runs on the AP whose Local APIC timer is being configured.
  // Caller must keep interrupts disabled.
  constexpr uint32_t MASKED = 1u << 16;
  constexpr uint32_t DIVIDE_BY_16 = 0x03;
  constexpr uint32_t MAX_COUNT = 0xFFFFFFFFu;

  // Stop the timer, then configure masked one-shot mode.
  const int AP_TIMER_VECTOR = IRQ_BASE + StdIRQ::Instance().TIMER_IRQ.GetIRQNo();

  _apicBase[APIC_TIMER_INITCOUNT] = 0;
  _apicBase[APIC_TIMER] = MASKED | AP_TIMER_VECTOR;
  _apicBase[APIC_TIMER_DIVIDECONFIG] = DIVIDE_BY_16;

  auto& clock = TscClock::instance();

  // Measure how far the APIC counter advances against the TSC clock.
  const uint64_t startTsc = clock.rdtsc();
  _apicBase[APIC_TIMER_INITCOUNT] = MAX_COUNT;

  clock.busyWait(10000); // Approximately 10 ms.

  const uint32_t remaining = _apicBase[APIC_TIMER_CURRENTCOUNT];
  const uint64_t endTsc = clock.rdtsc();

  _apicBase[APIC_TIMER_INITCOUNT] = 0;

  const auto elapsedUs = clock.duration(startTsc, endTsc);

  // Zero means the measurement exhausted the one-shot counter.
  if (remaining == 0 || remaining == MAX_COUNT || elapsedUs <= 0) {
    return false;
  }

  const uint64_t elapsedCounts = uint64_t(MAX_COUNT) - remaining;

  // counts/second divided by requested interrupts/second.
  // --> The timer counter countdown from elapsedCounts to 0 takes elapsedUs micro-seconds and generates 1 interrupt
  // elapsedCounts = elapsedUs
  // ? counts = 1 seconds / 1000 (the frequency i.e. no. of interrupts required per second)
  // Therefore, ? counts = 1000000 micro seconds / 1000
  // --> cross multiply
  // ? counts = 1000000 * elapsedCounts / (elapsedUs * 1000)
  const uint64_t initialCount =
          (elapsedCounts * 1000000ULL) /
          (uint64_t(elapsedUs) * INT_PER_SEC);

  if (initialCount < 16 || initialCount > MAX_COUNT) {
    return false;
  }

  // Configure periodic mode, unmask, then start counting.
  _apicBase[APIC_TIMER] = TMR_PERIODIC | AP_TIMER_VECTOR;
  _apicBase[APIC_TIMER_INITCOUNT] = uint32_t(initialCount);

  return true;
}