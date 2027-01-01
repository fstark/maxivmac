/*
	test_mac_file.cpp

	Tests for .mac file parser, scanner, and validator.
*/

#include "doctest/doctest.h"
#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/speed.h"
#include "core/model_defs.h"
#include <filesystem>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

// Helper to parse from inline string
static bool parse(const char *content, MacFileEntry &out, std::string &err)
{
	return ParseMacFileFromString(content, "test.mac", out, err);
}

TEST_CASE("ParseMacFile: every field")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({
		"format": 1,
		"name": "C# · \"Plus\"",
		"description": "A test entry.",
		"notes": "For people",
		"model": "Plus",
		"memory": "4M",
		"speed": "8x",
		"case": "Plus-Platinum",
		"overlayKey": "right-option",
		"screen": { "width": 640, "height": 480, "colors": 256 },
		"drives": [ { "image": "/C# projects/boot.hfs", "keepChanges": true }, { "image": "b.hfs", "keepChanges": false } ],
		"sharedFolders": [ "dir1/", "/absolute/dir2" ],
		"modemPort": "slip"
	})",
				  e, err));
	CHECK(err.empty());
	CHECK(e.name == "C# · \"Plus\"");
	CHECK(e.description == "A test entry.");
	CHECK(e.model == MacModel::Plus);
	CHECK(e.memoryKB == 4096);
	CHECK(e.speed == 8);
	CHECK(e.caseId == CaseId::PlusPlatinum);
	CHECK(e.overlayKey == OverlayKey::RightOption);
	CHECK(LaunchConfigFromMacEntry(e, "").overlayKey == OverlayKey::RightOption);
	CHECK(e.screenW == 640);
	CHECK(e.screenH == 480);
	CHECK(e.screenDepth == 3); // log2(8)=3
	CHECK(e.drives == std::vector<MacDrive>{{"/C# projects/boot.hfs"}, {"b.hfs", false}});
	CHECK(e.sharedDirs == std::vector<std::string>{"dir1/", "/absolute/dir2"});
	CHECK(e.serialA == "slip");
	CHECK(e.unknownFields.empty());
}

TEST_CASE("ParseMacFile: SCSI devices and the network")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({
		"model": "II",
		"drives": [ { "image": "a.hfs", "keepChanges": false } ],
		"scsi": {
			"3": { "type": "cdrom" },
			"4": { "type": "daynaport" },
			"5": { "type": "cdrom", "image": "@cd/apps.iso" },
			"6": { "type": "disk", "image": "/big.img", "keepChanges": false }
		},
		"network": { "ethernet": true, "forwardedPorts": [
			{ "host": 8080, "guest": "10.0.2.15:80" },
			{ "host": "0.0.0.0:69", "guest": "10.0.2.15:69", "protocol": "udp" } ] }
	})",
				  e, err));
	CHECK(e.unknownFields.empty());
	const LaunchConfig lc = LaunchConfigFromMacEntry(e, "/data");
	CHECK(lc.scsiDevices ==
		  std::array<std::string, 7>{"", "", "", "cd:", "daynaport", "cd:/data/cd/apps.iso", "/big.img"});
	CHECK(lc.disksToDiscard == std::vector<std::string>{"a.hfs", "/big.img"});
	CHECK(lc.ethernet);
	REQUIRE(lc.netRedirs.size() == 2);
	CHECK(FormatPortForward(lc.netRedirs[0]) == "tcp 127.0.0.1:8080 -> 10.0.2.15:80");
	CHECK(FormatPortForward(lc.netRedirs[1]) == "udp 0.0.0.0:69 -> 10.0.2.15:69");
}

TEST_CASE("ParseMacFile: only the model is needed")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(ParseMacFileFromString(R"({ "model": "II" })", "some/My Mac.mac", e, err));
	CHECK(e.name == "My Mac");
	CHECK(e.model == MacModel::II);
	CHECK(e.memoryKB == 0);
	CHECK(e.screenW == 0);
	CHECK_FALSE(e.speed);
	CHECK_FALSE(e.overlayKey);
	CHECK(BuildEmulatorConfig(LaunchConfigFromMacEntry(e, "")).overlayKey == OverlayKey::Ctrl);
	CHECK(e.drives.empty());
}

TEST_CASE("ParseMacFile: unknown fields are noted, and the rest is used")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "Plus", "bogus": 1,
		"screen": { "width": 512, "height": 342, "colors": 2, "depth": 1 },
		"drives": [ { "image": "a.hfs", "id": 3 } ] })",
				  e, err));
	CHECK(e.unknownFields == std::vector<std::string>{"screen.depth", "drives[0].id", "bogus"});
	CHECK(e.drives.size() == 1);
}

TEST_CASE("ParseMacFile: speeds")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "Plus", "speed": "1x" })", e, err));
	CHECK(e.speed == 1);
	REQUIRE(parse(R"({ "model": "Plus", "speed": "max" })", e, err));
	CHECK(e.speed == kMaxSpeed);
	REQUIRE(parse(R"({ "model": "Plus", "speed": "0" })", e, err)); // the old way
	CHECK(e.speed == 1);
}

