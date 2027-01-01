/*
	test_faults_68030.cpp — The bus errors of the 68030: an instruction that meets pages that
	aren't there must do, in the end, what it does when they are.

	The expected frames are from the MC68030 User's Manual, section 8: the page numbers are its
	own.
*/

#include "bare_machine.h"
#include "guest/flush_volumes.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace
{

/* 32 pages of 4K, all of the RAM: IS = 15, TIA = 5 */
constexpr uint32_t kTC = 0x80CF5000;
constexpr uint32_t kPageTable = 0x1E000;
constexpr uint32_t kRegisters = 0x0E00; /* what PMOVE loads */
constexpr uint32_t kPage = 1, kWP = 4;

/* The pages of the tests */
constexpr uint32_t kSource = 0x4FFE;	  /* across two pages */
constexpr uint32_t kDestination = 0x6FFE; /* too */
constexpr uint32_t kPointers = 0x9FFE;
constexpr uint32_t kUserStack = 0xA008; /* and the page before */
constexpr uint32_t kDevicePage = 0xB000;
constexpr uint32_t kTested = 0xD000; /* the instruction is before and after */
constexpr uint32_t kSupervisorStackPage = 1;
constexpr uint16_t kTraceCount = 0x0E40;

/* Bits of the status word of a frame (8-28) */
constexpr uint16_t kFB = 0x4000, kRB = 0x1000, kDF = 0x0100, kRM = 0x0080, kRW = 0x0040;

class PagedMachine : public BareMachine
{
public:
	explicit PagedMachine(bool hasFpu = false) : BareMachine(CpuKind::M68030, hasFpu) { map(); }

	void map()
	{
		for (uint32_t page = 0; page < 32; page++)
			long_(kPageTable + page * 4, (page << 12) | kPage);
		long_(kPageTable + (kDevicePage >> 12) * 4, kDevice | kPage);
		long_(kRegisters, 0x7FFF0002);
		long_(kRegisters + 4, kPageTable);
		long_(kRegisters + 8, kTC);
	}
	void remove(uint32_t page) { long_(entry(page), longAt(entry(page)) & ~kPage); }
	void restore(uint32_t page) { long_(entry(page), (longAt(entry(page)) & ~kWP) | kPage); }
	void protect(uint32_t page) { long_(entry(page), longAt(entry(page)) | kWP); }
	bool isPresent(uint32_t page) const { return (longAt(entry(page)) & kPage) != 0; }

	/* Load CRP and TC */
	PagedMachine &enable()
	{
		op({0xF039, 0x4C00, 0x0000, kRegisters, 0xF039, 0x4000, 0x0000, kRegisters + 8});
		return *this;
	}

private:
	static uint32_t entry(uint32_t page) { return kPageTable + (page & 31) * 4; }
};

uint16_t statusOf(const BareMachine &m, uint32_t frame)
{
	return m.wordAt(frame + 0x0A);
}

uint32_t faultAddress(const BareMachine &m, uint32_t frame)
{
	return (statusOf(m, frame) & kFB) != 0 ? m.longAt(frame + 0x24) : m.longAt(frame + 0x10);
}

struct Instruction
{
	std::string name;
	int numWordsBefore; /* that are in the page before kTested */
	std::vector<uint16_t> code;
};

/* They run with:
   A0 = source, A1 = destination, A2 = pointers, A3 = device, A4 = between, A7 = user stack,
   D0 = $01234567, D1 = 3, D2 = $89ABCDEF, D3 = the long at the source, D4 = $FEDCBA98 */
const std::vector<Instruction> kInstructions = {
	{"MOVE.L (A0),(A1)", 1, {0x2290}},
	{"MOVE.L (A0)+,(A1)+", 0, {0x22D8}},
	{"MOVE.L -(A0),-(A1)", 1, {0x2320}},
	{"MOVE.W 1(A0),1(A1)", 2, {0x3368, 0x0001, 0x0001}},
	{"MOVE.L #imm,d16(A1)", 2, {0x237C, 0x1234, 0x5678, 0x0001}},
	{"MOVE.L abs,abs", 2, {0x23F9, 0x0000, 0x4FFF, 0x0000, 0x6FFD}},
	{"ADD.L D0,1(A1)", 1, {0xD1A9, 0x0001}},
	{"ADDQ.L #1,(A1)", 0, {0x5291}},
	{"NEG.L (A1)", 0, {0x4491}},
	{"ADDX.L -(A0),-(A1)", 1, {0xD388}},
	{"ABCD -(A0),-(A1)", 1, {0xC308}},
	{"CMPM.L (A0)+,(A1)+", 1, {0xB388}},
	{"ROXL.W 1(A1)", 1, {0xE5E9, 0x0001}},
	{"BSET #3,1(A1)", 1, {0x08E9, 0x0003, 0x0001}},
	{"MOVEM.L D0-D4/A0-A2,-(A7)", 1, {0x48E7, 0xF8E0}},
	{"MOVEM.L (A0)+,D0-D7", 1, {0x4CD8, 0x00FF}},
	{"MOVEM.L (A0),A0-A2", 1, {0x4CD0, 0x0700}},
	{"MOVEP.L D0,0(A1)", 1, {0x01C9, 0x0000}},
	{"MOVEP.L 0(A0),D5", 1, {0x0B48, 0x0000}},
	{"LINK A5,#-8", 1, {0x4E55, 0xFFF8}},
	{"PEA ([0,A2],D1.L*4,4)", 1, {0x4872, 0x1D22, 0x0000, 0x0004}},
	{"MOVE.L ([A2],D1.L),(A1)", 2, {0x22B2, 0x1911}},
	{"JSR over", 2, {0x4EB9, 0x0000, kTested + 0x20}},
	{"BSR.W over", 1, {0x6100, 0x0020}},
	{"BSR.L over", 2, {0x61FF, 0x0000, 0x0020}},
	{"Bcc.W taken", 1, {0x6600, 0x0020}},
	{"Bcc.W not taken", 1, {0x6700, 0x0020}},
	{"Bcc.L not taken", 2, {0x67FF, 0x0000, 0x0020}},
	{"DBF D1,over", 1, {0x51C9, 0x0020}},
	{"BFEXTU (A0){3:32},D5", 1, {0xE9D0, 0x50C0}},
	{"BFINS D0,(A1){3:32}", 1, {0xEFD1, 0x00C0}},
	{"BFCHG (A1){5:20}", 1, {0xEAD1, 0x0154}},
	{"UNPK -(A0),-(A1),#$3030", 1, {0x8388, 0x3030}},
	{"CHK2.L (A0),D0", 1, {0x04D0, 0x0000}},
	{"MOVE.W CCR,(A1)", 1, {0x42D1}},
	{"NOT.L ([0,A2])", 2, {0x46B2, 0x0161, 0x0000}},
	/* With a device: each access must be done once */
	{"MOVE.B (A3),(A1)+", 0, {0x12D3}},
	{"MOVE.L (A3),1(A1)", 1, {0x2353, 0x0001}},
	{"MOVE.L 1(A0),(A3)", 1, {0x26A8, 0x0001}},
	{"BSET #0,(A3)", 1, {0x08D3, 0x0000}},
	{"MOVEM.L (A4),D0-D7", 1, {0x4CD4, 0x00FF}},
	{"MOVEM.L D0-D7,(A4)", 1, {0x48D4, 0x00FF}},
	{"MOVE.B (A3),-(A7)", 0, {0x1F13}},
	/* Registers that are both an address and an operand */
	{"MOVEM.L all,-(A1)", 1, {0x48E1, 0xFFFF}},
	{"MOVEM.L (A0)+,D0-D3/A0-A2", 1, {0x4CD8, 0x070F}},
	{"MOVEM.W (A0)+,D0-D7", 1, {0x4C98, 0x00FF}},
	{"MOVEA.L (A0)+,A0", 1, {0x2058}},
	{"MOVE.L (A0)+,(A0)", 1, {0x2098}},
	{"MOVE.L (A0)+,(A0)+", 1, {0x20D8}},
	{"MOVE.L (A1)+,-(A1)", 1, {0x2319}},
	{"MOVE.L A7,-(A7)", 1, {0x2F0F}},
	{"MOVE.L (A7)+,-(A1)", 1, {0x231F}},
	{"LINK.L A5,#-8", 2, {0x480D, 0xFFFF, 0xFFF8}},
	{"UNLK A5", 1, {0x4E5D}},
	{"SUBX.L -(A0),-(A1)", 1, {0x9388}},
	{"SBCD -(A0),-(A1)", 1, {0x8308}},
	{"PACK -(A0),-(A1),#0", 1, {0x8348, 0x0000}},
	{"ASL.W (A1)", 1, {0xE1D1}},
	{"SNE (A1)+", 1, {0x56D9}},
	{"BFFFO (A0){3:32},D5", 1, {0xEDD0, 0x50C0}},
	{"BFSET (A1){3:32}", 1, {0xEED1, 0x00C0}},
	{"MULS.L (A0),D4:D5", 1, {0x4C10, 0x5C04}},
	{"DIVU.L (A0),D4:D5", 1, {0x4C50, 0x5404}},
	{"ADD.L (A0)+,D0", 1, {0xD098}},
	/* More devices, some with memory in the same instruction */
	{"CLR.L (A3)", 1, {0x4293}},
	{"TST.L (A3)+", 1, {0x4A9B}},
	{"MOVE.L (A3)+,(A1)", 1, {0x229B}},
	{"NOT.W (A3)", 1, {0x4653}},
	{"ADD.L D0,(A3)", 1, {0xD193}},
	{"MOVEP.L 0(A4),D0", 1, {0x014C, 0x0000}},
	{"MOVEP.L D0,0(A4)", 1, {0x01CC, 0x0000}},
	{"BFINS D0,(A3){3:32}", 1, {0xEFD3, 0x00C0}},
	{"MOVE.L (A4)+,2(A4)", 1, {0x295C, 0x0002}},
	{"MOVE.L 4(A4),4(A4)", 2, {0x296C, 0x0004, 0x0004}},
	{"MOVE.L (A3),(A3)", 1, {0x2693}},
	{"MOVE.W (A3)+,(A3)+", 1, {0x36DB}},
	{"ADDX.L -(A3),-(A3)", 1, {0xD78B}},
	{"CMPM.W (A3)+,(A3)+", 1, {0xB74B}},
	{"MOVEM.L (A3)+,D0-D7", 1, {0x4CDB, 0x00FF}},
	{"MOVEM.W D0-D7,-(A3)", 1, {0x48A3, 0xFF00}},
};
/* TAS and the others: the handler that does the access itself would have to do it all */
const std::vector<Instruction> kReadModifyWrites = {
	{"TAS (A1)+", 0, {0x4AD9}},
	{"CAS.L D3,D0,(A0)", 1, {0x0ED0, 0x0003}},
	{"CAS.L D1,D0,1(A0)", 2, {0x0EE8, 0x0001, 0x0001}},
	{"CAS2.L D3:D3,D0:D2,(A0):(A0)", 1, {0x0EFC, 0x8003, 0x8083}},
	{"CAS2.L D3:D1,D0:D2,(A0):(A1)", 1, {0x0EFC, 0x8003, 0x9081}},
};
const std::vector<Instruction> kFpuInstructions = {
	{"FMOVE.D (A0),FP1", 1, {0xF210, 0x5480}},
	{"FMOVE.X FP0,(A1)", 1, {0xF211, 0x6800}},
	{"FMOVE.P FP0,(A1){#5}", 1, {0xF211, 0x6C05}},
	{"FADD.S (A0)+,FP0", 1, {0xF218, 0x4422}},
	{"FMOVEM FP0-FP3,-(A7)", 1, {0xF227, 0xE00F}},
	{"FMOVEM (A0)+,FP2-FP3", 1, {0xF218, 0xD030}},
	{"FMOVEM FPCR/FPSR/FPIAR,-(A7)", 1, {0xF227, 0xBC00}},
	{"FBNE.W over", 1, {0xF28E, 0x0020}},
	{"FSGT (A1)", 1, {0xF251, 0x0012}},
	{"FMOVE.X (A3),FP0", 1, {0xF213, 0x4800}},
	{"FMOVE.D FP0,(A3)", 1, {0xF213, 0x7400}},
	{"FMOVE.D FP0,(A4)", 1, {0xF214, 0x7400}},
	{"FMOVE.L FP0,(A1)+", 1, {0xF219, 0x6000}},
	{"FMOVE.X FP0,-(A1)", 1, {0xF221, 0x6800}},
	{"FMOVEM (A0)+,FPSR/FPIAR", 1, {0xF218, 0x8C00}},
	{"FDBNE D1,over", 1, {0xF249, 0x000E, 0x0020}},
	{"FADD.X (A4),FP1", 1, {0xF214, 0x48A2}},
	{"FMUL.D (A0)+,FP0", 1, {0xF218, 0x5423}},
	{"FMOVEM FP0-FP3,(A4)", 1, {0xF214, 0xF0F0}},
	{"FMOVEM (A4),FP0-FP3", 1, {0xF214, 0xD0F0}},
	{"FSINCOS.X (A0),FP2:FP1", 1, {0xF210, 0x48B2}},
	/* The most accesses that one instruction can do: see kMaxCompleted */
	{"FMOVEM ([0.L,A2],0.L),FP0-FP7", 0, {0xF232, 0xD0FF, 0x0173, 0, 0, 0, 0}},
	{"FMOVEM FP0-FP7,([0.L,A2],0.L)", 0, {0xF232, 0xF0FF, 0x0173, 0, 0, 0, 0}},
};

struct Outcome
{
	Result result;
	std::vector<uint8_t> memory;
	std::string deviceLog;
	int numBusErrors;
	uint32_t pc;
};

/* Empty if they are the same */
std::string difference(const Outcome &a, const Outcome &b)
{
	std::string s;
	const auto add = [&s](const std::string &what, uint32_t x, uint32_t y)
	{
		char text[64];
		std::snprintf(text, sizeof(text), " %08X, not %08X; ", x, y);
		if (x != y && s.size() < 300) s += what + text;
	};
	for (int i = 0; i < 8; i++)
	{
		add("D" + std::to_string(i), a.result.d[i], b.result.d[i]);
		add("A" + std::to_string(i), a.result.a[i], b.result.a[i]);
	}
	add("PC", a.pc, b.pc);
	add("CCR", static_cast<uint32_t>(a.result.ccr), static_cast<uint32_t>(b.result.ccr));
	add("exception", static_cast<uint32_t>(a.result.exception),
		static_cast<uint32_t>(b.result.exception));
	for (size_t i = 0; i < a.memory.size(); i++)
	{
		if (a.memory[i] != b.memory[i]) add("byte " + std::to_string(i), a.memory[i], b.memory[i]);
	}
	if (a.deviceLog != b.deviceLog) s += "device " + a.deviceLog + ", not " + b.deviceLog;
	return s;
}

enum class Handler
{
	MapsThePage,
	DoesTheAccess
};

/* What the bus error handler of a system does with the frame */
void handle(PagedMachine &m, uint32_t frame, Handler handler)
{
	const uint16_t status = statusOf(m, frame);
	const uint32_t addr = faultAddress(m, frame);
	const bool isDevice = (addr >> 12) == (kDevicePage >> 12);
	if (handler == Handler::MapsThePage || isDevice)
	{
		m.restore(addr >> 12);
		return;
	}

	/* 8-29 and 8-30 */
	if ((status & kFB) != 0)
	{
		m.word_(frame + 0x0E, m.wordAt(addr));
		m.word_(frame + 0x0A, status & ~kRB);
		return;
	}
	const int size = ((status >> 4) & 3) == 0 ? 4 : (status >> 4) & 3;
	if ((status & kRW) != 0)
	{
		uint32_t v = 0;
		for (int i = 0; i < size; i++)
			v = (v << 8) | m.ram()[addr + i];
		m.long_(frame + 0x2C, v);
	}
	else
	{
		const uint32_t v = m.longAt(frame + 0x18);
		for (int i = 0; i < size; i++)
			m.byte_(addr + i, static_cast<uint8_t>(v >> (8 * (size - 1 - i))));
	}
	m.word_(frame + 0x0A, status & ~kDF);
}

struct Scenario
{
	uint32_t absent = 0; /* a bit per page */
	uint32_t isProtected = 0;
	Handler handler = Handler::MapsThePage;
	bool isWarm = false; /* the pages were read before */
	bool isTraced = false;
};

constexpr uint32_t kUsedPages[] = {4, 5, 6, 7, 9, 0xA, 0xB, 0xC, 0xD};

Outcome runScenario(PagedMachine &m, const Instruction &instruction, const Scenario &scenario,
					bool isFpu)
{
	m.clear();
	m.map();
	m.device();
	for (uint32_t i = 0; i < 64; i++)
	{
		m.byte_(kSource - 32 + i, static_cast<uint8_t>(0x11 + i * 7));
		m.byte_(kDestination - 32 + i, static_cast<uint8_t>(0x23 + i * 5));
		m.byte_(kUserStack - 32 + i, static_cast<uint8_t>(0x35 + i * 3));
	}
	m.long_(kPointers, kSource - 1);

	/* The code, and where it can go */
	uint32_t at = kTested - instruction.numWordsBefore * 2;
	const uint32_t start = at;
	for (const uint16_t w : instruction.code)
		m.word_(at, w), at += 2;
	/* It ends in a page that is always there: at one of two addresses */
	const auto finish = [&m, isFpu](uint32_t from, uint32_t end)
	{
		m.word_(from, 0x4EF8); /* JMP */
		m.word_(from + 2, static_cast<uint16_t>(end));
		const uint16_t trap = end == 0x3000 ? 0x4E40 : 0x4E41; /* #0 or #1: their handlers loop */
		if (isFpu) /* FMOVEM FP0-FP7,$3800 ; FMOVEM FPCR/FPSR/FPIAR,$3870: compared as memory */
			for (const uint32_t w : {0xF239, 0xF0FF, 0x0000, 0x3800, 0xF239, 0xBC00, 0x0000, 0x3870})
				m.word_(end, static_cast<uint16_t>(w)), end += 2;
		m.word_(end, trap);
	};
	finish(at, 0x3000);
	for (uint32_t i = 0x1C; i < 0x24; i += 2)
		m.word_(kTested + i, 0x4E71);
	finish(kTested + 0x24, 0x3020);

	m.begin();
	m.enable();
	m.setA(0, kUserStack).op({0x4E60}); /* USP */
	m.setA(0, kSource).setA(1, kDestination).setA(2, kPointers).setA(3, kDevicePage);
	m.setA(4, kDevicePage - 6);
	m.setD(0, 0x01234567).setD(1, 3).setD(2, 0x89ABCDEF).setD(3, m.longAt(kSource));
	m.setD(4, 0xFEDCBA98).setD(5, 5).setD(6, 6).setD(7, 7).setA(5, 0x5555).setA(6, 0x6666);
	if (isFpu) /* FP0 to FP3 */
		m.op({0xF200, 0x4000, 0xF202, 0x4080, 0xF204, 0x4100, 0xF201, 0x4180});
	const uint16_t sr = scenario.isTraced ? 0x8000 : 0;
	if (scenario.isWarm)
	{
		/* In user mode: MOVE #0,SR ; TST.B of each page ; TRAP #0, and its handler goes there */
		m.op({0x46FC, sr});
		for (uint32_t page : {4u, 5u, 6u, 7u, 9u, 0xAu})
			m.op({0x4A39, 0x0000, static_cast<uint16_t>(page << 12)});
		m.op({0x4EF9, 0x0000, static_cast<uint16_t>(start)});
	}
	else /* RTE: MOVE.W #0,-(A7) ; PEA start ; MOVE.W #sr,-(A7) ; RTE */
		m.op({0x3F3C, 0x0000, 0x4879, 0x0000, static_cast<uint16_t>(start), 0x3F3C, sr, 0x4E73});

	for (const uint32_t page : kUsedPages)
	{
		if ((scenario.absent >> page & 1) != 0) m.remove(page);
		if ((scenario.isProtected >> page & 1) != 0) m.protect(page);
	}
	m.onBusError = [&](uint32_t frame) { handle(m, frame, scenario.handler); };
	m.handler(9, {0x5278, kTraceCount, 0x4E73}); /* ADDQ.W #1,kTraceCount ; RTE */

	Outcome o;
	o.result = m.runFor(1200);
	o.numBusErrors = m.numBusErrors;
	o.pc = m68k_getPC_public();
	o.deviceLog = g_deviceLog;
	o.memory.assign(m.ram(), m.ram() + 0x20000);
	/* Not the frames, nor the tables */
	std::fill_n(o.memory.begin() + (kSupervisorStackPage << 12), 0x1000, uint8_t{0});
	std::fill_n(o.memory.begin() + kPageTable, 0x80, uint8_t{0});
	return o;
}

bool isUsed(const Outcome &reference, PagedMachine &m, const Instruction &instruction,
			uint32_t page, bool isFpu)
{
	(void)reference;
	Scenario s;
	s.absent = 1u << page;
	return runScenario(m, instruction, s, isFpu).numBusErrors > 0;
}

void checkAll(PagedMachine &m, const std::vector<Instruction> &instructions, bool isFpu,
			  std::initializer_list<Handler> handlers)
{
	g_isDeviceCounting = true;
	for (const Instruction &instruction : instructions)
	{
		CAPTURE(instruction.name);
		const Outcome reference = runScenario(m, instruction, {}, isFpu);
		CHECK(reference.numBusErrors == 0);
		CHECK(reference.result.exception == (reference.pc == kHandlers + 32 * 2 ? 32 : 33));
		const Outcome tracedReference = runScenario(m, instruction, {.isTraced = true}, isFpu);
		CHECK(tracedReference.memory[kTraceCount + 1] >= 2);

		/* All the combinations of the pages it needs */
		std::vector<uint32_t> pages;
		for (const uint32_t page : kUsedPages)
			if (isUsed(reference, m, instruction, page, isFpu)) pages.push_back(page);
		CHECK_FALSE(pages.empty());
		for (uint32_t subset = 1; subset < (1u << pages.size()); subset++)
		{
			Scenario s;
			for (size_t i = 0; i < pages.size(); i++)
				if ((subset >> i & 1) != 0) s.absent |= 1u << pages[i];
			CAPTURE(s.absent);
			for (const Handler handler : handlers)
			{
				CAPTURE(static_cast<int>(handler));
				s.handler = handler;
				s.isTraced = false;
				const Outcome o = runScenario(m, instruction, s, isFpu);
				s.isTraced = true;
				const Outcome traced = runScenario(m, instruction, s, isFpu);
				CHECK(difference(traced, tracedReference) == "");
				CHECK(o.numBusErrors > 0);
				CHECK(o.numBusErrors < 100);
				CHECK(difference(o, reference) == "");
			}
		}

		/* The same with pages that can be read, and were */
		for (uint32_t subset = 1; subset < 64; subset++)
		{
			Scenario s;
			s.isWarm = true;
			for (uint32_t i = 0; i < 6; i++)
				if ((subset >> i & 1) != 0) s.isProtected |= 1u << kUsedPages[i];
			CAPTURE(s.isProtected);
			for (const Handler handler : handlers)
			{
				CAPTURE(static_cast<int>(handler));
				s.handler = handler;
				const Outcome o = runScenario(m, instruction, s, isFpu);
				CHECK(o.numBusErrors < 100);
				CHECK(difference(o, reference) == "");
			}
		}
	}
	g_isDeviceCounting = false;
}

} // namespace

