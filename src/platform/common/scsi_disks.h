/*
	scsi_disks.h — the devices on the SCSI bus of the Mac: the disk images that it sees as hard
	disks, and its CD-ROM drives
*/
#pragma once

#include <string>

// What --scsi0 to --scsi6 ask for: the image of a hard disk, "cd:" and the image of a disc, or
// "cd:" for an empty drive.  Opens the image and connects the device, until the program ends.
// If it can't, the user is told why.
bool AttachScsiDevice(int id, const std::string &what);
