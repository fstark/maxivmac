/*
	tips.cpp
*/

#include "launcher/tips.h"
#include "core/config_loader.h"
#include "launcher/machine_text.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

namespace fs = std::filesystem;

/* ── When it applies ──────────────────────────────────── */

static bool HasType(const std::optional<MacScsiDevice> &device, MacScsiDevice::Type type)
{
	return device && device->type == type;
}

bool HasSeveralScsiDisks(const MacFileEntry &entry)
{
	return std::ranges::count_if(entry.scsi, [](const auto &device) { return device && !device->image.empty(); }) > 1;
}

static bool IsTwelveInch(const MacFileEntry &entry)
{
	const ScreenSize screen = ScreenOf(entry);
	return HasMonitor(entry.model) && !entry.multipleScan && screen.width == 512 && screen.height == 384;
}

/* The gray one has more pixels */
static bool IsGrayTwelveInch(const MacFileEntry &entry)
{
	const ScreenSize screen = ScreenOf(entry);
	return screen.isGray && screen.width == 640 && screen.height == 480;
}

static bool IsTrue(Tip::Condition condition, const MacFileEntry &entry)
{
	using Type = MacScsiDevice::Type;
	const auto hasAny = [&](Type type)
	{ return std::ranges::any_of(entry.scsi, [type](const auto &device) { return HasType(device, type); }); };
	switch (condition)
	{
		case Tip::Condition::HardDisk: return hasAny(Type::Disk);
		case Tip::Condition::NoHardDiskAt0: return !HasType(entry.scsi[0], Type::Disk);
		case Tip::Condition::SeveralScsiDisks: return HasSeveralScsiDisks(entry);
		case Tip::Condition::CdDrive: return hasAny(Type::Cdrom);
		case Tip::Condition::MoreThan8MB: return entry.memoryKB > 8 * 1024;
		case Tip::Condition::FasterThanReal: return entry.speed.value_or(EmulatorConfig{}.speed) != 1;
		case Tip::Condition::TwelveInchMonitor: return IsTwelveInch(entry);
		case Tip::Condition::GrayTwelveInch: return IsGrayTwelveInch(entry);
		case Tip::Condition::MultipleScanMonitor: return HasMonitor(entry.model) && entry.multipleScan;
	}
	return false;
}

bool Tip::appliesTo(const MacFileEntry &entry) const
{
	return std::ranges::contains(models, entry.model) &&
		   std::ranges::all_of(conditions, [&](Condition condition) { return IsTrue(condition, entry); });
}

bool Tip::isChecked(MacModel model) const
{
	return std::ranges::contains(models, model) || std::ranges::contains(modelsWithout, model);
}

/* ── Reading ──────────────────────────────────────────── */

static std::optional<Tip::Condition> ConditionNamed(std::string_view name)
{
	static constexpr struct
	{
		std::string_view name;
		Tip::Condition condition;
	} kConditions[] = {{"hard-disk", Tip::Condition::HardDisk},
					   {"no-hard-disk-at-0", Tip::Condition::NoHardDiskAt0},
					   {"several-scsi-disks", Tip::Condition::SeveralScsiDisks},
					   {"cd-drive", Tip::Condition::CdDrive},
					   {"more-than-8-mb", Tip::Condition::MoreThan8MB},
					   {"faster-than-real", Tip::Condition::FasterThanReal},
					   {"12-inch-monitor", Tip::Condition::TwelveInchMonitor},
					   {"gray-12-inch-monitor", Tip::Condition::GrayTwelveInch},
					   {"multiple-scan-monitor", Tip::Condition::MultipleScanMonitor}};
	for (const auto &known : kConditions)
		if (known.name == name) return known.condition;
	return std::nullopt;
}

/* Returns what is wrong, or nothing */
static std::string ReadHeader(const std::string &line, Tip &tip)
{
	const size_t colon = line.find(':');
	if (colon == std::string::npos) return "'" + line + "' isn't \"key: value\"";
	const std::string key = line.substr(0, colon);
	std::istringstream words(line.substr(colon + 1));
	if (key == "title")
	{
		std::getline(words >> std::ws, tip.title);
		return {};
	}
	if (key != "roms" && key != "roms-ok" && key != "when") return "unknown key '" + key + "'";
	for (std::string word; words >> word;)
	{
		if (key != "when")
		{
			MacModel model;
			if (!ParseModelName(word, model)) return "unknown ROM '" + word + "'";
			if (tip.isChecked(model)) return "'" + word + "' is there twice";
			(key == "roms" ? tip.models : tip.modelsWithout).push_back(model);
			continue;
		}
		const auto condition = ConditionNamed(word);
		if (!condition) return "unknown condition '" + word + "'";
		tip.conditions.push_back(*condition);
	}
	return {};
}

std::expected<Tip, std::string> ParseTip(std::string_view content)
{
	Tip tip;
	std::istringstream lines{std::string(content)};
	bool isHeader = true, isNewParagraph = false;
	for (std::string line; std::getline(lines, line);)
	{
		while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
			line.pop_back();
		if (isHeader && !line.empty())
		{
			if (std::string problem = ReadHeader(line, tip); !problem.empty()) return std::unexpected(std::move(problem));
			continue;
		}
		if (line.empty())
		{
			isHeader = false;
			isNewParagraph = !tip.text.empty();
			continue;
		}
		if (!tip.text.empty()) tip.text += isNewParagraph ? "\n\n" : " ";
		tip.text += line;
		isNewParagraph = false;
	}
	if (tip.title.empty()) return std::unexpected("no title");
	if (tip.models.empty()) return std::unexpected("no ROM");
	if (tip.text.empty()) return std::unexpected("no text");
	return tip;
}

std::vector<Tip> LoadTips(const std::string &folder)
{
	std::vector<fs::path> files;
	std::error_code error;
	for (const auto &file : fs::directory_iterator(folder, error))
		if (file.path().extension() == ".txt") files.push_back(file.path());
	std::ranges::sort(files);

	std::vector<Tip> tips;
	for (const fs::path &file : files)
	{
		std::ifstream in(file, std::ios::binary);
		const std::string content{std::istreambuf_iterator<char>(in), {}};
		auto tip = ParseTip(content);
		if (tip)
			tips.push_back(std::move(*tip));
		else
			fprintf(stderr, "%s: %s\n", file.string().c_str(), tip.error().c_str());
	}
	return tips;
}

std::vector<const Tip *> TipsFor(const MacFileEntry &entry)
{
	static const std::vector<Tip> s_tips = LoadTips(DataPath("tips"));
	std::vector<const Tip *> found;
	for (const Tip &tip : s_tips)
		if (tip.appliesTo(entry)) found.push_back(&tip);
	return found;
}
