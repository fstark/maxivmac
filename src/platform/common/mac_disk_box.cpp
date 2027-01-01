/*
	mac_disk_box.cpp
*/

#include "platform/common/mac_disk_box.h"
#include "core/config_loader.h"
#include "core/floppy_drives.h"
#include "core/machine.h"
#include "core/main.h"
#include "core/rig.h"
#include "guest/asked_disk.h"
#include "platform/common/cd_drives.h"
#include "platform/common/disk_io.h"
#include "platform/common/keyboard_map.h"
#include "platform/common/scsi_disks.h"
#include "storage/image_kind.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <utility>
#include <vector>

static DiskBox s_box;
static bool s_hasBox = false;
static std::vector<DiskNews> s_news;

bool HasDiskBox()
{
	return s_hasBox;
}

DiskBox &TheDiskBox()
{
	return s_box;
}

std::vector<DiskNews> TakeDiskNews()
{
	return std::exchange(s_news, {});
}

bool HasHardDisk()
{
	return HasScsiHardDisk() || IsHardDiskInDrive();
}

static void TellIfNothingToStart()
{
	const bool hasDisk = std::ranges::any_of(s_box.drives(), [](const DiskBox::Drive &drive) { return drive.disk.has_value(); }) ||
						 std::ranges::any_of(MountedDisks(), [](const MountedDisk &disk) { return !disk.isLocked; });
	if (!hasDisk && !HasHardDisk()) s_news.push_back({DiskNews::Kind::NothingToStart});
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

static constexpr std::array<uint8_t, 3> kEjectKeys = {MKC_1, MKC_2, MKC_0};

static void AskToEject(const DiskBox::Drive &drive)
{
	if (drive.isCd)
	{
		if (const std::string problem = EjectDisc(drive.number); !problem.empty()) NoteDiskProblem(problem);
		return;
	}
	const auto index = static_cast<size_t>(drive.number);
	if (index >= kEjectKeys.size()) return NoteDiskProblem("Only the Mac can eject the disk in that drive.");
	if (s_keyTick >= 0) return;
	g_rig->askToWake();
	s_ejectKey = kEjectKeys[index];
	s_keyTick = 0;
}

/* ── Into the drives ──────────────────────────────────── */

static bool PutInDrive(const DiskBox::Insertion &insertion)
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

static void Insert(const DiskBox::Insertion &insertion)
{
	if (!PutInDrive(insertion)) return; // a message says why
	s_news.push_back({DiskNews::Kind::Inserted, s_box.disks()[insertion.disk].label, insertion.reason});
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

static void NoteDisc(size_t drive, const std::string &path)
{
	auto disk = LookAtDisk(path).value_or(DiskBox::Disk{.path = path});
	disk.isCd = true; // whatever its name
	if (disk.label.empty()) disk.label = std::filesystem::path(path).stem().string();
	s_box.noteInserted(drive, s_box.addDisk(disk));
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

	const uint32_t largestKB = FloppyDrivesOf(launch.model).front().largestKB;
	const auto disks = static_cast<uint32_t>(std::min<size_t>(launch.diskPaths.size(), kMostDrives));
	const uint32_t floppies = std::min(FloppiesToStart(launch, largestKB), disks);
	/* A place for each disk first, then as many drives as were asked */
	const uint32_t others = std::max(disks - floppies, std::min(kStandardDrives, kMostDrives - std::max(floppies, 1u)));
	const uint32_t wanted = std::max({launch.driveCount, floppies, 1u});
	const auto drives = FloppyDrivesOf(launch.model, std::min(wanted, kMostDrives - others));
	for (size_t i = 0; i < drives.size(); i++)
		s_box.addDrive(drives[i].name, drives[i].largestKB, static_cast<int>(i), i < kEjectKeys.size());
	SetFloppyDrives(drives, others, {NoteInserted, NoteEjected});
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
		if (!cd.path.empty()) NoteDisc(drive, cd.path);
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
	TellIfNothingToStart();
}

/* ── What the user does ───────────────────────────────── */

bool OfferDisk(const std::string &path)
{
	if (!s_hasBox || !IsDiskFile(path, false)) return !s_hasBox && Sony_Insert1(path.c_str(), false);
	auto disk = LookAtDisk(path);
	/* Without a CD-ROM drive, the disk driver finds the volume of some of them */
	const bool isForBox = disk && (!disk->isCd || std::ranges::any_of(s_box.drives(), &DiskBox::Drive::isCd) ||
								   !storage::LookAtImage(path).isForMac);
	if (!isForBox)
	{
		const bool isIn = Sony_Insert1(path.c_str(), false);
		if (isIn) s_news.push_back({DiskNews::Kind::Inserted, std::filesystem::path(path).stem().string()});
		return isIn;
	}
	const size_t index = s_box.addDisk(*disk);
	if (s_box.chosen() == index) s_box.chooseNone(); // given again, it stays chosen
	ClickDisk(index);
	if (s_box.chosen() == index) s_news.push_back({DiskNews::Kind::MustChoose});
	return true;
}

void ClickDisk(size_t disk)
{
	if (const auto insertion = s_box.click(disk)) Insert(*insertion);
}

void ClickDrive(size_t drive)
{
	const auto chosen = s_box.chosen();
	const DiskBox::Offer offer = s_box.offerOf(drive);
	if (offer == DiskBox::Offer::Insert) Insert({drive, *chosen});
	if (offer == DiskBox::Offer::Eject) AskToEject(s_box.drives()[drive]);
}

void DragDisk(size_t disk, size_t drive)
{
	if (s_box.disks()[disk].drive) return;
	s_box.choose(disk);
	if (!s_box.canRead(drive, disk)) return; // the message says why
	if (!s_box.drives()[drive].disk)
		Insert({drive, disk});
	else
		AskToEject(s_box.drives()[drive]);
}

/* ── While the Mac runs ───────────────────────────────── */

/* The System ejects a CD, or a script inserts one, and nobody tells us */
static void LookAtCdDrives()
{
	for (const CdDrive &cd : CdDrives())
		for (size_t i = 0; i < s_box.drives().size(); i++)
		{
			const DiskBox::Drive &drive = s_box.drives()[i];
			if (!drive.isCd || drive.number != cd.id || drive.disk.has_value() == !cd.path.empty()) continue;
			if (cd.path.empty())
				s_box.noteEjected(i);
			else
				NoteDisc(i, cd.path);
		}
}

static bool s_hasStarted = false;

static void LookAtVolumes()
{
	const auto volumes = guest::KnownVolumes();
	if (!volumes) return;
	if (!s_hasStarted && !volumes->empty() && guest::HasOpenedProgram())
	{
		s_hasStarted = true;
		s_box.noteStart();
	}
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
	if (const auto volume = guest::TakeAskedVolume(); volume != 0 && !s_box.noteAsked(volume))
		s_news.push_back({DiskNews::Kind::CannotGive});
	TickKeys();
	if (const auto insertion = s_box.tick()) Insert(*insertion);
	if (guest::TakeShutDown()) s_news.push_back({DiskNews::Kind::SwitchedOff});
	if (const auto disk = s_box.takeCameOut()) s_news.push_back({DiskNews::Kind::CameOut, s_box.disks()[*disk].label});
}

void RestartDiskBox()
{
	if (!s_hasBox) return;
	(void)guest::TakeAskedVolume();
	s_keyTick = -1;
	guest::ForgetVolumes(g_ram);
	s_hasStarted = false;
	(void)guest::TakeShutDown();
	s_news.push_back({DiskNews::Kind::Restarts});
	for (const DiskBox::Insertion &insertion : s_box.restart(HasHardDisk()))
		Insert(insertion);
	TellIfNothingToStart();
}
