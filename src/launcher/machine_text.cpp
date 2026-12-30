/*
	machine_text.cpp
*/

#include "launcher/machine_text.h"
#include "core/model_defs.h"
#include "storage/atomic_file.h"
#include "storage/disk_copy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

std::string_view ModelTitle(MacModel model)
{
	switch (model)
	{
		case MacModel::Mac128K: return "Macintosh 128K";
		case MacModel::Mac512K: return "Macintosh 512K";
		case MacModel::Mac512Ke: return "Macintosh 512Ke";
		case MacModel::Plus: return "Macintosh Plus";
		case MacModel::SE: return "Macintosh SE";
		case MacModel::SEFDHD: return "Macintosh SE FDHD";
		case MacModel::Classic: return "Macintosh Classic";
		case MacModel::PB100: return "PowerBook 100";
		case MacModel::II: return "Macintosh II";
		case MacModel::IIFDHD: return "Macintosh II FDHD";
		case MacModel::IIx: return "Macintosh IIx";
		case MacModel::IIcx: return "Macintosh IIcx";
		case MacModel::SE30: return "Macintosh SE/30";
		case MacModel::LC: return "Macintosh LC";
	}
	return "Macintosh";
}

uint32_t MemoryKB(const MacFileEntry &entry)
{
	if (entry.memoryKB) return entry.memoryKB;
	const ModelDef *def = ModelDefFor(entry.model);
	return (def->ramASize + def->ramBSize) / 1024;
}

std::string MemoryText(uint32_t kilobytes)
{
	if (kilobytes < 1024) return std::format("{} KB", kilobytes);
	return std::format("{:g} MB", static_cast<double>(kilobytes) / 1024);
}

ScreenSize ScreenOf(const MacFileEntry &entry)
{
	const ScreenDef &original = ModelDefFor(entry.model)->screen;
	const uint8_t depth = entry.screenDepth.value_or(original.depth);
	if (entry.screenW && entry.screenH) return {entry.screenW, entry.screenH, depth};
	return {original.width, original.height, depth};
}

bool HasMonitor(MacModel model)
{
	return ModelDefFor(model)->screen.depth > 0;
}

/* In the words of the Monitors control panel */
static std::string ColorsText(int depth)
{
	if (depth == 5) return "millions of colors";
	if (depth == 4) return "thousands of colors";
	return std::format("{} colors", 1 << (1 << depth));
}

/* With the memory of its video card, or for the LC, of its video chip */
static int DeepestDepthOf(const MacFileEntry &entry, const ScreenSize &screen)
{
	const bool isLC = entry.model == MacModel::LC;
	const uint32_t memory = isLC ? ModelDefFor(entry.model)->vidMemSize : kMaxCardMemory;
	return std::min(DeepestDepth(screen.width, screen.height, memory), isLC ? 4 : 5);
}

std::string ScreenText(const MacFileEntry &entry)
{
	const ScreenSize screen = ScreenOf(entry);
	const bool isMultipleScan = entry.multipleScan && HasMonitor(entry.model);
	const std::string size = isMultipleScan ? "Multiple Scan" : std::format("{} × {}", screen.width, screen.height);
	/* Which colors it shows is up to the Mac: they are chosen there, in Monitors */
	if (!HasMonitor(entry.model)) return size + ", black and white";
	const int depth = isMultipleScan ? 5 : DeepestDepthOf(entry, screen); // its smaller sizes have them all
	return size + ", up to " + ColorsText(depth);
}

/* ── Capacity ─────────────────────────────────────────── */

std::string CapacityText(uint64_t bytes)
{
	const double kilobytes = static_cast<double>(bytes) / 1024;
	if (kilobytes < 1000) return std::format("{:.0f} KB", kilobytes);
	const double megabytes = kilobytes / 1024;
	/* A floppy of 1440 KB has always been called 1.4 MB */
	if (megabytes < 10) return std::format("{:g} MB", std::floor(megabytes * 10 + 0.05) / 10);
	if (megabytes < 1000) return std::format("{:.0f} MB", megabytes);
	return std::format("{:g} GB", std::round(megabytes / 1024 * 10) / 10);
}

