/*
	m68k_030.h — What a 68030 does and the others don't: its memory accesses, through the MMU,
	and its bus errors.  Included by m68k.cpp, as the FPU is.

	The fast path is the same for all: the four MATC entries, but here for logical addresses.
	Only what they miss comes here.

	When an access is refused, the chip saves what it was doing in the stack frame, and goes on
	from there after the RTE.  We go back to the start of the instruction instead, and do it all
	again.  It must not be seen: the registers are those of the start, and what the instruction
	did to a device isn't done twice.

	From the MC68030 User's Manual, sections 8 and 9.
*/

/* ── The tables of the MMU ────────────────────────────── */

namespace
{

class MmuTables : public Mmu68030::Tables
{
public:
	bool readLong(uint32_t addr, uint32_t &value) override
	{
		const ATTer *p = LocalFindATTel(addr);
		if ((p->Access & kATTA_readreadymask) == 0) return false;
		value = do_get_mem_long(p->usebase + (addr & p->usemask));
		return true;
	}
	bool writeLong(uint32_t addr, uint32_t value) override
	{
		const ATTer *p = LocalFindATTel(addr);
		if ((p->Access & kATTA_writereadymask) != 0)
		{
			do_put_mem_long(p->usebase + (addr & p->usemask), value);
			return true;
		}
		return (p->Access & kATTA_readreadymask) != 0; /* ROM */
	}
};

} // namespace

static MmuTables s_mmuTables;
static Mmu68030 s_mmu(s_mmuTables);

/* ── What an instruction already did ──────────────────── */

namespace
{

/* An access that must not be done again when the instruction restarts: to a device, or done by
   the bus error handler itself */
struct CompletedAccess
{
	uint32_t addr;
	uint32_t value;
	uint8_t size;
	bool isWrite;
	bool isFetch;
	bool isUsed; /* by this execution of the instruction */
	/* A write that the handler did: the instruction can have read there before */
	bool hasOldValue = false;
	uint32_t oldValue = 0;
};

/* The most is 42, when FMOVEM stores 8 registers through a pointer, and the handler does each access
   itself: 4 for each register, and one more where the page ends; 2 for a pointer across two pages;
   7 words of code.  The rest is a margin. */
constexpr int kMaxCompleted = 48;

class CompletedAccesses
{
public:
	bool isEmpty() const { return num_ == 0; }
	void clear() { num_ = 0; }
	/* Of the instruction at pc */
	void add(uint32_t pc, const CompletedAccess &a)
	{
		if (num_ < kMaxCompleted)
			list_[num_++] = a;
		else
			reportFull(pc);
	}
	/* The first one that this execution didn't use yet */
	CompletedAccess *find(uint32_t addr, unsigned size, bool isWrite, bool isFetch)
	{
		for (int i = 0; i < num_; i++)
		{
			CompletedAccess &a = list_[i];
			if (!a.isUsed && a.addr == addr && a.size == size && a.isWrite == isWrite &&
				a.isFetch == isFetch)
				return &a;
		}
		return nullptr;
	}
	/* A read of memory gave v.  What was there before the writes that the handler did, and that
	   this execution hasn't come to yet? */
	uint32_t withoutLaterWrites(uint32_t addr, unsigned size, uint32_t v) const
	{
		for (int i = 0; i < num_; i++)
		{
			const CompletedAccess &a = list_[i];
			if (!a.hasOldValue || a.isUsed) continue;
			for (unsigned j = 0; j < size; j++)
			{
				const uint32_t offset = addr + j - a.addr;
				if (offset >= a.size) continue;
				const unsigned shift = 8 * (size - 1 - j);
				const uint32_t old = (a.oldValue >> (8 * (a.size - 1 - offset))) & 0xFF;
				v = (v & ~(uint32_t{0xFF} << shift)) | (old << shift);
			}
		}
		return v;
	}
	/* The instruction starts again */
	void rewind()
	{
		for (int i = 0; i < num_; i++)
			list_[i].isUsed = false;
	}

private:
	/* This access will be done twice, or its bus error comes back for ever */
	static void reportFull(uint32_t pc)
	{
		static std::optional<uint32_t> s_lastPC;
		if (std::exchange(s_lastPC, pc) == pc) return;
		std::fprintf(stderr,
					 "Error: the instruction at $%08X has more than %d accesses: "
					 "it can't start again after a bus error\n",
					 pc, kMaxCompleted);
	}

	std::array<CompletedAccess, kMaxCompleted> list_;
	int num_ = 0;
};

struct LateWrite
{
	uint32_t addr;
	uint32_t value;
	uint8_t size;
};

/* What is left of a command that the Mac gave to the host (see GuestCommandScope) */
struct HostCommand
{
	/* What it wrote where no page was */
	std::vector<LateWrite> lateWrites;
	size_t numDone = 0; /* of them */

	/* What get_vm_block() already read */
	uint32_t inputAddr = 0;
	size_t inputSize = 0;
	std::vector<uint8_t> input;

	bool isEmpty() const { return lateWrites.empty() && inputSize == 0; }
};

/* What the stack frame of a bus error can't hold.  It has our number for it. */
struct SuspendedState
{
	uint32_t token = 0;
	CompletedAccesses completed;
	bool isTracePending = false; /* the fault was while stacking the frame of a trace */
	uint32_t tracedPC = 0;
	std::optional<uint32_t> oldValue; /* where a write was refused */
	HostCommand command;
};

} // namespace

/* Many more than the bus errors that can be handled at the same time.  The oldest are lost, as some
   are never resumed: their program was stopped. */
