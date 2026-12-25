/*
	guest_mem.h — Reading guest structures without side effects.
	Addresses with no memory, and devices, read as 0.
*/
#pragma once
#include "guest/guest_types.h"
#include <cstdint>
#include <string>

bool m68k_peekByte(uint32_t addr, uint8_t &out);

namespace guest
{

inline uint8_t peek8(GuestAddr addr)
{
	uint8_t b = 0;
	return m68k_peekByte(addr, b) ? b : 0;
}
inline uint16_t peek16(GuestAddr addr)
{
	return static_cast<uint16_t>((peek8(addr) << 8) | peek8(addr + 1));
}
inline int16_t peekS16(GuestAddr addr)
{
	return static_cast<int16_t>(peek16(addr));
}
inline uint32_t peek32(GuestAddr addr)
{
	return (static_cast<uint32_t>(peek16(addr)) << 16) | peek16(addr + 2);
}

Rect peekRect(GuestAddr addr);

/// The block a handle refers to; 0 if there is none.
GuestAddr deref(GuestAddr handle);

/// Size of a relocatable block, from its header; 0 if it can't be right.
uint32_t handleSize(GuestAddr handle);

/// Text as UTF-8.
std::string peekText(GuestAddr addr, uint32_t len);
std::string peekPString(GuestAddr addr);

} // namespace guest
