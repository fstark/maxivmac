/*
	scsi_disks.h — the devices on the SCSI bus of the Mac: the disk images that it sees as hard
	disks, its CD-ROM drives, and its Ethernet adapters
*/
#pragma once

#include <string>

// What --scsi0 to --scsi6 ask for: the image of a hard disk, "cd:" and the image of a disc,
// "cd:" for an empty drive, or "daynaport".  Opens the image and connects the device, until the program ends.
// If it can't, the user is told why.
bool AttachScsiDevice(int id, const std::string &what);

// One that isn't blank: after Apple's tool has formatted it, it counts
bool HasScsiHardDisk();
