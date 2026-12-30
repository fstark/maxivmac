#include "devices/pmu.h"

#include "core/common.h"
#include "core/diag.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "core/wire_bus.h"
#include "devices/rtc.h"
#include "devices/via.h"

#include "devices/adb_shared.h"

#include <algorithm>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace
{
// Commands.  Bit 3 asks for an answer.
constexpr uint8_t kSetPower = 0x10;
constexpr uint8_t kGetPower = 0x18;
constexpr uint8_t kStartADB = 0x20;
constexpr uint8_t kStopPolling = 0x21;
constexpr uint8_t kGetADBResult = 0x28;
constexpr uint8_t kSetTime = 0x30;
constexpr uint8_t kSetOldPram = 0x31;
constexpr uint8_t kSetPram = 0x32;
constexpr uint8_t kGetTime = 0x38;
constexpr uint8_t kGetOldPram = 0x39;
constexpr uint8_t kGetPram = 0x3A;
constexpr uint8_t kSetContrast = 0x40;
constexpr uint8_t kSetBrightness = 0x41;
constexpr uint8_t kGetContrast = 0x48;
constexpr uint8_t kGetBrightness = 0x49;
constexpr uint8_t kGetModem = 0x58;
constexpr uint8_t kGetBattery = 0x68;
constexpr uint8_t kMeasureBattery = 0x69;
constexpr uint8_t kGetCauses = 0x78;
constexpr uint8_t kSleep = 0x7F;
constexpr uint8_t kSetAlarm = 0x80;
constexpr uint8_t kCancelAlarm = 0x82;
constexpr uint8_t kGetAlarm = 0x88;
constexpr uint8_t kSetSoundPower = 0x90;
constexpr uint8_t kGetSoundPower = 0x98;
constexpr uint8_t kSetMemory = 0xE0;
constexpr uint8_t kGetMemory = 0xE8;
constexpr uint8_t kSelfTest = 0xEC;
constexpr uint8_t kAnswers = 0x08;

// Causes of an interrupt
constexpr uint8_t kADBCause = 0x01;

// Of a transaction of the ADB
constexpr uint8_t kPollFlag = 0x04;	  // from the Mac: ask this device again and again
constexpr uint8_t kNoAnswer = 0x10;	  // to the Mac
constexpr uint8_t kOtherCalls = 0x08; // to the Mac: another device has something to say

constexpr uint8_t kNothingOnBus = 0xFF;

uint32_t LongIn(std::span<const uint8_t, 4> bytes)
{
	return uint32_t{bytes[0]} << 24 | bytes[1] << 16 | bytes[2] << 8 | bytes[3];
}

std::vector<uint8_t> BytesOf(uint32_t value)
{
	return {static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16),
			static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
}

void Log(const char *what, std::span<const uint8_t> bytes)
{
	if (!Diag().isEnabled(DiagSubsystem::PMU)) return;
	std::string text;
	for (const uint8_t b : bytes)
		text += std::format(" {:02X}", b);
	DIAG(PMU, "%s%s\n", what, text.c_str());
}

void Schedule(uint32_t microseconds)
{
	constexpr uint32_t kCyclesPerMicrosecond = 8;
	g_ict.add(kICT_PMU_Task,
			  microseconds * kCyclesPerMicrosecond * kCycleScale * g_rig->config().clockMult);
}

/*
	The PMU keeps 128 bytes of the 256 that a clock chip has.  The ROM knows which ones (its
	table is at $9061F4), and refuses the others.
*/
uint8_t PramAddress(uint8_t at)
{
	struct Part
	{
		uint8_t first, address;
	};
	static constexpr std::array kParts{Part{0x60, 0xE0}, Part{0x40, 0x70}, Part{0x20, 0x40},
									   Part{0x00, 0x00}};
	at &= 0x7F;
	const auto part = std::ranges::find_if(kParts, [at](const Part &p) { return at >= p.first; });
	return static_cast<uint8_t>(part->address + at - part->first);
}

/* The 20 bytes that the first Macs had, in the order of the PMU */
uint8_t OldPramAddress(size_t i)
{
	constexpr size_t kInFirstPart = 16;
	return static_cast<uint8_t>(i < kInFirstPart ? 0x10 + i : 0x08 + (i - kInFirstPart));
}
constexpr size_t kOldPramSize = 20;
} // namespace

