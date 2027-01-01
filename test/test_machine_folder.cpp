/* The operations on machines that are folders: copy, rename, delete */

#include "config/mac_file.h"
#include "config/machine_folder.h"
#include "launcher/machine_lock.h"
#include "launcher/snapshots.h"
#include "launcher/state_file.h"
#include "platform/host_shell.h"
#include "storage/cow_file.h"
#include "storage_test_utils.h"

#include "doctest/doctest.h"

#include <memory>

namespace fs = std::filesystem;
using namespace storage_test;
using storage::CowFile;
using storage::CowMode;

/* The tests must not touch the Trash of the user */
static fs::path s_trash;
std::string MoveToTrash(const std::string &path)
{
	std::error_code ec;
	fs::rename(path, s_trash / fs::path(path).filename(), ec);
	return ec ? ec.message() : std::string{};
}

namespace
{
constexpr size_t kDiskSize = 64 * 1024;

struct Machines
{
	TempFolder folder{"machines"};
	fs::path data = folder.path / "data";
	fs::path user = folder.path / "user";

	Machines()
	{
		fs::create_directories(data / "debug");
		WriteWhole(data / "debug" / "traps.def", {});
		SetDataDirOverride(data.string());
		SetUserDataDirOverride(user.string());
		s_trash = folder.path / "trash";
		fs::create_directories(s_trash);
	}
	~Machines()
	{
		SetDataDirOverride("");
		SetUserDataDirOverride("");
	}
	static std::string make(const fs::path &place)
	{
		fs::create_directories(place / "disks");
		const std::string json = R"({"model": "Plus", "drives": [{"image": "disks/a.hfs"}]})";
		WriteWhole(place / "machine.json", Bytes(json.begin(), json.end()));
		WriteWhole(place / "disks" / "a.hfs", Bytes(kDiskSize, 1));
		return place.string();
	}
	std::string mine(const char *name) const { return make(user / "macs" / (std::string(name) + ".mac")); }
	std::string aTemplate() const { return make(data / "templates" / "Macintosh Plus.mac"); }

	/* What is left after a crash, when the Mac wrote to its disk */
	void leaveChanges(const std::string &machine) const
	{
		const auto file = CowFile::open(fs::path(machine) / "disks" / "a.hfs", user / "cow", CowMode::Flush);
		REQUIRE(file);
		CHECK_FALSE((*file)->write(0, Bytes(512, 9)).error);
	}
	static uint8_t firstByte(const fs::path &machine)
	{
		return ReadWhole(machine / "disks" / "a.hfs").at(0);
	}
};
} // namespace

TEST_CASE("Machine names: what a folder can be called on any system")
{
	for (const char *name : {"My Mac II", "Mac Plus · System 6", "7.5.3", "Été"})
		CHECK(WhyNotAMachineName(name).empty());
	for (const char *name : {"", ".hidden", " a", "a ", "a/b", "a:b", "a\\b", "a\nb", "what?"})
		CHECK_FALSE(WhyNotAMachineName(name).empty());
	CHECK_FALSE(WhyNotAMachineName(std::string(201, 'x')).empty());
}

TEST_CASE("Copy a machine: the disk inside comes with it, and then they are independent")
{
	const Machines machines;
	const std::string from = machines.mine("Letters");
	WriteWhole(fs::path(from) / "icon.png", Bytes(3, 7));
	const auto copy = CopyMachine(from, "Letters copy");
	REQUIRE(copy);
	CHECK(fs::path(*copy) == machines.user / "macs" / "Letters copy.mac");
	WriteWhole(fs::path(*copy) / "disks" / "a.hfs", Bytes(kDiskSize, 5));
	CHECK(Machines::firstByte(from) == 1);
	CHECK(ReadWhole(fs::path(*copy) / "icon.png") == Bytes(3, 7));

	MacFileEntry entry;
	std::string error;
	CHECK(ParseMacFile(*copy, entry, error));
	CHECK(entry.name == "Letters copy");
	CHECK(ScanMacDirectory(MachinesDir()).size() == 2);
}

TEST_CASE("Copy a machine: a name that is taken, or impossible, changes nothing")
{
	const Machines machines;
	const std::string from = machines.mine("A");
	machines.mine("B");
	const auto taken = CopyMachine(from, "B");
	REQUIRE_FALSE(taken);
	CHECK(taken.error() == "You already have a Mac called \"B\".");
	CHECK_FALSE(CopyMachine(from, "a/b"));
	CHECK(FreeMachineName("B") == "B 2");
	CHECK(FreeMachineName("C") == "C");
	CHECK(ScanMacDirectory(MachinesDir()).size() == 2);
}

