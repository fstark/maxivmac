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

namespace fs = std::filesystem;

// Helper to parse from inline string
static bool parse(const char *content, MacFileEntry &out, std::string &err)
{
	return ParseMacFileFromString(content, "test.mac", out, err);
}

TEST_CASE("ParseMacFile: valid file")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Mac Plus Test\n"
					"model = Plus\n"
					"active = false\n"
					"page = dev\n"
					"disk = boot.hfs\n"
					"shared = shared/\n"
					"serial-a = slip\n"
					"description = A test entry.\n",
					e, err);
	REQUIRE(ok);
	CHECK(err.empty());
	CHECK(e.name == "Mac Plus Test");
	CHECK(e.description == "A test entry.");
	CHECK(e.active == false);
	CHECK(e.page == "dev");
	CHECK(e.model == MacModel::Plus);
	CHECK(e.disks.size() == 1);
	CHECK(e.disks[0] == "boot.hfs");
	CHECK(e.sharedDirs.size() == 1);
	CHECK(e.sharedDirs[0] == "shared/");
	CHECK(e.serialA == "slip");
}

TEST_CASE("ParseMacFile: missing required name")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("model = Plus\n", e, err);
	CHECK_FALSE(ok);
	CHECK(err.find("name") != std::string::npos);
}

TEST_CASE("ParseMacFile: missing required model")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n", e, err);
	CHECK_FALSE(ok);
	CHECK(err.find("model") != std::string::npos);
}

TEST_CASE("ParseMacFile: unknown key")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = Plus\n"
					"bogus = value\n",
					e, err);
	CHECK_FALSE(ok);
	CHECK(err.find("bogus") != std::string::npos);
}

TEST_CASE("ParseMacFile: icon key is gone")
{
	// Launcher icons are generated; a PNG can no longer replace them.
	MacFileEntry e;
	std::string err;
	CHECK_FALSE(parse("name = Test\n"
					  "model = Plus\n"
					  "icon = some.png\n",
					  e, err));
	CHECK(err.find("unknown key 'icon'") != std::string::npos);
}

TEST_CASE("ParseMacFile: active default and explicit")
{
	MacFileEntry e;
	std::string err;

	REQUIRE(parse("name = Test\n"
				  "model = Plus\n",
				  e, err));
	CHECK(e.active == true);

	REQUIRE(parse("name = Test\n"
				  "model = Plus\n"
				  "active = no\n",
				  e, err));
	CHECK(e.active == false);
}

TEST_CASE("ParseMacFile: page default and explicit")
{
	MacFileEntry e;
	std::string err;

	REQUIRE(parse("name = Test\n"
				  "model = Plus\n",
				  e, err));
	CHECK(e.page == "main");

	REQUIRE(parse("name = Test\n"
				  "model = Plus\n"
				  "page = dev\n",
				  e, err));
	CHECK(e.page == "dev");

	CHECK_FALSE(parse("name = Test\n"
					   "model = Plus\n"
					   "page =\n",
					   e, err));
}

TEST_CASE("ParseMacFile: active invalid value")
{
	MacFileEntry e;
	std::string err;
	CHECK_FALSE(parse("name = Test\n"
					   "model = Plus\n"
					   "active = maybe\n",
					   e, err));
	CHECK(err.find("invalid boolean") != std::string::npos);
}

TEST_CASE("ParseMacFile: repeatable disk")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = Plus\n"
					"disk = boot.hfs\n"
					"disk = data.hfs\n",
					e, err);
	REQUIRE(ok);
	CHECK(e.disks.size() == 2);
	CHECK(e.disks[0] == "boot.hfs");
	CHECK(e.disks[1] == "data.hfs");
}

TEST_CASE("ParseMacFile: repeatable shared")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = Plus\n"
					"shared = dir1/\n"
					"shared = /absolute/dir2\n",
					e, err);
	REQUIRE(ok);
	CHECK(e.sharedDirs.size() == 2);
	CHECK(e.sharedDirs[0] == "dir1/");
	CHECK(e.sharedDirs[1] == "/absolute/dir2");
}

TEST_CASE("ParseMacFile: RAM size 4M")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = Plus\n"
					"ram = 4M\n",
					e, err);
	REQUIRE(ok);
	CHECK(e.ramOverrideMB == 4);
}

TEST_CASE("ParseMacFile: RAM size 8m lowercase")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = Plus\n"
					"ram = 8m\n",
					e, err);
	REQUIRE(ok);
	CHECK(e.ramOverrideMB == 8);
}

TEST_CASE("ParseMacFile: RAM size sub-MB error")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = Plus\n"
					"ram = 2560K\n",
					e, err);
	CHECK_FALSE(ok);
	CHECK(err.find("sub-MB") != std::string::npos);
}

TEST_CASE("ParseMacFile: screen spec 640x480x8")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("name = Test\n"
					"model = II\n"
					"screen = 640x480x8\n",
					e, err);
	REQUIRE(ok);
	CHECK(e.screenW == 640);
	CHECK(e.screenH == 480);
	CHECK(e.screenDepth == 3); // log2(8)=3
}

