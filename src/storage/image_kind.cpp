/*
	image_kind.cpp
*/

#include "storage/image_kind.h"
#include "storage/disk_copy.h"
#include "storage/host_file.h"
#include "util/macroman.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace storage
{
static constexpr size_t kBlock = 512, kStart = 64 * kBlock;

static std::vector<uint8_t> Read(std::ifstream &in, uint64_t offset, size_t length)
{
	std::vector<uint8_t> data(length);
	in.clear();
	in.seekg(static_cast<std::streamoff>(offset));
	in.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(length));
	data.resize(static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
	return data;
}

static uint32_t WordAt(std::span<const uint8_t> data, size_t offset)
{
	return offset + 2 <= data.size() ? static_cast<uint32_t>(data[offset] << 8 | data[offset + 1]) : 0;
}

static bool IsIso9660(std::ifstream &in)
{
	static constexpr std::string_view kSignature = "CD001";
	const auto found = Read(in, 16 * 2048 + 1, kSignature.size());
	return std::ranges::equal(found, kSignature, {}, [](uint8_t b) { return static_cast<char>(b); });
}

/* What each block starts with in an image with everything that is on the disc */
static bool IsRawCd(std::span<const uint8_t> start)
{
	static constexpr std::array<uint8_t, 12> kSync = {0,	0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
													  0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
	return start.size() >= kSync.size() && std::ranges::equal(start.first(kSync.size()), kSync);
}

static bool CanWrite(const fs::path &path)
{
	const auto file = HostFile::open(path, HostFile::Access::ReadWrite, HostFile::Lock::None);
	if (file) return true;
	const std::error_code ec = file.error();
	return ec != std::errc::permission_denied && ec != std::errc::read_only_file_system &&
		   ec != std::errc::operation_not_permitted;
}

/* An Apple CD starts like a hard disk */
static bool IsNamedAsCd(const fs::path &path)
{
	std::string extension = path.extension().string();
	std::ranges::transform(extension, extension.begin(),
						   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return extension == ".iso" || extension == ".cdr" || extension == ".toast";
}

/* At the same place for HFS and MFS */
static std::string VolumeName(std::span<const uint8_t> start)
{
	static constexpr size_t kName = 2 * kBlock + 36, kLongest = 27;
	if (start.size() < kName + 1 + kLongest) return {};
	const size_t length = std::min<size_t>(start[kName], kLongest);
	return UTF8FromMacRoman(start.subspan(kName + 1, length));
}

ImageInfo LookAtImage(const fs::path &path)
{
	static constexpr uint32_t kDriverDescriptor = 0x4552, kHfs = 0x4244, kMfs = 0xD2D7;
	static constexpr std::array<uint64_t, 3> kFloppies = {409600, 819200, 1474560};
	ImageInfo info;
	std::error_code ec;
	info.size = fs::file_size(path, ec);
	std::ifstream in(path, std::ios::binary);
	if (ec || !in) return {};

	std::vector<uint8_t> start = Read(in, 0, kStart);
	const auto diskCopy = start.size() < DiskCopyImage::kDataOffset
							  ? std::nullopt
							  : FindDiskCopyImage(start, info.size);
	if (diskCopy)
	{
		start = Read(in, DiskCopyImage::kDataOffset, kStart);
		info.size = diskCopy->dataSize;
	}
	const uint32_t volume = WordAt(start, 2 * kBlock);
	const bool isVolume = volume == kHfs || volume == kMfs;
	const bool isBlank = !start.empty() && std::ranges::all_of(start, [](uint8_t b) { return b == 0; });
	const bool isPartitioned = WordAt(start, 0) == kDriverDescriptor;
	info.canWrite = CanWrite(path);
	info.isForMac = isVolume || isPartitioned;
	if (isVolume) info.volumeName = VolumeName(start);
	if (IsRawCd(start))
		info.kind = ImageKind::RawCdrom;
	else if (IsIso9660(in) || ((isVolume || isPartitioned) && IsNamedAsCd(path)))
		info.kind = ImageKind::Cdrom;
	else if (isPartitioned)
		info.kind = ImageKind::HardDisk;
	else if (isVolume)
		info.kind = ImageKind::Volume;
	else if (isBlank)
		info.kind = std::ranges::contains(kFloppies, info.size) ? ImageKind::BlankFloppy : ImageKind::BlankDisk;
	return info;
}
} // namespace storage
