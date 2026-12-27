#include <doctest/doctest.h>
#include "classic/mac_codes.h"
#include "storage/host_volume.h"
#include "storage_test_utils.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

/* Colons are illegal in Windows filenames — skip tests that use them. */
#ifdef _WIN32
static constexpr bool kSkipColonTests = true;
#else
static constexpr bool kSkipColonTests = false;
#endif

namespace
{

fs::path makeTempDir()
{
	auto p = fs::temp_directory_path() / "test_hv";
	fs::remove_all(p);
	fs::create_directories(p);
	return p;
}

void writeFile(const fs::path &p, std::string_view content)
{
	std::ofstream f(p, std::ios::binary);
	f.write(content.data(), static_cast<std::streamsize>(content.size()));
}

// A huge file, which takes no space if this disk can do that
void makeHuge(const fs::path &p, uint64_t size)
{
	if (!storage_test::MakeSparse(p, size)) fs::resize_file(p, size);
}

// What a lookup found.  If nothing, ends the test: going on would crash them all.
const storage::CatalogEntry &Found(const storage::CatalogEntry *entry)
{
	REQUIRE(entry != nullptr);
	return *entry;
}

struct TempDir
{
	fs::path path;
	TempDir() : path(makeTempDir()) {}
	~TempDir()
	{
		std::error_code ec; // throwing here would end all the tests
		fs::remove_all(path, ec);
	}
};

} // namespace

TEST_CASE("HostVolume: default state")
{
	storage::HostVolume vol;
	CHECK_FALSE(vol.isMounted());
	CHECK(vol.findByCNID(2) == nullptr);
	CHECK(vol.childCount(2) == 0);
}

TEST_CASE("HostVolume: mount empty directory")
{
	TempDir td;
	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.isMounted());
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 0);
}

TEST_CASE("HostVolume: mount with files")
{
	TempDir td;
	writeFile(td.path / "hello.txt", "hello");
	writeFile(td.path / "image.png", "\x89PNG");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 2);

	auto *txt = vol.findByName(storage::HostVolume::kRootDirID, "hello.txt");
	REQUIRE(txt != nullptr);
	CHECK(txt->macName == "hello.txt");
	CHECK_FALSE(txt->isDirectory);

	auto *png = vol.findByName(storage::HostVolume::kRootDirID, "image.png");
	REQUIRE(png != nullptr);
}

TEST_CASE("HostVolume: mount with subdirectory")
{
	TempDir td;
	fs::create_directory(td.path / "subdir");
	writeFile(td.path / "subdir" / "inner.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *sub = vol.findByName(storage::HostVolume::kRootDirID, "subdir");
	REQUIRE(sub != nullptr);
	CHECK(sub->isDirectory);
	uint32_t subCnid = sub->cnid;  // save CNID before catalog mutation
	CHECK(vol.childCount(subCnid) == 1);

	auto *inner = vol.nthChild(subCnid, 1);
	REQUIRE(inner != nullptr);
	CHECK(inner->macName == "inner.txt");
}

TEST_CASE("HostVolume: sidecar files hidden")
{
	TempDir td;
	writeFile(td.path / "test.txt", "data");
	writeFile(td.path / "._test.txt", "sidecar");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 1);
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "test.txt") != nullptr);
}

TEST_CASE("HostVolume: hidden files skipped")
{
	TempDir td;
	writeFile(td.path / ".hidden", "secret");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 0);
}

TEST_CASE("HostVolume: filename decoding" * doctest::skip(kSkipColonTests))
{
	TempDir td;
	writeFile(td.path / "\x1B"
						"3Acolon",
			  "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	auto *e = vol.findByName(storage::HostVolume::kRootDirID, ":colon");
	REQUIRE(e != nullptr);
	CHECK(e->macName == ":colon");
}

TEST_CASE("HostVolume: findByName case-insensitive")
{
	TempDir td;
	writeFile(td.path / "Hello.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "hello.txt") != nullptr);
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "HELLO.TXT") != nullptr);
}

TEST_CASE("HostVolume: findByCNID not found")
{
	TempDir td;
	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.findByCNID(9999) == nullptr);
}

TEST_CASE("HostVolume: nthChild out of range")
{
	TempDir td;
	writeFile(td.path / "only.txt", "x");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.nthChild(storage::HostVolume::kRootDirID, 2) == nullptr);
}

TEST_CASE("HostVolume: metadata from extension")
{
	TempDir td;
	writeFile(td.path / "readme.txt", "hello");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "readme.txt");
	REQUIRE(e != nullptr);
	CHECK(e->type == classic::FourCC("TEXT"));
	CHECK(e->creator == classic::FourCC("ttxt"));
}

TEST_CASE("HostVolume: metadata from sidecar")
{
	TempDir td;
	writeFile(td.path / "app", "data");
	appledouble::SetFinderInfo(td.path / "app",
							   {classic::FourCC("APPL"), classic::FourCC("test"), 0});

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "app");
	REQUIRE(e != nullptr);
	CHECK(e->type == classic::FourCC("APPL"));
	CHECK(e->creator == classic::FourCC("test"));
}

TEST_CASE("HostVolume: mount nonexistent directory")
{
	storage::HostVolume vol;
	CHECK_FALSE(vol.mount("/tmp/nonexistent_hv_test_dir_xyz"));
	CHECK_FALSE(vol.isMounted());
}

/* ── Phase 3: create / delete ─────────────────────── */

TEST_CASE("HostVolume: createFile basic")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "newfile.txt", err);
	CHECK(err == storage::kNoErr);
	CHECK(cnid > 0);
	CHECK(fs::exists(td.path / "newfile.txt"));
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "newfile.txt") != nullptr);
}

TEST_CASE("HostVolume: createFile duplicate")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, "dup.txt", err);
	CHECK(err == storage::kNoErr);

	uint32_t cnid2 = vol.createFile(storage::HostVolume::kRootDirID, "dup.txt", err);
	CHECK(err == storage::kDupFNErr);
	CHECK(cnid2 == 0);
}

TEST_CASE("HostVolume: createFile escaped name" * doctest::skip(kSkipColonTests))
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, ":special", err);
	CHECK(err == storage::kNoErr);
	CHECK(fs::exists(td.path / "\x1B"
							   "3Aspecial"));
}

TEST_CASE("HostVolume: createFile bad parent")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(9999, "file.txt", err);
	CHECK(err == storage::kDirNFErr);
	CHECK(cnid == 0);
}

TEST_CASE("HostVolume: createDir basic")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createDir(storage::HostVolume::kRootDirID, "newdir", err);
	CHECK(err == storage::kNoErr);
	CHECK(cnid > 0);
	CHECK(fs::is_directory(td.path / "newdir"));

	auto *e = vol.findByCNID(cnid);
	REQUIRE(e != nullptr);
	CHECK(e->isDirectory);
}

TEST_CASE("HostVolume: remove file")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, "gone.txt", err);
	CHECK(err == storage::kNoErr);

	auto result = vol.remove(storage::HostVolume::kRootDirID, "gone.txt");
	CHECK(result == storage::kNoErr);
	CHECK_FALSE(fs::exists(td.path / "gone.txt"));
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "gone.txt") == nullptr);
}

TEST_CASE("HostVolume: remove file with sidecar")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, "withsc", err);
	appledouble::SetFinderInfo(td.path / "withsc",
							   {classic::FourCC("APPL"), classic::FourCC("test"), 0});
	CHECK(fs::exists(td.path / "._withsc"));

	auto result = vol.remove(storage::HostVolume::kRootDirID, "withsc");
	CHECK(result == storage::kNoErr);
	CHECK_FALSE(fs::exists(td.path / "withsc"));
	CHECK_FALSE(fs::exists(td.path / "._withsc"));
}

// SimpleText tries to delete the document it is saving, and counts on the refusal
TEST_CASE("HostVolume: an open file can't be removed")
{
	TempDir td;
	writeFile(td.path / "open.bin", "data");
	storage::HostVolume vol;
	vol.mount(td.path);
	const auto *e = vol.findByName(storage::HostVolume::kRootDirID, "open.bin");
	REQUIRE(e != nullptr);

	for (auto fork : {storage::ForkType::Data, storage::ForkType::Resource})
	{
		uint32_t size = 0;
		storage::OSErr err = storage::kNoErr;
		const uint32_t handle = vol.openFork(e->cnid, fork, size, err);
		REQUIRE(err == storage::kNoErr);
		CHECK(vol.remove(storage::HostVolume::kRootDirID, "open.bin") == storage::kFBsyErr);
		CHECK(fs::exists(td.path / "open.bin"));
		vol.closeFork(handle);
	}
	CHECK(vol.remove(storage::HostVolume::kRootDirID, "open.bin") == storage::kNoErr);
	CHECK_FALSE(fs::exists(td.path / "open.bin"));
}

