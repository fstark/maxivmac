/*
	rig.cpp

	Rig class implementation — owns all emulator state.
*/

#include "core/rig.h"
#include "core/diag.h"
#include "core/endian.h"
#include "core/machine.h"
#include "cpu/cpu.h"
#include "cpu/m68k.h"
#include "devices/device.h"
#include "platform/platform.h"

// Device headers — needed to create instances and set global pointers
#include "devices/iwm.h"
#include "devices/scc.h"
#include "devices/scsi.h"
#include "devices/via.h"
#include "devices/via2.h"
#include "devices/rtc.h"
#include "devices/adb.h"
#include "devices/asc.h"
#include "devices/screen.h"
#include "devices/video.h"
#include "devices/sony.h"
#include "devices/rom.h"
#include "devices/mouse.h"
#include "devices/keyboard.h"
#include "devices/sound.h"
#include "devices/pmu.h"
#include "devices/egret.h"
#include "devices/v8.h"
#include "devices/v8_sound.h"

// Global Rig pointer for backward compatibility during migration
Rig *g_rig = nullptr;

Rig::Rig(MachineConfig config) : config_(std::move(config)) {}

Rig::~Rig()
{
	if (g_rig == this)
	{
		g_rig = nullptr;
	}
}

bool Rig::init()
{
	// Set global pointer for backward compatibility.
	g_rig = this;

	// Set runtime screen globals from config (used by platform layer macros).
	g_screenWidth = config_.screenWidth;
	g_screenHeight = config_.screenHeight;
	g_screenDepth = config_.screenDepth;
	g_colorModeWorks = (config_.screenDepth > 0);

	// Create device instances and set backward-compatible global pointers.
	// The order doesn't matter for construction, but we group by subsystem.

	// Always-present devices
	addDevice(std::make_unique<IWMDevice>());
	addDevice(std::make_unique<SCCDevice>());
	addDevice(std::make_unique<SCSIDevice>());
	addDevice(std::make_unique<ROMDevice>());
	addDevice(std::make_unique<SonyDevice>());
	addDevice(std::make_unique<MouseDevice>());
	addDevice(std::make_unique<ScreenDevice>());

	// Conditional devices based on config
	if (config_.emVIA1)
	{
		addDevice(std::make_unique<VIA1Device>());
	}
	if (config_.emVIA2)
	{
		addDevice(std::make_unique<VIA2Device>());
	}
	if (config_.emRTC)
	{
		addDevice(std::make_unique<RTCDevice>());
	}
	if (config_.emADB)
	{
		addDevice(std::make_unique<ADBDevice>());
	}
	if (config_.emV8)
	{
		addDevice(std::make_unique<V8Device>());
		addDevice(std::make_unique<V8SoundDevice>());
		addDevice(std::make_unique<EgretDevice>());
	}
	else if (config_.emASC)
	{
		addDevice(std::make_unique<ASCDevice>());
	}
	if (config_.emVidCard)
	{
		addDevice(std::make_unique<VideoDevice>());
	}
	if (config_.emClassicKbrd)
	{
		addDevice(std::make_unique<KeyboardDevice>());
	}
	if (config_.emClassicSnd)
	{
		addDevice(std::make_unique<SoundDevice>());
	}
	if (config_.emPMU)
	{
		addDevice(std::make_unique<PMUDevice>());
	}

	return true;
}

void Rig::reset()
{
	for (auto &dev : devices_)
	{
		dev->reset();
	}
	ExtnReset();
}

/* Low memory: what the ROM must do when the processor starts.  0 before Shut Down. */
static constexpr uint32_t kWarmStart = 0xCFC;

void Rig::sleep()
{
	if (get_vm_long(kWarmStart) == 0) return PowerOff();
	DIAG(PMU, "the Mac sleeps\n");
	isAsleep_ = true;
	isWakeWanted_ = false;
	resetChipsWithoutPower();
	m68k_waitForReset();
}

/* The disks, the clock and the shared folder don't notice.  The ROM finds its way back. */
void Rig::wake()
{
	isAsleep_ = false;
	resetChipsWithoutPower();
	findDevice<PMUDevice>()->wakeNtfy();
	MemoryReset();
	g_cpu.reset();
}

void Rig::resetChipsWithoutPower()
{
	findDevice<VIA1Device>()->reset();
	findDevice<SCCDevice>()->reset();
	findDevice<IWMDevice>()->reset();
	findDevice<ASCDevice>()->reset();
	findDevice<SCSIDevice>()->losePower();
}

/* What the ROM wrote before a sleep would make it wake up, even after a reset of its chips.  It
   replaced the value of a Mac that is awake. */
void Rig::forgetSleep()
{
	constexpr uint32_t kWakeUp = 0x53415241;	  // 'SARA'
	constexpr uint32_t kRestart = 0x574C5343; // 'WLSC'
	isAsleep_ = false;
	/* In the RAM itself: the ROM may be at 0 */
	if (config_.emPMU && get_ram_long(kWarmStart) == kWakeUp) put_ram_long(kWarmStart, kRestart);
}

void Rig::start()
{
	forgetSleep();
	/* The devices first: the output lines of the VIAs select the Mac II's memory layout, among
	   others, and its ROM fails its RAM test on the old one. */
	reset();
	MemoryReset();
	g_ict.zap();
	g_cpu.reset();
}

void Rig::addDevice(std::unique_ptr<Device> dev)
{
	dev->rig_ = this;
	devices_.push_back(std::move(dev));
}

void Rig::recalcIPL()
{
	// Placeholder — will be populated from VIAorSCCinterruptChngNtfy()
	// logic in machine.cpp during Step 4.12/4.14.
}
