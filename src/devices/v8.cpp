#include "devices/v8.h"

#include "core/common.h"
#include "core/rig.h"
#include "core/wire_bus.h"

#include <algorithm>
#include <cstring>

namespace
{
// Registers
constexpr uint32_t kOutputs = 0x00;
constexpr uint32_t kRamConfig = 0x01;
constexpr uint32_t kSlots = 0x02;
constexpr uint32_t kFlags = 0x03;
constexpr uint32_t kVideoConfig = 0x10;
constexpr uint32_t kSlotEnable = 0x12;
constexpr uint32_t kEnable = 0x13;
constexpr uint32_t kRegisterMask = 0x13;

constexpr uint8_t kAddr32 = 0x08; // in kOutputs
constexpr uint8_t kHas2MB = 0x04; // in kRamConfig, only read: the size of the soldered memory

// Interrupts, in kFlags and kEnable
constexpr uint8_t kAnySlot = 0x02;
constexpr uint8_t kSound = 0x10;
constexpr uint8_t kAllFlags = 0x1B;
constexpr uint8_t kAnyFlag = 0x80;

// In kSlots and kSlotEnable
constexpr uint8_t kVBlank = 0x40;
constexpr uint8_t kAllSlots = 0x78;

constexpr uint8_t kSetBits = 0x80; // of an enable register: set the other bits, or clear them

// Memory, in units of the soldered 2 MB
constexpr uint32_t kSoldered = 0x00200000;
constexpr uint32_t kSolderedAt = 0x00800000; // always there, and also after the modules
constexpr uint32_t kRamEnd = 0x00A00000;
constexpr uint32_t kModuleSizes[] = {0, 0x00200000, 0x00400000, 0x00800000};

constexpr uint32_t kLines = 512; // in the video memory: a line takes 512 bytes of 256 KB, and 1,024 of 512 KB
constexpr int kDirectDepth = 4;		 // thousands of colors
} // namespace

void V8Device::reset()
{
	outputs_ = 0;
	ramConfig_ = 0xC0;
	slots_ = 0x7F;
	flags_ = 0;
	videoConfig_ = 0;
	slotEnable_ = 0;
	enable_ = 0;
	paletteAt_ = paletteColor_ = 0;
	g_wires.set(Wire_VIA2_iB3_Addr32, 0);
	updateInterrupts();
}

int64_t V8Device::ramOffset(uint32_t addr) const
{
	const uint32_t modules = rig_->config().ramASize;
	if (addr >= kRamEnd) return -1;
	if (addr >= kSolderedAt) return modules + (addr - kSolderedAt);

	const uint32_t wanted = modules ? kModuleSizes[ramConfig_ >> 6] : 0;
	const bool isFull = (ramConfig_ >> 6) == 3;
	if (!isFull && addr >= wanted && addr < wanted + kSoldered) return modules + (addr - wanted);
	if (wanted && addr < modules) return addr;
	return -1;
}

void V8Device::update()
{
	slots_ &= ~kVBlank;
	updateInterrupts();
}

void V8Device::setSoundInterrupt(bool on)
{
	flags_ = on ? flags_ | kSound : flags_ & ~kSound;
	updateInterrupts();
}

void V8Device::updateInterrupts()
{
	const bool isSlot = (~slots_ & slotEnable_ & kAllSlots) != 0;
	flags_ = isSlot ? flags_ | kAnySlot : flags_ & ~kAnySlot;
	const bool isAny = (flags_ & enable_ & kAllFlags) != 0;
	flags_ = isAny ? flags_ | kAnyFlag : flags_ & ~kAnyFlag;
	g_wires.set(Wire_VIA2_InterruptRequest, isAny);
}

static uint8_t SetEnable(uint8_t old, uint8_t data)
{
	return (data & kSetBits) ? old | (data & ~kSetBits) : old & ~data;
}

uint32_t V8Device::access(uint32_t data, bool writeMem, uint32_t addr)
{
	if (addr & kPaletteBit) return accessPalette(data, writeMem, addr & 3);
	return accessRegister(data, writeMem, addr & kRegisterMask);
}