TEST_CASE("HostVolume: remove non-empty directory")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t dirCnid = vol.createDir(storage::HostVolume::kRootDirID, "notempty", err);
	vol.createFile(dirCnid, "child.txt", err);

	auto result = vol.remove(storage::HostVolume::kRootDirID, "notempty");
	CHECK(result == storage::kFBsyErr);
}

TEST_CASE("HostVolume: remove empty directory")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createDir(storage::HostVolume::kRootDirID, "emptydir", err);

	auto result = vol.remove(storage::HostVolume::kRootDirID, "emptydir");
	CHECK(result == storage::kNoErr);
	CHECK_FALSE(fs::exists(td.path / "emptydir"));
}

TEST_CASE("HostVolume: remove non-existent")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	auto result = vol.remove(storage::HostVolume::kRootDirID, "nope");
	CHECK(result == storage::kFnfErr);
}

/* ── Phase 4: move/rename + metadata ──────────────── */

TEST_CASE("HostVolume: move file between dirs")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t dirA = vol.createDir(storage::HostVolume::kRootDirID, "dirA", err);
	uint32_t dirB = vol.createDir(storage::HostVolume::kRootDirID, "dirB", err);
	vol.createFile(dirA, "moveme.txt", err);

	auto result = vol.move(dirA, "moveme.txt", dirB);
	CHECK(result == storage::kNoErr);

	CHECK(vol.findByName(dirA, "moveme.txt") == nullptr);
	auto *e = vol.findByName(dirB, "moveme.txt");
	REQUIRE(e != nullptr);
	CHECK(e->parentDirID == dirB);
	CHECK(fs::exists(td.path / "dirB" / "moveme.txt"));
	CHECK_FALSE(fs::exists(td.path / "dirA" / "moveme.txt"));
}

TEST_CASE("HostVolume: move file with sidecar")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t dirA = vol.createDir(storage::HostVolume::kRootDirID, "srcdir", err);
	uint32_t dirB = vol.createDir(storage::HostVolume::kRootDirID, "dstdir", err);
	vol.createFile(dirA, "withsc", err);
	appledouble::SetFinderInfo(td.path / "srcdir" / "withsc",
							   {classic::FourCC("APPL"), classic::FourCC("test"), 0});

	auto result = vol.move(dirA, "withsc", dirB);
	CHECK(result == storage::kNoErr);
	CHECK(fs::exists(td.path / "dstdir" / "withsc"));
	CHECK(fs::exists(td.path / "dstdir" / "._withsc"));
	CHECK_FALSE(fs::exists(td.path / "srcdir" / "withsc"));
}

TEST_CASE("HostVolume: move directory with children")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t sub = vol.createDir(storage::HostVolume::kRootDirID, "sub", err);
	vol.createFile(sub, "child.txt", err);
	uint32_t dest = vol.createDir(storage::HostVolume::kRootDirID, "dest", err);

	auto result = vol.move(storage::HostVolume::kRootDirID, "sub", dest);
	CHECK(result == storage::kNoErr);

	auto *child = vol.findByName(sub, "child.txt");
	REQUIRE(child != nullptr);
	CHECK(child->hostPath.find("dest/sub/child.txt") != std::string::npos);
}

TEST_CASE("HostVolume: move non-existent")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	auto result =
		vol.move(storage::HostVolume::kRootDirID, "nope", storage::HostVolume::kRootDirID);
	CHECK(result == storage::kFnfErr);
}

TEST_CASE("HostVolume: rename file")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, "old.txt", err);

	auto result = vol.rename(storage::HostVolume::kRootDirID, "old.txt", "new.txt");
	CHECK(result == storage::kNoErr);

	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "old.txt") == nullptr);
	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "new.txt");
	REQUIRE(e != nullptr);
	CHECK(e->macName == "new.txt");
	CHECK(fs::exists(td.path / "new.txt"));
	CHECK_FALSE(fs::exists(td.path / "old.txt"));
}

TEST_CASE("HostVolume: rename directory updates descendant paths")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t dir = vol.createDir(storage::HostVolume::kRootDirID, "olddir", err);
	vol.createFile(dir, "child.txt", err);

	auto result = vol.rename(storage::HostVolume::kRootDirID, "olddir", "newdir");
	CHECK(result == storage::kNoErr);

	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "olddir") == nullptr);
	auto *d = vol.findByName(storage::HostVolume::kRootDirID, "newdir");
	REQUIRE(d != nullptr);
	CHECK(d->macName == "newdir");

	auto *child = vol.findByName(d->cnid, "child.txt");
	REQUIRE(child != nullptr);
	CHECK(child->hostPath.find("newdir/child.txt") != std::string::npos);
	CHECK(fs::exists(td.path / "newdir" / "child.txt"));
}

TEST_CASE("HostVolume: rename duplicate name")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, "fileA", err);
	vol.createFile(storage::HostVolume::kRootDirID, "fileB", err);

	auto result = vol.rename(storage::HostVolume::kRootDirID, "fileA", "fileB");
	CHECK(result == storage::kDupFNErr);
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "fileA") != nullptr);
}

TEST_CASE("HostVolume: rename non-existent")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	auto result = vol.rename(storage::HostVolume::kRootDirID, "nope", "whatever");
	CHECK(result == storage::kFnfErr);
}

TEST_CASE("HostVolume: setFileInfo basic")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "meta", err);

	auto result =
		vol.setFileInfo(cnid, classic::FourCC("APPL"), classic::FourCC("test"), 0);
	CHECK(result == storage::kNoErr);

	auto *e = vol.findByCNID(cnid);
	REQUIRE(e != nullptr);
	CHECK(e->type == classic::FourCC("APPL"));
	CHECK(e->creator == classic::FourCC("test"));
	CHECK(fs::exists(td.path / "._meta"));
}

TEST_CASE("HostVolume: setFileInfo updates isText")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "generic", err);

	auto *e = vol.findByCNID(cnid);
	REQUIRE(e != nullptr);
	CHECK_FALSE(e->isText);

	vol.setFileInfo(cnid, classic::FourCC("TEXT"), classic::FourCC("ttxt"), 0);
	e = vol.findByCNID(cnid);
	CHECK(e->isText);
}

/* ── Phase 5: data fork I/O ───────────────────────── */

TEST_CASE("HostVolume: open conflict — exclusive vs existing")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "conflict.bin", err);
	uint32_t size = 0;

	// Open with default permission (0 = fsCurPerm → write)
	uint32_t h1 = vol.openFork(cnid, storage::ForkType::Data, size, err, 0);
	CHECK(h1 > 0);

	// Exclusive open (3) should fail — existing path present
	uint32_t h2 = vol.openFork(cnid, storage::ForkType::Data, size, err, 3);
	CHECK(h2 == 0);
	CHECK(err == storage::kOpWrErr);

	// Default open (0) should fail — existing has write
	h2 = vol.openFork(cnid, storage::ForkType::Data, size, err, 0);
	CHECK(h2 == 0);
	CHECK(err == storage::kOpWrErr);

	// Read-only open (1) should succeed — no conflict with read
	h2 = vol.openFork(cnid, storage::ForkType::Data, size, err, 1);
	CHECK(h2 > 0);
	vol.closeFork(h2);

	vol.closeFork(h1);

	// After close, default open should succeed
	h1 = vol.openFork(cnid, storage::ForkType::Data, size, err, 0);
	CHECK(h1 > 0);
	vol.closeFork(h1);
}

#ifndef _WIN32
TEST_CASE("HostVolume: open files after a fork")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);
	storage::OSErr err;
	const uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "big.bin", err);
	uint32_t size = 0, done = 0;
	const uint32_t h = vol.openFork(cnid, storage::ForkType::Data, size, err, 0);
	std::vector<uint8_t> data(100000);
	for (size_t i = 0; i < data.size(); ++i)
		data[i] = static_cast<uint8_t>(i / 256);
	REQUIRE(vol.writeFork(h, 0, data, done) == storage::kNoErr);
	std::vector<uint8_t> part(1000);
	REQUIRE(vol.readFork(h, 0, part, done) == storage::kNoErr);

	/* Another process moves the position they share */
	const pid_t pid = fork();
	if (pid == 0)
	{
		(void)vol.readFork(h, 90000, part, done);
		_exit(0);
	}
	waitpid(pid, nullptr, 0);

	vol.reopenFiles();
	part.resize(20000);
	REQUIRE(vol.readFork(h, 500, part, done) == storage::kNoErr);
	CHECK(done == part.size());
	CHECK(std::equal(part.begin(), part.end(), data.begin() + 500));
	CHECK(vol.writeFork(h, 99999, std::vector<uint8_t>{7}, done) == storage::kNoErr);
	vol.closeFork(h);
}
#endif

TEST_CASE("HostVolume: multiple read-only opens succeed")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "multi.bin", err);
	uint32_t size = 0;

	uint32_t h1 = vol.openFork(cnid, storage::ForkType::Data, size, err, 1);
	CHECK(h1 > 0);
	uint32_t h2 = vol.openFork(cnid, storage::ForkType::Data, size, err, 1);
	CHECK(h2 > 0);
	vol.closeFork(h1);
	vol.closeFork(h2);
}