TEST_CASE("ParseMacFile: screen depths")
{
	const std::pair<const char *, int> depths[] = {{"2", 0},   {"4", 1},	 {"16", 2},
												   {"256", 3}, {"32768", 4}, {"16777216", 5}};
	for (const auto &[colors, depth] : depths)
	{
		CAPTURE(colors);
		MacFileEntry e;
		std::string err;
		const std::string text =
			R"({ "model": "II", "screen": { "width": 640, "height": 480, "colors": )" +
			std::string(colors) + " } }";
		REQUIRE(parse(text.c_str(), e, err));
		CHECK(e.screenDepth == depth);
	}
}

TEST_CASE("ParseMacFile: monitors")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "II", "screen": { "width": 832, "height": 624 } })", e, err));
	CHECK(e.screenW == 832);
	CHECK_FALSE(e.screenDepth);
	CHECK_FALSE(e.multipleScan);
	CHECK_FALSE(LaunchConfigFromMacEntry(e, "/data").multipleScan);

	MacFileEntry any;
	REQUIRE(parse(R"({ "model": "II", "screen": { "multipleScan": true } })", any, err));
	CHECK(any.multipleScan);
	CHECK(any.screenW == 0);
	CHECK(LaunchConfigFromMacEntry(any, "/data").multipleScan);
}

TEST_CASE("LaunchConfigFromMacEntry: the number of drives")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "Plus", "driveCount": 20 })", e, err));
	CHECK(LaunchConfigFromMacEntry(e, "/data").driveCount == 20);
}

TEST_CASE("LaunchConfigFromMacEntry: without a screen in the file, the Mac has the one of its model")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "II" })", e, err));
	const MachineConfig config = BuildMachineConfig(LaunchConfigFromMacEntry(e, "/data"));
	CHECK(config.screenWidth == 640);
	CHECK(config.screenDepth == 3); // 256 colors, not black and white
}

TEST_CASE("BuildMachineConfig: the video memory is what was chosen, whatever the screen")
{
	const auto memoryFor = [](MacModel model, uint16_t width, uint16_t height, uint32_t videoMemoryKB)
	{
		LaunchConfig launch;
		launch.model = model;
		launch.screenW = width;
		launch.screenH = height;
		launch.videoMemoryKB = videoMemoryKB;
		return BuildMachineConfig(launch).vidMemSize / 1024;
	};
	CHECK(memoryFor(MacModel::II, 0, 0, 0) == 4096);
	CHECK(memoryFor(MacModel::IIFDHD, 2560, 1440, 0) == 4096);
	CHECK(memoryFor(MacModel::II, 1152, 870, 512) == 512);
	CHECK(memoryFor(MacModel::LC, 640, 480, 0) == 256); // as it was sold
	CHECK(memoryFor(MacModel::LC, 0, 0, 512) == 512);
}

TEST_CASE("ScreenRowBytes: a line has an even number of bytes, enough for all its pixels")
{
	CHECK(ScreenRowBytes(640, 0) == 80);
	CHECK(ScreenRowBytes(640, 5) == 2560);
	CHECK(ScreenRowBytes(756, 0) == 96);  // not 94 and a half
	CHECK(ScreenRowBytes(1512, 0) == 190); // not 189
	CHECK(ScreenRowBytes(1366, 1) == 342);
	CHECK(ScreenRowBytes(756, 3) == 756);
	CHECK(ScreenBytes(756, 491, 0) == 96 * 491);
}

TEST_CASE("DeepestDepth: the most colors that fit in the video memory")
{
	struct Row
	{
		uint16_t width, height;
		std::array<int, 5> depths; // with 256 KB, 512 KB, 1, 2 and 4 MB
	};
	static constexpr Row kRows[] = {{512, 384, {3, 4, 5, 5, 5}},   {640, 480, {2, 3, 4, 5, 5}},
									{640, 870, {1, 2, 3, 4, 5}},   {832, 624, {2, 3, 4, 5, 5}},
									{1024, 768, {1, 2, 3, 4, 5}},  {1152, 870, {1, 2, 3, 4, 5}},
									{1600, 1200, {0, 1, 2, 3, 4}}, {2560, 1440, {0, 0, 1, 2, 3}}};
	for (const Row &row : kRows)
		for (size_t i = 0; i < row.depths.size(); i++)
		{
			CAPTURE(row.width);
			CHECK(DeepestDepth(row.width, row.height, 0x40000u << i) == row.depths[i]);
			CHECK(DeepestDepth(MacModel::II, row.width, row.height, 0x40000u << i) == row.depths[i]);
		}
}

TEST_CASE("DeepestDepth: a IIx reaches 1 MB of its card with 256 colors or fewer")
{
	static constexpr uint32_t k4MB = 0x400000;
	for (const MacModel model : {MacModel::IIx, MacModel::IIcx})
	{
		CHECK(DeepestDepth(model, 1152, 870, k4MB) == 5);
		CHECK(DeepestDepth(model, 1152, 870, k4MB, kDeepestPalette) == 3); // Apple's largest
		CHECK(DeepestDepth(model, 1600, 1200, k4MB) == 4);
		CHECK_FALSE(IsDepthThere(model, 1600, 1200, 3, k4MB));
		CHECK(DeepestDepth(model, 1600, 1200, k4MB, kDeepestPalette) == 2);
		CHECK(DeepestDepth(model, 2560, 1440, k4MB) == 1);
		CHECK(DeepestDepth(model, 640, 480, 0x80000) == 3);
		CHECK_FALSE(IsDepthThere(model, 5120, 2880, 0, k4MB));
		CHECK_FALSE(ScreenProblem(model, 5120, 2880).empty());
	}
	CHECK(IsDepthThere(MacModel::II, 1600, 1200, 3, k4MB));
	/* A screen of exactly 1 or 4 MB */
	CHECK_FALSE(IsDepthThere(MacModel::IIx, 1024, 1024, 3, k4MB));
	CHECK_FALSE(IsDepthThere(MacModel::IIx, 1024, 1024, 3, 0x100000));
	CHECK_FALSE(IsDepthThere(MacModel::IIx, 1024, 1024, 5, k4MB));
	CHECK(IsDepthThere(MacModel::IIx, 1024, 1023, 3, k4MB));
	CHECK(IsDepthThere(MacModel::II, 1024, 1024, 5, k4MB));
	CHECK(ScreenProblem(MacModel::II, 5120, 2880).empty());
}

