/*
	config_loader.cpp

	Command-line argument parsing and MachineConfig construction.
*/

#include "core/config_loader.h"
#include "core/emulation_config.h"
#include "core/model_defs.h"
#include "core/diag.h"
#include "core/memory_size.h"
#include "core/speed.h"
#include "core/state_recorder.hpp"
#include "config/mac_file.h"
#include "util/exit_status.h"
#include <algorithm>
#include <cassert>
#include <cinttypes>
#include <cstdio>
#include <string>
#include <cstdlib>
#include <cstring>
#include <cctype>

static std::string toLower(const std::string &s)
{
	std::string result = s;
	std::transform(result.begin(), result.end(), result.begin(),
				   [](unsigned char c) { return std::tolower(c); });
	return result;
}

// Legacy aliases not covered by ModelDef slug or name fields.
static constexpr struct
{
	std::string_view alias;
	MacModel model;
} kLegacyAliases[] = {
	{"powerbook100", MacModel::PB100},
};

// Map a model name string to MacModel enum (case-insensitive).
bool ParseModelName(const std::string &name, MacModel &out)
{
	std::string lower = toLower(name);

	for (const auto &def : kModelDefs)
	{
		// Match against slug (case-insensitive)
		std::string defSlug(def.slug.size(), '\0');
		std::transform(def.slug.begin(), def.slug.end(), defSlug.begin(),
					   [](unsigned char c) { return std::tolower(c); });
		if (lower == defSlug)
		{
			out = def.id;
			return true;
		}

		// Match against canonical name (case-insensitive)
		std::string defName(def.name.size(), '\0');
		std::transform(def.name.begin(), def.name.end(), defName.begin(),
					   [](unsigned char c) { return std::tolower(c); });
		if (lower == defName)
		{
			out = def.id;
			return true;
		}
	}

	// Check legacy aliases
	for (const auto &[alias, model] : kLegacyAliases)
	{
		if (lower == alias)
		{
			out = model;
			return true;
		}
	}

	return false;
}

static constexpr struct
{
	std::string_view name;
	const char *label;
	OverlayKey key;
} kOverlayKeys[] = {
	{"ctrl", "Ctrl", OverlayKey::Ctrl},
	{"right-ctrl", "Right Ctrl", OverlayKey::RightCtrl},
	{"right-option", "Right Option", OverlayKey::RightOption},
	{"right-command", "Right Command", OverlayKey::RightCommand},
};

std::optional<OverlayKey> ParseOverlayKey(std::string_view name)
{
	for (const auto &k : kOverlayKeys)
		if (k.name == name) return k.key;
	return std::nullopt;
}

std::string_view OverlayKeyName(OverlayKey key)
{
	for (const auto &k : kOverlayKeys)
		if (k.key == key) return k.name;
	return "";
}

const char *OverlayKeyLabel(OverlayKey key)
{
	for (const auto &k : kOverlayKeys)
		if (k.key == key) return k.label;
	return "";
}

bool NeedsFixedClock(const LaunchConfig &launch)
{
	return !launch.dbgScripts.empty() || !launch.recordPath.empty() || !launch.verifyPath.empty() ||
		   !launch.tracePath.empty() || !launch.traceCpuPath.empty() || launch.logCount > 0 ||
		   launch.unthrottled;
}

/* A wrong model can damage what it runs, so never fall back to another one. */
[[noreturn]] static void exitUnknownModel(const char *name)
{
	fprintf(stderr, "Error: unknown model '%s'.  Known models:", name);
	for (const auto &def : kModelDefs)
		fprintf(stderr, " %.*s", static_cast<int>(def.name.size()), def.name.data());
	fprintf(stderr, "\n");
	exit(kExitBadOption);
}

// A whole number of seconds, up to a day
static unsigned parseTimeLimit(const std::string &s)
{
	static constexpr unsigned long kMax = 24 * 60 * 60;
	const bool digits = !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
	const unsigned long seconds = digits ? strtoul(s.c_str(), nullptr, 10) : 0;
	if (seconds == 0 || seconds > kMax)
	{
		fprintf(stderr, "Error: --time-limit needs a number of seconds (1 to %lu), not '%s'\n", kMax,
				s.c_str());
		exit(kExitBadOption);
	}
	return static_cast<unsigned>(seconds);
}

static uint8_t parseSpeedOption(const char *text)
{
	const auto speed = ParseSpeed(text, "--speed");
	if (speed) return *speed;
	fprintf(stderr, "Error: --speed: %s\n", SpeedProblem(text).c_str());
	exit(kExitBadOption);
}

