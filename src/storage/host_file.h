/* A file on the host, for code that must survive being killed at any moment.

   Nothing is buffered here: when a write returns, the host has the data.
   Offsets are 64 bits everywhere, and positions are always given, so several
   threads can read one file. */
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <system_error>

namespace storage
{

// Which file it is, whatever its name.  A file that is renamed keeps it, a copy
// doesn't get it.
struct FileID
{
	std::array<uint8_t, 16> volume{}; // zeros where nothing lasting tells it
	uint64_t number = 0;			  // may be given again once the file is deleted;
									  // 0 where it doesn't last
	int64_t created = 0;			  // nanoseconds since 1970; 0 where it isn't known

	bool operator==(const FileID &) const = default;
	// Enough to recognise a file under another name.  One of the two isn't: files
	// copied together to a FAT disk have the same creation time.
	bool isUnique() const { return number != 0 && created != 0; }
};

class HostFile
{
public:
	enum class Access
	{
		ReadOnly,
		ReadWrite,
		CreateNew // read and write; fails if the file exists
	};

	// Held until the file is closed, or the program dies.  Unix locks stop only
	// the programs that check them.  Windows also stops the others: they can
	// read a locked file, but not change it.
	enum class Lock
	{
		None,
		Shared,	  // many can have it, nobody can have an exclusive one
		Exclusive // needs write access
	};

	// The error is IsInUse() when somebody else's lock is in the way, also for a
	// new file: before we lock it, another program can
	static std::expected<HostFile, std::error_code> open(const std::filesystem::path &path,
														 Access access, Lock lock);

	// Another access and lock for the same file.  If that is refused, the file can still
	// be read, with its lock if nobody took it meanwhile.
	std::error_code relock(Access access, Lock lock);

	HostFile(HostFile &&other) noexcept;
	HostFile &operator=(HostFile &&other) noexcept;
	HostFile(const HostFile &) = delete;
	HostFile &operator=(const HostFile &) = delete;
	~HostFile();

	// All the bytes, or an error
	std::error_code read(uint64_t offset, std::span<uint8_t> buffer) const;
	std::error_code write(uint64_t offset, std::span<const uint8_t> data);
	std::error_code resize(uint64_t size);
	// Returns once the data is on the disk itself, safe from a power cut
	std::error_code sync();

	std::expected<uint64_t, std::error_code> size() const;
	// When it was last modified, in nanoseconds since 1970
	std::expected<int64_t, std::error_code> modified() const;
	std::expected<FileID, std::error_code> id() const;

	// False if a lock was asked for on a disk that doesn't have them
	bool isLocked() const { return isLocked_; }
	const std::filesystem::path &path() const { return path_; }

private:
	HostFile(std::filesystem::path path, intptr_t handle, bool isLocked);
	void close();

	std::filesystem::path path_;
	intptr_t handle_;
	bool isLocked_;
};

// Closes it too.  On Unix it stays locked until it is deleted; Windows can't delete
// an open file.  If it is already gone, that is not an error.
std::error_code DeleteHostFile(HostFile file);

// Makes sure that a power cut doesn't lose a file just created in this folder
std::error_code SyncFolder(const std::filesystem::path &folder);

bool IsInUse(std::error_code ec);

/* ── For tests ────────────────────────────────────────── */

enum class HostFileOp
{
	Create,
	Lock, // of a new file, on Unix: Windows creates and locks in one step
	Write,
	Resize,
	Sync,
	Delete
};

// Called before each change that this thread makes.  An error makes the
// operation fail, an exception stops everything there, as a kill would.
using HostFileHook =
	std::function<std::error_code(HostFileOp op, const std::filesystem::path &path)>;
void SetHostFileHook(HostFileHook hook);

} // namespace storage
