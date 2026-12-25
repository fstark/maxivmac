#include "platform/common/disk_io.h"
#include "util/macroman.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/file.h>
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

	if (fseek(refnum, sonyStart, SEEK_SET) >= 0)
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

	if (deleteit && g_driveNames[driveNo] != nullptr)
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
	}
	else
	{
		/* printf("Sony_Insert0 %d\n", (int)driveNo); */

		{
			g_drives[driveNo] = refnum;
			g_driveNames[driveNo] = (drivepath != nullptr) ? strdup(drivepath) : nullptr;
			DiskInsertNotify(driveNo, locked);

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
	FILE *refnum = fopen(drivepath, "rb+");
	if (nullptr == refnum)
	{
		locked = true;
		refnum = fopen(drivepath, "rb");
	}
	if (nullptr == refnum)
	{
		if (!silentfail)
		{
			fprintf(stderr, "Error: Could not open disk image\n");
		}
	}
	else if (!LockDiskImage(refnum, locked, drivepath))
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
		fprintf(stderr, "Error: Could not create disk image\n");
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
