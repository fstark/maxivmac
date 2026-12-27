/*
	cd_drives.h — the CD-ROM drives of the Mac, and the images in them.  An image is only
	read, never written, so there is no COW file.
*/
#pragma once

#include <string>
#include <vector>

// An empty drive, at an ID from 0 to 6, until the program ends
void AttachCdDrive(int id);

struct CdDrive
{
	int id;
	std::string path; // of the disc, as it was given.  Empty: no disc.
};
std::vector<CdDrive> CdDrives();

// They return why it can't be done, for the user, or an empty string.  The disc that is there
// can't be taken out while the Mac uses it.
std::string InsertDisc(int id, const std::string &path);
std::string EjectDisc(int id);
