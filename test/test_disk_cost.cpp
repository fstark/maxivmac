/*
	test_disk_cost — the time that a disk read or write takes (--disk-cost)
*/

#include <doctest/doctest.h>
#include "devices/disk_cost.h"

TEST_CASE("ParseDiskCost")
{
	const auto c = ParseDiskCost("5ms,250");
	REQUIRE(c);
	CHECK(c->latencyMs == 5);
	CHECK(c->kbPerSecond == 250);
	CHECK(FormatDiskCost(*c) == "5ms,250");
	CHECK(FormatDiskCost(*ParseDiskCost("2.5ms,0")) == "2.5ms,0");
	CHECK(ParseDiskCost("off")->isFree());
	CHECK(FormatDiskCost(*ParseDiskCost("0ms,0")) == "off");
	for (const char *bad : {"", "5", "5ms", "5ms,", "ms,250", "5,250", "5ms,250k", "-5ms,250",
							"5ms,-1", "5s,250", "1.2.3ms,4", ".ms,4", "5ms, 250", "nanms,1"})
		CHECK_MESSAGE(!ParseDiskCost(bad), bad);
}

// A 1 MHz machine that runs nothing but the driver
struct Machine
{
	DiskClock clock{.now = 0, .perSecond = 1'000'000, .perCpuCycle = 1};
	static constexpr uint32_t kLoop = 190;

	// Runs a request, and returns its time.  With interrupts = 1 they take as long
	// as the driver itself.
	uint64_t run(DiskWait &w, uint32_t request, uint32_t bytes, uint32_t interrupts = 0)
	{
		const uint64_t start = clock.now;
		while (const uint32_t step = w.poll(request, bytes, clock))
			clock.now += (step + kLoop) * (1 + interrupts);
		return clock.now - start;
	}
};

TEST_CASE("DiskWait: latency, then time per KB")
{
	Machine m;
	DiskWait w;
	CHECK(m.run(w, 0x1000, 1024) == 0); // free by default

	w.setCost({.latencyMs = 5, .kbPerSecond = 0});
	CHECK(m.run(w, 0x1000, 1 << 20) == doctest::Approx(5'000).epsilon(0.15));
	w.setCost({.latencyMs = 0, .kbPerSecond = 100});
	CHECK(m.run(w, 0x1000, 102'400) == doctest::Approx(1'000'000).epsilon(0.001));
	w.setCost({.latencyMs = 100, .kbPerSecond = 100});
	CHECK(m.run(w, 0x1000, 10'240) == doctest::Approx(200'000).epsilon(0.01));
}

TEST_CASE("DiskWait: interrupts lengthen the transfer, not the latency")
{
	Machine m;
	DiskWait w;
	w.setCost({.latencyMs = 100, .kbPerSecond = 0});
	CHECK(m.run(w, 0x1000, 10'240, 1) == doctest::Approx(100'000).epsilon(0.02));
	w.setCost({.latencyMs = 0, .kbPerSecond = 100});
	CHECK(m.run(w, 0x1000, 10'240, 1) == doctest::Approx(200'000).epsilon(0.02));
}

TEST_CASE("DiskWait: an abandoned request doesn't change the next one")
{
	Machine m;
	DiskWait w;
	w.setCost({.latencyMs = 100, .kbPerSecond = 0});
	CHECK(w.poll(0x1000, 512, m.clock) > 0);
	SUBCASE("other request") { CHECK(m.run(w, 0x2000, 512) == doctest::Approx(100'000).epsilon(0.02)); }
	SUBCASE("same request after a restart")
	{
		m.clock.now += 90'000;
		w.reset();
		CHECK(m.run(w, 0x1000, 512) == doctest::Approx(100'000).epsilon(0.02));
	}
	SUBCASE("turned off during the wait")
	{
		w.setCost({});
		CHECK(w.poll(0x1000, 512, m.clock) == 0);
	}
}
