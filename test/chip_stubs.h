/*
	chip_stubs.h — what a VIA and the chip behind it need from the emulator, to test them without a
	Mac.  Each program that includes it tests one such chip.
*/
#pragma once

#include "core/common.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "core/wire_bus.h"
#include "devices/rtc.h"
#include "devices/via.h"
#include "platform/common/event_queue.h"

#include <cstdarg>
#include <memory>
#include <optional>

ICTScheduler g_ict;
Rig *g_rig = nullptr;
bool g_wantMacReset = false;
static Pram s_pram{};
static uint32_t s_seconds = 0;
static std::optional<TimedEvent> s_event;

Rig::Rig(MachineConfig config) : config_(std::move(config)) {}
Rig::~Rig() = default;
void Rig::addDevice(std::unique_ptr<Device> dev)
{
	dev->rig_ = this;
	devices_.push_back(std::move(dev));
}

Pram CurrentPram()
{
	return s_pram;
}
void SetPramByteOfClock(uint8_t at, uint8_t value)
{
	s_pram[at] = value;
}
uint32_t ClockSeconds()
{
	return s_seconds;
}
void SetClockSeconds(uint32_t seconds)
{
	s_seconds = seconds;
}
TimedEvent *EventQ_Peek(ScaledCycleCount)
{
	return s_event ? &*s_event : nullptr;
}
void EventQ_Pop()
{
	s_event.reset();
}
bool FindKeyEvent(int *, bool *)
{
	return false;
}
void dbg_printf(const char *, ...) {}

/* An empty emulator, before a chip is made */
inline void StartWithoutChips(Rig &rig)
{
	g_rig = &rig;
	g_ict = ICTScheduler{};
	g_ict.setCycleAccessors([] { return 0; }, [](int32_t) {});
	g_wires = WireBus{};
	g_wires.init(kMaxWires);
	s_pram = {};
	s_event.reset();
	rig.addDevice(std::make_unique<VIA1Device>());
}

inline void MoveMouse(uint8_t h, uint8_t v)
{
	TimedEvent event{};
	event.kind = EvtQElKind::MouseDelta;
	event.u.pos.h = h;
	event.u.pos.v = v;
	s_event = event;
}
