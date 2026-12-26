/* Shared by the tests of host_file and cow_file: a folder to work in, whole
   files, large files that take no room, and interruptions. */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "storage/host_file.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

namespace storage_test
{

using Bytes = std::vector<uint8_t>;

struct TempFolder
{
	std::filesystem::path path;
	/* Without symbolic links, as in the paths that the code reports */
	explicit TempFolder(const char *name)
		: path(std::filesystem::canonical(std::filesystem::temp_directory_path()) / name)
	{
		clear();
		std::filesystem::create_directories(path);
	}
	~TempFolder() { clear(); }
	TempFolder(const TempFolder &) = delete;
	TempFolder &operator=(const TempFolder &) = delete;

private:
	void clear() const
	{
		std::error_code ec; // throwing here would end all the tests
		std::filesystem::remove_all(path, ec);
	}
};

inline Bytes ReadWhole(const std::filesystem::path &path)
{
	std::ifstream in(path, std::ios::binary);
	return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline void WriteWhole(const std::filesystem::path &path, const Bytes &bytes)
{
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(reinterpret_cast<const char *>(bytes.data()),
			  static_cast<std::streamsize>(bytes.size()));
}

/* Different for each seed, and not the same in each piece */
inline Bytes Pattern(size_t size, uint32_t seed)
{
	Bytes bytes(size);
	uint32_t value = seed * 2654435761u + 1;
	for (uint8_t &byte : bytes)
	{
		value = value * 1664525 + 1013904223;
		byte = static_cast<uint8_t>(value >> 24);
	}
	return bytes;
}

/* False if this disk can't: the caller should skip its test.  Not with
   resize_file(), which writes all the zeros in the C library of Windows x64. */
inline bool MakeSparse(const std::filesystem::path &path, uint64_t size)
{
	std::ofstream(path, std::ios::binary | std::ios::app).flush(); // create it if needed
#ifdef _WIN32
	const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
									  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) return false;
	DWORD unused = 0;
	const bool ok =
		DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &unused, nullptr);
	CloseHandle(handle);
	if (!ok) return false;
#endif
	auto file = storage::HostFile::open(path, storage::HostFile::Access::ReadWrite,
										storage::HostFile::Lock::None);
	return file && !file->resize(size);
}

/* What a killed program does: nothing more */
struct Killed
{
};

/* Interrupts this thread's file operations while it exists */
class Interruption
{
public:
	/* Killed just before the operation with this number, counted from 0 */
	static Interruption killAt(int number)
	{
		return Interruption(
			[number, count = 0](storage::HostFileOp, const std::filesystem::path &) mutable
			{
				if (count++ == number) throw Killed();
				return std::error_code{};
			});
	}
	/* Only that operation fails */
	static Interruption failAt(int number)
	{
		return Interruption(
			[number, count = 0](storage::HostFileOp, const std::filesystem::path &) mutable
			{
				return count++ == number ? std::make_error_code(std::errc::io_error)
										 : std::error_code{};
			});
	}
	/* No room left for the files under this path, after some writes */
	static Interruption fullDisk(std::filesystem::path where, int writesLeft = 0)
	{
		return Interruption(
			[where = std::move(where), writesLeft](storage::HostFileOp op,
												   const std::filesystem::path &path) mutable
			{
				const bool takesRoom =
					op == storage::HostFileOp::Write || op == storage::HostFileOp::Resize;
				const bool isThere =
					std::mismatch(where.begin(), where.end(), path.begin(), path.end()).first ==
					where.end();
				if (!takesRoom || !isThere || writesLeft-- > 0) return std::error_code{};
				return std::make_error_code(std::errc::no_space_on_device);
			});
	}
	static Interruption failDeletions()
	{
		return Interruption(
			[](storage::HostFileOp op, const std::filesystem::path &)
			{
				return op == storage::HostFileOp::Delete
						   ? std::make_error_code(std::errc::permission_denied)
						   : std::error_code{};
			});
	}

	/* Something that happens once, just before the first such operation */
	static Interruption before(storage::HostFileOp when, std::function<void()> action)
	{
		return Interruption(
			[when, action = std::move(action),
			 isDone = false](storage::HostFileOp op, const std::filesystem::path &) mutable
			{
				if (op == when && !std::exchange(isDone, true)) action();
				return std::error_code{};
			});
	}

	~Interruption() { storage::SetHostFileHook(nullptr); }
	Interruption(const Interruption &) = delete;
	Interruption &operator=(const Interruption &) = delete;

private:
	explicit Interruption(storage::HostFileHook hook) { storage::SetHostFileHook(std::move(hook)); }
};

} // namespace storage_test
