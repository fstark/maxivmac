/*
	disk_image.cpp — the disk images that the emulated Mac uses, each through a COW file.
*/

#include "platform/common/disk_image.h"
#include "config/mac_file.h"
#include "storage/disk_copy.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <mutex>
#include <set>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

using storage::CowError;
using storage::CowFile;
using storage::CowMode;

/* All the open ones.  An ejected disk that must keep its changes stays here: those in
   discard mode, as a restart ejects them too, and all of them after a checkpoint, when
   the processes that keep the checkpoints have the lock on the image, so it couldn't be
   opened again. */
static std::vector<std::shared_ptr<DiskImage>> s_images;

/* The latest one, or 0.  From the first on, nothing that the Mac writes goes to the images. */
static size_t s_checkpoint = 0;
/* For the disks that are opened */
static CowMode s_mode = CowMode::Flush;
/* Full paths: "keepChanges": false in the .mac file */
static std::set<std::string> s_disksToDiscard;
/* The same, for those of a template that the user chose to keep, whatever s_mode is */
static std::set<std::string> s_disksToKeep;

/* For s_images and the layers of each: the thread of --time-limit flushes them too */
static std::mutex s_imagesMutex;
/* That thread wants them now: a Mac that writes without pause must let it have them */
static std::atomic<bool> s_isEnding = false;

/* ── Problems ─────────────────────────────────────────── */

static std::string s_problems;
static std::function<bool(const std::string &)> s_discardQuestion;

void NoteDiskProblem(const std::string &problem)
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
	if (IsFirstTime(problem)) NoteDiskProblem(problem);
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

/* The file that the Mac may write to.  Only made when it is needed: tests go back to a
   checkpoint again and again, and don't change every disk. */
storage::CowResult<CowFile *> DiskImage::fileToWrite()
{
	const Layer &last = layers_.back();
	/* The first one is not for what comes after a checkpoint, even if the disk was
	   opened after it: its changes go to the image */
	const bool isFrozen =
		last.checkpoint < s_checkpoint || (s_checkpoint > 0 && layers_.size() == 1);
	if (isFrozen)
	{
		auto file = CowFile::openOn(last.file, CowFolder());
		if (!file) return std::unexpected(file.error());
		layers_.push_back({std::move(*file), s_checkpoint});
	}
	return &current();
}

void PrepareDisksForCheckpoint()
{
	const std::lock_guard lock(s_imagesMutex);
	/* Its thread wouldn't exist in the new process */
	for (const auto &image : s_images)
		image->onImage().finishChecksum();
}

void SetDiskCheckpoint(size_t checkpoint)
{
	const std::lock_guard lock(s_imagesMutex);
	s_checkpoint = checkpoint;
}

void DropDisksAfterCheckpoint(size_t checkpoint)
{
	const std::lock_guard lock(s_imagesMutex);
	for (const auto &image : s_images)
	{
		auto &layers = image->layers_;
		for (; !layers.empty() && layers.back().checkpoint >= checkpoint; layers.pop_back())
			(void)image->current().discard(); // if it stays, the next mount deletes it
	}
	/* Those that were opened after it */
	std::erase_if(s_images, [](const auto &image) { return image->layers_.empty(); });
	s_checkpoint = checkpoint - 1;
}

/* ── For the Mac ──────────────────────────────────────── */

bool DiskImage::isOpen() const
{
	const std::lock_guard lock(s_imagesMutex);
	return !layers_.empty();
}

bool DiskImage::isReadOnly() const
{
	const std::lock_guard lock(s_imagesMutex);
	return isLocked_ || layers_.empty() || onImage().isReadOnly();
}

/* When the data folder is full, the Mac only sees a write error: tell the user, once */
void DiskImage::noteWriteError(const std::string &reason)
{
	if (!std::exchange(isWriteErrorNoted_, true))
		NoteDiskProblem("What the Mac writes to " + QuotedName(path_) + " can't be kept" + reason +
						".");
}

size_t DiskImage::read(uint64_t offset, std::span<uint8_t> buffer) const
{
	if (s_isEnding) return 0;
	const std::lock_guard lock(s_imagesMutex);
	return layers_.empty() ? 0 : current().read(offset, buffer).done;
}

size_t DiskImage::write(uint64_t offset, std::span<const uint8_t> data)
{
	if (s_isEnding) return 0;
	const std::lock_guard lock(s_imagesMutex);
	if (layers_.empty()) return 0;
	const auto file = fileToWrite();
	if (!file)
	{
		noteWriteError(". " + file.error().message);
		return 0;
	}
	const auto [done, error] = (*file)->write(offset, data);
	const bool isHostError = error && error != std::errc::invalid_argument; // past the end
	if (isHostError) noteWriteError(" in '" + (*file)->path().string() + "': " + error.message());
	return done;
}

/* ── Closing ──────────────────────────────────────────── */

