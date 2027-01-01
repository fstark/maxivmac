/*
	test_disk_io.cpp — the disk images of the disk driver: opened, refused, discarded,
	flushed.  The library under it has its own tests, in test_cow_file.cpp.
*/

#include "doctest/doctest.h"
#include "config/mac_file.h"
#include "platform/common/disk_io.h"
#include "storage/cow_file.h"
#include "storage/host_file.h"
#include "storage_test_utils.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace storage_test;

/* ── What osglu_common.cpp has in the emulator ────────── */

uint32_t g_sonyWritableMask = 0;
uint32_t g_sonyInsertedMask = 0;
uint32_t g_driveCount = kStandardDrives;
uint32_t g_onTrueTime = 0;
void *g_pbufDat[NumPbufs];

bool FirstFreeDisk(DriveIndex *driveNo)
{
	for (DriveIndex i = 0; i < g_driveCount; ++i)
	{
		if (vSonyIsInserted(i)) continue;
		if (driveNo != nullptr) *driveNo = i;
		return true;
	}
	return false;
}

bool AnyDiskInserted()
{
	return g_sonyInsertedMask != 0;
}

void DiskInsertNotify(DriveIndex driveNo, bool locked)
{
	g_sonyInsertedMask |= 1u << driveNo;
	if (!locked) g_sonyWritableMask |= 1u << driveNo;
}

void DiskEjectedNotify(DriveIndex driveNo)
{
	g_sonyInsertedMask &= ~(1u << driveNo);
	g_sonyWritableMask &= ~(1u << driveNo);
}

tMacErr PbufNew(uint32_t, PbufIndex *)
{
	return tMacErr::miscErr;
}

/* ── Helpers ──────────────────────────────────────────── */

namespace
{

constexpr size_t kDiskSize = 100 * 1024;

struct Drives
{
	TempFolder folder{"maxivmac-disk-io-tests"};
	fs::path cows = folder.path / "cow";
	fs::path image = folder.path / "disk.img";
	std::vector<std::string> questions;

	Drives()
	{
		SetUserDataDirOverride(folder.path.string());
		WriteWhole(image, Pattern(kDiskSize, 1));
		(void)TakeDiskProblems();
	}
	~Drives()
	{
		UnInitDrives();
		SetDiskCheckpoint(0);
		SetDiscardDisks(false);
		SetDiscardQuestion({});
		SetUserDataDirOverride("");
	}
	Drives(const Drives &) = delete;
	Drives &operator=(const Drives &) = delete;

	bool insert(const fs::path &path) const { return Sony_Insert1(path.string().c_str(), false); }
	void answer(bool discard)
	{
		SetDiscardQuestion(
			[this, discard](const std::string &question)
			{
				questions.push_back(question);
				return discard;
			});
	}
	/* Left by an emulator that was killed */
	void crash() const
	{
		auto cow = storage::CowFile::open(image, cows, storage::CowMode::Flush);
		REQUIRE(cow);
		REQUIRE_FALSE((*cow)->write(0, Pattern(512, 2)).error);
	}
	int cowCount() const
	{
		std::error_code ec;
		return static_cast<int>(std::distance(fs::directory_iterator(cows, ec), {}));
	}
};

tMacErr Write(DriveIndex drive, uint32_t start, Bytes data)
{
	return vSonyTransfer(true, data.data(), drive, start, static_cast<uint32_t>(data.size()),
						 nullptr);
}

Bytes Read(DriveIndex drive, uint32_t start, uint32_t count)
{
	Bytes data(count);
	CHECK(vSonyTransfer(false, data.data(), drive, start, count, nullptr) == tMacErr::noErr);
	return data;
}

Bytes StartOf(const fs::path &path)
{
	Bytes bytes = ReadWhole(path);
	bytes.resize(512);
	return bytes;
}

bool Has(const std::string &text, const char *part)
{
	return text.find(part) != std::string::npos;
}

} // namespace

/* ── Tests ────────────────────────────────────────────── */