TEST_CASE("68030 faults: any pages can be missing, for any instruction")
{
	PagedMachine m;
	checkAll(m, kInstructions, false, {Handler::MapsThePage, Handler::DoesTheAccess});
}

TEST_CASE("68030 faults: TAS, CAS and CAS2")
{
	PagedMachine m;
	checkAll(m, kReadModifyWrites, false, {Handler::MapsThePage});
}

TEST_CASE("68030 faults: the FPU")
{
	PagedMachine m(true);
	checkAll(m, kFpuInstructions, true, {Handler::MapsThePage, Handler::DoesTheAccess});
}

/* ── The frames ───────────────────────────────────────── */

namespace
{

/* What the first bus error of a program left.  The program goes on, with the page mapped. */
struct FirstFault
{
	Result result{};
	uint16_t sr = 0, status = 0, format = 0;
	uint32_t pc = 0, address = 0, output = 0, stageB = 0;
	int num = 0;
};

struct Setup
{
	uint32_t a0 = 0x5010;
	uint32_t d0 = 0;
	bool isUser = false;
	std::vector<uint32_t> absent = {5};
	std::vector<uint32_t> isProtected = {};
};

/* Where the code starts */
constexpr uint32_t kCodeStart = kCode + 6 + 6 + 16 + 4;

FirstFault firstFault(PagedMachine &m, const Setup &setup, std::initializer_list<uint16_t> code)
{
	m.map();
	for (const uint32_t page : setup.absent)
		m.remove(page);
	for (const uint32_t page : setup.isProtected)
		m.protect(page);
	m.begin();
	m.setA(0, setup.a0).setD(0, setup.d0);
	m.enable();
	m.op({0x46FC, static_cast<uint16_t>(setup.isUser ? 0 : 0x2700)}); /* MOVE #,SR */
	m.op(code);
	FirstFault f;
	m.onBusError = [&](uint32_t frame)
	{
		if (f.num++ == 0)
		{
			f.sr = m.wordAt(frame);
			f.pc = m.longAt(frame + 2);
			f.format = m.wordAt(frame + 6);
			f.status = statusOf(m, frame);
			f.address = m.longAt(frame + 0x10);
			f.output = m.longAt(frame + 0x18);
			f.stageB = m.longAt(frame + 0x24);
		}
		m.restore(faultAddress(m, frame) >> 12);
	};
	f.result = m.run();
	m.onBusError = nullptr;
	return f;
}

} // namespace

