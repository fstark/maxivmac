/*
	test_egret.cpp — the Egret of the LC, with a real VIA and a Mac that follows its ROM
*/

#include "doctest/doctest.h"

#include "core/common.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "core/wire_bus.h"
#include "devices/egret.h"
#include "devices/rtc.h"
#include "devices/via.h"
#include "platform/common/event_queue.h"

#include <cstdarg>
#include <memory>
#include <optional>

/* ── What the two chips need from the emulator ────────── */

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

Pram CurrentPram() { return s_pram; }
void SetPramByteOfClock(uint8_t at, uint8_t value) { s_pram[at] = value; }
uint32_t ClockSeconds() { return s_seconds; }
void SetClockSeconds(uint32_t seconds) { s_seconds = seconds; }
TimedEvent *EventQ_Peek(ScaledCycleCount) { return s_event ? &*s_event : nullptr; }
void EventQ_Pop() { s_event.reset(); }
bool FindKeyEvent(int *, bool *) { return false; }
void dbg_printf(const char *, ...) {}

/* ── The Mac ──────────────────────────────────────────── */

namespace
{
using Bytes = std::vector<uint8_t>;

enum Register : uint32_t { kORB = 0, kDDRB = 2, kSR = 10, kACR = 11, kIFR = 13 };
constexpr uint8_t kEgretTalks = 0x08, kFull = 0x10, kSession = 0x20; // of port B; kEgretTalks: when 0
constexpr uint8_t kShiftOut = 0x10;									// of the ACR

class Mac
{
public:
	Mac()
	{
		g_rig = &rig_;
		g_ict = ICTScheduler{};
		g_ict.setCycleAccessors([] { return 0; }, [](int32_t) {});
		g_wires = WireBus{};
		g_wires.init(kMaxWires);
		s_pram = {};
		s_event.reset();
		rig_.addDevice(std::make_unique<VIA1Device>());
		rig_.addDevice(std::make_unique<EgretDevice>());
		via_ = rig_.findDevice<VIA1Device>();
		egret_ = rig_.findDevice<EgretDevice>();
		for (const int line : {Wire_VIA1_iB4, Wire_VIA1_iB5})
			g_wires.onChange(line, [this] { egret_->lineChangeNtfy(); });
		via_->reset();
		egret_->reset();
		write(kORB, 0);
		write(kDDRB, kFull | kSession);
		write(kACR, 0x0C);
		settle();
	}
	~Mac() { g_rig = nullptr; }

	EgretDevice &egret() { return *egret_; }

	// The Egret does all that it can
	void settle()
	{
		constexpr uint32_t kTask = 1u << kICT_Egret;
		for (int i = 0; i < 20 && (g_ict.active & kTask) != 0; i++)
		{
			g_ict.active &= ~kTask;
			egret_->doTask();
		}
	}

	bool isEgretTalking() { return (read(kORB) & kEgretTalks) == 0; }
	bool isShifted()
	{
		settle();
		return (read(kIFR) & 0x04) != 0;
	}

	// False if the Egret talks too: the Mac then gives way.  "meanwhile" is what happens after
	// the Mac has looked, and before the Egret can see that it talks.
	bool send(const Bytes &command, const std::function<void()> &meanwhile = [] {})
	{
		REQUIRE_FALSE(isEgretTalking());
		meanwhile();
		set(kSession);
		write(kACR, read(kACR) | kShiftOut);
		for (size_t i = 0; i < command.size(); i++)
		{
			write(kSR, command[i]);
			set(kFull);
			REQUIRE(isShifted());
			if (i == 0 && isEgretTalking())
			{
				write(kACR, read(kACR) & ~kShiftOut);
				clear(kSession);
				return false;
			}
			clear(kFull);
		}
		write(kACR, read(kACR) & ~kShiftOut);
		(void)read(kSR);
		clear(kSession);
		return true;
	}

