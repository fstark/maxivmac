/*
	mac_file.cpp

	.mac file parser, directory scanner, and validator.
	The format is described in docs/features/MODEL.md.
*/

#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/emulation_config.h"
#include "core/memory_size.h"
#include "core/model_defs.h"
#include "core/md5.h"
#include "core/speed.h"
#include "util/exe_path.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>


namespace fs = std::filesystem;

std::string ResolveMacPath(std::string_view dataDir, std::string_view raw, std::string_view folder)
{
	if (!raw.empty() && raw[0] == '@')
		return std::string(dataDir) + "/" + std::string(raw.substr(1));
	if (raw.empty() || folder.empty() || !fs::path(raw).is_relative()) return std::string(raw);
	const fs::path path = fs::path(folder) / fs::path(raw);
	std::error_code ec;
	if (!fs::exists(path, ec) && IsTemplate(folder))
		if (const std::string shared = SharedByTemplates(raw); !shared.empty()) return shared;
	return path.string();
}

/* In the order of screenDepth.  Of 16 bits per pixel, 15 are used, and 24 of 32. */
static constexpr std::array<uint32_t, 6> kColors = {2, 4, 16, 256, 1u << 15, 1u << 24};

uint32_t ColorsOfDepth(uint8_t screenDepth)
{
	return screenDepth < kColors.size() ? kColors[screenDepth] : kColors[0];
}

const char *ScsiTypeName(MacScsiDevice::Type type)
{
	switch (type)
	{
		case MacScsiDevice::Type::Disk: return "disk";
		case MacScsiDevice::Type::Cdrom: return "cdrom";
		case MacScsiDevice::Type::DaynaPort: return "daynaport";
	}
	return "";
}

bool HasScsi(MacModel model)
{
	switch (model)
	{
		case MacModel::Plus:
		case MacModel::SE:
		case MacModel::SEFDHD:
		case MacModel::Classic:
		case MacModel::PB100:
		case MacModel::II:
		case MacModel::IIFDHD:
		case MacModel::IIx:
		case MacModel::IIcx:
		case MacModel::SE30:
		case MacModel::LC: return true;
		default: return false;
	}
}

std::string ImageName(std::string_view image)
{
	return fs::path(image).filename().string();
}

static constexpr const char *kMachineJson = "machine.json";

/* A shell adds a slash when it completes the name of a folder */
static std::string_view WithoutSlash(std::string_view path)
{
	while (path.size() > 1 && (path.back() == '/' || path.back() == '\\'))
		path.remove_suffix(1);
	return path;
}

std::string MachineJsonPath(std::string_view macPath)
{
	const fs::path path(WithoutSlash(macPath));
	std::error_code ec;
	return (fs::is_directory(path, ec) ? path / kMachineJson : path).string();
}

namespace
{
using Json = nlohmann::json;

struct MacFileError
{
	std::string text;
};

/* The fields of one object of the file.  Those that nobody asked for are unknown. */
class Fields
{
public:
	Fields(const Json &object, std::string where) : object_(object), where_(std::move(where))
	{
		if (!object.is_object()) throw MacFileError{prefix() + "must be between { and }"};
	}

	const Json *find(const char *key)
	{
		known_.insert(key);
		const auto it = object_.find(key);
		return it == object_.end() ? nullptr : &*it;
	}
	std::optional<std::string> text(const char *key)
	{
		const Json *v = find(key);
		if (!v) return {};
		if (!v->is_string()) fail(key, "must be a text, between quotes");
		return v->get<std::string>();
	}
	std::optional<bool> boolean(const char *key)
	{
		const Json *v = find(key);
		if (!v) return {};
		if (!v->is_boolean()) fail(key, "must be true or false");
		return v->get<bool>();
	}
	std::optional<uint32_t> number(const char *key, uint32_t highest)
	{
		const Json *v = find(key);
		if (!v) return {};
		if (!v->is_number_unsigned() || *v == 0 || *v > highest)
			fail(key, "must be a whole number, from 1 to " + std::to_string(highest));
		return v->get<uint32_t>();
	}
	const Json &list(const char *key)
	{
		static const Json kEmpty = Json::array();
		const Json *v = find(key);
		if (!v) return kEmpty;
		if (!v->is_array()) fail(key, "must be a list, between [ and ]");
		return *v;
	}

