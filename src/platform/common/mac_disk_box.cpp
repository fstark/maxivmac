/*
	mac_disk_box.cpp
*/

#include "platform/common/mac_disk_box.h"
#include "core/config_loader.h"
#include "core/floppy_drives.h"
#include "core/main.h"
#include "guest/asked_disk.h"
#include "platform/common/cd_drives.h"
#include "platform/common/disk_io.h"
#include "platform/common/keyboard_map.h"
#include "storage/image_kind.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <utility>
#include <vector>

static DiskBox s_box;
static bool s_hasBox = false;
static bool s_isCalled = false; // the window must come

bool HasDiskBox()
{
	return s_hasBox;
}

DiskBox &TheDiskBox()
{
	return s_box;
}

bool TakeDiskBoxCall()
{
	return std::exchange(s_isCalled, false);
}

/* ── What an image is ─────────────────────────────────── */

/* Nothing if it isn't for the box */
static std::optional<DiskBox::Disk> LookAtDisk(const std::string &path)
{
	const storage::ImageInfo info = storage::LookAtImage(path);
	DiskBox::Disk disk{.path = path, .label = info.volumeName};
	if (disk.label.empty()) disk.label = std::filesystem::path(path).stem().string();
	disk.isCd = info.kind == storage::ImageKind::Cdrom;
	const auto kilobytes = static_cast<uint32_t>(std::min<uint64_t>(info.size / 1024, UINT32_MAX));
	if (disk.isCd) return disk;
	if (info.size % 1024 != 0 || !IsFloppySize(kilobytes)) return {};
	disk.sizeKB = kilobytes;
	return disk;
}

/* ── Keys ─────────────────────────────────────────────── */

/* We can't open a drive: the Mac does it, as with Cmd-Shift-1, once it has written everything */
struct KeyStep
{
	int tick;
	uint8_t key;
	bool isDown;
};
static constexpr int kLastKeyTick = 14;
static int s_keyTick = -1;
static uint8_t s_ejectKey = 0;

static void TickKeys()
{
	if (s_keyTick < 0) return;
	const std::array<KeyStep, 6> steps = {{{0, MKC_Command, true},
										   {0, MKC_Shift, true},
										   {4, s_ejectKey, true},
										   {8, s_ejectKey, false},
										   {12, MKC_Shift, false},
										   {12, MKC_Command, false}}};
	for (const KeyStep &step : steps)
		if (step.tick == s_keyTick) Keyboard_updateKeyMap2(step.key, step.isDown);
	s_keyTick = s_keyTick == kLastKeyTick ? -1 : s_keyTick + 1;
}

static void AskToEject(const DiskBox::Drive &drive)
{
	if (drive.isCd)
	{
		if (const std::string problem = EjectDisc(drive.number); !problem.empty()) NoteDiskProblem(problem);
		return;
	}
	static constexpr std::array<uint8_t, 3> kKeys = {MKC_1, MKC_2, MKC_0};
	const auto index = static_cast<size_t>(drive.number);
	if (index >= kKeys.size()) return NoteDiskProblem("Only the Mac can eject the disk in that drive.");
	if (s_keyTick >= 0) return;
	s_ejectKey = kKeys[index];
	s_keyTick = 0;
}

/* ── Into the drives ──────────────────────────────────── */

static bool Insert(const DiskBox::Insertion &insertion)
{
	const DiskBox::Drive &drive = s_box.drives()[insertion.drive];
	const std::string path = s_box.disks()[insertion.disk].path;
	if (!drive.isCd) return InsertInDrive(static_cast<DriveIndex>(drive.number), path); // tells the box
	const std::string problem = InsertDisc(drive.number, path);
	if (!problem.empty())
	{
		NoteDiskProblem(problem);
		return false;
	}
	s_box.noteInserted(insertion.drive, insertion.disk);
	return true;
}

static void NoteInserted(DriveIndex driveNo, const std::string &path)
{
	if (driveNo >= FloppyDriveCount()) return;
	if (const auto disk = LookAtDisk(path)) s_box.noteInserted(driveNo, s_box.addDisk(*disk));
}

static void NoteEjected(DriveIndex driveNo)
{
	if (driveNo < FloppyDriveCount()) s_box.noteEjected(driveNo);
}

/* ── Before the Mac starts ────────────────────────────── */

/* The Macs that people already have keep all their floppies in drives */
static uint32_t FloppiesToStart(const LaunchConfig &launch, uint32_t largestKB)
{
	return static_cast<uint32_t>(std::ranges::count_if(launch.diskPaths,
													   [largestKB](const std::string &path)
													   {
														   const auto disk = LookAtDisk(path);
														   return disk && !disk->isCd && disk->sizeKB <= largestKB;
													   }));
}

void SetUpDrives(const LaunchConfig &launch)
{
	/* A golden file is for a number of drives that it doesn't tell */
	const bool isCompared = !launch.recordPath.empty() || !launch.verifyPath.empty();
	if (launch.macFilePath.empty() || isCompared) return;

	auto drives = FloppyDrivesOf(launch.model, launch.driveCount);
	const uint32_t needed = std::min(FloppiesToStart(launch, drives.front().largestKB), kMostDrives);
	if (needed > drives.size()) drives = FloppyDrivesOf(launch.model, needed);
	for (size_t i = 0; i < drives.size(); i++)
		s_box.addDrive(drives[i].name, drives[i].largestKB, static_cast<int>(i));
	SetFloppyDrives(drives, {NoteInserted, NoteEjected});
	s_hasBox = true;
}

