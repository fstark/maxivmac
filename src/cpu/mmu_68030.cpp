/*
	mmu_68030.cpp — The memory management unit of the 68030: see mmu_68030.h.
*/

#include "cpu/mmu_68030.h"

#include <algorithm>

namespace
{

/* The fields of TC (9-54) */
constexpr uint32_t kSupervisorRootEnable = 0x02000000;
constexpr uint32_t kFunctionCodeLookup = 0x01000000;
constexpr uint32_t kTCMask = 0x83FFFFFF;

constexpr unsigned pageSize(uint32_t tc) /* a power of two */
{
	return (tc >> 20) & 0xF;
}
constexpr unsigned initialShift(uint32_t tc)
{
	return (tc >> 16) & 0xF;
}
/* TIA, TIB, TIC and TID: how many bits of the address index each level of the tables */
constexpr int kNumIndexes = 4;
constexpr unsigned indexSize(uint32_t tc, int level)
{
	return level < kNumIndexes ? (tc >> (12 - 4 * level)) & 0xF : 0;
}

/* The fields of the root pointers (9-52).  The other bits are always read as 0. */
constexpr uint32_t kRootLimitMask = 0xFFFF0003;
constexpr uint32_t kRootTableMask = 0xFFFFFFF0;

/* And of the transparent translation registers (9-57) */
constexpr uint32_t kTransparentMask = 0xFFFF8777;
constexpr uint32_t kTransparentRead = 0x0200;
constexpr uint32_t kTransparentAnyDirection = 0x0100;
/* The smallest block they have */
constexpr uint32_t kTransparentBlock = 0x00FFFFFF;

constexpr uint16_t kStatusMask = 0xEE47;

/* The DT field of the descriptors (9-20) */
enum DescriptorType : uint8_t
{
	kDtInvalid = 0,
	kDtPage = 1,
	kDtShortTable = 2, /* the next table has descriptors of 4 bytes */
	kDtLongTable = 3   /* of 8 bytes */
};

/* Its flags */
constexpr uint32_t kDescriptorWriteProtect = 0x0004;
constexpr uint32_t kDescriptorUsed = 0x0008;
constexpr uint32_t kDescriptorModified = 0x0010;
constexpr uint32_t kDescriptorSupervisor = 0x0100; /* of 8 bytes only */

constexpr uint32_t kPageAddressMask = 0xFFFFFF00;
constexpr uint32_t kTableAddressMask = 0xFFFFFFF0;
constexpr uint32_t kIndirectAddressMask = 0xFFFFFFFC;

constexpr unsigned kCpuSpace = 7;
constexpr unsigned kSupervisorCode = 4; /* the bit of the function codes */

constexpr uint32_t lowBits(unsigned n)
{
	return n >= 32 ? 0xFFFFFFFF : (uint32_t{1} << n) - 1;
}

/* The limit is on the index into the next table (9-22) */
bool isWithinLimit(uint32_t limitWord, uint32_t index)
{
	const uint32_t limit = (limitWord >> 16) & 0x7FFF;
	const bool isLowerLimit = (limitWord & 0x80000000) != 0;
	return isLowerLimit ? index >= limit : index <= limit;
}

/* The limits that refuse nothing */
bool hasLimit(uint32_t limitWord, unsigned indexBits)
{
	return !isWithinLimit(limitWord, 0) || !isWithinLimit(limitWord, lowBits(indexBits));
}

} // namespace

struct Mmu68030::Descriptor
{
	uint32_t addr = 0;
	bool isLong = false;
	uint32_t flags = 0;	  /* the first long */
	uint32_t pointer = 0; /* the second one, or again the first */

	DescriptorType type() const { return static_cast<DescriptorType>(flags & 3); }
};

/* ── Registers ────────────────────────────────────────── */

void Mmu68030::reset()
{
	tc_ &= ~kEnable;
	for (uint32_t &tt : tt_)
		tt &= ~kTransparentEnable;
}

bool Mmu68030::setTC(uint32_t value)
{
	tc_ = value & kTCMask;
	pageShift_ = std::max(pageSize(tc_), kMinPageShift);
	if (!isTranslating()) return true;

	unsigned bits = pageSize(tc_) + initialShift(tc_);
	for (int level = 0; indexSize(tc_, level) != 0; level++)
		bits += indexSize(tc_, level);
	if (bits != 32 || pageSize(tc_) < kMinPageShift)
	{
		tc_ &= ~kEnable;
		return false;
	}
	return true;
}

