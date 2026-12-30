/*
	ASC — Apple Sound Chip emulation
*/
#pragma once

#include "devices/device.h"
#include <cstdint>

class ASCDevice : public Device
{
public:
	uint32_t access(uint32_t data, bool writeMem, uint32_t addr) override;
	void reset() override;
	const char *name() const override { return "ASC"; }

	// Called each sub-tick to feed audio samples to the host.
	virtual void subTick(int subTick);

	// The ROM fades its startup sound with a CPU loop: it needs 1x speed.
	virtual bool playingStartupSound() const;

private:
	void interrupt();
};
