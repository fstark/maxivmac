/*
	disk_cost.cpp — how long a disk read or write takes (--disk-cost)
*/

#include "devices/disk_cost.h"

#include <cstdlib>
#include <format>

// CPU cycles between two questions of the driver: short, so that interrupts are
// not late (65 us on a Plus)
static constexpr uint32_t kStepCycles = 512;
// CPU cycles of the driver's loop itself, on a 68000
static constexpr uint32_t kLoopCycles = 190;

// Take a decimal number from the start of text
static std::optional<double> TakeNumber(std::string_view &text)
{
	const std::string digits(text.substr(0, text.find_first_not_of("0123456789.")));
	char *end = nullptr;
	const double value = std::strtod(digits.c_str(), &end);
	if (digits.empty() || *end != '\0') return std::nullopt;
	text.remove_prefix(digits.size());
	return value;
}

std::optional<DiskCost> ParseDiskCost(std::string_view text)
{
	if (text == "off") return DiskCost{};

	static constexpr std::string_view kSeparator = "ms,";
	const auto latency = TakeNumber(text);
	if (!latency || !text.starts_with(kSeparator)) return std::nullopt;
	text.remove_prefix(kSeparator.size());
	const auto rate = TakeNumber(text);
	if (!rate || !text.empty()) return std::nullopt;
	return DiskCost{*latency, *rate};
}

std::string FormatDiskCost(const DiskCost &cost)
{
	return cost.isFree() ? "off" : std::format("{}ms,{}", cost.latencyMs, cost.kbPerSecond);
}

uint32_t DiskWait::poll(uint32_t request, uint32_t bytes, const DiskClock &clock)
{
	if (cost_.isFree())
	{
		request_ = 0;
		return 0;
	}
	// Another request than the one waiting: that one was abandoned, or it
	// was interrupted and starts again later
	if (request != request_)
	{
		const auto perSecond = static_cast<double>(clock.perSecond);
		request_ = request;
		latencyEnd_ = clock.now + static_cast<uint64_t>(cost_.latencyMs / 1000 * perSecond);
		transferLeft_ = cost_.kbPerSecond > 0
							? static_cast<int64_t>(bytes / 1024.0 / cost_.kbPerSecond * perSecond)
							: 0;
	}
	// The latency is elapsed time.  The transfer is CPU time: what interrupts take
	// is added to it, as the driver asks less often.
	if (clock.now >= latencyEnd_)
	{
		if (transferLeft_ <= 0)
		{
			request_ = 0;
			return 0;
		}
		transferLeft_ -= static_cast<int64_t>(kStepCycles + kLoopCycles) * clock.perCpuCycle;
	}
	return kStepCycles * clock.perCpuCycle;
}
