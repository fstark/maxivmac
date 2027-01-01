/*
	test_machine_edit.cpp — the rules of the edit panel, and what a disk image is
*/

#include "config/mac_file_write.h"
#include "config/machine_folder.h"
#include "launcher/machine_edit.h"
#include "storage_test_utils.h"

#include "doctest/doctest.h"

#include <algorithm>

namespace fs = std::filesystem;
using namespace storage_test;
using storage::ImageKind;
using storage::LookAtImage;
using Type = MacScsiDevice::Type;

namespace
{
MacFileEntry Parsed(const std::string &json)
{
	MacFileEntry entry;
	std::string error;
	REQUIRE_MESSAGE(ParseMacFileFromString(json, "test.mac", entry, error), error);
	entry.rawContent = json;
	return entry;
}

/* Images of each kind, and a place for the user's machines */
struct Place
{
	TempFolder folder{"machine_edit"};
	fs::path floppy, system, hardDisk, blankDisk, cd, letter;

	Place()
	{
		SetUserDataDirOverride((folder.path / "user").string());
		floppy = make("floppy.dsk", 819200, {});
		system = make("system.hfs", 1 << 20, {{0, {'L', 'K'}}, {1024, {'B', 'D'}}});
		hardDisk = make("disk.img", 1 << 20, {{0, {'E', 'R'}}});
		blankDisk = make("blank.img", 1 << 20, {});
		cd = make("disc.iso", 1 << 20, {{0, {'E', 'R'}}});
		letter = make("letter.txt", 3, {{0, {'a', 'b', 'c'}}});
	}
	~Place() { SetUserDataDirOverride(""); }

	fs::path make(const char *name, size_t size, const std::vector<std::pair<size_t, Bytes>> &parts) const
	{
		Bytes bytes(size, 0);
		for (const auto &[offset, part] : parts)
			std::ranges::copy(part, bytes.begin() + static_cast<std::ptrdiff_t>(offset));
		WriteWhole(folder.path / name, bytes);
		return folder.path / name;
	}
};
} // namespace

TEST_CASE("image kind")
{
	const Place place;
	CHECK(LookAtImage(place.floppy).kind == ImageKind::BlankFloppy);
	CHECK(LookAtImage(place.system).kind == ImageKind::Volume);
	CHECK(LookAtImage("extras/disks/3.2.dsk").volumeName == "System Tools");
	CHECK(LookAtImage("extras/disks/1.1.dsk").volumeName == "System Disk"); // MFS
	CHECK(LookAtImage(place.hardDisk).kind == ImageKind::HardDisk);
	CHECK(LookAtImage(place.blankDisk).kind == ImageKind::BlankDisk);
	CHECK(LookAtImage(place.cd).kind == ImageKind::Cdrom);
	CHECK(LookAtImage(place.letter).kind == ImageKind::Unknown);
	CHECK(LookAtImage(place.folder.path / "none").kind == ImageKind::Unknown);
}

TEST_CASE("machine edit: a file that isn't changed stays as it is")
{
	const MachineEdit edit(Parsed(R"({ "model": "Plus", "memory": "8M", "screen": { "width": 512, "height": 342, "colors": 2 } })"));
	CHECK_FALSE(edit.isChanged());
	CHECK(MemoryKB(edit.entry()) == 8192);
}

TEST_CASE("machine edit: another model")
{
	MachineEdit edit(Parsed(R"({ "model": "II", "memory": "8M", "screen": { "width": 832, "height": 624, "colors": 256 } })"));
	CHECK(edit.setModel(MacModel::Plus) ==
		  "Memory is now 4 MB, the most this Mac can have. It has its own screen, so the monitor is gone.");
	CHECK(edit.isChanged());
	CHECK(ScreenOf(edit.entry()) == ScreenSize{512, 342, 0});
	CHECK(edit.setModel(MacModel::SE).empty());
	edit.setMemory(1024);
	CHECK(edit.entry().memoryKB == 1024);
	CHECK(edit.setModel(MacModel::II) ==
		  "Memory is now 8 MB: this Mac can't have 1 MB. It needs a monitor: it now has a 13-inch one.");
	/* Only what differs is in the file */
	CHECK(edit.entry().memoryKB == 0);
	CHECK(edit.entry().screenW == 0);
}

