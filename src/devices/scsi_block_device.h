/*
	scsi_block_device.h — what a SCSI hard disk and a CD-ROM drive have in common: the trace of the
	commands, the errors, reading blocks, and how they describe themselves.
*/
#pragma once

#include "devices/scsi_target.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

/* All that changes in a device, except the blocks: it can be copied at any time, even in
   the middle of a transfer. */
struct ScsiBlockDeviceState
{
	std::array<uint8_t, 2048> buffer; // one block, or any answer
	uint8_t opcode;					  // of the last command
	uint32_t block;					  // the one in the buffer
	uint32_t blocksLeft;			  // of a read or a write, with the one in the buffer
	uint8_t senseKey;				  // why the last command failed, for REQUEST SENSE
	uint8_t senseCode;				  // more precisely
	uint32_t failedAt;				  // the block of a failed read or write
	bool hasFailedAt;

	/* Of a CD-ROM drive */
	bool hasSmallBlocks;	 // the Mac wants them of 512 bytes, not 2048
	bool isRemovalPrevented; // the Mac uses the disc, so it can't eject it
	bool isDiscNew;			 // the next command fails, to tell the Mac
};
static_assert(std::is_trivially_copyable_v<ScsiBlockDeviceState>);

class ScsiBlockDevice : public scsi::ScsiTarget
{
public:
	scsi::Step command(uint8_t lun, std::span<const uint8_t> cdb) final;
	scsi::Step dataInDone() override;
	std::span<uint8_t> buffer() override { return state_.buffer; }
	void busReset() override { state_ = {}; }
	void abort() override { state_.blocksLeft = 0; }

	// To save it, or put it back
	ScsiBlockDeviceState &state() { return state_; }

protected:
	// The ID is only for the traces
	explicit ScsiBlockDevice(int id) : id_(id) {}

	/* ── What a device does itself ────────────────────── */

	// Any command but INQUIRY and REQUEST SENSE, for unit 0
	virtual scsi::Step execute(uint8_t opcode, std::span<const uint8_t> cdb) = 0;
	virtual scsi::Step inquiry(uint8_t lun, std::span<const uint8_t> cdb) = 0;
	virtual uint32_t blockCount() const = 0;
	virtual uint32_t blockSize() const = 0;
	virtual bool readBlock(uint32_t block, std::span<uint8_t> data) = 0; // false if the host can't

	/* ── What it can use ──────────────────────────────── */

	struct Sense
	{
		uint8_t key;
		uint8_t code;
		const char *text; // for the trace
	};
	scsi::Step fail(const Sense &sense);
	scsi::Step failAtBlock(const Sense &sense);
	// Sends the start of the buffer.  The Mac says how much it wants at most.
	scsi::Step answer(uint32_t size, uint32_t asked);

	// The blocks that READ, WRITE and VERIFY are about, whether they have 6 or 10 bytes
	struct Range
	{
		uint32_t block;
		uint32_t count;
	};
	static Range RangeOf(std::span<const uint8_t> cdb);
	bool isOnDisk(Range range) const;
	scsi::Step read(Range range);
	scsi::Step pastTheEnd();

	struct Identity
	{
		uint8_t type;
		bool isRemovable;
		std::string_view names; // vendor 8, product 16, version 4, then what the device likes
		uint8_t scsiVersion = 2;
	};
	scsi::Step sendIdentity(const Identity &identity, uint8_t lun, std::span<const uint8_t> cdb);
	scsi::Step sendCapacity();

	struct ModePage
	{
		uint8_t number;
		std::string_view values;
	};
	// A header, the size of the disk, and the pages asked for.  No value can be changed.
	scsi::Step sendModes(std::span<const uint8_t> cdb, uint8_t flags,
						 std::span<const ModePage> pages);
	// The size of the blocks in what MODE SELECT sent, if it has one
	std::optional<uint32_t> selectedBlockSize() const;

	static void Put32(std::span<uint8_t> to, uint32_t value); // the high byte first

	int id_;
	ScsiBlockDeviceState state_{};

private:
	scsi::Step requestSense(uint8_t lun, uint32_t asked);
	scsi::Step sendBlock();
};

namespace scsi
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
	kStartStopUnit = 0x1B,
	kPreventAllowRemoval = 0x1E,
	kReadCapacity = 0x25,
	kRead10 = 0x28,
	kWrite10 = 0x2A,
	kWriteAndVerify10 = 0x2E,
	kVerify10 = 0x2F,
	kReadToc = 0x43,
	kAppleEject = 0xC0, // these two: only the first Apple CD-ROM drives
	kAppleReadToc = 0xC1,
};
} // namespace scsi
