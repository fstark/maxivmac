/*
	duration.cpp — Human-readable duration parser
*/

#include "debugger/duration.h"

#include <charconv>
#include <cstdio>

bool ParseDuration(std::string_view text, uint64_t clockHz,
				   uint64_t &outCycles)
{
	if (text.empty()) return false;

	// "off" / "none" → 0 (infinite)
	if (text == "off" || text == "none")
	{
		outCycles = 0;
		return true;
	}

	uint64_t val = 0;
	const char *end = text.data() + text.size();
	const auto [stop, error] = std::from_chars(text.data(), end, val);
	if (error != std::errc{}) return false; // no digits, or too many
	const std::string_view suffix(stop, static_cast<size_t>(end - stop));

	// val × num / den cycles, in two parts so that only a result too large fails
	uint64_t num = 1, den = 1;
	if (suffix == "s")
		num = clockHz;
	else if (suffix == "ms")
	{
		num = clockHz;
		den = 1000;
	}
	else if (suffix == "M")
		num = 1'000'000;
	else if (suffix == "k" || suffix == "K")
		num = 1'000;
	else if (!suffix.empty() && suffix != "c")
		return false;

	if (num != 0 && val / den > kMaxDuration / num) return false;
	const uint64_t cycles = val / den * num + val % den * num / den;
	if (cycles > kMaxDuration) return false;
	outCycles = cycles;
	return true;
}

std::string FormatDuration(uint64_t cycles, uint64_t clockHz)
{
	if (cycles == 0) return "off";

	// Try seconds
	if (clockHz > 0 && cycles % clockHz == 0)
	{
		uint64_t secs = cycles / clockHz;
		return std::to_string(secs) + "s";
	}

	// Try milliseconds
	if (clockHz > 0 && cycles <= UINT64_MAX / 1000 && (cycles * 1000) % clockHz == 0)
	{
		uint64_t ms = (cycles * 1000) / clockHz;
		return std::to_string(ms) + "ms";
	}

	// Try M suffix
	if (cycles % 1'000'000 == 0)
	{
		return std::to_string(cycles / 1'000'000) + "M";
	}

	// Try k suffix
	if (cycles % 1'000 == 0)
	{
		return std::to_string(cycles / 1'000) + "k";
	}

	// Raw cycle count
	return std::to_string(cycles);
}

size_t ParseDurationArg(const std::vector<Token> &args, size_t idx,
						uint64_t clockHz, uint64_t &outCycles)
{
	if (idx >= args.size() || args[idx].isEnd()) return 0;
	const Token &t = args[idx];

	// "5s" arrives as Number 5 + glued Word s
	if (t.isNumber() && idx + 1 < args.size() && args[idx + 1].isWord() &&
		args[idx + 1].glued)
	{
		if (ParseDuration(t.text + args[idx + 1].text, clockHz, outCycles)) return 2;
		return 0; // e.g. "5x": not a duration
	}

	if (ParseDuration(t.text, clockHz, outCycles)) return 1;

	// $hex / 0xhex raw counts
	if (t.isNumberUpTo(kMaxDuration))
	{
		outCycles = t.numValue;
		return 1;
	}
	return 0;
}

std::string DescribeDuration(uint64_t cycles, uint64_t clockHz)
{
	if (cycles == 0) return "off";
	char buf[96];
	if (clockHz > 0)
		std::snprintf(buf, sizeof(buf), "%llu scaled cycles (~%.2fs)",
					  static_cast<unsigned long long>(cycles),
					  static_cast<double>(cycles) / static_cast<double>(clockHz));
	else
		std::snprintf(buf, sizeof(buf), "%llu scaled cycles",
					  static_cast<unsigned long long>(cycles));
	return buf;
}
