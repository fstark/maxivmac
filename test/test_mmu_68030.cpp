/*
	test_mmu_68030.cpp — The MMU of the 68030 alone, with tables in a small memory.

	The expected results are from the MC68030 User's Manual, section 9: the page numbers are
	its own.
*/

#include "cpu/mmu_68030.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>

namespace
{

using Access = Mmu68030::Access;

constexpr unsigned kUserData = 1, kUserProgram = 2, kSupervisorData = 5, kCpuSpace = 7;

/* DT, and the flags of a descriptor (9-20) */
constexpr uint32_t kInvalid = 0, kPage = 1, kShortTable = 2, kLongTable = 3;
constexpr uint32_t kWP = 4, kU = 8, kM = 16, kS = 0x100;
constexpr uint32_t kNoLimit = 0x7FFF0000;

/* E, pages of 4K, TIA = 10 and TIB = 10: two levels as in many systems */
constexpr uint32_t kTC = 0x80C0AA00;
constexpr uint32_t kRootTable = 0x1000, kTableB = 0x2000, kTableC = 0x3000;

class TestMemory : public Mmu68030::Tables
{
public:
	bool readLong(uint32_t addr, uint32_t &value) override
	{
		numReads++;
		if (addr >= kNothing) return false;
		value = longs[addr];
		return true;
	}
	bool writeLong(uint32_t addr, uint32_t value) override
	{
		numWrites++;
		if (addr >= kNothing) return false;
		longs[addr] = value;
		return true;
	}

	static constexpr uint32_t kNothing = 0xF0000000;
	std::map<uint32_t, uint32_t> longs;
	int numReads = 0;
	int numWrites = 0;
};

struct Fixture
{
	TestMemory memory;
	Mmu68030 mmu{memory};

	Fixture()
	{
		REQUIRE(mmu.setCRP({kNoLimit | kShortTable, kRootTable}));
		REQUIRE(mmu.setTC(kTC));
	}

	bool isAllowed(uint32_t addr, unsigned fc, Access access = Access::Read)
	{
		return mmu.translate(addr, fc, access).isValid;
	}
	uint32_t physical(uint32_t addr, unsigned fc = kSupervisorData, Access access = Access::Read)
	{
		const auto t = mmu.translate(addr, fc, access);
		REQUIRE(t.isValid);
		return t.physical;
	}
	uint16_t test(uint32_t addr, unsigned fc = kSupervisorData, int level = 7)
	{
		(void)mmu.testTables(addr, fc, level);
		return mmu.status();
	}
};

} // namespace

TEST_CASE_FIXTURE(Fixture, "mmu: two levels of short descriptors")
{
	/* $00803456: A = 2, B = 3, offset $456 */
	memory.longs[kRootTable + 2 * 4] = kTableB | kShortTable;
	memory.longs[kTableB + 3 * 4] = 0x00ABC000 | kPage;

	CHECK(physical(0x00803456) == 0x00ABC456);
	CHECK(test(0x00803456) == 2);
	CHECK(mmu.testTables(0x00803456, kSupervisorData, 7) == kTableB + 3 * 4);

	/* Not there */
	CHECK_FALSE(isAllowed(0x00804000, kSupervisorData));
	CHECK(test(0x00804000) == (Mmu68030::kInvalid | 2));
	CHECK_FALSE(isAllowed(0x00C00000, kSupervisorData));
	CHECK(test(0x00C00000) == (Mmu68030::kInvalid | 1));
}

TEST_CASE_FIXTURE(Fixture, "mmu: long descriptors, and tables of both sizes")
{
	memory.longs[kRootTable + 2 * 4] = kTableB | kLongTable;
	memory.longs[kTableB + 3 * 8] = 0xFFFFFC00 | kPage;
	memory.longs[kTableB + 3 * 8 + 4] = 0x00ABC000;
	CHECK(physical(0x00803456) == 0x00ABC456);
	CHECK(memory.longs[kTableB + 3 * 8 + 4] == 0x00ABC000);
	CHECK((memory.longs[kTableB + 3 * 8] & kU) != 0);

	/* Now the root table too, and its entry gives one of short descriptors */
	REQUIRE(mmu.setCRP({kNoLimit | kLongTable, kRootTable}));
	mmu.flushAll();
	memory.longs[kRootTable + 2 * 8] = kNoLimit | 0xFC00 | kShortTable;
	memory.longs[kRootTable + 2 * 8 + 4] = kTableC;
	memory.longs[kTableC + 3 * 4] = 0x00123000 | kPage;
	CHECK(physical(0x00803456) == 0x00123456);
}

