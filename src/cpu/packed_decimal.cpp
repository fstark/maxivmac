#include "cpu/packed_decimal.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <compare>
#include <vector>

namespace
{

constexpr int kDigits = 17;
constexpr uint32_t kSign = 0x80000000;
constexpr uint32_t kExponentSign = 0x40000000;
constexpr uint32_t kInfinityOrNan = 0x7FFF0000;

/* A positive integer of any size: an extended number can need 16,000 bits */
class BigInt
{
public:
	explicit BigInt(uint64_t value)
		: words_{static_cast<uint32_t>(value), static_cast<uint32_t>(value >> 32)}
	{
		trim();
	}

	bool isZero() const { return words_.empty(); }

	int bitCount() const
	{
		return isZero() ? 0
						: static_cast<int>(words_.size()) * 32 - std::countl_zero(words_.back());
	}

	void multiply(uint32_t factor)
	{
		uint64_t carry = 0;
		for (uint32_t &word : words_)
		{
			carry += uint64_t{word} * factor;
			word = static_cast<uint32_t>(carry);
			carry >>= 32;
		}
		if (carry != 0) words_.push_back(static_cast<uint32_t>(carry));
	}

	void multiplyByPowerOf10(int power)
	{
		constexpr uint32_t kBillion = 1'000'000'000;
		for (; power >= 9; power -= 9)
			multiply(kBillion);
		for (; power > 0; --power)
			multiply(10);
	}

	void shiftLeft(int bits)
	{
		if (isZero()) return;
		multiply(uint32_t{1} << (bits % 32));
		words_.insert(words_.begin(), bits / 32, 0);
	}

	/* other must not be larger */
	void subtract(const BigInt &other)
	{
		int64_t borrow = 0;
		for (size_t i = 0; i < words_.size(); ++i)
		{
			borrow += int64_t{words_[i]} - (i < other.words_.size() ? other.words_[i] : 0);
			words_[i] = static_cast<uint32_t>(borrow);
			borrow >>= 32;
		}
		trim();
	}

	bool operator==(const BigInt &other) const = default;

	std::strong_ordering operator<=>(const BigInt &other) const
	{
		if (words_.size() != other.words_.size()) return words_.size() <=> other.words_.size();
		return std::lexicographical_compare_three_way(words_.rbegin(), words_.rend(),
													  other.words_.rbegin(), other.words_.rend());
	}

private:
	void trim()
	{
		while (!words_.empty() && words_.back() == 0)
			words_.pop_back();
	}

	std::vector<uint32_t> words_; /* the lowest first, no zero at the end */
};

/* A positive number, as an exact fraction */
struct Fraction
{
	BigInt top;
	BigInt bottom;

	void scaleByPowerOf10(int power)
	{
		(power >= 0 ? top : bottom).multiplyByPowerOf10(std::abs(power));
	}
	void scaleByPowerOf2(int power) { (power >= 0 ? top : bottom).shiftLeft(std::abs(power)); }
};

/* What is left after the last digit is a fraction of it, below 1 */
bool RoundsAwayFromZero(Fraction left, bool lastIsOdd, bool isNegative, DecimalRounding rounding)
{
	if (left.top.isZero()) return false;
	switch (rounding)
	{
		case DecimalRounding::ToZero:
			return false;
		case DecimalRounding::Down:
			return isNegative;
		case DecimalRounding::Up:
			return !isNegative;
		case DecimalRounding::Nearest:
			break;
	}
	left.top.shiftLeft(1);
	return left.top > left.bottom || (left.top == left.bottom && lastIsOdd);
}

/* The n for which 10^n <= number < 10^(n+1) */
int DecimalExponent(const Fraction &number)
{
	const int bits = number.top.bitCount() - number.bottom.bitCount();
	/* Never above the answer: the number is at least 2^(bits-1) */
	int exponent = static_cast<int>(std::floor((bits - 1) * std::log10(2.0)));
	Fraction scaled = number;
	scaled.scaleByPowerOf10(-(exponent + 1));
	while (scaled.top >= scaled.bottom)
	{
		++exponent;
		scaled.bottom.multiply(10);
	}
	return exponent;
}

} // namespace

