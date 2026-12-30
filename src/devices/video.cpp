/*
	VIDeo card EMulated DEVice

	Emulation of video card for Macintosh II.

	Written referring to:
		Sample firmware code in "Designing Cards and Drivers
		for Macintosh II and Macintosh SE", Apple Computer,
		page 8-20.

		Basilisk II source code, especially slot_rom.cpp
*/

#include "core/common.h"

#include "devices/video.h"
#include "devices/slot_rom.h"
#include "core/wire_bus.h"
#include "core/rig.h"
#include "devices/rtc.h"
#include "devices/via2.h"

#include "cpu/m68k.h"
#include "devices/sony.h"
#include "core/abnormal_ids.h"
#include "core/monitor_sizes.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <format>
#include <string>
#include <vector>

/*
	REPORT_ABNORMAL_ID unused 0x0A08 - 0x0AFF
*/

#include "core/diag.h"

#define VID_LOG(fmt, ...) DIAG(VID, fmt "\n", ##__VA_ARGS__)

/* Maximum number of modes (depth 0..5) */
#define kMaxModes 6

/* Maximum number of resolutions */
#define kMaxResolutions 9 /* six classic ones, two of the host, one asked for */

struct ResolutionEntry
{
	uint32_t displayModeID;
	uint16_t width;
	uint16_t height;
};

/* Resolution table — built during init() */
static ResolutionEntry s_resolutions[kMaxResolutions];
static int s_numResolutions = 0;

/* Current depth (set during init, updated by SetVidMode/SwitchMode) */
static int s_currentDepth = 0;
static int s_preferredDepth = -1; /* -1 = use configured depth.  From the System, the number of a mode (ModeOf) */
static uint32_t s_currentDisplayModeID = 1;
static int s_preferredDisplayModeID = -1; /* -1 = use boot res */
static uint16_t s_currentWidth = 640;
static uint16_t s_currentHeight = 480;

/* Flag for host to detect resolution change */
static bool s_resolutionChanged = false;

/* Host desktop size — set by platform layer before init() */
static uint16_t s_hostDesktopW = 0;
static uint16_t s_hostDesktopH = 0;

/* On SwitchMode we rewrite these in-place so the Slot Manager sees the
   new resolution when it re-reads the declaration ROM.  Yes, we mutate
   a "ROM" buffer at runtime (s_sizesInROM).  This is the only mechanism that we
   have to tell the Graphics Device Manager about a
   resolution change — Basilisk II does the same thing. */

static const uint8_t VidDrvr_contents[] = {
	0x4C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2A, 0x00, 0x00, 0x00, 0xE2, 0x00, 0xEC,
	0x00, 0xB6, 0x15, 0x2E, 0x44, 0x69, 0x73, 0x70, 0x6C, 0x61, 0x79, 0x5F, 0x56, 0x69, 0x64, 0x65,
	0x6F, 0x5F, 0x53, 0x61, 0x6D, 0x70, 0x6C, 0x65, 0x00, 0x00, 0x24, 0x48, 0x26, 0x49, 0x70, 0x04,
	0xA4, 0x40, 0x70, 0x04, 0xA7, 0x22, 0x66, 0x00, 0x00, 0x50, 0x27, 0x48, 0x00, 0x14, 0xA0, 0x29,
	0x49, 0xFA, 0x00, 0x4A, 0x70, 0x10, 0xA7, 0x1E, 0x66, 0x00, 0x00, 0x3E, 0x31, 0x7C, 0x00, 0x06,
	0x00, 0x04, 0x21, 0x4C, 0x00, 0x08, 0x21, 0x4B, 0x00, 0x0C, 0x70, 0x00, 0x10, 0x2B, 0x00, 0x28,
	0xA0, 0x75, 0x66, 0x24, 0x22, 0x6B, 0x00, 0x14, 0x22, 0x51, 0x22, 0x88, 0x3F, 0x3C, 0x00, 0x01,
	0x55, 0x4F, 0x3F, 0x3C, 0x00, 0x03, 0x41, 0xFA, 0x00, 0x9C, 0x2F, 0x18, 0x20, 0x50, 0x20, 0x8F,
	0xDE, 0xFC, 0x00, 0x0A, 0x70, 0x00, 0x60, 0x02, 0x70, 0xE9, 0x4E, 0x75, 0x2F, 0x08, 0x55, 0x4F,
	0x3F, 0x3C, 0x00, 0x04, 0x41, 0xFA, 0x00, 0x7E, 0x2F, 0x18, 0x20, 0x50, 0x20, 0x8F, 0x50, 0x4F,
	0x20, 0x29, 0x00, 0x2A, 0xE1, 0x98, 0x02, 0x40, 0x00, 0x0F, 0x20, 0x78, 0x0D, 0x28, 0x4E, 0x90,
	0x20, 0x5F, 0x70, 0x01, 0x4E, 0x75, 0x2F, 0x0B, 0x26, 0x69, 0x00, 0x14, 0x42, 0x67, 0x55, 0x4F,
	0x3F, 0x3C, 0x00, 0x03, 0x41, 0xFA, 0x00, 0x4E, 0x2F, 0x18, 0x20, 0x50, 0x20, 0x8F, 0xDE, 0xFC,
	0x00, 0x0A, 0x20, 0x53, 0x20, 0x50, 0xA0, 0x76, 0x20, 0x4B, 0xA0, 0x23, 0x70, 0x00, 0x26, 0x5F,
	0x4E, 0x75, 0x2F, 0x08, 0x55, 0x4F, 0x3F, 0x3C, 0x00, 0x06, 0x60, 0x08, 0x2F, 0x08, 0x55, 0x4F,
	0x3F, 0x3C, 0x00, 0x05, 0x41, 0xFA, 0x00, 0x1E, 0x2F, 0x18, 0x20, 0x50, 0x20, 0x8F, 0x5C, 0x4F,
	0x30, 0x1F, 0x20, 0x5F, 0x08, 0x28, 0x00, 0x09, 0x00, 0x06, 0x67, 0x02, 0x4E, 0x75, 0x20, 0x78,
	0x08, 0xFC, 0x4E, 0xD0};