TEST_CASE("HostVolume: open/close data fork")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "data.bin", err);
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Data, size, err);
	CHECK(err == storage::kNoErr);
	CHECK(handle > 0);
	CHECK(size == 0);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: write then read data fork")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "rw.bin", err);

	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Data, size, err);

	std::vector<uint8_t> writeData = {'h', 'e', 'l', 'l', 'o'};
	uint32_t written = 0;
	vol.writeFork(handle, 0, writeData, written);
	CHECK(written == 5);
	vol.closeFork(handle);

	handle = vol.openFork(cnid, storage::ForkType::Data, size, err);
	CHECK(size == 5);

	std::vector<uint8_t> readBuf(5);
	uint32_t got = 0;
	vol.readFork(handle, 0, readBuf, got);
	CHECK(got == 5);
	CHECK(readBuf == writeData);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: read at offset")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "off.bin", err);
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Data, size, err);

	std::vector<uint8_t> writeData = {'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd'};
	uint32_t written = 0;
	vol.writeFork(handle, 0, writeData, written);
	vol.closeFork(handle);

	handle = vol.openFork(cnid, storage::ForkType::Data, size, err);
	std::vector<uint8_t> readBuf(5);
	uint32_t got = 0;
	vol.readFork(handle, 6, readBuf, got);
	CHECK(got == 5);
	CHECK(readBuf == std::vector<uint8_t>{'w', 'o', 'r', 'l', 'd'});
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: write updates catalog size")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "sz.bin", err);
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Data, size, err);

	std::vector<uint8_t> data(100, 0x42);
	uint32_t written = 0;
	vol.writeFork(handle, 0, data, written);
	vol.closeFork(handle);

	auto *e = vol.findByCNID(cnid);
	REQUIRE(e != nullptr);
	CHECK(e->dataForkSize == 100);
}

TEST_CASE("HostVolume: open non-existent CNID")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t size = 0;
	uint32_t handle = vol.openFork(9999, storage::ForkType::Data, size, err);
	CHECK(err == storage::kFnfErr);
	CHECK(handle == 0);
}

TEST_CASE("HostVolume: read with bad handle")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	std::vector<uint8_t> buf(10);
	uint32_t got = 0;
	auto err = vol.readFork(9999, 0, buf, got);
	CHECK(err == storage::kRfNumErr);
	CHECK(got == 0);
}

TEST_CASE("HostVolume: write updates modDate")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "dated.bin", err);
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Data, size, err);

	auto *before = vol.findByCNID(cnid);
	REQUIRE(before != nullptr);
	uint32_t origMod = before->modDate;

	std::vector<uint8_t> data = {1, 2, 3};
	uint32_t written = 0;
	vol.writeFork(handle, 0, data, written);
	vol.closeFork(handle);

	auto *after = vol.findByCNID(cnid);
	REQUIRE(after != nullptr);
	CHECK(after->modDate >= origMod);
}

/* ── Phase 6: resource fork I/O ───────────────────── */

TEST_CASE("HostVolume: open resource fork (no sidecar)")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "norsrc.bin", err);
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);
	CHECK(err == storage::kNoErr);
	CHECK(handle > 0);
	CHECK(size == 0);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: write then read resource fork")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "rsrc.bin", err);
	uint32_t size = 0;

	uint32_t handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);
	std::vector<uint8_t> writeData = {0xDE, 0xAD, 0xBE, 0xEF};
	uint32_t written = 0;
	vol.writeFork(handle, 0, writeData, written);
	CHECK(written == 4);
	vol.closeFork(handle);

	handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);
	CHECK(size == 4);

	std::vector<uint8_t> readBuf(4);
	uint32_t got = 0;
	vol.readFork(handle, 0, readBuf, got);
	CHECK(got == 4);
	CHECK(readBuf == writeData);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: resource fork write creates sidecar")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	vol.createFile(storage::HostVolume::kRootDirID, "sctest", err);
	CHECK_FALSE(fs::exists(td.path / "._sctest"));

	uint32_t cnid = Found(vol.findByName(storage::HostVolume::kRootDirID, "sctest")).cnid;
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);

	std::vector<uint8_t> data = {1, 2, 3};
	uint32_t written = 0;
	vol.writeFork(handle, 0, data, written);
	vol.closeFork(handle);

	CHECK(fs::exists(td.path / "._sctest"));
}

TEST_CASE("HostVolume: resource fork at offset")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "rsrcoff.bin", err);
	uint32_t size = 0;

	/* Write 10 bytes at offset 0 */
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);
	std::vector<uint8_t> first(10, 0xAA);
	uint32_t written = 0;
	vol.writeFork(handle, 0, first, written);
	vol.closeFork(handle);

	/* Write 5 bytes at offset 5 (overwrites bytes 5-9) */
	handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);
	std::vector<uint8_t> second(5, 0xBB);
	vol.writeFork(handle, 5, second, written);
	vol.closeFork(handle);

	/* Read all 10 bytes */
	handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);
	CHECK(size == 10);
	std::vector<uint8_t> readBuf(10);
	uint32_t got = 0;
	vol.readFork(handle, 0, readBuf, got);
	CHECK(got == 10);
	/* Bytes 0-4 should be 0xAA, bytes 5-9 should be 0xBB */
	for (int i = 0; i < 5; ++i)
		CHECK(readBuf[i] == 0xAA);
	for (int i = 5; i < 10; ++i)
		CHECK(readBuf[i] == 0xBB);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: resource fork updates rsrcForkSize")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "rsrcsz.bin", err);
	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Resource, size, err);

	std::vector<uint8_t> data(42, 0xFF);
	uint32_t written = 0;
	vol.writeFork(handle, 0, data, written);
	vol.closeFork(handle);

	auto *e = vol.findByCNID(cnid);
	REQUIRE(e != nullptr);
	CHECK(e->rsrcForkSize == 42);
}

/* ── Phase 7: TEXT fork I/O + stats ───────────────── */

TEST_CASE("HostVolume: TEXT file read converts UTF-8")
{
	TempDir td;
	/* Write UTF-8 "café" = 63 61 66 C3 A9 (5 bytes UTF-8, 4 bytes Mac Roman) */
	writeFile(td.path / "cafe.txt", "caf\xC3\xA9");

	storage::HostVolume vol;
	vol.mount(td.path);

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "cafe.txt");
	REQUIRE(e != nullptr);
	CHECK(e->isText);
	CHECK(e->dataForkSize == 4); /* Mac Roman size */

	storage::OSErr err;
	uint32_t size = 0;
	uint32_t handle = vol.openFork(e->cnid, storage::ForkType::Data, size, err);
	CHECK(size == 4);

	std::vector<uint8_t> buf(4);
	uint32_t got = 0;
	vol.readFork(handle, 0, buf, got);
	CHECK(got == 4);
	/* 'c'=0x63, 'a'=0x61, 'f'=0x66, 'é'=0x8E in Mac Roman */
	CHECK(buf[0] == 'c');
	CHECK(buf[1] == 'a');
	CHECK(buf[2] == 'f');
	CHECK(buf[3] == 0x8E);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: TEXT file read at offset")
{
	TempDir td;
	writeFile(td.path / "off.txt", "caf\xC3\xA9");

	storage::HostVolume vol;
	vol.mount(td.path);

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "off.txt");
	REQUIRE(e != nullptr);

	storage::OSErr err;
	uint32_t size = 0;
	uint32_t handle = vol.openFork(e->cnid, storage::ForkType::Data, size, err);

	std::vector<uint8_t> buf(2);
	uint32_t got = 0;
	vol.readFork(handle, 2, buf, got);
	CHECK(got == 2);
	CHECK(buf[0] == 'f');
	CHECK(buf[1] == 0x8E);
	vol.closeFork(handle);
}

TEST_CASE("HostVolume: TEXT file write converts to UTF-8")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(storage::HostVolume::kRootDirID, "write.txt", err);
	vol.setFileInfo(cnid, classic::FourCC("TEXT"), classic::FourCC("ttxt"), 0);

	uint32_t size = 0;
	uint32_t handle = vol.openFork(cnid, storage::ForkType::Data, size, err);

	/* Write Mac Roman "café" = 63 61 66 8E */
	std::vector<uint8_t> macData = {0x63, 0x61, 0x66, 0x8E};
	uint32_t written = 0;
	vol.writeFork(handle, 0, macData, written);
	CHECK(written == 4);
	vol.closeFork(handle);

	/* Read back the host file — should be valid UTF-8 */
	std::ifstream f(td.path / "write.txt", std::ios::binary);
	std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	CHECK(content == "caf\xC3\xA9");
}

