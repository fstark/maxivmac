/*
	mac_file.cpp

	.mac file parser, directory scanner, and validator.
	The format is described in docs/features/MODEL.md.
*/

#include "config/mac_file.h"
#include "core/config_loader.h"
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

#ifdef __APPLE__
#include <sys/clonefile.h>
#endif

namespace fs = std::filesystem;

std::string ResolveMacPath(std::string_view dataDir, std::string_view raw)
{
	if (!raw.empty() && raw[0] == '@')
		return std::string(dataDir) + "/" + std::string(raw.substr(1));
	return std::string(raw);
}

// Parse RAM size: "4M", "8M" etc. Returns MB or 0 on error.
static uint32_t parseRamSpec(std::string_view val, std::string &errorOut)
{
	const char suffix = val.empty() ? '\0' : val.back();
	const bool hasMB = suffix == 'M' || suffix == 'm';
	const bool hasKB = suffix == 'K' || suffix == 'k';
	uint32_t n = 0;
	const char *end = val.data() + val.size() - (val.empty() ? 0 : 1);
	const auto [last, ec] = std::from_chars(val.data(), end, n);
	if ((!hasMB && !hasKB) || ec != std::errc{} || last != end || n == 0)
	{
		errorOut = "'" + std::string(val) + "' is not a memory size, such as \"4M\"";
		return 0;
	}
	if (hasMB) return n;
	if (n % 1024 != 0)
	{
		errorOut = "sizes with a part of a megabyte aren't supported";
		return 0;
	}
	return n / 1024;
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

void ReadScreen(const Json &json, MacFileEntry &out)
{
	Fields screen(json, "screen");
	const auto width = screen.number("width", UINT16_MAX);
	const auto height = screen.number("height", UINT16_MAX);
	const auto colors = screen.number("colors", 1u << 24);
	if (!width || !height || !colors)
		throw MacFileError{"screen: needs a width, a height and a number of colors"};
	out.screenW = static_cast<uint16_t>(*width);
	out.screenH = static_cast<uint16_t>(*height);

	// In the order of screenDepth.  Of 16 bits per pixel, 15 are used, and 24 of 32.
	static constexpr std::array<uint32_t, 6> kColors = {2, 4, 16, 256, 1u << 15, 1u << 24};
	const auto it = std::ranges::find(kColors, *colors);
	if (it == kColors.end()) screen.fail("colors", "must be 2, 4, 16, 256, 32768 or 16777216");
	out.screenDepth = static_cast<uint8_t>(it - kColors.begin());
	screen.noteUnknown(out.unknownFields);
}

void ReadDrives(const Json &list, MacFileEntry &out)
{
	for (size_t i = 0; i < list.size(); i++)
	{
		Fields drive(list[i], "drives[" + std::to_string(i) + "]");
		const auto image = drive.text("image");
		if (!image || image->empty()) drive.fail("image", "is missing");
		// Ignoring it would write to an image that must not change
		if (!drive.boolean("keepChanges").value_or(true))
			drive.fail("keepChanges", "can't be false yet: use --discard-disks");
		out.disks.push_back(*image);
		drive.noteUnknown(out.unknownFields);
	}
}

void ReadMachine(const Json &json, MacFileEntry &out)
{
	Fields file(json, "");
	if (file.number("format", UINT32_MAX).value_or(1) != 1)
		file.fail("format", "this file is for a newer maxivmac");

	if (const auto name = file.text("name"); name && !name->empty()) out.name = *name;
	out.description = file.text("description").value_or("");
	file.text("notes"); // for people
	out.active = file.boolean("active").value_or(true);
	if (const auto page = file.text("page"))
	{
		if (page->empty()) file.fail("page", "must not be empty");
		out.page = *page;
	}

	const auto model = file.text("model");
	if (!model) file.fail("model", "is missing");
	if (!ParseModelName(*model, out.model)) file.fail("model", "unknown model '" + *model + "'");

	std::string problem;
	if (const auto memory = file.text("memory"))
	{
		out.ramOverrideMB = parseRamSpec(*memory, problem);
		if (!problem.empty()) file.fail("memory", problem);
	}
	if (const Json *screen = file.find("screen")) ReadScreen(*screen, out);
	ReadDrives(file.list("drives"), out);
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
	out.page = "main";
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

bool ParseMacFile(std::string_view path, MacFileEntry &out, std::string &errorOut)
{
	std::string pathStr(path);
	std::ifstream f(pathStr);
	if (!f.is_open())
	{
		errorOut = std::string(path) + ": cannot open file";
		return false;
	}

	std::ostringstream ss;
	ss << f.rdbuf();
	std::string content = ss.str();
	if (!ParseMacFileFromString(content, path, out, errorOut)) return false;
	for (const std::string &field : out.unknownFields)
		fprintf(stderr, "Warning: %s: '%s' is unknown, so it is ignored\n", pathStr.c_str(),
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
		if (!dirEntry.is_regular_file()) continue;
		if (dirEntry.path().extension() != ".mac") continue;

		MacFileEntry entry;
		std::string err;
		if (ParseMacFile(dirEntry.path().string(), entry, err))
		{
			entries.push_back(std::move(entry));
		}
		else
		{
			fprintf(stderr, "%s\n", err.c_str());
			/* Keep the entry so the Launcher can show it grayed out */
			entry.validationError = err;
			if (entry.name.empty()) entry.name = dirEntry.path().stem().string();
			entries.push_back(std::move(entry));
		}
	}

	// Sort by name for deterministic order
	std::sort(entries.begin(), entries.end(),
			  [](const MacFileEntry &a, const MacFileEntry &b) { return a.name < b.name; });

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
	if (const std::string problem = ScreenWidthProblem(entry.model, entry.screenW);
		!problem.empty())
	{
		entry.screenPossible = false;
		entry.validationError = problem;
		return;
	}

	// Check disks
	for (const auto &disk : entry.disks)
	{
		std::string diskPath = ResolveMacPath(dataDir, disk);
		if (!fs::exists(diskPath, ec))
		{
			entry.allDisksAvailable = false;
			entry.validationError = "disk missing: " + disk;
			return;
		}
	}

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

/* ── User disks (installed app) ─────────────────────── */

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

// Copy src to dst through a temporary name, so an interrupted copy never
// leaves a half disk behind.  Clones on APFS (instant, no space used).
static bool CopyDisk(const fs::path &src, const fs::path &dst, std::string &err)
{
	std::error_code ec;
	fs::create_directories(dst.parent_path(), ec);
	if (ec)
	{
		err = ec.message();
		return false;
	}
	fs::path tmp = dst;
	tmp += ".partial";
	fs::remove(tmp, ec);
#ifdef __APPLE__
	if (clonefile(src.c_str(), tmp.c_str(), 0) != 0)
#endif
	{
		fs::copy_file(src, tmp, fs::copy_options::overwrite_existing, ec);
		if (ec)
		{
			err = ec.message();
			fs::remove(tmp, ec);
			return false;
		}
	}
	fs::rename(tmp, dst, ec);
	if (ec)
	{
		err = ec.message();
		fs::remove(tmp, ec);
		return false;
	}
	return true;
}

bool IsShippedDisk(const std::string &path)
{
	if (!DataDirIsInstalled(DataDir())) return false;
	std::error_code ec;
	const fs::path data = fs::weakly_canonical(DataDir(), ec);
	const fs::path disk = fs::weakly_canonical(path, ec);
	return std::ranges::mismatch(data, disk).in1 == data.end();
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

std::string ResolveMacDisk(std::string_view dataDir, std::string_view raw)
{
	std::string shipped = ResolveMacPath(dataDir, raw);
	if (raw.empty() || raw[0] != '@' || !DataDirIsInstalled(dataDir)) return shipped;

	std::string userDir = UserDataDir();
	if (userDir.empty())
	{
		fprintf(stderr, "Warning: no user data directory; using %s in place\n", shipped.c_str());
		return shipped;
	}

	// "@disks/6.0.8.hfs" -> <user>/disks/6.0.8.hfs
	fs::path mine = fs::path(userDir) / fs::path(std::string(raw.substr(1))).relative_path();
	std::error_code ec;
	if (fs::exists(mine, ec)) return mine.string();

	if (!fs::exists(shipped, ec)) return shipped; // let the caller report it

	std::string err;
	if (!CopyDisk(shipped, mine, err))
	{
		fprintf(stderr, "Warning: cannot create %s (%s); using %s in place\n",
				mine.string().c_str(), err.c_str(), shipped.c_str());
		return shipped;
	}
	fprintf(stderr, "Created your copy of %s: %s\n", std::string(raw.substr(1)).c_str(),
			mine.string().c_str());
	return mine.string();
}
