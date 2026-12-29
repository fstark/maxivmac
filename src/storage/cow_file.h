/* Copy-on-write disks: what is written to a disk goes to a file of its own,
   the COW file, and its image stays as it is until flush().

	   recover()  first: applies what a crash left behind for this image
	   open()     then read() and write() instead of using the image
	   flush()    or discard(), at the end

   Destroying a CowFile without either is what a crash does: the file stays, and
   recover() deals with it.  See docs/features/COW.md. */
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "storage/cow_header.h"
#include "storage/host_file.h"

namespace storage
{

struct CowError
{
	enum class Kind
	{
		Failed, // the host refused something, see code
		InUse,	// by another program
		Damaged,
		OriginalMissing,
		OriginalChanged, // the right file, but something else wrote to it
		OtherFile,		 // the changes are for another image, perhaps this one, moved
		Incomplete,		 // the same, and this image looks half-written by their flush
		NeedsRecovery,	 // changes are left from before: recover() first
		NotAllowed
	};
	Kind kind = Kind::Failed;
	std::string message; // for the user; names the files
	std::error_code code;
	// The changes in this COW file can't be applied to the image, or their own is
	// missing, so the user can be offered to discard them: discardLeftover()
	std::filesystem::path leftover{};
};

template <typename T> using CowResult = std::expected<T, CowError>;

class CowFile
{
public:
	// Starts with no changes.  The COW file goes in the folder, which is created
	// if needed.  "leftAlone" is what recover() returned: without it, changes left for
	// another file are in the way.
	static CowResult<std::unique_ptr<CowFile>> open(const std::filesystem::path &image,
													const std::filesystem::path &folder,
													CowMode mode,
													std::span<const CowError> leftAlone = {});
	// Based on another COW file, which is frozen: it can't be written any more, except
	// by its own flush(), once nothing is based on it.
	// In discard mode, because flushing would change the image under the others
	// that are based on it (COW.md, section 9).
	static CowResult<std::unique_ptr<CowFile>> openOn(std::shared_ptr<CowFile> original,
													  const std::filesystem::path &folder);
	// Goes on with an existing COW file, if what it is based on is still the same
	static CowResult<std::unique_ptr<CowFile>> reopen(const std::filesystem::path &path);

	// Called just before the changes go to the image, and again if a flush is done again.
	// It can still write to the disk, for what depends on all its contents.
	using BeforeFlush = std::function<std::error_code(CowFile &)>;

	struct Recovery
	{
		int flushed = 0;
		int deleted = 0;
		// Not for this image, as far as we can tell, but the user should know:
		// damaged files, changes whose image is gone, and those of IfOtherFile::LeaveAlone
		std::vector<CowError> leftAlone;
	};
	// What to do if this image is not the file that the changes were made for, but is at
	// its place or looks like it.  One that looks half-written is always refused.
	enum class IfOtherFile
	{
		Refuse,
		LeaveAlone // the image can be used as it is, and the changes are kept
	};
	// Flushes the changes left for this image, and deletes the discarded ones of
	// any image.  After an error, the image must not be used: it would lose them.
	static CowResult<Recovery> recover(const std::filesystem::path &image,
									   const std::filesystem::path &folder,
									   IfOtherFile ifOtherFile = IfOtherFile::Refuse,
									   const BeforeFlush &beforeFlush = {});

	// Is there a COW file with changes to keep, for an image that is or was in this folder?
	static bool areLeftFor(const std::filesystem::path &machine, const std::filesystem::path &folder);

	// What the user chose after an error with a "leftover", when mounting this image.
	// Refused if the changes can be applied after all, or if their own image is back.
	static CowResult<void> discardLeftover(const std::filesystem::path &image,
										   const std::filesystem::path &leftover);

	~CowFile();
	CowFile(const CowFile &) = delete;
	CowFile &operator=(const CowFile &) = delete;

	// An error comes with how much was done before it.  Disks don't grow: past
	// the end is an error too.
	struct Transfer
	{
		size_t done = 0;
		std::error_code error;
	};
	Transfer read(uint64_t offset, std::span<uint8_t> buffer) const;
	Transfer write(uint64_t offset, std::span<const uint8_t> data);

