/*
	model_defs.h

	Constexpr table of hardware facts for all Mac models.
	Authoritative source — MachineConfigForModel() reads from this.
*/

#pragma once

#include "core/machine_config.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <string_view>

struct RomDef
{
	std::string_view filename;
	uint32_t size;
	uint32_t base;
	std::string_view md5; // expected MD5 hex string (lowercase)
};

struct ScreenDef
{
	uint16_t width;
	uint16_t height;
	uint8_t depth; // log2 bpp: 0=1bpp, 3=8bpp
};

struct ModelDef
{
	MacModel id;
	std::string_view name;
	std::string_view slug; // CLI / .mac file key

	// CPU
	CpuKind cpu;
	bool emFPU;

	// Memory
	uint32_t ramASize;
	uint32_t ramBSize;

	// ROM
	RomDef rom;

	// Screen
	ScreenDef screen;

	// Devices
	bool emVIA1;
	bool emVIA2;
	bool emADB;
	bool emClassicKbrd;
	bool emRTC;
	bool emPMU;
	bool emASC;
	bool emClassicSnd;
	bool emVidCard;
	bool includeVidMem;
	uint32_t vidMemSize;
	uint32_t vidROMSize;

	// Extension space
	uint32_t extnBlockBase;
	uint8_t extnLn2Spc;

	// Timing
	int clockMult;
	int autoSlowSubTicks;
	int autoSlowTime;
	int maxATTListN;
};

