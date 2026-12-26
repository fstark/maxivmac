/*
	test_learned_systems.cpp

	Tests for the per-.mac memory of the guest's System version, and its
	effect on the launcher picture.
*/

#include "doctest/doctest.h"
#include "launcher/learned_systems.h"
#include "launcher/machine_picture.h"
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace
{

struct TempDir
{
	fs::path path;
	TempDir() : path(fs::temp_directory_path() / "maxivmac_learned_systems_test")
	{
		fs::remove_all(path);
		fs::create_directories(path);
	}
	~TempDir()
	{
		std::error_code ec; // throwing here would end all the tests
		fs::remove_all(path, ec);
	}
	std::string file() const { return (path / "learned-systems.txt").string(); }
	std::string mac(const char *name) const { return (path / name).string(); }
};

bool hasRole(const MachinePicture &pic, Role role)
{
	return std::ranges::any_of(pic.prims, [role](const Prim &p) { return p.role == role; });
}

} // namespace

TEST_CASE("Learned systems: missing file is empty")
{
	TempDir t;
	CHECK(LoadLearnedSystems(t.file()).empty());
	CHECK(LearnedSystemVersion({}, t.mac("a.mac")) == 0);
}

TEST_CASE("Learned systems: remember, update and reload")
{
	TempDir t;
	REQUIRE(RememberSystemVersion(t.file(), t.mac("plus 608.mac"), 0x0608));
	REQUIRE(RememberSystemVersion(t.file(), t.mac("ii.mac"), 0x0701));
	REQUIRE(RememberSystemVersion(t.file(), t.mac("ii.mac"), 0x0753));

	LearnedSystems s = LoadLearnedSystems(t.file());
	CHECK(s.size() == 2);
	CHECK(LearnedSystemVersion(s, t.mac("plus 608.mac")) == 0x0608); // path with a space
	CHECK(LearnedSystemVersion(s, t.mac("ii.mac")) == 0x0753);
	CHECK(LearnedSystemVersion(s, t.mac("other.mac")) == 0);
}

TEST_CASE("Learned systems: equivalent paths share an entry")
{
	TempDir t;
	REQUIRE(RememberSystemVersion(t.file(), t.mac("a.mac"), 0x0710));
	const std::string other = (t.path / "sub" / ".." / "a.mac").string();
	CHECK(LearnedSystemVersion(LoadLearnedSystems(t.file()), other) == 0x0710);
}

TEST_CASE("Learned systems: bad lines and zero versions are ignored")
{
	TempDir t;
	std::ofstream(t.file()) << "nonsense\n0000 /x.mac\nZZZZ /y.mac\n0700 /ok.mac\n";
	LearnedSystems s = LoadLearnedSystems(t.file());
	CHECK(s.size() == 1);
	CHECK_FALSE(RememberSystemVersion(t.file(), t.mac("a.mac"), 0));
}

TEST_CASE("Picture: System 6 shows a black-and-white desktop on a colour screen")
{
	PictureInput in;
	in.model = MacModel::II; // 640x480x8 by default
	CHECK(hasRole(ComposeMachinePicture(in), Role::DesktopColor)); // unknown System

	in.systemVersion = 0x0608;
	MachinePicture sys6 = ComposeMachinePicture(in);
	CHECK(hasRole(sys6, Role::Dither));
	CHECK_FALSE(hasRole(sys6, Role::DesktopColor));

	in.systemVersion = 0x0701;
	CHECK(hasRole(ComposeMachinePicture(in), Role::DesktopColor));
}
