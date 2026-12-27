/* Disk Copy 4.2 images: a header of 84 bytes with two checksums, the disk, then the tags
   of its sectors, if any.  Other tools refuse an image whose checksums are wrong. */
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <system_error>

namespace storage
{

class CowFile;

struct DiskCopyChecksums
{
	uint32_t data = 0;
	uint32_t tags = 0;
	bool operator==(const DiskCopyChecksums &) const = default;
};

struct DiskCopyImage
{
	static constexpr uint32_t kDataOffset = 84; // the size of the header
	uint32_t dataSize = 0;
	uint32_t tagSize = 0;		 // 0 if there are none
	DiskCopyChecksums checksums; // as the header has them

	uint32_t tagOffset() const { return kDataOffset + dataSize; }
};

// Nothing if it is another kind of image.  "start" has at least the header.
std::optional<DiskCopyImage> FindDiskCopyImage(std::span<const uint8_t> start, uint64_t fileSize);

using ReadImage = std::function<std::error_code(uint64_t offset, std::span<uint8_t> buffer)>;
// What the checksums should be.  Nothing if the image can't be read.
std::optional<DiskCopyChecksums> ComputeChecksums(const DiskCopyImage &image,
												  const ReadImage &read);

// For CowFile::flush() and recover(): corrects the checksums, if it is such an image
std::error_code UpdateDiskCopyChecksums(CowFile &disk);

} // namespace storage
