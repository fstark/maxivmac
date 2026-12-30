/*
	test_tips.cpp — what the user needs to know about a machine, and when
*/

#include "core/model_defs.h"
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

/* The first words of the titles of data/tips that apply, at 1x: the one of the LC is about its speed.
   Without the one that a PowerBook always has. */
std::set<std::string> TitlesFor(const std::string &json)
{
	MacFileEntry entry = Parsed(json);
	entry.speed = 1;
	if (entry.model == MacModel::LC && !entry.screenW) entry.screenW = 640, entry.screenH = 480; // the 12-inch has its own tip
	std::set<std::string> titles;
	for (const Tip &tip : LoadTips("data/tips"))
		if (tip.appliesTo(entry) && !tip.title.starts_with("A black screen"))
			titles.insert(tip.title.substr(0, tip.title.find(' ', 2)));
	return titles;
}
using Titles = std::set<std::string>;
} // namespace

TEST_CASE("tips: a file")
{
	const auto tip = ParseTip("title: Hello: you\r\nroms: MacPlus macse\nroms-ok: MacII\nwhen: hard-disk\n\n\none\ntwo\n\nthree\n");
	REQUIRE(tip.has_value());
	CHECK(tip->title == "Hello: you");
	CHECK(tip->text == "one two\n\nthree");
	CHECK(tip->models == std::vector{MacModel::Plus, MacModel::SE});
	CHECK(tip->modelsWithout == std::vector{MacModel::II});
	CHECK(tip->isChecked(MacModel::II));
	CHECK_FALSE(tip->isChecked(MacModel::Classic));
	CHECK(tip->conditions == std::vector{Tip::Condition::HardDisk});

	CHECK(ParseTip("title: T\nroms: MacPlus Mac9000\n\ntext").error().contains("Mac9000"));
	CHECK(ParseTip("title: T\nroms: MacPlus\nwhen: raining\n\ntext").error().contains("raining"));
	CHECK(ParseTip("title: T\nmodels: MacPlus\n\ntext").error().contains("models"));
	CHECK(ParseTip("title: T\nroms: MacPlus\nroms-ok: MacPlus\n\ntext").error().contains("twice"));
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

/* A new ROM makes this fail: check it for each tip, and add it to "roms" or "roms-ok", or here if
   that can't be done yet */
TEST_CASE("tips: the ROMs that nobody checked")
{
	std::set<std::string> unchecked;
	for (const Tip &tip : LoadTips("data/tips"))
		for (const ModelDef &def : kModelDefs)
			if (!tip.isChecked(def.id)) unchecked.insert(std::string(def.name) + ": " + tip.title);
	CHECK(unchecked.empty());
}

TEST_CASE("tips: the wait for a hard disk at ID 0")
{
	const std::string disk = R"({ "type": "disk", "image": "a.img" })";
	for (const char *model : {"SE", "SEFDHD", "Classic", "II", "IIFDHD", "IIx", "IIcx", "SE30", "LC", "PB100"})
	{
		CAPTURE(model);
		const std::string start = std::string(R"({ "model": ")") + model + R"(", "scsi": { )";
		const Titles others = TitlesFor(std::string(R"({ "model": ")") + model + R"(" })");
		CHECK_FALSE(std::ranges::contains(others, "Your"));
		CHECK(std::ranges::contains(TitlesFor(start + R"("5": )" + disk + " } }"), "Your"));
		CHECK(TitlesFor(start + R"("5": )" + disk + R"(, "0": )" + disk + " } }") == others);
	}
	CHECK(TitlesFor(R"({ "model": "Plus", "scsi": { "5": )" + disk + " } }").empty());
}

TEST_CASE("tips: several SCSI disks on a Plus, and a CD")
{
	const std::string disks = R"("scsi": { "6": { "type": "disk", "image": "a.img" }, "3": { "type": "cdrom", "image": "b.iso" } } })";
	CHECK(TitlesFor(R"({ "model": "Plus", )" + disks) == Titles{"Several", "Some"});
	CHECK(TitlesFor(R"({ "model": "SE", )" + disks) == Titles{"Your", "Some"});
	CHECK(TitlesFor(R"({ "model": "Plus", "scsi": { "3": { "type": "cdrom" } } })") == Titles{"Some"});
	CHECK(TitlesFor(R"({ "model": "LC", )" + disks) == Titles{"Your"});
}

TEST_CASE("tips: the LC experience, until the user has it")
{
	const auto count = [](const char *json) { return TipsFor(Parsed(json)).size(); };
	const std::string large = R"({ "model": "LC", "screen": { "width": 640, "height": 480 })";
	CHECK(count((large + "}").c_str()) == 1);
	CHECK(count((large + R"(, "speed": "2x" })").c_str()) == 1);
	CHECK(count((large + R"(, "speed": "1x" })").c_str()) == 0);
}

TEST_CASE("tips: the colors of System 6, for each Mac II")
{
	CHECK(TitlesFor(R"({ "model": "II" })") == Titles{"System"});
	for (const char *model : {"IIFDHD", "IIx", "IIcx"})
		CHECK(TitlesFor(std::string(R"({ "model": ")") + model + R"(" })") == Titles{"System"});
	for (const char *model : {"Plus", "Classic", "SE30", "LC"})
		CHECK(TitlesFor(std::string(R"({ "model": ")") + model + R"(" })").empty());
}

TEST_CASE("tips: an LC with the 12-inch monitor")
{
	CHECK(TitlesFor(R"({ "model": "LC", "screen": { "width": 512, "height": 384 } })") == Titles{"The"});
	CHECK(TitlesFor(R"({ "model": "II", "screen": { "width": 512, "height": 384 } })") == Titles{"System"});
}

TEST_CASE("tips: the sizes of a Multiple Scan monitor")
{
	const std::string scan = R"(", "video": [ { "monitor": { "multipleScan": true } } ] })";
	for (const char *model : {"II", "IIFDHD", "IIx", "IIcx"})
		CHECK(TitlesFor(std::string(R"({ "model": ")") + model + scan).contains("A new"));
	CHECK_FALSE(TitlesFor(R"({ "model": "II" })").contains("A new"));
}

TEST_CASE("tips: a gray 12-inch monitor")
{
	const std::string monitor = R"({ "model": "II", "video": [ { "monitor": { "width": 640, "height": )";
	const auto isTold = [&](const std::string &end)
	{ return TitlesFor(monitor + end).contains("Colors"); };
	CHECK(isTold(R"(480, "gray": true } } ] })"));
	CHECK_FALSE(isTold("480 } } ] }"));
	CHECK_FALSE(isTold("870 } } ] }")); // the Mac knows that one
}

TEST_CASE("tips: a PowerBook sleeps")
{
	const auto tips = TipsFor(Parsed(R"({ "model": "PB100", "speed": "1x" })"));
	REQUIRE(tips.size() == 1);
	CHECK(tips[0]->title == "A black screen? Your PowerBook sleeps");
}

TEST_CASE("tips: more than 8 MB in a Mac II or an LC")
{
	CHECK(TitlesFor(R"({ "model": "LC", "memory": "10M" })") == Titles{"Turn"});
	CHECK(TitlesFor(R"({ "model": "LC", "memory": "6M" })").empty());
	CHECK(TitlesFor(R"({ "model": "IIFDHD", "memory": "32M" })") == Titles{"This", "System"});
	CHECK(TitlesFor(R"({ "model": "II", "memory": "12M" })") == Titles{"This", "System"});
	CHECK(TitlesFor(R"({ "model": "IIFDHD", "memory": "8M" })") == Titles{"System"});
	for (const char *model : {"IIx", "IIcx"})
		CHECK(TitlesFor(std::string(R"({ "model": ")") + model + R"(", "memory": "32M" })") == Titles{"This", "System"});
	CHECK(TitlesFor(R"({ "model": "SE30", "memory": "32M" })") == Titles{"This"});
	CHECK(TitlesFor(R"({ "model": "Plus", "memory": "16M" })").empty());
}