/* Writes the changes to the image, or discards them.  If writing fails they stay in the
   COW file, and the next mount tries again. */
storage::CowResult<void> DiskImage::end()
{
	/* The files after the first are never kept: if one stays, the next mount deletes it */
	for (; layers_.size() > 1; layers_.pop_back())
		(void)current().discard();
	const auto file = std::exchange(layers_, {}).front().file;
	return file->mode() == CowMode::Discard ? file->discard()
											: file->flush(storage::UpdateDiskCopyChecksums);
}

void DiskImage::endWithMessage()
{
	const bool wasDiscarding = isDiscarding();
	const auto ended = end();
	if (ended) return;
	const std::string message = ended.error().message + ".";
	NoteDiskProblem(wasDiscarding ? message : QuotedName(path_) + " was not updated. " + message);
}

void DiskImage::close()
{
	const std::lock_guard lock(s_imagesMutex);
	if (layers_.empty()) return;
	if (s_checkpoint > 0 || (isDiscarding() && !isLocked_))
	{
		isEjected_ = true;
		return;
	}
	endWithMessage();
	std::erase_if(s_images, [this](const auto &image) { return image.get() == this; });
}

void DiskImage::closeAndDelete()
{
	if (std::unique_lock lock(s_imagesMutex); s_checkpoint == 0 && !layers_.empty())
	{
		const bool isImageKept = isDiscarding();
		/* This closes the image too: Windows can't delete an open file */
		if (const auto discarded = std::exchange(layers_, {}).front().file->discard(); !discarded)
			NoteDiskProblem(discarded.error().message + ".");
		std::erase_if(s_images, [this](const auto &image) { return image.get() == this; });
		if (isImageKept) return;
		std::error_code ec;
		std::filesystem::remove(path_, ec);
		return;
	}
	close();
}

void FlushAllDisks()
{
	const std::lock_guard lock(s_imagesMutex);
	for (const auto &image : std::exchange(s_images, {}))
		image->endWithMessage();
}

void FlushDisksOfBlockedProgram()
{
	using namespace std::chrono_literals;
	/* Not for ever: it may be the disks that are blocked.  What isn't flushed is still in
	   the COW files. */
	const auto end = std::chrono::steady_clock::now() + 10s;
	s_isEnding = true;
	while (!s_imagesMutex.try_lock())
	{
		if (std::chrono::steady_clock::now() > end) return;
		std::this_thread::sleep_for(10ms);
	}
	const std::lock_guard lock(s_imagesMutex, std::adopt_lock);
	const auto images = std::exchange(s_images, {});
	s_isEnding = false; // there are no disks any more
	/* Without a message: printing it may block too, and the next mount will tell */
	for (const auto &image : images)
		(void)image->end();
}

/* ── Flush or discard ─────────────────────────────────── */

void SetDiscardDisks(bool discard)
{
	s_mode = discard ? CowMode::Discard : CowMode::Flush;
}

void SetDiscardDisk(const std::string &path)
{
	s_disksToDiscard.insert(FullPath(path));
}

bool DiskImage::keepsChanges() const
{
	const std::lock_guard lock(s_imagesMutex);
	return !layers_.empty() && !isDiscarding();
}

std::string DiskImage::setKeepsChanges(bool keep)
{
	const std::lock_guard lock(s_imagesMutex);
	const std::string name = QuotedName(path_);
	if (layers_.empty()) return name + " is closed.";
	if (isLocked_) return name + " is always locked, so the Mac can't change it.";
	if (keep == !isDiscarding()) return {};
	/* The processes that keep the checkpoints have the same COW file and locks */
	if (s_checkpoint > 0) return "This can't be changed any more after a checkpoint.";
	if (keep && IsShippedDisk(path_))
		return "The changes to " + name +
			   " can't be kept: this disk comes with maxivmac, which never changes it. Use a "
			   "copy of it instead.";
	const auto changed = onImage().setMode(keep ? CowMode::Flush : CowMode::Discard);
	if (changed && keep) s_disksToDiscard.erase(FullPath(path_));
	if (changed) return {};
	return "The changes to " + name + " can't be " + (keep ? "kept" : "discarded") + ". " +
		   changed.error().message + ".";
}

/* ── Keeping a template ───────────────────────────────── */

/* The folder that MoveDisksToCopy() left, and the one that replaces it.  The Mac may still ask
   for a disk by its old name, when it restarts. */
static std::string s_leftFolder, s_newFolder;

static std::string PathNow(const std::string &path)
{
	if (s_leftFolder.empty()) return path;
	namespace fs = std::filesystem;
	const auto inside = [&path](const std::string &folder)
	{
		const fs::path relative = fs::path(path).lexically_relative(folder);
		return relative.empty() || *relative.begin() == ".." ? fs::path{} : relative;
	};
	if (const fs::path relative = inside(s_leftFolder); !relative.empty())
		return (fs::path(s_newFolder) / relative).string();
	/* A disk that the template shared with others: the copy has its own */
	std::error_code ec;
	const fs::path shared = inside(TemplatesDir());
	const fs::path own = fs::path(s_newFolder) / shared;
	return !shared.empty() && fs::is_regular_file(own, ec) ? own.string() : path;
}

