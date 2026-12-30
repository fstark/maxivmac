/*
	test_cpu.cpp — Runs real 68000/68020 code on the CPU core, on its own.

	The core is linked with 128 KB of RAM and nothing else: no ROM, no devices.
	Each test assembles a few opcodes by hand, runs them, and looks at the
	registers. Where it is cheap, the result is compared with a slow, obvious
	model over many values instead of with a few constants.
*/

#include "core/common.h"
#include "core/machine_config.h"
#include "cpu/disasm.h"
#include "cpu/m68k.h"
#include "debugger/debugger.h"
#include "guest/flush_volumes.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

/* ── What the core expects from the rest of the emulator ── */

bool g_debuggerActive = false;
bool g_watchpointActive = false;

Debugger *Debugger::instance()
{
	return nullptr;
}
bool Debugger::instructionHook(uint32_t)
{
	return false;
}
bool Debugger::trapHook(uint16_t)
{
	return false;
}
void Debugger::memoryHook(uint32_t, uint32_t, char) {}
void Debugger::addressErrorHook(uint32_t, const std::string &) {}
void Debugger::haltHook(const std::string &) {}

void CustomReset() {}
/* What a device sees: one letter per access */
static std::string s_deviceLog;
uint32_t MMDV_Access(ATTEntryPtr, uint32_t, bool writeMem, bool, uint32_t)
{
	s_deviceLog += writeMem ? 'W' : 'R';
	return 0;
}
bool MemAccessNtfy(ATTEntryPtr)
{
	return false;
}

void dbglog_writeln(char *) {}
void dbg_printf(const char *, ...) {}
void dbglog_writeHex(uint32_t) {}
void dbglog_writeCStr(char *) {}
void dbglog_writeReturn() {}
void dbglog_writelnNum(char *, int32_t) {}
void ScriptCaptureText(std::string_view, std::string_view) {}

/* ── A bare machine ───────────────────────────────────── */

namespace
{

constexpr uint32_t kCode = 0x1000;
constexpr uint32_t kData = 0x4000;
constexpr uint32_t kHandlers = 0x0800; /* one BRA * per exception vector */
constexpr uint32_t kLongHandlers = 0x8000;
constexpr uint32_t kDevice = 0x100000;

constexpr int kFlagC = 1, kFlagV = 2, kFlagZ = 4, kFlagN = 8, kFlagX = 16;

struct Result
{
	uint32_t d[8];
	uint32_t a[8];
	int ccr;
	int exception; /* vector number, 0 if the code ran to its end */
};

class BareMachine
{
public:
	explicit BareMachine(bool is68020, bool hasFpu = false)
	{
		config_.use68020 = is68020;
		config_.emFPU = hasFpu;
		config_.emMMU = false;

		att_.Access = kATTA_readwritereadymask;
		att_.usemask = sizeof(ram_) - 1;
		att_.usebase = ram_;

		MINEM68K_Init(&ipl_, &config_);
		clear();
		SetHeadATTel(&att_);
	}

	/* The memory as it was at the start.  A new machine takes much longer. */
	void clear()
	{
		std::memset(ram_, 0, sizeof(ram_));
		long_(0, 0x2000);
		long_(4, kCode);
		for (uint32_t v = 2; v < 256; v++)
		{
			long_(v * 4, kHandlers + v * 2);
			word_(kHandlers + v * 2, 0x60FE);
		}
	}

	void word_(uint32_t addr, uint16_t w)
	{
		ram_[addr] = static_cast<uint8_t>(w >> 8);
		ram_[addr + 1] = static_cast<uint8_t>(w);
	}
	void long_(uint32_t addr, uint32_t l)
	{
		word_(addr, static_cast<uint16_t>(l >> 16));
		word_(addr + 2, static_cast<uint16_t>(l));
	}
	void byte_(uint32_t addr, uint8_t b) { ram_[addr] = b; }
	uint16_t wordAt(uint32_t addr) const
	{
		return static_cast<uint16_t>((ram_[addr] << 8) | ram_[addr + 1]);
	}
	uint32_t longAt(uint32_t addr) const
	{
		return (uint32_t{wordAt(addr)} << 16) | wordAt(addr + 2);
	}

	/* Start a new program */
	BareMachine &begin()
	{
		pc_ = kCode;
		return *this;
	}
	BareMachine &op(std::initializer_list<uint16_t> words)
	{
		for (uint16_t w : words)
		{
			word_(pc_, w);
			pc_ += 2;
		}
		return *this;
	}
	/* MOVE.L #v,Dn */
	BareMachine &setD(int n, uint32_t v)
	{
		return op({static_cast<uint16_t>(0x203C | (n << 9)), static_cast<uint16_t>(v >> 16),
				   static_cast<uint16_t>(v)});
	}
	/* MOVEA.L #v,An */
	BareMachine &setA(int n, uint32_t v)
	{
		return op({static_cast<uint16_t>(0x207C | (n << 9)), static_cast<uint16_t>(v >> 16),
				   static_cast<uint16_t>(v)});
	}
	/* MOVE #v,CCR */
	BareMachine &setCCR(int v) { return op({0x44FC, static_cast<uint16_t>(v)}); }

	/* What an exception handler runs, before it stops */
	BareMachine &handler(int vector, std::initializer_list<uint16_t> words)
	{
		uint32_t addr = kLongHandlers + vector * 32;
		long_(vector * 4, addr);
		for (uint16_t w : words)
		{
			word_(addr, w);
			addr += 2;
		}
		return *this;
	}

	/* A device at kDevice, which fills s_deviceLog */
	BareMachine &device()
	{
		att_.cmpmask = deviceAtt_.cmpmask = kDevice;
		deviceAtt_.cmpvalu = kDevice;
		deviceAtt_.Access = kATTA_mmdvmask;
		deviceAtt_.Next = &att_;
		SetHeadATTel(&deviceAtt_);
		s_deviceLog.clear();
		return *this;
	}

	/* Run from the start until the end of the program or an exception */
	Result run()
	{
		const uint32_t end = pc_;
		op({0x60FE}); /* BRA * */

		ipl_ = 0;
		m68k_reset();
		return resume(end);
	}

	/* How long an instruction takes on average, in clocks: how often does it run in 8000? */
	double clocks(uint32_t d0, std::initializer_list<uint16_t> code)
	{
		begin().setD(0, d0).setA(0, kData).setA(7, 0x1F000);
		const uint32_t start = pc_;
		while (pc_ < kData - 16)
			op(code);
		ipl_ = 0;
		m68k_reset();
		while (m68k_getPC_public() < start)
			m68k_go_nCycles(1);
		const uint32_t from = m68k_getPC_public();
		m68k_go_nCycles(8000 * kCycleScale);
		return 8000.0 * 2 * code.size() / (m68k_getPC_public() - from);
	}

	/* Where the processor is after the first instruction of the program */
	uint32_t pcAfterOne()
	{
		ipl_ = 0;
		m68k_reset();
		m68k_go_nCycles(1);
		return m68k_getPC_public();
	}

	/* Change the interrupt level, as the VIA does, then run on */
	Result interrupt(uint8_t level)
	{
		ipl_ = level;
		m68k_IPLchangeNtfy();
		return resume(pc_ - 2);
	}

private:
	Result resume(uint32_t end)
	{
		Result r{};
		r.exception = -1; /* never finished */
		for (int i = 0; i < 1000 && r.exception < 0; i++)
		{
			m68k_go_nCycles(16 * kCycleScale);
			const uint32_t pc = m68k_getPC_public();
			if (pc == end)
				r.exception = 0;
			else if (pc >= kHandlers && pc < kHandlers + 512)
				r.exception = static_cast<int>((pc - kHandlers) / 2);
		}
		r.ccr = m68k_getSR_public() & 0x1F;
		m68k_getRegs(r.d, r.a);
		return r;
	}

	MachineConfig config_{};
	ATTer att_{};
	ATTer deviceAtt_{};
	uint8_t ipl_ = 0;
	/* More than 64 KB, or a displacement that lost its sign would still work */
	uint8_t ram_[0x20000] = {};
	uint32_t pc_ = kCode;
};

/* ── Models ───────────────────────────────────────────── */

uint32_t sizeMask(int bits)
{
	return bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
}

int32_t signExtend(uint32_t v, int bits)
{
	const uint32_t sign = 1u << (bits - 1);
	v &= sizeMask(bits);
	return static_cast<int32_t>((v ^ sign) - sign);
}

enum ShiftKind
{
	kArith,
	kLogic,
	kRotateX,
	kRotate
};

struct Shifted
{
	uint32_t value;
	int ccr;
};

/* One bit at a time, as the manual describes it */
Shifted modelShift(ShiftKind kind, bool left, int bits, uint32_t v, int count, int x)
{
	const uint32_t msb = 1u << (bits - 1);
	int c = (kind == kRotateX) ? x : 0;
	int overflow = 0;
	v &= sizeMask(bits);
	for (int i = 0; i < count; i++)
	{
		const bool top = (v & msb) != 0;
		const bool out = left ? top : (v & 1) != 0;
		bool in = false;
		switch (kind)
		{
			case kArith:
				in = !left && top;
				break;
			case kLogic:
				break;
			case kRotateX:
				in = x != 0;
				break;
			case kRotate:
				in = out;
				break;
		}
		v = left ? ((v << 1) & sizeMask(bits)) | (in ? 1u : 0u) : (v >> 1) | (in ? msb : 0u);
		if (kind == kArith && left && ((v & msb) != 0) != top) overflow = 1;
		c = out;
		if (kind != kRotate) x = out;
	}
	return {v, (x ? kFlagX : 0) | ((v & msb) ? kFlagN : 0) | (v == 0 ? kFlagZ : 0) |
				   (overflow ? kFlagV : 0) | (c ? kFlagC : 0)};
}

const uint32_t kValues[] = {0,			1,			0x7F,		0x80,		0xFF,		0x7FFF,
							0x8000,		0xFFFF,		0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x12345678,
							0xA5A5A5A5, 0x5A5A5A5A, 0x40404040, 0x01010101};

const int kSizes[] = {8, 16, 32};

} // namespace

/* ── The X flag and shifts (CPU-1) ────────────────────── */

TEST_CASE("cpu: X from ASL survives a MOVE")
{
	BareMachine m(false);
	/* ASL.L #1,D0 ; MOVE.L D2,D3 ; ROXL.L #1,D1 */
	Result r =
		m.begin().setD(0, 0x80000000).setD(1, 0).setD(2, 0).op({0xE380, 0x2602, 0xE391}).run();
	CHECK(r.exception == 0);
	CHECK(r.d[1] == 1);
}

TEST_CASE("cpu: shifts and rotates match a one-bit-at-a-time model")
{
	BareMachine m(false);
	for (ShiftKind kind : {kArith, kLogic, kRotateX, kRotate})
		for (bool left : {false, true})
			for (int size = 0; size < 3; size++)
			{
				/* xSD.s D1,D0 */
				const uint16_t shift = static_cast<uint16_t>(
					0xE020 | (1 << 9) | (left ? 0x100 : 0) | (size << 6) | (kind << 3));
				const int bits = kSizes[size];
				int bad = 0, badX = 0;
				for (uint32_t v : kValues)
					for (int count = 0; count < 64; count++)
						for (int x = 0; x < 2; x++)
						{
							const Shifted want = modelShift(kind, left, bits, v, count, x);
							const uint32_t wantD0 = (v & ~sizeMask(bits)) | want.value;

							m.begin().setD(0, v).setD(1, count).setD(2, 0x1234).setCCR(x << 4);
							Result r = m.op({shift}).run();
							if (r.exception != 0 || r.d[0] != wantD0 || r.ccr != want.ccr)
								if (bad++ == 0)
									MESSAGE("first: value ", v, " count ", count, " x ", x, " got ",
											r.d[0], "/", r.ccr, " want ", wantD0, "/", want.ccr);

							/* Then with a MOVE.L D2,D3, which replaces all flags but X */
							m.begin().setD(0, v).setD(1, count).setD(2, 0x1234).setCCR(x << 4);
							r = m.op({shift, 0x2602}).run();
							if (r.exception != 0 || r.ccr != (want.ccr & kFlagX)) badX++;
						}
				CAPTURE(kind);
				CAPTURE(left);
				CAPTURE(bits);
				CHECK(bad == 0);
				CHECK(badX == 0);
			}
}

TEST_CASE("cpu: X from ADD, SUB and NEG survives a MOVE")
{
	BareMachine m(false);
	for (int size = 0; size < 3; size++)
	{
		const int bits = kSizes[size];
		const uint16_t s = static_cast<uint16_t>(size << 6);
		int bad = 0;
		for (uint32_t a : kValues)
			for (uint32_t b : kValues)
			{
				const uint64_t x = a & sizeMask(bits), y = b & sizeMask(bits);
				const struct
				{
					uint16_t op;
					bool carry;
				} cases[] = {
					{static_cast<uint16_t>(0xD001 | s), x + y > sizeMask(bits)}, /* ADD D1,D0 */
					{static_cast<uint16_t>(0x9001 | s), y > x},					 /* SUB D1,D0 */
					{static_cast<uint16_t>(0x4400 | s), x != 0},				 /* NEG D0 */
				};
				for (const auto &c : cases)
				{
					m.begin().setD(0, a).setD(1, b).setD(2, 0x1234);
					Result r = m.op({c.op, 0x2602}).run();
					if (r.exception != 0 || r.ccr != (c.carry ? kFlagX : 0)) bad++;
				}
			}
		CAPTURE(bits);
		CHECK(bad == 0);
	}
}

/* ── BFFFO (CPU-2) ────────────────────────────────────── */

namespace
{

constexpr uint16_t bfExt(int destReg, bool offsetInReg, int offset, int width)
{
	return static_cast<uint16_t>((destReg << 12) | (offsetInReg ? 0x800 : 0) |
								 ((offset & 31) << 6) | (width & 31));
}

} // namespace

TEST_CASE("cpu: BFFFO counts from the start of the operand, not of the byte")
{
	BareMachine m(true);
	m.long_(kData, 0x00000100);
	/* BFFFO (A0){16:8},D1 */
	Result r = m.begin().setA(0, kData).op({0xEDD0, bfExt(1, false, 16, 8)}).run();
	CHECK(r.exception == 0);
	CHECK(r.d[1] == 23);
}