TEST_CASE("68030 frames: what a refused read or write leaves (8-28, 8-34)")
{
	PagedMachine m;
	m.long_(0x5010, 0x12345678);

	/* MOVE.L (A0),D0, in user mode: a long is size 0, and the function code is 1 */
	FirstFault f = firstFault(m, {.isUser = true}, {0x2010});
	CHECK(f.result.exception == 0);
	CHECK(f.result.d[0] == 0x12345678);
	CHECK(f.num == 1);
	CHECK(f.format == 0xB008);
	CHECK(f.pc == kCodeStart);
	CHECK((f.sr & 0xFF00) == 0);
	CHECK(f.status == (kDF | kRW | 1));
	CHECK(f.address == 0x5010);

	/* MOVE.B (A0),D0, in supervisor mode */
	f = firstFault(m, {}, {0x1010});
	CHECK(f.status == (kDF | kRW | 0x10 | 5));
	CHECK((f.sr & 0xFF00) == 0x2700);

	/* MOVE.W D0,(A0): the data is on the right */
	f = firstFault(m, {.d0 = 0xABCD8765}, {0x3080});
	CHECK(f.status == (kDF | 0x20 | 5));
	CHECK(f.output == 0x8765);
	CHECK(m.wordAt(0x5010) == 0x8765);

	/* A write to a page that can be read: MOVE.L D0,(A0) */
	f = firstFault(m, {.d0 = 0x89ABCDEF, .absent = {}, .isProtected = {5}}, {0x2080});
	CHECK(f.status == (kDF | 5));
	CHECK(f.output == 0x89ABCDEF);
	CHECK(m.longAt(0x5010) == 0x89ABCDEF);

	/* The rest of a long, in the next page: 3 bytes and 1 */
	f = firstFault(m, {.a0 = 0x4FFD}, {0x2010});
	CHECK(f.status == (kDF | kRW | 0x10 | 5));
	CHECK(f.address == 0x5000);
	f = firstFault(m, {.a0 = 0x4FFF}, {0x2010});
	CHECK(f.status == (kDF | kRW | 0x30 | 5));
	CHECK(f.address == 0x5000);
}

