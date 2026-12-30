/*
	memory_size.h — how much memory a Mac has, and how its two banks share it

	Sizes are in KB: a Plus can have 2.5 MB.
*/
#pragma once

#include "core/machine_config.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// "4M", "2.5M" or "512K", in KB.  Nothing if it isn't a size, or is below the 128K of the first Mac.
std::optional<uint32_t> ParseMemorySize(std::string_view text);

// The shortest text that ParseMemorySize() reads back: "2.5M", "512K".
std::string MemorySizeText(uint32_t kilobytes);

// Shares it between the two banks.  Any size will do, even one that no Mac had.
void SetMemory(MachineConfig &config, uint32_t kilobytes);

// The video memory that a Mac can have, in KB.  Empty if its screen is built in.
std::span<const uint32_t> VideoMemorySizes(MacModel model);
uint32_t StandardVideoMemory(MacModel model);
// Why it can't have this much, or empty.  0 is the standard one.
std::string VideoMemoryProblem(MacModel model, uint32_t kilobytes);

// Compact Macs: where an address of the 4 MB of memory is in g_ram.  With less memory, it repeats.
// The screen and the sound are at the end of these 4 MB, whatever the size.
uint32_t CompactRamOffset(const MachineConfig &config, uint32_t address);