TEST_CASE("Disk I/O: the image is written when the disk is ejected")
{
	Drives drives;
	REQUIRE(drives.insert(drives.image));
	CHECK(IsDiskMounted(drives.image.string()));
	uint32_t size = 0;
	CHECK(vSonyGetSize(0, &size) == tMacErr::noErr);
	CHECK(size == kDiskSize);
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	CHECK(ReadWhole(drives.image) == Pattern(kDiskSize, 1));

	/* Past the end: the disk doesn't grow, and the user isn't bothered */
	uint32_t done = 0;
	Bytes data = Pattern(1024, 3);
	CHECK(vSonyTransfer(true, data.data(), 0, kDiskSize - 512, 1024, &done) == tMacErr::miscErr);
	CHECK(done == 512);

	SUBCASE("by the Mac")
	{
		CHECK(vSonyEject(0) == tMacErr::noErr);
	}
	SUBCASE("at the end")
	{
		UnInitDrives();
	}
	SUBCASE("by --time-limit")
	{
		FlushDisksOfBlockedProgram();
	}
	UnInitDrives(); // twice is fine
	CHECK(ReadWhole(drives.image).size() == kDiskSize);
	CHECK(StartOf(drives.image) == Pattern(512, 2));
	CHECK(drives.cowCount() == 0);
	CHECK(TakeDiskProblems().empty());

	/* Nothing is there any more, whatever still calls */
	CHECK(Write(0, 0, Pattern(512, 4)) == tMacErr::miscErr);
	CHECK(vSonyGetSize(0, &size) == tMacErr::miscErr);
}

TEST_CASE("Disk I/O: flushed by another thread while the Mac writes")
{
	Drives drives;
	REQUIRE(drives.insert(drives.image));
	/* Sectors with their number, until the disk is taken away */
	uint32_t written = 0;
	std::thread flusher;
	while (written < 1'000'000)
	{
		const uint32_t sector = written % (kDiskSize / 512);
		if (Write(0, sector * 512, Bytes(512, static_cast<uint8_t>(written))) != tMacErr::noErr)
			break;
		if (++written == 1000) flusher = std::thread(FlushDisksOfBlockedProgram);
	}
	flusher.join();
	REQUIRE(written < 1'000'000);

	const Bytes image = ReadWhole(drives.image);
	const uint32_t sectors = kDiskSize / 512;
	for (uint32_t i = written - sectors; i < written; ++i)
		REQUIRE(image[size_t{i % sectors} * 512] == static_cast<uint8_t>(i));
	CHECK(drives.cowCount() == 0);
}

TEST_CASE("Disk I/O: a deleted disk leaves nothing")
{
	Drives drives;
	REQUIRE(drives.insert(drives.image));
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	CHECK(vSonyEjectDelete(0) == tMacErr::noErr);
	CHECK_FALSE(fs::exists(drives.image));
	CHECK(drives.cowCount() == 0);
}

TEST_CASE("Disk I/O: what a crash left is added when the disk is inserted")
{
	Drives drives;
	drives.crash();
	REQUIRE(drives.insert(drives.image));
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	CHECK(StartOf(drives.image) == Pattern(512, 2));
}

TEST_CASE("Disk I/O: one disk in two drives is refused")
{
	Drives drives;
	REQUIRE(drives.insert(drives.image));
	CHECK_FALSE(drives.insert(drives.image));
	CHECK(Has(TakeDiskProblems(), "already in use"));
}