static std::array<SuspendedState, 512> s_suspended;
static uint32_t s_lastToken = 0;

static CompletedAccesses s_completed;
static HostCommand s_command;
/* The next instruction, or the current one, comes from the RTE of a bus error */
static bool s_isResuming = false;
/* The handler did the whole TAS, CAS or CAS2: nothing goes to memory */
static bool s_isDiscarding = false;
/* The MATC would hide some accesses: don't use it */
static bool s_isSlowPathForced = false;
/* By MOVES, or -1 */
static int s_forcedFunctionCode = -1;

static void LeaveResumedInstruction()
{
	s_completed.clear();
	if (!s_command.isEmpty()) s_command = {};
	s_isResuming = false;
	s_isDiscarding = false;
	s_isSlowPathForced = false;
}

/* ── Memory ───────────────────────────────────────────── */

static constexpr unsigned kFunctionCodeCpuSpace = 7;

static unsigned DataFunctionCode()
{
	if (s_forcedFunctionCode >= 0) return static_cast<unsigned>(s_forcedFunctionCode);
	return V_regs.s ? 5 : 1;
}

static unsigned ProgramFunctionCode()
{
	return V_regs.s ? 6 : 2;
}

/* The others, such as the debugger, see 0 where there is nothing */
static bool CanFault()
{
	return s_cpuAccess || s_isHostCommand;
}

[[noreturn]] static void RaiseAccessFault(uint32_t addr, unsigned size, bool isWrite, uint32_t data)
{
	throw AccessFault{
		addr, static_cast<uint8_t>(size), isWrite, false, static_cast<uint8_t>(DataFunctionCode()),
		data};
}

static Mmu68030::Translation Translate(uint32_t addr, unsigned functionCode,
									   Mmu68030::Access access)
{
	return CanFault() ? s_mmu.translate(addr, functionCode, access)
					  : s_mmu.peek(addr, functionCode);
}

/* The addresses after p's start that are contiguous in memory */
static uint32_t ContiguousMask(const ATTer *p)
{
	const uint32_t m = p->usemask & ~p->cmpmask;
	return m & ~(m + 1);
}

static void FillMATC(MATCp matc, ATTEntryPtr p, uint32_t addr, const Mmu68030::Translation &t)
{
	if (g_watchpointActive || s_isSlowPathForced || !CanFault()) return;
	if (t.blockMask == 0xFFFFFFFF)
	{
		SetUpMATC(matc, p);
		return;
	}
	const uint32_t offsetMask = t.blockMask & ContiguousMask(p);
	matc->cmpmask = ~offsetMask & ~t.ignoredMask;
	matc->cmpvalu = addr & matc->cmpmask;
	matc->usemask = offsetMask;
	matc->usebase = p->usebase + (t.physical & p->usemask & ~offsetMask);
}

/* The entry for the address.  Devices that change the memory map can ask to look again. */
static ATTEntryPtr FindPhysical(uint32_t physical)
{
	for (;;)
	{
		const ATTEntryPtr p = LocalFindATTel(physical);
		if ((p->Access & (kATTA_readreadymask | kATTA_writereadymask | kATTA_mmdvmask)) != 0 ||
			(p->Access & kATTA_ntfymask) == 0 || !LocalMemAccessNtfy(p))
			return p;
	}
}

static bool IsMissingCoprocessor(uint32_t functionCode, uint32_t addr);

/* In the CPU space there are only coprocessors, and ours has nothing to say */
static bool IsCpuSpaceEmpty(uint32_t addr)
{
	static constexpr uint32_t kCoprocessors = 2;
	return ((addr >> 16) & 0xF) != kCoprocessors ||
		   IsMissingCoprocessor(kFunctionCodeCpuSpace, addr);
}

static uint32_t ReadDevice(ATTEntryPtr p, uint32_t physical, unsigned size)
{
	if (size == 1) return LocalMMDV_Access(p, 0, false, true, physical) & 0xFF;
	const bool isWord = (physical & 1) == 0 && (size & 1) == 0;
	const unsigned step = isWord ? 2 : 1;
	uint32_t v = 0;
	for (unsigned i = 0; i < size; i += step)
		v = (v << (8 * step)) |
			(LocalMMDV_Access(p, 0, false, !isWord, physical + i) & (isWord ? 0xFFFF : 0xFF));
	return v;
}

static void WriteDevice(ATTEntryPtr p, uint32_t physical, unsigned size, uint32_t v)
{
	const bool isWord = (physical & 1) == 0 && (size & 1) == 0;
	const unsigned step = isWord ? 2 : 1;
	for (unsigned i = 0; i < size; i += step)
		(void)LocalMMDV_Access(p, (v >> (8 * (size - step - i))) & (isWord ? 0xFFFF : 0xFF), true,
							   !isWord, physical + i);
}

