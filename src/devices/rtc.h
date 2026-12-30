/*
	RTC — Real-Time Clock (serial bit-bang protocol via VIA)
*/
#pragma once

#include "core/pram.h"
#include "devices/device.h"
#include <cstdint>

/* VendorUse2 of the card in slot 9: the size that Monitors chose for the next start, as the ID of its
   sResource.  The byte before it is the depth, kept by the System. */
inline constexpr uint8_t kVideoSizeInPRAM = 0x49;

Pram CurrentPram();
void SetPram(const Pram &pram); // before the Mac starts
// For the Egret, which has the clock and the PRAM of the LC
void SetPramByteOfClock(uint8_t at, uint8_t value);
uint32_t ClockSeconds();
void SetClockSeconds(uint32_t seconds);

uint32_t PramChanges();			// goes up each time that a byte gets another value

class RTCDevice : public Device
{
public:
	uint32_t access(uint32_t data, bool /*writeMem*/, uint32_t /*addr*/) override
	{
		return data;
	} // Not memory-mapped
	void reset() override;
	const char *name() const override { return "RTC"; }

	bool init();

	// One-second tick: advance the clock counter.
	void interrupt();
	// The same for a Mac that sleeps: it isn't told, so there is nothing to count one by one
	void updateAsleep();

	// VIA wire callbacks for the serial bit-bang protocol.
	void unEnabledChangeNtfy();
	void clockChangeNtfy();
	void dataLineChangeNtfy();
};