MovedDisks MoveDisksToCopy(const std::string &from, const std::string &to)
{
	const std::lock_guard lock(s_imagesMutex);
	/* The processes that keep the checkpoints have the same COW files */
	if (s_checkpoint > 0) return {"This can't be done any more after a checkpoint.", false};
	s_leftFolder = from;
	s_newFolder = to;
	bool isAnyMoved = false;
	for (const auto &image : s_images)
	{
		const std::string path = PathNow(image->path_);
		if (path == image->path_ || image->isLocked_) continue;
		if (const auto moved = image->onImage().moveToCopy(path); !moved)
		{
			if (!isAnyMoved) s_leftFolder.clear();
			return {"The changes to " + QuotedName(path) + " can't be kept. " +
						moved.error().message + ".",
					isAnyMoved};
		}
		image->path_ = path;
		s_disksToKeep.insert(FullPath(path));
		isAnyMoved = true;
	}
	return {{}, isAnyMoved};
}

/* ── Opening ──────────────────────────────────────────── */

bool IsDiskMounted(const std::string &path)
{
	const std::lock_guard lock(s_imagesMutex);
	return std::ranges::any_of(s_images, [&](const auto &image)
							   { return !image->isEjected_ && image->path_ == path; });
}

std::string WhyNotADiskFile(const std::string &path)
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

bool IsDiskFile(const std::string &path, bool silentIfMissing)
{
	const std::string reason = WhyNotADiskFile(path);
	if (reason.empty()) return true;
	if (!silentIfMissing)
		NoteDiskProblem("The disk image '" + path + "' can't be opened: " + reason + ".");
	return false;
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
		NoteDiskProblem(discarded.error().message + ".");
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

bool AreChangesLeftFor(const std::string &folder)
{
	return CowFile::areLeftFor(folder, CowFolder());
}

std::expected<storage::HostFile, std::string> SettleDisk(const std::string &path)
{
	using storage::HostFile;
	const auto recovery = CowFile::recover(path, CowFolder(), CowFile::IfOtherFile::Refuse,
										   storage::UpdateDiskCopyChecksums);
	if (!recovery) return std::unexpected(Explain(path, recovery.error()));
	auto image = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::Shared);
	if (image) return std::move(*image);
	if (storage::IsInUse(image.error()))
		return std::unexpected(Explain(path, {CowError::Kind::InUse, {}, {}}));
	return std::unexpected(QuotedName(path) + " can't be read: " + image.error().message() + ".");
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
		NoteDiskProblem(reason);
		return false;
	}
	if (!s_discardQuestion)
	{
		NoteDiskProblem(reason + " To use the disk as it is now, and lose these changes, delete '" +
						error.leftover.string() + "'.");
		return false;
	}
	fprintf(stderr, "Error: %s\n", reason.c_str());
	if (!s_discardQuestion(reason + "\n\n" + DiscardQuestion(error))) return false;
	const auto discarded = CowFile::discardLeftover(path, error.leftover);
	/* Not allowed: they can be used after all, as something came back meanwhile */
	if (discarded || discarded.error().kind == CowError::Kind::NotAllowed) return true;
	NoteDiskProblem(Explain(path, discarded.error()));
	return false;
}

DiskImage::DiskImage(std::string path, std::unique_ptr<CowFile> file, bool isLocked)
	: path_(std::move(path)), size_(file->size()), isLocked_(isLocked)
{
	layers_.push_back({std::move(file), s_checkpoint});
}

std::shared_ptr<DiskImage> DiskImage::open(const std::string &asked)
{
	const std::string path = PathNow(asked);
	if (!IsDiskFile(path, false)) return nullptr;
	{
		const std::lock_guard lock(s_imagesMutex);
		for (const auto &image : s_images)
			if (image->isEjected_ && FullPath(image->path_) == FullPath(path))
			{
				image->isEjected_ = false;
				return image;
			}
	}
	/* In discard mode several emulators can use it, and it can't change */
	const bool isLocked = IsToolDisk(path);
	const bool isDiscarding =
		isLocked || IsShippedDisk(path) || s_disksToDiscard.contains(FullPath(path));
	for (;;)
	{
		const CowMode mode = s_disksToKeep.contains(FullPath(path)) ? CowMode::Flush : s_mode;
		auto file = Open(path, isDiscarding ? CowMode::Discard : mode);
		if (file)
		{
			std::shared_ptr<DiskImage> image(new DiskImage(path, std::move(*file), isLocked));
			const std::lock_guard lock(s_imagesMutex);
			return s_images.emplace_back(std::move(image));
		}
		if (!OfferToDiscard(path, file.error())) return nullptr;
	}
}
