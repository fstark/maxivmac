/*
	scsi_disk.h — a SCSI hard disk: the commands, but neither the chip nor the image.

	It knows the commands that the ROMs, Apple's driver, the System and Apple HD SC Setup
	send, and those that every disk has.  Any other gets an error, as from a real disk, and shows
   with
	--diag=scsi.
*/
#pragma once

#include "devices/scsi_target.h"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <type_traits>
#include <utility>

inline constexpr uint32_t kScsiBlockSize = 512;

/* What it reads and writes, one block at a time.  False if the host can't. */
struct ScsiDiskMedium
{
	uint32_t blockCount;
	std::function<bool(uint32_t block, std::span<uint8_t> data)> read;
	std::function<bool(uint32_t block, std::span<const uint8_t> data)> write;
};

/* All that changes in a disk, except the blocks: it can be copied at any time, even in
   the middle of a transfer. */
struct ScsiDiskState
{
	std::array<uint8_t, kScsiBlockSize> buffer;
	uint8_t opcode;		 // of the last command
	uint32_t block;		 // the one in the buffer
	uint32_t blocksLeft; // of a read or a write, with the one in the buffer
	uint8_t senseKey;	 // why the last command failed, for REQUEST SENSE
	uint8_t senseCode;	 // more precisely
	uint32_t failedAt;	 // the block of a failed read or write
	bool hasFailedAt;
};
static_assert(std::is_trivially_copyable_v<ScsiDiskState>);

class ScsiDisk : public scsi::ScsiTarget
{
public:
	// The ID is only for the traces
	ScsiDisk(int id, ScsiDiskMedium medium) : id_(id), medium_(std::move(medium)) {}

	scsi::Step command(uint8_t lun, std::span<const uint8_t> cdb) override;
	scsi::Step dataInDone() override;
	scsi::Step dataOutDone() override;
	std::span<uint8_t> buffer() override { return state_.buffer; }
	void busReset() override { state_ = {}; }
	void abort() override { state_.blocksLeft = 0; }

	// To save it, or put it back
	ScsiDiskState &state() { return state_; }

private:
	struct Sense;

	scsi::Step fail(const Sense &sense);
	scsi::Step failAtBlock(const Sense &sense);
	scsi::Step answer(uint32_t size, uint32_t asked);
	scsi::Step startTransfer(uint32_t block, uint32_t count, bool isWrite);
	scsi::Step readBlock();
	scsi::Step seek(uint32_t block);
	scsi::Step verify(std::span<const uint8_t> cdb);
	scsi::Step inquiry(uint8_t lun, std::span<const uint8_t> cdb);
	scsi::Step requestSense(uint8_t lun, uint32_t asked);
	scsi::Step readCapacity();
	scsi::Step modeSense(std::span<const uint8_t> cdb);
	scsi::Step modeSelect(uint32_t size);
	scsi::Step modeSelected();
	scsi::Step formatUnit(std::span<const uint8_t> cdb);

	int id_;
	ScsiDiskMedium medium_;
	ScsiDiskState state_{};
};
