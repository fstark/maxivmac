/*
	scsi_cdrom.cpp — the commands of a SCSI CD-ROM drive.  See the SCSI-2 standard, section 14.
*/

#include "devices/scsi_cdrom.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

using scsi::Status;
using scsi::Step;
using namespace std::string_view_literals;

static constexpr uint32_t kSectorSize = 2048;
static constexpr uint32_t kSmallBlockSize = 512;

/* ── The disc ─────────────────────────────────────────── */

void ScsiCdrom::insert(ScsiDisc disc)
{
	disc_ = std::move(disc);
	state_.isDiscNew = true;
	state_.isRemovalPrevented = false;
}

void ScsiCdrom::eject()
{
	disc_ = {};
	state_.isDiscNew = false;
	state_.isRemovalPrevented = false;
}

uint32_t ScsiCdrom::blockSize() const
{
	return state_.hasSmallBlocks ? kSmallBlockSize : kSectorSize;
}

uint32_t ScsiCdrom::blockCount() const
{
	return static_cast<uint32_t>((disc_.size + blockSize() - 1) / blockSize());
}

bool ScsiCdrom::readBlock(uint32_t block, std::span<uint8_t> data)
{
	/* The user may have taken the disc out, or put another in, since the start of the command */
	if (!hasDisc() || state_.isDiscNew) return false;
	const uint64_t offset = uint64_t{block} * data.size();
	const auto inImage = data.first(std::min<uint64_t>(data.size(), disc_.size - offset));
	std::ranges::fill(data.subspan(inImage.size()), uint8_t{0});
	return disc_.read(offset, inImage);
}

/* ── Commands ─────────────────────────────────────────── */

Step ScsiCdrom::execute(uint8_t opcode, std::span<const uint8_t> cdb)
{
	if (std::exchange(state_.isDiscNew, false)) return fail({6, 0x28, "there is a new disc"});
	switch (opcode)
	{
		case scsi::kModeSense6:
			return modeSense(cdb);
		case scsi::kModeSelect6:
			return modeSelect(cdb[4]);
		case scsi::kStartStopUnit:
			return startStop(cdb[4] & 3);
		case scsi::kPreventAllowRemoval:
			state_.isRemovalPrevented = (cdb[4] & 1) != 0;
			return {};
		case scsi::kTestUnitReady:
		case scsi::kRead6:
		case scsi::kRead10:
		case scsi::kReadCapacity:
		case scsi::kReadToc:
			return hasDisc() ? executeOnDisc(opcode, cdb) : fail({2, 0x3A, "there is no disc"});
		default:
			return fail({5, 0x20, "this command is not emulated"});
	}
}

Step ScsiCdrom::executeOnDisc(uint8_t opcode, std::span<const uint8_t> cdb)
{
	switch (opcode)
	{
		case scsi::kRead6:
		case scsi::kRead10:
			return read(RangeOf(cdb));
		case scsi::kReadCapacity:
			return sendCapacity();
		case scsi::kReadToc:
			return readToc(cdb);
		default: // TEST UNIT READY
			return {};
	}
}

/* Starting and stopping the motor does nothing */
Step ScsiCdrom::startStop(uint8_t action)
{
	static constexpr uint8_t kEject = 2;
	if (action != kEject) return {};
	if (state_.isRemovalPrevented) return fail({5, 0x53, "the Mac has locked the disc"});
	eject();
	return {};
}

/* ── About the drive ──────────────────────────────────── */

/* An AppleCD 300.  Apple's driver accepts any name, but talks to the older drives, CDU-8001
   and CDU-8002, with commands of their own. */
Step ScsiCdrom::inquiry(uint8_t lun, std::span<const uint8_t> cdb)
{
	return sendIdentity({5, true, "SONY    CD-ROM CDU-8003A1.9a"}, lun, cdb);
}

Step ScsiCdrom::modeSense(std::span<const uint8_t> cdb)
{
	/* Those of the AppleCD 300, with the values in its firmware (docs/features/SCSI.md) */
	static constexpr std::array<ModePage, 6> kPages = {{
		{0x01, "\0\0\0\0\0\0"sv},							// errors: how many times to read again
		{0x02, "\x04\0\0\0\0\0\0\0\0\0\0\0\0\0"sv},			// when to leave the bus
		{0x0D, "\0\x0D\0\x3C\0\x4B"sv},						// 60 seconds, of 75 sectors
		{0x0E, "\x04\0\0\0\0\0\x01\xFF\x02\xFF\0\0\0\0"sv}, // sound: channels and volumes
		{0x30, "APPLE COMPUTER, INC   "sv},					// Apple's driver refuses other drives
		{0x31, "\xFF\0"sv},									// speed
	}};
	return sendModes(cdb, 0, kPages);
}

