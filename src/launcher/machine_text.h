/*
	machine_text.h — how machines are described to the user
*/

#pragma once

#include "config/mac_file.h"
#include "core/monitor_sizes.h"

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// "Macintosh Plus"
std::string_view ModelTitle(MacModel model);

uint32_t MemoryKB(const MacFileEntry &entry);
std::string MemoryText(uint32_t kilobytes); // "4 MB", "512 KB"

struct ScreenSize
{
	uint16_t width, height;
	uint8_t depth; // log2 of the bits per pixel
	bool isGray = false;
	bool operator==(const ScreenSize &) const = default;
};
ScreenSize ScreenOf(const MacFileEntry &entry);
bool HasMonitor(MacModel model); // a separate one, with colors
uint32_t VideoMemoryKB(const MacFileEntry &entry); // 0 if the screen is built in

// Each size that the monitor offers with this much video memory, from the smallest, with its most colors.
// Multiple Scan also offers the size of the host's screen.
std::vector<ScreenSize> BestScreens(const MacFileEntry &entry, uint32_t videoMemoryKB, MonitorSize host);
// The one that describes the Mac.  Multiple Scan: the largest that still has 256 colors.
ScreenSize BestScreen(const MacFileEntry &entry, uint32_t videoMemoryKB, MonitorSize host);
// The largest size with millions of colors, then with thousands, and so on, while it still grows
std::vector<ScreenSize> LargestScreens(const MacFileEntry &entry, MonitorSize host);
bool HasDirectColors(const MacFileEntry &entry); // thousands or millions: not with System 6 alone

std::string SizeText(int width, int height); // "640 × 480"
// "millions of colors", "256 colors", "256 grays", "black and white"
std::string ColorsText(int depth, bool isGray = false);
std::string ShortColorsText(int depth);		 // "millions", "256", "black and white"
// The best it can do: "640 × 480, millions of colors", or "512 × 342, black and white"
std::string ScreenText(const ScreenSize &screen);
std::string ScreenText(const MacFileEntry &entry, MonitorSize host);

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
