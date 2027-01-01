/*
	machine_folder.cpp
*/

#include "config/machine_folder.h"
#include "config/mac_file.h"
#include "config/mac_file_write.h"
#include "launcher/machine_lock.h"
#include "platform/common/disk_image.h"
#include "platform/host_shell.h"
#include "storage/atomic_file.h"

#include <algorithm>
#include <filesystem>
#include <set>
#include <vector>

#ifdef __APPLE__
#include <sys/clonefile.h>
#endif

namespace fs = std::filesystem;

std::string WhyNotAMachineName(std::string_view name)
{
	static constexpr size_t kMaxLength = 200; // of 255 bytes, with room for what we add
	if (name.empty()) return "A Mac needs a name.";
	if (name.size() > kMaxLength) return "This name is too long.";
	if (name.front() == '.') return "A name can't start with a dot.";
	if (name.front() == ' ' || name.back() == ' ') return "A name can't start or end with a space.";
	const auto isRefused = [](unsigned char c)
	{ return c < ' ' || c == 0x7F || std::string_view("/\\:*?\"<>|").contains(static_cast<char>(c)); };
	if (std::ranges::any_of(name, isRefused)) return "A name can't have any of / \\ : * ? \" < > |";
	return {};
}

static fs::path FolderNamed(const std::string &name)
{
	return fs::path(MachinesDir()) / (name + ".mac");
}

std::string FreeMachineName(const std::string &name)
{
	/* Nor the old name of one that crashed, and was then renamed in the Finder: its changes
	   would be taken for those of the new one */
	const auto isTaken = [](const fs::path &folder)
	{
		std::error_code ec;
		return fs::exists(folder, ec) || AreChangesLeftFor(folder.string());
	};
	std::string free = name;
	for (int i = 2; isTaken(FolderNamed(free)); i++)
		free = name + " " + std::to_string(i);
	return free;
}

using LockedDisks = std::vector<storage::HostFile>;

/* What a machine says is in its folder: its disks, and the folders that it shares */
struct Contents
{
	std::set<fs::path> disks, shared;
};

static Contents ContentsOf(const fs::path &folder)
{
	Contents contents;
	MacFileEntry entry;
	std::string mistake;
	if (!ParseMacFile(folder.string(), entry, mistake)) return contents;
	const auto add = [&folder](std::set<fs::path> &paths, const std::string &path)
	{
		if (!path.empty() && path[0] != '@') paths.insert((folder / path).lexically_normal());
	};
	for (const MacDrive &drive : entry.drives)
		add(contents.disks, drive.image);
	for (const MacDrive &disk : entry.box)
		add(contents.disks, disk.image);
	for (const auto &device : entry.scsi)
		if (device) add(contents.disks, device->image);
	for (const std::string &shared : entry.sharedDirs)
		add(contents.shared, shared);
	return contents;
}

/* Every file in the folder that could be a disk, also one that the machine doesn't use now.
   While they are locked, no Mac can start to write to them. */
static std::expected<LockedDisks, std::string> SettleDisksIn(const fs::path &folder)
{
	static constexpr uint64_t kSmallestDisk = 400 * 1024;
	const Contents contents = ContentsOf(folder);
	LockedDisks disks;
	std::error_code ec;
	/* Links too, as they are copied */
	constexpr auto kOptions = fs::directory_options::follow_directory_symlink;
	for (fs::recursive_directory_iterator it(folder, kOptions, ec), end; !ec && it != end;
		 it.increment(ec))
	{
		const fs::path path = it->path().lexically_normal();
		if (contents.shared.contains(path)) it.disable_recursion_pending();
		std::error_code ignored;
		if (!it->is_regular_file(ignored)) continue;
		const bool isLarge = it->file_size(ignored) >= kSmallestDisk && !ignored;
		if (!isLarge && !contents.disks.contains(path)) continue;
		auto disk = SettleDisk(it->path().string());
		if (!disk) return std::unexpected(disk.error());
		disks.push_back(std::move(*disk));
	}
	if (ec)
		return std::unexpected('"' + folder.string() + "\" can't be read: " + ec.message() + ".");
	return disks;
}