TEST_CASE("68030 frames: an instruction that isn't there (8-28)")
{
	PagedMachine m;
	/* JMP $5010, and there MOVEQ #7,D0 ; JMP $3000 */
	m.long_(0x5010, 0x70074EF8);
	m.word_(0x5014, 0x3000);
	m.word_(0x3000, 0x4E40);
	FirstFault f = firstFault(m, {}, {0x4EF9, 0x0000, 0x5010});
	CHECK(f.num == 1);
	CHECK(f.format == 0xB008);
	CHECK(f.status == (kFB | kRB));
	CHECK(f.pc == 0x5010);
	CHECK(f.stageB == 0x5010);
	CHECK(f.result.exception == 32);
	CHECK(f.result.d[0] == 7);

	/* An extension word: the PC is that of the instruction.  MOVE.W #$1234,D0 */
	m.word_(0x4FFE, 0x303C);
	m.long_(0x5000, 0x12344E40);
	f = firstFault(m, {}, {0x4EF9, 0x0000, 0x4FFE});
	CHECK(f.num == 1);
	CHECK(f.pc == 0x4FFE);
	CHECK(f.stageB == 0x5000);
	CHECK(f.result.d[0] == 0x1234);
}

TEST_CASE("68030 frames: a jump before a page that isn't there doesn't need it")
{
	PagedMachine m;
	/* At $4FFC: JMP (A0) after a NOP.  $5000 is only after them. */
	m.long_(0x4FFC, 0x4E714ED0);
	m.word_(0x3000, 0x4E40);
	const FirstFault f = firstFault(m, {.a0 = 0x3000}, {0x4EF9, 0x0000, 0x4FFC});
	CHECK(f.num == 0);
	CHECK(f.result.exception == 32);
}

