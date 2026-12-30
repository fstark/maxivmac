/*
	test_pmu.cpp — the power manager of the PowerBook 100, with a real VIA and a Mac that follows
	its ROM (at $904416)
*/

#include "doctest/doctest.h"

#include "chip_stubs.h"
#include "devices/pmu.h"

#include <utility>

static bool s_isAsleep = false;
void Rig::sleep()
{
	s_isAsleep = true;
}

/* ── The Mac ──────────────────────────────────────────── */

namespace
{
using Bytes = std::vector<uint8_t>;

enum Register : uint32_t
{
	kORB = 0,
	kDDRB = 2,
	kDDRA = 3,
	kPCR = 12,
	kIFR = 13,
	kORA = 15
};
constexpr uint8_t kRequest = 0x01, kAcknowledge = 0x02; // of port B; both when 0
constexpr uint8_t kInterrupt = 0x10;					// of the IFR

class Mac
{
public:
	Mac()
	{
		StartWithoutChips(rig_);
		s_isAsleep = false;
		rig_.addDevice(std::make_unique<PMUDevice>());
		via_ = rig_.findDevice<VIA1Device>();
		pmu_ = rig_.findDevice<PMUDevice>();
		g_wires.onChange(Wire_PMU_ToReady, [this] { pmu_->requestChangeNtfy(); });
		via_->reset();
		pmu_->reset();
		write(kORB, kRequest);
		write(kDDRB, 0xB9);
		write(kDDRA, 0);
	}
	~Mac() { g_rig = nullptr; }

	PMUDevice &pmu() { return *pmu_; }

	// The PMU does all that it can
	void settle()
	{
		constexpr uint32_t kTask = 1u << kICT_PMU_Task;
		for (int i = 0; i < 20 && (g_ict.active & kTask) != 0; i++)
		{
			g_ict.active &= ~kTask;
			pmu_->doTask();
		}
	}

	// Without its answer
	void send(uint8_t code, const Bytes &data = {})
	{
		REQUIRE(read(kORA) == 0xFF); // the PMU is ready
		write(kDDRA, 0xFF);
		sendByte(code);
		sendByte(static_cast<uint8_t>(data.size()));
		for (const uint8_t b : data)
			sendByte(b);
		write(kDDRA, 0);
	}

	// Type, length and data
	Bytes receive()
	{
		Bytes answer;
		while (answer.size() < 2 || answer.size() < 2u + answer[1])
			answer.push_back(receiveByte());
		settle();
		return answer;
	}

	uint8_t receiveByte()
	{
		settle();
		REQUIRE_FALSE(isHigh(kAcknowledge));
		write(kORB, read(kORB) & ~kRequest);
		const uint8_t value = read(kORA);
		REQUIRE(isHigh(kAcknowledge));
		write(kORB, read(kORB) | kRequest);
		return value;
	}

	Bytes ask(uint8_t code, const Bytes &data = {})
	{
		send(code, data);
		return receive();
	}

	// The PMU can only tell the Mac when its bus is free
	bool isInterrupted()
	{
		settle();
		return (read(kIFR) & kInterrupt) != 0;
	}

	// What the ROM does about an interrupt.  Returns the result of the ADB.
	Bytes interruptAndADB()
	{
		REQUIRE(isInterrupted());
		REQUIRE(ask(0x78) == Bytes{0, 1, 1});
		return ask(0x28);
	}

	uint8_t read(Register r) { return static_cast<uint8_t>(via_->access(0, false, r)); }
	void write(Register r, int value) { via_->access(static_cast<uint8_t>(value), true, r); }

private:
	bool isHigh(uint8_t line) { return (read(kORB) & line) != 0; }
	void sendByte(uint8_t value)
	{
		REQUIRE(isHigh(kAcknowledge));
		write(kORA, value);
		write(kORB, read(kORB) & ~kRequest);
		REQUIRE_FALSE(isHigh(kAcknowledge));
		write(kORB, read(kORB) | kRequest);
	}

	Rig rig_{MachineConfigForModel(MacModel::PB100)};
	VIA1Device *via_ = nullptr;
	PMUDevice *pmu_ = nullptr;
};
} // namespace

TEST_CASE("pmu: the clock")
{
	Mac mac;
	mac.send(0x30, {0x12, 0x34, 0x56, 0x78});
	CHECK(s_seconds == 0x12345678);
	CHECK(mac.ask(0x38) == Bytes{0, 4, 0x12, 0x34, 0x56, 0x78});
}