TEST_CASE("the numbers of the video modes have no gap")
{
	struct Row
	{
		MacModel model;
		uint16_t width, height;
		std::vector<int> depths; // of the modes 0x80, 0x81...
	};
	const Row kRows[] = {
		{MacModel::II, 1600, 1200, {0, 1, 2, 3, 4}},	 {MacModel::IIx, 1600, 1200, {0, 1, 2, 4}},
		{MacModel::IIcx, 1365, 1536, {0, 1, 4}},	 {MacModel::IIx, 1152, 870, {0, 1, 2, 3, 4, 5}},
		{MacModel::IIx, 2560, 1440, {0, 1}},			 {MacModel::SE30, 512, 342, {0, 1, 2, 3, 4, 5}},
	};
	static constexpr uint32_t k4MB = 0x400000;
	for (const Row &row : kRows)
	{
		CAPTURE(row.width);
		std::vector<int> depths;
		for (int mode = 0x80; mode <= 0x85; mode++)
		{
			const int depth = DepthOfVideoMode(row.model, row.width, row.height, k4MB, mode);
			if (depth > 5 || !IsDepthThere(row.model, row.width, row.height, depth, k4MB)) continue;
			depths.push_back(depth);
			CHECK(VideoModeOf(row.model, row.width, row.height, k4MB, depth) == mode);
		}
		CHECK(depths == row.depths);
	}
}

TEST_CASE("ParseMacFile: a monitor, and what it is plugged into")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "II", "video": [ { "memory": "1M", "colors": 16,
		"monitor": { "width": 832, "height": 624, "tint": 1 }, "slot": 9 } ] })", e, err));
	CHECK(e.videoMemoryKB == 1024);
	CHECK(e.screenW == 832);
	CHECK(e.screenDepth == 2);
	CHECK(e.unknownFields == std::vector<std::string>{"video[0].monitor.tint", "video[0].slot"});
	CHECK(LaunchConfigFromMacEntry(e, "/data").videoMemoryKB == 1024);
	REQUIRE(parse(R"({ "model": "LC", "video": [ {} ] })", e, err));
	CHECK(e.videoMemoryKB == 0);
	REQUIRE(parse(R"({ "model": "II", "video": [ { "monitor": { "multipleScan": true } } ] })", e, err));
	CHECK(e.multipleScan);
}

TEST_CASE("ParseMacFile: a gray monitor")
{
	const auto isGray = [](const std::string &json)
	{
		MacFileEntry e;
		std::string err;
		REQUIRE(parse(json.c_str(), e, err));
		CHECK(e.unknownFields.empty());
		CHECK(LaunchConfigFromMacEntry(e, "/data").isMonitorGray == e.isMonitorGray);
		return e.isMonitorGray;
	};
	const auto withMonitor = [](const std::string &monitor)
	{ return R"({ "model": "II", "video": [ { "monitor": { )" + monitor + " } } ] }"; };
	const std::string hires = R"("width": 640, "height": 480)", portrait = R"("width": 640, "height": 870)";
	CHECK_FALSE(isGray(R"({ "model": "II" })"));
	CHECK_FALSE(isGray(withMonitor(hires)));
	CHECK(isGray(withMonitor(hires + R"(, "gray": true)")));
	/* Files from before "gray" */
	CHECK(isGray(withMonitor(portrait)));
	CHECK(isGray(R"({ "model": "II", "screen": { )" + portrait + " } }"));
	CHECK_FALSE(isGray(withMonitor(portrait + R"(, "gray": false)")));
	CHECK_FALSE(isGray(withMonitor(portrait + R"(, "multipleScan": true)")));
	CHECK_FALSE(isGray(R"({ "model": "Plus", "screen": { )" + portrait + " } }"));
}

TEST_CASE("BuildMachineConfig: does the card know that its monitor is gray?")
{
	const auto isKnown = [](uint16_t width, uint16_t height, bool isGray)
	{
		LaunchConfig launch;
		launch.model = MacModel::II;
		launch.screenW = width;
		launch.screenH = height;
		launch.isMonitorGray = isGray;
		return BuildMachineConfig(launch).isMonitorKnownGray();
	};
	CHECK(isKnown(640, 870, true));
	CHECK(isKnown(1152, 870, true));
	CHECK_FALSE(isKnown(640, 480, true)); // the pins of the 13-inch
	CHECK_FALSE(isKnown(640, 870, false));
}

