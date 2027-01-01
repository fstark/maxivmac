/*
	disk_pictures.cpp
*/

#include "platform/disk_pictures.h"
#include "core/floppy_drives.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace desk
{
static constexpr ImU32 kMetal = Rgb(0xd2d5da), kPaper = Rgb(0xfffdf8), kFaded = Rgb(0xa8997f), kFadedPaper = Rgb(0xf9f4e8);
static constexpr ImU32 kDriveCase = Rgb(0xf4ecd9), kSlot = Rgb(0xe6dac0), kOpening = Rgb(0x4a3f30);
static constexpr ImU32 kOutline = Rgb(0x6f6250);
static constexpr ImU32 kDisc = Rgb(0xd7dce4), kHole = kCard, kRefusal = Rgb(0xb9483b);
static constexpr float kPi = 3.14159265f;

static bool IsHighDensity(const DiskLook &look)
{
	return look.sizeKB > 800;
}

static ImU32 ColorOf(const DiskLook &look)
{
	if (look.isCd) return look.isAway ? Rgb(0xf0ede6) : kDisc;
	if (look.sizeKB <= 400) return look.isAway ? Rgb(0xf1ebdd) : Rgb(0xc9c1ae);
	if (IsHighDensity(look)) return look.isAway ? Rgb(0xdedad1) : Rgb(0x33353b);
	return look.isAway ? Rgb(0xe3e7ea) : Rgb(0x5b7fb0);
}

/* At the space that makes two lines of about the same length */
static std::pair<std::string, std::string> TwoLines(const Ui &ui, const std::string &label, float width)
{
	if (ui.widthOf(label, Font::Small) <= width) return {label, {}};
	size_t best = std::string::npos;
	for (size_t at = label.find(' '); at != std::string::npos; at = label.find(' ', at + 1))
	{
		const auto longest = [&](size_t space) { return std::max(space, label.size() - space); };
		if (best == std::string::npos || longest(at) < longest(best)) best = at;
	}
	if (best == std::string::npos) return {label, {}};
	return {label.substr(0, best), label.substr(best + 1)};
}

static void DrawLabel(Ui &ui, const Rect &place, const DiskLook &look)
{
	const auto [first, second] = TwoLines(ui, look.label, place.w);
	const ImU32 color = look.isAway ? kFaded : kInk;
	static constexpr float kLine = 13;
	const float height = ui.lineHeight(Font::Small), lines = second.empty() ? 1 : 2;
	const float y = place.y + (place.h - (lines - 1) * kLine - height) / 2;
	ui.text(place.x, y, first, Font::Small, color, place.w, Align::Center);
	if (!second.empty()) ui.text(place.x, y + kLine, second, Font::Small, color, place.w, Align::Center);
}

static void FloppyOutline(ImDrawList *draw, float x, float y)
{
	const float right = x + kDiskWidth, bottom = y + kDiskHeight;
	draw->PathArcTo({x + 5, y + 5}, 5, kPi, kPi * 1.5f, 6);
	draw->PathLineTo({right - 7, y});
	draw->PathLineTo({right, y + 7});
	draw->PathArcTo({right - 5, bottom - 5}, 5, 0, kPi * 0.5f, 6);
	draw->PathArcTo({x + 5, bottom - 5}, 5, kPi * 0.5f, kPi, 6);
}

static void DrawFloppy(Ui &ui, float x, float y, const DiskLook &look)
{
	ImDrawList *draw = ui.draw();
	const ImU32 line = look.isAway ? kFaded : kOutline, color = ColorOf(look);
	FloppyOutline(draw, x, y);
	draw->PathFillConvex(color);
	if (look.isAway)
		ui.dashes({x, y, kDiskWidth, kDiskHeight}, 5, line);
	else
	{
		FloppyOutline(draw, x, y);
		draw->PathStroke(line, ImDrawFlags_Closed, 1);
	}

	const auto box = [&](const Rect &r, ImU32 fill)
	{
		draw->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, fill, 1.5f);
		draw->AddRect({r.x, r.y}, {r.right(), r.bottom()}, line, 1.5f);
	};
	box({x + 22, y, 40, 23}, look.isAway ? Rgb(0xf3eee2) : kMetal);
	draw->AddRectFilled({x + 46, y + 4}, {x + 54, y + 19}, color);
	const Rect paper{x + 7, y + 31, kDiskWidth - 14, kDiskHeight - 31};
	box(paper, look.isAway ? kFadedPaper : kPaper);
	DrawLabel(ui, {paper.x + 5, paper.y + 2, paper.w - 10, 32}, look);
	draw->AddLine({paper.x + 6, paper.y + 36}, {paper.right() - 6, paper.y + 36}, look.isAway ? kFaded : kCaseLine);
	ui.text(paper.x, paper.y + 38, FloppySizeText(look.sizeKB), Font::Small, look.isAway ? kFaded : kQuiet, paper.w,
			Align::Center);

	/* One hole, or two for those of high density */
	box({x + kDiskWidth - 6.5f, y + kDiskHeight - 11, 4, 5}, color);
	if (!IsHighDensity(look)) return;
	box({x + 2, y + kDiskHeight - 11, 4, 5}, kHole);
	ui.text(x + 1, y + 5, "HD", Font::Small, look.isAway ? kFaded : kWhite, 21, Align::Center);
}