static Mmu68030::RootPointer implemented(const Mmu68030::RootPointer &value)
{
	return {value.limit & kRootLimitMask, value.table & kRootTableMask};
}

bool Mmu68030::setCRP(const RootPointer &value)
{
	crp_ = implemented(value);
	return (crp_.limit & 3) != kDtInvalid;
}

bool Mmu68030::setSRP(const RootPointer &value)
{
	srp_ = implemented(value);
	return (srp_.limit & 3) != kDtInvalid;
}

void Mmu68030::setTT(int n, uint32_t value)
{
	tt_[n] = value & kTransparentMask;
}

void Mmu68030::setStatus(uint16_t value)
{
	status_ = value & kStatusMask;
}

/* ── Transparent blocks (9.3 and 9.7.3) ───────────────── */

bool Mmu68030::matchesTransparent(uint32_t tt, uint32_t addr, unsigned functionCode, Access access)
{
	if ((tt & kTransparentEnable) == 0) return false;
	const uint32_t addressMask = ~(tt >> 16) & 0xFF;
	if ((((addr ^ tt) >> 24) & addressMask) != 0) return false;
	const uint32_t functionCodeMask = ~tt & 7;
	if (((functionCode ^ (tt >> 4)) & functionCodeMask) != 0) return false;
	if ((tt & kTransparentAnyDirection) != 0) return true;
	if (access == Access::ReadModifyWrite) return false;
	return ((tt & kTransparentRead) != 0) == (access == Access::Read);
}

bool Mmu68030::isTransparent(uint32_t addr, unsigned functionCode, Access access) const
{
	return matchesTransparent(tt_[0], addr, functionCode, access) ||
		   matchesTransparent(tt_[1], addr, functionCode, access);
}

/* ── Translation ──────────────────────────────────────── */

Mmu68030::Translation Mmu68030::withoutTables(uint32_t addr) const
{
	return {true, addr, isActive() ? kTransparentBlock : 0xFFFFFFFF, 0};
}

Mmu68030::Translation Mmu68030::withTables(uint32_t physical, uint32_t blockMask) const
{
	Translation t{true, physical, blockMask, 0};
	/* The transparent blocks look at the whole address, and can begin in the middle of ours */
	if (isTransparentEnabled())
		t.blockMask &= kTransparentBlock;
	else
		t.ignoredMask = ~lowBits(32 - initialShift(tc_));
	return t;
}

Mmu68030::CacheEntry &Mmu68030::entryFor(uint32_t addr, unsigned functionCode)
{
	const uint32_t page = addr >> pageShift_;
	return cache_[(page ^ (functionCode << 7)) % kCacheSize];
}

bool Mmu68030::isHit(const CacheEntry &e, uint32_t addr, unsigned functionCode) const
{
	return e.generation == generation_ && e.page == (addr & ~pageMask()) &&
		   e.functionCode == functionCode;
}

void Mmu68030::fill(CacheEntry &e, uint32_t addr, unsigned functionCode, bool isWrite)
{
	const Search s =
		search(addr, functionCode, isWrite ? History::SetUsedAndModified : History::SetUsed,
			   kNumIndexes + 2);
	const bool isSupervisor = (functionCode & kSupervisorCode) != 0;
	e.generation = generation_;
	e.page = addr & ~pageMask();
	e.functionCode = static_cast<uint8_t>(functionCode);
	e.physical = s.physical & ~pageMask();
	e.blockMask = s.blockMask;
	e.isRefused =
		(s.status & kInvalid) != 0 || ((s.status & kSupervisorOnly) != 0 && !isSupervisor);
	e.isWriteProtected = (s.status & kWriteProtected) != 0;
	e.isModified = (s.status & kModified) != 0;
}