/*
	SecondaryInit: the System runs it once it is loaded, with 32-Bit QuickDraw if it has it.  Then the
	card can show its modes with thousands and millions of colors, and declare its other sizes.  Those
	are inactive: Monitors lists them for the next start, but they aren't other monitors.  Only the
	Slot Manager that comes with 32-Bit QuickDraw can do that.  System 6 alone doesn't run this code.

		MOVEM.L D3-D4/A2-A3,-(SP)
		MOVEA.L A0,A3               the SEBlock
		MOVE.L  #$A89F,D0           _Unimplemented
		_GetTrapAddress ,NewTool
		MOVE.L  A0,D1
		MOVE.L  #$AB03,D0           32-Bit QuickDraw
		_GetTrapAddress ,NewTool
		CMPA.L  D1,A0
		BEQ.S   done
		SUBQ.W  #2,SP               call the host, as the driver does
		MOVE.W  #7,-(SP)            kCmndVideoSystemIsLoaded
		LEA     host(PC),A0
		MOVE.L  (A0)+,-(SP)
		MOVEA.L (A0),A0
		MOVE.L  SP,(A0)
		ADDQ.W  #8,SP
		MOVE.B  (A3),D3             seSlot
		LEA     -56(SP),SP          an SpBlock
		LEA     others(PC),A2
	next:
		MOVE.B  (A2)+,D4
		BEQ.S   free
		MOVEA.L SP,A0
		CLR.L   4(A0)               spsPointer: look in the directory of the card
		MOVEQ   #1,D0
		MOVE.L  D0,24(A0)           spParamData: inactive
		CLR.W   38(A0)              spRefNum
		MOVE.B  D3,49(A0)           spSlot
		MOVE.B  D4,50(A0)           spID
		CLR.B   51(A0)              spExtDev
		MOVEQ   #10,D0              _InsertSRTRec
		_SlotManager
		BRA.S   next
	free:
		LEA     56(SP),SP
	done:
		MOVE.W  #1,2(A3)            seStatus: all is well
		MOVEM.L (SP)+,D3-D4/A2-A3
		RTS
	host:                           the check value, the extension, and where to call it
	others:                         the sResource IDs of the other sizes, then 0
*/
static const uint8_t SecondaryInit_contents[] = {
	0x02, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x48, 0xE7, 0x18, 0x30, 0x26, 0x48, 0x20, 0x3C,
	0x00, 0x00, 0xA8, 0x9F, 0xA7, 0x46, 0x22, 0x08, 0x20, 0x3C, 0x00, 0x00, 0xAB, 0x03, 0xA7, 0x46,
	0xB1, 0xC1, 0x67, 0x46, 0x55, 0x4F, 0x3F, 0x3C, 0x00, 0x07, 0x41, 0xFA, 0x00, 0x4A, 0x2F, 0x18,
	0x20, 0x50, 0x20, 0x8F, 0x50, 0x4F, 0x16, 0x13, 0x4F, 0xEF, 0xFF, 0xC8, 0x45, 0xFA, 0x00, 0x40,
	0x18, 0x1A, 0x67, 0x22, 0x20, 0x4F, 0x42, 0xA8, 0x00, 0x04, 0x70, 0x01, 0x21, 0x40, 0x00, 0x18,
	0x42, 0x68, 0x00, 0x26, 0x11, 0x43, 0x00, 0x31, 0x11, 0x44, 0x00, 0x32, 0x42, 0x28, 0x00, 0x33,
	0x70, 0x0A, 0xA0, 0x6E, 0x60, 0xDA, 0x4F, 0xEF, 0x00, 0x38, 0x37, 0x7C, 0x00, 0x01, 0x00, 0x02,
	0x4C, 0xDF, 0x0C, 0x18, 0x4E, 0x75};

static void ChecksumSlotROM()
{
	/* Calculate CRC */
	/* assuming check sum field initialized to zero */
	int i;
	uint8_t *p = g_vidROM;
	uint32_t crc = 0;

	const auto &cfg = g_rig->config();
	for (i = cfg.vidROMSize; --i >= 0;)
	{
		crc = ((crc << 1) | (crc >> 31)) + *p++;
	}
	do_put_mem_long(p - 12, crc);
}

/*
	The ROM of the card has one video sResource for each size.  Its directory lists the one that the Mac
	starts in, alone, until the System is loaded: the ROM of a Mac II takes each for another monitor.
	In each, the list of modes, from black and white to millions, ends after those that the card can
	show now: at this size, with its memory, and once the System can draw in them.
*/
static constexpr int kFirstDirectDepth = kDeepestPalette + 1;
static constexpr uint32_t kEndOfList = 0xFF000000;
struct SizeInROM
{
	size_t listAt = 0;		// its sResource
	size_t modesAt = 0;		// the modes in it
	uint32_t modes[kMaxModes];
	size_t vpBlocksAt[kMaxModes];
};
static SizeInROM s_sizesInROM[kMaxResolutions]; // in the order of s_resolutions
static size_t s_directoryAt = 0;				// the first video entry
static size_t s_otherSizesAt = 0;				// for SecondaryInit
static bool s_isSystemLoaded = false;

/* The ID of a size as an sResource: 128 or more, and the same for the next start */
static uint8_t SResourceIdOf(const ResolutionEntry &size)
{
	return static_cast<uint8_t>(0x80 + size.displayModeID);
}

static int IndexOfSResource(uint8_t id)
{
	for (int i = 0; i < s_numResolutions; i++)
		if (SResourceIdOf(s_resolutions[i]) == id) return i;
	return -1; // this monitor doesn't have it
}

/* The size that the System found at startup.  SwitchMode changes what is in its sResource, not which it is. */
static int s_activeSize = 0;

/* A gray monitor has no thousands or millions */
static int DeepestOnCard(uint16_t width, uint16_t height)
{
	const MachineConfig &cfg = g_rig->config();
	const int most = cfg.isMonitorKnownGray() ? kDeepestPalette : kMaxModes - 1;
	return DeepestDepth(cfg.model, width, height, cfg.vidMemSize, most);
}

static int DeepestPaletteOnCard(uint16_t width, uint16_t height)
{
	const MachineConfig &cfg = g_rig->config();
	return DeepestDepth(cfg.model, width, height, cfg.vidMemSize, kDeepestPalette);
}

static bool IsOnCard(uint16_t width, uint16_t height, int depth)
{
	const MachineConfig &cfg = g_rig->config();
	return depth >= 0 && depth <= DeepestOnCard(width, height) &&
		   IsDepthThere(cfg.model, width, height, depth, cfg.vidMemSize);
}

/*
	The number of a mode is 0x80 + its depth.  But the System stops at the first number that is missing.  On a
	screen of a IIx that has thousands of colors and not 256, thousands take the number after 16 colors.
*/
static constexpr int kFirstMode = 0x80;

static int SkippedPalettes(uint16_t width, uint16_t height)
{
	const MachineConfig &cfg = g_rig->config();
	if (PaletteMemory(cfg.model, cfg.vidMemSize) == cfg.vidMemSize) return 0;
	return kDeepestPalette - DeepestPaletteOnCard(width, height);
}

static uint16_t ModeOf(uint16_t width, uint16_t height, int depth)
{
	const int skipped = depth > kDeepestPalette ? SkippedPalettes(width, height) : 0;
	return static_cast<uint16_t>(kFirstMode + depth - skipped);
}

static int DepthOf(uint16_t width, uint16_t height, int mode)
{
	const int number = mode - kFirstMode;
	const int skipped = SkippedPalettes(width, height);
	return number > kDeepestPalette - skipped ? number + skipped : number;
}

static int DeepestDepthNow()
{
	return DeepestOnCard(s_currentWidth, s_currentHeight);
}

static bool IsInROM(int size, int depth)
{
	if (!s_isSystemLoaded && depth >= kFirstDirectDepth) return false;
	if (size == s_activeSize) return IsOnCard(s_currentWidth, s_currentHeight, depth);
	const ResolutionEntry &r = s_resolutions[size];
	const MachineConfig &cfg = g_rig->config();
	return IsDepthThere(cfg.model, r.width, r.height, depth, cfg.vidMemSize);
}

static void ListModes()
{
	for (int i = 0; i < s_numResolutions; i++)
	{
		const SizeInROM &size = s_sizesInROM[i];
		int count = 0;
		for (int d = 0; d < kMaxModes; d++)
		{
			if (!IsInROM(i, d)) continue;
			/* An offset counts from where it is written */
			const uint32_t offset = (size.modes[d] & 0x00FFFFFF) + 4 * (d - count);
			const uint32_t mode = kFirstMode + count;
			do_put_mem_long(g_vidROM + size.modesAt + 4 * count, mode << 24 | offset);
			count++;
		}
		if (count == kMaxModes) continue;
		do_put_mem_long(g_vidROM + size.modesAt + 4 * count, kEndOfList);
		/* Nothing reads the rest */
		for (int d = count + 1; d < kMaxModes; d++)
			do_put_mem_long(g_vidROM + size.modesAt + 4 * d, size.modes[d]);
	}
}

/* The directory, in the order of the IDs, and for SecondaryInit those that aren't active */
static void ListSizes()
{
	std::vector<int> sizes;
	for (int i = 0; i < s_numResolutions; i++)
		sizes.push_back(i);
	std::ranges::sort(sizes, {}, [](int i) { return SResourceIdOf(s_resolutions[i]); });
	size_t at = s_directoryAt;
	size_t otherAt = s_otherSizesAt;
	for (const int i : sizes)
	{
		const uint32_t id = SResourceIdOf(s_resolutions[i]);
		if (i != s_activeSize) g_vidROM[otherAt++] = static_cast<uint8_t>(id);
		if (i != s_activeSize && !s_isSystemLoaded) continue;
		do_put_mem_long(g_vidROM + at, id << 24 | ((s_sizesInROM[i].listAt - at) & 0x00FFFFFF));
		at += 4;
	}
	do_put_mem_long(g_vidROM + at, kEndOfList);
	g_vidROM[otherAt] = 0;
}

