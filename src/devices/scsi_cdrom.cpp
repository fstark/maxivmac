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

/* ── The models ───────────────────────────────────────── */

namespace
{
constexpr uint8_t kCdRom = 5; // the type of device
constexpr uint8_t kEject = 2; // in START STOP UNIT

/* The values are those in the ROM of each drive (docs/features/SCSI.md).  In both, page $30 is
   what Apple's driver wants: it refuses other drives. */
constexpr std::array<ScsiCdrom::ModePage, 5> kAppleCdScPages = {{
	{0x00, "\x10\0"sv},
	{0x01, "\0\0\0\0\0\0"sv},			// errors: how many times to read again
	{0x02, "\x08\0\0\0\0\0\0\0\0\0"sv}, // when to leave the bus
	{0x20, "\0\x05"sv},
	{0x30, "APPLE COMPUTER, INC   "sv},
}};
constexpr std::array<ScsiCdrom::ModePage, 6> kAppleCd300Pages = {{
	{0x01, "\0\0\0\0\0\0"sv},							// errors
	{0x02, "\x04\0\0\0\0\0\0\0\0\0\0\0\0\0"sv},			// when to leave the bus
	{0x0D, "\0\x0D\0\x3C\0\x4B"sv},						// 60 seconds, of 75 sectors
	{0x0E, "\x04\0\0\0\0\0\x01\xFF\x02\xFF\0\0\0\0"sv}, // sound
	{0x30, "APPLE COMPUTER, INC   "sv},
	{0x31, "\xFF\0"sv}, // speed
}};
} // namespace

constinit const ScsiCdrom::Model ScsiCdrom::kAppleCdSc = {
	{kCdRom, true,
	 "SONY    CD-ROM CDU-8001 3.2i"
	 "\0\0\0\xD0\x90\x27\x3E\x01\x04\x91\0\x18\x06\xF0\xFC\0\0\xFF"sv,
	 1},
	kAppleCdScPages,
	true,
	0xB0,
	0x80};
constinit const ScsiCdrom::Model ScsiCdrom::kAppleCd300 = {
	{kCdRom, true, "SONY    CD-ROM CDU-8003A1.9a"}, kAppleCd300Pages, false, 0x3A, 0x53};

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

uint32_t ScsiCdrom::sectorCount() const
{
	return static_cast<uint32_t>((disc_.size + kSectorSize - 1) / kSectorSize);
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

size_t ScsiCdrom::cdbLength(uint8_t opcode) const
{
	return model_.hasAppleCommands && opcode >> 4 == 0xC ? 10 : 0;
}

Step ScsiCdrom::execute(uint8_t opcode, std::span<const uint8_t> cdb)
{
	if (std::exchange(state_.isDiscNew, false)) return fail({6, 0x28, "there is a new disc"});
	const bool isApple = opcode == scsi::kAppleEject || opcode == scsi::kAppleReadToc;
	if (model_.hasAppleCommands ? opcode == scsi::kReadToc : isApple)
		return fail({5, 0x20, "this drive doesn't have this command"});
	switch (opcode)
	{
		case scsi::kModeSense6:
			return modeSense(cdb);
		case scsi::kModeSelect6:
			return modeSelect(cdb[4]);
		case scsi::kStartStopUnit:
			return startStop(cdb[4] & 3);
		case scsi::kAppleEject:
			return startStop(kEject);
		case scsi::kPreventAllowRemoval:
			state_.isRemovalPrevented = (cdb[4] & 1) != 0;
			return {};
		case scsi::kTestUnitReady:
		case scsi::kRead6:
		case scsi::kRead10:
		case scsi::kReadCapacity:
		case scsi::kReadToc:
		case scsi::kAppleReadToc:
			return hasDisc() ? executeOnDisc(opcode, cdb)
							 : fail({2, model_.noDiscCode, "there is no disc"});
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
		case scsi::kAppleReadToc:
			return readAppleToc(cdb);
		default: // TEST UNIT READY
			return {};
	}
}

/* Starting and stopping the motor does nothing */
Step ScsiCdrom::startStop(uint8_t action)
{
	if (action != kEject) return {};
	if (state_.isRemovalPrevented)
		return fail({5, model_.lockedCode, "the Mac has locked the disc"});
	eject();
	return {};
}

/* ── About the drive ──────────────────────────────────── */

Step ScsiCdrom::inquiry(uint8_t lun, std::span<const uint8_t> cdb)
{
	return sendIdentity(model_.identity, lun, cdb);
}

Step ScsiCdrom::modeSense(std::span<const uint8_t> cdb)
{
	return sendModes(cdb, 0, model_.pages);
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

constexpr uint8_t kDataTrack = 0x14;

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
	const uint32_t sectors = sectorCount();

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

/* The same disc, for the drives of before the standard.  Only the numbers of tracks and the times,
   in BCD. */
Step ScsiCdrom::readAppleToc(std::span<const uint8_t> cdb)
{
	enum Format : uint8_t
	{
		kNumbers, // the first and last track
		kEnd,
		kStarts // of a track and the next ones
	};
	const uint8_t format = cdb[9] >> 6;
	const uint8_t track = cdb[5];
	if (format > kStarts || track != (format == kStarts ? 1 : 0))
		return fail({5, 0x24, "no such track or format"});

	const DiscTime time(format == kEnd ? sectorCount() : 0);
	const uint8_t minute = Bcd(time.minute), second = Bcd(time.second), frame = Bcd(time.frame);
	static constexpr uint32_t kSize = 4;
	std::array<uint8_t, kSize> toc{};
	if (format == kNumbers)
		toc = {1, 1};
	else if (format == kEnd)
		toc = {minute, second, frame};
	else
		toc = {kDataTrack, minute, second, frame};
	std::ranges::copy(toc, state_.buffer.begin());
	return answer(kSize, static_cast<uint32_t>(cdb[7] << 8 | cdb[8]));
}
