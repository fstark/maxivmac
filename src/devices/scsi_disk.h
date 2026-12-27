/*
	scsi_disk.h — a SCSI hard disk: the commands, but neither the chip nor the image.

	It knows the commands that the ROMs, Apple's driver, the System and Apple HD SC Setup
	send, and those that every disk has.  Any other gets an error, as from a real disk, and
	shows with --diag=scsi.
*/
#pragma once

#include "devices/scsi_block_device.h"

#include <cstdint>
#include <functional>
#include <span>
#include <utility>

inline constexpr uint32_t kScsiBlockSize = 512;

/* What it reads and writes, one block at a time.  False if the host can't. */
struct ScsiDiskMedium
{
	uint32_t blockCount;
	std::function<bool(uint32_t block, std::span<uint8_t> data)> read;
	std::function<bool(uint32_t block, std::span<const uint8_t> data)> write;
};

class ScsiDisk : public ScsiBlockDevice
{
public:
	ScsiDisk(int id, ScsiDiskMedium medium) : ScsiBlockDevice(id), medium_(std::move(medium)) {}

	scsi::Step dataOutDone() override;

protected:
	scsi::Step execute(uint8_t opcode, std::span<const uint8_t> cdb) override;
	scsi::Step inquiry(uint8_t lun, std::span<const uint8_t> cdb) override;
	uint32_t blockCount() const override { return medium_.blockCount; }
	uint32_t blockSize() const override { return kScsiBlockSize; }
	bool readBlock(uint32_t block, std::span<uint8_t> data) override
	{
		return medium_.read(block, data);
	}

private:
	scsi::Step write(Range range);
	scsi::Step seek(uint32_t block);
	scsi::Step verify(std::span<const uint8_t> cdb);
	scsi::Step modeSense(std::span<const uint8_t> cdb);
	scsi::Step modeSelect(uint32_t size);
	scsi::Step modeSelected();
	scsi::Step formatUnit(std::span<const uint8_t> cdb);

	ScsiDiskMedium medium_;
};
