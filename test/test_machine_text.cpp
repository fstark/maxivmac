/*
	test_machine_text.cpp — how machines are described to the user
*/

#include "doctest/doctest.h"
#include "launcher/machine_text.h"

#include <filesystem>

TEST_CASE("machine text: memory")
{
	CHECK(MemoryText(128) == "128 KB");
	CHECK(MemoryText(1024) == "1 MB");
	CHECK(MemoryText(2560) == "2.5 MB");
	MacFileEntry entry;
	entry.model = MacModel::Mac128K;
	CHECK(MemoryKB(entry) == 128);
	entry.memoryKB = 4096;
	CHECK(MemoryKB(entry) == 4096);
}

static MacFileEntry WithScreen(MacModel model, uint16_t width, uint16_t height, uint32_t videoMemoryKB = 0)
{
	MacFileEntry entry;
	entry.model = model;
	entry.screenW = width;
	entry.screenH = height;
	entry.videoMemoryKB = videoMemoryKB;
	return entry;
}

TEST_CASE("machine text: screen")
{
	const auto text = [](const MacFileEntry &entry) { return ScreenText(entry, {3008, 1692}); }; // one size, whatever the host's
	CHECK(text(WithScreen(MacModel::Plus, 0, 0)) == "512 × 342, black and white");
	CHECK(text(WithScreen(MacModel::SE30, 0, 0)) == "512 × 342, black and white");
	CHECK(text(WithScreen(MacModel::PB100, 0, 0)) == "640 × 400, black and white");
	CHECK(text(WithScreen(MacModel::II, 0, 0)) == "640 × 480, millions of colors");
	CHECK(text(WithScreen(MacModel::IIx, 0, 0)) == "640 × 480, millions of colors");
	CHECK(text(WithScreen(MacModel::IIcx, 0, 0, 512)) == "640 × 480, 256 colors");
	CHECK(text(WithScreen(MacModel::II, 0, 0, 1024)) == "640 × 480, thousands of colors");
	CHECK(text(WithScreen(MacModel::II, 0, 0, 512)) == "640 × 480, 256 colors");
	CHECK(text(WithScreen(MacModel::II, 1152, 870)) == "1152 × 870, millions of colors");
	CHECK(text(WithScreen(MacModel::II, 1152, 870, 512)) == "1152 × 870, 16 colors");
	CHECK(text(WithScreen(MacModel::II, 1600, 1200)) == "1600 × 1200, thousands of colors");
	CHECK(text(WithScreen(MacModel::II, 2880, 1800)) == "2880 × 1800, 16 colors");
	CHECK(text(WithScreen(MacModel::LC, 0, 0)) == "512 × 384, 256 colors");
	CHECK(text(WithScreen(MacModel::LC, 0, 0, 512)) == "512 × 384, thousands of colors");
	CHECK(text(WithScreen(MacModel::LC, 640, 480)) == "640 × 480, 16 colors");
	CHECK(text(WithScreen(MacModel::LC, 640, 480, 512)) == "640 × 480, 256 colors");
	CHECK(VideoMemoryKB(WithScreen(MacModel::II, 0, 0)) == 4096);
	CHECK(VideoMemoryKB(WithScreen(MacModel::LC, 0, 0)) == 256);
	CHECK(VideoMemoryKB(WithScreen(MacModel::Plus, 0, 0)) == 0);
	CHECK(VideoMemoryKB(WithScreen(MacModel::IIx, 0, 0)) == 4096);
	CHECK(VideoMemoryKB(WithScreen(MacModel::IIcx, 0, 0)) == 4096);
	CHECK(VideoMemoryKB(WithScreen(MacModel::SE30, 0, 0)) == 0);
	CHECK(VideoMemoryKB(WithScreen(MacModel::PB100, 0, 0)) == 0);
}

TEST_CASE("machine text: a gray monitor has 256 grays at most")
{
	const auto text = [](uint16_t width, uint16_t height, uint32_t videoMemoryKB)
	{
		MacFileEntry entry = WithScreen(MacModel::II, width, height, videoMemoryKB);
		entry.isMonitorGray = true;
		return ScreenText(entry, {3008, 1692});
	};
	CHECK(text(640, 870, 4096) == "640 × 870, 256 grays");
	CHECK(text(640, 870, 1024) == "640 × 870, 256 grays");
	CHECK(text(640, 870, 512) == "640 × 870, 16 grays");
	CHECK(text(640, 480, 512) == "640 × 480, 256 grays");
	CHECK(text(2048, 2000, 512) == "2048 × 2000, black and white");
}

static MacFileEntry MultipleScan(uint32_t videoMemoryKB, uint16_t width = 0, uint16_t height = 0)
{
	MacFileEntry entry = WithScreen(MacModel::II, width, height, videoMemoryKB);
	entry.multipleScan = true;
	return entry;
}

