/*
	disk_io.cpp — the disk images of the emulated Mac, for its disk driver.

	Every disk goes through a COW file (storage/cow_file.h): its image is written when
	the disk is ejected or the program ends, never in between.  In discard mode it isn't
	written at all.  See docs/features/COW.md.
*/

#include "platform/common/disk_io.h"
#include "config/mac_file.h"
#include "storage/cow_file.h"
#include "storage/disk_copy.h"
#include "util/macroman.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using storage::CowError;
using storage::CowFile;
using storage::CowMode;

/* A checkpoint freezes the COW file of the disk.  At its first write after it, the Mac gets
   a new one that is based on it. */
struct Layer
{
	std::shared_ptr<CowFile> file;
	size_t checkpoint; // it was made after this one, counted from 1
};

struct Disk
{
	std::string path;		   // as it was given
	std::vector<Layer> layers; // the first is on the image, the Mac writes to the last
	bool isLocked = false;	   // whatever the permissions of the file
	bool isWriteErrorNoted = false;

	/* This one decides about the image.  The others are always discarded. */
	CowFile &onImage() const { return *layers.front().file; }
	CowFile &current() const { return *layers.back().file; }
};

static std::array<std::unique_ptr<Disk>, NumDrives> s_disks;

/* The latest one, or 0.  From the first on, nothing that the Mac writes goes to the images. */
static size_t s_checkpoint = 0;
/* For the disks that are inserted */
static CowMode s_mode = CowMode::Flush;
/* Ejected disks that must keep their changes, by path: those in discard mode, as a
   restart ejects them too, and all of them after a checkpoint.  They stay open: the
   processes that keep the checkpoints have the lock on the image, so it couldn't be
   opened again. */
static std::map<std::string, std::unique_ptr<Disk>> s_ejectedWithChanges;

/* For s_disks and s_ejectedWithChanges: the thread of --time-limit flushes them too */
static std::mutex s_disksMutex;
/* That thread wants them now: a Mac that writes without pause must let it have them */
static std::atomic<bool> s_isEnding = false;

/* ── Problems ─────────────────────────────────────────── */

static std::string s_problems;
static std::function<bool(const std::string &)> s_discardQuestion;

static void NoteProblem(const std::string &problem)
{
	fprintf(stderr, "Error: %s\n", problem.c_str());
	if (!s_problems.empty()) s_problems += "\n\n";
	s_problems += problem;
}

/* The same one is shown once in a run, not at each disk */
static bool IsFirstTime(const std::string &message)
{
	static std::set<std::string> s_shown;
	return s_shown.insert(message).second;
}

static void NoteProblemOnce(const std::string &problem)
{
	if (IsFirstTime(problem)) NoteProblem(problem);
}

std::string TakeDiskProblems()
{
	return std::exchange(s_problems, {});
}

void SetDiscardQuestion(std::function<bool(const std::string &question)> ask)
{
	s_discardQuestion = std::move(ask);
}

static std::string QuotedName(const std::string &path)
{
	return '"' + std::filesystem::path(path).filename().string() + '"';
}

static std::string FullPath(const std::string &path)
{
	std::error_code ec;
	const auto full = std::filesystem::weakly_canonical(path, ec);
	return ec ? path : full.string();
}

static std::filesystem::path CowFolder()
{
	return std::filesystem::path(UserDataDir()) / "cow";
}

/* ── Checkpoints ──────────────────────────────────────── */

/* The ones in the drives, and the ejected ones that are still open */
static std::vector<Disk *> OpenDisks()
{
	std::vector<Disk *> disks;
	for (const auto &disk : s_disks)
		if (disk) disks.push_back(disk.get());
	for (const auto &[path, disk] : s_ejectedWithChanges)
		disks.push_back(disk.get());
	return disks;
}

/* The file that the Mac may write to.  Only made when it is needed: tests go back to a
   checkpoint again and again, and don't change every disk. */
static storage::CowResult<CowFile *> FileToWrite(Disk &disk)
{
	const Layer &last = disk.layers.back();
	/* The first one is not for what comes after a checkpoint, even if the disk was
	   inserted after it: its changes go to the image */
	const bool isFrozen =
		last.checkpoint < s_checkpoint || (s_checkpoint > 0 && disk.layers.size() == 1);
	if (isFrozen)
	{
		auto file = CowFile::openOn(last.file, CowFolder());
		if (!file) return std::unexpected(file.error());
		disk.layers.push_back({std::move(*file), s_checkpoint});
	}
	return &disk.current();
}