	[[noreturn]] void fail(const std::string &key, const std::string &problem) const
	{
		throw MacFileError{pathOf(key) + ": " + problem};
	}
	[[noreturn]] void failHere(const std::string &problem) const { throw MacFileError{prefix() + problem}; }
	std::string pathOf(const std::string &key) const
	{
		return where_.empty() ? key : where_ + "." + key;
	}
	void noteUnknown(std::vector<std::string> &out) const
	{
		for (const auto &item : object_.items())
			if (!known_.contains(item.key())) out.push_back(pathOf(item.key()));
	}

private:
	std::string prefix() const { return where_.empty() ? "the file " : where_ + ": "; }

	const Json &object_;
	std::string where_; // "screen", or empty for the whole file
	std::set<std::string> known_;
};

void ReadColors(Fields &fields, MacFileEntry &out)
{
	const auto colors = fields.number("colors", 1u << 24);
	if (!colors) return;
	const auto it = std::ranges::find(kColors, *colors);
	if (it == kColors.end()) fields.fail("colors", "must be 2, 4, 16, 256, 32768 or 16777216");
	out.screenDepth = static_cast<uint8_t>(it - kColors.begin());
}

/* A monitor, or a screen that is built in */
void ReadSize(Fields &screen, MacFileEntry &out)
{
	const auto width = screen.number("width", UINT16_MAX);
	const auto height = screen.number("height", UINT16_MAX);
	out.multipleScan = screen.boolean("multipleScan").value_or(false);
	const bool isSizeOptional = out.multipleScan && !width && !height;
	if (!isSizeOptional && (!width || !height)) screen.failHere("needs a width and a height");
	out.screenW = static_cast<uint16_t>(width.value_or(0));
	out.screenH = static_cast<uint16_t>(height.value_or(0));
}

/* Files from before "gray" could only mean Apple's Portrait Display by this size */
void ReadGray(Fields &monitor, MacFileEntry &out)
{
	const bool isPortrait = out.screenW == 640 && out.screenH == 870 && !out.multipleScan;
	out.isMonitorGray = monitor.boolean("gray").value_or(isPortrait);
	if (out.isMonitorGray && out.multipleScan) monitor.fail("gray", "must be false with multipleScan");
}

void ReadScreen(const Json &json, MacFileEntry &out)
{
	Fields screen(json, "screen");
	ReadSize(screen, out);
	if (!VideoMemorySizes(out.model).empty()) ReadGray(screen, out);
	ReadColors(screen, out);
	screen.noteUnknown(out.unknownFields);
}

/* What each monitor is plugged into, with its monitor.  Only one, for now. */
void ReadVideo(const Json &list, MacFileEntry &out)
{
	if (VideoMemorySizes(out.model).empty())
		throw MacFileError{"video: this Mac has its own screen: use \"screen\""};
	if (list.size() != 1) throw MacFileError{"video: must have one item, as maxivmac has only one monitor"};
	Fields video(list[0], "video[0]");
	if (const auto memory = video.text("memory"))
	{
		const std::optional<uint32_t> kilobytes = ParseMemorySize(*memory);
		if (!kilobytes) video.fail("memory", "'" + *memory + "' is not a memory size, such as \"512K\" or \"1M\"");
		out.videoMemoryKB = *kilobytes;
	}
	ReadColors(video, out);
	if (const Json *json = video.find("monitor"))
	{
		Fields monitor(*json, "video[0].monitor");
		ReadSize(monitor, out);
		ReadGray(monitor, out);
		monitor.noteUnknown(out.unknownFields);
	}
	video.noteUnknown(out.unknownFields);
}

/* The image of a drive or of a SCSI device */
std::string ReadImage(Fields &device, bool isNeeded)
{
	const auto image = device.text("image");
	if (isNeeded && (!image || image->empty())) device.fail("image", "is missing");
	return image.value_or("");
}

std::vector<MacDrive> ReadDrives(const Json &list, const std::string &where, MacFileEntry &out)
{
	std::vector<MacDrive> drives;
	for (size_t i = 0; i < list.size(); i++)
	{
		Fields drive(list[i], where + "[" + std::to_string(i) + "]");
		const std::string image = ReadImage(drive, true);
		drives.push_back({image, drive.boolean("keepChanges").value_or(true)});
		drive.noteUnknown(out.unknownFields);
	}
	return drives;
}

void ReadScsi(const Json &json, MacFileEntry &out)
{
	if (!json.is_object()) throw MacFileError{"scsi: must be between { and }"};
	for (const auto &[id, value] : json.items())
	{
		const std::string where = "scsi." + id;
		if (id.size() != 1 || id[0] < '0' || id[0] > '6')
			throw MacFileError{where + ": a SCSI ID is \"0\" to \"6\", as 7 is the Mac"};
		Fields fields(value, where);
		const auto name = fields.text("type");
		if (!name) fields.fail("type", "is missing");
		using enum MacScsiDevice::Type;
		MacScsiDevice device;
		const std::array types = {Disk, Cdrom, DaynaPort};
		const auto type = std::ranges::find(types, *name, ScsiTypeName);
		if (type == types.end()) fields.fail("type", "must be \"disk\", \"cdrom\" or \"daynaport\"");
		device.type = *type;
		if (device.type != DaynaPort) device.image = ReadImage(fields, device.type == Disk);
		if (device.type == Disk) device.keepChanges = fields.boolean("keepChanges").value_or(true);
		fields.noteUnknown(out.unknownFields);
		out.scsi[id[0] - '0'] = device;
	}
}

PortForward ReadForwardedPort(Fields &port)
{
	const Json *host = port.find("host");
	const bool isNumber = host && host->is_number_unsigned();
	if (!host || (!isNumber && !host->is_string()))
		port.fail("host", "must be a port, such as 8080, or \"0.0.0.0:8080\"");
	const auto guest = port.text("guest");
	if (!guest) port.fail("guest", "is missing: the address and the port in the Mac, such as \"10.0.2.15:80\"");
	const std::string from =
		isNumber ? std::to_string(host->get<uint64_t>()) : host->get<std::string>();
	const auto forward =
		ParsePortForward(port.text("protocol").value_or("tcp") + ":" + from + ":" + *guest);
	if (!forward)
		port.fail("host", "needs a port, a guest such as \"10.0.2.15:80\", and \"tcp\" or \"udp\" "
						  "if there is a protocol");
	return *forward;
}

void ReadNetwork(const Json &json, MacFileEntry &out)
{
	Fields network(json, "network");
	out.ethernet = network.boolean("ethernet").value_or(false);
	const Json &ports = network.list("forwardedPorts");
	for (size_t i = 0; i < ports.size(); i++)
	{
		Fields port(ports[i], "network.forwardedPorts[" + std::to_string(i) + "]");
		out.forwardedPorts.push_back(ReadForwardedPort(port));
		port.noteUnknown(out.unknownFields);
	}
	network.noteUnknown(out.unknownFields);
}

void ReadMachine(const Json &json, MacFileEntry &out)
{
	Fields file(json, "");
	if (file.number("format", UINT32_MAX).value_or(1) != 1)
		file.fail("format", "this file is for a newer maxivmac");

	if (const auto name = file.text("name"); name && !name->empty()) out.name = *name;
	out.description = file.text("description").value_or("");
	file.text("notes"); // for people

	const auto model = file.text("model");
	if (!model) file.fail("model", "is missing");
	if (!ParseModelName(*model, out.model)) file.fail("model", "unknown model '" + *model + "'");

	std::string problem;
	if (const auto memory = file.text("memory"))
	{
		const std::optional<uint32_t> kilobytes = ParseMemorySize(*memory);
		if (!kilobytes) file.fail("memory", "'" + *memory + "' is not a memory size from \"128K\", such as \"4M\"");
		out.memoryKB = *kilobytes;
	}
	const Json *screen = file.find("screen");
	const bool hasVideo = file.find("video") != nullptr;
	if (screen && hasVideo) file.fail("screen", "is also in \"video\": remove one of them");
	if (screen) ReadScreen(*screen, out);
	if (hasVideo) ReadVideo(file.list("video"), out);
	out.drives = ReadDrives(file.list("drives"), "drives", out);
	out.box = ReadDrives(file.list("box"), "box", out);
	out.insertsAskedDisk = file.boolean("insertAskedDisk").value_or(true);
	out.driveCount = file.number("driveCount", kMostDrives).value_or(0);
	if (const Json *scsi = file.find("scsi")) ReadScsi(*scsi, out);
	if (const Json *network = file.find("network")) ReadNetwork(*network, out);
	for (const Json &folder : file.list("sharedFolders"))
	{
		if (!folder.is_string()) file.fail("sharedFolders", "must be a list of paths");
		out.sharedDirs.push_back(folder.get<std::string>());
	}
	out.serialA = file.text("modemPort").value_or("");

	if (const auto name = file.text("case"))
	{
		out.caseId = ParseCaseName(*name);
		if (!out.caseId) file.fail("case", "unknown case '" + *name + "'");
	}
	if (const auto speed = file.text("speed"))
	{
		out.speed = ParseSpeed(*speed, out.filePath + ": speed");
		if (!out.speed) file.fail("speed", SpeedProblem(*speed));
	}
	if (const auto key = file.text("overlayKey"))
	{
		out.overlayKey = ParseOverlayKey(*key);
		if (!out.overlayKey) file.fail("overlayKey", "unknown overlay key '" + *key + "'");
	}
	file.noteUnknown(out.unknownFields);
}
} // namespace