TEST_CASE("machine edit: a model without SCSI")
{
	MachineEdit edit(Parsed(R"({ "model": "Plus", "scsi": { "4": { "type": "daynaport" } } })"));
	CHECK(edit.network() == NetworkChoice::Card);
	CHECK(edit.setModel(MacModel::Mac512Ke) == "Memory is now 512 KB. It has no SCSI, so its SCSI devices are gone.");
	CHECK(edit.network() == NetworkChoice::Off);
}

TEST_CASE("machine edit: the models that are offered")
{
	CHECK(OfferedModels().size() == 14);
}

TEST_CASE("machine edit: every choice of memory is one that a file can have")
{
	for (const MacModel model : OfferedModels())
		for (const uint32_t memory : MemoryChoices(model))
		{
			MacFileEntry entry;
			entry.model = model;
			MachineEdit edit(entry);
			edit.setMemory(memory);
			CHECK(MemoryKB(edit.entry()) == memory);
		}
}

TEST_CASE("machine edit: screen")
{
	MachineEdit edit(Parsed(R"({ "model": "Plus" })"));
	CHECK(edit.setScreenSize(736, 474).empty());
	CHECK(edit.setScreenSize(700, 500) == "The width must be a multiple of 16, such as 688 or 704.");
	CHECK(edit.setScreenSize(64, 500).starts_with("A screen has from"));
	CHECK(ScreenOf(edit.entry()) == ScreenSize{736, 474, 0});
	CHECK(edit.setScreenSize(512, 342).empty());
	CHECK_FALSE(edit.isChanged());
}

static const Monitor &MonitorCalled(std::string_view name, bool isGray = false)
{
	const std::span<const Monitor> monitors = Monitors(MacModel::II);
	const auto it = std::ranges::find_if(monitors, [&](const Monitor &m) { return m.name == name && m.isGray == isGray; });
	REQUIRE(it != monitors.end());
	return *it;
}

TEST_CASE("machine edit: the LC knows two monitors")
{
	CHECK(Monitors(MacModel::LC).size() == 2);
	MachineEdit edit(Parsed(R"({ "model": "II", "memory": "8M" })"));
	CHECK(edit.setModel(MacModel::LC) == "Memory is now 2 MB: this Mac can't have 8 MB. It now has a 12-inch monitor.");
	edit.setMonitor(Monitors(MacModel::LC)[1]);
	CHECK(edit.setModel(MacModel::II) == "Memory is now 8 MB.");
	CHECK(ScreenOf(edit.entry()) == ScreenSize{640, 480, 3});

	edit.setMonitor(MonitorCalled("Multiple Scan"));
	CHECK(edit.entry().multipleScan);
	CHECK(edit.setModel(MacModel::LC) == "Memory is now 2 MB. It now has a 12-inch monitor.");
	CHECK_FALSE(edit.entry().multipleScan);
	CHECK(edit.setModel(MacModel::Plus).ends_with("It has its own screen, so the monitor is gone."));
	CHECK(edit.setModel(MacModel::LC).ends_with("It needs a monitor: it now has a 12-inch one."));
}

