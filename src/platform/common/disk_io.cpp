#include "platform/common/disk_io.h"
#include "util/macroman.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/file.h>
#include <unistd.h>
#endif

FILE *g_drives[NumDrives];	   /* open disk image files */
char *g_driveNames[NumDrives]; /* paths of open disk images */


void InitDrives()
{
	/*
		This isn't really needed, g_drives[i] and g_driveNames[i]
		need not have valid values when not vSonyIsInserted[i].
	*/
	DriveIndex i;

	for (i = 0; i < NumDrives; ++i)
	{
		g_drives[i] = nullptr;
		g_driveNames[i] = nullptr;
	}
}

/* ── Changes kept in memory ───────────────────────────── */

static constexpr uint32_t kBlockSize = 512;
using ChangedBlocks = std::unordered_map<uint32_t, std::array<uint8_t, kBlockSize>>;

static bool s_changesInMemory = false;
/* By path, so that a disk keeps its changes when it is ejected and comes back */
static std::map<std::string, ChangedBlocks> s_changes;

static std::string s_problems;

static void NoteProblem(const std::string &problem)
{
	if (!s_problems.empty()) s_problems += "\n\n";
	s_problems += problem;
}

std::string TakeDiskProblems()
{
	return std::exchange(s_problems, {});
}

static std::string QuotedName(const char *path)
{
	return '"' + std::filesystem::path(path != nullptr ? path : "").filename().string() + '"';
}

static std::string ChangesKey(const char *path)
{
	std::error_code ec;
	const auto full = std::filesystem::weakly_canonical(path != nullptr ? path : "", ec);
	return ec ? std::string(path) : full.string();
}

void KeepDiskChangesInMemory()
{
	if (s_changesInMemory) return;
	s_changesInMemory = true;
	for (DriveIndex i = 0; i < NumDrives; ++i)
	{
		if (!vSonyIsInserted(i)) continue;
		fflush(g_drives[i]);
		s_changes[ChangesKey(g_driveNames[i])];
	}
}

static uint32_t ReadFileAt(FILE *f, uint8_t *buffer, uint32_t start, uint32_t count)
{
#ifndef _WIN32
	/* Not through the file's position, which forked processes share */
	uint32_t done = 0;
	while (done < count)
	{
		const ssize_t n =
			pread(fileno(f), buffer + done, count - done, static_cast<off_t>(start) + done);
		if (n <= 0) break;
		done += static_cast<uint32_t>(n);
	}
	return done;
#else
	return fseek(f, start, SEEK_SET) >= 0 ? static_cast<uint32_t>(fread(buffer, 1, count, f)) : 0;
#endif
}

/* Returns how much was transferred: images don't grow */
static uint32_t TransferInMemory(bool isWrite, uint8_t *buffer, DriveIndex driveNo, uint32_t start,
								 uint32_t count)
{
	FILE *file = g_drives[driveNo];
	auto &changes = s_changes[ChangesKey(g_driveNames[driveNo])];
	uint32_t done = 0;
	while (done < count)
	{
		const uint32_t block = (start + done) / kBlockSize, offset = (start + done) % kBlockSize;
		std::array<uint8_t, kBlockSize> data{};
		const auto changed = changes.find(block);
		uint32_t size = kBlockSize; /* the last block may be short */
		if (changed != changes.end())
			data = changed->second;
		else
			size = ReadFileAt(file, data.data(), block * kBlockSize, kBlockSize);
		if (size <= offset) break;
		const uint32_t n = std::min(count - done, size - offset);
		if (isWrite)
		{
			std::memcpy(data.data() + offset, buffer + done, n);
			changes[block] = data;
		}
		else
			std::memcpy(buffer + done, data.data() + offset, n);
		done += n;
	}
	return done;
}

tMacErr vSonyTransfer(bool isWrite, uint8_t *buffer, DriveIndex driveNo, uint32_t sonyStart,
					  uint32_t sonyCount, uint32_t *sonyActCount)
{
	/*
		OSGLUxxx common:
		return 0 if it succeeds, nonzero (a
		Macintosh style error code, but -1
		will do) on failure.
	*/
	tMacErr err = tMacErr::miscErr;
	FILE *refnum = g_drives[driveNo];
	uint32_t newSonyCount = 0;

	if (s_changesInMemory)
	{
		newSonyCount = TransferInMemory(isWrite, buffer, driveNo, sonyStart, sonyCount);
		if (newSonyCount == sonyCount) err = tMacErr::noErr;
	}
	else if (fseek(refnum, sonyStart, SEEK_SET) >= 0)
	{
		if (isWrite)
		{
			newSonyCount = fwrite(buffer, 1, sonyCount, refnum);
		}
		else
		{
			newSonyCount = fread(buffer, 1, sonyCount, refnum);
		}

		if (newSonyCount == sonyCount)
		{
			err = tMacErr::noErr;
		}
	}

	if (nullptr != sonyActCount)
	{
		*sonyActCount = newSonyCount;
	}

	return err; /*& figure out what really to return &*/
}