/* All in one page */
static uint32_t ReadPiece(uint32_t addr, unsigned size)
{
	if (s_cpuAccess)
	{
		if (s_isDiscarding) return 0;
		if (CompletedAccess *a = s_completed.find(addr, size, false, false))
		{
			a->isUsed = true;
			return a->value;
		}
	}
	const unsigned functionCode = DataFunctionCode();
	if (functionCode == kFunctionCodeCpuSpace)
	{
		if (IsCpuSpaceEmpty(addr)) RaiseAccessFault(addr, size, false, 0);
		return 0;
	}

	const auto t = Translate(addr, functionCode, Mmu68030::Access::Read);
	if (t.isValid)
	{
		const ATTEntryPtr p = FindPhysical(t.physical);
		if ((p->Access & kATTA_readreadymask) != 0)
		{
			if (size == 1)
				FillMATC(&V_regs.MATCrdB, p, addr, t);
			else if (((addr | size) & 1) == 0)
			{
				FillMATC(&V_regs.MATCrdW, p, addr, t);
				V_regs.MATCrdW.cmpmask |= 1;
			}
			const uint8_t *m = p->usebase + (t.physical & p->usemask);
			uint32_t v = 0;
			for (unsigned i = 0; i < size; i++)
				v = (v << 8) | m[i];
			return s_completed.isEmpty() ? v : s_completed.withoutLaterWrites(addr, size, v);
		}
		if ((p->Access & kATTA_mmdvmask) != 0)
		{
			const uint32_t v = ReadDevice(p, t.physical, size);
			if (s_cpuAccess)
				s_completed.add(s_instructionPC, {addr, v, static_cast<uint8_t>(size), false, false, true});
			return v;
		}
	}
	/* For a command, only a missing page: the System can bring it.  Where there is no hardware,
	   it sees 0, as on the other Macs.  Unlike an instruction, it may look at what the Mac left
	   unset, such as the name in a parameter block. */
	if (s_cpuAccess || (s_isHostCommand && !t.isValid)) RaiseAccessFault(addr, size, false, 0);
	return 0;
}

static void WritePiece(uint32_t addr, unsigned size, uint32_t v);

/* The command itself is over */
static void FinishHostCommand()
{
	if (s_command.isEmpty()) return;
	while (s_command.numDone < s_command.lateWrites.size())
	{
		const LateWrite w = s_command.lateWrites[s_command.numDone];
		WritePiece(w.addr, w.size, w.value);
		s_command.numDone++;
	}
	s_command = {};
}

/* All in one page */
static void WritePiece(uint32_t addr, unsigned size, uint32_t v)
{
	if (s_cpuAccess)
	{
		if (s_isDiscarding) return;
		if (CompletedAccess *a = s_completed.find(addr, size, true, false))
		{
			a->isUsed = true;
			FinishHostCommand();
			return;
		}
	}
	const unsigned functionCode = DataFunctionCode();
	if (functionCode == kFunctionCodeCpuSpace)
	{
		if (IsCpuSpaceEmpty(addr)) RaiseAccessFault(addr, size, true, v);
		return;
	}

	const auto t = Translate(addr, functionCode, Mmu68030::Access::Write);
	if (t.isValid)
	{
		const ATTEntryPtr p = FindPhysical(t.physical);
		if ((p->Access & kATTA_writereadymask) != 0)
		{
			if (size == 1)
				FillMATC(&V_regs.MATCwrB, p, addr, t);
			else if (((addr | size) & 1) == 0)
			{
				FillMATC(&V_regs.MATCwrW, p, addr, t);
				V_regs.MATCwrW.cmpmask |= 1;
			}
			uint8_t *m = p->usebase + (t.physical & p->usemask);
			for (unsigned i = 0; i < size; i++)
				m[i] = static_cast<uint8_t>(v >> (8 * (size - 1 - i)));
			return;
		}
		if ((p->Access & kATTA_mmdvmask) != 0)
		{
			WriteDevice(p, t.physical, size, v);
			/* Only now: it can fault too, if it's a command for the host */
			if (s_cpuAccess)
			{
				s_completed.add(s_instructionPC, {addr, v, static_cast<uint8_t>(size), true, false, true});
				FinishHostCommand();
			}
			return;
		}
		if ((p->Access & kATTA_readreadymask) != 0) return; /* ROM */
	}
	if (s_cpuAccess) RaiseAccessFault(addr, size, true, v);
	if (s_isHostCommand && !t.isValid)
		s_command.lateWrites.push_back({addr, v, static_cast<uint8_t>(size)});
}

/* How much of it is in the page of its first byte, and in the same block of the memory map: a page
   can be larger, and a small ROM repeats itself */
static unsigned SizeInPage(uint32_t addr, unsigned size)
{
	static constexpr uint32_t kSmallestBlockMask = 0xFFF;
	const uint32_t mask = s_mmu.pageMask() & kSmallestBlockMask;
	const uint32_t left = mask + 1 - (addr & mask);
	return left < size ? left : size;
}

static uint32_t Read030(uint32_t addr, unsigned size)
{
	const unsigned first = SizeInPage(addr, size);
	uint32_t v = ReadPiece(addr, first);
	if (first != size) v = (v << (8 * (size - first))) | ReadPiece(addr + first, size - first);
	if (g_debuggerActive && !s_isUnwatched) Debugger::instance()->memoryHook(addr, size, 'R');
	return v;
}

/* Raise now the fault that a write would raise.  An instruction that writes in several times
	must not stop in the middle: it would read again what it wrote. */
static void ProbePiece(uint32_t addr, unsigned size, uint32_t v, Mmu68030::Access access)
{
	if (!s_cpuAccess || s_isDiscarding) return;
	if (s_completed.find(addr, size, true, false) != nullptr) return;
	const auto t = s_mmu.translate(addr, DataFunctionCode(), access);
	if (t.isValid)
	{
		static constexpr uint32_t kSomething =
			kATTA_readreadymask | kATTA_writereadymask | kATTA_mmdvmask;
		if ((FindPhysical(t.physical)->Access & kSomething) != 0) return;
	}
	/* A read-modify-write stops at its first cycle, which reads */
	RaiseAccessFault(addr, size, access == Mmu68030::Access::Write, v);
}

