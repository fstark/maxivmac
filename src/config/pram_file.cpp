/*
	pram_file.cpp
*/

#include "config/pram_file.h"
#include "config/mac_file.h"
#include "storage/atomic_file.h"

#include <fstream>
#include <string_view>

namespace fs = std::filesystem;

fs::path PramPathFor(const std::string &macPath, MacModel model)
{
	std::error_code ec;
	if (macPath.empty() || IsTemplate(macPath) || !fs::is_directory(macPath, ec)) return {};
	return fs::path(macPath) / ("pram-" + std::string(ModelDefFor(model)->slug) + ".bin");
}

std::optional<Pram> ReadPram(const fs::path &path)
{
	std::error_code ec;
	Pram pram;
	if (path.empty() || fs::file_size(path, ec) != pram.size() || ec) return std::nullopt;
	std::ifstream in(path, std::ios::binary);
	if (!in.read(reinterpret_cast<char *>(pram.data()), pram.size())) return std::nullopt;
	return pram;
}

std::error_code WritePram(const fs::path &path, const Pram &pram)
{
	return storage::ReplaceFile(path, {reinterpret_cast<const char *>(pram.data()), pram.size()});
}