tMacErr vSonyGetSize(DriveIndex driveNo, uint32_t *sonyCount)
{
	/*
		OSGLUxxx common:
		set sonyCount to the size of disk image number driveNo.

		return 0 if it succeeds, nonzero (a
		Macintosh style error code, but -1
		will do) on failure.
	*/
	tMacErr err = tMacErr::miscErr;
	FILE *refnum = g_drives[driveNo];
	long v;

	if (fseek(refnum, 0, SEEK_END) >= 0)
	{
		v = ftell(refnum);
		if (v >= 0)
		{
			*sonyCount = v;
			err = tMacErr::noErr;
		}
	}

	return err; /*& figure out what really to return &*/
}

static tMacErr vSonyEject0(DriveIndex driveNo, bool deleteit)
{
	/*
		OSGLUxxx common:
		close disk image number driveNo.

		return 0 if it succeeds, nonzero (a
		Macintosh style error code, but -1
		will do) on failure.
	*/
	FILE *refnum = g_drives[driveNo];

	DiskEjectedNotify(driveNo);

	if (deleteit && g_driveNames[driveNo] != nullptr && !s_changesInMemory)
	{
		(void)remove(g_driveNames[driveNo]);
	}

	fclose(refnum);
	g_drives[driveNo] = nullptr; /* not really needed */

	free(g_driveNames[driveNo]);
	g_driveNames[driveNo] = nullptr;

	return tMacErr::noErr;
}

tMacErr vSonyEject(DriveIndex driveNo)
{
	return vSonyEject0(driveNo, false);
}

tMacErr vSonyEjectDelete(DriveIndex driveNo)
{
	return vSonyEject0(driveNo, true);
}

tMacErr vSonyGetName(DriveIndex driveNo, PbufIndex *r)
{
	char *path = g_driveNames[driveNo];
	if (nullptr == path)
	{
		return tMacErr::miscErr;
	}

	/* extract last path component */
	char *name = strrchr(path, '/');
	if (name != nullptr)
	{
		++name;
	}
	else
	{
		name = path;
	}

	std::string mr = MacRomanFromUTF8(name);

	PbufIndex t;
	tMacErr err = PbufNew(static_cast<uint32_t>(mr.size()), &t);
	if (tMacErr::noErr != err)
	{
		return err;
	}

	std::memcpy(g_pbufDat[t], mr.data(), mr.size());
	*r = t;
	return tMacErr::noErr;
}

/*
	A guest that restarts first ejects every disk, hard disks included,
	because they all look like floppies to it.  A real Mac only gives the
	floppies back, so remember what the guest ejects, to put the hard disks
	back when the machine resets.
*/
struct EjectedDisk
{
	DriveIndex driveNo;
	std::string path;
	bool isFloppy;
	uint32_t tick;
};

static std::vector<EjectedDisk> s_ejectedDisks; /* the latest run of ejects */

/* Ejects further apart than this are not part of the same shutdown. */
static constexpr uint32_t kEjectRunTicks = 5 * 60;
static constexpr uint32_t kMaxFloppySize = 1500 * 1024; /* 1.44 MB, plus header and tags */

void NoteGuestEject(DriveIndex driveNo)
{
	if (g_driveNames[driveNo] == nullptr) return;

	if (!s_ejectedDisks.empty() && g_onTrueTime - s_ejectedDisks.back().tick > kEjectRunTicks)
		s_ejectedDisks.clear();

	uint32_t size = 0;
	(void)vSonyGetSize(driveNo, &size);
	s_ejectedDisks.push_back(
		{driveNo, g_driveNames[driveNo], size <= kMaxFloppySize, g_onTrueTime});
}

/*
	Called when the machine resets.  Does nothing if there is a disk to start
	from.  With floppies only, they go back in too: there is nobody to do it.
*/
void PutBackEjectedDisks()
{
	auto disks = std::exchange(s_ejectedDisks, {});
	if (AnyDiskInserted()) return;

	/* Same order as before: the guest starts from the first drive */
	std::ranges::sort(disks, {}, &EjectedDisk::driveNo);
	const bool floppiesOnly = std::ranges::all_of(disks, &EjectedDisk::isFloppy);
	for (auto &disk : disks)
	{
		if (floppiesOnly || !disk.isFloppy) (void)Sony_Insert1(disk.path.data(), false);
	}
}

void UnInitDrives()
{
	DriveIndex i;

	for (i = 0; i < NumDrives; ++i)
	{
		if (vSonyIsInserted(i))
		{
			(void)vSonyEject(i);
		}
	}
}

