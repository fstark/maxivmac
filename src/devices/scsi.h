/*
	SCSI — SCSI bus controller (MMIO adapter around the NCR5380 model)
*/
#pragma once

#include "devices/device.h"
#include "devices/ncr5380.h"
#include "devices/scsi_target.h"
#include <array>
#include <cstdint>
#include <memory>

class SCSIDevice : public Device
{
public:
	// addr is what scsi_addr.h makes
	uint32_t access(uint32_t data, bool writeMem, uint32_t addr) override;
	void reset() override;
	void losePower() { bus_.losePower(); } // not the devices on the bus
	const char *name() const override { return "SCSI"; }
	void tick(); // 16 times per tick of the Mac

	// Attach a target at SCSI ID 0..6 (takes ownership; nullptr removes).
	void attachTarget(int id, std::unique_ptr<scsi::ScsiTarget> target);

private:
	Ncr5380 bus_;
	std::array<std::unique_ptr<scsi::ScsiTarget>, 7> targets_;
};
