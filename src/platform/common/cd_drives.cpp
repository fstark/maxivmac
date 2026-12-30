/*
	cd_drives.cpp — the CD-ROM drives of the Mac, and the images in them
*/

#include "platform/common/cd_drives.h"
#include "core/rig.h"
#include "devices/scsi.h"
#include "devices/scsi_cdrom.h"
#include "platform/common/disk_image.h"
#include "storage/host_file.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <utility>

using storage::HostFile;

struct Drive
{
	int id;
	ScsiCdrom *device; // the chip owns it
	std::string path;  // of the last disc
};
static std::vector<Drive> s_drives;

void AttachCdDrive(int id)
{
	auto device = std::make_unique<ScsiCdrom>(id);
	s_drives.push_back({id, device.get(), {}});
	g_rig->findDevice<SCSIDevice>()->attachTarget(id, std::move(device));
}

std::vector<CdDrive> CdDrives()
{
	std::vector<CdDrive> drives;
	for (const Drive &drive : s_drives)
		drives.push_back({drive.id, drive.device->hasDisc() ? drive.path : std::string{}});
	return drives;
}

static Drive *FindDrive(int id)
{
	const auto found = std::ranges::find(s_drives, id, &Drive::id);
	return found == s_drives.end() ? nullptr : &*found;
}

/* Why the user can't open the drive, or an empty string */
static std::string WhyLocked(int id)
{
	const Drive *drive = FindDrive(id);
	if (!drive) return "There is no CD-ROM drive at ID " + std::to_string(id) + ".";
	if (drive->device->isLocked())
		return "The Mac uses the disc in the drive: eject it in the Mac first.";
	return {};
}

/* Why the image can't be read as a disc, or an empty string */
static std::string WhyNotADisc(const HostFile &file, uint64_t size)
{
	static constexpr uint64_t kMaxSize = uint64_t{UINT32_MAX} * 512; // the Mac counts blocks
	/* What each block starts with in an image with everything that is on the disc */
	static constexpr std::array<uint8_t, 12> kRaw = {0,	   0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
													 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
	if (size == 0) return "it is empty";
	if (size > kMaxSize) return "it is too large";
	std::array<uint8_t, kRaw.size()> start{};
	if (size >= start.size())
		if (const std::error_code error = file.read(0, start)) return error.message();
	if (start == kRaw)
		return "it is a raw image, with blocks of 2352 bytes. Convert it to an ISO image, with "
			   "blocks of 2048 bytes";
	return {};
}

std::string InsertDisc(int id, const std::string &path)
{
	if (std::string reason = WhyLocked(id); !reason.empty()) return reason;
	const auto refuse = [&path](const std::string &reason)
	{ return "The disc image '" + path + "' can't be used: " + reason + "."; };

	if (const std::string reason = WhyNotADiskFile(path); !reason.empty()) return refuse(reason);
	/* Shared with the other emulators that read it, but not with one that writes to it */
	auto opened = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::Shared);
	if (!opened)
		return refuse(storage::IsInUse(opened.error()) ? "another program writes to it"
													   : opened.error().message());
	const auto file = std::make_shared<HostFile>(std::move(*opened));
	const auto size = file->size();
	if (!size) return refuse(size.error().message());
	if (const std::string reason = WhyNotADisc(*file, *size); !reason.empty())
		return refuse(reason);

	Drive *drive = FindDrive(id);
	drive->device->insert({*size, [file](uint64_t offset, std::span<uint8_t> data)
						   { return !file->read(offset, data); }});
	drive->path = path;
	g_rig->askToWake();
	return {};
}

std::string EjectDisc(int id)
{
	if (std::string reason = WhyLocked(id); !reason.empty()) return reason;
	ScsiCdrom &drive = *FindDrive(id)->device;
	if (!drive.hasDisc()) return "There is no disc in the drive.";
	drive.eject();
	return {};
}