static void UpdateROM()
{
	if (s_directoryAt == 0) return; // this Mac has no card
	ListModes();
	ListSizes();
	do_put_mem_long(g_vidROM + g_rig->config().vidROMSize - 12, 0);
	ChecksumSlotROM();
}

static void WriteVPBlocks(int size, uint16_t width, uint16_t height)
{
	SlotROMWriter w(g_vidROM, g_rig->config().vidROMSize);
	for (int d = 0; d < kMaxModes; d++)
	{
		w.seek(s_sizesInROM[size].vpBlocksAt[d]);
		VPBlock::forMode(d, width, height).writeTo(w);
	}
}

static void SetSystemLoaded(bool isLoaded)
{
	s_isSystemLoaded = isLoaded;
	UpdateROM();
	VID_LOG("the other sizes, and thousands and millions of colors: %s", isLoaded ? "shown" : "hidden");
}

/* Return the CLUT size for a given depth (0 for direct modes) */
static int clutSizeForDepth(int depth)
{
	if (depth <= 0) return 2;
	if (depth >= 4) return 0; /* direct mode, no CLUT */
	return 1 << (1 << depth);
}

/* The first color of a palette is white, and the last one black.  The Mac doesn't set them. */
static void SetWhiteAndBlack(int depth)
{
	if (depth <= 0 || depth >= kFirstDirectDepth) return;
	const int last = clutSizeForDepth(depth) - 1;
	CLUT_reds[0] = CLUT_greens[0] = CLUT_blues[0] = 0xFFFF;
	CLUT_reds[last] = CLUT_greens[last] = CLUT_blues[last] = 0;
}

static void ShowSize(const ResolutionEntry &size, int depth)
{
	const bool isNew = size.width != s_currentWidth || size.height != s_currentHeight;
	s_currentWidth = g_screenWidth = size.width;
	s_currentHeight = g_screenHeight = size.height;
	s_currentDisplayModeID = size.displayModeID;
	s_currentDepth = g_screenDepth = depth;
	g_useColorMode = depth > 0;
	SetWhiteAndBlack(depth);
	g_colorMappingChanged = true;
	if (!isNew) return;
	s_resolutionChanged = true;
	/* Draw it all */
	if (g_screenCompareBuff) std::memset(g_screenCompareBuff, 0xFF, ScreenBytes(size.width, size.height, depth));
}

/* As the PrimaryInit of a real card: the size that Monitors saved, if this monitor and this memory still have it */
void Vid_PrepareToStart(uint8_t savedId)
{
	if (s_directoryAt == 0) return;
	if (const int saved = IndexOfSResource(savedId); saved >= 0)
	{
		const ResolutionEntry &before = s_resolutions[s_activeSize];
		WriteVPBlocks(s_activeSize, before.width, before.height); // SwitchMode may have changed them
		const ResolutionEntry &size = s_resolutions[saved];
		s_activeSize = saved;
		WriteVPBlocks(saved, size.width, size.height);
		ShowSize(size, std::min(s_currentDepth, DeepestPaletteOnCard(size.width, size.height)));
	}
	SetSystemLoaded(false);
	VID_LOG("starts with sResource 0x%02X, saved: 0x%02X, %ux%u", SResourceIdOf(s_resolutions[s_activeSize]), savedId,
			s_currentWidth, s_currentHeight);
}

void VideoDevice::reset()
{
	SetSystemLoaded(false);
}

int Vid_DeepestIndexedDepth()
{
	return DeepestPaletteOnCard(s_currentWidth, s_currentHeight);
}

/*
	Rewrite all VPBlocks in g_vidROM to reflect a new resolution.
	Called from SwitchMode when the active resolution
	changes.  The Slot Manager / Graphics Device Manager re-reads
	these VPBlocks (via SReadStruct) after a mode switch to rebuild
	the GDevice's pixMap bounds and rowBytes.  Without this, the
	GDevice keeps the boot resolution's geometry and QuickDraw
	paints into the wrong region of VRAM.

	This is a well-known emulator pattern — Basilisk II does the
	same thing — because a single-sResource card has no other way
	to communicate resolution changes through the Slot Manager API.
*/
static void patchSlotROMVPBlocks(uint16_t newW, uint16_t newH)
{
	WriteVPBlocks(s_activeSize, newW, newH);
	UpdateROM();
	VID_LOG("patchSlotROMVPBlocks → %ux%u, up to depth %d", newW, newH, DeepestDepthNow());
}

/* Look up a resolution by displayModeID.  Returns nullptr if not found. */
static const ResolutionEntry *findResolution(uint32_t displayModeID)
{
	for (int i = 0; i < s_numResolutions; i++)
	{
		if (s_resolutions[i].displayModeID == displayModeID) return &s_resolutions[i];
	}
	return nullptr;
}

/* Return the next resolution after prevID, or nullptr if exhausted. */
/* DM2 sentinel values for GetNextResolution iteration */
static constexpr uint32_t kDisplayModeIDFindFirstResolution = 0xFFFFFFFE;
static constexpr uint32_t kDisplayModeIDNoMoreResolutions = 0xFFFFFFFD;

static const ResolutionEntry *nextResolution(uint32_t prevID)
{
	if (prevID == 0 || prevID == kDisplayModeIDFindFirstResolution)
		return (s_numResolutions > 0) ? &s_resolutions[0] : nullptr;
	for (int i = 0; i < s_numResolutions; i++)
	{
		if (s_resolutions[i].displayModeID == prevID)
		{
			if (i + 1 < s_numResolutions) return &s_resolutions[i + 1];
			return nullptr;
		}
	}
	return nullptr;
}

static void AddResolution(uint32_t id, uint16_t width, uint16_t height)
{
	for (int i = 0; i < s_numResolutions; i++)
		if (s_resolutions[i].width == width && s_resolutions[i].height == height) return;
	const MachineConfig &cfg = g_rig->config();
	const bool isTooLarge = !IsDepthThere(cfg.model, width, height, 0, cfg.vidMemSize);
	if (s_numResolutions >= kMaxResolutions || isTooLarge) return;
	s_resolutions[s_numResolutions++] = {id, width, height};
}

static void buildResolutionTable()
{
	s_numResolutions = 0;
	const MachineConfig &cfg = g_rig->config();
	for (const OfferedSize &size : MultipleScanSizes(cfg.model, {s_hostDesktopW, s_hostDesktopH}, cfg.vidMemSize))
		AddResolution(size.id, size.width, size.height);
}

/* What Monitors shows in its Options, for the sizes of a Multiple Scan monitor */
static void WriteSizeNames(SlotROMWriter &w)
{
	std::vector<ResolutionEntry> sizes(s_resolutions, s_resolutions + s_numResolutions);
	std::ranges::sort(sizes, {}, SResourceIdOf);
	std::vector<size_t> entries;
	for (size_t i = 0; i < sizes.size(); i++)
		entries.push_back(w.reserve());
	w.writeEndOfList();
	for (size_t i = 0; i < sizes.size(); i++)
	{
		w.patchOffset(entries[i], SResourceIdOf(sizes[i]));
		const std::string name = std::format("{} x {}", sizes[i].width, sizes[i].height);
		w.writeLong(static_cast<uint32_t>(4 + 2 + name.size() + 1));
		w.writeWord(0); /* no other language */
		w.writeString(name.c_str());
	}
}

static void WriteDriver(SlotROMWriter &w)
{
	auto rDriverEntry = w.reserve();
	w.writeEndOfList();

	w.patchOffset(rDriverEntry, 0x02); /* sMacOS68020 */
	w.writeLong(4 + sizeof(VidDrvr_contents) + 8);
	w.writeBytes(VidDrvr_contents, sizeof(VidDrvr_contents));
	w.writeWord(kcom_callcheck);
	w.writeWord(kExtnVideo);
	w.writeLong(g_rig->config().extnBlockBase);
}