TEST_CASE("68030 frames: TAS sets RM, and the handler can do it all (8-30)")
{
	PagedMachine m;
	/* TAS (A0)+, in a page that can be read */
	FirstFault f = firstFault(m, {.absent = {}, .isProtected = {5}}, {0x4AD8});
	CHECK(f.status == (kDF | kRM | kRW | 0x10 | 5));
	CHECK(f.address == 0x5010);
	CHECK(f.result.a[0] == 0x5011);

	/* The handler clears DF, and changes the SR: the instruction doesn't touch the memory */
	m.byte_(0x5010, 0x11);
	m.map();
	m.protect(5);
	m.begin().setA(0, 0x5010).setD(0, 0x55);
	m.enable();
	m.op({0x4AD8, 0x42C2}); /* TAS (A0)+ ; MOVE CCR,D2 */
	m.onBusError = [&](uint32_t frame)
	{
		m.word_(frame + 0x0A, statusOf(m, frame) & ~kDF);
		m.word_(frame, 0x2700 | kFlagX | kFlagC);
	};
	const Result r = m.run();
	CHECK(m.numBusErrors == 1);
	CHECK((r.d[2] & 0xFF) == (kFlagX | kFlagC));
	CHECK(r.a[0] == 0x5011);
	CHECK(m.byteAt(0x5010) == 0x11);
	m.onBusError = nullptr;
}

TEST_CASE("68030 frames: the pointer to the operand of a TAS isn't a part of its cycle (8-29)")
{
	/* TAS ([A0]): the handler reads the pointer, and the instruction goes on */
	PagedMachine m;
	m.map();
	m.long_(0x5010, 0x6000);
	m.byte_(0x6000, 0x11);
	const FirstFault f = firstFault(m, {}, {0x4AF0, 0x0151});
	CHECK(f.status == (kDF | kRW | 5));
	CHECK(f.address == 0x5010);

	m.byte_(0x6000, 0x11);
	m.map();
	m.remove(5);
	m.begin().setA(0, 0x5010);
	m.enable().op({0x4AF0, 0x0151});
	m.onBusError = [&](uint32_t frame) { handle(m, frame, Handler::DoesTheAccess); };
	(void)m.run();
	m.onBusError = nullptr;
	CHECK(m.numBusErrors == 1);
	CHECK(m.byteAt(0x6000) == 0x91);
}

