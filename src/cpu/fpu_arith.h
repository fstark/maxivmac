#pragma once

/*
	What the instructions of the 68881 compute, and the errors they report.
	(included by m68k.cpp)

	The library in fpu_math.h calculates; this file adds the rules of the
	68881: operands that are zeros, infinities or NaNs, the final rounding to
	the precision that the program chose, and the exceptions.

	It follows the MC68881/MC68882 User's Manual: 4.3 to 4.5, 6.1, and the
	operation table of each instruction.  Where the manual says nothing, it
	does like Motorola's own code for the 68040 (FPSP).

	An extended number whose exponent field is 0 is worth 2^-16383 * 0.f (3.6),
	half of what it is on an Intel chip, and in the library.  So the library
	never gets one: see FpuLifted.
*/

/* ── The exceptions ───────────────────────────────────── */

/* Their bits in the EXC byte of the FPSR, and in the ENABLE byte of the FPCR */
static constexpr uint32_t kFpuBranchOnUnordered = 0x8000; /* BSUN */
static constexpr uint32_t kFpuSignalingNaN = 0x4000;	  /* SNAN */
static constexpr uint32_t kFpuOperandError = 0x2000;	  /* OPERR */
static constexpr uint32_t kFpuOverflow = 0x1000;		  /* OVFL */
static constexpr uint32_t kFpuUnderflow = 0x0800;		  /* UNFL */
static constexpr uint32_t kFpuDivideByZero = 0x0400;	  /* DZ */
static constexpr uint32_t kFpuInexact = 0x0200;			  /* INEX2 */
static constexpr uint32_t kFpuInexactDecimal = 0x0100;	  /* INEX1 */
static constexpr uint32_t kFpuAllExceptions = 0xFF00;

struct FpuResult
{
	myfpr value;
	uint32_t exceptions = 0;
	/* What an exception handler finds in the frame of FSAVE */
	myfpr exceptionalOperand{};
};

/* ── Numbers ──────────────────────────────────────────── */

/*
	A number before its last rounding, as the 68881 has it internally: its
	exponent can be out of range, and `rest` has the bits after the mantissa.
	The highest bit of the mantissa is worth 2^(exponent - 0x3FFF).
*/
struct FpuUnrounded
{
	bool isNegative = false;
	int32_t exponent = 0;
	uint64_t mantissa = 0;
	uint64_t rest = 0;
};

struct FpuFormat
{
	int mantissaBits;
	int32_t minExponent; /* of a normal number */
	int32_t maxExponent;
};

static constexpr FpuFormat kFpuSingle = {24, 0x3F81, 0x407E};
static constexpr FpuFormat kFpuDouble = {53, 0x3C01, 0x43FE};
static constexpr FpuFormat kFpuExtended = {64, 0, 0x7FFE};
/* FSGLMUL and FSGLDIV: a short mantissa, but any exponent */
static constexpr FpuFormat kFpuSingleMantissa = {24, 0, 0x7FFE};

static constexpr uint64_t kFpuTopBit = 0x8000000000000000u;
static constexpr uint64_t kFpuQuietBit = 0x4000000000000000u;
static constexpr int32_t kFpuExponentBias = 0x3FFF;

/* For a result whose exponent doesn't even fit in the 68881 */
static constexpr int32_t kFpuFarTooLarge = 0x20000;
static constexpr int32_t kFpuFarTooSmall = -0x20000;

static bool FpuIsFinite(const myfpr &x)
{
	return (x.high & 0x7FFF) != 0x7FFF;
}

static bool FpuIsNaN(const myfpr &x)
{
	return !FpuIsFinite(x) && (x.low << 1) != 0;
}

static bool FpuIsInfinity(const myfpr &x)
{
	return !FpuIsFinite(x) && (x.low << 1) == 0;
}

static bool FpuIsZero(const myfpr &x)
{
	return FpuIsFinite(x) && x.low == 0;
}

static bool FpuIsNegative(const myfpr &x)
{
	return (x.high & 0x8000) != 0;
}

static bool FpuIsSignalingNaN(const myfpr &x)
{
	return FpuIsNaN(x) && (x.low & kFpuQuietBit) == 0;
}

static myfpr FpuQuiet(myfpr x)
{
	if (FpuIsNaN(x)) x.low |= kFpuQuietBit;
	return x;
}

static myfpr FpuZero(bool isNegative)
{
	return packFloatx80(isNegative, 0, 0);
}

static myfpr FpuInfinity(bool isNegative)
{
	return packFloatx80(isNegative, 0x7FFF, 0);
}

static myfpr FpuOne(bool isNegative)
{
	return packFloatx80(isNegative, kFpuExponentBias, kFpuTopBit);
}

/* Shifts out the leading zeros */
static FpuUnrounded FpuNormalized(FpuUnrounded x)
{
	if (x.mantissa == 0)
	{
		if (x.rest == 0) return x;
		x.mantissa = x.rest;
		x.rest = 0;
		x.exponent -= 64;
	}
	const int shift = std::countl_zero(x.mantissa);
	if (shift != 0)
	{
		x.mantissa = (x.mantissa << shift) | (x.rest >> (64 - shift));
		x.rest <<= shift;
		x.exponent -= shift;
	}
	return x;
}