TEST_CASE("Disk I/O: the user is asked about changes that can't be added")
{
	Drives drives;
	drives.crash();
	const char *expected = nullptr;
	bool isRefusedWithoutWindow = false;
	SUBCASE("the image was changed")
	{
		/* A later date: Windows counts in steps of 16 ms, and this takes less */
		const auto date = fs::last_write_time(drives.image);
		WriteWhole(drives.image, Pattern(kDiskSize, 9));
		fs::last_write_time(drives.image, date + std::chrono::hours(1));
		expected = "loses that session";
		isRefusedWithoutWindow = true;
	}
	SUBCASE("they are for another file")
	{
		fs::rename(drives.image, drives.folder.path / "away.img");
		WriteWhole(drives.image, Pattern(kDiskSize, 9));
		expected = "Discard deletes these changes";
	}

	/* Without a window: a message, which says what to delete */
	if (isRefusedWithoutWindow)
	{
		CHECK_FALSE(drives.insert(drives.image));
		const std::string problem = TakeDiskProblems();
		CHECK(Has(problem, "delete '"));
		CHECK(Has(problem, ".cow"));
	}

	drives.answer(false);
	CHECK_FALSE(drives.insert(drives.image));
	REQUIRE(drives.questions.size() == 1);
	CHECK(Has(drives.questions[0], expected));
	CHECK(Has(drives.questions[0], "disk.img"));
	CHECK(TakeDiskProblems().empty()); // the user has seen it
	CHECK(drives.cowCount() == 1);
	CHECK_FALSE(AnyDiskInserted());

	drives.answer(true);
	REQUIRE(drives.insert(drives.image));
	CHECK(drives.questions.size() == 2);
	CHECK(Read(0, 0, 512) == Pattern(512, 9));
	CHECK(vSonyEject(0) == tMacErr::noErr);
	CHECK(ReadWhole(drives.image) == Pattern(kDiskSize, 9));
	CHECK(drives.cowCount() == 0);
}

TEST_CASE("Disk I/O: without a window, a fresh copy of a disk is used as it is")
{
	Drives drives;
	drives.crash();
	fs::rename(drives.image, drives.folder.path / "away.img");
	WriteWhole(drives.image, Pattern(kDiskSize, 9));
	for (const uint32_t seed : {3u, 4u}) // and again at the next run
	{
		REQUIRE(drives.insert(drives.image));
		CHECK(TakeDiskProblems().empty()); // only a warning
		CHECK(Write(0, 0, Pattern(512, seed)) == tMacErr::noErr);
		CHECK(vSonyEject(0) == tMacErr::noErr);
		CHECK(StartOf(drives.image) == Pattern(512, seed));
		CHECK(drives.cowCount() == 1);
	}
	/* The old changes are for the old file, wherever it is */
	REQUIRE(drives.insert(drives.folder.path / "away.img"));
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	CHECK(vSonyEject(0) == tMacErr::noErr);
	CHECK(drives.cowCount() == 0);
}

TEST_CASE("Disk I/O: other problems are not a question")
{
	Drives drives;
	drives.answer(true);
	CHECK_FALSE(drives.insert(drives.folder.path / "nothing.img"));
	CHECK(Has(TakeDiskProblems(), "No such file"));
	CHECK_FALSE(drives.insert(drives.folder.path));
	CHECK(Has(TakeDiskProblems(), "can't be opened"));
	CHECK_FALSE(Sony_Insert1("nothing.img", true));
	CHECK(TakeDiskProblems().empty());

	/* A damaged table: the changes were for this disk, but can't be read */
	drives.crash();
	const fs::path cow = fs::directory_iterator(drives.cows)->path();
	Bytes bytes = ReadWhole(cow);
	bytes[4096] = 0xff;
	WriteWhole(cow, bytes);
	CHECK_FALSE(drives.insert(drives.image));
	CHECK(Has(TakeDiskProblems(), "delete that file"));
	CHECK(drives.questions.empty());
}

TEST_CASE("Disk I/O: the user hears of a disk that can't be written, once")
{
	Drives drives;
	REQUIRE(drives.insert(drives.image));
	{
		const auto interruption = Interruption::fullDisk(drives.cows);
		CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::miscErr);
		CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::miscErr);
	}
	const std::string problem = TakeDiskProblems();
	CHECK(Has(problem, "can't be kept"));
	CHECK(problem.find("can't be kept") == problem.rfind("can't be kept"));

	/* A flush that fails: nothing is lost, and the next mount does it */
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	{
		const auto interruption = Interruption::fullDisk(drives.image);
		CHECK(vSonyEject(0) == tMacErr::noErr);
	}
	CHECK(Has(TakeDiskProblems(), "was not updated"));
	CHECK(drives.cowCount() == 1);
	REQUIRE(drives.insert(drives.image));
	CHECK(StartOf(drives.image) == Pattern(512, 2));
}

