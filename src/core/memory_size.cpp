/*
	memory_size.cpp — how much memory a Mac has, and how its two banks share it
*/

#include "core/memory_size.h"
#include "core/model_defs.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <format>

static constexpr uint32_t kMB = 1024;
static constexpr uint32_t kLeastKB = 128, kMostKB = 1024 * kMB;

static std::optional<uint32_t> ParseNumber(std::string_view digits)
{
	uint32_t number = 0;
	const char *end = digits.data() + digits.size();
	const auto [last, error] = std::from_chars(digits.data(), end, number);
	if (digits.empty() || error != std::errc{} || last != end) return {};
	return number;
}

std::optional<uint32_t> ParseMemorySize(std::string_view text)
{
	if (text.empty()) return {};
	const char unit = text.back();
	text.remove_suffix(1);
	std::optional<uint32_t> kilobytes;
	if (unit == 'K' || unit == 'k')
		kilobytes = ParseNumber(text);
	else if (unit == 'M' || unit == 'm')
	{
		const size_t dot = text.find('.');
		const auto whole = ParseNumber(text.substr(0, dot));
		std::string thousandths = dot == text.npos ? "0" : std::string(text.substr(dot + 1));
		if (!whole || *whole > kMostKB / kMB || thousandths.empty() || thousandths.size() > 3) return {};
		thousandths.resize(3, '0');
		const auto part = ParseNumber(thousandths);
		if (!part || *part * kMB % 1000 != 0) return {};
		kilobytes = *whole * kMB + *part * kMB / 1000;
	}
	return kilobytes && *kilobytes >= kLeastKB && *kilobytes <= kMostKB ? kilobytes : std::nullopt;
}

std::string MemorySizeText(uint32_t kilobytes)
{
	const std::string inMB = std::format("{:g}M", static_cast<double>(kilobytes) / kMB);
	return kilobytes >= kMB && ParseMemorySize(inMB) == kilobytes ? inMB : std::to_string(kilobytes) + "K";
}

/* 2 MB on the board, and two equal modules of 1, 2 or 4 MB */
static void SetMemoryOfLC(MachineConfig &config, uint32_t kilobytes)
{
	constexpr uint32_t kOnBoard = 2 * kMB, kMostInModules = 8 * kMB;
	const uint32_t modules = std::bit_floor(std::min(kilobytes - std::min(kilobytes, kOnBoard), kMostInModules));
	config.ramASize = modules >= 2 * kMB ? modules * 1024 : 0;
	config.ramBSize = kOnBoard * 1024;
}

/* 2 MB on the board, and one card of 2, 4 or 6 MB */
static void SetMemoryOfPowerBook(MachineConfig &config, uint32_t kilobytes)
{
	constexpr uint32_t kOnBoard = 2 * kMB, kMost = 8 * kMB;
	const uint32_t total = std::clamp(kilobytes, kOnBoard, kMost) / kOnBoard * kOnBoard;
	config.ramASize = kOnBoard * 1024;
	config.ramBSize = (total - kOnBoard) * 1024;
}

void SetMemory(MachineConfig &config, uint32_t kilobytes)
{
	if (config.model == MacModel::LC) return SetMemoryOfLC(config, kilobytes);
	if (config.model == MacModel::PB100) return SetMemoryOfPowerBook(config, kilobytes);

	/* Address lines choose the chip, so a bank is a power of two.  What is left over is lost. */
	const bool hasTwoEqualBanks = ModelDefFor(config.model)->ramBSize > 0 && std::has_single_bit(kilobytes);
	const uint32_t large = hasTwoEqualBanks ? kilobytes / 2 : std::bit_floor(kilobytes);
	const uint32_t small = std::bit_floor(kilobytes - large);
	config.ramASize = large * 1024;
	config.ramBSize = small >= kLeastKB ? small * 1024 : 0;
}

std::span<const uint32_t> VideoMemorySizes(MacModel model)
{
	static constexpr std::array<uint32_t, 4> kCard = {512, 1 * kMB, 2 * kMB, 4 * kMB};
	static constexpr std::array<uint32_t, 2> kLC = {256, 512};
	static_assert(kCard.back() * 1024 == kMaxCardMemory);
	switch (model)
	{
		case MacModel::II:
		case MacModel::IIFDHD:
		case MacModel::IIx:
		case MacModel::IIcx: return kCard;
		case MacModel::LC: return kLC;
		default: return {};
	}
}

uint32_t StandardVideoMemory(MacModel model)
{
	return VideoMemorySizes(model).empty() ? 0 : ModelDefFor(model)->vidMemSize / 1024;
}

std::string VideoMemoryProblem(MacModel model, uint32_t kilobytes)
{
	const std::span<const uint32_t> sizes = VideoMemorySizes(model);
	if (kilobytes == 0 || std::ranges::find(sizes, kilobytes) != sizes.end()) return {};
	const std::string mac = "a " + std::string(ModelDefFor(model)->name);
	if (sizes.empty()) return mac + " has its own screen, so its video memory can't be chosen";
	std::string choices;
	for (const uint32_t size : sizes)
		choices += (choices.empty() ? "" : size == sizes.back() ? " or " : ", ") + MemorySizeText(size);
	return mac + " can't have " + MemorySizeText(kilobytes) + " of video memory: use " + choices;
}

uint32_t CompactRamOffset(const MachineConfig &config, uint32_t address)
{
	address &= 0x3FFFFF;
	const uint32_t a = config.ramASize, b = config.ramBSize;
	return b && (address & a) ? a + (address & (b - 1)) : address & (a - 1);
}
