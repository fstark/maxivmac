/*
	disk_image.h — the disk images that the emulated Mac uses, however it reaches them:
	through a drive of its disk driver (disk_io.h), for instance.

	Every image goes through a COW file (storage/cow_file.h): it is written when it is
	closed or when the program ends, never in between.  In discard mode it isn't written
	at all.  See docs/features/COW.md.
*/
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "storage/cow_file.h"
#include "storage/host_file.h"

struct MovedDisks;

class DiskImage
{
public:
	// The changes that a crash left for it are added first.  After a problem, which the
	// user is told, nullptr.
	static std::shared_ptr<DiskImage> open(const std::string &path);

	// For the Mac, that ejects it.  What it wrote goes to the image.  In discard mode the
	// changes are kept for the next open(), as a restart ejects the disks too.
	void close();
	void closeAndDelete();

	// How much was done: less than asked after an error, which is noted for the user if
	// it is a write.  Nothing once the disk is closed, or while the program ends.
	size_t read(uint64_t offset, std::span<uint8_t> buffer) const;
	size_t write(uint64_t offset, std::span<const uint8_t> data);

	// False too once all the disks were flushed, or if it is from after a checkpoint
	// that the Mac went back to
	bool isOpen() const;
	const std::string &path() const { return path_; } // as it was given
	uint64_t size() const { return size_; }
	bool isLocked() const { return isLocked_; } // the Tool Disk, whatever the file allows
	bool isReadOnly() const;					// the Mac can't write to it
	bool keepsChanges() const;					// false in discard mode
	// For everything written since it was opened.  Returns why it can't be done, for the
	// user, or an empty string.
	std::string setKeepsChanges(bool keep);

	DiskImage(const DiskImage &) = delete;
	DiskImage &operator=(const DiskImage &) = delete;

private:
	/* A checkpoint freezes the COW file of the disk.  At its first write after it, the Mac
	   gets a new one that is based on it. */
	struct Layer
	{
		std::shared_ptr<storage::CowFile> file;
		size_t checkpoint; // it was made after this one, counted from 1
	};

	DiskImage(std::string path, std::unique_ptr<storage::CowFile> file, bool isLocked);

	/* This one decides about the image.  The others are always discarded. */
	storage::CowFile &onImage() const { return *layers_.front().file; }
	storage::CowFile &current() const { return *layers_.back().file; }
	bool isDiscarding() const { return onImage().mode() == storage::CowMode::Discard; }
	storage::CowResult<storage::CowFile *> fileToWrite();
	void noteWriteError(const std::string &reason);
	storage::CowResult<void> end();
	void endWithMessage();

	std::string path_;
	uint64_t size_;
	bool isLocked_;
	bool isEjected_ = false;	// closed for the Mac, but open here
	std::vector<Layer> layers_; // the first is on the image, the Mac writes to the last
	bool isWriteErrorNoted_ = false;

	friend void FlushAllDisks();
	friend void FlushDisksOfBlockedProgram();
	friend void PrepareDisksForCheckpoint();
	friend void DropDisksAfterCheckpoint(size_t checkpoint);
	friend bool IsDiskMounted(const std::string &path);
	friend MovedDisks MoveDisksToCopy(const std::string &from, const std::string &to);
};

// Why the path can't be a disk image, or an empty string
std::string WhyNotADiskFile(const std::string &path);
// False if the path can't be a disk image: the user is told why, unless there is no such
// file and that is fine.
bool IsDiskFile(const std::string &path, bool silentIfMissing);
bool IsDiskMounted(const std::string &path);

// "to" is a copy of the folder "from", whose disks come with maxivmac and never change.
// What the Mac wrote to them, and what it will write, goes to those of the copy, and keeps
// going there after a restart.
struct MovedDisks
{
	std::string problem; // for the user, or empty
	bool isAnyMoved = false;
};
MovedDisks MoveDisksToCopy(const std::string &from, const std::string &to);

// After a crash, or while a Mac is on.  Another folder with this name would get in their way.
bool AreChangesLeftFor(const std::string &folder);

// Before the file of a disk is copied or moved: adds what a crash left for it.  Nobody
// can write to it while the result is open.  The error is a sentence for the user.
std::expected<storage::HostFile, std::string> SettleDisk(const std::string &path);

// Every way out calls it.  The disks can't be used after it.
void FlushAllDisks();
// For another thread, when the main one is blocked and the program is about to end
// without std::exit().
void FlushDisksOfBlockedProgram();

// Checkpoints are processes (debugger/checkpoint.h), and are counted from 1 here.  What
// the guest wrote before the first goes to the images at the end, what it writes after is
// lost.  A process that only keeps a checkpoint must end without flushing.
// Before the process forks:
void PrepareDisksForCheckpoint();
// In the process that runs on from a checkpoint, the first time or when going back to it.
void SetDiskCheckpoint(size_t checkpoint);
// In the process that runs, before going back to a checkpoint: deletes what was written
// since, and closes the disks opened since.
void DropDisksAfterCheckpoint(size_t checkpoint);

// Every disk opened from now on is in discard mode: what the Mac writes to it is lost
// when this Mac is closed, and its image never changes.
void SetDiscardDisks(bool discard);
// The same for one disk, before it is opened, until setKeepsChanges(true)
void SetDiscardDisk(const std::string &path);

// Why disk images could not be opened or made since the last call, for the user.
// Empty if there was no problem.
std::string TakeDiskProblems();
void NoteDiskProblem(const std::string &problem);

// How to ask whether to discard changes that were left behind and can't be added to
// their disk, or whose disk is missing.  True to discard them.  Without it, there is only
// a message, and a fresh copy of a disk is used as it is.
void SetDiscardQuestion(std::function<bool(const std::string &question)> ask);