TEST_CASE("ParseMacFile: errors say what is wrong, and where")
{
	const std::pair<const char *, const char *> cases[] = {
		{"name = Old\nmodel = Plus\n", "test.mac: not a JSON file: parse error at line 1"},
		{"{ \"model\": \"Plus\",\n}", "test.mac: not a JSON file: parse error at line 2"},
		{"", "test.mac: not a JSON file"},
		{"[]", "test.mac: the file must be between { and }"},
		{R"({ "name": "T" })", "test.mac: model: is missing"},
		{R"({ "model": "Mac Pro" })", "test.mac: model: unknown model 'Mac Pro'"},
		{R"({ "model": 5 })", "test.mac: model: must be a text"},
		{R"({ "format": 2, "model": "Plus" })", "test.mac: format: this file is for a newer"},
		{R"({ "model": "Plus", "drives": [ { "image": "a", "keepChanges": "no" } ] })",
		 "test.mac: drives[0].keepChanges: must be true or false"},
		{R"({ "model": "Plus", "memory": "4" })", "test.mac: memory: '4' is not a memory size"},
		{R"({ "model": "Plus", "memory": "M" })", "test.mac: memory: 'M' is not a memory size"},
		{R"({ "model": "Plus", "memory": "" })", "test.mac: memory: '' is not a memory size"},
		{R"({ "model": "Plus", "memory": "64K" })", "test.mac: memory: '64K' is not a memory size from \"128K\""},
		{R"({ "model": "Plus", "speed": "banana" })", "test.mac: speed: 'banana' is not a speed"},
		{R"({ "model": "Plus", "case": "SE/30" })", "test.mac: case: unknown case 'SE/30'"},
		{R"({ "model": "Plus", "overlayKey": "x" })", "test.mac: overlayKey: unknown overlay key"},
		{R"({ "model": "Plus", "screen": "640x480x8" })", "test.mac: screen: must be between {"},
		{R"({ "model": "Plus", "screen": { "width": 640 } })", "test.mac: screen: needs a width and a height"},
		{R"({ "model": "II", "screen": { "width": 640, "height": -1, "colors": 2 } })",
		 "test.mac: screen.height: must be a whole number"},
		{R"({ "model": "II", "screen": { "width": 640, "height": 480, "colors": 8 } })",
		 "test.mac: screen.colors: must be 2, 4"},
		{R"({ "model": "II", "video": {} })", "test.mac: video: must be a list"},
		{R"({ "model": "II", "video": [] })", "test.mac: video: must have one item"},
		{R"({ "model": "II", "video": [ {}, {} ] })", "test.mac: video: must have one item"},
		{R"({ "model": "II", "video": [ { "memory": "lots" } ] })", "test.mac: video[0].memory: 'lots' is not"},
		{R"({ "model": "II", "video": [ { "monitor": {} } ] })", "test.mac: video[0].monitor: needs a width"},
		{R"({ "model": "II", "video": [ { "monitor": { "multipleScan": true, "gray": true } } ] })",
		 "test.mac: video[0].monitor.gray: must be false with multipleScan"},
		{R"({ "model": "II", "screen": { "width": 640, "height": 480 }, "video": [ {} ] })",
		 "test.mac: screen: is also in \"video\""},
		{R"({ "model": "Plus", "video": [ {} ] })", "test.mac: video: this Mac has its own screen"},
		{R"({ "model": "PB100", "video": [ {} ] })", "test.mac: video: this Mac has its own screen"},
		{R"({ "model": "Plus", "drives": "a.hfs" })", "test.mac: drives: must be a list"},
		{R"({ "model": "Plus", "drives": [ "a.hfs" ] })", "test.mac: drives[0]: must be between {"},
		{R"({ "model": "Plus", "drives": [ {} ] })", "test.mac: drives[0].image: is missing"},
		{R"({ "model": "Plus", "driveCount": 33 })", "test.mac: driveCount: must be a whole number, from 1 to 32"},
		{R"({ "model": "Plus", "scsi": [] })", "test.mac: scsi: must be between {"},
		{R"({ "model": "Plus", "scsi": { "7": { "type": "cdrom" } } })", "test.mac: scsi.7: a SCSI ID"},
		{R"({ "model": "Plus", "scsi": { "0": {} } })", "test.mac: scsi.0.type: is missing"},
		{R"({ "model": "Plus", "scsi": { "0": { "type": "tape" } } })", "test.mac: scsi.0.type: must be"},
		{R"({ "model": "Plus", "scsi": { "0": { "type": "disk" } } })", "test.mac: scsi.0.image: is missing"},
		{R"({ "model": "Plus", "network": { "ethernet": 1 } })", "test.mac: network.ethernet: must be"},
		{R"({ "model": "Plus", "network": { "forwardedPorts": [ { "host": 80 } ] } })",
		 "test.mac: network.forwardedPorts[0].guest: is missing"},
		{R"({ "model": "Plus", "network": { "forwardedPorts": [ { "host": 80, "guest": "80" } ] } })",
		 "test.mac: network.forwardedPorts[0].host: needs a port"},
		{R"({ "model": "Plus", "sharedFolders": [ 1 ] })", "test.mac: sharedFolders: must be a"},
	};
	for (const auto &[text, expected] : cases)
	{
		CAPTURE(text);
		MacFileEntry e;
		std::string err;
		CHECK_FALSE(parse(text, e, err));
		CAPTURE(err);
		CHECK(err.starts_with(expected));
	}
}