static FpuUnrounded FpuUnpacked(const myfpr &x)
{
	return FpuNormalized({FpuIsNegative(x), x.high & 0x7FFF, x.low, 0});
}

/* Is |x| above |y|?  Both are finite */
static bool FpuIsLarger(const myfpr &x, const myfpr &y)
{
	const FpuUnrounded a = FpuUnpacked(x), b = FpuUnpacked(y);
	if (a.mantissa == 0 || b.mantissa == 0) return a.mantissa != 0;
	return a.exponent != b.exponent ? a.exponent > b.exponent : a.mantissa > b.mantissa;
}

/* ── Rounding ─────────────────────────────────────────── */

static FpuFormat FpuChosenFormat()
{
	switch ((myfp_env.FPCR >> 6) & 3)
	{
		case 1:
			return kFpuSingle;
		case 2:
			return kFpuDouble;
		default:
			return kFpuExtended;
	}
}

/* Rounds the mantissa in the current mode, and says if bits were lost */
static bool FpuRoundMantissa(FpuUnrounded &x, int bits)
{
	/* What is lost, as a fraction of the last bit that stays: `lost` halves it exactly at the
	   top bit, and `sticky` stands for all that comes after */
	const uint64_t unit = uint64_t{1} << (64 - bits);
	const uint64_t mask = unit - 1;
	const uint64_t lost = bits == 64 ? x.rest : (x.mantissa & mask) << bits;
	const bool sticky = bits != 64 && x.rest != 0;
	x.mantissa &= ~mask;
	x.rest = 0;
	if (lost == 0 && !sticky) return false;

	bool isIncremented = false;
	switch (float_rounding_mode)
	{
		case float_round_nearest_even:
			isIncremented =
				lost > kFpuTopBit || (lost == kFpuTopBit && (sticky || (x.mantissa & unit) != 0));
			break;
		case float_round_down:
			isIncremented = x.isNegative;
			break;
		case float_round_up:
			isIncremented = !x.isNegative;
			break;
	}
	if (isIncremented)
	{
		x.mantissa += unit;
		if (x.mantissa == 0)
		{
			x.mantissa = kFpuTopBit;
			x.exponent++;
		}
	}
	return true;
}

/* 6.1.4 and 6.1.5: the exponent is moved by $6000 to fit in 15 bits, or is 0 if it still
   doesn't.  A result that goes to memory fits as it is. */
static myfpr FpuOutOfRangeOperand(FpuUnrounded x, int bits, int32_t bias)
{
	const bool fits =
		x.exponent - kFpuExponentBias <= 0xA000 && x.exponent - kFpuExponentBias > 0x6001 - 0x10000;
	FpuRoundMantissa(x, bits);
	return packFloatx80(x.isNegative, fits ? (x.exponent + bias) & 0x7FFF : 0, x.mantissa);
}

/* 6.1: "This intermediate result is checked for underflow, rounded, and checked for overflow" */
static FpuResult FpuRound(FpuUnrounded x, const FpuFormat &format, bool isToMemory = false)
{
	x = FpuNormalized(x);
	if (x.mantissa == 0) return {FpuZero(x.isNegative)};

	const FpuUnrounded unrounded = x;
	const int operandBits = isToMemory ? format.mantissaBits : 64;
	FpuResult result{};

	if (x.exponent < format.minExponent)
	{
		result.exceptions |= kFpuUnderflow;
		result.exceptionalOperand =
			FpuOutOfRangeOperand(unrounded, operandBits, isToMemory ? 0 : 0x6000);
		const int32_t shift = std::min(format.minExponent - x.exponent, 200);
		shift64ExtraRightJamming(x.mantissa, x.rest, static_cast<int16_t>(shift), &x.mantissa,
								 &x.rest);
		x.exponent = format.minExponent;
	}
	if (FpuRoundMantissa(x, format.mantissaBits)) result.exceptions |= kFpuInexact;

	if (x.exponent > format.maxExponent)
	{
		result.exceptions |= kFpuOverflow;
		result.exceptionalOperand =
			FpuOutOfRangeOperand(unrounded, operandBits, isToMemory ? 0 : -0x6000);
		const bool isLargest =
			float_rounding_mode == float_round_to_zero ||
			float_rounding_mode == (x.isNegative ? float_round_up : float_round_down);
		result.value = isLargest ? packFloatx80(x.isNegative, format.maxExponent,
												~uint64_t{0} << (64 - format.mantissaBits))
								 : FpuInfinity(x.isNegative);
		return result;
	}

	/* A denormalized number, in single or double precision, is a normal one in extended */
	if (format.minExponent > 0) x = FpuNormalized(x);
	const bool isNormal = (x.mantissa & kFpuTopBit) != 0;
	result.value = packFloatx80(x.isNegative, isNormal ? x.exponent : 0, x.mantissa);
	return result;
}

static FpuResult FpuRounded(const myfpr &x)
{
	if (!FpuIsFinite(x)) return {FpuInfinity(FpuIsNegative(x))};
	return FpuRound(FpuUnpacked(x), FpuChosenFormat());
}

/* ── Operations with a special result ─────────────────── */

static FpuResult FpuOperandErrorResult(const myfpr &source)
{
	return {packFloatx80(0, 0x7FFF, ~uint64_t{0}), kFpuOperandError, source};
}