TEST_CASE_FIXTURE(Fixture, "mmu: the used and modified bits (9-21, 9-22)")
{
	uint32_t &table = memory.longs[kRootTable];
	uint32_t &page = memory.longs[kTableB];
	table = kTableB | kShortTable;
	page = 0x00ABC000 | kPage;

	(void)mmu.peek(0, kSupervisorData);
	(void)test(0);
	CHECK(table == (kTableB | kShortTable)); /* PTEST changes nothing */
	CHECK(page == (0x00ABC000 | kPage));

	CHECK(isAllowed(0, kSupervisorData));
	CHECK(table == (kTableB | kU | kShortTable));
	CHECK(page == (0x00ABC000 | kU | kPage));
	CHECK(test(0) == 2);

	/* The translation is in the cache, but the first write goes to the tables again */
	CHECK(isAllowed(0, kSupervisorData, Access::Write));
	CHECK(table == (kTableB | kU | kShortTable)); /* only a page has an M */
	CHECK(page == (0x00ABC000 | kM | kU | kPage));
	CHECK(test(0) == (Mmu68030::kModified | 2));

	memory.numReads = memory.numWrites = 0;
	CHECK(isAllowed(0, kSupervisorData, Access::Write));
	CHECK(isAllowed(0, kSupervisorData));
	CHECK(memory.numReads == 0);
	CHECK(memory.numWrites == 0);
}

TEST_CASE_FIXTURE(Fixture, "mmu: a read-modify-write is a write")
{
	memory.longs[kRootTable] = kTableB | kShortTable;
	memory.longs[kTableB] = 0x00ABC000 | kPage;
	CHECK(isAllowed(0, kUserData, Access::ReadModifyWrite));
	CHECK((memory.longs[kTableB] & kM) != 0);
}

TEST_CASE_FIXTURE(Fixture, "mmu: write protection, at any level (9-21)")
{
	for (const bool isTableProtected : {false, true})
	{
		CAPTURE(isTableProtected);
		mmu.flushAll();
		memory.longs[kRootTable] = kTableB | kShortTable | (isTableProtected ? kWP : 0);
		memory.longs[kTableB] = 0x00ABC000 | kPage | (isTableProtected ? 0 : kWP);

		/* The supervisor too */
		CHECK_FALSE(isAllowed(0, kSupervisorData, Access::Write));
		CHECK_FALSE(isAllowed(0, kUserData, Access::Write));
		CHECK(physical(0x10) == 0x00ABC010);
		CHECK((memory.longs[kTableB] & kM) == 0);
		CHECK((memory.longs[kTableB] & kU) != 0);
		CHECK(test(0) == (Mmu68030::kWriteProtected | 2));
	}
}

TEST_CASE_FIXTURE(Fixture, "mmu: for the supervisor only (9-22)")
{
	REQUIRE(mmu.setCRP({kNoLimit | kLongTable, kRootTable}));
	memory.longs[kRootTable] = kNoLimit | 0xFC00 | kS | kShortTable;
	memory.longs[kRootTable + 4] = kTableB;
	memory.longs[kTableB] = 0x00ABC000 | kPage;

	CHECK_FALSE(isAllowed(0, kUserData, Access::Write));
	CHECK(memory.longs[kTableB] == (0x00ABC000 | kPage)); /* neither used nor modified */
	CHECK(test(0, kUserData) == (Mmu68030::kSupervisorOnly | 2));

	CHECK(isAllowed(0, kSupervisorData, Access::Write));
	CHECK(test(0, kSupervisorData) == (Mmu68030::kModified | 2));
	CHECK_FALSE(isAllowed(0, kUserData));
}

