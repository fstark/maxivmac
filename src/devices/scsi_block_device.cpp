/*
	scsi_block_device.cpp — what a SCSI hard disk and a CD-ROM drive have in common.  See the
	SCSI-2 standard, sections 8 (all devices), 9 (disks) and 14 (CD-ROM).
*/

#include "devices/scsi_block_device.h"
#include "core/diag.h"

#include <algorithm>
#include <string>

using scsi::Status;
using scsi::Step;

namespace
{
const char *CommandName(uint8_t opcode)
{
	switch (opcode)
	{
		case scsi::kTestUnitReady:
			return "TEST UNIT READY";
		case scsi::kRequestSense:
			return "REQUEST SENSE";
		case scsi::kFormatUnit:
			return "FORMAT UNIT";
		case scsi::kRead6:
			return "READ(6)";
		case scsi::kWrite6:
			return "WRITE(6)";
		case scsi::kSeek6:
			return "SEEK(6)";
		case scsi::kInquiry:
			return "INQUIRY";
		case scsi::kModeSelect6:
			return "MODE SELECT(6)";
		case scsi::kModeSense6:
			return "MODE SENSE(6)";
		case scsi::kStartStopUnit:
			return "START STOP UNIT";
		case scsi::kPreventAllowRemoval:
			return "PREVENT ALLOW MEDIUM REMOVAL";
		case scsi::kReadCapacity:
			return "READ CAPACITY";
		case scsi::kRead10:
			return "READ(10)";
		case scsi::kWrite10:
			return "WRITE(10)";
		case scsi::kWriteAndVerify10:
			return "WRITE AND VERIFY(10)";
		case scsi::kVerify10:
			return "VERIFY(10)";
		case scsi::kReadToc:
			return "READ TOC";
		case scsi::kAppleEject:
			return "EJECT, of Apple";
		case scsi::kAppleReadToc:
			return "READ TOC, of Apple";
		default:
			return "not emulated";
	}
}

std::string Hex(std::span<const uint8_t> bytes)
{
	static constexpr char kDigits[] = "0123456789ABCDEF";
	std::string text;
	for (const uint8_t b : bytes)
	{
		if (!text.empty()) text += ' ';
		text += kDigits[b >> 4];
		text += kDigits[b & 15];
	}
	return text;
}

uint32_t Get16(std::span<const uint8_t> from)
{
	return static_cast<uint32_t>(from[0] << 8 | from[1]);
}

uint32_t Get32(std::span<const uint8_t> from)
{
	return Get16(from) << 16 | Get16(from.subspan(2));
}
} // namespace

void ScsiBlockDevice::Put32(std::span<uint8_t> to, uint32_t value)
{
	for (int i = 0; i < 4; ++i)
		to[i] = static_cast<uint8_t>(value >> (24 - 8 * i));
}

/* ── Commands and errors ──────────────────────────────── */

Step ScsiBlockDevice::command(uint8_t lun, std::span<const uint8_t> cdb)
{
	const uint8_t opcode = cdb[0];
	DIAG(SCSI, "ID %d: %s, %s\n", id_, Hex(cdb).c_str(), CommandName(opcode));

	state_.blocksLeft = 0;
	state_.opcode = opcode;
	if (opcode == scsi::kRequestSense) return requestSense(lun, cdb[4]);
	state_.senseKey = state_.senseCode = 0;
	state_.hasFailedAt = false;
	if (opcode == scsi::kInquiry) return inquiry(lun, cdb);
	if (lun != 0) return fail({5, 0x25, "there is only unit 0"});
	return execute(opcode, cdb);
}

Step ScsiBlockDevice::fail(const Sense &sense)
{
	DIAG(SCSI, "ID %d:   error %X/%02X, %s\n", id_, sense.key, sense.code, sense.text);
	state_.blocksLeft = 0;
	state_.senseKey = sense.key;
	state_.senseCode = sense.code;
	return {Step::StatusPhase, 0, Status::CheckCondition};
}

Step ScsiBlockDevice::failAtBlock(const Sense &sense)
{
	state_.failedAt = state_.block;
	state_.hasFailedAt = true;
	return fail(sense);
}

Step ScsiBlockDevice::requestSense(uint8_t lun, uint32_t asked)
{
	static constexpr uint32_t kSize = 18;
	auto &b = state_.buffer;
	std::fill_n(b.begin(), kSize, uint8_t{0});
	b[0] = state_.hasFailedAt ? 0xF0 : 0x70; // bit 7: the block number is valid
	b[2] = lun == 0 ? state_.senseKey : 5;
	if (state_.hasFailedAt) Put32(std::span(b).subspan(3), state_.failedAt);
	b[7] = kSize - 8;
	b[12] = lun == 0 ? state_.senseCode : 0x25;
	/* It is told once */
	state_.senseKey = state_.senseCode = 0;
	state_.hasFailedAt = false;
	return answer(kSize, asked);
}

