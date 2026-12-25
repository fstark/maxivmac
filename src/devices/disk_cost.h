/*
	disk_cost.h — how long a disk read or write takes (--disk-cost)

	The Sony driver is replaced by one that copies the data at once.  With a cost,
	it first asks the host again and again whether the wait is over.  The guest
	keeps running meanwhile, so its interrupts are served as on a real Mac.
*/
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

struct DiskCost
{
	double latencyMs = 0;	// elapsed time before each read or write
	double kbPerSecond = 0; // then the CPU moves the bytes at this rate; 0: at once

	bool isFree() const { return latencyMs == 0 && kbPerSecond == 0; }
};

// "5ms,250" (5 ms, then 250 KB/s) or "off"
std::optional<DiskCost> ParseDiskCost(std::string_view text);
std::string FormatDiskCost(const DiskCost &cost);

// The machine's clock, in the units of ICTScheduler::getCurrent()
struct DiskClock
{
	uint64_t now = 0;
	uint64_t perSecond = 0;
	uint32_t perCpuCycle = 0;
};

class DiskWait
{
public:
	void setCost(const DiskCost &cost) { cost_ = cost; }
	const DiskCost &cost() const { return cost_; }

	// Forget the wait in progress, when the machine restarts
	void reset() { request_ = 0; }

	// The driver asks about a request (the address of its parameter block) of this
	// many bytes.  Returns the time to let pass before it asks again, or 0 if the
	// wait is over.
	uint32_t poll(uint32_t request, uint32_t bytes, const DiskClock &clock);

private:
	DiskCost cost_;
	uint32_t request_ = 0; // 0: not waiting
	uint64_t latencyEnd_ = 0;
	int64_t transferLeft_ = 0;
};
