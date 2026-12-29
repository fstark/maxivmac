/*
	exe_path.cpp — Location of the running executable.
*/

#include "util/exe_path.h"

#include <filesystem>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <cstdint>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace fs = std::filesystem;

static fs::path ExecutablePath()
{
#if defined(_WIN32)
	std::vector<wchar_t> buf(MAX_PATH);
	for (;;)
	{
		DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
		if (n == 0) return {};
		if (n < buf.size()) return fs::path(std::wstring(buf.data(), n));
		buf.resize(buf.size() * 2);
	}
#elif defined(__APPLE__)
	uint32_t size = 0;
	_NSGetExecutablePath(nullptr, &size);
	std::vector<char> buf(size + 1);
	if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
	return fs::path(buf.data());
#elif defined(__linux__)
	std::vector<char> buf(4096);
	ssize_t n = readlink("/proc/self/exe", buf.data(), buf.size() - 1);
	if (n <= 0) return {};
	return fs::path(std::string(buf.data(), static_cast<size_t>(n)));
#else
	return {};
#endif
}

std::string ExecutableFile()
{
	fs::path exe = ExecutablePath();
	if (exe.empty()) return {};
	std::error_code ec;
	fs::path canon = fs::canonical(exe, ec);
	if (ec) canon = exe;
	return canon.string();
}

std::string ExecutableDir()
{
	return fs::path(ExecutableFile()).parent_path().string();
}
