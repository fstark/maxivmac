/*
	test_disk_box.cpp — the rules of the box of disks, and the drives of each Mac
*/

#include "core/floppy_drives.h"
#include "platform/common/disk_box.h"
#include "platform/common/disk_notices.h"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

using Insertion = DiskBox::Insertion;

/* Long enough for a drive to settle */
static std::optional<Insertion> Wait(DiskBox &box)
{
	for (int i = 0; i < 60; i++)
		if (const auto insertion = box.tick())
		{
			box.noteInserted(insertion->drive, insertion->disk);
			return insertion;
		}
	return {};
}

static size_t Add(DiskBox &box, const std::string &name, uint32_t sizeKB = 800)
{
	return box.addDisk({.path = "/disks/" + name, .label = name, .sizeKB = sizeKB});
}

TEST_CASE("The drives of each Mac")
{
	CHECK(FloppyDrivesOf(MacModel::Mac128K).size() == 1);
	CHECK(FloppyDrivesOf(MacModel::Mac128K)[0].largestKB == 400);
	CHECK(FloppyDrivesOf(MacModel::Plus)[0].largestKB == 800);
	CHECK(FloppyDrivesOf(MacModel::SE)[0].largestKB == 800);
	CHECK(FloppyDrivesOf(MacModel::SEFDHD)[0].largestKB == 1440);
	CHECK(FloppyDrivesOf(MacModel::LC)[0].largestKB == 1440);
	CHECK(FloppyDrivesOf(MacModel::PB100)[0].name == "External");

	const auto plus = FloppyDrivesOf(MacModel::Plus, 3);
	CHECK(plus[0].name == "Internal");
	CHECK(plus[1].name == "External");
	CHECK(plus[2].name == "Drive 3");
	const auto se = FloppyDrivesOf(MacModel::SE, 3);
	CHECK(se[1].name == "Internal 2");
	CHECK(se[2].name == "External");
	CHECK(FloppyDrivesOf(MacModel::II, 3)[2].name == "Drive 3");
}

TEST_CASE("A click inserts the disk if there is one place for it")
{
	DiskBox box;
	const size_t internal = box.addDrive("Internal", 800, 0);
	const size_t system = Add(box, "System"), projects = Add(box, "Projects");
	CHECK(box.click(projects) == Insertion{internal, projects});
	box.noteInserted(internal, projects);
	CHECK(!box.click(projects)); // it is in a drive
	CHECK(!box.chosen());

	CHECK(!box.click(system)); // no place
	CHECK(box.chosen() == system);
	CHECK(box.offerOf(internal) == DiskBox::Offer::Eject);
	CHECK(box.message() == "Eject one for System");
	CHECK(!box.click(system)); // not any more
	CHECK(!box.chosen());
	CHECK(box.message().empty());

	/* Whoever ejects */
	(void)box.click(system);
	box.noteEjected(internal);
	CHECK(!box.tick()); // the Mac finishes with the other one
	CHECK(Wait(box) == Insertion{internal, system});
	CHECK(!box.chosen());
}

TEST_CASE("With several empty drives, the user says which one")
{
	DiskBox box;
	const size_t internal = box.addDrive("Internal", 800, 0), external = box.addDrive("External", 800, 1);
	const size_t letters = Add(box, "Letters"), other = Add(box, "Other");
	CHECK(!box.click(letters));
	CHECK(box.message() == "Which drive for Letters?");
	CHECK(box.offerOf(internal) == DiskBox::Offer::Insert);
	CHECK(box.offerOf(external) == DiskBox::Offer::Insert);
	CHECK(!Wait(box));
	box.noteInserted(external, letters);
	CHECK(box.click(other) == Insertion{internal, other}); // only one is empty now
}

