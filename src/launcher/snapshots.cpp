/*
	snapshots.cpp
*/

#include "launcher/snapshots.h"
#include "config/mac_file.h"
#include "launcher/learned_systems.h"
#include <cstdio>
#include <filesystem>
#include <fstream>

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

} // namespace

std::string SnapshotPathFor(std::string_view macPath)
{
	const std::string dir = UserDataDir();
	if (dir.empty() || macPath.empty()) return {};
	const std::string key = CanonicalMacPath(macPath);
	char hash[16];
	std::snprintf(hash, sizeof(hash), "%08x", fnv1a(key));
	return dir + "/snapshots/" + fs::path(key).stem().string() + "-" + hash + ".png";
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
	const std::string tmp = path + ".partial";
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		out.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
		if (!out) return false;
	}
	fs::rename(tmp, path, ec);
	return !ec;
}

bool RemoveSnapshot(std::string_view macPath)
{
	const std::string path = SnapshotPathFor(macPath);
	if (path.empty()) return false;
	std::error_code ec;
	fs::remove(path, ec);
	return !ec;
}
