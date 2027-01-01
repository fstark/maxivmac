/*
	machine_picture.cpp

	Builds machine pictures in millimetres, from approximate front-face
	dimensions, then scales them into the unit square.  The dimensions are
	rough defaults until the measurements in docs/machine_icons are done.
*/

#include "launcher/machine_picture.h"
#include "core/gray.h"
#include "core/model_defs.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <span>

namespace
{

struct Box
{
	float x, y, w, h;
};

// --- Shape list builder (millimetres) ---

class Builder
{
  public:
	std::vector<Prim> prims;

	void rect(Role role, Finish f, Box b, float r, bool outlined = true)
	{
		prims.push_back({Shape::Rect, role, f, b.x, b.y, b.w, b.h, r, outlined, 0});
	}
	void circle(Role role, Finish f, float cx, float cy, float r, bool outlined = false)
	{
		prims.push_back({Shape::Circle, role, f, cx, cy, 0, 0, r, outlined, 0});
	}
	void hline(Role role, Finish f, float x, float y, float w)
	{
		prims.push_back({Shape::HLine, role, f, x, y, w, 0, 0, true, 0});
	}
	void vline(Role role, Finish f, float x, float y, float h)
	{
		prims.push_back({Shape::VLine, role, f, x, y, 0, h, 0, true, 0});
	}
	void glyph(char c, Box b)
	{
		prims.push_back({Shape::Glyph, Role::Ink, Finish::Platinum, b.x, b.y, b.w, b.h, 0, false, c});
	}
	// Generic fruit badge: a disc with a small leaf.
	void fruit(Finish f, float cx, float cy, float r)
	{
		circle(Role::Badge, f, cx, cy, r);
		circle(Role::Badge, f, cx + r * 0.35f, cy - r * 1.25f, r * 0.38f);
	}
};

// --- Screen contents (relative to the picture area) ---

Box sub(Box s, float x, float y, float w, float h)
{
	return {s.x + x * s.w, s.y + y * s.h, w * s.w, h * s.h};
}

void addMenuBar(Builder &b, Box s)
{
	b.rect(Role::Paper, Finish::Platinum, sub(s, 0, 0, 1, 0.09f), 0, false);
	b.hline(Role::Ink, Finish::Platinum, s.x, s.y + 0.09f * s.h, s.w);
}

void addWindow(Builder &b, Box s, Box w, Role titleRole)
{
	Box win = sub(s, w.x, w.y, w.w, w.h);
	b.rect(Role::Paper, Finish::Platinum, win, 0, true);
	b.rect(titleRole, Finish::Platinum, {win.x, win.y, win.w, win.h * 0.2f}, 0, true);
}

void addMonoDesktop(Builder &b, Box s)
{
	b.rect(Role::Dither, Finish::Platinum, s, 0, false);
	addMenuBar(b, s);
	addWindow(b, s, {0.13f, 0.24f, 0.54f, 0.52f}, Role::Stripes);
	b.rect(Role::Paper, Finish::Platinum, sub(s, 0.85f, 0.78f, 0.09f, 0.14f), 0, true);
}

void addColorDesktop(Builder &b, Box s, bool isGray)
{
	b.rect(isGray ? Role::DesktopGray : Role::DesktopColor, Finish::Platinum, s, 0, false);
	addMenuBar(b, s);
	addWindow(b, s, {0.30f, 0.18f, 0.52f, 0.50f}, Role::TitleGray);
	addWindow(b, s, {0.10f, 0.34f, 0.46f, 0.48f}, isGray ? Role::TitleGray : Role::TitleColor);
}

void addMissingDisk(Builder &b, Box s)
{
	b.rect(Role::Dither, Finish::Platinum, s, 0, false);
	Box disk = sub(s, 0.36f, 0.24f, 0.28f, 0.48f);
	b.rect(Role::Paper, Finish::Platinum, disk, 0, true);
	b.glyph('?', {disk.x, disk.y, disk.w, disk.h * 0.6f});
}

void addContent(Builder &b, Box s, ScreenContent c)
{
	switch (c)
	{
		case ScreenContent::MonoDesktop: addMonoDesktop(b, s); break;
		case ScreenContent::ColorDesktop: addColorDesktop(b, s, false); break;
		case ScreenContent::GrayDesktop: addColorDesktop(b, s, true); break;
		case ScreenContent::MissingDisk: addMissingDisk(b, s); break;
		case ScreenContent::Snapshot: b.rect(Role::Snapshot, Finish::Platinum, s, 0, false); break;
		case ScreenContent::Off: break; // the glass shows through
	}
}

// --- Compact Macs ---
//
// Three front layouts, measured from photos of a 128K, an SE and a
// Classic, scaled by the published 246 mm width (rough: only the 128K
// photo is straight on).
//  - 128K/512K/Plus: the face stops at 294 mm, the recessed foot below is
//    ~50 mm tall and holds the keyboard jack.
//  - SE: a taller screen recess, then horizontal ribs with the two drive
//    slots in them; a vertically ribbed foot.
//  - Classic: a separate lower panel holds the floppy and the badge, and
//    the foot is thinner.

constexpr float kCompactW = 246;
// 512x342 at 72 dpi
constexpr float kCompactImgW = 512 * 25.4f / 72;
constexpr float kCompactImgH = 342 * 25.4f / 72;

enum class CompactLayout : uint8_t
{
	Original,
	SE,
	Classic,
};

struct CompactShape
{
	float h, faceH, faceR, footInset;
	Box bezel, glass;
	float slotX, slotW;
};

constexpr CompactShape kOriginalShape{345, 294, 9, 6, {21, 28, 207, 156}, {29, 35, 189, 142}, 122, 100};
constexpr CompactShape kSEShape{345, 298, 9, 6, {23, 24, 200, 182}, {31, 32, 184, 156}, 132, 86};
constexpr CompactShape kClassicShape{335, 312, 16, 8, {19, 29, 205, 177}, {30, 41, 183, 150}, 107, 91};

struct CompactLook
{
	Finish finish;
	CompactLayout layout;
	bool plugged; // SE: upper bay holds a hard disk (no slot, drive LED only)
};

CompactLook compactLook(CaseId id)
{
	switch (id)
	{
		case CaseId::PlusPlatinum: return {Finish::Platinum, CompactLayout::Original, false};
		case CaseId::SE: return {Finish::Platinum, CompactLayout::SE, false};
		case CaseId::SEHD:
		case CaseId::SEFDHD: return {Finish::Platinum, CompactLayout::SE, true};
		case CaseId::Classic: return {Finish::Platinum, CompactLayout::Classic, false};
		default: return {Finish::Beige, CompactLayout::Original, false};
	}
}

const CompactShape &compactShape(CompactLayout layout)
{
	switch (layout)
	{
		case CompactLayout::SE: return kSEShape;
		case CompactLayout::Classic: return kClassicShape;
		default: return kOriginalShape;
	}
}

// A floppy slot: a single dark line.
void addSlot(Builder &b, const CompactShape &s, Finish f, float x0, float y)
{
	b.rect(Role::Slot, f, {x0 + s.slotX, y - 2, s.slotW, 4}, 2, false);
}

void addOriginalChin(Builder &b, Finish f, float x0, float y0)
{
	addSlot(b, kOriginalShape, f, x0, y0 + 228);
	b.rect(Role::Shade, f, {x0 + 21, y0 + 246, 16, 16}, 2); // badge plate
	b.fruit(f, x0 + 29, y0 + 254.5f, 4.2f);
}

void addSEChin(Builder &b, const CompactLook &k, float x0, float y0)
{
	const Finish f = k.finish;
	for (int i = 0; i < 8; i++)
		b.hline(Role::Groove, f, x0 + 23, y0 + 212 + i * 9.0f, 215);
	if (!k.plugged) addSlot(b, kSEShape, f, x0, y0 + 225.5f);
	addSlot(b, kSEShape, f, x0, y0 + 261.5f);
	b.circle(Role::Slot, f, x0 + 224, y0 + 225.5f, 1.4f);
	b.circle(Role::Slot, f, x0 + 224, y0 + 261.5f, 1.4f);
	b.fruit(f, x0 + 34, y0 + 287, 4.5f);
	b.hline(Role::Groove, f, x0 + 182, y0 + 286, 44); // "Macintosh SE"
}

void addClassicChin(Builder &b, Finish f, float x0, float y0)
{
	b.rect(Role::Body, f, {x0, y0 + 233, kCompactW, kClassicShape.faceH - 233}, 3); // lower panel
	addSlot(b, kClassicShape, f, x0, y0 + 244);
	b.circle(Role::Slot, f, x0 + 206, y0 + 244, 1.4f);
	b.fruit(f, x0 + 30, y0 + 262, 4.5f);
	b.hline(Role::Groove, f, x0 + 38, y0 + 262, 48); // "Macintosh Classic"
}

void addCompactFoot(Builder &b, const CompactLook &k, float x0, float y0)
{
	const CompactShape &s = compactShape(k.layout);
	const Finish f = k.finish;
	const Box foot{x0 + s.footInset, y0 + s.faceH, kCompactW - 2 * s.footInset, s.h - s.faceH};
	b.rect(Role::Shade, f, foot, 3);
	if (k.layout == CompactLayout::SE)
		for (float x = foot.x + 8; x < foot.x + foot.w - 4; x += 10)
			b.vline(Role::Groove, f, x, foot.y + 3, foot.h - 6);
	if (k.layout != CompactLayout::Original) return;
	b.rect(Role::Bezel, f, {x0 + 205, foot.y + 11, 18, 20}, 2); // keyboard jack
	b.rect(Role::Slot, f, {x0 + 209, foot.y + 17, 10, 9}, 1, false);
}

// Returns the picture area.
Box addCompact(Builder &b, CaseId id, float x0, float y0)
{
	const CompactLook k = compactLook(id);
	const CompactShape &s = compactShape(k.layout);
	const Finish f = k.finish;
	addCompactFoot(b, k, x0, y0);
	b.rect(Role::Body, f, {x0, y0, kCompactW, s.faceH}, s.faceR);
	b.rect(Role::Bezel, f, {x0 + s.bezel.x, y0 + s.bezel.y, s.bezel.w, s.bezel.h}, 9);
	const Box glass{x0 + s.glass.x, y0 + s.glass.y, s.glass.w, s.glass.h};
	b.rect(Role::Glass, f, glass, 12, false);
	switch (k.layout)
	{
		case CompactLayout::Original: addOriginalChin(b, f, x0, y0); break;
		case CompactLayout::SE: addSEChin(b, k, x0, y0); break;
		case CompactLayout::Classic: addClassicChin(b, f, x0, y0); break;
	}
	return {glass.x + (glass.w - kCompactImgW) / 2, glass.y + (glass.h - kCompactImgH) / 2,
			kCompactImgW, kCompactImgH};
}

float compactHeight(CaseId id)
{
	return compactShape(compactLook(id).layout).h;
}

// --- PowerBook 100 (open, seen from the front) ---

Box addPB100(Builder &b)
{
	const Finish f = Finish::Charcoal;
	b.rect(Role::Body, f, {0, 0, 279, 200}, 10);
	b.rect(Role::Bezel, f, {36, 18, 207, 135}, 4);
	Box lcd{42.5f, 24, 194, 121};
	b.rect(Role::Lcd, f, lcd, 1, false);
	b.rect(Role::Body, f, {-6, 200, 291, 46}, 6);
	for (int i = 0; i < 3; i++)
		b.hline(Role::Groove, f, 24, 210 + i * 8.0f, 231);
	b.circle(Role::Slot, f, 139.5f, 237, 8);
	b.rect(Role::Shade, f, {-2, 246, 283, 14}, 5);
	return lcd;
}

// --- Monitors ---

struct MonitorSize
{
	float w, h, imgW, imgH; // mm
};

// Outer size from MONITORS.md, picture size from the published dpi.
MonitorSize appleMonitorSize(MonitorId id)
{
	switch (id)
	{
		case MonitorId::HiResMono: return {310, 254, 213, 160};
		case MonitorId::Rgb12: return {310, 259, 203, 152};
		case MonitorId::Rgb13: return {343, 279, 236, 178};
		case MonitorId::Portrait: return {292, 333, 203, 277};
		case MonitorId::TwoPage: return {498, 485, 381, 287};
		case MonitorId::Color16: return {406, 419, 302, 226};
		case MonitorId::Color21: return {498, 470, 371, 279};
		default: return {343, 279, 236, 178};
	}
}

struct Placed
{
	float w, h; // outer size including the stand
	Box picture;
};

Placed addAppleMonitor(Builder &b, MonitorId id, float x0, float y0)
{
	const Finish f = Finish::Platinum;
	const MonitorSize m = appleMonitorSize(id);
	const float gw = m.imgW + 20, gh = m.imgH + 18;
	const float side = (m.w - gw) / 2, top = std::min(side, (m.h - gh) * 0.4f);
	const float pad = std::min({9.0f, side * 0.6f, top * 0.6f});
	const Box glass{x0 + side, y0 + top, gw, gh};
	b.rect(Role::Body, f, {x0, y0, m.w, m.h}, 14);
	b.rect(Role::Bezel, f, {glass.x - pad, glass.y - pad, gw + 2 * pad, gh + 2 * pad}, 10);
	b.rect(Role::Glass, f, glass, 16, false);
	const float chinY = (glass.y + gh + pad + y0 + m.h) / 2;
	b.fruit(f, x0 + 24, chinY, 5);
	b.rect(Role::Shade, f, {x0 + m.w * 0.2f, y0 + m.h, m.w * 0.6f, 12}, 3);
	return {m.w, m.h + 12, {glass.x + 10, glass.y + 9, m.imgW, m.imgH}};
}

// A late-80s third-party CRT: thick bezel, controls in the chin, and a
// tilt-swivel pedestal.
Placed addGenericMonitor(Builder &b, uint16_t pxW, uint16_t pxH, float x0, float y0)
{
	const Finish f = Finish::ThirdParty;
	const float imgW = pxW * 25.4f / 80, imgH = pxH * 25.4f / 80;
	const float gw = imgW + 24, gh = imgH + 22;
	const float w = gw + 64, h = 30 + gh + 62;
	const Box glass{x0 + 32, y0 + 30, gw, gh};
	b.rect(Role::Body, f, {x0, y0, w, h}, 16);
	b.rect(Role::Bezel, f, {glass.x - 10, glass.y - 10, gw + 20, gh + 20}, 12);
	b.rect(Role::Glass, f, glass, 18, false);
	const float chinY = (glass.y + gh + 10 + y0 + h) / 2;
	b.rect(Role::Badge, f, {x0 + w / 2 - 22, chinY - 3.5f, 44, 7}, 2, false);
	b.circle(Role::Slot, f, x0 + w - 44, chinY, 4.5f);
	b.circle(Role::Slot, f, x0 + w - 28, chinY, 4.5f);
	b.circle(Role::Led, f, x0 + 30, chinY, 2.5f);
	b.rect(Role::Shade, f, {x0 + w * 0.35f, y0 + h, w * 0.3f, 14}, 2);
	b.rect(Role::Shade, f, {x0 + w * 0.2f, y0 + h + 14, w * 0.6f, 16}, 8);
	return {w, h + 30, {glass.x + 12, glass.y + 11, imgW, imgH}};
}

// --- Mac II (desktop box, monitor on top) ---

constexpr float kMacIIW = 475, kMacIIH = 140;

void addMacIIBox(Builder &b, float x0, float y0)
{
	const Finish f = Finish::Platinum;
	b.rect(Role::Body, f, {x0, y0, kMacIIW, kMacIIH}, 6);
	b.hline(Role::Groove, f, x0 + 6, y0 + 26, kMacIIW - 12);
	b.fruit(f, x0 + 36, y0 + 72, 7);
	b.rect(Role::Slot, f, {x0 + 255, y0 + 70, 90, 6}, 3, false);
	b.rect(Role::Slot, f, {x0 + 362, y0 + 70, 90, 6}, 3, false);
	b.rect(Role::Shade, f, {x0 + 10, y0 + kMacIIH - 18, kMacIIW - 20, 18}, 3);
}

// --- IIcx (as high as a Mac II, but not as wide) ---

constexpr float kIIcxW = 302, kIIcxH = 140;

void addIIcxBox(Builder &b, float x0, float y0)
{
	const Finish f = Finish::Platinum;
	b.rect(Role::Body, f, {x0, y0, kIIcxW, kIIcxH}, 6);
	b.hline(Role::Groove, f, x0 + 6, y0 + 26, kIIcxW - 12);
	b.fruit(f, x0 + 26, y0 + 104, 6);
	b.rect(Role::Slot, f, {x0 + 186, y0 + 52, 94, 6}, 3, false);
	b.circle(Role::Led, f, x0 + 26, y0 + 55, 2.5f);
	b.rect(Role::Shade, f, {x0 + 8, y0 + kIIcxH - 12, kIIcxW - 16, 12}, 3);
}

// --- LC (a flat box, with the monitor on top) ---

constexpr float kLCW = 310, kLCH = 74;

void addLCBox(Builder &b, float x0, float y0)
{
	const Finish f = Finish::Platinum;
	b.rect(Role::Body, f, {x0, y0, kLCW, kLCH}, 5);
	b.hline(Role::Groove, f, x0 + 5, y0 + 40, kLCW - 10);
	b.fruit(f, x0 + 22, y0 + 24, 5);
	b.rect(Role::Slot, f, {x0 + 188, y0 + 24, 96, 5}, 2.5f, false);
	b.circle(Role::Led, f, x0 + 22, y0 + 56, 2);
	b.rect(Role::Shade, f, {x0 + 8, y0 + kLCH - 8, kLCW - 16, 8}, 3);
}

// --- Composition ---

struct Screen
{
	uint16_t w, h;
	uint8_t depthLog2;
	bool isGray = false;
};

Screen screenOf(const PictureInput &in)
{
	if (in.screenW && in.screenH) return {in.screenW, in.screenH, in.screenDepthLog2, in.isMonitorGray};
	const ModelDef *def = ModelDefFor(in.model);
	return {def->screen.width, def->screen.height, def->screen.depth, in.isMonitorGray};
}

ScreenContent contentFor(const PictureInput &in, const Screen &screen)
{
	if (in.bootDiskMissing) return ScreenContent::MissingDisk;
	if (in.hasSnapshot) return ScreenContent::Snapshot;
	// System 6 draws a black-and-white desktop even on a colour screen.
	const bool system6 = in.systemVersion != 0 && in.systemVersion < 0x0700;
	if (system6) return ScreenContent::MonoDesktop;
	if (screen.depthLog2 == 0) return ScreenContent::MonoDesktop;
	return screen.isGray ? ScreenContent::GrayDesktop : ScreenContent::ColorDesktop;
}

Placed addMonitor(Builder &b, MonitorId id, Screen s, float x0, float y0)
{
	if (id == MonitorId::Generic) return addGenericMonitor(b, s.w, s.h, x0, y0);
	return addAppleMonitor(b, id, x0, y0);
}

// Measure a monitor without keeping its shapes.
Placed measureMonitor(MonitorId id, Screen s)
{
	Builder scratch;
	return addMonitor(scratch, id, s, 0, 0);
}

Area boundsOf(std::span<const Prim> prims)
{
	float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
	for (const Prim &p : prims)
	{
		const bool c = p.shape == Shape::Circle;
		minX = std::min(minX, c ? p.x - p.r : p.x);
		minY = std::min(minY, c ? p.y - p.r : p.y);
		maxX = std::max(maxX, c ? p.x + p.r : p.x + p.w);
		maxY = std::max(maxY, c ? p.y + p.r : p.y + p.h);
	}
	return {minX, minY, maxX - minX, maxY - minY};
}

void composeDesk(Builder &b, MachinePicture &pic, Screen s, ScreenContent c)
{
	pic.monitor = MonitorForScreen(s.w, s.h, s.depthLog2, s.isGray);
	const Placed m = measureMonitor(pic.monitor, s);
	struct DeskBox
	{
		float w, h;
		void (*add)(Builder &, float, float);
	};
	const DeskBox box = pic.caseId == CaseId::LC	 ? DeskBox{kLCW, kLCH, addLCBox}
						: pic.caseId == CaseId::IIcx ? DeskBox{kIIcxW, kIIcxH, addIIcxBox}
													 : DeskBox{kMacIIW, kMacIIH, addMacIIBox};
	const float total = std::max(box.w, m.w);
	const float boxX = (total - box.w) / 2;
	const Placed placed = addMonitor(b, pic.monitor, s, (total - m.w) / 2, 0);
	box.add(b, boxX, placed.h);
	pic.screen = {(total - m.w) / 2, 0, m.w, m.h};
	pic.machine = {boxX, placed.h, box.w, box.h};
	addContent(b, placed.picture, c);
}

// A built-in screen used at a non-native size: the machine stands next to
// a generic external monitor, its own screen dark.
void composeWithExternal(Builder &b, MachinePicture &pic, Screen s, ScreenContent c)
{
	pic.monitor = MonitorId::Generic;
	const Placed m = measureMonitor(MonitorId::Generic, s);
	const float machineH = pic.caseId == CaseId::PB100 ? 260 : compactHeight(pic.caseId);
	const float bottom = std::max(m.h, machineH);
	const Placed placed = addMonitor(b, MonitorId::Generic, s, 0, bottom - m.h);
	pic.screen = {0, bottom - m.h, m.w, m.h};
	const size_t first = b.prims.size();
	if (pic.caseId == CaseId::PB100)
	{
		Builder pb;
		addPB100(pb);
		for (Prim p : pb.prims)
		{
			p.x += m.w + 40;
			p.y += bottom - machineH;
			b.prims.push_back(p);
		}
	}
	else
		addCompact(b, pic.caseId, m.w + 40, bottom - machineH);
	pic.machine = boundsOf(std::span(b.prims).subspan(first));
	addContent(b, placed.picture, c);
}

void composeBuiltIn(Builder &b, MachinePicture &pic, ScreenContent c)
{
	const Box picture = pic.caseId == CaseId::PB100 ? addPB100(b) : addCompact(b, pic.caseId, 0, 0);
	pic.machine = boundsOf(b.prims);
	pic.screen = {picture.x - 10, picture.y - 10, picture.w + 20, picture.h + 20}; // with its glass
	addContent(b, picture, c);
}

bool isNativeScreen(CaseId id, Screen s)
{
	if (id == CaseId::PB100) return s.w == 640 && s.h == 400;
	return s.w == 512 && s.h == 342;
}

// Scale the millimetre drawing into the unit square, standing on y = 0.94.
void fitToUnitSquare(MachinePicture &pic)
{
	const Area all = boundsOf(pic.prims);
	const float s = std::min(0.88f / all.w, 0.84f / all.h);
	const float ox = 0.5f - (all.x + all.w / 2) * s, oy = 0.94f - (all.y + all.h) * s;
	for (Area *area : {&pic.machine, &pic.screen})
		*area = {ox + area->x * s, oy + area->y * s, area->w * s, area->h * s};
	for (Prim &p : pic.prims)
	{
		p.x = ox + p.x * s;
		p.y = oy + p.y * s;
		p.w *= s;
		p.h *= s;
		p.r *= s;
	}
	const float left = ox + all.x * s;
	pic.prims.insert(pic.prims.begin(), {Shape::Rect, Role::Shadow, Finish::Platinum, left - 0.02f, 0.93f,
										 all.w * s + 0.04f, 0.022f, 0.011f, false, 0});
}

struct CaseNameEntry
{
	std::string_view name;
	CaseId id;
};

constexpr std::array<CaseNameEntry, 12> kCaseNames = {{
	{"128K", CaseId::Mac128K},
	{"512K", CaseId::Mac512K},
	{"Plus", CaseId::Plus},
	{"Plus-platinum", CaseId::PlusPlatinum},
	{"SE", CaseId::SE},
	{"SE-HD", CaseId::SEHD},
	{"SE-FDHD", CaseId::SEFDHD},
	{"Classic", CaseId::Classic},
	{"PB100", CaseId::PB100},
	{"II", CaseId::MacII},
	{"IIcx", CaseId::IIcx},
	{"LC", CaseId::LC},
}};

bool equalsNoCase(std::string_view a, std::string_view b)
{
	return std::ranges::equal(a, b, [](char x, char y)
							  { return std::tolower(static_cast<unsigned char>(x)) ==
									   std::tolower(static_cast<unsigned char>(y)); });
}

} // namespace