static FpuResult FpuDivideByZeroResult(const myfpr &source, bool isNegative)
{
	return {FpuInfinity(isNegative), kFpuDivideByZero, source};
}

static bool FpuHasTwoOperands(uint16_t operation)
{
	return (operation >= 0x20 && operation <= 0x28) || operation == 0x38;
}

static bool FpuIsSinCos(uint16_t operation)
{
	return (operation & 0x78) == 0x30;
}

/* 4.5.4: a NaN is the result, and the one in the destination goes first */
static FpuResult FpuNaNResult(uint16_t operation, const myfpr &destination, const myfpr &source)
{
	const bool hasTwo = FpuHasTwoOperands(operation);
	FpuResult result{FpuQuiet(hasTwo && FpuIsNaN(destination) ? destination : source)};
	if (FpuIsSignalingNaN(source) || (hasTwo && FpuIsSignalingNaN(destination)))
	{
		result.exceptions = kFpuSignalingNaN;
		result.exceptionalOperand = source;
	}
	return result;
}

/* ── Arithmetic ───────────────────────────────────────── */

typedef floatx80 (*FpuLibraryFunction)(floatx80, floatx80);

static constexpr int32_t kFpuLift = 0x200;

/* A number near the smallest ones, multiplied by 2^$200: the library is then right about it */
static myfpr FpuLifted(const myfpr &x)
{
	if (FpuIsZero(x)) return x;
	const FpuUnrounded number = FpuUnpacked(x);
	return packFloatx80(number.isNegative, number.exponent + kFpuLift, number.mantissa);
}

static bool FpuNeedsLift(const myfpr &x)
{
	return (x.high & 0x7FFF) < kFpuLift;
}

/* The library says what it had before it rounded: that is exact, so the result is rounded once,
   to the right precision.  `lift` is what the operands added to its exponent. */
static FpuResult FpuBasic(FpuLibraryFunction calculate, const myfpr &destination,
						  const myfpr &source, const FpuFormat &format, int32_t lift = 0)
{
	s_unrounded.isSet = false;
	const myfpr value = calculate(destination, source);
	if (FpuIsNaN(value)) return FpuOperandErrorResult(source);
	if (!s_unrounded.isSet && !FpuIsFinite(value)) return {FpuInfinity(FpuIsNegative(value))};

	FpuUnrounded unrounded = FpuUnpacked(value);
	if (s_unrounded.isSet)
		unrounded = {s_unrounded.sign != 0, s_unrounded.exponent, s_unrounded.mantissa,
					 s_unrounded.rest};
	unrounded.exponent -= lift;
	return FpuRound(unrounded, format);
}

static FpuResult FpuAdd(const myfpr &destination, const myfpr &source, const FpuFormat &format)
{
	/* Next to a large number, only the sign of a tiny one counts */
	const bool isLarge = (destination.high & 0x7FFF) >= 0x4000 || (source.high & 0x7FFF) >= 0x4000;
	if (isLarge || (!FpuNeedsLift(destination) && !FpuNeedsLift(source)))
		return FpuBasic(floatx80_add, destination, source, format);
	return FpuBasic(floatx80_add, FpuLifted(destination), FpuLifted(source), format, kFpuLift);
}

static FpuResult FpuMultiply(myfpr destination, myfpr source, const FpuFormat &format)
{
	int32_t lift = 0;
	for (myfpr *operand : {&destination, &source})
	{
		if (!FpuNeedsLift(*operand)) continue;
		*operand = FpuLifted(*operand);
		lift += kFpuLift;
	}
	return FpuBasic(floatx80_mul, destination, source, format, lift);
}

static FpuResult FpuDivide(const myfpr &destination, const myfpr &source, const FpuFormat &format)
{
	const bool isNegative = FpuIsNegative(destination) != FpuIsNegative(source);
	if (FpuIsZero(source) && FpuIsFinite(destination) && !FpuIsZero(destination))
		return FpuDivideByZeroResult(source, isNegative);
	const int32_t lift =
		(FpuNeedsLift(destination) ? kFpuLift : 0) - (FpuNeedsLift(source) ? kFpuLift : 0);
	return FpuBasic(floatx80_div, FpuNeedsLift(destination) ? FpuLifted(destination) : destination,
					FpuNeedsLift(source) ? FpuLifted(source) : source, format, lift);
}

/* FSGLMUL and FSGLDIV only look at the first 24 bits of each mantissa */
static myfpr FpuShortMantissa(myfpr x)
{
	if (!FpuIsFinite(x) || FpuIsZero(x)) return x;
	constexpr uint64_t kKept = ~uint64_t{0} << (64 - kFpuSingleMantissa.mantissaBits);
	x.low &= kKept >> std::countl_zero(x.low);
	return x;
}

static FpuResult FpuSquareRoot(const myfpr &source)
{
	if (FpuIsZero(source)) return {source};
	if (FpuIsNegative(source)) return FpuOperandErrorResult(source);
	const bool isLifted = FpuNeedsLift(source);
	return FpuBasic([](floatx80 x, floatx80) { return floatx80_sqrt(x); },
					isLifted ? FpuLifted(source) : source, source, FpuChosenFormat(),
					isLifted ? kFpuLift / 2 : 0);
}