TEST_CASE("68030 faults: many that are never resumed don't lose an older one")
{
	/* MOVE.B device,$5000, then others: the device must be read once */
	PagedMachine m;
	m.map();
	m.remove(5);
	m.protect(6);
	m.word_(0x3000, 0x33C0); /* another program: MOVE.W D0,$6000 */
	m.long_(0x3002, 0x6000);
	m.device();
	std::vector<uint8_t> frameOfFirst(92);
	int num = 0;
	m.onBusError = [&](uint32_t frame)
	{
		static constexpr int kOthers = 90;
		if (num == 0) std::copy_n(m.ram() + frame, 92, frameOfFirst.begin());
		if (num++ < kOthers)
		{
			m.long_(frame + 2, 0x3000);
			return;
		}
		m.restore(5);
		std::ranges::copy(frameOfFirst, m.ram() + frame);
	};
	m.begin();
	m.enable().op({0x13F9, 0x0000, kDevicePage, 0x0000, 0x5000});
	const Result r = m.run();
	m.onBusError = nullptr;
	CHECK(r.exception == 0);
	CHECK(g_deviceLog.size() == 1);
}

TEST_CASE("68030: a small ROM repeats itself, for a long across its end too")
{
	BareMachine m(CpuKind::M68030);
	std::vector<uint8_t> rom(0x2000);
	rom[0] = 0xAB;
	rom[0x1FFD] = 0x12;
	rom[0x1FFE] = 0x34;
	rom[0x1FFF] = 0x56;
	ATTer ram{}, small{};
	ram.Access = kATTA_readwritereadymask;
	ram.cmpmask = 0x100000;
	ram.usemask = 0x1FFFF;
	ram.usebase = m.ram();
	small.Access = kATTA_readreadymask;
	small.cmpmask = 0xFFF00000;
	small.cmpvalu = 0x100000;
	small.usemask = 0x1FFF;
	small.usebase = rom.data();
	small.Next = &ram;
	SetHeadATTel(&small);

	/* Pages of 32K, and a root that is a page.  MOVE.L $101FFD,D0 */
	m.long_(kRegisters, 0x7FFF0001);
	m.long_(kRegisters + 4, 0);
	m.long_(kRegisters + 8, 0x80F08900);
	m.begin().op({0xF039, 0x4C00, 0x0000, kRegisters, 0xF039, 0x4000, 0x0000, kRegisters + 8});
	CHECK(m.op({0x2039, 0x0010, 0x1FFD}).run().d[0] == 0x123456AB);
}

TEST_CASE("68030: flushing the volumes, when the page below the stack isn't in memory")
{
	for (const uint32_t stack : {0x5010u, 0x5000u})
	{
		CAPTURE(stack);
		PagedMachine m;
		/* A list of one volume, -1, in a drive */
		m.long_(0x358, 0x3100);
		m.word_(0x360, 0); /* the File Manager isn't busy */
		m.long_(0x362, 0);
		m.word_(0x3100 + 8, 0x4244);
		m.word_(0x3100 + 72, 1);
		m.word_(0x3100 + 78, 0xFFFF);
		for (uint32_t a = 0x4F00; a < 0x5000; a += 2)
			m.word_(a, 0x4AFC);
		m.remove(4);
		m.onBusError = [&](uint32_t frame) { m.restore(faultAddress(m, frame) >> 12); };
		CHECK(guest::RequestFlush());
		m.begin().setA(0, stack).op({0x4E60}); /* USP */
		m.enable().op({0x46FC, 0x0000, 0xA860}); /* to user mode, WaitNextEvent */
		const Result r = m.run();
		m.onBusError = nullptr;
		CHECK(r.exception == 10); /* by our FlushVol */
		CHECK(m.numBusErrors == 1);
		CHECK(m.wordAt(stack - 84 + 22) == 0xFFFF);
		CHECK(m.longAt(stack - 4) == 0xA013A013);
		m.long_(0x358, 0); /* and forget it */
		CHECK_FALSE(guest::RequestFlush());
	}
}

TEST_CASE("68030 frames: a write that the handler did isn't read back")
{
	/* ADD.L D0,(A0)+, where the write is refused */
	PagedMachine m;
	m.map();
	m.protect(5);
	m.long_(0x5010, 1000);
	m.begin().setA(0, 0x5010).setD(0, 1);
	m.enable();
	m.op({0xD198}).op({0x2220}); /* and MOVE.L -(A0),D1 */
	m.onBusError = [&](uint32_t frame) { handle(m, frame, Handler::DoesTheAccess); };
	const Result r = m.run();
	m.onBusError = nullptr;
	CHECK(m.numBusErrors == 1);
	CHECK(r.d[1] == 1001);
}

TEST_CASE("68030: a frame with a wrong version or format is a format error (8-24)")
{
	BareMachine m(CpuKind::M68030);
	m.long_(kData + 2, 0x3000);
	m.word_(kData + 6, 0xB008);
	m.word_(0x3000, 0x4E40);
	/* A copy of a frame, made by software: RTE */
	CHECK(m.begin().setA(7, kData).op({0x4E73}).run().exception == 32);
	m.word_(kData + 0x36, 0x1000);
	CHECK(m.begin().setA(7, kData).op({0x4E73}).run().exception == 14);
	/* The short one */
	m.word_(kData, 0x2700);
	m.word_(kData + 6, 0xA008);
	const Result r = m.begin().setA(7, kData).op({0x4E73}).run();
	CHECK(r.exception == 32);
	CHECK(r.a[7] == kData + 32 - 8);
}

