/*
	scsi_daynaport.cpp — a DaynaPORT SCSI/Link.  See scsi_daynaport.h for where it comes from.
*/

#include "devices/scsi_daynaport.h"
#include "core/diag.h"

#include <algorithm>
#include <string_view>
#include <utility>

using scsi::Status;
using scsi::Step;

namespace
{
enum Opcode : uint8_t
{
	kTestUnitReady = 0x00,
	kRequestSense = 0x03,
	kRead = 0x08,
	kGetAddress = 0x09,
	kWrite = 0x0A,
	kSetMode = 0x0C,
	kSetGroups = 0x0D,
	kEnable = 0x0E,
	kInquiry = 0x12,
	kModeSense = 0x1A,
	kUnknown40 = 0x40,
	kUnknown80 = 0x80,
};

/* The last byte of a command */
constexpr uint8_t kWithSizes = 0x80;  // WRITE: several frames, each after its size
constexpr uint8_t kEnabled = 0x80;	  // ENABLE
constexpr uint8_t kSetAddress = 0x40; // SET MODE

/* Why a command failed */
constexpr uint8_t kNotReady = 2;
constexpr uint8_t kIllegalRequest = 5;

constexpr uint8_t kMore = 0x10; // in the flags of a frame: another one is ready

constexpr uint32_t kFrameHeader = 14;
constexpr uint32_t kMinFrame = 60;
constexpr uint32_t kMaxFrame = 1514;
constexpr uint32_t kSizeAndFlags = 6; // before a frame, in READ
constexpr uint32_t kChecksum = 4;	  // after it
constexpr uint32_t kSizeHeader = 4;	  // before a frame, in WRITE
constexpr size_t kMaxWaiting = 32;	  // as many as our Ethernet driver
static_assert(sizeof(DaynaPortState::buffer) == kSizeAndFlags + kMaxFrame + kChecksum);
static_assert(sizeof(DaynaPortState::buffer) >= sizeof(DaynaPortState::groups));

const char *CommandName(uint8_t opcode)
{
	switch (opcode)
	{
		case kTestUnitReady:
			return "TEST UNIT READY";
		case kRequestSense:
			return "REQUEST SENSE";
		case kRead:
			return "READ a frame";
		case kGetAddress:
			return "GET ADDRESS and counters";
		case kWrite:
			return "WRITE frames";
		case kSetMode:
			return "SET MODE";
		case kSetGroups:
			return "SET MULTICAST";
		case kEnable:
			return "ENABLE";
		case kInquiry:
			return "INQUIRY";
		case kModeSense:
			return "MODE SENSE(6)";
		case kUnknown80:
			return "unknown, accepted";
		default:
			return "not emulated";
	}
}

/* What Ethernet adds to each frame, the low byte first */
uint32_t Checksum(std::span<const uint8_t> frame)
{
	uint32_t sum = 0xFFFFFFFF;
	for (const uint8_t byte : frame)
	{
		sum ^= byte;
		for (int bit = 0; bit < 8; ++bit)
			sum = (sum >> 1) ^ ((sum & 1) != 0 ? 0xEDB88320 : 0);
	}
	return ~sum;
}

Step SendToMac(uint32_t size)
{
	if (size == 0) return {};
	return {Step::DataIn, size, Status::Good};
}
} // namespace

DaynaPort::DaynaPort(int id, Network &network, std::function<uint64_t()> now)
	: id_(id), network_(network), now_(std::move(now)), ownAddress_(network.plug(*this))
{
	state_.address = ownAddress_;
}

void DaynaPort::powerOn()
{
	state_ = {};
	state_.address = ownAddress_;
	waiting_.clear();
}

/* It stays enabled: Dayna's driver resets the bus when a PowerBook wakes, and then goes on */
void DaynaPort::busReset()
{
	state_.isSizeNext = false;
	waiting_.clear();
}

/* ── From the network ─────────────────────────────────── */

bool DaynaPort::isInGroup(std::span<const uint8_t> address) const
{
	const auto is = [address](const EthernetAddress &group)
	{ return std::ranges::equal(address, group); };
	return is({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}) ||
		   std::any_of(state_.groups.begin(), state_.groups.begin() + state_.groupCount, is);
}

