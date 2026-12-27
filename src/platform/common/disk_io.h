#pragma once

#include "platform/common/osglu_ui.h"
#include "platform/common/osglu_ud.h"
#include "platform/common/osglu_common.h"
#include "platform/common/param_buffers.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

/* Disk image I/O functions. */

// Whatever way the program ends, except a crash, the disks are flushed: what the Mac
// wrote goes to their images.  After a crash, the next Sony_Insert1() does it.
void InitDrives();
void UnInitDrives();
// For another thread, when the main one is blocked and the program is about to end
// without std::exit().  The disks can't be used after it.
void FlushDisksOfBlockedProgram();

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

// Checkpoints are processes (debugger/checkpoint.h), and are counted from 1 here.  What
// the guest wrote before the first goes to the images at the end, what it writes after is
// lost.  A process that only keeps a checkpoint must end without flushing.
// Before the process forks:
void PrepareDisksForCheckpoint();
// In the process that runs on from a checkpoint, the first time or when going back to it.
void SetDiskCheckpoint(size_t checkpoint);
// In the process that runs, before going back to a checkpoint: deletes what was written
// since, and closes the disks inserted since.
void DropDisksAfterCheckpoint(size_t checkpoint);

// Every disk inserted from now on is in discard mode: what the Mac writes to it is lost
// when this Mac is closed, and its image never changes.
void SetDiscardDisks(bool discard);

struct MountedDisk
{
	DriveIndex driveNo;
	std::string name;
	bool keepsChanges; // false in discard mode
	bool isLocked;	   // the Tool Disk: the Mac never writes to it, so there is no choice
};
std::vector<MountedDisk> MountedDisks();
// Changes the mode of a disk, for everything written since it was inserted.  Returns why
// it can't be done, for the user, or an empty string.
std::string SetKeepsChanges(DriveIndex driveNo, bool keep);

// Why disk images could not be opened or made since the last call, for the user.
// Empty if there was no problem.
std::string TakeDiskProblems();

// How to ask whether to discard changes that were left behind and can't be added to
// their disk, or whose disk is missing.  True to discard them.  Without it, there is only
// a message, and a fresh copy of a disk is used as it is.
void SetDiscardQuestion(std::function<bool(const std::string &question)> ask);

bool IsDiskMounted(const std::string &path);
bool Sony_Insert1(const char *drivepath, bool silentfail); // silent if there is no such file
void MakeNewDisk(uint32_t L, const char *drivename);