void PrepareDisksForCheckpoint()
{
	const std::lock_guard lock(s_disksMutex);
	/* Its thread wouldn't exist in the new process */
	for (const Disk *disk : OpenDisks())
		disk->onImage().finishChecksum();
}

void SetDiskCheckpoint(size_t checkpoint)
{
	const std::lock_guard lock(s_disksMutex);
	s_checkpoint = checkpoint;
}

void DropDisksAfterCheckpoint(size_t checkpoint)
{
	const std::lock_guard lock(s_disksMutex);
	const auto isAfter = [checkpoint](const Disk *disk)
	{ return !disk->layers.empty() && disk->layers.back().checkpoint >= checkpoint; };
	for (Disk *disk : OpenDisks())
		for (; isAfter(disk); disk->layers.pop_back())
			(void)disk->current().discard(); // if it stays, the next mount deletes it
	/* Those that were inserted after it */
	for (auto &disk : s_disks)
		if (disk && disk->layers.empty()) disk.reset();
	std::erase_if(s_ejectedWithChanges,
				  [](const auto &ejected) { return ejected.second->layers.empty(); });
	s_checkpoint = checkpoint - 1;
}

/* ── For the disk driver ──────────────────────────────── */

/* When the data folder is full, the Mac only sees a write error: tell the user, once */
static void NoteWriteError(Disk &disk, const std::string &reason)
{
	if (!std::exchange(disk.isWriteErrorNoted, true))
		NoteProblem("What the Mac writes to " + QuotedName(disk.path) + " can't be kept" + reason +
					".");
}

/* Returns how much was written */
static size_t Write(Disk &disk, uint64_t offset, std::span<const uint8_t> data)
{
	const auto file = FileToWrite(disk);
	if (!file)
	{
		NoteWriteError(disk, ". " + file.error().message);
		return 0;
	}
	const auto [done, error] = (*file)->write(offset, data);
	const bool isHostError = error && error != std::errc::invalid_argument; // past the end
	if (isHostError)
		NoteWriteError(disk, " in '" + (*file)->path().string() + "': " + error.message());
	return done;
}

tMacErr vSonyTransfer(bool isWrite, uint8_t *buffer, DriveIndex driveNo, uint32_t sonyStart,
					  uint32_t sonyCount, uint32_t *sonyActCount)
{
	/*
		OSGLUxxx common:
		return 0 if it succeeds, nonzero (a
		Macintosh style error code, but -1
		will do) on failure.
	*/
	uint32_t done = 0;
	if (nullptr != sonyActCount) *sonyActCount = 0;
	if (s_isEnding) return tMacErr::miscErr;
	const std::lock_guard lock(s_disksMutex);
	if (Disk *disk = s_disks[driveNo].get(); disk != nullptr)
	{
		const std::span data(buffer, sonyCount);
		done = static_cast<uint32_t>(isWrite ? Write(*disk, sonyStart, data)
											 : disk->current().read(sonyStart, data).done);
	}
	if (nullptr != sonyActCount) *sonyActCount = done;
	return done == sonyCount && s_disks[driveNo] ? tMacErr::noErr : tMacErr::miscErr;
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
	const std::lock_guard lock(s_disksMutex);
	if (!s_disks[driveNo]) return tMacErr::miscErr;
	*sonyCount = static_cast<uint32_t>(s_disks[driveNo]->onImage().size());
	return tMacErr::noErr;
}

static bool IsDiscarding(const Disk &disk)
{
	return disk.onImage().mode() == CowMode::Discard;
}

/* Writes the changes to the image, or discards them.  If writing fails they stay in the
   COW file, and the next mount tries again. */
static storage::CowResult<void> End(Disk &disk)
{
	/* The files after the first are never kept: if one stays, the next mount deletes it */
	for (; disk.layers.size() > 1; disk.layers.pop_back())
		(void)disk.current().discard();
	return IsDiscarding(disk) ? disk.onImage().discard()
							  : disk.onImage().flush(storage::UpdateDiskCopyChecksums);
}

static void Close(Disk &disk)
{
	const bool isDiscarding = IsDiscarding(disk);
	const auto ended = End(disk);
	if (ended) return;
	const std::string message = ended.error().message + ".";
	NoteProblem(isDiscarding ? message : QuotedName(disk.path) + " was not updated. " + message);
}

static void DeleteDisk(Disk &disk)
{
	const bool isImageKept = IsDiscarding(disk);
	/* This closes the image too: Windows can't delete an open file */
	if (const auto discarded = disk.onImage().discard(); !discarded)
		NoteProblem(discarded.error().message + ".");
	if (isImageKept) return;
	std::error_code ec;
	std::filesystem::remove(disk.path, ec);
}

