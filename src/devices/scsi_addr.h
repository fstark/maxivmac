/*
	SCSI MMIO address decode (pure function, unit-testable).

	The NCR5380 register select lines are A4-A6.  The pseudo-DMA /DACK line
	is A9 on the compact Macs.  On the Mac II it has its own addresses:
	$50006000 and $50012000, next to the registers at $50010000.  The result
	is packed as the device-local address handed to SCSIDevice::access():
	bits 0-2 are the register number, bit 3 is /DACK.  The caller adds bit 4
	for a word.
*/
#pragma once

#include <cstdint>

namespace scsi_addr
{
constexpr uint32_t kDackBit = 0x8;
constexpr uint32_t kWordBit = 0x10;

constexpr uint32_t decode(uint32_t addr, bool iiFamily)
{
	uint32_t a = (addr >> 4) & 0x07;
	const bool dack = iiFamily ? (addr & 0x1E000) != 0x10000 : (addr & 0x200) != 0;
	if (dack) a |= kDackBit;
	return a;
}
} // namespace scsi_addr