// clang-format off
inline constexpr std::array<ModelDef, 14> kModelDefs = {{
	// --- Mac128K ---
	{
		MacModel::Mac128K, "Mac128K", "128K",
		CpuKind::M68000, false,
		0x00020000, 0,
		{"Mac128K.ROM", 0x00010000, 0x00400000,
		 "db7e6d3205a2b48023fba5aa867ac6d6"},
		{512, 342, 0},
		true, false, false, true, true, false,
		false, true,
		false, false, 0, 0,
		0x00F0C000, 7,
		1, 16384, 60, 16
	},
	// --- Mac512K ---
	{
		MacModel::Mac512K, "Mac512K", "512K",
		CpuKind::M68000, false,
		0x00080000, 0,                               // RAM: 512K
		{"Mac128K.ROM", 0x00010000, 0x00400000,
		 "db7e6d3205a2b48023fba5aa867ac6d6"},         // ROM: that of the 128K
		{512, 342, 0},
		true, false, false, true, true, false,
		false, true,
		false, false, 0, 0,
		0x00F0C000, 7,
		1, 16384, 60, 16
	},
	// --- Mac512Ke ---
	{
		MacModel::Mac512Ke, "Mac512Ke", "512Ke",
		CpuKind::M68000, false,
		0x00080000, 0,                               // RAM: 512K
		{"Mac512Ke.ROM", 0x00020000, 0x00400000,
		 "8a41e0754ffd1bb00d8183875c55164c"},         // ROM: 128KB
		{512, 342, 0},
		true, false, false, true, true, false,
		false, true,
		false, false, 0, 0,
		0x00F0C000, 7,
		1, 16384, 60, 16
	},
	// --- Plus ---
	{
		MacModel::Plus, "MacPlus", "Plus",
		CpuKind::M68000, false,
		0x00400000, 0,                               // RAM: 4MB
		{"MacPlus.ROM", 0x00020000, 0x00400000,
		 "8a41e0754ffd1bb00d8183875c55164c"},         // ROM: 128KB
		{512, 342, 0},
		true, false, false, true, true, false,
		false, true,
		false, false, 0, 0,
		0x00F40000, 7,                               // Plus has different extn base
		1, 16384, 60, 16
	},
	// --- SE ---
	{
		MacModel::SE, "MacSE", "SE",
		CpuKind::M68000, false,
		0x00400000, 0,                               // RAM: 4MB
		{"MacSE.ROM", 0x00040000, 0x00400000,
		 "9fb38bdcc0d53d9d380897ee53dc1322"},         // ROM: 256KB
		{512, 342, 0},
		true, false, true, false, true, false,        // VIA1, no VIA2, ADB, no classic kbd
		false, true,                                  // no ASC, classic sound
		false, false, 0, 0,
		0x00F0C000, 7,
		1, 16384, 60, 16
	},
	// --- SEFDHD ---
	{
		MacModel::SEFDHD, "SEFDHD", "SEFDHD",
		CpuKind::M68000, false,
		0x00400000, 0,
		{"SEFDHD.ROM", 0x00040000, 0x00400000,
		 "886444d7abc1185112391b8656c7e448"},
		{512, 342, 0},
		true, false, true, false, true, false,
		false, true,
		false, false, 0, 0,
		0x00F0C000, 7,
		1, 16384, 60, 16
	},
	// --- Classic ---
	{
		MacModel::Classic, "Classic", "Classic",
		CpuKind::M68000, false,
		0x00400000, 0,
		{"Classic.ROM", 0x00080000, 0x00400000,
		 "c229bb677cb41b84b780c9e38a09173e"},         // ROM: 512KB
		{512, 342, 0},
		true, false, true, false, true, false,
		false, true,
		false, false, 0, 0,
		0x00F0C000, 7,
		1, 16384, 60, 16
	},
	// --- PB100 ---
	{
		MacModel::PB100, "PB100", "PB100",
		CpuKind::M68000, false,
		0x00200000, 0x00200000,                       // RAM: 2 MB on the board, and a card
		{"PB100.ROM", 0x00040000, 0x00900000,
		 "dd390f7c86a730caac46fd522f8b2665"},         // ROM: 256KB, base 0x900000
		{640, 400, 0},                               // PB100 has 640x400 screen
		true, false, false, false, true, true,        // VIA1, and the PMU for the ADB and the clock
		true, false,                                  // ASC, no classic sound
		false, true, 0x00008000, 0,                   // no vid card, but includeVidMem=true, 32KB
		0x00F40000, 7,                               // PB100 extn base
		2, 16384, 60, 20                             // 15.6672 MHz
	},
	// --- II ---
	{
		MacModel::II, "MacII", "II",
		CpuKind::M68020, true,
		0x00400000, 0x00400000,                       // RAM: 4MB+4MB
		{"MacII.ROM", 0x00040000, 0x00800000,
		 "66223be1497460f1e60885eeb35e03cc"},         // ROM: 256KB, base 0x800000
		{640, 480, 3},                               // 8bpp
		true, true, true, false, true, false,         // VIA1, VIA2, ADB, no classic kbd, RTC, no PMU
		true, false,                                  // ASC, no classic sound
		true, true, 0x00400000, 0x002000,             // vid card, vid mem 4MB, vid ROM 8KB
		0x50F0C000, 7,                               // Mac II extn base
		2, 16384, 60, 20                             // clockMult=2, maxATTListN=20
	},
	// --- IIFDHD: a II with the SuperDrive upgrade, which came with the ROM of the IIx ---
	{
		MacModel::IIFDHD, "MacIIFDHD", "IIFDHD",
		CpuKind::M68020, true,
		0x00400000, 0x00400000,                       // RAM: 4MB+4MB
		{"MacIIFDHD.ROM", 0x00040000, 0x00800000,
		 "2a8a4c7f2a38e0ab0771f59a9a0f1ee4"},         // ROM: 256KB, base 0x800000
		{640, 480, 3},                               // 8bpp
		true, true, true, false, true, false,         // VIA1, VIA2, ADB, no classic kbd, RTC, no PMU
		true, false,                                  // ASC, no classic sound
		true, true, 0x00400000, 0x002000,             // vid card, vid mem 4MB, vid ROM 8KB
		0x50F0C000, 7,                               // Mac II extn base
		2, 16384, 60, 20                             // clockMult=2, maxATTListN=20
	},
	// --- LC ---
	{
		MacModel::LC, "MacLC", "LC",
		CpuKind::M68020, false,
		0x00000000, 0x00200000,                       // RAM: no modules, 2MB soldered
		{"MacLC.ROM", 0x00080000, 0x00A00000,
		 "5d8662dfab70ac34663d6d54393f5018"},         // ROM: 512KB
		{512, 384, 3},                               // the 12-inch monitor, 8bpp
		true, false, false, false, true, false,       // VIA1, and the Egret for the ADB and the clock
		true, false,                                  // its own ASC
		false, true, 0x00040000, 0,                   // vid mem 256KB, no slot
		0x50F0C000, 7,
		2, 16384, 60, 20
	},
	// --- IIx: a II FDHD with a 68030 ---
	{
		MacModel::IIx, "MacIIx", "IIx",
		CpuKind::M68030, true,
		0x00400000, 0x00400000,                       // RAM: 4MB+4MB
		{"MacIIFDHD.ROM", 0x00040000, 0x00800000,
		 "2a8a4c7f2a38e0ab0771f59a9a0f1ee4"},         // ROM: that of the II FDHD
		{640, 480, 3},                               // 8bpp
		true, true, true, false, true, false,         // VIA1, VIA2, ADB, no classic kbd, RTC, no PMU
		true, false,                                  // ASC, no classic sound
		true, true, 0x00400000, 0x002000,             // vid card, vid mem 4MB, vid ROM 8KB
		0x50F0C000, 7,                               // Mac II extn base
		2, 16384, 60, 20                             // clockMult=2, maxATTListN=20
	},
	// --- IIcx: a IIx with three slots ---
	{
		MacModel::IIcx, "MacIIcx", "IIcx",
		CpuKind::M68030, true,
		0x00400000, 0x00400000,                       // RAM: 4MB+4MB
		{"MacIIFDHD.ROM", 0x00040000, 0x00800000,
		 "2a8a4c7f2a38e0ab0771f59a9a0f1ee4"},         // ROM: that of the II FDHD
		{640, 480, 3},                               // 8bpp
		true, true, true, false, true, false,         // VIA1, VIA2, ADB, no classic kbd, RTC, no PMU
		true, false,                                  // ASC, no classic sound
		true, true, 0x00400000, 0x002000,             // vid card, vid mem 4MB, vid ROM 8KB
		0x50F0C000, 7,                               // Mac II extn base
		2, 16384, 60, 20                             // clockMult=2, maxATTListN=20
	},
	// --- SE/30: a IIx with the screen of the SE ---
	{
		MacModel::SE30, "MacSE30", "SE30",
		CpuKind::M68030, true,
		0x00400000, 0x00400000,                       // RAM: 4MB+4MB
		{"MacIIFDHD.ROM", 0x00040000, 0x00800000,
		 "2a8a4c7f2a38e0ab0771f59a9a0f1ee4"},         // ROM: that of the II FDHD
		{512, 342, 0},                               // built in
		true, true, true, false, true, false,         // VIA1, VIA2, ADB, no classic kbd, RTC, no PMU
		true, false,                                  // ASC, no classic sound
		true, true, 0x00008000, 0x002000,             // seen as a card, vid mem 32KB (one page of two), vid ROM 8KB
		0x50F0C000, 7,                               // Mac II extn base
		2, 16384, 60, 20                             // clockMult=2, maxATTListN=20
	},
}};
// clang-format on