/* Its disks may be elsewhere, or be discarding what it writes, so their locks say nothing */
static std::string WhyNotWhileOn(const std::string &path)
{
	if (!RunningMac(path)) return {};
	return '"' + fs::path(path).stem().string() + "\" is on. Shut it down first.";
}

static std::error_code CopyFile(const fs::path &from, const fs::path &to)
{
	std::error_code ec;
#ifdef __APPLE__
	const bool isCloned = clonefile(from.c_str(), to.c_str(), 0) == 0; // APFS
#else
	const bool isCloned = false;
#endif
	if (!isCloned) fs::copy_file(from, to, ec);
	/* The files of an installed app can be read-only */
	if (!ec) fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, ec);
	return ec;
}

/* The links in it become what they lead to: the copy depends on nothing */
static std::error_code CopyFolder(const fs::path &from, const fs::path &to)
{
	std::error_code ec;
	fs::create_directories(to, ec);
	if (ec) return ec;
	for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec))
	{
		const fs::path target = to / it->path().filename();
		ec = it->is_directory() ? CopyFolder(it->path(), target) : CopyFile(it->path(), target);
		if (ec) break;
	}
	return ec;
}

/* What the template uses, and shares with the others: the copy needs its own */
static std::error_code CopySharedDisks(const fs::path &from, const fs::path &to)
{
	std::error_code ec;
	const fs::path folder = from.lexically_normal();
	for (const fs::path &disk : ContentsOf(folder).disks)
	{
		const fs::path place = disk.lexically_relative(folder);
		const std::string shared = SharedByTemplates(place.string());
		std::error_code ignored;
		if (shared.empty() || fs::exists(to / place, ignored)) continue;
		fs::create_directories((to / place).parent_path(), ec);
		if (!ec) ec = CopyFile(shared, to / place);
		if (ec) break;
	}
	return ec;
}

/* A plain .mac file becomes a folder.  Its disks stay where they are. */
static std::error_code FolderOfPlainFile(const std::string &from, const fs::path &to)
{
	MacFileEntry entry;
	std::string problem;
	if (!ParseMacFile(from, entry, problem)) return std::make_error_code(std::errc::invalid_argument);
	std::error_code ec;
	fs::create_directories(to, ec);
	return ec ? ec : storage::ReplaceFile(to / "machine.json", TextForFolder(entry));
}

/* Why there can't be a machine at this place, or an empty string */
static std::string WhyNotAt(const fs::path &folder, const std::string &name)
{
	if (MachinesDir().empty()) return "There is no user data folder to put it in.";
	if (std::string problem = WhyNotAMachineName(name); !problem.empty()) return problem;
	std::error_code ec;
	if (fs::exists(folder, ec)) return "You already have a Mac called \"" + name + "\".";
	return {};
}

MachineResult CopyMachine(const std::string &from, const std::string &name)
{
	const fs::path to = FolderNamed(name);
	if (std::string problem = WhyNotAt(to, name); !problem.empty()) return std::unexpected(problem);
	if (std::string problem = WhyNotWhileOn(from); !problem.empty()) return std::unexpected(problem);
	std::expected<LockedDisks, std::string> locked;
	std::error_code ignored;
	const bool isFolder = fs::is_directory(from, ignored);
	if (isFolder && !IsTemplate(from)) locked = SettleDisksIn(from);
	if (!locked) return std::unexpected(locked.error());

	/* Under a name that isn't a machine's until it is complete */
	fs::path partial = to;
	partial += ".partial";
	fs::remove_all(partial, ignored);
	std::error_code ec = isFolder ? CopyFolder(from, partial) : FolderOfPlainFile(from, partial);
	if (!ec && isFolder && IsTemplate(from)) ec = CopySharedDisks(from, partial);
	if (!ec) fs::rename(partial, to, ec);
	if (!ec) return to.string();
	fs::remove_all(partial, ignored);
	return std::unexpected("\"" + name + "\" can't be created: " + ec.message() + ".");
}

