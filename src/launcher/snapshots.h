/*
	snapshots.h

	Launcher icon snapshots: a picture of the guest screen that the user
	chose (Ctrl panel, Screenshot ▾ › Use as launcher icon), shown in the
	machine's launcher icon instead of the stylised desktop.

	In the machine's folder, as icon.png.  For a plain .mac file, or a template
	that is tried: <UserDataDir>/snapshots/<name>-<hash of its path>.png.
*/

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Where the snapshot of a machine goes, or empty if there is no user directory.
std::string SnapshotPathFor(std::string_view macPath);

// The picture to show: the snapshot, or the one that a template comes with.  Empty if
// there is none.
std::string IconPathFor(std::string_view macPath);

// The same for a path every time, whatever way it is written: 8 hexadecimal digits.
std::string HashOfPath(std::string_view path);

bool HasSnapshot(std::string_view macPath);

// Writes the PNG bytes as the machine's snapshot.  False on error.
bool SaveSnapshot(std::string_view macPath, const std::vector<uint8_t> &png);

// Deletes the snapshot, if any.  False on error.
bool RemoveSnapshot(std::string_view macPath);