TEST_CASE("cpu: BFFFO in memory matches a bit-by-bit search")
{
	BareMachine m(true);
	/* The middle of a field of zeros with a few bits set, to allow negative offsets */
	const uint32_t base = kData + 16;
	m.byte_(base - 9, 0x10);
	m.byte_(base - 2, 0x01);
	m.byte_(base + 3, 0x40);
	m.byte_(base + 8, 0x02);

	int bad = 0;
	for (int offset = -100; offset < 100; offset++)
		for (int width = 1; width <= 32; width++)
		{
			int want = offset;
			for (; want < offset + width; want++)
			{
				const uint32_t bit = static_cast<uint32_t>(want + 128); /* from base - 16 */
				if (get_vm_byte(base - 16 + bit / 8) & (0x80 >> (bit % 8))) break;
			}
			/* BFFFO (A0){D2:width},D1 */
			m.begin().setA(0, base).setD(2, static_cast<uint32_t>(offset));
			Result r = m.op({0xEDD0, bfExt(1, true, 2, width)}).run();
			if (r.exception != 0 || r.d[1] != static_cast<uint32_t>(want)) bad++;

			if (offset >= 0 && offset < 32)
			{
				m.begin().setA(0, base);
				r = m.op({0xEDD0, bfExt(1, false, offset, width)}).run();
				if (r.exception != 0 || r.d[1] != static_cast<uint32_t>(want)) bad++;
			}
		}
	CHECK(bad == 0);
}

TEST_CASE("cpu: BFFFO in a register wraps the field but not the offset")
{
	BareMachine m(true);
	int bad = 0;
	for (uint32_t v : kValues)
		for (int offset = -40; offset < 72; offset += 3)
			for (int width = 1; width <= 32; width++)
			{
				int want = offset;
				while (want < offset + width && !(v & (0x80000000u >> (want & 31))))
					want++;
				/* BFFFO D0{D2:width},D1 */
				m.begin().setD(0, v).setD(2, static_cast<uint32_t>(offset));
				Result r = m.op({0xEDC0, bfExt(1, true, 2, width)}).run();
				if (r.exception != 0 || r.d[1] != static_cast<uint32_t>(want)) bad++;
			}
	CHECK(bad == 0);
}

/* ── CMP2 and CHK2 (CPU-3) ────────────────────────────── */

TEST_CASE("cpu: CMP2 accepts unsigned bounds across the sign bit")
{
	BareMachine m(true);
	m.long_(kData, 0x10009000);
	/* CMP2.W (A0),D2 */
	Result r = m.begin().setA(0, kData).setD(2, 0x5000).op({0x02D0, 0x2000}).run();
	CHECK(r.exception == 0);
	CHECK((r.ccr & kFlagC) == 0);
}

TEST_CASE("cpu: CMP2 and CHK2 match signed and unsigned ranges")
{
	BareMachine m(true);
	for (int size = 0; size < 3; size++)
	{
		const int bits = kSizes[size];
		const uint16_t opcode = static_cast<uint16_t>(0x00D0 | (size << 9)); /* (A0) */
		const uint32_t top = 1u << (bits - 1);
		const uint32_t values[] = {
			0, 1, 2, top / 2, top - 1, top, top + 1, top + top / 2, top * 2 - 2, top * 2 - 1};
		int bad = 0;
		for (uint32_t lo : values)
			for (uint32_t hi : values)
			{
				lo &= sizeMask(bits);
				hi &= sizeMask(bits);
				const int32_t slo = signExtend(lo, bits), shi = signExtend(hi, bits);
				if (slo > shi && lo > hi) continue; /* not a range either way */

				if (size == 0)
					m.word_(kData, static_cast<uint16_t>((lo << 8) | hi));
				else if (size == 1)
					m.long_(kData, (lo << 16) | hi);
				else
				{
					m.long_(kData, lo);
					m.long_(kData + 4, hi);
				}

				for (uint32_t v : values)
				{
					v &= sizeMask(bits);
					const int32_t sv = signExtend(v, bits);
					const bool out = (slo <= shi) ? (sv < slo || sv > shi) : (v < lo || v > hi);
					const int want = (out ? kFlagC : 0) | ((v == lo || v == hi) ? kFlagZ : 0);
					/* The upper part of a data register is ignored */
					const uint32_t reg = v | (0x5A5A5A5A & ~sizeMask(bits));

					/* CMP2 (A0),D2 */
					Result r = m.begin().setA(0, kData).setD(2, reg).op({opcode, 0x2000}).run();
					if (r.exception != 0 || (r.ccr & (kFlagC | kFlagZ)) != want) bad++;

					/* CMP2 (A0),A2: bounds are sign-extended, all of A2 is compared */
					if (slo <= shi)
					{
						m.begin().setA(0, kData).setA(2, static_cast<uint32_t>(sv));
						r = m.op({opcode, 0xA000}).run();
						if (r.exception != 0 || (r.ccr & (kFlagC | kFlagZ)) != want) bad++;
					}

					/* CHK2 (A0),D2 */
					r = m.begin().setA(0, kData).setD(2, reg).op({opcode, 0x2800}).run();
					if (r.exception != (out ? 6 : 0)) bad++;
				}
			}
		CAPTURE(bits);
		CHECK(bad == 0);
	}
}

/* ── STOP (CPU-4) ─────────────────────────────────────── */

TEST_CASE("cpu: STOP waits for an interrupt above the mask")
{
	for (bool is68020 : {false, true})
	{
		CAPTURE(is68020);
		BareMachine m(is68020);
		/* STOP #$2300 ; MOVEQ #7,D0 */
		Result r = m.begin().setD(0, 0).op({0x4E72, 0x2300, 0x7007}).run();
		const uint32_t next = kCode + 6 + 4;
		CHECK(r.exception == -1);
		CHECK(m68k_getPC_public() == next);
		CHECK((m68k_getSR_public() & 0xFF00) == 0x2300);
		CHECK(r.d[0] == 0);

		/* Not above the mask: still stopped */
		CHECK(m.interrupt(3).exception == -1);

		r = m.interrupt(4);
		CHECK(r.exception == 24 + 4);
		CHECK(get_vm_long(r.a[7] + 2) == next); /* returns to after the STOP */
	}
}

TEST_CASE("cpu: STOP with interrupts masked, tracing and user mode")
{
	BareMachine m(false);
	/* STOP #$2700 ; NOP */
	CHECK(m.begin().op({0x4E72, 0x2700, 0x4E71}).run().exception == -1);
	CHECK(m.interrupt(6).exception == -1);
	/* A reset gets out of it */
	CHECK(m.begin().op({0x4E71}).run().exception == 0);
	/* MOVE #$A700,SR ; STOP #$2700: traced, so it doesn't stop */
	CHECK(m.begin().op({0x46FC, 0xA700, 0x4E72, 0x2700, 0x4E71}).run().exception == 9);
	/* MOVE #$0000,SR ; STOP #$2700: privilege violation */
	CHECK(m.begin().op({0x46FC, 0x0000, 0x4E72, 0x2700, 0x4E71}).run().exception == 8);
}

/* ── DIVS (CPU-5) ─────────────────────────────────────── */

TEST_CASE("cpu: DIVS.W matches a 64-bit division")
{
	for (bool is68020 : {false, true})
	{
		BareMachine m(is68020);
		for (uint32_t dividend : kValues)
		{
			for (uint32_t source : kValues)
			{
				const int64_t divisor = static_cast<int16_t>(source);
				if (divisor == 0) continue;
				CAPTURE(is68020);
				CAPTURE(dividend);
				CAPTURE(source);
				const int64_t n = static_cast<int32_t>(dividend);
				const int64_t q = n / divisor;
				const Result r =
					m.begin().setD(0, dividend).setD(1, source).setCCR(0).op({0x81C1}).run();
				CHECK(r.exception == 0);
				if (q < -0x8000 || q > 0x7FFF)
				{
					/* Such as $80000000 / -1. N and Z are undefined */
					CHECK(r.d[0] == dividend);
					CHECK((r.ccr & (kFlagV | kFlagC)) == kFlagV);
				}
				else
				{
					CHECK(r.d[0] == ((static_cast<uint32_t>(n % divisor) << 16) |
									 (static_cast<uint32_t>(q) & 0xFFFF)));
					CHECK(r.ccr == ((q < 0 ? kFlagN : 0) | (q == 0 ? kFlagZ : 0)));
				}
			}
		}
	}
}

/* ── BTST ─────────────────────────────────────────────── */

TEST_CASE("cpu: BTST can test a bit of an immediate value")
{
	for (bool is68020 : {false, true})
	{
		BareMachine m(is68020);
		for (int bit = 0; bit < 16; bit++)
		{
			CAPTURE(is68020);
			CAPTURE(bit);
			/* BTST D0,#$A5 */
			const Result r =
				m.begin().setD(0, bit).setCCR(kFlagX | kFlagC).op({0x013C, 0x00A5}).run();
			CHECK(r.exception == 0);
			const bool isSet = ((0xA5 >> (bit % 8)) & 1) != 0;
			CHECK(r.ccr == (kFlagX | kFlagC | (isSet ? 0 : kFlagZ)));
		}
	}
}

/* ── MOVEP ────────────────────────────────────────────── */

TEST_CASE("cpu: MOVEP sign-extends its displacement")
{
	constexpr uint32_t kValue = 0x12345678;
	for (bool is68020 : {false, true})
	{
		for (int displacement : {6, 0, -2, -0x100})
		{
			CAPTURE(is68020);
			CAPTURE(displacement);
			const auto d16 = static_cast<uint16_t>(displacement);
			const uint32_t target = kData + displacement;
			BareMachine m(is68020);

			/* MOVEP.L D0,(d16,A0) ; MOVEP.L (d16,A0),D1 */
			Result r =
				m.begin().setA(0, kData).setD(0, kValue).op({0x01C8, d16, 0x0348, d16}).run();
			CHECK(r.exception == 0);
			for (int i = 0; i < 4; i++)
				CHECK(m.wordAt(target + 2 * i) == (((kValue >> (24 - 8 * i)) & 0xFF) << 8));
			CHECK(r.d[1] == kValue);

			/* MOVEP.W D0,(d16,A0) ; MOVEP.W (d16,A0),D1 */
			r = m.begin()
					.setA(0, kData)
					.setD(0, kValue)
					.setD(1, 0xAAAAAAAA)
					.op({0x0188, d16, 0x0308, d16})
					.run();
			CHECK(m.wordAt(target) == 0x5600);
			CHECK(m.wordAt(target + 2) == 0x7800);
			CHECK(r.d[1] == 0xAAAA5678);
		}
	}
}

/* ── CAS2 (CPU-6) ─────────────────────────────────────── */

TEST_CASE("cpu: CAS2 updates both operands, or loads both compare registers")
{
	constexpr uint32_t kSecond = kData + 8;
	constexpr uint32_t kUpdate1 = 0xAAAABBBB, kUpdate2 = 0xCCCCDDDD;
	const uint32_t values[] = {0x00010002, 0x00018002, 0x80000001, 0x7FFFFFFF, 0xFFFFFFFF};
	BareMachine m(true);
	for (bool isWord : {false, true})
	{
		const int bits = isWord ? 16 : 32;
		const uint32_t mask = sizeMask(bits);
		/* In memory, a word is the upper half of a long */
		const auto inMemory = [&](uint32_t old, uint32_t v)
		{ return isWord ? (v << 16) | (old & 0xFFFF) : v; };
		const auto read = [&](uint32_t v) { return isWord ? v >> 16 : v; };
		for (uint32_t memory1 : values)
			for (uint32_t memory2 : values)
				for (uint32_t compare1 : values)
					for (uint32_t compare2 : values)
					{
						m.long_(kData, memory1);
						m.long_(kSecond, memory2);
						/* CAS2 D0:D1,D2:D3,(A0):(A1) */
						const Result r = m.begin()
											 .setA(0, kData)
											 .setA(1, kSecond)
											 .setD(0, compare1)
											 .setD(1, compare2)
											 .setD(2, kUpdate1)
											 .setD(3, kUpdate2)
											 .setCCR(kFlagX)
											 .op({static_cast<uint16_t>(isWord ? 0x0CFC : 0x0EFC),
												  0x8080, 0x90C1})
											 .run();
						const bool isFirst = read(memory1) == (compare1 & mask);
						const bool isSecond = read(memory2) == (compare2 & mask);
						const uint32_t d = isFirst ? read(memory2) : read(memory1);
						const uint32_t s = (isFirst ? compare2 : compare1) & mask;
						const uint32_t diff = (d - s) & mask;
						const uint32_t top = 1u << (bits - 1);
						const int ccr =
							kFlagX | ((diff & top) ? kFlagN : 0) | (diff == 0 ? kFlagZ : 0) |
							(((d ^ s) & (d ^ diff) & top) ? kFlagV : 0) | (s > d ? kFlagC : 0);
						INFO("word ", isWord, " memory ", memory1, " ", memory2, " compare ",
							 compare1, " ", compare2);
						REQUIRE(r.ccr == ccr);
						const bool ok = isFirst && isSecond;
						REQUIRE(m.longAt(kData) == (ok ? inMemory(memory1, kUpdate1) : memory1));
						REQUIRE(m.longAt(kSecond) == (ok ? inMemory(memory2, kUpdate2) : memory2));
						REQUIRE(r.d[0] == (ok ? compare1 : (compare1 & ~mask) | read(memory1)));
						REQUIRE(r.d[1] == (ok ? compare2 : (compare2 & ~mask) | read(memory2)));
						REQUIRE(r.d[2] == kUpdate1);
						REQUIRE(r.d[3] == kUpdate2);
					}
	}

	/* One compare register for both gets the first operand: CAS2.L D0:D0,D2:D3,(A0):(A1) */
	m.long_(kData, 1);
	m.long_(kSecond, 2);
	const Result r =
		m.begin().setA(0, kData).setA(1, kSecond).setD(0, 3).op({0x0EFC, 0x8080, 0x90C0}).run();
	CHECK(r.d[0] == 1);
}

/* ── MOVEM (CPU-7) ────────────────────────────────────── */