/* FMOD and FREM, one bit of the quotient at a time, as in a division by hand */
static FpuUnrounded FpuRemainder(const FpuUnrounded &x, const FpuUnrounded &y, bool isNearest,
								 uint32_t &quotient)
{
	quotient = 0;
	const int32_t difference = x.exponent - y.exponent;
	if (difference < -1 || (difference < 0 && !isNearest)) return x;

	FpuUnrounded result = x;
	if (difference < 0)
	{
		/* |x| is between 1/4 and 1 times |y|: nearer to y than to 0? */
		if (x.mantissa <= y.mantissa) return x;
		result.mantissa = y.mantissa - (x.mantissa - y.mantissa);
		result.isNegative = !x.isNegative;
		quotient = 1;
		return FpuNormalized(result);
	}

	uint64_t rest = x.mantissa;
	bool carry = false;
	for (int32_t i = difference;; i--)
	{
		const bool fits = carry || rest >= y.mantissa;
		if (fits) rest -= y.mantissa;
		quotient = (quotient << 1) | (fits ? 1 : 0);
		if (i == 0) break;
		carry = (rest & kFpuTopBit) != 0;
		rest <<= 1;
	}
	if (isNearest)
	{
		const uint64_t toNext = y.mantissa - rest;
		if (rest > toNext || (rest == toNext && (quotient & 1) != 0))
		{
			rest = toNext;
			result.isNegative = !x.isNegative;
			quotient++;
		}
	}
	result.exponent = y.exponent;
	result.mantissa = rest;
	return FpuNormalized(result);
}

static FpuResult FpuModulo(const myfpr &destination, const myfpr &source, bool isNearest)
{
	if (!FpuIsFinite(destination) || FpuIsZero(source)) return FpuOperandErrorResult(source);

	uint32_t quotient = 0;
	FpuUnrounded rest = FpuUnpacked(destination);
	if (FpuIsFinite(source) && !FpuIsZero(destination))
		rest = FpuRemainder(rest, FpuUnpacked(source), isNearest, quotient);
	if (rest.mantissa == 0) rest.isNegative = FpuIsNegative(destination);

	const bool isNegative = FpuIsNegative(destination) != FpuIsNegative(source);
	myfp_env.FPSR =
		(myfp_env.FPSR & 0xFF00FFFF) | (isNegative ? 0x00800000 : 0) | ((quotient & 0x7F) << 16);
	return FpuRound(rest, FpuChosenFormat());
}

static FpuResult FpuScale(const myfpr &destination, const myfpr &source)
{
	if (FpuIsInfinity(source)) return FpuOperandErrorResult(source);
	if (!FpuIsFinite(destination)) return {destination};

	const FpuUnrounded scale = FpuUnpacked(source);
	FpuUnrounded result = FpuUnpacked(destination);
	if (scale.mantissa != 0 && scale.exponent >= kFpuExponentBias)
	{
		const int32_t integerBits = scale.exponent - kFpuExponentBias + 1;
		const int32_t amount = integerBits > 16
								   ? kFpuFarTooLarge
								   : static_cast<int32_t>(scale.mantissa >> (64 - integerBits));
		result.exponent += scale.isNegative ? -amount : amount;
	}
	return FpuRound(result, FpuChosenFormat());
}

/* 4-30: an infinity can be equal to another one, and nothing is ever too large to compare */
static uint8_t FpuCompare(const myfpr &destination, const myfpr &source)
{
	constexpr uint8_t kNegative = 8, kZero = 4;
	const bool isNegative = FpuIsNegative(destination);
	const uint8_t sign = isNegative ? kNegative : 0;
	const bool areZeros = FpuIsZero(destination) && FpuIsZero(source);
	if (areZeros) return kZero | sign;
	if (FpuIsZero(destination)) return FpuIsNegative(source) ? 0 : kNegative;
	if (FpuIsZero(source) || isNegative != FpuIsNegative(source)) return sign;

	const bool isInfinity = FpuIsInfinity(destination);
	if (isInfinity && FpuIsInfinity(source)) return kZero | sign;
	const bool isLarger = isInfinity || (FpuIsFinite(source) && FpuIsLarger(destination, source));
	const bool isSmaller =
		!isInfinity && (!FpuIsFinite(source) || FpuIsLarger(source, destination));
	if (!isLarger && !isSmaller) return kZero | sign;
	return isLarger == isNegative ? kNegative : 0;
}

static FpuResult FpuInteger(const myfpr &source, void (*calculate)(myfpr *, myfpr *))
{
	myfpr operand = source, value;
	float_exception_flags = 0;
	calculate(&value, &operand);
	const bool isInexact = (float_exception_flags & float_flag_inexact) != 0;
	FpuResult result = FpuRounded(value);
	if (isInexact) result.exceptions |= kFpuInexact;
	return result;
}

/* ── Transcendental functions ─────────────────────────── */

typedef void (*FpuFunction)(myfpr *, myfpr *);

/* The library calculates in extended precision, to the nearest, whatever the program chose */
class FpuLibraryRounding
{
public:
	FpuLibraryRounding() : mode_(float_rounding_mode)
	{
		float_rounding_mode = float_round_nearest_even;
		float_exception_flags = 0;
	}
	~FpuLibraryRounding() { float_rounding_mode = mode_; }
	FpuLibraryRounding(const FpuLibraryRounding &) = delete;
	FpuLibraryRounding &operator=(const FpuLibraryRounding &) = delete;

