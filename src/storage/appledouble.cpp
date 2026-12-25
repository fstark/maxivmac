#include "storage/appledouble.h"
#include "storage/appledouble_internal.h"
#include "storage/atomic_file.h"
#include "classic/mac_codes.h"
#include "classic/mac_time.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace appledouble
{

/* ════════════════════════════════════════════════════
   Type/Creator Mapping
   ════════════════════════════════════════════════════ */

namespace
{

constexpr FinderInfo kUnknownFinder = {classic::FourCC("????"), classic::FourCC("????"), 0};

uint32_t FourCCFromString(std::string_view s)
{
	if (s.size() != 4) return classic::FourCC("????");
	return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) |
		   (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16) |
		   (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8) |
		   static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
}

std::string ToLower(std::string_view sv)
{
	std::string result(sv);
	std::transform(result.begin(), result.end(), result.begin(),
				   [](unsigned char c) { return std::tolower(c); });
	return result;
}

} // anonymous namespace

/* ── TypeMap ──────────────────────────────────────── */

int TypeMap::load(const std::filesystem::path &defPath)
{
	std::ifstream file(defPath);
	if (!file.is_open()) return -1;

	mappings_.clear();
	std::string line;
	while (std::getline(file, line))
	{
		if (line.empty()) continue;
		auto first = line.find_first_not_of(" \t");
		if (first == std::string::npos) continue;
		if (line[first] == '#') continue;

		std::istringstream iss(line);
		std::string ext, typeStr, creatorStr;
		if (!(iss >> ext >> typeStr >> creatorStr)) continue;

		mappings_.push_back(
			{ToLower(ext), FourCCFromString(typeStr), FourCCFromString(creatorStr)});
	}
	return static_cast<int>(mappings_.size());
}

FinderInfo TypeMap::lookup(std::string_view extension) const
{
	if (mappings_.empty()) return kUnknownFinder;
	auto lower = ToLower(extension);
	for (const auto &m : mappings_)
	{
		if (m.ext == lower) return {m.type, m.creator, 0};
	}
	return kUnknownFinder;
}

TypeMap &DefaultTypeMap()
{
	static TypeMap s_default;
	return s_default;
}

int LoadTypeMappings(const std::filesystem::path &defPath)
{
	return DefaultTypeMap().load(defPath);
}

FinderInfo FinderInfoFromExtension(std::string_view extension)
{
	return DefaultTypeMap().lookup(extension);
}

/* ════════════════════════════════════════════════════
   Sidecar Path
   ════════════════════════════════════════════════════ */

std::filesystem::path SidecarPathFor(const std::filesystem::path &hostPath)
{
	return hostPath.parent_path() / ("._" + hostPath.filename().string());
}

/* ════════════════════════════════════════════════════
   Sidecar Binary Format (internal)
   ════════════════════════════════════════════════════ */

namespace detail
{

ParsedSidecar ParseSidecar(const std::filesystem::path &sidecarPath)
{
	ParsedSidecar bad;
	std::error_code ec;
	const auto size = std::filesystem::file_size(sidecarPath, ec);
	if (ec)
	{
		bad.damaged = std::filesystem::exists(std::filesystem::symlink_status(sidecarPath, ec));
		return bad;
	}
	if (size == 0) return bad; // nothing to lose
	bad.damaged = true;

	std::ifstream file(sidecarPath, std::ios::binary);
	if (!file.is_open()) return bad;

	// Read entire file
	std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
							  std::istreambuf_iterator<char>());

	if (data.size() < kHeaderSize) return bad;
	if (ReadBE32(data.data()) != kAppleDoubleMagic) return bad;
	if (ReadBE32(data.data() + 4) != kAppleDoubleVersion) return bad;

	uint16_t numEntries = ReadBE16(data.data() + 24);
	uint32_t descEnd = kHeaderSize + numEntries * kEntryDescSize;
	if (data.size() < descEnd) return bad;

	ParsedSidecar result;
	result.header.assign(data.begin(), data.begin() + kHeaderSize);
	for (uint16_t i = 0; i < numEntries; ++i)
	{
		const uint8_t *desc = data.data() + kHeaderSize + i * kEntryDescSize;
		const uint32_t id = ReadBE32(desc);
		const uint32_t offset = ReadBE32(desc + 4);
		const uint32_t length = ReadBE32(desc + 8);

		// Validate the entry data fits
		if (uint64_t{offset} + length > data.size()) return bad;
		std::vector<uint8_t> bytes(data.begin() + offset, data.begin() + offset + length);

		if (id == kEntryIdFinderInfo && length >= kFinderInfoSize)
		{
			result.finderInfoData = std::move(bytes);
			result.finderInfoOffset = offset;
		}
		else if (id == kEntryIdResourceFork)
		{
			result.resourceForkData = std::move(bytes);
			result.hasResourceEntry = true;
		}
		else
			result.entries.push_back({id, offset, std::move(bytes)});
	}