Step ScsiCdrom::modeSelect(uint32_t size)
{
	if (size == 0) return {};
	state_.buffer.fill(0);
	return {Step::DataOut, size, Status::Good};
}

/* Only the size of the blocks means something here */
Step ScsiCdrom::dataOutDone()
{
	const uint32_t size = selectedBlockSize().value_or(blockSize());
	if (size != kSmallBlockSize && size != kSectorSize)
		return fail({5, 0x26, "the blocks are of 2048 or 512 bytes"});
	state_.hasSmallBlocks = size == kSmallBlockSize;
	return {};
}

/* ── Table of contents ────────────────────────────────── */

namespace
{
/* The place of a sector, as minutes, seconds and 1/75 seconds.  The first is at 2 seconds. */
struct DiscTime
{
	uint8_t minute, second, frame;

	explicit DiscTime(uint32_t sector)
	{
		static constexpr uint32_t kEnd = 100 * 60 * 75;
		const uint32_t frames = std::min(sector + 2 * 75, kEnd - 1); // an image can be larger
		minute = static_cast<uint8_t>(frames / 75 / 60);
		second = static_cast<uint8_t>(frames / 75 % 60);
		frame = static_cast<uint8_t>(frames % 75);
	}
};

uint8_t Bcd(uint8_t value)
{
	return static_cast<uint8_t>(value / 10 << 4 | value % 10);
}
} // namespace

/* One session, with one track of data */
Step ScsiCdrom::readToc(std::span<const uint8_t> cdb)
{
	enum Format : uint8_t
	{
		kTracks,
		kSessions,
		kAsOnDisc
	};
	static constexpr uint8_t kEndOfDisc = 0xAA; // as if it were a track
	static constexpr uint8_t kDataTrack = 0x14;
	const bool hasTimes = (cdb[1] & 2) != 0;
	const uint8_t start = cdb[6];
	const uint8_t format = cdb[9] >> 6;
	const auto asked = static_cast<uint32_t>(cdb[7] << 8 | cdb[8]);

	auto &b = state_.buffer;
	b.fill(0);
	b[2] = b[3] = 1; // the first and last track, or session
	uint32_t size = 4;
	const auto addTrack = [&](uint8_t track, uint32_t block, uint32_t sector)
	{
		b[size + 1] = kDataTrack;
		b[size + 2] = track;
		if (hasTimes)
		{
			const DiscTime time(sector);
			b[size + 5] = time.minute;
			b[size + 6] = time.second;
			b[size + 7] = time.frame;
		}
		else
			Put32(std::span(b).subspan(size + 4), block);
		size += 8;
	};
	const auto addRaw = [&](uint8_t point, uint8_t minute, uint8_t second, uint8_t frame)
	{
		b[size] = 1; // session
		b[size + 1] = kDataTrack;
		b[size + 3] = point;
		b[size + 8] = minute;
		b[size + 9] = second;
		b[size + 10] = frame;
		size += 11;
	};
	const auto sectors = static_cast<uint32_t>((disc_.size + kSectorSize - 1) / kSectorSize);

	if (format > kAsOnDisc || (start > 1 && (format != kTracks || start != kEndOfDisc)))
		return fail({5, 0x24, "no such track or format"});
	if (format == kTracks)
	{
		if (start != kEndOfDisc) addTrack(1, 0, 0);
		addTrack(kEndOfDisc, blockCount(), sectors);
	}
	else if (format == kSessions)
		addTrack(1, 0, 0);
	else
	{
		const DiscTime first(0), end(sectors);
		addRaw(0xA0, 1, 0, 0); // the first track
		addRaw(0xA1, 1, 0, 0); // the last track
		addRaw(0xA2, Bcd(end.minute), Bcd(end.second), Bcd(end.frame));
		addRaw(1, Bcd(first.minute), Bcd(first.second), Bcd(first.frame));
	}
	b[1] = static_cast<uint8_t>(size - 2);
	return answer(size, asked);
}