static void Write030(uint32_t addr, unsigned size, uint32_t v)
{
	const unsigned first = SizeInPage(addr, size);
	if (first == size)
		WritePiece(addr, size, v);
	else
	{
		const unsigned rest = size - first;
		const uint32_t upper = v >> (8 * rest);
		const uint32_t lower = v & ((uint32_t{1} << (8 * rest)) - 1);
		ProbePiece(addr, first, upper, Mmu68030::Access::Write);
		ProbePiece(addr + first, rest, lower, Mmu68030::Access::Write);
		WritePiece(addr, first, upper);
		WritePiece(addr + first, rest, lower);
	}
	if (g_debuggerActive && !s_isUnwatched) Debugger::instance()->memoryHook(addr, size, 'W');
}

/* ── Instruction fetch ────────────────────────────────────

	Where the next word can't be read, the block of the PC is empty, on a word of our own.
	Nothing happens until an instruction needs it: the PC often goes past the end of a page
	for nothing, before a jump.
*/

/* The bus error handler gave the word */
static bool s_isFetchSupplied = false;

static bool IsBlockEmpty()
{
	return V_regs.pc_pLo == V_regs.fakeword;
}

/* A word was consumed.  Was there one? */
static void CheckFetched()
{
	if (IsBlockEmpty() && !s_isFetchSupplied && s_cpuAccess)
		throw AccessFault{V_regs.pc, 2, false, true, static_cast<uint8_t>(ProgramFunctionCode()),
						  0};
}

static void Recalc_PC_Block030()
{
	const uint32_t pc = m68k_getpc();
	s_isFetchSupplied = false;

	const auto t = s_cpuAccess ? s_mmu.translate(pc, ProgramFunctionCode(), Mmu68030::Access::Read)
							   : s_mmu.peek(pc, ProgramFunctionCode());
	if (t.isValid)
	{
		const ATTEntryPtr p = FindPhysical(t.physical);
		if ((p->Access & kATTA_readreadymask) != 0) [[likely]]
		{
			const uint32_t offsetMask = t.blockMask & ContiguousMask(p);
			V_pc_p = p->usebase + (t.physical & p->usemask);
			V_regs.pc_pLo = V_pc_p - (pc & offsetMask);
			V_pc_pHi = V_regs.pc_pLo + offsetMask + 1;
			V_regs.pc = pc - (pc & offsetMask);
			return;
		}
	}

	uint16_t word = 0x4AFC; /* ILLEGAL */
	if (const CompletedAccess *a = s_completed.find(pc, 2, false, true))
	{
		word = static_cast<uint16_t>(a->value);
		s_isFetchSupplied = true;
	}
	do_put_mem_word(V_regs.fakeword, word);
	V_pc_p = V_regs.pc_pLo = V_pc_pHi = V_regs.fakeword;
	V_regs.pc = pc;
}

/* The same addresses are elsewhere now, or are refused */
static void TranslationChanged()
{
	m68k_InvalidateMATC();
	Recalc_PC_Block();
}

/* The function codes are others */
static void SupervisorChanged()
{
	if (s_mmu.isActive()) TranslationChanged();
}

/* ── Instructions ─────────────────────────────────────── */

namespace
{

class ForcedFunctionCode
{
public:
	explicit ForcedFunctionCode(uint32_t functionCode)
	{
		s_forcedFunctionCode = static_cast<int>(functionCode & 7);
		s_isSlowPathForced = true;
		m68k_InvalidateMATC();
	}
	~ForcedFunctionCode()
	{
		s_forcedFunctionCode = -1;
		s_isSlowPathForced = wasSlowPathForced_;
	}

private:
	const bool wasSlowPathForced_ = s_isSlowPathForced;
};

} // namespace

/* Of an exception: the CPU isn't in supervisor mode yet */
static uint32_t ReadVector(uint32_t addr)
{
	static constexpr uint32_t kSupervisorData = 5;
	if (!s_is68030 || V_regs.s != 0 || !s_mmu.isActive()) return get_long(addr);
	const ForcedFunctionCode scope(kSupervisorData);
	return get_long(addr);
}

/* After its privilege and its first extension word */
static void DoMOVES030(uint16_t extra)
{
	const unsigned size = V_regs.CurDecOpY.v[0].ArgDat;
	const bool isWrite = (extra & 0x0800) != 0;
	uint32_t &reg = V_regs.regs[extra >> 12];

	V_regs.CurDecOpY.v[0].ArgDat = CurrentOpcode() & 0x3F;
	(void)DecodeModeRegister(size);
	const uint32_t addr = V_regs.ArgAddr.mem;

	const ForcedFunctionCode scope(isWrite ? V_regs.dfc : V_regs.sfc);
	const uint32_t mask = size == 4 ? 0xFFFFFFFF : (uint32_t{1} << (8 * size)) - 1;
	if (isWrite)
	{
		Write030(addr, size, reg & mask); /* after the address changed it, if it's the same */
		return;
	}
	const uint32_t v = Read030(addr, size);
	const bool isAddressRegister = (extra & 0x8000) != 0;
	if (isAddressRegister)
		reg = size == 1	  ? static_cast<uint32_t>(static_cast<int8_t>(v))
			  : size == 2 ? static_cast<uint32_t>(static_cast<int16_t>(v))
						  : v;
	else
		reg = (reg & ~mask) | v;
}

/* TAS, CAS and CAS2 read and write as one: what can't be written must stop them */
static void ProbeReadModifyWrite(uint32_t addr, unsigned size)
{
	if (!s_is68030) return;
	const unsigned first = SizeInPage(addr, size);
	ProbePiece(addr, first, 0, Mmu68030::Access::ReadModifyWrite);
	if (first != size) ProbePiece(addr + first, size - first, 0, Mmu68030::Access::ReadModifyWrite);
}

