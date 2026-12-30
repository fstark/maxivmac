/*
	battery.cpp
*/

#include "launcher/battery.h"

/* The number of the driver of a SCSI disk, which is -33 for ID 0 and -39 for ID 6 */
static std::string StartupDisk(const Pram &pram)
{
	const int id = -33 - static_cast<int16_t>(pram[0x7A] << 8 | pram[0x7B]);
	return id >= 0 && id <= 6 ? "SCSI ID " + std::to_string(id) : "None chosen";
}

/* The mode of the video card */
static std::string Colors(uint8_t mode)
{
	switch (mode)
	{
		case 0x80: return "Black and white";
		case 0x81: return "4 colors";
		case 0x82: return "16 colors";
		case 0x83: return "256 colors";
		case 0x84: return "Thousands of colors";
	}
	return {};
}

std::vector<BatterySetting> BatterySettings(MacModel model, const Pram &pram)
{
	const bool isII = model == MacModel::II || model == MacModel::IIFDHD;
	const bool isLC = model == MacModel::LC;
	const bool hasStartupDisk = isII || isLC || model == MacModel::SE || model == MacModel::SEFDHD ||
								model == MacModel::Classic || model == MacModel::PB100;
	std::vector<BatterySetting> settings;
	if (hasStartupDisk)
	{
		settings.push_back({"Startup disk", StartupDisk(pram)});
		settings.push_back({"Wait for a disk at ID 0", pram[0x01] & 0x80 ? "No" : "Yes"});
	}
	if (isII || isLC)
	{
		settings.push_back({"32-bit addressing", (pram[0x8A] & 0x05) == 0x05 ? "On" : "Off"});
		if (std::string colors = Colors(pram[isLC ? 0x58 : 0x48]); !colors.empty())
			settings.push_back({"First screen", std::move(colors)});
	}
	settings.push_back({"Speaker volume", std::to_string(pram[0x08] & 7) + " of 7"});
	return settings;
}
