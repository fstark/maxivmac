/*
	test_host_file.cpp

	Tests for files with 64-bit positions, locks and errors.
*/

#include "doctest/doctest.h"
#include "storage/host_file.h"
#include "storage_test_utils.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;
using namespace storage_test;
using storage::HostFile;
using Access = storage::HostFile::Access;
using Lock = storage::HostFile::Lock;

TEST_CASE("Host file: creates, reads and writes at any position")
{
	TempFolder folder("maxivmac_host_file");
	const fs::path path = folder.path / "file";
	{
		auto file = HostFile::open(path, Access::CreateNew, Lock::Exclusive);
		REQUIRE(file);
		CHECK_FALSE(file->write(0, Pattern(100, 1)));
		CHECK_FALSE(file->write(50, Pattern(100, 2)));
		CHECK_FALSE(file->sync());
		CHECK(file->size() == 150);

		Bytes part(20);
		CHECK_FALSE(file->read(40, part));
		Bytes expected = Pattern(100, 1);
		expected.resize(50);
		const Bytes second = Pattern(100, 2);
		expected.insert(expected.end(), second.begin(), second.end());
		CHECK(part == Bytes(expected.begin() + 40, expected.begin() + 60));

		CHECK(file->read(140, part)); // past the end
		CHECK_FALSE(file->resize(10));
		CHECK(file->size() == 10);
	}
	CHECK(fs::file_size(path) == 10);
	{
		auto file = HostFile::open(path, Access::ReadWrite, Lock::Exclusive);
		REQUIRE(file);
		CHECK_FALSE(storage::DeleteHostFile(std::move(*file)));
	}
	CHECK_FALSE(fs::exists(path));
#ifndef _WIN32 // where an open file can't be deleted
	auto file = HostFile::open(path, Access::CreateNew, Lock::Exclusive);
	REQUIRE(file);
	fs::remove(path);
	CHECK_FALSE(storage::DeleteHostFile(std::move(*file))); // already gone is fine
#endif
}

TEST_CASE("Host file: says why it can't open")
{
	TempFolder folder("maxivmac_host_file");
	const fs::path path = folder.path / "file";
	CHECK(HostFile::open(path, Access::ReadWrite, Lock::None).error() ==
		  std::errc::no_such_file_or_directory);
	WriteWhole(path, Pattern(10, 1));
	CHECK(HostFile::open(path, Access::CreateNew, Lock::None).error() == std::errc::file_exists);
	CHECK(ReadWhole(path) == Pattern(10, 1));
	CHECK_FALSE(HostFile::open(folder.path, Access::ReadOnly, Lock::None));
}

TEST_CASE("Host file: locks")
{
	TempFolder folder("maxivmac_host_file");
	const fs::path path = folder.path / "file";
	WriteWhole(path, Pattern(10, 1));
	const auto errorOf = [&](Access access, Lock lock)
	{
		const auto file = HostFile::open(path, access, lock);
		return file ? std::error_code{} : file.error();
	};
	{
		auto file = HostFile::open(path, Access::ReadWrite, Lock::Exclusive);
		REQUIRE(file);
		CHECK(file->isLocked());
		CHECK(storage::IsInUse(errorOf(Access::ReadWrite, Lock::Exclusive)));
		CHECK(storage::IsInUse(errorOf(Access::ReadOnly, Lock::Shared)));
		CHECK_FALSE(errorOf(Access::ReadOnly, Lock::None)); // to look at it

		const HostFile moved = std::move(*file); // the lock goes with it
		CHECK(storage::IsInUse(errorOf(Access::ReadOnly, Lock::Shared)));
	}
	{
		auto file = HostFile::open(path, Access::ReadOnly, Lock::Shared);
		REQUIRE(file);
		CHECK_FALSE(errorOf(Access::ReadOnly, Lock::Shared));
		CHECK(storage::IsInUse(errorOf(Access::ReadWrite, Lock::Exclusive)));
	}
	CHECK_FALSE(errorOf(Access::ReadWrite, Lock::Exclusive));
}

TEST_CASE("Host file: modification date")
{
	TempFolder folder("maxivmac_host_file");
	const fs::path path = folder.path / "file";
	WriteWhole(path, Pattern(10, 1));
	const auto dateOf = [&]
	{ return HostFile::open(path, Access::ReadOnly, Lock::None)->modified().value(); };

	const auto now = fs::last_write_time(path);
	CHECK(dateOf() > 1'700'000'000'000'000'000); // 2023: the epoch is the right one
	/* Set both: some C++ libraries only know whole seconds */
	fs::last_write_time(path, now);
	const int64_t date = dateOf();
	CHECK(date == dateOf());
	fs::last_write_time(path, now - std::chrono::seconds(10));
	CHECK(date - dateOf() == 10'000'000'000);
}

TEST_CASE("Host file: which file it is")
{
	TempFolder folder("maxivmac_host_file");
	const auto idOf = [&](const char *name)
	{ return HostFile::open(folder.path / name, Access::ReadOnly, Lock::None)->id().value(); };
	WriteWhole(folder.path / "file", Pattern(10, 1));
	const storage::FileID id = idOf("file");
	CHECK(id.created > 1'700'000'000'000'000'000); // 2023: the systems of our CI all have it
	WriteWhole(folder.path / "file", Pattern(20, 2));
	CHECK(idOf("file") == id);
	fs::copy_file(folder.path / "file", folder.path / "copy");
	CHECK_FALSE(idOf("copy") == id);
	fs::rename(folder.path / "file", folder.path / "renamed");
	CHECK(idOf("renamed") == id);
#ifdef __APPLE__ // where a copy can keep the creation time
	CHECK(id.volume != storage::FileID{}.volume);
#endif
}

TEST_CASE("Host file: positions above 4 GB")
{
	TempFolder folder("maxivmac_host_file");
	const fs::path path = folder.path / "file";
	constexpr uint64_t kSize = 5ull << 30;
	if (!MakeSparse(path, kSize))
	{
		MESSAGE("skipped: no sparse files here");
		return;
	}
	auto file = HostFile::open(path, Access::ReadWrite, Lock::Exclusive);
	REQUIRE(file);
	CHECK(file->size() == kSize);
	const uint64_t at = (4ull << 30) + 5;
	CHECK_FALSE(file->write(at, Pattern(100, 1)));
	Bytes high(100), low(100);
	CHECK_FALSE(file->read(at, high));
	CHECK(high == Pattern(100, 1));
	CHECK_FALSE(file->read(5, low)); // where it would be with 32 bits
	CHECK(low == Bytes(100, 0));
}