TEST_CASE("pmu: the PRAM, that has holes")
{
	Mac mac;
	/* The four parts of 32 bytes, across the end of the second one */
	mac.send(0x32, {0x3F, 2, 0xA5, 0x5A});
	CHECK(s_pram[0x5F] == 0xA5);
	CHECK(s_pram[0x70] == 0x5A);
	CHECK(mac.ask(0x3A, {0x3F, 2}) == Bytes{0, 2, 0xA5, 0x5A});
	s_pram[0x1F] = 1;
	s_pram[0x40] = 2;
	s_pram[0x8F] = 3;
	s_pram[0xE0] = 4;
	s_pram[0xFF] = 5;
	CHECK(mac.ask(0x3A, {0x1F, 2}) == Bytes{0, 2, 1, 2});
	CHECK(mac.ask(0x3A, {0x5F, 2}) == Bytes{0, 2, 3, 4});
	CHECK(mac.ask(0x3A, {0x7F, 1}) == Bytes{0, 1, 5});

	/* The bytes of the first Macs */
	Bytes old(20);
	for (uint8_t i = 0; i < old.size(); i++)
		old[i] = 0x40 + i;
	mac.send(0x31, old);
	CHECK(s_pram[0x10] == 0x40);
	CHECK(s_pram[0x08] == 0x50);
	CHECK(mac.ask(0x39).size() == 22);
	CHECK(mac.ask(0x39)[2 + 19] == 0x53);
}

TEST_CASE("pmu: the devices of the ADB, and nobody")
{
	Mac mac;
	mac.send(0x20, {0x2F, 1, 0}); // Talk register 3: the device and its kind
	CHECK(mac.interruptAndADB().size() == 7);
	mac.send(0x20, {0x3F, 1, 0});
	CHECK(mac.interruptAndADB().size() == 7);
	mac.send(0x20, {0x5F, 1, 0});
	CHECK(mac.interruptAndADB() == Bytes{0, 3, 0x5F, 0x10, 0});
	/* A reset too must end with an interrupt: the ROM waits for it */
	mac.send(0x20, {0x00, 1, 0});
	CHECK(mac.interruptAndADB() == Bytes{0, 3, 0x00, 0, 0});
	CHECK_FALSE(mac.isInterrupted());
}

TEST_CASE("pmu: the mouse, that the Mac polls")
{
	Mac mac;
	MoveMouse(3, 5);
	mac.pmu().update();
	CHECK_FALSE(mac.isInterrupted()); // nobody asked

	mac.send(0x20, {0x3C, 4, 0});
	CHECK_FALSE(mac.isInterrupted());
	mac.pmu().update();
	const Bytes result = mac.interruptAndADB();
	REQUIRE(result.size() == 7);
	CHECK(result[2] == 0x3C);
	CHECK((result[5] & 0x7F) == 5);
	CHECK((result[6] & 0x7F) == 3);

	/* The polling goes on, until the Mac stops it */
	MoveMouse(1, 1);
	mac.pmu().update();
	CHECK(mac.interruptAndADB().size() == 7);
	MoveMouse(1, 1);
	mac.pmu().update();
	mac.send(0x21); // also forgets what the Mac didn't read
	mac.pmu().update();
	CHECK_FALSE(mac.isInterrupted());
}

TEST_CASE("pmu: the mouse moves while the Mac polls the keyboard")
{
	Mac mac;
	mac.send(0x20, {0x2C, 4, 0});
	MoveMouse(3, 5);
	mac.pmu().update();
	/* Another device calls: the Mac asks them all */
	CHECK(mac.interruptAndADB() == Bytes{0, 3, 0x2C, 0x18, 0});
	mac.send(0x20, {0x3C, 0, 0});
	const Bytes result = mac.interruptAndADB();
	REQUIRE(result.size() == 7);
	CHECK((result[6] & 0x7F) == 3);
}

TEST_CASE("pmu: the Mac and the PMU talk at the same time, and nothing is lost")
{
	Mac mac;
	mac.send(0x20, {0x3C, 4, 0});
	MoveMouse(3, 5);
	mac.pmu().update();
	/* Before the interrupt, the Mac begins a command.  Each access to port B erases it. */
	CHECK(mac.ask(0x38).size() == 6);
	CHECK(mac.interruptAndADB().size() == 7);

	/* The interrupt comes, and the ROM erases it before it looks */
	MoveMouse(3, 5);
	mac.pmu().update();
	REQUIRE(mac.isInterrupted());
	(void)mac.read(kORB);
	CHECK_FALSE((mac.read(kIFR) & kInterrupt) != 0);
	mac.pmu().update();
	CHECK(mac.interruptAndADB().size() == 7);

	/* The PMU has found something, and the Mac asks for something else: the event isn't lost */
	MoveMouse(3, 5);
	mac.pmu().update();
	mac.send(0x20, {0x2C, 0, 0});
	CHECK(mac.interruptAndADB() == Bytes{0, 3, 0x2C, 0x10, 0});
	mac.send(0x20, {0x3C, 4, 0});
	mac.pmu().update();
	CHECK(mac.interruptAndADB().size() == 7);
}