PackedResult ToPackedDecimal(ExtendedReal number, int k, DecimalRounding rounding)
{
	const bool isNegative = (number.signAndExponent & 0x8000) != 0;
	const uint32_t sign = isNegative ? kSign : 0;
	const int binaryExponent = number.signAndExponent & 0x7FFF;

	if (binaryExponent == 0x7FFF)
	{
		/* The highest bit of the mantissa means nothing */
		const bool isInfinity = (number.mantissa << 1) == 0;
		const uint64_t mantissa = isInfinity ? 0 : number.mantissa;
		return {{sign | kInfinityOrNan, static_cast<uint32_t>(mantissa >> 32),
				 static_cast<uint32_t>(mantissa)},
				false,
				false};
	}
	if (number.mantissa == 0) return {{sign, 0, 0}, false, false};

	Fraction left{BigInt(number.mantissa), BigInt(1)};
	left.scaleByPowerOf2(std::max(binaryExponent, 1) - 0x3FFF - 63);

	/* With k <= 0, the last digit is that of 10^k, even if the number is smaller */
	int exponent = DecimalExponent(left);
	if (k <= 0) exponent = std::max(exponent, k);
	const int count = std::min(k > 0 ? k : exponent - k + 1, kDigits);

	left.scaleByPowerOf10(-exponent);
	std::array<uint8_t, kDigits> digits{};
	for (int i = 0; i < count; ++i)
	{
		if (i > 0) left.top.multiply(10);
		for (; left.top >= left.bottom; ++digits[i])
			left.top.subtract(left.bottom);
	}

	const bool inexact = !left.top.isZero();
	if (RoundsAwayFromZero(left, digits[count - 1] % 2 != 0, isNegative, rounding))
	{
		int last = count - 1;
		for (; last >= 0 && digits[last] == 9; --last)
			digits[last] = 0;
		if (last >= 0)
			++digits[last];
		else
		{
			digits[0] = 1;
			++exponent;
		}
	}

	const uint32_t e = std::abs(exponent);
	PackedDecimal packed{};
	packed[0] = sign | (exponent < 0 ? kExponentSign : 0) | (e / 100 % 10) << 24 |
				(e / 10 % 10) << 20 | (e % 10) << 16 | (e / 1000) << 12 | digits[0];
	for (int i = 1; i < kDigits; ++i)
	{
		uint32_t &word = packed[1 + (i - 1) / 8];
		word = word << 4 | digits[i];
	}
	return {packed, inexact, k > kDigits || e > 999};
}

UnpackedResult FromPackedDecimal(const PackedDecimal &packed, DecimalRounding rounding)
{
	const bool isNegative = (packed[0] & kSign) != 0;
	const uint16_t sign = isNegative ? 0x8000 : 0;
	const uint64_t fraction = uint64_t{packed[1]} << 32 | packed[2];

	/* A NaN keeps its bits */
	if ((packed[0] & kInfinityOrNan) == kInfinityOrNan)
		return {{static_cast<uint16_t>(sign | 0x7FFF), fraction}, false};

	/* Digits above 9 count for their value, as in the FPU */
	uint64_t digits = packed[0] & 0xF;
	for (int shift = 60; shift >= 0; shift -= 4)
		digits = digits * 10 + (fraction >> shift & 0xF);
	if (digits == 0) return {{sign, 0}, false};

	const int exponent = static_cast<int>((packed[0] >> 24 & 0xF) * 100 +
										  (packed[0] >> 20 & 0xF) * 10 + (packed[0] >> 16 & 0xF));
	Fraction left{BigInt(digits), BigInt(1)};
	left.scaleByPowerOf10(((packed[0] & kExponentSign) != 0 ? -exponent : exponent) -
						  (kDigits - 1));

	/* Bring it between 1 and 2, then take 64 bits */
	int binaryExponent = left.top.bitCount() - left.bottom.bitCount();
	left.scaleByPowerOf2(-binaryExponent);
	if (left.top < left.bottom)
	{
		left.top.shiftLeft(1);
		--binaryExponent;
	}
	uint64_t mantissa = 0;
	for (int i = 0; i < 64; ++i)
	{
		if (i > 0) left.top.shiftLeft(1);
		const bool isOne = left.top >= left.bottom;
		if (isOne) left.top.subtract(left.bottom);
		mantissa = mantissa << 1 | (isOne ? 1 : 0);
	}

	const bool inexact = !left.top.isZero();
	if (RoundsAwayFromZero(left, mantissa % 2 != 0, isNegative, rounding) && ++mantissa == 0)
	{
		mantissa = uint64_t{1} << 63;
		++binaryExponent;
	}
	return {{static_cast<uint16_t>(sign | (binaryExponent + 0x3FFF)), mantissa}, inexact};
}