void PMUDevice::reset()
{
	freeBus();
	causes_ = 0;
	isSleepDue_ = false;
	adbResult_.clear();
	poll_ = Poll::Off;
	planes_ = 0x7F;
	screen_ = {0x10, 0x10};
	hasAlarm_ = false;
	memory_.fill(0);
	/* Two ports of the chip that the ROM reads: nobody holds the keys that adjust the screen, and
	   the battery isn't empty */
	memory_[0xE2] = 0x81;
	memory_[0xEE] = 0x20;
	ADB_DoReset();
	s_adbTalkDatBuf = false;
	s_mouseADBDeltaH = s_mouseADBDeltaV = 0;
}

/* ── The bus: port A, with a request from the Mac and an acknowledge from the PMU ── */

uint8_t PMUDevice::bus() const
{
	uint8_t value = 0;
	for (int bit = 0; bit < 8; bit++)
		value |= static_cast<uint8_t>(g_wires.get(Wire_VIA1_iA0 + bit) << bit);
	return value;
}

void PMUDevice::setBus(uint8_t value)
{
	for (int bit = 0; bit < 8; bit++)
		g_wires.set(Wire_VIA1_iA0 + bit, (value >> bit) & 1);
}

void PMUDevice::requestChangeNtfy()
{
	const bool isRequest = g_wires.get(Wire_PMU_ToReady) == 0;
	if (isRequest && state_ == State::ByteIsOnBus)
	{
		g_wires.set(Wire_PMU_FromReady, 1);
	}
	else if (isRequest)
	{
		if (state_ == State::Preparing) DIAG(PMU, "a new command: the answer is dropped\n");
		state_ = State::Listening;
		receive();
	}
	else if (state_ == State::ByteIsOnBus)
	{
		prepareNextByte();
	}
	else if (g_wires.get(Wire_PMU_FromReady) == 0)
	{
		g_wires.set(Wire_PMU_FromReady, 1);
		constexpr size_t kHeader = 2;
		if (command_.size() >= kHeader && command_.size() == kHeader + command_[1]) endOfCommand();
	}
}

void PMUDevice::receive()
{
	command_.push_back(bus());
	g_wires.set(Wire_PMU_FromReady, 0);
}

void PMUDevice::endOfCommand()
{
	const Packet command = std::move(command_);
	command_.clear();
	answer_.clear();
	sent_ = 0;
	Log("<-", command);
	run(command[0], Packet(command.begin() + 2, command.end()));
	if ((command[0] & kAnswers) != 0)
	{
		if (answer_.empty()) answer({});
		prepareNextByte();
		return;
	}
	setBus(kNothingOnBus);
	interruptSoon();
}

void PMUDevice::answer(Packet data, uint8_t type)
{
	answer_ = {type, static_cast<uint8_t>(data.size())};
	answer_.insert(answer_.end(), data.begin(), data.end());
	Log("->", answer_);
}

void PMUDevice::prepareNextByte()
{
	if (sent_ < answer_.size())
	{
		constexpr uint32_t kMicroseconds = 40; // the Mac waits 150 at most
		state_ = State::Preparing;
		Schedule(kMicroseconds);
		return;
	}
	state_ = State::Listening;
	setBus(kNothingOnBus);
	if (std::exchange(isSleepDue_, false))
	{
		/* The Mac still has to note where it wakes, or to clear its screen */
		constexpr uint32_t kMicroseconds = 50'000;
		state_ = State::FallingAsleep;
		Schedule(kMicroseconds);
		return;
	}
	interruptSoon();
}

void PMUDevice::putNextByte()
{
	setBus(answer_[sent_++]);
	state_ = State::ByteIsOnBus;
	g_wires.set(Wire_PMU_FromReady, 0);
}

void PMUDevice::doTask()
{
	if (state_ == State::Preparing)
		putNextByte();
	else if (state_ == State::FallingAsleep)
	{
		state_ = State::Listening;
		lastSecond_ = ClockSeconds() - 1; // the alarm may be for right now
		rig_->sleep();
	}
	else if (causes_ != 0 && isIdle())
		rig_->findDevice<VIA1Device>()->iCB1_PulseNtfy();
}

/* ── The interrupt ────────────────────────────────────── */

void PMUDevice::interrupt(uint8_t cause)
{
	causes_ |= cause;
	interruptSoon();
}