/* Closes disk image number driveNo */
static tMacErr vSonyEject0(DriveIndex driveNo, bool deleteit)
{
	DiskEjectedNotify(driveNo);

	const std::lock_guard lock(s_disksMutex);
	auto disk = std::exchange(s_disks[driveNo], nullptr);
	if (!disk) return tMacErr::noErr;
	if (deleteit && s_checkpoint == 0)
		DeleteDisk(*disk);
	else if (s_checkpoint > 0 || (IsDiscarding(*disk) && !disk->isLocked))
	{
		std::string key = FullPath(disk->path); // before the move
		s_ejectedWithChanges[std::move(key)] = std::move(disk);
	}
	else
		Close(*disk);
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
	if (!s_disks[driveNo]) return tMacErr::miscErr;

	/* extract last path component */
	const std::string &path = s_disks[driveNo]->path;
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
	uint32_t tick;
};

static std::vector<EjectedDisk> s_ejectedDisks; /* the latest run of ejects */

/* Ejects further apart than this are not part of the same shutdown. */
static constexpr uint32_t kEjectRunTicks = 5 * 60;
static constexpr uint32_t kMaxFloppySize = 1500 * 1024; /* 1.44 MB, plus header and tags */

void NoteGuestEject(DriveIndex driveNo)
{
	if (!s_disks[driveNo]) return;

	if (!s_ejectedDisks.empty() && g_onTrueTime - s_ejectedDisks.back().tick > kEjectRunTicks)
		s_ejectedDisks.clear();

	uint32_t size = 0;
	(void)vSonyGetSize(driveNo, &size);
	s_ejectedDisks.push_back(
		{driveNo, s_disks[driveNo]->path, size <= kMaxFloppySize, g_onTrueTime});
}

/*
	Called when the machine resets.  Does nothing if there is a disk to start
	from.  With floppies only, they go back in too: there is nobody to do it.
*/
void PutBackEjectedDisks()
{
	auto disks = std::exchange(s_ejectedDisks, {});
	if (AnyDiskInserted()) return;

	/* Same order as before: the guest starts from the first drive */
	std::ranges::sort(disks, {}, &EjectedDisk::driveNo);
	const bool floppiesOnly = std::ranges::all_of(disks, &EjectedDisk::isFloppy);
	for (auto &disk : disks)
	{
		if (floppiesOnly || !disk.isFloppy) (void)Sony_Insert1(disk.path.c_str(), false);
	}
}

/* ── The end ──────────────────────────────────────────── */

static void TakeAllDisks(std::vector<std::unique_ptr<Disk>> &disks)
{
	for (auto &disk : s_disks)
		if (disk) disks.push_back(std::move(disk));
	for (auto &[path, disk] : s_ejectedWithChanges)
		disks.push_back(std::move(disk));
	s_ejectedWithChanges.clear();
}

/* Every way out comes here: UnInitDrives(), and std::exit() from anywhere */
static void FlushAllDisks()
{
	const std::lock_guard lock(s_disksMutex);
	std::vector<std::unique_ptr<Disk>> disks;
	TakeAllDisks(disks);
	for (const auto &disk : disks)
		Close(*disk);
}

void FlushDisksOfBlockedProgram()
{
	using namespace std::chrono_literals;
	/* Not for ever: it may be the disks that are blocked.  What isn't flushed is still in
	   the COW files. */
	const auto end = std::chrono::steady_clock::now() + 10s;
	s_isEnding = true;
	while (!s_disksMutex.try_lock())
	{
		if (std::chrono::steady_clock::now() > end) return;
		std::this_thread::sleep_for(10ms);
	}
	const std::lock_guard lock(s_disksMutex, std::adopt_lock);
	std::vector<std::unique_ptr<Disk>> disks;
	TakeAllDisks(disks);
	s_isEnding = false; // there are no disks any more
	/* Without a message: printing it may block too, and the next mount will tell */
	for (const auto &disk : disks)
		(void)End(*disk);
}

void InitDrives()
{
	static const bool s_isRegistered = std::atexit(FlushAllDisks) == 0;
	(void)s_isRegistered;
}

void UnInitDrives()
{
	for (DriveIndex i = 0; i < NumDrives; ++i)
		if (vSonyIsInserted(i)) DiskEjectedNotify(i);
	FlushAllDisks();
}

/* ── Flush or discard ─────────────────────────────────── */

