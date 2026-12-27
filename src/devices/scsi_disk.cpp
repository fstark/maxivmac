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
	kRead6 = 0x08,
	kWrite6 = 0x0A,
	kInquiry = 0x12,
	kModeSense6 = 0x1A,
	kReadCapacity = 0x25,
	kRead10 = 0x28,
	kWrite10 = 0x2A,
};

const char *CommandName(uint8_t opcode)
{
	switch (opcode)
	{
		case kTestUnitReady:
			return "TEST UNIT READY";
		case kRequestSense:
			return "REQUEST SENSE";
		case kRead6:
			return "READ(6)";
		case kWrite6:
			return "WRITE(6)";
		case kInquiry:
			return "INQUIRY";
		case kModeSense6:
			return "MODE SENSE(6)";
		case kReadCapacity:
			return "READ CAPACITY";
		case kRead10:
			return "READ(10)";
		case kWrite10:
			return "WRITE(10)";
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
		case kRead10:
		case kWrite10:
			return startTransfer(Get32(cdb.subspan(2)), Get16(cdb.subspan(7)), opcode == kWrite10);
		case kReadCapacity:
			return readCapacity();
		case kModeSense6:
			return modeSense(cdb);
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

/* A header and the size of the disk.  It has none of the pages with more details. */
Step ScsiDisk::modeSense(std::span<const uint8_t> cdb)
{
	const uint8_t page = cdb[2] & 0x3F;
	const bool isAnyPage = page == 0 || page == 0x3F;
	if (!isAnyPage) return fail({5, 0x24, "no such page"});

	const bool hasSize = (cdb[1] & 8) == 0;
	const uint32_t size = hasSize ? 12 : 4;
	const std::span<uint8_t> b = state_.buffer;
	std::fill_n(b.begin(), size, uint8_t{0});
	b[0] = static_cast<uint8_t>(size - 1);
	if (hasSize)
	{
		b[3] = 8;
		/* Three bytes each.  0 blocks means that there are too many for them. */
		Put32(b.subspan(4), medium_.blockCount > 0xFFFFFF ? 0 : medium_.blockCount);
		Put32(b.subspan(8), kScsiBlockSize);
	}
	return answer(size, cdb[4]);
}
