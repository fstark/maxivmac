/*
	test_mac_file_write.cpp — only what changed is written
*/

#include "doctest/doctest.h"
#include "config/mac_file_write.h"
#include "core/speed.h"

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

TEST_CASE("Writing a .mac file: the rest stays")
{
	MacFileEntry entry = Parsed(kFile);
	entry.model = MacModel::II;
	entry.ramOverrideMB = 8;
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
  "screen": { "width": 640, "height": 480, "colors": 256 }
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

	entry = MacFileEntry{};
	entry.model = MacModel::Plus;
	CHECK(MacFileText(MacFileText("", back), entry) == "{\n  \"format\": 1,\n  \"model\": \"Plus\"\n}\n");
}

TEST_CASE("A plain file, for a folder")
{
	MacFileEntry entry;
	std::string error;
	const std::string text = R"({ "name": "Dev", "model": "Plus", "drives": [ { "image": "a.hfs" },
		{ "image": "@b.hfs" } ], "sharedFolders": [ "/c" ] })";
	REQUIRE(ParseMacFileFromString(text, "dev.mac", entry, error));
	entry.rawContent = text;
	const MacFileEntry back = Parsed(TextForFolder(entry));
	CHECK(back.name == "test"); // of its path
	CHECK(back.drives[0].image == (std::filesystem::current_path() / "a.hfs").string());
	CHECK(back.drives[1].image == "@b.hfs");
	CHECK(back.sharedDirs[0] == "/c");
}
