#include "devices/rom_sums.h"

#include <algorithm>

RomSums SumRomChips(std::span<const uint8_t> rom)
{
	RomSums sums{};
	for (size_t i = 0; i < rom.size(); ++i)
		sums[i % 4] += rom[i];
	return sums;
}

bool RestoreRomSums(std::span<uint8_t> rom, const RomSums &wanted, uint32_t spareAt,
					uint32_t spareSize)
{
	const RomSums sums = SumRomChips(rom);
	std::array<int64_t, 4> missing;
	for (int chip = 0; chip < 4; ++chip)
		missing[chip] = int64_t{wanted[chip]} - sums[chip];

	for (uint8_t &byte : rom.subspan(spareAt, spareSize))
	{
		int64_t &left = missing[(&byte - rom.data()) % 4];
		const int64_t old = byte;
		byte = static_cast<uint8_t>(std::clamp<int64_t>(old + left, 0, 0xFF));
		left -= byte - old;
	}
	return std::ranges::all_of(missing, [](int64_t left) { return left == 0; });
}
