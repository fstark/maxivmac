/*
	test_battery.cpp — the PRAM that a machine keeps, and what the panel says about it
*/

#include "config/machine_folder.h"
#include "config/pram_file.h"
#include "launcher/battery.h"
#include "launcher/machine_edit.h"
#include "storage_test_utils.h"

#include "doctest/doctest.h"

#include <map>

namespace fs = std::filesystem;
using namespace storage_test;

namespace
{
std::map<std::string, std::string> Settings(MacModel model, const Pram &pram)
{
	std::map<std::string, std::string> found;
	for (const BatterySetting &setting : BatterySettings(model, pram))
		found[setting.name] = setting.value;
	return found;
}

/* As a new Mac II has it, see rtc.cpp */
Pram NewPram()
{
	Pram pram{};
	pram[0x01] = 0x80;
	pram[0x08] = 0x07;
	pram[0x48] = 0x83;
	pram[0x79] = 0x01;
	pram[0x7A] = 0xFF;
	pram[0x7B] = 0xFE;
	return pram;
}
} // namespace

/* The bytes are those that the control panels of 7.1 and 7.5.3 wrote */
TEST_CASE("battery: what the PRAM says")
{
	Pram pram = NewPram();
	CHECK(Settings(MacModel::II, pram) == std::map<std::string, std::string>{{"Startup disk", "None chosen"},
																			 {"Wait for a disk at ID 0", "No"},
																			 {"32-bit addressing", "Off"},
																			 {"First screen", "256 colors"},
																			 {"Speaker volume", "7 of 7"}});
	pram[0x01] = 0x00;
	pram[0x78] = pram[0x79] = 0xFF;
	pram[0x7B] = 0xDA;
	pram[0x8A] = 0x05;
	pram[0x08] = 0x02;
	auto settings = Settings(MacModel::IIFDHD, pram);
	CHECK(settings["Startup disk"] == "SCSI ID 5");
	CHECK(settings["Wait for a disk at ID 0"] == "Yes");
	CHECK(settings["32-bit addressing"] == "On");
	CHECK(settings["Speaker volume"] == "2 of 7");
	CHECK(Settings(MacModel::IIcx, pram) == settings);
	CHECK(Settings(MacModel::SE30, pram)["32-bit addressing"] == "On");
	CHECK_FALSE(Settings(MacModel::SE30, pram).contains("First screen"));
	pram[0x7B] = 0xDD;
	CHECK(Settings(MacModel::SE, pram)["Startup disk"] == "SCSI ID 2");
	CHECK_FALSE(Settings(MacModel::SE, pram).contains("32-bit addressing"));
	CHECK(Settings(MacModel::Plus, pram).size() == 1);
	pram[0x58] = 0x84; // the video of the LC is at another place
	CHECK(Settings(MacModel::PB100, pram)["Startup disk"] == "SCSI ID 2");
	CHECK(Settings(MacModel::PB100, pram).size() == 3);
	settings = Settings(MacModel::LC, pram);
	CHECK(settings["First screen"] == "Thousands of colors");
	CHECK(settings["32-bit addressing"] == "On");
	CHECK(settings["Startup disk"] == "SCSI ID 2");
}

TEST_CASE("battery: a machine keeps it, for each model")
{
	const TempFolder folder{"battery"};
	SetUserDataDirOverride((folder.path / "user").string());
	const auto path = CreateMachine("Mine", R"({ "model": "II" })");
	REQUIRE(path);
	const fs::path file = PramPathFor(*path, MacModel::II);
	CHECK(file == fs::path(*path) / "pram-II.bin");
	CHECK_FALSE(ReadPram(file));
	CHECK(PramPathFor((fs::path(*path) / "machine.json").string(), MacModel::II).empty()); // a plain file
	CHECK(PramPathFor("", MacModel::II).empty());

	Pram pram = NewPram();
	pram[0x7B] = 0xDA;
	REQUIRE_FALSE(WritePram(file, pram));
	CHECK(ReadPram(file) == pram);

	const auto copy = CopyMachine(*path, "Copy");
	REQUIRE(copy);
	CHECK(ReadPram(PramPathFor(*copy, MacModel::II)) == pram);

	MacFileEntry entry;
	std::string error;
	REQUIRE(ParseMacFile(*path, entry, error));
	MachineEdit edit(entry);
	CHECK(edit.pram() == pram);
	CHECK(edit.setModel(MacModel::Plus).ends_with("Its battery starts with the settings of a new Mac."));
	CHECK_FALSE(edit.pram());
	(void)edit.setModel(MacModel::II);
	CHECK(edit.pram() == pram);
	CHECK_FALSE(edit.isChanged());

	/* Nothing happens before it is saved */
	edit.resetBattery(true);
	CHECK(edit.isChanged());
	CHECK(ReadPram(file));
	REQUIRE(edit.save());
	CHECK_FALSE(edit.isBatteryReset());
	CHECK_FALSE(ReadPram(file));
	CHECK(ReadPram(PramPathFor(*copy, MacModel::II)));

	WriteWhole(file, Bytes(10, 1)); // damaged
	CHECK_FALSE(ReadPram(file));
	SetUserDataDirOverride("");
}