TEST_CASE(
	"cpu: MOVEM to -(An) stores An minus one operand on a 68020, its initial value on a 68000")
{
	for (bool is68020 : {false, true})
	{
		for (int size : {2, 4})
		{
			CAPTURE(is68020);
			CAPTURE(size);
			BareMachine m(is68020);
			/* MOVEM D0/A0/A1,-(A0) */
			const auto opcode = static_cast<uint16_t>(size == 4 ? 0x48E0 : 0x48A0);
			const Result r = m.begin()
								 .setA(0, kData)
								 .setA(1, 0x11112222)
								 .setD(0, 0x33334444)
								 .op({opcode, 0x80C0})
								 .run();
			const uint32_t stored = is68020 ? kData - size : kData;
			CHECK(r.a[0] == kData - 3 * size);
			if (size == 4)
			{
				CHECK(m.longAt(kData - 12) == 0x33334444);
				CHECK(m.longAt(kData - 8) == stored);
				CHECK(m.longAt(kData - 4) == 0x11112222);
			}
			else
			{
				CHECK(m.wordAt(kData - 6) == 0x4444);
				CHECK(m.wordAt(kData - 4) == stored);
				CHECK(m.wordAt(kData - 2) == 0x2222);
			}
		}
	}
}

/* ── MULU.L and MULS.L ────────────────────────────────── */

TEST_CASE("cpu: long multiplications match 64-bit ones, flags included")
{
	BareMachine m(true);
	for (bool isSigned : {false, true})
		for (bool keeps64Bits : {false, true})
			for (uint32_t a : kValues)
				for (uint32_t b : kValues)
				{
					const uint64_t product =
						isSigned ? static_cast<uint64_t>(int64_t{static_cast<int32_t>(a)} *
														 static_cast<int32_t>(b))
								 : uint64_t{a} * b;
					const auto lo = static_cast<uint32_t>(product);
					const auto hi = static_cast<uint32_t>(product >> 32);
					const uint32_t extension = (isSigned && (lo >> 31) != 0) ? 0xFFFFFFFF : 0;
					const bool isNegative = ((keeps64Bits ? hi : lo) >> 31) != 0;
					const bool isZero = lo == 0 && (!keeps64Bits || hi == 0);
					const bool isOverflow = !keeps64Bits && hi != extension;
					/* MULx.L D1,D0 or MULx.L D1,D2:D0 */
					const auto extra = static_cast<uint16_t>(0x0002 | (isSigned ? 0x800 : 0) |
															 (keeps64Bits ? 0x400 : 0));
					const Result r = m.begin()
										 .setD(0, a)
										 .setD(1, b)
										 .setD(2, 0x55555555)
										 .setCCR(kFlagX | kFlagC)
										 .op({0x4C01, extra})
										 .run();
					INFO("signed ", isSigned, " 64 bits ", keeps64Bits, " ", a, " * ", b);
					REQUIRE(r.d[0] == lo);
					REQUIRE(r.d[2] == (keeps64Bits ? hi : 0x55555555));
					REQUIRE(r.ccr == (kFlagX | (isNegative ? kFlagN : 0) | (isZero ? kFlagZ : 0) |
									  (isOverflow ? kFlagV : 0)));
				}
}

/* ── The addresses in the 68020's frames (CPU-8) ──────── */

namespace
{

/* What a 68020 saves in all cases, and the address of a format $2 frame */
struct Frame68020
{
	uint16_t sr;
	uint32_t pc;
	uint16_t format;
	uint16_t vectorOffset;
	uint32_t instruction;

	explicit Frame68020(uint32_t sp)
		: sr(get_vm_word(sp)), pc(get_vm_long(sp + 2)), format(get_vm_word(sp + 6) >> 12),
		  vectorOffset(get_vm_word(sp + 6) & 0xFFF), instruction(get_vm_long(sp + 8))
	{
	}
};

} // namespace

TEST_CASE("cpu: a 68020 saves the address of the instruction that caused an exception")
{
	const struct
	{
		const char *name;
		std::initializer_list<uint16_t> code;
		int exception;
	} cases[] = {
		{"DIVU.W D1,D0", {0x80C1}, 5},
		{"DIVS.W D1,D0", {0x81C1}, 5},
		{"DIVU.L D1,D0", {0x4C41, 0x0000}, 5},
		{"DIVU.W ($5000),D0", {0x80F9, 0x0000, 0x5000}, 5},
		{"CHK.W D1,D0", {0x4181}, 6},
		{"CHK2.W (A0),D0", {0x02D0, 0x0800}, 6},
		{"TRAPV", {0x4E76}, 7},
		{"TRAPT", {0x50FC}, 7},
		{"TRAPT.W #1", {0x50FA, 0x0001}, 7},
		{"TRAPT.L #1", {0x50FB, 0x0000, 0x0001}, 7},
	};
	for (const auto &c : cases)
	{
		CAPTURE(std::string(c.name));
		BareMachine m(true);
		m.begin().setA(0, kData).setD(0, 5).setD(1, 0).setCCR(kFlagV);
		const uint32_t instruction = kCode + 3 * 6 + 4;
		const Result r = m.op(c.code).run();
		CHECK(r.exception == c.exception);
		const Frame68020 frame(r.a[7]);
		CHECK(r.a[7] == 0x2000 - 12);
		CHECK(frame.format == 2);
		CHECK(frame.vectorOffset == c.exception * 4);
		CHECK(frame.instruction == instruction);
		CHECK(frame.pc == instruction + 2 * c.code.size());
	}
}

TEST_CASE("cpu: a trace on a 68020 saves both the traced and the next instruction")
{
	BareMachine m(true);
	/* MOVE #$A700,SR ; BRA.S *+4 */
	const Result r = m.begin().op({0x46FC, 0xA700, 0x6002, 0x4E71, 0x4E71}).run();
	CHECK(r.exception == 9);
	const Frame68020 frame(r.a[7]);
	CHECK(frame.format == 2);
	CHECK(frame.instruction == kCode + 4);
	CHECK(frame.pc == kCode + 8);
}

TEST_CASE("cpu: MOVEC with an unknown register is an illegal instruction")
{
	BareMachine m(true);
	for (uint16_t opcode : {0x4E7A, 0x4E7B})
	{
		CAPTURE(opcode);
		/* MOVEC #$123,D0 or MOVEC D0,#$123 */
		const Result r = m.begin().setD(0, 0x55).op({opcode, 0x0123}).run();
		CHECK(r.exception == 4);
		CHECK(r.d[0] == 0x55);
		const Frame68020 frame(r.a[7]);
		CHECK(frame.format == 0);
		CHECK(frame.pc == kCode + 6);
	}
}

TEST_CASE("cpu: RTE with an unknown frame format leaves it there, and reports itself")
{
	constexpr uint32_t kFrame = 0x1F00;
	BareMachine m(true);
	m.word_(kFrame, 0x2700);
	m.long_(kFrame + 2, 0x00001234);
	m.word_(kFrame + 6, 0x5000);
	const Result r = m.begin().setA(7, kFrame).op({0x4E73}).run();
	CHECK(r.exception == 14);
	CHECK(r.a[7] == kFrame - 8);
	const Frame68020 frame(r.a[7]);
	CHECK(frame.format == 0);
	CHECK(frame.pc == kCode + 6);
	CHECK(m.longAt(kFrame + 2) == 0x00001234);
}

/* ── The master stack of the 68020 ────────────────────── */

namespace
{

constexpr uint32_t kInterruptStack = 0x2000;
constexpr uint32_t kMasterStack = 0x3000;
constexpr uint16_t kMasterBit = 0x1000;

/* MOVEC D0,MSP, then a MOVE to SR */
BareMachine &setMaster(BareMachine &m, uint16_t sr)
{
	return m.setD(0, kMasterStack).op({0x4E7B, 0x0803, 0x46FC, sr});
}

} // namespace

TEST_CASE("cpu: a TRAP stays on the master stack")
{
	BareMachine m(true);
	/* TRAP #0 */
	const Result r = setMaster(m.begin(), 0x3700).op({0x4E40}).run();
	CHECK(r.exception == 32);
	CHECK(r.a[7] == kMasterStack - 8);
	CHECK((m68k_getSR_public() & kMasterBit) != 0);
	CHECK(Frame68020(r.a[7]).sr == 0x3700);
}

TEST_CASE("cpu: an interrupt goes from the master stack to the interrupt stack, and RTE back")
{
	for (uint16_t sr : {0x3000, 0x1000}) /* supervisor, user */
	{
		CAPTURE(sr);
		BareMachine m(true);
		m.handler(25, {0x60FE});
		setMaster(m.begin(), sr).op({0x4E71}).run();
		const uint32_t end = m68k_getPC_public();
		m.interrupt(1);
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		const uint32_t sp = a[7];
		CHECK(sp == kInterruptStack - 8);
		CHECK((m68k_getSR_public() & 0x3700) == 0x2100);

		const Frame68020 copy(sp), master(kMasterStack - 8);
		CHECK(master.format == 0);
		CHECK((master.sr & 0xFF00) == sr);
		CHECK(master.pc == end);
		CHECK(copy.format == 1);
		CHECK((copy.sr & 0xFF00) == (sr | 0x2000)); /* always the supervisor */
		CHECK(copy.pc == end);
		CHECK(copy.vectorOffset == 25 * 4);

		/* RTE */
		m.word_(kLongHandlers + 25 * 32, 0x4E73);
		const Result r = m.interrupt(0);
		CHECK(r.exception == 0);
		CHECK((m68k_getSR_public() & 0xFF00) == sr);
		if ((sr & 0x2000) != 0) CHECK(r.a[7] == kMasterStack);
	}
}

/* ── Traces ───────────────────────────────────────────── */

TEST_CASE("cpu: T0 traces only what changes the flow")
{
	constexpr int kTrace = 9;
	const struct
	{
		const char *name;
		std::initializer_list<uint16_t> code;
		bool isTraced;
	} cases[] = {
		{"NOP", {0x4E71}, false},
		{"MOVE.L #0,D3", {0x263C, 0, 0}, false},
		{"BRA.S", {0x6002, 0x4E71}, true},
		{"BRA.W", {0x6000, 0x0004, 0x4E71}, true},
		{"BNE.S, taken", {0x6602, 0x4E71}, true},
		{"BEQ.S, not taken", {0x6702, 0x4E71}, false},
		{"DBF D0, not taken", {0x51C8, 0x0004, 0x4E71}, false},
		{"DBF D1, taken", {0x51C9, 0x0004, 0x4E71}, true},
		{"JMP (2,PC)", {0x4EFA, 0x0002}, true},
		{"BSR.S", {0x6102, 0x4E71}, true},
		{"ANDI #$FFFF,SR", {0x027C, 0xFFFF}, true},
		{"ANDI #$FF,CCR", {0x023C, 0x00FF}, false},
	};
	for (const auto &c : cases)
	{
		CAPTURE(std::string(c.name));
		BareMachine m(true);
		/* MOVE #$6700,SR ; the instruction ; NOP ; STOP #$6700 */
		const Result r = m.begin()
							 .setD(0, 0)
							 .setD(1, 1)
							 .op({0x46FC, 0x6700})
							 .op(c.code)
							 .op({0x4E71, 0x4E72, 0x6700})
							 .run();
		CHECK(r.exception == (c.isTraced ? kTrace : 0));
		if (c.isTraced) CHECK(Frame68020(r.a[7]).instruction == kCode + 16);
	}
}

TEST_CASE("cpu: STOP with only T0 set does stop")
{
	BareMachine m(true);
	/* MOVE #$6700,SR ; STOP #$6700 ; NOP */
	CHECK(m.begin().op({0x46FC, 0x6700, 0x4E72, 0x6700, 0x4E71}).run().exception == -1);
}

TEST_CASE("cpu: a traced TRAP takes its exception, then the trace")
{
	for (bool is68020 : {false, true})
	{
		for (uint16_t sr : {0xA700, 0x6700})
		{
			if (!is68020 && sr == 0x6700) continue;
			CAPTURE(is68020);
			CAPTURE(sr);
			BareMachine m(is68020);
			/* MOVE #sr,SR ; TRAP #0 */
			m.handler(32, {0x60FE});
			const Result r = m.begin().op({0x46FC, sr, 0x4E40}).run();
			CHECK(r.exception == 9);
			/* The trace returns to the start of the handler, which returns after the TRAP */
			const uint32_t traceFrame = is68020 ? 12 : 6, trapFrame = is68020 ? 8 : 6;
			CHECK(r.a[7] == 0x2000 - traceFrame - trapFrame);
			CHECK(get_vm_long(r.a[7] + 2) == kLongHandlers + 32 * 32);
			CHECK(get_vm_long(r.a[7] + traceFrame + 2) == kCode + 6);
			if (is68020) CHECK(Frame68020(r.a[7]).instruction == kCode + 4);
		}
	}
}

TEST_CASE("cpu: a traced instruction that isn't executed has no trace")
{
	for (bool is68020 : {false, true})
	{
		CAPTURE(is68020);
		BareMachine m(is68020);
		/* MOVE #$A700,SR ; ILLEGAL, or an A-line trap */
		m.handler(4, {0x60FE}).handler(10, {0x60FE});
		for (uint16_t opcode : {0x4AFC, 0xA000})
		{
			CAPTURE(opcode);
			CHECK(m.begin().op({0x46FC, 0xA700, opcode}).run().exception == -1);
			CHECK(m68k_getPC_public() == kLongHandlers + (opcode == 0x4AFC ? 4 : 10) * 32);
		}
	}
}

/* ── Which operands exist ─────────────────────────────── */

namespace
{

/* The operands of the manual's tables, one bit each */
enum Operands : unsigned
{
	kDn = 1 << 0,
	kAn = 1 << 1,
	kMemory = 1 << 2, /* (An), (d16,An), (d8,An,Xn), (xxx).W, (xxx).L */
	kIncDec = 1 << 3, /* (An)+, -(An) */
	kRelative = 1 << 4,
	kImmediate = 1 << 5,
	kNone = 0,
	kAlterable = kDn | kMemory | kIncDec,
};

unsigned operandOf(int mode, int reg)
{
	switch (mode)
	{
		case 0:
			return kDn;
		case 1:
			return kAn;
		case 3:
		case 4:
			return kIncDec;
		case 7:
			if (reg >= 5) return kNone;
			return reg == 4 ? kImmediate : reg >= 2 ? kRelative : kMemory;
		default:
			return kMemory;
	}
}

} // namespace

