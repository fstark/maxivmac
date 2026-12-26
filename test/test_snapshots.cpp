/*
	test_snapshots.cpp

	Tests for launcher icon snapshots: storage, and where the picture
	draws them.
*/

#include "doctest/doctest.h"
#include "config/mac_file.h"
#include "launcher/machine_picture.h"
#include "launcher/snapshots.h"
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace
{

struct UserDir
{
	fs::path path;
	UserDir() : path(fs::temp_directory_path() / "maxivmac_snapshots_test")
	{
		fs::remove_all(path);
		SetUserDataDirOverride(path.string());
	}
	~UserDir()
	{
		SetUserDataDirOverride("");
		std::error_code ec; // throwing here would end all the tests
		fs::remove_all(path, ec);
	}
	std::string mac(const char *name) const { return (path / name).string(); }
};

const Prim *find(const MachinePicture &pic, Role role)
{
	auto it = std::ranges::find_if(pic.prims, [role](const Prim &p) { return p.role == role; });
	return it == pic.prims.end() ? nullptr : &*it;
}

} // namespace

TEST_CASE("Snapshots: path is per .mac file and stable")
{
	UserDir u;
	const std::string a = SnapshotPathFor(u.mac("plus 608.mac"));
	CHECK(a.find("/snapshots/plus 608-") != std::string::npos);
	CHECK(a.ends_with(".png"));
	CHECK(SnapshotPathFor(u.mac("plus 608.mac")) == a);
	CHECK(SnapshotPathFor((u.path / "x" / ".." / "plus 608.mac").string()) == a);
	CHECK(SnapshotPathFor(u.mac("other.mac")) != a);
	CHECK(SnapshotPathFor("").empty());
}

TEST_CASE("Snapshots: save, detect, remove")
{
	UserDir u;
	const std::string mac = u.mac("ii.mac");
	CHECK_FALSE(HasSnapshot(mac));
	REQUIRE(SaveSnapshot(mac, {0x89, 'P', 'N', 'G'}));
	CHECK(HasSnapshot(mac));
	CHECK(fs::file_size(SnapshotPathFor(mac)) == 4);
	CHECK_FALSE(SaveSnapshot(mac, {}));
	REQUIRE(RemoveSnapshot(mac));
	CHECK_FALSE(HasSnapshot(mac));
	CHECK(RemoveSnapshot(mac)); // nothing to remove is fine
}

TEST_CASE("Picture: snapshot replaces the stylised desktop")
{
	PictureInput in;
	in.model = MacModel::II;
	in.hasSnapshot = true;
	const MachinePicture pic = ComposeMachinePicture(in);
	REQUIRE(find(pic, Role::Snapshot));
	CHECK_FALSE(find(pic, Role::DesktopColor));
}

TEST_CASE("Picture: snapshot goes on the external monitor, missing disk wins")
{
	PictureInput in;
	in.model = MacModel::Plus;
	in.screenW = 1024;
	in.screenH = 768;
	in.hasSnapshot = true;
	const MachinePicture pic = ComposeMachinePicture(in);
	const Prim *shot = find(pic, Role::Snapshot);
	REQUIRE(shot);
	CHECK(shot->x < 0.5f); // the monitor stands left of the compact Mac
	CHECK(shot->w / shot->h == doctest::Approx(1024.0 / 768.0).epsilon(0.01));

	in.bootDiskMissing = true;
	CHECK_FALSE(find(ComposeMachinePicture(in), Role::Snapshot));
}