/* A bit field is written byte by byte, but all of it or nothing */
static void PutBitField(uint32_t addr, const uint8_t *bytes, unsigned size)
{
	for (unsigned i = 0; s_is68030 && i < size; i++)
		ProbePiece(addr + i, 1, bytes[i], Mmu68030::Access::Write);
	for (unsigned i = 0; i < size; i++)
		put_byte(addr + i, bytes[i]);
}

static void RefuseMmuInstruction()
{
	m68k_setpc(s_instructionPC + 2);
	DoCodeFdefault();
}

/* The function code in the last bits of the second word, or -1 */
static int MmuFunctionCode(uint16_t extra)
{
	const unsigned field = extra & 0x1F;
	if ((field & 0x18) == 0x10) return static_cast<int>(field & 7);
	if ((field & 0x18) == 0x08) return static_cast<int>(m68k_dreg(field & 7) & 7);
	if (field == 0) return static_cast<int>(V_regs.sfc);
	if (field == 1) return static_cast<int>(V_regs.dfc);
	return -1;
}

/* PMOVE between memory and TC, a root pointer, a transparent translation register or MMUSR */
static void DoPMOVE(uint16_t extra)
{
	enum
	{
		kTT0 = 0x02,
		kTT1 = 0x03,
		kTC = 0x10,
		kSRP = 0x12,
		kCRP = 0x13,
		kMMUSR = 0x18
	};
	const unsigned which = extra >> 10;
	const bool isToMemory = (extra & 0x0200) != 0;
	const bool isFlushDisabled = (extra & 0x0100) != 0;
	const bool isRoot = which == kSRP || which == kCRP;

	if ((extra & 0xFF) != 0 || (isFlushDisabled && (isToMemory || which == kMMUSR)))
		return RefuseMmuInstruction();
	switch (which)
	{
		case kTT0:
		case kTT1:
		case kTC:
		case kSRP:
		case kCRP:
		case kMMUSR:
			break;
		default:
			return RefuseMmuInstruction();
	}
	(void)DecodeModeRegister(isRoot ? 8 : 4);
	const uint32_t addr = V_regs.ArgAddr.mem;

	if (isToMemory)
	{
		if (which == kMMUSR)
			put_word(addr, s_mmu.status());
		else if (isRoot)
		{
			const Mmu68030::RootPointer &root = which == kSRP ? s_mmu.srp() : s_mmu.crp();
			put_long(addr, root.limit);
			put_long(addr + 4, root.table);
		}
		else
			put_long(addr, which == kTC ? s_mmu.tc() : s_mmu.tt(which & 1));
		return;
	}

	if (which == kMMUSR)
	{
		s_mmu.setStatus(static_cast<uint16_t>(get_word(addr)));
		return;
	}
	bool isRight = true;
	const uint32_t value = get_long(addr);
	if (isRoot)
	{
		const Mmu68030::RootPointer root{value, get_long(addr + 4)};
		isRight = which == kSRP ? s_mmu.setSRP(root) : s_mmu.setCRP(root);
	}
	else if (which == kTC)
		isRight = s_mmu.setTC(value);
	else
		s_mmu.setTT(which & 1, value);
	if (!isFlushDisabled) s_mmu.flushAll();
	TranslationChanged();
	if (!isRight) Exception(kMmuConfigurationVector);
}

/* PMOVE, PFLUSH, PLOAD and PTEST: the only ones left of those of the 68851 */
static void DoCodeMMU()
{
	if (0 == V_regs.s) return DoPrivilegeViolation();

	const uint16_t opcode = CurrentOpcode();
	const unsigned mode = (opcode >> 3) & 7, reg = opcode & 7;
	const bool hasAddress = mode == 2 || mode == 5 || mode == 6 || (mode == 7 && reg <= 1);
	if ((opcode & 0x01C0) != 0) return DoCodeFdefault();

	const uint16_t extra = nextiword_nm();
	const bool isRead = (extra & 0x0200) != 0;
	const int functionCode = MmuFunctionCode(extra);

	static constexpr uint16_t kFlushAll = 0x2400;
	if (extra == kFlushAll)
	{
		s_mmu.flushAll();
		TranslationChanged();
		return;
	}
	if ((extra & 0xFF00) == 0x3000 && functionCode >= 0) /* PFLUSH fc,#mask */
	{
		s_mmu.flush(static_cast<unsigned>(functionCode), (extra >> 5) & 7);
		TranslationChanged();
		return;
	}
	if (!hasAddress) return RefuseMmuInstruction();

	switch (extra >> 13)
	{
		case 0:
		case 2:
		case 3:
			DoPMOVE(extra);
			return;
		case 1:
			if (functionCode < 0) break;
			if ((extra & 0xFF00) == 0x3800) /* PFLUSH fc,#mask,<ea> */
			{
				(void)DecodeModeRegister(4);
				s_mmu.flush(static_cast<unsigned>(functionCode), (extra >> 5) & 7,
							V_regs.ArgAddr.mem);
				TranslationChanged();
				return;
			}
			if ((extra & 0xFDE0) == 0x2000) /* PLOAD */
			{
				(void)DecodeModeRegister(4);
				s_mmu.load(V_regs.ArgAddr.mem, static_cast<unsigned>(functionCode), !isRead);
				TranslationChanged();
				return;
			}
			break;
		case 4: /* PTEST */
		{
			const int level = (extra >> 10) & 7;
			const bool hasRegister = (extra & 0x0100) != 0;
			const unsigned addressRegister = (extra >> 5) & 7;
			if (functionCode < 0 || (!hasRegister && addressRegister != 0) ||
				(level == 0 && hasRegister))
				break;
			(void)DecodeModeRegister(4);
			const uint32_t addr = V_regs.ArgAddr.mem;
			if (level == 0)
				s_mmu.testCache(addr, static_cast<unsigned>(functionCode), !isRead);
			else
			{
				const uint32_t descriptor =
					s_mmu.testTables(addr, static_cast<unsigned>(functionCode), level);
				if (hasRegister) m68k_areg(addressRegister) = descriptor;
			}
			return;
		}
		default:
			break;
	}
	RefuseMmuInstruction();
}