TEST_CASE("HostVolume: TEXT conversion stats")
{
	TempDir td;
	writeFile(td.path / "stats.txt", "hello");

	storage::HostVolume vol;
	vol.mount(td.path);

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "stats.txt");
	REQUIRE(e != nullptr);

	storage::OSErr err;
	uint32_t size = 0;

	for (int i = 0; i < 3; ++i)
	{
		uint32_t handle = vol.openFork(e->cnid, storage::ForkType::Data, size, err);
		std::vector<uint8_t> buf(5);
		uint32_t got = 0;
		vol.readFork(handle, 0, buf, got);
		vol.closeFork(handle);
	}

	auto stats = vol.textConversionStats();
	CHECK(stats.conversions == 3);
	CHECK(stats.bytesOut == 15); /* 3 × 5 */
}

TEST_CASE("HostVolume: reset text stats")
{
	TempDir td;
	writeFile(td.path / "rs.txt", "x");

	storage::HostVolume vol;
	vol.mount(td.path);

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "rs.txt");
	REQUIRE(e != nullptr);

	storage::OSErr err;
	uint32_t size = 0;
	uint32_t handle = vol.openFork(e->cnid, storage::ForkType::Data, size, err);
	std::vector<uint8_t> buf(1);
	uint32_t got = 0;
	vol.readFork(handle, 0, buf, got);
	vol.closeFork(handle);

	CHECK(vol.textConversionStats().conversions == 1);
	vol.resetTextConversionStats();
	CHECK(vol.textConversionStats().conversions == 0);
}

TEST_CASE("HostVolume: TEXT file dataForkSize in catalog")
{
	TempDir td;
	/* UTF-8 "résumé" = 72 C3 A9 73 75 6D C3 A9 (8 bytes UTF-8, 6 bytes Mac Roman) */
	writeFile(td.path / "resume.txt", "r\xC3\xA9sum\xC3\xA9");

	storage::HostVolume vol;
	vol.mount(td.path);

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "resume.txt");
	REQUIRE(e != nullptr);
	CHECK(e->isText);
	CHECK(e->dataForkSize == 6);
}

TEST_CASE("HostVolume: validateCatalog passes on clean mount")
{
	TempDir td;
	writeFile(td.path / "hello.txt", "content");
	std::filesystem::create_directory(td.path / "subdir");
	writeFile(td.path / "subdir" / "inner.bin", "data");

	storage::HostVolume vol;
	vol.mount(td.path);
	CHECK(vol.validateCatalog());
}

TEST_CASE("HostVolume: validateCatalog passes after createFile in subdir")
{
	TempDir td;
	std::filesystem::create_directory(td.path / "subdir");

	storage::HostVolume vol;
	vol.mount(td.path);

	/* Find the subdir's CNID */
	auto *sub = vol.findByName(storage::HostVolume::kRootDirID, "subdir");
	REQUIRE(sub != nullptr);

	storage::OSErr err;
	uint32_t cnid = vol.createFile(sub->cnid, "newfile.bin", err);
	CHECK(cnid != 0);
	CHECK(err == storage::kNoErr);
	CHECK(vol.validateCatalog());
}

TEST_CASE("HostVolume: slot identity")
{
	storage::HostVolume vol;
	vol.setSlot(3);
	CHECK(vol.slot() == 3);
	CHECK(vol.guestVRefNum() == -32003);
	CHECK(vol.guestDriveNum() == storage::kBaseDriveNum + 3);
}

TEST_CASE("HostVolume: slot zero matches legacy constants")
{
	storage::HostVolume vol;
	vol.setSlot(0);
	CHECK(vol.guestVRefNum() == -32000);
	CHECK(vol.guestDriveNum() == storage::kBaseDriveNum);
}

TEST_CASE("HostVolume: closeAllForks")
{
	TempDir td;
	writeFile(td.path / "test.txt", "hello");
	storage::HostVolume vol;
	vol.mount(td.path);
	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "test.txt");
	REQUIRE(e != nullptr);
	uint32_t size = 0;
	storage::OSErr err;
	uint32_t h = vol.openFork(e->cnid, storage::ForkType::Data, size, err);
	CHECK(h != 0);
	vol.closeAllForks();
	// After closeAllForks, the handle map should be empty — closing again is a no-op
	vol.closeFork(h);
}

TEST_CASE("HostVolume: per-volume typemap from .maxivmac/typemap.def")
{
	TempDir td;
	// Create .maxivmac/typemap.def with a custom mapping
	fs::create_directories(td.path / ".maxivmac");
	{
		std::ofstream f(td.path / ".maxivmac" / "typemap.def");
		f << ".txt  TEXT CWIE\n"; // override: creator=CWIE instead of ttxt
	}
	writeFile(td.path / "hello.txt", "hello");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	// File should pick up the per-volume mapping
	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "hello.txt");
	REQUIRE(e != nullptr);
	CHECK(e->type == classic::FourCC("TEXT"));
	CHECK(e->creator == classic::FourCC("CWIE"));
}

TEST_CASE("HostVolume: missing .maxivmac falls back to global typemap")
{
	TempDir td;
	writeFile(td.path / "hello.txt", "hello");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "hello.txt");
	REQUIRE(e != nullptr);
	CHECK(e->type == classic::FourCC("TEXT"));
	CHECK(e->creator == classic::FourCC("ttxt")); // global default
}

/* ── CnidTable unit tests ─────────────────────────── */

TEST_CASE("CnidTable: resolve allocates sequential CNIDs")
{
	storage::CnidTable tbl;
	auto a = tbl.resolve(2, "fileA", "/root/fileA");
	auto b = tbl.resolve(2, "fileB", "/root/fileB");
	auto c = tbl.resolve(2, "fileC", "/root/fileC");
	CHECK(a == 16);
	CHECK(b == 17);
	CHECK(c == 18);
}

TEST_CASE("CnidTable: resolve is stable")
{
	storage::CnidTable tbl;
	auto a = tbl.resolve(2, "hello", "/root/hello");
	auto b = tbl.resolve(2, "hello", "/root/hello");
	CHECK(a == b);
}

TEST_CASE("CnidTable: resolve is case-insensitive")
{
	storage::CnidTable tbl;
	auto a = tbl.resolve(2, "README", "/root/README");
	auto b = tbl.resolve(2, "readme", "/root/readme");
	CHECK(a == b);
}

TEST_CASE("CnidTable: reverse lookup")
{
	storage::CnidTable tbl;
	auto cnid = tbl.resolve(5, "Test.txt", "/vol/Test.txt");
	auto *val = tbl.reverse(cnid);
	REQUIRE(val != nullptr);
	CHECK(val->key.parentDirID == 5);
	CHECK(val->key.macName == "Test.txt");
	CHECK(val->hostPath == "/vol/Test.txt");
}

TEST_CASE("CnidTable: reverse unknown CNID")
{
	storage::CnidTable tbl;
	CHECK(tbl.reverse(9999) == nullptr);
}

TEST_CASE("CnidTable: updateKey")
{
	storage::CnidTable tbl;
	auto cnid = tbl.resolve(2, "old.txt", "/root/old.txt");

	tbl.updateKey(cnid, 3, "new.txt", "/other/new.txt");

	// Reverse now returns updated values
	auto *val = tbl.reverse(cnid);
	REQUIRE(val != nullptr);
	CHECK(val->key.parentDirID == 3);
	CHECK(val->key.macName == "new.txt");
	CHECK(val->hostPath == "/other/new.txt");

	// Old key should no longer resolve to this CNID
	auto fresh = tbl.resolve(2, "old.txt", "/root/old.txt");
	CHECK(fresh != cnid);
}

TEST_CASE("CnidTable: updateHostPath")
{
	storage::CnidTable tbl;
	auto cnid = tbl.resolve(2, "file.txt", "/old/file.txt");

	tbl.updateHostPath(cnid, "/new/file.txt");

	auto *val = tbl.reverse(cnid);
	REQUIRE(val != nullptr);
	CHECK(val->hostPath == "/new/file.txt");
	CHECK(val->key.macName == "file.txt");  // key unchanged
}

TEST_CASE("CnidTable: clear resets state")
{
	storage::CnidTable tbl;
	tbl.resolve(2, "a", "/a");
	tbl.resolve(2, "b", "/b");
	CHECK(tbl.size() == 2);

	tbl.clear();
	CHECK(tbl.size() == 0);
	CHECK(tbl.nextCnid() == 16);
}

TEST_CASE("CnidTable: scanned tracking")
{
	storage::CnidTable tbl;
	CHECK_FALSE(tbl.isScanned(42));

	tbl.markScanned(42);
	CHECK(tbl.isScanned(42));

	tbl.clearScannedFor(42);
	CHECK_FALSE(tbl.isScanned(42));

	tbl.markScanned(42);
	tbl.markScanned(99);
	tbl.clearScanned();
	CHECK_FALSE(tbl.isScanned(42));
	CHECK_FALSE(tbl.isScanned(99));
}

/* ── Lazy scanning + CNID stability tests ─────────── */