Step ScsiBlockDevice::answer(uint32_t size, uint32_t asked)
{
	size = std::min(size, asked);
	if (size == 0) return {};
	return {Step::DataIn, size, Status::Good};
}

/* ── Blocks ───────────────────────────────────────────── */

ScsiBlockDevice::Range ScsiBlockDevice::RangeOf(std::span<const uint8_t> cdb)
{
	/* In the short commands, 21 bits of block number, and 0 means 256 blocks */
	if (cdb[0] < 0x20) return {Get32(cdb) & 0x1FFFFF, cdb[4] == 0 ? 256u : cdb[4]};
	return {Get32(cdb.subspan(2)), Get16(cdb.subspan(7))};
}

bool ScsiBlockDevice::isOnDisk(Range range) const
{
	const uint32_t count = blockCount();
	return range.block <= count && range.count <= count - range.block;
}

Step ScsiBlockDevice::pastTheEnd()
{
	return fail({5, 0x21, "past the end of the disk"});
}

Step ScsiBlockDevice::read(Range range)
{
	if (!isOnDisk(range)) return pastTheEnd();
	if (range.count == 0) return {};
	state_.block = range.block;
	state_.blocksLeft = range.count;
	return sendBlock();
}

Step ScsiBlockDevice::sendBlock()
{
	const uint32_t size = blockSize();
	if (!readBlock(state_.block, std::span(state_.buffer).first(size)))
		return failAtBlock({3, 0x11, "the host can't read this block"});
	return {Step::DataIn, size, Status::Good};
}

Step ScsiBlockDevice::dataInDone()
{
	if (state_.blocksLeft <= 1) // or not a read
	{
		state_.blocksLeft = 0;
		return {};
	}
	--state_.blocksLeft;
	++state_.block;
	return sendBlock();
}

/* ── About the device ─────────────────────────────────── */

Step ScsiBlockDevice::sendIdentity(const Identity &identity, uint8_t lun,
								   std::span<const uint8_t> cdb)
{
	if ((cdb[1] & 1) != 0 || cdb[2] != 0) return fail({5, 0x24, "no such page"});
	const auto size = static_cast<uint32_t>(8 + identity.names.size());

	auto &b = state_.buffer;
	std::fill_n(b.begin(), size, uint8_t{0});
	b[0] = lun == 0 ? identity.type : 0x7F; // or no such unit
	b[1] = identity.isRemovable ? 0x80 : 0;
	b[2] = identity.scsiVersion;
	b[3] = identity.scsiVersion; // the layout of this answer
	b[4] = static_cast<uint8_t>(size - 5);
	std::ranges::copy(identity.names, b.begin() + 8);
	return answer(size, cdb[4]);
}

Step ScsiBlockDevice::sendCapacity()
{
	const std::span<uint8_t> b = state_.buffer;
	Put32(b, blockCount() - 1); // the last block
	Put32(b.subspan(4), blockSize());
	return answer(8, 8);
}

Step ScsiBlockDevice::sendModes(std::span<const uint8_t> cdb, uint8_t flags,
								std::span<const ModePage> pages)
{
	static constexpr uint8_t kAllPages = 0x3F;
	const uint8_t asked = cdb[2] & 0x3F;
	const bool isChangeable = cdb[2] >> 6 == 1; // which values can change: none
	const bool hasSize = (cdb[1] & 8) == 0;

	auto &b = state_.buffer;
	b.fill(0);
	b[2] = flags;
	uint32_t size = 4;
	if (hasSize)
	{
		b[3] = 8;
		/* Three bytes each.  0 blocks means that there are too many for them. */
		const uint32_t count = blockCount();
		Put32(std::span(b).subspan(4), count > 0xFFFFFF ? 0 : count);
		Put32(std::span(b).subspan(8), blockSize());
		size += 8;
	}
	bool isFound = asked == 0 || asked == kAllPages;
	for (const auto &[number, values] : pages)
	{
		if (asked != number && asked != kAllPages) continue;
		isFound = true;
		b[size] = number;
		b[size + 1] = static_cast<uint8_t>(values.size());
		if (!isChangeable) std::ranges::copy(values, b.begin() + size + 2);
		size += 2 + static_cast<uint32_t>(values.size());
	}
	if (!isFound) return fail({5, 0x24, "no such page"});
	b[0] = static_cast<uint8_t>(size - 1);
	return answer(size, cdb[4]);
}

std::optional<uint32_t> ScsiBlockDevice::selectedBlockSize() const
{
	const std::span<const uint8_t> b = state_.buffer;
	const bool hasSize = b[3] >= 8;
	if (!hasSize) return {};
	return Get32(b.subspan(8)) & 0xFFFFFF;
}
