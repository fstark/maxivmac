/*
	test_cpu_68030.cpp — What a 68030 does and a 68020 doesn't.

	The expected results are from the MC68030 User's Manual: the page numbers are its own.
*/

#include "bare_machine.h"

#include <doctest/doctest.h>

namespace
{

constexpr int kIllegal = 4, kPrivilege = 8, kLineF = 11, kFormatError = 14;

/* MOVE #0,SR: to user mode */
constexpr uint16_t kToUserMode[] = {0x46FC, 0x0000};

} // namespace

TEST_CASE("68030: the CACR has a data cache, and the bits that clear are read as 0 (6-20)")
{
	/* MOVEC D0,CACR ; MOVEC CACR,D1 */
	const auto written = [](CpuKind cpu, uint32_t v)
	{
		BareMachine m(cpu);
		return m.begin().setD(0, v).op({0x4E7B, 0x0002, 0x4E7A, 0x1002}).run().d[1];
	};
	CHECK(written(CpuKind::M68030, 0xFFFFFFFF) == 0x3313);
	CHECK(written(CpuKind::M68030, 0x2909) == 0x2101); /* the test of the Mac's ROM: bit 8 */
	CHECK(written(CpuKind::M68020, 0xFFFFFFFF) == 0x0003);
}

TEST_CASE("68030: the CAAR keeps the whole address (6-22)")
{
	/* MOVEC D0,CAAR ; MOVEC CAAR,D1 */
	BareMachine m(CpuKind::M68030);
	CHECK(m.begin().setD(0, 0x12345678).op({0x4E7B, 0x0802, 0x4E7A, 0x1802}).run().d[1] ==
		  0x12345678);
}

TEST_CASE("68030: CALLM and RTM are illegal (12-4)")
{
	BareMachine m(CpuKind::M68030);
	CHECK(m.begin().op({0x06D0, 0x0008}).run().exception == kIllegal); /* CALLM #8,(A0) */
	CHECK(m.begin().op({0x06CA}).run().exception == kIllegal);		   /* RTM A2 */
	CHECK(m.begin().op({0x06C2}).run().exception == kIllegal);		   /* RTM D2 */
	/* ADDI.L #0,D0, just before them */
	CHECK(m.begin().op({0x0680, 0x0000, 0x0000}).run().exception == 0);
}

TEST_CASE("68030: the instructions of the 68851 that it doesn't have (9-64)")
{
	/* PBBS, PDBBS, PSBS (A0), PTRAPBS, PSAVE (A0), PRESTORE (A0) */
	for (uint16_t op : {0xF080, 0xF048, 0xF050, 0xF07C, 0xF110, 0xF150})
	{
		CAPTURE(op);
		BareMachine m(CpuKind::M68030);
		CHECK(m.begin().setA(0, kData).op({op, 0x0000}).run().exception == kLineF);
		CHECK(m.begin()
				  .setA(0, kData)
				  .op(kToUserMode[0], kToUserMode[1], op, 0x0000)
				  .run()
				  .exception == kPrivilege);

		BareMachine m68020(CpuKind::M68020);
		CHECK(m68020.begin().op(kToUserMode[0], kToUserMode[1], op, 0x0000).run().exception ==
			  kLineF);
	}
	/* Another coprocessor, 2 */
	BareMachine m(CpuKind::M68030);
	CHECK(m.begin().op(kToUserMode[0], kToUserMode[1], 0xF400, 0x0000).run().exception == kLineF);
}

TEST_CASE("68030: FSAVE writes the longer frame of a 68882")
{
	BareMachine m(CpuKind::M68030, true);
	/* FMOVE.L D0,FP0 ; FSAVE -(A2) ; MOVE.L (A2),D3 ; FRESTORE (A2)+ ; FMOVE.L FP0,D1 */
	Result r = m.begin()
				   .setA(2, kData + 128)
				   .setD(0, 1234)
				   .op({0xF200, 0x4000, 0xF322, 0x2612, 0xF35A, 0xF201, 0x6000})
				   .run();
	REQUIRE(r.exception == 0);
	CHECK(r.d[1] == 1234);
	CHECK(r.d[3] == 0x1F380000);
	CHECK(r.a[2] == kData + 128);
	/* The flags are its last long: nothing is pending */
	CHECK(m.longAt(kData + 128 - 60 + 0x38) == 0x7C00FFFF);

	/* The frame of a 68881 */
	m.long_(kData, 0x1F180000);
	r = m.begin().setA(2, kData).op({0xF35A}).run();
	CHECK(r.exception == kFormatError);
	CHECK(r.a[2] == kData);
}