TEST_CASE("machine edit: the PowerBook 100 has its own screen, and one card of memory")
{
	CHECK(Monitors(MacModel::PB100).size() == 1);
	CHECK(MemoryChoices(MacModel::PB100) == std::vector<uint32_t>{2048, 4096, 6144, 8192});
	MachineEdit edit(Parsed(R"({ "model": "LC", "memory": "10M", "scsi": { "0": { "type": "disk", "image": "a.img" } } })"));
	CHECK(edit.setModel(MacModel::PB100) ==
		  "Memory is now 8 MB, the most this Mac can have. It has its own screen, so the monitor is gone.");
	CHECK(ScreenOf(edit.entry()) == ScreenSize{640, 400, 0});
	CHECK(edit.entry().scsi[0].has_value());
	CHECK(edit.setModel(MacModel::Plus) == "Memory is now 4 MB, the most this Mac can have. It has its original screen.");

	MachineEdit gray(Parsed(R"({ "model": "II", "video": [ { "memory": "512K",
		"monitor": { "width": 640, "height": 870, "gray": true } } ] })"));
	CHECK(gray.setModel(MacModel::PB100) == "Memory is now 4 MB. It has its own screen, so the monitor is gone.");
	CHECK(gray.entry().videoMemoryKB == 0);
	CHECK(ScreenOf(gray.entry()) == ScreenSize{640, 400, 0});
}

TEST_CASE("machine edit: video memory")
{
	MachineEdit edit(Parsed(R"({ "model": "II" })"));
	edit.setVideoMemory(4096);
	CHECK_FALSE(edit.isChanged()); // as it was
	edit.setVideoMemory(512);
	CHECK(edit.entry().videoMemoryKB == 512);
	CHECK(edit.setModel(MacModel::IIFDHD).empty());
	CHECK(edit.entry().videoMemoryKB == 512);
	edit.setVideoMemory(1024);
	CHECK(edit.setModel(MacModel::LC).ends_with("It now has 256 KB of video memory."));
	CHECK(edit.entry().videoMemoryKB == 0);
	edit.setVideoMemory(512);
	edit.setModel(MacModel::Plus);
	CHECK(edit.entry().videoMemoryKB == 0);
}

TEST_CASE("machine edit: monitors")
{
	MachineEdit edit(Parsed(R"({ "model": "II" })"));
	const Monitor &standard = MonitorCalled("13-inch"), &large = MonitorCalled("16-inch"),
				  &multipleScan = MonitorCalled("Multiple Scan");
	CHECK(edit.isMonitor(standard));
	CHECK_FALSE(edit.isMonitor(multipleScan)); // it starts in the same size

	edit.setMonitor(large);
	CHECK(edit.isMonitor(large));
	CHECK(ScreenOf(edit.entry()) == ScreenSize{832, 624, 3});
	CHECK_FALSE(edit.entry().screenDepth); // the Mac chooses

	edit.setMonitor(multipleScan);
	CHECK(edit.isMonitor(multipleScan));
	CHECK_FALSE(edit.isMonitor(standard));
	CHECK(edit.setModel(MacModel::IIFDHD).empty());
	CHECK(edit.isMonitor(multipleScan));
	edit.setModel(MacModel::Plus);
	CHECK_FALSE(edit.entry().multipleScan);

	edit.setModel(MacModel::II);
	CHECK(edit.isMonitor(standard));
}

TEST_CASE("machine edit: gray monitors")
{
	MachineEdit edit(Parsed(R"({ "model": "II" })"));
	const Monitor &color13 = MonitorCalled("13-inch"), &gray12 = MonitorCalled("12-inch", true),
				  &portrait = MonitorCalled("15-inch Portrait", true);
	CHECK(std::ranges::count_if(Monitors(MacModel::II), &Monitor::isGray) == 3);
	CHECK(std::ranges::none_of(Monitors(MacModel::LC), &Monitor::isGray));

	/* Of the same size as the 13-inch */
	edit.setMonitor(gray12);
	CHECK(edit.isMonitor(gray12));
	CHECK_FALSE(edit.isMonitor(color13));
	CHECK(edit.isChanged());
	const MacFileEntry saved = Parsed(MacFileText("", edit.entry()));
	CHECK(saved.isMonitorGray);
	CHECK(ScreenOf(saved) == ScreenSize{640, 480, 3, true});

	edit.setMonitor(portrait);
	CHECK(edit.setModel(MacModel::IIFDHD).empty());
	CHECK(edit.isMonitor(portrait));
	edit.setMonitor(gray12);
	CHECK(edit.setModel(MacModel::LC).contains("It now has a 12-inch monitor."));
	CHECK_FALSE(edit.entry().isMonitorGray);
	edit.setModel(MacModel::II);
	edit.setMonitor(gray12);
	edit.setModel(MacModel::Plus);
	CHECK_FALSE(edit.entry().isMonitorGray);
	edit.setModel(MacModel::II);
	edit.setMonitor(gray12);
	edit.setMonitor(color13);
	CHECK(edit.isMonitor(color13));
}

