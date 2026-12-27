/*
	host_file.cpp — files with positions, locks and errors, on Unix and Windows.
*/

#include "storage/host_file.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <utility>

#ifdef __APPLE__
#include <sys/attr.h>
#endif
#ifdef __linux__
#include <sys/vfs.h>
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace storage
{

namespace
{

constexpr intptr_t kClosed = -1;
/* Far below what a system call takes at once */
constexpr size_t kMaxTransfer = size_t{1} << 30;

/* A pointer, because files are still written after the objects of the main thread are
   gone: disks are flushed by an atexit() function */
thread_local HostFileHook *s_hook = nullptr;

std::error_code CallHook(HostFileOp op, const fs::path &path)
{
	return s_hook != nullptr ? (*s_hook)(op, path) : std::error_code{};
}

std::error_code InUseError()
{
	return std::make_error_code(std::errc::resource_unavailable_try_again);
}

} // namespace

/* ── Per system ───────────────────────────────────────── */

#ifdef _WIN32

namespace
{

HANDLE HandleFrom(intptr_t handle)
{
	return reinterpret_cast<HANDLE>(handle);
}

std::error_code LastError()
{
	const DWORD error = GetLastError();
	switch (error)
	{
		case ERROR_SHARING_VIOLATION:
		case ERROR_LOCK_VIOLATION:
			return InUseError();
		case ERROR_FILE_NOT_FOUND:
		case ERROR_PATH_NOT_FOUND:
			return std::make_error_code(std::errc::no_such_file_or_directory);
		case ERROR_ACCESS_DENIED:
		case ERROR_WRITE_PROTECT:
			return std::make_error_code(std::errc::permission_denied);
		case ERROR_FILE_EXISTS:
		case ERROR_ALREADY_EXISTS:
			return std::make_error_code(std::errc::file_exists);
		case ERROR_DISK_FULL:
		case ERROR_HANDLE_DISK_FULL:
			return std::make_error_code(std::errc::no_space_on_device);
		default:
			return {static_cast<int>(error), std::system_category()};
	}
}

/* The position to read or write at, whatever the file's own one is */
OVERLAPPED PositionAt(uint64_t offset)
{
	OVERLAPPED position{};
	position.Offset = static_cast<DWORD>(offset);
	position.OffsetHigh = static_cast<DWORD>(offset >> 32);
	return position;
}

/* Windows counts in 100 ns since 1601 */
int64_t NanosecondsFrom(const FILETIME &time)
{
	constexpr int64_t kFrom1601To1970 = 116444736000000000;
	const uint64_t ticks = (uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
	return (static_cast<int64_t>(ticks) - kFrom1601To1970) * 100;
}

} // namespace

/* The sharing mode is the lock: it says what the others may do meanwhile */
std::expected<HostFile, std::error_code> HostFile::open(const fs::path &path, Access access,
														Lock lock)
{
	if (access == Access::CreateNew)
	{
		if (auto ec = CallHook(HostFileOp::Create, path)) return std::unexpected(ec);
	}
	const DWORD rights = access == Access::ReadOnly ? GENERIC_READ : (GENERIC_READ | GENERIC_WRITE);
	const DWORD sharing = lock == Lock::None
							  ? (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
							  : FILE_SHARE_READ;
	const HANDLE handle = CreateFileW(path.c_str(), rights, sharing, nullptr,
									  access == Access::CreateNew ? CREATE_NEW : OPEN_EXISTING,
									  FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) return std::unexpected(LastError());
	return HostFile(path, reinterpret_cast<intptr_t>(handle), lock != Lock::None);
}

/* What the others may do is given when a file is opened, so it must be closed first */
std::error_code HostFile::relock(Access access, Lock lock)
{
	close();
	auto other = open(path_, access, lock);
	const std::error_code ec = other ? std::error_code{} : other.error();
	if (!other) other = open(path_, Access::ReadOnly, Lock::Shared);
	if (!other) other = open(path_, Access::ReadOnly, Lock::None);
	if (other) *this = std::move(*other);
	return ec;
}

void HostFile::close()
{
	if (handle_ != kClosed) CloseHandle(HandleFrom(std::exchange(handle_, kClosed)));
}

std::error_code HostFile::read(uint64_t offset, std::span<uint8_t> buffer) const
{
	while (!buffer.empty())
	{
		OVERLAPPED position = PositionAt(offset);
		DWORD done = 0;
		const auto size = static_cast<DWORD>(std::min(buffer.size(), kMaxTransfer));
		const bool ok = ReadFile(HandleFrom(handle_), buffer.data(), size, &done, &position);
		if (!ok && GetLastError() != ERROR_HANDLE_EOF) return LastError();
		if (done == 0) return std::make_error_code(std::errc::io_error); // past the end
		buffer = buffer.subspan(done);
		offset += done;
	}
	return {};
}

std::error_code HostFile::write(uint64_t offset, std::span<const uint8_t> data)
{
	if (auto ec = CallHook(HostFileOp::Write, path_)) return ec;
	while (!data.empty())
	{
		OVERLAPPED position = PositionAt(offset);
		DWORD done = 0;
		const auto size = static_cast<DWORD>(std::min(data.size(), kMaxTransfer));
		if (!WriteFile(HandleFrom(handle_), data.data(), size, &done, &position))
			return LastError();
		if (done == 0) return std::make_error_code(std::errc::io_error);
		data = data.subspan(done);
		offset += done;
	}
	return {};
}

std::error_code HostFile::resize(uint64_t size)
{
	if (auto ec = CallHook(HostFileOp::Resize, path_)) return ec;
	FILE_END_OF_FILE_INFO info{};
	info.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
	if (!SetFileInformationByHandle(HandleFrom(handle_), FileEndOfFileInfo, &info, sizeof info))
		return LastError();
	return {};
}

std::error_code HostFile::sync()
{
	if (auto ec = CallHook(HostFileOp::Sync, path_)) return ec;
	return FlushFileBuffers(HandleFrom(handle_)) ? std::error_code{} : LastError();
}

std::expected<uint64_t, std::error_code> HostFile::size() const
{
	LARGE_INTEGER size{};
	if (!GetFileSizeEx(HandleFrom(handle_), &size)) return std::unexpected(LastError());
	return static_cast<uint64_t>(size.QuadPart);
}

std::expected<int64_t, std::error_code> HostFile::modified() const
{
	FILETIME time{};
	if (!GetFileTime(HandleFrom(handle_), nullptr, nullptr, &time))
		return std::unexpected(LastError());
	return NanosecondsFrom(time);
}

std::expected<FileID, std::error_code> HostFile::id() const
{
	BY_HANDLE_FILE_INFORMATION info{};
	if (!GetFileInformationByHandle(HandleFrom(handle_), &info))
		return std::unexpected(LastError());
	FileID id;
	for (size_t i = 0; i < sizeof info.dwVolumeSerialNumber; ++i)
		id.volume[i] = static_cast<uint8_t>(info.dwVolumeSerialNumber >> (8 * i));
	id.number = (uint64_t{info.nFileIndexHigh} << 32) | info.nFileIndexLow;
	id.created = NanosecondsFrom(info.ftCreationTime);
	return id;
}

std::error_code DeleteHostFile(HostFile file)
{
	const fs::path path = file.path();
	if (auto ec = CallHook(HostFileOp::Delete, path)) return ec;
	{
		const HostFile closed = std::move(file);
	}
	if (DeleteFileW(path.c_str())) return {};
	const std::error_code ec = LastError();
	return ec == std::errc::no_such_file_or_directory ? std::error_code{} : ec;
}

std::error_code SyncFolder(const fs::path &)
{
	return {}; // Windows has no such thing: its file system keeps a journal
}

#else

static_assert(sizeof(off_t) == 8, "large files need a 64-bit off_t");

namespace
{

std::error_code LastError()
{
	return {errno, std::generic_category()};
}

int DescriptorFrom(intptr_t handle)
{
	return static_cast<int>(handle);
}

int64_t NanosecondsFrom(const timespec &time)
{
	return int64_t{time.tv_sec} * 1'000'000'000 + time.tv_nsec;
}

#ifdef __APPLE__
/* Copies can keep the creation time there.  st_dev can change when the computer
   starts again, the UUID can't. */
std::array<uint8_t, 16> VolumeOf(int fd)
{
	attrlist wanted{};
	wanted.bitmapcount = ATTR_BIT_MAP_COUNT;
	wanted.volattr = ATTR_VOL_INFO | ATTR_VOL_UUID;
	struct
	{
		uint32_t length;
		std::array<uint8_t, 16> uuid;
	} found{};
	const bool ok = fgetattrlist(fd, &wanted, &found, sizeof found, 0) == 0;
	return ok && found.length == sizeof found ? found.uuid : std::array<uint8_t, 16>{};
}
#endif

#ifdef __linux__
/* There, FAT and exFAT make up the file numbers each time the disk is mounted */
bool IsOnFat(int fd)
{
	constexpr uint32_t kFat = 0x4d44;
	constexpr uint32_t kExFat = 0x2011bab0;
	struct statfs info{};
	if (fstatfs(fd, &info) != 0) return false;
	const auto type = static_cast<uint32_t>(info.f_type);
	return type == kFat || type == kExFat;
}
#endif

int OpenRetrying(const fs::path &path, int flags)
{
	int fd;
	do
		fd = ::open(path.c_str(), flags | O_CLOEXEC, 0666);
	while (fd < 0 && errno == EINTR);
	return fd;
}

std::error_code SyncDescriptor(int fd)
{
#ifdef __APPLE__
	/* There, fsync() leaves the data in the disk's own cache */
	if (fcntl(fd, F_FULLFSYNC) == 0) return {};
#endif
	return fsync(fd) == 0 ? std::error_code{} : LastError();
}

} // namespace

std::expected<HostFile, std::error_code> HostFile::open(const fs::path &path, Access access,
														Lock lock)
{
	if (access == Access::CreateNew)
	{
		if (auto ec = CallHook(HostFileOp::Create, path)) return std::unexpected(ec);
	}
	const int flags = access == Access::ReadOnly	? O_RDONLY
					  : access == Access::ReadWrite ? O_RDWR
													: (O_RDWR | O_CREAT | O_EXCL);
	const int fd = OpenRetrying(path, flags);
	if (fd < 0) return std::unexpected(LastError());
	HostFile file(path, fd, false);

	struct stat info{};
	if (fstat(fd, &info) != 0) return std::unexpected(LastError());
	if (S_ISDIR(info.st_mode))
		return std::unexpected(std::make_error_code(std::errc::is_a_directory));

	if (lock != Lock::None)
	{
		if (access == Access::CreateNew)
		{
			if (auto ec = CallHook(HostFileOp::Lock, path)) return std::unexpected(ec);
		}
		if (flock(fd, (lock == Lock::Shared ? LOCK_SH : LOCK_EX) | LOCK_NB) == 0)
			file.isLocked_ = true;
		else if (errno == EWOULDBLOCK)
			return std::unexpected(InUseError());
		/* Otherwise this disk has no locks: go on without */

		/* Deleted or replaced before we had the lock? */
		struct stat named{};
		if (stat(path.c_str(), &named) != 0) return std::unexpected(LastError());
		if (named.st_dev != info.st_dev || named.st_ino != info.st_ino)
			return std::unexpected(InUseError());
	}
	return file;
}

/* The old descriptor stays open until the new one has its lock */
std::error_code HostFile::relock(Access access, Lock lock)
{
	auto other = open(path_, access, Lock::None);
	if (!other) return other.error();
	const int oldFd = DescriptorFrom(handle_), newFd = DescriptorFrom(other->handle_);
	struct stat oldInfo{}, newInfo{};
	if (fstat(oldFd, &oldInfo) != 0 || fstat(newFd, &newInfo) != 0) return LastError();
	if (oldInfo.st_dev != newInfo.st_dev || oldInfo.st_ino != newInfo.st_ino)
		return std::make_error_code(std::errc::no_such_file_or_directory); // replaced

	(void)flock(oldFd, LOCK_UN); // ours would be in the way
	const bool isLocked = flock(newFd, (lock == Lock::Shared ? LOCK_SH : LOCK_EX) | LOCK_NB) == 0;
	if (!isLocked && errno == EWOULDBLOCK)
	{
		isLocked_ = flock(oldFd, LOCK_SH | LOCK_NB) == 0;
		return InUseError();
	}
	*this = std::move(*other);
	isLocked_ = isLocked;
	return {};
}

void HostFile::close()
{
	if (handle_ != kClosed) ::close(DescriptorFrom(std::exchange(handle_, kClosed)));
}

std::error_code HostFile::read(uint64_t offset, std::span<uint8_t> buffer) const
{
	while (!buffer.empty())
	{
		const ssize_t done =
			pread(DescriptorFrom(handle_), buffer.data(), std::min(buffer.size(), kMaxTransfer),
				  static_cast<off_t>(offset));
		if (done < 0 && errno == EINTR) continue;
		if (done < 0) return LastError();
		if (done == 0) return std::make_error_code(std::errc::io_error); // past the end
		buffer = buffer.subspan(static_cast<size_t>(done));
		offset += static_cast<uint64_t>(done);
	}
	return {};
}

std::error_code HostFile::write(uint64_t offset, std::span<const uint8_t> data)
{
	if (auto ec = CallHook(HostFileOp::Write, path_)) return ec;
	while (!data.empty())
	{
		const ssize_t done =
			pwrite(DescriptorFrom(handle_), data.data(), std::min(data.size(), kMaxTransfer),
				   static_cast<off_t>(offset));
		if (done < 0 && errno == EINTR) continue;
		if (done < 0) return LastError();
		if (done == 0) return std::make_error_code(std::errc::io_error);
		data = data.subspan(static_cast<size_t>(done));
		offset += static_cast<uint64_t>(done);
	}
	return {};
}

std::error_code HostFile::resize(uint64_t size)
{
	if (auto ec = CallHook(HostFileOp::Resize, path_)) return ec;
	return ftruncate(DescriptorFrom(handle_), static_cast<off_t>(size)) == 0 ? std::error_code{}
																			 : LastError();
}

std::error_code HostFile::sync()
{
	if (auto ec = CallHook(HostFileOp::Sync, path_)) return ec;
	return SyncDescriptor(DescriptorFrom(handle_));
}

std::expected<uint64_t, std::error_code> HostFile::size() const
{
	/* Not st_size, which is 0 for a real disk such as /dev/sdb */
	const off_t size = lseek(DescriptorFrom(handle_), 0, SEEK_END);
	if (size < 0) return std::unexpected(LastError());
	return static_cast<uint64_t>(size);
}

std::expected<int64_t, std::error_code> HostFile::modified() const
{
	struct stat info{};
	if (fstat(DescriptorFrom(handle_), &info) != 0) return std::unexpected(LastError());
#ifdef __APPLE__
	const timespec &time = info.st_mtimespec;
#else
	const timespec &time = info.st_mtim;
#endif
	return NanosecondsFrom(time);
}

std::expected<FileID, std::error_code> HostFile::id() const
{
	const int fd = DescriptorFrom(handle_);
	struct stat info{};
	if (fstat(fd, &info) != 0) return std::unexpected(LastError());
	FileID id;
	id.number = info.st_ino;
#if defined(__APPLE__)
	id.created = NanosecondsFrom(info.st_birthtimespec);
	id.volume = VolumeOf(fd);
#elif defined(__linux__) && defined(STATX_BTIME)
	/* Without the volume: st_dev can change when the computer starts again.  The
	   creation time is enough, as no program can choose it here. */
	struct statx more{};
	if (statx(fd, "", AT_EMPTY_PATH, STATX_BTIME, &more) == 0 && (more.stx_mask & STATX_BTIME) != 0)
		id.created = int64_t{more.stx_btime.tv_sec} * 1'000'000'000 + more.stx_btime.tv_nsec;
#endif
#ifdef __linux__
	if (IsOnFat(fd))
	{
		constexpr int64_t kStep = 10'000'000; // all that the disk keeps of the time
		id.number = 0;
		id.created -= id.created % kStep;
	}
#endif
	return id;
}

std::error_code DeleteHostFile(HostFile file)
{
	if (auto ec = CallHook(HostFileOp::Delete, file.path())) return ec;
	return ::unlink(file.path().c_str()) == 0 || errno == ENOENT ? std::error_code{} : LastError();
}

std::error_code SyncFolder(const fs::path &folder)
{
	const int fd = OpenRetrying(folder, O_RDONLY);
	if (fd < 0) return LastError();
	const std::error_code ec = SyncDescriptor(fd);
	::close(fd);
	/* Some file systems can't do it for a folder */
	return ec == std::errc::invalid_argument ? std::error_code{} : ec;
}

#endif

/* ── Common ───────────────────────────────────────────── */

HostFile::HostFile(fs::path path, intptr_t handle, bool isLocked)
	: path_(std::move(path)), handle_(handle), isLocked_(isLocked)
{
}

HostFile::HostFile(HostFile &&other) noexcept
	: path_(std::move(other.path_)), handle_(std::exchange(other.handle_, kClosed)),
	  isLocked_(other.isLocked_)
{
}

HostFile &HostFile::operator=(HostFile &&other) noexcept
{
	if (this != &other)
	{
		close();
		path_ = std::move(other.path_);
		handle_ = std::exchange(other.handle_, kClosed);
		isLocked_ = other.isLocked_;
	}
	return *this;
}

HostFile::~HostFile()
{
	close();
}

bool IsInUse(std::error_code ec)
{
	return ec == std::errc::resource_unavailable_try_again;
}

void SetHostFileHook(HostFileHook hook)
{
	delete std::exchange(s_hook, hook ? new HostFileHook(std::move(hook)) : nullptr);
}

} // namespace storage