void SetDiscardDisks(bool discard)
{
	s_mode = discard ? CowMode::Discard : CowMode::Flush;
}

std::vector<MountedDisk> MountedDisks()
{
	std::vector<MountedDisk> disks;
	for (DriveIndex i = 0; i < NumDrives; ++i)
		if (const Disk *disk = s_disks[i].get())
			disks.push_back({i, std::filesystem::path(disk->path).filename().string(),
							 !IsDiscarding(*disk), disk->isLocked});
	return disks;
}

std::string SetKeepsChanges(DriveIndex driveNo, bool keep)
{
	const std::lock_guard lock(s_disksMutex);
	Disk *disk = driveNo < NumDrives ? s_disks[driveNo].get() : nullptr;
	if (disk == nullptr) return "There is no disk in that drive.";
	const std::string name = QuotedName(disk->path);
	if (disk->isLocked) return name + " is always locked, so the Mac can't change it.";
	if (keep == !IsDiscarding(*disk)) return {};
	/* The processes that keep the checkpoints have the same COW file and locks */
	if (s_checkpoint > 0) return "This can't be changed any more after a checkpoint.";
	if (keep && IsShippedDisk(disk->path))
		return "The changes to " + name +
			   " can't be kept: this disk comes with maxivmac, and is used directly. Without "
			   "--discard-disks, you get your own copy of it.";
	const auto changed = disk->onImage().setMode(keep ? CowMode::Flush : CowMode::Discard);
	if (changed) return {};
	return "The changes to " + name + " can't be " + (keep ? "kept" : "discarded") + ". " +
		   changed.error().message + ".";
}

/* ── Opening ──────────────────────────────────────────── */

bool IsDiskMounted(const std::string &path)
{
	return std::ranges::any_of(s_disks,
							   [&](const auto &disk) { return disk && disk->path == path; });
}

static bool Insert(std::unique_ptr<Disk> disk)
{
	DriveIndex driveNo;
	if (!FirstFreeDisk(&driveNo)) return false; // Sony_Insert1() has checked
	const bool isLocked = disk->isLocked || disk->onImage().isReadOnly();
	{
		const std::lock_guard lock(s_disksMutex);
		s_disks[driveNo] = std::move(disk);
	}
	DiskInsertNotify(driveNo, isLocked);
	return true;
}

/* Why the path can't be a disk image, or an empty string */
static std::string WhyNotAFile(const std::string &path)
{
	std::error_code ec;
	const auto status = std::filesystem::status(path, ec);
	if (std::filesystem::is_regular_file(status)) return {};
	if (std::filesystem::is_directory(status))
		ec = std::make_error_code(std::errc::is_a_directory);
	else if (status.type() == std::filesystem::file_type::not_found)
		ec = std::make_error_code(std::errc::no_such_file_or_directory);
	return ec ? ec.message() : "it isn't a file";
}

/* Problems that don't prevent the use of this disk */
static void NoteWarnings(const std::string &path, const CowFile &file)
{
	if (!file.isImageLocked())
		fprintf(stderr, "Warning: cannot lock disk image '%s'\n", path.c_str());
	/* In discard mode nobody needs that file after a crash */
	if (!file.isLocked() && file.mode() == CowMode::Flush)
		NoteProblemOnce("The folder '" + CowFolder().string() +
						"' is on a disk without locks. After a crash, a disk image can only be "
						"used again if you delete its file of changes there, and lose them.");
}

/* Changes whose image is missing.  Whatever the answer, this disk can be used. */
static void OfferToDiscardMissing(const std::string &path, const CowError &left)
{
	const std::string message = left.message + ".";
	if (!IsFirstTime(message)) return;
	fprintf(stderr, "Error: %s\n", message.c_str());
	if (!s_discardQuestion(message + "\n\nDiscard deletes these changes, which can't be brought "
									 "back.\n\nCancel keeps them, and you will be asked again "
									 "next time. Choose it if that disk may come back, for "
									 "example with a drive that isn't connected now."))
		return;
	const auto discarded = CowFile::discardLeftover(path, left.leftover);
	/* Not allowed: the disk came back meanwhile */
	if (!discarded && discarded.error().kind != CowError::Kind::NotAllowed)
		NoteProblem(discarded.error().message + ".");
}

/* What recover() found and didn't touch */
static void ReportLeftAlone(const std::string &path, const CowError &left)
{
	if (left.kind == CowError::Kind::OtherFile)
	{
		const std::string warning = QuotedName(path) + " is used as it is now. " + left.message +
									". They are kept there, and not added to this disk.";
		if (IsFirstTime(warning)) fprintf(stderr, "Warning: %s\n", warning.c_str());
	}
	else if (left.kind == CowError::Kind::OriginalMissing && s_discardQuestion)
		OfferToDiscardMissing(path, left);
	else
		NoteProblemOnce(left.message + ".");
}

