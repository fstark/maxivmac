/*
	machine_folder.h — the user's machines, as folders: copy, rename, delete

	All of them are for a machine that is off, and refuse if one of its disks is in use.  What a crash left for
	the disks inside is added to them first, as it is tied to where they are.  A problem comes
	back as a sentence for the user.
*/

#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <vector>

using MachineResult = std::expected<std::string, std::string>; // its path, or the problem

// Why a machine can't have this name, or an empty string.  It is the name of a folder, on
// any system, as machines can be moved.
std::string WhyNotAMachineName(std::string_view name);

// The name, or the first of "name 2", "name 3" that no machine of the user has
std::string FreeMachineName(const std::string &name);

// A copy of a folder, with the disks inside it, in the user's machines.  A plain file becomes
// a folder.
MachineResult CopyMachine(const std::string &from, const std::string &name);
// A new one, with this machine.json
MachineResult CreateMachine(const std::string &name, const std::string &json);
MachineResult RenameMachine(const std::string &path, const std::string &name);
// The first alpha kept what the Mac wrote in copies of its two disks, in the user data
// directory.  Moves each into a machine of the user, and returns their paths.
std::vector<std::string> AdoptOldDisks();

// For tests: a folder instead of the Trash of the user
void SetTrash(std::string folder);
// To the Trash.  The disks that are elsewhere stay.
std::string TrashMachine(const std::string &path);
