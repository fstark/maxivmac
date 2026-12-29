/*
	desk_icons.cpp
*/

#include "platform/desk_icons.h"

#include <cmath>
#include <numbers>

namespace desk
{
static constexpr float kStroke = 1.6f;
static constexpr ImU32 kUnused = kCase;

/* Three computers on one cable */
void DrawNetworkIcon(ImDrawList *draw, float x, float y, bool isOn)
{
	const auto computer = [&](float left, float top)
	{
		const ImVec2 from{x + left, y + top}, to{x + left + 13, y + top + 11};
		draw->AddRectFilled(from, to, isOn ? Rgb(0x8fb3da) : kUnused, 2);
		draw->AddRect(from, to, kInk, 2, 0, kStroke);
	};
	const float middle = y + 18;
	draw->AddLine({x + 8, middle}, {x + 28, middle}, kInk, kStroke);
	draw->AddLine({x + 18, y + 13}, {x + 18, middle}, kInk, kStroke);
	draw->AddLine({x + 8, middle}, {x + 8, y + 23}, kInk, kStroke);
	draw->AddLine({x + 28, middle}, {x + 28, y + 23}, kInk, kStroke);
	computer(11.5f, 3);
	computer(1.5f, 22);
	computer(21.5f, 22);
}

void DrawFolderIcon(ImDrawList *draw, float x, float y, bool isUsed)
{
	const ImVec2 outline[] = {{x + 2, y + 31}, {x + 2, y + 7},	 {x + 4, y + 5},   {x + 14, y + 5}, {x + 17, y + 9},
							  {x + 32, y + 9}, {x + 34, y + 11}, {x + 34, y + 31}};
	constexpr int kPoints = sizeof(outline) / sizeof(outline[0]);
	const ImU32 color = isUsed ? Rgb(0x8fb3da) : kUnused;
	draw->AddRectFilled({x + 2, y + 5}, {x + 16, y + 14}, color, 2);
	draw->AddRectFilled({x + 2, y + 9}, {x + 34, y + 31}, color, 2);
	draw->AddPolyline(outline, kPoints, kInk, ImDrawFlags_Closed, kStroke);
	draw->AddLine({x + 2, y + 14}, {x + 34, y + 14}, kInk, kStroke);
}

void DrawSpeedIcon(ImDrawList *draw, float x, float y, float part)
{
	constexpr float kPi = std::numbers::pi_v<float>, kRadius = 16;
	const ImVec2 center{x + 18, y + 25};
	const auto at = [&](float where, float radius)
	{
		const float angle = kPi * (1 + where);
		return ImVec2{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
	};
	draw->PathArcTo(center, kRadius, kPi, 2 * kPi, 24);
	draw->PathLineTo({center.x + kRadius, center.y + 5});
	draw->PathLineTo({center.x - kRadius, center.y + 5});
	draw->PathFillConvex(kWhite);
	draw->PathArcTo(center, kRadius, kPi, 2 * kPi, 24);
	draw->PathLineTo({center.x + kRadius, center.y + 5});
	draw->PathLineTo({center.x - kRadius, center.y + 5});
	draw->PathStroke(kInk, ImDrawFlags_Closed, kStroke);
	for (const float mark : {0.14f, 0.38f, 0.62f, 0.86f})
		draw->AddLine(at(mark, 11), at(mark, 13.5f), kInk, 1.2f);
	draw->AddLine(center, at(0.1f + 0.8f * part, 11.5f), Rgb(0xc8402f), 2.2f);
	draw->AddCircleFilled(center, 2.8f, kInk);
}

/* 28 × 28 */
void DrawFloppyIcon(ImDrawList *draw, float x, float y)
{
	const ImVec2 outline[] = {{x + 1, y + 1}, {x + 23, y + 1}, {x + 27, y + 5}, {x + 27, y + 27}, {x + 1, y + 27}};
	constexpr int kPoints = sizeof(outline) / sizeof(outline[0]);
	draw->AddConvexPolyFilled(outline, kPoints, Rgb(0x6f8fb8));
	draw->AddRectFilled({x + 7, y + 1}, {x + 20, y + 10}, kCaseLow);
	draw->AddRect({x + 7, y + 1}, {x + 20, y + 10}, kInk, 0, 0, 1.2f);
	draw->AddRectFilled({x + 15, y + 3}, {x + 18, y + 8}, kInk);
	draw->AddRectFilled({x + 5, y + 14}, {x + 23, y + 27}, kWhite);
	draw->AddRect({x + 5, y + 14}, {x + 23, y + 27}, kInk, 0, 0, 1.2f);
	draw->AddLine({x + 8, y + 18.5f}, {x + 20, y + 18.5f}, kCaseLine);
	draw->AddLine({x + 8, y + 22.5f}, {x + 20, y + 22.5f}, kCaseLine);
	draw->AddPolyline(outline, kPoints, kInk, ImDrawFlags_Closed, kStroke);
}

/* 28 × 28: the box of a disk of the time */
void DrawHardDiskIcon(ImDrawList *draw, float x, float y)
{
	draw->AddRectFilled({x + 4, y + 21}, {x + 24, y + 24}, kInk);
	draw->AddRectFilled({x, y + 6}, {x + 28, y + 22}, Rgb(0xf4f1e8), 2.5f);
	draw->AddRectFilled({x + 1, y + 15}, {x + 27, y + 21}, kCaseLow);
	draw->AddRect({x, y + 6}, {x + 28, y + 22}, kInk, 2.5f, 0, kStroke);
	draw->AddLine({x, y + 15}, {x + 28, y + 15}, kInk, 1.2f);
	draw->AddRectFilled({x + 4, y + 9.5f}, {x + 16, y + 11.5f}, kSlot);
	draw->AddCircleFilled({x + 23.5f, y + 10.5f}, 1.6f, kLed);
}

void DrawKeepBadge(Ui &ui, float x, float y, bool keepsChanges, bool isOver)
{
	ImDrawList *draw = ui.draw();
	const ImVec2 from{x, y}, to{x + kBadgeWidth, y + kBadgeHeight};
	const ImU32 line = keepsChanges ? Rgb(0x3f7a45) : Rgb(0xa8651a);
	draw->AddRectFilled(from, to, keepsChanges ? Rgb(0xd6e8d2) : Rgb(0xf8d99a), kBadgeHeight / 2);
	draw->AddRect(from, to, isOver ? kRing : line, kBadgeHeight / 2, 0, isOver ? 2.0f : 1.2f);
	const ImVec2 center{x + 12, y + kBadgeHeight / 2};
	if (keepsChanges)
	{
		/* An arrow down to a line */
		draw->AddLine({center.x, center.y - 4.5f}, {center.x, center.y + 1}, line, 1.6f);
		draw->AddTriangleFilled({center.x - 3.2f, center.y - 0.8f}, {center.x + 3.2f, center.y - 0.8f}, {center.x, center.y + 2.6f}, line);
		draw->AddLine({center.x - 4, center.y + 4.4f}, {center.x + 4, center.y + 4.4f}, line, 1.6f);
	}
	else
	{
		/* An arrow that goes back to where it began */
		constexpr float kRadius = 4, kFrom = -2.3f, kTo = 2.6f;
		draw->PathArcTo(center, kRadius, kFrom, kTo, 16);
		draw->PathStroke(line, 0, 1.6f);
		const ImVec2 end{center.x + std::cos(kFrom) * kRadius, center.y + std::sin(kFrom) * kRadius};
		draw->AddTriangleFilled({end.x - 3, end.y + 2.8f}, {end.x + 2.4f, end.y + 2}, {end.x - 1.4f, end.y - 2.6f}, line);
	}
	const char *const word = keepsChanges ? "Saves" : "Forgets";
	ui.text(x + 21, y + (kBadgeHeight - ui.lineHeight(Font::Small)) / 2, word, Font::Small, kInk);
}
} // namespace desk