bool ParseMacFileFromString(std::string_view content, std::string_view path, MacFileEntry &out,
							std::string &errorOut)
{
	out = MacFileEntry{};
	errorOut.clear();
	out.filePath = std::string(path);
	out.name = fs::path(out.filePath).stem().string();

	const std::string where = out.filePath + ": ";
	try
	{
		ReadMachine(Json::parse(content), out);
		return true;
	}
	catch (const MacFileError &e)
	{
		errorOut = where + e.text;
	}
	catch (const Json::exception &e)
	{
		// "[json.exception.parse_error.101] parse error at line 3, column 1: ..."
		const std::string text = e.what();
		const size_t id = text.find("] ");
		errorOut = where + "not a JSON file: " + (id == std::string::npos ? text : text.substr(id + 2));
	}
	return false;
}

bool IsMachinePath(std::string_view path)
{
	while (path.size() > 1 && path.ends_with('/'))
		path.remove_suffix(1);
	return fs::path(path).extension() == ".mac";
}

bool ParseMacFile(std::string_view path, MacFileEntry &out, std::string &errorOut)
{
	const std::string macPath(WithoutSlash(path));
	const std::string jsonPath = MachineJsonPath(macPath);
	const bool isFolder = jsonPath != macPath;
	std::ifstream f(jsonPath);
	std::ostringstream ss;
	if (f.is_open()) ss << f.rdbuf();
	const std::string content = ss.str();
	const bool isParsed = f.is_open() && ParseMacFileFromString(content, macPath, out, errorOut);
	if (!f.is_open())
	{
		out = MacFileEntry{};
		out.filePath = macPath;
		errorOut = jsonPath + ": cannot open file";
	}
	if (isFolder)
	{
		/* Renaming the folder renames the machine */
		const std::string name = fs::path(macPath).stem().string();
		if (isParsed && out.name != name) out.unknownFields.push_back("name");
		out.name = name;
		out.folder = macPath;
	}
	if (!isParsed) return false;
	for (const std::string &field : out.unknownFields)
		fprintf(stderr, "Warning: %s: '%s' is unknown, so it is ignored\n", macPath.c_str(),
				field.c_str());
	out.rawContent = content;
	return true;
}