/* ── Bus errors ───────────────────────────────────────── */

namespace
{

/* What the instructions change, as it was before the current one */
struct CpuState
{
	std::array<uint32_t, 16> regs;
	uint32_t pc;
	uint8_t lazyFlagKind, lazyXFlagKind, lazyFlagZSavedKind;
	uint32_t lazyFlagArgSrc, lazyFlagArgDst, lazyXFlagArgSrc, lazyXFlagArgDst;
	uint32_t intmask;
	flagtype t1, t0, s, m, x, n, z, v, c;
	uint32_t usp, isp, msp;
	bool isFpuExceptionPending, isFpuReset;
};

/* Where the CPU is when a fault comes */
enum class Phase : uint8_t
{
	Between, /* two instructions: a trace or an interrupt */
	Fetch,	 /* of the opcode */
	Instruction
};

/* The status word of the frame, SSW (8-28) */
constexpr uint16_t kFaultStageB = 0x4000;
constexpr uint16_t kRerunStageB = 0x1000;
constexpr uint16_t kFaultData = 0x0100;
constexpr uint16_t kReadModifyWriteCycle = 0x0080;
constexpr uint16_t kReadCycle = 0x0040;

/* Offsets in the frame (8-34) */
constexpr uint32_t kFrameStatus = 0x0A;
constexpr uint32_t kFrameStageB = 0x0E;
constexpr uint32_t kFrameAddress = 0x10;
constexpr uint32_t kFrameStageBAddress = 0x24;
constexpr uint32_t kFrameInput = 0x2C;
constexpr uint32_t kFrameVersion = 0x36;
constexpr uint32_t kFrameToken = 0x38; /* ours, in the registers that are internal to the chip */
constexpr uint32_t kFramePC = 0x3C;
constexpr uint32_t kFrameOldStatus = 0x40;
constexpr uint32_t kFrameLastWord = 0x5A;

} // namespace

static CpuState s_start;
static Phase s_phase = Phase::Between;
/* The first instruction of the handler of a bus or address error */
static bool s_isHandlerStarting = false;

static void SaveState(CpuState &to)
{
	std::memcpy(to.regs.data(), V_regs.regs, sizeof(V_regs.regs));
	to.pc = m68k_getpc();
	to.lazyFlagKind = V_regs.LazyFlagKind;
	to.lazyXFlagKind = V_regs.LazyXFlagKind;
	to.lazyFlagZSavedKind = V_regs.LazyFlagZSavedKind;
	to.lazyFlagArgSrc = V_regs.LazyFlagArgSrc;
	to.lazyFlagArgDst = V_regs.LazyFlagArgDst;
	to.lazyXFlagArgSrc = V_regs.LazyXFlagArgSrc;
	to.lazyXFlagArgDst = V_regs.LazyXFlagArgDst;
	to.intmask = V_regs.intmask;
	to.t1 = V_regs.t1;
	to.t0 = V_regs.t0;
	to.s = V_regs.s;
	to.m = V_regs.m;
	to.x = V_regs.x;
	to.n = V_regs.n;
	to.z = V_regs.z;
	to.v = V_regs.v;
	to.c = V_regs.c;
	to.usp = V_regs.usp;
	to.isp = V_regs.isp;
	to.msp = V_regs.msp;
	to.isFpuExceptionPending = fpu_dat.isExceptionPending;
	to.isFpuReset = fpu_dat.isReset;
}

static void RestoreFlags(const CpuState &from)
{
	V_regs.LazyFlagKind = from.lazyFlagKind;
	V_regs.LazyXFlagKind = from.lazyXFlagKind;
	V_regs.LazyFlagZSavedKind = from.lazyFlagZSavedKind;
	V_regs.LazyFlagArgSrc = from.lazyFlagArgSrc;
	V_regs.LazyFlagArgDst = from.lazyFlagArgDst;
	V_regs.LazyXFlagArgSrc = from.lazyXFlagArgSrc;
	V_regs.LazyXFlagArgDst = from.lazyXFlagArgDst;
	V_regs.x = from.x;
	V_regs.n = from.n;
	V_regs.z = from.z;
	V_regs.v = from.v;
	V_regs.c = from.c;
}

/* The PC block isn't valid after it, only the PC */
static void RestoreState(const CpuState &from)
{
	std::memcpy(V_regs.regs, from.regs.data(), sizeof(V_regs.regs));
	RestoreFlags(from);
	V_regs.intmask = from.intmask;
	V_regs.t1 = from.t1;
	V_regs.t0 = from.t0;
	V_regs.s = from.s;
	V_regs.m = from.m;
	V_regs.usp = from.usp;
	V_regs.isp = from.isp;
	V_regs.msp = from.msp;
	fpu_dat.isExceptionPending = from.isFpuExceptionPending;
	fpu_dat.isReset = from.isFpuReset;
	V_regs.pc = from.pc;
	V_pc_p = V_regs.pc_pLo;
}