TEST_CASE("cpu: an instruction with an operand that it doesn't have is illegal")
{
	const struct
	{
		const char *name;
		uint16_t opcode; /* with an operand of 0 */
		unsigned on68000, on68020;
	} cases[] = {
		{"ADD.B <ea>,D0", 0xD000, kAlterable | kRelative | kImmediate,
		 kAlterable | kRelative | kImmediate},
		{"SUB.B <ea>,D0", 0x9000, kAlterable | kRelative | kImmediate,
		 kAlterable | kRelative | kImmediate},
		{"CMP.B <ea>,D0", 0xB000, kAlterable | kRelative | kImmediate,
		 kAlterable | kRelative | kImmediate},
		{"ADD.W <ea>,D0", 0xD040, ~0u, ~0u},
		{"SUB.L <ea>,D0", 0x9080, ~0u, ~0u},
		{"CMP.W <ea>,D0", 0xB040, ~0u, ~0u},
		{"BTST D0,<ea>", 0x0100, kAlterable | kRelative | kImmediate,
		 kAlterable | kRelative | kImmediate},
		{"BCHG D0,<ea>", 0x0140, kAlterable, kAlterable},
		{"BCLR D0,<ea>", 0x0180, kAlterable, kAlterable},
		{"BSET D0,<ea>", 0x01C0, kAlterable, kAlterable},
		{"BTST #0,<ea>", 0x0800, kAlterable | kRelative, kAlterable | kRelative},
		{"BCHG #0,<ea>", 0x0840, kAlterable, kAlterable},
		{"BCLR #0,<ea>", 0x0880, kAlterable, kAlterable},
		{"BSET #0,<ea>", 0x08C0, kAlterable, kAlterable},
		{"TST.B", 0x4A00, kAlterable, kAlterable | kRelative | kImmediate},
		{"TST.W", 0x4A40, kAlterable, ~0u},
		{"TST.L", 0x4A80, kAlterable, ~0u},
		{"CMPI.B", 0x0C00, kAlterable, kAlterable | kRelative},
		{"CMPI.W", 0x0C40, kAlterable, kAlterable | kRelative},
		{"CMPI.L", 0x0C80, kAlterable, kAlterable | kRelative},
		{"CAS.B", 0x0AC0, kNone, kMemory | kIncDec},
		{"CALLM or RTM", 0x06C0, kNone, kDn | kAn | kMemory | kRelative},
	};
	for (bool is68020 : {false, true})
	{
		for (const auto &c : cases)
		{
			for (int operand = 0; operand < 64; operand++)
			{
				const auto opcode = static_cast<uint16_t>(c.opcode | operand);
				const int mode = operand >> 3;
				if (mode == 1 && (c.opcode & 0xF100) == 0x0100) continue; /* MOVEP */
				const bool exists =
					((is68020 ? c.on68020 : c.on68000) & operandOf(mode, operand & 7)) != 0;
				BareMachine m(is68020);
				m.begin();
				for (int i = 0; i < 8; i++)
					m.setA(i, kData);
				const uint32_t instruction = kCode + 8 * 6;
				const Result r = m.op({opcode, 0, 0, 0, 0}).run();
				INFO(std::string(c.name), " opcode ", opcode, " 68020 ", is68020);
				if (exists)
					REQUIRE(r.exception != 4);
				else
				{
					REQUIRE(r.exception == 4);
					REQUIRE(get_vm_long(r.a[7] + 2) == instruction);
				}
			}
		}
	}
}

TEST_CASE("cpu: TRAPcc has three forms, and the others are illegal")
{
	for (int form = 2; form < 8; form++)
	{
		CAPTURE(form);
		BareMachine m(true);
		const auto opcode = static_cast<uint16_t>(0x50F8 | form); /* TRAPT */
		m.handler(4, {0x60FE});
		const Result r = m.begin().op({opcode, 0, 0}).run();
		CHECK(r.exception == (form <= 4 ? 7 : -1));
		CHECK(r.a[7] == 0x2000 - (form <= 4 ? 12 : 8)); /* one frame, not two */
	}
}

/* ── CALLM and RTM ────────────────────────────────────── */

namespace
{

constexpr uint32_t kDescriptor = 0x5000, kModule = 0x6000, kModuleData = 0x7000;

/* CALLM #8,(A0) with A2 as the register of the module. It copies A2 and A7, clears the
   flags and returns. */
BareMachine &setUpModule(BareMachine &m, uint8_t control)
{
	m.word_(kDescriptor, static_cast<uint16_t>(control << 8));
	m.long_(kDescriptor + 4, kModule);
	m.long_(kDescriptor + 8, kModuleData);
	m.word_(kModule, 0xA000);	  /* A2 */
	m.word_(kModule + 2, 0x260A); /* MOVE.L A2,D3 */
	m.word_(kModule + 4, 0x280F); /* MOVE.L A7,D4 */
	m.word_(kModule + 6, 0x44FC); /* MOVE #0,CCR */
	m.word_(kModule + 8, 0x0000);
	m.word_(kModule + 10, 0x06CA); /* RTM A2 */
	return m.begin().setA(0, kDescriptor).setA(2, 0x12345678).setCCR(kFlagX | kFlagZ);
}

} // namespace

TEST_CASE("cpu: CALLM enters a module, and RTM comes back")
{
	for (uint8_t control : {0x00, 0x80}) /* arguments on the stack, or by pointer */
	{
		CAPTURE(control);
		BareMachine m(true);
		const Result r = setUpModule(m, control).op({0x06D0, 0x0008}).run();
		constexpr uint32_t kFrame = 0x2000 - 0x18;
		CHECK(r.exception == 0);
		CHECK(r.d[3] == kModuleData);
		CHECK(r.d[4] == kFrame);
		CHECK(r.a[2] == 0x12345678);
		CHECK(r.a[7] == 0x2000 + 8); /* the arguments are gone too */
		CHECK(r.ccr == (kFlagX | kFlagZ));
		CHECK(m.wordAt(kFrame) == control << 8);
		CHECK(m.wordAt(kFrame + 4) == 8);
		CHECK(m.longAt(kFrame + 8) == kDescriptor);
		CHECK(m.longAt(kFrame + 0xC) == kCode + 6 + 6 + 4 + 4);
		CHECK(m.longAt(kFrame + 0x14) == (control == 0x80 ? 0x2000 : 0));
	}
}

TEST_CASE("cpu: CALLM and RTM refuse what they don't know, or what no Mac can grant")
{
	for (uint8_t control : {0x01, 0x10, 0x20, 0xE0})
	{
		CAPTURE(control);
		BareMachine m(true);
		Result r = setUpModule(m, control).op({0x06D0, 0x0008}).run();
		CHECK(r.exception == 14);
		CHECK(r.a[7] == 0x2000 - 8);
		CHECK(get_vm_long(r.a[7] + 2) == kCode + 16);
		CHECK(r.a[2] == 0x12345678);

		/* RTM A2 */
		m.word_(0x1F00, static_cast<uint16_t>(control << 8));
		r = m.begin().setA(7, 0x1F00).op({0x06CA}).run();
		CHECK(r.exception == 14);
		CHECK(r.a[7] == 0x1F00 - 8);
		CHECK(get_vm_long(r.a[7] + 2) == kCode + 6);
	}
}

/* ── Timing ───────────────────────────────────────────── */

TEST_CASE("cpu: LEA, PEA, MULU and MULS take the time of a 68000")
{
	/* Clocks, words read, and words written: section 8 of the manual of 1993 */
	const struct
	{
		const char *name;
		uint32_t d0;
		std::initializer_list<uint16_t> code;
		int clocks, reads, writes;
	} cases[] = {
		{"LEA (A0),A1", 0, {0x43D0}, 4, 1, 0},
		{"LEA 0(A0),A1", 0, {0x43E8, 0}, 8, 2, 0},
		{"LEA 0(A0,D0.W),A1", 0, {0x43F0, 0}, 12, 2, 0},
		{"LEA $0.W,A1", 0, {0x43F8, 0}, 8, 2, 0},
		{"LEA $0.L,A1", 0, {0x43F9, 0, 0}, 12, 3, 0},
		{"LEA 0(PC),A1", 0, {0x43FA, 0}, 8, 2, 0},
		{"LEA 0(PC,D0.W),A1", 0, {0x43FB, 0}, 12, 2, 0},
		{"PEA (A0)", 0, {0x4850}, 12, 1, 2},
		{"PEA 0(A0)", 0, {0x4868, 0}, 16, 2, 2},
		{"PEA 0(A0,D0.W)", 0, {0x4870, 0}, 20, 2, 2},
		{"PEA $0.W", 0, {0x4878, 0}, 16, 2, 2},
		{"PEA $0.L", 0, {0x4879, 0, 0}, 20, 3, 2},
		{"PEA 0(PC)", 0, {0x487A, 0}, 16, 2, 2},
		{"PEA 0(PC,D0.W)", 0, {0x487B, 0}, 20, 2, 2},
		{"MULU by 0", 0, {0xC2C0}, 38, 1, 0},
		{"MULU by $7FFF", 0x7FFF, {0xC2C0}, 38 + 2 * 15, 1, 0},
		{"MULU by $8000", 0x8000, {0xC2C0}, 38 + 2, 1, 0},
		{"MULU by $FFFF", 0xFFFFFFFF, {0xC2C0}, 38 + 2 * 16, 1, 0},
		{"MULS by 0", 0, {0xC3C0}, 38, 1, 0},
		{"MULS by 1", 1, {0xC3C0}, 38 + 2 * 2, 1, 0},
		{"MULS by $5555", 0x5555, {0xC3C0}, 38 + 2 * 16, 1, 0},
		{"MULS by $8000", 0x8000, {0xC3C0}, 38 + 2, 1, 0},
		{"MULS by -1", 0xFFFFFFFF, {0xC3C0}, 38 + 2, 1, 0},
	};
	for (const auto &c : cases)
	{
		CAPTURE(c.name);
		BareMachine m(false);
		const double waits =
			static_cast<double>(c.reads * RD_AVG_XTRA_CYC + c.writes * WR_AVG_XTRA_CYC) /
			kCycleScale;
		CHECK(m.clocks(c.d0, c.code) == doctest::Approx(c.clocks + waits).epsilon(0.01));
	}
}

/* ── Reads before writes ──────────────────────────────── */

TEST_CASE("cpu: a 68000 reads what CLR, Scc and MOVE from SR overwrite, a 68020 doesn't")
{
	const struct
	{
		const char *name;
		uint16_t opcode;
		const char *on68000, *on68020;
	} cases[] = {
		{"CLR.B (A0)", 0x4210, "RW", "W"},	  {"CLR.W (A0)", 0x4250, "RW", "W"},
		{"CLR.L (A0)", 0x4290, "RRWW", "WW"}, {"ST (A0)", 0x50D0, "RW", "W"},
		{"SF (A0)", 0x51D0, "RW", "W"},		  {"MOVE SR,(A0)", 0x40D0, "RW", "W"},
		{"MOVE.B D0,(A0)", 0x1080, "W", "W"}, {"NOT.B (A0)", 0x4610, "RW", "RW"},
	};
	for (bool is68020 : {false, true})
	{
		for (const auto &c : cases)
		{
			CAPTURE(c.name);
			CAPTURE(is68020);
			BareMachine m(is68020);
			const Result r = m.device().begin().setA(0, kDevice).op({c.opcode}).run();
			CHECK(r.exception == 0);
			CHECK(s_deviceLog == (is68020 ? c.on68020 : c.on68000));
		}
	}
}

/* ── Address errors (CPU-9) ───────────────────────────── */

namespace
{

constexpr uint32_t kStack = 0x2000;
constexpr uint32_t kOdd = kData + 1;
constexpr int kAddressError = 3;

/* What the 68000 saves */
struct Frame68000
{
	uint16_t status;
	uint32_t address;
	uint16_t opcode;
	uint16_t sr;
	uint32_t pc;

	explicit Frame68000(uint32_t sp)
		: status(get_vm_word(sp)), address(get_vm_long(sp + 2)), opcode(get_vm_word(sp + 6)),
		  sr(get_vm_word(sp + 8)), pc(get_vm_long(sp + 10))
	{
	}
};

} // namespace

TEST_CASE("cpu: a 68000 refuses words and longs at odd addresses, a 68020 doesn't")
{
	const struct
	{
		const char *name;
		std::initializer_list<uint16_t> code;
		bool write;
	} cases[] = {
		{"MOVE.W (A0),D0", {0x3010}, false},
		{"MOVE.L (A0),D0", {0x2010}, false},
		{"MOVE.W (A0)+,D0", {0x3018}, false},
		{"MOVE.W $4001,D0", {0x3038, 0x4001}, false},
		{"MOVE.W 0(A0,D0.W),D0", {0x3030, 0x0000}, false},
		{"MOVEM.L (A0),D0-D1", {0x4CD0, 0x0003}, false},
		{"TST.L (A0)", {0x4A90}, false},
		{"ADDQ.W #1,(A0)", {0x5250}, false},
		{"CLR.W (A0)", {0x4250}, false},
		{"MOVE.W SR,(A0)", {0x40D0}, false},
		{"MOVE.W D1,(A0)", {0x3081}, true},
		{"MOVE.L D1,(A0)", {0x2081}, true},
		{"MOVEM.L D0-D1,(A0)", {0x48D0, 0x0003}, true},
	};
	for (const auto &c : cases)
	{
		CAPTURE(c.name);
		const auto opcode = *c.code.begin();

		BareMachine m(false);
		m.long_(kData, 0x11223344);
		Result r = m.begin().setA(0, kOdd).setD(0, 0).setD(1, 0x55667788).op(c.code).run();
		const uint32_t start = kCode + 18;
		CHECK(r.exception == kAddressError);
		CHECK(r.a[7] == kStack - 14);
		const Frame68000 f(r.a[7]);
		CHECK(f.address == kOdd);
		CHECK(f.opcode == opcode);
		CHECK(f.status == ((opcode & 0xFFE0) | (c.write ? 0 : 0x10) | 5));
		CHECK((f.sr & 0xFF00) == 0x2700);
		CHECK(f.pc >= start + 2);
		CHECK(f.pc <= start + 10);
		CHECK(get_vm_long(kData) == 0x11223344);

		BareMachine m2(true);
		CHECK(m2.begin().setA(0, kOdd).setD(0, 0).setD(1, 0).op(c.code).run().exception == 0);
	}
}

