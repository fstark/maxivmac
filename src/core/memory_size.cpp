/*
	memory_size.cpp — how much memory a Mac has, and how its two banks share it
*/

#include "core/memory_size.h"
#include "core/config_loader.h"
#include "core/model_defs.h"
#include <bit>
#include <cassert>
#include <charconv>
#include <format>

static constexpr uint32_t kMB = 1024;
static constexpr uint32_t kMostKB = 1024 * kMB;

/* Two 1 MB SIMMs in a bank, and two of 256 KB in the other */
static constexpr uint32_t kUnequal = 2560, kUnequalLarge = 2048;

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
	return kilobytes && *kilobytes > 0 && *kilobytes <= kMostKB ? kilobytes : std::nullopt;
}

std::string MemorySizeText(uint32_t kilobytes)
{
	const std::string inMB = std::format("{:g}M", static_cast<double>(kilobytes) / kMB);
	return kilobytes >= kMB && ParseMemorySize(inMB) == kilobytes ? inMB : std::to_string(kilobytes) + "K";
}

static bool HasTwoEqualBanks(MacModel model)
{
	return ModelDefFor(model)->ramBSize > 0;
}

std::string MemoryProblem(MacModel model, uint32_t kilobytes)
{
	const char *choices = "1M, 2M, 2.5M or 4M";
	if (!HasTwoEqualBanks(model))
	{
		/* Address lines choose the chip: only a power of two has no holes */
		if (kilobytes == kUnequal || (std::has_single_bit(kilobytes) && kilobytes >= 128)) return {};
	}
	else
	{
		/* Its VIA selects banks of 1, 4, 16 or 64 MB.  With others, it only sees a part.  The
		   first ROM of the II stops at 4. */
		const bool isFirst = model == MacModel::II;
		if (kilobytes == 2 * kMB || kilobytes == 8 * kMB) return {};
		if (!isFirst && (kilobytes == 32 * kMB || kilobytes == 128 * kMB)) return {};
		choices = isFirst ? "2M or 8M" : "2M, 8M, 32M or 128M";
	}
	return std::format("a {} can't have {} of memory: use {}", ModelToString(model), MemorySizeText(kilobytes), choices);
}

void SetMemory(MachineConfig &config, uint32_t kilobytes)
{
	assert(MemoryProblem(config.model, kilobytes).empty());
	const uint32_t large = HasTwoEqualBanks(config.model) ? kilobytes / 2
						   : kilobytes == kUnequal		  ? kUnequalLarge
														  : kilobytes;
	config.ramASize = large * 1024;
	config.ramBSize = (kilobytes - large) * 1024;
}