std::optional<CaseId> ParseCaseName(std::string_view name)
{
	for (const auto &e : kCaseNames)
		if (equalsNoCase(e.name, name)) return e.id;
	return std::nullopt;
}

std::string_view CaseName(CaseId id)
{
	for (const auto &e : kCaseNames)
		if (e.id == id) return e.name;
	return "?";
}

CaseId DefaultCaseFor(MacModel model)
{
	switch (model)
	{
		case MacModel::Mac128K: return CaseId::Mac128K;
		case MacModel::Mac512K:
		case MacModel::Mac512Ke: return CaseId::Mac512K;
		case MacModel::Plus: return CaseId::Plus;
		case MacModel::SE: return CaseId::SE;
		case MacModel::SEFDHD:
		case MacModel::SE30: return CaseId::SEFDHD;
		case MacModel::Classic: return CaseId::Classic;
		case MacModel::PB100: return CaseId::PB100;
		case MacModel::II:
		case MacModel::IIFDHD:
		case MacModel::IIx: return CaseId::MacII;
		case MacModel::IIcx: return CaseId::IIcx;
		case MacModel::LC: return CaseId::LC;
	}
	return CaseId::MacII;
}

MonitorId MonitorForScreen(uint16_t w, uint16_t h, uint8_t depthLog2, bool isGray)
{
	const bool mono = isGray || depthLog2 == 0;
	if (w == 640 && h == 480) return mono ? MonitorId::HiResMono : MonitorId::Rgb13;
	if (w == 512 && h == 384) return MonitorId::Rgb12;
	if (w == 640 && h == 870) return MonitorId::Portrait;
	if (w == 832 && h == 624) return MonitorId::Color16;
	if (w == 1152 && h == 870) return mono ? MonitorId::TwoPage : MonitorId::Color21;
	return MonitorId::Generic;
}