	uint64_t size() const { return header_.diskSize; }
	CowMode mode() const { return isReadOnly_ ? CowMode::Flush : header_.mode; }
	// For everything written since open(), not only from now on.  To Flush, it is
	// refused if the image is in use, can't be written or was changed.  After an error,
	// the mode is the same as before.
	CowResult<void> setMode(CowMode mode);
	// From an image that never changes, in discard mode, to an identical copy of it, in flush
	// mode: from now on the changes are for the copy.  After an error, nothing has changed.
	CowResult<void> moveToCopy(const std::filesystem::path &copy);
	// Flush mode, with an image that can't be written.  flush() has nothing to do.
	bool isReadOnly() const { return isReadOnly_; }
	const std::filesystem::path &path() const { return path_; }
	// False if the disk of the folder or of the image has no locks.  Without the first,
	// recover() refuses the image after a crash: the COW file may be in use.
	bool isLocked() const { return file_ && file_->isLocked(); }
	bool isImageLocked() const { return image_ && image_->isLocked(); }

	// Both end the use of this disk, and are refused while others are based on it.
	// After a failed flush, nothing is lost: it can be done again, here or by
	// recover().  It can't be discarded any more: the image may be half-written.
	CowResult<void> flush(const BeforeFlush &beforeFlush = {});
	CowResult<void> discard();

	// The checksum of the image is computed by a thread, from the first write on.
	// This waits for it.
	void finishChecksum();

private:
	explicit CowFile(HostFile file);

	static CowResult<std::unique_ptr<CowFile>> create(const std::filesystem::path &folder,
													  CowHeader header);
	static CowResult<std::unique_ptr<CowFile>> load(const std::filesystem::path &path,
													bool asOriginal);
	static CowResult<std::unique_ptr<CowFile>> lockLeftover(const std::filesystem::path &path);
	static CowResult<bool> flushLeftover(const std::filesystem::path &path,
										 const std::filesystem::path &image,
										 const BeforeFlush &beforeFlush);
	static std::optional<CowError> findOtherFile(const std::filesystem::path &path,
												 const std::filesystem::path &image);
	static bool isWorthKeeping(const std::filesystem::path &path);
	CowResult<void> loadTable();
	CowResult<void> attachImage(const std::filesystem::path &image, bool asOriginal);
	CowResult<void> attachCowFile();
	void attach(std::shared_ptr<CowFile> original);
	bool isSameFile() const;
	std::unexpected<CowError> refuseOtherFile() const;
	CowResult<void> checkImage() const;

	uint64_t pieceCount() const;
	uint64_t placeOffset(uint32_t place) const;
	size_t runLength(uint64_t offset, size_t wanted) const;
	std::error_code readRun(uint64_t offset, std::span<uint8_t> buffer) const;
	std::error_code readOriginal(uint64_t offset, std::span<uint8_t> buffer) const;
	std::error_code writePart(uint64_t offset, std::span<const uint8_t> data);
	std::error_code addPiece(uint64_t offset, std::span<const uint8_t> data);

	CowResult<void> startDiscarding();
	CowResult<void> startKeeping();
	std::error_code writeMode(CowMode mode);

	CowResult<void> checkEnd() const;
	std::error_code applyChanges();
	CowResult<void> finish();
	void release();

	void startChecksum();
	void stopChecksum();
	void computeChecksum();

	std::filesystem::path path_;
	std::optional<HostFile> file_; // none once flushed or discarded
	CowHeader header_;
	std::vector<uint32_t> table_; // for each piece: 0, or its place counted from 1
	uint32_t usedPlaces_ = 0;

	/* One of the two */
	std::optional<HostFile> image_;
	std::shared_ptr<CowFile> original_;

	bool canWriteImage_ = false;
	bool isReadOnly_ = false;
	bool isFrozen_ = false;
	int basedOnThis_ = 0;

	/* While it runs, only this thread writes the header */
	std::thread checksumThread_;
	std::atomic<bool> stopChecksum_ = false;
};

} // namespace storage