	result.valid = true;
	return result;
}

std::error_code SaveSidecar(const std::filesystem::path &sidecarPath, const ParsedSidecar &sidecar)
{
	if (sidecar.damaged) return std::make_error_code(std::errc::illegal_byte_sequence);

	struct Part
	{
		uint32_t id, offset;
		const std::vector<uint8_t> *data;
	};
	std::vector<Part> parts;
	for (const auto &e : sidecar.entries)
		parts.push_back({e.id, e.offset, &e.data});
	if (sidecar.HasFinderInfo())
		parts.push_back({kEntryIdFinderInfo, sidecar.finderInfoOffset, &sidecar.finderInfoData});
	std::ranges::stable_sort(parts, {}, &Part::offset);

	if (parts.empty() && !sidecar.HasResourceFork())
	{
		std::error_code ec;
		std::filesystem::remove(sidecarPath, ec); // OK if it doesn't exist
		return ec;
	}

	// The only part that changes size goes last, so that the others stay where
	// they are: macOS stores positions in the file.  For the same reason, an
	// empty one keeps its place in the table.
	if (sidecar.HasResourceFork() || (sidecar.hasResourceEntry && sidecar.HasFinderInfo()))
		parts.push_back({kEntryIdResourceFork, 0, &sidecar.resourceForkData});

	std::vector<uint8_t> output = sidecar.header;
	output.resize(kHeaderSize + parts.size() * kEntryDescSize, 0);
	WriteBE32(output.data(), kAppleDoubleMagic);
	WriteBE32(output.data() + 4, kAppleDoubleVersion);
	WriteBE16(output.data() + 24, static_cast<uint16_t>(parts.size()));

	for (size_t i = 0; i < parts.size(); ++i)
	{
		if (parts[i].offset > output.size()) output.resize(parts[i].offset, 0);
		uint8_t *desc = output.data() + kHeaderSize + i * kEntryDescSize;
		WriteBE32(desc, parts[i].id);
		WriteBE32(desc + 4, static_cast<uint32_t>(output.size()));
		WriteBE32(desc + 8, static_cast<uint32_t>(parts[i].data->size()));
		output.insert(output.end(), parts[i].data->begin(), parts[i].data->end());
	}
	return storage::ReplaceFile(sidecarPath,
								{reinterpret_cast<const char *>(output.data()), output.size()});
}

FinderInfo FinderInfoFromBlob(const std::vector<uint8_t> &blob)
{
	if (blob.size() < 10) return {};
	FinderInfo info;
	info.type = ReadBE32(blob.data());
	info.creator = ReadBE32(blob.data() + 4);
	info.flags = ReadBE16(blob.data() + 8);
	if (blob.size() >= 16)
	{
		info.location = ReadBE32(blob.data() + 10);
		info.folder = ReadBE16(blob.data() + 14);
	}
	return info;
}

std::vector<uint8_t> BlobFromFinderInfo(const FinderInfo &info)
{
	std::vector<uint8_t> blob(kFinderInfoSize, 0);
	WriteBE32(blob.data(), info.type);
	WriteBE32(blob.data() + 4, info.creator);
	WriteBE16(blob.data() + 8, info.flags);
	WriteBE32(blob.data() + 10, info.location);
	WriteBE16(blob.data() + 14, info.folder);
	return blob;
}

} // namespace detail

/* ════════════════════════════════════════════════════
   Finder Info Access
   ════════════════════════════════════════════════════ */

FinderInfo GetFinderInfo(const std::filesystem::path &hostPath, const TypeMap &typeMap)
{
	auto sc = detail::ParseSidecar(SidecarPathFor(hostPath));
	auto info = typeMap.lookup(hostPath.extension().string());
	if (!sc.HasFinderInfo()) return info;

	auto stored = detail::FinderInfoFromBlob(sc.finderInfoData);
	// macOS also writes sidecars just for extended attributes, with no type
	const bool untyped =
		sc.finderInfoData.size() > kFinderInfoSize && !stored.type && !stored.creator;
	if (untyped)
	{
		stored.type = info.type;
		stored.creator = info.creator;
	}
	return stored;
}

