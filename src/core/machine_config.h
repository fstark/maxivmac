/*
	machine_config.h

	Runtime machine configuration.
	Populated per-model at runtime.

	Part of Phase 4: Device Interface & Machine Object.
*/

#pragma once
#include <cstdint>
#include <array>
#include <type_traits>

// VIA port configuration — replaces compile-time VIA1_ORA_FloatVal etc.
struct VIAConfig
{
	uint8_t oraFloatVal = 0xFF;
	uint8_t orbFloatVal = 0xFF;
	uint8_t oraCanIn = 0x00;
	uint8_t oraCanOut = 0x00;
	uint8_t orbCanIn = 0x00;
	uint8_t orbCanOut = 0x00;
	uint8_t ierNever0 = 0x00;
	uint8_t ierNever1 = 0x00;
	uint8_t cb2ModesAllowed = 0x01;
	uint8_t ca2ModesAllowed = 0x01;

	// Wire mapping: which WireID is connected to each port bit
	// -1 means unconnected (no wire)
	std::array<int, 8> portAWires = {-1, -1, -1, -1, -1, -1, -1, -1};
	std::array<int, 8> portBWires = {-1, -1, -1, -1, -1, -1, -1, -1};
	int cb2Wire = -1;		// WireID for CB2
	int interruptWire = -1; // WireID for interrupt request output
};

// From the oldest to the newest of each family: the code compares them.  The golden files of the
// tests have these numbers.
enum class MacModel : int
{
	Mac128K = 1,
	Mac512K = 2, // the last one with the first ROM, of 64 KB
	Mac512Ke = 3,
	Plus = 5,
	SE = 6,
	SEFDHD = 7,
	Classic = 8,
	PB100 = 9,
	II = 10,
	IIFDHD = 11,
	LC = 12,
	IIx = 13,
	IIcx = 14,
	SE30 = 15,
};

constexpr bool IsIIFamily(MacModel model)
{
	return model == MacModel::II || model == MacModel::IIFDHD || model == MacModel::IIx ||
		   model == MacModel::IIcx || model == MacModel::SE30;
}

/* Relational operators for MacModel — ordered by enum value. */
using MacModel_ut = std::underlying_type_t<MacModel>;
constexpr bool operator<(MacModel a, MacModel b)
{
	return static_cast<MacModel_ut>(a) < static_cast<MacModel_ut>(b);
}
constexpr bool operator<=(MacModel a, MacModel b)
{
	return static_cast<MacModel_ut>(a) <= static_cast<MacModel_ut>(b);
}
constexpr bool operator>(MacModel a, MacModel b)
{
	return static_cast<MacModel_ut>(a) > static_cast<MacModel_ut>(b);
}
constexpr bool operator>=(MacModel a, MacModel b)
{
	return static_cast<MacModel_ut>(a) >= static_cast<MacModel_ut>(b);
}

// From the oldest to the newest: the code compares them.
enum class CpuKind : uint8_t
{
	M68000,
	M68020,
	M68030, // with its MMU
};

// The most video memory of a Mac II's card.  In 24-bit mode, the Mac can't reach more.
inline constexpr uint32_t kMaxCardMemory = 4u * 1024 * 1024;

// One line of the screen.  QuickDraw needs an even number of bytes, so a line may end with unused pixels.
constexpr uint32_t ScreenRowBytes(uint32_t width, int depth)
{
	return ((width << depth) + 15) / 16 * 2;
}

constexpr uint64_t ScreenBytes(uint32_t width, uint32_t height, int depth)
{
	return static_cast<uint64_t>(ScreenRowBytes(width, depth)) * height;
}

// The most colors that a screen can have with this memory: 0 = 1 bpp, 3 = 8 bpp, 5 = 32 bpp
constexpr int DeepestDepth(uint32_t width, uint32_t height, uint32_t memory)
{
	int depth = 5;
	while (depth > 0 && ScreenBytes(width, height, depth) > memory) depth--;
	return depth;
}

// The deepest mode with a palette: 256 colors.  Deeper ones are thousands and millions of colors.
inline constexpr int kDeepestPalette = 3;

// On these Macs, the MMU gives each slot its own memory, and what is after it is a bus error.
constexpr bool IsCardBehindMMU(MacModel model)
{
	return model == MacModel::IIx || model == MacModel::IIcx;
}

// How much video memory a mode with a palette can use.  The System draws in them with 24-bit addresses, where the
// MMU of a IIx gives 1 MB to each slot.  Our Mac II gives 4 MB to its card.  In thousands and millions of colors,
// the System uses 32-bit addresses.
constexpr uint32_t PaletteMemory(MacModel model, uint32_t memory)
{
	return IsCardBehindMMU(model) && memory > 0x00100000 ? 0x00100000 : memory;
}

// QuickDraw reads the long word after the last pixel, so behind an MMU a screen can't fill its memory.
constexpr bool IsDepthThere(MacModel model, uint32_t width, uint32_t height, int depth, uint32_t memory)
{
	const uint64_t needed = ScreenBytes(width, height, depth) + (IsCardBehindMMU(model) ? 4 : 0);
	return needed <= (depth <= kDeepestPalette ? PaletteMemory(model, memory) : memory);
}

