/*
	test_screen_convert.cpp — the pixels of the Mac, as the window shows them
*/

#include "core/machine_config.h"
#include "platform/display_state.h"
#include "platform/screen_convert.h"
#include <doctest/doctest.h>
#include <vector>

/* For BuildPalette, in the same file.  Not tested here. */
DisplayState &GetDisplayState()
{
	static DisplayState s_display;
	return s_display;
}

/* The last pixel of each line is set, and nothing else: a line that starts too early or too late moves it */
static void CheckLastPixels(int width, int depth)
{
	constexpr int kHeight = 5;
	const uint32_t rowBytes = ScreenRowBytes(width, depth);
	const int bits = 1 << depth;
	std::vector<uint8_t> screen(rowBytes * kHeight);
	for (int y = 0; y < kHeight; y++)
	{
		const int bit = (width - 1) * bits;
		for (int b = bit; b < bit + bits; b++)
			screen[y * rowBytes + b / 8] |= 0x80 >> (b % 8);
	}
	std::vector<uint32_t> palette(256, 1);
	palette[(1 << bits) - 1] = 2;
	std::vector<uint32_t> shown(width * kHeight + 1, 99);
	ConvertScreen(screen.data(), shown.data(), palette.data(), depth, width, kHeight);
	bool isRight = shown.back() == 99; // nothing written past the end
	for (int at = 0; at < width * kHeight; at++)
		isRight = isRight && shown[at] == (at % width == width - 1 ? 2u : 1u);
	CAPTURE(width);
	CAPTURE(depth);
	CHECK(isRight);
}

TEST_CASE("ConvertScreen: lines stay straight at any width")
{
	for (const int width : {512, 640, 736, 756, 1366, 1504, 1511, 1512})
		for (int depth = 0; depth <= 3; depth++)
			CheckLastPixels(width, depth);
}