TEST_CASE("machine edit: an image goes where the Mac can use it")
{
	const Place place;
	MachineEdit edit(Parsed(R"({ "model": "SE" })"));
	CHECK(edit.addImage(place.system.string()).empty());
	CHECK(edit.addImage(place.hardDisk.string()).empty());
	CHECK(edit.addImage(place.blankDisk.string()).empty());
	CHECK(edit.addImage(place.cd.string()).empty());
	REQUIRE(edit.entry().drives.size() == 1);
	CHECK(edit.entry().scsi[6]->type == Type::Disk);
	CHECK(edit.entry().scsi[5]->type == Type::Disk);
	CHECK(edit.entry().scsi[3]->type == Type::Cdrom);
	CHECK(edit.addImage(place.system.string()).starts_with("\"system.hfs\" is already in this Mac."));
	CHECK(edit.addImage(place.letter.string()).ends_with("doesn't look like the disk of a Mac."));
	CHECK(edit.addScsi(2, Type::Disk, place.floppy.string()).contains("no partitions"));
	CHECK_FALSE(edit.entry().scsi[2]);

	MachineEdit old(Parsed(R"({ "model": "512Ke" })"));
	CHECK(old.addImage(place.hardDisk.string()).contains("This Mac has no SCSI"));
	CHECK(old.entry().drives.empty());
}

TEST_CASE("machine edit: the same disk twice")
{
	const Place place;
	MachineEdit edit(Parsed(R"({ "model": "SE" })"));
	const std::string image = place.system.string();
	CHECK(edit.addDrive(image).empty());
	CHECK(edit.addDrive(image).contains("turn off"));
	CHECK(edit.entry().drives.size() == 1);

	/* Once nothing is written to it */
	CHECK(edit.setDriveKeepsChanges(0, false).empty());
	CHECK(edit.addDrive(image).contains("forgotten"));
	REQUIRE(edit.entry().drives.size() == 2);
	CHECK_FALSE(edit.entry().drives[1].keepChanges);
	CHECK(edit.setDriveKeepsChanges(1, true).contains("twice"));
	CHECK_FALSE(edit.entry().drives[1].keepChanges);
	edit.removeDrive(1);
	CHECK(edit.setDriveKeepsChanges(0, true).empty());
	CHECK(edit.entry().drives[0].keepChanges);

	/* A CD is only read */
	CHECK(edit.addScsi(3, Type::Cdrom, place.cd.string()).empty());
	CHECK(edit.addScsi(2, Type::Cdrom, place.cd.string()).empty());
}

TEST_CASE("machine edit: floppies and hard disks")
{
	const Place place;
	MachineEdit other(Parsed(R"({ "model": "SE" })"));
	CHECK(other.addDrive(place.hardDisk.string()).contains("Add it to a SCSI ID"));
	CHECK(other.addScsi(1, Type::Disk, place.system.string()).contains("floppy drive"));
	CHECK(other.entry().drives.empty());
	CHECK_FALSE(other.hasDevices());
}

TEST_CASE("machine edit: warnings")
{
	const Place place;
	MachineEdit edit(Parsed(R"({ "model": "Plus" })"));
	(void)edit.addImage(place.floppy.string());
	(void)edit.addImage(place.hardDisk.string());
	CHECK(edit.scsiWarning().empty());
	(void)edit.addImage(place.cd.string());
	CHECK(edit.scsiWarning().contains("highest ID"));
}

