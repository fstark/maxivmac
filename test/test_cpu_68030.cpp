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
		CHECK(m.begin().setA(0, kData).op(kToUserMode[0], kToUserMode[1], op, 0x0000).run()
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
	const Result r = m.begin()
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
