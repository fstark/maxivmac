/*
	Small Computer System Interface EMulated DeVice

	Emulates the SCSI found in the Mac Plus.  This is the memory-mapped
	adapter; the chip itself lives in ncr5380.{h,cpp}.
*/

#include "devices/scsi.h"
#include "devices/scsi_addr.h"

void SCSIDevice::attachTarget(int id, std::unique_ptr<scsi::ScsiTarget> target)
{
	if (id < 0 || id > 6) return;
	bus_.attach(id, target.get());
	targets_[id] = std::move(target);
}

void SCSIDevice::reset()
{
	bus_.reset();
}

uint32_t SCSIDevice::access(uint32_t Data, bool WriteMem, uint32_t addr)
{
	/* addr: bits 0-2 register number, bit 3 pseudo-DMA /DACK (A9). */
	const uint8_t reg = addr & 7;
	const bool dack = (addr & scsi_addr::kDackBit) != 0;
	if (WriteMem)
	{
		bus_.write(reg, static_cast<uint8_t>(Data), dack);
	}
	else
	{
		Data = bus_.read(reg, dack);
	}
	return Data;
}
