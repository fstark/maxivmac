/*
	rig.h

	Rig class — owns all emulator state: config, CPU, devices,
	wire bus, ICT scheduler, and memory buffers.
*/

#pragma once
#include <memory>
#include <vector>
#include "core/machine_config.h"
#include "core/wire_bus.h"
#include "core/ict_scheduler.h"

class Device;

class Rig
{
public:
	explicit Rig(MachineConfig config);
	~Rig();

	// Lifecycle
	bool init();  // allocate buffers, create devices, build ATT
	void reset(); // the RESET line: resets all devices, but not the memory or the processor
	void start(); // power on, or restart

	// Of a Mac with a power manager, when that one decides it.  Only it and the memory keep power.
	// A Mac that sleeps without a place to wake at is switched off.
	void sleep();
	void wake();
	bool isAsleep() const { return isAsleep_; }
	// The user gave it something, and expects its black screen to react
	void askToWake() { isWakeWanted_ = isAsleep_; }
	bool isWakeWanted() const { return isWakeWanted_; }

	// Accessors
	const MachineConfig &config() const { return config_; }
	MachineConfig &configMut() { return config_; }
	WireBus &wireBus() { return wireBus_; }
	ICTScheduler &ict() { return ict_; }

	// Memory buffers
	uint8_t *ram() const { return ram_.get(); }
	uint8_t *rom() const { return rom_; }
	uint8_t *vidMem() const { return vidMem_.get(); }
	uint8_t *vidROM() const { return vidROM_.get(); }

	void setRom(uint8_t *r) { rom_ = r; }

	uint32_t ramSize() const { return config_.ramSize(); }

	// Device registry
	void addDevice(std::unique_ptr<Device> dev);

	template <typename T> T *findDevice() const
	{
		for (auto &dev : devices_)
		{
			if (auto *p = dynamic_cast<T *>(dev.get()))
			{
				return p;
			}
		}
		return nullptr;
	}

	// Interrupt priority logic
	void recalcIPL();
	uint8_t curIPL() const { return curIPL_; }

private:
	MachineConfig config_;
	WireBus wireBus_;
	ICTScheduler ict_;

	// Memory buffers
	std::unique_ptr<uint8_t[]> ram_;
	uint8_t *rom_ = nullptr; // set externally
	std::unique_ptr<uint8_t[]> vidMem_;
	std::unique_ptr<uint8_t[]> vidROM_;

	// Devices
	std::vector<std::unique_ptr<Device>> devices_;

	// Interrupt state
	uint8_t curIPL_ = 0;

	void resetChipsWithoutPower();
	void forgetSleep();
	bool isAsleep_ = false;
	bool isWakeWanted_ = false;
};

// Global Rig pointer — backward compatibility during migration.
// Removed in final cleanup (Step 4.19).
extern Rig *g_rig;
