/*
	disk_copy.cpp — Disk Copy 4.2 images.

	The information about the format was found in libdc42.c of the Lisa Emulator Project
	by Ray A. Arachelian, and adapted to Mini vMac by Jesus A. Alvarez.
*/

#include "storage/disk_copy.h"
#include "storage/cow_file.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <vector>

namespace storage
{

namespace
{

constexpr size_t kDataSizeAt = 64;
constexpr size_t kTagSizeAt = 68;
constexpr size_t kChecksumsAt = 72; // of the data, then of the tags
constexpr size_t kSignatureAt = 82;
constexpr uint32_t kSectorSize = 512;
constexpr uint32_t kTagsPerSector = 12;
/* Smaller files are used as they are, whatever is in them */
constexpr uint64_t kSmallestImage = 32 * 1024;

uint32_t LongAt(std::span<const uint8_t> bytes, size_t at)
{
	return (uint32_t{bytes[at]} << 24) | (uint32_t{bytes[at + 1]} << 16) |
		   (uint32_t{bytes[at + 2]} << 8) | uint32_t{bytes[at + 3]};
}

void PutLong(std::span<uint8_t> bytes, size_t at, uint32_t value)
{
	for (size_t i = 0; i < 4; ++i)
		bytes[at + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
}

/* Adds each 16-bit word, then rotates by one bit */
std::optional<uint32_t> ChecksumOf(const ReadImage &read, uint64_t offset, uint32_t size)
{
	uint32_t sum = 0;
	std::vector<uint8_t> buffer(64 * 1024);
	while (size > 0)
	{
		const std::span<uint8_t> part(buffer.data(), std::min<size_t>(buffer.size(), size));
		if (read(offset, part)) return std::nullopt;
		for (size_t i = 0; i < part.size(); i += 2)
			sum = std::rotr(sum + ((uint32_t{part[i]} << 8) | part[i + 1]), 1);
		offset += part.size();
		size -= static_cast<uint32_t>(part.size());
	}
	return sum;
}

} // namespace

std::optional<DiskCopyImage> FindDiskCopyImage(std::span<const uint8_t> start, uint64_t fileSize)
{
	if (fileSize < kSmallestImage || start.size() < DiskCopyImage::kDataOffset) return std::nullopt;
	if (start[kSignatureAt] != 1 || start[kSignatureAt + 1] != 0) return std::nullopt;
	if (start[0] >= 64) return std::nullopt; // the length of its name

	const DiskCopyImage image{LongAt(start, kDataSizeAt),
							  LongAt(start, kTagSizeAt),
							  {LongAt(start, kChecksumsAt), LongAt(start, kChecksumsAt + 4)}};
	const uint32_t sectors = image.dataSize / kSectorSize;
	const uint64_t end = uint64_t{DiskCopyImage::kDataOffset} + image.dataSize + image.tagSize;
	if (image.dataSize % kSectorSize != 0 || sectors < 4 || fileSize < end) return std::nullopt;
	if (image.tagSize != 0 && image.tagSize != sectors * kTagsPerSector) return std::nullopt;
	return image;
}

std::optional<DiskCopyChecksums> ComputeChecksums(const DiskCopyImage &image, const ReadImage &read)
{
	const auto data = ChecksumOf(read, DiskCopyImage::kDataOffset, image.dataSize);
	if (!data) return std::nullopt;
	if (image.tagSize == 0) return DiskCopyChecksums{*data, 0};
	/* Without the tags of the first sector, as Disk Copy does */
	const auto tags = ChecksumOf(read, uint64_t{image.tagOffset()} + kTagsPerSector,
								 image.tagSize - kTagsPerSector);
	if (!tags) return std::nullopt;
	return DiskCopyChecksums{*data, *tags};
}

std::error_code UpdateDiskCopyChecksums(CowFile &disk)
{
	std::array<uint8_t, DiskCopyImage::kDataOffset> header{};
	if (disk.size() < header.size()) return {};
	if (auto ec = disk.read(0, header).error) return ec;
	const auto image = FindDiskCopyImage(header, disk.size());
	if (!image) return {};

	std::error_code error;
	const auto checksums = ComputeChecksums(*image, [&](uint64_t offset, std::span<uint8_t> buffer)
											{ return error = disk.read(offset, buffer).error; });
	if (!checksums) return error;
	if (*checksums == image->checksums) return {};
	std::array<uint8_t, 8> bytes{};
	PutLong(bytes, 0, checksums->data);
	PutLong(bytes, 4, checksums->tags);
	return disk.write(kChecksumsAt, bytes).error;
}

} // namespace storage
