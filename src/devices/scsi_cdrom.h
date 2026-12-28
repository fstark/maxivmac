/*
	scsi_cdrom.h — a SCSI CD-ROM drive, for discs with data: the commands, but neither the chip
	nor the image.

	It knows the commands that Apple's driver sends, except those about sound.  They depend on the
	model of the drive.
*/
#pragma once

#include "devices/scsi_block_device.h"

#include <cstdint>
#include <functional>
#include <span>

/* An image of any size: what is missing in the last block is read as zeros */
struct ScsiDisc
{
	uint64_t size;														// in bytes, not 0
	std::function<bool(uint64_t offset, std::span<uint8_t> data)> read; // false if the host can't
};

class ScsiCdrom : public ScsiBlockDevice
{
public:
	using ScsiBlockDevice::ModePage;

	/* What changes from one drive to another.  Apple's driver looks at the name, and doesn't use
	   them all in the same way (docs/features/SCSI.md). */
	struct Model
	{
		Identity identity;
		std::span<const ModePage> pages;
		bool hasAppleCommands; // to eject and for the table of contents, not the standard READ TOC
		uint8_t noDiscCode;	   // the sense codes
		uint8_t lockedCode;
	};
	static const Model kAppleCdSc;	// 1988: the one that starts the Macs we emulate from any disc
	static const Model kAppleCd300; // 1993

	// Without a disc.  The ID is only for the traces.
	explicit ScsiCdrom(int id, const Model &model = kAppleCdSc) : ScsiBlockDevice(id), model_(model)
	{
	}

	// What the user does.  A disc takes the place of the one that is there.  The disc isn't part
	// of the state, but the Mac can eject it too.
	void insert(ScsiDisc disc);
	void eject();
	bool hasDisc() const { return disc_.size != 0; }
	// The Mac uses the disc: the button of a real drive does nothing.  It wouldn't see that the
	// disc is another one, and would take what it reads for the old one.
	bool isLocked() const { return state_.isRemovalPrevented; }

	size_t cdbLength(uint8_t opcode) const override;
	scsi::Step dataOutDone() override;

protected:
	scsi::Step execute(uint8_t opcode, std::span<const uint8_t> cdb) override;
	scsi::Step inquiry(uint8_t lun, std::span<const uint8_t> cdb) override;
	uint32_t blockCount() const override;
	uint32_t blockSize() const override;
	bool readBlock(uint32_t block, std::span<uint8_t> data) override;

private:
	scsi::Step executeOnDisc(uint8_t opcode, std::span<const uint8_t> cdb);
	scsi::Step modeSense(std::span<const uint8_t> cdb);
	scsi::Step modeSelect(uint32_t size);
	scsi::Step startStop(uint8_t action);
	scsi::Step readToc(std::span<const uint8_t> cdb);
	scsi::Step readAppleToc(std::span<const uint8_t> cdb);
	uint32_t sectorCount() const;

	const Model &model_;
	ScsiDisc disc_{};
};
