/*
	test_cow_file.cpp

	Tests for copy-on-write disks: contents, and everything that can go wrong
	between a write and the end of the flush.  See docs/features/COW.md.
*/

#include "doctest/doctest.h"
#include "storage/cow_file.h"
#include "storage_test_utils.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace storage_test;
using storage::CowError;
using storage::CowFile;
using storage::CowMode;
using Kind = storage::CowError::Kind;
using IfOtherFile = storage::CowFile::IfOtherFile;

namespace
{
/* The next file has another creation time than those before it.  It can have the number of one
   that was deleted, so nothing else may tell them apart, and some systems count the time in steps
   of a few milliseconds. */
void WaitForNewTime()
{
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

constexpr size_t kPiece = 4096;
constexpr size_t kDiskSize = 10 * kPiece + 1000; // the last piece is short

/* An image that was last changed an hour ago, so that any change shows */
struct Disk
{
	TempFolder folder{"maxivmac_cow"};
	fs::path image = folder.path / "disk.img";
	fs::path cows = folder.path / "user" / "cow";
	Bytes contents; // what the Mac should see

	explicit Disk(size_t size = kDiskSize) : contents(Pattern(size, 1))
	{
		WriteWhole(image, contents);
		age(image);
	}
	static void age(const fs::path &path, int hours = 1)
	{
		fs::last_write_time(path, fs::last_write_time(path) - std::chrono::hours(hours));
	}

	std::unique_ptr<CowFile> open(CowMode mode = CowMode::Flush) const
	{
		auto cow = CowFile::open(image, cows, mode);
		REQUIRE_MESSAGE(cow, (cow ? "" : cow.error().message));
		return std::move(*cow);
	}
	void write(CowFile &cow, uint64_t offset, const Bytes &data)
	{
		const auto [done, error] = cow.write(offset, data);
		REQUIRE_FALSE(error);
		REQUIRE(done == data.size());
		std::ranges::copy(data, contents.begin() + static_cast<std::ptrdiff_t>(offset));
	}
	/* Some of everything: inside a piece, across two, whole ones, the end */
	void makeChanges(CowFile &cow)
	{
		write(cow, 100, Pattern(512, 2));
		write(cow, 5 * kPiece - 10, Pattern(20, 3));
		write(cow, 7 * kPiece, Pattern(2 * kPiece, 4));
		write(cow, kDiskSize - 100, Pattern(100, 5));
		write(cow, 200, Pattern(50, 6));
	}
	/* Changes left by an emulator that was killed */
	fs::path crash(bool withChecksum = true)
	{
		auto cow = open();
		makeChanges(*cow);
		if (withChecksum) cow->finishChecksum();
		return cow->path();
	}

	int cowCount() const
	{
		if (!fs::exists(cows)) return 0;
		return static_cast<int>(std::distance(fs::directory_iterator(cows), {}));
	}
	bool imageIsRight() const { return ReadWhole(image) == contents; }
	auto recover() const { return CowFile::recover(image, cows); }
	/* Applied, and nothing left */
	void checkRecovers() const
	{
		const auto result = recover();
		REQUIRE_MESSAGE(result, (result ? "" : result.error().message));
		CHECK(imageIsRight());
		CHECK(cowCount() == 0);
	}
	/* Refused: neither file is touched, and the disk can't be used */
	void checkRefuses(Kind kind) const
	{
		const Bytes before = ReadWhole(image);
		const int count = cowCount();
		const auto result = recover();
		REQUIRE_FALSE(result);
		CHECK(result.error().kind == kind);
		CHECK_FALSE(result.error().message.empty());
		CHECK(ReadWhole(image) == before);
		CHECK(cowCount() == count);
		for (const CowMode mode : {CowMode::Flush, CowMode::Discard})
			CHECK(CowFile::open(image, cows, mode).error().kind == Kind::NeedsRecovery);
	}
};

Bytes ReadDisk(const CowFile &cow)
{
	Bytes bytes(static_cast<size_t>(cow.size()));
	const auto [done, error] = cow.read(0, bytes);
	CHECK_FALSE(error);
	CHECK(done == bytes.size());
	return bytes;
}

/* Changes a file without any of our code.  The table is at 4096. */
void Patch(const fs::path &path, size_t offset, const Bytes &data)
{
	Bytes bytes = ReadWhole(path);
	REQUIRE(offset + data.size() <= bytes.size());
	std::ranges::copy(data, bytes.begin() + static_cast<std::ptrdiff_t>(offset));
	WriteWhole(path, bytes);
}

} // namespace

/* ── A disk that works ────────────────────────────────── */

TEST_CASE("COW: the image changes at the flush, not before")
{
	Disk disk;
	const Bytes original = disk.contents;
	auto cow = disk.open();
	CHECK(cow->size() == kDiskSize);
	CHECK_FALSE(cow->isReadOnly());
	CHECK(ReadDisk(*cow) == original);

	disk.makeChanges(*cow);
	CHECK(ReadDisk(*cow) == disk.contents);
	CHECK(ReadWhole(disk.image) == original);

	REQUIRE(cow->flush());
	CHECK(disk.imageIsRight());
	CHECK(disk.cowCount() == 0);

	Bytes buffer(10);
	CHECK(cow->read(0, buffer).error);
	CHECK(cow->write(0, buffer).error);
	CHECK(cow->flush().error().kind == Kind::NotAllowed);
	CHECK(cow->discard().error().kind == Kind::NotAllowed);
}

TEST_CASE("COW: random reads and writes, on disks of all sizes")
{
	std::mt19937 random(1);
	for (const size_t size : {size_t{0}, size_t{1}, size_t{512}, kPiece, kPiece + 1, kDiskSize})
	{
		CAPTURE(size);
		Disk disk(size);
		auto cow = disk.open();
		for (uint32_t i = 0; size > 0 && i < 200; ++i)
		{
			const size_t offset = random() % size;
			const size_t length = std::min<size_t>(random() % (3 * kPiece), size - offset);
			if (i % 2 == 0)
				disk.write(*cow, offset, Pattern(length, i));
			else
			{
				Bytes part(length);
				CHECK(cow->read(offset, part).done == length);
				CHECK(std::equal(part.begin(), part.end(),
								 disk.contents.begin() + static_cast<std::ptrdiff_t>(offset)));
			}
		}
		CHECK(ReadDisk(*cow) == disk.contents);
		REQUIRE(cow->flush());
		CHECK(disk.imageIsRight());
	}
}

TEST_CASE("COW: a disk doesn't grow")
{
	Disk disk;
	auto cow = disk.open();
	const auto [written, writeError] = cow->write(kDiskSize - 10, Bytes(20, 7));
	CHECK(written == 10);
	CHECK(writeError);
	std::fill_n(disk.contents.end() - 10, 10, uint8_t{7});

	Bytes buffer(20);
	const auto [read, readError] = cow->read(kDiskSize - 10, buffer);
	CHECK(read == 10);
	CHECK(readError);
	CHECK(cow->read(kDiskSize, buffer).done == 0);
	CHECK(cow->write(uint64_t{1} << 40, buffer).done == 0);

	REQUIRE(cow->flush());
	CHECK(disk.imageIsRight());
}

TEST_CASE("COW: the file grows only with what changes")
{
	Disk disk;
	auto cow = disk.open();
	const auto empty = fs::file_size(cow->path());
	disk.write(*cow, 3 * kPiece, Pattern(512, 2));
	const auto one = fs::file_size(cow->path());
	CHECK(one - empty == kPiece);
	disk.write(*cow, 3 * kPiece + 512, Pattern(512, 3));
	CHECK(fs::file_size(cow->path()) == one);
}

TEST_CASE("COW: an image that didn't change is not touched")
{
	Disk disk;
	const auto date = fs::last_write_time(disk.image);
	REQUIRE(disk.open()->flush());
	CHECK(fs::last_write_time(disk.image) == date);

	const Bytes original = disk.contents;
	auto cow = disk.open(CowMode::Discard);
	disk.makeChanges(*cow);
	CHECK(ReadDisk(*cow) == disk.contents);
	CHECK(cow->flush().error().kind == Kind::NotAllowed);
	REQUIRE(cow->discard());
	CHECK(ReadWhole(disk.image) == original);
	CHECK(fs::last_write_time(disk.image) == date);
	CHECK(disk.cowCount() == 0);
}

TEST_CASE("COW: names that are not ASCII")
{
	Disk disk;
	const fs::path image = disk.folder.path / fs::path(u8"Système é 漢字.img");
	fs::rename(disk.image, image);
	disk.image = image;
	disk.crash();
	disk.checkRecovers();
}

/* ── Interruptions ────────────────────────────────────── */

/* State, sync, 4 runs of pieces, sync, state, deletion */
constexpr int kFlushSteps = 9;

TEST_CASE("COW: a flush killed at every stage, then done again")
{
	for (int step = 0; step < kFlushSteps; ++step)
	{
		CAPTURE(step);
		Disk disk;
		{
			auto cow = disk.open();
			disk.makeChanges(*cow);
			const auto interruption = Interruption::killAt(step);
			CHECK_THROWS_AS((void)cow->flush(), Killed);
		}
		disk.checkRecovers();
	}
	Disk disk;
	auto cow = disk.open();
	disk.makeChanges(*cow);
	const auto interruption = Interruption::killAt(kFlushSteps);
	CHECK(cow->flush()); // so there is no other step
}

TEST_CASE("COW: a recovery killed at every stage, after a killed flush")
{
	for (int first = 0; first < kFlushSteps - 1; ++first)
	{
		for (int second = 0; second < kFlushSteps; ++second)
		{
			CAPTURE(first);
			CAPTURE(second);
			Disk disk;
			disk.crash();
			for (const int step : {first, second})
			{
				const auto interruption = Interruption::killAt(step);
				CHECK_THROWS_AS((void)disk.recover(), Killed);
			}
			disk.checkRecovers();
		}
	}
}

TEST_CASE("COW: a flush that fails at every stage can be done again")
{
	/* The last two don't matter alone: marked or deleted, it isn't used again */
	for (int step = 0; step < kFlushSteps - 2; ++step)
	{
		CAPTURE(step);
		Disk disk;
		auto cow = disk.open();
		disk.makeChanges(*cow);
		{
			const auto interruption = Interruption::failAt(step);
			const auto result = cow->flush();
			REQUIRE_FALSE(result);
			CHECK(result.error().kind == Kind::Failed);
		}
		/* The Mac can go on meanwhile */
		CHECK(ReadDisk(*cow) == disk.contents);
		disk.write(*cow, 3 * kPiece + 7, Pattern(100, 9));
		REQUIRE(cow->flush());
		CHECK(disk.imageIsRight());
		CHECK(disk.cowCount() == 0);
	}
}

TEST_CASE("COW: changes can't be discarded once the image is half-written")
{
	Disk disk;
	auto cow = disk.open();
	disk.makeChanges(*cow);
	{
		const auto interruption = Interruption::fullDisk(disk.image, 1);
		REQUIRE_FALSE(cow->flush());
	}
	const auto result = cow->discard();
	REQUIRE_FALSE(result);
	CHECK(result.error().kind == Kind::NotAllowed);
	CHECK(disk.cowCount() == 1);
	SUBCASE("done again here")
	{
		REQUIRE(cow->flush());
		CHECK(disk.imageIsRight());
	}
	SUBCASE("done again after a crash")
	{
		cow.reset();
		disk.checkRecovers();
	}
}

TEST_CASE("COW: killed while the Mac writes")
{
	bool isComplete = false;
	for (int stage = 0; !isComplete; ++stage)
	{
		CAPTURE(stage);
		REQUIRE(stage < 100);
		Disk disk;
		fs::path path;
		const Bytes before = disk.contents;
		const Bytes data = Pattern(3 * kPiece, 2);
		constexpr size_t kOffset = kPiece + 100;
		{
			auto cow = disk.open();
			path = cow->path();
			const auto interruption = Interruption::killAt(stage);
			try
			{
				(void)cow->write(kOffset, data);
				isComplete = true;
			}
			catch (const Killed &)
			{
			}
		}
		Bytes after = before;
		std::ranges::copy(data, after.begin() + kOffset);

		/* Each piece is the old one or the new one */
		auto cow = CowFile::reopen(path);
		REQUIRE(cow);
		disk.contents = ReadDisk(**cow);
		for (size_t at = 0; at < kDiskSize; at += kPiece)
		{
			const size_t end = std::min(at + kPiece, kDiskSize);
			const auto same = [&](const Bytes &other)
			{
				return std::equal(disk.contents.begin() + static_cast<std::ptrdiff_t>(at),
								  disk.contents.begin() + static_cast<std::ptrdiff_t>(end),
								  other.begin() + static_cast<std::ptrdiff_t>(at));
			};
			CHECK((same(before) || same(after)));
		}
		if (isComplete) CHECK(disk.contents == after);

		/* And the file still works */
		disk.makeChanges(**cow);
		CHECK(ReadDisk(**cow) == disk.contents);
		cow->reset();
		disk.checkRecovers();
	}
}

TEST_CASE("COW: a piece without its table entry is never read")
{
	Disk disk;
	const Bytes original = disk.contents;
	{
		auto cow = disk.open();
		const auto interruption = Interruption::killAt(1); // the piece, then the entry
		CHECK_THROWS_AS((void)cow->write(0, Pattern(kPiece, 2)), Killed);
	}
	const fs::path path = fs::directory_iterator(disk.cows)->path();
	CHECK(fs::file_size(path) == 3 * kPiece); // header, table, and that piece
	{
		auto cow = CowFile::reopen(path);
		REQUIRE(cow);
		CHECK(ReadDisk(**cow) == original);
	}
	disk.checkRecovers();
}

TEST_CASE("COW: killed while opening")
{
	bool isComplete = false;
	for (int stage = 0; !isComplete; ++stage)
	{
		CAPTURE(stage);
		REQUIRE(stage < 100);
		Disk disk;
		{
			const auto interruption = Interruption::killAt(stage);
			try
			{
				isComplete = CowFile::open(disk.image, disk.cows, CowMode::Flush).has_value();
			}
			catch (const Killed &)
			{
			}
		}
		disk.checkRecovers();
	}
}

TEST_CASE("COW: changes are applied once, even if their file can't be deleted")
{
	Disk disk;
	fs::path path;
	{
		auto cow = disk.open();
		path = cow->path();
		disk.makeChanges(*cow);
		const auto interruption = Interruption::failDeletions();
		CHECK(cow->flush());
	}
	CHECK(disk.imageIsRight());
	CHECK(disk.cowCount() == 1);
	CHECK(CowFile::reopen(path).error().kind == Kind::NotAllowed);

	/* A host tool may change the image now, and that must stay */
	disk.contents = Pattern(kDiskSize, 8);
	WriteWhole(disk.image, disk.contents);
	disk.checkRecovers();
}

/* ── After a crash ────────────────────────────────────── */

TEST_CASE("COW: what a crash left must be recovered first")
{
	Disk disk;
	disk.crash();
	for (const CowMode mode : {CowMode::Flush, CowMode::Discard})
	{
		const auto cow = CowFile::open(disk.image, disk.cows, mode);
		REQUIRE_FALSE(cow);
		CHECK(cow.error().kind == Kind::NeedsRecovery);
	}
	const auto result = disk.recover();
	REQUIRE(result);
	CHECK(result->flushed == 1);
	CHECK(result->deleted == 0);
	CHECK(result->leftAlone.empty());
	CHECK(disk.imageIsRight());
	CHECK(ReadDisk(*disk.open()) == disk.contents);
}

TEST_CASE("COW: recovery deletes discarded changes, and leaves those in use")
{
	Disk disk;
	const Bytes original = disk.contents;
	{
		auto killed = disk.open(CowMode::Discard);
		disk.makeChanges(*killed);
	}
	disk.contents = original;
	auto running = disk.open(CowMode::Discard);
	disk.write(*running, 0, Pattern(kPiece, 3));
	CHECK(disk.cowCount() == 2);

	const auto result = disk.recover();
	REQUIRE(result);
	CHECK(result->flushed == 0);
	CHECK(result->deleted == 1);
	CHECK(disk.cowCount() == 1);
	CHECK(ReadDisk(*running) == disk.contents);
	CHECK(ReadWhole(disk.image) == original);
}

TEST_CASE("COW: the changes of another image are left alone")
{
	Disk disk;
	disk.crash();
	const fs::path other = disk.folder.path / "other.img";
	WriteWhole(other, Pattern(kDiskSize, 1)); // same contents
	const auto result = CowFile::recover(other, disk.cows);
	REQUIRE(result);
	CHECK(result->flushed == 0);
	CHECK(result->leftAlone.empty());
	CHECK(ReadWhole(other) == Pattern(kDiskSize, 1));
	disk.checkRecovers();
}

/* ── Another original ─────────────────────────────────── */

TEST_CASE("COW: the image was changed")
{
	for (const bool withChecksum : {false, true})
	{
		CAPTURE(withChecksum);
		Disk disk;
		disk.crash(withChecksum);
		Patch(disk.image, 9 * kPiece, {1, 2, 3});
		Disk::age(disk.image, -1); // Windows counts in steps of 16 ms, and this takes less
		disk.checkRefuses(Kind::OriginalChanged);
	}
}

TEST_CASE("COW: the image was replaced")
{
	for (const size_t size : {kDiskSize, kDiskSize + 512, kPiece, size_t{0}})
	{
		CAPTURE(size);
		Disk disk;
		disk.crash();
		fs::remove(disk.image);
		WaitForNewTime();
		WriteWhole(disk.image, Pattern(size, 9));
		disk.checkRefuses(Kind::OtherFile);
	}
}

TEST_CASE("COW: a new date is accepted if the checksum is the same")
{
	/* Later, as macOS moves the creation time back for a date before it */
	const auto touch = [](const fs::path &path) { Disk::age(path, -1); };
	{
		Disk disk;
		disk.crash();
		touch(disk.image);
		disk.checkRecovers();
	}
	Disk disk;
	fs::path path;
	{
		/* Killed before the checksum was known: only the date can tell */
		auto cow = disk.open();
		path = cow->path();
		disk.makeChanges(*cow);
	}
	touch(disk.image);
	const auto result = disk.recover();
	if (!result) CHECK(result.error().kind == Kind::OriginalChanged); // else it was in time
}

TEST_CASE("COW: the image was moved")
{
	Disk disk;
	disk.crash();
	const fs::path moved = disk.folder.path / "moved.img";
	fs::rename(disk.image, moved);

	/* Another image of the same size is not the one */
	WriteWhole(disk.folder.path / "other.img", Pattern(kDiskSize, 9));
	const auto other = CowFile::recover(disk.folder.path / "other.img", disk.cows);
	REQUIRE(other);
	CHECK(other->flushed == 0);
	REQUIRE(other->leftAlone.size() == 1);
	CHECK(other->leftAlone[0].kind == Kind::OriginalMissing);
	CHECK(ReadWhole(disk.folder.path / "other.img") == Pattern(kDiskSize, 9));

	disk.image = moved;
	disk.checkRecovers();
}

TEST_CASE("COW: the image was deleted")
{
	Disk disk;
	const fs::path path = disk.crash();
	fs::remove(disk.image);
	const auto reopened = CowFile::reopen(path);
	REQUIRE_FALSE(reopened);
	CHECK(reopened.error().kind == Kind::OriginalMissing);

	(void)disk.recover();
	CHECK(disk.cowCount() == 1); // it may be the only copy of someone's work

	/* From a backup: we can't tell it from a disk that was reset */
	WaitForNewTime();
	WriteWhole(disk.image, Pattern(kDiskSize, 1));
	disk.checkRefuses(Kind::OtherFile);
}

TEST_CASE("COW: after an interrupted flush, only the size of the image is checked")
{
	const auto interrupt = [](Disk &disk)
	{
		disk.crash();
		const auto interruption = Interruption::killAt(3); // state, sync, one run
		CHECK_THROWS_AS((void)disk.recover(), Killed);
	};
	{
		Disk disk;
		interrupt(disk);
		CHECK_FALSE(disk.imageIsRight());
		Disk::age(disk.image);
		disk.checkRecovers();
	}
	Disk disk;
	interrupt(disk);
	fs::resize_file(disk.image, kDiskSize - 1);
	disk.checkRefuses(Kind::OriginalChanged);
}

TEST_CASE("COW: an image changed under a running Mac is not written")
{
	Disk disk;
	auto cow = disk.open();
	disk.makeChanges(*cow);
	cow->finishChecksum();
#ifndef _WIN32 // where the lock stops everybody
	Patch(disk.image, 0, {1, 2, 3});
	const Bytes changed = ReadWhole(disk.image);
	const auto result = cow->flush();
	REQUIRE_FALSE(result);
	CHECK(result.error().kind == Kind::OriginalChanged);
	CHECK(ReadWhole(disk.image) == changed);
	CHECK(disk.cowCount() == 1);
#endif
}

/* ── Not the same file ────────────────────────────────── */

namespace
{

/* A copy, with the date of the original as cp -p and our own copies keep it */
void CopyWithDate(const fs::path &from, const fs::path &to)
{
	WaitForNewTime();
	const auto date = fs::last_write_time(from);
	fs::copy_file(from, to);
	fs::last_write_time(to, date);
}

} // namespace

TEST_CASE("COW: changes are not applied to a copy of a missing image")
{
	/* Every user's disk starts as a copy of a shipped one */
	for (const bool withChecksum : {false, true})
	{
		CAPTURE(withChecksum);
		Disk disk;
		const fs::path original = disk.image;
		const fs::path copy = disk.folder.path / "template.img";
		CopyWithDate(disk.image, copy);
		/* Only one thing in common: the date, or the contents */
		if (withChecksum) Disk::age(copy);
		const fs::path path = disk.crash(withChecksum);

		/* While the original is there, the copy is just another image */
		const auto result = CowFile::recover(copy, disk.cows);
		REQUIRE(result);
		CHECK(result->flushed == 0);
		CHECK(result->leftAlone.empty());
		CHECK(CowFile::open(copy, disk.cows, CowMode::Discard).value()->discard());

		fs::remove(original);
		disk.image = copy;
		disk.checkRefuses(Kind::OtherFile);
		const std::string message = disk.recover().error().message;
		CAPTURE(message);
		CHECK(message.find("template.img") != std::string::npos);
		CHECK(message.find(path.filename().string()) != std::string::npos);

		/* The user's way out */
		CHECK(disk.recover().error().leftover == path);
		const Bytes before = ReadWhole(copy);
		REQUIRE(CowFile::discardLeftover(copy, path));
		CHECK(disk.cowCount() == 0);
		CHECK(ReadWhole(copy) == before);
		CHECK(disk.open()->flush());
	}
}

TEST_CASE("COW: changes are not applied to a fresh copy at the same place")
{
	/* The user resets a disk after a crash */
	Disk disk;
	const fs::path shipped = disk.folder.path / "shipped.img";
	CopyWithDate(disk.image, shipped);
	const fs::path path = disk.crash();
	fs::remove(disk.image);
	CopyWithDate(shipped, disk.image);

	disk.checkRefuses(Kind::OtherFile);
	const std::string message = disk.recover().error().message;
	CAPTURE(message);
	CHECK(message.find("disk.img") != std::string::npos);
	CHECK(message.find(path.filename().string()) != std::string::npos);
	CHECK(CowFile::reopen(path).error().kind == Kind::OtherFile);
}

TEST_CASE("COW: a renamed image is known from its copies")
{
	Disk disk;
	disk.crash();
	/* Even half-written, and with a copy at its old place */
	{
		const auto interruption = Interruption::killAt(3); // state, sync, one run
		CHECK_THROWS_AS((void)disk.recover(), Killed);
	}
	const fs::path old = disk.image;
	disk.image = disk.folder.path / "renamed.img";
	fs::rename(old, disk.image);
	CopyWithDate(disk.image, old);
	const Bytes copy = ReadWhole(old);
	disk.checkRecovers();
	CHECK(ReadWhole(old) == copy);
}

TEST_CASE("COW: changes left for another file can be discarded, but not usable ones")
{
	Disk disk;
	const fs::path copy = disk.folder.path / "copy.img";
	const fs::path away = disk.folder.path / "away.img";
	CopyWithDate(disk.image, copy);
	{
		auto cow = disk.open();
		disk.makeChanges(*cow);
		CHECK(CowFile::discardLeftover(copy, cow->path()).error().kind == Kind::InUse);
	}
	const fs::path path = fs::directory_iterator(disk.cows)->path();
	const auto isKept = [&](const fs::path &image)
	{
		const auto result = CowFile::discardLeftover(image, path);
		return !result && result.error().kind == Kind::NotAllowed && disk.cowCount() == 1;
	};
	CHECK(isKept(disk.image)); // its own image
	CHECK(isKept(copy));	   // that image is still there

	/* It came back between the question and the answer */
	fs::rename(disk.image, away);
	CHECK(CowFile::recover(copy, disk.cows).error().leftover == path);
	fs::rename(away, disk.image);
	CHECK(isKept(copy));

	/* Replaced, even by an image of another size */
	fs::rename(disk.image, away);
	WriteWhole(disk.image, Pattern(kPiece, 9));
	CHECK(disk.recover().error().leftover == path);
	REQUIRE(CowFile::discardLeftover(disk.image, path));
	CHECK(ReadWhole(disk.image) == Pattern(kPiece, 9));
	CHECK(disk.cowCount() == 0);
	CHECK(CowFile::discardLeftover(disk.image, path)); // nothing left is fine
}

TEST_CASE("COW: changes can be discarded if the image was changed since")
{
	/* Even half-written: no other file can complete it any more */
	for (const bool isHalfWritten : {false, true})
	{
		CAPTURE(isHalfWritten);
		Disk disk;
		const fs::path path = disk.crash();
		if (isHalfWritten)
		{
			const auto interruption = Interruption::killAt(3); // state, sync, one run
			CHECK_THROWS_AS((void)disk.recover(), Killed);
		}
		CHECK(CowFile::discardLeftover(disk.image, path).error().kind == Kind::NotAllowed);

		const Bytes changed = Pattern(isHalfWritten ? kDiskSize - 1 : kDiskSize, 9);
		WriteWhole(disk.image, changed); // the same file
		Disk::age(disk.image, -1);
		const auto refused = disk.recover();
		REQUIRE_FALSE(refused);
		CHECK(refused.error().kind == Kind::OriginalChanged);
		CHECK(refused.error().leftover == path);
		REQUIRE(CowFile::discardLeftover(disk.image, path));
		CHECK(disk.cowCount() == 0);
		CHECK(disk.open()->flush());
		CHECK(ReadWhole(disk.image) == changed);
	}
}

TEST_CASE("COW: an image that may be the half-written one is refused")
{
	Disk disk;
	const fs::path path = disk.crash();
	{
		const auto interruption = Interruption::killAt(3); // state, sync, one run
		CHECK_THROWS_AS((void)disk.recover(), Killed);
	}
	REQUIRE_FALSE(disk.imageIsRight());
	const fs::path original = disk.image;
	const fs::path moved = disk.folder.path / "moved.img";
	const fs::path smaller = disk.folder.path / "smaller.img";
	fs::copy_file(original, moved); // as to another volume
	WriteWhole(smaller, Pattern(kPiece, 1));

	/* While the original is there, it is just another image */
	REQUIRE(CowFile::recover(moved, disk.cows));
	fs::remove(original);
	disk.image = moved;
	disk.checkRefuses(Kind::Incomplete);
	const CowError error = disk.recover().error();
	CAPTURE(error.message);
	CHECK(error.message.find("moved.img") != std::string::npos);
	CHECK(error.message.find("may be incomplete") != std::string::npos);
	CHECK(error.leftover == path);
	/* Never used as it is */
	const auto forced = CowFile::recover(moved, disk.cows, IfOtherFile::LeaveAlone);
	REQUIRE_FALSE(forced);
	CHECK(forced.error().kind == Kind::Incomplete);

	/* Others can't be it: one of another size, or with other contents */
	const fs::path sameSize = disk.folder.path / "same_size.img";
	WriteWhole(sameSize, Pattern(kDiskSize, 9));
	for (const fs::path &image : {smaller, sameSize})
	{
		CAPTURE(image.string());
		const auto other = CowFile::recover(image, disk.cows);
		REQUIRE(other);
		REQUIRE(other->leftAlone.size() == 1);
		CHECK(other->leftAlone[0].kind == Kind::OriginalMissing);
		CHECK(other->leftAlone[0].message.find("only they can complete it") != std::string::npos);
		CHECK(CowFile::open(image, disk.cows, CowMode::Flush).value()->flush());
	}

	/* Back at its old place, but it is still not the same file */
	fs::copy_file(moved, original);
	disk.image = original;
	disk.checkRefuses(Kind::Incomplete);
}

TEST_CASE("COW: a fresh copy is whole, even after an interrupted flush")
{
	for (const bool isSamePlace : {false, true})
	{
		CAPTURE(isSamePlace);
		Disk disk;
		const fs::path shipped = disk.folder.path / "shipped.img";
		CopyWithDate(disk.image, shipped);
		const fs::path path = disk.crash();
		{
			const auto interruption = Interruption::killAt(3); // state, sync, one run
			CHECK_THROWS_AS((void)disk.recover(), Killed);
		}
		fs::remove(disk.image);
		if (!isSamePlace) disk.image = disk.folder.path / "fresh.img";
		CopyWithDate(shipped, disk.image);

		disk.checkRefuses(Kind::OtherFile);
		CHECK(disk.recover().error().message.find("incomplete") == std::string::npos);
		REQUIRE(CowFile::recover(disk.image, disk.cows, IfOtherFile::LeaveAlone));
	}
}

TEST_CASE("COW: a fresh copy can be used while the old changes are kept")
{
	for (const bool isSamePlace : {false, true})
	{
		CAPTURE(isSamePlace);
		Disk disk;
		const fs::path shipped = disk.folder.path / "shipped.img";
		CopyWithDate(disk.image, shipped);
		const fs::path old = disk.crash();
		const Bytes oldChanges = ReadWhole(old);
		fs::remove(disk.image);
		if (!isSamePlace) disk.image = disk.folder.path / "fresh.img";
		CopyWithDate(shipped, disk.image);
		disk.contents = ReadWhole(shipped);

		const auto recover = [&]
		{
			auto result = CowFile::recover(disk.image, disk.cows, IfOtherFile::LeaveAlone);
			REQUIRE_MESSAGE(result, (result ? "" : result.error().message));
			REQUIRE(result->leftAlone.size() == 1);
			CHECK(result->leftAlone[0].leftover == old);
			return std::move(*result);
		};
		auto recovery = recover();
		CHECK(recovery.leftAlone[0].kind == Kind::OtherFile);
		CHECK(recovery.flushed == 0);
		CHECK(CowFile::open(disk.image, disk.cows, CowMode::Flush).error().kind ==
			  Kind::NeedsRecovery);
		{
			auto cow =
				CowFile::open(disk.image, disk.cows, CowMode::Flush, recovery.leftAlone).value();
			CHECK(ReadDisk(*cow) == disk.contents);
			disk.write(*cow, 3 * kPiece, Pattern(kPiece, 8));
			cow->finishChecksum();
		} // killed too

		/* Its own changes are added, and never the old ones */
		recovery = recover();
		CHECK(recovery.flushed == 1);
		CHECK(disk.imageIsRight());
		CHECK(ReadWhole(old) == oldChanges);
		CHECK(disk.cowCount() == 1);
	}
}

TEST_CASE("COW: only another file is used as it is")
{
	Disk disk;
	disk.crash();
	SUBCASE("the right one gets its changes")
	{
		REQUIRE(CowFile::recover(disk.image, disk.cows, IfOtherFile::LeaveAlone));
		CHECK(disk.imageIsRight());
		CHECK(disk.cowCount() == 0);
	}
	SUBCASE("the right one, but changed, is refused")
	{
		Patch(disk.image, 9 * kPiece, {1, 2, 3});
		Disk::age(disk.image, -1);
		const auto result = CowFile::recover(disk.image, disk.cows, IfOtherFile::LeaveAlone);
		REQUIRE_FALSE(result);
		CHECK(result.error().kind == Kind::OriginalChanged);
		CHECK(disk.cowCount() == 1);
	}
}

TEST_CASE("COW: several emulators start on fresh copies at once")
{
	/* One of them looking at the old changes doesn't stop the others */
	Disk disk;
	const fs::path fresh = disk.folder.path / "fresh.img";
	CopyWithDate(disk.image, fresh);
	const fs::path old = disk.crash();
	fs::remove(disk.image);
	const auto other = storage::HostFile::open(old, storage::HostFile::Access::ReadWrite,
											   storage::HostFile::Lock::Exclusive);
	REQUIRE(other);
	CHECK(disk.cowCount() == 1);
	const auto result = CowFile::recover(fresh, disk.cows, IfOtherFile::LeaveAlone);
	REQUIRE_MESSAGE(result, (result ? "" : result.error().message));
	CHECK(result->leftAlone.size() == 1);
}

TEST_CASE("COW: changes whose image is missing can be discarded")
{
	Disk disk;
	const fs::path path = disk.crash();
	const fs::path other = disk.folder.path / "other.img";
	const fs::path away = disk.folder.path / "away.img";
	WriteWhole(other, Pattern(kPiece, 9));
	fs::rename(disk.image, away);
	const auto result = CowFile::recover(other, disk.cows);
	REQUIRE(result);
	REQUIRE(result->leftAlone.size() == 1);
	CHECK(result->leftAlone[0].leftover == path);

	/* It came back between the question and the answer */
	fs::rename(away, disk.image);
	CHECK(CowFile::discardLeftover(other, path).error().kind == Kind::NotAllowed);
	CHECK(disk.cowCount() == 1);

	fs::remove(disk.image);
	REQUIRE(CowFile::discardLeftover(other, path));
	CHECK(disk.cowCount() == 0);
	CHECK(ReadWhole(other) == Pattern(kPiece, 9));
}

TEST_CASE("COW: a file without changes is not kept for a missing image")
{
	Disk disk;
	const fs::path other = disk.folder.path / "other.img";
	WriteWhole(other, Pattern(kPiece, 1));
	auto cow = disk.open();
	std::error_code ec;
	if (!fs::remove(disk.image, ec)) return; // Windows, as it is open
	const auto running = CowFile::recover(other, disk.cows);
	REQUIRE(running);
	CHECK(running->leftAlone.empty());
	CHECK(disk.cowCount() == 1);
	cow.reset(); // killed
	const auto result = CowFile::recover(other, disk.cows);
	REQUIRE(result);
	CHECK(result->leftAlone.empty());
	CHECK(disk.cowCount() == 0);
}

/* ── USB sticks ───────────────────────────────────────── */

namespace
{

/* Takes out the disk that has the temporary folder, and puts it back.  False
   if we can't here: see run_usb_tests.sh. */
bool Remount()
{
	const char *command = std::getenv("MAXIVMAC_TEST_REMOUNT");
	if (command == nullptr) return false;
	REQUIRE(std::system(command) == 0);
	return true;
}

} // namespace

TEST_CASE("COW: USB stick taken out after a crash")
{
	Disk disk;
	disk.crash();
	if (!Remount()) return;
	disk.checkRecovers();
}

TEST_CASE("COW: USB stick with images copied together")
{
	/* FAT counts in steps of 10 ms or 2 s: everything but the contents is the same */
	Disk disk;
	const fs::path other = disk.folder.path / "other.img";
	const Bytes contents = Pattern(kDiskSize, 9);
	WriteWhole(other, contents);
	fs::last_write_time(other, fs::last_write_time(disk.image));
	disk.crash();
	if (!Remount()) return;

	fs::remove(disk.image);
	const auto result = CowFile::recover(other, disk.cows);
	REQUIRE(result);
	CHECK(result->flushed == 0);
	CHECK(result->leftAlone.size() == 1);
	CHECK(ReadWhole(other) == contents);
}

TEST_CASE("COW: USB stick with a renamed image")
{
	/* Recognised or refused, depending on the system, but never lost */
	Disk disk;
	const fs::path path = disk.crash();
	if (!Remount()) return;
	const Bytes before = ReadWhole(disk.image);
	const fs::path renamed = disk.folder.path / "renamed.img";
	fs::rename(disk.image, renamed);
	disk.image = renamed;
	const auto result = disk.recover();
	if (result)
		CHECK(disk.imageIsRight());
	else
	{
		CHECK(result.error().leftover == path);
		CHECK(ReadWhole(renamed) == before);
		CHECK(disk.cowCount() == 1);
	}
}

/* ── Hosts that refuse ────────────────────────────────── */

TEST_CASE("COW: the folder of the COW files is full")
{
	Disk disk;
	{
		const auto interruption = Interruption::fullDisk(disk.cows);
		CHECK_FALSE(CowFile::open(disk.image, disk.cows, CowMode::Flush));
	}
	CHECK(disk.cowCount() == 0);

	auto cow = disk.open();
	disk.write(*cow, 0, Pattern(100, 2));
	for (int writesLeft = 0; writesLeft < 6; ++writesLeft)
	{
		CAPTURE(writesLeft);
		const Bytes data = Pattern(3 * kPiece, 3);
		const size_t offset = kPiece * (writesLeft % 2 == 0 ? 2 : 6);
		CowFile::Transfer transfer;
		{
			const auto interruption = Interruption::fullDisk(disk.cows, writesLeft);
			transfer = cow->write(offset, data);
		}
		/* What it says it did is there, and the rest didn't change */
		if (transfer.error) CHECK(transfer.error == std::errc::no_space_on_device);
		std::copy_n(data.begin(), transfer.done,
					disk.contents.begin() + static_cast<std::ptrdiff_t>(offset));
		CHECK(ReadDisk(*cow) == disk.contents);
	}
	disk.makeChanges(*cow);
	REQUIRE(cow->flush());
	CHECK(disk.imageIsRight());
}

TEST_CASE("COW: the disk of the image is full")
{
	Disk disk;
	auto cow = disk.open();
	disk.makeChanges(*cow);
	{
		const auto interruption = Interruption::fullDisk(disk.image, 2);
		const auto result = cow->flush();
		REQUIRE_FALSE(result);
		CHECK(result.error().code == std::errc::no_space_on_device);
	}
	CHECK(ReadDisk(*cow) == disk.contents);
	cow.reset();
	disk.checkRecovers();
}

TEST_CASE("COW: an image that can't be written")
{
	Disk disk;
	const Bytes original = disk.contents;
	const auto setWritable = [&](bool isWritable)
	{
		fs::permissions(disk.image,
						fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
						isWritable ? fs::perm_options::add : fs::perm_options::remove);
	};
	setWritable(false);
	if (storage::HostFile::open(disk.image, storage::HostFile::Access::ReadWrite,
								storage::HostFile::Lock::None))
	{
		MESSAGE("skipped: this user can write everything");
		return;
	}
	{
		/* A locked disk, that several can use */
		auto cow = disk.open();
		auto other = disk.open();
		CHECK(cow->isReadOnly());
		CHECK(ReadDisk(*cow) == original);
		CHECK(cow->write(0, Bytes(10)).done == 0);
		CHECK(cow->write(0, Bytes(10)).error);
		CHECK(cow->setMode(CowMode::Discard).error().kind == Kind::NotAllowed);
		CHECK(cow->flush());
		CHECK(other->flush());
	}
	{
		auto cow = disk.open(CowMode::Discard);
		CHECK_FALSE(cow->isReadOnly());
		disk.makeChanges(*cow);
		CHECK(cow->setMode(CowMode::Flush).error().kind == Kind::Failed);
		CHECK(cow->mode() == CowMode::Discard);
		CHECK(ReadDisk(*cow) == disk.contents);
		CHECK(cow->discard());
	}
	CHECK(ReadWhole(disk.image) == original);

	/* Changes can't go to an image that became read-only, but aren't lost */
	disk.contents = original;
	setWritable(true);
	disk.crash();
	setWritable(false);
	disk.checkRefuses(Kind::Failed);
	setWritable(true);
	disk.checkRecovers();
}

/* ── Damaged COW files ────────────────────────────────── */

TEST_CASE("COW: a file that was cut off is never applied")
{
	const auto fullSize = []
	{
		Disk disk;
		return fs::file_size(disk.crash());
	}();
	for (uint64_t size = 1; size < fullSize; size += 1021)
	{
		CAPTURE(size);
		Disk disk;
		const Bytes original = disk.contents;
		const fs::path path = disk.crash();
		fs::resize_file(path, size);
		if (size >= kPiece)
			disk.checkRefuses(Kind::Damaged);
		else
		{
			/* We can't know whose it was, but we say so */
			const auto result = disk.recover();
			REQUIRE(result);
			REQUIRE(result->leftAlone.size() == 1);
			CHECK(result->leftAlone[0].kind == Kind::Damaged);
		}
		CHECK_FALSE(CowFile::reopen(path));
		CHECK(ReadWhole(disk.image) == original);
		CHECK(disk.cowCount() == 1);
	}
}

TEST_CASE("COW: a damaged header")
{
	/* Magic, version, mode, state, disk size, date, checksum, path */
	for (const size_t offset : {0, 8, 12, 16, 40, 48, 60, 96, 260, 4000})
	{
		CAPTURE(offset);
		Disk disk;
		const Bytes original = disk.contents;
		const fs::path path = disk.crash();
		Patch(path, offset, {static_cast<uint8_t>(ReadWhole(path)[offset] ^ 2)});
		const auto result = disk.recover();
		REQUIRE(result);
		CHECK(result->flushed == 0);
		REQUIRE(result->leftAlone.size() == 1);
		CHECK(result->leftAlone[0].kind == Kind::Damaged);
		CHECK(CowFile::reopen(path).error().kind == Kind::Damaged);
		CHECK(ReadWhole(disk.image) == original);
		CHECK(disk.cowCount() == 1);
	}
}

TEST_CASE("COW: a damaged table")
{
	const Bytes tooFar = {0xff, 0xff, 0xff, 0x7f};
	const Bytes twice = {1, 0, 0, 0}; // the place of the first change
	for (const Bytes &entry : {tooFar, twice})
	{
		Disk disk;
		const fs::path path = disk.crash();
		Patch(path, kPiece + 3 * 4, entry);
		CHECK(CowFile::reopen(path).error().kind == Kind::Damaged);
		disk.checkRefuses(Kind::Damaged);
	}
}

/* ── Large disks ──────────────────────────────────────── */

TEST_CASE("COW: a disk above 4 GB")
{
	Disk disk;
	constexpr uint64_t kSize = (5ull << 30) + 1000;
	if (!MakeSparse(disk.image, kSize))
	{
		MESSAGE("skipped: no sparse files here");
		return;
	}
	const uint64_t at = (4ull << 30) + 5 * kPiece - 50;
	const Bytes data = Pattern(100, 2);
	Bytes buffer(100);
	{
		auto cow = disk.open();
		CHECK(cow->size() == kSize);
		CHECK(cow->write(at, data).done == 100);
		CHECK(cow->write(kSize - 100, data).done == 100);
		CHECK(cow->read(at, buffer).done == 100);
		CHECK(buffer == data);
		REQUIRE(cow->flush());
	}
	auto cow = disk.open(CowMode::Discard);
	for (const uint64_t offset : {at, kSize - 100})
	{
		CHECK(cow->read(offset, buffer).done == 100);
		CHECK(buffer == data);
	}
	/* Where it would be with 32 bits: still the image of before */
	CHECK(cow->read(5 * kPiece - 50, buffer).done == 100);
	CHECK(std::equal(buffer.begin(), buffer.end(), disk.contents.begin() + 5 * kPiece - 50));
}

TEST_CASE("COW: a COW file above 4 GB")
{
	/* Without writing that much: a table entry that says so, in a file with
	   nothing before it */
	Disk disk;
	fs::path path;
	{
		auto cow = disk.open();
		path = cow->path();
	}
	constexpr uint32_t kPlace = 1'100'000;
	constexpr uint64_t kOffset = (uint64_t{kPlace} + 1) * kPiece; // after header and table
	static_assert(kOffset > (4ull << 30));
	if (!MakeSparse(path, kOffset + kPiece))
	{
		MESSAGE("skipped: no sparse files here");
		return;
	}
	const Bytes piece = Pattern(kPiece, 7);
	{
		auto file = storage::HostFile::open(path, storage::HostFile::Access::ReadWrite,
											storage::HostFile::Lock::Exclusive);
		REQUIRE(file);
		REQUIRE_FALSE(file->write(kOffset, piece));
		const Bytes entry = {kPlace & 255, (kPlace >> 8) & 255, (kPlace >> 16) & 255, 0};
		REQUIRE_FALSE(file->write(kPiece + 3 * 4, entry));
	}
	std::ranges::copy(piece, disk.contents.begin() + 3 * kPiece);

	auto cow = CowFile::reopen(path);
	REQUIRE(cow);
	CHECK(ReadDisk(**cow) == disk.contents);
	disk.makeChanges(**cow);
	CHECK(fs::file_size(path) > kOffset + kPiece);
	CHECK(ReadDisk(**cow) == disk.contents);
	REQUIRE((*cow)->flush());
	CHECK(disk.imageIsRight());
}

/* ── Several users ────────────────────────────────────── */

TEST_CASE("COW: two openings of one image in discard mode")
{
	Disk disk;
	const Bytes original = disk.contents;
	auto first = disk.open(CowMode::Discard);
	auto second = disk.open(CowMode::Discard);
	CHECK(first->write(0, Pattern(kPiece, 2)).done == kPiece);
	CHECK(second->write(100, Pattern(kPiece, 3)).done == kPiece);

	Bytes expected = original;
	std::ranges::copy(Pattern(kPiece, 2), expected.begin());
	CHECK(ReadDisk(*first) == expected);
	REQUIRE(first->discard());

	expected = original;
	std::ranges::copy(Pattern(kPiece, 3), expected.begin() + 100);
	CHECK(ReadDisk(*second) == expected);
	REQUIRE(second->discard());
	CHECK(ReadWhole(disk.image) == original);
	CHECK(disk.cowCount() == 0);
}

TEST_CASE("COW: from flush to discard")
{
	Disk disk;
	const Bytes original = disk.contents;
	auto cow = disk.open();
	disk.makeChanges(*cow);
	REQUIRE(cow->setMode(CowMode::Discard));
	CHECK(cow->mode() == CowMode::Discard);
	CHECK(ReadDisk(*cow) == disk.contents); // the running Mac sees no difference
	disk.write(*cow, 3 * kPiece, Pattern(kPiece, 7));

	/* The image can be shared from now on */
	CHECK(disk.open(CowMode::Discard)->discard());
	CHECK(CowFile::open(disk.image, disk.cows, CowMode::Flush).error().kind == Kind::InUse);

	SUBCASE("closed")
	{
		CHECK(cow->flush().error().kind == Kind::NotAllowed);
		REQUIRE(cow->discard());
	}
	SUBCASE("killed")
	{
		cow.reset();
		const auto result = disk.recover();
		REQUIRE(result);
		CHECK(result->deleted == 1);
	}
	CHECK(ReadWhole(disk.image) == original);
	CHECK(disk.cowCount() == 0);
}

TEST_CASE("COW: from discard to flush")
{
	Disk disk;
	auto cow = disk.open(CowMode::Discard);
	disk.makeChanges(*cow);
	REQUIRE(cow->setMode(CowMode::Flush));
	CHECK(cow->mode() == CowMode::Flush);
	CHECK(CowFile::open(disk.image, disk.cows, CowMode::Discard).error().kind == Kind::InUse);
	disk.write(*cow, 3 * kPiece, Pattern(kPiece, 7));

	SUBCASE("closed")
	{
		REQUIRE(cow->flush());
	}
	SUBCASE("closed, after changing it back and forth")
	{
		REQUIRE(cow->setMode(CowMode::Discard));
		REQUIRE(cow->setMode(CowMode::Flush));
		REQUIRE(cow->flush());
	}
	SUBCASE("killed")
	{
		cow.reset();
		REQUIRE(disk.recover());
	}
	CHECK(disk.imageIsRight());
	CHECK(disk.cowCount() == 0);
}

TEST_CASE("COW: to a copy of the image")
{
	Disk disk;
	const Bytes original = disk.contents;
	const fs::path copy = disk.folder.path / "copy.img";
	fs::copy_file(disk.image, copy);
	auto cow = disk.open(CowMode::Discard);
	const auto other = disk.open(CowMode::Discard); // another Mac with the same template
	disk.makeChanges(*cow);
	REQUIRE(cow->moveToCopy(copy));
	CHECK(cow->mode() == CowMode::Flush);
	CHECK(ReadDisk(*cow) == disk.contents);
	disk.write(*cow, 3 * kPiece, Pattern(kPiece, 7));
	CHECK(CowFile::open(copy, disk.cows, CowMode::Discard).error().kind == Kind::InUse);

	SUBCASE("closed") { REQUIRE(cow->flush()); }
	SUBCASE("killed")
	{
		cow.reset();
		REQUIRE(CowFile::recover(copy, disk.cows));
	}
	CHECK(ReadWhole(copy) == disk.contents);
	CHECK(ReadWhole(disk.image) == original);
	REQUIRE(other->discard());
	CHECK(disk.cowCount() == 0);
}

TEST_CASE("COW: to a copy of the image, refused")
{
	Disk disk;
	const Bytes original = disk.contents;
	const fs::path copy = disk.folder.path / "copy.img";
	WriteWhole(copy, original);
	auto cow = disk.open(CowMode::Discard);
	disk.makeChanges(*cow);
	SUBCASE("it is missing") { CHECK_FALSE(cow->moveToCopy(disk.folder.path / "none.img")); }
	SUBCASE("it has another size")
	{
		WriteWhole(copy, Bytes(kPiece, 1));
		CHECK_FALSE(cow->moveToCopy(copy));
	}
#ifndef _WIN32 // where an open image can't be replaced
	SUBCASE("the image was replaced, so the copy is of another one")
	{
		fs::rename(disk.image, disk.folder.path / "old.img");
		fs::copy_file(copy, disk.image);
		CHECK(cow->moveToCopy(copy).error().kind == Kind::OriginalChanged);
	}
#endif
	SUBCASE("the header can't be written")
	{
		const auto interruption = Interruption::fullDisk(disk.cows);
		CHECK_FALSE(cow->moveToCopy(copy));
	}
	/* The Mac goes on, and nothing is kept */
	CHECK(cow->mode() == CowMode::Discard);
	CHECK(ReadDisk(*cow) == disk.contents);
	REQUIRE(cow->discard());
	CHECK(ReadWhole(disk.image) == original);
}

TEST_CASE("COW: from discard to flush, refused")
{
	Disk disk;
	const Bytes original = disk.contents;
	auto cow = disk.open(CowMode::Discard);
	disk.makeChanges(*cow);
	Kind expected = Kind::InUse;
	std::unique_ptr<CowFile> other;
	SUBCASE("another emulator uses the image")
	{
		other = disk.open(CowMode::Discard);
	}
	SUBCASE("the header can't be written")
	{
		expected = Kind::Failed;
		const auto interruption = Interruption::fullDisk(disk.cows);
		CHECK(cow->setMode(CowMode::Flush).error().kind == expected);
	}
#ifndef _WIN32 // where the lock stops everybody
	SUBCASE("the image was changed")
	{
		expected = Kind::OriginalChanged;
		Disk::age(disk.image, -1);
	}
	SUBCASE("the image was replaced")
	{
		expected = Kind::OriginalMissing;
		fs::rename(disk.image, disk.folder.path / "away.img");
		WriteWhole(disk.image, original);
	}
#endif
	if (expected != Kind::Failed)
	{
		const auto result = cow->setMode(CowMode::Flush);
		REQUIRE_FALSE(result);
		CHECK(result.error().kind == expected);
		CHECK_FALSE(result.error().message.empty());
	}
	/* The Mac goes on, and nothing is written */
	CHECK(cow->mode() == CowMode::Discard);
	CHECK(ReadDisk(*cow) == disk.contents);
	disk.write(*cow, 0, Pattern(100, 9));
	REQUIRE(cow->discard());
	CHECK(ReadWhole(disk.image) == original);
}

TEST_CASE("COW: an image in use is refused")
{
	Disk disk;
	const auto errorOf = [&](CowMode mode)
	{
		const auto cow = CowFile::open(disk.image, disk.cows, mode);
		REQUIRE_FALSE(cow);
		CHECK(cow.error().message.find("in use") != std::string::npos);
		return cow.error().kind;
	};
	{
		auto cow = disk.open(CowMode::Flush);
		CHECK(errorOf(CowMode::Flush) == Kind::InUse);
		CHECK(errorOf(CowMode::Discard) == Kind::InUse);
		CHECK(disk.cowCount() == 1); // the refused ones leave nothing

		/* Its changes are not leftovers */
		disk.makeChanges(*cow);
		const auto result = disk.recover();
		REQUIRE_FALSE(result);
		CHECK(result.error().kind == Kind::InUse);
		CHECK(CowFile::reopen(cow->path()).error().kind == Kind::InUse);
		CHECK(ReadDisk(*cow) == disk.contents);
		REQUIRE(cow->flush());
		CHECK(disk.imageIsRight());
	}
	auto cow = disk.open(CowMode::Discard);
	CHECK(errorOf(CowMode::Flush) == Kind::InUse);
	REQUIRE(cow->discard());
	CHECK(disk.open(CowMode::Flush)->flush());
}

TEST_CASE("COW: another emulator starts while a COW file is being created")
{
	Disk disk;
	const fs::path other = disk.folder.path / "other.img";
	WriteWhole(other, Pattern(kPiece, 9));
	{
		/* Created, but not locked yet: it looks like an abandoned file */
		const auto interruption = Interruption::before(
			storage::HostFileOp::Lock, [&] { CHECK(CowFile::recover(other, disk.cows)); });
		auto cow = disk.open();
		CHECK(fs::exists(cow->path()));
		disk.makeChanges(*cow);
	}
	CHECK(disk.cowCount() == 1);
	disk.checkRecovers();
}

#ifndef _WIN32 // where an open file can't be deleted
TEST_CASE("COW: a file stays locked until it is deleted")
{
	Disk disk;
	disk.open(CowMode::Discard).reset();
	const fs::path path = fs::directory_iterator(disk.cows)->path();
	bool wasLocked = false;
	const auto interruption = Interruption::before(
		storage::HostFileOp::Delete,
		[&]
		{
			const auto file = storage::HostFile::open(path, storage::HostFile::Access::ReadWrite,
													  storage::HostFile::Lock::Exclusive);
			wasLocked = !file && storage::IsInUse(file.error());
		});
	REQUIRE(disk.recover());
	CHECK(wasLocked);
	CHECK(disk.cowCount() == 0);
}
#endif

/* ── Based on another COW file ────────────────────────── */

TEST_CASE("COW: on top of other COW files")
{
	Disk disk;
	const Bytes original = disk.contents;
	std::shared_ptr<CowFile> bottom = disk.open();
	disk.makeChanges(*bottom);
	const Bytes frozen = disk.contents;

	auto opened = CowFile::openOn(bottom, disk.cows);
	REQUIRE(opened);
	std::shared_ptr<CowFile> middle = std::move(*opened);
	CHECK(middle->mode() == CowMode::Discard);
	CHECK(ReadDisk(*middle) == frozen);
	disk.write(*middle, 90, Pattern(kPiece, 11)); // over a changed piece and another
	disk.write(*middle, kDiskSize - 3, Pattern(3, 12));
	const Bytes middleContents = disk.contents;

	auto top = CowFile::openOn(middle, disk.cows);
	auto sibling = CowFile::openOn(middle, disk.cows);
	REQUIRE(top);
	REQUIRE(sibling);
	disk.write(**top, 6 * kPiece + 1, Pattern(kPiece, 13));

	CHECK(ReadDisk(**top) == disk.contents);
	CHECK(ReadDisk(**sibling) == middleContents);
	CHECK(ReadDisk(*middle) == middleContents);
	CHECK(ReadDisk(*bottom) == frozen);
	CHECK(ReadWhole(disk.image) == original);

	/* Frozen, and kept while something needs it */
	CHECK(bottom->write(0, Bytes(10)).done == 0);
	CHECK(bottom->write(0, Bytes(10)).error);
	CHECK(bottom->flush().error().kind == Kind::NotAllowed);
	CHECK(middle->discard().error().kind == Kind::NotAllowed);

	REQUIRE((*top)->discard());
	REQUIRE((*sibling)->discard());
	REQUIRE(middle->discard());
	CHECK(bottom->write(0, Bytes(10)).error); // still
	REQUIRE(bottom->flush());
	CHECK(ReadWhole(disk.image) == frozen);
	CHECK(disk.cowCount() == 0);
	CHECK(CowFile::openOn(bottom, disk.cows).error().kind == Kind::NotAllowed);
}

#ifndef _WIN32
/* As for a checkpoint: the parent keeps it, and the child runs on and ends */
TEST_CASE("COW: a process that ends doesn't release the locks of another")
{
	Disk disk;
	const std::shared_ptr<CowFile> bottom = disk.open();
	disk.makeChanges(*bottom);
	bottom->finishChecksum();
	const Bytes frozen = disk.contents;
	const auto isLocked = [](const fs::path &path)
	{
		const auto file = storage::HostFile::open(path, storage::HostFile::Access::ReadWrite,
												  storage::HostFile::Lock::Exclusive);
		return !file && storage::IsInUse(file.error());
	};

	for (int i = 0; i < 2; ++i)
	{
		const pid_t child = fork();
		REQUIRE(child >= 0);
		if (child == 0)
		{
			/* No CHECK here: the parent reports */
			auto top = CowFile::openOn(bottom, disk.cows);
			const bool isWritten = top && !(*top)->write(0, Pattern(9000, 5)).error;
			const bool isKept = isLocked(disk.image) && isLocked(bottom->path());
			_exit(isWritten && isKept && (*top)->discard() ? 0 : 1);
		}
		int status = -1;
		REQUIRE(waitpid(child, &status, 0) == child);
		CHECK(status == 0);
		CHECK(isLocked(disk.image));
		CHECK(isLocked(bottom->path()));
		CHECK(disk.cowCount() == 1);
		CHECK(ReadDisk(*bottom) == frozen);
	}
	REQUIRE(bottom->flush());
	CHECK(ReadWhole(disk.image) == frozen);
	CHECK_FALSE(isLocked(disk.image));
}
#endif

namespace
{

/* Two COW files on top of the image, closed as by a crash */
struct Chain : Disk
{
	fs::path bottom, top;
	Bytes bottomContents;
	Chain()
	{
		std::shared_ptr<CowFile> first = open();
		makeChanges(*first);
		first->finishChecksum();
		bottom = first->path();
		bottomContents = contents;
		auto second = CowFile::openOn(first, cows);
		REQUIRE(second);
		top = (*second)->path();
		write(**second, 0, Pattern(2 * kPiece, 21));
	}
};

} // namespace

TEST_CASE("COW: a chain found again on the disk")
{
	Chain chain;
	SUBCASE("as it was") {}
	SUBCASE("its original has another name")
	{
		fs::rename(chain.bottom, chain.cows / "renamed.cow");
	}
	{
		auto cow = CowFile::reopen(chain.top);
		REQUIRE_MESSAGE(cow, (cow ? "" : cow.error().message));
		CHECK(ReadDisk(**cow) == chain.contents);
		chain.write(**cow, 5 * kPiece, Pattern(kPiece, 22));
		CHECK(ReadDisk(**cow) == chain.contents);
	}
	auto cow = CowFile::reopen(chain.top);
	REQUIRE(cow);
	CHECK(ReadDisk(**cow) == chain.contents);
}

TEST_CASE("COW: a chain whose original is not the same")
{
	Chain chain;
	SUBCASE("deleted")
	{
		fs::remove(chain.bottom);
		CHECK(CowFile::reopen(chain.top).error().kind == Kind::OriginalMissing);
	}
	SUBCASE("replaced by another COW file")
	{
		fs::remove(chain.bottom);
		const fs::path other = chain.open(CowMode::Discard)->path();
		fs::rename(other, chain.bottom);
		CHECK(CowFile::reopen(chain.top).error().kind == Kind::OriginalMissing);
	}
	SUBCASE("damaged")
	{
		fs::resize_file(chain.bottom, 3 * kPiece);
		CHECK(CowFile::reopen(chain.top).error().kind == Kind::Damaged);
	}
	SUBCASE("on an image that changed")
	{
		Patch(chain.image, 0, {1, 2, 3});
		CHECK(CowFile::reopen(chain.top).error().kind == Kind::OriginalChanged);
	}
}

TEST_CASE("COW: recovery after a crash with a chain")
{
	/* As for "checkpoint": what was written before it is kept */
	Chain chain;
	const auto result = chain.recover();
	REQUIRE(result);
	CHECK(result->flushed == 1);
	CHECK(result->deleted == 1);
	CHECK(ReadWhole(chain.image) == chain.bottomContents);
	CHECK(chain.cowCount() == 0);
}
