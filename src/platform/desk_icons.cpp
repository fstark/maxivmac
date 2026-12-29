/*
	desk_icons.cpp
*/

#include "platform/desk_icons.h"
#include "platform/desk_ui.h"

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
} // namespace desk
