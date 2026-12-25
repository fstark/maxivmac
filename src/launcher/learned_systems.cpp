/*
	learned_systems.cpp
*/

#include "launcher/learned_systems.h"
#include "config/mac_file.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

std::string CanonicalMacPath(std::string_view macPath)
{
	std::error_code ec;
	fs::path p = fs::weakly_canonical(fs::path(macPath), ec);
	return ec ? std::string(macPath) : p.string();
}

namespace
{

bool writeAll(const std::string &file, const LearnedSystems &systems)
{
	std::error_code ec;
	fs::create_directories(fs::path(file).parent_path(), ec);
	const std::string tmp = file + ".partial";
	{
		std::ofstream out(tmp, std::ios::trunc);
		if (!out) return false;
		for (const auto &[path, bcd] : systems)
		{
			char hex[8];
			std::snprintf(hex, sizeof(hex), "%04X", bcd);
			out << hex << ' ' << path << '\n';
		}
		if (!out) return false;
	}
	fs::rename(tmp, file, ec);
	return !ec;
}

} // namespace

std::string LearnedSystemsPath()
{
	const std::string dir = UserDataDir();
	return dir.empty() ? std::string{} : dir + "/learned-systems.txt";
}

LearnedSystems LoadLearnedSystems(std::string_view file)
{
	LearnedSystems systems;
	std::ifstream in{std::string(file)};
	std::string line;
	while (std::getline(in, line))
	{
		const auto space = line.find(' ');
		if (space != 4 || line.size() <= 5) continue;
		const std::string digits = line.substr(0, 4); // end points into this
		char *end = nullptr;
		const unsigned long bcd = std::strtoul(digits.c_str(), &end, 16);
		if (*end != '\0' || bcd == 0) continue;
		systems[line.substr(5)] = static_cast<uint16_t>(bcd);
	}
	return systems;
}

bool RememberSystemVersion(std::string_view file, std::string_view macPath, uint16_t bcd)
{
	if (file.empty() || macPath.empty() || bcd == 0) return false;
	LearnedSystems systems = LoadLearnedSystems(file);
	uint16_t &slot = systems[CanonicalMacPath(macPath)];
	if (slot == bcd) return true;
	slot = bcd;
	return writeAll(std::string(file), systems);
}

uint16_t LearnedSystemVersion(const LearnedSystems &systems, std::string_view macPath)
{
	const auto it = systems.find(CanonicalMacPath(macPath));
	return it == systems.end() ? 0 : it->second;
}
