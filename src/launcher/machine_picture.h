/*
	machine_picture.h

	Describes the launcher picture of a Macintosh: its case, its monitor
	and its screen contents, as a list of simple shapes in a unit square.
	Pure data: no drawing.  The ImGui launcher and the SVG writer both
	draw from it.

	Design: docs/machine_icons/README.md.  Dimensions: MACS.md and
	MONITORS.md in the same folder.
*/

#pragma once

#include "core/machine_config.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/* The case drawn for a machine.  Cosmetic only: emulation never reads it. */
enum class CaseId : uint8_t
{
	Mac128K,
	Mac512K,
	Plus,		  // beige
	PlusPlatinum, // platinum, 1987 on
	SE,			  // two floppy drives
	SEHD,		  // floppy + hard disk (upper slot plugged)
	SEFDHD,
	Classic,
	PB100,
	MacII,
	IIcx,
	LC,
};

enum class MonitorId : uint8_t
{
	None,
	HiResMono, // Apple High-Resolution Monochrome Monitor, 640x480 mono
	Rgb12,	   // Macintosh 12" RGB Display, 512x384
	Rgb13,	   // AppleColor High-Resolution RGB Monitor, 640x480 colour
	Portrait,  // Macintosh Portrait Display, 640x870
	TwoPage,   // Macintosh Two-Page Monochrome Display, 1152x870 mono
	Color16,   // Macintosh 16" Color Display, 832x624
	Color21,   // Macintosh 21" Color Display, 1152x870 colour
	Generic,   // third-party monitor, sized from the resolution
};

/* Case material: selects the colour palette of a part. */
enum class Finish : uint8_t
{
	Beige,
	Platinum,
	Charcoal,
	ThirdParty,
};

/* What a shape represents: selects its colour and stroke. */
enum class Role : uint8_t
{
	Shadow,
	Body,	// main case surface
	Shade,	// base lip, foot, recessed parts
	Bezel,	// recess around the screen
	Glass,	// CRT glass outside the picture
	Lcd,	// LCD panel outside the picture
	Slot,	// floppy slots, knobs, trackball
	Badge,	// logo or nameplate
	Groove, // engraved lines (HLine only)
	Led,
	// Screen contents
	Dither,		  // 50% grey desktop pattern
	DesktopColor, // colour desktop
	DesktopGray,  // the same on a gray monitor
	Paper,		  // white
	Ink,		  // black
	Stripes,	  // striped title bar
	TitleGray,
	TitleColor,
	Snapshot, // the user's saved screen (grey when not available)
};

enum class Shape : uint8_t
{
	Rect,	// rounded rectangle (r = corner radius)
	Circle, // centre x,y; radius r
	HLine,	// from x,y to x+w,y
	VLine,	// from x,y to x,y+h
	Glyph,	// character `glyph`, centred in the rect, h = glyph height
};

struct Prim
{
	Shape shape = Shape::Rect;
	Role role = Role::Body;
	Finish finish = Finish::Platinum;
	float x = 0, y = 0, w = 0, h = 0, r = 0; // unit square, y down
	bool outlined = false;
	char glyph = 0;
};

enum class ScreenContent : uint8_t
{
	MonoDesktop,
	ColorDesktop,
	GrayDesktop,
	Off,
	MissingDisk,
	Snapshot,
};

struct PictureInput
{
	MacModel model = MacModel::II;
	std::optional<CaseId> caseId; // from the .mac file's `case` field
	uint16_t screenW = 0;		  // 0 = the model's default screen
	uint16_t screenH = 0;
	uint8_t screenDepthLog2 = 0;
	bool isMonitorGray = false;
	bool bootDiskMissing = false;
	uint16_t systemVersion = 0; // BCD (0x0608), as learned from the INIT; 0 = unknown
	bool hasSnapshot = false;	// a snapshot of this machine's screen will be drawn
};

// Part of the unit square
struct Area
{
	float x = 0, y = 0, w = 0, h = 0;
};

struct MachinePicture
{
	CaseId caseId = CaseId::MacII;
	MonitorId monitor = MonitorId::None;
	Area machine; // the Mac itself
	Area screen;  // its monitor, or the screen in its case
	std::vector<Prim> prims; // back to front
};

// `case =` values: 128K, 512K, Plus, Plus-platinum, SE, SE-HD, SE-FDHD,
// Classic, PB100, II (case-insensitive).
std::optional<CaseId> ParseCaseName(std::string_view name);
std::string_view CaseName(CaseId id);

CaseId DefaultCaseFor(MacModel model);

// The Apple monitor matching a screen size, or Generic.
MonitorId MonitorForScreen(uint16_t w, uint16_t h, uint8_t depthLog2, bool isGray = false);

MachinePicture ComposeMachinePicture(const PictureInput &in);

// --- Appearance ---

struct Rgba
{
	uint8_t r = 0, g = 0, b = 0, a = 255;
};

struct Paint
{
	Rgba fill;
	Rgba stroke;
	float strokePx = 0; // 0 = no stroke
	bool dither = false;
	bool stripes = false;
};

// Shaded case colours with black outlines.
Paint PaintFor(const Prim &p, int sizePx);

// Standalone SVG of the picture, sizePx square.
std::string MachinePictureToSvg(const MachinePicture &pic, int sizePx);
