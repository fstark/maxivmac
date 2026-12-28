/*
	scsi_disks.cpp — the devices on the SCSI bus of the Mac
*/

#include "platform/common/scsi_disks.h"
#include "core/config_loader.h"
#include "core/rig.h"
#include "core/ict_scheduler.h"
#include "debugger/cmd_script.h"
#include "devices/network.h"
#include "devices/scsi.h"
#include "devices/scsi_daynaport.h"
#include "devices/scsi_disk.h"
#include "platform/common/cd_drives.h"
#include "platform/common/disk_image.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

/* Why this Mac can't have SCSI devices, or an empty string */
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
		case MacModel::II:
		case MacModel::IIFDHD:
			return {};
		case MacModel::PB100:
			return "maxivmac has no SCSI disks for " + name + " yet";
		default:
			return name + " has no SCSI";
	}
}

/* A new disk, that a tool in the Mac can format.  Apple's tool begins with erasing the
   partition map from its start, so the end of an old one is fine too: that is what is left
   when the emulator is killed there. */
static bool IsBlank(const DiskImage &image)
{
	static constexpr uint32_t kBlocks = 64; // a driver can come after them
	static constexpr std::array<uint8_t, 2> kMapEntry = {'P', 'M'};
	std::array<uint8_t, kScsiBlockSize> block{};
	for (uint32_t i = 0; i < kBlocks; i++)
	{
		if (image.read(uint64_t{i} * kScsiBlockSize, block) != block.size()) return false;
		const bool isOldMap = i > 0 && std::ranges::equal(std::span(block).first(2), kMapEntry);
		const bool isZeros = std::ranges::all_of(block, [](uint8_t b) { return b == 0; });
		if (!isZeros && !isOldMap) return false;
	}
	return true;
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

	const bool isDisk = signatureAt(0) == kDriverDescriptor || IsBlank(image);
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

static bool AttachDisk(int id, const std::string &path)
{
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

/* An Ethernet adapter, on the network of the Mac */
static bool AttachDaynaPort(int id)
{
	Network &network = TheNetwork();
	if (!network.hasGateway())
		fprintf(stderr, "[NET] --scsi%d=daynaport: this build has no libslirp, so the network "
						"leads nowhere\n", id);
	const auto now = []
	{ return g_ict.getCurrent() / (ScriptCyclesPerSecond() / 1'000'000); };
	g_rig->findDevice<SCSIDevice>()->attachTarget(id,
												  std::make_unique<DaynaPort>(id, network, now));
	return true;
}

bool AttachScsiDevice(int id, const std::string &what)
{
	if (const std::string reason = WhyNoScsi(g_rig->config().model); !reason.empty())
	{
		NoteDiskProblem("--scsi" + std::to_string(id) + " can't be used: " + reason + ".");
		return false;
	}
	if (what == "daynaport") return AttachDaynaPort(id);
	static constexpr std::string_view kCd = "cd:";
	if (!what.starts_with(kCd)) return AttachDisk(id, what);
	AttachCdDrive(id);
	const std::string path = what.substr(kCd.size());
	const std::string problem = path.empty() ? "" : InsertDisc(id, path);
	if (!problem.empty()) NoteDiskProblem(problem);
	return problem.empty();
}