	// What the Egret says.  An endless answer is cut after "most" bytes.
	Bytes receive(size_t most = 100)
	{
		settle();
		REQUIRE(isEgretTalking());
		(void)read(kSR);
		set(kSession);
		Bytes packet;
		for (bool isLast = false; !isLast;)
		{
			REQUIRE(isShifted());
			isLast = !isEgretTalking() || packet.size() + 1 == most;
			packet.push_back(read(kSR));
			set(kFull); // shorter than the time that the Egret takes to look
			if (isLast) clear(kSession);
			clear(kFull);
		}
		settle();
		return packet;
	}

	Bytes ask(const Bytes &command)
	{
		REQUIRE(send(command));
		return receive();
	}

private:
	uint8_t read(Register r) { return static_cast<uint8_t>(via_->access(0, false, r)); }
	void write(Register r, int value) { via_->access(static_cast<uint8_t>(value), true, r); }
	void set(uint8_t line) { write(kORB, read(kORB) | line); }
	void clear(uint8_t line) { write(kORB, read(kORB) & ~line); }

	Rig rig_{MachineConfigForModel(MacModel::LC)};
	VIA1Device *via_ = nullptr;
	EgretDevice *egret_ = nullptr;
};
} // namespace

TEST_CASE("egret: the clock and the PRAM")
{
	Mac mac;
	CHECK(mac.ask({1, 0x09, 0x12, 0x34, 0x56, 0x78}) == Bytes{1, 0, 0x09});
	CHECK(s_seconds == 0x12345678);
	CHECK(mac.ask({1, 0x03}) == Bytes{1, 0, 0x03, 0x12, 0x34, 0x56, 0x78});

	CHECK(mac.ask({1, 0x0C, 0, 0x10, 0xA5, 0x5A}) == Bytes{1, 0, 0x0C});
	CHECK(s_pram[0x10] == 0xA5);
	CHECK(s_pram[0x11] == 0x5A);
	/* The Egret goes on until the Mac stops it */
	REQUIRE(mac.send({1, 0x07, 0, 0x10}));
	CHECK(mac.receive(6) == Bytes{1, 0, 0x07, 0xA5, 0x5A, 0});
	CHECK(mac.ask({1, 0x03}).size() == 7);
}

TEST_CASE("egret: the keyboard, the mouse, and nobody")
{
	Mac mac;
	/* Talk register 3: the device and its kind */
	CHECK(mac.ask({0, 0x2F}).size() == 5);
	CHECK(mac.ask({0, 0x3F}).size() == 5);
	const Bytes nobody = mac.ask({0, 0x5F});
	CHECK(nobody == Bytes{0, 2, 0x5F});
}

TEST_CASE("egret: it says when the mouse moves, once the Mac asked for it")
{
	Mac mac;
	const auto move = []
	{
		TimedEvent event{};
		event.kind = EvtQElKind::MouseDelta;
		event.u.pos.h = 3;
		event.u.pos.v = 5;
		s_event = event;
	};
	move();
	mac.egret().update();
	mac.settle();
	CHECK_FALSE(mac.isEgretTalking());

	CHECK(mac.ask({1, 0x01, 1}) == Bytes{1, 0, 0x01});
	mac.egret().update();
	const Bytes packet = mac.receive();
	REQUIRE(packet.size() == 5);
	CHECK(packet[1] == 0x40);
	CHECK((packet[3] & 0x7F) == 5);
	CHECK((packet[4] & 0x7F) == 3);
}

/* An LC stopped there for ever, on its gray screen */
TEST_CASE("egret: when both start at the same time, the Mac says it again")
{
	Mac mac;
	CHECK(mac.ask({1, 0x1B, 1}) == Bytes{1, 0, 0x1B});
	const auto second = [&]
	{
		mac.egret().secondNtfy();
		mac.settle();
	};
	CHECK_FALSE(mac.send({1, 0x03}, second));
	CHECK(mac.receive() == Bytes{3, 0});
	CHECK(mac.ask({1, 0x03}).size() == 7);
}
