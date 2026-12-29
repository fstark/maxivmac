/*
	test_tips.cpp — what the user needs to know about a machine, and when
*/

#include "launcher/tips.h"

#include "doctest/doctest.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <set>

namespace fs = std::filesystem;

namespace
{
MacFileEntry Parsed(const std::string &json)
{
	MacFileEntry entry;
	std::string error;
	REQUIRE_MESSAGE(ParseMacFileFromString(json, "test.mac", entry, error), error);
	return entry;
}

/* The first words of the titles of data/tips that apply */
std::set<std::string> TitlesFor(const std::string &json)
{
	const MacFileEntry entry = Parsed(json);
	std::set<std::string> titles;
	for (const Tip &tip : LoadTips("data/tips"))
		if (tip.appliesTo(entry)) titles.insert(tip.title.substr(0, tip.title.find(' ', 2)));
	return titles;
}
using Titles = std::set<std::string>;
} // namespace

TEST_CASE("tips: a file")
{
	const auto tip = ParseTip("title: Hello: you\r\nroms: MacPlus macse\nwhen: hard-disk\n\n\none\ntwo\n\nthree\n");
	REQUIRE(tip.has_value());
	CHECK(tip->title == "Hello: you");
	CHECK(tip->text == "one two\n\nthree");
	CHECK(tip->models == std::vector{MacModel::Plus, MacModel::SE});
	CHECK(tip->conditions == std::vector{Tip::Condition::HardDisk});

	CHECK(ParseTip("title: T\nroms: MacPlus Mac9000\n\ntext").error().contains("Mac9000"));
	CHECK(ParseTip("title: T\nroms: MacPlus\nwhen: raining\n\ntext").error().contains("raining"));
	CHECK(ParseTip("title: T\nmodels: MacPlus\n\ntext").error().contains("models"));
	CHECK(ParseTip("title: T\n\ntext").error() == "no ROM");
	CHECK(ParseTip("title: T\nroms: MacPlus\n").error() == "no text");
	CHECK(ParseTip("").error() == "no title");
}

TEST_CASE("tips: all those of data/tips can be read")
{
	const auto files = std::distance(fs::directory_iterator("data/tips"), fs::directory_iterator());
	CHECK(files > 0);
	CHECK(LoadTips("data/tips").size() == static_cast<size_t>(files));
	CHECK(LoadTips("data/nothing-here").empty());
}

TEST_CASE("tips: the wait for a hard disk at ID 0")
{
	const std::string disk = R"({ "type": "disk", "image": "a.img" })";
	for (const char *model : {"SE", "SEFDHD", "Classic", "II", "IIFDHD"})
	{
		CAPTURE(model);
		const std::string start = std::string(R"({ "model": ")") + model + R"(", "scsi": { )";
		CHECK(TitlesFor(start + R"("5": )" + disk + " } }") == Titles{"A gray"});
		CHECK(TitlesFor(start + R"("5": )" + disk + R"(, "0": )" + disk + " } }").empty());
		CHECK(TitlesFor(std::string(R"({ "model": ")") + model + R"(" })").empty());
	}
	CHECK(TitlesFor(R"({ "model": "Plus", "scsi": { "5": )" + disk + " } }").empty());
}

TEST_CASE("tips: several SCSI disks on a Plus, and a CD")
{
	const std::string disks = R"("scsi": { "6": { "type": "disk", "image": "a.img" }, "3": { "type": "cdrom", "image": "b.iso" } } })";
	CHECK(TitlesFor(R"({ "model": "Plus", )" + disks) == Titles{"A crash", "Starting"});
	CHECK(TitlesFor(R"({ "model": "SE", )" + disks) == Titles{"A gray", "Starting"});
	CHECK(TitlesFor(R"({ "model": "Plus", "scsi": { "3": { "type": "cdrom" } } })") == Titles{"Starting"});
}