TEST_CASE_FIXTURE(Fixture, "mmu: limits, upper and lower (9-22)")
{
	memory.longs[kTableB] = 0x00ABC000 | kPage;
	for (uint32_t i = 0; i < 1024; i++)
		memory.longs[kRootTable + i * 4] = kTableB | kShortTable;
	constexpr uint32_t kIndex = 0x00400000; /* one in TIA */

	REQUIRE(mmu.setCRP({0x00050000 | kShortTable, kRootTable}));
	CHECK(isAllowed(0, kSupervisorData));
	CHECK(isAllowed(5 * kIndex, kSupervisorData));
	CHECK_FALSE(isAllowed(6 * kIndex, kSupervisorData));
	CHECK(test(6 * kIndex) == (Mmu68030::kLimitViolation | Mmu68030::kInvalid));
	/* Nothing was read */
	CHECK(mmu.testTables(6 * kIndex, kSupervisorData, 7) == 0);

	mmu.flushAll();
	REQUIRE(mmu.setCRP({0x80050000 | kShortTable, kRootTable}));
	CHECK_FALSE(isAllowed(4 * kIndex, kSupervisorData));
	CHECK(isAllowed(5 * kIndex, kSupervisorData));
	CHECK(isAllowed(1023 * kIndex, kSupervisorData));
}

TEST_CASE_FIXTURE(Fixture, "mmu: early termination maps a contiguous block (9-33)")
{
	/* The entry of 4 MB that starts at $00800000 */
	memory.longs[kRootTable + 2 * 4] = 0x04000000 | kPage;
	const auto t = mmu.translate(0x00BFF123, kSupervisorData, Access::Read);
	REQUIRE(t.isValid);
	CHECK(t.physical == 0x043FF123);
	CHECK(t.blockMask == 0x003FFFFF);
	CHECK(t.ignoredMask == 0);
	CHECK(test(0x00BFF123) == 1);
}

TEST_CASE_FIXTURE(Fixture, "mmu: the limit of an early termination is on the next index (9-33)")
{
	REQUIRE(mmu.setCRP({kNoLimit | kLongTable, kRootTable}));
	/* 16 pages of 4K */
	memory.longs[kRootTable] = 0x000F0000 | 0xFC00 | kPage;
	memory.longs[kRootTable + 4] = 0x04000000;
	const auto t = mmu.translate(0x0000F123, kSupervisorData, Access::Read);
	REQUIRE(t.isValid);
	CHECK(t.physical == 0x0400F123);
	CHECK(t.blockMask == 0xFFF);
	CHECK_FALSE(isAllowed(0x00010000, kSupervisorData));
	CHECK(test(0x00010000) == (Mmu68030::kLimitViolation | Mmu68030::kInvalid | 1));
}

TEST_CASE_FIXTURE(Fixture, "mmu: a root that is a page adds an offset (9-53)")
{
	REQUIRE(mmu.setCRP({0x03000000 | kPage, 0x00100000}));
	/* 9-53: the limit applies: the index of $C0000000 is $300 */
	CHECK(physical(0x00000010) == 0x00100010);
	CHECK(physical(0x00234567) == 0x00334567);
	CHECK(physical(0xC0000000) == 0xC0100000);
	CHECK_FALSE(isAllowed(0xC0400000, kSupervisorData));
	CHECK(mmu.testTables(0, kSupervisorData, 7) == 0);
	CHECK(mmu.status() == 0);

	/* The same offset for a block around, but no further than its alignment */
	mmu.flushAll();
	REQUIRE(mmu.setCRP({kNoLimit | kPage, 0x00100000}));
	CHECK(mmu.translate(0x00234567, kSupervisorData, Access::Read).blockMask == 0x000FFFFF);

	/* Even with a lookup by function code */
	REQUIRE(mmu.setCRP({0x03000000 | kPage, 0x00100000}));
	REQUIRE(mmu.setTC(kTC | 0x01000000));
	mmu.flushAll();
	CHECK(physical(0xC0000000) == 0xC0100000);
	CHECK_FALSE(isAllowed(0xC0400000, kSupervisorData));
}

