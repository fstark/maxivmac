/*
	running_macs.cpp
*/

#include "launcher/running_macs.h"
#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "launcher/snapshots.h"
#include "platform/host_shell.h"
#include "storage/atomic_file.h"
#include "storage/host_file.h"
#include "util/exe_path.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using storage::HostFile;
using namespace std::chrono_literals;

static int ProcessID()
{
#ifdef _WIN32
	return _getpid();
#else
	return getpid();
#endif
}

static fs::path RunningFolder()
{
	return fs::path(UserDataDir()) / "running";
}

static fs::path LockPath(const std::string &macPath)
{
	return RunningFolder() / (HashOfPath(macPath) + ".lock");
}

static fs::path RequestPath(int processID, MacRequest request)
{
	return RunningFolder() /
		   (std::to_string(processID) + (request == MacRequest::Edit ? ".edit" : ".show"));
}

static std::string ReadAll(const fs::path &path)
{
	std::ifstream in(path, std::ios::binary);
	std::ostringstream text;
	if (in) text << in.rdbuf();
	return text.str();
}

/* ── For the process of a Mac ─────────────────────────── */

bool ClaimMachine(const std::string &macPath)
{
	static std::optional<HostFile> s_lock;
	std::error_code ec;
	fs::create_directories(RunningFolder(), ec);
	const fs::path path = LockPath(macPath);
	/* A launcher that looks whether the Mac is on has the file for an instant */
	for (int i = 0; i < 20; i++, std::this_thread::sleep_for(20ms))
	{
		auto file = HostFile::open(path, HostFile::Access::ReadWrite, HostFile::Lock::Exclusive);
		if (!file && file.error() == std::errc::no_such_file_or_directory)
			file = HostFile::open(path, HostFile::Access::CreateNew, HostFile::Lock::Exclusive);
		if (!file && !storage::IsInUse(file.error())) return true; // the disks have locks too
		if (!file) continue;
		const std::string id = std::to_string(ProcessID()) + "\n";
		(void)file->resize(0);
		(void)file->write(0, {reinterpret_cast<const uint8_t *>(id.data()), id.size()});
		s_lock = std::move(*file);
		return true;
	}
	return false;
}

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

static std::optional<int> ParseID(std::string_view text)
{
	int id = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
	return error == std::errc{} && id > 0 ? std::optional(id) : std::nullopt;
}

std::optional<int> RunningMac(const std::string &macPath)
{
	const fs::path path = LockPath(macPath);
	const auto file = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::Shared);
	if (file || !storage::IsInUse(file.error())) return std::nullopt;
	return ParseID(ReadAll(path)).value_or(0);
}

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
	const std::string text = ReadAll(report_);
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