// Lookup by MacModel enum. Returns nullptr if not found (should never happen).
constexpr const ModelDef *ModelDefFor(MacModel model)
{
	for (const auto &def : kModelDefs)
	{
		if (def.id == model) return &def;
	}
	return nullptr;
}

// Lookup by slug (case-insensitive). Implemented in model_defs.cpp.
const ModelDef *ModelDefForSlug(std::string_view slug);

// --- Static assertions for critical fields ---

// Table has the right size
static_assert(kModelDefs.size() == 14, "kModelDefs must have 14 entries");

// Verify every model has correct id, rom size/base, CPU, and screen
static_assert(kModelDefs[0].id == MacModel::Mac128K);
static_assert(kModelDefs[0].rom.size == 0x00010000);
static_assert(kModelDefs[0].rom.base == 0x00400000);
static_assert(kModelDefs[0].cpu == CpuKind::M68000);

static_assert(kModelDefs[1].id == MacModel::Mac512K);
static_assert(kModelDefs[1].rom.filename == kModelDefs[0].rom.filename);
static_assert(kModelDefs[1].ramASize == 0x00080000);

static_assert(kModelDefs[2].id == MacModel::Mac512Ke);
static_assert(kModelDefs[2].rom.size == 0x00020000);
static_assert(kModelDefs[2].ramASize == 0x00080000);