TEST_CASE_FIXTURE(Fixture, "mmu: indirect descriptors (9-27, 9-35)")
{
	memory.longs[kRootTable] = kTableB | kShortTable;
	/* Bit 2 is a part of the address here, not a protection */
	memory.longs[kTableB] = (kTableC + 4) | kShortTable;
	memory.longs[kTableC + 4] = 0x00ABC000 | kPage;
	memory.longs[kTableB + 4] = (kTableC + 8) | kLongTable;
	memory.longs[kTableC + 8] = 0xFC00 | kPage;
	memory.longs[kTableC + 12] = 0x00DEF000;

	CHECK(physical(0x0123, kSupervisorData, Access::Write) == 0x00ABC123);
	CHECK(memory.longs[kTableB] == ((kTableC + 4) | kShortTable));
	CHECK(memory.longs[kTableC + 4] == (0x00ABC000 | kM | kU | kPage));
	CHECK(test(0x0123) == (Mmu68030::kModified | 3));
	CHECK(mmu.testTables(0x0123, kSupervisorData, 7) == kTableC + 4);
	CHECK(physical(0x1123) == 0x00DEF123);

	/* It must point to a page */
	memory.longs[kTableB + 8] = kTableC | kShortTable;
	memory.longs[kTableC] = kTableC | kShortTable;
	CHECK_FALSE(isAllowed(0x2000, kSupervisorData));
	CHECK(test(0x2000) == (Mmu68030::kInvalid | 3));
}

TEST_CASE_FIXTURE(Fixture, "mmu: a table for each function code, and one for the supervisor (9-45)")
{
	/* FCL: the first table has 8 entries, and no limit */
	REQUIRE(mmu.setTC(kTC | 0x01000000));
	REQUIRE(mmu.setCRP({0x00000000 | kShortTable, kRootTable}));
	memory.longs[kRootTable + kUserData * 4] = kTableB | kShortTable;
	memory.longs[kRootTable + kUserProgram * 4] = kTableC | kShortTable;
	memory.longs[kTableB] = 0x00100000 | kPage;
	memory.longs[kTableC] = 0x00200000 | kPage;
	CHECK(physical(0, kUserData) == 0x00100000);
	CHECK(physical(0, kUserProgram) == 0x00200000);
	CHECK_FALSE(isAllowed(0, kSupervisorData));

	/* SRE */
	mmu.flushAll();
	REQUIRE(mmu.setTC(kTC | 0x02000000));
	REQUIRE(mmu.setCRP({kNoLimit | kPage, 0x01000000}));
	REQUIRE(mmu.setSRP({kNoLimit | kPage, 0x02000000}));
	CHECK(physical(0, kUserData) == 0x01000000);
	CHECK(physical(0, kSupervisorData) == 0x02000000);
	REQUIRE(mmu.setTC(kTC));
	mmu.flushAll();
	CHECK(physical(0, kSupervisorData) == 0x01000000);
}

TEST_CASE_FIXTURE(Fixture, "mmu: a program isn't translated in the CPU space")
{
	CHECK(physical(0x00022000, kCpuSpace) == 0x00022000);
}

TEST_CASE("mmu: the tables of the Mac's ROM, for 24 bits")
{
	/* CRP and TC as the IIx loads them: IS = 8, 32K pages, TIA = 4, TIB = 5 */
	TestMemory memory;
	Mmu68030 mmu(memory);
	REQUIRE(mmu.setCRP({kNoLimit | kShortTable, 0x1000}));
	REQUIRE(mmu.setTC(0x80F84500));
	memory.longs[0x1000 + 8 * 4] = 0x40800000 | kM | kU | kPage;
	/* The upper byte has flags */
	const auto t = mmu.translate(0xA0812345, kSupervisorData, Access::Read);
	REQUIRE(t.isValid);
	CHECK(t.physical == 0x40812345);
	CHECK(t.blockMask == 0x000FFFFF);
	CHECK(t.ignoredMask == 0xFF000000);
	CHECK(memory.numWrites == 0);

	/* But the transparent blocks look at them */
	mmu.setTT(0, 0xA0008543); /* reads and writes, user and supervisor */
	const auto transparent = mmu.translate(0xA0812345, kSupervisorData, Access::Read);
	CHECK(transparent.physical == 0xA0812345);
	CHECK(transparent.blockMask == 0x00FFFFFF);
	CHECK(mmu.translate(0xA1812345, kSupervisorData, Access::Read).ignoredMask == 0);
}