	static bool isInexact() { return (float_exception_flags & float_flag_inexact) != 0; }

private:
	int8_t mode_;
};

/* The library's result, times 2^scale */
static FpuResult FpuTranscendental(FpuFunction calculate, myfpr source, int32_t scale = 0)
{
	myfpr value;
	FpuUnrounded unrounded;
	{
		FpuLibraryRounding rounding;
		calculate(&value, &source);
		unrounded = FpuUnpacked(value);
		unrounded.exponent += scale;
		/* Something was lost: a value above 0 is enough to say it */
		unrounded.rest = rounding.isInexact() ? 1 : 0;
	}
	return FpuRound(unrounded, FpuChosenFormat());
}

/* The functions that are x near 0: there, the next term is below the last bit */
static FpuResult FpuAlmostItself(FpuFunction calculate, const myfpr &source)
{
	if (!FpuNeedsLift(source)) return FpuTranscendental(calculate, source);
	/* An angle that was a number of turns, as far as we can tell */
	if (FpuIsZero(source)) return {source, kFpuInexact};
	FpuUnrounded result = FpuUnpacked(source);
	result.rest = 1;
	return FpuRound(result, FpuChosenFormat());
}

/* Of a tiny number, twice the logarithm of its square root */
static FpuResult FpuLogarithm(FpuFunction calculate, const myfpr &source)
{
	if (!FpuNeedsLift(source)) return FpuTranscendental(calculate, source);
	myfpr root;
	{
		FpuLibraryRounding rounding;
		root = floatx80_sqrt(FpuLifted(source));
	}
	root.high -= kFpuLift / 2;
	return FpuTranscendental(calculate, root, 1);
}

/* 2^x, 10^x and e^x.  The library has the mantissa, and the power of two apart */
static FpuResult FpuPowerOfTwo(FpuFunction toExponent, myfpr source)
{
	FpuUnrounded result;
	{
		FpuLibraryRounding rounding;
		myfpr exponent = source, integer;
		if (toExponent != nullptr) toExponent(&exponent, &source);
		myfp_floor(&integer, &exponent);
		const FpuUnrounded whole = FpuUnpacked(integer);
		const bool isHuge = whole.mantissa != 0 && whole.exponent >= kFpuExponentBias + 17;
		if (isHuge)
		{
			result = FpuUnpacked(floatx80_one);
			result.exponent = whole.isNegative ? kFpuFarTooSmall : kFpuFarTooLarge;
			result.rest = 1;
		}
		else
		{
			const floatx80 fraction = floatx80_sub(exponent, integer);
			result = FpuUnpacked(floatx80_add(f2xm1(fraction), floatx80_one));
			result.exponent += floatx80_to_int32(integer);
			result.rest = rounding.isInexact() ? 1 : 0;
		}
	}
	return FpuRound(result, FpuChosenFormat());
}

static constexpr int32_t kFpuLargeForHyperbolic = kFpuExponentBias + 6; /* 64 */

/* From there, FSINH and FCOSH are half of e^|x|: the rest is below the last bit */
static FpuResult FpuHalfExponential(myfpr source, bool isNegative)
{
	source.high &= 0x7FFF;
	FpuUnrounded result;
	{
		FpuLibraryRounding rounding;
		myfpr exponent, integer;
		myfp_EToXExponent(&exponent, &source);
		myfp_floor(&integer, &exponent);
		const FpuUnrounded whole = FpuUnpacked(integer);
		result = FpuUnpacked(floatx80_one);
		if (whole.exponent >= kFpuExponentBias + 17)
			result.exponent = kFpuFarTooLarge;
		else
		{
			const floatx80 fraction = floatx80_sub(exponent, integer);
			result = FpuUnpacked(floatx80_add(f2xm1(fraction), floatx80_one));
			result.exponent += floatx80_to_int32(integer) - 1;
		}
		result.isNegative = isNegative;
		result.rest = 1;
	}
	return FpuRound(result, FpuChosenFormat());
}

/* The library refuses an argument from 2^63 on.  The 68881 takes it, but "very large
   arguments (greater than approximately 10^20) lose all accuracy" (4-100). */
static myfpr FpuReducedAngle(const myfpr &x)
{
	const FpuUnrounded angle = FpuUnpacked(x);
	if (angle.exponent < kFpuExponentBias + 63) return x;
	FpuUnrounded turn = FpuUnpacked(floatx80_pi);
	turn.exponent++;
	uint32_t quotient;
	const FpuUnrounded rest = FpuRemainder(angle, turn, true, quotient);
	if (rest.mantissa == 0) return FpuZero(rest.isNegative);
	return packFloatx80(rest.isNegative, rest.exponent, rest.mantissa);
}