bool Sony_Insert0(FILE *refnum, bool locked, char *drivepath)
{
	/*
		OSGLUxxx common:
		Given reference to open file, mount it as a disk image file.
		if "locked", then mount it as a locked disk.
	*/

	DriveIndex driveNo;
	bool IsOk = false;

	if (!FirstFreeDisk(&driveNo))
	{
		fprintf(stderr, "Error: Too many disk images\n");
		NoteProblem(QuotedName(drivepath) + " can't be inserted: all " + std::to_string(NumDrives) +
					" drives have a disk. Eject one, then try again.");
	}
	else
	{
		/* printf("Sony_Insert0 %d\n", (int)driveNo); */

		{
			g_drives[driveNo] = refnum;
			g_driveNames[driveNo] = (drivepath != nullptr) ? strdup(drivepath) : nullptr;
			DiskInsertNotify(driveNo, locked);

			if (s_changesInMemory) s_changes[ChangesKey(drivepath)];
			IsOk = true;
		}
	}

	if (!IsOk)
	{
		fclose(refnum);
	}

	return IsOk;
}

/*
	Lock a disk image for as long as it is mounted (released when the file
	is closed), so that another emulator or a host tool such as hfsutils
	can't change it under the guest's feet (#13).  Exclusive for read-write
	images, shared for read-only ones.  Advisory: tools that take locks
	(hfsutils does) fail cleanly instead of corrupting the image.
	Not implemented on Windows, where locks are mandatory.
*/
static bool LockDiskImage(FILE *refnum, bool readOnly, const char *drivepath)
{
#ifndef _WIN32
	if (flock(fileno(refnum), (readOnly ? LOCK_SH : LOCK_EX) | LOCK_NB) != 0)
	{
		if (errno == EWOULDBLOCK)
		{
			fprintf(stderr, "Error: disk image '%s' is in use by another program\n", drivepath);
			NoteProblem(QuotedName(drivepath) +
						" is already in use. Another program, perhaps another maxivmac window, has "
						"this disk open. Close it there, then try again.");
			return false;
		}
		/* Filesystems without lock support: mount anyway */
		fprintf(stderr, "Warning: cannot lock disk image '%s': %s\n", drivepath, strerror(errno));
	}
#else
	(void)refnum;
	(void)readOnly;
	(void)drivepath;
#endif
	return true;
}

bool Sony_Insert1(char *drivepath, bool silentfail)
{
	bool locked = false;
	/* printf("Sony_Insert1 %s\n", drivepath); */
	/* Some systems open a folder as if it were an empty file */
	std::error_code ec;
	const bool isFolder = std::filesystem::is_directory(drivepath, ec);
	FILE *refnum = isFolder ? nullptr : fopen(drivepath, "rb+");
	if (nullptr == refnum && !isFolder)
	{
		locked = true;
		refnum = fopen(drivepath, "rb");
	}
	if (nullptr == refnum)
	{
		if (!silentfail)
		{
			const std::string reason = std::strerror(isFolder ? EISDIR : errno);
			fprintf(stderr, "Error: cannot open disk image '%s': %s\n", drivepath, reason.c_str());
			NoteProblem(std::string("The disk image '") + drivepath +
						"' can't be opened: " + reason + ".");
		}
	}
	/* A keeper process still has the lock of a disk that was in before */
	else if (!s_changes.contains(ChangesKey(drivepath)) &&
			 !LockDiskImage(refnum, locked, drivepath))
	{
		fclose(refnum);
	}
	else
	{
		return Sony_Insert0(refnum, locked, drivepath);
	}
	return false;
}

static bool WriteZero(FILE *refnum, uint32_t L)
{
	uint8_t buffer[2048];
	memset(buffer, 0, sizeof(buffer));

	while (L > 0)
	{
		uint32_t i = (L > sizeof(buffer)) ? sizeof(buffer) : L;
		if (fwrite(buffer, 1, i, refnum) != i)
		{
			return false;
		}
		L -= i;
	}
	return true;
}

static void MakeNewDisk0(uint32_t L, char *drivepath)
{
	bool IsOk = false;
	FILE *refnum = fopen(drivepath, "wb+");
	if (nullptr == refnum)
	{
		const std::string reason = std::strerror(errno);
		fprintf(stderr, "Error: cannot create disk image '%s': %s\n", drivepath, reason.c_str());
		NoteProblem(std::string("The disk image '") + drivepath + "' can't be created: " + reason +
					".");
	}
	else
	{
		if (WriteZero(refnum, L))
		{
			IsOk = Sony_Insert0(refnum, false, drivepath);
			refnum = nullptr;
		}
		if (refnum != nullptr)
		{
			fclose(refnum);
		}
		if (!IsOk)
		{
			(void)remove(drivepath);
		}
	}
}

//  #### FReD : I hope this is unused, right?
void MakeNewDisk(uint32_t L, char *drivename)
{
	/* Create new disk in working directory / "out" subdirectory */
	char s[256];

	snprintf(s, sizeof(s), "out/%s", drivename);
	/* Ensure "out" directory exists */
	std::filesystem::create_directory("out");
	MakeNewDisk0(L, s);
	fprintf(stderr, "Exported file: %s\n", s);
}