/* The flowchart of 9-13 */
Mmu68030::Translation Mmu68030::translate(uint32_t addr, unsigned functionCode, Access access)
{
	if (functionCode == kCpuSpace || isTransparent(addr, functionCode, access) || !isTranslating())
		return withoutTables(addr);

	const bool isWrite = access != Access::Read;
	CacheEntry &e = entryFor(addr, functionCode);
	/* The first write to a page searches again, to set its modified bit.  So does an address that
	   was refused: our cache is larger than the chip's, which could have forgotten it. */
	if (!isHit(e, addr, functionCode) || e.isRefused ||
		(isWrite && !e.isWriteProtected && !e.isModified))
		fill(e, addr, functionCode, isWrite);
	if (e.isRefused || (isWrite && e.isWriteProtected)) return {};
	return withTables(e.physical | (addr & pageMask()), e.blockMask);
}

Mmu68030::Translation Mmu68030::peek(uint32_t addr, unsigned functionCode)
{
	if (functionCode == kCpuSpace || isTransparent(addr, functionCode, Access::Read) ||
		!isTranslating())
		return withoutTables(addr);
	const Search s = search(addr, functionCode, History::Keep, kNumIndexes + 2);
	if ((s.status & kInvalid) != 0) return {};
	return withTables(s.physical, s.blockMask);
}

Mmu68030::Inspection Mmu68030::inspect(uint32_t addr, unsigned functionCode)
{
	if (isTransparent(addr, functionCode, Access::Read)) return {kTransparent, addr, 0, true};
	const Search s = search(addr, functionCode, History::Keep, kNumIndexes + 2);
	return {s.status, s.physical, s.lastDescriptor, false};
}

/* ── The search in the tables (figures 9-25 to 9-29) ──── */

bool Mmu68030::fetch(uint32_t addr, bool isLong, Descriptor &d)
{
	d.addr = addr;
	d.isLong = isLong;
	if (!tables_.readLong(addr, d.flags)) return false;
	d.pointer = d.flags;
	return !isLong || tables_.readLong(addr + 4, d.pointer);
}

/* The used and modified bits.  A descriptor of its own, or one before it, can forbid to write. */
bool Mmu68030::updateHistory(Descriptor &d, History history, bool isWriteProtected)
{
	if (history == History::Keep) return true;
	uint32_t flags = d.flags | kDescriptorUsed;
	if (history == History::SetUsedAndModified && d.type() == kDtPage && !isWriteProtected)
		flags |= kDescriptorModified;
	if (flags == d.flags) return true;
	d.flags = flags;
	return tables_.writeLong(d.addr, flags);
}

