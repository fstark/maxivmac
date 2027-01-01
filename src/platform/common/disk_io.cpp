/*
	disk_io.cpp — the drives of the emulated Mac's disk driver, and the disks in them.
	What is common to all disks is in disk_image.cpp.
*/

#include "platform/common/disk_io.h"
#include "config/mac_file.h"
#include "storage/image_kind.h"
#include "util/macroman.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

static std::array<std::shared_ptr<DiskImage>, kMostDrives> s_disks;
static std::array<uint32_t, kMostDrives> s_insertedAt; // counted in insertions
static std::array<uint32_t, kMostDrives> s_rank;	   // 0 until the drive is used
static uint32_t s_insertions = 0;

/* The drives that the Mac had: none if all take anything */
static std::vector<FloppyDrive> s_floppyDrives;
static DriveEvents s_events;

void SetFloppyDrives(std::vector<FloppyDrive> drives, uint32_t otherDrives, DriveEvents events)
{
	s_floppyDrives = std::move(drives);
	s_events = std::move(events);
	s_rank = {};
	g_driveCount = std::min(static_cast<uint32_t>(s_floppyDrives.size()) + otherDrives, kMostDrives);
}

size_t FloppyDriveCount()
{
	return s_floppyDrives.size();
}

/* The disk in a drive, or nullptr */
static DiskImage *DiskIn(DriveIndex driveNo)
{
	DiskImage *disk = driveNo < g_driveCount ? s_disks[driveNo].get() : nullptr;
	return disk && disk->isOpen() ? disk : nullptr;
}

static constexpr uint32_t kMaxFloppySize = 1500 * 1024; /* 1.44 MB, plus header and tags */

bool IsHardDiskInDrive()
{
	for (DriveIndex i = static_cast<DriveIndex>(FloppyDriveCount()); i < g_driveCount; i++)
		if (const DiskImage *disk = DiskIn(i); disk && disk->size() > kMaxFloppySize) return true;
	return false;
}

/* ── For the disk driver ──────────────────────────────── */

tMacErr vSonyTransfer(bool isWrite, uint8_t *buffer, DriveIndex driveNo, uint32_t sonyStart,
					  uint32_t sonyCount, uint32_t *sonyActCount)
{
	/*
		OSGLUxxx common:
		return 0 if it succeeds, nonzero (a
		Macintosh style error code, but -1
		will do) on failure.
	*/
	if (nullptr != sonyActCount) *sonyActCount = 0;
	DiskImage *disk = DiskIn(driveNo);
	if (disk == nullptr) return tMacErr::miscErr;
	const std::span data(buffer, sonyCount);
	const auto done =
		static_cast<uint32_t>(isWrite ? disk->write(sonyStart, data) : disk->read(sonyStart, data));
	if (nullptr != sonyActCount) *sonyActCount = done;
	return done == sonyCount ? tMacErr::noErr : tMacErr::miscErr;
}

tMacErr vSonyGetSize(DriveIndex driveNo, uint32_t *sonyCount)
{
	/*
		OSGLUxxx common:
		set sonyCount to the size of disk image number driveNo.

		return 0 if it succeeds, nonzero (a
		Macintosh style error code, but -1
		will do) on failure.
	*/
	const DiskImage *disk = DiskIn(driveNo);
	if (disk == nullptr) return tMacErr::miscErr;
	*sonyCount = static_cast<uint32_t>(disk->size());
	return tMacErr::noErr;
}

/* Closes disk image number driveNo */
static tMacErr vSonyEject0(DriveIndex driveNo, bool deleteit)
{
	DiskEjectedNotify(driveNo);

	const auto disk = std::exchange(s_disks[driveNo], nullptr);
	if (disk) deleteit ? disk->closeAndDelete() : disk->close();
	if (disk && s_events.ejected) s_events.ejected(driveNo);
	return tMacErr::noErr;
}

tMacErr vSonyEject(DriveIndex driveNo)
{
	return vSonyEject0(driveNo, false);
}

tMacErr vSonyEjectDelete(DriveIndex driveNo)
{
	return vSonyEject0(driveNo, true);
}