// The most colors, up to a depth.  On a IIx, a large screen can have thousands of colors, but not 256.
constexpr int DeepestDepth(MacModel model, uint32_t width, uint32_t height, uint32_t memory, int most = 5)
{
	int depth = most;
	while (depth > 0 && !IsDepthThere(model, width, height, depth, memory)) depth--;
	return depth;
}

// The modes of a card, for the Mac.  The number of a mode is 0x80 + its depth.  But the System stops at the first
// number that is missing.  On a screen of a IIx that has thousands of colors and not 256, thousands take the number
// after 16 colors.
inline constexpr int kFirstVideoMode = 0x80;

constexpr int SkippedPalettes(MacModel model, uint32_t width, uint32_t height, uint32_t memory)
{
	if (!IsCardBehindMMU(model)) return 0;
	return kDeepestPalette - DeepestDepth(model, width, height, memory, kDeepestPalette);
}

constexpr int VideoModeOf(MacModel model, uint32_t width, uint32_t height, uint32_t memory, int depth)
{
	const int skipped = depth > kDeepestPalette ? SkippedPalettes(model, width, height, memory) : 0;
	return kFirstVideoMode + depth - skipped;
}

// It can be a depth that the screen doesn't have: see IsDepthThere.
constexpr int DepthOfVideoMode(MacModel model, uint32_t width, uint32_t height, uint32_t memory, int mode)
{
	const int number = mode - kFirstVideoMode;
	const int skipped = SkippedPalettes(model, width, height, memory);
	return number > kDeepestPalette - skipped ? number + skipped : number;
}

struct MachineConfig
{
	MacModel model = MacModel::II;
	CpuKind cpu = CpuKind::M68020;
	bool emFPU = true; // a 68881, or a 68882 with a 68030

	uint32_t ramASize = 0x00400000;	  // 4 MB
	uint32_t ramBSize = 0x00400000;	  // 4 MB
	uint32_t vidMemSize = 0x00080000; // 512 KB
	uint32_t vidROMSize = 0x002000;	  // 8 KB (multi-resolution ROM)

	// ROM configuration (set by model factory)
	uint32_t romSize = 0x00040000; // 256 KB default (Mac II)
	uint32_t romBase = 0x00800000; // Mac II ROM base
	const char *romFileName = "MacII.ROM";

	// Extension / NuBus space
	uint32_t extnBlockBase = 0x50F0C000; // Mac II default
	uint8_t extnLn2Spc = 7;				 // 128 bytes (legacy + register blocks)

	// Derived feature flags (set by model factory)
	bool emVIA1 = true;
	bool emVIA2 = true;
	bool emADB = true;
	bool emClassicKbrd = false;
	bool emRTC = true;
	bool emPMU = false;
	bool emV8 = false; // with its sound and the Egret
	bool emASC = true;
	bool emClassicSnd = false;
	bool emVidCard = true;
	bool includeVidMem = true;

	int clockMult = 2;
	int autoSlowSubTicks = 16384;
	int autoSlowTime = 60;

	int maxATTListN = 20;

	// Screen
	uint16_t screenWidth = 640;
	uint16_t screenHeight = 480;
	uint8_t screenDepth = 3;  // log2 bpp: 0=1bpp, 3=8bpp
	bool multipleScan = true; // the video card offers every size, not only this one
	bool isMonitorGray = false;

	// VIA port configuration (populated by model factory)
	VIAConfig via1Config;
	VIAConfig via2Config;

	// Helper predicates
	// The video card knows its monitor by its pins.  Those of Apple's gray 12-inch are the same as those
	// of the 13-inch, so it looks like a color monitor.
	bool isMonitorKnownGray() const
	{
		return isMonitorGray && !(screenWidth == 640 && screenHeight == 480);
	}


	bool has68020() const { return cpu >= CpuKind::M68020; } // or newer
	bool has68030() const { return cpu >= CpuKind::M68030; }
	bool isIIFamily() const { return IsIIFamily(model); }
	// A line of VIA2 changes the map of the Mac II between 24 and 32 bits.  With a 68030, the
	// map is always that of 32 bits, and the MMU does the rest.
	bool hasMapSwitch() const { return !has68030(); }
	// The SE/30 has its screen built in.  Its ROM sees it as a video card, in a slot of its own.
	bool hasBuiltInCard() const { return model == MacModel::SE30; }
	uint32_t videoSlot() const { return hasBuiltInCard() ? 0xE : 0x9; }
	// What the Mac keeps for the card in its PRAM: 8 bytes for each slot from $9
	uint32_t videoPramAt() const { return 0x46 + 8 * (videoSlot() - 0x9); }
	// In them: the number of colors for the next start, that the System keeps, and the size that
	// Monitors chose for it, as the ID of its sResource
	uint8_t videoModeInPRAM() const { return static_cast<uint8_t>(videoPramAt() + 2); }
	uint8_t videoSizeInPRAM() const { return static_cast<uint8_t>(videoPramAt() + 3); }
	// The address space of the Mac II, with its I/O chips at the same places
	bool hasIILayout() const { return isIIFamily() || model == MacModel::LC; }
	bool isCompactMac() const { return model <= MacModel::Plus; }
	bool isSEFamily() const
	{
		return model == MacModel::SE || model == MacModel::SEFDHD || model == MacModel::Classic;
	}
	bool isSEOrLater() const { return model >= MacModel::SE; }
	uint32_t ramSize() const { return ramASize + ramBSize; }
};

// Factory: populate derived flags from model
MachineConfig MachineConfigForModel(MacModel model);