FinderInfo GetFinderInfo(const std::filesystem::path &hostPath)
{
	return GetFinderInfo(hostPath, DefaultTypeMap());
}

std::error_code SetFinderInfo(const std::filesystem::path &hostPath, const FinderInfo &info,
							  const TypeMap &typeMap)
{
	auto sidecarPath = SidecarPathFor(hostPath);
	auto sc = detail::ParseSidecar(sidecarPath);

	// Our 16 bytes.  Behind them may be more: a comment ID, a script code...
	auto blob = detail::BlobFromFinderInfo(info);
	if (sc.HasFinderInfo())
		std::copy_n(blob.begin(), 16, sc.finderInfoData.begin());
	else
		sc.finderInfoData = std::move(blob);

	// What the extension already says needs no sidecar
	if (info == typeMap.lookup(hostPath.extension().string()) &&
		std::all_of(sc.finderInfoData.begin() + 16, sc.finderInfoData.end(),
					[](uint8_t b) { return b == 0; }))
		sc.finderInfoData.clear();

	return detail::SaveSidecar(sidecarPath, sc);
}

std::error_code SetFinderInfo(const std::filesystem::path &hostPath, const FinderInfo &info)
{
	return SetFinderInfo(hostPath, info, DefaultTypeMap());
}

/* ════════════════════════════════════════════════════
   Directory Finder Info (raw DInfo+DXInfo blob)
   ════════════════════════════════════════════════════ */

size_t GetDirFinderInfo(const std::filesystem::path &hostPath, uint8_t *outBuf, size_t len)
{
	auto sc = detail::ParseSidecar(SidecarPathFor(hostPath));
	if (!sc.HasFinderInfo()) return 0;
	size_t toCopy = std::min(len, size_t{kFinderInfoSize});
	std::memcpy(outBuf, sc.finderInfoData.data(), toCopy);
	return toCopy;
}

std::error_code SetDirFinderInfo(const std::filesystem::path &hostPath, const uint8_t *data,
								 size_t len)
{
	auto sidecarPath = SidecarPathFor(hostPath);
	auto sc = detail::ParseSidecar(sidecarPath);
	if (!sc.HasFinderInfo()) sc.finderInfoData.assign(kFinderInfoSize, 0);
	std::memcpy(sc.finderInfoData.data(), data, std::min(len, size_t{kFinderInfoSize}));
	return detail::SaveSidecar(sidecarPath, sc);
}

/* ════════════════════════════════════════════════════
   Resource Fork Access
   ════════════════════════════════════════════════════ */

uint32_t ResourceForkSize(const std::filesystem::path &hostPath)
{
	auto sc = detail::ParseSidecar(SidecarPathFor(hostPath));
	if (!sc.valid) return 0;
	return static_cast<uint32_t>(sc.resourceForkData.size());
}

std::vector<uint8_t> ReadResourceFork(const std::filesystem::path &hostPath, uint32_t offset,
									  uint32_t count)
{
	auto sc = detail::ParseSidecar(SidecarPathFor(hostPath));
	if (!sc.valid || !sc.HasResourceFork()) return {};

	uint32_t forkSize = static_cast<uint32_t>(sc.resourceForkData.size());
	if (offset >= forkSize) return {};
	uint32_t avail = forkSize - offset;
	uint32_t toRead = std::min(count, avail);

	return {sc.resourceForkData.begin() + offset, sc.resourceForkData.begin() + offset + toRead};
}

std::error_code WriteResourceFork(const std::filesystem::path &hostPath, uint32_t offset,
								  std::span<const uint8_t> data)
{
	if (data.empty()) return {};

	// 64-bit: the offset comes from the guest and may be anything
	uint64_t needed = uint64_t{offset} + data.size();
	if (needed > kMaxResourceForkSize) return std::make_error_code(std::errc::file_too_large);

	auto sidecarPath = SidecarPathFor(hostPath);
	auto sc = detail::ParseSidecar(sidecarPath);
	auto &fork = sc.resourceForkData;
	if (needed > fork.size()) fork.resize(static_cast<size_t>(needed), 0);
	std::memcpy(fork.data() + offset, data.data(), data.size());
	return detail::SaveSidecar(sidecarPath, sc);
}