Mmu68030::Search Mmu68030::search(uint32_t addr, unsigned functionCode, History history,
								  int maxLevel)
{
	const bool isSupervisor = (functionCode & kSupervisorCode) != 0;
	const RootPointer &root = (tc_ & kSupervisorRootEnable) != 0 && isSupervisor ? srp_ : crp_;

	Search result;
	/* The bits of the address that the tables didn't use yet */
	unsigned bitsLeft = 32 - initialShift(tc_);
	bool isFunctionCodeNext = (tc_ & kFunctionCodeLookup) != 0;
	int indexLevel = 0;
	int numFetched = 0;

	Descriptor d;
	d.isLong = true;
	d.flags = root.limit;
	d.pointer = root.table;

	const auto stop = [&](uint16_t status)
	{
		result.status |= status | kInvalid | static_cast<uint16_t>(numFetched);
		return result;
	};
	const auto endAtPage = [&](uint32_t pageAddress)
	{
		const uint32_t offsetMask = lowBits(bitsLeft);
		const bool isLimited = d.isLong && hasLimit(d.flags, indexSize(tc_, indexLevel));
		/* An offset can begin anywhere: how far is it the same for the addresses around? */
		const uint32_t alignmentMask =
			pageAddress == 0 ? 0xFFFFFFFF : ~pageAddress & (pageAddress - 1);
		result.physical = pageAddress + (addr & offsetMask);
		result.blockMask = isLimited ? pageMask() : (offsetMask & alignmentMask) | pageMask();
		result.status |= static_cast<uint16_t>(numFetched);
		return result;
	};
	const auto nextIndex = [&]
	{
		/* Never more than what is left, but if TC is wrong: PTEST and PLOAD can use it before
		   it's enabled, and checked */
		const unsigned n = std::min(indexSize(tc_, indexLevel), bitsLeft);
		return n == 0 ? 0 : (addr >> (bitsLeft - n)) & lowBits(n);
	};

	for (;;)
	{
		const bool isLastLevel = !isFunctionCodeNext && indexSize(tc_, indexLevel) == 0;
		const bool isPage = d.type() == kDtPage;

		if (d.type() == kDtInvalid) return stop(0);
		if (!isPage && numFetched == maxLevel) /* PTEST */
		{
			result.status |= static_cast<uint16_t>(numFetched);
			return result;
		}

		/* The index by the function code has no limit.  A root that is a page always has one:
		   9-53. */
		if (!isLastLevel && (!isFunctionCodeNext || isPage) && d.isLong &&
			!isWithinLimit(d.flags, nextIndex()))
			return stop(kLimitViolation);
		if (isPage) return endAtPage(d.pointer & kPageAddressMask & ~pageMask());

		const bool isNextLong = d.type() == kDtLongTable;
		uint32_t next = d.pointer & kIndirectAddressMask;
		if (!isLastLevel)
			next = (d.pointer & kTableAddressMask) +
				   (isFunctionCodeNext ? functionCode : nextIndex()) * (isNextLong ? 8 : 4);

		result.lastDescriptor = next;
		numFetched++;
		if (!fetch(next, isNextLong, d)) return stop(kBusError);

		if (isLastLevel)
		{
			/* The page descriptor behind an indirect one: the end */
			if (d.type() != kDtPage) return stop(0);
		}
		else if (isFunctionCodeNext)
			isFunctionCodeNext = false;
		else
		{
			bitsLeft -= std::min(indexSize(tc_, indexLevel), bitsLeft);
			indexLevel++;
			/* An indirect descriptor is only an address: it has no flags */
			if (indexSize(tc_, indexLevel) == 0 && d.type() != kDtPage) continue;
		}
		if (d.type() == kDtInvalid) continue;

		if ((d.flags & kDescriptorWriteProtect) != 0) result.status |= kWriteProtected;
		if (d.isLong && (d.flags & kDescriptorSupervisor) != 0) result.status |= kSupervisorOnly;
		const bool isRefused = (result.status & kSupervisorOnly) != 0 && !isSupervisor;
		if (!isRefused && !updateHistory(d, history, (result.status & kWriteProtected) != 0))
			return stop(kBusError);
		if (d.type() == kDtPage && (d.flags & kDescriptorModified) != 0) result.status |= kModified;
	}
}

/* ── The instructions ─────────────────────────────────── */

void Mmu68030::flushAll()
{
	if (++generation_ == 0)
	{
		cache_.fill({});
		generation_ = 1;
	}
}

void Mmu68030::flush(unsigned functionCode, unsigned functionCodeMask)
{
	for (CacheEntry &e : cache_)
	{
		if (((e.functionCode ^ functionCode) & functionCodeMask) == 0) e.generation = 0;
	}
}

void Mmu68030::flush(unsigned functionCode, unsigned functionCodeMask, uint32_t addr)
{
	for (CacheEntry &e : cache_)
	{
		if (((e.functionCode ^ functionCode) & functionCodeMask) == 0 &&
			((e.page ^ addr) & ~pageMask()) == 0)
			e.generation = 0;
	}
}

void Mmu68030::load(uint32_t addr, unsigned functionCode, bool isWrite)
{
	fill(entryFor(addr, functionCode), addr, functionCode, isWrite);
}

void Mmu68030::testCache(uint32_t addr, unsigned functionCode, bool isWrite)
{
	if (isTransparent(addr, functionCode, isWrite ? Access::Write : Access::Read))
	{
		status_ = kTransparent;
		return;
	}
	const CacheEntry &e = entryFor(addr, functionCode);
	if (!isHit(e, addr, functionCode))
	{
		status_ = kInvalid;
		return;
	}
	status_ = static_cast<uint16_t>((e.isRefused ? kBusError | kInvalid : 0) |
									(e.isWriteProtected ? kWriteProtected : 0) |
									(e.isModified ? kModified : 0));
}

uint32_t Mmu68030::testTables(uint32_t addr, unsigned functionCode, int maxLevel)
{
	const Search s = search(addr, functionCode, History::Keep, maxLevel);
	const bool isSupervisor = (functionCode & kSupervisorCode) != 0;
	status_ = isSupervisor ? s.status & ~kSupervisorOnly : s.status;
	return s.lastDescriptor;
}
