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

void DrawBatteryIcon(ImDrawList *draw, float x, float y, bool isUsed)
{
	const ImVec2 from{x + 1, y + 9}, to{x + 31, y + 28};
	draw->AddRectFilled({to.x, y + 14.5f}, {x + 35, y + 22.5f}, kInk, 1.5f, ImDrawFlags_RoundCornersRight);
	draw->AddRectFilled(from, to, isUsed ? Rgb(0x8fb3da) : kUnused, 3);
	draw->AddRectFilled({x + 22, from.y}, to, kWhite, 3, ImDrawFlags_RoundCornersRight);
	draw->AddLine({x + 22, from.y}, {x + 22, to.y}, kInk, 1.2f);
	draw->AddRect(from, to, kInk, 3, 0, kStroke);
	const float middle = (from.y + to.y) / 2;
	draw->AddLine({x + 6, middle}, {x + 12, middle}, kInk, kStroke);
	draw->AddLine({x + 24, middle}, {x + 29, middle}, kInk, kStroke);
	draw->AddLine({x + 26.5f, middle - 2.5f}, {x + 26.5f, middle + 2.5f}, kInk, kStroke);
}

/* 28 × 28.  A fat one, with far more in it than a real floppy, has sides that bulge: 36 × 28. */
void DrawFloppyIcon(ImDrawList *draw, float x, float y, bool isFat)
{
	const float bulge = isFat ? 5.5f : 0, left = x + 1, right = x + 27, top = y + 1, bottom = y + 27;
	const auto outline = [&]
	{
		draw->PathLineTo({left, top});
		draw->PathLineTo({right - 4, top});
		draw->PathLineTo({right, top + 4});
		draw->PathBezierCubicCurveTo({right + bulge, top + 9}, {right + bulge, bottom - 5}, {right, bottom}, 16);
		draw->PathLineTo({left, bottom});
		draw->PathBezierCubicCurveTo({left - bulge, bottom - 5}, {left - bulge, top + 5}, {left, top}, 16);
	};
	/* The label bulges with it */
	const auto label = [&]
	{
		const float swell = bulge * 0.7f;
		draw->PathLineTo({x + 5, y + 14});
		draw->PathLineTo({x + 23, y + 14});
		draw->PathBezierCubicCurveTo({x + 23 + swell, y + 18}, {x + 23 + swell, y + 23}, {x + 23, bottom}, 12);
		draw->PathLineTo({x + 5, bottom});
		draw->PathBezierCubicCurveTo({x + 5 - swell, y + 23}, {x + 5 - swell, y + 18}, {x + 5, y + 14}, 12);
	};
	outline();
	draw->PathFillConvex(Rgb(0x6f8fb8));
	draw->AddRectFilled({x + 7, top}, {x + 20, y + 10}, kCaseLow);
	draw->AddRect({x + 7, top}, {x + 20, y + 10}, kInk, 0, 0, 1.2f);
	draw->AddRectFilled({x + 15, y + 3}, {x + 18, y + 8}, kInk);
	label();
	draw->PathFillConvex(kWhite);
	label();
	draw->PathStroke(kInk, ImDrawFlags_Closed, 1.2f);
	draw->AddLine({x + 8, y + 18.5f}, {x + 20, y + 18.5f}, kCaseLine);
	draw->AddLine({x + 8, y + 22.5f}, {x + 20, y + 22.5f}, kCaseLine);
	outline();
	draw->PathStroke(kInk, ImDrawFlags_Closed, kStroke);
}

/* 28 × 28: open, with its platter, and the arm with the head */
void DrawHardDiskIcon(ImDrawList *draw, float x, float y)
{
	const ImVec2 from{x + 1.5f, y + 0.5f}, to{x + 26.5f, y + 27.5f}, platter{x + 13, y + 12}, pivot{x + 21.5f, y + 22.5f},
		head{x + 11, y + 16.5f};
	draw->AddRectFilled(from, to, Rgb(0xa9b3bd), 3);
	draw->AddRect(from, to, kInk, 3, 0, kStroke);
	draw->AddCircleFilled(platter, 9.5f, Rgb(0xf7f7f4), 32);
	draw->AddCircle(platter, 6.3f, Rgb(0xc9ced3), 32, 1);
	draw->AddCircle(platter, 9.5f, kInk, 32, 1.3f);
	draw->AddCircleFilled(platter, 2.2f, kInk);
	draw->AddLine(pivot, head, kInk, 2.2f);
	draw->AddCircleFilled(head, 1.7f, kInk);
	draw->AddCircleFilled(pivot, 3.2f, Rgb(0xf7f7f4));
	draw->AddCircle(pivot, 3.2f, kInk, 0, 1.4f);
}

/* 28 × 28: with the light on two sides */
void DrawDiscIcon(ImDrawList *draw, float x, float y)
{
	const ImVec2 center{x + 14, y + 14};
	constexpr float kRadius = 13, kPi = 3.14159265f;
	draw->AddCircleFilled(center, kRadius, Rgb(0xe9ecef), 40);
	const auto shine = [&](float from, float to, ImU32 color)
	{
		for (const float side : {0.0f, kPi})
		{
			draw->PathLineTo(center);
			draw->PathArcTo(center, kRadius - 0.5f, side + from, side + to, 10);
			draw->PathFillConvex(color);
		}
	};
	shine(-1.15f, -0.85f, Rgb(0xb9d9f2));
	shine(-0.85f, -0.55f, Rgb(0xc9ecc9));
	shine(-0.55f, -0.25f, Rgb(0xf6d3dc));
	draw->AddCircle(center, kRadius, kInk, 40, kStroke);
	draw->AddCircleFilled(center, 4.6f, Rgb(0xf7f7f4), 24);
	draw->AddCircle(center, 4.6f, Rgb(0x9aa0a6), 24, 1);
	draw->AddCircleFilled(center, 2.2f, kInk);
}

void DrawScreenDots(ImDrawList *draw, float x, float y, bool isGray)
{
	static constexpr float kRadius = 3.2f;
	draw->AddCircleFilled({x, y - 3.6f}, kRadius, isGray ? Rgb(0x6a6a6a) : Rgb(0xc9776c));
	draw->AddCircleFilled({x - 4.1f, y + 3.4f}, kRadius, isGray ? Rgb(0x9a9a9a) : Rgb(0x86a878));
	draw->AddCircleFilled({x + 4.1f, y + 3.4f}, kRadius, isGray ? Rgb(0xc4c4c4) : Rgb(0x7691bd));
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
