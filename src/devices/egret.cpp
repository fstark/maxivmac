#include "devices/egret.h"

#include "core/common.h"
#include "core/diag.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "core/wire_bus.h"
#include "devices/rtc.h"
#include "devices/via.h"

#include "devices/adb_shared.h"

#include <format>
#include <string>

namespace
{
// Types of packets
constexpr uint8_t kADB = 0;
constexpr uint8_t kPseudo = 1;
constexpr uint8_t kError = 2;
constexpr uint8_t kTimer = 3;

// Commands that aren't for the ADB
constexpr uint8_t kAutoPoll = 0x01;
constexpr uint8_t kGetMemory = 0x02;
constexpr uint8_t kGetTime = 0x03;
constexpr uint8_t kGetPram = 0x07;
constexpr uint8_t kSetMemory = 0x08;
constexpr uint8_t kSetTime = 0x09;
constexpr uint8_t kPowerDown = 0x0A;
constexpr uint8_t kSetPram = 0x0C;
constexpr uint8_t kReset = 0x11;
constexpr uint8_t kSetPollRate = 0x14;
constexpr uint8_t kGetPollRate = 0x16;
constexpr uint8_t kSetDevices = 0x19;
constexpr uint8_t kGetDevices = 0x1A;
constexpr uint8_t kSetSecondMode = 0x1B;

// Flags of an answer of the ADB
constexpr uint8_t kNoAnswer = 0x02;
constexpr uint8_t kFromPolling = 0x40;

// Where the PRAM is in the memory of the chip
constexpr uint16_t kPramAt = 0x100;

void Log(const char *what, std::span<const uint8_t> bytes)
{
	if (!Diag().isEnabled(DiagSubsystem::EGRET)) return;
	std::string text;
	for (const uint8_t b : bytes)
		text += std::format(" {:02X}", b);
	DIAG(EGRET, "%s%s\n", what, text.c_str());
}
} // namespace

void EgretDevice::reset()
{
	command_.clear();
	replies_.clear();
	sent_ = 0;
	isSending_ = isSessionSeen_ = wasFull_ = wasSession_ = isByteDue_ = isByteWaiting_ = false;
	isAutoPolling_ = false;
	secondMode_ = 0;
	g_wires.set(Wire_VIA1_iB3, 1);
	ADB_DoReset();
	s_adbTalkDatBuf = false;
	s_mouseADBDeltaH = s_mouseADBDeltaV = 0;
}

// The real chip takes some time to see a change
static void Schedule()
{
	constexpr uint32_t kMicroseconds = 100;
	g_ict.add(kICT_Egret, kMicroseconds * 8 * kCycleScale * g_rig->config().clockMult);
}

// A pulse can be shorter than the time that the chip takes to look at it
void EgretDevice::lineChangeNtfy()
{
	const bool isFull = g_wires.get(Wire_VIA1_iB4) != 0;
	const bool isSession = g_wires.get(Wire_VIA1_iB5) != 0;
	if (isSending_ && isSession && !wasSession_) isSessionSeen_ = isByteDue_ = true;
	wasSession_ = isSession;
	if (isFull != wasFull_)
	{
		if (!isSending_ || isMacSending())
			isByteWaiting_ |= isFull && isSession;
		else if (isSessionSeen_)
			isByteDue_ |= !isFull;
		wasFull_ = isFull;
	}
	Schedule();
}

void EgretDevice::doTask()
{
	const bool isSession = g_wires.get(Wire_VIA1_iB5) != 0;

	if (isSending_)
	{
		if (isByteWaiting_) giveWay();
		else if (isSessionSeen_ && !isSession) endSending();
		else if (isByteDue_ && !isMacSending()) send();
	}
	else if (isSession)
	{
		if (isByteWaiting_) receive();
	}
	else if (!command_.empty())
	{
		const Packet command = std::move(command_);
		command_.clear();
		run(command);
	}
	if (!isSending_ && !isSession) startSending();
}

