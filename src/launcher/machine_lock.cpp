/*
	machine_lock.cpp
*/

#include "launcher/machine_lock.h"
#include "config/mac_file.h"
#include "launcher/snapshots.h"
#include "storage/host_file.h"

#include <charconv>
#include <fstream>
#include <sstream>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using storage::HostFile;
using namespace std::chrono_literals;

int ProcessID()
{
#ifdef _WIN32
	return _getpid();
#else
	return getpid();
#endif
}

fs::path RunningFolder()
{
	return fs::path(UserDataDir()) / "running";
}

static fs::path LockPath(const std::string &macPath)
{
	return RunningFolder() / (HashOfPath(macPath) + ".lock");
}

std::string ReadSmallFile(const fs::path &path)
{
	std::ifstream in(path, std::ios::binary);
	std::ostringstream text;
	if (in) text << in.rdbuf();
	return text.str();
}

std::optional<int> ParseID(std::string_view text)
{
	int id = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
	return error == std::errc{} && id > 0 ? std::optional(id) : std::nullopt;
}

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

std::optional<int> RunningMac(const std::string &macPath)
{
	const fs::path path = LockPath(macPath);
	const auto file = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::Shared);
	if (file || !storage::IsInUse(file.error())) return std::nullopt;
	return ParseID(ReadSmallFile(path)).value_or(0);
}
