/*
	config_loader.h

	Command-line argument parsing for runtime model/g_rom/g_ram/screen
	configuration. Part of Phase 5 multi-model support.
*/

#pragma once

#include "core/machine_config.h"
#include "core/emulator_config.h"
#include "devices/disk_cost.h"
#include "devices/port_forward.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct LaunchConfig
{
	MacModel model = MacModel::II;
	bool modelExplicit = false; // true only if --model was passed
	std::string romPath;
	std::vector<std::string> diskPaths;
	std::vector<std::string> boxPaths; // only from a .mac file, as the next one
	bool insertsAskedDisk = true;
	std::array<std::string, 7> scsiDevices; // --scsiN=PATH, cd:PATH or daynaport, by ID
	uint32_t memoryKB = 0; // 0 = use model default
	uint32_t driveCount = 0; // --drives: 0 = kStandardDrives
	uint16_t screenW = 0; // 0 = use model default
	uint16_t screenH = 0;
	static constexpr uint8_t kScreenDepthDefault = 0xFF; // sentinel: use model default
	uint8_t screenDepth = kScreenDepthDefault;			 // log2 bpp, or 0xFF = not specified
	bool multipleScan = true;							 // Mac II: the card offers every size, not only this one
	bool isMonitorGray = false;							 // only from a .mac file
	uint32_t videoMemoryKB = 0;							 // --video-memory: 0 = use model default
	std::optional<uint8_t> speed;						 // not given: the default
	int scale = 0;										 // 0 = use default (2)
	uint32_t logStart = 0; // first instruction to log (0 = no logging)
	uint32_t logCount = 0; // how many instructions to log (0 = no logging)
	bool fullscreen = false;
	bool headless = false;
	bool unthrottled = false; // --unthrottled: don't wait for real time (headless only)
	bool silent = false;
	std::string audioOutPath; // --audio-out: WAV file of what the Mac plays
	bool traceTraps = false;
	bool help = false;
	bool showVersion = false; // --version
	std::string title;		  // --title: window title (platform-specific)
	std::string romDir;		  // --romdir: directory to search for ROM files
	std::string dbglogPath;	  // --dbglog: emulator debug log file (default: none)
	std::string userDir; // --userdir: instead of UserDataDir()
	std::string pramPath; // --pram: where to keep the PRAM
	std::string dataDir; // --datadir: explicit data/ directory (else resolved by ResolveDataDir)

	std::vector<std::string> disksToDiscard; // "keepChanges": false in the .mac file
	bool discardDisks = false;		  // --discard-disks: never write to the disk images
	std::optional<DiskCost> diskCost; // --disk-cost: set, even to "off", if scripts may change it

	// StateRecorder options
	std::string recordPath;		   // --record=<path>
	std::string verifyPath;		   // --verify=<path>
	std::string tracePath;		   // --trace=<path> (CPU+IO text)
	std::string traceCpuPath;	   // --trace-cpu=<path> (CPU-only text)
	uint32_t snapshotInterval = 0; // --snapshot-interval=N (0=default 100K)
	uint64_t maxInstructions = 0;  // --max-instructions=N (0=default 20M)

	// Serial port backends
	std::string serialA; // --serial-a=MODE (modem port, SCC channel A)
	std::string serialB; // --serial-b=MODE (printer port, SCC channel B)

	// Networking
	bool ethernet = false; // --ethernet: network for the guest's Ethernet driver
	std::vector<PortForward> netRedirs; // --net-redir=tcp:[hostaddr:]hostport:guestip:guestport

	// Shared drives
	std::vector<std::string> sharedDirs; // --shared <path> (repeatable)

	// Debugger
	bool debugger = false;
	bool explicitDebugger = false;		 // true if --debugger was given explicitly
	std::string debugServerPath;		 // empty = not enabled, "auto" = default path
	unsigned timeLimit = 0;				 // --time-limit: seconds, 0 = none
	std::vector<std::string> dbgScripts; // --dbg-script=FILE (repeatable)
	std::string diagSubsystems;			 // --diag=extfs,guest,...

	// Direct .mac file launch (positional arg ending in .mac)
	std::string macFilePath;
	// --report-to: only for the launcher, that starts each Mac in its own process.  Where to
	// write that the Mac runs, or why it can't.
	std::string reportPath;
	std::string uiScriptPath; // --ui-script: see platform/ui_script.h

	// Key that opens the overlay (--overlay-key=, or overlayKey in the .mac file)
	std::optional<OverlayKey> overlayKey;
};

// Parse an overlay key name: ctrl, right-ctrl, right-option or right-command.
std::optional<OverlayKey> ParseOverlayKey(std::string_view name);

std::string_view OverlayKeyName(OverlayKey key);

// The key's name as shown to the user (e.g. "Right Option").
const char *OverlayKeyLabel(OverlayKey key);

// True for runs that must be repeatable (scripts, golden files, traces) or that
// don't follow real time (--unthrottled): the guest clock then starts from a fixed
// date and counts ticks, instead of showing the host's.
bool NeedsFixedClock(const LaunchConfig &launch);

// Parse command-line arguments into a LaunchConfig.
LaunchConfig ParseCommandLine(int argc, char *argv[]);

// Convert LaunchConfig → MachineConfig (applies overrides on top of model defaults).
MachineConfig BuildMachineConfig(const LaunchConfig &launch);

// Why this model can't have a screen of this width, or empty if it can.
std::string ScreenProblem(MacModel model, uint16_t width, uint16_t height, uint32_t videoMemoryKB = 0);

// Convert LaunchConfig → EmulatorConfig (presentation/UX settings).
EmulatorConfig BuildEmulatorConfig(const LaunchConfig &launch);

// Print usage/help to stderr.
void PrintUsage(const char *progname);

// Parse a model name string (case-insensitive) to MacModel enum.
// Returns true on success.
bool ParseModelName(const std::string &name, MacModel &out);

// Return the canonical string name for a model (e.g. "MacPlus").
const char *ModelToString(MacModel model);

// Return the default ROM filename for a model (e.g. "MacPlus.ROM").  The 512K has that of the 128K.
const char *DefaultRomFileName(MacModel model);

// Resolve ROM path: if romPath is set, return it; otherwise search
// CWD, romDir (if non-empty), and CWD/roms/ for the model's default ROM filename.
// Returns empty string if not found.
std::string ResolveRomPath(const std::string &romPath, MacModel model,
						   const std::string &romDir = {});

// Forward declaration
struct MacFileEntry;

// Convert a parsed .mac file entry into a LaunchConfig.
LaunchConfig LaunchConfigFromMacEntry(const MacFileEntry &entry, std::string_view dataDir);
