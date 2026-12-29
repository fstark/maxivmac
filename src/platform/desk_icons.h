/*
	desk_icons.h — small drawings, outlined like the pictures of the Macs
*/

#pragma once

#include <imgui.h>

namespace desk
{
inline constexpr float kIconSize = 36;

// With their top left corner at x, y
void DrawNetworkIcon(ImDrawList *draw, float x, float y, bool isOn);
void DrawFolderIcon(ImDrawList *draw, float x, float y, bool isUsed);
// "part" is where the needle is, from 0 to 1
void DrawSpeedIcon(ImDrawList *draw, float x, float y, float part);
} // namespace desk