static void WriteModes(SlotROMWriter &w, const size_t (&entries)[kMaxModes], int size)
{
	for (int d = 0; d < kMaxModes; d++)
	{
		w.patchOffset(entries[d], 0x80 + d);
		s_sizesInROM[size].modes[d] = do_get_mem_long(g_vidROM + entries[d]);
		auto rVP = w.reserve();
		w.writeDataEntry(0x03, 0x00000001); /* mPageCnt = 1 */
		w.writeDataEntry(0x04, d < kFirstDirectDepth ? 0x00000000 : 0x00000002);
		w.writeEndOfList();

		w.patchOffset(rVP, 0x01); /* mVidParams */
		s_sizesInROM[size].vpBlocksAt[d] = w.pos();
		VPBlock::forMode(d, s_resolutions[size].width, s_resolutions[size].height).writeTo(w);
	}
}

/* What the sResources of all sizes have in common */
struct SharedInROM
{
	size_t typeAt, nameAt, driverAt, baseAt, lengthAt;
};

static SharedInROM WriteShared(SlotROMWriter &w)
{
	SharedInROM at;
	at.typeAt = w.pos();
	w.writeWord(0x0003); /* catDisplay */
	w.writeWord(0x0001); /* typVideo */
	w.writeWord(0x0001); /* drSwApple */
	w.writeWord(0x0001); /* drHwTFB */
	at.nameAt = w.pos();
	w.writeString("Display_Video_Apple_TFB");
	at.baseAt = w.pos();
	w.writeLong(0x00000000);
	at.lengthAt = w.pos();
	w.writeLong(g_rig->config().vidMemSize);
	at.driverAt = w.pos();
	WriteDriver(w);
	return at;
}

/* The sResource of a size, with its modes at every depth */
static void WriteVideoResource(SlotROMWriter &w, int size, const SharedInROM &shared)
{
	SizeInROM &inROM = s_sizesInROM[size];
	inROM.listAt = w.pos();
	w.patchOffsetTo(w.reserve(), 0x01, shared.typeAt);
	w.patchOffsetTo(w.reserve(), 0x02, shared.nameAt);
	w.patchOffsetTo(w.reserve(), 0x04, shared.driverAt);
	w.writeDataEntry(0x08, 0x00000001); /* sRsrcHWDevId */
	w.patchOffsetTo(w.reserve(), 0x0A, shared.baseAt);
	w.patchOffsetTo(w.reserve(), 0x0B, shared.lengthAt);
	inROM.modesAt = w.pos();
	size_t rModes[kMaxModes];
	for (size_t &mode : rModes)
		mode = w.reserve();
	w.writeEndOfList();
	WriteModes(w, rModes, size);
}

/*
	Build the Mac II slot ROM image in g_vidROM.
	Constructs sResource directory, board/video type entries,
	video driver code, and mode parameter blocks for all
	depths from 0 (1 bpp) through maxDepth.
*/
bool VideoDevice::init()
{
	const auto &cfg = g_rig->config();
	uint16_t bootWidth = cfg.screenWidth;
	uint16_t bootHeight = cfg.screenHeight;

	buildResolutionTable();

	/* Find the boot resolution — the entry matching the configured screen size.
	   A monitor that never existed gets its own; 640×480 (ID 3) if it can't fit. */
	AddResolution(102, bootWidth, bootHeight);
	const ResolutionEntry *bootRes = nullptr;
	int bootIndex = -1;
	for (int i = 0; i < s_numResolutions; i++)
	{
		if (s_resolutions[i].width == bootWidth && s_resolutions[i].height == bootHeight)
		{
			bootRes = &s_resolutions[i];
			bootIndex = i;
			break;
		}
	}
	if (!bootRes)
	{
		/* Configured resolution not in table; use 640×480 */
		bootRes = findResolution(3);
		if (!bootRes) bootRes = &s_resolutions[0];
		for (int i = 0; i < s_numResolutions; i++)
			if (&s_resolutions[i] == bootRes)
			{
				bootIndex = i;
				break;
			}
	}

	/* Move boot resolution to front of table so its sResource
	   (ID 0x80) is the first video functional sResource in the
	   directory.  The Slot Manager boots from the first video
	   sResource when PRAM has no saved preference. */
	if (bootIndex > 0)
	{
		ResolutionEntry tmp = s_resolutions[0];
		s_resolutions[0] = s_resolutions[bootIndex];
		s_resolutions[bootIndex] = tmp;
		bootRes = &s_resolutions[0];
	}

	/* A monitor with one size: the Mac can't choose another, nor go back to one it had before */
	if (!cfg.multipleScan) s_numResolutions = 1;

	s_currentWidth = bootRes->width;
	s_currentHeight = bootRes->height;
	s_currentDisplayModeID = bootRes->displayModeID;

	/*
		Boot depth selection:
		1. If the user specified a depth (--screen or .mac file), use it
		   (clamped to what fits in VRAM, capped at 8bpp for indexed modes).
		2. Otherwise default to the highest indexed depth available.
		Direct modes (16 bpp / 32 bpp) require QuickDraw 32-bit
		support that the System only enables after the Slot Manager has
		probed the card.  Booting straight into a direct mode hangs.
		The user can switch to Thousands / Millions via Monitors once
		the desktop is up.
	*/
	int bootResMaxDepth = DeepestOnCard(bootRes->width, bootRes->height);
	int maxClutDepth = DeepestPaletteOnCard(bootRes->width, bootRes->height);
	int bootDepth;
	int requestedDepth = cfg.screenDepth; /* from --screen or model default */
	if (requestedDepth <= maxClutDepth)
		bootDepth = requestedDepth;
	else
	{
		VID_LOG("init: requested depth %d exceeds max CLUT depth %d, clamping", requestedDepth,
				maxClutDepth);
		bootDepth = maxClutDepth;
	}
	s_currentDepth = bootDepth;
	g_screenDepth = bootDepth;
	g_screenWidth = bootRes->width;
	g_screenHeight = bootRes->height;
	g_useColorMode = (bootDepth > 0);
	if (s_preferredDepth < 0) s_preferredDepth = bootDepth;
	if (s_preferredDisplayModeID < 0) s_preferredDisplayModeID = (int)bootRes->displayModeID;

	dbglog_writelnNum("VideoDevice::init bootResMaxDepth", bootResMaxDepth);
	dbglog_writelnNum("  bootRes width", bootRes->width);
	dbglog_writelnNum("  bootRes height", bootRes->height);
	dbglog_writelnNum("  bootRes displayModeID", bootRes->displayModeID);
	dbglog_writelnNum("  numResolutions", s_numResolutions);
	dbglog_writelnNum("  vidROMSize", cfg.vidROMSize);
	dbglog_writelnNum("  vidMemSize", cfg.vidMemSize);
	VID_LOG("init: boot=%ux%u depth=%d (requested=%d, maxCLUT=%d) vidMem=%u numRes=%d",
			bootRes->width, bootRes->height, bootDepth, requestedDepth, maxClutDepth,
			cfg.vidMemSize, s_numResolutions);
	for (int ri = 0; ri < s_numResolutions; ri++)
		VID_LOG("  res[%d]: id=%u %ux%u", ri, s_resolutions[ri].displayModeID,
				s_resolutions[ri].width, s_resolutions[ri].height);

	SlotROMWriter w(g_vidROM, cfg.vidROMSize);

	/* --- sResource directory ---
	   The board, then the video sResources: see UpdateROM */
	const size_t sRsrcDir = w.pos();
	auto rBoard = w.reserve();
	s_directoryAt = w.pos();
	for (int i = 0; i < s_numResolutions + 1; i++)
		w.writeEndOfList();

	/* --- Board sResource --- */
	w.patchOffset(rBoard, 0x01);
	auto rBoardType = w.reserve();
	auto rBoardName = w.reserve();
	w.writeDataEntry(0x20, 0x00764D); /* BoardId: 'vM' */
	auto rVendorInfo = w.reserve();
	auto rSecondaryInit = w.reserve();
	const bool hasNames = s_numResolutions > 1; // without them, Monitors doesn't show a list of one size
	const size_t rSizeNames = hasNames ? w.reserve() : 0;
	w.writeEndOfList();

	w.patchOffset(rBoardType, 0x01);
	w.writeWord(0x0001); /* catDisplay */
	w.writeWord(0x0000);
	w.writeWord(0x0000);
	w.writeWord(0x0000);

	w.patchOffset(rBoardName, 0x02);
	w.writeString("maxivmac video card");

	w.patchOffset(rSecondaryInit, 0x26);
	constexpr size_t kOthers = (kMaxResolutions + 3) & ~3;
	w.writeLong(4 + sizeof(SecondaryInit_contents) + 8 + kOthers);
	w.writeBytes(SecondaryInit_contents, sizeof(SecondaryInit_contents));
	w.writeWord(kcom_callcheck);
	w.writeWord(kExtnVideo);
	w.writeLong(cfg.extnBlockBase);
	s_otherSizesAt = w.pos();
	for (size_t i = 0; i < kOthers; i++)
		w.writeByte(0);

	if (hasNames)
	{
		w.patchOffset(rSizeNames, 0x41); /* sRsrcVidNames */
		WriteSizeNames(w);
	}

	/* --- Vendor info --- */
	w.patchOffset(rVendorInfo, 0x24);
	auto rVendorID = w.reserve();
	auto rRevLevel = w.reserve();
	auto rPartNum = w.reserve();
	w.writeEndOfList();

	w.patchOffset(rVendorID, 0x01);
	w.writeString("maxivmac");

	w.patchOffset(rRevLevel, 0x03);
	w.writeString("3.0");

	w.patchOffset(rPartNum, 0x04);
	w.writeString("MVMv-2");

	const SharedInROM shared = WriteShared(w);
	for (int i = 0; i < s_numResolutions; i++)
		WriteVideoResource(w, i, shared);

	/* --- Pad + trailer --- */
	uint32_t usedSoFar = (uint32_t)w.pos() + 20;
	VID_LOG("the ROM uses %u of its %u bytes", usedSoFar, cfg.vidROMSize);
	dbglog_writelnNum("  ROM resolutions", s_numResolutions);
	if (usedSoFar > cfg.vidROMSize)
	{
		REPORT_ABNORMAL_ID(AbnormalID::kVIDEO_vidROMSize_too_small, "vidROMSize too small");
		return false;
	}

	size_t padBytes = cfg.vidROMSize - usedSoFar;
	for (size_t i = 0; i < padBytes; i++)
		w.writeByte(0);

	/* ROM trailer (last 20 bytes) */
	w.writeLong((uint32_t)(sRsrcDir - (cfg.vidROMSize - 20)) & 0x00FFFFFF);
	w.writeLong(cfg.vidROMSize);
	w.writeLong(0x00000000); /* CRC placeholder */
	w.writeByte(0x01);		 /* revision level */
	w.writeByte(0x01);		 /* format */
	w.writeLong(0x5A932BC7); /* test pattern */
	w.writeByte(0x00);		 /* reserved */
	w.writeByte(0x0F);		 /* byte lanes */

	s_activeSize = 0;
	SetSystemLoaded(false);

	SetWhiteAndBlack(bootDepth);

	return true;
}