std::vector<MacFileEntry> ScanMacDirectory(std::string_view dirPath)
{
	std::vector<MacFileEntry> entries;
	std::error_code ec;

	for (const auto &dirEntry : fs::directory_iterator(std::string(dirPath), ec))
	{
		const fs::path &path = dirEntry.path();
		/* macOS puts "._" files beside those of a disk that isn't its own */
		if (path.extension() != ".mac" || path.filename().string().starts_with('.')) continue;

		MacFileEntry entry;
		std::string err;
		if (!ParseMacFile(path.string(), entry, err))
		{
			fprintf(stderr, "%s\n", err.c_str());
			/* Keep the entry so the Launcher can show it, with the reason */
			entry.validationError = err;
			if (entry.name.empty()) entry.name = path.stem().string();
		}
		entries.push_back(std::move(entry));
	}

	// Sort by name for deterministic order
	std::ranges::sort(entries, {}, &MacFileEntry::name);
	return entries;
}

// Convert 16 raw MD5 bytes to a 32-char hex string
static std::string md5ToHex(const uint8_t digest[16])
{
	char buf[33];
	for (int i = 0; i < 16; i++)
		snprintf(buf + i * 2, 3, "%02x", digest[i]);
	buf[32] = '\0';
	return buf;
}

std::string TwiceProblem(const MacFileEntry &entry, std::string_view dataDir)
{
	struct Use
	{
		std::string path;
		bool isWritten;
	};
	std::vector<Use> uses;
	const auto add = [&](const std::string &image, bool isWritten)
	{
		if (!image.empty()) uses.push_back({ResolveMacPath(dataDir, image, entry.folder), isWritten});
	};
	for (const MacDrive &drive : entry.drives)
		add(drive.image, drive.keepChanges);
	for (const MacDrive &disk : entry.box)
		add(disk.image, disk.keepChanges);
	for (const auto &device : entry.scsi)
		if (device) add(device->image, device->type == MacScsiDevice::Type::Disk && device->keepChanges);
	std::error_code ec;
	for (size_t i = 0; i < uses.size(); i++)
		for (size_t j = i + 1; j < uses.size(); j++)
			if ((uses[i].isWritten || uses[j].isWritten) && fs::equivalent(uses[i].path, uses[j].path, ec))
				return '"' + fs::path(uses[i].path).filename().string() +
					   "\" is in this Mac twice, so its changes can't be kept. Turn that off for both.";
	return {};
}

