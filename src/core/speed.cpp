/*
	speed.cpp — how fast the emulated Mac runs
*/

#include "core/speed.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <iterator>
#include <limits>

std::string SpeedName(uint8_t speed)
{
	return speed == kMaxSpeed ? "Max" : std::to_string(speed) + "x";
}

// To compare speeds: Max is above all the others
static int Rank(uint8_t speed)
{
	return speed == kMaxSpeed ? std::numeric_limits<int>::max() : speed;
}

uint8_t FasterSpeed(uint8_t speed)
{
	const auto next = std::ranges::upper_bound(kSpeedPresets, Rank(speed), {}, Rank);
	return next == kSpeedPresets.end() ? kSpeedPresets.back() : *next;
}

uint8_t SlowerSpeed(uint8_t speed)
{
	const auto same = std::ranges::lower_bound(kSpeedPresets, Rank(speed), {}, Rank);
	return same == kSpeedPresets.begin() ? kSpeedPresets.front() : *std::prev(same);
}

static std::string ToLower(std::string_view text)
{
	std::string lower(text);
	std::ranges::transform(lower, lower.begin(),
						   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return lower;
}

// All of the text, or nothing
static std::optional<unsigned> ParseNumber(std::string_view text)
{
	unsigned number = 0;
	const char *end = text.data() + text.size();
	const auto [stop, error] = std::from_chars(text.data(), end, number);
	if (error != std::errc{} || stop != end) return std::nullopt;
	return number;
}

static bool IsMultiplier(std::optional<unsigned> number)
{
	return number && *number >= 1 && *number <= kHighestSpeed;
}

std::optional<uint8_t> ParseSpeed(std::string_view text, std::string_view where)
{
	const std::string lower = ToLower(text);
	if (lower == "max") return kMaxSpeed;

	if (lower.ends_with('x'))
	{
		const auto number = ParseNumber(std::string_view(lower).substr(0, lower.size() - 1));
		if (!IsMultiplier(number)) return std::nullopt;
		return static_cast<uint8_t>(*number);
	}

	static constexpr unsigned kHighestOldSpeed = 5;
	const auto number = ParseNumber(lower);
	if (!number || *number > kHighestOldSpeed) return std::nullopt;
	const auto speed = static_cast<uint8_t>(1u << *number);
	std::fprintf(stderr, "Warning: %.*s: %s is the old way to write %s, and will stop working\n",
				 static_cast<int>(where.size()), where.data(), lower.c_str(),
				 SpeedName(speed).c_str());
	return speed;
}

std::string SpeedProblem(std::string_view text)
{
	const std::string problem = "'" + std::string(text) + "' is not a speed: ";
	if (IsMultiplier(ParseNumber(text)))
		return problem + "did you mean " + std::string(text) + "x?";
	return problem + "it is 1x to " + SpeedName(kHighestSpeed) + ", or max";
}
