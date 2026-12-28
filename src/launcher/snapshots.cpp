/*
	snapshots.cpp
*/

#include "launcher/snapshots.h"
#include "config/mac_file.h"
#include "launcher/learned_systems.h"
#include "storage/atomic_file.h"
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace
{

// FNV-1a: stable across runs and platforms, unlike std::hash.
uint32_t fnv1a(std::string_view s)
{
	uint32_t h = 2166136261u;
	for (unsigned char c : s)
	{
		h ^= c;
		h *= 16777619u;
	}
	return h;
}

/* icon.png in the folder, or empty for a plain .mac file */
std::string iconInFolder(std::string_view macPath)
{
	std::error_code ec;
	const fs::path folder(macPath);
	return fs::is_directory(folder, ec) ? (folder / "icon.png").string() : std::string{};
}

} // namespace

std::string HashOfPath(std::string_view path)
{
	char hash[16];
	std::snprintf(hash, sizeof(hash), "%08x", fnv1a(CanonicalMacPath(path)));
	return hash;
}

std::string SnapshotPathFor(std::string_view macPath)
{
	if (macPath.empty()) return {};
	if (const std::string icon = iconInFolder(macPath); !icon.empty() && !IsTemplate(macPath))
		return icon;
	const std::string dir = UserDataDir();
	if (dir.empty()) return {};
	const std::string name = fs::path(CanonicalMacPath(macPath)).stem().string();
	return dir + "/snapshots/" + name + "-" + HashOfPath(macPath) + ".png";
}

std::string IconPathFor(std::string_view macPath)
{
	if (HasSnapshot(macPath)) return SnapshotPathFor(macPath);
	const std::string icon = iconInFolder(macPath);
	std::error_code ec;
	return !icon.empty() && fs::is_regular_file(icon, ec) ? icon : std::string{};
}

bool HasSnapshot(std::string_view macPath)
{
	const std::string path = SnapshotPathFor(macPath);
	std::error_code ec;
	return !path.empty() && fs::is_regular_file(path, ec);
}

bool SaveSnapshot(std::string_view macPath, const std::vector<uint8_t> &png)
{
	const std::string path = SnapshotPathFor(macPath);
	if (path.empty() || png.empty()) return false;
	std::error_code ec;
	fs::create_directories(fs::path(path).parent_path(), ec);
	return !storage::ReplaceFile(path, {reinterpret_cast<const char *>(png.data()), png.size()});
}

bool RemoveSnapshot(std::string_view macPath)
{
	const std::string path = SnapshotPathFor(macPath);
	if (path.empty()) return false;
	std::error_code ec;
	fs::remove(path, ec);
	return !ec;
}