void ValidateMacEntry(MacFileEntry &entry, std::string_view dataDir)
{
	/* If the parser already flagged an error (e.g. unknown model),
	   keep it — there's nothing useful to validate. */
	if (!entry.validationError.empty()) return;

	entry.romAvailable = false;
	entry.allDisksAvailable = true;

	// Look up model's ROM info
	const ModelDef *def = ModelDefFor(entry.model);
	if (!def)
	{
		entry.validationError = "unknown model";
		return;
	}

	// Resolve ROM path
	std::string romPath = std::string(dataDir) + "/roms/" + std::string(def->rom.filename);
	std::error_code ec; // without it, exists() throws: name too long, folder not readable
	if (!fs::exists(romPath, ec))
	{
		entry.validationError = "ROM missing: " + std::string(def->rom.filename);
		return;
	}
	entry.romPath = romPath;

	// Check ROM MD5 if specified
	if (!def->rom.md5.empty())
	{
		uint8_t digest[16];
		if (!md5_file(romPath.c_str(), digest))
		{
			entry.validationError = "ROM file unreadable";
			return;
		}
		std::string hexDigest = md5ToHex(digest);
		if (hexDigest != def->rom.md5)
		{
			entry.validationError = "ROM checksum mismatch";
			return;
		}
	}
	entry.romAvailable = true;

	// Check the screen
	if (const std::string problem = ScreenProblem(entry.model, entry.screenW, entry.screenH, entry.videoMemoryKB);
		!problem.empty())
	{
		entry.screenPossible = false;
		entry.validationError = problem;
		return;
	}

	const bool hasDevices = std::ranges::any_of(entry.scsi, [](const auto &d) { return d.has_value(); });
	if (hasDevices && !HasScsi(entry.model))
	{
		entry.validationError = "this Mac has no SCSI";
		return;
	}

	// Check disks
	std::vector<std::string> images;
	for (const MacDrive &drive : entry.drives)
		images.push_back(drive.image);
	for (const MacDrive &disk : entry.box)
		images.push_back(disk.image);
	for (const auto &device : entry.scsi)
		if (device && !device->image.empty()) images.push_back(device->image);
	for (const std::string &image : images)
	{
		if (fs::exists(ResolveMacPath(dataDir, image, entry.folder), ec)) continue;
		entry.allDisksAvailable = false;
		entry.validationError = "disk missing: " + image;
		return;
	}
	entry.validationError = TwiceProblem(entry, dataDir);
}

/* ── Data directory ─────────────────────────────────── */

static std::string s_dataDirOverride;
static bool s_dataDirResolved = false;
static std::string s_dataDir;

// A data directory is recognized by its trap definitions, so that an
// unrelated "data" folder in the current directory isn't picked up.
static bool IsDataDir(const fs::path &p)
{
	std::error_code ec;
	return fs::is_regular_file(p / "debug" / "traps.def", ec);
}

static std::string Absolute(const fs::path &p)
{
	std::error_code ec;
	fs::path c = fs::canonical(p, ec);
	return (ec ? fs::absolute(p, ec) : c).string();
}

std::vector<std::string> DataDirCandidates(std::string_view appParent)
{
	std::vector<std::string> out;
	if (!s_dataDirOverride.empty()) out.push_back(s_dataDirOverride);
	if (!appParent.empty()) out.push_back(std::string(appParent) + "/data");

	std::string exeDir = ExecutableDir();
	if (!exeDir.empty())
	{
		fs::path e(exeDir);
		out.push_back((e / "data").string());						 // zip: data/ next to the binary
		out.push_back((e / ".." / "Resources" / "data").string());	 // macOS .app bundle
		out.push_back((e / ".." / "share" / "maxivmac" / "data").string()); // Unix install
		out.push_back((e / ".." / ".." / "data").string());			 // dev build: bld/<preset>/
	}
	out.push_back("data"); // current directory
	return out;
}