TEST_CASE("Disk I/O: a missing image is reported once")
{
	Drives drives;
	drives.crash();
	const fs::path other = drives.folder.path / "other.img";
	WriteWhole(other, Pattern(4096, 5));
	fs::remove(drives.image);
	for (const bool isFirst : {true, false})
	{
		REQUIRE(drives.insert(other));
		CHECK(Has(TakeDiskProblems(), "is missing") == isFirst);
		CHECK(vSonyEject(0) == tMacErr::noErr);
	}
	CHECK(drives.cowCount() == 1);
}

TEST_CASE("Disk I/O: the user is asked about changes whose image is missing")
{
	Drives drives;
	drives.crash();
	const fs::path other = drives.folder.path / "other.img";
	WriteWhole(other, Pattern(4096, 5));
	fs::remove(drives.image);
	bool discard = false;
	SUBCASE("cancel") {}
	SUBCASE("discard")
	{
		discard = true;
	}
	drives.answer(discard);
	/* The other disk is mounted anyway, and the question comes once in a run */
	for (int i = 0; i < 2; ++i)
	{
		REQUIRE(drives.insert(other));
		CHECK(vSonyEject(0) == tMacErr::noErr);
	}
	REQUIRE(drives.questions.size() == 1);
	CHECK(Has(drives.questions[0], "disk.img"));
	CHECK(Has(drives.questions[0], "is missing"));
	CHECK(TakeDiskProblems().empty());
	CHECK(drives.cowCount() == (discard ? 0 : 1));
	CHECK(ReadWhole(other) == Pattern(4096, 5));
}

TEST_CASE("Disk I/O: in discard mode the image never changes")
{
	Drives drives;
	const Bytes original = ReadWhole(drives.image);
	SetDiscardDisks(true);
	REQUIRE(drives.insert(drives.image));
	SetDiscardDisks(false);
	REQUIRE(MountedDisks().size() == 1);
	CHECK(MountedDisks()[0].name == "disk.img");
	CHECK_FALSE(MountedDisks()[0].keepsChanges);
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);

	/* Ejected and put back, as a restart does: the changes are still there */
	CHECK(vSonyEject(0) == tMacErr::noErr);
	CHECK(MountedDisks().empty());
	REQUIRE(drives.insert(drives.image));
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	CHECK_FALSE(MountedDisks()[0].keepsChanges);

	SUBCASE("at the end")
	{
		UnInitDrives();
	}
	SUBCASE("ejected, then the end")
	{
		CHECK(vSonyEject(0) == tMacErr::noErr);
		UnInitDrives();
	}
	SUBCASE("by --time-limit")
	{
		FlushDisksOfBlockedProgram();
	}
	SUBCASE("deleted by the Mac")
	{
		CHECK(vSonyEjectDelete(0) == tMacErr::noErr);
	}
	UnInitDrives();
	CHECK(ReadWhole(drives.image) == original);
	CHECK(drives.cowCount() == 0);
	CHECK(TakeDiskProblems().empty());

	/* The next Mac starts from the image */
	REQUIRE(drives.insert(drives.image));
	CHECK(MountedDisks()[0].keepsChanges);
	CHECK(Read(0, 0, 512) == Pattern(512, 1));
}

TEST_CASE("Disk I/O: keep or discard the changes of a mounted disk")
{
	Drives drives;
	const Bytes original = ReadWhole(drives.image);
	REQUIRE(drives.insert(drives.image));
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	CHECK(SetKeepsChanges(0, true).empty()); // already
	CHECK(SetKeepsChanges(0, false).empty());
	CHECK_FALSE(MountedDisks()[0].keepsChanges);
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	SUBCASE("off")
	{
		UnInitDrives();
		CHECK(ReadWhole(drives.image) == original);
	}
	SUBCASE("off, then on after a restart")
	{
		CHECK(vSonyEject(0) == tMacErr::noErr);
		REQUIRE(drives.insert(drives.image));
		CHECK(SetKeepsChanges(0, true).empty());
		CHECK(MountedDisks()[0].keepsChanges);
		CHECK(vSonyEject(0) == tMacErr::noErr);
		CHECK(StartOf(drives.image) == Pattern(512, 2));
	}
	CHECK(drives.cowCount() == 0);
	CHECK(Has(SetKeepsChanges(5, true), "no disk"));
	CHECK(Has(SetKeepsChanges(static_cast<DriveIndex>(g_driveCount), true), "no disk"));
}