TEST_CASE("68030: a bus error in a bus error stops the processor (8-8)")
{
	/* Halted, it doesn't come back here, whatever the handler */
	const auto isHalted = [](PagedMachine &m)
	{
		const Result r = m.runFor(300);
		const uint32_t pc = m68k_getPC_public();
		const uint64_t count = g_instructionCount;
		m68k_go_nCycles(10000);
		return r.exception == 0 && pc == m68k_getPC_public() && count == g_instructionCount;
	};

	/* No memory for the frame: MOVEA.L #$6000,A7 ; TST.B $5000 */
	PagedMachine m;
	m.remove(5);
	m.begin().setA(7, 0x6000);
	m.enable().op({0x4A39, 0x0000, 0x5000});
	CHECK(isHalted(m));

	/* The handler isn't in memory */
	m.map();
	m.remove(5);
	m.remove(6);
	m.long_(8, 0x6000);
	m.begin();
	m.enable().op({0x4A39, 0x0000, 0x5000});
	CHECK(isHalted(m));

	/* But its data can be missing: the handler reads $7000, once.  Then it's in a loop. */
	m.map();
	m.remove(5);
	m.remove(7);
	m.word_(0x6000, 0x4A39);
	m.long_(0x6002, 0x00007000);
	m.begin();
	m.enable().op({0x4A39, 0x0000, 0x5000});
	CHECK(m.runFor(300).a[7] < 0x2000 - 92);
}

TEST_CASE("68030: an interrupt waits until the interrupted instruction ends (8-24)")
{
	PagedMachine m;
	m.map();
	m.remove(5);
	m.long_(0x5010, 0x12345678);
	m.begin().setA(0, 0x5010).setD(1, 0);
	m.enable();
	m.op({0x46FC, 0x2000});			/* MOVE #$2000,SR */
	m.op({0x2218, 0x4E71, 0x4E71}); /* MOVE.L (A0)+,D1 ; NOP ; NOP */
	m.onBusError = [&](uint32_t frame)
	{
		m.restore(faultAddress(m, frame) >> 12);
		m68k_setSR_public(0x2700); /* as handlers do.  The RTE allows it. */
		m.setInterrupt(1);
	};
	const Result r = m.run();
	m.onBusError = nullptr;
	CHECK(r.exception == 25);
	CHECK(r.d[1] == 0x12345678);
	CHECK(r.a[0] == 0x5014);
	CHECK(m.longAt(r.a[7] + 2) == kCode + 6 + 6 + 16 + 4 + 2);
}

namespace
{

/* MOVE.L (A0)+,D1 meets a missing page.  Then ADDQ.L #1,D2 ; BRA.S *-2 runs for ever.  Stops when
   the handler is about to return, with the page in memory and the interrupts off. */
void startLoopAfterFault(PagedMachine &m)
{
	m.map();
	m.remove(5);
	m.long_(0x5010, 0x12345678);
	m.begin().setA(0, 0x5010).setD(1, 0).setD(2, 0);
	m.enable();
	m.op({0x46FC, 0x2000}); /* MOVE #$2000,SR */
	m.op({0x2218, 0x5282, 0x60FC});
	m.handler(2, {0x60FE, 0xF000, 0x2400, 0x4E73}); /* BRA * ; PFLUSHA ; RTE */
	const uint32_t handler = m.longAt(8);
	m68k_reset();
	for (int i = 0; i < 100 && m68k_getPC_public() != handler; i++)
		m68k_go_nCycles(16 * kCycleScale);
	REQUIRE(m68k_getPC_public() == handler);
	m.restore(5);
	m68k_setSR_public(0x2700);
	m68k_setPC_public(handler + 2);
}

constexpr int kLongSlice = 100000 * kCycleScale;

} // namespace

TEST_CASE("68030: an interrupt comes right after the interrupted instruction, not later")
{
	PagedMachine m;
	startLoopAfterFault(m);
	m.setInterrupt(1); /* the RTE allows it */
	m68k_go_nCycles(kLongSlice);
	m.setInterrupt(0);
	uint32_t d[8], a[8];
	m68k_getRegs(d, a);
	CHECK(m68k_getPC_public() == kHandlers + 25 * 2);
	CHECK(d[1] == 0x12345678);
	CHECK(d[2] == 0);
}

TEST_CASE("68030: the Mac knows about a new disk right after the interrupted instruction")
{
	PagedMachine m;
	startLoopAfterFault(m);
	const uint32_t handler = m.longAt(8);
	for (int i = 0; i < 1000 && m68k_getPC_public() >= handler; i++)
		m68k_go_nCycles(kCycleScale);
	uint32_t d[8], a[8];
	m68k_getRegs(d, a);
	/* After the RTE, and before the instruction */
	REQUIRE(m68k_getPC_public() < handler);
	REQUIRE(d[1] == 0);
	DiskInsertedPsuedoException(kHandlers + 40 * 2, 1);
	m68k_go_nCycles(kLongSlice);
	m68k_getRegs(d, a);
	CHECK(m68k_getPC_public() == kHandlers + 40 * 2);
	CHECK(d[1] == 0x12345678);
	CHECK(d[2] == 0);
}

TEST_CASE("68030 faults: two instructions use a device, and the opcode of the second is missing")
{
	/* They are on both sides of the start of a page */
	const auto run = [](uint16_t first, uint16_t second, bool isMissing)
	{
		PagedMachine m;
		m.map();
		m.device();
		g_isDeviceCounting = true;
		std::string log;
		g_onDeviceWrite = [&log](uint32_t v) { log += " " + std::to_string(v & 0xFF); };
		m.word_(kTested - 2, first);
		m.word_(kTested, second);
		m.word_(kTested + 2, 0x4E40);
		if (isMissing) m.remove(kTested >> 12);
		m.begin().setA(3, kDevicePage).setD(1, 0x11).setD(2, 0x22);
		m.enable().op({0x4EF9, 0x0000, kTested - 2});
		m.onBusError = [&m](uint32_t frame) { m.restore(faultAddress(m, frame) >> 12); };
		const Result r = m.run();
		g_onDeviceWrite = nullptr;
		g_isDeviceCounting = false;
		CHECK(r.exception == 32);
		CHECK(m.numBusErrors == (isMissing ? 1 : 0));
		return g_deviceLog + log + ", D1 " + std::to_string(r.d[1]) + ", D2 " + std::to_string(r.d[2]);
	};
	struct Pair
	{
		const char *name;
		uint16_t first, second;
	};
	for (const Pair &p : {Pair{"MOVE.B (A3),D1 ; MOVE.B (A3),D2", 0x1213, 0x1413},
						  Pair{"MOVE.B D1,(A3) ; MOVE.B D2,(A3)", 0x1681, 0x1682},
						  Pair{"MOVE.B (A3),D1 ; MOVE.B D2,(A3)", 0x1213, 0x1682}})
	{
		CAPTURE(p.name);
		CHECK(run(p.first, p.second, true) == run(p.first, p.second, false));
	}
}