TEST_CASE("cpu: bytes at odd addresses are fine")
{
	BareMachine m(false);
	m.long_(kData, 0x11223344);
	/* MOVE.B (A0),D0 ; MOVEP.W 0(A0),D1 ; MOVE.B D0,2(A0) */
	Result r =
		m.begin().setA(0, kOdd).setD(0, 0).setD(1, 0).op({0x1010, 0x0308, 0, 0x1140, 2}).run();
	CHECK(r.exception == 0);
	CHECK(r.d[0] == 0x22);
	CHECK(r.d[1] == 0x2244);
	CHECK(get_vm_byte(kData + 3) == 0x22);
}

TEST_CASE("cpu: both refuse to go to an odd address")
{
	const struct
	{
		const char *name;
		std::initializer_list<uint16_t> code;
		uint32_t target; /* 0: relative, not checked */
		int pushed;		 /* left on the stack by a 68000 */
		int jumpAt = 0;	 /* where the jump is in the code */
	} cases[] = {
		{"JMP (A0)", {0x4ED0}, kOdd, 0},
		{"JMP $4001", {0x4EF8, 0x4001}, kOdd, 0},
		{"JSR (A0)", {0x4E90}, kOdd, 0},
		{"BSR.B", {0x6103}, 0, 4},
		{"BSR.W", {0x6100, 0x0103}, 0, 4},
		{"BRA.B", {0x6003}, 0, 0},
		{"BRA.W", {0x6000, 0x0103}, 0, 0},
		{"BNE.B", {0x6603}, 0, 0},
		{"DBF", {0x51C8, 0x0103}, 0, 0},
		{"RTS", {0x2F3C, 0, kOdd, 0x4E75}, kOdd, 0, 6},
		{"RTR", {0x2F3C, 0, kOdd, 0x3F3C, 0, 0x4E77}, kOdd, 0, 10},
	};
	for (const auto &c : cases)
		for (bool is68020 : {false, true})
		{
			CAPTURE(c.name);
			CAPTURE(is68020);
			BareMachine m(is68020);
			/* MOVEQ #1,D0 clears Z */
			Result r = m.begin().setA(0, kOdd).op({0x7001}).op(c.code).run();
			const uint32_t start = kCode + 8 + c.jumpAt;
			CHECK(r.exception == kAddressError);
			if (is68020)
			{
				const uint32_t sp = r.a[7];
				CHECK(get_vm_long(sp + 2) == start);
				CHECK(get_vm_word(sp + 6) == 0xB00C);
				CHECK(get_vm_word(sp + 10) == 0x0066);
				CHECK((get_vm_long(sp + 0x10) & 1) == 1);
				CHECK(get_vm_long(sp + 0x10) == get_vm_long(sp + 0x24));
				if (c.target) CHECK(get_vm_long(sp + 0x10) == c.target);
			}
			else
			{
				CHECK(r.a[7] == kStack - c.pushed - 14);
				const Frame68000 f(r.a[7]);
				CHECK((f.address & 1) == 1);
				if (c.target) CHECK(f.address == c.target);
				CHECK((f.status & 0x1F) == 0x16);
				CHECK(f.pc >= start + 2);
				CHECK(f.pc <= start + 10);
			}
		}

	for (bool is68020 : {false, true})
	{
		/* BEQ.B, BEQ.W: not taken */
		BareMachine m(is68020);
		CHECK(m.begin().op({0x7001, 0x6703, 0x6700, 0x0103}).run().exception == 0);
	}
}

TEST_CASE("cpu: a branch by $FF is long on a 68020, and by -1 on a 68000")
{
	for (uint16_t opcode : {0x60FF, 0x61FF, 0x66FF})
	{
		CAPTURE(opcode);
		/* MOVEQ #1,D0 ; Bcc.L over the MOVEQ #2,D0 */
		BareMachine two(true);
		Result r = two.begin().op({0x7001, opcode, 0, 6, 0x7002}).run();
		CHECK(r.exception == 0);
		CHECK(r.d[0] == 1);

		BareMachine plus(false);
		r = plus.begin().op({0x7001, opcode, 0, 6, 0x7002}).run();
		CHECK(r.exception == kAddressError);
		CHECK(Frame68000(r.a[7]).address == kCode + 3);
	}
}

/* How the ROM of the LC looks for the FPU */
TEST_CASE("cpu: MOVES in the CPU space finds the FPU, or a bus error")
{
	constexpr uint32_t kFpuInCpuSpace = 0x22000;
	for (const bool hasFpu : {false, true})
	{
		CAPTURE(hasFpu);
		BareMachine m(true, hasFpu);
		/* MOVEQ #7,D0; MOVEC D0,SFC; MOVES.W (A0),D1 */
		m.begin().setA(0, kFpuInCpuSpace).op({0x7007, 0x4E7B, 0x0000, 0x0E50, 0x1000});
		CHECK(m.run().exception == (hasFpu ? 0 : 2));
		/* In the memory, it reads */
		m.clear();
		m.word_(kData, 0x1234);
		m.begin().setA(0, kData).op({0x7005, 0x4E7B, 0x0000, 0x0E50, 0x1000});
		const Result r = m.run();
		CHECK(r.exception == 0);
		CHECK((r.d[1] & 0xFFFF) == 0x1234);
	}
}

TEST_CASE("cpu: RTE drops the whole frame of a 68020 address error")
{
	BareMachine m(true);
	/* Handler: MOVE.L #end,2(SP) ; RTE */
	constexpr uint32_t kFix = 0x5000, kEnd = kCode + 8;
	m.long_(kAddressError * 4, kFix);
	m.word_(kFix, 0x2F7C);
	m.long_(kFix + 2, kEnd);
	m.word_(kFix + 6, 2);
	m.word_(kFix + 8, 0x4E73);
	Result r = m.begin().setA(0, kOdd).op({0x4ED0}).run();
	CHECK(r.exception == 0);
	CHECK(r.a[7] == kStack);
}

TEST_CASE("cpu: an address error in user mode uses the supervisor stack")
{
	BareMachine m(false);
	/* MOVE #0,SR ; MOVE.W (A0),D0 */
	Result r = m.begin().setA(0, kOdd).op({0x46FC, 0x0000, 0x3010}).run();
	CHECK(r.exception == kAddressError);
	CHECK(r.a[7] == kStack - 14);
	CHECK((m68k_getSR_public() & 0x2000) != 0);
	const Frame68000 f(r.a[7]);
	CHECK((f.sr & 0xFF00) == 0);
	CHECK((f.status & 0x1F) == 0x11);
}

TEST_CASE("cpu: an odd interrupt handler is an address error, outside an instruction")
{
	BareMachine m(false);
	m.long_((24 + 4) * 4, kOdd);
	/* STOP #$2300 ; NOP */
	CHECK(m.begin().op({0x4E72, 0x2300, 0x4E71}).run().exception == -1);
	Result r = m.interrupt(4);
	CHECK(r.exception == kAddressError);
	const Frame68000 f(r.a[7]);
	CHECK(f.address == kOdd);
	CHECK((f.status & 0x1F) == 0x1E);
}

TEST_CASE("cpu: with an odd stack a 68000 halts until a reset")
{
	BareMachine m(false);
	/* MOVEA.L #$1F01,A7 ; MOVE.W D0,-(A7) ; NOP */
	Result r = m.begin().setA(7, 0x1F01).op({0x3F00, 0x4E71}).run();
	CHECK(r.exception == -1);
	CHECK(m.interrupt(7).exception == -1);
	CHECK(m.begin().setD(0, 5).run().exception == 0);

	/* An odd handler for the address error itself */
	m.long_(kAddressError * 4, kOdd);
	CHECK(m.begin().setA(0, kOdd).op({0x3010, 0x4E71}).run().exception == -1);

	/* A 68020 accepts an odd stack */
	BareMachine two(true);
	CHECK(two.begin().setA(7, 0x1F01).op({0x3F00}).run().exception == 0);
}

TEST_CASE("fpu: an operand whose mantissa has leading zeros is a normal number")
{
	struct
	{
		uint32_t in[3], out[3];
	} const cases[] = {
		/* Integers, as SANE loads them */
		{{0x403E0000, 0, 1}, {0x3FFF0000, 0x80000000, 0}},
		{{0x403E0000, 0, 204927}, {0x40100000, 0xC81FC000, 0}},
		{{0xC03E0000, 0, 204927}, {0xC0100000, 0xC81FC000, 0}},
		{{0x403E0000, 0x00000001, 0x00000001}, {0x401F0000, 0x80000000, 0x80000000}},
		{{0x403E0000, 0, 0}, {0, 0, 0}},
		{{0xC03E0000, 0, 0}, {0x80000000, 0, 0}},
		/* Those that were fine already */
		{{0x40100000, 0xC81FC000, 0}, {0x40100000, 0xC81FC000, 0}},
		{{0x7FFF0000, 0, 0}, {0x7FFF0000, 0, 0}},
		/* Too small to be normal */
		{{0x00020000, 0x10000000, 0}, {0x00000000, 0x40000000, 0}},
		/* The smallest that is: its exponent is 0, unlike on an Intel chip */
		{{0x00020000, 0x20000000, 0}, {0x00000000, 0x80000000, 0}},
	};
	for (const auto &[in, out] : cases)
	{
		CAPTURE(in[0]);
		CAPTURE(in[2]);
		BareMachine m(true, true);
		for (uint32_t i = 0; i < 3; i++)
			m.long_(kData + 4 * i, in[i]);
		/* FMOVE.X (A0)+,FP0 ; FMOVE.X FP0,(A0) ; MOVEM.L (A0),D0-D2 */
		Result r =
			m.begin().setA(0, kData).op({0xF218, 0x4800, 0xF210, 0x6800, 0x4CD0, 0x0007}).run();
		REQUIRE(r.exception == 0);
		for (int i = 0; i < 3; i++)
			CHECK(r.d[i] == out[i]);
	}
}

TEST_CASE("fpu: arithmetic on an operand whose mantissa has leading zeros")
{
	BareMachine m(true, true);
	m.long_(kData, 0x403E0000);
	m.long_(kData + 8, 204927);
	/* FMOVE.X (A0),FP0 ; FMUL.X (A0),FP0 ; FDIV.L D1,FP0 ; FMOVE.L FP0,D0 */
	Result r = m.begin()
				   .setA(0, kData)
				   .setD(1, 204927)
				   .op({0xF210, 0x4800, 0xF210, 0x4823, 0xF201, 0x4020, 0xF200, 0x6000})
				   .run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[0] == 204927);
}

TEST_CASE("fpu: FSAVE and FRESTORE with any register")
{
	constexpr uint32_t kIdle = 0x1F180000;
	BareMachine m(true, true);
	/* FMOVE.L D0,FP0 ; FSAVE -(A2) ; FRESTORE (A2)+ ; FMOVE.L FP0,D1 ; MOVE.L A2,D2 */
	Result r = m.begin()
				   .setA(2, kData + 64)
				   .setD(0, 1234)
				   .op({0xF200, 0x4000, 0xF322, 0x2612, 0xF35A, 0xF201, 0x6000, 0x240A})
				   .run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[1] == 1234);
	CHECK(r.d[2] == kData + 64);
	CHECK(r.d[3] == kIdle);

	/* The last long says what is pending: nothing.  FMOVE.L D0,FP0 ; FSAVE (A3) ;
	   MOVE.L 24(A3),D1 */
	r = m.begin().setA(3, kData).op({0xF200, 0x4000, 0xF313, 0x222B, 0x0018}).run();
	CHECK(r.exception == 0);
	CHECK(r.d[1] == 0x7C00FFFF);

	/* FSAVE (A3) ; FRESTORE (A3) ; FSAVE 4(A3) ; FRESTORE 4(A3) */
	r = m.begin()
			.setA(3, kData)
			.op({0xF200, 0x4000, 0xF313, 0xF353, 0xF32B, 0x0004, 0xF36B, 0x0004})
			.run();
	CHECK(r.exception == 0);
	CHECK(r.a[3] == kData);

	/* Those that a 68881 doesn't have: FSAVE (A2)+, FSAVE D0, FRESTORE -(A2) */
	for (uint16_t bad : {0xF31A, 0xF300, 0xF362})
	{
		CAPTURE(bad);
		CHECK(m.begin().setA(2, kData + 64).op({bad}).run().exception == 11);
	}
}

TEST_CASE("fpu: an empty FRESTORE resets it, and FSAVE then saves an empty frame")
{
	BareMachine m(true, true);
	/* FMOVE.L D0,FP0 ; CLR.L -(A2) ; FRESTORE (A2)+ ; FSAVE -(A2) ; MOVE.L (A2),D1 ;
	   MOVE.L A2,D2 ; FMOVE.X FP0,(A3) ; MOVEM.L (A3),D3-D5 ; FSAVE -(A2) ; MOVE.L (A2),D6 */
	Result r = m.begin()
				   .setA(2, kData + 64)
				   .setA(3, kData + 128)
				   .setD(0, 1234)
				   .op({0xF200, 0x4000, 0x42A2, 0xF35A, 0xF322, 0x2212, 0x240A, 0xF213, 0x6800,
						0x4CD3, 0x0038, 0xF322, 0x2C12})
				   .run();
	REQUIRE(r.exception == 0);
	CHECK((r.d[1] >> 24) == 0);
	CHECK(r.d[2] == kData + 60);
	/* Not a number */
	CHECK(r.d[3] == 0x7FFF0000);
	CHECK(r.d[4] == 0xFFFFFFFF);
	CHECK(r.d[5] == 0xFFFFFFFF);
	/* It was used again */
	CHECK((r.d[6] >> 24) == 0x1F);
}

TEST_CASE("fpu: FRESTORE refuses a frame of another FPU")
{
	BareMachine m(true, true);
	/* An idle frame of a 68882, another version of a 68881, and a BUSY frame */
	for (uint32_t frame : {0x1F380000u, 0x20180000u, 0x1FB40000u})
	{
		CAPTURE(frame);
		m.long_(kData, frame);
		/* FRESTORE (A2)+ ; NOP */
		Result r = m.begin().setA(2, kData).op({0xF35A, 0x4E71}).run();
		CHECK(r.exception == 14);
		CHECK(r.a[2] == kData);
	}

	/* Only the first word counts */
	m.long_(kData, 0x1F18ABCD);
	Result r = m.begin().setA(2, kData).op({0xF35A}).run();
	CHECK(r.exception == 0);
	CHECK(r.a[2] == kData + 28);

	/* FRESTORE 2(PC), of an empty frame ; BRA.S over it */
	r = m.begin().op({0xF37A, 0x0004, 0x6004, 0x0000, 0x0000}).run();
	CHECK(r.exception == 0);
}

