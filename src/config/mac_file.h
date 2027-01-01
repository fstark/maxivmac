/*
	mac_file.h

	.mac file parser, directory scanner, and validator.
	Part of the Model & Macintosh feature.
*/

#pragma once

#include "core/emulator_config.h"
#include "core/machine_config.h"
#include "devices/port_forward.h"
#include "launcher/machine_picture.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/* A disk image, as it is written in the file: see ResolveMacPath() */
struct MacDrive
{
	std::string image;
	bool keepChanges = true;
	bool operator==(const MacDrive &) const = default;
};

struct MacScsiDevice
{
	enum class Type
	{
		Disk,
		Cdrom,
		DaynaPort // an Ethernet card
	};
	Type type = Type::Disk;
	std::string image; // none for a card, and for a CD-ROM drive without a disc
	bool keepChanges = true;
	bool operator==(const MacScsiDevice &) const = default;
};

struct MacFileEntry
{
	// Identity
	std::string name;
	std::string description;
	std::string filePath; // the .mac folder, or a plain .mac file
	std::string folder;	  // the same for a folder, empty for a plain file

	// Model
	MacModel model = MacModel::II;

	// Disks (first = boot disk)
	std::vector<MacDrive> drives;
	// The other floppies and CDs of this Mac, which aren't in a drive when it starts
	std::vector<MacDrive> box;
	bool insertsAskedDisk = true; // "Please insert the disk": the Mac gets it from the box

	// By ID.  7 is the Mac.
	std::array<std::optional<MacScsiDevice>, 7> scsi;

	// Network
	bool ethernet = false; // for our own Ethernet driver
	std::vector<PortForward> forwardedPorts;

	// Shared drives
	std::vector<std::string> sharedDirs;

	// Serial
	std::string serialA;

	// Case drawn in the launcher (cosmetic; default comes from the model)
	std::optional<CaseId> caseId;

	// Overrides (0 = use model default)
	uint32_t memoryKB = 0;
	uint32_t driveCount = 0;
	uint16_t screenW = 0;
	uint16_t screenH = 0;
	std::optional<uint8_t> screenDepth; // what the Mac starts in: the System then has its own setting
	bool multipleScan = false;			// a monitor with every size: the Mac chooses
	bool isMonitorGray = false;			// it shows only how bright a color is
	uint32_t videoMemoryKB = 0;			// on the card of a Mac II, or in an LC
	std::optional<uint8_t> speed;
	std::optional<OverlayKey> overlayKey;

	// Raw file content (for display in launcher)
	std::string rawContent;
	std::vector<std::string> unknownFields; // such as "screen.depth": ignored, with a warning

	// Validation status (populated by ValidateMacEntry)
	bool romAvailable = false;
	std::string romPath;
	bool allDisksAvailable = false;
	bool screenPossible = true;
	std::string validationError;
};

// Parse a machine: a .mac folder with a machine.json, or a plain .mac file with the
// same JSON.  Returns true on parse success.  On parse failure, sets errorOut.
bool ParseMacFile(std::string_view path, MacFileEntry &out, std::string &errorOut);

// A folder or a plain file named .mac: a machine, not a disk or a folder to share.
bool IsMachinePath(std::string_view path);

// Parse from a string buffer (for testing). path is informational only.
bool ParseMacFileFromString(std::string_view content, std::string_view path, MacFileEntry &out,
							std::string &errorOut);

// The JSON of a machine: in its folder, or the plain file itself.
std::string MachineJsonPath(std::string_view macPath);

// Scan a directory for .mac folders and files, parse each, return all entries by name.
std::vector<MacFileEntry> ScanMacDirectory(std::string_view dirPath);

// Validate ROM and disk availability, and the screen, for a single entry.
// The same image twice is only possible if nothing is written to it.  Empty if all is well.
std::string TwiceProblem(const MacFileEntry &entry, std::string_view dataDir);
void ValidateMacEntry(MacFileEntry &entry, std::string_view dataDir);

// The number of colors of a screenDepth: 2, 4, 16, 256, 32768 or 16777216
uint32_t ColorsOfDepth(uint8_t screenDepth);

// "disk", "cdrom" or "daynaport"
const char *ScsiTypeName(MacScsiDevice::Type type);
// Whether maxivmac has a SCSI bus for this model
bool HasScsi(MacModel model);
// "7.1.hfs" of "disks/7.1.hfs"
std::string ImageName(std::string_view image);

// Resolve a path from a .mac file value.
//   @path  → dataDir/path   (@ = data directory root)
//   /abs   → /abs           (absolute, used as-is)
//   rel    → folder/rel     (from the machine's folder; a plain file has none, so its
//                            relative paths start from the current directory)
// A template that doesn't have the file uses the one of SharedByTemplates().
std::string ResolveMacPath(std::string_view dataDir, std::string_view raw,
						   std::string_view folder = {});

// Resolve the data/ directory (recognized by data/debug/traps.def).
// Searches, in order:
//   1. the --datadir override (only it, if set)
//   2. <appParent>/data/
//   3. relative to the executable: <exe>/data, <exe>/../Resources/data
//      (macOS bundle), <exe>/../share/maxivmac/data, <exe>/../../data
//      (dev build in bld/<preset>/)
//   4. CWD/data/
// Returns an absolute path, or an empty string if not found.
std::string ResolveDataDir(std::string_view appParent);

// The places ResolveDataDir looks, in order (for error messages).
std::vector<std::string> DataDirCandidates(std::string_view appParent);

// Set by --datadir.  Resets the DataDir() cache.
void SetDataDirOverride(std::string dir);

// Cached ResolveDataDir("").  Empty if not found.
const std::string &DataDir();

// DataDir() + "/" + rel, e.g. DataPath("debug/traps.def").
std::string DataPath(std::string_view rel);

/* ── Where machines are ────────────────────────────────────────────────────
   See docs/specs/MACHINES.md.  The user's own are in the user data directory.
   Templates come with maxivmac and never change, so they share their disks: "disks/7.1.hfs"
   in a template can be templates/disks/7.1.hfs.  A copy of the template has its own.
   The other disks of an installed app never change either. */

// True if dataDir belongs to an installed app (has the ".installed" marker).
bool DataDirIsInstalled(std::string_view dataDir);

// Per-user data directory: ~/Library/Application Support/maxivmac (macOS),
// $XDG_DATA_HOME/maxivmac or ~/.local/share/maxivmac, %APPDATA%\maxivmac.
std::string UserDataDir();
void SetUserDataDirOverride(std::string dir); // tests

// The user's machines, or empty if there is no user data directory.  May not exist yet.
std::string MachinesDir();
// In the data directory, or beside the executable of a development build.
std::string TemplatesDir();
bool IsTemplate(std::string_view macPath);
// The file that all templates share under this relative path.  Empty if there is none.
std::string SharedByTemplates(std::string_view path);

// True for a disk that comes with maxivmac: never to be written.
bool IsShippedDisk(const std::string &path);

// The disk with the INIT and the tools, for every Mac.  See docs/features/TOOL_DISK.md.
std::string ToolDiskPath();
// Whatever way the path is written.  False for a copy of it.
bool IsToolDisk(const std::string &path);