TEST_CASE("HostVolume: lazy scan — subdirectory not populated until accessed")
{
	TempDir td;
	fs::create_directory(td.path / "sub");
	writeFile(td.path / "sub" / "child.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	// Root should see the subdirectory
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 1);

	// Access subs CNID, then verify its children are populated on demand
	auto *sub = vol.findByName(storage::HostVolume::kRootDirID, "sub");
	REQUIRE(sub != nullptr);
	uint32_t subCnid = sub->cnid;
	CHECK(vol.childCount(subCnid) == 1);
}

TEST_CASE("HostVolume: CNID stability across ensureScanned")
{
	TempDir td;
	writeFile(td.path / "stable.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *e1 = vol.findByName(storage::HostVolume::kRootDirID, "stable.txt");
	REQUIRE(e1 != nullptr);
	uint32_t cnid1 = e1->cnid;

	// Access again — CNID should be the same
	auto *e2 = vol.findByName(storage::HostVolume::kRootDirID, "stable.txt");
	REQUIRE(e2 != nullptr);
	CHECK(e2->cnid == cnid1);
}

TEST_CASE("HostVolume: nextCnid reflects allocated CNIDs")
{
	TempDir td;
	writeFile(td.path / "a.txt", "1");
	writeFile(td.path / "b.txt", "2");
	writeFile(td.path / "c.txt", "3");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	// 16 = base, root dir uses one (CNID 16), then 3 files = at least 20
	CHECK(vol.nextCnid() >= 19);
}

/* ── Invalidation tests ──────────────────────────── */

TEST_CASE("HostVolume: invalidateAll clears catalog")
{
	TempDir td;
	writeFile(td.path / "file1.txt", "data1");
	writeFile(td.path / "file2.txt", "data2");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 2);

	vol.invalidateAll();

	// childCount triggers ensureScanned, which rebuilds from disk
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 2);
}

TEST_CASE("HostVolume: invalidateAll preserves virtual entries")
{
	TempDir td;
	writeFile(td.path / "file.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	vol.setVirtualIcon({0x00, 0x01, 0x02, 0x03});

	vol.invalidateAll();

	// Virtual icon should survive
	CHECK(vol.hasVirtualIcon());
}

TEST_CASE("HostVolume: invalidateAll preserves open fork entries")
{
	TempDir td;
	writeFile(td.path / "keep.txt", "persistent");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "keep.txt");
	REQUIRE(e != nullptr);
	uint32_t cnid = e->cnid;

	storage::OSErr err;
	uint32_t sz;
	uint32_t h = vol.openFork(cnid, storage::ForkType::Data, sz, err);
	CHECK(h != 0);

	vol.invalidateAll();

	// Fork I/O should still work after invalidation
	std::array<uint8_t, 10> buf{};
	uint32_t got = 0;
	auto res = vol.readFork(h, 0, buf, got);
	CHECK(res == storage::kNoErr);
	CHECK(got > 0);

	vol.closeFork(h);
}

TEST_CASE("HostVolume: invalidateAll picks up new host files")
{
	TempDir td;
	writeFile(td.path / "original.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 1);

	vol.invalidateAll();

	// Add file from host
	writeFile(td.path / "added.txt", "new data");

	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 2);
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "added.txt") != nullptr);
}

TEST_CASE("HostVolume: invalidateAll picks up deleted host files")
{
	TempDir td;
	writeFile(td.path / "delete_me.txt", "byebye");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));
	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "delete_me.txt") != nullptr);

	vol.invalidateAll();

	// Delete file from host
	fs::remove(td.path / "delete_me.txt");

	CHECK(vol.findByName(storage::HostVolume::kRootDirID, "delete_me.txt") == nullptr);
}

TEST_CASE("HostVolume: invalidateDir only affects target directory")
{
	TempDir td;
	writeFile(td.path / "root_file.txt", "root");
	fs::create_directory(td.path / "subdir");
	writeFile(td.path / "subdir" / "sub_file.txt", "sub");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *sub = vol.findByName(storage::HostVolume::kRootDirID, "subdir");
	REQUIRE(sub != nullptr);
	uint32_t subCnid = sub->cnid;

	// Force subdir scan
	CHECK(vol.childCount(subCnid) == 1);

	// Invalidate root only
	vol.invalidateDir(storage::HostVolume::kRootDirID);

	// Root children are evicted (will re-scan), but subdir contents
	// should still be in catalog (different parentDirID)
	CHECK(vol.childCount(storage::HostVolume::kRootDirID) == 2); // rebuild both root children
}