MachinePicture ComposeMachinePicture(const PictureInput &in)
{
	MachinePicture pic;
	pic.caseId = in.caseId.value_or(DefaultCaseFor(in.model));
	const Screen s = screenOf(in);
	const ScreenContent c = contentFor(in, s);
	Builder b;
	if (pic.caseId == CaseId::MacII || pic.caseId == CaseId::IIcx || pic.caseId == CaseId::LC)
		composeDesk(b, pic, s, c);
	else if (isNativeScreen(pic.caseId, s))
		composeBuiltIn(b, pic, c);
	else
		composeWithExternal(b, pic, s, c);
	pic.prims = std::move(b.prims);
	fitToUnitSquare(pic);
	return pic;
}

// --- Appearance ---

namespace
{

struct FinishColors
{
	Rgba body, shade, bezel, slot, badge;
};

constexpr FinishColors kFinishColors[] = {
	// Beige
	{{236, 224, 187}, {217, 203, 159}, {204, 190, 147}, {86, 77, 54}, {120, 109, 80}},
	// Platinum
	{{230, 227, 218}, {207, 203, 192}, {195, 190, 177}, {76, 72, 64}, {107, 103, 94}},
	// Charcoal
	{{98, 101, 106}, {80, 83, 87}, {69, 72, 76}, {28, 29, 31}, {154, 157, 162}},
	// ThirdParty: a cooler grey with a darker bezel
	{{205, 205, 199}, {179, 179, 173}, {143, 144, 140}, {52, 54, 56}, {96, 98, 100}},
};

constexpr Rgba kBlack{0, 0, 0};
constexpr Rgba kWhite{255, 255, 255};

bool isLine(const Prim &p)
{
	return p.shape == Shape::HLine || p.shape == Shape::VLine;
}

bool isScreenRole(Role r)
{
	return r >= Role::Dither;
}

Rgba screenColor(Role r)
{
	switch (r)
	{
		case Role::Dither: return {128, 128, 128};
		case Role::DesktopColor: return {111, 127, 176};
		case Role::DesktopGray:
		{
			const uint8_t gray = GrayOf(111, 127, 176);
			return {gray, gray, gray};
		}
		case Role::Ink: return kBlack;
		case Role::TitleGray: return {214, 214, 214};
		case Role::TitleColor: return {201, 212, 238};
		case Role::Snapshot: return {154, 154, 154};
		default: return kWhite; // Paper, Stripes
	}
}

Rgba caseColor(const Prim &p)
{
	const FinishColors &c = kFinishColors[static_cast<int>(p.finish)];
	switch (p.role)
	{
		case Role::Shade: return c.shade;
		case Role::Bezel: return c.bezel;
		case Role::Slot: return c.slot;
		case Role::Badge: return c.badge;
		case Role::Glass: return {29, 32, 35};
		case Role::Lcd: return {123, 135, 128};
		case Role::Led: return {63, 191, 79};
		default: return c.body;
	}
}

} // namespace

