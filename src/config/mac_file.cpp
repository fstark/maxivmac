/*
	mac_file.cpp

	.mac file parser, directory scanner, and validator.
*/

#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/model_defs.h"
#include "core/md5.h"
#include "util/exe_path.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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

// Trim leading and trailing whitespace
static std::string_view trim(std::string_view s)
{
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
		s.remove_prefix(1);
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
		s.remove_suffix(1);
	return s;
}

// Parse RAM size: "4M", "8M" etc. Returns MB or 0 on error.
static uint32_t parseRamSpec(std::string_view val, std::string &errorOut)
{
	if (val.empty())
	{
		errorOut = "empty RAM value";
		return 0;
	}

	// Strip trailing whitespace
	val = trim(val);

	char suffix = val.back();
	bool hasMB = (suffix == 'M' || suffix == 'm');
	bool hasKB = (suffix == 'K' || suffix == 'k');

	if (!hasMB && !hasKB)
	{
		errorOut = "RAM size must end with M or K";
		return 0;
	}

	std::string_view digits = val.substr(0, val.size() - 1);
	if (digits.empty())
	{
		errorOut = "RAM size has no numeric value";
		return 0;
	}

	unsigned long n = 0;
	for (char c : digits)
	{
		if (!std::isdigit(static_cast<unsigned char>(c)))
		{
			errorOut = "RAM size contains non-digit";
			return 0;
		}
		n = n * 10 + (c - '0');
	}

	if (hasMB) return static_cast<uint32_t>(n);

	// KB: v1.0 only supports MB granularity
	if (n % 1024 != 0)
	{
		errorOut = "sub-MB RAM sizes not supported (use whole MB)";
		return 0;
	}
	return static_cast<uint32_t>(n / 1024);
}

// Parse screen spec: "640x480x8" → W, H, depth (log2 bpp)
static bool parseScreenSpec(std::string_view val, uint16_t &w, uint16_t &h, uint8_t &depth,
							std::string &errorOut)
{
	unsigned int tw = 0, th = 0, td = 0;
	// manual parse since string_view doesn't work with sscanf easily
	std::string s(val);
	if (sscanf(s.c_str(), "%ux%ux%u", &tw, &th, &td) == 3)
	{
		if (td == 0 || (td & (td - 1)) != 0 || td > 32)
		{
			errorOut = "invalid bit depth: must be 1, 2, 4, 8, 16, or 32";
			return false;
		}
		w = static_cast<uint16_t>(tw);
		h = static_cast<uint16_t>(th);
		uint8_t d = 0;
		unsigned int bits = td;
		while (bits > 1)
		{
			bits >>= 1;
			d++;
		}
		depth = d;
		return true;
	}
	errorOut = "invalid screen spec (expected WxHxD)";
	return false;
}

// Parse speed spec: "1x", "2x", "4x", "8x", "16x", "32x", "max", or raw 0-5.
// Returns the g_speedValue shift count, or -1 on error.
static int parseSpeedSpec(std::string_view val, std::string &errorOut)
{
	struct
	{
		const char *label;
		int value;
	} presets[] = {
		{"1x", 0}, {"2x", 1}, {"4x", 2}, {"8x", 3}, {"16x", 4}, {"32x", 5}, {"max", -2},
	};
	std::string lower;
	for (char c : val)
		lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	for (const auto &p : presets)
		if (lower == p.label) return (p.value == -2) ? 255 : p.value;

	// Try raw integer
	if (!val.empty() && std::isdigit(static_cast<unsigned char>(val[0])))
	{
		int n = 0;
		for (char c : val)
		{
			if (!std::isdigit(static_cast<unsigned char>(c)))
			{
				n = -1;
				break;
			}
			n = n * 10 + (c - '0');
		}
		if (n >= 0 && n <= 5) return n;
	}

	errorOut = "invalid speed (expected 1x, 2x, 4x, 8x, 16x, 32x, or max)";
	return -1;
}

