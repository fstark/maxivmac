/*
	floppy_drives.cpp

	"Designing Cards and Drivers for the Macintosh Family", pages 16, 267 and 432, for the SE and
	those that came after it.
*/

#include "core/floppy_drives.h"

#include <algorithm>
#include <array>

static constexpr uint32_t kSingleSided = 400, kDoubleSided = 800, kHighDensity = 1440;

bool IsFloppySize(uint32_t kilobytes)
{
	static constexpr std::array<uint32_t, 4> kSizes = {kSingleSided, 720, kDoubleSided, kHighDensity};
	return std::ranges::contains(kSizes, kilobytes);
}

std::string FloppySizeText(uint32_t kilobytes)
{
	return kilobytes == kHighDensity ? "1.4 MB" : std::to_string(kilobytes) + "K";
}

static uint32_t LargestFloppy(MacModel model)
{
	using enum MacModel;
	if (model <= Mac512K) return kSingleSided;
	const bool isDoubleSided = model == Mac512Ke || model == Plus || model == SE || model == II;
	return isDoubleSided ? kDoubleSided : kHighDensity;
}

/* How many fit in the case */
static size_t MostInside(MacModel model)
{
	using enum MacModel;
	if (model == PB100) return 0;
	static constexpr std::array kWithTwo = {SE, SEFDHD, II, IIFDHD, IIx, LC};
	return std::ranges::contains(kWithTwo, model) ? 2 : 1;
}

static bool HasExternalPort(MacModel model)
{
	using enum MacModel;
	static constexpr std::array kWithout = {II, IIFDHD, IIx, LC};
	return !std::ranges::contains(kWithout, model);
}

std::vector<FloppyDrive> FloppyDrivesOf(MacModel model, uint32_t count)
{
	static constexpr std::array kInside = {"Internal", "Second internal"};
	const size_t inside = MostInside(model), all = count == 0 ? 1 : count;
	std::vector<FloppyDrive> drives;
	for (size_t i = 0; i < all; i++)
	{
		const bool isExternal = i == inside && HasExternalPort(model);
		const std::string name = i < inside ? kInside[i] : isExternal ? "External" : "Drive " + std::to_string(i + 1);
		drives.push_back({name, LargestFloppy(model)});
	}
	return drives;
}