TEST_CASE("HostVolume: findByCNID resurrection after invalidateAll")
{
	TempDir td;
	writeFile(td.path / "resurrect.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "resurrect.txt");
	REQUIRE(e != nullptr);
	uint32_t cnid = e->cnid;

	vol.invalidateAll();

	// Resurrection via findByCNID
	auto *e2 = vol.findByCNID(cnid);
	REQUIRE(e2 != nullptr);
	CHECK(e2->cnid == cnid);
	CHECK(e2->macName == "resurrect.txt");
}

/* ── rename/move + CnidTable consistency tests ────── */

TEST_CASE("HostVolume: rename preserves CNID after invalidation")
{
	TempDir td;
	writeFile(td.path / "before.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *e = vol.findByName(storage::HostVolume::kRootDirID, "before.txt");
	REQUIRE(e != nullptr);
	uint32_t cnid = e->cnid;

	auto err = vol.rename(storage::HostVolume::kRootDirID, "before.txt", "after.txt");
	CHECK(err == storage::kNoErr);

	vol.invalidateAll();

	auto *e2 = vol.findByCNID(cnid);
	REQUIRE(e2 != nullptr);
	CHECK(e2->cnid == cnid);
	CHECK(e2->macName == "after.txt");
}

TEST_CASE("HostVolume: move preserves CNID after invalidation")
{
	TempDir td;
	fs::create_directory(td.path / "dirA");
	fs::create_directory(td.path / "dirB");
	writeFile(td.path / "dirA" / "moveme.txt", "data");

	storage::HostVolume vol;
	CHECK(vol.mount(td.path));

	auto *dirA = vol.findByName(storage::HostVolume::kRootDirID, "dirA");
	REQUIRE(dirA != nullptr);
	uint32_t dirACnid = dirA->cnid;

	auto *dirB = vol.findByName(storage::HostVolume::kRootDirID, "dirB");
	REQUIRE(dirB != nullptr);
	uint32_t dirBCnid = dirB->cnid;

	auto *e = vol.findByName(dirACnid, "moveme.txt");
	REQUIRE(e != nullptr);
	uint32_t cnid = e->cnid;

	auto err = vol.move(dirACnid, "moveme.txt", dirBCnid);
	CHECK(err == storage::kNoErr);

	vol.invalidateAll();

	auto *e2 = vol.findByCNID(cnid);
	REQUIRE(e2 != nullptr);
	CHECK(e2->cnid == cnid);
	CHECK(e2->parentDirID == dirBCnid);
}

/* ── Protecting host files ────────────────────────── */

namespace
{

constexpr uint32_t kRoot = storage::HostVolume::kRootDirID;

std::string readFile(const fs::path &p)
{
	std::ifstream f(p, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

/* Set the end of file of a text file, given as the guest's byte count. */
storage::OSErr setTextEOF(const fs::path &dir, const char *name, uint32_t size)
{
	storage::HostVolume vol;
	vol.mount(dir);
	auto *e = vol.findByName(kRoot, name);
	REQUIRE(e != nullptr);
	uint32_t cnid = e->cnid;
	REQUIRE(vol.setFileInfo(cnid, classic::FourCC("TEXT"), classic::FourCC("ttxt"), 0) == 0);
	uint32_t was = 0;
	storage::OSErr err;
	uint32_t h = vol.openFork(cnid, storage::ForkType::Data, was, err);
	REQUIRE(h != 0);
	err = vol.setEOF(h, size);
	vol.closeFork(h);
	if (err == 0) CHECK(Found(vol.findByCNID(cnid)).dataForkSize == size);
	return err;
}

} // namespace

TEST_CASE("HostVolume: setEOF on a text file counts Mac characters")
{
	TempDir td;
	const std::string text = "caf\u00e9 caf\u00e9 END"; // 13 characters, 15 bytes
	writeFile(td.path / "t", text);

	SUBCASE("same length leaves the file alone")
	{
		CHECK(setTextEOF(td.path, "t", 13) == 0);
		CHECK(readFile(td.path / "t") == text);
	}
	SUBCASE("shorter")
	{
		CHECK(setTextEOF(td.path, "t", 9) == 0);
		CHECK(readFile(td.path / "t") == "caf\u00e9 caf\u00e9");
	}
	SUBCASE("longer")
	{
		CHECK(setTextEOF(td.path, "t", 15) == 0);
		CHECK(readFile(td.path / "t") == text + std::string(2, '\0'));
	}
	SUBCASE("empty")
	{
		CHECK(setTextEOF(td.path, "t", 0) == 0);
		CHECK(readFile(td.path / "t").empty());
	}
}

TEST_CASE("HostVolume: setEOF on a text file keeps characters the Mac can't show")
{
	TempDir td;
	writeFile(td.path / "t", "\U0001F600 one\r\ntwo\r\nthree"); // CRLF counts as one
	CHECK(setTextEOF(td.path, "t", 9) == 0);
	CHECK(readFile(td.path / "t") == "\U0001F600 one\r\ntwo");
}

TEST_CASE("HostVolume: create does not overwrite a file added on the host")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);
	CHECK(vol.childCount(kRoot) == 0);
	writeFile(td.path / "report", "precious");
	fs::create_directory(td.path / "folder");

	storage::OSErr err = 0;
	CHECK(vol.createFile(kRoot, "report", err) == 0);
	CHECK(err == storage::kDupFNErr);
	CHECK(readFile(td.path / "report") == "precious");

	CHECK(vol.createDir(kRoot, "folder", err) == 0);
	CHECK(err == storage::kDupFNErr);

	/* The guest can now see what is in the way */
	CHECK(vol.findByName(kRoot, "report") != nullptr);
}

TEST_CASE("HostVolume: move does not replace an existing file")
{
	TempDir td;
	fs::create_directory(td.path / "sub");
	writeFile(td.path / "a", "mine");
	storage::HostVolume vol;
	vol.mount(td.path);
	uint32_t sub = Found(vol.findByName(kRoot, "sub")).cnid;

	SUBCASE("known to the catalog")
	{
		writeFile(td.path / "sub" / "a", "theirs");
		CHECK(vol.childCount(sub) == 1);
	}
	SUBCASE("added on the host since the last scan")
	{
		CHECK(vol.childCount(sub) == 0);
		writeFile(td.path / "sub" / "a", "theirs");
	}
	CHECK(vol.move(kRoot, "a", sub) == storage::kDupFNErr);
	CHECK(readFile(td.path / "a") == "mine");
	CHECK(readFile(td.path / "sub" / "a") == "theirs");
	CHECK(vol.findByName(kRoot, "a") != nullptr);
}

TEST_CASE("HostVolume: move to the same folder changes nothing")
{
	TempDir td;
	writeFile(td.path / "a", "mine");
	storage::HostVolume vol;
	vol.mount(td.path);
	CHECK(vol.move(kRoot, "a", kRoot) == storage::kNoErr);
	CHECK(readFile(td.path / "a") == "mine");
	CHECK(vol.childCount(kRoot) == 1);
}

TEST_CASE("HostVolume: rename does not replace a file the guest can't see")
{
	TempDir td;
	writeFile(td.path / "a", "mine");
	writeFile(td.path / ".hidden", "theirs");
	storage::HostVolume vol;
	vol.mount(td.path);
	CHECK(vol.rename(kRoot, "a", ".hidden") == storage::kDupFNErr);
	writeFile(td.path / "late", "theirs");
	CHECK(vol.rename(kRoot, "a", "late") == storage::kDupFNErr);
	CHECK(readFile(td.path / "a") == "mine");
	CHECK(readFile(td.path / ".hidden") == "theirs");
	CHECK(readFile(td.path / "late") == "theirs");
}

TEST_CASE("HostVolume: moving and renaming a folder keeps its layout")
{
	TempDir td;
	fs::create_directory(td.path / "dir");
	fs::create_directory(td.path / "dest");
	storage::HostVolume vol;
	vol.mount(td.path);
	uint32_t dir = Found(vol.findByName(kRoot, "dir")).cnid;
	uint32_t dest = Found(vol.findByName(kRoot, "dest")).cnid;
	std::array<uint8_t, 16> d{1, 2, 3}, x{4, 5, 6};
	REQUIRE(vol.setDirInfo(dir, d, x) == 0);

	REQUIRE(vol.rename(kRoot, "dir", "renamed") == 0);
	CHECK(fs::exists(td.path / "._renamed"));
	REQUIRE(vol.move(kRoot, "renamed", dest) == 0);
	CHECK(fs::exists(td.path / "dest" / "._renamed"));
	CHECK_FALSE(fs::exists(td.path / "._renamed"));
}

TEST_CASE("HostVolume: forks can't grow past a sane size")
{
	TempDir td;
	writeFile(td.path / "bin", "data");
	storage::HostVolume vol;
	vol.mount(td.path);
	uint32_t cnid = Found(vol.findByName(kRoot, "bin")).cnid;
	const std::vector<uint8_t> bytes(32, 0xAA);
	for (auto fork : {storage::ForkType::Data, storage::ForkType::Resource})
	{
		uint32_t size = 0, wrote = 99;
		storage::OSErr err;
		uint32_t h = vol.openFork(cnid, fork, size, err);
		REQUIRE(h != 0);
		CHECK(vol.writeFork(h, 0xFFFFFFF0, bytes, wrote) == storage::kDskFulErr);
		CHECK(wrote == 0);
		CHECK(vol.setEOF(h, 0xFFFFFFF0) == storage::kDskFulErr);
		vol.closeFork(h);
	}
	CHECK(readFile(td.path / "bin") == "data");
}

TEST_CASE("HostVolume: the virtual icon's empty data fork")
{
	TempDir td;
	storage::HostVolume vol;
	vol.mount(td.path);
	vol.setVirtualIcon({1, 2, 3});
	uint32_t cnid = Found(vol.findByName(kRoot, "Icon\r")).cnid;
	uint32_t size = 9, n = 9;
	storage::OSErr err;
	uint32_t h = vol.openFork(cnid, storage::ForkType::Data, size, err);
	REQUIRE(h != 0);
	std::vector<uint8_t> buf(4);
	CHECK(vol.readFork(h, 0, buf, n) == storage::kNoErr);
	CHECK(n == 0);
	CHECK(vol.writeFork(h, 0, buf, n) == storage::kWPrErr);
	CHECK(vol.setEOF(h, 4) == storage::kWPrErr);
}

TEST_CASE("HostVolume: removing a folder")
{
	TempDir td;
	fs::create_directory(td.path / "dir");
	storage::HostVolume vol;
	vol.mount(td.path);

	SUBCASE("that has children not loaded yet")
	{
		for (int i = 0; i < 200; ++i)
			writeFile(td.path / "dir" / ("f" + std::to_string(i)), "x");
		CHECK(vol.remove(kRoot, "dir") == storage::kFBsyErr);
	}
	SUBCASE("that holds only hidden files")
	{
		writeFile(td.path / "dir" / ".git", "x");
		CHECK(vol.remove(kRoot, "dir") == storage::kFBsyErr);
		CHECK(vol.findByName(kRoot, "dir") != nullptr);
	}
}

/* ══════════════════════════════════════════════════════
   What the guest can do to host files
   ══════════════════════════════════════════════════════ */

namespace
{

std::string slurp(const fs::path &p)
{
	std::ifstream f(p, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), {}};
}

struct Volume : storage::HostVolume
{
	storage::OSErr err = 0;
	uint32_t size = 0, count = 0;

	explicit Volume(const fs::path &p) { REQUIRE(mount(p)); }

	uint32_t cnid(std::string_view name)
	{
		auto *e = findByName(kRootDirID, name);
		return e ? e->cnid : 0;
	}
	uint32_t open(std::string_view name, uint8_t permission = 0,
				  storage::ForkType fork = storage::ForkType::Data)
	{
		return openFork(cnid(name), fork, size, err, permission);
	}
	storage::OSErr write(uint32_t h, uint32_t offset, std::string_view s)
	{
		return writeFork(h, offset, {reinterpret_cast<const uint8_t *>(s.data()), s.size()}, count);
	}
	std::string read(std::string_view name)
	{
		uint32_t h = open(name, 1);
		std::vector<uint8_t> buf(1000);
		readFork(h, 0, buf, count);
		closeFork(h);
		return {buf.begin(), buf.begin() + count};
	}
};

/* As macOS writes it for a file with the attribute com.example.keep: a Finder
   info entry of 155 bytes with the attributes and their positions in the file,
   and an empty resource fork */
std::string macSidecar()
{
	std::string s("\0\5\x16\7\0\2\0\0Mac OS X        \0\2", 26);
	s += std::string("\0\0\0\x9\0\0\0\x32\0\0\0\x9b", 12) +
		 std::string("\0\0\0\2\0\0\0\xcd\0\0\0\0", 12);
	s += std::string(34, '\0') + std::string("ATTR\0\0\0\0\0\0\0\xcd\0\0\0\xbf\0\0\0\xe", 20);
	s += std::string(14, '\0') + std::string("\0\1\0\0\0\xbf\0\0\0\xe\0\0\x11", 13);
	s += std::string("com.example.keep\0", 17);
	s.resize(0xbf, '\0');
	return s + "do not lose me";
}

} // namespace

TEST_CASE("HostVolume: a file opened for reading can't be changed")
{
	TempDir td;
	writeFile(td.path / "data", "precious");
	writeFile(td.path / "note.txt", "precious");
	Volume vol(td.path);
	for (auto name : {"data", "note.txt"})
	{
		uint32_t h = vol.open(name, 1);
		REQUIRE(h != 0);
		CHECK(vol.write(h, 0, "X") == storage::kWrPermErr);
		CHECK(vol.count == 0);
		CHECK(vol.setEOF(h, 0) == storage::kWrPermErr);
		CHECK(slurp(td.path / name) == "precious");
		uint32_t r = vol.open(name, 1, storage::ForkType::Resource);
		CHECK(vol.write(r, 0, "X") == storage::kWrPermErr);
		CHECK_FALSE(fs::exists(td.path / ("._" + std::string(name))));
	}
}

#ifndef _WIN32
TEST_CASE("HostVolume: a file the host protects")
{
	TempDir td;
	writeFile(td.path / "data", "precious");
	writeFile(td.path / "note.txt", "precious");
	fs::permissions(td.path / "data", fs::perms::owner_read);
	fs::permissions(td.path / "note.txt", fs::perms::owner_read);
	Volume vol(td.path);
	for (auto name : {"data", "note.txt"})
	{
		CHECK(vol.open(name, 3) == 0);
		CHECK(vol.err == storage::kPermErr);
		uint32_t h = vol.open(name, 0); // whatever is allowed
		REQUIRE(h != 0);
		CHECK(vol.write(h, 0, "X") == storage::kWrPermErr);
		vol.closeFork(h);
		h = vol.open(name, 0, storage::ForkType::Resource);
		CHECK(vol.write(h, 0, "X") == storage::kWrPermErr);
		CHECK(slurp(td.path / name) == "precious");
	}
}

TEST_CASE("HostVolume: saving keeps what the host knows about the file")
{
	TempDir td;
	writeFile(td.path / "run.txt", "#!/bin/sh\n");
	fs::permissions(td.path / "run.txt", fs::perms::owner_all);
	fs::create_directory(td.path / "elsewhere");
	writeFile(td.path / "elsewhere/real.txt", "one\n");
	fs::create_symlink("elsewhere/real.txt", td.path / "link.txt");
	writeFile(td.path / "a.txt", "one\n");
	fs::create_hard_link(td.path / "a.txt", td.path / "b.txt");
	Volume vol(td.path);

	for (auto name : {"run.txt", "link.txt", "a.txt"})
	{
		uint32_t h = vol.open(name);
		CHECK(vol.write(h, 0, "X") == storage::kNoErr);
		vol.closeFork(h);
	}
	CHECK((fs::status(td.path / "run.txt").permissions() & fs::perms::owner_exec) !=
		  fs::perms::none);
	CHECK(fs::is_symlink(td.path / "link.txt"));
	CHECK(slurp(td.path / "elsewhere/real.txt") == "Xne\n");
	CHECK(slurp(td.path / "b.txt") == "Xne\n");
	for (const auto &f : fs::directory_iterator(td.path)) // no temporary file left
		CHECK_FALSE(f.path().filename().string().starts_with("."));
}
#endif

TEST_CASE("HostVolume: writing text")
{
	TempDir td;
	auto file = td.path / "note.txt";

	SUBCASE("changes only what is written")
	{
		writeFile(file, "a \xF0\x9F\x98\x80 b\r\nc\r\n"); // an emoji and CRLF
		Volume vol(td.path);
		uint32_t h = vol.open("note.txt");
		CHECK(vol.size == 8);
		CHECK(vol.write(h, 0, "A") == storage::kNoErr);
		CHECK(slurp(file) == "A \xF0\x9F\x98\x80 b\r\nc\r\n");
		CHECK(vol.write(h, 5, "\rd\re\r") == storage::kNoErr);
		CHECK(slurp(file) == "A \xF0\x9F\x98\x80 b\r\nd\r\ne\r\n");
		CHECK(Found(vol.findByName(kRoot, "note.txt")).dataForkSize == 10);
	}
	SUBCASE("saves what the guest saw when it writes everything")
	{
		writeFile(file, "a \xF0\x9F\x98\x80\r\nb\r\n");
		Volume vol(td.path);
		auto seen = vol.read("note.txt");
		CHECK(seen == "a ?\rb\r");
		uint32_t h = vol.open("note.txt");
		CHECK(vol.setEOF(h, 0) == storage::kNoErr);
		CHECK(vol.write(h, 0, seen) == storage::kNoErr);
		CHECK(slurp(file) == "a ?\r\nb\r\n");
	}
	SUBCASE("keeps the line endings of an old Mac file")
	{
		writeFile(file, "one\rtwo\r");
		Volume vol(td.path);
		CHECK(vol.write(vol.open("note.txt"), 8, "three\r") == storage::kNoErr);
		CHECK(slurp(file) == "one\rtwo\rthree\r");
	}
	SUBCASE("never merges two line endings")
	{
		writeFile(file, "a\nb\rcd");
		Volume vol(td.path);
		CHECK(vol.write(vol.open("note.txt"), 4, "\r") == storage::kNoErr);
		CHECK(vol.read("note.txt") == "a\rb\r\rd");
		CHECK(Found(vol.findByName(kRoot, "note.txt")).dataForkSize == 6);
	}
	SUBCASE("past the end")
	{
		writeFile(file, "ab");
		Volume vol(td.path);
		CHECK(vol.write(vol.open("note.txt"), 4, "c") == storage::kNoErr);
		CHECK(slurp(file) == std::string("ab\0\0c", 5));
		CHECK(Found(vol.findByName(kRoot, "note.txt")).dataForkSize == 5);
	}
}

TEST_CASE("HostVolume: a program that sets the type after writing reads what it wrote")
{
	TempDir td;
	writeFile(td.path / "host", "caf\xC3\xA9\n");
	Volume vol(td.path);
	const std::string text = "caf\x8E\r";
	uint32_t made = vol.createFile(kRoot, "made", vol.err);
	uint32_t h = vol.open("made");
	CHECK(vol.write(h, 0, text) == storage::kNoErr);

	vol.setFileInfo(made, classic::FourCC("TEXT"), classic::FourCC("ttxt"), 0);
	CHECK(slurp(td.path / "made") == "caf\xC3\xA9\n");
	CHECK(vol.read("made") == text);
	CHECK(vol.write(h, 5, "\x8E") == storage::kNoErr); // the open fork follows
	CHECK(vol.read("made") == text + "\x8E");

	vol.setFileInfo(made, classic::FourCC("ttro"), classic::FourCC("ttxt"), 0);
	CHECK(vol.read("made") == text + "\x8E");
	CHECK(vol.write(h, 0, "C") == storage::kNoErr);
	CHECK(vol.read("made").starts_with("Caf\x8E"));

	// A host file is only shown differently
	vol.setFileInfo(vol.cnid("host"), classic::FourCC("TEXT"), 0, 0);
	CHECK(slurp(td.path / "host") == "caf\xC3\xA9\n");
	CHECK(vol.read("host") == text);
}

TEST_CASE("HostVolume: long names")
{
	TempDir td;
	const std::string stem = "Minutes of the planning meeting, ";
	writeFile(td.path / (stem + "May.txt"), "may");
	writeFile(td.path / (stem + "June.txt"), "june");
	auto nameOf = [&](Volume &vol, const std::string &content) -> std::string
	{
		for (int i = 1; auto *e = vol.nthChild(kRoot, i); ++i)
			if (std::string name = e->macName; vol.read(name) == content) return name;
		return {};
	};
	Volume vol(td.path);
	REQUIRE(vol.childCount(kRoot) == 2);
	const auto may = nameOf(vol, "may"), june = nameOf(vol, "june");
	CHECK(may.size() == 31);
	CHECK(may != june);

	CHECK(vol.write(vol.open(june), 0, "J") == storage::kNoErr);
	CHECK(slurp(td.path / (stem + "June.txt")) == "June");
	CHECK(slurp(td.path / (stem + "May.txt")) == "may");

	writeFile(td.path / (stem + "April.txt"), "april"); // names don't depend on the others
	Volume again(td.path);
	CHECK(again.childCount(kRoot) == 3);
	CHECK(nameOf(again, "may") == may);

	CHECK(vol.rename(kRoot, may, "May") == storage::kNoErr);
	CHECK(slurp(td.path / "May") == "may");
}

TEST_CASE("HostVolume: two host names that look the same on the Mac" *
		  doctest::skip(kSkipColonTests))
{
	TempDir td;
	writeFile(td.path / "a:b", "one");
	writeFile(td.path / "a\x1B"
						"2Fb",
			  "two");
	Volume vol(td.path);
	CHECK(vol.childCount(kRoot) == 2);
	vol.invalidateAll();
	CHECK(vol.childCount(kRoot) == 2);
}

TEST_CASE("HostVolume: a file too large for the Mac is left out")
{
	TempDir td;
	for (auto name : {"big", "big.txt"})
	{
		writeFile(td.path / name, "x");
		makeHuge(td.path / name, 0x1'0000'0010);
	}
	writeFile(td.path / "small", "x");
	Volume vol(td.path);
	CHECK(vol.childCount(kRoot) == 1);
}

TEST_CASE("HostVolume: sidecars made by macOS")
{
	TempDir td;
	writeFile(td.path / "note.txt", "x");
	auto sidecar = td.path / "._note.txt";
	const auto original = macSidecar();
	writeFile(sidecar, original);
	Volume vol(td.path);
	CHECK(Found(vol.findByName(kRoot, "note.txt")).isText); // it holds no type

	auto attributes = [&] { return slurp(sidecar).substr(26 + 24 + 32, 0xcd - 26 - 24 - 32); };
	const auto before = attributes();

	vol.setFileInfo(vol.cnid("note.txt"), classic::FourCC("TEXT"), classic::FourCC("MPS "), 0, 7);
	CHECK(attributes() == before);
	CHECK(vol.write(vol.open("note.txt", 0, storage::ForkType::Resource), 0, "fork") ==
		  storage::kNoErr);
	CHECK(attributes() == before);
	CHECK(slurp(sidecar).size() == original.size() + 4);

	Volume again(td.path);
	auto *e = again.findByName(kRoot, "note.txt");
	REQUIRE(e != nullptr);
	CHECK(e->creator == classic::FourCC("MPS "));
	CHECK(e->fdLocation == 7);
	CHECK(e->rsrcForkSize == 4);

	again.setFileInfo(e->cnid, classic::FourCC("TEXT"), classic::FourCC("ttxt"), 0);
	CHECK(attributes() == before);
}

TEST_CASE("HostVolume: a sidecar we can't read is left alone")
{
	TempDir td;
	writeFile(td.path / "file", "x");
	writeFile(td.path / "._file", "something else entirely");
	Volume vol(td.path);
	auto *e = vol.findByName(kRoot, "file");
	REQUIRE(e != nullptr);
	const uint32_t type = e->type, creator = e->creator;
	CHECK(vol.setFileInfo(e->cnid, classic::FourCC("APPL"), 0, 0) == storage::kIoErr);
	CHECK(vol.setFileInfo(e->cnid, type, creator, 0, 5) == storage::kNoErr); // moving its icon
	CHECK(vol.write(vol.open("file", 0, storage::ForkType::Resource), 0, "X") == storage::kIoErr);
	CHECK(slurp(td.path / "._file") == "something else entirely");
}

/* ══════════════════════════════════════════════════════
   Folders and paths
   ══════════════════════════════════════════════════════ */

TEST_CASE("HostVolume: renaming or moving a folder keeps what is in it")
{
	TempDir td;
	fs::create_directories(td.path / "p/q/r");
	fs::create_directory(td.path / "dest");
	writeFile(td.path / "p/q/r/deep", "x");
	Volume vol(td.path);
	const uint32_t p = vol.cnid("p");
	const uint32_t q = Found(vol.findByName(p, "q")).cnid, r = Found(vol.findByName(q, "r")).cnid;
	const uint32_t deep = Found(vol.findByName(r, "deep")).cnid;

	vol.invalidateAll(); // as it happens every two seconds
	CHECK(vol.rename(kRoot, "p", "P2") == storage::kNoErr);
	CHECK(vol.childCount(r) == 1);
	vol.invalidateAll();
	CHECK(vol.move(kRoot, "P2", vol.cnid("dest")) == storage::kNoErr);
	REQUIRE(vol.findByCNID(deep) != nullptr);
	CHECK(fs::path(Found(vol.findByCNID(deep)).hostPath) == td.path / "dest/P2/q/r/deep");

	CHECK(vol.move(vol.cnid("dest"), "P2", r) == storage::kBadMovErr);
	CHECK(fs::exists(td.path / "dest/P2/q/r/deep"));
}

TEST_CASE("HostVolume: resolvePath")
{
	TempDir td;
	fs::create_directories(td.path / "a/b");
	writeFile(td.path / "a/file", "x");
	Volume vol(td.path);
	const uint32_t a = vol.cnid("a"), b = Found(vol.findByName(a, "b")).cnid;

	struct
	{
		uint32_t start;
		const char *path;
		uint32_t dir;
		const char *name;
		storage::OSErr err = storage::kNoErr;
	} cases[] = {
		{a, "file", a, "file"},
		{kRoot, ":a:file", a, "file"},
		{a, ":b:new", b, "new"},
		{b, "Vol:a:file", a, "file"},
		{b, "Vol:", kRoot, ""},
		{kRoot, "Vol:a:", kRoot, "a"},
		{b, "::file", a, "file"},
		{b, ":::a", kRoot, "a"},
		{kRoot, ":a:b::file", a, "file"},
		{a, ":", a, ""},
		{kRoot, "::x", 0, "", storage::kDirNFErr},
		{kRoot, ":none:file", 0, "", storage::kDirNFErr},
		{a, ":file:x", 0, "", storage::kDirNFErr},
	};
	for (const auto &c : cases)
	{
		CAPTURE(c.path);
		uint32_t dir = 0;
		std::string name;
		CHECK(vol.resolvePath(c.start, c.path, dir, name) == c.err);
		if (c.err != storage::kNoErr) continue;
		CHECK(dir == c.dir);
		CHECK(name == c.name);
	}
}

TEST_CASE("HostVolume: foldersChanged")
{
	TempDir td;
	fs::create_directory(td.path / "dir");
	fs::create_directory(td.path / "unread");
	writeFile(td.path / "dir/a", "x");
	Volume vol(td.path);
	const uint32_t dir = vol.cnid("dir");
	CHECK(vol.childCount(dir) == 1);
	CHECK_FALSE(vol.foldersChanged());

	writeFile(td.path / "dir/b", "x");
	vol.invalidateAll();
	CHECK(vol.childCount(dir) == 2); // reading it doesn't hide the change
	CHECK(vol.foldersChanged());
	CHECK_FALSE(vol.foldersChanged());

	// Clocks move in steps, 16 ms on Windows: two changes can have the same time
	const auto time = fs::last_write_time(td.path / "dir");
	writeFile(td.path / "dir/quick", "x");
	std::error_code ec; // GCC's library can't do it on Windows: the time then differs
	fs::last_write_time(td.path / "dir", time, ec);
	CHECK(vol.foldersChanged());

	writeFile(td.path / "dir/._b", "x"); // as we do ourselves
	writeFile(td.path / "unread/c", "x");
	CHECK_FALSE(vol.foldersChanged());

	fs::rename(td.path / "dir/b", td.path / "dir/c");
	CHECK(vol.foldersChanged());
	fs::remove_all(td.path / "dir");
	CHECK(vol.foldersChanged());
	CHECK_FALSE(vol.foldersChanged());
}

/* ── Size of the volume ───────────────────────────── */

TEST_CASE("HostVolume: info counts everything the Mac can see")
{
	TempDir td;
	fs::create_directories(td.path / "dir/sub");
	fs::create_directories(td.path / ".git");
	writeFile(td.path / "a", std::string(40000, 'x'));
	writeFile(td.path / "dir/sub/deep", std::string(30000, 'x'));
	writeFile(td.path / "dir/sub/._deep", std::string(500, 'x')); // its resource fork
	writeFile(td.path / ".git/hidden", std::string(90000, 'x'));
	Volume vol(td.path);

	CHECK(vol.info().files == 2);
	CHECK(vol.info().dirs == 2);
	CHECK(vol.info().bytes == 70500);
	const uint32_t total = vol.info().totalBlocks;
	CHECK(total - vol.info().freeBlocks == 3);
	CHECK(vol.info().freeBlocks <= 32000);
	CHECK(vol.info().crDate != 0);

	SUBCASE("and what the Mac writes")
	{
		uint32_t size = 0;
		storage::OSErr err;
		const uint32_t fork = vol.openFork(vol.cnid("a"), storage::ForkType::Data, size, err, 3);
		REQUIRE(fork != 0);
		CHECK_FALSE(vol.foldersChanged());
		CHECK(vol.setEOF(fork, 200000) == storage::kNoErr);
		vol.closeFork(fork);
		CHECK(vol.foldersChanged());
		CHECK(vol.info().totalBlocks == total);
		CHECK(total - vol.info().freeBlocks == 8);
		CHECK_FALSE(vol.foldersChanged());
	}
	SUBCASE("up to 2 GB")
	{
		writeFile(td.path / "huge", "");
		makeHuge(td.path / "huge", uint64_t(5) << 30);
		CHECK(vol.foldersChanged());
		CHECK(vol.info().totalBlocks == 65535);
		CHECK(vol.info().freeBlocks > 0);
	}
}

TEST_CASE("HostVolume: info of an empty folder")
{
	TempDir td;
	Volume vol(td.path);
	CHECK(vol.info().files == 0);
	CHECK(vol.info().totalBlocks == vol.info().freeBlocks);
}