/*
	Whenever the Mac reads or writes port B, the VIA forgets the interrupt, and each byte of a
	command does that.  So the PMU waits for the end of the command, and says it again until the
	Mac asks for the causes.
*/
void PMUDevice::interruptSoon()
{
	constexpr uint32_t kMicroseconds = 100;
	if (causes_ != 0 && isIdle()) Schedule(kMicroseconds);
}

void PMUDevice::update()
{
	if (poll_ == Poll::On && isIdle() && CheckForADBanyEvt())
	{
		poll_ = Poll::HasFound;
		interrupt(kADBCause);
	}
	else
		interruptSoon();
	giveUpOnMac();
}

/* The Mac left in the middle of something: be ready for the next command */
void PMUDevice::giveUpOnMac()
{
	constexpr int kTicks = 60;
	const bool isWaiting = !isIdle() || (poll_ == Poll::HasFound && causes_ == 0);
	ticksOfWait_ = isWaiting ? ticksOfWait_ + 1 : 0;
	if (ticksOfWait_ < kTicks) return;
	DIAG(PMU, "the Mac went away\n");
	freeBus();
	if (poll_ == Poll::HasFound) poll_ = Poll::On;
}

void PMUDevice::freeBus()
{
	state_ = State::Listening;
	command_.clear();
	answer_.clear();
	sent_ = 0;
	ticksOfWait_ = 0;
	setBus(kNothingOnBus);
	g_wires.set(Wire_PMU_FromReady, 1);
}

/* ── The ADB ──────────────────────────────────────────── */

/* What the poll had found is still in the queue of events, for the next one */
void PMUDevice::stopADB()
{
	poll_ = Poll::Off;
	causes_ &= ~kADBCause;
	adbResult_.clear();
}

/* The Mac doesn't wait for the answer: it gets an interrupt, and then asks for it */
void PMUDevice::startADB(const Packet &data)
{
	if (data.size() < 2) return;
	const uint8_t command = data[0];
	stopADB();
	if ((data[1] & kPollFlag) != 0)
	{
		pollCommand_ = command;
		poll_ = Poll::On;
		ADBMouseDisabled = 0; // the memory test is over
		return;
	}
	s_adbCurCmd = command;
	adbResult_ = {command, 0, 0};
	switch (command & 0x0F)
	{
		case 0:
			ADB_DoReset();
			break;
		case 1:
			ADB_Flush();
			s_adbTalkDatBuf = false; // it has no answer
			break;
		default:
			if ((command & 0x0C) == 0x0C)
				adbResult_ = talk(command);
			else if ((command & 0x0C) == 0x08 && data.size() > 3)
			{
				s_adbSzDatBuf =
					static_cast<uint8_t>(std::min<size_t>(data.size() - 3, ADB_MaxSzDatBuf));
				std::copy_n(data.begin() + 3, s_adbSzDatBuf, s_adbDatBuf);
				ADB_EndListen();
			}
			break;
	}
	interrupt(kADBCause);
}

PMUDevice::Packet PMUDevice::talk(uint8_t command)
{
	s_adbCurCmd = command;
	s_adbTalkDatBuf = false;
	ADB_DoTalk();
	if (!std::exchange(s_adbTalkDatBuf, false)) return {command, kNoAnswer, 0};
	Packet result{command, 0, s_adbSzDatBuf};
	result.insert(result.end(), s_adbDatBuf, s_adbDatBuf + s_adbSzDatBuf);
	return result;
}

/*
	The PMU polls one device, that the Mac chose.  When the other one has something to say, the
	Mac asks them all.
*/
PMUDevice::Packet PMUDevice::takeADBResult()
{
	if (poll_ != Poll::HasFound) return std::exchange(adbResult_, {});
	poll_ = Poll::On;
	const TimedEvent *event = EventQ_Peek(g_ict.nextCount);
	const bool isKey = event && event->kind == EvtQElKind::Key;
	const uint8_t caller = isKey ? s_keyboardADBAddress : s_mouseADBAddress;
	if (pollCommand_ >> 4 == caller) return talk(pollCommand_);
	return {pollCommand_, kNoAnswer | kOtherCalls, 0};
}

/* ── The commands ─────────────────────────────────────── */