TEST_CASE("Disk I/O: why the changes to a disk can't be kept")
{
	Drives drives;
	SetDiscardDisks(true);
	const char *expected = nullptr;
	std::unique_ptr<storage::CowFile> other;
	fs::path image = drives.image;
	SUBCASE("another emulator uses it")
	{
		other = *storage::CowFile::open(image, drives.cows, storage::CowMode::Discard);
		expected = "is in use by another program";
	}
	SUBCASE("it is a shipped disk")
	{
		SetDiscardDisks(false); // it is never written, even without
		const fs::path data = drives.folder.path / "data";
		fs::create_directories(data / "disks");
		fs::create_directories(data / "debug");
		WriteWhole(data / "debug" / "traps.def", {});
		WriteWhole(data / ".installed", {});
		image = data / "disks" / "disk.img";
		fs::copy_file(drives.image, image);
		SetDataDirOverride(data.string());
		expected = "comes with maxivmac";
	}
	REQUIRE(drives.insert(image));
	SetDiscardDisks(false);
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	const std::string reason = SetKeepsChanges(0, true);
	SetDataDirOverride("");
	CAPTURE(reason);
	CHECK(Has(reason, expected));
	CHECK(Has(reason, "\"disk.img\" can't be kept"));
	CHECK_FALSE(MountedDisks()[0].keepsChanges);
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	UnInitDrives();
	CHECK(ReadWhole(image) == Pattern(kDiskSize, 1));
}

TEST_CASE("Disk I/O: what the Mac did with a template is kept in a copy")
{
	Drives drives;
	const fs::path from = drives.folder.path / "from", to = drives.folder.path / "to";
	fs::create_directories(from);
	fs::copy_file(drives.image, from / "disk.img");
	fs::copy(from, to);
	SetDiscardDisks(true);
	REQUIRE(drives.insert(from / "disk.img"));
	REQUIRE(drives.insert(drives.image)); // elsewhere: it stays as it is
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	CHECK(MoveDisksToCopy(from.string(), to.string()).problem.empty());
	CHECK(MountedDisks()[0].keepsChanges);
	CHECK_FALSE(MountedDisks()[1].keepsChanges);
	CHECK(Write(0, 512, Pattern(512, 3)) == tMacErr::noErr);

	/* A Mac that restarts asks for the old one */
	CHECK(vSonyEject(0) == tMacErr::noErr);
	REQUIRE(drives.insert(from / "disk.img"));
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	CHECK(Write(0, 1024, Pattern(512, 4)) == tMacErr::noErr);
	UnInitDrives();
	SetDiscardDisks(false);

	Bytes expected = Pattern(kDiskSize, 1);
	for (int i = 0; i < 3; i++)
		std::ranges::copy(Pattern(512, static_cast<uint8_t>(2 + i)), expected.begin() + i * 512);
	CHECK(ReadWhole(to / "disk.img") == expected);
	CHECK(ReadWhole(from / "disk.img") == Pattern(kDiskSize, 1));
	CHECK(ReadWhole(drives.image) == Pattern(kDiskSize, 1));
	CHECK(drives.cowCount() == 0);
}