// Parse booleans: true/false, yes/no, on/off, or 1/0.
static bool parseBoolSpec(std::string_view val, bool &outValue, std::string &errorOut)
{
	std::string lower;
	for (char c : val)
		lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	if (lower == "true" || lower == "yes" || lower == "on" || lower == "1")
	{
		outValue = true;
		return true;
	}
	if (lower == "false" || lower == "no" || lower == "off" || lower == "0")
	{
		outValue = false;
		return true;
	}

	errorOut = "invalid boolean (expected true/false, yes/no, on/off, or 1/0)";
	return false;
}

bool ParseMacFileFromString(std::string_view content, std::string_view path, MacFileEntry &out,
							std::string &errorOut)
{
	out = MacFileEntry{};
	errorOut.clear();
	out.page = "main";
	out.filePath = std::string(path);

	std::string contentStr(content);
	std::istringstream stream(contentStr);
	std::string line;
	int lineNum = 0;
	bool hasName = false;
	bool hasModel = false;

	while (std::getline(stream, line))
	{
		lineNum++;

		// Strip comments
		auto hashPos = line.find('#');
		if (hashPos != std::string::npos) line.erase(hashPos);

		auto trimmed = trim(std::string_view(line));
		if (trimmed.empty()) continue;

		// Split on first '='
		auto eqPos = trimmed.find('=');
		if (eqPos == std::string_view::npos)
		{
			errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": line missing '='";
			return false;
		}

		auto key = trim(trimmed.substr(0, eqPos));
		auto val = trim(trimmed.substr(eqPos + 1));

		if (key == "name")
		{
			out.name = std::string(val);
			hasName = true;
		}
		else if (key == "description")
		{
			out.description = std::string(val);
		}
		else if (key == "active")
		{
			if (!parseBoolSpec(val, out.active, errorOut))
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": " + errorOut;
				return false;
			}
		}
		else if (key == "page")
		{
			out.page = std::string(val);
			if (out.page.empty())
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) +
						   ": page must not be empty";
				return false;
			}
		}
		else if (key == "model")
		{
			if (!ParseModelName(std::string(val), out.model))
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": unknown model '" +
						   std::string(val) + "'";
				return false;
			}
			hasModel = true;
		}
		else if (key == "disk")
		{
			out.disks.push_back(std::string(val));
		}
		else if (key == "shared")
		{
			out.sharedDirs.push_back(std::string(val));
		}
		else if (key == "serial-a")
		{
			out.serialA = std::string(val);
		}
		else if (key == "ram")
		{
			out.ramOverrideMB = parseRamSpec(val, errorOut);
			if (!errorOut.empty())
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": " + errorOut;
				return false;
			}
		}
		else if (key == "screen")
		{
			if (!parseScreenSpec(val, out.screenW, out.screenH, out.screenDepth, errorOut))
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": " + errorOut;
				return false;
			}
		}
		else if (key == "case")
		{
			out.caseId = ParseCaseName(val);
			if (!out.caseId)
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": unknown case '" +
						   std::string(val) + "'";
				return false;
			}
		}
		else if (key == "speed")
		{
			out.speed = parseSpeedSpec(val, errorOut);
			if (!errorOut.empty())
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": " + errorOut;
				return false;
			}
		}
		else if (key == "overlay-key")
		{
			out.overlayKey = ParseOverlayKey(val);
			if (!out.overlayKey)
			{
				errorOut = std::string(path) + ":" + std::to_string(lineNum) +
						   ": unknown overlay key '" + std::string(val) + "'";
				return false;
			}
		}
		else
		{
			errorOut = std::string(path) + ":" + std::to_string(lineNum) + ": unknown key '" +
					   std::string(key) + "'";
			return false;
		}
	}

	if (!hasName)
	{
		errorOut = std::string(path) + ": missing required field 'name'";
		return false;
	}
	if (!hasModel)
	{
		errorOut = std::string(path) + ": missing required field 'model'";
		return false;
	}

	return true;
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