void EgretDevice::receive()
{
	isByteWaiting_ = false;
	command_.push_back(rig_->findDevice<VIA1Device>()->shiftOutData());
}

// Only when the Mac listens
bool EgretDevice::shiftIn(uint8_t value)
{
	constexpr uint8_t kShiftMode = 0x1C;
	constexpr uint8_t kShiftInExternal = 0x0C;
	auto *via = rig_->findDevice<VIA1Device>();
	if ((via->d_.ACR & kShiftMode) != kShiftInExternal) return false;
	via->shiftInData(value);
	return true;
}

bool EgretDevice::isMacSending() const
{
	constexpr uint8_t kShiftOut = 0x10;
	return (rig_->findDevice<VIA1Device>()->d_.ACR & kShiftOut) != 0;
}

/*
	Both started at the same time.  The Mac waits until its byte is out, sees that the Egret
	talks, and stops: it sends its command again later.  So the byte is lost, and the Egret
	starts again when the Mac listens.
*/
void EgretDevice::giveWay()
{
	(void)rig_->findDevice<VIA1Device>()->shiftOutData();
	g_wires.set(Wire_VIA1_iB3, 0);
	isByteWaiting_ = isSessionSeen_ = isByteDue_ = false;
	sent_ = 0;
	DIAG(EGRET, "both started: the Mac sends again\n");
}

void EgretDevice::startSending()
{
	if (replies_.empty()) return;
	g_wires.set(Wire_VIA1_iB3, 0);
	if (!shiftIn(0))
	{
		g_wires.set(Wire_VIA1_iB3, 1);
		Schedule();
		return;
	}
	isSending_ = true;
	isSessionSeen_ = isByteDue_ = isByteWaiting_ = false;
	sent_ = 0;
}

void EgretDevice::send()
{
	const Reply &reply = replies_.front();
	const size_t size = reply.packet.size();
	const bool isMemory = reply.memoryAt >= 0;
	if (sent_ >= size && !isMemory) return;
	if (sent_ + 1 == size && !isMemory) g_wires.set(Wire_VIA1_iB3, 1);
	const uint8_t value =
		sent_ < size ? reply.packet[sent_] : memory(static_cast<uint16_t>(reply.memoryAt + sent_ - size));
	if (!shiftIn(value))
	{
		Schedule();
		return;
	}
	sent_++;
	isByteDue_ = false;
}

void EgretDevice::endSending()
{
	g_wires.set(Wire_VIA1_iB3, 1);
	isSending_ = isByteDue_ = false;
	replies_.pop_front();
	if (!replies_.empty()) Schedule();
}

void EgretDevice::queue(Packet packet, int memoryAt)
{
	Log(memoryAt < 0 ? "->" : "-> with memory", packet);
	replies_.push_back({std::move(packet), memoryAt});
	Schedule();
}

uint8_t EgretDevice::memory(uint16_t at) const
{
	if (at >= kPramAt && at < kPramAt + 0x100) return CurrentPram()[at - kPramAt];
	return 0;
}

void EgretDevice::setMemory(uint16_t at, uint8_t value)
{
	if (at >= kPramAt && at < kPramAt + 0x100) SetPramByteOfClock(at - kPramAt, value);
}

void EgretDevice::run(const Packet &command)
{
	Log("<-", command);
	switch (command[0])
	{
		case kADB: runADB(command); break;
		case kPseudo: runPseudo(command); break;
		default: queue({kError, 1, command[0]}); break;
	}
}