void DaynaPort::onFrame(std::span<const uint8_t> frame)
{
	if (!state_.isEnabled || frame.size() > kMaxFrame) return;
	const auto to = frame.first(state_.address.size());
	if ((to[0] & 1) != 0 && !isInGroup(to)) return;
	if (waiting_.size() >= kMaxWaiting)
	{
		DIAG(SCSI, "ID %d:   a frame is lost, the Mac is late\n", id_);
		++state_.lostFrames;
		return;
	}
	waiting_.push_back({now_(), {frame.begin(), frame.end()}});
}

/* ── Commands ─────────────────────────────────────────── */

size_t DaynaPort::cdbLength(uint8_t opcode) const
{
	return opcode == kUnknown40 || opcode == kUnknown80 ? 6 : 0;
}

Step DaynaPort::command(uint8_t lun, std::span<const uint8_t> cdb)
{
	DIAG(SCSI, "ID %d: %02X %02X %02X %02X %02X %02X, %s\n", id_, cdb[0], cdb[1], cdb[2], cdb[3],
		 cdb[4], cdb[5], CommandName(cdb[0]));

	state_.opcode = cdb[0];
	state_.flags = cdb[5];
	if (state_.opcode == kRequestSense) return requestSense(cdb[4]);
	state_.senseKey = 0;
	if (state_.opcode == kInquiry) return inquiry(lun, cdb[4]);
	if (lun != 0) return fail(kIllegalRequest, "there is only unit 0");

	const uint32_t size = static_cast<uint32_t>(cdb[3] << 8 | cdb[4]);
	switch (state_.opcode)
	{
		case kTestUnitReady:
		case kModeSense:
		case kUnknown80:
			return {};
		case kRead:
			return read(size);
		case kGetAddress:
			return addressAndCounters();
		case kWrite:
			return write(size);
		case kSetMode:
			if (state_.flags != kSetAddress) return {};
			if (cdb[4] != state_.address.size()) return fail(kIllegalRequest, "a wrong size");
			return receive(cdb[4]);
		case kSetGroups:
			return setGroups(size);
		case kEnable:
			state_.isEnabled = (state_.flags & kEnabled) != 0;
			waiting_.clear();
			return {};
		default:
			return fail(kIllegalRequest, "unknown command");
	}
}

Step DaynaPort::fail(uint8_t senseKey, const char *text)
{
	DIAG(SCSI, "ID %d:   error %X, %s\n", id_, senseKey, text);
	state_.senseKey = senseKey;
	return {Step::StatusPhase, 0, Status::CheckCondition};
}

Step DaynaPort::requestSense(uint32_t asked)
{
	static constexpr uint32_t kSize = 9;
	auto &b = state_.buffer;
	std::fill_n(b.begin(), kSize, uint8_t{0});
	b[0] = 0x70;
	b[2] = std::exchange(state_.senseKey, uint8_t{0}); // it is told once
	b[7] = 1;
	return SendToMac(asked == 0 ? kSize : std::min(asked, kSize)); // 0 means all of it here
}

Step DaynaPort::inquiry(uint8_t lun, uint32_t asked)
{
	static constexpr uint32_t kSize = 37;
	static constexpr std::string_view kNames = "Dayna   SCSI/Link       2.0f";
	auto &b = state_.buffer;
	std::fill_n(b.begin(), kSize, uint8_t{0});
	b[0] = lun == 0 ? 3 : 0x7F; // a processor, or no such unit
	b[2] = 1;
	b[4] = 31;
	std::ranges::copy(kNames, b.begin() + 8);
	return SendToMac(std::min(asked, kSize));
}

bool DaynaPort::isFrameReady() const
{
	return !waiting_.empty() && now_() - waiting_.front().arrival >= kDelay;
}