/* The functions of a zero or an infinity, from their operation tables */
static bool FpuFunctionOfSpecial(uint16_t operation, const myfpr &source, FpuResult &result)
{
	const bool isNegative = FpuIsNegative(source);
	if (FpuIsZero(source))
	{
		switch (operation)
		{
			case 0x02: /* FSINH */
			case 0x06: /* FLOGNP1 */
			case 0x08: /* FETOXM1 */
			case 0x09: /* FTANH */
			case 0x0A: /* FATAN */
			case 0x0C: /* FASIN */
			case 0x0D: /* FATANH */
			case 0x0E: /* FSIN */
			case 0x0F: /* FTAN */
				result = {source};
				return true;
			case 0x10: /* FETOX */
			case 0x11: /* FTWOTOX */
			case 0x12: /* FTENTOX */
			case 0x19: /* FCOSH */
			case 0x1D: /* FCOS */
				result = {FpuOne(false)};
				return true;
			case 0x14: /* FLOGN */
			case 0x15: /* FLOG10 */
			case 0x16: /* FLOG2 */
				result = FpuDivideByZeroResult(source, true);
				return true;
			default:
				return false;
		}
	}
	if (FpuIsInfinity(source))
	{
		switch (operation)
		{
			case 0x02: /* FSINH */
				result = {source};
				return true;
			case 0x19: /* FCOSH */
				result = {FpuInfinity(false)};
				return true;
			case 0x08: /* FETOXM1 */
				result = {isNegative ? FpuOne(true) : source};
				return true;
			case 0x09: /* FTANH */
				result = {FpuOne(isNegative)};
				return true;
			case 0x10: /* FETOX */
			case 0x11: /* FTWOTOX */
			case 0x12: /* FTENTOX */
				result = {isNegative ? FpuZero(false) : source};
				return true;
			case 0x06: /* FLOGNP1 */
			case 0x14: /* FLOGN */
			case 0x15: /* FLOG10 */
			case 0x16: /* FLOG2 */
				result = isNegative ? FpuOperandErrorResult(source) : FpuResult{source};
				return true;
			case 0x0A: /* FATAN */
				return false;
			default:
				result = FpuOperandErrorResult(source);
				return true;
		}
	}
	return false;
}

/* The operands that a function doesn't accept, or where it is infinite */
static bool FpuIsOutOfDomain(uint16_t operation, const myfpr &source, FpuResult &result)
{
	const bool isNegative = FpuIsNegative(source);
	const bool isAboveOne = FpuIsLarger(source, floatx80_one);
	const bool isOne = !isAboveOne && !FpuIsLarger(floatx80_one, source);
	switch (operation)
	{
		case 0x14: /* FLOGN */
		case 0x15: /* FLOG10 */
		case 0x16: /* FLOG2 */
			if (!isNegative) return false;
			result = FpuOperandErrorResult(source);
			return true;
		case 0x06: /* FLOGNP1 */
			if (!isNegative || (!isAboveOne && !isOne)) return false;
			result = isOne ? FpuDivideByZeroResult(source, true) : FpuOperandErrorResult(source);
			return true;
		case 0x0D: /* FATANH.  The manual gives the infinities the other way around (4-20, 6-13):
					  mathematics and Motorola's FPSP agree on this one. */
			if (!isAboveOne && !isOne) return false;
			result =
				isOne ? FpuDivideByZeroResult(source, isNegative) : FpuOperandErrorResult(source);
			return true;
		case 0x0C: /* FASIN */
		case 0x1C: /* FACOS */
			if (!isAboveOne) return false;
			result = FpuOperandErrorResult(source);
			return true;
		default:
			return false;
	}
}

static FpuResult FpuTranscendentalOf(uint16_t operation, const myfpr &source)
{
	FpuResult result{};
	if (FpuFunctionOfSpecial(operation, source, result)) return result;
	if (FpuIsFinite(source) && FpuIsOutOfDomain(operation, source, result)) return result;

	const bool isNegative = FpuIsNegative(source);
	const bool isLarge = FpuUnpacked(source).exponent >= kFpuLargeForHyperbolic;
	switch (operation)
	{
		case 0x02: /* FSINH */
			return isLarge ? FpuHalfExponential(source, isNegative)
						   : FpuAlmostItself(myfp_Sinh, source);
		case 0x06: /* FLOGNP1 */
			return FpuAlmostItself(myfp_LogNP1, source);
		case 0x08: /* FETOXM1 */
			/* From there, the 1 is below the last bit */
			return isLarge && !isNegative ? FpuPowerOfTwo(myfp_EToXExponent, source)
										  : FpuAlmostItself(myfp_EToXM1, source);
		case 0x09: /* FTANH */
			/* From there, it is 1, less something that is below the last bit */
			return isLarge
					   ? FpuRound({isNegative, kFpuExponentBias - 1, ~uint64_t{0}, ~uint64_t{0}},
								  FpuChosenFormat())
					   : FpuAlmostItself(myfp_Tanh, source);
		case 0x0A: /* FATAN */
			return FpuAlmostItself(myfp_ATan, source);
		case 0x0C: /* FASIN */
			return FpuAlmostItself(myfp_ASin, source);
		case 0x0D: /* FATANH */
			return FpuAlmostItself(myfp_ATanh, source);
		case 0x0E: /* FSIN */
			return FpuAlmostItself(myfp_Sin, FpuReducedAngle(source));
		case 0x0F: /* FTAN */
			return FpuAlmostItself(myfp_Tan, FpuReducedAngle(source));
		case 0x10: /* FETOX */
			return FpuPowerOfTwo(myfp_EToXExponent, source);
		case 0x11: /* FTWOTOX */
			return FpuPowerOfTwo(nullptr, source);
		case 0x12: /* FTENTOX */
			return FpuPowerOfTwo(myfp_TenToXExponent, source);
		case 0x14: /* FLOGN */
			return FpuLogarithm(myfp_LogN, source);
		case 0x15: /* FLOG10 */
			return FpuLogarithm(myfp_Log10, source);
		case 0x16: /* FLOG2 */
			return FpuLogarithm(myfp_Log2, source);
		case 0x19: /* FCOSH */
			return isLarge ? FpuHalfExponential(source, false)
						   : FpuTranscendental(myfp_Cosh, source);
		case 0x1C: /* FACOS */
			return FpuTranscendental(myfp_ACos, source);
		default: /* FCOS */
			result = FpuTranscendental(myfp_Cos, FpuReducedAngle(source));
			/* Even 1 is not exact: the angle isn't 0 */
			result.exceptions |= kFpuInexact;
			return result;
	}
}

