/*
	The sums of the bytes in each of the ROM's chips.

	A II has four 8-bit chips, side by side, and its ROM starts with a checksum of
	its words, and has the sum of each chip at $30.  Apple's MacTest Pro checks
	them all.  When each chip keeps its sum, all the checksums stay right, and the
	first one stays what programs know the ROM by.
*/
#pragma once

#include <array>
#include <cstdint>
#include <span>

using RomSums = std::array<uint32_t, 4>;

RomSums SumRomChips(std::span<const uint8_t> rom);

/* Give the ROM these sums again, by changing bytes that nothing uses.
   False if there are too few of them. */
bool RestoreRomSums(std::span<uint8_t> rom, const RomSums &wanted, uint32_t spareAt,
					uint32_t spareSize);