static_assert(kModelDefs[3].id == MacModel::Plus);
static_assert(kModelDefs[3].rom.size == 0x00020000);
static_assert(kModelDefs[3].rom.base == 0x00400000);
static_assert(kModelDefs[3].extnBlockBase == 0x00F40000);

static_assert(kModelDefs[4].id == MacModel::SE);
static_assert(kModelDefs[4].rom.size == 0x00040000);
static_assert(kModelDefs[4].emADB == true);
static_assert(kModelDefs[4].emClassicKbrd == false);

static_assert(kModelDefs[5].id == MacModel::SEFDHD);
static_assert(kModelDefs[5].rom.size == 0x00040000);
static_assert(kModelDefs[5].emADB == true);

static_assert(kModelDefs[6].id == MacModel::Classic);
static_assert(kModelDefs[6].rom.size == 0x00080000);
static_assert(kModelDefs[6].emADB == true);

static_assert(kModelDefs[7].id == MacModel::PB100);
static_assert(kModelDefs[7].rom.base == 0x00900000);
static_assert(kModelDefs[7].emPMU == true);
static_assert(kModelDefs[7].emRTC == true);
static_assert(kModelDefs[7].screen.width == 640);
static_assert(kModelDefs[7].screen.height == 400);

static_assert(kModelDefs[8].id == MacModel::II);
static_assert(kModelDefs[8].cpu == CpuKind::M68020);
static_assert(kModelDefs[8].emFPU == true);
static_assert(kModelDefs[8].emVIA2 == true);
static_assert(kModelDefs[8].rom.base == 0x00800000);
static_assert(kModelDefs[8].screen.width == 640);
static_assert(kModelDefs[8].screen.height == 480);
static_assert(kModelDefs[8].screen.depth == 3);
static_assert(kModelDefs[8].clockMult == 2);
static_assert(kModelDefs[8].maxATTListN == 20);

static_assert(kModelDefs[9].id == MacModel::IIFDHD);
static_assert(kModelDefs[9].cpu == CpuKind::M68020);
static_assert(kModelDefs[9].emVIA2 == true);
static_assert(kModelDefs[9].rom.base == 0x00800000);

static_assert(kModelDefs[10].id == MacModel::LC);
static_assert(kModelDefs[10].rom.size == 0x00080000);
static_assert(kModelDefs[10].ramBSize == 0x00200000);

static_assert(kModelDefs[11].id == MacModel::IIx);
static_assert(kModelDefs[11].cpu == CpuKind::M68030);
static_assert(kModelDefs[11].rom.filename == kModelDefs[9].rom.filename);

static_assert(kModelDefs[12].id == MacModel::IIcx);
static_assert(kModelDefs[12].cpu == CpuKind::M68030);
static_assert(kModelDefs[12].rom.filename == kModelDefs[9].rom.filename);

static_assert(kModelDefs[13].id == MacModel::SE30);
static_assert(kModelDefs[13].cpu == CpuKind::M68030);
static_assert(kModelDefs[13].rom.filename == kModelDefs[9].rom.filename);
static_assert(kModelDefs[13].screen.depth == 0);

// Verify ModelDefFor works at compile time for key models
static_assert(ModelDefFor(MacModel::Plus)->rom.size == 0x00020000);
static_assert(ModelDefFor(MacModel::II)->cpu == CpuKind::M68020);
static_assert(ModelDefFor(MacModel::PB100)->emPMU == true);
