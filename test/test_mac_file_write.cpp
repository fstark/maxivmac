/*
	test_mac_file_write.cpp — only what changed is written
*/

#include "doctest/doctest.h"
#include "config/mac_file_write.h"
#include "core/speed.h"
#include "storage_test_utils.h"

#include <filesystem>
#include <utility>

static MacFileEntry Parsed(const std::string &text)
{
	MacFileEntry entry;
	std::string error;
	REQUIRE_MESSAGE(ParseMacFileFromString(text, "test.mac", entry, error), error);
	return entry;
}

static const std::string kFile = R"({
  "format": 1,
  "notes": "Mine",
  "model": "MacPlus",
  "future": { "a": [1, 2] },
  "speed": "8X",
  "drives": [
    { "image": "a.hfs", "color": "red" },
    { "image": "b.hfs", "keepChanges": true }
  ],
  "scsi": {
    "6": { "type": "disk", "image": "c.img", "cache": 5 }
  },
  "sharedFolders": []
}
)";

TEST_CASE("Writing a .mac file: nothing changed")
{
	CHECK(MacFileText(kFile, Parsed(kFile)) == kFile);
}

TEST_CASE("Writing a .mac file: 2.5 MB")
{
	MacFileEntry entry = Parsed(R"({ "model": "Plus" })");
	entry.memoryKB = 2560;
	const std::string text = MacFileText("", entry);
	CHECK(text.find(R"("memory": "2.5M")") != std::string::npos);
	CHECK(Parsed(text).memoryKB == 2560);
}

TEST_CASE("Writing a .mac file: monitors")
{
	const std::string old = R"({ "model": "II", "screen": { "width": 640, "height": 480, "colors": 2, "tint": 1 } })";
	MacFileEntry entry = Parsed(old);
	entry.multipleScan = true;
	entry.screenW = entry.screenH = 0;
	entry.screenDepth.reset();
	const std::string text = MacFileText(old, entry);
	CHECK(text.find(R"("tint": 1)") != std::string::npos);
	CHECK(text.find(R"("multipleScan": true)") != std::string::npos);
	CHECK(text.find("width") == std::string::npos);
	CHECK(Parsed(text).multipleScan);
	CHECK(text.find("screen") == std::string::npos); // the old name
	entry.multipleScan = false;
	CHECK(MacFileText(old, entry).find("screen") == std::string::npos);
}

TEST_CASE("Writing a .mac file: a gray monitor")
{
	MacFileEntry entry = Parsed(R"({ "model": "II", "screen": { "width": 640, "height": 870 } })");
	const std::string gray = MacFileText("", entry);
	CHECK(gray.find(R"("monitor": { "width": 640, "height": 870, "gray": true })") != std::string::npos);
	/* In color, only by hand: it must stay so */
	entry.isMonitorGray = false;
	const std::string color = MacFileText(gray, entry);
	CHECK(color.find(R"("gray": false)") != std::string::npos);
	CHECK_FALSE(Parsed(color).isMonitorGray);
	entry.screenW = 832;
	entry.screenH = 624;
	CHECK(MacFileText(color, entry).find("gray") == std::string::npos);
}

TEST_CASE("Writing a .mac file: video memory")
{
	const std::string old = R"({ "format": 1, "model": "II", "video": [ { "memory": "2M", "slot": 9 } ], "speed": "8x" })";
	MacFileEntry entry = Parsed(old);
	entry.videoMemoryKB = 512;
	entry.screenW = 832;
	entry.screenH = 624;
	const std::string text = MacFileText(old, entry);
	CHECK(text.find(R"("memory": "512K")") != std::string::npos);
	CHECK(text.find(R"("slot": 9)") != std::string::npos);
	CHECK(text.find(R"("monitor": { "width": 832, "height": 624 })") != std::string::npos);
	CHECK(text.find("video") < text.find("speed"));
	CHECK(Parsed(text).videoMemoryKB == 512);

	/* A Mac with its own screen has "screen" */
	entry.model = MacModel::Plus;
	entry.videoMemoryKB = 0;
	entry.screenW = 640;
	entry.screenH = 480;
	const std::string compact = MacFileText(text, entry);
	CHECK(compact.find("video") == std::string::npos);
	CHECK(compact.find(R"("screen": { "width": 640, "height": 480 })") != std::string::npos);
	entry.model = MacModel::LC;
	CHECK(MacFileText(compact, entry).find("screen") == std::string::npos);
	CHECK(Parsed(MacFileText(compact, entry)).screenW == 640);
}

