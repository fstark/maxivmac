/*
	test_disk_copy.cpp — the checksums of Disk Copy 4.2 images, right after every flush.
	The expected values come from another program.
*/

#include "doctest/doctest.h"
#include "storage/cow_file.h"
#include "storage/disk_copy.h"
#include "storage_test_utils.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace fs = std::filesystem;
using namespace storage_test;
using storage::CowFile;
using storage::CowMode;
using storage::DiskCopyChecksums;
using storage::DiskCopyImage;
using storage::UpdateDiskCopyChecksums;
using IfOtherFile = storage::CowFile::IfOtherFile;

namespace
{

constexpr size_t kData = 64 * 512;
constexpr size_t kTags = 64 * 12;
constexpr size_t kHeader = DiskCopyImage::kDataOffset;

/* Of the disk below, before and after makeChanges() */
constexpr DiskCopyChecksums kBefore = {0x5e4c5838, 0xf7cb2e2c};
constexpr DiskCopyChecksums kAfter = {0x16151d29, 0x4fcb1cab};

void PutLong(Bytes &bytes, size_t at, uint32_t value)
{
	for (size_t i = 0; i < 4; ++i)
		bytes[at + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
}

Bytes MakeImage(const DiskCopyChecksums &checksums)
{
	Bytes bytes(kHeader);
	bytes[0] = 4;
	std::ranges::copy(std::string("Test"), bytes.begin() + 1);
	PutLong(bytes, 64, kData);
	PutLong(bytes, 68, kTags);
	PutLong(bytes, 72, checksums.data);
	PutLong(bytes, 76, checksums.tags);
	bytes[80] = 1;
	bytes[81] = 0x22;
	bytes[82] = 1;
	std::ranges::copy(Pattern(kData, 1), std::back_inserter(bytes));
	std::ranges::copy(Pattern(kTags, 2), std::back_inserter(bytes));
	return bytes;
}

struct DiskCopy
{
	TempFolder folder{"maxivmac_disk_copy"};
	fs::path image = folder.path / "disk.image";
	fs::path cows = folder.path / "cow";
	Bytes changed = MakeImage(kAfter); // the image after the changes

	explicit DiskCopy(const DiskCopyChecksums &checksums = kBefore)
	{
		WriteWhole(image, MakeImage(checksums));
		fs::last_write_time(image, fs::last_write_time(image) - std::chrono::hours(1));
		change(kHeader + 1000, Pattern(100, 3));
		change(kHeader + 20000, Pattern(9000, 4));
		change(kHeader + kData + 500, Pattern(12, 5));
	}
	std::unique_ptr<CowFile> open() const
	{
		auto cow = CowFile::open(image, cows, CowMode::Flush);
		REQUIRE(cow);
		return std::move(*cow);
	}
	void makeChanges(CowFile &cow) const
	{
		for (const auto &[at, size] : {std::pair<size_t, size_t>{kHeader + 1000, 100},
									   {kHeader + 20000, 9000},
									   {kHeader + kData + 500, 12}})
		{
			const Bytes data(changed.begin() + static_cast<std::ptrdiff_t>(at),
							 changed.begin() + static_cast<std::ptrdiff_t>(at + size));
			REQUIRE_FALSE(cow.write(at, data).error);
		}
	}
	/* Left by an emulator that was killed */
	void crash() const
	{
		auto cow = open();
		makeChanges(*cow);
		cow->finishChecksum();
	}
	auto recover() const
	{
		return CowFile::recover(image, cows, IfOtherFile::Refuse, UpdateDiskCopyChecksums);
	}
	int cowCount() const
	{
		return static_cast<int>(std::distance(fs::directory_iterator(cows), {}));
	}
	bool isDone() const { return ReadWhole(image) == changed && cowCount() == 0; }

private:
	void change(size_t at, const Bytes &data)
	{
		std::ranges::copy(data, changed.begin() + static_cast<std::ptrdiff_t>(at));
	}
};

} // namespace

TEST_CASE("Disk Copy: an image is recognised by its header")
{
	const Bytes good = MakeImage(kBefore);
	const auto image = storage::FindDiskCopyImage(good, good.size());
	REQUIRE(image);
	CHECK(image->dataSize == kData);
	CHECK(image->tagSize == kTags);
	CHECK(image->tagOffset() == kHeader + kData);
	CHECK(image->checksums == kBefore);

	const auto isFound = [&](size_t at, uint8_t value)
	{
		Bytes bytes = good;
		bytes[at] = value;
		return storage::FindDiskCopyImage(bytes, bytes.size()).has_value();
	};
	CHECK_FALSE(isFound(0, 64)); // the length of the name
	CHECK_FALSE(isFound(82, 0)); // the signature
	CHECK_FALSE(isFound(64, 1)); // larger than the file
	CHECK_FALSE(isFound(67, 1)); // not whole sectors
	CHECK_FALSE(isFound(71, 1)); // not 12 bytes for each sector
	CHECK_FALSE(storage::FindDiskCopyImage(good, good.size() - 1));
	CHECK_FALSE(storage::FindDiskCopyImage(std::span(good).first(83), good.size()));
}

TEST_CASE("Disk Copy: the checksums are right after a flush")
{
	const DiskCopy disk;
	SUBCASE("at the end")
	{
		auto cow = disk.open();
		disk.makeChanges(*cow);
		REQUIRE(cow->flush(UpdateDiskCopyChecksums));
	}
	SUBCASE("at the end, after something was based on it")
	{
		std::shared_ptr<CowFile> cow = disk.open();
		disk.makeChanges(*cow);
		auto top = CowFile::openOn(cow, disk.cows);
		REQUIRE(top);
		REQUIRE_FALSE((*top)->write(kHeader, Pattern(100, 6)).error);
		REQUIRE((*top)->discard());
		REQUIRE(cow->flush(UpdateDiskCopyChecksums));
	}
	SUBCASE("after a crash")
	{
		disk.crash();
		REQUIRE(disk.recover());
	}
	CHECK(disk.isDone());
}

TEST_CASE("Disk Copy: a flush killed at every stage, then done again")
{
	int stages = 0;
	for (bool isKilled = true; isKilled; ++stages)
	{
		CAPTURE(stages);
		const DiskCopy disk;
		disk.crash();
		isKilled = false;
		{
			const auto interruption = Interruption::killAt(stages);
			try
			{
				(void)disk.recover();
			}
			catch (const Killed &)
			{
				isKilled = true;
			}
		}
		REQUIRE(disk.recover());
		CHECK(disk.isDone());
	}
	CHECK(stages > 7); // checksums, state, sync, some runs, sync, state, delete
}

TEST_CASE("Disk Copy: without room for the checksums, the changes are kept")
{
	const DiskCopy disk;
	{
		/* Not in the piece of the header, which would be there already */
		auto cow = disk.open();
		REQUIRE_FALSE(cow->write(kHeader + 20000, Pattern(9000, 4)).error);
		const auto interruption = Interruption::fullDisk(disk.cows);
		const auto result = cow->flush(UpdateDiskCopyChecksums);
		REQUIRE_FALSE(result);
		CHECK(result.error().message.find("changes are still in") != std::string::npos);
	}
	CHECK(ReadWhole(disk.image) == MakeImage(kBefore));
	CHECK(disk.cowCount() == 1);
	REQUIRE(disk.recover());
	auto cow = disk.open();
	disk.makeChanges(*cow);
	REQUIRE(cow->flush(UpdateDiskCopyChecksums));
	CHECK(disk.isDone());
}

TEST_CASE("Disk Copy: an image that didn't change is not touched, even if it is wrong")
{
	const DiskCopy disk(DiskCopyChecksums{1, 2});
	const auto date = fs::last_write_time(disk.image);
	REQUIRE(disk.open()->flush(UpdateDiskCopyChecksums));
	CHECK(ReadWhole(disk.image) == MakeImage({1, 2}));
	CHECK(fs::last_write_time(disk.image) == date);
}

TEST_CASE("Disk Copy: other images only get their changes")
{
	const DiskCopy disk;
	Bytes raw = Pattern(kData, 7);
	WriteWhole(disk.image, raw);
	auto cow = disk.open();
	REQUIRE_FALSE(cow->write(0, Bytes(10, 9)).error);
	std::ranges::fill_n(raw.begin(), 10, uint8_t{9});
	REQUIRE(cow->flush(UpdateDiskCopyChecksums));
	CHECK(ReadWhole(disk.image) == raw);
}
