/*
	machine_text.h — how machines are described to the user
*/

#pragma once

#include "config/mac_file.h"

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

// "Macintosh Plus"
std::string_view ModelTitle(MacModel model);

uint32_t MemoryKB(const MacFileEntry &entry);
std::string MemoryText(uint32_t kilobytes); // "4 MB", "512 KB"

struct ScreenSize
{
	uint16_t width, height;
	uint8_t depth; // log2 of the bits per pixel
	bool operator==(const ScreenSize &) const = default;
};
ScreenSize ScreenOf(const MacFileEntry &entry);
bool HasMonitor(MacModel model); // a separate one, on a video card with colors
// "640 × 480, up to millions of colors", or "512 × 342, black and white"
std::string ScreenText(const MacFileEntry &entry);

// Of a file: "1.4 MB", "100 MB", "2 GB"
std::string CapacityText(uint64_t bytes);
// Of an image of the machine, or empty if it isn't there
std::string CapacityOf(const MacFileEntry &entry, const std::string &image);

// "~/Disks/7.1.hfs" for one in the folder of the user
std::string ShortPath(const std::string &path, const std::string &userFolder);

// When the machine was last started by the launcher or from a terminal
std::optional<std::time_t> LastUsed(const std::string &macPath);
void NoteUsed(const std::string &macPath);
void MoveLastUsed(const std::string &from, const std::string &to); // renamed
// "Last used yesterday"
std::string LastUsedText(std::time_t used, std::time_t now);