tMacErr vSonyGetName(DriveIndex driveNo, PbufIndex *r)
{
	const DiskImage *disk = DiskIn(driveNo);
	if (disk == nullptr) return tMacErr::miscErr;

	/* extract last path component */
	const std::string &path = disk->path();
	const std::string name = path.substr(path.rfind('/') + 1);

	std::string mr = MacRomanFromUTF8(name);

	PbufIndex t;
	tMacErr err = PbufNew(static_cast<uint32_t>(mr.size()), &t);
	if (tMacErr::noErr != err)
	{
		return err;
	}

	std::memcpy(g_pbufDat[t], mr.data(), mr.size());
	*r = t;
	return tMacErr::noErr;
}

/*
	A guest that restarts first ejects every disk, hard disks included,
	because they all look like floppies to it.  A real Mac only gives the
	floppies back, so remember what the guest ejects, to put the hard disks
	back when the machine resets.
*/
struct EjectedDisk
{
	DriveIndex driveNo;
	std::string path;
	bool isFloppy;
};

static std::vector<EjectedDisk> s_ejectedDisks; /* the latest run of ejects */
static uint32_t s_lastEjectTick = 0;
static uint32_t s_insertionsAtEject = 0;

/* Ejects further apart than this are not part of the same shutdown. */
static constexpr uint32_t kEjectRunTicks = 5 * 60;
void NoteGuestEject(DriveIndex driveNo)
{
	const DiskImage *disk = DiskIn(driveNo);
	if (disk == nullptr) return;

	if (g_onTrueTime - s_lastEjectTick > kEjectRunTicks) s_ejectedDisks.clear();
	s_lastEjectTick = g_onTrueTime;
	s_insertionsAtEject = s_insertions;
	if (driveNo >= FloppyDriveCount()) // the box puts the others back
		s_ejectedDisks.push_back({driveNo, disk->path(), disk->size() <= kMaxFloppySize});
}

/* A floppy that the box inserted since is no reason to lose a hard disk.  One that was there shows that
   the Mac didn't eject everything, as when it ends. */
static bool IsDiskLeft()
{
	for (DriveIndex i = 0; i < g_driveCount; i++)
		if (vSonyIsInserted(i) && (i >= FloppyDriveCount() || s_insertedAt[i] <= s_insertionsAtEject)) return true;
	return false;
}

/*
	Called when the machine resets.  Does nothing if there is a disk to start
	from.  With floppies only, they go back in too: there is nobody to do it.
*/
void PutBackEjectedDisks()
{
	auto disks = std::exchange(s_ejectedDisks, {});
	if (IsDiskLeft()) return;

	/* Same order as before: the guest starts from the first drive */
	std::ranges::sort(disks, {}, [](const EjectedDisk &disk) { return DriveRank(disk.driveNo); });
	const bool floppiesOnly = std::ranges::all_of(disks, &EjectedDisk::isFloppy);
	for (auto &disk : disks)
	{
		if (floppiesOnly || !disk.isFloppy) (void)Sony_Insert1(disk.path.c_str(), false);
	}
}

/* ── Start and end ────────────────────────────────────── */

void InitDrives()
{
	static const bool s_isRegistered = std::atexit(FlushAllDisks) == 0;
	(void)s_isRegistered;
}

void UnInitDrives()
{
	for (DriveIndex i = 0; i < g_driveCount; ++i)
		if (vSonyIsInserted(i)) DiskEjectedNotify(i);
	FlushAllDisks();
}

/* ── Flush or discard ─────────────────────────────────── */

std::vector<MountedDisk> MountedDisks()
{
	std::vector<MountedDisk> disks;
	for (DriveIndex i = 0; i < g_driveCount; ++i)
		if (const DiskImage *disk = DiskIn(i))
			disks.push_back({i, std::filesystem::path(disk->path()).filename().string(),
							 disk->keepsChanges(), disk->isLocked(),
							 IsShippedDisk(disk->path()), disk->path()});
	return disks;
}

std::string SetKeepsChanges(DriveIndex driveNo, bool keep)
{
	DiskImage *disk = DiskIn(driveNo);
	return disk ? disk->setKeepsChanges(keep) : "There is no disk in that drive.";
}

/* ── Inserting ────────────────────────────────────────── */