/* Of TAS, CAS or CAS2.  For the handler, that must do all of it. */
static bool IsReadModifyWriteOpcode(uint16_t opcode)
{
	const bool isTAS = (opcode & 0xFFC0) == 0x4AC0;
	const bool isCAS = (opcode & 0xF9C0) == 0x08C0 && (opcode & 0x0600) != 0;
	return isTAS || isCAS;
}

/* What memory has where a write was refused, if it can be read */
static std::optional<uint32_t> OldValue(const AccessFault &fault)
{
	if (!fault.isWrite || fault.functionCode == kFunctionCodeCpuSpace) return std::nullopt;
	const auto t = s_mmu.peek(fault.addr, fault.functionCode);
	if (!t.isValid) return std::nullopt;
	const ATTer *p = FindPhysical(t.physical);
	if ((p->Access & kATTA_readreadymask) == 0) return std::nullopt;
	const uint8_t *m = p->usebase + (t.physical & p->usemask);
	uint32_t v = 0;
	for (unsigned i = 0; i < fault.size; i++)
		v = (v << 8) | m[i];
	/* The handler of an earlier fault can have written there too */
	return s_completed.withoutLaterWrites(fault.addr, fault.size, v);
}

/* 0, without any state to keep */
static uint32_t Suspend(bool isTracePending, std::optional<uint32_t> oldValue)
{
	if (s_completed.isEmpty() && s_command.isEmpty() && !isTracePending && !oldValue) return 0;
	if (++s_lastToken == 0) s_lastToken = 1;
	SuspendedState &state = s_suspended[s_lastToken % s_suspended.size()];
	state.token = s_lastToken;
	state.completed = s_completed;
	state.isTracePending = isTracePending;
	state.tracedPC = s_instructionPC;
	state.oldValue = oldValue;
	state.command = std::move(s_command);
	s_command = {};
	return s_lastToken;
}

static LongFaultFrame FrameFor(const AccessFault &fault, bool isReadModifyWrite, uint32_t token)
{
	LongFaultFrame f;
	if (fault.isFetch)
	{
		f.status = kFaultStageB | kRerunStageB;
		f.stageBAddress = fault.addr;
	}
	else
	{
		static constexpr uint16_t kSizes[] = {0, 1, 2, 3, 0}; /* a long is 0 */
		f.status =
			static_cast<uint16_t>(kFaultData | (kSizes[fault.size] << 4) | fault.functionCode);
		if (!fault.isWrite) f.status |= kReadCycle;
		if (isReadModifyWrite) f.status |= kReadModifyWriteCycle;
		f.address = fault.addr;
		f.output = fault.data;
	}
	f.token = token;
	f.pc = s_start.pc;
	f.oldStatus = f.status;
	return f;
}

static void TakeAccessFault(const AccessFault &fault)
{
	const bool isPointer = std::exchange(s_isReadingPointer, false);
	char what[64];
	std::snprintf(what, sizeof(what), "bus error: %s $%08X",
				  fault.isFetch	  ? "instruction at"
				  : fault.isWrite ? "write at"
								  : "read at",
				  fault.addr);
	DIAG(BUS, "%s, PC $%08X, function code %u%s\n", what, s_start.pc, fault.functionCode,
		 s_phase == Phase::Between ? ", between two instructions" : "");
	if (fault.isFetch && s_isHandlerStarting && s_phase != Phase::Between)
	{
		Halt("a", what);
		return;
	}

	const bool isBetween = s_phase == Phase::Between;
	const bool isReadModifyWrite = s_phase == Phase::Instruction && !isPointer &&
								   IsReadModifyWriteOpcode(CurrentOpcode());
	if (isBetween) /* they are of the instruction before */
	{
		s_completed.clear();
		s_command = {};
	}
	const uint32_t token = Suspend(isBetween && V_regs.TracePending, OldValue(fault));

	RestoreState(s_start);
	s_coprocessorFault.reset();
	LeaveResumedInstruction();
	TranslationChanged();

	V_MaxCyclesToGo -= (50 * kCycleScale + 4 * RD_AVG_XTRA_CYC + 7 * WR_AVG_XTRA_CYC);
	s_faultFrame = FrameFor(fault, isReadModifyWrite, token);
	try
	{
		Exception(kBusErrorVector);
		s_isHandlerStarting = true;
	}
	catch (const AccessFault &)
	{
		Halt("a", what);
	}
	catch (const AddressError &)
	{
		Halt("a", what);
	}
}

/* ── RTE from a bus error ─────────────────────────────── */

/* Nothing if it's a format error.  Nothing changes yet, as the frame itself can be in a page that
   isn't there. */
static std::optional<ReturnFrame> ReadReturnFrame(uint32_t frame)
{
	static constexpr uint16_t kOurVersion = 0;
	if ((get_word(frame + kFrameVersion) >> 12 & 0xF) != kOurVersion) return std::nullopt;
	ReturnFrame f;
	(void)get_word(frame + kFrameLastWord);
	f.status = static_cast<uint16_t>(get_word(frame + kFrameStatus));
	f.stageB = static_cast<uint16_t>(get_word(frame + kFrameStageB));
	f.address = get_long(frame + kFrameAddress);
	f.stageBAddress = get_long(frame + kFrameStageBAddress);
	f.input = get_long(frame + kFrameInput);
	f.token = get_long(frame + kFrameToken);
	f.pc = get_long(frame + kFramePC);
	f.oldStatus = static_cast<uint16_t>(get_word(frame + kFrameOldStatus));
	return f;
}