std::error_code SetResourceForkSize(const std::filesystem::path &hostPath, uint32_t newSize,
									const TypeMap &typeMap)
{
	if (newSize > kMaxResourceForkSize) return std::make_error_code(std::errc::file_too_large);

	auto sidecarPath = SidecarPathFor(hostPath);
	auto sc = detail::ParseSidecar(sidecarPath);
	sc.resourceForkData.resize(newSize, 0);
	if (newSize == 0 && sc.finderInfoData.size() == kFinderInfoSize)
	{
		// Without a fork, the type may be just what the extension says
		auto blob = detail::BlobFromFinderInfo(typeMap.lookup(hostPath.extension().string()));
		if (sc.finderInfoData == blob) sc.finderInfoData.clear();
	}
	return detail::SaveSidecar(sidecarPath, sc);
}

std::error_code SetResourceForkSize(const std::filesystem::path &hostPath, uint32_t newSize)
{
	return SetResourceForkSize(hostPath, newSize, DefaultTypeMap());
}

/* ════════════════════════════════════════════════════
   Date Handling
   ════════════════════════════════════════════════════ */

uint32_t MacDateFromFileTime(std::filesystem::file_time_type ft)
{
	auto sys = std::chrono::file_clock::to_sys(ft);
	auto epoch = sys.time_since_epoch();
	auto secs = std::chrono::duration_cast<std::chrono::seconds>(epoch).count();
	return classic::MacFromUnixTime(secs);
}

void SetModDate(const std::filesystem::path &hostPath, uint32_t macDate)
{
	auto secs = classic::UnixFromMacTime(macDate);
	auto sys = std::chrono::system_clock::time_point(std::chrono::seconds(secs));
	auto ft = std::chrono::file_clock::from_sys(sys);
	std::error_code ec;
	std::filesystem::last_write_time(hostPath, ft, ec);
}

/* ════════════════════════════════════════════════════
   Composite Query
   ════════════════════════════════════════════════════ */

FileInfo GetFileInfo(const std::filesystem::path &hostPath, const TypeMap &typeMap)
{
	FileInfo info;
	info.finder = GetFinderInfo(hostPath, typeMap);
	info.rsrcForkSize = ResourceForkSize(hostPath);
	info.isText = (info.finder.type == classic::FourCC("TEXT"));

	// The file may vanish at any time: another program owns the folder too
	std::error_code ec;
	auto ft = std::filesystem::last_write_time(hostPath, ec);
	info.modDate = ec ? 0 : MacDateFromFileTime(ft);
	info.crDate = info.modDate; // POSIX has no creation date generally

	if (info.isText)
	{
		info.dataForkSize = MacRomanSizeFromUTF8File(hostPath);
	}
	else
	{
		auto size = std::filesystem::file_size(hostPath, ec);
		info.dataForkSize = ec ? 0 : static_cast<uint32_t>(size);
	}

	return info;
}

FileInfo GetFileInfo(const std::filesystem::path &hostPath)
{
	return GetFileInfo(hostPath, DefaultTypeMap());
}

/* ════════════════════════════════════════════════════
   Sidecar Lifecycle
   ════════════════════════════════════════════════════ */

bool DeleteWithSidecar(const std::filesystem::path &hostPath)
{
	// The file goes first: if that fails, it still has its resource fork
	std::error_code ec;
	if (!std::filesystem::remove(hostPath, ec)) return false;
	std::filesystem::remove(SidecarPathFor(hostPath), ec); // OK if doesn't exist
	return true;
}

/* Plain rename() silently replaces the destination, which may be a file the
   user has just put there. */
static std::error_code RenameNoReplace(const std::filesystem::path &oldPath,
									   const std::filesystem::path &newPath)
{
#ifdef __APPLE__
	if (renamex_np(oldPath.c_str(), newPath.c_str(), RENAME_EXCL) == 0) return {};
	if (errno != ENOTSUP) return {errno, std::generic_category()};
	// Volume without exclusive rename (some network and FAT volumes)
#endif
	std::error_code ec;
	if (std::filesystem::exists(std::filesystem::symlink_status(newPath, ec)))
		return std::make_error_code(std::errc::file_exists);
	std::filesystem::rename(oldPath, newPath, ec);
	return ec;
}

std::error_code RenameWithSidecar(const std::filesystem::path &oldPath,
								  const std::filesystem::path &newPath)
{
	if (auto ec = RenameNoReplace(oldPath, newPath)) return ec;

	// A sidecar already at the destination has no file, so it can go
	std::error_code ec, ignored;
	auto oldSidecar = SidecarPathFor(oldPath);
	if (!std::filesystem::exists(oldSidecar, ignored)) return {};
	std::filesystem::rename(oldSidecar, SidecarPathFor(newPath), ec);
	if (ec) RenameNoReplace(newPath, oldPath); // keep the file and its resources together
	return ec;
}

} // namespace appledouble