std::string ResolveDataDir(std::string_view appParent)
{
	// An explicit --datadir is used as given, so a wrong one fails loudly
	if (!s_dataDirOverride.empty())
		return IsDataDir(s_dataDirOverride) ? Absolute(s_dataDirOverride) : std::string{};

	for (auto &c : DataDirCandidates(appParent))
		if (IsDataDir(c)) return Absolute(c);
	return {};
}

void SetDataDirOverride(std::string dir)
{
	s_dataDirOverride = std::move(dir);
	s_dataDirResolved = false;
}

const std::string &DataDir()
{
	if (!s_dataDirResolved)
	{
		s_dataDir = ResolveDataDir("");
		s_dataDirResolved = true;
	}
	return s_dataDir;
}

std::string DataPath(std::string_view rel)
{
	const std::string &dir = DataDir();
	// Not found: keep the old CWD-relative path so errors name something sensible
	return (dir.empty() ? std::string("data") : dir) + "/" + std::string(rel);
}

/* ── Where machines are ─────────────────────────────── */

static std::string s_userDirOverride;

bool DataDirIsInstalled(std::string_view dataDir)
{
	if (dataDir.empty()) return false;
	std::error_code ec;
	return fs::is_regular_file(fs::path(std::string(dataDir)) / ".installed", ec);
}

void SetUserDataDirOverride(std::string dir)
{
	s_userDirOverride = std::move(dir);
}

std::string UserDataDir()
{
	if (!s_userDirOverride.empty()) return s_userDirOverride;
#if defined(_WIN32)
	const char *appData = std::getenv("APPDATA");
	return appData ? std::string(appData) + "\\maxivmac" : std::string{};
#else
	const char *home = std::getenv("HOME");
#if defined(__APPLE__)
	return home ? std::string(home) + "/Library/Application Support/maxivmac" : std::string{};
#else
	const char *xdg = std::getenv("XDG_DATA_HOME");
	if (xdg && xdg[0]) return std::string(xdg) + "/maxivmac";
	return home ? std::string(home) + "/.local/share/maxivmac" : std::string{};
#endif
#endif
}

std::string MachinesDir()
{
	const std::string user = UserDataDir();
	return user.empty() ? user : (fs::path(user) / "macs").string();
}

std::string TemplatesDir()
{
	const std::string inData = DataPath("templates");
	std::error_code ec;
	if (fs::is_directory(inData, ec)) return inData;
	/* The build puts the disks of extras/ into copies of dist/templates */
	const fs::path built = fs::path(ExecutableDir()) / "templates";
	return fs::is_directory(built, ec) ? built.string() : inData;
}

static bool IsInside(const fs::path &folder, const fs::path &path)
{
	return std::ranges::mismatch(folder, path).in1 == folder.end();
}

bool IsTemplate(std::string_view macPath)
{
	std::error_code ec;
	return IsInside(fs::weakly_canonical(TemplatesDir(), ec),
					fs::weakly_canonical(fs::path(WithoutSlash(macPath)), ec));
}

std::string SharedByTemplates(std::string_view path)
{
	const fs::path shared = fs::path(TemplatesDir()) / fs::path(path);
	std::error_code ec;
	return fs::is_regular_file(shared, ec) ? shared.string() : std::string{};
}

bool IsShippedDisk(const std::string &path)
{
	std::error_code ec;
	/* In a development build, the disk of a template is a link to one that isn't there */
	const fs::path given(path);
	const fs::path place = fs::weakly_canonical(given.parent_path(), ec) / given.filename();
	if (IsInside(fs::weakly_canonical(TemplatesDir(), ec), place)) return true;
	return DataDirIsInstalled(DataDir()) && IsInside(fs::weakly_canonical(DataDir(), ec),
													 fs::weakly_canonical(given, ec));
}

std::string ToolDiskPath()
{
	return DataPath("system/tools.hfs");
}

bool IsToolDisk(const std::string &path)
{
	std::error_code ec;
	return fs::equivalent(path, ToolDiskPath(), ec);
}