/* FSINCOS: the exceptions are those of the sine, and the cosine can't fail on its own */
static FpuResult FpuSinCos(const myfpr &source, myfpr &cosine)
{
	const FpuResult cosineResult = FpuTranscendentalOf(0x1D, source);
	FpuResult sine = FpuTranscendentalOf(0x0E, source);
	cosine = cosineResult.value;
	sine.exceptions |= cosineResult.exceptions;
	return sine;
}

/* ── Every operation that gives a number ──────────────── */

/* FCMP and FTST, which give none, are not here.  Nothing if the 68881 doesn't have the
   operation. */
static std::optional<FpuResult> FpuCalculate(uint16_t operation, const myfpr &destination,
											 const myfpr &source, myfpr &cosine)
{
	const FpuFormat format = FpuChosenFormat();
	switch (operation)
	{
		case 0x00: /* FMOVE */
			return FpuRounded(source);
		case 0x01: /* FINT */
			return FpuInteger(source, myfp_Int);
		case 0x03: /* FINTRZ */
			return FpuInteger(source, myfp_IntRZ);
		case 0x04: /* FSQRT */
			return FpuSquareRoot(source);
		case 0x18: /* FABS */
		{
			myfpr value = source;
			value.high &= 0x7FFF;
			return FpuRounded(value);
		}
		case 0x1A: /* FNEG */
		{
			myfpr value = source;
			value.high ^= 0x8000;
			return FpuRounded(value);
		}
		case 0x1E: /* FGETEXP */
			if (FpuIsInfinity(source)) return FpuOperandErrorResult(source);
			if (FpuIsZero(source)) return FpuResult{source};
			return FpuRounded(int32_to_floatx80(FpuUnpacked(source).exponent - kFpuExponentBias));
		case 0x1F: /* FGETMAN */
		{
			if (FpuIsInfinity(source)) return FpuOperandErrorResult(source);
			if (FpuIsZero(source)) return FpuResult{source};
			FpuUnrounded value = FpuUnpacked(source);
			value.exponent = kFpuExponentBias;
			return FpuRound(value, format);
		}
		case 0x20: /* FDIV */
			return FpuDivide(destination, source, format);
		case 0x21: /* FMOD */
			return FpuModulo(destination, source, false);
		case 0x22: /* FADD */
			return FpuAdd(destination, source, format);
		case 0x23: /* FMUL */
			return FpuMultiply(destination, source, format);
		case 0x24: /* FSGLDIV */
			return FpuDivide(FpuShortMantissa(destination), FpuShortMantissa(source),
							 kFpuSingleMantissa);
		case 0x25: /* FREM */
			return FpuModulo(destination, source, true);
		case 0x26: /* FSCALE */
			return FpuScale(destination, source);
		case 0x27: /* FSGLMUL */
			return FpuMultiply(FpuShortMantissa(destination), FpuShortMantissa(source),
							   kFpuSingleMantissa);
		case 0x28: /* FSUB */
		{
			myfpr negated = source;
			negated.high ^= 0x8000;
			return FpuAdd(destination, negated, format);
		}
		case 0x02: /* FSINH */
		case 0x06: /* FLOGNP1 */
		case 0x08: /* FETOXM1 */
		case 0x09: /* FTANH */
		case 0x0A: /* FATAN */
		case 0x0C: /* FASIN */
		case 0x0D: /* FATANH */
		case 0x0E: /* FSIN */
		case 0x0F: /* FTAN */
		case 0x10: /* FETOX */
		case 0x11: /* FTWOTOX */
		case 0x12: /* FTENTOX */
		case 0x14: /* FLOGN */
		case 0x15: /* FLOG10 */
		case 0x16: /* FLOG2 */
		case 0x19: /* FCOSH */
		case 0x1C: /* FACOS */
		case 0x1D: /* FCOS */
			return FpuTranscendentalOf(operation, source);
		default:
			if (FpuIsSinCos(operation)) return FpuSinCos(source, cosine);
			return std::nullopt;
	}
}

/* ── The constant ROM ─────────────────────────────────── */

