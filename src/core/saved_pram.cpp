/*
	saved_pram.cpp
*/

#include "core/saved_pram.h"
#include "config/pram_file.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "devices/rtc.h"

#include <cstdio>
#include <cstdlib>

static constexpr int kTicksOfQuiet = 30; // the Mac often writes many bytes in a row

static std::filesystem::path s_path; // where it was read from, or saved
static uint32_t s_savedChanges = 0, s_seenChanges = 0;
static int s_quietTicks = 0;

/* It changes when "Keep this Mac" makes a machine of a template */
static std::filesystem::path CurrentPath()
{
	const LaunchConfig &config = GetLaunchConfig();
	if (!config.pramPath.empty()) return config.pramPath;
	if (config.discardDisks) return {};
	return PramPathFor(config.macFilePath, config.model);
}

static void Save()
{
	const std::filesystem::path path = CurrentPath();
	if (PramChanges() == s_savedChanges && path == s_path) return;
	s_savedChanges = PramChanges();
	s_path = path;
	if (path.empty()) return;
	if (const std::error_code ec = WritePram(path, CurrentPram()))
		std::fprintf(stderr, "The PRAM can't be saved in %s: %s\n", path.string().c_str(), ec.message().c_str());
}

void LoadPram()
{
	s_path = CurrentPath();
	if (const auto pram = ReadPram(s_path)) SetPram(*pram);
	s_savedChanges = s_seenChanges = PramChanges();
	static const bool s_isRegistered = std::atexit(Save) == 0;
	(void)s_isRegistered;
}

void SavePramAfterChange()
{
	if (PramChanges() != s_seenChanges)
	{
		s_seenChanges = PramChanges();
		s_quietTicks = 0;
	}
	else if (++s_quietTicks == kTicksOfQuiet)
	{
		s_quietTicks = 0;
		Save();
	}
}

void PramWentBack()
{
	s_savedChanges = PramChanges() - 1;
}