/* The next frame, after its size and flags, or a size of 0 */
Step DaynaPort::read(uint32_t asked)
{
	/* While the Mac starts, the driver asks for one byte to see if it is a disk */
	if (asked < kSizeAndFlags) return fail(kIllegalRequest, "not a disk");

	auto &b = state_.buffer;
	std::fill_n(b.begin(), kSizeAndFlags, uint8_t{0});
	if (!isFrameReady()) return SendToMac(kSizeAndFlags);

	std::vector<uint8_t> frame = std::move(waiting_.front().bytes);
	waiting_.pop_front();
	frame.resize(std::max<size_t>(frame.size(), kMinFrame));
	const auto size = static_cast<uint32_t>(frame.size()) + kChecksum;
	if (kSizeAndFlags + size > asked)
	{
		DIAG(SCSI, "ID %d:   a frame is lost, %u bytes is too much\n", id_, size);
		++state_.lostFrames;
		return SendToMac(kSizeAndFlags);
	}

	b[0] = static_cast<uint8_t>(size >> 8);
	b[1] = static_cast<uint8_t>(size);
	const auto end = std::ranges::copy(frame, b.begin() + kSizeAndFlags).out;
	if (isFrameReady()) b[5] = kMore;
	const uint32_t checksum = Checksum(frame);
	for (uint32_t i = 0; i < kChecksum; ++i)
		end[i] = static_cast<uint8_t>(checksum >> (8 * i));
	DIAG(SCSI, "ID %d:   a frame of %zu bytes for the Mac\n", id_, frame.size());
	return SendToMac(kSizeAndFlags + size);
}

/* The address, then the frames with a wrong length, with a wrong checksum, and lost */
Step DaynaPort::addressAndCounters()
{
	static constexpr uint32_t kSize = 18; // all of it, even if the Mac asks for less
	auto &b = state_.buffer;
	std::fill_n(b.begin(), kSize, uint8_t{0});
	std::ranges::copy(state_.address, b.begin());
	for (int i = 0; i < 4; ++i)
		b[14 + i] = static_cast<uint8_t>(state_.lostFrames >> (24 - 8 * i));
	return SendToMac(kSize);
}

/* ── What the Mac sends ───────────────────────────────── */

Step DaynaPort::receive(uint32_t size)
{
	state_.size = size;
	return {Step::DataOut, size, Status::Good};
}

Step DaynaPort::write(uint32_t size)
{
	if (!state_.isEnabled) return fail(kNotReady, "not enabled");
	state_.isSizeNext = state_.flags == kWithSizes;
	if (state_.isSizeNext) return receive(kSizeHeader);
	if (size < kFrameHeader || size > kMaxFrame) return fail(kIllegalRequest, "a wrong size");
	return receive(size);
}

Step DaynaPort::setGroups(uint32_t size)
{
	const bool isWhole = size % state_.address.size() == 0;
	if (!isWhole || size > sizeof(state_.groups)) return fail(kIllegalRequest, "a wrong size");
	state_.groupCount = 0;
	if (size == 0) return {};
	return receive(size);
}

/* All that the last step asked for is in the buffer */
Step DaynaPort::dataOutDone()
{
	const auto data = std::span<const uint8_t>(state_.buffer).first(state_.size);
	switch (state_.opcode)
	{
		case kSetMode:
			std::ranges::copy(data, state_.address.begin());
			return {};
		case kSetGroups:
			state_.groupCount = static_cast<uint8_t>(data.size() / state_.address.size());
			for (uint8_t i = 0; i < state_.groupCount; ++i)
				std::ranges::copy(data.subspan(i * state_.address.size(), state_.address.size()),
								  state_.groups[i].begin());
			return {};
		default: // WRITE
			break;
	}
	if (state_.isSizeNext)
	{
		const uint32_t size = static_cast<uint32_t>(data[0] << 8 | data[1]);
		if (size == 0) return {}; // the end
		if (size < kFrameHeader || size > kMaxFrame) return fail(kIllegalRequest, "a wrong size");
		state_.isSizeNext = false;
		return receive(size);
	}
	DIAG(SCSI, "ID %d:   a frame of %zu bytes from the Mac\n", id_, data.size());
	network_.send(*this, data);
	if (state_.flags != kWithSizes) return {};
	state_.isSizeNext = true;
	return receive(kSizeHeader);
}
