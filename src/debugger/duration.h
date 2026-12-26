/*
	duration.h — Human-readable duration parser for debugger

	Converts duration strings to cycle counts and back.

	All cycle counts are *scaled* cycles, the unit of g_ict.getCurrent()
	(real 68K cycles × kCycleScale).  clockHz is the number of scaled
	cycles per emulated second (see ScriptCyclesPerSecond()).
*/
#pragma once

#include "debugger/cmd_parser.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The longest duration, in scaled cycles: centuries.  Added to the current time, it
// can't wrap round.
inline constexpr uint64_t kMaxDuration = UINT64_MAX / 2;

// Parse a human-readable duration into a scaled cycle count.
// Accepts:
//   "5s", "500ms"    — emulated time, converted with clockHz
//   "5M", "100k"     — SI multipliers on raw scaled cycle counts
//   "40000000"       — raw scaled cycle count
//   "off", "none", "0" — returns 0 (meaning infinite/disabled)
// Returns true on success, false for anything else or above kMaxDuration.
bool ParseDuration(std::string_view text, uint64_t clockHz,
				   uint64_t &outCycles);

// Parse a duration starting at args[idx].  The tokenizer splits "5s" into
// Number 5 + Word s; a Number followed by a glued Word is rejoined here.
// Plain numbers (including $hex/0xhex) are raw scaled cycle counts.
// Returns the number of tokens consumed (1 or 2), or 0 if args[idx] is not
// a duration (outCycles untouched).
size_t ParseDurationArg(const std::vector<Token> &args, size_t idx,
						uint64_t clockHz, uint64_t &outCycles);

// Format a cycle count as a human-readable string.
// Uses the most natural unit (e.g., "5s" if evenly divisible).
std::string FormatDuration(uint64_t cycles, uint64_t clockHz);

// Describe a cycle count for messages: "off", or
// "40095000 scaled cycles (~5.00s)".
std::string DescribeDuration(uint64_t cycles, uint64_t clockHz);
