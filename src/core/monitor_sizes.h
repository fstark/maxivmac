/*
	monitor_sizes.h — the sizes that a Multiple Scan monitor offers to a Mac II
*/

#pragma once

#include "core/machine_config.h"

#include <cstdint>
#include <vector>

struct MonitorSize
{
	uint16_t width, height;
};

struct OfferedSize
{
	uint32_t id; // of the display mode, for the Mac
	uint16_t width, height;
};

// Apple's sizes, then the one of the host's screen and its half (0 × 0: unknown).  Those that the
// video memory can't show even in black and white are left out.
std::vector<OfferedSize> MultipleScanSizes(MacModel model, MonitorSize host, uint32_t videoMemory);
