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

void SCSIDevice::tick()
{
	for (const auto &target : targets_)
		if (target) target->tick();
}

uint32_t SCSIDevice::access(uint32_t Data, bool WriteMem, uint32_t addr)
{
	/* The Mac II moves words and longs, and its hardware hands them to the chip byte by byte,
	   the high byte first.  The CPU has already cut the longs in two words. */
	if ((addr & scsi_addr::kWordBit) != 0)
	{
		const uint32_t byteAddr = addr & ~scsi_addr::kWordBit;
		const uint32_t high = access((Data >> 8) & 0xFF, WriteMem, byteAddr);
		const uint32_t low = access(Data & 0xFF, WriteMem, byteAddr);
		return high << 8 | low;
	}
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