TEST_CASE("A disk that no drive reads")
{
	DiskBox box;
	const size_t internal = box.addDrive("Internal", 800, 0);
	const size_t large = Add(box, "Install 1", 1440);
	const size_t cd = box.addDisk({.path = "/cd", .label = "Games", .isCd = true});
	CHECK(!box.isReadable(large));
	CHECK(!box.click(large));
	CHECK(box.message() == "No drive reads 1.4 MB");
	CHECK(box.offerOf(internal) == DiskBox::Offer::None);
	CHECK(!box.click(cd));
	CHECK(box.message() == "This Mac has no CD-ROM drive");

	const size_t drive = box.addCdDrive("CD-ROM", 3);
	box.chooseNone();
	CHECK(box.click(cd) == Insertion{drive, cd});
	CHECK(!box.canRead(drive, large));
}

TEST_CASE("The Mac gets the disk that it asks for")
{
	DiskBox box;
	const size_t drive = box.addDrive("Internal", 800, 0);
	const size_t system = Add(box, "System"), projects = Add(box, "Projects");
	box.noteInserted(drive, system);
	box.noteVolume(drive, 0x1000, "System 3.2");
	CHECK(box.disks()[system].label == "System 3.2");
	box.noteEjected(drive);
	CHECK(!Wait(box)); // nobody asks
	box.noteInserted(drive, projects);
	box.noteVolume(drive, 0x2000, "");
	CHECK(box.disks()[projects].label == "Projects");

	SUBCASE("It asks, then ejects")
	{
		box.noteAsked(0x1000);
		CHECK(!Wait(box));
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, system});
		box.noteEjected(drive);
		CHECK(!Wait(box)); // once
	}
	SUBCASE("It ejects, then asks")
	{
		box.noteEjected(drive);
		box.noteAsked(0x1000);
		CHECK(Wait(box) == Insertion{drive, system});
	}
	SUBCASE("The drive was empty for long")
	{
		box.noteEjected(drive);
		CHECK(!Wait(box));
		box.noteAsked(0x1000);
		CHECK(Wait(box) == Insertion{drive, system});
	}
	SUBCASE("Before the chosen one")
	{
		const size_t letters = Add(box, "Letters");
		(void)box.click(letters);
		box.noteAsked(0x1000);
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, system});
		CHECK(box.chosen() == letters);
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, letters});
	}
	SUBCASE("Not one that it forgot, nor one that we don't know")
	{
		box.noteVolumeGone(system);
		box.noteAsked(0x1000);
		box.noteAsked(0x3000);
		box.noteEjected(drive);
		CHECK(!Wait(box));
	}
	SUBCASE("Another volume took its address")
	{
		box.noteVolume(drive, 0x1000, "");
		CHECK(box.disks()[system].volume == 0);
	}
	SUBCASE("Not if the user does it")
	{
		box.setInsertsAsked(false);
		box.noteAsked(0x1000);
		box.noteEjected(drive);
		CHECK(!Wait(box));
	}
}

TEST_CASE("Insert the next one: each once")
{
	DiskBox box;
	const size_t drive = box.addDrive("Internal", 1440, 0);
	size_t install[4];
	for (size_t i = 0; i < 4; i++)
		install[i] = Add(box, "Install " + std::to_string(i + 1), 1440);
	box.noteInserted(drive, install[0]);
	box.noteVolume(drive, 0x1000, "");
	box.setInsertsNext(true);
	for (size_t i = 1; i < 3; i++)
	{
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, install[i]});
	}
	/* The first again, then not the second */
	box.noteAsked(0x1000);
	box.noteEjected(drive);
	CHECK(Wait(box) == Insertion{drive, install[0]});
	box.noteEjected(drive);
	CHECK(Wait(box) == Insertion{drive, install[3]});
	box.noteEjected(drive);
	CHECK(!Wait(box)); // that was the last
}

