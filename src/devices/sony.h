/*
	Sony — Floppy / disk image access device
*/
#pragma once

#include "devices/device.h"
#include "devices/disk_cost.h"
#include <cstdint>
#include <string.h>

class SonyDevice : public Device
{
public:
	uint32_t access(uint32_t data, bool /*writeMem*/, uint32_t /*addr*/) override { return data; }
	void reset() override;
	const char *name() const override { return "Sony"; }

	// Extension trap handlers for disk/Sony toolbox calls.
	void extnDiskAccess(uint32_t p);
	void extnSonyAccess(uint32_t p);
	void setQuitOnEject();
	void update();
	// There is a disk that the Mac hasn't seen yet
	bool hasNewDisk() const;

	// Time of each read and write.  The driver must have been installed with its
	// waiting loop (see Sony_InstallWait in rom.cpp).
	void setDiskCost(const DiskCost &cost) { diskWait_.setCost(cost); }

	// Command of the waiting loop: result 1 = ask again, 0 = go on
	static constexpr uint8_t kCmndPrimeWait = 9;

private:
	uint16_t primeWait(uint32_t p);

	DiskWait diskWait_;
};
