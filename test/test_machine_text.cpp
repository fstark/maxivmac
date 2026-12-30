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

TEST_CASE("machine text: screen")
{
	MacFileEntry entry;
	entry.model = MacModel::Plus;
	CHECK(ScreenText(entry) == "512 × 342, black and white");
	entry.model = MacModel::II;
	CHECK(ScreenText(entry) == "640 × 480, up to millions of colors");
	entry.screenW = 832;
	entry.screenH = 624;
	CHECK(ScreenText(entry) == "832 × 624, up to millions of colors");
	entry.screenW = 1600; // the card has 6 MB at most
	entry.screenH = 1200;
	CHECK(ScreenText(entry) == "1600 × 1200, up to thousands of colors");
	entry.screenW = 2560;
	entry.screenH = 1440;
	CHECK(ScreenText(entry) == "2560 × 1440, up to 256 colors");
	entry.screenW = 2880;
	entry.screenH = 1800;
	CHECK(ScreenText(entry) == "2880 × 1800, up to 16 colors");
	entry.multipleScan = true;
	CHECK(ScreenText(entry) == "Multiple Scan, up to millions of colors");
	MacFileEntry se30;
	se30.model = MacModel::SE30;
	CHECK(ScreenText(se30) == "512 × 342, black and white");
	MacFileEntry lc;
	lc.model = MacModel::LC;
	CHECK(ScreenText(lc) == "512 × 384, up to thousands of colors");
	lc.screenW = 640;
	lc.screenH = 480;
	CHECK(ScreenText(lc) == "640 × 480, up to 256 colors");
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