TEST_CASE("68030: the exceptional operand of a 68882 is 32 bytes further")
{
	BareMachine m(CpuKind::M68030, true);
	/* FMOVE.L #$0400,FPCR ; FDIV.L D0,FP0, 1/0: it's pending until the next one ; FSAVE -(A2) */
	const Result r =
		m.begin()
			.setA(2, kData + 128)
			.setD(0, 0)
			.setD(1, 1)
			.op({0xF23C, 0x9000, 0x0000, 0x0400, 0xF201, 0x4000, 0xF200, 0x4020, 0xF322})
			.run();
	REQUIRE(r.exception == 0);
	const uint32_t frame = kData + 128 - 60;
	CHECK((m.longAt(frame + 0x38) & 0x08000000) == 0); /* pending */
	CHECK(m.longAt(frame + 0x28) == 0);				   /* the divisor */
	CHECK(m.longAt(frame + 0x2C) == 0);
}

/* ── The instructions of the MMU ──────────────────────── */

namespace
{

constexpr uint32_t kTable = 0x1E000;

/* 32 pages of 4K, that are where they are: IS = 15, TIA = 5 */
void mapAll(BareMachine &m)
{
	for (uint32_t page = 0; page < 32; page++)
		m.long_(kTable + page * 4, (page << 12) | 1);
	m.long_(kData, 0x7FFF0002);
	m.long_(kData + 4, kTable);
	m.long_(kData + 8, 0x80CF5000);
}

} // namespace

TEST_CASE("68030: PMOVE to a register and back (9-52 to 9-60)")
{
	struct Case
	{
		uint16_t load, store;
		uint32_t value, expected;
	};
	/* TC, TT0 and TT1: what doesn't exist is read as 0 */
	for (const Case &c : {Case{0x4000, 0x4200, 0x03C0AA00, 0x03C0AA00},
						  Case{0x4000, 0x4200, 0x7FFFFFFF, 0x03FFFFFF},
						  Case{0x0800, 0x0A00, 0xFFFF7FFF, 0xFFFF0777},
						  Case{0x0C00, 0x0E00, 0x12340777, 0x12340777}})
	{
		CAPTURE(c.load);
		BareMachine m(CpuKind::M68030);
		m.long_(kData, c.value);
		/* PMOVE (A0),reg ; PMOVE reg,4(A0) ; MOVE.L 4(A0),D0 */
		const Result r = m.begin()
							 .setA(0, kData)
							 .op({0xF010, c.load, 0xF028, c.store, 0x0004, 0x2028, 0x0004})
							 .run();
		CHECK(r.exception == 0);
		CHECK(r.d[0] == c.expected);
	}

	/* CRP and SRP: 8 bytes */
	for (const uint16_t load : {0x4C00, 0x4800})
	{
		CAPTURE(load);
		BareMachine m(CpuKind::M68030);
		m.long_(kData, 0x7FFFFFFE);
		m.long_(kData + 4, 0x12345678);
		const uint16_t store = load | 0x0200;
		const Result r = m.begin()
							 .setA(0, kData)
							 .op({0xF010, load, 0xF028, store, 0x0008, 0x4CE8, 0x0003, 0x0008})
							 .run();
		CHECK(r.exception == 0);
		CHECK(r.d[0] == 0x7FFF0002);
		CHECK(r.d[1] == 0x12345670);
	}

	/* MMUSR: 2 bytes */
	BareMachine m(CpuKind::M68030);
	m.word_(kData, 0xFFFF);
	const Result r =
		m.begin().setA(0, kData).op({0xF010, 0x6000, 0xF028, 0x6200, 0x0002, 0x2010}).run();
	CHECK(r.d[0] == 0xFFFFEE47);
}

TEST_CASE("68030: the MMU's instructions that are refused (9-64, 9-65)")
{
	BareMachine m(CpuKind::M68030);
	mapAll(m);
	const auto exception = [&m](std::initializer_list<uint16_t> code)
	{ return m.begin().setA(0, kData).setD(0, 5).op(code).run().exception; };

	/* PMOVE TC with D0, A0, (A0)+, -(A0), d16(PC) and an immediate */
	for (const uint16_t op : {0xF000, 0xF008, 0xF018, 0xF020, 0xF03A, 0xF03C})
	{
		CAPTURE(op);
		CHECK(exception({op, 0x4200, 0x0000, 0x0000}) == kLineF);
	}
	/* A register that isn't there, and PTEST of the cache with a register for the address */
	CHECK(exception({0xF010, 0x4400}) == kLineF);
	CHECK(exception({0xF010, 0x8110}) == kLineF);
	CHECK(exception({0xF010, 0xA000}) == kLineF);
	/* PVALID and PFLUSHR, of the 68851 */
	CHECK(exception({0xF010, 0x2800}) == kLineF);
	/* The PC of the exception is that of the instruction */
	const Result r = m.begin().setA(0, kData).op({0xF018, 0x4200}).run();
	CHECK(m.longAt(r.a[7] + 2) == kCode + 6);

	/* All are for the supervisor */
	for (const uint16_t extra : {0x4200, 0x2400, 0x2010, 0x8010, 0x3010})
	{
		CAPTURE(extra);
		CHECK(exception({kToUserMode[0], kToUserMode[1], 0xF010, extra}) == kPrivilege);
	}
}