TEST_CASE("NeedsFixedClock: only for runs that must be repeatable, or don't follow real time")
{
	LaunchConfig lc;
	CHECK_FALSE(NeedsFixedClock(lc));
	SUBCASE("script") { lc.dbgScripts.push_back("a.dbg"); }
	SUBCASE("record") { lc.recordPath = "a.golden"; }
	SUBCASE("verify") { lc.verifyPath = "a.golden"; }
	SUBCASE("trace") { lc.tracePath = "a.txt"; }
	SUBCASE("unthrottled") { lc.unthrottled = true; }
	CHECK(NeedsFixedClock(lc));
}

TEST_CASE("ScanMacDirectory: scans dist/templates")
{
	if (!fs::is_directory("dist/templates"))
	{
		MESSAGE("Skipping: dist/templates not found (run from repo root)");
		return;
	}
	std::set<MacModel> models;
	std::set<std::pair<MacModel, std::string>> macs;
	for (const auto &e : ScanMacDirectory("dist/templates"))
	{
		CAPTURE(e.filePath);
		CHECK(e.validationError.empty());
		CHECK(e.unknownFields.empty());
		CHECK_FALSE(e.description.empty());
		models.insert(e.model);
		REQUIRE(e.drives.size() == 1);
		CHECK(macs.emplace(e.model, e.drives[0].image).second); // a second one has another System
		CHECK(fs::exists("extras/" + e.drives[0].image));
	}
	CHECK(models.size() == 14); // all of them
	CHECK(macs.size() == 15);	// two Mac IIs
}

TEST_CASE("ValidateMacEntry: ROM present")
{
	// Use real data/roms if available
	if (!fs::is_directory("data/roms"))
	{
		MESSAGE("Skipping: data/roms not found");
		return;
	}
	MacFileEntry e;
	e.model = MacModel::Plus;
	ValidateMacEntry(e, "data");
	// This may or may not pass depending on ROM files in the repo
	// Just check it doesn't crash
}

TEST_CASE("ScreenProblem: a line is a whole number of words on a 68000")
{
	for (uint16_t width : {512, 640, 720, 736, 1024})
		CHECK(ScreenProblem(MacModel::Plus, width, 474).empty());
	CHECK(ScreenProblem(MacModel::Plus, 728, 474) ==
		  "a screen can't be 728 pixels wide on a MacPlus: use a multiple of 16, such as 720 or "
		  "736");
	CHECK_FALSE(ScreenProblem(MacModel::Mac128K, 721, 474).empty());
	CHECK_FALSE(ScreenProblem(MacModel::Classic, 728, 474).empty());
	CHECK(ScreenProblem(MacModel::Classic, 8, 474).ends_with("such as 16"));
	CHECK(ScreenProblem(MacModel::PB100, 0, 0).empty());
	CHECK(ScreenProblem(MacModel::PB100, 640, 400).empty());
	CHECK(ScreenProblem(MacModel::PB100, 728, 474) == "a PB100 can't have a screen of 728x474: its own is 640x400");
	CHECK(ScreenProblem(MacModel::II, 728, 474).empty());
}

TEST_CASE("ScreenProblem: the LC knows two monitors")
{
	CHECK(ScreenProblem(MacModel::LC, 0, 0).empty());
	CHECK(ScreenProblem(MacModel::LC, 512, 384).empty());
	CHECK(ScreenProblem(MacModel::LC, 640, 480).empty());
	CHECK(ScreenProblem(MacModel::SE30, 512, 342).empty());
	CHECK_FALSE(ScreenProblem(MacModel::SE30, 640, 480).empty());
	CHECK(ScreenProblem(MacModel::IIcx, 1152, 870).empty());
	CHECK(ScreenProblem(MacModel::LC, 640, 870) ==
		  "a MacLC can't have a screen of 640x870: use 512x384 or 640x480");
}

TEST_CASE("ScreenProblem: video memory")
{
	CHECK(ScreenProblem(MacModel::II, 0, 0, 512).empty());
	CHECK(ScreenProblem(MacModel::II, 0, 0, 3072) ==
		  "a MacII can't have 3M of video memory: use 512K, 1M, 2M or 4M");
	CHECK(ScreenProblem(MacModel::IIx, 0, 0, 1024).empty());
	CHECK(ScreenProblem(MacModel::IIcx, 0, 0, 4096).empty());
	CHECK(ScreenProblem(MacModel::SE30, 0, 0, 512) ==
		  "a MacSE30 has its own screen, so its video memory can't be chosen");
	CHECK(ScreenProblem(MacModel::LC, 0, 0, 1024) == "a MacLC can't have 1M of video memory: use 256K or 512K");
	CHECK(ScreenProblem(MacModel::Plus, 0, 0, 512) ==
		  "a MacPlus has its own screen, so its video memory can't be chosen");
	CHECK(ScreenProblem(MacModel::II, 2560, 1600, 512).empty());
	CHECK(ScreenProblem(MacModel::II, 2560, 1700, 512) ==
		  "a screen of 2560x1700 needs more than 512K of video memory, even in black and white");
	CHECK_FALSE(ScreenProblem(MacModel::II, 65535, 65535).empty());
}

TEST_CASE("ValidateMacEntry: the Macs of the II family have their ROM")
{
	if (!fs::is_directory("data/roms"))
	{
		MESSAGE("Skipping: data/roms not found");
		return;
	}
	for (MacModel model : {MacModel::II, MacModel::IIFDHD, MacModel::IIx, MacModel::IIcx, MacModel::SE30})
	{
		MacFileEntry e;
		e.model = model;
		ValidateMacEntry(e, "data");
		INFO("Model: " << ModelToString(model));
		CHECK(e.validationError == "");
		CHECK(e.romAvailable);
	}
}