TEST_CASE("Disk I/O: the Tool Disk is always locked")
{
	Drives drives;
	const fs::path data = drives.folder.path / "data";
	const fs::path tools = data / "system" / "tools.hfs";
	for (const char *folder : {"system", "debug"})
		fs::create_directories(data / folder);
	WriteWhole(data / "debug" / "traps.def", {});
	fs::copy_file(drives.image, tools); // writable
	SetDataDirOverride(data.string());
	const auto isLocked = [](DriveIndex drive)
	{ return vSonyIsInserted(drive) && (g_sonyWritableMask & (1u << drive)) == 0; };

	/* Another emulator has it too */
	const auto other = storage::CowFile::open(tools, drives.cows, storage::CowMode::Discard);
	REQUIRE(other);
	REQUIRE(drives.insert(data / "debug" / ".." / "system" / "tools.hfs"));
	CHECK(isLocked(0));
	REQUIRE(MountedDisks().size() == 1);
	CHECK(MountedDisks()[0].isLocked);
	for (const bool keep : {true, false})
		CHECK(Has(SetKeepsChanges(0, keep), "\"tools.hfs\" is always locked"));

	/* Even if the driver let something through */
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	CHECK(vSonyEject(0) == tMacErr::noErr);
	REQUIRE(drives.insert(tools));
	CHECK(isLocked(0));
	CHECK(Read(0, 0, 512) == Pattern(512, 1));

	/* A copy is an ordinary disk */
	REQUIRE(drives.insert(drives.image));
	CHECK_FALSE(isLocked(1));
	CHECK_FALSE(MountedDisks()[1].isLocked);

	UnInitDrives();
	SetDataDirOverride("");
	CHECK(ReadWhole(tools) == Pattern(kDiskSize, 1));
	CHECK(TakeDiskProblems().empty());
}

TEST_CASE("Disk I/O: after a checkpoint, the image gets nothing")
{
	Drives drives;
	const std::string path = drives.image.string();
	REQUIRE(drives.insert(drives.image));
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	PrepareDisksForCheckpoint();
	SetDiskCheckpoint(1);
	CHECK(Write(0, 700, Pattern(1000, 3)) == tMacErr::noErr);
	CHECK(Read(0, 0, 512) == Pattern(512, 2));

	/* Ejected and put back, as by a restart: the keeper's lock is no obstacle */
	CHECK(vSonyEject(0) == tMacErr::noErr);
	CHECK(StartOf(drives.image) == Pattern(512, 1));
	REQUIRE(Sony_Insert1(path.c_str(), false));
	CHECK(Read(0, 700, 1000) == Pattern(1000, 3));
	CHECK(Has(SetKeepsChanges(0, false), "after a checkpoint"));
	CHECK(vSonyEject(0) == tMacErr::noErr);

	/* At the end, the image gets what was written before the checkpoint, only */
	UnInitDrives();
	Bytes expected = Pattern(kDiskSize, 1);
	const Bytes before = Pattern(512, 2);
	std::ranges::copy(before, expected.begin());
	CHECK(ReadWhole(drives.image) == expected);
	CHECK(drives.cowCount() == 0);
}

namespace
{

/* What the process that goes back does, and then the one that takes over */
void GoBackTo(size_t checkpoint)
{
	DropDisksAfterCheckpoint(checkpoint);
	SetDiskCheckpoint(checkpoint);
}

} // namespace

TEST_CASE("Disk I/O: a disk without a drive, as for SCSI, is written at the end")
{
	Drives drives;
	const auto disk = DiskImage::open(drives.image.string());
	REQUIRE(disk);
	CHECK(disk->size() == kDiskSize);
	CHECK(disk->write(0, Pattern(512, 2)) == 512);
	CHECK_FALSE(drives.insert(drives.image)); // it is in use
	CHECK(Has(TakeDiskProblems(), "already in use"));

	/* A restart ejects nothing, and what it wrote is still there */
	PutBackEjectedDisks();
	CHECK(disk->isOpen());
	CHECK(StartOf(drives.image) == Pattern(512, 1));

	FlushAllDisks();
	CHECK_FALSE(disk->isOpen());
	CHECK(StartOf(drives.image) == Pattern(512, 2));
	CHECK(drives.cowCount() == 0);

	/* The Mac can't use it any more, and doesn't crash */
	Bytes block(512);
	CHECK(disk->read(0, block) == 0);
	CHECK(disk->write(0, block) == 0);
}