// "--scsiN=PATH", "--scsiN=cd:PATH" or "--scsiN=daynaport", where arg starts with "--scsi"
static void parseScsiDevice(const char *arg, std::array<std::string, 7> &devices)
{
	const std::string_view option = arg;
	const size_t idAt = strlen("--scsi");
	const bool hasId = option.size() > idAt + 1 && option[idAt] >= '0' && option[idAt] <= '6' &&
					   option[idAt + 1] == '=';
	const std::string_view path = hasId ? option.substr(idAt + 2) : std::string_view{};
	if (path.empty())
	{
		fprintf(stderr,
				"Error: a SCSI disk is --scsi0=PATH to --scsi6=PATH, cd:PATH for a CD-ROM, or "
				"daynaport for an Ethernet card, not '%s'\n",
				arg);
		exit(kExitBadOption);
	}
	std::string &device = devices[option[idAt] - '0'];
	if (!device.empty())
	{
		fprintf(stderr, "Error: two devices for --scsi%c: '%s' and '%s'\n", option[idAt],
				device.c_str(), arg + idAt + 2);
		exit(kExitBadOption);
	}
	device = path;
}

// "4M", "2.5M", "512K", or a number: of megabytes if it is small, else of bytes
static uint32_t ReadMemoryOption(const char *text)
{
	char *end = nullptr;
	const unsigned long number = strtoul(text, &end, 10);
	std::string size = text;
	if (*end == '\0') size = number <= 128 ? size + "M" : std::to_string(number / 1024) + "K";
	if (const std::optional<uint32_t> kilobytes = ParseMemorySize(size)) return *kilobytes;
	fprintf(stderr, "Error: --ram takes a size from 128K, such as 4M or 2.5M, not '%s'\n", text);
	exit(kExitBadOption);
}

static uint32_t ReadVideoMemoryOption(const char *text)
{
	if (const std::optional<uint32_t> kilobytes = ParseMemorySize(text)) return *kilobytes;
	fprintf(stderr, "Error: --video-memory takes a size, such as 512K or 1M, not '%s'\n", text);
	exit(kExitBadOption);
}

static uint32_t ReadDrivesOption(const char *text)
{
	char *end = nullptr;
	const unsigned long count = strtoul(text, &end, 10);
	const bool isNumber = *text >= '0' && *text <= '9' && *end == '\0';
	if (isNumber && count >= 1 && count <= kMostDrives) return static_cast<uint32_t>(count);
	fprintf(stderr, "Error: --drives takes a number of disk drives from 1 to %u, not '%s'\n",
			kMostDrives, text);
	exit(kExitBadOption);
}

// Parse screen spec "WxHxD" (e.g. "640x480x8")
static bool parseScreenSpec(const char *s, uint16_t &w, uint16_t &h, uint8_t &d)
{
	unsigned int tw, th, td;
	if (sscanf(s, "%ux%ux%u", &tw, &th, &td) == 3)
	{
		// Validate: depth must be a power of 2 in {1,2,4,8,16,32}
		if (td == 0 || (td & (td - 1)) != 0 || td > 32)
		{
			fprintf(stderr, "Invalid bit depth %u: must be 1, 2, 4, 8, 16, or 32\n", td);
			return false;
		}
		w = (uint16_t)tw;
		h = (uint16_t)th;
		// Convert bpp to log2: 1→0, 2→1, 4→2, 8→3, 16→4, 32→5
		uint8_t depth = 0;
		unsigned int bits = td;
		while (bits > 1)
		{
			bits >>= 1;
			depth++;
		}
		d = depth;
		return true;
	}
	if (sscanf(s, "%ux%u", &tw, &th) == 2)
	{
		w = (uint16_t)tw;
		h = (uint16_t)th;
		d = 0; // keep model default
		return true;
	}
	return false;
}

