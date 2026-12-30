/*
	PMU — the power manager of the PowerBook 100: the small processor for the keyboard, the
	mouse, the clock, the PRAM, the battery and sleep.  This does what it does, without its
	program.  See docs/features/POWERBOOK100.md
*/
#pragma once

#include "devices/device.h"
#include <array>
#include <cstdint>
#include <vector>

class PMUDevice : public Device
{
public:
	uint32_t access(uint32_t data, bool, uint32_t) override { return data; } // behind the VIA
	void reset() override;
	const char *name() const override { return "PMU"; }

	// The Mac moved its line
	void requestChangeNtfy();
	void doTask();

	// Once per tick: look at the keyboard and the mouse
	void update();

	// Once per tick of a Mac that sleeps: true to wake it
	bool isTimeToWake();
	// It keeps power, and the settings of the Mac.  Only the exchange with it starts again.
	void wakeNtfy() { freeBus(); }

private:
	using Packet = std::vector<uint8_t>;

	enum class State : uint8_t
	{
		Listening,	 // to a command.  Idle when it is empty
		Preparing,	 // the next byte of the answer
		ByteIsOnBus, // of the answer
		FallingAsleep,
	};

	enum class Poll : uint8_t
	{
		Off,
		On,
		HasFound, // the Mac was told, and hasn't asked for it
	};

	void receive();
	void endOfCommand();
	void prepareNextByte();
	void putNextByte();
	bool isIdle() const { return state_ == State::Listening && command_.empty(); }
	uint8_t bus() const;
	void setBus(uint8_t value);
	void freeBus();
	void giveUpOnMac();

	void interrupt(uint8_t cause);
	void interruptSoon();

	void run(uint8_t code, const Packet &data);
	void runPower(uint8_t code, const Packet &data);
	void answer(Packet data, uint8_t type = 0);
	void sleep(const Packet &data);

	void startADB(const Packet &data);
	void stopADB();
	Packet talk(uint8_t command);
	Packet takeADBResult();

	State state_ = State::Listening;
	Packet command_; // code, length, data
	Packet answer_;	 // type, length, data
	size_t sent_ = 0;
	int ticksOfWait_ = 0;
	uint8_t causes_ = 0; // of the interrupt, until the Mac reads them
	bool isSleepDue_ = false;

	Packet adbResult_; // command, status, length, data
	Poll poll_ = Poll::Off;
	uint8_t pollCommand_ = 0;

	uint8_t planes_ = 0;			  // what has power
	std::array<uint8_t, 2> screen_{}; // contrast, brightness
	uint32_t alarm_ = 0;			  // when to wake, in seconds of the clock
	bool hasAlarm_ = false;
	std::array<uint8_t, 0x100> memory_{};
};