TEST_CASE("68030: the vectors and the frames are the supervisor's (8-5)")
{
	/* A long descriptor protects page 0 and 1 from the user, who does a TRAP #0 */
	PagedMachine m;
	for (uint32_t page = 0; page < 32; page++)
	{
		m.long_(kPageTable + page * 8, 0xFC00 | (page < 2 ? 0x100 : 0) | kPage);
		m.long_(kPageTable + page * 8 + 4, page << 12);
	}
	m.long_(kRegisters, 0x7FFF0003);
	m.word_(0x3000, 0x4E40);
	m.begin();
	m.enable();
	m.op({0x3F3C, 0x0000, 0x4879, 0x0000, 0x3000, 0x3F3C, 0x0000, 0x4E73});
	CHECK(m.run().exception == 32);

	/* And who can't read there: TST.B $1000 */
	m.word_(0x3000, 0x4A39);
	m.long_(0x3002, 0x00001000);
	CHECK(m.run().exception == 2);
	/* Nor run there */
	m.word_(0x3000, 0x4EF9);
	CHECK(m.run().exception == 2);
}

/* ── Commands to the host ─────────────────────────────── */

namespace
{

/* The program writes to the device, which does the command.  Returns how often it ran. */
class CommandMachine : public PagedMachine
{
public:
	Result command(std::function<void()> what)
	{
		begin();
		enable().op({0x33FC, 0x0001, 0x0000, kDevicePage}); /* MOVE.W #1,device */
		device();
		onBusError = [this](uint32_t frame)
		{
			faults.push_back(faultAddress(*this, frame));
			if (hasRoomForOne && faults.size() > 1) remove(faults[faults.size() - 2] >> 12);
			restore(faults.back() >> 12);
		};
		g_onDeviceWrite = [&, what](uint32_t)
		{
			const GuestCommandScope scope;
			numStarted++;
			what();
			numEnded++;
		};
		const Result r = run();
		g_onDeviceWrite = nullptr;
		onBusError = nullptr;
		return r;
	}

	int numStarted = 0, numEnded = 0;
	bool hasRoomForOne = false; /* a page that comes in takes the place of the latest one */
	std::vector<uint32_t> faults;
};

} // namespace

TEST_CASE("68030 host commands: what they read can be missing")
{
	CommandMachine m;
	m.long_(0x5000, 0x12345678);
	m.remove(5);
	uint32_t v = 0;
	CHECK(m.command([&] { v = get_vm_long(0x5000); }).exception == 0);
	CHECK(v == 0x12345678);
	CHECK(m.numStarted == 2);
	CHECK(m.numEnded == 1);
	CHECK(m.faults == std::vector<uint32_t>{0x5000});
}

TEST_CASE("68030 host commands: they aren't done again if the results have no place yet")
{
	CommandMachine m;
	m.remove(5);
	m.remove(6);
	const Result r = m.command(
		[]
		{
			put_vm_long(0x5FFE, 0x12345678);
			put_vm_word(0x4000, 0xABCD);
			put_vm_byte(0x6FFF, 0x99);
		});
	CHECK(r.exception == 0);
	CHECK(m.numStarted == 1);
	CHECK(m.longAt(0x5FFE) == 0x12345678);
	CHECK(m.wordAt(0x4000) == 0xABCD);
	CHECK(m.byteAt(0x6FFF) == 0x99);
	CHECK(m.faults == std::vector<uint32_t>{0x5FFE, 0x6000});
	CHECK(g_deviceLog == "W");
}

TEST_CASE("68030 host commands: a large read goes on where it was")
{
	CommandMachine m;
	m.hasRoomForOne = true;
	for (uint32_t page = 4; page < 8; page++)
	{
		m.byte_(page << 12, static_cast<uint8_t>(page));
		m.remove(page);
	}
	std::vector<uint8_t> v(0x4000);
	const Result r = m.command(
		[&]
		{
			get_vm_block(0x4000, v);
			put_vm_byte(0x4001, 0x77);
			put_vm_byte(0x3000, v[0x3000]);
		});
	CHECK(r.exception == 0);
	CHECK(m.faults == std::vector<uint32_t>{0x4000, 0x5000, 0x6000, 0x7000, 0x4001});
	CHECK(m.numEnded == 1);
	CHECK(v[0] == 4);
	CHECK(v[0x3000] == 7);
	CHECK(m.byteAt(0x3000) == 7);
	CHECK(m.byteAt(0x4001) == 0x77);
}

TEST_CASE("68030 host commands: where a logical address is, and how far")
{
	CommandMachine m;
	m.long_(kPageTable + 5 * 4, 0x8000 | kPage);
	m.remove(6);
	uint32_t size = 0x4000, physical = 0;
	const Result r = m.command([&] { CHECK(m68k_translate(0x5432, false, size, physical)); });
	CHECK(r.exception == 0);
	CHECK(physical == 0x8432);
	CHECK(size == 0x1000 - 0x432);

	/* Without a command, nothing can fault */
	CHECK_FALSE(m68k_translate(0x6000, false, size, physical));
	CHECK(get_vm_long(0x6000) == 0);

	CHECK(m.command([&] { m68k_translate(0x6000, true, size, physical); }).exception == 0);
	CHECK(m.faults == std::vector<uint32_t>{0x6000});
}

TEST_CASE("68030 host commands: where there is no hardware, they see 0")
{
	CommandMachine m;
	m.hole();
	m.long_(kPageTable + 5 * 4, kHole | kPage);
	uint32_t v = 1;
	const Result r = m.command(
		[&]
		{
			v = get_vm_long(0x5000);
			put_vm_long(0x5000, 0x12345678);
		});
	CHECK(r.exception == 0);
	CHECK(v == 0);
	CHECK(m.numStarted == 1);
	CHECK(m.faults.empty());
}

TEST_CASE("68030 host commands: a look never brings a page")
{
	CommandMachine m;
	m.long_(0x5000, 0x12345678);
	m.remove(5);
	uint32_t looked = 1, read = 0;
	const Result r = m.command(
		[&]
		{
			{
				const GuestLookScope look;
				looked = get_vm_long(0x5000);
			}
			read = get_vm_long(0x5000);
		});
	CHECK(r.exception == 0);
	CHECK(m.numStarted == 2);
	CHECK(m.faults == std::vector<uint32_t>{0x5000});
	CHECK(looked == 0x12345678); /* the second time */
	CHECK(read == 0x12345678);
}
