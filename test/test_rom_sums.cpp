#include <doctest/doctest.h>

#include "devices/rom_sums.h"

#include <vector>

TEST_CASE("ROM sums: a patched ROM gets the sum of each chip back")
{
	std::vector<uint8_t> rom(0x1000);
	for (size_t i = 0; i < rom.size(); ++i)
		rom[i] = static_cast<uint8_t>(i * 7 + i / 256);
	const RomSums sums = SumRomChips(rom);

	/* Up in some chips, down in others */
	for (size_t i = 0x100; i < 0x140; ++i)
		rom[i] = (i & 1) ? 0xFF : 0;
	const std::vector<uint8_t> patched = rom;
	CHECK(SumRomChips(rom) != sums);

	CHECK(RestoreRomSums(rom, sums, 0x201, 0x300));
	CHECK(SumRomChips(rom) == sums);
	for (size_t i = 0; i < rom.size(); ++i)
		if (i < 0x201 || i >= 0x501) REQUIRE(rom[i] == patched[i]);
}

TEST_CASE("ROM sums: too little room")
{
	std::vector<uint8_t> rom(0x100, 0x80);
	RomSums sums = SumRomChips(rom);
	sums[2] += 1000;
	CHECK_FALSE(RestoreRomSums(rom, sums, 0x40, 16));
}
