/*
	test_extfs.cpp — the shared drive's command handlers, driven the way
	the guest INIT drives them: a parameter block in guest RAM, a command
	code, and the register block.
*/
#include <doctest/doctest.h>
#include "core/extfs_log.h"
#include "core/extn_clip.h"
#include "core/extn_extfs.h"
#include "cpu/disasm.h"
#include "debugger/debugger.h"
#include "storage/drive_constants.h"
#include "storage/host_volume.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

extern uint8_t g_ram[4096]; // test_stubs.cpp
extern uint8_t get_vm_byte(uint32_t addr);
extern uint32_t get_vm_long(uint32_t addr);

/* ── Link stubs ───────────────────────────────────── */

void put_vm_byte(uint32_t addr, uint8_t b)
{
	if (addr < sizeof(g_ram)) g_ram[addr] = b;
}

void extfsLogTrap(uint16_t, uint32_t, uint16_t, int16_t, uint16_t) {}
void DumpRecentDisasm() {}

Debugger *Debugger::instance()
{
	return nullptr;
}
void Debugger::guestError(const std::string &) {}
void Debugger::guestFatal(const std::string &) {}


namespace
{

/* Command codes and parameter block offsets, as in macsrc/init/defs.h */
constexpr uint16_t kRead = 0x205, kWrite = 0x211, kSetEOF = 0x218, kClose = 0x206;
constexpr uint16_t kGetCatInfo = 0x230, kOpen = 0x232, kCreate = 0x238, kDelete = 0x239,
				   kSetVol = 0x246;
constexpr uint16_t kOpenWD = 0x242;
constexpr uint16_t kNotOurs = 0xFFFE;
constexpr uint32_t kRootDir = 2;

constexpr uint32_t kPB = 0x800, kName = 0x900, kBuf = 0xA00;

void put16(uint32_t a, uint16_t v)
{
	put_vm_byte(a, static_cast<uint8_t>(v >> 8));
	put_vm_byte(a + 1, static_cast<uint8_t>(v));
}
void put32(uint32_t a, uint32_t v)
{
	put16(a, static_cast<uint16_t>(v >> 16));
	put16(a + 2, static_cast<uint16_t>(v));
}
int16_t get16(uint32_t a)
{
	return static_cast<int16_t>((get_vm_byte(a) << 8) | get_vm_byte(a + 1));
}

std::string slurp(const fs::path &p)
{
	std::ifstream f(p, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

struct Result
{
	uint32_t reg[8] = {};
	uint16_t code = 0;
	int16_t err() const { return static_cast<int16_t>(code); }
};

Result call(uint16_t cmd, uint32_t r0, uint32_t r1 = 0, uint32_t r2 = 0, uint32_t r3 = 0)
{
	Result r;
	r.reg[0] = r0;
	r.reg[1] = r1;
	r.reg[2] = r2;
	r.reg[3] = r3;
	ExtnExtFSDispatch(cmd, r.reg, r.code);
	return r;
}

/* A mounted shared folder, unmounted and deleted at the end of the test. */
struct Share
{
	fs::path path;
	int slot;
	explicit Share(const char *name) : path(fs::temp_directory_path() / "test_extfs" / name)
	{
		fs::remove_all(path);
		fs::create_directories(path);
		slot = ExtFSMountDrive(path);
	}
	~Share()
	{
		ExtFSUnmountDrive(slot);
		std::error_code ec; // throwing here would end all the tests
		fs::remove_all(path, ec);
	}
	int16_t vRef() const { return static_cast<int16_t>(-(storage::kBaseVRefNum + slot)); }
};

/* Fill a parameter block: name (none if null), volume, directory.
   Drops the catalog first, as the GUI does every two seconds, so that files
   the test has just added are seen. */
void setPB(const char *name, int16_t vRefNum, uint32_t dirID = 0)
{
	ExtFS_RefreshCatalogs();
	for (uint32_t i = 0; i < 128; ++i)
		put_vm_byte(kPB + i, 0);
	if (name)
	{
		std::string s(name);
		put_vm_byte(kName, static_cast<uint8_t>(s.size()));
		for (uint32_t i = 0; i < s.size(); ++i)
			put_vm_byte(kName + 1 + i, static_cast<uint8_t>(s[i]));
		put32(kPB + 18, kName);
	}
	put16(kPB + 22, static_cast<uint16_t>(vRefNum));
	put32(kPB + 48, dirID);
}

uint32_t dirIDOf(const char *name, int16_t vRef)
{
	setPB(name, vRef, kRootDir);
	REQUIRE(call(kGetCatInfo, kPB, 1).err() == 0);
	return get_vm_long(kPB + 48);
}

int16_t openWD(int16_t vRef, uint32_t dirID)
{
	setPB(nullptr, vRef, dirID);
	REQUIRE(call(kOpenWD, kPB).err() == 0);
	return get16(kPB + 22);
}

/* Create a file on the default volume, as an application does after SetVol.
   DefVCBPtr ($352) is what the INIT updates from the returned slot. */
void createOnDefault(const char *name, const Share &s)
{
	constexpr uint32_t kVCB = 0xC00;
	put32(0x352, kVCB);
	put16(kVCB + 78, static_cast<uint16_t>(s.vRef()));
	setPB(name, 0);
	CHECK(call(kCreate, kPB, 0).err() == 0);
	put32(0x352, 0);
}

} // namespace

TEST_CASE("ExtFS: flat SetVol selects the working directory it is given")
{
	Share s("Shared");
	fs::create_directory(s.path / "Folder");
	int16_t wd = openWD(s.vRef(), dirIDOf("Folder", s.vRef()));

	setPB(nullptr, wd);
	auto r = call(kSetVol, kPB, 0);
	REQUIRE(r.err() == 0);
	CHECK(r.reg[0] == static_cast<uint32_t>(s.slot));

	createOnDefault("made", s);
	CHECK(fs::exists(s.path / "Folder" / "made"));
	CHECK_FALSE(fs::exists(s.path / "made"));
}

TEST_CASE("ExtFS: SetVol accepts a path to a folder")
{
	Share s("Shared");
	fs::create_directories(s.path / "Folder" / "Inner");
	const char *where = "";

	SUBCASE("volume and folder")
	{
		setPB("Shared:Folder", 0);
		where = "Folder";
	}
	SUBCASE("trailing colon")
	{
		setPB("Shared:Folder:Inner:", 0);
		where = "Folder/Inner";
	}
	SUBCASE("volume only")
	{
		setPB("Shared:", 0);
	}
	SUBCASE("relative to a volume")
	{
		setPB(":Folder", s.vRef());
		where = "Folder";
	}
	REQUIRE(call(kSetVol, kPB, 0).err() == 0);
	createOnDefault("made", s);
	CHECK(fs::exists(s.path / where / "made"));
}

TEST_CASE("ExtFS: SetVol rejects a missing folder and other volumes")
{
	Share s("Shared");
	setPB("Shared:Nope", 0);
	CHECK(call(kSetVol, kPB, 0).err() == -43);
	setPB("Macintosh HD:Nope", 0);
	CHECK(call(kSetVol, kPB, 0).code == kNotOurs);
}

TEST_CASE("ExtFS: a working directory is not mistaken for another drive")
{
	Share a("First"), b("Second");
	fs::create_directory(a.path / "Folder");
	int16_t wd = openWD(a.vRef(), dirIDOf("Folder", a.vRef()));

	setPB("made", wd);
	REQUIRE(call(kCreate, kPB, 0).err() == 0);
	CHECK(fs::exists(a.path / "Folder" / "made"));

	/* Selecting the same folder again must not use up a new number */
	CHECK(openWD(a.vRef(), dirIDOf("Folder", a.vRef())) == wd);
}

TEST_CASE("ExtFS: failed transfers report zero bytes")
{
	Share s("Shared");
	std::ofstream(s.path / "file") << "hello";
	setPB("file", s.vRef());
	auto opened = call(kOpen, kPB, 0);
	REQUIRE(opened.err() == 0);
	uint32_t handle = opened.reg[0];

	/* The INIT takes register 0 as the byte count even on error, so it
	   must not still hold the handle */
	auto badRead = call(kRead, handle + 100, 0, 4, kBuf);
	CHECK(badRead.err() != 0);
	CHECK(badRead.reg[0] == 0);
	auto badWrite = call(kWrite, handle + 100, 0, 4, kBuf);
	CHECK(badWrite.err() != 0);
	CHECK(badWrite.reg[0] == 0);

	/* A request larger than any guest's RAM */
	auto huge = call(kRead, handle, 0, 0xFFFFFFF0, kBuf);
	CHECK(huge.err() != 0);
	CHECK(huge.reg[0] == 0);
	huge = call(kWrite, handle, 0, 0xFFFFFFF0, kBuf);
	CHECK(huge.err() != 0);

	/* A write past the largest possible file */
	CHECK(call(kWrite, handle, 0xFFFFFFF0, 4, kBuf).err() != 0);
	CHECK(call(kSetEOF, handle, 0xFFFFFFF0).err() != 0);
	call(kClose, handle);
	CHECK(slurp(s.path / "file") == "hello");
}

TEST_CASE("ExtFS: GetCatInfo finds the root folder by its name")
{
	Share s("Shared");
	std::ofstream(s.path / "file") << "x";

	/* The Finder does this at the end of a Desktop rebuild: the drive's name in
	   directory 1, the parent of the root */
	for (const char *name : {"Shared", "sHARED", "Shared:"})
	{
		INFO(std::string(name));
		setPB(name, s.vRef(), 1);
		REQUIRE(call(kGetCatInfo, kPB, 1).err() == 0);
		CHECK((get_vm_byte(kPB + 30) & 0x10) != 0);
		CHECK(get_vm_long(kPB + 48) == kRootDir);
		CHECK(get_vm_long(kPB + 100) == 1);
	}
	setPB("Shared:", s.vRef(), kRootDir);
	CHECK(call(kGetCatInfo, kPB, 1).err() == 0);

	setPB("Other", s.vRef(), 1);
	CHECK(call(kGetCatInfo, kPB, 1).err() == -43);
	setPB("Shared", s.vRef(), kRootDir);
	CHECK(call(kGetCatInfo, kPB, 1).err() == -43);
}

TEST_CASE("ExtFS: GetCatInfo on a folder that has not been listed yet")
{
	Share s("Shared");
	fs::create_directory(s.path / "Folder");
	for (int i = 0; i < 200; ++i)
		std::ofstream(s.path / "Folder" / ("f" + std::to_string(i))) << "x";

	/* Counting the children loads them, which reallocates the catalog.
	   The fields written after that must still be the folder's. */
	setPB("Folder", s.vRef(), kRootDir);
	REQUIRE(call(kGetCatInfo, kPB, 1).err() == 0);
	CHECK(get16(kPB + 52) == 200);
	CHECK(get_vm_long(kPB + 48) >= 16);
	CHECK(get_vm_long(kPB + 100) == kRootDir);
}

TEST_CASE("ExtFS: a file left open by a restarted Mac can be deleted")
{
	Share s("Shared");
	std::ofstream(s.path / "doc") << "x";
	setPB("doc", s.vRef(), kRootDir);
	REQUIRE(call(kOpen, kPB, 1).err() == 0);
	CHECK(call(kDelete, kPB, 1).err() == -47);
	CHECK(fs::exists(s.path / "doc"));

	ExtFS_GuestRestarted();
	CHECK(call(kDelete, kPB, 1).err() == 0);
	CHECK_FALSE(fs::exists(s.path / "doc"));
}

TEST_CASE("ExtFS: every call takes a partial path")
{
	Share share("Paths");
	fs::create_directories(share.path / "dir/sub");
	std::ofstream(share.path / "dir/old") << "x";
	constexpr uint32_t kNewName = 0xB00;
	auto putName = [](uint32_t addr, std::string_view s)
	{
		put_vm_byte(addr, static_cast<uint8_t>(s.size()));
		for (uint32_t i = 0; i < s.size(); ++i)
			put_vm_byte(addr + 1 + i, static_cast<uint8_t>(s[i]));
	};

	setPB(":dir:made", share.vRef(), kRootDir);
	CHECK(call(kCreate, kPB, 1).err() == 0);
	CHECK(fs::exists(share.path / "dir/made"));

	setPB("Paths:dir:folder", share.vRef());
	CHECK(call(0x23D, kPB, 1).err() == 0); // DirCreate
	CHECK(fs::is_directory(share.path / "dir/folder"));

	setPB(":dir:made", share.vRef());
	putName(kNewName, "renamed");
	put32(kPB + 28, kNewName);
	CHECK(call(0x23A, kPB, 1).err() == 0); // Rename
	CHECK(fs::exists(share.path / "dir/renamed"));

	setPB(":dir:renamed", share.vRef());
	putName(kNewName, ":dir:sub");
	put32(kPB + 28, kNewName);
	CHECK(call(0x23E, kPB, 1).err() == 0); // CatMove
	CHECK(fs::exists(share.path / "dir/sub/renamed"));

	setPB(":dir:sub:renamed", share.vRef());
	CHECK(call(kDelete, kPB, 1).err() == 0);
	CHECK_FALSE(fs::exists(share.path / "dir/sub/renamed"));

	setPB(":nowhere:file", share.vRef());
	CHECK(call(kCreate, kPB, 1).err() == storage::kDirNFErr);
	CHECK(fs::exists(share.path / "dir/old"));
}

TEST_CASE("ExtFS: a full path says which volume it is about")
{
	Share one("One"), two("Two");
	std::ofstream(one.path / "file") << "x";
	std::ofstream(two.path / "file") << "longer";

	setPB("two:file", 0); // no default volume of ours
	CHECK(call(kGetCatInfo, kPB, 1).err() == 0);
	CHECK(get_vm_long(kPB + 54) == 6);
	setPB("Two:file", one.vRef());
	CHECK(call(kGetCatInfo, kPB, 1).err() == 0);
	CHECK(get_vm_long(kPB + 54) == 6);
	setPB("Macintosh:file", one.vRef()); // the ROM's business
	CHECK(call(kDelete, kPB, 1).code == kNotOurs);
	CHECK(fs::exists(one.path / "file"));
}

TEST_CASE("ExtFS: MakeFSSpec")
{
	Share share("Specs");
	fs::create_directory(share.path / "dir");
	std::ofstream(share.path / "dir/File") << "x";
	const uint32_t dir = dirIDOf("dir", share.vRef());
	constexpr uint32_t kSpec = 0xB00;

	struct
	{
		const char *path;
		uint32_t dirID;
		int16_t err;
		uint32_t parID;
		std::string name;
	} cases[] = {
		{"file", dir, 0, dir, "File"},
		{":dir:file", 0, 0, dir, "File"},
		{"specs:dir:new", 0, storage::kFnfErr, dir, "new"},
		{"Specs:", 0, 0, 1, "Specs"},
		{"", dir, 0, kRootDir, "dir"},
		{nullptr, dir, 0, kRootDir, "dir"},
	};
	for (const auto &c : cases)
	{
		CAPTURE(c.name);
		setPB(c.path, share.vRef(), c.dirID);
		put32(kPB + 28, kSpec);
		CHECK(call(0x248, kPB).err() == c.err);
		CHECK(get16(kSpec) == share.vRef());
		CHECK(get_vm_long(kSpec + 2) == c.parID);
		std::string name;
		for (uint32_t i = 1; i <= get_vm_byte(kSpec + 6); ++i)
			name += static_cast<char>(get_vm_byte(kSpec + 6 + i));
		CHECK(name == c.name);
	}
	setPB(":none:file", share.vRef());
	CHECK(call(0x248, kPB).err() == storage::kDirNFErr);
}

TEST_CASE("ExtFS: host changes show up while the guest polls")
{
	constexpr uint32_t kTicks = 0x16A;
	Share share("Fresh");
	const uint32_t start = 1000000;
	put32(kTicks, start);
	call(0x219, 0); // PollMount
	auto count = [&]
	{
		for (uint32_t i = 0; i < 128; ++i)
			put_vm_byte(kPB + i, 0);
		put16(kPB + 22, static_cast<uint16_t>(share.vRef()));
		put16(kPB + 28, 0xFFFF);
		put32(kPB + 48, kRootDir);
		REQUIRE(call(kGetCatInfo, kPB, 1).err() == 0);
		return get16(kPB + 52);
	};
	const int before = count();
	std::ofstream(share.path / "new") << "x";
	put32(kTicks, start + 60);
	call(0x219, 0);
	CHECK(count() == before);
	put32(kTicks, start + 120);
	call(0x219, 0);
	CHECK(count() == before + 1);
	put32(kTicks, 0);
}

TEST_CASE("ExtFS: each drive has its own size")
{
	Share one("SizeOne"), two("SizeTwo");
	std::ofstream(two.path / "file") << std::string(100000, 'x');
	ExtFS_RefreshCatalogs();
	uint32_t regs[8] = {};
	uint16_t result = 1;
	auto used = [&](int slot)
	{
		regs[0] = static_cast<uint32_t>(slot);
		ExtnExtFSDispatch(0x21E, regs, result);
		REQUIRE(result == 0);
		return regs[0] - regs[1];
	};
	CHECK(used(one.slot) == 0);
	CHECK(used(two.slot) == 4);
	CHECK(regs[2] == 1);
	regs[0] = 7;
	ExtnExtFSDispatch(0x21E, regs, result);
	CHECK(result != 0);
}
