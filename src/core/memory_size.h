/*
	memory_size.h — how much memory a Mac has, and how its two banks share it

	Sizes are in KB: a Plus can have 2.5 MB.
*/
#pragma once

#include "core/machine_config.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// "4M", "2.5M" or "512K", in KB.  Nothing if it isn't a size.
std::optional<uint32_t> ParseMemorySize(std::string_view text);

// The shortest text that ParseMemorySize() reads back: "2.5M", "512K".
std::string MemorySizeText(uint32_t kilobytes);

// Why this model can't have that much, or empty if it can.
std::string MemoryProblem(MacModel model, uint32_t kilobytes);

// Shares it between the two banks.  There must be no MemoryProblem().
void SetMemory(MachineConfig &config, uint32_t kilobytes);