MachineResult CreateMachine(const std::string &name, const std::string &json)
{
	const fs::path folder = FolderNamed(name);
	if (std::string problem = WhyNotAt(folder, name); !problem.empty()) return std::unexpected(problem);
	std::error_code ec;
	fs::create_directories(folder, ec);
	if (!ec) ec = storage::ReplaceFile(folder / "machine.json", json);
	if (!ec) return folder.string();
	std::error_code ignored;
	fs::remove(folder, ignored); // only if it is empty
	return std::unexpected("\"" + name + "\" can't be created: " + ec.message() + ".");
}

MachineResult RenameMachine(const std::string &path, const std::string &name)
{
	const fs::path to = fs::path(path).parent_path() / (name + ".mac");
	if (to == fs::path(path)) return path;
	if (std::string problem = WhyNotWhileOn(path); !problem.empty()) return std::unexpected(problem);
	std::error_code ec;
	/* "letters" to "Letters", where these are the same */
	const bool isSameFolder = fs::equivalent(to, path, ec);
	if (std::string problem = isSameFolder ? WhyNotAMachineName(name) : WhyNotAt(to, name);
		!problem.empty())
		return std::unexpected(problem);
	/* Unlocked before it moves: Windows can't move an open file */
	if (const auto settled = SettleDisksIn(path); !settled) return std::unexpected(settled.error());
	fs::rename(path, to, ec);
	if (ec) return std::unexpected("It can't be renamed: " + ec.message() + ".");
	return to.string();
}

static std::string s_trash;

void SetTrash(std::string folder)
{
	s_trash = std::move(folder);
}

static std::string MoveToTestTrash(const fs::path &path)
{
	std::error_code ec;
	fs::create_directories(s_trash, ec);
	fs::rename(path, fs::path(s_trash) / path.filename(), ec);
	return ec ? ec.message() : std::string{};
}

std::string TrashMachine(const std::string &path)
{
	if (std::string problem = WhyNotWhileOn(path); !problem.empty()) return problem;
	/* If it comes back from the Trash, its disks are complete */
	std::error_code ec;
	const bool isFolder = fs::is_directory(path, ec);
	if (isFolder)
		if (const auto settled = SettleDisksIn(path); !settled) return settled.error();
	const std::string reason = s_trash.empty() ? MoveToTrash(path) : MoveToTestTrash(path);
	return reason.empty() ? reason : "It can't be moved to the Trash: " + reason;
}

std::vector<std::string> AdoptOldDisks()
{
	/* What the first alpha called them, and the template that each is a copy of */
	static constexpr struct
	{
		const char *disk, *templateName;
	} kOld[] = {{"6.0.8.hfs", "Macintosh Plus"}, {"7.1.hfs", "Macintosh II"}};

	std::vector<std::string> made;
	std::error_code ec;
	for (const auto &[disk, templateName] : kOld)
	{
		const fs::path old = fs::path(UserDataDir()) / "disks" / disk;
		const fs::path from = fs::path(TemplatesDir()) / (std::string(templateName) + ".mac");
		if (!fs::is_regular_file(old, ec) || !fs::is_directory(from, ec)) continue;
		if (!SettleDisk(old.string())) continue; // the next time
		const auto machine =
			CopyMachine(from.string(), FreeMachineName("My " + std::string(templateName)));
		if (!machine) continue;
		fs::rename(old, fs::path(*machine) / "disks" / disk, ec);
		if (ec)
			fs::remove_all(*machine, ec);
		else
			made.push_back(*machine);
	}
	return made;
}
