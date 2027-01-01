/*
	mmu_68030.h — The memory management unit of the 68030.

	It turns the logical addresses of the programs into physical ones, with tables that the
	system keeps in memory.  From the MC68030 User's Manual, section 9: the page numbers here
	and in the source are its own.

	It knows nothing of the CPU around it: whoever uses it gives a way to read and write the
	tables, and turns the refusals into bus errors.
*/
#pragma once

#include <array>
#include <cstdint>

class Mmu68030
{
public:
	/* How it reaches its tables, at physical addresses.  False: a bus error. */
	class Tables
	{
	public:
		virtual ~Tables() = default;
		virtual bool readLong(uint32_t addr, uint32_t &value) = 0;
		virtual bool writeLong(uint32_t addr, uint32_t value) = 0;
	};

	enum class Access : uint8_t
	{
		Read,
		Write,
		ReadModifyWrite /* TAS, CAS and CAS2: a write, but the transparent blocks differ */
	};

	struct RootPointer
	{
		uint32_t limit = 0; /* and the kind of descriptors in the table */
		uint32_t table = 0;
	};

	/* The answer for an address: refused, or where it is */
	struct Translation
	{
		bool isValid = false;
		uint32_t physical = 0;
		/* The addresses that differ only by these bits are translated the same way */
		uint32_t blockMask = 0;
		/* These bits of the address count for nothing */
		uint32_t ignoredMask = 0;
	};

	/* Bits of MMUSR (9-59) */
	static constexpr uint16_t kBusError = 0x8000;
	static constexpr uint16_t kLimitViolation = 0x4000;
	static constexpr uint16_t kSupervisorOnly = 0x2000;
	static constexpr uint16_t kWriteProtected = 0x0800;
	static constexpr uint16_t kInvalid = 0x0400;
	static constexpr uint16_t kModified = 0x0200;
	static constexpr uint16_t kTransparent = 0x0040;

	explicit Mmu68030(Tables &tables) : tables_(tables) {}

	/* The reset line of the chip: it stops translating, and keeps the rest (9-15) */
	void reset();

	/* The registers.  The cache must be flushed after most changes, but it's a choice of the
	   program: PMOVE has a bit for it. */
	uint32_t tc() const { return tc_; }
	const RootPointer &crp() const { return crp_; }
	const RootPointer &srp() const { return srp_; }
	uint32_t tt(int n) const { return tt_[n]; }
	uint16_t status() const { return status_; }

	/* False: a configuration exception (9-62) */
	bool setTC(uint32_t value);
	bool setCRP(const RootPointer &value);
	bool setSRP(const RootPointer &value);
	void setTT(int n, uint32_t value);
	void setStatus(uint16_t value);

	/* Something is between the logical and the physical addresses */
	bool isActive() const { return isTranslating() || isTransparentEnabled(); }
	bool isTranslating() const { return (tc_ & kEnable) != 0; }
	/* The size of a page, minus 1 */
	uint32_t pageMask() const { return (uint32_t{1} << pageShift_) - 1; }

	/* For an access of the CPU.  Fills the cache, and sets the used and modified bits. */
	Translation translate(uint32_t addr, unsigned functionCode, Access access);

	/* For the debugger: nothing changes, neither in the tables nor here */
	Translation peek(uint32_t addr, unsigned functionCode);

	struct Inspection
	{
		uint16_t status = 0; /* as PTEST gives it */
		uint32_t physical = 0;
		uint32_t lastDescriptor = 0; /* where it is, or 0 */
		bool isTransparent = false;
	};
	Inspection inspect(uint32_t addr, unsigned functionCode);

	/* PFLUSHA, and the two PFLUSH: a bit of the mask at 1 is a bit of the function code to
	   compare */
	void flushAll();
	void flush(unsigned functionCode, unsigned functionCodeMask);
	void flush(unsigned functionCode, unsigned functionCodeMask, uint32_t addr);

	/* PLOAD */
	void load(uint32_t addr, unsigned functionCode, bool isWrite);

	/* PTEST: level 0 looks in the cache, 1 to 7 in the tables.  They set the status. */
	void testCache(uint32_t addr, unsigned functionCode, bool isWrite);
	/* Returns the physical address of the last descriptor, 0 if none was read */
	uint32_t testTables(uint32_t addr, unsigned functionCode, int maxLevel);

private:
	static constexpr uint32_t kEnable = 0x80000000; /* of TC */
	static constexpr unsigned kMinPageShift = 8;
	static constexpr uint32_t kTransparentEnable = 0x8000; /* of TT0 and TT1 */

	/* The chip has 22 entries.  With more, a program that forgets to flush could see an older
	   translation for longer. */
	struct CacheEntry
	{
		uint32_t generation = 0; /* valid if it's the current one */
		uint32_t page = 0;
		uint32_t physical = 0;
		uint32_t blockMask = 0;
		uint8_t functionCode = 0;
		bool isRefused = false; /* B in the manual */
		bool isWriteProtected = false;
		bool isModified = false;
	};
	static constexpr unsigned kCacheSize = 1024;

	/* How a search ended */
	struct Search
	{
		uint16_t status = 0; /* as in MMUSR */
		uint32_t physical = 0;
		uint32_t blockMask = 0;
		uint32_t lastDescriptor = 0;
	};
	enum class History : uint8_t
	{
		Keep,
		SetUsed,
		SetUsedAndModified
	};
	struct Descriptor;

	bool isTransparentEnabled() const { return ((tt_[0] | tt_[1]) & kTransparentEnable) != 0; }
	bool isTransparent(uint32_t addr, unsigned functionCode, Access access) const;
	static bool matchesTransparent(uint32_t tt, uint32_t addr, unsigned functionCode,
								   Access access);
	Translation withoutTables(uint32_t addr) const;
	Translation withTables(uint32_t physical, uint32_t blockMask) const;

	CacheEntry &entryFor(uint32_t addr, unsigned functionCode);
	bool isHit(const CacheEntry &e, uint32_t addr, unsigned functionCode) const;
	void fill(CacheEntry &e, uint32_t addr, unsigned functionCode, bool isWrite);

	Search search(uint32_t addr, unsigned functionCode, History history, int maxLevel);
	bool fetch(uint32_t addr, bool isLong, Descriptor &d);
	bool updateHistory(Descriptor &d, History history, bool isWriteProtected);

	Tables &tables_;
	uint32_t tc_ = 0;
	RootPointer crp_;
	RootPointer srp_;
	std::array<uint32_t, 2> tt_{};
	uint16_t status_ = 0;
	unsigned pageShift_ = kMinPageShift;
	uint32_t generation_ = 1;
	std::array<CacheEntry, kCacheSize> cache_{};
};
