/*
	state_file.cpp
*/

#include "launcher/state_file.h"
#include "config/mac_file.h"
#include "launcher/learned_systems.h"
#include "storage/atomic_file.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

/* Empty for a plain .mac file */
static std::string StatePath(std::string_view macPath)
{
	const fs::path json = MachineJsonPath(macPath);
	return json == fs::path(macPath) ? std::string{} : (json.parent_path() / "state.json").string();
}

static Json Load(const std::string &path)
{
	std::ifstream in(path);
	Json state = in ? Json::parse(in, nullptr, false) : Json::object();
	return state.is_object() ? state : Json::object();
}

std::string SystemVersionText(uint16_t bcd)
{
	if (bcd == 0) return {};
	char text[16];
	const int patch = bcd & 0x0F;
	std::snprintf(text, sizeof(text), patch ? "%x.%x.%x" : "%x.%x", bcd >> 8, (bcd >> 4) & 0x0F,
				  patch);
	return text;
}

uint16_t ParseSystemVersion(std::string_view text)
{
	unsigned major = 0, minor = 0, patch = 0;
	const std::string copy(text);
	const int found = std::sscanf(copy.c_str(), "%2x.%1x.%1x", &major, &minor, &patch);
	return found < 2 ? 0 : static_cast<uint16_t>(major << 8 | minor << 4 | patch);
}

uint16_t KnownSystemVersion(std::string_view macPath)
{
	if (const std::string path = StatePath(macPath); !path.empty())
	{
		const Json state = Load(path);
		const auto it = state.find("systemVersion");
		if (it != state.end() && it->is_string())
			if (const uint16_t bcd = ParseSystemVersion(it->get<std::string>())) return bcd;
	}
	return LearnedSystemVersion(LoadLearnedSystems(LearnedSystemsPath()), macPath);
}

void NoteSystemVersion(std::string_view macPath, uint16_t bcd)
{
	if (bcd == 0) return;
	const std::string path = StatePath(macPath);
	if (path.empty() || IsTemplate(macPath))
	{
		RememberSystemVersion(LearnedSystemsPath(), macPath, bcd);
		return;
	}
	Json state = Load(path);
	const std::string text = SystemVersionText(bcd);
	if (const auto it = state.find("systemVersion"); it != state.end() && *it == text) return;
	state["systemVersion"] = text;
	(void)storage::ReplaceFile(path, state.dump(2) + "\n"); // only the look of an icon
}