TEST_CASE("fpu: FSAVE and FRESTORE are for the supervisor")
{
	BareMachine m(true, true);
	for (uint16_t op : {0xF322, 0xF35A})
	{
		CAPTURE(op);
		/* MOVE #0,SR ; FSAVE -(A2) or FRESTORE (A2)+ */
		Result r = m.begin().setA(2, kData + 64).op({0x46FC, 0x0000, op}).run();
		CHECK(r.exception == 8);
		CHECK(r.a[2] == kData + 64);
	}
}

TEST_CASE("fpu: packed decimal, stored and loaded")
{
	BareMachine m(true, true);
	/* FMOVE.L D0,FP0 ; FMOVE.P FP0,(A2)+{#3} ; MOVE.L (A3),D1 ; MOVE.L 4(A3),D2 */
	Result r = m.begin()
				   .setA(2, kData)
				   .setA(3, kData)
				   .setD(0, static_cast<uint32_t>(-12345))
				   .op({0xF200, 0x4000, 0xF21A, 0x6C03, 0x2213, 0x242B, 0x0004})
				   .run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[1] == 0x80040001);
	CHECK(r.d[2] == 0x23000000);
	CHECK(r.a[2] == kData + 12);

	/* The k-factor in D4, of which only 7 bits count: FMOVE.P FP0,-(A2){D4} */
	r = m.begin()
			.setA(2, kData + 12)
			.setA(3, kData)
			.setD(0, 12345)
			.setD(4, 0xFFFFFF85)
			.op({0xF200, 0x4000, 0xF222, 0x7C40, 0x2213, 0x242B, 0x0004})
			.run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[1] == 0x00040001);
	CHECK(r.d[2] == 0x23450000);
	CHECK(r.a[2] == kData);

	/* -1.2345E+4: FMOVE.P (A2)+,FP1 ; FMOVE.L FP1,D1 */
	m.long_(kData, 0x80040001);
	m.long_(kData + 4, 0x23450000);
	m.long_(kData + 8, 0);
	r = m.begin().setA(2, kData).op({0xF21A, 0x4C80, 0xF201, 0x6080}).run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[1] == static_cast<uint32_t>(-12345));
	CHECK(r.a[2] == kData + 12);

	/* As a constant, in arithmetic: FMOVE.L D0,FP0 ; FADD.P #2.5E+0,FP0 ; FMOVE.L FP0,D1 */
	r = m.begin()
			.setD(0, 40)
			.op({0xF200, 0x4000, 0xF23C, 0x4C22, 0x0000, 0x0002, 0x5000, 0x0000, 0x0000, 0x0000,
				 0xF200, 0x6000, 0x2200})
			.run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[1] == 42); /* 42.5, to even */
}

TEST_CASE("fpu: a store in packed decimal rounds as the control register says")
{
	BareMachine m(true, true);
	/* FMOVE.L D3,FPCR ; FMOVE.L D0,FP0 ; FMOVE.P FP0,(A2){#1} ; MOVE.L (A2),D1 */
	for (const auto &[fpcr, digit] :
		 {std::pair{0x00u, 2u}, std::pair{0x10u, 2u}, std::pair{0x20u, 2u}, std::pair{0x30u, 3u}})
	{
		CAPTURE(fpcr);
		Result r = m.begin()
					   .setA(2, kData)
					   .setD(0, 25)
					   .setD(3, fpcr)
					   .op({0xF203, 0x9000, 0xF200, 0x4000, 0xF212, 0x6C01, 0x2212})
					   .run();
		REQUIRE(r.exception == 0);
		CHECK(r.d[1] == (0x00010000 | digit));
	}
}

TEST_CASE("fpu: an infinity in packed decimal")
{
	BareMachine m(true, true);
	m.long_(kData, 0xFFFF0000);
	m.long_(kData + 4, 0);
	m.long_(kData + 8, 0);
	/* FMOVE.P (A2),FP0 ; FMOVE.L FPSR,D1 ; FMOVE.P FP0,12(A2){#17} ; MOVE.L 12(A2),D2 */
	Result r = m.begin()
				   .setA(2, kData)
				   .op({0xF212, 0x4C00, 0xF201, 0xA800, 0xF22A, 0x6C11, 0x000C, 0x242A, 0x000C})
				   .run();
	REQUIRE(r.exception == 0);
	CHECK((r.d[1] >> 24) == 0x0A); /* N and I */
	CHECK(r.d[2] == 0xFFFF0000);
}

/* ── FPU exceptions ───────────────────────────────────── */

namespace
{

struct Extended
{
	uint16_t signAndExponent;
	uint64_t mantissa;
	bool operator==(const Extended &) const = default;
};

constexpr uint64_t kTopBit = uint64_t{1} << 63;
constexpr Extended kOne{0x3FFF, kTopBit}, kThree{0x4000, 0xC000000000000000}, kZero{0, 0},
	kInfinity{0x7FFF, 0}, kHuge{0x7FFE, kTopBit}, kTiny{0x0001, kTopBit},
	kQuietNaN{0x7FFF, 0xC000000000000005}, kSignalingNaN{0x7FFF, 0x8000000000000005};

void store(BareMachine &m, uint32_t addr, const Extended &x)
{
	m.word_(addr, x.signAndExponent);
	m.word_(addr + 2, 0);
	m.long_(addr + 4, static_cast<uint32_t>(x.mantissa >> 32));
	m.long_(addr + 8, static_cast<uint32_t>(x.mantissa));
}

Extended load(const BareMachine &m, uint32_t addr)
{
	return {m.wordAt(addr), (uint64_t{m.longAt(addr + 4)} << 32) | m.longAt(addr + 8)};
}

constexpr uint32_t kResultAt = kData + 24;

/* FPx.X FP1,FP0 */
BareMachine &calculate(BareMachine &m, uint32_t fpcr, uint16_t operation, const Extended &first,
					   const Extended &second)
{
	store(m, kData, first);
	store(m, kData + 12, second);
	/* FMOVE.L D7,FPCR ; FMOVEM.X (A0),FP0-FP1 ; the operation */
	return m.begin().setA(0, kData).setD(7, fpcr).op(
		{0xF207, 0x9000, 0xF210, 0xD0C0, 0xF200, static_cast<uint16_t>(0x0400 | operation)});
}

/* The FPSR goes in D1, FP0 in memory */
Result readBack(BareMachine &m)
{
	/* FMOVE.L FPSR,D1 ; FMOVEM.X FP0,24(A0) */
	return m.op({0xF201, 0xA800, 0xF228, 0xF080, 24}).run();
}

/* The same, by the handler of an exception */
void readBackInHandler(BareMachine &m, int vector)
{
	uint32_t at = 0x3000;
	m.long_(static_cast<uint32_t>(vector) * 4, at);
	/* ... ; JMP to the usual handler */
	for (uint16_t w :
		 {0xF201, 0xA800, 0xF228, 0xF080, 24, 0x4EF8, static_cast<int>(kHandlers) + vector * 2})
	{
		m.word_(at, w);
		at += 2;
	}
}

constexpr uint16_t kFDiv = 0x20, kFMod = 0x21, kFAdd = 0x22, kFMul = 0x23, kFRem = 0x25,
				   kFCmp = 0x38;

} // namespace

TEST_CASE("fpu: each exception has its bits, its vector and its result")
{
	constexpr Extended kDefaultNaN{0x7FFF, 0xFFFFFFFFFFFFFFFF};
	const struct
	{
		uint16_t operation;
		Extended first, second;
		uint32_t exceptions, accrued;
		int vector;
		Extended result;
		bool isStoredWithTrap;
	} cases[] = {
		{kFAdd, kOne, kSignalingNaN, 0x4000, 0x80, 54, {0x7FFF, 0xC000000000000005}, false},
		{kFDiv, kZero, kZero, 0x2000, 0x80, 52, kDefaultNaN, false},
		{kFMul, kHuge, kHuge, 0x1000, 0x48, 53, kInfinity, true},
		{kFMul, kTiny, kTiny, 0x0A00, 0x28, 51, kZero, true},
		{kFDiv, kOne, kZero, 0x0400, 0x10, 50, kInfinity, false},
		{kFDiv, kOne, kThree, 0x0200, 0x08, 49, {0x3FFD, 0xAAAAAAAAAAAAAAAB}, true},
	};
	for (const auto &c : cases)
	{
		CAPTURE(c.vector);
		BareMachine m(true, true);
		Result r = readBack(calculate(m, 0, c.operation, c.first, c.second));
		CHECK(r.exception == 0);
		CHECK((r.d[1] & 0xFF00) == c.exceptions);
		CHECK((r.d[1] & 0xFF) == c.accrued);
		CHECK(load(m, kResultAt) == c.result);

		/* FNOP waits for the 68881 */
		readBackInHandler(m, c.vector);
		r = calculate(m, c.exceptions, c.operation, c.first, c.second).op({0xF280, 0x0000}).run();
		CHECK(r.exception == c.vector);
		CHECK((r.d[1] & 0xFF00) == c.exceptions);
		CHECK(load(m, kResultAt) == (c.isStoredWithTrap ? c.result : c.first));
		/* The frame has 4 words, and FNOP will start again */
		CHECK(m.wordAt(r.a[7] + 6) == c.vector * 4);
		CHECK(m.longAt(m.longAt(r.a[7] + 2)) == 0xF2800000);
	}
}

TEST_CASE("fpu: a decimal number that isn't exact has an exception of its own")
{
	BareMachine m(true, true);
	/* FMOVE.L D7,FPCR ; FMOVE.P #1E-1,FP0 ; FMOVE.L FPSR,D1, which waits too */
	for (const auto &[fpcr, vector] : {std::pair{0x0000, 0}, {0x0200, 0}, {0x0100, 49}})
	{
		CAPTURE(fpcr);
		Result r =
			m.begin()
				.setD(7, static_cast<uint32_t>(fpcr))
				.op({0xF207, 0x9000, 0xF23C, 0x4C00, 0x4001, 0x0001, 0, 0, 0, 0, 0xF201, 0xA800})
				.run();
		CHECK(r.exception == vector);
		if (vector == 0) CHECK((r.d[1] & 0xFFFF) == 0x0108);
	}
}

TEST_CASE("fpu: the exceptions are those of the last instruction, the accrued ones stay")
{
	BareMachine m(true, true);
	/* 1/0, then FMOVE.L #3,FP0 ; FMOVE.L FPSR,D2 */
	Result r = calculate(m, 0, kFDiv, kOne, kZero)
				   .op({0xF23C, 0x4000, 0x0000, 0x0003, 0xF202, 0xA800})
				   .run();
	CHECK(r.exception == 0);
	CHECK(r.d[2] == 0x10);
}

TEST_CASE("fpu: a handler returns, and the interrupted instruction runs")
{
	constexpr uint32_t kHandler = 0x3000;
	BareMachine m(true, true);
	m.long_(50 * 4, kHandler);

	SUBCASE("a plain RTE is enough on a 68881")
	{
		m.word_(kHandler, 0x4E73);
		/* 1/0 ; FMOVE.L #3,FP2 ; FMOVE.L FP2,D3 */
		Result r = calculate(m, 0x0400, kFDiv, kOne, kZero)
					   .op({0xF23C, 0x4100, 0x0000, 0x0003, 0xF203, 0x6100})
					   .run();
		CHECK(r.exception == 0);
		CHECK(r.d[3] == 3);
	}
	SUBCASE("it can cause the exception again")
	{
		/* FSAVE -(A7) ; BCLR #3,24(A7) ; FRESTORE (A7)+ ; MOVE.L #$0864,$C8: the usual
		   handler, which stops the test ; RTE */
		uint32_t at = kHandler;
		for (uint16_t w :
			 {0xF327, 0x08AF, 0x0003, 0x0018, 0xF35F, 0x21FC, 0x0000, 0x0864, 0x00C8, 0x4E73})
		{
			m.word_(at, static_cast<uint16_t>(w));
			at += 2;
		}
		Result r = calculate(m, 0x0400, kFDiv, kOne, kZero).op({0xF280, 0x0000}).run();
		CHECK(r.exception == 50);
	}
}

TEST_CASE("fpu: FSAVE takes a pending exception along")
{
	BareMachine m(true, true);
	/* 1/0 ; FSAVE 64(A0) ; FNOP: nothing left to report */
	Result r = calculate(m, 0x0400, kFDiv, kOne, kZero).op({0xF328, 64, 0xF280, 0x0000}).run();
	CHECK(r.exception == 0);
	CHECK(m.longAt(kData + 64 + 24) == 0x7400FFFF);
	/* The exceptional operand: the zero */
	CHECK(load(m, kData + 64 + 8) == kZero);

	/* ... until FRESTORE brings it back */
	r = calculate(m, 0x0400, kFDiv, kOne, kZero)
			.op({0xF328, 64, 0xF280, 0x0000, 0xF368, 64, 0xF280, 0x0000})
			.run();
	CHECK(r.exception == 50);
}

TEST_CASE("fpu: an overflow gives its handler the number with another exponent")
{
	BareMachine m(true, true);
	Result r = calculate(m, 0x1000, kFMul, kHuge, kHuge).op({0xF328, 64}).run();
	CHECK(r.exception == 0);
	/* 2^32766, of which the exponent doesn't fit: $BFFD - $6000 */
	CHECK(load(m, kData + 64 + 8) == Extended{0x5FFD, kTopBit});
}

