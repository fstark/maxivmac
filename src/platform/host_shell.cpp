/*
	host_shell.cpp — see platform_macos.mm for macOS
*/

#include "platform/host_shell.h"

#if defined(_WIN32)

#include <filesystem>
#include <windows.h>
#include <shellapi.h>

std::string MoveToTrash(const std::string &path)
{
	std::wstring from = std::filesystem::absolute(path).wstring();
	from.push_back(L'\0'); // a list, that ends with an empty one
	SHFILEOPSTRUCTW op = {};
	op.wFunc = FO_DELETE;
	op.pFrom = from.c_str();
	/* It asks before deleting for good what the Recycle Bin can't take */
	op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_NOERRORUI;
	const int error = SHFileOperationW(&op);
	if (error == 0 && !op.fAnyOperationsAborted) return {};
	return "Windows refused, with error " + std::to_string(error);
}

void LetComeToFront(int processID)
{
	AllowSetForegroundWindow(static_cast<DWORD>(processID));
}

void RevealFile(const std::string &path)
{
	const std::wstring arguments = L"/select,\"" + std::filesystem::absolute(path).wstring() + L"\"";
	ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

void OpenFolder(const std::string &path)
{
	const std::wstring folder = std::filesystem::absolute(path).wstring();
	ShellExecuteW(nullptr, L"explore", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenInTextEditor(const std::string &path)
{
	const std::wstring arguments = L"\"" + std::filesystem::absolute(path).wstring() + L"\"";
	ShellExecuteW(nullptr, L"open", L"notepad.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

#elif !defined(__APPLE__)

#include "storage/atomic_file.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>

namespace fs = std::filesystem;

/* As in a URL */
static std::string Escaped(const std::string &path)
{
	std::string out;
	for (const unsigned char c : path)
	{
		const bool isPlain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
							 (c >= 'a' && c <= 'z') || std::string_view("/-_.~").contains(c);
		char hex[4];
		std::snprintf(hex, sizeof(hex), "%%%02X", c);
		out += isPlain ? std::string(1, static_cast<char>(c)) : hex;
	}
	return out;
}

/* The trash of the user's home, from the FreeDesktop.org specification */
std::string MoveToTrash(const std::string &path)
{
	const char *xdg = std::getenv("XDG_DATA_HOME");
	const char *home = std::getenv("HOME");
	if (!(xdg && xdg[0]) && !home) return "there is no home folder";
	const fs::path trash = (xdg && xdg[0] ? fs::path(xdg) : fs::path(home) / ".local/share") / "Trash";

	std::error_code ec;
	const fs::path from = fs::absolute(path, ec);
	fs::create_directories(trash / "files", ec);
	fs::create_directories(trash / "info", ec);
	fs::path name = from.filename();
	const auto infoOf = [&] { return trash / "info" / (name.string() + ".trashinfo"); };
	for (int i = 2; fs::exists(trash / "files" / name, ec) || fs::exists(infoOf(), ec); i++)
		name = from.stem().string() + "." + std::to_string(i) + from.extension().string();

	char date[32];
	const std::time_t now = std::time(nullptr);
	std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", std::localtime(&now));
	ec = storage::ReplaceFile(infoOf(), "[Trash Info]\nPath=" + Escaped(from.string()) +
											"\nDeletionDate=" + date + "\n");
	if (ec) return ec.message();
	fs::rename(from, trash / "files" / name, ec);
	if (!ec) return {};
	const std::string reason = ec.message();
	fs::remove(infoOf(), ec);
	return reason;
}

void LetComeToFront(int) {} // the window manager decides

/* The desktop chooses the program */
static void Open(const fs::path &path)
{
	std::error_code ec;
	SDL_OpenURL(("file://" + Escaped(fs::absolute(path, ec).string())).c_str());
}

void RevealFile(const std::string &path)
{
	Open(fs::path(path).parent_path());
}

void OpenFolder(const std::string &path)
{
	Open(path);
}

void OpenInTextEditor(const std::string &path)
{
	Open(path);
}

#endif