TEST_CASE("Disk I/O: going back to a checkpoint")
{
	Drives drives;
	const fs::path image2 = drives.folder.path / "disk2.img";
	const fs::path image3 = drives.folder.path / "disk3.img";
	WriteWhole(image2, Pattern(kDiskSize, 12));
	WriteWhole(image3, Pattern(kDiskSize, 13));
	REQUIRE(drives.insert(drives.image));
	REQUIRE(drives.insert(image2));
	const auto write = [](DriveIndex drive, uint32_t start, uint32_t seed)
	{ CHECK(Write(drive, start, Pattern(5000, seed)) == tMacErr::noErr); };
	const auto contents = [] { return Read(0, 0, kDiskSize); };

	write(0, 700, 2);
	const Bytes beforeFirst = contents();
	PrepareDisksForCheckpoint();
	SetDiskCheckpoint(1);
	CHECK(drives.cowCount() == 2); // no more until something is written
	write(0, 3000, 3);
	write(0, 60000, 4);
	const Bytes beforeSecond = contents();
	PrepareDisksForCheckpoint();
	SetDiskCheckpoint(2);

	/* Twice from the second, with other disks each time */
	for (const uint32_t seed : {5U, 6U})
	{
		CAPTURE(seed);
		CHECK(contents() == beforeSecond);
		write(0, 0, seed);
		write(1, 0, seed);
		CHECK(contents() != beforeSecond);
		CHECK(vSonyEject(1) == tMacErr::noErr);
		REQUIRE(drives.insert(image3)); // it takes the free drive
		write(1, 0, seed);
		CHECK(vSonyEject(1) == tMacErr::noErr);
		REQUIRE(drives.insert(image3)); // with its changes
		CHECK(Read(1, 0, 5000) == Pattern(5000, seed));
		CHECK(vSonyEject(1) == tMacErr::noErr);
		REQUIRE(drives.insert(image2));
		CHECK(Read(1, 0, 5000) == Pattern(5000, seed));
		GoBackTo(2);
		CHECK(Read(1, 0, kDiskSize) == Pattern(kDiskSize, 12));
		/* The disk that wasn't there is closed: another program can have it */
		CHECK(storage::HostFile::open(image3, storage::HostFile::Access::ReadWrite,
									  storage::HostFile::Lock::Exclusive));
	}
	CHECK(contents() == beforeSecond);

	/* Past the second, to the first */
	write(0, 0, 7);
	GoBackTo(1);
	CHECK(contents() == beforeFirst);
	CHECK(drives.cowCount() == 2);
	write(0, 0, 8);
	SetDiskCheckpoint(2);
	write(0, 0, 9);
	REQUIRE(drives.insert(image3));
	write(2, 0, 9);

	/* The images get what came before the first, and nothing else */
	CHECK(ReadWhole(drives.image) == Pattern(kDiskSize, 1));
	UnInitDrives();
	CHECK(ReadWhole(drives.image) == beforeFirst);
	CHECK(ReadWhole(image2) == Pattern(kDiskSize, 12));
	CHECK(ReadWhole(image3) == Pattern(kDiskSize, 13));
	CHECK(drives.cowCount() == 0);
	CHECK(TakeDiskProblems().empty());
}

TEST_CASE("Disk I/O: locked and discarded disks after a checkpoint")
{
	Drives drives;
	SUBCASE("discard mode")
	{
		SetDiscardDisks(true);
		REQUIRE(drives.insert(drives.image));
		CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
		SetDiskCheckpoint(1);
		CHECK(Write(0, 0, Pattern(512, 3)) == tMacErr::noErr);
		CHECK_FALSE(MountedDisks()[0].keepsChanges);
		GoBackTo(1);
		CHECK(Read(0, 0, 512) == Pattern(512, 2));
		CHECK(Write(0, 0, Pattern(512, 4)) == tMacErr::noErr);
	}
	SUBCASE("a disk that is locked, ejected and put back")
	{
		fs::permissions(drives.image, fs::perms::owner_read);
		REQUIRE(drives.insert(drives.image));
		SetDiskCheckpoint(1);
		(void)Write(0, 0, Pattern(512, 3)); // the driver doesn't let it through
		CHECK(vSonyEject(0) == tMacErr::noErr);
		REQUIRE(drives.insert(drives.image));
		CHECK((g_sonyWritableMask & 1) == 0);
		CHECK(MountedDisks()[0].keepsChanges);
	}
	UnInitDrives();
	fs::permissions(drives.image, fs::perms::owner_all);
	CHECK(ReadWhole(drives.image) == Pattern(kDiskSize, 1));
	CHECK(drives.cowCount() == 0);
	CHECK(TakeDiskProblems().empty());
}

