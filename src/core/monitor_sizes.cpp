/*
	monitor_sizes.cpp — the sizes that a Multiple Scan monitor offers to a Mac II
*/

#include "core/monitor_sizes.h"
#include "core/machine_config.h"

#include <algorithm>
#include <cstdlib>

static bool IsNearly(const OfferedSize &a, const OfferedSize &b)
{
	static constexpr int kTolerance = 8; // pixels
	return std::abs(a.width - b.width) <= kTolerance && std::abs(a.height - b.height) <= kTolerance;
}

std::vector<OfferedSize> MultipleScanSizes(MacModel model, MonitorSize host, uint32_t videoMemory)
{
	std::vector<OfferedSize> sizes = {
		{1, 512, 342}, {2, 512, 384}, {3, 640, 480}, {4, 832, 624}, {5, 1024, 768}, {6, 1152, 870},
	};
	const uint16_t halfWidth = host.width / 2, halfHeight = host.height / 2;
	for (const OfferedSize &size :
		 {OfferedSize{100, host.width, host.height}, OfferedSize{101, halfWidth, halfHeight}})
	{
		const bool isTooSmall = size.width < 512 || size.height < 342;
		const bool isThere = std::ranges::any_of(sizes, [&](const OfferedSize &other)
												 { return IsNearly(size, other); });
		if (!isTooSmall && !isThere) sizes.push_back(size);
	}
	std::erase_if(sizes, [&](const OfferedSize &size)
				  { return !IsDepthThere(model, size.width, size.height, 0, videoMemory); });
	return sizes;
}
