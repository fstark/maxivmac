/*
	image_kind.h — what a disk image is, from its contents

	So that the edit panel can put it where the Mac can use it.
*/

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace storage
{
enum class ImageKind
{
	Volume,		 // a floppy, or a hard disk without partitions: for a drive
	BlankFloppy, // of the size of one
	HardDisk,	 // with partitions: for SCSI
	BlankDisk,	 // to format on SCSI
	Cdrom,
	RawCdrom, // with blocks of 2352 bytes, that maxivmac can't read
	Unknown
};

struct ImageInfo
{
	ImageKind kind = ImageKind::Unknown;
	uint64_t size = 0;
	bool canStart = false;	// it has a System: boot blocks
	bool hasDriver = false; // that the ROM loads from SCSI
	bool canWrite = true;  // the file
};

ImageInfo LookAtImage(const std::filesystem::path &path);
} // namespace storage
