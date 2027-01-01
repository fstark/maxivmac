/*
	m68k — Motorola 68000-series CPU emulator interface

	Declares the public API for the 68K interpreter core.
	Covers initialization, reset, interrupt delivery, cycle-counted
	execution, and guest address-space access.
*/
#pragma once

#include <cstdint>
#include <span>

struct ATTer;
struct MachineConfig;

/* --- Initialization and control --- */

// Set up CPU state, instruction dispatch table, and IPL pointer.
extern void MINEM68K_Init(uint8_t *fIPL, const MachineConfig *config);

// Notify CPU that the external interrupt priority level changed.
extern void m68k_IPLchangeNtfy();

// Inject a pseudo-exception to deliver a disk-insertion event to the guest OS.
extern void DiskInsertedPsuedoException(uint32_t newpc, uint32_t data);

// Full CPU reset: load SP/PC from vectors, enter supervisor mode.
extern void m68k_reset();

// Run nothing more until m68k_reset(), not even an interrupt.
extern void m68k_waitForReset();

/* --- Cycle accounting --- */

// Return total CPU cycles remaining in the current timeslice.
extern int32_t GetCyclesRemaining();

// Set total CPU cycles remaining in the current timeslice.
extern void SetCyclesRemaining(int32_t n);

// Run the CPU for approximately n cycles.
extern void m68k_go_nCycles(uint32_t n);

/* --- Guest address-space access (memory and memory-mapped I/O) --- */

extern uint8_t get_vm_byte(uint32_t addr);
extern uint16_t get_vm_word(uint32_t addr);
extern uint32_t get_vm_long(uint32_t addr);

extern void put_vm_byte(uint32_t addr, uint8_t b);
extern void put_vm_word(uint32_t addr, uint16_t w);
extern void put_vm_long(uint32_t addr, uint32_t l);

// Read a lot of memory.  A command must use it for what can be larger than the real memory of a
// Mac with virtual memory: it goes on from where it was when a page was missing.
extern void get_vm_block(uint32_t addr, std::span<uint8_t> to);

// Where a logical address is, after the MMU of a 68030, and how many bytes after it are
// contiguous, up to size.  False if nothing is there.
extern bool m68k_translate(uint32_t addr, bool isWrite, uint32_t &size, uint32_t &physical);

// While one lives, memory is accessed for a command that the Mac gives to the host by writing to
// a device.  On a 68030, a missing page then makes a bus error, as if the instruction had needed
// it, and the instruction starts again when the page is there:
// - If the command was reading, all of it is done again.  So it must read what it needs before it
//   changes anything on the host.
// - What it couldn't write waits.  The command isn't done again, only these writes.
// Other accesses for the host read 0 and write nothing where a page is missing.  So do all of
// them where there is no hardware.
class GuestCommandScope
{
public:
	GuestCommandScope();
	~GuestCommandScope();
	GuestCommandScope(const GuestCommandScope &) = delete;
	GuestCommandScope &operator=(const GuestCommandScope &) = delete;
};

// Inside a command, memory is only looked at, for a log: a missing page reads 0.
class GuestLookScope
{
public:
	GuestLookScope();
	~GuestLookScope();
	GuestLookScope(const GuestLookScope &) = delete;
	GuestLookScope &operator=(const GuestLookScope &) = delete;

private:
	bool wasHostCommand_;
};

// While one lives, the watchpoints of a 68030 don't see the accesses for the host: they aren't
// something that the Mac asked for.
class UnwatchedScope
{
public:
	UnwatchedScope();
	~UnwatchedScope();
	UnwatchedScope(const UnwatchedScope &) = delete;
	UnwatchedScope &operator=(const UnwatchedScope &) = delete;
};

/* --- Address Translation Table (ATT) --- */

// Install a new ATT list head and invalidate the translation cache.
extern void SetHeadATTel(ATTer *p);

// Search ATT for the entry matching addr, with LRU reordering.
extern ATTer *FindATTel(uint32_t addr);

/* --- MATC (Memory Address Translation Cache) control --- */

// Invalidate all four MATC caches, forcing subsequent accesses through
// the slow path where memoryHook() can inspect them.
extern void m68k_InvalidateMATC();

/* --- Debug accessors --- */

// All these addresses are logical: those that the program uses, before the MMU of a 68030.

// Read a byte of RAM or ROM without side effects.  False if a device, or
// nothing, is at the address.
extern bool m68k_peekByte(uint32_t addr, uint8_t &out);

// The MMU of a 68030, or nullptr.
extern class Mmu68030 *m68k_getMMU();

// What the CPU has now for its data: 5 for the supervisor, 1 for the user.
extern unsigned m68k_getDataFunctionCode();

// Change registers from the debugger.  n: 0-7 = D0-D7, 8-15 = A0-A7.
extern void m68k_setReg(int n, uint32_t value);
extern void m68k_setPC_public(uint32_t pc);
extern void m68k_setSR_public(uint16_t sr);

// The debugger wrote to memory: fetch the current instruction again.
extern void m68k_refetch();

// Copy D0-D7 into d[8] and A0-A7 into a[8].
extern void m68k_getRegs(uint32_t *d, uint32_t *a);

// Current PC (resolved from cached pointer).
extern uint32_t m68k_getPC_public();

// Current SR (composed from individual flag fields).
extern uint16_t m68k_getSR_public();

// Stack pointers & supervisor registers.
extern uint32_t m68k_getUSP();
extern uint32_t m68k_getISP();
extern uint32_t m68k_getMSP();
extern uint32_t m68k_getVBR();