void FillDiskBox(const LaunchConfig &launch)
{
	if (!s_hasBox) return;
	const std::vector<CdDrive> cdDrives = CdDrives();
	for (const CdDrive &cd : cdDrives)
	{
		const std::string number = cdDrives.size() > 1 ? " " + std::to_string(cd.id) : "";
		const size_t drive = s_box.addCdDrive("CD-ROM" + number, cd.id);
		if (cd.path.empty()) continue;
		auto disk = LookAtDisk(cd.path).value_or(DiskBox::Disk{.path = cd.path});
		disk.isCd = true; // whatever its name
		if (disk.label.empty()) disk.label = std::filesystem::path(cd.path).stem().string();
		s_box.noteInserted(drive, s_box.addDisk(disk));
	}
	for (const std::string &path : launch.boxPaths)
	{
		if (const auto disk = LookAtDisk(path))
			s_box.addDisk(*disk);
		else
			NoteDiskProblem('"' + std::filesystem::path(path).filename().string() +
							"\" isn't a floppy or a CD, so it can't be in the box of this Mac.");
	}
	s_box.noteStart();
	s_box.setInsertsAsked(launch.insertsAskedDisk);
	s_isCalled = !s_box.isEveryDiskInDrive();
}

/* ── What the user does ───────────────────────────────── */

bool OfferDisk(const std::string &path)
{
	if (!s_hasBox || !IsDiskFile(path, false)) return !s_hasBox && Sony_Insert1(path.c_str(), false);
	auto disk = LookAtDisk(path);
	/* Without a CD-ROM drive, the disk driver finds the volume of some of them */
	const bool isForBox = disk && (!disk->isCd || std::ranges::any_of(s_box.drives(), &DiskBox::Drive::isCd));
	if (!isForBox) return Sony_Insert1(path.c_str(), false);
	const size_t index = s_box.addDisk(*disk);
	if (s_box.chosen() == index) s_box.chooseNone(); // given again, it stays chosen
	ClickDisk(index);
	s_isCalled = s_isCalled || s_box.chosen() == index;
	return true;
}

void ClickDisk(size_t disk)
{
	if (const auto insertion = s_box.click(disk)) (void)Insert(*insertion);
}

void ClickDrive(size_t drive)
{
	const auto chosen = s_box.chosen();
	const DiskBox::Offer offer = s_box.offerOf(drive);
	if (offer == DiskBox::Offer::Insert) (void)Insert({drive, *chosen});
	if (offer == DiskBox::Offer::Eject) AskToEject(s_box.drives()[drive]);
}

void DragDisk(size_t disk, size_t drive)
{
	if (s_box.disks()[disk].drive) return;
	s_box.choose(disk);
	if (!s_box.canRead(drive, disk)) return; // the message says why
	if (!s_box.drives()[drive].disk)
		(void)Insert({drive, disk});
	else
		AskToEject(s_box.drives()[drive]);
}

/* ── While the Mac runs ───────────────────────────────── */

/* The System ejects a CD, and nobody tells us */
static void LookAtCdDrives()
{
	for (const CdDrive &cd : CdDrives())
		for (size_t i = 0; i < s_box.drives().size(); i++)
		{
			const DiskBox::Drive &drive = s_box.drives()[i];
			if (drive.isCd && drive.number == cd.id && drive.disk && cd.path.empty()) s_box.noteEjected(i);
		}
}

static void LookAtVolumes()
{
	const auto volumes = guest::KnownVolumes();
	if (!volumes) return;
	for (size_t i = 0; i < s_box.disks().size(); i++)
	{
		const uint32_t address = s_box.disks()[i].volume;
		if (address != 0 && !std::ranges::contains(*volumes, address, &guest::Volume::address)) s_box.noteVolumeGone(i);
	}
	for (const guest::Volume &volume : *volumes)
		if (volume.drive >= 1 && volume.drive <= FloppyDriveCount())
			s_box.noteVolume(volume.drive - 1u, volume.address, volume.name);
}

void TickDiskBox()
{
	static constexpr int kLookEvery = 4;
	static int s_ticks = 0;
	if (!s_hasBox) return;
	if (++s_ticks % kLookEvery == 0)
	{
		LookAtVolumes();
		LookAtCdDrives();
	}
	s_box.noteAsked(guest::TakeAskedVolume());
	TickKeys();
	if (const auto insertion = s_box.tick()) (void)Insert(*insertion);
}

/* A SCSI disk, or a large volume in a drive of its own */
static bool HasHardDisk()
{
	const auto &scsi = GetLaunchConfig().scsiDevices;
	const bool isOnScsi = std::ranges::any_of(
		scsi, [](const std::string &device)
		{ return !device.empty() && !device.starts_with("cd:") && device != "daynaport"; });
	const auto mounted = MountedDisks();
	return isOnScsi || std::ranges::any_of(mounted, [](const MountedDisk &disk)
										   { return disk.driveNo >= FloppyDriveCount(); });
}

void RestartDiskBox()
{
	if (!s_hasBox) return;
	(void)guest::TakeAskedVolume();
	s_keyTick = -1;
	for (const DiskBox::Insertion &insertion : s_box.restart(HasHardDisk()))
		(void)Insert(insertion);
}
