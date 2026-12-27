/*
	scsi_disks.cpp — the disk images that the Mac sees as SCSI hard disks
*/

#include "platform/common/scsi_disks.h"
#include "core/config_loader.h"
#include "core/rig.h"
#include "devices/scsi.h"
#include "devices/scsi_disk.h"
#include "platform/common/disk_image.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

/* Why this Mac can't have SCSI disks, or an empty string */
static std::string WhyNoScsi(MacModel model)
{
	const std::string name = ModelToString(model);
	switch (model)
	{
		case MacModel::Kanji:
		case MacModel::Plus:
		case MacModel::SE:
		case MacModel::SEFDHD:
		case MacModel::Classic:
			return {};
		case MacModel::PB100:
		case MacModel::II:
			return "maxivmac has no SCSI disks for " + name + " yet";
		default:
			return name + " has no SCSI";
	}
}

/* Why the image can't be a SCSI disk, or an empty string */
static std::string WhyNotAScsiDisk(const DiskImage &image)
{
	const auto signatureAt = [&image](uint64_t offset) -> uint32_t
	{
		std::array<uint8_t, 2> bytes{};
		if (image.read(offset, bytes) != bytes.size()) return 0;
		return static_cast<uint32_t>(bytes[0] << 8 | bytes[1]);
	};
	static constexpr uint32_t kDriverDescriptor = 0x4552; // 'ER', the first block of a disk
	static constexpr uint32_t kHfs = 0x4244;			  // 'BD', the third of a volume

	const bool isDisk = signatureAt(0) == kDriverDescriptor;
	const bool isRightSize =
		image.size() % kScsiBlockSize == 0 && image.size() / kScsiBlockSize <= UINT32_MAX;
	if (isDisk && !isRightSize) return "its size is wrong";
	/* Apple's driver never asks whether a disk is locked: the Mac would seem to write to it,
	   and lose everything */
	if (isDisk && image.isReadOnly())
		return "the file is read-only. Make it writable, or use --discard-disks";
	if (isDisk) return {};
	if (signatureAt(1024) == kHfs)
		return "it is a volume, without the partitions and the driver of a hard disk. Make a "
			   "disk from it with \"imgutil mkdisk\"";
	return "it has no driver descriptor, which every hard disk of a Mac starts with";
}

bool AttachScsiDisk(int id, const std::string &path)
{
	const std::string option = "--scsi" + std::to_string(id);
	if (const std::string reason = WhyNoScsi(g_rig->config().model); !reason.empty())
	{
		NoteDiskProblem(option + " can't be used: " + reason + ".");
		return false;
	}
	const std::shared_ptr<DiskImage> image = DiskImage::open(path);
	if (!image) return false;
	if (const std::string reason = WhyNotAScsiDisk(*image); !reason.empty())
	{
		image->close();
		NoteDiskProblem('"' + std::filesystem::path(path).filename().string() +
						"\" can't be a SCSI disk: " + reason + ".");
		return false;
	}

	const auto at = [](uint32_t block) { return uint64_t{block} * kScsiBlockSize; };
	ScsiDiskMedium medium{static_cast<uint32_t>(image->size() / kScsiBlockSize),
						  [image, at](uint32_t block, std::span<uint8_t> data)
						  { return image->read(at(block), data) == data.size(); },
						  [image, at](uint32_t block, std::span<const uint8_t> data)
						  { return image->write(at(block), data) == data.size(); }};
	g_rig->findDevice<SCSIDevice>()->attachTarget(
		id, std::make_unique<ScsiDisk>(id, std::move(medium)));
	return true;
}