void VideoDevice::update()
{
	if (!VID_VBL_INT_UNENBL)
	{
		g_wires.set(Wire_VBLinterrupt, 0);
		if (auto *via2 = rig_->findDevice<VIA2Device>()) via2->iCA1_PulseNtfy();
	}
}

static uint16_t Vid_GetMode()
{
	return ModeOf(s_currentWidth, s_currentHeight, s_currentDepth);
}

static tMacErr Vid_SetMode(uint16_t modeID)
{
	const int newDepth = DepthOf(s_currentWidth, s_currentHeight, modeID);
	if (newDepth < 0 || newDepth > 5) return tMacErr::paramErr;
	if (newDepth >= kFirstDirectDepth && !s_isSystemLoaded) return tMacErr::paramErr;

	/* Verify the current resolution fits in VRAM at this depth */
	if (!IsOnCard(s_currentWidth, s_currentHeight, newDepth))
		return tMacErr::paramErr;
	if (newDepth == s_currentDepth) return tMacErr::noErr;

	s_currentDepth = newDepth;
	g_screenDepth = newDepth;
	g_useColorMode = (newDepth > 0);
	g_colorMappingChanged = true;

	SetWhiteAndBlack(newDepth);
	return tMacErr::noErr;
}

#define kCmndVideoFeatures 1
static constexpr int kCmndVideoGetIntEnbl = 2;
static constexpr int kCmndVideoSetIntEnbl = 3;
static constexpr int kCmndVideoClearInt = 4;
static constexpr int kCmndVideoStatus = 5;
static constexpr int kCmndVideoControl = 6;
static constexpr int kCmndVideoSystemIsLoaded = 7; // from SecondaryInit

#define CNTRL_PARAM_CS_CODE 0x1A  /* control/status code [word] */
#define CNTRL_PARAM_CS_PARAM 0x1C /* operation-defined parameters */

#define VDPageInfo_csMode 0
#define VDPageInfo_csData 2
#define VDPageInfo_csPage 6
#define VDPageInfo_csBaseAddr 8

#define VDSetEntryRecord_csTable 0
#define VDSetEntryRecord_csStart 4
#define VDSetEntryRecord_csCount 6

#define VDGammaRecord_csGTable 0

/* VDSwitchInfoRec offsets (used by GetCurrentMode) */
#define VDSwitchInfo_csMode 0
#define VDSwitchInfo_csData 2
#define VDSwitchInfo_csPage 6
#define VDSwitchInfo_csBaseAddr 8

/* VDVideoParametersInfoRec offsets */
#define VDVidParams_csDisplayModeID 0
#define VDVidParams_csDepthMode 4
#define VDVidParams_csVPBlockPtr 6
#define VDVidParams_csPageCount 10

/* VDResolutionInfoRec offsets */
#define VDResInfo_csPreviousDisplayModeID 0
#define VDResInfo_csRIDisplayModeID 4
#define VDResInfo_csHorizontalPixels 8
#define VDResInfo_csVerticalLines 12
#define VDResInfo_csRefreshRate 16
#define VDResInfo_csMaxDepthMode 20

/* VDDisplayConnectInfoRec offsets */
#define VDConnectInfo_csDisplayType 0
#define VDConnectInfo_csConnectTaggedType 2
#define VDConnectInfo_csConnectTaggedData 3
#define VDConnectInfo_csConnectFlags 4
#define VDConnectInfo_csDisplayComponent 8
#define VDConnectInfo_csConnectReserved 12

/* $F9900000 in slot 9: valid in 24-bit mode too */
static uint32_t BaseAddress()
{
	const uint32_t slot = g_rig->config().videoSlot();
	return 0xF0000000 | slot << 24 | slot << 20;
}

static bool s_useGrayTones = false;

static void FillScreenWithGrayPattern()
{
	struct Pattern
	{
		uint32_t even, odd; // the longs of a line, the others being the opposite
		uint32_t mask;
	};
	static constexpr Pattern kPatterns[kMaxModes] = {
		{0xAAAAAAAA, 0xAAAAAAAA, 0xFFFFFFFF}, {0xCCCCCCCC, 0xCCCCCCCC, 0xFFFFFFFF},
		{0xF0F0F0F0, 0xF0F0F0F0, 0xFFFFFFFF}, {0xFF00FF00, 0xFF00FF00, 0xFFFFFFFF},
		{0x00007FFF, 0x00007FFF, 0x7FFF7FFF}, {0x00000000, 0x00FFFFFF, 0x00FFFFFF}};
	const Pattern &p = kPatterns[s_currentDepth];
	const uint32_t rowBytes = ScreenRowBytes(g_screenWidth, s_currentDepth);
	uint8_t *line = g_vidMem;
	for (int y = 0; y < g_screenHeight; y++, line += rowBytes)
	{
		const uint32_t flip = y % 2 == 0 ? 0 : p.mask;
		const uint32_t longs[2] = {p.even ^ flip, p.odd ^ flip};
		for (uint32_t x = 0; x < rowBytes; x++)
			line[x] = static_cast<uint8_t>(longs[x / 4 % 2] >> (8 * (x % 4)));
	}
}

