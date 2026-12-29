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
	for (const char *wrong : {"", "M", "4", "4MB", "2.M", ".5M", "2.3M", "2.5K", "-4M", "0M", "4 M", "99999M", "2.5000M"})
	{
		CAPTURE(wrong);
		CHECK_FALSE(ParseMemorySize(wrong));
	}
	for (const char *text : {"512K", "1M", "2.5M", "128M"})
		CHECK(MemorySizeText(*ParseMemorySize(text)) == text);
}

TEST_CASE("memory size: what a Mac can have")
{
	for (const uint32_t size : {512, 1024, 2048, 2560, 4096})
		CHECK(MemoryProblem(MacModel::Plus, size).empty());
	CHECK(MemoryProblem(MacModel::Plus, 3072) == "a MacPlus can't have 3M of memory: use 1M, 2M, 2.5M or 4M");
	CHECK(MemoryProblem(MacModel::II, 2560) == "a MacII can't have 2.5M of memory: use 2M or 8M");
	CHECK_FALSE(MemoryProblem(MacModel::II, 4096).empty()); // it would only see 2 MB
	CHECK(MemoryProblem(MacModel::IIFDHD, 32768).empty());
}

TEST_CASE("memory size: the banks")
{
	MachineConfig plus = MachineConfigForModel(MacModel::Plus);
	SetMemory(plus, 2560);
	CHECK(plus.ramASize == 0x200000);
	CHECK(plus.ramBSize == 0x80000);
	SetMemory(plus, 4096);
	CHECK(plus.ramASize == 0x400000);
	CHECK(plus.ramBSize == 0);

	MachineConfig ii = MachineConfigForModel(MacModel::II);
	SetMemory(ii, 2048);
	CHECK(ii.ramASize == 0x100000);
	CHECK(ii.ramBSize == 0x100000);
}