/* The next instruction is the one that was interrupted */
static void ResumeFrom(const ReturnFrame &f, uint32_t pc)
{
	/* The handler goes elsewhere: nothing of this instruction is left */
	if (pc != f.pc) return;

	LeaveResumedInstruction();
	SuspendedState &state = s_suspended[f.token % s_suspended.size()];
	std::optional<uint32_t> oldValue;
	if (f.token != 0 && state.token == f.token)
	{
		if (state.isTracePending)
		{
			V_regs.TracePending = true;
			s_instructionPC = state.tracedPC;
			return;
		}
		s_completed = state.completed;
		s_completed.rewind();
		oldValue = state.oldValue;
		s_command = std::exchange(state.command, {});
	}

	const uint16_t cleared = f.oldStatus & ~f.status;
	if ((cleared & kFaultData) != 0)
	{
		if ((f.oldStatus & kReadModifyWriteCycle) != 0)
			s_isDiscarding = true;
		else
		{
			const unsigned sizeBits = (f.oldStatus >> 4) & 3;
			s_completed.add(f.pc, {f.address, f.input, static_cast<uint8_t>(sizeBits == 0 ? 4 : sizeBits),
							 (f.oldStatus & kReadCycle) == 0, false, false, oldValue.has_value(),
							 oldValue.value_or(0)});
		}
	}
	if ((cleared & kRerunStageB) != 0)
		s_completed.add(f.pc, {f.stageBAddress, f.stageB, 2, false, true, false});

	s_isResuming = true;
	if (s_isDiscarding || !s_completed.isEmpty())
	{
		s_isSlowPathForced = true;
		m68k_InvalidateMATC();
	}
}

/* ── The loop ─────────────────────────────────────────── */

namespace
{

/* A disk was inserted: the Mac's driver wants to know, as if by an interrupt */
struct DiskEvent
{
	uint32_t routine;
	uint32_t data;
};

} // namespace

static std::deque<DiskEvent> s_diskEvents;

static void Step030()
{
	uint16_t cycles;
	DecOpYR y;
	func_pointer_t d;

	SaveState(s_start);
	/* Before the opcode is read: that can fault, and what the last instruction did isn't for this one */
	const bool isResumed = std::exchange(s_isResuming, false);
	if (!isResumed) s_completed.clear();
	s_phase = Phase::Fetch;
	DecodeNextInstruction(&d, &cycles, &y);
	V_MaxCyclesToGo -= cycles;
	V_regs.CurDecOpY = y;
	if (BeforeInstruction()) [[unlikely]]
	{
		UnDecodeNextInstruction(cycles);
		SaveState(s_start);
		DecodeNextInstruction(&d, &cycles, &y);
		V_MaxCyclesToGo -= cycles;
		V_regs.CurDecOpY = y;
	}
	s_instructionPC = m68k_getpc() - 2;
	if (g_debuggerActive)
	{
		/* It can have changed everything */
		SaveState(s_start);
		s_start.pc = s_instructionPC;
	}

	s_phase = Phase::Instruction;
	d();
	s_isHandlerStarting = false;
	if (isResumed)
	{
		if (s_isDiscarding && !s_isResuming)
		{
			/* The handler left the results where the instruction would have */
			std::memcpy(V_regs.regs, s_start.regs.data(), 8 * sizeof(uint32_t));
			RestoreFlags(s_start);
		}
		/* An RTE can have resumed another one */
		if (!s_isResuming) LeaveResumedInstruction();
	}
}

/* False if the CPU is waiting */
static bool RunSome030()
{
	if (V_regs.Halted) [[unlikely]]
	{
		WaitHalted();
		return false;
	}

	/* The flags of what is pending go after the frame is on the stack: it can fault */
	if (!s_isResuming)
	{
		s_phase = Phase::Between;
		if (V_regs.TracePending)
		{
			SaveState(s_start);
			V_MaxCyclesToGo -= (34 * kCycleScale + 4 * RD_AVG_XTRA_CYC + 3 * WR_AVG_XTRA_CYC);
			Exception(9);
			V_regs.TracePending = false;
		}
		if (V_regs.ExternalInterruptPending)
		{
			SaveState(s_start);
			DoCheckExternalInterruptPending();
			V_regs.ExternalInterruptPending = false;
		}
		if (!s_diskEvents.empty())
		{
			SaveState(s_start);
			const DiskEvent event = s_diskEvents.front();
			ExceptionTo(event.routine, 0);
			m68k_areg(7) -= 4;
			put_long(m68k_areg(7), event.data);
			s_diskEvents.pop_front();
		}
	}
	if (V_regs.Stopped) return false;

	const bool isFlowTraced = V_regs.t1 == 0 && V_regs.t0 != 0;
	if (V_regs.t1 != 0 || isFlowTraced)
	{
		s_flowChanged = false;
		do_trace(); /* after one instruction */
	}
	/* At least one, for the trace.  The next opcode isn't read before it's needed: it could
	   fault, and a trace or an interrupt comes first. */
	/* After a resumed instruction, look again at what is pending: it had to wait for it */
	const bool isResuming = s_isResuming;
	do
		Step030();
	while (V_MaxCyclesToGo > 0 && !isResuming);
	if (isFlowTraced && !s_flowChanged) V_regs.TracePending = false;
	return true;
}

static void AddressErrorTaken030()
{
	LeaveResumedInstruction();
	s_isHandlerStarting = true;
}

static void Reset030()
{
	s_mmu.reset();
	s_mmu.flushAll();
	s_diskEvents.clear();
	LeaveResumedInstruction();
	s_phase = Phase::Between;
	s_isHandlerStarting = false;
}