Paint PaintFor(const Prim &p, int sizePx)
{
	const float k = sizePx >= 128 ? 1.2f : 1.0f;
	Paint paint;
	if (p.role == Role::Shadow)
	{
		paint.fill = {0, 0, 0, 36};
		return paint;
	}
	if (isScreenRole(p.role))
	{
		paint.fill = screenColor(p.role);
		paint.dither = p.role == Role::Dither;
		paint.stripes = p.role == Role::Stripes;
		paint.stroke = kBlack;
		paint.strokePx = p.outlined || isLine(p) ? 1.0f : 0.0f;
		return paint;
	}
	paint.fill = caseColor(p);
	paint.stroke = kBlack;
	paint.strokePx = p.outlined || isLine(p) ? 1.2f * k : 0.0f;
	if (p.role == Role::Groove) paint.strokePx = 1.0f; // fine engraving
	return paint;
}

// --- SVG ---

namespace
{

std::string svgColor(Rgba c)
{
	return std::format("#{:02x}{:02x}{:02x}", c.r, c.g, c.b);
}

std::string svgFill(const Paint &p)
{
	if (p.dither) return "url(#dither)";
	if (p.stripes) return "url(#stripes)";
	return svgColor(p.fill);
}

std::string svgStyle(const Paint &p)
{
	std::string s = std::format(R"( fill="{}")", svgFill(p));
	if (p.fill.a < 255) s += std::format(R"( fill-opacity="{:.2f}")", p.fill.a / 255.0);
	if (p.strokePx > 0)
		s += std::format(R"( stroke="{}" stroke-width="{:.2f}")", svgColor(p.stroke), p.strokePx);
	return s;
}

std::string svgPrim(const Prim &p, const Paint &paint, float n)
{
	switch (p.shape)
	{
		case Shape::Rect:
			return std::format(R"(<rect x="{:.2f}" y="{:.2f}" width="{:.2f}" height="{:.2f}" rx="{:.2f}"{}/>)",
							   p.x * n, p.y * n, p.w * n, p.h * n, p.r * n, svgStyle(paint));
		case Shape::Circle:
			return std::format(R"(<circle cx="{:.2f}" cy="{:.2f}" r="{:.2f}"{}/>)", p.x * n, p.y * n,
							   p.r * n, svgStyle(paint));
		case Shape::HLine:
			return std::format(R"(<line x1="{:.2f}" y1="{:.2f}" x2="{:.2f}" y2="{:.2f}" stroke="{}" stroke-width="{:.2f}"/>)",
							   p.x * n, p.y * n, (p.x + p.w) * n, p.y * n, svgColor(paint.stroke),
							   paint.strokePx);
		case Shape::VLine:
			return std::format(R"(<line x1="{:.2f}" y1="{:.2f}" x2="{:.2f}" y2="{:.2f}" stroke="{}" stroke-width="{:.2f}"/>)",
							   p.x * n, p.y * n, p.x * n, (p.y + p.h) * n, svgColor(paint.stroke),
							   paint.strokePx);
		case Shape::Glyph:
			return std::format(R"(<text x="{:.2f}" y="{:.2f}" font-size="{:.2f}" font-family="Helvetica, Arial, sans-serif" font-weight="bold" text-anchor="middle" dominant-baseline="central" fill="#000000">{}</text>)",
							   (p.x + p.w / 2) * n, (p.y + p.h / 2) * n, p.h * n, p.glyph);
	}
	return {};
}

constexpr std::string_view kSvgDefs =
	R"(<defs><pattern id="dither" width="2" height="2" patternUnits="userSpaceOnUse">)"
	R"(<rect width="2" height="2" fill="#ffffff"/><rect width="1" height="1" fill="#000000"/>)"
	R"(<rect x="1" y="1" width="1" height="1" fill="#000000"/></pattern>)"
	R"(<pattern id="stripes" width="2" height="2" patternUnits="userSpaceOnUse">)"
	R"(<rect width="2" height="2" fill="#ffffff"/><rect width="2" height="1" fill="#000000"/></pattern></defs>)";

} // namespace

std::string MachinePictureToSvg(const MachinePicture &pic, int sizePx)
{
	const float n = static_cast<float>(sizePx);
	std::string svg = std::format(
		R"(<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{0}" viewBox="0 0 {0} {0}">)",
		sizePx);
	svg += kSvgDefs;
	for (const Prim &p : pic.prims)
		svg += svgPrim(p, PaintFor(p, sizePx), n);
	svg += "</svg>\n";
	return svg;
}