static void DrawCd(Ui &ui, float x, float y, const DiskLook &look)
{
	ImDrawList *draw = ui.draw();
	const float radius = kDiskWidth / 2;
	const ImVec2 center{x + radius, y + radius};
	const ImU32 line = look.isAway ? kFaded : kOutline;
	draw->AddCircleFilled(center, radius, ColorOf(look), 64);
	const auto shine = [&](float from, float to, ImU32 color)
	{
		draw->PathLineTo(center);
		draw->PathArcTo(center, radius - 1, from, to, 12);
		draw->PathFillConvex(color);
	};
	if (look.isAway)
		ui.dashes({x, y, kDiskWidth, kDiskWidth}, radius, line);
	else
	{
		shine(-0.77f, -0.2f, Rgb(0xf4d9e4));
		shine(kPi - 0.77f, kPi - 0.2f, Rgb(0xcfe6df));
		draw->AddCircle(center, radius, line, 64, 1);
	}
	draw->AddCircleFilled(center, 12, look.isAway ? kFadedPaper : kPaper, 32);
	draw->AddCircle(center, 12, line, 32);
	draw->AddCircleFilled(center, 5, kCard, 24);
	draw->AddCircle(center, 5, line, 24);
	ui.text(x, y + 11, "CD", Font::Small, look.isAway ? kFaded : kQuiet, kDiskWidth, Align::Center);
	DrawLabel(ui, {x + 12, center.y + 12, kDiskWidth - 24, 27}, look);
}

void DrawDisk(Ui &ui, float x, float y, const DiskLook &look)
{
	look.isCd ? DrawCd(ui, x, y, look) : DrawFloppy(ui, x, y, look);
}

/* The disk shows in it */
static void DrawSlot(Ui &ui, const Rect &slot, const DriveLook &look)
{
	ImDrawList *draw = ui.draw();
	draw->AddRectFilled({slot.x, slot.y}, {slot.right(), slot.bottom()}, kSlot, 3);
	draw->AddRect({slot.x, slot.y}, {slot.right(), slot.bottom()}, kSoftLine, 3);
	const float middle = slot.y + slot.h / 2;
	const float edge = look.isCd ? 1 : 2.5f;
	draw->AddRectFilled({slot.x + 8, middle - edge}, {slot.right() - 8, middle + edge}, kOpening, 2);
	if (!look.disk) return;
	const ImVec2 from{slot.x + 12, middle - 4}, to{slot.right() - 12, middle + 4};
	draw->AddRectFilled(from, to, ColorOf(*look.disk), 1.5f);
	draw->AddRect(from, to, kOutline, 1.5f);
}

void DrawDrive(Ui &ui, const Rect &r, const DriveLook &look)
{
	ImDrawList *draw = ui.draw();
	draw->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, kDriveCase, 10);
	draw->AddRect({r.x, r.y}, {r.right(), r.bottom()}, look.isOffered ? kAction : kSoftLine, 10, 0, look.isOffered ? 2.0f : 1.0f);
	const float left = r.x + 12, width = r.w - 24;
	const float size = look.isCd ? 0 : ui.text(left, r.y + 8, FloppySizeText(look.largestKB), Font::Small, kQuiet, width, Align::Right);
	ui.text(left, r.y + 8, look.name, Font::Body, kInk, width - size - 4);
	DrawSlot(ui, {left, r.y + 33, width, 16}, look);
	if (!look.disk) return (void)ui.text(left, r.y + 56, "Empty", Font::Body, kQuiet, width);
	draw->AddCircleFilled({left + 4, r.y + 65}, 3.8f, kLed, 16);
	ui.text(left + 14, r.y + 56, look.disk->label, Font::Body, kInk, width - 14);
}

void DrawRefusal(Ui &ui, float x, float y)
{
	const ImVec2 center{x + kDiskWidth - 5, y + 5};
	ui.draw()->AddCircleFilled(center, 10, kRefusal, 24);
	ui.draw()->AddCircle(center, 10, kCard, 24, 1.5f);
	ui.draw()->AddLine({center.x - 5, center.y}, {center.x + 5, center.y}, kWhite, 2.6f);
}
} // namespace desk