TEST_CASE("pmu: a Mac that gives up in the middle of an answer can go on")
{
	Mac mac;
	mac.send(0x38);
	(void)mac.receiveByte();
	for (int tick = 0; tick < 60; tick++)
	{
		mac.settle();
		mac.pmu().update();
	}
	CHECK(mac.ask(0x38).size() == 6);

	/* The Mac reads the causes, but not the result of the poll */
	mac.send(0x20, {0x3C, 4, 0});
	MoveMouse(3, 5);
	mac.pmu().update();
	REQUIRE(mac.isInterrupted());
	CHECK(mac.ask(0x78) == Bytes{0, 1, 1});
	for (int tick = 0; tick < 61; tick++)
		mac.pmu().update();
	CHECK(mac.interruptAndADB().size() == 7);
}

TEST_CASE("pmu: sleep, after the Mac could write where it wakes")
{
	Mac mac;
	mac.send(0x20, {0x3C, 4, 0});
	/* Only with the password */
	CHECK(mac.ask(0x7F, {'M', 'A', 'T', 'E'}) == Bytes{0, 0});
	CHECK_FALSE(s_isAsleep);

	mac.send(0x7F, {'M', 'A', 'T', 'T'});
	CHECK(mac.receiveByte() == 0x70);
	CHECK(mac.receiveByte() == 0);
	CHECK_FALSE(s_isAsleep);
	mac.settle();
	CHECK(s_isAsleep);

	MoveMouse(3, 5);
	CHECK_FALSE(mac.pmu().isTimeToWake());
	TimedEvent key{};
	key.kind = EvtQElKind::Key;
	key.u.press.down = true;
	s_event = key;
	CHECK(mac.pmu().isTimeToWake());
	CHECK_FALSE(s_event); // the Mac won't type it

	/* The ROM doesn't ask again for the polling */
	mac.pmu().wakeNtfy();
	MoveMouse(3, 5);
	mac.pmu().update();
	CHECK(mac.interruptAndADB().size() == 7);
}

TEST_CASE("pmu: the time to wake")
{
	Mac mac;
	s_seconds = 0x1000;
	CHECK(mac.ask(0x88) == Bytes{0, 5, 0, 0, 0, 0, 0});
	mac.send(0x80, {0, 0, 0x10, 0x02});
	CHECK(mac.ask(0x88) == Bytes{0, 5, 0, 0, 0x10, 0x02, 1});
	const auto fallAsleep = [&mac]
	{
		mac.ask(0x7F, {'M', 'A', 'T', 'T'});
		mac.settle();
		REQUIRE(std::exchange(s_isAsleep, false));
	};
	fallAsleep();
	CHECK_FALSE(mac.pmu().isTimeToWake());
	s_seconds = 0x1002;
	CHECK(mac.pmu().isTimeToWake());
	CHECK_FALSE(mac.pmu().isTimeToWake()); // once

	/* It is over: the Mac can sleep */
	s_seconds = 0x1003;
	fallAsleep();
	CHECK_FALSE(mac.pmu().isTimeToWake());
	s_seconds = 0x2000;
	CHECK_FALSE(mac.pmu().isTimeToWake());

	/* For the second when it falls asleep */
	mac.send(0x80, {0, 0, 0x20, 0x00});
	fallAsleep();
	CHECK(mac.pmu().isTimeToWake());

	/* The host slept too, and the clock jumps */
	mac.send(0x80, {0, 0, 0x30, 0x00});
	fallAsleep();
	CHECK_FALSE(mac.pmu().isTimeToWake());
	s_seconds = 0x3100;
	CHECK(mac.pmu().isTimeToWake());

	mac.send(0x80, {0, 0, 0x32, 0x00});
	mac.send(0x82); // cancelled
	fallAsleep();
	s_seconds = 0x3300;
	CHECK_FALSE(mac.pmu().isTimeToWake());
}