TEST_CASE("Copy a template: it can be written, even if the app can't")
{
	const Machines machines;
	const std::string from = machines.aTemplate();
	const fs::path disk = fs::path(from) / "disks" / "a.hfs";
	fs::permissions(disk, fs::perms::owner_read);
	const auto copy = CopyMachine(from, "My System 6");
	fs::permissions(disk, fs::perms::owner_all);
	REQUIRE(copy);
	const auto permissions = fs::status(fs::path(*copy) / "disks" / "a.hfs").permissions();
	CHECK((permissions & fs::perms::owner_write) != fs::perms::none);
	CHECK_FALSE(IsTemplate(*copy));
}

TEST_CASE("Copy a template that shares its disk: the copy has its own")
{
	const Machines machines;
	const fs::path from = machines.aTemplate();
	const fs::path shared = machines.data / "templates" / "disks";
	fs::rename(from / "disks", shared);
	WriteWhole(shared / "other.hfs", Bytes(kDiskSize, 2));
	const auto copy = CopyMachine(from.string(), "Mine");
	REQUIRE(copy);
	CHECK(Machines::firstByte(*copy) == 1);
	CHECK_FALSE(fs::exists(fs::path(*copy) / "disks" / "other.hfs")); // not one of its disks
	WriteWhole(fs::path(*copy) / "disks" / "a.hfs", Bytes(kDiskSize, 5));
	CHECK(ReadWhole(shared / "a.hfs").at(0) == 1);
	const auto second = CopyMachine(*copy, "Mine 2");
	REQUIRE(second);
	CHECK(Machines::firstByte(*second) == 5);
}

TEST_CASE("What a crash left for a disk is added before its machine is copied, moved or deleted")
{
	const Machines machines;
	const std::string from = machines.mine("Letters");
	machines.leaveChanges(from);
	fs::path place;
	SUBCASE("copy") { place = CopyMachine(from, "Copy").value(); }
	SUBCASE("rename") { place = RenameMachine(from, "Notes").value(); }
	SUBCASE("delete")
	{
		CHECK(TrashMachine(from).empty());
		place = s_trash / "Letters.mac";
	}
	CHECK(Machines::firstByte(place) == 9);
	CHECK(fs::is_empty(machines.user / "cow"));
}

TEST_CASE("A machine whose disk is in use stays as it is")
{
	const Machines machines;
	const std::string from = machines.mine("Letters");
	const auto user = CowFile::open(fs::path(from) / "disks" / "a.hfs", machines.user / "cow", CowMode::Flush);
	REQUIRE(user);
	CHECK(CopyMachine(from, "Copy").error().contains("already in use"));
	CHECK(RenameMachine(from, "Notes").error().contains("already in use"));
	CHECK(TrashMachine(from).contains("already in use"));
	CHECK(fs::exists(from));
	CHECK(ScanMacDirectory(MachinesDir()).size() == 1);
	CHECK((*user)->discard());
}

TEST_CASE("A machine that is on stays as it is, wherever its disks are")
{
	const Machines machines;
	const std::string from = machines.mine("Letters");
	REQUIRE(ClaimMachine(from));
	CHECK(CopyMachine(from, "Copy").error().contains("is on"));
	CHECK(RenameMachine(from, "Notes").error().contains("is on"));
	CHECK(TrashMachine(from).contains("is on"));
	CHECK(fs::exists(from));
	REQUIRE(ClaimMachine((machines.user / "macs" / "Other.mac").string())); // instead
	CHECK(RenameMachine(from, "Notes"));
}

TEST_CASE("Copy a machine: with a link to its disks, and many small files")
{
	const Machines machines;
	const std::string from = machines.mine("Letters");
	fs::rename(fs::path(from) / "disks", machines.folder.path / "elsewhere");
	std::error_code ec;
	fs::create_directory_symlink(machines.folder.path / "elsewhere", fs::path(from) / "disks", ec);
	if (ec) return; // Windows, without the permission
	fs::create_directories(fs::path(from) / "papers");
	for (int i = 0; i < 300; i++)
		WriteWhole(fs::path(from) / "papers" / std::to_string(i), Bytes(10, 1));
	machines.leaveChanges(from);
	const auto copy = CopyMachine(from, "Copy");
	REQUIRE(copy);
	CHECK(Machines::firstByte(*copy) == 9);
	CHECK(fs::exists(fs::path(*copy) / "papers" / "299"));
}

TEST_CASE("A name isn't free while the changes of a machine that had it are left")
{
	const Machines machines;
	const std::string from = machines.mine("My System 6");
	machines.leaveChanges(from);
	fs::rename(from, machines.user / "macs" / "Work.mac"); // in the Finder
	CHECK(FreeMachineName("My System 6") == "My System 6 2");
	CHECK(FreeMachineName("My System") == "My System");
	CHECK(CopyMachine((machines.user / "macs" / "Work.mac").string(), "Copy")); // it adds them
	CHECK(FreeMachineName("My System 6") == "My System 6");
}

