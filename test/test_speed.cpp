/*
	test_speed.cpp — Unit tests for the speed of the emulated Mac
*/

#include <doctest/doctest.h>
#include "core/speed.h"

TEST_CASE("speed: a multiplier, or max")
{
	CHECK(ParseSpeed("1x", "test") == 1);
	CHECK(ParseSpeed("6x", "test") == 6);
	CHECK(ParseSpeed("16X", "test") == 16);
	CHECK(ParseSpeed("32x", "test") == kHighestSpeed);
	CHECK(ParseSpeed("Max", "test") == kMaxSpeed);
}

TEST_CASE("speed: the old numbers are powers of two")
{
	CHECK(ParseSpeed("0", "test") == 1);
	CHECK(ParseSpeed("1", "test") == 2);
	CHECK(ParseSpeed("4", "test") == 16);
	CHECK(ParseSpeed("5", "test") == 32);
}

TEST_CASE("speed: the rest is refused")
{
	for (const char *text : {"", "x", "0x", "33x", "256x", "99999999999x", "6", "16", "-3", "-1x",
							 "+2x", "1.5x", "2xx", "2 x", " 2x", "abc", "maximum"})
	{
		CAPTURE(text);
		CHECK_FALSE(ParseSpeed(text, "test"));
	}
}

TEST_CASE("speed: a refused one comes with advice")
{
	CHECK(SpeedProblem("16") == "'16' is not a speed: did you mean 16x?");
	CHECK(SpeedProblem("64") == "'64' is not a speed: it is 1x to 32x, or max");
	CHECK(SpeedProblem("abc") == "'abc' is not a speed: it is 1x to 32x, or max");
}

TEST_CASE("speed: names")
{
	CHECK(SpeedName(6) == "6x");
	CHECK(SpeedName(kMaxSpeed) == "Max");
}

TEST_CASE("speed: faster and slower go from preset to preset")
{
	CHECK(FasterSpeed(1) == 2);
	CHECK(FasterSpeed(32) == kMaxSpeed);
	CHECK(FasterSpeed(kMaxSpeed) == kMaxSpeed);
	CHECK(SlowerSpeed(kMaxSpeed) == 32);
	CHECK(SlowerSpeed(2) == 1);
	CHECK(SlowerSpeed(1) == 1);
	// From one that isn't a preset
	CHECK(FasterSpeed(6) == 8);
	CHECK(SlowerSpeed(6) == 4);
}

TEST_CASE("speed: at Max, the timers count one tick per tick")
{
	MaxSpeedTimers timers;
	double counted = 0; // by the Mac's timers, in ticks
	int ticks = 0;
	auto run = [&](double speed)
	{
		const uint32_t slowdown = timers.slowdown();
		counted += speed / slowdown;
		ticks++;
		timers.tickDone(slowdown, speed);
		return speed / slowdown;
	};
	auto settle = [&](double speed) // the first guess may be far off
	{
		for (int i = 0; i < 100; i++)
			run(speed);
		counted = ticks = 0;
	};

	SUBCASE("a fast host")
	{
		settle(300);
		for (int i = 0; i < 600; i++)
			run(300);
	}
	SUBCASE("a host too slow for more than 1x")
	{
		settle(1);
		for (int i = 0; i < 600; i++)
			run(1);
	}
	SUBCASE("a speed that changes all the time")
	{
		for (int i = 0; i < 600; i++)
			run(40 + (i * 37) % 60);
	}
	SUBCASE("a tick cut short by the host doesn't make the next ones jump")
	{
		settle(70);
		run(1);
		for (int i = 0; i < 100; i++)
			CHECK(run(70) < 2.5);
	}
	CHECK(counted == doctest::Approx(ticks).epsilon(0.02));
}