TEST_CASE("fpu: a store reports its exception at once, in a longer frame")
{
	BareMachine m(true, true);
	/* FMOVE.L D7,FPCR ; FMOVE.L D0,FP0 ; FMOVE.B FP0,(A3) ; MOVEQ #1,D6 */
	for (const auto &[value, stored] :
		 {std::pair{300u, 0x7F}, {static_cast<uint32_t>(-300), 0x80}, {100u, 100}})
	{
		CAPTURE(value);
		m.begin().setA(3, kData).setD(0, value).setD(7, 0x2000).setD(6, 0).op(
			{0xF207, 0x9000, 0xF200, 0x4000, 0xF213, 0x7800, 0x7C01});
		m.byte_(kData, 0);
		Result r = m.run();
		CHECK((m.wordAt(kData) >> 8) == stored);
		if (value == 100)
		{
			CHECK(r.exception == 0);
			continue;
		}
		CHECK(r.exception == 52);
		CHECK(r.d[6] == 0);
		CHECK(r.a[7] == 0x2000 - 20);
		CHECK(m.wordAt(r.a[7] + 6) == 0x9000 + 52 * 4);
		CHECK(m.wordAt(m.longAt(r.a[7] + 2)) == 0x7C01);	 /* after the store */
		CHECK(m.longAt(m.longAt(r.a[7] + 8)) == 0xF2137800); /* the store */
		CHECK(m.wordAt(r.a[7] + 14) == 0xF213);
		CHECK(m.longAt(r.a[7] + 16) == kData);
	}
}

TEST_CASE("fpu: RTE from the middle of a store")
{
	constexpr uint32_t kHandler = 0x3000;
	BareMachine m(true, true);
	m.long_(52 * 4, kHandler);
	m.word_(kHandler, 0x4E73);
	Result r = m.begin()
				   .setA(3, kData)
				   .setD(0, 300)
				   .setD(7, 0x2000)
				   .setD(6, 0)
				   .op({0xF207, 0x9000, 0xF200, 0x4000, 0xF213, 0x7800, 0x7C01})
				   .run();
	CHECK(r.exception == 0);
	CHECK(r.d[6] == 1);
	CHECK(r.a[7] == 0x2000);
}

TEST_CASE("fpu: conditions that don't expect a NaN")
{
	constexpr uint16_t kFBgt = 0xF292, kFBogt = 0xF282;
	BareMachine m(true, true);
	/* The compare, then the branch over MOVEQ #1,D6 ; FMOVE.L FPSR,D2 */
	auto branch = [&](uint32_t fpcr, uint16_t opcode)
	{
		return calculate(m, fpcr, kFCmp, kOne, kQuietNaN)
			.setD(6, 0)
			.op({opcode, 0x0004, 0x7C01, 0xF202, 0xA800})
			.run();
	};
	Result r = branch(0, kFBgt);
	CHECK(r.exception == 0);
	CHECK(r.d[6] == 1);
	CHECK((r.d[2] & 0xFFFF) == 0x8080);

	r = branch(0x8000, kFBogt);
	CHECK(r.exception == 0);
	CHECK((r.d[2] & 0xFFFF) == 0);

	r = branch(0x8000, kFBgt);
	CHECK(r.exception == 48);
	CHECK(m.wordAt(m.longAt(r.a[7] + 2)) == kFBgt);
}

TEST_CASE("fpu: FPIAR has the address of the last instruction, if an exception is enabled")
{
	BareMachine m(true, true);
	/* FMOVE.L FPIAR,D3 */
	Result r = calculate(m, 0x0400, kFAdd, kOne, kOne).op({0xF203, 0xA400}).run();
	CHECK(m.longAt(r.d[3]) == (0xF2000400 | kFAdd));
	r = calculate(m, 0, kFAdd, kOne, kOne).op({0xF203, 0xA400}).run();
	CHECK(r.d[3] == 0);
}

TEST_CASE("fpu: rounding to single precision limits the exponent too")
{
	BareMachine m(true, true);
	const Extended big{0x3FFF + 100, kTopBit};
	/* 2^200 fits in an extended or a double number, not in a single one */
	Result r = readBack(calculate(m, 0x0040, kFMul, big, big));
	CHECK((r.d[1] & 0x1000) != 0);
	CHECK(load(m, kResultAt) == kInfinity);
	r = readBack(calculate(m, 0x0080, kFMul, big, big));
	CHECK((r.d[1] & 0xFF00) == 0);
	CHECK(load(m, kResultAt) == Extended{0x3FFF + 200, kTopBit});
}

TEST_CASE("fpu: FCMP with infinities")
{
	constexpr Extended kMinusInfinity{0xFFFF, 0};
	const struct
	{
		Extended first, second;
		uint32_t flags; /* N, Z, I, NAN */
	} cases[] = {
		{kInfinity, kInfinity, 4},		{kMinusInfinity, kMinusInfinity, 12},
		{kInfinity, kMinusInfinity, 0}, {kMinusInfinity, kInfinity, 8},
		{kOne, kInfinity, 8},			{kInfinity, kOne, 0},
		{kOne, kQuietNaN, 1},
	};
	BareMachine m(true, true);
	for (const auto &c : cases)
	{
		Result r = readBack(calculate(m, 0, kFCmp, c.first, c.second));
		CHECK(r.exception == 0);
		CHECK((r.d[1] >> 24) == c.flags);
		CHECK((r.d[1] & 0xFFFF) == 0);
	}
}

TEST_CASE("fpu: FMOD and FREM keep 7 bits of the quotient")
{
	constexpr Extended kMinusEleven{0xC002, 0xB000000000000000};
	BareMachine m(true, true);
	/* -11 / 3: -3 rest -2, or -4 rest 1 */
	Result r = readBack(calculate(m, 0, kFMod, kMinusEleven, kThree));
	CHECK(((r.d[1] >> 16) & 0xFF) == 0x83);
	CHECK(load(m, kResultAt) == Extended{0xC000, kTopBit});
	r = readBack(calculate(m, 0, kFRem, kMinusEleven, kThree));
	CHECK(((r.d[1] >> 16) & 0xFF) == 0x84);
	CHECK(load(m, kResultAt) == kOne);
}

TEST_CASE("fpu: functions near zero keep their digits")
{
	constexpr Extended kSmall{0x3FFF - 50, kTopBit};
	BareMachine m(true, true);
	/* FSINH, FETOXM1, FTANH, FATANH of 2^-50 are close to 2^-50 */
	for (uint16_t operation : {0x02, 0x08, 0x09, 0x0D})
	{
		CAPTURE(operation);
		readBack(calculate(m, 0, operation, kOne, kSmall));
		const Extended result = load(m, kResultAt);
		const bool isJustBelow = result.signAndExponent == 0x3FFF - 51;
		CHECK((isJustBelow || result.signAndExponent == 0x3FFF - 50));
		CHECK((isJustBelow ? ~result.mantissa : result.mantissa - kTopBit) < 0x10000);
	}
}

TEST_CASE("fpu: the sine and cosine of a very large angle")
{
	/* 2^70 times pi/2: a whole number of turns.  From 2^63 on, the library gives up */
	constexpr Extended kManyTurns{0x3FFF + 70, 0xC90FDAA22168C235};
	BareMachine m(true, true);
	Result r = readBack(calculate(m, 0, 0x0E, kOne, kManyTurns));
	CHECK((r.d[1] & 0xFFFF) == 0x0208);
	CHECK(load(m, kResultAt) == kZero);
	r = readBack(calculate(m, 0, 0x1D, kOne, kManyTurns));
	CHECK((r.d[1] & 0xFFFF) == 0x0208);
	CHECK(load(m, kResultAt) == kOne);
}

TEST_CASE("fpu: FScc can write to an absolute address")
{
	BareMachine m(true, true);
	m.long_(0x6000, 0x55555555);
	/* FST.B $6000.W, then FSF.B $6001.L */
	const Result r = m.begin().op({0xF278, 0x000F, 0x6000, 0xF279, 0x0000, 0x0000, 0x6001}).run();
	CHECK(r.exception == 0);
	CHECK(m.longAt(0x6000) == 0xFF005555);
}

TEST_CASE("fpu: the instructions of the 68040 don't exist on a 68881")
{
	BareMachine m(true, true);
	/* FSMOVE, FDMOVE, FSADD, FDSUB */
	for (uint16_t operation : {0x40, 0x44, 0x62, 0x6C})
	{
		CAPTURE(operation);
		CHECK(readBack(calculate(m, 0, operation, kOne, kOne)).exception == 11);
	}
}

/* ── The disassembler ─────────────────────────────────── */

namespace
{

/* The text of the first instruction, with its number of words if it isn't that of WORDS */
std::string disassembled(std::initializer_list<uint16_t> words)
{
	BareMachine m(true);
	m.begin().op(words);
	uint32_t pc = kCode;
	std::string text = Disassemble(pc);
	const size_t length = (pc - kCode) / 2;
	return length == words.size() ? text : text + " in " + std::to_string(length) + " words";
}

} // namespace

TEST_CASE("disassembler: an index")
{
	/* The Control Panel of System 6, around its bug: https://github.com/fstark/maxivmac/pull/126 */
	CHECK(disassembled({0x2070, 0x0014}) == "MOVEA.L $14(A0,D0.W), A0");
	CHECK(disassembled({0x3D78, 0x004E, 0xFF60}) == "MOVE.W $4E, -$A0(A6)");

	CHECK(disassembled({0x1030, 0x0000}) == "MOVE.B (A0,D0.W), D0");
	CHECK(disassembled({0x1031, 0x98FE}) == "MOVE.B -$2(A1,A1.L), D0");
	CHECK(disassembled({0x2032, 0x1C08}) == "MOVE.L $8(A2,D1.L*4), D0");
	CHECK(disassembled({0x11B0, 0x0001, 0x1002}) == "MOVE.B $1(A0,D0.W), $2(A0,D1.W)");
	/* The table of a switch: JMP from kCode + 2, 6 bytes further */
	CHECK(disassembled({0x4EFB, 0x0006}) == "JMP $1008(PC,D0.W)");
}

TEST_CASE("disassembler: the long form of an index")
{
	CHECK(disassembled({0x2030, 0x0120, 0x1234}) == "MOVE.L $1234(A0,D0.W), D0");
	CHECK(disassembled({0x2030, 0x0130, 0xFFFF, 0xFFF0}) == "MOVE.L -$10(A0,D0.W), D0");
	CHECK(disassembled({0x2030, 0x0110}) == "MOVE.L (A0,D0.W), D0");
	CHECK(disassembled({0x2030, 0x0160, 0x0008}) == "MOVE.L $8(A0), D0");
	CHECK(disassembled({0x2030, 0x01A0, 0x0008}) == "MOVE.L $8(D0.W), D0");
	CHECK(disassembled({0x2030, 0x01F0, 0x0000, 0x1000}) == "MOVE.L $1000, D0");
	CHECK(disassembled({0x2030, 0x01D0}) == "MOVE.L $0, D0");

	/* An address from memory, with the index before and after */
	CHECK(disassembled({0x2030, 0x0121, 0x0014}) == "MOVE.L ([$14,A0,D0.W]), D0");
	CHECK(disassembled({0x2030, 0x1D22, 0x0014, 0x0008}) == "MOVE.L ([$14,A0,D1.L*4],$8), D0");
	CHECK(disassembled({0x2030, 0x1D27, 0x0014, 0xFFFF, 0xFFF8}) ==
		  "MOVE.L ([$14,A0],D1.L*4,-$8), D0");
	CHECK(disassembled({0x2030, 0x0151}) == "MOVE.L ([A0]), D0");
	CHECK(disassembled({0x2030, 0x01E1, 0x0A5C}) == "MOVE.L ([$A5C]), D0");

	CHECK(disassembled({0x203B, 0x0120, 0x0010}) == "MOVE.L $1012(PC,D0.W), D0");
	CHECK(disassembled({0x203B, 0x01A0, 0x0010}) == "MOVE.L $10(ZPC,D0.W), D0");
}

TEST_CASE("disassembler: numbers are hexadecimal, and offsets have a sign")
{
	CHECK(disassembled({0x4E56, 0xFF60}) == "LINK A6, #-$A0");
	CHECK(disassembled({0x4E56, 0x0000}) == "LINK A6, #$0");
	CHECK(disassembled({0x2F2E, 0x0008}) == "MOVE.L $8(A6), -(A7)");
	CHECK(disassembled({0x2038, 0x016A}) == "MOVE.L $16A, D0");
	CHECK(disassembled({0x2038, 0x8000}) == "MOVE.L $FFFF8000, D0");
	CHECK(disassembled({0x2039, 0x0040, 0x0000}) == "MOVE.L $400000, D0");
	CHECK(disassembled({0x41FA, 0xFFFE}) == "LEA $1000(PC), A0");
	CHECK(disassembled({0x303C, 0xFFFF}) == "MOVE.W #$FFFF, D0");
	CHECK(disassembled({0x0000, 0x0080}) == "ORI.B #$80, D0");
	CHECK(disassembled({0x0C80, 0x6364, 0x6576}) == "CMP.L #$63646576, D0");
	CHECK(disassembled({0x003C, 0x0010}) == "OR.B #$10, CCR");
	CHECK(disassembled({0x0800, 0x001F}) == "BTST #$1F, D0");
	CHECK(disassembled({0x70FF}) == "MOVEQ #-$1, D0");
	CHECK(disassembled({0x5048}) == "ADDQA #$8, A0");
	CHECK(disassembled({0x60FE}) == "BRA $1000");
	CHECK(disassembled({0x6AFE}) == "BPL $1000");
	CHECK(disassembled({0x51C8, 0xFFFE}) == "DBF D0, $1000");
	CHECK(disassembled({0x4E4F}) == "TRAP #$F");
	CHECK(disassembled({0xB308}) == "CMP.B (A0)+, (A1)+");
	CHECK(disassembled({0xC300}) == "ABCD D0, D1");
	CHECK(disassembled({0x4C41, 0x0800}) == "DIVS.L D1, D0");
	CHECK(disassembled({0x4C41, 0x0C02}) == "DIVS.L D1, D2:D0");
	CHECK(disassembled({0x4C41, 0x0802}) == "DIVSL.L D1, D2:D0");
}

