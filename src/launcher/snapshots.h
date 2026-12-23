/*
	snapshots.h

	Launcher icon snapshots: a picture of the guest screen that the user
	chose (Ctrl panel, Screenshot ▾ › Use as launcher icon), shown in the
	machine's launcher icon instead of the stylised desktop.

	Stored as <UserDataDir>/snapshots/<.mac name>-<hash of its path>.png.
*/

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Snapshot file for a .mac file, or empty if there is no user directory.
std::string SnapshotPathFor(std::string_view macPath);

bool HasSnapshot(std::string_view macPath);

// Writes the PNG bytes as the .mac file's snapshot.  False on error.
bool SaveSnapshot(std::string_view macPath, const std::vector<uint8_t> &png);

// Deletes the snapshot, if any.  False on error.
bool RemoveSnapshot(std::string_view macPath);