/*
	The mantissas, and the bits after them: enough to round in any mode.  As in
	Motorola's FPSP, three constants are not the nearest ones: log10(2) and e
	were cut short, and log10(e) has nothing after its last bit.
*/
static FpuResult FpuConstant(uint16_t offset)
{
	static constexpr struct
	{
		uint16_t offset;
		uint16_t exponent;
		uint64_t mantissa;
		uint64_t rest;
	} kConstants[] = {
		{0x00, 0x4000, 0xC90FDAA22168C234u, 0xC4C6628B80DC1CD1u}, /* pi */
		{0x0B, 0x3FFD, 0x9A209A84FBCFF798u, 0x4000000000000000u}, /* log10(2) */
		{0x0C, 0x4000, 0xADF85458A2BB4A9Au, 0x4000000000000000u}, /* e */
		{0x0D, 0x3FFF, 0xB8AA3B295C17F0BBu, 0xBE87FED0691D3E89u}, /* log2(e) */
		{0x0E, 0x3FFD, 0xDE5BD8A937287195u, 0},					  /* log10(e) */
		{0x30, 0x3FFE, 0xB17217F7D1CF79ABu, 0xC9E3B39803F2F6AFu}, /* ln(2) */
		{0x31, 0x4000, 0x935D8DDDAAA8AC16u, 0xEA56D62B82D30A29u}, /* ln(10) */
		{0x32, 0x3FFF, 0x8000000000000000u, 0},					  /* 10^0 */
		{0x33, 0x4002, 0xA000000000000000u, 0},					  /* 10^1 */
		{0x34, 0x4005, 0xC800000000000000u, 0},					  /* 10^2 */
		{0x35, 0x400C, 0x9C40000000000000u, 0},					  /* 10^4 */
		{0x36, 0x4019, 0xBEBC200000000000u, 0},					  /* 10^8 */
		{0x37, 0x4034, 0x8E1BC9BF04000000u, 0},					  /* 10^16 */
		{0x38, 0x4069, 0x9DC5ADA82B70B59Du, 0xF020000000000000u}, /* 10^32 */
		{0x39, 0x40D3, 0xC2781F49FFCFA6D5u, 0x3CBF6B71C76B25FBu}, /* 10^64 */
		{0x3A, 0x41A8, 0x93BA47C980E98CDFu, 0xC66F336C36B10137u}, /* 10^128 */
		{0x3B, 0x4351, 0xAA7EEBFB9DF9DE8Du, 0xDDBB901B98FEEAB7u}, /* 10^256 */
		{0x3C, 0x46A3, 0xE319A0AEA60E91C6u, 0xCC655C54BC5058F9u}, /* 10^512 */
		{0x3D, 0x4D48, 0xC976758681750C17u, 0x650D3D28F18B50CFu}, /* 10^1024 */
		{0x3E, 0x5A92, 0x9E8B3B5DC53D5DE4u, 0xA74D28CE329ACE53u}, /* 10^2048 */
		{0x3F, 0x7525, 0xC46052028A20979Au, 0xC94C153F804A4A93u}, /* 10^4096 */
	};
	for (const auto &constant : kConstants)
	{
		if (constant.offset == offset)
			return FpuRound({false, constant.exponent, constant.mantissa, constant.rest},
							FpuChosenFormat());
	}
	/* $0F is zero.  The others are for the microcode, and differ between chips: FPSP gives 0 */
	return {FpuZero(false)};
}

/* ── To memory ────────────────────────────────────────── */

/* The value to store in single, double or extended precision */
static FpuResult FpuForMemory(const myfpr &source, const FpuFormat &format)
{
	if (FpuIsNaN(source)) return FpuNaNResult(0, source, source);
	if (FpuIsInfinity(source)) return {source};
	return FpuRound(FpuUnpacked(source), format, true);
}

struct FpuIntegerResult
{
	uint32_t value;
	uint32_t exceptions = 0;
};

/* 6.1.2 and 6.1.3: too large gives the nearest integer that fits, and a NaN its first bits */
static FpuIntegerResult FpuToInteger(const myfpr &source, int bits)
{
	if (FpuIsNaN(source))
		return {static_cast<uint32_t>(FpuQuiet(source).low >> (64 - bits)),
				FpuIsSignalingNaN(source) ? kFpuSignalingNaN : kFpuOperandError};

	const bool isNegative = FpuIsNegative(source);
	const uint32_t largest = (uint32_t{1} << (bits - 1)) - 1 + (isNegative ? 1 : 0);
	const auto withSign = [isNegative](uint32_t x) { return isNegative ? 0 - x : x; };

	const FpuUnrounded number = FpuUnpacked(source);
	if (!FpuIsFinite(source) || number.exponent > kFpuExponentBias + 32)
		return {withSign(largest), kFpuOperandError};

	/* A fixed point number, with 64 bits after the point */
	const int32_t integerBits = number.exponent - kFpuExponentBias + 1;
	uint64_t whole = 0, fraction = number.mantissa;
	if (integerBits > 0)
	{
		whole = number.mantissa >> (64 - integerBits);
		fraction = number.mantissa << integerBits;
	}
	else if (integerBits < 0)
	{
		shift64RightJamming(number.mantissa, static_cast<int16_t>(std::min(-integerBits, 100)),
							&fraction);
	}

	bool isIncremented = false;
	switch (float_rounding_mode)
	{
		case float_round_nearest_even:
			isIncremented = fraction > kFpuTopBit || (fraction == kFpuTopBit && (whole & 1) != 0);
			break;
		case float_round_down:
			isIncremented = isNegative && fraction != 0;
			break;
		case float_round_up:
			isIncremented = !isNegative && fraction != 0;
			break;
	}
	if (isIncremented) whole++;
	if (whole > largest) return {withSign(largest), kFpuOperandError};
	return {withSign(static_cast<uint32_t>(whole)), fraction != 0 ? kFpuInexact : 0};
}