static std::expected<std::unique_ptr<CowFile>, CowError> Open(const std::string &path, CowMode mode)
{
	using enum CowFile::IfOtherFile;
	if (UserDataDir().empty())
		return std::unexpected(CowError{CowError::Kind::Failed,
										"There is no user data folder, where its changes would go",
										{}});
	/* Scripts run on fresh copies of a disk.  One that was killed must not stop the next,
	   and there is nobody to ask. */
	const auto recovery =
		CowFile::recover(path, CowFolder(), s_discardQuestion ? Refuse : LeaveAlone,
						 storage::UpdateDiskCopyChecksums);
	if (!recovery) return std::unexpected(recovery.error());
	for (const CowError &left : recovery->leftAlone)
		ReportLeftAlone(path, left);
	if (recovery->flushed > 0)
		fprintf(stderr, "%s: added the changes of the last run, which was interrupted\n",
				path.c_str());
	auto file = CowFile::open(path, CowFolder(), mode, recovery->leftAlone);
	if (file) NoteWarnings(path, **file);
	return file;
}

static std::string Explain(const std::string &path, const CowError &error)
{
	if (error.kind == CowError::Kind::InUse)
		return QuotedName(path) +
			   " is already in use. Another program, perhaps another maxivmac window, has "
			   "this disk open. Close it there, then try again.";
	return QuotedName(path) + " can't be opened. " + error.message + ".";
}

/* What the user is asked about changes that can't be added to the disk */
static std::string DiscardQuestion(const CowError &error)
{
	const std::string cancel = "\n\nCancel keeps both files, and doesn't open the disk.";
	if (error.kind == CowError::Kind::OriginalChanged)
		return "What the emulated Mac wrote in its last session can't be added any more.\n\n"
			   "Discard uses the disk as it is now, and loses that session." +
			   cancel;
	return "Discard deletes these changes, which can't be brought back, and uses the disk as it "
		   "is now." +
		   cancel;
}

/* After a refusal.  True if the user discarded what was in the way: then try again. */
static bool OfferToDiscard(const std::string &path, const CowError &error)
{
	std::string reason = Explain(path, error);
	if (error.leftover.empty())
	{
		if (error.kind == CowError::Kind::Damaged)
			reason += " To use the disk without these changes, delete that file.";
		NoteProblem(reason);
		return false;
	}
	if (!s_discardQuestion)
	{
		NoteProblem(reason + " To use the disk as it is now, and lose these changes, delete '" +
					error.leftover.string() + "'.");
		return false;
	}
	fprintf(stderr, "Error: %s\n", reason.c_str());
	if (!s_discardQuestion(reason + "\n\n" + DiscardQuestion(error))) return false;
	const auto discarded = CowFile::discardLeftover(path, error.leftover);
	/* Not allowed: they can be used after all, as something came back meanwhile */
	if (discarded || discarded.error().kind == CowError::Kind::NotAllowed) return true;
	NoteProblem(Explain(path, discarded.error()));
	return false;
}

bool Sony_Insert1(const char *drivepath, bool silentfail)
{
	const std::string path = drivepath;
	if (const std::string reason = WhyNotAFile(path); !reason.empty())
	{
		if (!silentfail)
			NoteProblem("The disk image '" + path + "' can't be opened: " + reason + ".");
		return false;
	}
	if (!FirstFreeDisk(nullptr))
	{
		NoteProblem(QuotedName(path) + " can't be inserted: all " + std::to_string(NumDrives) +
					" drives have a disk. Eject one, then try again.");
		return false;
	}
	if (auto ejected = s_ejectedWithChanges.extract(FullPath(path)); !ejected.empty())
		return Insert(std::move(ejected.mapped()));
	/* In discard mode several emulators can use it, and it can't change */
	const bool isLocked = IsToolDisk(path);
	for (;;)
	{
		auto file = Open(path, isLocked ? CowMode::Discard : s_mode);
		if (file)
		{
			auto disk = std::make_unique<Disk>(Disk{path, {}, isLocked});
			disk->layers.push_back({std::move(*file), s_checkpoint});
			return Insert(std::move(disk));
		}
		if (!OfferToDiscard(path, file.error())) return false;
	}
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
		NoteProblem(std::string("The disk image '") + drivepath + "' can't be created: " + reason +
					".");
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