void EgretDevice::runADB(const Packet &command)
{
	if (command.size() < 2) return queue({kError, 1, kADB});
	s_adbCurCmd = command[1];
	s_adbTalkDatBuf = false;
	Packet reply{kADB, 0, command[1]};
	switch (command[1] & 0x0F)
	{
		case 0: ADB_DoReset(); break;
		case 1:
			ADB_Flush();
			s_adbTalkDatBuf = false;
			break;
		default:
			if ((command[1] & 0x0C) == 0x08)
			{
				s_adbSzDatBuf = static_cast<uint8_t>(std::min<size_t>(command.size() - 2, ADB_MaxSzDatBuf));
				std::copy_n(command.begin() + 2, s_adbSzDatBuf, s_adbDatBuf);
				ADB_EndListen();
			}
			else if ((command[1] & 0x0C) == 0x0C)
			{
				ADB_DoTalk();
				if (s_adbTalkDatBuf)
					reply.insert(reply.end(), s_adbDatBuf, s_adbDatBuf + s_adbSzDatBuf);
				else
					reply[1] = kNoAnswer;
				s_adbTalkDatBuf = false;
			}
			break;
	}
	queue(std::move(reply));
}

void EgretDevice::runPseudo(const Packet &command)
{
	if (command.size() < 2) return queue({kError, 1, kPseudo});
	const uint8_t code = command[1];
	const auto at = [&](size_t i) -> uint8_t { return i < command.size() ? command[i] : 0; };
	const auto address = static_cast<uint16_t>(at(2) << 8 | at(3));
	Packet reply{kPseudo, 0, code};
	switch (code)
	{
		case kAutoPoll: isAutoPolling_ = at(2) != 0; break;
		case kGetMemory: return queue(std::move(reply), address);
		case kGetPram: return queue(std::move(reply), kPramAt + (address & 0xFF));
		case kGetTime:
			for (int shift = 24; shift >= 0; shift -= 8)
				reply.push_back(static_cast<uint8_t>(ClockSeconds() >> shift));
			break;
		case kSetTime:
			SetClockSeconds(uint32_t{at(2)} << 24 | at(3) << 16 | at(4) << 8 | at(5));
			break;
		case kSetMemory:
			for (size_t i = 4; i < command.size(); i++)
				setMemory(static_cast<uint16_t>(address + i - 4), command[i]);
			break;
		case kSetPram:
			for (size_t i = 4; i < command.size(); i++)
				setMemory(static_cast<uint16_t>(kPramAt + ((address + i - 4) & 0xFF)), command[i]);
			break;
		/* The switch of an LC is mechanical */
		case kPowerDown: break;
		case kReset: g_wantMacReset = true; return;
		case kSetPollRate: pollRate_ = at(2); break;
		case kGetPollRate: reply.push_back(pollRate_); break;
		case kSetDevices: devices_ = address; break;
		case kGetDevices:
			reply.push_back(static_cast<uint8_t>(devices_ >> 8));
			reply.push_back(static_cast<uint8_t>(devices_));
			break;
		case kSetSecondMode: secondMode_ = at(2); break;
		default: Log("ignored:", command); break;
	}
	queue(std::move(reply));
}

void EgretDevice::update()
{
	if (isAutoPolling_) ADBMouseDisabled = 0; // the memory test is over
	if (!isAutoPolling_ || !replies_.empty() || !command_.empty() || g_wires.get(Wire_VIA1_iB5)) return;
	if (!CheckForADBanyEvt()) return;
	const TimedEvent *event = EventQ_Peek(g_ict.nextCount);
	const bool isKey = event && event->kind == EvtQElKind::Key;
	constexpr uint8_t kTalk0 = 0x0C;
	s_adbCurCmd = static_cast<uint8_t>((isKey ? s_keyboardADBAddress : s_mouseADBAddress) << 4 | kTalk0);
	s_adbTalkDatBuf = false;
	ADB_DoTalk();
	if (!s_adbTalkDatBuf) return;
	s_adbTalkDatBuf = false;
	Packet packet{kADB, kFromPolling, s_adbCurCmd};
	packet.insert(packet.end(), s_adbDatBuf, s_adbDatBuf + s_adbSzDatBuf);
	queue(std::move(packet));
}

void EgretDevice::secondNtfy()
{
	if (secondMode_ == 0 || !replies_.empty()) return;
	queue({kTimer, 0});
}