TEST_CASE("The disks of the first alpha become machines, once")
{
	const Machines machines;
	const fs::path shipped = machines.aTemplate();
	fs::rename(shipped / "disks" / "a.hfs", shipped / "disks" / "6.0.8.hfs");
	CHECK(AdoptOldDisks().empty());
	const fs::path old = machines.user / "disks" / "6.0.8.hfs";
	fs::create_directories(old.parent_path());
	WriteWhole(old, Bytes(kDiskSize, 8));
	{
		const auto file = CowFile::open(old, machines.user / "cow", CowMode::Flush);
		CHECK_FALSE((*file)->write(512, Bytes(512, 9)).error);
	}
	const auto made = AdoptOldDisks();
	REQUIRE(made.size() == 1);
	CHECK(fs::path(made[0]).filename() == "My Macintosh Plus.mac");
	const Bytes disk = ReadWhole(fs::path(made[0]) / "disks" / "6.0.8.hfs");
	CHECK(disk[0] == 8);
	CHECK(disk[512] == 9);
	CHECK(AdoptOldDisks().empty());
	CHECK(ReadWhole(shipped / "disks" / "6.0.8.hfs")[0] == 1);
}

TEST_CASE("Rename a machine")
{
	const Machines machines;
	const std::string from = machines.mine("letters");
	machines.mine("Games");
	CHECK_FALSE(RenameMachine(from, "Games"));
	CHECK_FALSE(RenameMachine(from, ""));
	CHECK(RenameMachine(from, "letters").value() == from);
	/* Also where the two names are the same file */
	const std::string renamed = RenameMachine(from, "Letters").value();
	CHECK(ScanMacDirectory(MachinesDir()).back().name == "Letters");
	CHECK(Machines::firstByte(renamed) == 1);
}

TEST_CASE("The icon and the System version of a machine are in its folder")
{
	const Machines machines;
	const std::string mine = machines.mine("Letters");
	const std::string shipped = machines.aTemplate();
	for (const std::string &path : {mine, shipped})
	{
		CHECK(KnownSystemVersion(path) == 0);
		CHECK(IconPathFor(path).empty());
		NoteSystemVersion(path, 0x0608);
		CHECK(KnownSystemVersion(path) == 0x0608);
		CHECK(SaveSnapshot(path, Bytes(4, 1)));
		CHECK(IconPathFor(path) == SnapshotPathFor(path));
	}
	CHECK(fs::exists(fs::path(mine) / "icon.png"));
	CHECK(fs::exists(fs::path(mine) / "state.json"));
	CHECK_FALSE(fs::exists(fs::path(shipped) / "icon.png"));
	CHECK_FALSE(fs::exists(fs::path(shipped) / "state.json"));
	/* They follow it */
	CHECK(KnownSystemVersion(CopyMachine(mine, "Copy").value()) == 0x0608);

	/* A template can come with its own icon, that a snapshot hides */
	WriteWhole(fs::path(shipped) / "icon.png", Bytes(4, 2));
	CHECK(IconPathFor(shipped) == SnapshotPathFor(shipped));
	CHECK(RemoveSnapshot(shipped));
	CHECK(IconPathFor(shipped) == (fs::path(shipped) / "icon.png").string());
}

TEST_CASE("System versions, as text and as the Mac has them")
{
	CHECK(SystemVersionText(0x0608) == "6.0.8");
	CHECK(SystemVersionText(0x0710) == "7.1");
	CHECK(SystemVersionText(0).empty());
	CHECK(ParseSystemVersion("7.5.3") == 0x0753);
	CHECK(ParseSystemVersion("7.1") == 0x0710);
	CHECK(ParseSystemVersion("x") == 0);
}

TEST_CASE("Copy a template: the disks of its box come too, also those that it shares")
{
	const Machines machines;
	const fs::path from = machines.aTemplate();
	const std::string json = R"({"model": "Plus", "box": [{"image": "disks/a.hfs"}, {"image": "disks/shared.dsk"}]})";
	WriteWhole(from / "machine.json", Bytes(json.begin(), json.end()));
	fs::create_directories(machines.data / "templates" / "disks");
	WriteWhole(machines.data / "templates" / "disks" / "shared.dsk", Bytes(kDiskSize, 3));
	const auto copy = CopyMachine(from.string(), "Mine");
	REQUIRE(copy);
	CHECK(fs::exists(fs::path(*copy) / "disks" / "a.hfs"));
	CHECK(fs::exists(fs::path(*copy) / "disks" / "shared.dsk"));
}
