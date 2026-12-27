#pragma once

#include "platform/common/osglu_ui.h"
#include "platform/common/osglu_ud.h"
#include "platform/common/osglu_common.h"
#include "platform/common/param_buffers.h"

#include <functional>
#include <string>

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

// From now on, keep what the guest writes in memory: neither the images nor their COW
// files get it.  Must be called before the process forks.
void KeepDiskChangesInMemory();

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