TEST_CASE("disassembler: the instructions that only a 68020 has")
{
	CHECK(disassembled({0x8348, 0x0030}) == "PACK -(A0), -(A1), #$30");
	CHECK(disassembled({0x8541, 0x3030}) == "PACK D1, D2, #$3030");
	CHECK(disassembled({0x8380, 0x3030}) == "UNPK D0, D1, #$3030");
	CHECK(disassembled({0x02D0, 0x9000}) == "CMP2.W (A0), A1");
	CHECK(disassembled({0x04E8, 0x1800, 0x0008}) == "CHK2.L $8(A0), D1");
	CHECK(disassembled({0x0AD0, 0x0081}) == "CAS.B D1, D2, (A0)");
	CHECK(disassembled({0x0EE8, 0x0081, 0x0008}) == "CAS.L D1, D2, $8(A0)");
	CHECK(disassembled({0x0EFC, 0x8080, 0x90C1}) == "CAS2.L D0:D1, D2:D3, (A0):(A1)");
	CHECK(disassembled({0x0E90, 0x1000}) == "MOVES.L (A0), D1");
	CHECK(disassembled({0x0E50, 0x9800}) == "MOVES.W A1, (A0)");
	CHECK(disassembled({0xE8C0, 0x0108}) == "BFTST D0{$4:$8}");
	CHECK(disassembled({0xE9E8, 0x1100, 0x0008}) == "BFEXTU $8(A0){$4:$20}, D1");
	CHECK(disassembled({0xEFD0, 0x18A3}) == "BFINS D1, (A0){D2:D3}");
}

TEST_CASE("disassembler: the FPU")
{
	/* "MC68881/MC68882 Floating-Point Coprocessor User's Manual", 4.7 */
	CHECK(disassembled({0xF200, 0x0522}) == "FADD.X FP1, FP2");
	CHECK(disassembled({0xF228, 0x5522, 0x0008}) == "FADD.D $8(A0), FP2");
	CHECK(disassembled({0xF200, 0x4080}) == "FMOVE.L D0, FP1");
	CHECK(disassembled({0xF200, 0x0004}) == "FSQRT.X FP0");
	CHECK(disassembled({0xF200, 0x0084}) == "FSQRT.X FP0, FP1");
	CHECK(disassembled({0xF200, 0x043A}) == "FTST.X FP1");
	CHECK(disassembled({0xF200, 0x0532}) == "FSINCOS.X FP1, FP2:FP2");
	CHECK(disassembled({0xF200, 0x5C80}) == "FMOVECR.X #$0, FP1");
	CHECK(disassembled({0xF23C, 0x5422, 0x3FF0, 0x0000, 0x0000, 0x0000}) ==
		  "FADD.D #$3FF0000000000000, FP0");
	CHECK(disassembled({0xF23C, 0x4422, 0x3F80, 0x0000}) == "FADD.S #$3F800000, FP0");
	CHECK(disassembled({0xF227, 0x6880}) == "FMOVE.X FP1, -(A7)");
	CHECK(disassembled({0xF210, 0x6C03}) == "FMOVE.P FP0, (A0){#$3}");
	CHECK(disassembled({0xF210, 0x6C7D}) == "FMOVE.P FP0, (A0){#-$3}");
	CHECK(disassembled({0xF210, 0x7C10}) == "FMOVE.P FP0, (A0){D1}");
	CHECK(disassembled({0xF200, 0xB000}) == "FMOVE.L FPCR, D0");
	CHECK(disassembled({0xF210, 0x9800}) == "FMOVEM.L (A0), FPCR/FPSR");
	CHECK(disassembled({0xF227, 0xE00C}) == "FMOVEM.X FP2/FP3, -(A7)");
	CHECK(disassembled({0xF21F, 0xD030}) == "FMOVEM.X (A7)+, FP2/FP3");
	CHECK(disassembled({0xF227, 0xE810}) == "FMOVEM.X D1, -(A7)");
	CHECK(disassembled({0xF281, 0x0010}) == "FBEQ.W $1012");
	CHECK(disassembled({0xF2CE, 0x0000, 0x0010}) == "FBNE.L $1012");
	CHECK(disassembled({0xF280, 0x0000}) == "FNOP");
	CHECK(disassembled({0xF248, 0x0001, 0xFFFC}) == "FDBEQ D0, $1000");
	CHECK(disassembled({0xF240, 0x0012}) == "FSGT.B D0");
	CHECK(disassembled({0xF27C, 0x0001}) == "FTRAPEQ");
	CHECK(disassembled({0xF27A, 0x0001, 0x1234}) == "FTRAPEQ.W #$1234");
	CHECK(disassembled({0xF327}) == "FSAVE -(A7)");
	CHECK(disassembled({0xF35F}) == "FRESTORE (A7)+");

	/* Not instructions of the FPU: only the first word */
	CHECK(disassembled({0xF200, 0x2000}) == "$F200 in 1 words");
	CHECK(disassembled({0xF010, 0x4200}) == "$F010 in 1 words");

	/* Nor these: the FPU can't use those addresses, or those reserved codes */
	CHECK(disassembled({0xF33C, 0x1234, 0x5678}) == "$F33C in 1 words");
	CHECK(disassembled({0xF37C, 0x1234, 0x5678}) == "$F37C in 1 words");
	CHECK(disassembled({0xF300}) == "$F300");
	CHECK(disassembled({0xF318}) == "$F318");
	CHECK(disassembled({0xF360}) == "$F360");
	CHECK(disassembled({0xF23D, 0x4000}) == "$F23D in 1 words");
	CHECK(disassembled({0xF200, 0x4800}) == "$F200 in 1 words");
	CHECK(disassembled({0xF208, 0x4000}) == "$F208 in 1 words");
	CHECK(disassembled({0xF23C, 0x6000}) == "$F23C in 1 words");
	CHECK(disassembled({0xF200, 0x8000}) == "$F200 in 1 words");
	CHECK(disassembled({0xF200, 0xA000}) == "$F200 in 1 words");
	CHECK(disassembled({0xF27D, 0x0001}) == "$F27D in 1 words");
	CHECK(disassembled({0xF208, 0xA400}) == "FMOVE.L FPIAR, A0");
	CHECK(disassembled({0xF2C0, 0x0000, 0x0000}) == "FBF.L $1002");
}

TEST_CASE("disassembler: every index is as long as for the processor")
{
	BareMachine m(true);
	int wrong = 0;
	for (uint32_t ext = 0; ext < 0x10000; ext++)
	{
		const bool isLong = (ext & 0x100) != 0;
		const bool isReserved = (ext & 0x08) != 0 || (ext & 0x30) == 0 || (ext & 7) == 4 ||
								((ext & 0x40) != 0 && (ext & 7) > 4);
		if (isLong && isReserved) continue;
		/* LEA with A1 or the PC, and even addresses in what follows */
		const uint16_t opcode = (ext & 0x200) != 0 ? 0x41F1 : 0x41FB;
		m.begin().op({opcode, static_cast<uint16_t>(ext), 0x0010, 0x0020, 0x0030, 0x0040, 0x0050});
		uint32_t pc = kCode;
		const std::string text = Disassemble(pc);
		if (pc != m.pcAfterOne() || text.find('?') != std::string::npos) wrong++;
	}
	CHECK(wrong == 0);
}

TEST_CASE("disassembler: every instruction is as long as for the processor")
{
	BareMachine m(true);
	std::string wrong;
	int compared = 0;
	for (uint32_t opcode = 0; opcode < 0xF000; opcode++)
	{
		if (opcode >> 12 == 0xA) continue;				   /* the traps of the Mac */
		if (opcode >= 0x06C0 && opcode < 0x0700) continue; /* CALLM: not in our processor */
		if (opcode >= 0x4E80 && opcode < 0x4F00) continue; /* JSR and JMP: they go elsewhere */

		m.clear();
		m.begin().op({static_cast<uint16_t>(opcode), 0x0010, 0x0020, 0x0030, 0x0040, 0x0050});
		uint32_t pc = kCode;
		const std::string text = Disassemble(pc);

		const uint32_t real = m.pcAfterOne();
		const bool isException = real < kCode;
		if (isException) continue;
		compared++;
		char target[16];
		std::snprintf(target, sizeof(target), "$%X", (unsigned)real);
		const bool hasJumped = text.find(target) != std::string::npos;
		if (hasJumped) continue;
		if (pc != real || text == "ILLEGAL") wrong += text + "; ";
	}
	CHECK(wrong == "");
	CHECK(compared > 30000);
}

/* Every way to give the FPU an operand, with every kind of second word */
TEST_CASE("disassembler: every FPU instruction is as long as for the processor")
{
	BareMachine m(true, true);
	std::string wrong;
	int compared = 0;
	for (uint32_t opcode = 0xF200; opcode < 0xF380; opcode++)
	{
		for (uint32_t kind = 0; kind < 0x40; kind++)
		{
			const uint16_t extra = static_cast<uint16_t>(kind << 10);
			m.clear();
			m.begin().op({static_cast<uint16_t>(opcode), extra, 0x0010, 0x0020, 0x0030, 0x0040, 0x0050, 0x0060, 0x0070});
			uint32_t pc = kCode;
			const std::string text = Disassemble(pc);
			const bool isUnknown = text.starts_with('$');
			const uint32_t real = m.pcAfterOne();
			const bool isException = real < kCode;
			if (isException || isUnknown) continue;
			compared++;
			char target[16];
			std::snprintf(target, sizeof(target), "$%X", (unsigned)real);
			const bool hasJumped = text.find(target) != std::string::npos;
			if (!hasJumped && pc != real) wrong += text + "; ";
		}
	}
	CHECK(wrong == "");
	CHECK(compared > 5000);
}

/* ── Flushing the disks before quitting ───────────────── */

namespace
{

constexpr uint32_t kVolumeList = 0x5000;
constexpr uint32_t kFlushed = 0x6000; /* the volumes that FlushVol got, then its caller's stack */

/* An application that asks for an event, with these volumes: {drive, file system, number} */
Result quitWith(BareMachine &m, std::initializer_list<std::array<uint16_t, 3>> volumes,
				bool isBusy = false)
{
	m.begin();
	m.long_(0x356 + 2, volumes.size() == 0 ? 0 : kVolumeList);
	uint32_t vcb = kVolumeList;
	size_t left = volumes.size();
	for (const auto &[drive, fileSystem, number] : volumes)
	{
		m.long_(vcb, --left == 0 ? 0 : vcb + 0x100);
		m.word_(vcb + 8, 0x4244);
		m.word_(vcb + 72, drive);
		m.word_(vcb + 76, fileSystem);
		m.word_(vcb + 78, number);
		vcb += 0x100;
	}
	m.word_(0x360, isBusy ? 1 : 0); /* the queue of the File Manager, over our vectors */
	m.long_(0x362, 0);

	/* Any trap: add 1 to D7, and for FlushVol, write its volume at (A6)+.  Then go on after it. */
	m.handler(10, {0x5287,					 /* ADDQ.L #1,D7 */
				   0x226F, 0x0002,			 /* MOVEA.L 2(A7),A1 */
				   0x0C51, 0xA013,			 /* CMPI.W #$A013,(A1) */
				   0x6604,					 /* BNE.S *+6 */
				   0x3CE8, 0x0016,			 /* MOVE.W 22(A0),(A6)+ */
				   0x54AF, 0x0002, 0x4E73}); /* ADDQ.L #2,2(A7) ; RTE */
	return m.setA(0, 0x1234).setA(6, kFlushed).setD(3, 0x5678).setD(7, 0).op({0xA970}).run();
}

} // namespace

TEST_CASE("flush: FlushVol for each volume in a drive, then the application goes on")
{
	BareMachine m(false);
	/* The second one was ejected, the third is a shared folder */
	quitWith(m, {});
	CHECK_FALSE(guest::RequestFlush());

	quitWith(m, {{1, 0, 0xFFFF}, {0, 0, 0xFFFE}, {9, 0x4D56, 0xFFFD}, {2, 0, 0xFFFC}});
	REQUIRE(guest::RequestFlush());
	CHECK(guest::GetFlushState() == guest::FlushState::Waiting);

	const Result r =
		quitWith(m, {{1, 0, 0xFFFF}, {0, 0, 0xFFFE}, {9, 0x4D56, 0xFFFD}, {2, 0, 0xFFFC}});
	CHECK(guest::GetFlushState() == guest::FlushState::Done);
	CHECK(r.exception == 0);
	CHECK(r.d[7] == 1); /* the event that it asked for: it sees nothing of the others */
	CHECK(r.a[6] == kFlushed);
	CHECK(m.wordAt(kFlushed) == 0xFFFC);
	CHECK(m.wordAt(kFlushed + 2) == 0xFFFF);
	CHECK(r.a[0] == 0x1234);
	CHECK(r.d[3] == 0x5678);
	CHECK(r.a[7] == 0x2000);
	CHECK_FALSE(guest::g_isFlushWanted);
}

TEST_CASE("flush: not in the middle of a call to the File Manager")
{
	BareMachine m(false);
	quitWith(m, {{1, 0, 0xFFFF}});
	REQUIRE(guest::RequestFlush());
	CHECK(quitWith(m, {{1, 0, 0xFFFF}}, true).d[7] == 1);
	CHECK(guest::GetFlushState() == guest::FlushState::Waiting);

	CHECK(quitWith(m, {{1, 0, 0xFFFF}}).d[7] == 1);
	CHECK(guest::GetFlushState() == guest::FlushState::Done);
}

TEST_CASE("flush: not with a list of volumes that makes no sense")
{
	BareMachine m(false);
	quitWith(m, {{1, 0, 0xFFFF}});
	m.long_(kVolumeList, kVolumeList); /* a loop */
	CHECK_FALSE(guest::RequestFlush());
	m.long_(kVolumeList, 0x7000); /* no volume there */
	CHECK_FALSE(guest::RequestFlush());
}

TEST_CASE("flush: then quit or restart")
{
	BareMachine m(false);
	int done = 0;
	const auto action = [&] { done++; };

	quitWith(m, {});
	guest::FlushThen(action); /* nothing is mounted */
	CHECK(done == 1);
	CHECK_FALSE(guest::IsFlushing());

	quitWith(m, {{1, 0, 0xFFFF}});
	guest::FlushThen(action);
	guest::PollFlush();
	CHECK(done == 1);
	quitWith(m, {{1, 0, 0xFFFF}});
	CHECK(done == 1); /* not in the middle of an instruction */
	guest::PollFlush();
	CHECK(done == 2);
	guest::PollFlush();
	CHECK(done == 2);

	guest::FlushThen(action); /* the Mac doesn't answer, and the user asks again */
	CHECK(done == 2);
	guest::FlushThen(action);
	CHECK(done == 3);
	CHECK_FALSE(guest::g_isFlushWanted);
	CHECK_FALSE(guest::IsFlushing());
}