/*
	Write a VPBlock to guest memory at guestPtr.
	Note: physBlockSize is a ROM sBlock header, NOT part of the
	VPBlock struct.  The guest buffer starts at vpBaseOffset.
*/
static void writeVPBlockToGuest(int depth, uint16_t width, uint16_t height, uint32_t guestPtr)
{
	VPBlock vp = VPBlock::forMode(depth, width, height);

	put_vm_long(guestPtr + 0, vp.baseOffset);
	put_vm_word(guestPtr + 4, vp.rowBytes);
	put_vm_word(guestPtr + 6, vp.boundsTop);
	put_vm_word(guestPtr + 8, vp.boundsLeft);
	put_vm_word(guestPtr + 10, vp.boundsBottom);
	put_vm_word(guestPtr + 12, vp.boundsRight);
	put_vm_word(guestPtr + 14, vp.version);
	put_vm_word(guestPtr + 16, vp.packType);
	put_vm_long(guestPtr + 18, vp.packSize);
	put_vm_long(guestPtr + 22, vp.hRes);
	put_vm_long(guestPtr + 26, vp.vRes);
	put_vm_word(guestPtr + 30, vp.pixelType);
	put_vm_word(guestPtr + 32, vp.pixelSize);
	put_vm_word(guestPtr + 34, vp.cmpCount);
	put_vm_word(guestPtr + 36, vp.cmpSize);
	put_vm_long(guestPtr + 38, vp.planeBytes);
}

