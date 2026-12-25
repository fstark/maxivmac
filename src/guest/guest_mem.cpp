/*
	guest_mem.cpp — Reading guest structures without side effects.
*/
#include "guest/guest_mem.h"
#include "util/macroman.h"
#include <vector>

namespace guest
{

Rect peekRect(GuestAddr addr)
{
	return {peekS16(addr), peekS16(addr + 2), peekS16(addr + 4), peekS16(addr + 6)};
}

GuestAddr deref(GuestAddr handle)
{
	return handle == 0 || (handle & 1) != 0 ? 0 : peek32(handle);
}

/*
	Block headers (IM II-22, IM Memory 2-22): 8 bytes with a 24-bit size, or 12
	bytes with a 32-bit size when the Memory Manager is 32-bit clean.  The low
	bits of the first byte, or of the fourth, tell how much of it is unused.
*/
uint32_t handleSize(GuestAddr handle)
{
	static constexpr GuestAddr kMMU32Bit = 0x0CB2;
	static constexpr GuestAddr kROM85 = 0x028E;
	static constexpr uint32_t kMaxSize = 0x10000;

	const GuestAddr p = deref(handle);
	if (p == 0) return 0;
	const bool has32Bit = peek16(kROM85) < 0x4000; /* Color QuickDraw ROM */
	uint32_t physical, header, unused;
	if (has32Bit && peek8(kMMU32Bit) != 0)
	{
		header = 12;
		unused = peek8(p - 9);
		physical = peek32(p - 8);
	}
	else
	{
		header = 8;
		unused = peek8(p - 8) & 0x0F;
		physical = peek32(p - 8) & 0x00FFFFFF;
	}
	if (physical < header + unused || physical > kMaxSize) return 0;
	return physical - header - unused;
}

std::string peekText(GuestAddr addr, uint32_t len)
{
	std::vector<uint8_t> bytes(len);
	for (uint32_t i = 0; i < len; ++i)
		bytes[i] = peek8(addr + i);
	return UTF8FromMacRoman(bytes);
}

std::string peekPString(GuestAddr addr)
{
	return addr == 0 ? std::string() : peekText(addr + 1, peek8(addr));
}

} // namespace guest
