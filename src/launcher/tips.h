/*
	tips.h — what the user needs to know about a machine, only when it applies

	Each tip is a text file in data/tips: a few "key: value" lines, an empty line, and the text.
	See docs/features/EDIT_PANEL.md.
*/

#pragma once

#include "config/mac_file.h"

#include <expected>
#include <string>
#include <string_view>
#include <vector>

struct Tip
{
	enum class Condition
	{
		HardDisk, // on SCSI
		NoHardDiskAt0,
		SeveralScsiDisks,
		CdDrive,
		MoreThan8MB, // of memory
		FasterThanReal, // its speed isn't 1x
		TwelveInchMonitor, // in color
		GrayTwelveInch,
		MultipleScanMonitor
	};

	std::string title, text; // each paragraph is one line, with an empty line between them
	std::vector<MacModel> models; // whose ROM is concerned
	std::vector<MacModel> modelsWithout; // that we checked, and that don't have it
	std::vector<Condition> conditions; // all of them

	bool appliesTo(const MacFileEntry &entry) const;
	bool isChecked(MacModel model) const; // one way or the other
};

// Or what is wrong in it
std::expected<Tip, std::string> ParseTip(std::string_view content);

// In the order of their file names.  Those with a mistake are skipped, with a message on stderr.
std::vector<Tip> LoadTips(const std::string &folder);

// Those of data/tips that apply to this machine
std::vector<const Tip *> TipsFor(const MacFileEntry &entry);

// More than one disk or disc, each with its own driver
bool HasSeveralScsiDisks(const MacFileEntry &entry);
