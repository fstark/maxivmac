#pragma once

#include "core/floppy_drives.h"
#include "platform/common/disk_image.h"
#include "platform/common/osglu_ui.h"
#include "platform/common/osglu_ud.h"
#include "platform/common/osglu_common.h"
#include "platform/common/param_buffers.h"

#include <functional>
#include <string>
#include <vector>

/* The drives of the Mac's disk driver, and the disks in them. */

// Whatever way the program ends, except a crash, the disks are flushed: what the Mac
// wrote goes to their images.  After a crash, the next mount does it.
void InitDrives();
void UnInitDrives();

// The first drives are then those that the Mac had: they take the floppies that they can read, and
// nothing else.  After them come others, for what is larger.  Without it, all take anything.
struct DriveEvents
{
	std::function<void(DriveIndex driveNo, const std::string &path)> inserted;
	std::function<void(DriveIndex driveNo)> ejected;
};
void SetFloppyDrives(std::vector<FloppyDrive> drives, uint32_t otherDrives, DriveEvents events);
size_t FloppyDriveCount();
bool IsHardDiskInDrive(); // a volume that no floppy could hold

tMacErr vSonyTransfer(bool isWrite, uint8_t *buffer, DriveIndex driveNo, uint32_t sonyStart,
					  uint32_t sonyCount, uint32_t *sonyActCount);
tMacErr vSonyGetSize(DriveIndex driveNo, uint32_t *sonyCount);
tMacErr vSonyEject(DriveIndex driveNo);
tMacErr vSonyEjectDelete(DriveIndex driveNo);
tMacErr vSonyGetName(DriveIndex driveNo, PbufIndex *r);

// Remember a disk the guest is ejecting; the reset that follows a guest
// restart puts it back.
void NoteGuestEject(DriveIndex driveNo);
void PutBackEjectedDisks();

struct MountedDisk
{
	DriveIndex driveNo;
	std::string name;
	bool keepsChanges; // false in discard mode
	bool isLocked;	   // the Tool Disk: the Mac never writes to it, so there is no choice
	bool isShipped;	   // comes with maxivmac, and never changes: there is no choice either
	std::string path;
};
std::vector<MountedDisk> MountedDisks();
// See DiskImage::setKeepsChanges()
std::string SetKeepsChanges(DriveIndex driveNo, bool keep);

bool Sony_Insert1(const char *drivepath, bool silentfail); // silent if there is no such file
bool InsertInDrive(DriveIndex driveNo, const std::string &path);
// When there are several disks, the Mac gets that of the lowest rank first, and starts from it.  With
// real floppy drives, it's the order in which they were first used: that of the .mac file.
uint32_t DriveRank(DriveIndex driveNo);
void MakeNewDisk(uint32_t L, const char *drivename);
