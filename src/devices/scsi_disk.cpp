/*
	scsi_disk.cpp — the commands of a SCSI hard disk.  See the SCSI-2 standard, sections 8
	(all devices) and 9 (disks).
*/

#include "devices/scsi_disk.h"
#include "core/diag.h"

#include <algorithm>
#include <string>
#include <string_view>

using scsi::Status;
using scsi::Step;

struct ScsiDisk::Sense
{
	uint8_t key;
	uint8_t code;
	const char *text;
};

namespace
{
enum Opcode : uint8_t
{
	kTestUnitReady = 0x00,
	kRequestSense = 0x03,
	kFormatUnit = 0x04,
	kRead6 = 0x08,
	kWrite6 = 0x0A,
	kSeek6 = 0x0B,
	kInquiry = 0x12,
	kModeSelect6 = 0x15,
	kModeSense6 = 0x1A,
	kReadCapacity = 0x25,
	kRead10 = 0x28,
	kWrite10 = 0x2A,
	kWriteAndVerify10 = 0x2E,
	kVerify10 = 0x2F,
};

const char *CommandName(uint8_t opcode)
{
	switch (opcode)
	{
		case kTestUnitReady:
			return "TEST UNIT READY";
		case kRequestSense:
			return "REQUEST SENSE";
		case kFormatUnit:
			return "FORMAT UNIT";
		case kRead6:
			return "READ(6)";
		case kWrite6:
			return "WRITE(6)";
		case kSeek6:
			return "SEEK(6)";
		case kInquiry:
			return "INQUIRY";
		case kModeSelect6:
			return "MODE SELECT(6)";
		case kModeSense6:
			return "MODE SENSE(6)";
		case kReadCapacity:
			return "READ CAPACITY";
		case kRead10:
			return "READ(10)";
		case kWrite10:
			return "WRITE(10)";
		case kWriteAndVerify10:
			return "WRITE AND VERIFY(10)";
		case kVerify10:
			return "VERIFY(10)";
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

void Put32(std::span<uint8_t> to, uint32_t value)
{
	for (int i = 0; i < 4; ++i)
		to[i] = static_cast<uint8_t>(value >> (24 - 8 * i));
}
} // namespace

Step ScsiDisk::fail(const Sense &sense)
{
	DIAG(SCSI, "ID %d:   error %X/%02X, %s\n", id_, sense.key, sense.code, sense.text);
	state_.blocksLeft = 0;
	state_.senseKey = sense.key;
	state_.senseCode = sense.code;
	return {Step::StatusPhase, 0, Status::CheckCondition};
}

Step ScsiDisk::failAtBlock(const Sense &sense)
{
	state_.failedAt = state_.block;
	state_.hasFailedAt = true;
	return fail(sense);
}

/* Sends the start of the buffer.  The Mac says how much it wants at most. */
Step ScsiDisk::answer(uint32_t size, uint32_t asked)
{
	size = std::min(size, asked);
	if (size == 0) return {};
	return {Step::DataIn, size, Status::Good};
}

Step ScsiDisk::command(uint8_t lun, std::span<const uint8_t> cdb)
{
	const uint8_t opcode = cdb[0];
	DIAG(SCSI, "ID %d: %s, %s\n", id_, Hex(cdb).c_str(), CommandName(opcode));

	state_.blocksLeft = 0;
	state_.opcode = opcode;
	if (opcode == kRequestSense) return requestSense(lun, cdb[4]);
	state_.senseKey = state_.senseCode = 0;
	state_.hasFailedAt = false;
	if (opcode == kInquiry) return inquiry(lun, cdb);
	if (lun != 0) return fail({5, 0x25, "there is only unit 0"});

	switch (opcode)
	{
		case kTestUnitReady:
			return {};
		case kRead6:
		case kWrite6:
			/* 21 bits of block number, and 0 means 256 blocks */
			return startTransfer(Get32(cdb) & 0x1FFFFF, cdb[4] == 0 ? 256 : cdb[4],
								 opcode == kWrite6);
		case kSeek6:
			return seek(Get32(cdb) & 0x1FFFFF);
		case kRead10:
		case kWrite10:
		case kWriteAndVerify10: // the host tells if a write fails, so there is nothing to verify
			return startTransfer(Get32(cdb.subspan(2)), Get16(cdb.subspan(7)), opcode != kRead10);
		case kVerify10:
			return verify(cdb);
		case kReadCapacity:
			return readCapacity();
		case kModeSense6:
			return modeSense(cdb);
		case kModeSelect6:
			return modeSelect(cdb[4]);
		case kFormatUnit:
			return formatUnit(cdb);
		default:
			return fail({5, 0x20, "this command is not emulated"});
	}
}

/* ── Blocks ───────────────────────────────────────────── */

Step ScsiDisk::startTransfer(uint32_t block, uint32_t count, bool isWrite)
{
	if (block > medium_.blockCount || count > medium_.blockCount - block)
		return fail({5, 0x21, "past the end of the disk"});
	if (count == 0) return {};
	state_.block = block;
	state_.blocksLeft = count;
	if (isWrite) return {Step::DataOut, kScsiBlockSize, Status::Good};
	return readBlock();
}

Step ScsiDisk::readBlock()
{
	if (!medium_.read(state_.block, state_.buffer))
		return failAtBlock({3, 0x11, "the host can't read this block"});
	return {Step::DataIn, kScsiBlockSize, Status::Good};
}

/* There is nothing to move, but the block must exist */
Step ScsiDisk::seek(uint32_t block)
{
	if (block >= medium_.blockCount) return fail({5, 0x21, "past the end of the disk"});
	return {};
}

/* Reads the blocks, and sends nothing */
Step ScsiDisk::verify(std::span<const uint8_t> cdb)
{
	const bool hasData = (cdb[1] & 2) != 0;
	if (hasData) return fail({5, 0x24, "it doesn't compare with what the Mac has"});
	Step step = startTransfer(Get32(cdb.subspan(2)), Get16(cdb.subspan(7)), false);
	while (step.kind == Step::DataIn)
		step = dataInDone();
	return step;
}

Step ScsiDisk::dataInDone()
{
	if (state_.blocksLeft <= 1) // or not a read
	{
		state_.blocksLeft = 0;
		return {};
	}
	--state_.blocksLeft;
	++state_.block;
	return readBlock();
}

Step ScsiDisk::dataOutDone()
{
	if (state_.opcode == kModeSelect6) return modeSelected();
	if (!medium_.write(state_.block, state_.buffer))
		return failAtBlock({3, 0x0C, "the host can't write this block"});
	++state_.block;
	if (--state_.blocksLeft == 0) return {};
	return {Step::DataOut, kScsiBlockSize, Status::Good};
}

/* ── About the disk ───────────────────────────────────── */

Step ScsiDisk::inquiry(uint8_t lun, std::span<const uint8_t> cdb)
{
	if ((cdb[1] & 1) != 0 || cdb[2] != 0) return fail({5, 0x24, "no such page"});
	static constexpr uint32_t kSize = 36;
	static constexpr std::string_view kNames = "MAXIVMACVIRTUAL DISK    1.0 ";
	static_assert(kNames.size() == kSize - 8); // vendor 8, product 16, version 4

	auto &b = state_.buffer;
	std::fill_n(b.begin(), kSize, uint8_t{0});
	b[0] = lun == 0 ? 0x00 : 0x7F; // a disk, or no such unit
	b[2] = 2;					   // SCSI-2
	b[3] = 2;					   // the layout of this answer
	b[4] = kSize - 5;
	std::ranges::copy(kNames, b.begin() + 8);
	return answer(kSize, cdb[4]);
}

Step ScsiDisk::requestSense(uint8_t lun, uint32_t asked)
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

Step ScsiDisk::readCapacity()
{
	const std::span<uint8_t> b = state_.buffer;
	Put32(b, medium_.blockCount - 1); // the last block
	Put32(b.subspan(4), kScsiBlockSize);
	return answer(8, 8);
}

namespace
{
/* The pages of MODE SENSE, only those that Apple HD SC Setup asks for */
enum ModePage : uint8_t
{
	kErrorRecovery = 0x01,
	kFormat = 0x03,
	kApple = 0x30,
	kAllPages = 0x3F,
};
constexpr std::string_view kAppleText = "APPLE COMPUTER, INC."; // the tool refuses other disks
constexpr struct
{
	ModePage page;
	uint8_t size;
} kModePages[] = {{kErrorRecovery, 10}, {kFormat, 22}, {kApple, kAppleText.size()}};
} // namespace

/* A header, the size of the disk, and the pages asked for */
Step ScsiDisk::modeSense(std::span<const uint8_t> cdb)
{
	const uint8_t asked = cdb[2] & 0x3F;
	const bool isChangeable = cdb[2] >> 6 == 1; // which values can change: none
	const bool hasSize = (cdb[1] & 8) == 0;

	auto &b = state_.buffer;
	b.fill(0);
	uint32_t size = 4;
	if (hasSize)
	{
		b[3] = 8;
		/* Three bytes each.  0 blocks means that there are too many for them. */
		Put32(std::span(b).subspan(4), medium_.blockCount > 0xFFFFFF ? 0 : medium_.blockCount);
		Put32(std::span(b).subspan(8), kScsiBlockSize);
		size += 8;
	}
	bool isFound = asked == 0 || asked == kAllPages;
	for (const auto &[page, pageSize] : kModePages)
	{
		if (asked != page && asked != kAllPages) continue;
		isFound = true;
		b[size] = page;
		b[size + 1] = pageSize;
		/* The rest is 0: no choices, and a geometry that nothing depends on */
		const auto values = b.begin() + size + 2;
		if (page == kFormat && !isChangeable) values[10] = kScsiBlockSize >> 8;
		if (page == kApple && !isChangeable) std::ranges::copy(kAppleText, values);
		size += 2u + pageSize;
	}
	if (!isFound) return fail({5, 0x24, "no such page"});
	b[0] = static_cast<uint8_t>(size - 1);
	return answer(size, cdb[4]);
}

/* ── Formatting ───────────────────────────────────────── */

Step ScsiDisk::modeSelect(uint32_t size)
{
	if (size == 0) return {};
	state_.buffer.fill(0);
	return {Step::DataOut, size, Status::Good};
}

/* The Mac chooses how to handle errors, which means nothing here, and the size of the
   blocks, which can't change. */
Step ScsiDisk::modeSelected()
{
	const std::span<const uint8_t> b = state_.buffer;
	const bool hasSize = b[3] >= 8;
	if (hasSize && (Get32(b.subspan(8)) & 0xFFFFFF) != kScsiBlockSize)
		return fail({5, 0x26, "the blocks are always of 512 bytes"});
	return {};
}

/* Every block is always good, so there is nothing to do.  They keep what they had: the
   standard allows it, and the changes of a big disk stay small. */
Step ScsiDisk::formatUnit(std::span<const uint8_t> cdb)
{
	const bool hasDefects = (cdb[1] & 0x10) != 0;
	if (hasDefects) return fail({5, 0x24, "it takes no list of bad blocks"});
	return {};
}
