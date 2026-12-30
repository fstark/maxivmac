/*
	gray.h — what a gray monitor shows
*/

#pragma once

#include <cstdint>

// How bright a color is, from 0 to 255.  The ratio is Apple's, for a card that turns colors into
// grays: *Designing Cards and Drivers for the Macintosh Family*, 3rd edition, page 572.
constexpr uint8_t GrayOf(uint8_t red, uint8_t green, uint8_t blue)
{
	return static_cast<uint8_t>((30 * red + 59 * green + 11 * blue + 50) / 100);
}
