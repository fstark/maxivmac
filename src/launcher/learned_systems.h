/*
	learned_systems.h

	Remembers the System version each .mac file last booted, as reported
	by the guest INIT, so the launcher can draw the right desktop in the
	machine's icon before any snapshot exists.  The user's machines that are
	folders have it in their state.json instead: see state_file.h.

	Stored in <UserDataDir>/learned-systems.txt, one line per .mac file:
	"<BCD version, 4 hex digits> <absolute .mac path>", e.g.
	"0608 /Users/me/maxivmac/data/macs/plus-608.mac".
*/

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

// The same .mac file reached by different relative paths gets one key.
std::string CanonicalMacPath(std::string_view macPath);

using LearnedSystems = std::map<std::string, uint16_t>; // .mac path → BCD version

// <UserDataDir>/learned-systems.txt, or empty if there is no user directory.
std::string LearnedSystemsPath();

// Missing or unreadable file: empty map.  Bad lines are skipped.
LearnedSystems LoadLearnedSystems(std::string_view file);

// Records (or updates) the version for a .mac file.  Returns false on a
// write error.  Does nothing if the version is already recorded.
bool RememberSystemVersion(std::string_view file, std::string_view macPath, uint16_t bcd);

// The recorded version for a .mac file, or 0.
uint16_t LearnedSystemVersion(const LearnedSystems &systems, std::string_view macPath);
