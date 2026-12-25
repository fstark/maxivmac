/*
	test_cpu.cpp — Runs real 68000/68020 code on the CPU core, on its own.

	The core is linked with 64 KB of RAM and nothing else: no ROM, no devices.
	Each test assembles a few opcodes by hand, runs them, and looks at the
	registers. Where it is cheap, the result is compared with a slow, obvious
	model over many values instead of with a few constants.
*/

#include "core/common.h"
#include "core/machine_config.h"
#include "cpu/m68k.h"
#include "debugger/debugger.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string_view>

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
bool Debugger::memoryHook(uint32_t, uint32_t, char, uint32_t, uint32_t)
{
	return false;
}

void CustomReset() {}
uint32_t MMDV_Access(ATTEntryPtr, uint32_t, bool, bool, uint32_t)
{
	return 0;
}
bool MemAccessNtfy(ATTEntryPtr)
{
	return false;
}

void DisasmOneOrSave(uint32_t) {}
void dbglog_writeln(char *) {}
void dbglog_writelnNum(char *, int32_t) {}
void ScriptCaptureText(std::string_view, std::string_view) {}

/* ── A bare machine ───────────────────────────────────── */

namespace
{

constexpr uint32_t kCode = 0x1000;
constexpr uint32_t kData = 0x4000;
constexpr uint32_t kHandlers = 0x0800; /* one BRA * per exception vector */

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
	explicit BareMachine(bool is68020)
	{
		config_.use68020 = is68020;
		config_.emFPU = false;
		config_.emMMU = false;

		att_.Access = kATTA_readwritereadymask;
		att_.usemask = sizeof(ram_) - 1;
		att_.usebase = ram_;

		MINEM68K_Init(&ipl_, &config_);

		long_(0, 0x2000);
		long_(4, kCode);
		for (uint32_t v = 2; v < 256; v++)
		{
			long_(v * 4, kHandlers + v * 2);
			word_(kHandlers + v * 2, 0x60FE);
		}
		SetHeadATTel(&att_);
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

	/* Run from the start until the end of the program or an exception */
	Result run()
	{
		const uint32_t end = pc_;
		op({0x60FE}); /* BRA * */

		ipl_ = 0;
		m68k_reset();
		return resume(end);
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
	uint8_t ipl_ = 0;
	uint8_t ram_[0x10000] = {};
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
