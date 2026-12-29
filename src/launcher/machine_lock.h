/*
	machine_lock.h — which process runs a machine

	A locked file in <UserDataDir>/running, with the ID of the process.  The lock ends with it.
	See docs/specs/machines/DESIGN.md.
*/

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// Makes this process the one that runs the machine, until it ends.  False if another one
// does.  A process can only have one machine: another claim gives up the first.
bool ClaimMachine(const std::string &macPath);

// The process that runs the machine, if it is on
std::optional<int> RunningMac(const std::string &macPath);

/* ── For running_macs.cpp ─────────────────────────────── */

int ProcessID(); // ours
std::filesystem::path RunningFolder();
std::string ReadSmallFile(const std::filesystem::path &path); // empty if it can't be read
std::optional<int> ParseID(std::string_view text);
