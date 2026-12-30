/*
	device.h

	Abstract Device interface for all emulated hardware devices.

	Every emulated hardware component (VIA, SCC, SCSI, etc.) implements
	this interface. The Rig object owns all devices and dispatches
	memory-mapped I/O through Device::access().
*/

#pragma once
#include <cstdint>

class Rig; // forward declaration

class Device
{
public:
	virtual ~Device() = default;

	// Memory-mapped I/O access (for devices on the bus).
	// Not all devices are memory-mapped (e.g., RTC is wire-driven).
	// Default implementation reports abnormal access and returns Data.
	virtual uint32_t access(uint32_t data, bool writeMem, uint32_t addr);

	// Lifecycle
	// The RESET line: go back to the state of power on.  Rig::reset() calls it on each device, when
	// the Mac starts, when it restarts, and when a program runs the RESET instruction.
	virtual void reset() {}

	// Identity
	virtual const char *name() const = 0;

protected:
	Rig *rig_ = nullptr; // set by Rig when device is registered
	friend class Rig;
};