TEST_CASE("Writing a .mac file: the rest stays")
{
	MacFileEntry entry = Parsed(kFile);
	entry.model = MacModel::II;
	entry.memoryKB = 8192;
	std::swap(entry.drives[0], entry.drives[1]);
	entry.drives[1].keepChanges = false;
	entry.scsi[2] = std::exchange(entry.scsi[6], std::nullopt);
	entry.scsi[4] = MacScsiDevice{MacScsiDevice::Type::DaynaPort, "", true};
	entry.screenW = 640;
	entry.screenH = 480;
	entry.screenDepth = 3;
	const std::string text = MacFileText(kFile, entry);
	CHECK(text == R"({
  "format": 1,
  "notes": "Mine",
  "model": "II",
  "future": { "a": [1, 2] },
  "speed": "8X",
  "drives": [
    { "image": "b.hfs", "keepChanges": true },
    { "image": "a.hfs", "color": "red", "keepChanges": false }
  ],
  "scsi": {
    "2": { "type": "disk", "image": "c.img", "cache": 5 },
    "4": { "type": "daynaport" }
  },
  "sharedFolders": [],
  "memory": "8M",
  "video": [
    {
      "colors": 256,
      "monitor": { "width": 640, "height": 480 }
    }
  ]
}
)");
	CHECK(MacFileText(text, Parsed(text)) == text);
}

TEST_CASE("Writing a .mac file: every setting comes back")
{
	MacFileEntry entry;
	entry.model = MacModel::SE;
	entry.description = "\"Quoted\"";
	entry.drives = {{"/C# é/a.hfs", false}};
	entry.scsi[3] = MacScsiDevice{MacScsiDevice::Type::Cdrom, "", true};
	entry.ethernet = true;
	entry.forwardedPorts = {{false, "127.0.0.1", 8080, "10.0.2.15", 80},
							{true, "0.0.0.0", 69, "10.0.2.15", 69}};
	entry.sharedDirs = {"@shared"};
	entry.serialA = "slip";
	entry.caseId = CaseId::SEHD;
	entry.speed = kMaxSpeed;
	entry.overlayKey = OverlayKey::RightCtrl;
	entry.driveCount = 20;
	const MacFileEntry back = Parsed(MacFileText("", entry));
	CHECK(back.unknownFields.empty());
	CHECK(back.model == entry.model);
	CHECK(back.description == entry.description);
	CHECK(back.drives == entry.drives);
	CHECK(back.scsi == entry.scsi);
	CHECK(back.ethernet);
	CHECK(back.forwardedPorts == entry.forwardedPorts);
	CHECK(back.sharedDirs == entry.sharedDirs);
	CHECK(back.serialA == entry.serialA);
	CHECK(back.caseId == entry.caseId);
	CHECK(back.speed == entry.speed);
	CHECK(back.overlayKey == entry.overlayKey);
	CHECK(back.driveCount == entry.driveCount);

	entry = MacFileEntry{};
	entry.model = MacModel::Plus;
	CHECK(MacFileText(MacFileText("", back), entry) == "{\n  \"format\": 1,\n  \"model\": \"Plus\"\n}\n");
}