TEST_CASE("68030: a wrong TC or root pointer (9-62, 8-33)")
{
	BareMachine m(CpuKind::M68030);
	m.long_(kData, 0x80C0AB00); /* 33 bits */
	Result r = m.begin().setA(0, kData).op({0xF010, 0x4000}).run();
	CHECK(r.exception == 56);
	/* Format 2: the next instruction, and this one */
	CHECK(m.wordAt(r.a[7] + 6) == 0x2000 + 56 * 4);
	CHECK(m.longAt(r.a[7] + 2) == kCode + 6 + 4);
	CHECK(m.longAt(r.a[7] + 8) == kCode + 6);

	m.long_(kData, 0x7FFF0000);
	CHECK(m.begin().setA(0, kData).op({0xF010, 0x4C00}).run().exception == 56);
	CHECK(m.begin().setA(0, kData).op({0xF010, 0x4800}).run().exception == 56);
}

TEST_CASE("68030: PTEST gives the address of the descriptor (9-64)")
{
	BareMachine m(CpuKind::M68030);
	mapAll(m);
	m.long_(kTable + 5 * 4, 0x00005000); /* not there */
	m.long_(kTable + 6 * 4, 0x00006005); /* protected */
	const auto test = [&m](uint32_t addr, uint16_t op)
	{
		m.begin().setA(0, kData).setA(1, addr).setA(2, 0x1111).setD(0, 0);
		m.op({0xF010, 0x4C00, 0xF028, 0x4000, 0x0008});				/* PMOVE (A0),CRP ; 8(A0),TC */
		m.op({0xF011, op, 0xF028, 0x6200, 0x0040, 0x3028, 0x0040}); /* PTEST ; MMUSR to D0 */
		return m.run();
	};
	/* PTESTR #5,(A1),#7,A2 */
	Result r = test(0x4123, 0x9F55);
	CHECK(r.a[2] == kTable + 4 * 4);
	CHECK((r.d[0] & 0xFFFF) == 0x0001); /* 1 level */
	r = test(0x5123, 0x9F55);
	CHECK(r.a[2] == kTable + 5 * 4);
	CHECK((r.d[0] & 0xFFFF) == 0x0401);
	r = test(0x6123, 0x9F55);
	CHECK((r.d[0] & 0xFFFF) == 0x0801);
	/* #0: in the cache, where the page of the program is, but not this one */
	CHECK((test(0x6123, 0x8215).d[0] & 0xFFFF) == 0x0400);
	CHECK((test(kCode, 0x8216).d[0] & 0xFFFF) == 0x0000);
}

TEST_CASE("68030: the page of an address can change, after a PFLUSH or a PLOAD (9-64)")
{
	/* The code reads $5000, moves the page to $6000, and reads again */
	const auto readTwice = [](std::initializer_list<uint16_t> between)
	{
		BareMachine m(CpuKind::M68030);
		mapAll(m);
		m.long_(0x5000, 0x55555555);
		m.long_(0x6000, 0x66666666);
		m.begin().setA(0, kData).setA(1, 0x5000).setA(2, kTable + 5 * 4);
		m.op({0xF010, 0x4C00, 0xF028, 0x4000, 0x0008});
		m.op({0x2011, 0x24BC, 0x0000, 0x6001}); /* MOVE.L (A1),D0 ; MOVE.L #$6001,(A2) */
		m.op(between);
		m.op({0x2211});
		const Result r = m.run();
		CHECK(r.exception == 0);
		CHECK(r.d[0] == 0x55555555);
		return r.d[1];
	};
	CHECK(readTwice({}) == 0x55555555);
	CHECK(readTwice({0xF000, 0x2400}) == 0x66666666);		  /* PFLUSHA */
	CHECK(readTwice({0xF000, 0x30F5}) == 0x66666666);		  /* PFLUSH #5,#7 */
	CHECK(readTwice({0xF000, 0x30F1}) == 0x55555555);		  /* PFLUSH #1,#7 */
	CHECK(readTwice({0xF011, 0x38F5}) == 0x66666666);		  /* PFLUSH #5,#7,(A1) */
	CHECK(readTwice({0xF010, 0x38F5}) == 0x55555555);		  /* of another address */
	CHECK(readTwice({0xF011, 0x2215}) == 0x66666666);		  /* PLOADR #5,(A1) */
	CHECK(readTwice({0xF028, 0x4000, 0x0008}) == 0x66666666); /* PMOVE 8(A0),TC */
	CHECK(readTwice({0xF028, 0x4100, 0x0008}) == 0x55555555); /* PMOVEFD */
}

