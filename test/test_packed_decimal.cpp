#include <doctest/doctest.h>

#include <cstdio>
#include <string>

#include "cpu/packed_decimal.h"

namespace
{

/* "-1.2346E+4": the digits that aren't 0 at the end, as in the manual */
std::string Text(const PackedDecimal &p)
{
	char digits[18];
	snprintf(digits, sizeof digits, "%X%08X%08X", p[0] & 0xF, p[1], p[2]);
	std::string text = digits;
	while (text.size() > 1 && text.back() == '0')
		text.pop_back();
	if (text.size() > 1) text.insert(1, ".");
	char exponent[8];
	snprintf(exponent, sizeof exponent, "%X", (p[0] >> 12 & 0xF) << 12 | (p[0] >> 16 & 0xFFF));
	return ((p[0] >> 31) != 0 ? "-" : "") + text + ((p[0] >> 30 & 1) != 0 ? "E-" : "E+") + exponent;
}

std::string Text(ExtendedReal number, int k, DecimalRounding rounding = DecimalRounding::Nearest)
{
	return Text(ToPackedDecimal(number, k, rounding).value);
}

void CheckLoads(const PackedDecimal &packed, uint16_t signAndExponent, uint64_t mantissa,
				bool inexact, DecimalRounding rounding = DecimalRounding::Nearest)
{
	const UnpackedResult r = FromPackedDecimal(packed, rounding);
	CHECK(r.value.signAndExponent == signAndExponent);
	CHECK(r.value.mantissa == mantissa);
	CHECK(r.inexact == inexact);
}

constexpr ExtendedReal kExample{0x400C, 0xC0E6'B70E'2C12'AD82}; /* 12345.678765 */
constexpr ExtendedReal kOne{0x3FFF, 0x8000'0000'0000'0000};
constexpr ExtendedReal kTenth{0x3FFB, 0xCCCC'CCCC'CCCC'CCCD};

} // namespace

TEST_CASE("packed decimal: the examples of the manual (4-67)")
{
	CHECK(Text(kExample, -5) == "1.234567877E+4");
	CHECK(Text(kExample, -3) == "1.2345679E+4");
	CHECK(Text(kExample, -1) == "1.23457E+4");
	CHECK(Text(kExample, 0) == "1.2346E+4");
	CHECK(Text(kExample, 1) == "1E+4");
	CHECK(Text(kExample, 3) == "1.23E+4");
	CHECK(Text(kExample, 5) == "1.2346E+4");
}

TEST_CASE("packed decimal: a negative k names the last digit, even above the number")
{
	CHECK(Text(kTenth, 0) == "0E+0");
	CHECK(Text(kTenth, -1) == "1E-1");
	CHECK(Text({0x3FFE, 0x8000'0000'0000'0001}, 0) == "1E+0"); /* just above 0.5 */
	CHECK(Text({0x3FFE, 0x8000'0000'0000'0000}, 0) == "0E+0"); /* 0.5: to even */
	CHECK(Text(kTenth, 0, DecimalRounding::Up) == "1E+0");
}

TEST_CASE("packed decimal: rounding")
{
	constexpr ExtendedReal kTwoAndHalf{0x4000, 0xA000'0000'0000'0000};
	constexpr ExtendedReal kMinusTwoAndHalf{0xC000, 0xA000'0000'0000'0000};
	CHECK(Text(kTwoAndHalf, 1) == "2E+0");
	CHECK(Text(kTwoAndHalf, 1, DecimalRounding::Up) == "3E+0");
	CHECK(Text(kTwoAndHalf, 1, DecimalRounding::Down) == "2E+0");
	CHECK(Text(kTwoAndHalf, 1, DecimalRounding::ToZero) == "2E+0");
	CHECK(Text(kMinusTwoAndHalf, 1, DecimalRounding::Up) == "-2E+0");
	CHECK(Text(kMinusTwoAndHalf, 1, DecimalRounding::Down) == "-3E+0");

	/* 9.5 becomes 10 */
	const PackedResult r =
		ToPackedDecimal({0x4002, 0x9800'0000'0000'0000}, 1, DecimalRounding::Nearest);
	CHECK(Text(r.value) == "1E+1");
	CHECK(r.inexact);
	CHECK_FALSE(ToPackedDecimal(kOne, 17, DecimalRounding::Nearest).inexact);
}

TEST_CASE("packed decimal: errors that a store reports")
{
	CHECK_FALSE(ToPackedDecimal(kTenth, 17, DecimalRounding::Nearest).operandError);
	const PackedResult r = ToPackedDecimal(kTenth, 18, DecimalRounding::Nearest);
	CHECK(r.operandError);
	CHECK(Text(r.value) == "1E-1");
	/* Never for a negative k, even if the number has more digits */
	CHECK_FALSE(ToPackedDecimal(kExample, -64, DecimalRounding::Nearest).operandError);

	/* The largest number: its exponent has four digits */
	const PackedResult max =
		ToPackedDecimal({0x7FFE, 0xFFFF'FFFF'FFFF'FFFF}, 5, DecimalRounding::Nearest);
	CHECK(max.operandError);
	CHECK(Text(max.value) == "1.1897E+4932");
}

TEST_CASE("packed decimal: zeros, infinities and NaNs")
{
	const auto store = [](ExtendedReal number)
	{ return ToPackedDecimal(number, 17, DecimalRounding::Nearest).value; };
	CHECK(store({0x0000, 0}) == PackedDecimal{0, 0, 0});
	CHECK(store({0x8000, 0}) == PackedDecimal{0x80000000, 0, 0});
	CHECK(store({0x7FFF, 0}) == PackedDecimal{0x7FFF0000, 0, 0});
	CHECK(store({0xFFFF, 0x8000'0000'0000'0000}) == PackedDecimal{0xFFFF0000, 0, 0});
	CHECK(store({0x7FFF, 0xC000'0000'1234'5678}) ==
		  PackedDecimal{0x7FFF0000, 0xC0000000, 0x12345678});

	CheckLoads({0x01230000, 0, 0}, 0x0000, 0, false);
	CheckLoads({0x80000000, 0, 0}, 0x8000, 0, false);
	CheckLoads({0xFFFF0000, 0, 0}, 0xFFFF, 0, false);
	CheckLoads({0x7FFF0000, 0xC0000000, 0x12345678}, 0x7FFF, 0xC000'0000'1234'5678, false);
}

TEST_CASE("packed decimal: loading a number")
{
	CheckLoads({0x00000001, 0, 0}, kOne.signAndExponent, kOne.mantissa, false);
	/* 0.1, written in two ways: 1E-1 and 0.1E+0 */
	CheckLoads({0x40010001, 0, 0}, kTenth.signAndExponent, kTenth.mantissa, true);
	CheckLoads({0x00000000, 0x10000000, 0}, kTenth.signAndExponent, kTenth.mantissa, true);
	CheckLoads({0x40010001, 0, 0}, kTenth.signAndExponent, kTenth.mantissa - 1, true,
			   DecimalRounding::ToZero);
	/* The bits that mean nothing are ignored */
	CheckLoads({0x0000FFF1, 0, 0}, kOne.signAndExponent, kOne.mantissa, false);
}