TEST_CASE("machine edit: drives and IDs")
{
	const Place place;
	MachineEdit edit(Parsed(R"({ "model": "II", "drives": [ { "image": "a" }, { "image": "b" }, { "image": "c" } ],
		"scsi": { "6": { "type": "disk", "image": "d" } } })"));
	edit.putFirst(2);
	CHECK(edit.entry().drives[0].image == "c");
	CHECK(edit.entry().drives[1].image == "a");
	edit.removeDrive(1);
	CHECK(edit.entry().drives[1].image == "b");
	edit.moveScsi(6, 0);
	CHECK(edit.entry().scsi[0]->image == "d");
	CHECK_FALSE(edit.entry().scsi[6]);
	CHECK(edit.freeId(0) == 6);
	while (edit.entry().drives.size() < MachineEdit::kMostDrives)
		CHECK(edit.addNewFloppy(819200).empty());
	CHECK(edit.addImage(place.floppy.string()).starts_with("The six floppy drives"));

	MachineEdit small(Parsed(R"({ "model": "Plus", "driveCount": 2, "drives": [ { "image": "a" } ] })"));
	CHECK(small.addNewFloppy(819200).empty());
	CHECK(small.addNewFloppy(819200) == "The two floppy drives of this Mac are full.");
	MachineEdit large(Parsed(R"({ "model": "Plus", "driveCount": 20 })"));
	while (large.entry().drives.size() < MachineEdit::kMostDrives)
		CHECK(large.addNewFloppy(819200).empty());
	CHECK(large.addNewFloppy(819200).starts_with("There is only room for six"));
}

TEST_CASE("machine edit: network")
{
	MachineEdit edit(Parsed(R"({ "model": "II", "modemPort": "loopback", "scsi": { "4": { "type": "cdrom" } } })"));
	CHECK(edit.network() == NetworkChoice::Off);
	CHECK(edit.setNetwork(NetworkChoice::Card).empty());
	CHECK(edit.cardId() == 6);
	CHECK(edit.setNetwork(NetworkChoice::Ethernet).empty());
	CHECK(edit.cardId() == -1);
	CHECK(edit.entry().serialA == "loopback");
	CHECK(edit.setNetwork(NetworkChoice::Slip).contains("loopback"));
	CHECK(edit.network() == NetworkChoice::Slip);
	(void)edit.setNetwork(NetworkChoice::Off);
	CHECK(edit.entry().serialA.empty());

	CHECK(edit.addPort("8080", "80", false).empty());
	CHECK(FormatPortForward(edit.entry().forwardedPorts[0]) == "tcp 127.0.0.1:8080 -> 10.0.2.15:80");
	CHECK(edit.addPort("8080", "81", false).contains("already"));
	CHECK(edit.addPort("70000", "80", false).contains("65535"));
	CHECK(edit.addPort("", "80", false).contains("65535"));
	CHECK(edit.addPort("8021", "21", true).empty());
	CHECK(edit.entry().forwardedPorts[1].hostAddr == "0.0.0.0");

	const MachineEdit several(Parsed(R"({ "model": "II", "modemPort": "slip", "network": { "ethernet": true } })"));
	CHECK(several.network() == NetworkChoice::Several);
}

TEST_CASE("machine edit: a card replaces another adapter, and says so")
{
	MachineEdit edit(Parsed(R"({ "model": "II", "modemPort": "slip" })"));
	CHECK(edit.addCard(2).contains("SLIP"));
	CHECK(edit.network() == NetworkChoice::Card);
	CHECK(edit.cardId() == 2);
	CHECK(edit.addScsi(2, Type::Cdrom).contains("taken"));
	CHECK(edit.setDisc(5, "").contains("no CD-ROM drive"));
}

