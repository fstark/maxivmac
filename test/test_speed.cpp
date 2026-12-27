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