TEST_CASE("68030: the used and modified bits of what the program does")
{
	BareMachine m(CpuKind::M68030);
	mapAll(m);
	m.begin().setA(0, kData).setA(1, 0x5000).setA(2, 0x6000);
	m.op({0xF010, 0x4C00, 0xF028, 0x4000, 0x0008});
	/* MOVE.L (A1),D0 ; MOVE.L (A2),D0 ; MOVE.L D0,(A2) */
	m.op({0x2011, 0x2012, 0x2480});
	CHECK(m.run().exception == 0);
	CHECK(m.longAt(kTable + 5 * 4) == 0x5009);
	CHECK(m.longAt(kTable + 6 * 4) == 0x6019);
	CHECK(m.longAt(kTable + 7 * 4) == 0x7001);
	CHECK((m.longAt(kTable + (kCode >> 12) * 4) & 0x18) == 0x08);
}

TEST_CASE("68030: MOVES uses the tables of its function code")
{
	/* SRE: the supervisor has its own.  The user's page 5 is at $6000. */
	BareMachine m(CpuKind::M68030);
	mapAll(m);
	constexpr uint32_t kUserTable = 0x1F000;
	for (uint32_t page = 0; page < 32; page++)
		m.long_(kUserTable + page * 4, 0);
	m.long_(kUserTable + 5 * 4, 0x6001);
	m.long_(kData + 8, 0x82CF5000);
	m.long_(kData + 12, 0x7FFF0002);
	m.long_(kData + 16, kUserTable);
	m.long_(0x5000, 0x55555555);
	m.long_(0x6000, 0x66666666);
	m.begin().setA(0, kData).setA(1, 0x5000).setD(1, 1).setD(4, 0x44444444);
	/* PMOVE (A0),SRP ; 12(A0),CRP ; 8(A0),TC */
	m.op({0xF010, 0x4800, 0xF028, 0x4C00, 0x000C, 0xF028, 0x4000, 0x0008});
	/* MOVEC D1,SFC ; MOVEC D1,DFC ; MOVES.L (A1),D2 ; MOVE.L (A1),D3 ; MOVES.L D4,(A1) */
	m.op({0x4E7B, 0x1000, 0x4E7B, 0x1001, 0x0E91, 0x2000, 0x2611, 0x0E91, 0x4800});
	const Result r = m.run();
	CHECK(r.exception == 0);
	CHECK(r.d[2] == 0x66666666);
	CHECK(r.d[3] == 0x55555555);
	CHECK(m.longAt(0x6000) == 0x44444444);
	CHECK(m.longAt(0x5000) == 0x55555555);

	/* A word to an address register is extended, a byte to a data register isn't */
	m.word_(0x6000, 0x8001);
	m.begin().setA(0, kData).setA(1, 0x5000).setD(1, 1).setD(4, 0x44444444);
	m.op({0xF010, 0x4800, 0xF028, 0x4C00, 0x000C, 0xF028, 0x4000, 0x0008});
	m.op({0x4E7B, 0x1000, 0x0E51, 0xB000, 0x0E11, 0x4000});
	const Result r2 = m.run();
	CHECK(r2.a[3] == 0xFFFF8001);
	CHECK(r2.d[4] == 0x44444480);
}

TEST_CASE("68030: in the CPU space, only the FPU answers")
{
	for (const bool hasFpu : {false, true})
	{
		CAPTURE(hasFpu);
		BareMachine m(CpuKind::M68030, hasFpu);
		/* MOVEC D1,SFC ; MOVES.W $22000.L,D0: a register of the coprocessor 1 */
		CHECK(m.begin()
				  .setD(1, 7)
				  .op({0x4E7B, 0x1000, 0x0E79, 0x0000, 0x0002, 0x2000})
				  .run()
				  .exception == (hasFpu ? 0 : 2));
		CHECK(m.begin()
				  .setD(1, 7)
				  .op({0x4E7B, 0x1000, 0x0E79, 0x0000, 0x0002, 0x4000})
				  .run()
				  .exception == 2);
	}
}
