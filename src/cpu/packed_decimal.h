/*
	The packed decimal format of the 68881: 17 digits and an exponent of 3, in 12
	bytes.  See its manual in maxivmac-docs, 3.6 and FMOVE (4-64 to 4-67).

	The arithmetic is exact, and each result is rounded once.  Where the manual
	says nothing, this does like Motorola's own code for the 68040, which has no
	packed decimal (bindec.sa and get_op.sa, in the FPSP).
*/
#pragma once

#include <array>
#include <cstdint>

using PackedDecimal = std::array<uint32_t, 3>;

/* An extended precision number, as in a register of the FPU */
struct ExtendedReal
{
	uint16_t signAndExponent;
	uint64_t mantissa;
};

enum class DecimalRounding
{
	Nearest,
	ToZero,
	Down,
	Up
};

struct PackedResult
{
	PackedDecimal value;
	bool inexact;	   /* INEX2 */
	bool operandError; /* OPERR: k is above 17, or the exponent has 4 digits */
};

/* k from 1 to 17 is the number of digits.  From 0 down to -64, -k is the number of digits
   after the decimal point. */
PackedResult ToPackedDecimal(ExtendedReal number, int k, DecimalRounding rounding);

struct UnpackedResult
{
	ExtendedReal value;
	bool inexact; /* INEX1 */
};

UnpackedResult FromPackedDecimal(const PackedDecimal &packed, DecimalRounding rounding);
