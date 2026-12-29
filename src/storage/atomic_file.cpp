#include "storage/atomic_file.h"

#include <cerrno>
#include <fstream>
#include <random>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <copyfile.h>
#include <sys/attr.h>
#endif

namespace fs = std::filesystem;

namespace storage
{

#ifdef _WIN32

static std::error_code Write(const fs::path &path, std::string_view contents)
{
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
	out.close();
	return out ? std::error_code{} : std::make_error_code(std::errc::io_error);
}

std::error_code ReplaceFile(const fs::path &path, std::string_view contents)
{
	std::error_code ec;
	fs::path target = fs::canonical(path, ec);
	if (ec) target = path;
	if (fs::hard_link_count(target, ec) > 1 && !ec) return Write(target, contents);

	static std::random_device random;
	const fs::path temp = target.parent_path() / (".maxivmac-" + std::to_string(random()));
	std::error_code ignored;
	if (ec = Write(temp, contents); ec)
	{
		fs::remove(temp, ignored);
		/* A folder where we can't create files.  Not a full disk: the old contents would go. */
		const bool isFull = fs::space(target.parent_path(), ignored).available < contents.size();
		return isFull ? ec : Write(target, contents);
	}
	fs::rename(temp, target, ec);
	if (!ec) return {};
	fs::remove(temp, ignored);
	return Write(target, contents); // open in another program that lets it be written
}

#else

namespace
{

std::error_code LastError()
{
	return {errno, std::generic_category()};
}

std::error_code WriteAll(int fd, std::string_view contents)
{
	while (!contents.empty())
	{
		ssize_t n = write(fd, contents.data(), contents.size());
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) return LastError();
		contents.remove_prefix(static_cast<size_t>(n));
	}
	return {};
}

/* For a file that can't be replaced: in a folder where we can't create files,
   or with several hard links, which must stay the same file */
std::error_code WriteInPlace(const fs::path &path, std::string_view contents)
{
	int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC);
	if (fd < 0) return LastError();
	auto ec = WriteAll(fd, contents);
	if (!ec && ftruncate(fd, static_cast<off_t>(contents.size())) != 0) ec = LastError();
	if (close(fd) != 0 && !ec) ec = LastError();
	return ec;
}

/* Permissions, extended attributes and creation date.  Best effort: a disk
   that can't store them had none to lose. */
void CopyMetadata(int from, int to, const struct stat &st)
{
#ifdef __APPLE__
	(void)fcopyfile(from, to, nullptr, COPYFILE_METADATA);
	attrlist attrs{};
	attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
	attrs.commonattr = ATTR_CMN_CRTIME;
	timespec created = st.st_birthtimespec;
	(void)fsetattrlist(to, &attrs, &created, sizeof created, 0);
#else
	(void)from;
	(void)!fchmod(to, st.st_mode & 07777);
#endif
}

} // namespace

std::error_code ReplaceFile(const fs::path &path, std::string_view contents)
{
	std::error_code ec;
	fs::path target = fs::canonical(path, ec);
	if (ec) target = path;

	struct stat st{};
	const bool exists = stat(target.c_str(), &st) == 0;
	if (exists && st.st_nlink > 1) return WriteInPlace(target, contents);

	static unsigned counter = 0;
	const std::string temp =
		(target.parent_path() /
		 (".maxivmac-" + std::to_string(getpid()) + "-" + std::to_string(++counter)))
			.string();
	int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
	if (fd < 0)
	{
		ec = LastError();
		const bool denied = ec == std::errc::permission_denied ||
							ec == std::errc::operation_not_permitted;
		return exists && denied ? WriteInPlace(target, contents) : ec;
	}

	if (exists)
	{
		int from = open(target.c_str(), O_RDONLY | O_CLOEXEC);
		if (from >= 0)
		{
			CopyMetadata(from, fd, st);
			close(from);
		}
	}
	ec = WriteAll(fd, contents);
	futimens(fd, nullptr); // modified now, not when the old file was
	if (close(fd) != 0 && !ec) ec = LastError();
	if (!ec && ::rename(temp.c_str(), target.c_str()) != 0) ec = LastError();
	if (ec) unlink(temp.c_str());
	return ec;
}

#endif

} // namespace storage