TEST_CASE("When the Mac starts again")
{
	DiskBox box;
	const size_t drive = box.addDrive("Internal", 800, 0);
	const size_t system = Add(box, "System"), projects = Add(box, "Projects");
	box.noteInserted(drive, system);
	box.noteStart();
	box.noteEjected(drive);
	(void)Wait(box);
	box.noteInserted(drive, projects);

	CHECK(box.restart(false).empty()); // it is still in the drive
	box.noteEjected(drive);
	SUBCASE("It starts from the same floppy")
	{
		CHECK(box.restart(false) == std::vector<Insertion>{{drive, system}});
	}
	SUBCASE("With a hard disk, no floppy")
	{
		CHECK(box.restart(true).empty());
	}
	SUBCASE("The chosen one goes first")
	{
		const size_t letters = Add(box, "Letters");
		box.choose(letters);
		CHECK(box.restart(false) == std::vector<Insertion>{{drive, letters}});
	}
}

TEST_CASE("When the Mac can't start from the floppy that is in the drive, it gets its own back")
{
	DiskBox box;
	const size_t drive = box.addDrive("Internal", 800, 0);
	const size_t system = Add(box, "System"), projects = Add(box, "Projects"), letters = Add(box, "Letters");
	box.noteInserted(drive, system);
	box.noteStart();
	box.noteVolume(drive, 0x1000, "System");
	box.noteEjected(drive);
	(void)Wait(box);
	box.noteInserted(drive, projects);

	CHECK(box.restart(false).empty());
	box.noteVolume(drive, 0x2000, "Projects"); // the ROM mounts it before it looks for a System
	SUBCASE("It rejects it")
	{
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, system});
	}
	SUBCASE("The chosen one goes first, and is rejected too")
	{
		box.choose(letters);
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, letters});
		box.noteEjected(drive);
		CHECK(Wait(box) == Insertion{drive, system});
	}
	SUBCASE("It starts from it after all")
	{
		box.noteStart();
		box.noteEjected(drive);
		CHECK(!Wait(box));
		CHECK(box.restart(false) == std::vector<Insertion>{{drive, projects}}); // from now on
	}
}

TEST_CASE("The disk that the Mac asks for brings no other one")
{
	DiskBox box;
	const size_t internal = box.addDrive("Internal", 800, 0);
	box.addDrive("External", 800, 1);
	const size_t system = Add(box, "System");
	Add(box, "Letters");
	box.setInsertsNext(true);
	box.noteInserted(internal, system);
	box.noteVolume(internal, 0x1000, "System");
	box.setInsertsNext(false);
	box.noteEjected(internal);
	(void)Wait(box);
	box.setInsertsNext(true);
	box.noteAsked(0x1000);
	CHECK(Wait(box) == Insertion{internal, system});
	CHECK(!Wait(box));
}

TEST_CASE("Only the Mac can eject from a drive without a key")
{
	DiskBox box;
	const size_t drive = box.addDrive("Drive 4", 800, 3, false);
	const size_t system = Add(box, "System"), letters = Add(box, "Letters");
	box.noteInserted(drive, system);
	box.choose(letters);
	CHECK(box.offerOf(drive) == DiskBox::Offer::None);
	CHECK(box.message() == "Eject one for Letters");
}

TEST_CASE("Why a disk goes in")
{
	DiskBox box;
	const size_t internal = box.addDrive("Internal", 800, 0);
	const size_t first = Add(box, "1"), second = Add(box, "2"), third = Add(box, "3");
	box.noteInserted(internal, first);
	box.noteVolume(internal, 0x1000, "1");

	box.choose(second);
	box.noteEjected(internal);
	CHECK(box.offerOf(internal) == DiskBox::Offer::None); // it is going in
	CHECK(box.message() == "Inserting 2…");
	CHECK(Wait(box)->reason == DiskBox::Reason::Chosen);

	box.noteEjected(internal);
	CHECK(box.noteAsked(0x1000));
	CHECK(Wait(box)->reason == DiskBox::Reason::Asked);
	CHECK(!box.noteAsked(0x2000)); // no disk has it
	CHECK(!box.takeCameOut());

	box.noteEjected(internal);
	CHECK(!Wait(box));
	CHECK(box.takeCameOut() == first);
	CHECK(!box.takeCameOut());

	box.noteInserted(internal, first);
	box.setInsertsNext(true);
	box.noteEjected(internal);
	const auto next = Wait(box);
	CHECK(next == Insertion{internal, second});
	CHECK(next->reason == DiskBox::Reason::Next);
	CHECK(!box.disks()[third].drive);
}