uint32_t V8Device::accessRegister(uint32_t data, bool writeMem, uint32_t reg)
{
	const auto value = static_cast<uint8_t>(data);
	if (!writeMem)
	{
		switch (reg)
		{
			case kOutputs: return outputs_;
			case kRamConfig: return ramConfig_ | kHas2MB;
			case kSlots: return slots_;
			case kFlags: return flags_;
			case kVideoConfig: return (videoConfig_ & ~0x38) | (monitor() << 3);
			case kSlotEnable: return slotEnable_;
			case kEnable: return enable_;
			default: return 0;
		}
	}
	switch (reg)
	{
		case kOutputs:
			outputs_ = value;
			g_wires.set(Wire_VIA2_iB3_Addr32, (value & kAddr32) != 0);
			break;
		case kRamConfig:
			if (ramConfig_ == value) break;
			ramConfig_ = value;
			MemOverlay_ChangeNtfy();
			break;
		case kSlots:
			slots_ |= value & kVBlank;
			updateInterrupts();
			break;
		case kFlags: // the sound chip holds its line: only it can clear the flag
			flags_ &= ~(value & 0x7F & ~kSound);
			updateInterrupts();
			break;
		case kVideoConfig:
			videoConfig_ = value;
			isPaletteChanged_ = true;
			break;
		case kSlotEnable:
			slotEnable_ = SetEnable(slotEnable_, value);
			updateInterrupts();
			break;
		case kEnable:
			enable_ = SetEnable(enable_, value);
			updateInterrupts();
			break;
		default: break;
	}
	return data;
}

uint32_t V8Device::accessPalette(uint32_t data, bool writeMem, uint32_t reg)
{
	const auto value = static_cast<uint8_t>(data);
	switch (reg)
	{
		case 0:
			if (!writeMem) return paletteAt_;
			paletteAt_ = value;
			paletteColor_ = 0;
			break;
		case 1:
		{
			uint8_t &color = palette_[paletteAt_][paletteColor_];
			if (!writeMem) data = color;
			else if (color != value)
			{
				color = value;
				isPaletteChanged_ = true;
			}
			if (++paletteColor_ == 3)
			{
				paletteColor_ = 0;
				paletteAt_++;
			}
			break;
		}
		case 2:
			if (!writeMem) return paletteControl_;
			paletteControl_ = value;
			break;
		case 3:
			if (!writeMem) return paletteKey_;
			paletteKey_ = value;
			break;
	}
	return data;
}

// The sense lines of the monitor's cable
uint8_t V8Device::monitor() const
{
	constexpr uint8_t k12Inch = 2, k13Inch = 6;
	return rig_->config().screenWidth == 512 ? k12Inch : k13Inch;
}

// What the ROM finds when it starts, and keeps in the PRAM.  If it has changed, it starts in black and white.
uint8_t V8Device::videoSetup() const
{
	constexpr uint8_t kSmallMemory = 8;
	return monitor() | (rig_->config().vidMemSize < 0x80000 ? kSmallMemory : 0);
}

// Each pixel value is an entry of the palette: in its high bits, with 1 in the others
void V8Device::updatePalette()
{
	const int bits = 1 << g_screenDepth;
	for (int i = 0; i < 1 << bits; i++)
	{
		const auto &color = palette_[(i << (8 - bits)) | ((1 << (8 - bits)) - 1)];
		CLUT_reds[i] = color[0] * 0x101;
		CLUT_greens[i] = color[1] * 0x101;
		CLUT_blues[i] = color[2] * 0x101;
	}
}

uint8_t *V8Device::frame()
{
	const int depth = std::min(videoConfig_ & 7, kDirectDepth);
	if (depth != g_screenDepth)
	{
		g_screenDepth = depth;
		g_useColorMode = depth > 0;
		isPaletteChanged_ = true;
	}
	if (isPaletteChanged_)
	{
		isPaletteChanged_ = false;
		if (depth < kDirectDepth) updatePalette();
		g_colorMappingChanged = true;
	}

	const size_t width = (static_cast<size_t>(g_screenWidth) << depth) / 8;
	const size_t step = depth < kDirectDepth ? rig_->config().vidMemSize / kLines : width;
	frame_.resize(width * g_screenHeight);
	for (size_t y = 0; y < g_screenHeight && (y + 1) * step <= rig_->config().vidMemSize; y++)
		std::memcpy(&frame_[y * width], g_vidMem + y * step, width);
	return frame_.data();
}