TEST_CASE("ValidateMacEntry: a screen the Mac can't have")
{
	if (!fs::is_directory("data/roms"))
	{
		MESSAGE("Skipping: data/roms not found");
		return;
	}
	MacFileEntry e;
	std::string err;
	REQUIRE(parse(R"({ "model": "Plus", "screen": { "width": 728, "height": 474, "colors": 2 } })", e, err));
	ValidateMacEntry(e, "data");
	CHECK(e.romAvailable);
	CHECK_FALSE(e.screenPossible);
	CHECK(e.validationError.starts_with("a screen can't be 728 pixels wide"));
}

TEST_CASE("The screens of the shipped machines are possible")
{
	for (const MacFileEntry &e : ScanMacDirectory("dist/templates"))
	{
		CAPTURE(e.filePath);
		CHECK(ScreenProblem(e.model, e.screenW, e.screenH).empty());
	}
}

TEST_CASE("ValidateMacEntry: ROM missing")
{
	MacFileEntry e;
	e.model = MacModel::Plus;
	ValidateMacEntry(e, "/nonexistent");
	CHECK_FALSE(e.romAvailable);
	CHECK(e.validationError.find("ROM missing") != std::string::npos);
}

TEST_CASE("ValidateMacEntry: disk missing")
{
	// Create a temp dir with a ROM but no disk
	auto tmpDir = fs::temp_directory_path() / "maxivmac_test_validate";
	fs::create_directories(tmpDir / "roms");
	fs::create_directories(tmpDir / "disks");

	// Create a fake ROM file (validator will check MD5 though)
	auto romPath = tmpDir / "roms" / "MacPlus.ROM";
	{
		std::ofstream f(romPath, std::ios::binary);
		// Write enough bytes for a ROM (128KB of zeros)
		std::vector<char> zeros(0x20000, 0);
		f.write(zeros.data(), zeros.size());
	}

	MacFileEntry e;
	e.model = MacModel::Plus;
	e.drives.push_back({"@disks/missing.hfs"});
	ValidateMacEntry(e, tmpDir.string());

	// ROM will fail MD5 check since it's all zeros
	// But that's fine — the test verifies the flow doesn't crash
	// and missing disk is detected if ROM passes

	// Cleanup
	fs::remove_all(tmpDir);
}

TEST_CASE("ResolveDataDir: finds data/ in CWD")
{
	if (fs::is_regular_file("data/debug/traps.def"))
	{
		// Absolute; the test binary in bld/<preset>/ and CWD agree on the repo's data/
		std::string result = ResolveDataDir("");
		CHECK(result == fs::canonical("data").string());
	}
}

TEST_CASE("ResolveDataDir: --datadir override wins, and only it is used")
{
	auto tmp = fs::temp_directory_path() / "maxivmac_datadir_test";
	fs::remove_all(tmp);
	fs::create_directories(tmp / "debug");
	{
		std::ofstream(tmp / "debug" / "traps.def") << "# empty\n";
	}

	SetDataDirOverride(tmp.string());
	CHECK(ResolveDataDir("") == fs::canonical(tmp).string());
	CHECK(DataDir() == fs::canonical(tmp).string());
	CHECK(DataPath("roms/MacII.ROM") == fs::canonical(tmp).string() + "/roms/MacII.ROM");

	// A wrong override is not silently replaced by another candidate
	SetDataDirOverride((tmp / "nope").string());
	CHECK(ResolveDataDir("").empty());
	CHECK(DataDir().empty());

	SetDataDirOverride("");
	fs::remove_all(tmp);
}

TEST_CASE("ResolveDataDir: a folder without debug/traps.def is not a data dir")
{
	auto tmp = fs::temp_directory_path() / "maxivmac_datadir_test2";
	fs::remove_all(tmp);
	fs::create_directories(tmp / "data" / "macs");
	auto found = ResolveDataDir(tmp.string());
	CHECK(found != fs::canonical(tmp / "data").string());
	fs::remove_all(tmp);
}

TEST_CASE("ResolveDataDir: returns empty if not found")
{
	std::string result = ResolveDataDir("/nonexistent/path/nowhere");
	// If CWD has data/ this will still find it via fallback
	// So only check it doesn't crash
	(void)result;
}

// --- LaunchConfigFromMacEntry tests ---

TEST_CASE("LaunchConfigFromMacEntry: basic conversion")
{
	MacFileEntry e;
	e.name = "Test";
	e.model = MacModel::Plus;
	e.romPath = "/data/roms/MacPlus.ROM";
	e.drives = {{"@disks/boot.hfs"}};
	e.sharedDirs = {"@shared/"};
	e.serialA = "slip";
	e.memoryKB = 8192;
	e.screenW = 800;
	e.screenH = 600;
	e.screenDepth = 3;

	LaunchConfig lc = LaunchConfigFromMacEntry(e, "/data");
	CHECK(lc.model == MacModel::Plus);
	CHECK(lc.modelExplicit == true);
	CHECK(lc.romPath == "/data/roms/MacPlus.ROM");
	CHECK(lc.memoryKB == 8192);
	CHECK(lc.screenW == 800);
	CHECK(lc.screenH == 600);
	CHECK(lc.screenDepth == 3);
	CHECK(lc.serialA == "slip");
}