/* Of an image, or 0 if it isn't a floppy */
static uint32_t FloppySizeOf(const std::string &path)
{
	const storage::ImageInfo info = storage::LookAtImage(path);
	const uint64_t kilobytes = info.size / 1024;
	const bool isFloppy = info.size % 1024 == 0 && kilobytes <= UINT16_MAX && IsFloppySize(static_cast<uint32_t>(kilobytes));
	return isFloppy && info.kind != storage::ImageKind::Cdrom ? static_cast<uint32_t>(kilobytes) : 0;
}

static std::optional<DriveIndex> FirstFreeDrive(size_t from, size_t to)
{
	for (size_t i = from; i < to; i++)
		if (!vSonyIsInserted(i)) return static_cast<DriveIndex>(i);
	return {};
}

/* Where it goes, or why it can't */
static std::expected<DriveIndex, std::string> DriveFor(const std::string &path)
{
	const size_t floppyDrives = FloppyDriveCount();
	const uint32_t kilobytes = floppyDrives == 0 ? 0 : FloppySizeOf(path);
	const bool isFloppy = kilobytes != 0 && kilobytes <= s_floppyDrives.front().largestKB;
	const auto free = isFloppy ? FirstFreeDrive(0, floppyDrives) : FirstFreeDrive(floppyDrives, g_driveCount);
	if (free) return *free;
	const size_t count = isFloppy ? floppyDrives : g_driveCount - floppyDrives;
	if (count == 0) return std::unexpected("all the drives of this Mac are for floppies");
	return std::unexpected(count == 1 ? std::string("there is a disk in the drive. Eject it, then try again")
									  : "all " + std::to_string(count) +
											" drives have a disk. Eject one, then try again");
}

bool Sony_Insert1(const char *drivepath, bool silentfail)
{
	const std::string path = drivepath;
	if (!IsDiskFile(path, silentfail)) return false;
	const auto driveNo = DriveFor(path);
	if (!driveNo)
	{
		NoteDiskProblem('"' + std::filesystem::path(path).filename().string() + "\" can't be inserted: " +
						driveNo.error() + ".");
		return false;
	}
	return InsertInDrive(*driveNo, path);
}

uint32_t DriveRank(DriveIndex driveNo)
{
	return FloppyDriveCount() == 0 ? driveNo : s_rank[driveNo];
}

bool InsertInDrive(DriveIndex driveNo, const std::string &path)
{
	s_disks[driveNo] = DiskImage::open(path);
	if (!s_disks[driveNo]) return false;
	s_insertedAt[driveNo] = ++s_insertions;
	if (s_rank[driveNo] == 0) s_rank[driveNo] = s_insertions;
	DiskInsertNotify(driveNo, s_disks[driveNo]->isReadOnly());
	if (s_events.inserted) s_events.inserted(driveNo, path);
	return true;
}

static bool WriteZero(FILE *refnum, uint32_t L)
{
	uint8_t buffer[2048];
	memset(buffer, 0, sizeof(buffer));

	while (L > 0)
	{
		uint32_t i = (L > sizeof(buffer)) ? sizeof(buffer) : L;
		if (fwrite(buffer, 1, i, refnum) != i)
		{
			return false;
		}
		L -= i;
	}
	return true;
}

static void MakeNewDisk0(uint32_t L, const char *drivepath)
{
	/* Emptying it under the Mac would damage it */
	const bool isInUse = IsDiskMounted(drivepath);
	FILE *refnum = isInUse ? nullptr : fopen(drivepath, "wb+");
	if (nullptr == refnum)
	{
		const std::string reason = isInUse ? "it is in use" : std::strerror(errno);
		NoteDiskProblem(std::string("The disk image '") + drivepath +
						"' can't be created: " + reason + ".");
		return;
	}
	const bool isWritten = WriteZero(refnum, L);
	if (fclose(refnum) != 0 || !isWritten || !Sony_Insert1(drivepath, false))
		(void)remove(drivepath);
}

//  #### FReD : I hope this is unused, right?
void MakeNewDisk(uint32_t L, const char *drivename)
{
	/* Create new disk in working directory / "out" subdirectory */
	char s[256];

	snprintf(s, sizeof(s), "out/%s", drivename);
	/* Ensure "out" directory exists */
	std::filesystem::create_directory("out");
	MakeNewDisk0(L, s);
	fprintf(stderr, "Exported file: %s\n", s);
}