/* The disk only: a Disk Copy image also has a header, and the tags of the sectors */
static uint64_t DiskSize(const fs::path &path, uint64_t fileSize)
{
	if (fileSize % 512 == 0) return fileSize; // no header: this is asked for each frame
	std::array<uint8_t, storage::DiskCopyImage::kDataOffset> start{};
	std::ifstream in(path, std::ios::binary);
	if (!in.read(reinterpret_cast<char *>(start.data()), start.size())) return fileSize;
	const auto image = storage::FindDiskCopyImage(start, fileSize);
	return image ? image->dataSize : fileSize;
}

std::string CapacityOf(const MacFileEntry &entry, const std::string &image)
{
	std::error_code ec;
	const fs::path path = ResolveMacPath(DataDir(), image, entry.folder);
	const uintmax_t size = fs::file_size(path, ec);
	return ec ? std::string{} : CapacityText(DiskSize(path, size));
}

std::string ShortPath(const std::string &path, const std::string &userFolder)
{
	std::string folder = userFolder;
	while (folder.size() > 1 && (folder.ends_with('/') || folder.ends_with('\\')))
		folder.pop_back();
	if (folder.size() < 2 || !path.starts_with(folder)) return path;
	const std::string rest = path.substr(folder.size());
	return rest.empty() || rest[0] == '/' || rest[0] == '\\' ? "~" + rest : path;
}

/* ── Last used ────────────────────────────────────────── */

/* { "/path/of/My Mac.mac": 1798500000 } */
static fs::path LastUsedPath()
{
	return fs::path(UserDataDir()) / "last-used.json";
}

static nlohmann::json ReadLastUsed()
{
	std::ifstream in(LastUsedPath());
	const auto json = nlohmann::json::parse(in, nullptr, false);
	return json.is_object() ? json : nlohmann::json::object();
}

static void WriteLastUsed(const nlohmann::json &json)
{
	std::error_code ec;
	fs::create_directories(UserDataDir(), ec);
	(void)storage::ReplaceFile(LastUsedPath(), json.dump(1) + "\n"); // only a convenience
}

static std::string KeyOf(const std::string &macPath)
{
	std::error_code ec;
	const fs::path path = fs::weakly_canonical(macPath, ec);
	return ec ? macPath : path.string();
}

std::optional<std::time_t> LastUsed(const std::string &macPath)
{
	const auto all = ReadLastUsed();
	const auto it = all.find(KeyOf(macPath));
	if (it == all.end() || !it->is_number_integer()) return {};
	return it->get<std::time_t>();
}

void NoteUsed(const std::string &macPath)
{
	auto all = ReadLastUsed();
	all[KeyOf(macPath)] = std::time(nullptr);
	WriteLastUsed(all);
}

void MoveLastUsed(const std::string &from, const std::string &to)
{
	auto all = ReadLastUsed();
	const auto it = all.find(KeyOf(from));
	if (it == all.end()) return;
	const auto when = *it;
	all.erase(it);
	all[KeyOf(to)] = when;
	WriteLastUsed(all);
}

static std::tm LocalTime(std::time_t time)
{
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &time);
#else
	localtime_r(&time, &local);
#endif
	return local;
}

std::string LastUsedText(std::time_t used, std::time_t now)
{
	static constexpr const char *kMonths[] = {
		"January", "February", "March", "April", "May", "June",
		"July", "August", "September", "October", "November", "December"};
	const std::tm day = LocalTime(used);
	std::tm midnight = LocalTime(now);
	midnight.tm_hour = midnight.tm_min = midnight.tm_sec = 0;
	midnight.tm_isdst = -1;
	std::tm before = midnight;
	before.tm_mday--;
	if (used >= std::mktime(&midnight)) return "Last used today";
	if (used >= std::mktime(&before)) return "Last used yesterday";
	const std::string date = std::format("Last used on {} {}", kMonths[day.tm_mon], day.tm_mday);
	return day.tm_year == midnight.tm_year ? date : date + std::format(", {}", day.tm_year + 1900);
}