TEST_CASE("Disk I/O: no room for what comes after a checkpoint")
{
	Drives drives;
	REQUIRE(drives.insert(drives.image));
	CHECK(Write(0, 0, Pattern(512, 2)) == tMacErr::noErr);
	PrepareDisksForCheckpoint();
	SetDiskCheckpoint(1);
	{
		const auto interruption = Interruption::fullDisk(drives.cows);
		/* Not even where the first file has room already */
		CHECK(Write(0, 0, Pattern(512, 3)) != tMacErr::noErr);
		CHECK(Write(0, 0, Pattern(512, 3)) != tMacErr::noErr);
	}
	CHECK(Has(TakeDiskProblems(), "What the Mac writes to \"disk.img\" can't be kept"));
	CHECK(TakeDiskProblems().empty());
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	CHECK(Write(0, 0, Pattern(512, 4)) == tMacErr::noErr);
	GoBackTo(1);
	CHECK(Read(0, 0, 512) == Pattern(512, 2));
	UnInitDrives();
	CHECK(StartOf(drives.image) == Pattern(512, 2));
	CHECK(drives.cowCount() == 0);
}

TEST_CASE("Disk I/O: with real floppy drives, each disk goes in one that takes it")
{
	Drives drives;
	std::vector<std::string> events;
	SetFloppyDrives(FloppyDrivesOf(MacModel::Plus), kStandardDrives,
					{[&](DriveIndex drive, const std::string &path)
					 { events.push_back("in " + std::to_string(drive) + " " + fs::path(path).filename().string()); },
					 [&](DriveIndex drive) { events.push_back("out " + std::to_string(drive)); }});
	const auto make = [&](const char *name, size_t kilobytes)
	{
		WriteWhole(drives.folder.path / name, Bytes(kilobytes * 1024, 0));
		return drives.folder.path / name;
	};
	const fs::path floppy = make("floppy", 800), other = make("other", 400), dense = make("dense", 1440);

	CHECK(drives.insert(make("volume", 5000))); // after the real drive
	CHECK(drives.insert(floppy));
	CHECK(events == std::vector<std::string>{"in 1 volume", "in 0 floppy"});
	CHECK(DriveRank(1) < DriveRank(0)); // the Mac starts from the first
	CHECK(IsHardDiskInDrive());
	CHECK_FALSE(drives.insert(other));
	CHECK(TakeDiskProblems().contains("there is a disk in the drive"));
	CHECK(drives.insert(dense)); // the Plus can't read it, so it isn't a floppy for it
	CHECK(events.back() == "in 2 dense");

	events.clear();
	NoteGuestEject(0);
	NoteGuestEject(1);
	NoteGuestEject(2);
	for (const DriveIndex drive : {0, 1, 2})
		CHECK(vSonyEject(drive) == tMacErr::noErr);
	PutBackEjectedDisks(); // the floppy is for the box
	CHECK(events == std::vector<std::string>{"out 0", "out 1", "out 2", "in 1 volume"});

	g_onTrueTime += 60 * 60;
	CHECK(drives.insert(floppy));
	NoteGuestEject(1);
	CHECK(vSonyEject(1) == tMacErr::noErr);
	events.clear();
	PutBackEjectedDisks(); // the floppy stayed, so the Mac didn't shut down
	CHECK(events.empty());
	CHECK(DriveRank(1) < DriveRank(0));

	SetFloppyDrives({}, kStandardDrives, {});
	g_driveCount = kStandardDrives;
}
