#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace appledouble
{

/* ── Constants ────────────────────────────────────── */

inline constexpr uint32_t kAppleDoubleMagic = 0x00051607u;
inline constexpr uint32_t kAppleDoubleVersion = 0x00020000u;
inline constexpr uint32_t kEntryIdResourceFork = 2u;
inline constexpr uint32_t kEntryIdFinderInfo = 9u;
inline constexpr uint32_t kFinderInfoSize = 32u;
inline constexpr uint32_t kHeaderSize = 26u;	// magic+ver+filler+nEntries
inline constexpr uint32_t kEntryDescSize = 12u; // per entry descriptor

/* ── Finder info ──────────────────────────────────── */

struct FinderInfo
{
	uint32_t type = 0;
	uint32_t creator = 0;
	uint16_t flags = 0;
	uint32_t location = 0;
	uint16_t folder = 0;

	bool operator==(const FinderInfo &) const = default;
};

/* ── Per-file metadata snapshot ───────────────────── */

struct FileInfo
{
	FinderInfo finder;
	uint32_t dataForkSize = 0;
	uint32_t rsrcForkSize = 0;
	uint32_t crDate = 0;
	uint32_t modDate = 0;
	bool isText = false;
};

/* ── Type/creator mapping ─────────────────────────── */

// Per-volume extension → type/creator table.  Each HostVolume owns one,
// loaded from .maxivmac/typemap.def if present, else from the global default.
class TypeMap
{
public:
	// Load mappings from a .def file.  Returns entry count, or -1 on error.
	int load(const std::filesystem::path &defPath);

	// Look up Finder type/creator for a file extension (e.g. ".txt").
	// Returns {????,????} if no mapping found.
	FinderInfo lookup(std::string_view extension) const;

	bool empty() const { return mappings_.empty(); }

private:
	struct Entry
	{
		std::string ext; // lowercased, e.g. ".txt"
		uint32_t type;
		uint32_t creator;
	};
	std::vector<Entry> mappings_;
};

// Global default mapping — used by the convenience free functions below
// and as fallback when a volume has no .maxivmac/typemap.def.
TypeMap &DefaultTypeMap();

// Load the global default mapping table.
int LoadTypeMappings(const std::filesystem::path &defPath);

// Look up using the global default mapping.
FinderInfo FinderInfoFromExtension(std::string_view extension);

/* ── Sidecar path ─────────────────────────────────── */

std::filesystem::path SidecarPathFor(const std::filesystem::path &hostPath);

/* ── Finder info access ───────────────────────────── */

FinderInfo GetFinderInfo(const std::filesystem::path &hostPath);
FinderInfo GetFinderInfo(const std::filesystem::path &hostPath, const TypeMap &typeMap);
void SetFinderInfo(const std::filesystem::path &hostPath, const FinderInfo &info);
void SetFinderInfo(const std::filesystem::path &hostPath, const FinderInfo &info,
				   const TypeMap &typeMap);

/* ── Directory Finder info (DInfo+DXInfo, raw 32 bytes) ─── */

// Read the raw 32-byte FinderInfo blob for a directory from its sidecar.
// Returns number of bytes copied (0 if no sidecar exists).
size_t GetDirFinderInfo(const std::filesystem::path &hostPath, uint8_t *outBuf, size_t len);

// Write the raw 32-byte FinderInfo blob for a directory to its sidecar.
void SetDirFinderInfo(const std::filesystem::path &hostPath, const uint8_t *data, size_t len);

/* ── Resource fork access ─────────────────────────── */

uint32_t ResourceForkSize(const std::filesystem::path &hostPath);

std::vector<uint8_t> ReadResourceFork(const std::filesystem::path &hostPath, uint32_t offset,
									  uint32_t count);

// Forks above this size are refused.  The whole fork is held in memory, and
// the Resource Manager can't address more than 16 MB.
inline constexpr uint32_t kMaxResourceForkSize = 0x01000000;

// Return false, changing nothing, if the fork would exceed the maximum.
bool WriteResourceFork(const std::filesystem::path &hostPath, uint32_t offset,
					   std::span<const uint8_t> data);

bool SetResourceForkSize(const std::filesystem::path &hostPath, uint32_t newSize);
bool SetResourceForkSize(const std::filesystem::path &hostPath, uint32_t newSize,
						 const TypeMap &typeMap);

/* ── Composite query ──────────────────────────────── */

FileInfo GetFileInfo(const std::filesystem::path &hostPath);
FileInfo GetFileInfo(const std::filesystem::path &hostPath, const TypeMap &typeMap);

/* ── Date handling ────────────────────────────────── */

uint32_t MacDateFromFileTime(std::filesystem::file_time_type ft);
void SetModDate(const std::filesystem::path &hostPath, uint32_t macDate);

/* ── Text conversion (whole-file) ─────────────────── */

std::vector<uint8_t> MacRomanFromUTF8File(const std::filesystem::path &hostPath);
uint32_t MacRomanSizeFromUTF8File(const std::filesystem::path &hostPath);
void UTF8FileFromMacRoman(const std::filesystem::path &hostPath, std::span<const uint8_t> macRoman);

// Truncate or zero-extend a UTF-8 file so that it holds macRomanSize Mac
// characters.  Returns false if the file can't be resized.
bool SetTextFileSize(const std::filesystem::path &hostPath, uint32_t macRomanSize);

/* ── Filename escaping ────────────────────────────── */

std::string HostNameFromMac(std::string_view macName);
std::optional<std::string> MacNameFromHost(std::string_view hostName);

/* ── Directory enumeration ────────────────────────── */

bool IsSidecar(std::string_view name);

/* ── Sidecar lifecycle ────────────────────────────── */

bool DeleteWithSidecar(const std::filesystem::path &hostPath);
// Never replaces an existing file: fails with std::errc::file_exists.
std::error_code RenameWithSidecar(const std::filesystem::path &oldPath,
								  const std::filesystem::path &newPath);

} // namespace appledouble
