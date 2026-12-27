/*
	scsi_disk.cpp — the commands of a SCSI hard disk
*/

#include "devices/scsi_disk.h"

#include <array>
#include <string_view>

using scsi::Status;
using scsi::Step;

Step ScsiDisk::execute(uint8_t opcode, std::span<const uint8_t> cdb)
{
	switch (opcode)
	{
		case scsi::kTestUnitReady:
			return {};
		case scsi::kRead6:
		case scsi::kRead10:
			return read(RangeOf(cdb));
		case scsi::kWrite6:
		case scsi::kWrite10:
		case scsi::kWriteAndVerify10: // the host tells if a write fails: nothing to verify
			return write(RangeOf(cdb));
		case scsi::kSeek6:
			return seek(RangeOf(cdb).block);
		case scsi::kVerify10:
			return verify(cdb);
		case scsi::kReadCapacity:
			return sendCapacity();
		case scsi::kModeSense6:
			return modeSense(cdb);
		case scsi::kModeSelect6:
			return modeSelect(cdb[4]);
		case scsi::kFormatUnit:
			return formatUnit(cdb);
		default:
			return fail({5, 0x20, "this command is not emulated"});
	}
}

/* ── Blocks ───────────────────────────────────────────── */

Step ScsiDisk::write(Range range)
{
	if (!isOnDisk(range)) return pastTheEnd();
	if (range.count == 0) return {};
	state_.block = range.block;
	state_.blocksLeft = range.count;
	return {Step::DataOut, kScsiBlockSize, Status::Good};
}

/* There is nothing to move, but the block must exist */
Step ScsiDisk::seek(uint32_t block)
{
	if (!isOnDisk({block, 1})) return pastTheEnd();
	return {};
}

/* Reads the blocks, and sends nothing */
Step ScsiDisk::verify(std::span<const uint8_t> cdb)
{
	const bool hasData = (cdb[1] & 2) != 0;
	if (hasData) return fail({5, 0x24, "it doesn't compare with what the Mac has"});
	Step step = read(RangeOf(cdb));
	while (step.kind == Step::DataIn)
		step = dataInDone();
	return step;
}

Step ScsiDisk::dataOutDone()
{
	if (state_.opcode == scsi::kModeSelect6) return modeSelected();
	if (!medium_.write(state_.block, std::span(state_.buffer).first(kScsiBlockSize)))
		return failAtBlock({3, 0x0C, "the host can't write this block"});
	++state_.block;
	if (--state_.blocksLeft == 0) return {};
	return {Step::DataOut, kScsiBlockSize, Status::Good};
}

/* ── About the disk ───────────────────────────────────── */

Step ScsiDisk::inquiry(uint8_t lun, std::span<const uint8_t> cdb)
{
	return sendIdentity({0, false, "MAXIVMACVIRTUAL DISK    1.0 "}, lun, cdb);
}

/* Only the pages that Apple HD SC Setup asks for */
Step ScsiDisk::modeSense(std::span<const uint8_t> cdb)
{
	/* No choices, and a geometry that nothing depends on */
	static constexpr std::array<char, 10> kErrorRecovery{};
	static constexpr std::array<char, 22> kFormat = []
	{
		std::array<char, 22> values{};
		values[10] = kScsiBlockSize >> 8;
		return values;
	}();
	static constexpr std::array<ModePage, 3> kPages = {{
		{0x01, {kErrorRecovery.data(), kErrorRecovery.size()}},
		{0x03, {kFormat.data(), kFormat.size()}},
		{0x30, "APPLE COMPUTER, INC."}, // the tool refuses other disks
	}};
	return sendModes(cdb, 0, kPages);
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
	if (selectedBlockSize().value_or(kScsiBlockSize) != kScsiBlockSize)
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