TEST_CASE("Writing a .mac file: what was edited elsewhere meanwhile stays")
{
	const MacFileEntry before = Parsed(R"({ "model": "Plus", "drives": [ { "image": "a.hfs" } ] })");
	MacFileEntry after = before;
	after.speed = kMaxSpeed;
	const std::string now = R"({ "model": "SE", "memory": "2M", "drives": [ { "image": "b.hfs" } ] })";
	const MacFileEntry saved = Parsed(MacFileText(now, before, after));
	CHECK(saved.speed == kMaxSpeed);
	CHECK(saved.model == MacModel::SE);
	CHECK(saved.memoryKB == 2048);
	CHECK(saved.drives[0].image == "b.hfs");
}

TEST_CASE("Writing a .mac file: fields we don't know, in ports and CD-ROM drives")
{
	const std::string text = R"({ "model": "II", "scsi": { "3": { "type": "cdrom", "image": "a.iso", "x": 1 } },
		"network": { "forwardedPorts": [ { "host": 8080, "guest": "10.0.2.15:80", "comment": "web" } ] } })";
	MacFileEntry entry = Parsed(text);
	entry.scsi[3]->image = "b.iso";
	entry.ethernet = true;
	const std::string written = MacFileText(text, entry);
	CHECK(written.contains(R"("comment": "web")"));
	CHECK(written.contains(R"({ "type": "cdrom", "image": "b.iso", "x": 1 })"));
}

TEST_CASE("Writing a .mac file: refused if something would be lost")
{
	const storage_test::TempFolder folder("mac_file_write");
	const std::filesystem::path machine = folder.path / "A.mac", json = machine / "machine.json";
	std::filesystem::create_directories(machine);
	const auto write = [&json](const std::string &text)
	{ storage_test::WriteWhole(json, {text.begin(), text.end()}); };
	write(R"({ "model": "Plus" })");
	MacFileEntry before;
	std::string error;
	REQUIRE(ParseMacFile(machine.string(), before, error));
	MacFileEntry after = before;
	after.speed = kMaxSpeed;

	const std::string mistake = R"({ "model": "Plus" "notes": "mine" })";
	write(mistake);
	CHECK(WriteMacFile(before, after).contains("mistake"));
	const auto kept = storage_test::ReadWhole(json);
	CHECK(std::string(kept.begin(), kept.end()) == mistake);

	std::filesystem::rename(machine, folder.path / "B.mac");
	CHECK(WriteMacFile(before, after).contains("renamed"));
	CHECK_FALSE(std::filesystem::exists(machine));
}

TEST_CASE("A plain file, for a folder")
{
	MacFileEntry entry;
	std::string error;
	const std::string text = R"({ "name": "Dev", "model": "Plus", "drives": [ { "image": "a.hfs" },
		{ "image": "@b.hfs" } ], "sharedFolders": [ "/c" ], "box": [ { "image": "c.dsk" } ] })";
	REQUIRE(ParseMacFileFromString(text, "dev.mac", entry, error));
	entry.rawContent = text;
	const MacFileEntry back = Parsed(TextForFolder(entry));
	CHECK(back.name == "test"); // of its path
	CHECK(back.drives[0].image == (std::filesystem::current_path() / "a.hfs").string());
	CHECK(back.drives[1].image == "@b.hfs");
	CHECK(back.box[0].image == (std::filesystem::current_path() / "c.dsk").string());
	// On Windows, it gets the letter of the current drive, and backslashes
	CHECK(back.sharedDirs[0] == std::filesystem::absolute("/c").lexically_normal().string());
}

TEST_CASE("The box of disks is written, and what was there stays")
{
	const std::string text = R"({ "model": "Plus", "box": [ { "image": "a.dsk", "note": "mine" } ] })";
	MacFileEntry entry = Parsed(text);
	entry.box.push_back({"b.dsk", false});
	entry.insertsAskedDisk = false;
	const std::string written = MacFileText(text, entry);
	CHECK(written.contains("\"note\": \"mine\""));
	const MacFileEntry back = Parsed(written);
	CHECK(back.box == entry.box);
	CHECK_FALSE(back.insertsAskedDisk);
}