void PrintUsage(const char *progname)
{
	/* Build the diag module list from the single source of truth. */
	std::string diagList;
	for (size_t i = 0; i < DiagConfig::count(); ++i)
	{
		if (i) diagList += ',';
		const char *t = DiagConfig::tag(static_cast<DiagSubsystem>(i));
		for (const char *p = t; *p; ++p)
			diagList += static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
	}

	fprintf(stderr,
			"Usage: %s [options] [disk1.img] [disk2.img] ...\n"
			"       %s [options] machine.mac\n"
			"\n"
			"Options win over what the .mac file says.  Disks and shared folders are added.\n"
			"\n"
			"Options:\n"
			"  --model=MODEL    Mac model: MacPlus, MacSE, MacII, MacIIFDHD, MacIIx,\n"
			"                   MacIIcx, MacSE30, Classic, PB100, SEFDHD, Mac128K,\n"
			"                   Mac512K, Mac512Ke, MacLC.\n"
			"                   Without it, or a .mac file, the launcher opens to choose\n"
			"                   a machine\n"
			"  --rom=PATH       Path to ROM file (auto-detected from model if omitted)\n"
			"  --romdir=DIR     Directory to search for ROM files\n"
			"  --datadir=DIR    maxivmac data directory (default: found next to the\n"
			"                   executable, in the app bundle, or ./data)\n"
			"  --userdir=DIR    Where your Macs are, and what maxivmac notes about them (default:\n"
			"                   its folder in your account)\n"
			"  --pram=FILE      Keep the PRAM in this file.  A machine of yours has its own\n"
			"  --ram=SIZE       RAM size, such as 1M, 2.5M or 4M (default: model-specific)\n"
			"  --drives=N       Disk drives, from 1 to 32 (default: 6)\n"
			"  --screen=WxHxD   Screen size: 512x342x1, 640x480x8, etc.\n"
			"  --video-memory=SIZE  How many colors fit: 512K, 1M, 2M or 4M (default) for a\n"
			"                   MacII, MacIIFDHD, MacIIx or MacIIcx, 256K (default) or\n"
			"                   512K for a MacLC\n"
			"  --speed=Nx       CPU speed, compared with a real Mac: 1x to 32x, or max\n"
			"                   (default: 16x)\n"
			"  --scale=N        Window scale factor (default: 2)\n"
			"  --fullscreen     Start in fullscreen mode\n"
			"  --headless       Run without GUI (for testing/automation)\n"
			"  --unthrottled    With --headless: don't wait for real time.  Implies --speed=1x,\n"
			"                   so the Mac gets the right CPU time per tick, only sooner\n"
			"  --silent         Disable audio output\n"
			"  --audio-out=PATH Write what the Mac plays to a WAV file, even with --silent\n"
			"  --discard-disks  Never write to the disk images: what the Mac writes to its\n"
			"                   disks is lost when it is closed\n"
			"  --scsi0=PATH     A SCSI hard disk, at an ID from 0 to 6 (--scsi6=PATH): the image\n"
			"                   of a whole disk, as \"imgutil mkdisk\" makes them, or a blank\n"
			"                   one from \"imgutil mkblank\", to format in the Mac.  For a\n"
			"                   MacPlus, MacSE, SEFDHD, Classic, PB100, MacLC, MacII,\n"
			"                   MacIIFDHD, MacIIx, MacIIcx or MacSE30\n"
			"  --scsi3=cd:PATH  A SCSI CD-ROM drive, with a data disc: an ISO image, which is\n"
			"                   never written.  --scsi3=cd: is an empty drive.  \"guest cd\" in\n"
			"                   the debugger changes the disc.  The Mac needs Apple's driver\n"
			"  --scsi4=daynaport  A DaynaPORT SCSI/Link: an Ethernet card, for a Mac that has\n"
			"                   SCSI.  The Mac needs Dayna's driver\n"
			"  --disk-cost=LATENCYms,RATE  Time of each disk read or write, e.g. 5ms,250 for\n"
			"                   5 ms, then 250 KB/s (default: none).  \"off\" lets a script set\n"
			"                   it later, with: set disk-cost 5ms,250\n"
			"  --trace-traps    Enable hierarchical A-line trap tracing to stderr\n"
			"  --diag=LIST      Enable diagnostic traces (comma-separated: %s)\n"
			"  --debugger       Start with debugger prompt (paused at first instruction)\n"
			"  --dbg-script=FILE  Execute .dbg script at debugger startup (repeatable)\n"
			"  --time-limit=SECONDS  Exit with status 124 after this much real time, even if\n"
			"                   the emulator is stuck\n"
			"  --debugserver[=PATH] Start debug server on Unix socket\n"
			"  --overlay-key=KEY  Key that opens the overlay: ctrl (default), right-ctrl,\n"
			"                   right-option or right-command.  With any but ctrl, the\n"
			"                   guest gets the left Control key\n"
			"  --title=TEXT     Window title\n"
			"  --ui-script=FILE Drive the launcher, or the window of a Mac, without showing it\n"
			"  --dbglog=PATH    Write the emulator's internal debug log to PATH\n"
			"  --record=PATH    Record golden file for non-regression testing\n"
			"  --verify=PATH    Verify against golden file (exit 0=pass, 1=fail)\n"
			"  --trace=PATH     Write CPU+IO text trace to file\n"
			"  --trace-cpu=PATH Write CPU-only text trace to file\n"
			"  --snapshot-interval=N  With --record/--verify: instructions between snapshots\n"
			"                         (default: %" PRIu32 ")\n"
			"  --max-instructions=N   With --record/--verify: instructions to run\n"
			"                         (default: %" PRIu64 ").  No effect on other runs.\n"
			"  --serial-a=MODE  Modem port backend: loopback, file:tx=PATH[,rx=PATH], pty, slip\n"
			"  --serial-b=MODE  Printer port backend (same modes as --serial-a)\n"
			"  --ethernet       Network for the maxivmac Ethernet extension\n"
			"  --net-redir=SPEC  Port forward: tcp:[hostaddr:]hostport:guestip:guestport.\n"
			"                   Only this computer can use it, unless hostaddr is given:\n"
			"                   0.0.0.0 opens it to the whole network.  Was --slip-redir,\n"
			"                   which still works\n"
			"  --shared=PATH    Mount host directory as shared drive (repeatable)\n"
			"  --version        Show the version\n"
			"  -h, --help       Show this help\n"
			"\n"
			"ROM auto-detection searches: ./<MODEL>.ROM, <romdir>/<MODEL>.ROM, "
			"<datadir>/roms/<MODEL>.ROM, roms/<MODEL>.ROM\n"
			"\n"
			"Examples:\n"
			"  %s --model=MacII system7.img\n"
			"  %s --model=MacPlus disk.img\n",
			progname, progname, diagList.c_str(), kDefaultSnapshotInterval, kDefaultMaxInstructions,
			progname, progname);
}

