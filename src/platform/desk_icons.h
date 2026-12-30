/*
	desk_icons.h — small drawings, outlined like the pictures of the Macs
*/

#pragma once

#include "platform/desk_ui.h"

#include <imgui.h>

namespace desk
{
inline constexpr float kIconSize = 36;

// With their top left corner at x, y
void DrawNetworkIcon(ImDrawList *draw, float x, float y, bool isOn);
void DrawFolderIcon(ImDrawList *draw, float x, float y, bool isUsed);
// "part" is where the needle is, from 0 to 1
void DrawSpeedIcon(ImDrawList *draw, float x, float y, float part);
// Lying down, with its two ends
void DrawBatteryIcon(ImDrawList *draw, float x, float y, bool isUsed);
void DrawFloppyIcon(ImDrawList *draw, float x, float y, bool isFat);
void DrawHardDiskIcon(ImDrawList *draw, float x, float y);
void DrawDiscIcon(ImDrawList *draw, float x, float y);

// The three dots of a color screen, or three grays.  x, y is their center.
void DrawScreenDots(ImDrawList *draw, float x, float y, bool isGray);

/* If what the Mac writes to a disk is still there the next time */
inline constexpr float kBadgeWidth = 66, kBadgeHeight = 17;
void DrawKeepBadge(Ui &ui, float x, float y, bool keepsChanges, bool isOver = false);
} // namespace desk