TEST_CASE("mmu: transparent blocks (9-57)")
{
	TestMemory memory;
	Mmu68030 mmu(memory);
	REQUIRE(mmu.setCRP({kNoLimit | kPage, 0}));
	const auto isTransparent = [&](uint32_t addr, unsigned fc, bool isWrite)
	{
		mmu.testCache(addr, fc, isWrite);
		return (mmu.status() & Mmu68030::kTransparent) != 0;
	};

	/* $80-$8F, supervisor data, reads only */
	mmu.setTT(1, 0x800F8250);
	CHECK(isTransparent(0x8F123456, kSupervisorData, false));
	CHECK_FALSE(isTransparent(0x90000000, kSupervisorData, false));
	CHECK_FALSE(isTransparent(0x80000000, kSupervisorData, true));
	CHECK_FALSE(isTransparent(0x80000000, kUserData, false));

	/* Writes only, any function code */
	mmu.setTT(1, 0x800F8057);
	CHECK(isTransparent(0x80000000, kUserData, true));
	CHECK_FALSE(isTransparent(0x80000000, kUserData, false));

	/* Not enabled */
	mmu.setTT(1, 0x800F0157);
	CHECK_FALSE(isTransparent(0x80000000, kUserData, true));

	/* A read-modify-write needs RWM */
	REQUIRE(mmu.setCRP({kNoLimit | kShortTable, 0x1000})); /* empty */
	REQUIRE(mmu.setTC(kTC));
	mmu.setTT(0, 0x800F8057);
	CHECK(mmu.translate(0x80000000, kUserData, Access::Write).isValid);
	CHECK_FALSE(mmu.translate(0x80000000, kUserData, Access::ReadModifyWrite).isValid);
	mmu.setTT(0, 0x800F8157);
	CHECK(mmu.translate(0x80000000, kUserData, Access::ReadModifyWrite).isValid);
}

TEST_CASE("mmu: the checks of TC and of the root pointers (9-54, 9-62)")
{
	TestMemory memory;
	Mmu68030 mmu(memory);
	CHECK(mmu.setTC(0x80C0AA00));
	CHECK(mmu.setTC(0x80C0AA0F)); /* after a 0, the others don't count */
	CHECK(mmu.setTC(0x80F84500));
	CHECK_FALSE(mmu.setTC(0x80C0AB00)); /* 33 bits */
	CHECK(mmu.tc() == 0x00C0AB00);		/* loaded, without its E */
	CHECK_FALSE(mmu.setTC(0x8070DC00)); /* 32 bits, but pages of 128 bytes */
	CHECK(mmu.setTC(0x0070DC00));		/* not enabled: no check */
	CHECK(mmu.setTC(0));

	CHECK(mmu.setCRP({kNoLimit | kPage, 0x12345678}));
	CHECK(mmu.crp().table == 0x12345670);
	CHECK_FALSE(mmu.setCRP({kNoLimit | kInvalid, 0x1000}));
	CHECK(mmu.crp().table == 0x1000); /* loaded */
	CHECK_FALSE(mmu.setSRP({kNoLimit | kInvalid, 0x2000}));
	CHECK(mmu.srp().table == 0x2000);
}