/*
	Parse all command-line arguments into a LaunchConfig.
	Unrecognised arguments are treated as disk image paths.
*/
LaunchConfig ParseCommandLine(int argc, char *argv[])
{
	LaunchConfig lc;

	for (int i = 1; i < argc; ++i)
	{
		const char *arg = argv[i];

		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0)
		{
			lc.help = true;
			continue;
		}
		if (strcmp(arg, "--version") == 0)
		{
			lc.showVersion = true;
			continue;
		}
		if (strcmp(arg, "--fullscreen") == 0)
		{
			lc.fullscreen = true;
			continue;
		}
		if (strcmp(arg, "--headless") == 0)
		{
			lc.headless = true;
			continue;
		}
		if (strcmp(arg, "--unthrottled") == 0)
		{
			lc.unthrottled = true;
			continue;
		}
		if (strcmp(arg, "--discard-disks") == 0)
		{
			lc.discardDisks = true;
			continue;
		}
		if (strcmp(arg, "--silent") == 0)
		{
			lc.silent = true;
			continue;
		}
		if (strcmp(arg, "--trace-traps") == 0)
		{
			lc.traceTraps = true;
			continue;
		}
		if (strncmp(arg, "--diag=", 7) == 0)
		{
			lc.diagSubsystems = arg + 7;
			continue;
		}
		if (strcmp(arg, "--debugger") == 0)
		{
			lc.debugger = true;
			lc.explicitDebugger = true;
			continue;
		}
		if (strncmp(arg, "--dbg-script=", 13) == 0)
		{
			lc.dbgScripts.emplace_back(arg + 13);
			continue;
		}
		if (strncmp(arg, "--time-limit=", 13) == 0)
		{
			lc.timeLimit = parseTimeLimit(arg + 13);
			continue;
		}
		if (strcmp(arg, "--debugserver") == 0)
		{
			lc.debugServerPath = "auto";
			continue;
		}
		if (strncmp(arg, "--debugserver=", 14) == 0)
		{
			lc.debugServerPath = arg + 14;
			continue;
		}

		// --key=value style arguments
		if (strncmp(arg, "--model=", 8) == 0)
		{
			MacModel m;
			if (ParseModelName(arg + 8, m))
			{
				lc.model = m;
				lc.modelExplicit = true;
			}
			else
			{
				exitUnknownModel(arg + 8);
			}
			continue;
		}
		if (strncmp(arg, "--rom=", 6) == 0)
		{
			lc.romPath = arg + 6;
			continue;
		}
		if (strncmp(arg, "--ram=", 6) == 0)
		{
			lc.memoryKB = ReadMemoryOption(arg + 6);
			continue;
		}
		if (strncmp(arg, "--video-memory=", 15) == 0)
		{
			lc.videoMemoryKB = ReadVideoMemoryOption(arg + 15);
			continue;
		}
		if (strncmp(arg, "--drives=", 9) == 0)
		{
			lc.driveCount = ReadDrivesOption(arg + 9);
			continue;
		}
		if (strncmp(arg, "--screen=", 9) == 0)
		{
			uint16_t w, h;
			uint8_t d;
			if (parseScreenSpec(arg + 9, w, h, d))
			{
				lc.screenW = w;
				lc.screenH = h;
				lc.screenDepth = d;
			}
			else
			{
				fprintf(stderr, "Warning: invalid screen spec '%s'\n", arg + 9);
			}
			continue;
		}
		if (strncmp(arg, "--speed=", 8) == 0)
		{
			lc.speed = parseSpeedOption(arg + 8);
			continue;
		}
		if (strncmp(arg, "--scale=", 8) == 0)
		{
			lc.scale = atoi(arg + 8);
			continue;
		}
		if (strncmp(arg, "--log-start=", 12) == 0)
		{
			lc.logStart = (uint32_t)strtoul(arg + 12, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--log-count=", 12) == 0)
		{
			lc.logCount = (uint32_t)strtoul(arg + 12, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--record=", 9) == 0)
		{
			lc.recordPath = arg + 9;
			lc.headless = true;
			continue;
		}
		if (strncmp(arg, "--verify=", 9) == 0)
		{
			lc.verifyPath = arg + 9;
			lc.headless = true;
			continue;
		}
		if (strncmp(arg, "--trace=", 8) == 0)
		{
			lc.tracePath = arg + 8;
			continue;
		}
		if (strncmp(arg, "--trace-cpu=", 12) == 0)
		{
			lc.traceCpuPath = arg + 12;
			continue;
		}
		if (strncmp(arg, "--snapshot-interval=", 20) == 0)
		{
			lc.snapshotInterval = (uint32_t)strtoul(arg + 20, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--max-instructions=", 19) == 0)
		{
			lc.maxInstructions = (uint64_t)strtoull(arg + 19, nullptr, 10);
			continue;
		}
		if (strncmp(arg, "--overlay-key=", 14) == 0)
		{
			lc.overlayKey = ParseOverlayKey(arg + 14);
			if (!lc.overlayKey)
			{
				fprintf(stderr, "Error: unknown overlay key '%s'\n", arg + 14);
				exit(kExitBadOption);
			}
			continue;
		}
		if (strncmp(arg, "--title=", 8) == 0)
		{
			lc.title = arg + 8;
			continue;
		}
		if (strncmp(arg, "--report-to=", 12) == 0)
		{
			lc.reportPath = arg + 12;
			continue;
		}
		if (strncmp(arg, "--ui-script=", 12) == 0)
		{
			lc.uiScriptPath = arg + 12;
			continue;
		}
		if (strncmp(arg, "--romdir=", 9) == 0)
		{
			lc.romDir = arg + 9;
			continue;
		}
		if (strncmp(arg, "--pram=", 7) == 0)
		{
			lc.pramPath = arg + 7;
			continue;
		}
		if (strncmp(arg, "--userdir=", 10) == 0)
		{
			lc.userDir = arg + 10;
			continue;
		}
		if (strncmp(arg, "--datadir=", 10) == 0)
		{
			lc.dataDir = arg + 10;
			continue;
		}
		if (strncmp(arg, "--disk-cost=", 12) == 0)
		{
			lc.diskCost = ParseDiskCost(arg + 12);
			if (!lc.diskCost)
			{
				fprintf(stderr, "Error: --disk-cost is LATENCYms,RATE (e.g. 5ms,250) or off, not '%s'\n",
						arg + 12);
				exit(kExitBadOption);
			}
			continue;
		}
		if (strncmp(arg, "--scsi", 6) == 0)
		{
			parseScsiDevice(arg, lc.scsiDevices);
			continue;
		}
		if (strncmp(arg, "--audio-out=", 12) == 0)
		{
			lc.audioOutPath = arg + 12;
			continue;
		}
		if (strncmp(arg, "--dbglog=", 9) == 0)
		{
			lc.dbglogPath = arg + 9;
			continue;
		}
		if (strncmp(arg, "--serial-a=", 11) == 0)
		{
			lc.serialA = arg + 11;
			continue;
		}
		if (strncmp(arg, "--serial-b=", 11) == 0)
		{
			lc.serialB = arg + 11;
			continue;
		}
		if (strcmp(arg, "--ethernet") == 0)
		{
			lc.ethernet = true;
			continue;
		}
		if (strncmp(arg, "--net-redir=", 12) == 0 || strncmp(arg, "--slip-redir=", 13) == 0)
		{
			const char *spec = strchr(arg, '=') + 1;
			const auto forward = ParsePortForward(spec);
			if (!forward)
			{
				fprintf(stderr,
						"Error: --net-redir is tcp:[hostaddr:]hostport:guestip:guestport, or "
						"udp:..., not '%s'\n",
						spec);
				exit(kExitBadOption);
			}
			lc.netRedirs.push_back(*forward);
			continue;
		}
		if (strncmp(arg, "--shared=", 9) == 0)
		{
			lc.sharedDirs.push_back(arg + 9);
			continue;
		}

		// --key value (separate token) style
		if (strcmp(arg, "--model") == 0 && i + 1 < argc)
		{
			MacModel m;
			if (ParseModelName(argv[++i], m))
			{
				lc.model = m;
				lc.modelExplicit = true;
			}
			else
			{
				exitUnknownModel(argv[i]);
			}
			continue;
		}
		if (strcmp(arg, "--rom") == 0 && i + 1 < argc)
		{
			lc.romPath = argv[++i];
			continue;
		}
		if (strcmp(arg, "--ram") == 0 && i + 1 < argc)
		{
			lc.memoryKB = ReadMemoryOption(argv[++i]);
			continue;
		}
		if (strcmp(arg, "--screen") == 0 && i + 1 < argc)
		{
			uint16_t w, h;
			uint8_t d;
			if (parseScreenSpec(argv[++i], w, h, d))
			{
				lc.screenW = w;
				lc.screenH = h;
				lc.screenDepth = d;
			}
			else
			{
				fprintf(stderr, "Warning: invalid screen spec '%s'\n", argv[i]);
			}
			continue;
		}
		if (strcmp(arg, "--speed") == 0 && i + 1 < argc)
		{
			lc.speed = parseSpeedOption(argv[++i]);
			continue;
		}
		if (strcmp(arg, "--scale") == 0 && i + 1 < argc)
		{
			lc.scale = atoi(argv[++i]);
			continue;
		}
		if (strcmp(arg, "--title") == 0 && i + 1 < argc)
		{
			lc.title = argv[++i];
			continue;
		}
		if (strcmp(arg, "--romdir") == 0 && i + 1 < argc)
		{
			lc.romDir = argv[++i];
			continue;
		}
		if (strcmp(arg, "--log-start") == 0 && i + 1 < argc)
		{
			lc.logStart = (uint32_t)strtoul(argv[++i], nullptr, 10);
			continue;
		}
		if (strcmp(arg, "--log-count") == 0 && i + 1 < argc)
		{
			lc.logCount = (uint32_t)strtoul(argv[++i], nullptr, 10);
			continue;
		}
		if (strcmp(arg, "--shared") == 0 && i + 1 < argc)
		{
			lc.sharedDirs.push_back(argv[++i]);
			continue;
		}

		// Reject unknown flags
		if (arg[0] == '-')
		{
			fprintf(stderr, "Error: unknown option '%s'\n\n", arg);
			PrintUsage(argv[0]);
			exit(kExitBadOption);
		}

		// Positional .mac file or folder → direct launch.  A shell may add a slash.
		{
			std::string_view path = arg;
			while (path.ends_with('/'))
				path.remove_suffix(1);
			if (path.ends_with(".mac"))
			{
				lc.macFilePath = path;
				continue;
			}
		}

		// Positional arguments are disk image paths
		lc.diskPaths.push_back(arg);
	}

	if (lc.debugger && !lc.debugServerPath.empty())
	{
		std::fprintf(stderr, "Error: --debugger and --debugserver are mutually exclusive\n");
		std::exit(kExitBadOption);
	}

	if (!lc.recordPath.empty() && !lc.verifyPath.empty())
	{
		std::fprintf(stderr, "Error: --record and --verify are mutually exclusive\n");
		std::exit(kExitBadOption);
	}

	if (!lc.tracePath.empty() && !lc.traceCpuPath.empty())
	{
		std::fprintf(stderr, "Error: --trace and --trace-cpu are mutually exclusive\n");
		std::exit(kExitBadOption);
	}

	if (lc.unthrottled && !lc.headless)
	{
		std::fprintf(stderr, "Error: --unthrottled needs --headless\n");
		std::exit(kExitBadOption);
	}
	/* Above 1x the Mac gets more CPU time per tick, which is what this avoids */
	if (lc.unthrottled && !lc.speed) lc.speed = 1;

	/* --dbg-script implies --debugger (unless --debugserver is active) */
	if (!lc.dbgScripts.empty() && !lc.debugger && lc.debugServerPath.empty()) lc.debugger = true;

	return lc;
}

/*
	A 68000 reads and writes words at even addresses only, so each line of the screen
	must start at one: 16 pixels are a word.  The PB100 keeps the screen that it was
	built with.  A Mac II can have any size that fits in its video memory.  The LC knows
	two monitors.
	A width of 0 is the screen that the Mac comes with, and a memory of 0 the standard one.
*/
std::string ScreenProblem(MacModel model, uint16_t width, uint16_t height, uint32_t videoMemoryKB)
{
	if (std::string problem = VideoMemoryProblem(model, videoMemoryKB); !problem.empty()) return problem;
	const uint32_t videoMemory = videoMemoryKB ? videoMemoryKB : StandardVideoMemory(model);
	if (videoMemory && !IsDepthThere(model, width, height, 0, videoMemory * 1024))
		return "a screen of " + std::to_string(width) + "x" + std::to_string(height) + " needs more than " +
			   MemorySizeText(PaletteMemory(model, videoMemory * 1024) / 1024) +
			   " of video memory, even in black and white";
	const bool isMonitorOfLC = (width == 512 && height == 384) || (width == 640 && height == 480);
	if (model == MacModel::LC && width != 0 && !isMonitorOfLC)
		return "a MacLC can't have a screen of " + std::to_string(width) + "x" + std::to_string(height) +
			   ": use 512x384 or 640x480";
	if (model == MacModel::SE30 && width != 0 && !(width == 512 && height == 342))
		return "a MacSE30 can't have a screen of " + std::to_string(width) + "x" + std::to_string(height) +
			   ": its own is 512x342";
	if (model == MacModel::PB100 && width != 0 && (width != 640 || height != 400))
		return "a PB100 can't have a screen of " + std::to_string(width) + "x" +
			   std::to_string(height) + ": its own is 640x400";
	if (model > MacModel::Classic || width % 16 == 0) return {};
	const int below = width / 16 * 16;
	return "a screen can't be " + std::to_string(width) + " pixels wide on a " +
		   ModelToString(model) + ": use a multiple of 16, such as " +
		   (below ? std::to_string(below) + " or " : "") + std::to_string(below + 16);
}

// Apply launch overrides (RAM, screen, depth) to the base model config.
MachineConfig BuildMachineConfig(const LaunchConfig &launch)
{
	MachineConfig config = MachineConfigForModel(launch.model);

	// Apply overrides from command line
	if (launch.memoryKB > 0) SetMemory(config, launch.memoryKB);

	if (launch.screenW > 0 && launch.screenH > 0)
	{
		config.screenWidth = launch.screenW;
		config.screenHeight = launch.screenH;
	}
	if (launch.screenDepth != LaunchConfig::kScreenDepthDefault)
	{
		config.screenDepth = launch.screenDepth;
	}
	config.multipleScan = launch.multipleScan && !config.hasBuiltInCard();
	config.isMonitorGray = launch.isMonitorGray;
	if (config.hasBuiltInCard()) config.screenDepth = 0;

	if (launch.videoMemoryKB) config.vidMemSize = launch.videoMemoryKB * 1024;
	if (config.emV8)
	{
		const int deepest = DeepestDepth(config.screenWidth, config.screenHeight, config.vidMemSize);
		config.screenDepth = std::min(config.screenDepth, static_cast<uint8_t>(deepest));
	}

	/*
		Compact Macs (128K through Classic) normally share the
		framebuffer with main RAM.  When a non-default screen size
		is requested the ROM screen-hack patches ScrnBase to point
		at kVidMem_Base (0x00540000), which is outside main RAM.
		Allocate separate video memory so that address is mapped.
	*/
	if (!config.includeVidMem && !config.isIIFamily() && config.model != MacModel::PB100)
	{
		bool needScreenHack = config.screenWidth != 512 || config.screenHeight != 342;
		if (needScreenHack)
		{
			uint32_t fbSize =
				(((uint32_t)config.screenWidth * config.screenHeight << config.screenDepth) + 7) >>
				3;
			/* Round up to next power of two */
			fbSize--;
			fbSize |= fbSize >> 1;
			fbSize |= fbSize >> 2;
			fbSize |= fbSize >> 4;
			fbSize |= fbSize >> 8;
			fbSize |= fbSize >> 16;
			fbSize++;
			if (fbSize < 0x4000) fbSize = 0x4000;
			config.includeVidMem = true;
			config.vidMemSize = fbSize;
		}
	}

	return config;
}

EmulatorConfig BuildEmulatorConfig(const LaunchConfig &launch)
{
	EmulatorConfig ec;
	if (launch.fullscreen) ec.fullscreen = true;
	if (launch.silent) ec.soundEnabled = false;
	if (launch.speed) ec.speed = *launch.speed;
	if (launch.scale > 0) ec.windowScale = launch.scale;
	if (launch.overlayKey) ec.overlayKey = *launch.overlayKey;
	return ec;
}

const char *ModelToString(MacModel model)
{
	const ModelDef *def = ModelDefFor(model);
	assert(def && "ModelToString: no ModelDef for model");
	return def->name.data();
}

const char *DefaultRomFileName(MacModel model)
{
	return ModelDefFor(model)->rom.filename.data(); // a literal, so it ends with 0
}

static bool fileExists(const std::string &path)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (f)
	{
		fclose(f);
		return true;
	}
	return false;
}

/*
	Search CWD, romDir, and ~/roms/ for the g_rom file.
	Returns the model-default filename if no explicit path given.
*/
std::string ResolveRomPath(const std::string &romPath, MacModel model, const std::string &romDir)
{
	if (!romPath.empty()) return romPath;

	const char *name = DefaultRomFileName(model);

	// Try CWD/<name>
	std::string p = name;
	if (fileExists(p)) return p;

	// Try <romDir>/<name>
	if (!romDir.empty())
	{
		p = romDir + "/" + name;
		if (fileExists(p)) return p;
	}

	// Try <datadir>/roms/<name> (primary path)
	p = DataPath(std::string("roms/") + name);
	if (fileExists(p)) return p;

	// Try roms/<name> (legacy fallback)
	p = std::string("roms/") + name;
	if (fileExists(p)) return p;

	return {};
}

LaunchConfig LaunchConfigFromMacEntry(const MacFileEntry &entry, std::string_view dataDir)
{
	LaunchConfig lc;
	lc.model = entry.model;
	lc.modelExplicit = true;
	lc.romPath = entry.romPath;
	lc.memoryKB = entry.memoryKB;
	lc.driveCount = entry.driveCount;
	lc.screenW = entry.screenW;
	lc.screenH = entry.screenH;
	lc.screenDepth = entry.screenDepth.value_or(LaunchConfig::kScreenDepthDefault);
	lc.multipleScan = entry.multipleScan;
	lc.isMonitorGray = entry.isMonitorGray;
	lc.videoMemoryKB = entry.videoMemoryKB;
	lc.serialA = entry.serialA;
	lc.macFilePath = entry.filePath;
	lc.title = entry.name;

	lc.speed = entry.speed;
	lc.overlayKey = entry.overlayKey;

	const auto resolve = [&](const std::string &path)
	{ return ResolveMacPath(dataDir, path, entry.folder); };
	for (const MacDrive &drive : entry.drives)
	{
		lc.diskPaths.push_back(resolve(drive.image));
		if (!drive.keepChanges) lc.disksToDiscard.push_back(lc.diskPaths.back());
	}
	for (const MacDrive &disk : entry.box)
	{
		lc.boxPaths.push_back(resolve(disk.image));
		if (!disk.keepChanges) lc.disksToDiscard.push_back(lc.boxPaths.back());
	}
	lc.insertsAskedDisk = entry.insertsAskedDisk;
	for (size_t id = 0; id < entry.scsi.size(); id++)
	{
		if (!entry.scsi[id]) continue;
		const MacScsiDevice &device = *entry.scsi[id];
		const std::string image = device.image.empty() ? "" : resolve(device.image);
		if (device.type == MacScsiDevice::Type::DaynaPort) lc.scsiDevices[id] = "daynaport";
		if (device.type == MacScsiDevice::Type::Cdrom) lc.scsiDevices[id] = "cd:" + image;
		if (device.type == MacScsiDevice::Type::Disk) lc.scsiDevices[id] = image;
		if (!device.keepChanges) lc.disksToDiscard.push_back(image);
	}
	lc.ethernet = entry.ethernet;
	lc.netRedirs = entry.forwardedPorts;

	for (const auto &s : entry.sharedDirs)
		lc.sharedDirs.push_back(resolve(s));

	return lc;
}