TEST_CASE("machine edit: images that would keep the Mac from starting")
{
	const Place place;
	MachineEdit edit(Parsed(R"({ "model": "II", "scsi": { "3": { "type": "cdrom" } } })"));
	const fs::path empty = place.make("empty.img", 0, {});
	const fs::path raw = place.make("raw.bin", 2352, {{1, Bytes(10, 0xFF)}});
	CHECK(edit.addImage(empty.string()).contains("is empty"));
	CHECK(edit.setDisc(3, empty.string()).contains("is empty"));
	CHECK(edit.setDisc(3, raw.string()).contains("raw image"));
	CHECK(edit.addImage(raw.string()).contains("raw image"));
	CHECK(edit.entry().drives.empty());
	CHECK(edit.entry().scsi[3]->image.empty());

	fs::permissions(place.hardDisk, fs::perms::owner_read);
	CHECK(edit.addImage(place.hardDisk.string()).contains("read-only"));
	fs::permissions(place.hardDisk, fs::perms::owner_all);
	CHECK_FALSE(edit.entry().scsi[6]->keepChanges);
}

TEST_CASE("machine edit: a name from the Finder that we wouldn't give")
{
	MacFileEntry entry = Parsed(R"({ "model": "Plus" })");
	entry.name = "What?";
	entry.folder = "What?.mac";
	MachineEdit edit(entry);
	CHECK(edit.nameProblem().empty());
	edit.name = "Who?";
	CHECK_FALSE(edit.nameProblem().empty());
}

TEST_CASE("machine edit: a new machine only exists once it is saved")
{
	const Place place;
	MachineEdit edit = MachineEdit::empty();
	CHECK(edit.name == "My Mac");
	edit.name = "Letters";
	CHECK(edit.addNewFloppy(819200).empty());
	CHECK(edit.addNewHardDisk(6, 20).empty());
	CHECK(edit.addNewHardDisk(5, 20).empty());
	edit.removeScsi(5);
	CHECK_FALSE(edit.addNewHardDisk(5, 0).empty());
	CHECK_FALSE(edit.addNewHardDisk(5, 2001).empty());
	CHECK_FALSE(edit.entry().scsi[5]);
	CHECK_FALSE(fs::exists(MachinesDir()));

	const auto path = edit.save();
	REQUIRE(path);
	const fs::path folder = *path;
	CHECK(folder.filename() == "Letters.mac");
	CHECK(fs::file_size(folder / "disks/Floppy.img") == 819200);
	CHECK(fs::file_size(folder / "disks/Hard disk.img") == 20 << 20);
	CHECK_FALSE(fs::exists(folder / "disks/Hard disk 2.img"));

	MacFileEntry saved;
	std::string error;
	REQUIRE(ParseMacFile(folder.string(), saved, error));
	CHECK(saved.model == MacModel::Plus);
	CHECK(saved.drives[0].image == "disks/Floppy.img");
	CHECK(saved.scsi[6]->image == "disks/Hard disk.img");
	CHECK_FALSE(edit.isNew());
	CHECK(LookAtImage(folder / "disks/Hard disk.img").kind == ImageKind::BlankDisk);
}

TEST_CASE("machine edit: rename, and images inside the folder")
{
	const Place place;
	MachineEdit made = MachineEdit::empty();
	const auto path = made.save();
	REQUIRE(path);
	fs::copy_file(place.system, fs::path(*path) / "system.hfs");
	MacFileEntry entry;
	std::string error;
	REQUIRE(ParseMacFile(*path, entry, error));

	MachineEdit edit(entry);
	CHECK(edit.addImage((fs::path(*path) / "system.hfs").string()).empty());
	CHECK(edit.addImage(place.floppy.string()).empty());
	CHECK(edit.entry().drives[0].image == "system.hfs");
	CHECK(fs::path(edit.entry().drives[1].image).is_absolute());
	edit.name = "a/b";
	CHECK_FALSE(edit.nameProblem().empty());
	CHECK_FALSE(edit.save());
	edit.name = "Renamed";
	const auto renamed = edit.save();
	REQUIRE(renamed);
	CHECK(fs::path(*renamed).filename() == "Renamed.mac");
	CHECK_FALSE(fs::exists(*path));
	CHECK(fs::exists(edit.fullPath("system.hfs")));
}