TEST_CASE("machine text: Multiple Scan is the largest size with 256 colors")
{
	CHECK(ScreenText(MultipleScan(4096), {}) == "1152 × 870, millions of colors");
	CHECK(ScreenText(MultipleScan(2048), {}) == "1152 × 870, thousands of colors");
	CHECK(ScreenText(MultipleScan(1024), {}) == "1152 × 870, 256 colors");
	CHECK(ScreenText(MultipleScan(512), {}) == "832 × 624, 256 colors");
	CHECK(ScreenText(MultipleScan(4096, 1600, 1200), {}) == "1600 × 1200, thousands of colors"); // the size that it starts in
	CHECK(ScreenText(MultipleScan(4096, 2880, 1800), {}) == "1152 × 870, millions of colors");
	CHECK(ScreenText(MultipleScan(4096), {1728, 1117}) == "1728 × 1117, thousands of colors");
	CHECK(ScreenText(MultipleScan(1024), {1728, 1117}) == "1152 × 870, 256 colors");
	CHECK(ScreenText(MultipleScan(4096), {3008, 1692}) == "1504 × 846, thousands of colors"); // half of it
}

TEST_CASE("machine text: the largest size for each number of colors")
{
	using Screens = std::vector<ScreenSize>;
	const MonitorSize host{1728, 1117};
	CHECK(LargestScreens(MultipleScan(4096), host) == Screens{{1152, 870, 5}, {1728, 1117, 4}});
	CHECK(LargestScreens(MultipleScan(2048), host) == Screens{{832, 624, 5}, {1152, 870, 4}, {1728, 1117, 3}});
	CHECK(LargestScreens(MultipleScan(512), host) == Screens{{512, 384, 4}, {832, 624, 3}, {1152, 870, 2}, {1728, 1117, 1}});
	CHECK(LargestScreens(MultipleScan(4096), {}) == Screens{{1152, 870, 5}});
	MacFileEntry iix = MultipleScan(2048);
	iix.model = MacModel::IIx; // no 256 colors in 1728 × 1117
	CHECK(LargestScreens(iix, host) == Screens{{832, 624, 5}, {1152, 870, 4}, {1728, 1117, 2}});
	CHECK(LargestScreens(WithScreen(MacModel::LC, 0, 0), host) == Screens{{512, 384, 3}});
}

TEST_CASE("the sizes of a Multiple Scan monitor")
{
	const auto count = [](MonitorSize host, uint32_t kilobytes) { return MultipleScanSizes(MacModel::II, host, kilobytes * 1024).size(); };
	CHECK(count({}, 4096) == 6);
	CHECK(count({1728, 1117}, 4096) == 8);
	CHECK(count({1150, 868}, 4096) == 7); // nearly one of Apple's, so only its half
	CHECK(count({800, 600}, 4096) == 7);   // half of it is too small
	CHECK(count({3008, 1692}, 512) == 7);  // too large, even in black and white
	CHECK(MultipleScanSizes(MacModel::II, {5120, 2880}, 4096 * 1024).size() == 8);
	CHECK(MultipleScanSizes(MacModel::IIx, {5120, 2880}, 4096 * 1024).size() == 7); // only its half
}

TEST_CASE("machine text: capacity")
{
	CHECK(CapacityText(400 * 1024) == "400 KB");
	CHECK(CapacityText(800 * 1024) == "800 KB");
	CHECK(CapacityText(1440 * 1024) == "1.4 MB");
	CHECK(CapacityText(100ull << 20) == "100 MB");
	CHECK(CapacityText(2ull << 30) == "2 GB");
	CHECK(CapacityOf(MacFileEntry{}, "/no/such/disk.hfs").empty());
	/* Disk Copy images: without the header and the tags */
	if (std::filesystem::exists("extras/disks/1.1.dsk"))
	{
		CHECK(CapacityOf(MacFileEntry{}, "extras/disks/1.1.dsk") == "400 KB");
		CHECK(CapacityOf(MacFileEntry{}, "extras/disks/3.2.dsk") == "800 KB");
	}
}

TEST_CASE("machine text: short paths")
{
	CHECK(ShortPath("/Users/me/Disks/a.hfs", "/Users/me/") == "~/Disks/a.hfs");
	CHECK(ShortPath("/Users/meg/a.hfs", "/Users/me/") == "/Users/meg/a.hfs");
	CHECK(ShortPath("/Volumes/a.hfs", "/Users/me") == "/Volumes/a.hfs");
	CHECK(ShortPath("/Volumes/a.hfs", "") == "/Volumes/a.hfs");
}

static std::time_t LocalNoon(int year, int month, int day)
{
	std::tm time{};
	time.tm_year = year - 1900;
	time.tm_mon = month - 1;
	time.tm_mday = day;
	time.tm_hour = 12;
	time.tm_isdst = -1;
	return std::mktime(&time);
}

TEST_CASE("machine text: last used")
{
	const std::time_t now = LocalNoon(2027, 1, 1);
	CHECK(LastUsedText(now - 3600, now) == "Last used today");
	CHECK(LastUsedText(LocalNoon(2026, 12, 31), now) == "Last used yesterday");
	CHECK(LastUsedText(LocalNoon(2026, 12, 30), now) == "Last used on December 30, 2026");
	CHECK(LastUsedText(LocalNoon(2027, 1, 1), LocalNoon(2027, 6, 1)) == "Last used on January 1");
}