void PMUDevice::run(uint8_t code, const Packet &data)
{
	const auto at = [&](size_t i) -> uint8_t { return i < data.size() ? data[i] : 0; };
	Packet reply;
	switch (code)
	{
		case kStartADB:
			return startADB(data);
		case kStopPolling:
			return stopADB();
		case kGetADBResult:
			return answer(takeADBResult());
		case kGetCauses:
			return answer({std::exchange(causes_, uint8_t{0})});
		case kSetTime:
			if (data.size() == 4) SetClockSeconds(LongIn(std::span<const uint8_t, 4>(data)));
			return;
		case kGetTime:
			return answer(BytesOf(ClockSeconds()));
		case kSetOldPram:
			for (size_t i = 0; i < std::min(data.size(), kOldPramSize); i++)
				SetPramByteOfClock(OldPramAddress(i), data[i]);
			return;
		case kGetOldPram:
			for (size_t i = 0; i < kOldPramSize; i++)
				reply.push_back(CurrentPram()[OldPramAddress(i)]);
			return answer(reply);
		case kSetPram:
			for (size_t i = 2; i < data.size(); i++)
				SetPramByteOfClock(PramAddress(static_cast<uint8_t>(data[0] + i - 2)), data[i]);
			return;
		case kGetPram:
			for (int i = 0; i < at(1); i++)
				reply.push_back(CurrentPram()[PramAddress(static_cast<uint8_t>(at(0) + i))]);
			return answer(reply);
		case kSetMemory:
			for (size_t i = 3; i < data.size(); i++)
				memory_[(data[1] + i - 3) & 0xFF] = data[i];
			return;
		case kGetMemory:
			for (int i = 0; i < at(2); i++)
				reply.push_back(memory_[(at(1) + i) & 0xFF]);
			return answer(reply);
		case kSelfTest:
			return answer({0});
		default:
			return runPower(code, data);
	}
}

void PMUDevice::runPower(uint8_t code, const Packet &data)
{
	constexpr uint8_t kHasCharger = 0x01, kFullBattery = 0xC0;
	const uint8_t first = data.empty() ? 0 : data[0];
	switch (code)
	{
		case kSetPower:
			if ((first & 0x80) != 0)
				planes_ |= first & 0x7F;
			else
				planes_ &= static_cast<uint8_t>(~first);
			return;
		case kGetPower:
			return answer({planes_});
		case kSetContrast:
		case kSetBrightness:
			screen_[code - kSetContrast] = first;
			return;
		case kGetContrast:
		case kGetBrightness:
			return answer({screen_[code - kGetContrast]});
		case kGetModem:
			return answer({0}); // there is none
		case kGetBattery:
		case kMeasureBattery:
			return answer({kHasCharger, kFullBattery});
		case kSetSoundPower:
			return; // ours always has it
		case kGetSoundPower:
			return answer({0});
		case kSetAlarm:
			if (data.size() != 4) return;
			alarm_ = LongIn(std::span<const uint8_t, 4>(data));
			hasAlarm_ = true;
			return;
		case kCancelAlarm:
			hasAlarm_ = false;
			return;
		case kGetAlarm:
		{
			Packet reply = BytesOf(alarm_);
			reply.push_back(hasAlarm_ ? 1 : 0);
			return answer(reply);
		}
		case kSleep:
			return sleep(data);
		default:
			Log("ignored:", std::array{code});
			return;
	}
}

// It keeps power, and the settings of the Mac.  Only the exchange with it starts again.
void PMUDevice::wakeNtfy()
{
	DIAG(PMU, "the Mac wakes\n");
	freeBus();
}

/* A key or a click wakes the Mac.  It doesn't see them, nor what came before. */
bool PMUDevice::isTimeToWake()
{
	/* The clock can jump over the alarm.  One that was already over doesn't wake it. */
	const uint32_t before = std::exchange(lastSecond_, ClockSeconds());
	bool isTime = hasAlarm_ && alarm_ - before - 1 < lastSecond_ - before;
	while (const TimedEvent *event = EventQ_Peek(g_ict.nextCount))
	{
		isTime |= event->kind == EvtQElKind::Key && event->u.press.down;
		isTime |= event->kind == EvtQElKind::MouseButton && event->u.press.down;
		EventQ_Pop();
	}
	return isTime;
}

void PMUDevice::sleep(const Packet &data)
{
	constexpr uint8_t kGoodNight = 0x70; // the only type of answer that the ROM looks at
	isSleepDue_ = data == Packet{'M', 'A', 'T', 'T'};
	answer({}, isSleepDue_ ? kGoodNight : 0);
}