TEST_CASE_FIXTURE(Fixture, "mmu: the cache keeps a translation until it's flushed")
{
	memory.longs[kRootTable] = kTableB | kShortTable;
	memory.longs[kTableB] = 0x00100000 | kPage;
	memory.longs[kTableB + 4] = 0x00101000 | kPage;
	const auto both = [&]
	{
		mmu.flushAll();
		memory.longs[kTableB] = 0x00100000 | kPage;
		CHECK(physical(0, kUserData) == 0x00100000);
		CHECK(physical(0, kSupervisorData) == 0x00100000);
		CHECK(physical(0x1000, kUserData) == 0x00101000);
		memory.longs[kTableB] = 0x00200000 | kPage;
		CHECK(physical(0, kUserData) == 0x00100000);
	};

	both();
	mmu.flushAll();
	CHECK(physical(0, kUserData) == 0x00200000);
	CHECK(physical(0, kSupervisorData) == 0x00200000);

	both();
	mmu.flush(kUserData, 7);
	CHECK(physical(0, kUserData) == 0x00200000);
	CHECK(physical(0, kSupervisorData) == 0x00100000);

	both(); /* the user's, data or program */
	mmu.flush(0, 4);
	CHECK(physical(0, kUserData) == 0x00200000);
	CHECK(physical(0, kSupervisorData) == 0x00100000);

	both();
	mmu.flush(kUserData, 7, 0x1000);
	CHECK(physical(0, kUserData) == 0x00100000);
	mmu.flush(kUserData, 7, 0x0FFF);
	CHECK(physical(0, kUserData) == 0x00200000);
	CHECK(physical(0, kSupervisorData) == 0x00100000);

	/* A page that isn't there, for PTEST in the cache only */
	CHECK_FALSE(isAllowed(0x5000, kUserData));
	memory.longs[kTableB + 5 * 4] = 0x00105000 | kPage;
	mmu.testCache(0x5000, kUserData, false);
	CHECK(mmu.status() == (Mmu68030::kBusError | Mmu68030::kInvalid));
	CHECK(physical(0x5000, kUserData) == 0x00105000);
}

TEST_CASE_FIXTURE(Fixture, "mmu: PLOAD, and PTEST in the cache (9-60)")
{
	memory.longs[kRootTable] = kTableB | kShortTable;
	memory.longs[kTableB] = 0x00100000 | kPage;
	mmu.testCache(0, kUserData, false);
	CHECK(mmu.status() == Mmu68030::kInvalid);

	mmu.load(0, kUserData, false);
	CHECK((memory.longs[kTableB] & (kU | kM)) == kU);
	mmu.testCache(0x0FFF, kUserData, false);
	CHECK(mmu.status() == 0);

	mmu.load(0, kUserData, true);
	CHECK((memory.longs[kTableB] & (kU | kM)) == (kU | kM));
	mmu.testCache(0, kUserData, false);
	CHECK(mmu.status() == Mmu68030::kModified);

	mmu.load(0x1000, kUserData, false); /* invalid */
	mmu.testCache(0x1000, kUserData, false);
	CHECK(mmu.status() == (Mmu68030::kBusError | Mmu68030::kInvalid));
}

TEST_CASE_FIXTURE(Fixture, "mmu: PTEST stops at a level (9-60)")
{
	memory.longs[kRootTable] = kTableB | kShortTable;
	memory.longs[kTableB] = 0x00100000 | kPage | kWP;
	CHECK(test(0, kUserData, 1) == 1);
	CHECK(mmu.testTables(0, kUserData, 1) == kRootTable);
	CHECK(test(0, kUserData, 2) == (Mmu68030::kWriteProtected | 2));
}

TEST_CASE_FIXTURE(Fixture, "mmu: tables where there is no memory (9-60)")
{
	memory.longs[kRootTable] = TestMemory::kNothing | kShortTable;
	CHECK_FALSE(isAllowed(0, kSupervisorData));
	CHECK(test(0) == (Mmu68030::kBusError | Mmu68030::kInvalid | 2));
}

TEST_CASE_FIXTURE(Fixture, "mmu: a reset stops it, and keeps the rest (9-15)")
{
	memory.longs[kRootTable] = 0x04000000 | kPage;
	mmu.setTT(0, 0x800F8157);
	CHECK(physical(0) == 0x04000000);
	mmu.reset();
	CHECK_FALSE(mmu.isActive());
	CHECK(physical(0) == 0);
	CHECK(mmu.tc() == (kTC & 0x7FFFFFFF));
	CHECK(mmu.tt(0) == 0x800F0157);
	CHECK(mmu.crp().table == kRootTable);
}
