/*
	disk_pictures.h — the floppies, the CDs and the drives of the box of disks
*/

#pragma once

#include "platform/desk_ui.h"

#include <cstdint>
#include <string>

namespace desk
{
inline constexpr float kDiskWidth = 84, kDiskHeight = 86;
inline constexpr float kDriveWidth = 184, kDriveHeight = 80;

struct DiskLook
{
	std::string label;
	uint32_t sizeKB = 0;
	bool isCd = false;
	bool isAway = false; // in a drive: only its place is shown
};
// With its top left corner at x, y
void DrawDisk(Ui &ui, float x, float y, const DiskLook &look);

struct DriveLook
{
	std::string name;
	uint32_t largestKB = 0;
	bool isCd = false;
	const DiskLook *disk = nullptr; // in it
	bool isOffered = false;			// for the chosen disk
};
// The rect can be higher than a drive, for what is below
void DrawDrive(Ui &ui, const Rect &rect, const DriveLook &look);

// "No drive reads it", on the corner of the disk at x, y
void DrawRefusal(Ui &ui, float x, float y);
} // namespace desk
