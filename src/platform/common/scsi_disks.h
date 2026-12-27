/*
	scsi_disks.h — the disk images that the Mac sees as SCSI hard disks
*/
#pragma once

#include <string>

// Opens the image and connects it, at an ID from 0 to 6, until the program ends.
// If it can't, the user is told why.
bool AttachScsiDisk(int id, const std::string &path);
