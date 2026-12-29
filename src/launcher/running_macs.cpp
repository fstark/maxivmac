/*
	running_macs.cpp
*/

#include "launcher/running_macs.h"
#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "platform/host_shell.h"
#include "storage/atomic_file.h"
#include "util/exe_path.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

static fs::path RequestPath(int processID, MacRequest request)
{
	return RunningFolder() /
		   (std::to_string(processID) + (request == MacRequest::Edit ? ".edit" : ".show"));
}

/* ── For the process of a Mac ─────────────────────────── */

MacRequest TakeMacRequest()
{
	std::error_code ec;
	for (const MacRequest request : {MacRequest::Edit, MacRequest::Show})
		if (fs::remove(RequestPath(ProcessID(), request), ec)) return request;
	return MacRequest::None;
}

static constexpr const char *kStarted = "started";

/* One word on the first line, and the rest after it */
static bool Report(const std::string &text)
{
	static bool s_isDone = false;
	const std::string &path = GetLaunchConfig().reportPath;
	if (path.empty() || s_isDone) return false;
	s_isDone = true;
	return !storage::ReplaceFile(path, text);
}

bool ReportStarted()
{
	std::error_code ec; // from another process with the same ID, long ago
	for (const MacRequest request : {MacRequest::Edit, MacRequest::Show})
		fs::remove(RequestPath(ProcessID(), request), ec);
	return Report(std::string(kStarted) + "\n" + std::to_string(ProcessID()));
}

bool ReportProblem(const std::string &problem)
{
	return Report("problem\n" + problem);
}

/* ── For the launcher ─────────────────────────────────── */

void AskMac(int processID, MacRequest request)
{
	if (processID == 0) return;
	LetComeToFront(processID);
	(void)storage::ReplaceFile(RequestPath(processID, request), {});
}

/* On macOS, the Macs of the installed app are another app, or opening maxivmac would only
   bring a running Mac to the front */
static std::string MacExecutable()
{
	const fs::path helper = fs::path(ExecutableDir()) / ".." / "Helpers" / "Macintosh.app" /
							"Contents" / "MacOS" / "Macintosh";
	std::error_code ec;
	return fs::exists(helper, ec) ? fs::canonical(helper, ec).string() : ExecutableFile();
}

static std::string StartProcess(const std::vector<std::string> &arguments)
{
	std::vector<const char *> args;
	for (const std::string &argument : arguments)
		args.push_back(argument.c_str());
	args.push_back(nullptr);

	const SDL_PropertiesID options = SDL_CreateProperties();
	SDL_SetPointerProperty(options, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args.data());
	/* It goes on without us, and closing our terminal doesn't stop it */
	SDL_SetBooleanProperty(options, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#ifndef _WIN32
	SDL_SetNumberProperty(options, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_INHERITED);
#endif
	SDL_Process *process = SDL_CreateProcessWithProperties(options);
	SDL_DestroyProperties(options);
	if (!process) return SDL_GetError();
	SDL_DestroyProcess(process); // not the process itself
	return {};
}

StartingMac StartingMac::start(const std::string &macPath, const std::vector<std::string> &options)
{
	static int s_count = 0;
	std::error_code ec;
	fs::create_directories(RunningFolder(), ec);

	StartingMac mac;
	mac.macPath_ = macPath;
	mac.started_ = std::chrono::steady_clock::now();
	mac.report_ = (RunningFolder() / (std::to_string(ProcessID()) + "-" + std::to_string(++s_count) +
									  ".start"))
					  .string();
	fs::remove(mac.report_, ec);

	std::vector<std::string> arguments = {MacExecutable()};
	arguments.insert(arguments.end(), options.begin(), options.end());
	arguments.push_back("--datadir=" + DataDir());
	arguments.push_back("--report-to=" + mac.report_);
	arguments.push_back(macPath);
	const std::string error = StartProcess(arguments);
	if (error.empty()) return mac;
	mac.problem_ = "maxivmac can't start it: " + error + ".";
	mac.state_ = State::Failed;
	return mac;
}

StartingMac::State StartingMac::poll()
{
	/* Questions about its disks can take the user a while, so this one is only for a process
	   that ended without a word */
	static constexpr auto kPatience = 60s;
	if (state_ != State::Starting) return state_;
	const std::string text = ReadSmallFile(report_);
	if (text.empty())
	{
		if (std::chrono::steady_clock::now() - started_ < kPatience) return state_;
		problem_ = "It doesn't answer.";
		return state_ = State::Failed;
	}
	std::error_code ec;
	fs::remove(report_, ec);
	const size_t line = std::min(text.find('\n'), text.size() - 1);
	if (text.starts_with(kStarted))
	{
		processID_ = ParseID(std::string_view(text).substr(line + 1)).value_or(0);
		return state_ = State::Runs;
	}
	problem_ = text.substr(line + 1);
	return state_ = State::Failed;
}