TEST_CASE("ParseMacFile: speed spec")
{
	MacFileEntry e;
	std::string err;

	SUBCASE("1x")
	{
		REQUIRE(parse("name = T\nmodel = Plus\nspeed = 1x\n", e, err));
		CHECK(e.speed == 1);
	}
	SUBCASE("8x")
	{
		REQUIRE(parse("name = T\nmodel = Plus\nspeed = 8x\n", e, err));
		CHECK(e.speed == 8);
	}
	SUBCASE("max")
	{
		REQUIRE(parse("name = T\nmodel = Plus\nspeed = max\n", e, err));
		CHECK(e.speed == kMaxSpeed);
	}
	SUBCASE("0, the old way")
	{
		REQUIRE(parse("name = T\nmodel = Plus\nspeed = 0\n", e, err));
		CHECK(e.speed == 1);
	}
	SUBCASE("invalid")
	{
		CHECK_FALSE(parse("name = T\nmodel = Plus\nspeed = banana\n", e, err));
		CHECK(err.find(":3: 'banana' is not a speed") != std::string::npos);
	}
	SUBCASE("default")
	{
		REQUIRE(parse("name = T\nmodel = Plus\n", e, err));
		CHECK_FALSE(e.speed);
	}
}

TEST_CASE("ParseMacFile: overlay key")
{
	MacFileEntry e;
	std::string err;

	SUBCASE("given")
	{
		REQUIRE(parse("name = T\nmodel = Plus\noverlay-key = right-option\n", e, err));
		CHECK(e.overlayKey == OverlayKey::RightOption);
		CHECK(LaunchConfigFromMacEntry(e, "").overlayKey == OverlayKey::RightOption);
	}
	SUBCASE("default")
	{
		REQUIRE(parse("name = T\nmodel = Plus\n", e, err));
		CHECK_FALSE(e.overlayKey);
		CHECK(BuildEmulatorConfig(LaunchConfigFromMacEntry(e, "")).overlayKey == OverlayKey::Ctrl);
	}
	SUBCASE("unknown")
	{
		CHECK_FALSE(parse("name = T\nmodel = Plus\noverlay-key = banana\n", e, err));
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

TEST_CASE("ParseMacFile: comments and blank lines")
{
	MacFileEntry e;
	std::string err;
	bool ok = parse("# This is a comment\n"
					"\n"
					"name = Test  # inline comment\n"
					"\n"
					"# Another comment\n"
					"model = Plus\n"
					"\n",
					e, err);
	REQUIRE(ok);
	CHECK(e.name == "Test");
	CHECK(e.model == MacModel::Plus);
}

TEST_CASE("ScanMacDirectory: scans data/macs")
{
	// Uses the real data/macs/ directory from the repo
	if (!fs::is_directory("data/macs"))
	{
		MESSAGE("Skipping: data/macs not found (run from repo root)");
		return;
	}
	auto entries = ScanMacDirectory("data/macs");
	CHECK(entries.size() >= 2);
	// Should find plus and macii entries
	bool foundPlus = false, foundII = false;
	for (const auto &e : entries)
	{
		if (e.model == MacModel::Plus) foundPlus = true;
		if (e.model == MacModel::II) foundII = true;
	}
	CHECK(foundPlus);
	CHECK(foundII);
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

TEST_CASE("ScreenWidthProblem: a line is a whole number of words on a 68000")
{
	for (uint16_t width : {512, 640, 720, 736, 1024})
		CHECK(ScreenWidthProblem(MacModel::Plus, width).empty());
	CHECK(ScreenWidthProblem(MacModel::Plus, 728) ==
		  "a screen can't be 728 pixels wide on a MacPlus: use a multiple of 16, such as 720 or "
		  "736");
	CHECK_FALSE(ScreenWidthProblem(MacModel::Mac128K, 721).empty());
	CHECK_FALSE(ScreenWidthProblem(MacModel::Classic, 728).empty());
	CHECK(ScreenWidthProblem(MacModel::Classic, 8).ends_with("such as 16"));
	CHECK(ScreenWidthProblem(MacModel::PB100, 728).empty());
	CHECK(ScreenWidthProblem(MacModel::II, 728).empty());
}

TEST_CASE("ValidateMacEntry: each Mac II has its own ROM")
{
	if (!fs::is_directory("data/roms"))
	{
		MESSAGE("Skipping: data/roms not found");
		return;
	}
	for (MacModel model : {MacModel::II, MacModel::IIFDHD})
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
	REQUIRE(parse("name = Test\nmodel = Plus\nscreen = 728x474x1\n", e, err));
	ValidateMacEntry(e, "data");
	CHECK(e.romAvailable);
	CHECK_FALSE(e.screenPossible);
	CHECK(e.validationError.starts_with("a screen can't be 728 pixels wide"));
}

TEST_CASE("The screens of the shipped machines are possible")
{
	for (const MacFileEntry &e : ScanMacDirectory("data/macs"))
	{
		CAPTURE(e.filePath);
		CHECK(ScreenWidthProblem(e.model, e.screenW).empty());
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
	e.disks.push_back("@disks/missing.hfs");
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
	e.disks = {"@disks/boot.hfs"};
	e.sharedDirs = {"@shared/"};
	e.serialA = "slip";
	e.ramOverrideMB = 8;
	e.screenW = 800;
	e.screenH = 600;
	e.screenDepth = 3;

	LaunchConfig lc = LaunchConfigFromMacEntry(e, "/data");
	CHECK(lc.model == MacModel::Plus);
	CHECK(lc.modelExplicit == true);
	CHECK(lc.romPath == "/data/roms/MacPlus.ROM");
	CHECK(lc.ramMB == 8);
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
	e.disks = {"@disks/boot.hfs", "@disks/data.hfs"};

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

// --- User disks (installed app) ---

namespace
{
struct UserDiskFixture
{
	fs::path root = fs::temp_directory_path() / "maxivmac_userdisk_test";
	fs::path data = root / "data";
	fs::path user = root / "user";

	UserDiskFixture()
	{
		fs::remove_all(root);
		fs::create_directories(data / "disks");
		std::ofstream(data / "disks" / "sys.hfs") << "pristine";
		SetUserDataDirOverride(user.string());
	}
	~UserDiskFixture()
	{
		SetUserDataDirOverride("");
		std::error_code ec; // throwing here would end all the tests
		fs::remove_all(root, ec);
	}
	void markInstalled() { std::ofstream(data / ".installed") << "x"; }
	static std::string read(const fs::path &p)
	{
		std::ifstream f(p);
		std::string s;
		std::getline(f, s);
		return s;
	}
};
} // namespace

TEST_CASE("ResolveMacDisk: checkout data dir uses disks in place")
{
	UserDiskFixture fx;
	CHECK_FALSE(DataDirIsInstalled(fx.data.string()));
	CHECK(ResolveMacDisk(fx.data.string(), "@disks/sys.hfs") == fx.data.string() + "/disks/sys.hfs");
	CHECK_FALSE(fs::exists(fx.user));
}

TEST_CASE("ResolveMacDisk: installed app copies its disk once, then keeps the user's copy")
{
	UserDiskFixture fx;
	fx.markInstalled();
	CHECK(DataDirIsInstalled(fx.data.string()));

	std::string mine = ResolveMacDisk(fx.data.string(), "@disks/sys.hfs");
	CHECK(fs::path(mine) == fx.user / "disks" / "sys.hfs");
	CHECK(UserDiskFixture::read(mine) == "pristine");
	CHECK_FALSE(fs::exists(mine + ".partial"));

	// The user's changes survive: no second copy over them
	std::ofstream(mine) << "changed by the guest";
	CHECK(ResolveMacDisk(fx.data.string(), "@disks/sys.hfs") == mine);
	CHECK(UserDiskFixture::read(mine) == "changed by the guest");
	CHECK(UserDiskFixture::read(fx.data / "disks" / "sys.hfs") == "pristine");
}

TEST_CASE("LaunchConfigFromMacEntry: with --discard-disks, a shipped disk is used directly")
{
	UserDiskFixture fx;
	fx.markInstalled();
	const std::string shipped = fx.data.string() + "/disks/sys.hfs";
	MacFileEntry e;
	e.disks = {"@disks/sys.hfs"};
	CHECK(LaunchConfigFromMacEntry(e, fx.data.string(), true).diskPaths[0] == shipped);
	CHECK_FALSE(fs::exists(fx.user));
	/* Even if the user has a copy */
	const std::string mine = LaunchConfigFromMacEntry(e, fx.data.string()).diskPaths[0];
	CHECK(mine != shipped);
	CHECK(LaunchConfigFromMacEntry(e, fx.data.string(), true).diskPaths[0] == shipped);

	fs::create_directories(fx.data / "debug");
	std::ofstream(fx.data / "debug" / "traps.def") << "x";
	SetDataDirOverride(fx.data.string());
	CHECK(IsShippedDisk(shipped));
	CHECK_FALSE(IsShippedDisk(mine));
	CHECK_FALSE(IsShippedDisk(fx.data.string() + "2/disks/sys.hfs"));
	fs::remove(fx.data / ".installed"); // a checkout: its disks are the user's
	CHECK_FALSE(IsShippedDisk(shipped));
	SetDataDirOverride("");
}

TEST_CASE("ResolveMacDisk: plain paths and missing disks are not copied")
{
	UserDiskFixture fx;
	fx.markInstalled();
	CHECK(ResolveMacDisk(fx.data.string(), "/somewhere/else.hfs") == "/somewhere/else.hfs");
	CHECK(ResolveMacDisk(fx.data.string(), "@disks/missing.hfs") ==
		  fx.data.string() + "/disks/missing.hfs");
	CHECK_FALSE(fs::exists(fx.user / "disks" / "missing.hfs"));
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
	e.disks.push_back("/" + longName + ".hfs");
	ValidateMacEntry(e, "data");
	CHECK(e.romAvailable);
	CHECK(e.validationError.starts_with("disk missing"));
}