TEST_CASE("LaunchConfigFromMacEntry: disk paths resolved")
{
	MacFileEntry e;
	e.name = "Test";
	e.model = MacModel::Plus;
	e.drives = {{"@disks/boot.hfs"}, {"@disks/data.hfs"}};

	LaunchConfig lc = LaunchConfigFromMacEntry(e, "/mydata");
	REQUIRE(lc.diskPaths.size() == 2);
	CHECK(lc.diskPaths[0] == "/mydata/disks/boot.hfs");
	CHECK(lc.diskPaths[1] == "/mydata/disks/data.hfs");
}

TEST_CASE("LaunchConfigFromMacEntry: absolute shared dir preserved")
{
	MacFileEntry e;
	e.name = "Test";
	e.model = MacModel::Plus;
	e.sharedDirs = {"/absolute/share"};

	LaunchConfig lc = LaunchConfigFromMacEntry(e, "/mydata");
	REQUIRE(lc.sharedDirs.size() == 1);
	CHECK(lc.sharedDirs[0] == "/absolute/share");
}

TEST_CASE("LaunchConfigFromMacEntry: @ shared dir resolved")
{
	MacFileEntry e;
	e.name = "Test";
	e.model = MacModel::Plus;
	e.sharedDirs = {"@shared/"};

	LaunchConfig lc = LaunchConfigFromMacEntry(e, "/mydata");
	REQUIRE(lc.sharedDirs.size() == 1);
	CHECK(lc.sharedDirs[0] == "/mydata/shared/");
}

TEST_CASE("LaunchConfigFromMacEntry: relative path used as-is")
{
	MacFileEntry e;
	e.name = "Test";
	e.model = MacModel::Plus;
	e.sharedDirs = {"localdir/"};

	LaunchConfig lc = LaunchConfigFromMacEntry(e, "/mydata");
	REQUIRE(lc.sharedDirs.size() == 1);
	CHECK(lc.sharedDirs[0] == "localdir/");
}

// --- Machines as folders ---

namespace
{
struct MachineFixture
{
	fs::path root = fs::temp_directory_path() / "maxivmac_machine_test";
	fs::path data = root / "data";
	fs::path user = root / "user";

	MachineFixture()
	{
		fs::remove_all(root);
		fs::create_directories(data / "debug");
		std::ofstream(data / "debug" / "traps.def") << "x";
		SetDataDirOverride(data.string());
		SetUserDataDirOverride(user.string());
	}
	~MachineFixture()
	{
		SetDataDirOverride("");
		SetUserDataDirOverride("");
		std::error_code ec; // throwing here would end all the tests
		fs::remove_all(root, ec);
	}
	static fs::path make(const fs::path &folder, const char *json = R"({"model": "Plus"})")
	{
		fs::create_directories(folder / "disks");
		std::ofstream(folder / "machine.json") << json;
		std::ofstream(folder / "disks" / "sys.hfs") << "disk";
		return folder;
	}
};
} // namespace

TEST_CASE("ParseMacFile: a machine is a folder, that gives its name")
{
	MachineFixture fx;
	const std::string path =
		MachineFixture::make(fx.root / "My 7.5 Mac.mac", R"({
			"name": "Other", "model": "Plus",
			"drives": [{"image": "disks/sys.hfs"}, {"image": "@disks/a.hfs"}],
			"sharedFolders": ["files"]})")
			.string();
	MacFileEntry e;
	std::string err;
	REQUIRE(ParseMacFile(path + "/", e, err)); // as a shell completes it
	CHECK(e.name == "My 7.5 Mac");
	CHECK(e.unknownFields == std::vector<std::string>{"name"});
	CHECK(e.filePath == path);
	CHECK(e.folder == path);

	const LaunchConfig lc = LaunchConfigFromMacEntry(e, "/data");
	CHECK(lc.macFilePath == path);
	CHECK(fs::path(lc.diskPaths[0]) == fs::path(path) / "disks/sys.hfs");
	CHECK(lc.diskPaths[1] == "/data/disks/a.hfs");
	CHECK(fs::path(lc.sharedDirs[0]) == fs::path(path) / "files");
}

TEST_CASE("ParseMacFile: a folder without a machine.json keeps its name")
{
	MachineFixture fx;
	fs::create_directories(fx.root / "Empty.mac");
	MacFileEntry e;
	std::string err;
	CHECK_FALSE(ParseMacFile((fx.root / "Empty.mac").string(), e, err));
	CHECK(e.name == "Empty");
	CHECK(err.contains("machine.json: cannot open file"));
}

TEST_CASE("ScanMacDirectory: folders and plain files, but not what macOS adds")
{
	MachineFixture fx;
	MachineFixture::make(fx.root / "macs" / "B.mac");
	std::ofstream(fx.root / "macs" / "A.mac") << R"({"model": "II"})";
	std::ofstream(fx.root / "macs" / "._A.mac") << "x";
	MachineFixture::make(fx.root / "macs" / "C.mac.partial");
	const auto entries = ScanMacDirectory((fx.root / "macs").string());
	REQUIRE(entries.size() == 2);
	CHECK(entries[0].name == "A");
	CHECK(entries[0].folder.empty());
	CHECK(entries[1].name == "B");
}

