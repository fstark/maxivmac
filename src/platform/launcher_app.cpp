/*
	launcher_app.cpp
*/

#include "platform/launcher_app.h"
#include "config/mac_file.h"
#include "config/machine_folder.h"
#include "launcher/running_macs.h"
#include "platform/desk_window.h"
#include "platform/imgui_launcher.h"
#include "platform/ui_script.h"
#include "util/exit_status.h"
#include "util/stop_signal.h"

#include <SDL3/SDL.h>
#include <cstdio>

/* The user's machines first, then those of a checkout, then the templates */
static std::vector<MacFileEntry> AllMachines(const std::string &dataDir)
{
	std::vector<MacFileEntry> entries = ScanMacDirectory(MachinesDir());
	for (auto &e : ScanMacDirectory(dataDir + "/macs"))
		entries.push_back(std::move(e));
	for (auto &e : ScanMacDirectory(TemplatesDir()))
	{
		e.page = "templates";
		entries.push_back(std::move(e));
	}
	for (auto &e : entries)
		ValidateMacEntry(e, dataDir);
	return entries;
}

namespace
{
class LauncherApp
{
public:
	explicit LauncherApp(const std::vector<std::string> &options) : options_(options) {}
	int run();

private:
	void handleEvents();
	void startOrShow(const std::string &macPath);
	void pollStarting();

	const std::vector<std::string> &options_;
	DeskWindow window_;
	Launcher launcher_;
	std::vector<StartingMac> starting_;
	bool isDone_ = false;
};
} // namespace

void LauncherApp::handleEvents()
{
	SDL_Event event;
	while (SDL_PollEvent(&event))
	{
		window_.handleEvent(event);
		if (event.type == SDL_EVENT_QUIT) isDone_ = true;
		/* Also a double-click on a machine, on macOS */
		if (event.type == SDL_EVENT_DROP_FILE && event.drop.data && IsMachinePath(event.drop.data))
			startOrShow(event.drop.data);
	}
}

void LauncherApp::startOrShow(const std::string &macPath)
{
	if (const auto processID = RunningMac(macPath))
		AskMac(*processID, MacRequest::Show);
	else
		starting_.push_back(StartingMac::start(macPath, options_));
}

void LauncherApp::pollStarting()
{
	std::vector<StartingMac> failed;
	std::erase_if(starting_,
				  [&](StartingMac &mac)
				  {
					  const auto state = mac.poll();
					  if (state == StartingMac::State::Starting) return false;
					  if (state == StartingMac::State::Runs)
						  AskMac(mac.processID(), MacRequest::Show);
					  else
						  failed.push_back(mac);
					  return true;
				  });
	for (const StartingMac &mac : failed)
		if (!mac.problem().empty())
			ShowBox(window_.sdl(), "Cannot start", mac.problem().c_str());
}

int LauncherApp::run()
{
	if (const std::string problem = window_.open("maxivmac", 700, 500, UiScript::get().isActive()); !problem.empty())
	{
		fprintf(stderr, "Error: no window: %s\n", problem.c_str());
		return kExitCannotStart;
	}
	launcher_.init(AllMachines(DataDir()));
	while (!isDone_)
	{
		ExitIfStopped();
		handleEvents();
		window_.beginFrame();
		launcher_.loadTextures();
		launcher_.draw();
		window_.endFrame();
		if (const MacFileEntry *mac = launcher_.selectedMac()) startOrShow(mac->filePath);
		pollStarting();
		SDL_Delay(8);
	}
	return 0;
}

int RunLauncher(const std::vector<std::string> &options)
{
	if (DataDir().empty())
	{
		fprintf(stderr, "Error: maxivmac data directory not found (use --datadir=DIR). Looked in:\n");
		for (const auto &candidate : DataDirCandidates(""))
			fprintf(stderr, "  %s\n", candidate.c_str());
		return kExitCannotStart;
	}
	SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "0");
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return kExitCannotStart;
	}
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
	if (DataDirIsInstalled(DataDir())) (void)AdoptOldDisks();
	const int status = LauncherApp(options).run();
	SDL_Quit();
	return status;
}