/*
	Handle video extension trap from the guest driver.
	Dispatches control (SetVidMode, SetEntries, SetGamma,
	GrayScreen) and status (GetMode, GetPages, GetGray,
	GetCurrentMode, GetConnection, GetVideoParameters,
	GetNextResolution, etc.) commands.
*/
void VideoDevice::extnVideoAccess(uint32_t p)
{
	tMacErr result = tMacErr::controlErr;

	switch (get_vm_word(p + EXTN_DAT_COMMND))
	{
		case kCmndVersion:
			dbglog_WriteNote("Video_Access kCmndVersion");
			put_vm_word(p + EXTN_DAT_VERSION, 1);
			result = tMacErr::noErr;
			break;
		case kCmndVideoGetIntEnbl:
			dbglog_WriteNote("Video_Access kCmndVideoGetIntEnbl");
			put_vm_word(p + 8, VID_VBL_INT_UNENBL ? 0 : 1);
			result = tMacErr::noErr;
			break;
		case kCmndVideoSetIntEnbl:
			dbglog_WriteNote("Video_Access kCmndVideoSetIntEnbl");
			g_wires.set(Wire_VBLintunenbl, (0 == get_vm_word(p + 8)) ? 1 : 0);
			result = tMacErr::noErr;
			break;
		case kCmndVideoClearInt:
			g_wires.set(Wire_VBLinterrupt, 1);
			result = tMacErr::noErr;
			break;
		case kCmndVideoSystemIsLoaded:
			SetSystemLoaded(true);
			result = tMacErr::noErr;
			break;
		case kCmndVideoControl:
		{
			uint32_t CntrlParams = get_vm_long(p + 8);
			uint32_t csParam = get_vm_long(CntrlParams + CNTRL_PARAM_CS_PARAM);
			uint16_t csCode = get_vm_word(CntrlParams + CNTRL_PARAM_CS_CODE);

			VID_LOG("Control csCode=%u", csCode);
			switch (csCode)
			{
				case 0: /* VidReset */
					dbglog_WriteNote("Video_Access kCmndVideoControl, VidReset");
					dbglog_writelnNum("  returning mode", Vid_GetMode());
					VID_LOG("VidReset → mode=0x%02X", Vid_GetMode());
					put_vm_word(csParam + VDPageInfo_csMode, Vid_GetMode());
					put_vm_word(csParam + VDPageInfo_csPage, 0);
					put_vm_long(csParam + VDPageInfo_csBaseAddr, BaseAddress());
					result = tMacErr::noErr;
					break;
				case 1: /* KillIO */
					dbglog_WriteNote("Video_Access kCmndVideoControl, KillIO");
					result = tMacErr::noErr;
					break;
				case 2: /* SetVidMode */
					dbglog_WriteNote("Video_Access kCmndVideoControl, "
									 "SetVidMode");
					dbglog_writelnNum("  requested mode", get_vm_word(csParam + VDPageInfo_csMode));
					if (0 != get_vm_word(csParam + VDPageInfo_csPage))
					{
						REPORT_ABNORMAL_ID(AbnormalID::kVIDEO_SetVidMode_not_page_0,
										   "SetVidMode not page 0");
					}
					else
					{
						result = Vid_SetMode(get_vm_word(csParam + VDPageInfo_csMode));
						VID_LOG("SetVidMode → mode=0x%02X",
								get_vm_word(csParam + VDPageInfo_csMode));
						put_vm_long(csParam + VDPageInfo_csBaseAddr, BaseAddress());
					}
					break;
				case 3: /* SetEntries */
					dbglog_WriteNote("Video_Access kCmndVideoControl, "
									 "SetEntries");
					{
						int cs = clutSizeForDepth(s_currentDepth);
						if (s_currentDepth > 0 && s_currentDepth < 4)
						{
							uint32_t csTable = get_vm_long(csParam + VDSetEntryRecord_csTable);
							uint16_t csStart = get_vm_word(csParam + VDSetEntryRecord_csStart);
							uint16_t csCount = 1 + get_vm_word(csParam + VDSetEntryRecord_csCount);

							if (((uint16_t)0xFFFF) == csStart)
							{
								int i;

								result = tMacErr::noErr;
								for (i = 0; i < csCount; ++i)
								{
									uint16_t j = get_vm_word(csTable + 0);
									if (j == 0)
									{
										/* ignore input, leave white */
									}
									else if (j == (uint16_t)(cs - 1))
									{
										/* ignore input, leave black */
									}
									else if (j >= cs)
									{
										result = tMacErr::paramErr;
									}
									else
									{
										uint16_t r = get_vm_word(csTable + 2);
										uint16_t g = get_vm_word(csTable + 4);
										uint16_t b = get_vm_word(csTable + 6);
										CLUT_reds[j] = r;
										CLUT_greens[j] = g;
										CLUT_blues[j] = b;
									}
									csTable += 8;
								}
								g_colorMappingChanged = true;
							}
							else if (csStart + csCount < csStart)
							{
								result = tMacErr::paramErr;
							}
							else if (csStart + csCount > cs)
							{
								result = tMacErr::paramErr;
							}
							else
							{
								int i;

								for (i = 0; i < csCount; ++i)
								{
									int j = i + csStart;

									if (j == 0)
									{
										/* ignore input, leave white */
									}
									else if (j == cs - 1)
									{
										/* ignore input, leave black */
									}
									else
									{
										uint16_t r = get_vm_word(csTable + 2);
										uint16_t g = get_vm_word(csTable + 4);
										uint16_t b = get_vm_word(csTable + 6);
										CLUT_reds[j] = r;
										CLUT_greens[j] = g;
										CLUT_blues[j] = b;
									}
									csTable += 8;
								}
								g_colorMappingChanged = true;
								result = tMacErr::noErr;
							}
						}
					}
					break;
				case 4: /* SetGamma */
					dbglog_WriteNote("Video_Access kCmndVideoControl, SetGamma");
					result = tMacErr::noErr;
					break;
				case 5: /* GrayScreen */
					dbglog_WriteNote("Video_Access kCmndVideoControl, "
									 "GrayScreen");
					{
						FillScreenWithGrayPattern();
						result = tMacErr::noErr;
					}
					break;
				case 6: /* SetGray */
					dbglog_WriteNote("Video_Access kCmndVideoControl, SetGray");
					{
						uint8_t csMode = get_vm_byte(csParam + VDPageInfo_csMode);

						s_useGrayTones = (csMode != 0);
						result = tMacErr::noErr;
					}
					break;
				case 9: /* SetDefaultMode */
					dbglog_WriteNote("Video_Access kCmndVideoControl, "
									 "SetDefaultMode");
					{
						const uint8_t id = get_vm_byte(csParam); // of the sResource for the next start
						const bool isKnown = IndexOfSResource(id) >= 0;
						VID_LOG("SetDefaultMode sResource=0x%02X, %s", id, isKnown ? "saved" : "unknown");
						if (isKnown) SetPramByteOfClock(g_rig->config().videoSizeInPRAM(), id);
						result = isKnown ? tMacErr::noErr : tMacErr::paramErr;
					}
					break;
				case 10: /* SwitchMode (Display Manager 2.0) */
					dbglog_WriteNote("Video_Access kCmndVideoControl, "
									 "SwitchMode");
					{
						uint16_t mode = get_vm_word(csParam + VDSwitchInfo_csMode);
						uint32_t modeID = get_vm_long(csParam + VDSwitchInfo_csData);
						uint16_t page = get_vm_word(csParam + VDSwitchInfo_csPage);
						dbglog_writelnNum("  mode", mode);
						dbglog_writelnNum("  displayModeID", modeID);
						dbglog_writelnNum("  page", page);
						VID_LOG("SwitchMode mode=0x%02X modeID=%u page=%u", mode, modeID, page);
						/* Write current base addr in case we fail */
						put_vm_long(csParam + VDSwitchInfo_csBaseAddr, BaseAddress());

						if (page != 0)
						{
							result = tMacErr::paramErr;
							break;
						}

						const ResolutionEntry *res = findResolution(modeID);
						if (!res)
						{
							result = tMacErr::paramErr;
							break;
						}

						const int newDepth = DepthOf(res->width, res->height, mode);
						if (newDepth < 0 || newDepth > 5)
						{
							result = tMacErr::paramErr;
							break;
						}

						/* Validate VRAM fits */
						if (!IsOnCard(res->width, res->height, newDepth))
						{
							result = tMacErr::paramErr;
							break;
						}

						bool resChanged =
							(res->width != s_currentWidth || res->height != s_currentHeight);

						/* Update video state */
						s_currentDepth = newDepth;
						s_currentWidth = res->width;
						s_currentHeight = res->height;
						s_currentDisplayModeID = modeID;

						/* Write through to DisplayState */
						g_screenWidth = res->width;
						g_screenHeight = res->height;
						g_screenDepth = newDepth;
						g_useColorMode = (newDepth > 0);
						g_colorMappingChanged = true;

						SetWhiteAndBlack(newDepth);

						if (resChanged)
						{
							s_resolutionChanged = true;
							/* Patch VPBlocks in the slot ROM so
							   the Slot Manager / GDevice Manager
							   sees the new resolution */
							patchSlotROMVPBlocks(res->width, res->height);
							/* Reset screen compare buffer to
							   force full redraw */
							if (g_screenCompareBuff)
							{
								std::memset(g_screenCompareBuff, 0xFF, ScreenBytes(res->width, res->height, newDepth));
							}
						}

						FillScreenWithGrayPattern();

						put_vm_long(csParam + VDSwitchInfo_csBaseAddr, BaseAddress());
						VID_LOG("SwitchMode OK → %ux%u depth=%d resChanged=%d", res->width,
								res->height, newDepth, resChanged);
						result = tMacErr::noErr;
					}
					break;
				case 16: /* SavePreferredConfiguration */
					dbglog_WriteNote("Video_Access kCmndVideoControl, "
									 "SavePreferredConfiguration");
					{
						uint16_t mode = get_vm_word(csParam + VDSwitchInfo_csMode);
						uint32_t modeID = get_vm_long(csParam + VDSwitchInfo_csData);
						int depth = mode - 0x80;
						if (depth >= 0 && depth <= 5) s_preferredDepth = depth;
						if (findResolution(modeID)) s_preferredDisplayModeID = (int)modeID;
						result = tMacErr::noErr;
					}
					break;
				default:
					REPORT_ABNORMAL_ID(AbnormalID::kVIDEO_kCmndVideoControl_unknown_csCode,
									   "kCmndVideoControl, unknown csCode");
					dbglog_writelnNum("csCode", csCode);
					break;
			}
		}
		break;
		case kCmndVideoStatus:
		{
			uint32_t CntrlParams = get_vm_long(p + 8);
			uint32_t csParam = get_vm_long(CntrlParams + CNTRL_PARAM_CS_PARAM);
			uint16_t csCode = get_vm_word(CntrlParams + CNTRL_PARAM_CS_CODE);

			result = tMacErr::statusErr;
			VID_LOG("Status csCode=%u", csCode);
			switch (csCode)
			{
				case 2: /* GetMode */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, GetMode");
					put_vm_word(csParam + VDPageInfo_csMode, Vid_GetMode());
					put_vm_word(csParam + VDPageInfo_csPage, 0);
					put_vm_long(csParam + VDPageInfo_csBaseAddr, BaseAddress());
					result = tMacErr::noErr;
					break;
				case 3: /* GetEntries */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetEntries");
					{
						REPORT_ABNORMAL_ID(AbnormalID::kVIDEO_GetEntries_not_implemented,
										   "GetEntries not implemented");
					}
					break;
				case 4: /* GetPages */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, GetPages");
					put_vm_word(csParam + VDPageInfo_csPage, 1);
					result = tMacErr::noErr;
					break;
				case 5: /* GetPageAddr */
					dbglog_WriteNote("Video_Access kCmndVideoStatus,"
									 " GetPageAddr");
					{
						uint16_t csPage = get_vm_word(csParam + VDPageInfo_csPage);
						if (0 != csPage)
						{
							/*
								return tMacErr::statusErr,
								page must be 0
							*/
						}
						else
						{
							put_vm_long(csParam + VDPageInfo_csBaseAddr, BaseAddress());
							result = tMacErr::noErr;
						}
					}
					break;
				case 6: /* GetGray */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, GetGray");
					put_vm_word(csParam + VDPageInfo_csMode, s_useGrayTones ? 0x0100 : 0);
					result = tMacErr::noErr;
					break;
				case 8: /* GetGamma */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetGamma");
					/* stub — log if requested */
					result = tMacErr::statusErr;
					break;
				case 9: /* GetDefaultMode */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetDefaultMode");
					{
						const uint8_t saved = CurrentPram()[g_rig->config().videoSizeInPRAM()];
						const uint8_t active = SResourceIdOf(s_resolutions[s_activeSize]);
						const uint8_t id = IndexOfSResource(saved) >= 0 ? saved : active;
						put_vm_byte(csParam, id);
						VID_LOG("GetDefaultMode → sResource=0x%02X", id);
						result = tMacErr::noErr;
					}
					break;
				case 10: /* GetCurrentMode */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetCurrentMode");
					put_vm_word(csParam + VDSwitchInfo_csMode, Vid_GetMode());
					put_vm_long(csParam + VDSwitchInfo_csData, s_currentDisplayModeID);
					put_vm_word(csParam + VDSwitchInfo_csPage, 0);
					put_vm_long(csParam + VDSwitchInfo_csBaseAddr, BaseAddress());
					VID_LOG("GetCurrentMode → mode=0x%02X displayModeID=%u", Vid_GetMode(),
							s_currentDisplayModeID);
					result = tMacErr::noErr;
					break;
				case 12: /* GetConnection */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetConnection");
					/* kFixedModeCRTConnect or kMultiModeCRT3Connect */
					put_vm_word(csParam + VDConnectInfo_csDisplayType, s_numResolutions > 1 ? 6 : 3);
					put_vm_byte(csParam + VDConnectInfo_csConnectTaggedType, 0);
					put_vm_byte(csParam + VDConnectInfo_csConnectTaggedData, 0);
					put_vm_long(csParam + VDConnectInfo_csConnectFlags,
								0x000E); /* kAllModes | kAllFlags */
					put_vm_long(csParam + VDConnectInfo_csDisplayComponent, 0);
					put_vm_long(csParam + VDConnectInfo_csConnectReserved, 0);
					VID_LOG("GetConnection → displayType=%d flags=0x000E", s_numResolutions > 1 ? 6 : 3);
					result = tMacErr::noErr;
					break;
				case 13: /* GetModeTiming */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetModeTiming");
					{
						/* VDTimingInfo: csTimingMode at +0 contains
						   the displayModeID.  We need to confirm it
						   exists and return timing flags. */
						uint32_t timingModeID = get_vm_long(csParam + 0);
						/* Offsets: +4 reserved, +8 csTimingFormat,
						   +12 csTimingData, +16 csTimingFlags */
						const ResolutionEntry *res = findResolution(timingModeID);
						if (!res)
						{
							VID_LOG("GetModeTiming modeID=%u → paramErr (not found)", timingModeID);
							result = tMacErr::paramErr;
						}
						else
						{
							put_vm_long(csParam + 8, 0x6465636C); /* 'decl' */
							put_vm_long(csParam + 12, 0);
							/* Flags: mode valid (1), safe (2),
							   shown in Monitors (8).
							   Add default (4) if this is the
							   preferred mode. */
							uint32_t flags = 0x000B;
							if ((int)timingModeID == s_preferredDisplayModeID) flags |= 0x0004;
							put_vm_long(csParam + 16, flags);
							VID_LOG("GetModeTiming modeID=%u → flags=0x%04X (%ux%u)", timingModeID,
									flags, res->width, res->height);
							result = tMacErr::noErr;
						}
					}
					break;
				case 14: /* GetModeBaseAddress */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetModeBaseAddress");
					put_vm_long(csParam + VDPageInfo_csBaseAddr, BaseAddress());
					result = tMacErr::noErr;
					break;
				case 16: /* GetPreferredConfiguration */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetPreferredConfiguration");
					{
						int defDepth = (s_preferredDepth >= 0) ? s_preferredDepth : s_currentDepth;
						uint32_t prefMode = (s_preferredDisplayModeID >= 0)
												? (uint32_t)s_preferredDisplayModeID
												: s_currentDisplayModeID;
						put_vm_word(csParam + VDSwitchInfo_csMode, 0x80 + defDepth);
						put_vm_long(csParam + VDSwitchInfo_csData, prefMode);
						result = tMacErr::noErr;
					}
					break;
				case 17: /* GetNextResolution */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetNextResolution");
					{
						uint32_t prevID = get_vm_long(csParam + VDResInfo_csPreviousDisplayModeID);
						const ResolutionEntry *next = nextResolution(prevID);
						if (next)
						{
							const uint16_t deepest =
								ModeOf(next->width, next->height, DeepestOnCard(next->width, next->height));
							put_vm_long(csParam + VDResInfo_csRIDisplayModeID, next->displayModeID);
							put_vm_long(csParam + VDResInfo_csHorizontalPixels, next->width);
							put_vm_long(csParam + VDResInfo_csVerticalLines, next->height);
							put_vm_long(csParam + VDResInfo_csRefreshRate,
										0x00420000); /* ~66.67 Hz fixed-point */
							put_vm_word(csParam + VDResInfo_csMaxDepthMode, deepest);
							VID_LOG("GetNextResolution prev=%u → id=%u %ux%u maxDepth=0x%02X",
									prevID, next->displayModeID, next->width, next->height,
									deepest);
							result = tMacErr::noErr;
						}
						else if (prevID != 0 && findResolution(prevID))
						{
							/* prevID was the last — no more */
							put_vm_long(csParam + VDResInfo_csRIDisplayModeID,
										kDisplayModeIDNoMoreResolutions);
							VID_LOG("GetNextResolution prev=%u → END-OF-LIST", prevID);
							result = tMacErr::noErr;
						}
						else
						{
							VID_LOG("GetNextResolution prev=%u → paramErr", prevID);
							result = tMacErr::paramErr;
						}
					}
					break;
				case 18: /* GetVideoParameters */
					dbglog_WriteNote("Video_Access kCmndVideoStatus, "
									 "GetVideoParameters");
					{
						uint32_t displayModeID = get_vm_long(csParam + VDVidParams_csDisplayModeID);
						uint16_t depthMode = get_vm_word(csParam + VDVidParams_csDepthMode);
						uint32_t vpPtr = get_vm_long(csParam + VDVidParams_csVPBlockPtr);
						dbglog_writelnNum("  displayModeID", displayModeID);
						dbglog_writelnNum("  depthMode", depthMode);
						const ResolutionEntry *res = findResolution(displayModeID);
						const int depth = res ? DepthOf(res->width, res->height, depthMode) : -1;
						int resMaxDepth = res ? DeepestOnCard(res->width, res->height) : -1;
						if (!res || !IsOnCard(res->width, res->height, depth))
						{
							VID_LOG("GetVideoParameters modeID=%u depth=0x%02X → paramErr (res=%p "
									"depth=%d max=%d)",
									displayModeID, depthMode, (void *)res, depth, resMaxDepth);
							result = tMacErr::paramErr;
						}
						else
						{
							writeVPBlockToGuest(depth, res->width, res->height, vpPtr);
							put_vm_long(csParam + VDVidParams_csPageCount, 1);
							VID_LOG("GetVideoParameters modeID=%u depth=0x%02X → %ux%u OK",
									displayModeID, depthMode, res->width, res->height);
							result = tMacErr::noErr;
						}
					}
					break;
				default:
					REPORT_ABNORMAL_ID(AbnormalID::kVIDEO_Video_Access_kCmndVideoStatus,
									   "Video_Access kCmndVideoStatus, "
									   "unknown csCode");
					dbglog_writelnNum("csCode", csCode);
					break;
			}
		}
		break;
		default:
			REPORT_ABNORMAL_ID(AbnormalID::kVIDEO_Video_Access_unknown_commnd,
							   "Video_Access, unknown commnd");
			break;
	}

	put_vm_word(p + EXTN_DAT_RESULT, static_cast<uint16_t>(result));
}

/* --- Resolution-change flag accessors (used by host/emulator_shell) --- */

bool Vid_ResolutionChanged()
{
	return s_resolutionChanged;
}

void Vid_ClearResolutionChanged()
{
	s_resolutionChanged = false;
}

uint16_t Vid_CurrentWidth()
{
	return s_currentWidth;
}

uint16_t Vid_CurrentHeight()
{
	return s_currentHeight;
}

void Vid_SetHostDesktop(uint16_t w, uint16_t h)
{
	s_hostDesktopW = w;
	s_hostDesktopH = h;
}

void Vid_MaxResolutionSize(uint32_t *outW, uint32_t *outH)
{
	/* Before init(), so s_resolutions may be empty */
	const auto &cfg = g_rig->config();
	uint32_t maxW = std::max<uint32_t>(1152, cfg.screenWidth);
	uint32_t maxH = std::max<uint32_t>(870, cfg.screenHeight);
	for (const OfferedSize &size : MultipleScanSizes(cfg.model, {s_hostDesktopW, s_hostDesktopH}, cfg.vidMemSize))
	{
		maxW = std::max<uint32_t>(maxW, size.width);
		maxH = std::max<uint32_t>(maxH, size.height);
	}

	*outW = maxW;
	*outH = maxH;
}
