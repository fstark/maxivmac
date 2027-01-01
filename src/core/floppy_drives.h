/*
	floppy_drives.h — the floppy drives that each Mac had, and what they can read
*/

#pragma once

#include "core/machine_config.h"

#include <cstdint>
#include <string>
#include <vector>

struct FloppyDrive
{
	std::string name; // for the user, such as "Internal"
	uint32_t largestKB;
};

// What Apple made: 400, 720, 800 and 1440
bool IsFloppySize(uint32_t kilobytes);
// "800K", as on the label of a floppy, or "1.4 MB"
std::string FloppySizeText(uint32_t kilobytes);

// As the Mac numbers them, from drive 1: those inside, then the external one.  Without a count,
// those that it was sold with.  There can be more than it could have.
std::vector<FloppyDrive> FloppyDrivesOf(MacModel model, uint32_t count = 0);
