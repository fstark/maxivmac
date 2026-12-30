/*
	bare_machine.h — The CPU core with 128 KB of RAM and nothing else: no ROM, no devices.
	For the tests of cpu_tests.
*/

#pragma once

#include "core/common.h"
#include "core/machine_config.h"
#include "cpu/m68k.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>

/* What a device sees: one letter per access */
extern std::string g_deviceLog;
/* What it answers: 0, or a different value each time */
extern bool g_isDeviceCounting;
/* What it does when the program writes to it */
extern std::function<void(uint32_t data)> g_onDeviceWrite;

constexpr uint32_t kCode = 0x1000;
constexpr uint32_t kData = 0x4000;
constexpr uint32_t kHandlers = 0x0800; /* one BRA * per exception vector */
constexpr uint32_t kLongHandlers = 0x8000;
constexpr uint32_t kDevice = 0x100000;
constexpr uint32_t kHole = 0x200000;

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
		: BareMachine(is68020 ? CpuKind::M68020 : CpuKind::M68000, hasFpu)
	{
	}
	explicit BareMachine(CpuKind cpu, bool hasFpu = false)
	{
		config_.cpu = cpu;
		config_.emFPU = hasFpu;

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
	uint8_t byteAt(uint32_t addr) const { return ram_[addr]; }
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
	template <typename... Words> BareMachine &op(uint16_t first, Words... rest)
	{
		return op({first, static_cast<uint16_t>(rest)...});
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

	/* Nothing at kHole */
	BareMachine &hole()
	{
		holeAtt_.cmpmask = holeAtt_.cmpvalu = kHole;
		holeAtt_.Next = deviceAtt_.Next ? &deviceAtt_ : &att_;
		SetHeadATTel(&holeAtt_);
		return *this;
	}

	/* A device at kDevice, which fills g_deviceLog */
	BareMachine &device()
	{
		att_.cmpmask = deviceAtt_.cmpmask = kDevice;
		deviceAtt_.cmpvalu = kDevice;
		deviceAtt_.Access = kATTA_mmdvmask;
		deviceAtt_.Next = &att_;
		if (holeAtt_.cmpmask != 0) return hole();
		SetHeadATTel(&deviceAtt_);
		g_deviceLog.clear();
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

	/* Run for a while: how the program ends doesn't matter */
	Result runFor(int numInstructions)
	{
		ipl_ = 0;
		m68k_reset();
		endPC = 0xFFFFFFFF;
		Result r = resume(endPC, numInstructions);
		endPC = 0;
		if (r.exception < 0) r.exception = 0;
		return r;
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

	/* Called at each bus error, with the address of its frame.  The program goes on with a
	   PFLUSHA and an RTE. */
	std::function<void(uint32_t frame)> onBusError;
	int numBusErrors = 0;
	/* The program ends here instead of at its last instruction */
	uint32_t endPC = 0;

	uint8_t *ram() { return ram_; }
	void setInterrupt(uint8_t level)
	{
		ipl_ = level;
		m68k_IPLchangeNtfy();
	}

private:
	static constexpr uint32_t kReturn = 0x0F00;

	Result resume(uint32_t end, int maxSteps = 1000)
	{
		if (endPC != 0) end = endPC;
		numBusErrors = 0;
		word_(kReturn, 0xF000);
		word_(kReturn + 2, 0x2400);
		word_(kReturn + 4, 0x4E73);

		Result r{};
		r.exception = -1; /* never finished */
		for (int i = 0; i < maxSteps && r.exception < 0; i++)
		{
			m68k_go_nCycles(16 * kCycleScale);
			const uint32_t pc = m68k_getPC_public();
			if (onBusError && pc == kHandlers + 4 && numBusErrors < 100)
			{
				numBusErrors++;
				uint32_t d[8], a[8];
				m68k_getRegs(d, a);
				onBusError(a[7]);
				m68k_setPC_public(kReturn);
			}
			else if (pc == end)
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
	ATTer holeAtt_{};
	uint8_t ipl_ = 0;
	/* More than 64 KB, or a displacement that lost its sign would still work */
	uint8_t ram_[0x20000] = {};
	uint32_t pc_ = kCode;
};
