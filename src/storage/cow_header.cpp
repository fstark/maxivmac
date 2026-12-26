/*
	cow_header.cpp — reads and writes the header of a COW file.

	All numbers are little-endian:

		  0  magic, 8 bytes
		  8  format version
		 12  mode
		 16  state
		 20  kind of original
		 24  ID, 16 bytes
		 40  disk size, 64 bits
		 48  original: date, 64 bits
		 56  original: checksum, 16 bytes
		 72  original: 1 if the checksum is known
		 76  original: length of its path
		 80  original: ID, 16 bytes
		 96  checksum of the header, computed with zeros here, 16 bytes
		112  original: which file it is: volume, 16 bytes
		128  original: file number, 64 bits
		136  original: creation time, 64 bits
		256  original: path

	What changes after the creation is in the first 512 bytes, which a disk
	writes in one go.
*/

#include "storage/cow_header.h"
#include "core/md5.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <random>
#include <string_view>

namespace storage
{

namespace
{

constexpr std::string_view kMagic = "maxivCOW";
constexpr uint32_t kVersion = 1;

constexpr size_t kVersionAt = 8;
constexpr size_t kModeAt = 12;
constexpr size_t kStateAt = 16;
constexpr size_t kOriginalKindAt = 20;
constexpr size_t kIDAt = 24;
constexpr size_t kDiskSizeAt = 40;
constexpr size_t kOriginalDateAt = 48;
constexpr size_t kOriginalChecksumAt = 56;
constexpr size_t kHasChecksumAt = 72;
constexpr size_t kPathLengthAt = 76;
constexpr size_t kOriginalIDAt = 80;
constexpr size_t kHeaderChecksumAt = 96;
constexpr size_t kFileVolumeAt = 112;
constexpr size_t kFileNumberAt = 128;
constexpr size_t kFileCreatedAt = 136;
constexpr size_t kPathAt = 256;
constexpr size_t kMaxPathLength = CowHeader::kSize - kPathAt;

template <typename T> void Put(uint8_t *at, T value)
{
	for (size_t i = 0; i < sizeof(T); ++i)
		at[i] = static_cast<uint8_t>(static_cast<uint64_t>(value) >> (8 * i));
}

template <typename T> T Get(const uint8_t *at)
{
	uint64_t value = 0;
	for (size_t i = 0; i < sizeof(T); ++i)
		value |= uint64_t{at[i]} << (8 * i);
	return static_cast<T>(value);
}

CowHeader::Checksum HeaderChecksum(std::array<uint8_t, CowHeader::kSize> bytes)
{
	std::fill_n(bytes.begin() + kHeaderChecksumAt, sizeof(CowHeader::Checksum), uint8_t{0});
	CowHeader::Checksum sum{};
	md5_buf(bytes.data(), bytes.size(), sum.data());
	return sum;
}

} // namespace

CowHeader::ID CowHeader::newID()
{
	std::random_device random;
	ID id{};
	for (size_t i = 0; i < id.size(); i += sizeof(uint32_t))
		Put(&id[i], static_cast<uint32_t>(random()));
	return id;
}

CowHeader::Bytes CowHeader::encode() const
{
	Bytes bytes{};
	std::memcpy(bytes.data(), kMagic.data(), kMagic.size());
	Put(&bytes[kVersionAt], kVersion);
	Put(&bytes[kModeAt], static_cast<uint32_t>(mode));
	Put(&bytes[kStateAt], static_cast<uint32_t>(state));
	Put(&bytes[kOriginalKindAt], static_cast<uint32_t>(originalKind));
	std::ranges::copy(id, &bytes[kIDAt]);
	Put(&bytes[kDiskSizeAt], diskSize);
	Put(&bytes[kOriginalDateAt], originalDate);
	if (originalChecksum) std::ranges::copy(*originalChecksum, &bytes[kOriginalChecksumAt]);
	Put(&bytes[kHasChecksumAt], uint32_t{originalChecksum.has_value()});
	Put(&bytes[kPathLengthAt], static_cast<uint32_t>(originalPath.size()));
	std::ranges::copy(originalID, &bytes[kOriginalIDAt]);
	std::ranges::copy(originalFile.volume, &bytes[kFileVolumeAt]);
	Put(&bytes[kFileNumberAt], originalFile.number);
	Put(&bytes[kFileCreatedAt], originalFile.created);
	std::ranges::copy(originalPath, &bytes[kPathAt]);
	std::ranges::copy(HeaderChecksum(bytes), &bytes[kHeaderChecksumAt]);
	return bytes;
}

CowHeader CowHeader::decode(const Bytes &bytes)
{
	CowHeader header;
	header.mode = static_cast<CowMode>(Get<uint32_t>(&bytes[kModeAt]));
	header.state = static_cast<State>(Get<uint32_t>(&bytes[kStateAt]));
	header.originalKind = static_cast<OriginalKind>(Get<uint32_t>(&bytes[kOriginalKindAt]));
	std::copy_n(&bytes[kIDAt], header.id.size(), header.id.begin());
	header.diskSize = Get<uint64_t>(&bytes[kDiskSizeAt]);
	header.originalDate = Get<int64_t>(&bytes[kOriginalDateAt]);
	if (Get<uint32_t>(&bytes[kHasChecksumAt]) != 0)
	{
		header.originalChecksum.emplace();
		std::copy_n(&bytes[kOriginalChecksumAt], sizeof(Checksum),
					header.originalChecksum->begin());
	}
	std::copy_n(&bytes[kOriginalIDAt], header.originalID.size(), header.originalID.begin());
	FileID &file = header.originalFile;
	std::copy_n(&bytes[kFileVolumeAt], file.volume.size(), file.volume.begin());
	file.number = Get<uint64_t>(&bytes[kFileNumberAt]);
	file.created = Get<int64_t>(&bytes[kFileCreatedAt]);
	const size_t length = std::min<size_t>(Get<uint32_t>(&bytes[kPathLengthAt]), kMaxPathLength);
	header.originalPath.assign(bytes.begin() + kPathAt, bytes.begin() + kPathAt + length);
	return header;
}

bool CowHeader::isValid() const
{
	return (mode == CowMode::Flush || mode == CowMode::Discard) &&
		   (state == State::Open || state == State::Flushing || state == State::Done) &&
		   (originalKind == OriginalKind::Image || originalKind == OriginalKind::CowFile);
}

std::error_code CowHeader::writeTo(HostFile &file) const
{
	if (originalPath.size() > kMaxPathLength)
		return std::make_error_code(std::errc::filename_too_long);
	return file.write(0, encode());
}

std::expected<CowHeader, CowHeader::Problem> CowHeader::readFrom(const HostFile &file)
{
	const auto size = file.size();
	if (!size) return std::unexpected(Problem::Unreadable);
	if (*size == 0) return std::unexpected(Problem::Unfinished);
	if (*size < kSize) return std::unexpected(Problem::Damaged);

	Bytes bytes{};
	if (file.read(0, bytes)) return std::unexpected(Problem::Unreadable);
	if (std::ranges::all_of(bytes, [](uint8_t b) { return b == 0; }))
		return std::unexpected(Problem::Unfinished);
	if (!std::equal(kMagic.begin(), kMagic.end(), bytes.begin()))
		return std::unexpected(Problem::Damaged);
	/* Before the checksum: another version may compute it differently */
	if (Get<uint32_t>(&bytes[kVersionAt]) != kVersion)
		return std::unexpected(Problem::NewerVersion);
	const Checksum expected = HeaderChecksum(bytes);
	if (!std::equal(expected.begin(), expected.end(), &bytes[kHeaderChecksumAt]))
		return std::unexpected(Problem::Damaged);

	const CowHeader header = decode(bytes);
	if (!header.isValid()) return std::unexpected(Problem::Damaged);
	return header;
}

} // namespace storage
