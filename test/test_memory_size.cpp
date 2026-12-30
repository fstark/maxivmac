/*
	test_memory_size.cpp — Unit tests for the memory of the emulated Mac
*/

#include <doctest/doctest.h>

#include "core/memory_size.h"

TEST_CASE("memory size: text")
{
	CHECK(ParseMemorySize("4M") == 4096);
	CHECK(ParseMemorySize("2.5M") == 2560);
	CHECK(ParseMemorySize("2560K") == 2560);
	CHECK(ParseMemorySize("512k") == 512);
	for (const char *wrong : {"", "M", "4", "4MB", "2.M", ".5M", "2.3M", "2.5K", "-4M", "0M", "64K", "4 M", "99999M", "2.5000M"})
	{
		CAPTURE(wrong);
		CHECK_FALSE(ParseMemorySize(wrong));
	}
	for (const char *text : {"512K", "1M", "2.5M", "128M"})
		CHECK(MemorySizeText(*ParseMemorySize(text)) == text);
}

struct Banks
{
	uint32_t a, b;
	bool operator==(const Banks &) const = default;
};

static Banks BanksOf(MacModel model, uint32_t kilobytes)
{
	MachineConfig config = MachineConfigForModel(model);
	SetMemory(config, kilobytes);
	return {config.ramASize / 1024, config.ramBSize / 1024};
}

TEST_CASE("memory size: the banks")
{
	CHECK(BanksOf(MacModel::Plus, 4096) == Banks{4096, 0});
	CHECK(BanksOf(MacModel::Plus, 2560) == Banks{2048, 512});
	CHECK(BanksOf(MacModel::Plus, 8192) == Banks{8192, 0});
	CHECK(BanksOf(MacModel::II, 2048) == Banks{1024, 1024});
	CHECK(BanksOf(MacModel::II, 5120) == Banks{4096, 1024});
	CHECK(BanksOf(MacModel::IIx, 32768) == Banks{16384, 16384});
	CHECK(BanksOf(MacModel::SE30, 131072) == Banks{65536, 65536});
	/* The LC: two modules, then the 2 MB that are soldered */
	CHECK(BanksOf(MacModel::LC, 2048) == Banks{0, 2048});
	CHECK(BanksOf(MacModel::LC, 4096) == Banks{2048, 2048});
	CHECK(BanksOf(MacModel::LC, 6144) == Banks{4096, 2048});
	CHECK(BanksOf(MacModel::LC, 10240) == Banks{8192, 2048});
	/* The PowerBook 100: 2 MB on the board, then one card */
	CHECK(BanksOf(MacModel::PB100, 2048) == Banks{2048, 0});
	CHECK(BanksOf(MacModel::PB100, 4096) == Banks{2048, 2048});
	CHECK(BanksOf(MacModel::PB100, 6144) == Banks{2048, 4096});
	CHECK(BanksOf(MacModel::PB100, 8192) == Banks{2048, 6144});
	/* No chip has these: the rest is lost */
	CHECK(BanksOf(MacModel::PB100, 1024) == Banks{2048, 0});
	CHECK(BanksOf(MacModel::PB100, 5120) == Banks{2048, 2048});
	CHECK(BanksOf(MacModel::PB100, 16384) == Banks{2048, 6144});
	CHECK(BanksOf(MacModel::LC, 512) == Banks{0, 2048});
	CHECK(BanksOf(MacModel::LC, 8192) == Banks{4096, 2048});
	CHECK(BanksOf(MacModel::LC, 65536) == Banks{8192, 2048});
	CHECK(BanksOf(MacModel::Plus, 3584) == Banks{2048, 1024});
	CHECK(BanksOf(MacModel::Plus, 2049) == Banks{2048, 0});
}

TEST_CASE("memory size: the screen of a compact Mac is inside its memory, whatever the size")
{
	static constexpr uint32_t kScreen = 0x5900;
	for (uint32_t kilobytes = 128; kilobytes < 20000; kilobytes += 37)
	{
		CAPTURE(kilobytes);
		MachineConfig config = MachineConfigForModel(MacModel::Plus);
		SetMemory(config, kilobytes);
		REQUIRE(CompactRamOffset(config, 0x400000 - 0xD900) + kScreen <= config.ramSize());
		REQUIRE(CompactRamOffset(config, 0x400000 - kScreen) + kScreen <= config.ramSize());
	}
	MachineConfig plus = MachineConfigForModel(MacModel::Plus);
	SetMemory(plus, 2560);
	CHECK(CompactRamOffset(plus, 0x3FA700) == 0x27A700);
	SetMemory(plus, 8192);
	CHECK(CompactRamOffset(plus, 0x3FA700) == 0x3FA700);
}