TEST_CASE("When the drawer opens and closes by itself")
{
	using Drawer = DiskNotices::Drawer;
	using Kind = DiskNews::Kind;
	using Reason = DiskBox::Reason;
	DiskNotices notices;
	const auto add = [&](const DiskNews &news, Drawer drawer = Drawer::Closed) { return notices.add(news, drawer, 0); };
	const auto wait = [&](bool hasHardDisk, Drawer drawer = Drawer::Closed) { return notices.wait(drawer, hasHardDisk, 1000); };

	SUBCASE("A disk came out, and nothing took its place")
	{
		add({Kind::CameOut, "Letters"});
		CHECK(!notices.wait(Drawer::Closed, false, 999).opensDrawer);
		CHECK(wait(false).opensDrawer);
		CHECK(!wait(false).opensDrawer); // once
	}
	SUBCASE("With a hard disk, the Mac can go on")
	{
		add({Kind::CameOut, "Letters"});
		const auto notice = wait(true);
		CHECK(!notice.opensDrawer);
		CHECK(notice.words == "Letters came out");
	}
	SUBCASE("Another one went in")
	{
		add({Kind::CameOut, "Letters"});
		CHECK(add({Kind::Inserted, "System", Reason::Asked}).words == "Inserted System, as the Mac asked");
		CHECK(!wait(false).opensDrawer);
		CHECK(wait(true).words.empty());
	}
	SUBCASE("The Mac can't go on, even with a hard disk")
	{
		add({Kind::CannotGive});
		CHECK(wait(true).opensDrawer);
		add({Kind::NothingToStart});
		CHECK(wait(false).opensDrawer);
	}
	SUBCASE("The Mac asks for a disk before the drive tells that one came out")
	{
		add({Kind::CannotGive});
		add({Kind::CameOut, "Letters"});
		CHECK(wait(true).opensDrawer);
	}
	SUBCASE("Shut Down, and Restart")
	{
		add({Kind::CameOut, "System"});
		add({Kind::SwitchedOff});
		add({Kind::CameOut, "Letters"}); // from the other drive
		CHECK(!wait(false).opensDrawer);
		add({Kind::Restarts});
		CHECK(add({Kind::Inserted, "System", Reason::Start}).words == "System is back in its drive");
		add({Kind::CameOut, "System"});
		CHECK(wait(false).opensDrawer);
	}
	SUBCASE("It closes once the user has what they wanted")
	{
		CHECK(add({Kind::Inserted, "A", Reason::User}, Drawer::OpenedByUser).closesDrawer);
		CHECK(add({Kind::Inserted, "A", Reason::User}, Drawer::OpenedByUser).words.empty());
		CHECK(add({Kind::Inserted, "A", Reason::Chosen}, Drawer::OpenedByUser).closesDrawer);
		CHECK(add({Kind::Inserted, "A", Reason::Chosen}).words == "Inserted A, as you chose");
		CHECK(!add({Kind::Inserted, "A", Reason::Next}, Drawer::OpenedByUser).closesDrawer);
		CHECK(add({Kind::Inserted, "A", Reason::Asked}, Drawer::OpenedByItself).closesDrawer);
	}
	SUBCASE("A disk was dropped, and there is something to choose")
	{
		CHECK(add({Kind::MustChoose}).opensDrawer);
		CHECK(!add({Kind::MustChoose}, Drawer::OpenedByUser).opensDrawer);
	}
}