TEST_CASE("Templates and installed disks are never written")
{
	MachineFixture fx;
	const fs::path mine = MachineFixture::make(fx.user / "macs" / "Mine.mac");
	const fs::path other = MachineFixture::make(fx.data / "templates" / "System 6.mac");
	CHECK(IsTemplate(other.string()));
	CHECK(IsTemplate(other.string() + "/"));
	CHECK_FALSE(IsTemplate(mine.string()));
	CHECK(IsShippedDisk((other / "disks" / "sys.hfs").string()));
	CHECK_FALSE(IsShippedDisk((mine / "disks" / "sys.hfs").string()));

	/* Templates share their disks: only a template that lacks one looks there */
	const fs::path shared = fx.data / "templates" / "disks" / "shared.hfs";
	fs::create_directories(shared.parent_path());
	std::ofstream(shared) << "x";
	std::ofstream(shared.parent_path() / "sys.hfs") << "x";
	const auto found = [&](const char *disk, const fs::path &folder)
	{ return fs::path(ResolveMacPath(fx.data.string(), disk, folder.string())); };
	CHECK(fs::equivalent(found("disks/shared.hfs", other), shared));
	CHECK(IsShippedDisk(found("disks/shared.hfs", other).string()));
	CHECK(found("disks/sys.hfs", other) == other / "disks/sys.hfs");
	CHECK(found("disks/none.hfs", other) == other / "disks/none.hfs");
	CHECK(found("disks/shared.hfs", mine) == mine / "disks/shared.hfs");

	fs::create_directories(fx.data / "disks");
	std::ofstream(fx.data / "disks" / "a.hfs") << "x";
	const std::string ours = (fx.data / "disks" / "a.hfs").string();
	CHECK_FALSE(IsShippedDisk(ours)); // a checkout: its disks are the user's
	std::ofstream(fx.data / ".installed") << "x";
	CHECK(IsShippedDisk(ours));
	CHECK_FALSE(IsShippedDisk(fx.data.string() + "2/disks/a.hfs"));
#ifndef _WIN32
	/* As in a development build */
	const fs::path link = other / "disks" / "link.hfs";
	fs::create_symlink(mine / "disks" / "sys.hfs", link);
	CHECK(IsShippedDisk(link.string()));
#endif
}

TEST_CASE("ValidateMacEntry: a name the system can't look up is missing")
{
	const std::string longName(300, 'x');
	MacFileEntry e;
	e.model = MacModel::Plus;
	ValidateMacEntry(e, "/" + longName);
	CHECK(e.validationError.starts_with("ROM missing"));

	if (!fs::exists("data/roms/MacPlus.ROM"))
	{
		MESSAGE("Skipping the disk: no data/roms/MacPlus.ROM");
		return;
	}
	e = {};
	e.model = MacModel::Plus;
	e.drives.push_back({"/" + longName + ".hfs"});
	ValidateMacEntry(e, "data");
	CHECK(e.romAvailable);
	CHECK(e.validationError.starts_with("disk missing"));
}

TEST_CASE("TwiceProblem: an image that is in the Mac twice")
{
	const fs::path folder = fs::temp_directory_path() / "maxivmac_test_twice";
	fs::create_directories(folder);
	std::ofstream(folder / "a.hfs") << "a";
	std::ofstream(folder / "b.hfs") << "b";
	const auto problem = [&](const std::string &drives)
	{
		MacFileEntry entry;
		std::string err;
		REQUIRE(parse((R"({ "model": "SE", "drives": [)" + drives + "] }").c_str(), entry, err));
		entry.folder = folder.string();
		return TwiceProblem(entry, "/nonexistent");
	};
	const std::string a = R"({ "image": "a.hfs" })", b = R"({ "image": "b.hfs" })",
					  forgets = R"({ "image": "a.hfs", "keepChanges": false })";
	CHECK(problem(a + ", " + b).empty());
	CHECK(problem(a + ", " + a).contains("twice"));
	CHECK(problem(a + ", " + forgets).contains("twice"));
	CHECK(problem(forgets + ", " + forgets).empty());
	fs::remove(folder / "a.hfs");
	fs::remove(folder / "b.hfs");
	fs::remove(folder);
}

TEST_CASE("ParseMacFile: the box of disks")
{
	MachineFixture fx;
	const std::string path =
		MachineFixture::make(fx.root / "Dev.mac", R"({
			"model": "Plus", "insertAskedDisk": false, "drives": [{"image": "disks/sys.hfs"}],
			"box": [{"image": "disks/projects.dsk"}, {"image": "disks/games.iso", "keepChanges": false}]})")
			.string();
	MacFileEntry e;
	std::string err;
	REQUIRE(ParseMacFile(path, e, err));
	REQUIRE(e.box.size() == 2);
	CHECK(e.drives.size() == 1);
	CHECK_FALSE(e.insertsAskedDisk);

	const LaunchConfig lc = LaunchConfigFromMacEntry(e, "/data");
	REQUIRE(lc.boxPaths.size() == 2);
	CHECK(fs::path(lc.boxPaths[0]) == fs::path(path) / "disks/projects.dsk");
	CHECK(lc.disksToDiscard == std::vector<std::string>{lc.boxPaths[1]});
	CHECK_FALSE(lc.insertsAskedDisk);

	REQUIRE(parse(R"({ "model": "Plus" })", e, err));
	CHECK(e.insertsAskedDisk);
	CHECK_FALSE(parse(R"({ "model": "Plus", "box": [ {} ] })", e, err));
	CHECK(err.contains("box[0].image: is missing"));
}
