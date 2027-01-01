/*
	mac_disk_box.h — the box of disks of the Mac that is on

	Only a Mac from a .mac file has one, with the floppy drives of its model.  The others have
	drives that take anything, as many as asked.  See docs/features/DISK_BOX.md.
*/
#pragma once

#include "platform/common/disk_box.h"
#include "platform/common/disk_notices.h"

#include <cstddef>
#include <string>
#include <vector>

struct LaunchConfig;

// Before the disks are inserted: how many drives there are, and what they read
void SetUpDrives(const LaunchConfig &launch);
bool HasDiskBox();
DiskBox &TheDiskBox();

// Once those that the Mac starts with are in their drives
void FillDiskBox(const LaunchConfig &launch);

// A disk that the user gives to the Mac: a floppy or a CD joins the box, and goes in a drive or is
// chosen.  Anything larger goes in a drive of its own.
bool OfferDisk(const std::string &path);
void ClickDisk(size_t disk);
// Does what is offered there
void ClickDrive(size_t drive);
// The same for a disk that was dragged there
void DragDisk(size_t disk, size_t drive);

// What happened since the last call
std::vector<DiskNews> TakeDiskNews();
// On SCSI, or a large volume: it doesn't need a floppy to go on
bool HasHardDisk();

// Sixty times per second of the Mac, and when it starts again
void TickDiskBox();
void RestartDiskBox();
