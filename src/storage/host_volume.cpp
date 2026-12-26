#include "storage/host_volume.h"
#include "classic/mac_codes.h"
#include "classic/mac_time.h"
#include "config/mac_file.h"
#include "core/diag.h"
#include "platform/common/path_utils.h"
#include "util/macroman.h"

#define CACHE_LOG(fmt, ...) DIAG(CACHE, fmt "\n", ##__VA_ARGS__)

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace storage
{

namespace fs = std::filesystem;

namespace
{

OSErr OSErrFrom(const std::error_code &ec)
{
	if (!ec) return kNoErr;
	if (ec == std::errc::no_space_on_device || ec == std::errc::file_too_large) return kDskFulErr;
	if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted ||
		ec == std::errc::read_only_file_system)
		return kWrPermErr;
	return kIoErr;
}

/* The Mac would see a wrapped size, and copy only a part */
bool TooLarge(const fs::path &path)
{
	std::error_code ec;
	auto size = fs::file_size(path, ec);
	return !ec && size > kMaxForkSize;
}

} // namespace

/* ── CnidTable ────────────────────────────────────── */

bool CnidKey::operator==(const CnidKey &o) const
{
	if (parentDirID != o.parentDirID) return false;
	if (macName.size() != o.macName.size()) return false;
	for (size_t i = 0; i < macName.size(); ++i)
	{
		if (tolower(static_cast<unsigned char>(macName[i])) !=
			tolower(static_cast<unsigned char>(o.macName[i])))
			return false;
	}
	return true;
}

std::size_t CnidKeyHash::operator()(const CnidKey &k) const
{
	// FNV-1a hash of case-folded macName, mixed with parentDirID
	std::size_t h = 14695981039346656037ULL;
	for (unsigned char c : k.macName)
	{
		h ^= static_cast<std::size_t>(tolower(c));
		h *= 1099511628211ULL;
	}
	return h ^ std::hash<uint32_t>{}(k.parentDirID);
}

uint32_t CnidTable::resolve(uint32_t parentDirID, std::string_view macName,
							std::string_view hostPath)
{
	CnidKey key{parentDirID, std::string(macName)};
	auto it = forward_.find(key);
	if (it != forward_.end()) return it->second;

	uint32_t cnid = nextCnid_++;
	forward_[key] = cnid;
	reverse_[cnid] = CnidValue{key, std::string(hostPath)};

	CACHE_LOG("resolve: new cnid=%u parent=%u name=\"%s\"", cnid, parentDirID,
			  std::string(macName).c_str());
	return cnid;
}

const CnidValue *CnidTable::reverse(uint32_t cnid) const
{
	auto it = reverse_.find(cnid);
	return it != reverse_.end() ? &it->second : nullptr;
}

void CnidTable::updateKey(uint32_t cnid, uint32_t newParentDirID, std::string_view newMacName,
						  std::string_view newHostPath)
{
	auto rit = reverse_.find(cnid);
	if (rit == reverse_.end()) return;

	// Erase old forward entry
	forward_.erase(rit->second.key);

	// Build new key
	CnidKey newKey{newParentDirID, std::string(newMacName)};
	forward_[newKey] = cnid;
	rit->second.key = newKey;
	rit->second.hostPath = std::string(newHostPath);

	CACHE_LOG("updateKey: cnid=%u -> parent=%u name=\"%s\"", cnid, newParentDirID,
			  std::string(newMacName).c_str());
}

void CnidTable::updateHostPath(uint32_t cnid, std::string_view newHostPath)
{
	auto rit = reverse_.find(cnid);
	if (rit == reverse_.end()) return;
	rit->second.hostPath = std::string(newHostPath);

	CACHE_LOG("updateHostPath: cnid=%u -> \"%s\"", cnid, std::string(newHostPath).c_str());
}

std::string CnidTable::hostPathOf(uint32_t cnid) const
{
	const CnidValue *val = reverse(cnid);
	if (!val) return {};
	if (cnid == HostVolume::kRootDirID) return val->hostPath;
	const std::string parent = hostPathOf(val->key.parentDirID);
	if (parent.empty()) return {};
	return parent + "/" + fs::path(val->hostPath).filename().string();
}

void CnidTable::clear()
{
	CACHE_LOG("clear: dropping %zu entries", forward_.size());
	forward_.clear();
	reverse_.clear();
	scanned_.clear();
	nextCnid_ = 16;
}

void CnidTable::setRoot(std::string_view name, std::string_view hostPath)
{
	reverse_[HostVolume::kRootDirID] =
		CnidValue{{HostVolume::kRootParentID, std::string(name)}, std::string(hostPath)};
}

uint32_t CnidTable::nextCnid() const
{
	return nextCnid_;
}

bool CnidTable::isScanned(uint32_t dirID) const
{
	return scanned_.contains(dirID);
}
void CnidTable::markScanned(uint32_t dirID)
{
	scanned_.insert(dirID);
}
void CnidTable::clearScannedFor(uint32_t dirID)
{
	scanned_.erase(dirID);
}
void CnidTable::clearScanned()
{
	scanned_.clear();
}

std::size_t CnidTable::size() const
{
	return forward_.size();
}

/* ── Helpers ──────────────────────────────────────── */

uint32_t HostVolume::currentMacDate()
{
	auto now = std::chrono::system_clock::now();
	auto secs = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
	return classic::MacFromUnixTime(secs);
}

/* ── Mount ────────────────────────────────────────── */

bool HostVolume::mount(const std::filesystem::path &hostDir)
{
	std::error_code ec;
	if (!fs::is_directory(hostDir, ec)) return false;

	rootPath_ = hostDir;
	catalog_.clear();
	closeAllForks();
	guestCreated_.clear();
	textStats_ = {};

	/* Load the global default mapping (once per process) */
	static bool s_typesLoaded = false;
	if (!s_typesLoaded)
	{
		appledouble::LoadTypeMappings(DataPath("debug/typemap.def"));
		s_typesLoaded = true;
	}

	/* Per-volume mapping from .maxivmac/typemap.def, else global default */
	auto volumeMap = hostDir / ".maxivmac" / "typemap.def";
	if (typeMap_.load(volumeMap) < 0) typeMap_ = appledouble::DefaultTypeMap();

	// Initialize CNID table.  Register root directory (CNID 2).
	cnidTable_.clear();
	cnidTable_.setRoot(rootPath_.filename().string(), rootPath_.string());
	folders_.clear();

	// Scan root directory only — subdirectories are scanned lazily
	// when the guest accesses them.
	ensureScanned(kRootDirID);
	measure();

	CACHE_LOG("mount: root=\"%s\" rootChildren=%d cnids=%zu", rootPath_.string().c_str(),
			  childCount(kRootDirID), cnidTable_.size());

	/* Load root directory Finder info from sidecar */
	appledouble::GetDirFinderInfo(hostDir, rootDirFinderInfo_, 32);

	mounted_ = true;
	return true;
}

bool HostVolume::isMounted() const
{
	return mounted_;
}

void HostVolume::setVirtualIcon(std::vector<uint8_t> rsrcFork)
{
	/* Remove any existing virtual Icon\r entry */
	std::erase_if(catalog_, [](const CatalogEntry &e) { return e.isVirtual; });
	virtualIconFork_ = std::move(rsrcFork);

	if (virtualIconFork_.empty())
	{
		return;
	}

	CatalogEntry ce{};
	ce.cnid = cnidTable_.resolve(kRootDirID, "Icon\r", "");
	ce.parentDirID = kRootDirID;
	ce.isDirectory = false;
	ce.macName = std::string("Icon\r");
	ce.type = 0;			 /* no type */
	ce.creator = 0;			 /* no creator */
	ce.finderFlags = 0x4000; /* kIsInvisible */
	ce.dataForkSize = 0;
	ce.rsrcForkSize = static_cast<uint32_t>(virtualIconFork_.size());
	ce.isVirtual = true;
	catalog_.push_back(std::move(ce));
}

/* ── Slot identity ────────────────────────────────── */

void HostVolume::setSlot(int slot)
{
	slot_ = slot;
}

int HostVolume::slot() const
{
	return slot_;
}

int16_t HostVolume::guestVRefNum() const
{
	return static_cast<int16_t>(-(kBaseVRefNum + slot_));
}

int16_t HostVolume::guestDriveNum() const
{
	return static_cast<int16_t>(kBaseDriveNum + slot_);
}

void HostVolume::closeAllForks()
{
	for (auto &[handle, of] : openForks_)
	{
		if (of.fp)
		{
			std::fclose(of.fp);
			of.fp = nullptr;
		}
	}
	openForks_.clear();
}

/* ── Catalog queries ──────────────────────────────── */

const CatalogEntry *HostVolume::findByCNID(uint32_t cnid)
{
	// Fast path: entry is in catalog
	for (const auto &e : catalog_)
		if (e.cnid == cnid) return &e;

	// Resurrection: entry was evicted or never scanned.
	// Look up identity from cnidTable to find its parent, then
	// scan that parent directory to re-populate.
	auto *val = cnidTable_.reverse(cnid);
	if (!val) return nullptr;

	CACHE_LOG("findByCNID: resurrecting cnid=%u parent=%u name=\"%s\"", cnid, val->key.parentDirID,
			  val->key.macName.c_str());

	ensureScanned(val->key.parentDirID);

	// Retry after scanning
	for (const auto &e : catalog_)
		if (e.cnid == cnid) return &e;

	CACHE_LOG("findByCNID: resurrection failed cnid=%u (deleted from disk)", cnid);
	return nullptr;
}

const CatalogEntry *HostVolume::findByName(uint32_t parentDirID, std::string_view macName)
{
	ensureScanned(parentDirID);
	for (const auto &e : catalog_)
	{
		if (e.parentDirID != parentDirID) continue;
		if (e.macName.size() != macName.size()) continue;
		bool match = true;
		for (size_t i = 0; i < macName.size(); ++i)
		{
			if (tolower(static_cast<unsigned char>(e.macName[i])) !=
				tolower(static_cast<unsigned char>(macName[i])))
			{
				match = false;
				break;
			}
		}
		if (match) return &e;
	}
	return nullptr;
}

OSErr HostVolume::resolvePath(uint32_t startDirID, std::string_view hfsPath, uint32_t &outDirID,
							  std::string &outName)
{
	outDirID = startDirID;
	outName.clear();
	const auto colon = hfsPath.find(':');
	if (colon == std::string_view::npos)
	{
		outName = hfsPath;
		return kNoErr;
	}
	if (colon != 0) outDirID = kRootDirID;

	/* What is left holds names, each after a single colon.  An empty name means
	   two colons in a row: up one level. */
	std::string_view rest = hfsPath.substr(colon + 1);
	while (!rest.empty())
	{
		const auto sep = rest.find(':');
		const auto name = rest.substr(0, sep);
		rest = (sep == std::string_view::npos) ? std::string_view{} : rest.substr(sep + 1);
		if (name.empty())
		{
			const CnidValue *val = cnidTable_.reverse(outDirID);
			if (!val || outDirID == kRootDirID) return kDirNFErr;
			outDirID = val->key.parentDirID;
			continue;
		}
		if (rest.empty())
		{
			outName = name;
			return kNoErr;
		}
		const CatalogEntry *e = findByName(outDirID, name);
		if (!e || !e->isDirectory) return kDirNFErr;
		outDirID = e->cnid;
	}
	return kNoErr;
}

const CatalogEntry *HostVolume::findByPath(uint32_t startDirID, std::string_view hfsPath)
{
	uint32_t dirID;
	std::string name;
	if (resolvePath(startDirID, hfsPath, dirID, name) != kNoErr) return nullptr;
	return name.empty() ? findByCNID(dirID) : findByName(dirID, name);
}

const CatalogEntry *HostVolume::nthChild(uint32_t parentDirID, int index)
{
	ensureScanned(parentDirID);
	int count = 0;
	for (const auto &e : catalog_)
	{
		if (e.parentDirID == parentDirID)
		{
			++count;
			if (count == index) return &e;
		}
	}
	return nullptr;
}

int HostVolume::childCount(uint32_t parentDirID)
{
	ensureScanned(parentDirID);
	int count = 0;
	for (const auto &e : catalog_)
		if (e.parentDirID == parentDirID) ++count;
	return count;
}

void HostVolume::measure()
{
	constexpr uint32_t kBlock = 32768;
	constexpr uint32_t kMaxBlocks = 65535, kMaxFree = 32000, kLowFree = 3200;
	constexpr int kMaxEntries = 5000; // a shared home folder must not stop the Mac

	uint32_t total = info_.totalBlocks; // 0 the first time
	info_ = {};
	wroteFile_ = false;
	std::error_code ec, sizeEc;
	int entries = 0;
	fs::recursive_directory_iterator it(rootPath_, fs::directory_options::skip_permission_denied,
										ec);
	for (; !ec && it != fs::recursive_directory_iterator() && entries < kMaxEntries;
		 it.increment(ec), ++entries)
	{
		const std::string name = it->path().filename().string();
		const bool sidecar = appledouble::IsSidecar(name);
		if (it->is_directory(sizeEc))
		{
			if (name.starts_with('.'))
				it.disable_recursion_pending();
			else
				++info_.dirs;
		}
		else if ((sidecar || !name.starts_with('.')) && it->is_regular_file(sizeEc))
		{
			const auto size = it->file_size(sizeEc);
			if (!sizeEc) info_.bytes += size;
			if (!sidecar) ++info_.files;
		}
	}

	const auto space = fs::space(rootPath_, ec);
	const auto hostFree =
		ec ? 0 : static_cast<uint32_t>(std::min<uint64_t>(space.available / kBlock, kMaxFree));
	const auto used = static_cast<uint32_t>(
		std::min<uint64_t>((info_.bytes + kBlock - 1) / kBlock, kMaxBlocks - hostFree));
	// Older Finders read the total once.  It only grows when the host adds so
	// much that the Mac would have no room to save.
	if (total < used + std::min(hostFree, kLowFree)) total = used + hostFree;
	info_.totalBlocks = total;
	info_.freeBlocks = std::min(total - used, hostFree);
#ifdef __APPLE__ // aliases remember it, so it should stay the same
	struct stat st;
	if (stat(rootPath_.c_str(), &st) == 0)
		info_.crDate = classic::MacFromUnixTime(st.st_birthtimespec.tv_sec);
#else
	const auto time = fs::last_write_time(rootPath_, ec);
	if (!ec) info_.crDate = appledouble::MacDateFromFileTime(time);
#endif
}

/* ── File/directory creation ──────────────────────── */

/* The three operations below may find something on the host that is not in the
   catalog: a file added since the last scan, or one the guest can't see.  They
   leave it alone, and drop the folder's entries so that the next look shows it. */

uint32_t HostVolume::createFile(uint32_t parentDirID, std::string_view macName, OSErr &errOut)
{
	if (findByName(parentDirID, macName))
	{
		errOut = kDupFNErr;
		return 0;
	}

	std::string parentPath = resolveParentPath(parentDirID);
	if (parentPath.empty())
	{
		errOut = kDirNFErr;
		return 0;
	}

	std::string hostName = appledouble::HostNameFromMac(macName);
	std::string hostPath = parentPath + "/" + hostName;

	// Not fopen: the C library of Windows x64 doesn't know "x", fail if it exists
	const int fd = open(hostPath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
	if (fd < 0)
	{
		errOut = (errno == EEXIST) ? kDupFNErr : kIoErr;
		if (errOut == kDupFNErr) invalidateDir(parentDirID);
		return 0;
	}
	close(fd);

	CatalogEntry ce{};
	ce.cnid = cnidTable_.resolve(parentDirID, macName, hostPath);
	ce.parentDirID = parentDirID;
	ce.hostPath = hostPath;
	ce.macName = std::string(macName);
	ce.isDirectory = false;
	ce.dataForkSize = 0;
	/* As the next scan will see it, so that its text is converted from the start */
	auto finder = appledouble::GetFinderInfo(hostPath, typeMap_);
	ce.type = finder.type;
	ce.creator = finder.creator;
	ce.isText = (ce.type == classic::FourCC("TEXT"));
	guestCreated_.insert(ce.cnid);
	ce.crDate = currentMacDate();
	ce.modDate = ce.crDate;
	catalog_.push_back(std::move(ce));

	errOut = kNoErr;
	return catalog_.back().cnid;
}

uint32_t HostVolume::createDir(uint32_t parentDirID, std::string_view macName, OSErr &errOut)
{
	if (findByName(parentDirID, macName))
	{
		errOut = kDupFNErr;
		return 0;
	}

	std::string parentPath = resolveParentPath(parentDirID);
	if (parentPath.empty())
	{
		errOut = kDirNFErr;
		return 0;
	}

	std::string hostName = appledouble::HostNameFromMac(macName);
	std::string hostPath = parentPath + "/" + hostName;

	std::error_code ec;
	if (!fs::create_directory(hostPath, ec))
	{
		std::error_code ignored;
		errOut = fs::exists(fs::symlink_status(hostPath, ignored)) ? kDupFNErr : kIoErr;
		if (errOut == kDupFNErr) invalidateDir(parentDirID);
		return 0;
	}

	CatalogEntry ce{};
	ce.cnid = cnidTable_.resolve(parentDirID, macName, hostPath);
	ce.parentDirID = parentDirID;
	ce.hostPath = hostPath;
	ce.macName = std::string(macName);
	ce.isDirectory = true;
	ce.crDate = currentMacDate();
	ce.modDate = ce.crDate;
	catalog_.push_back(std::move(ce));

	errOut = kNoErr;
	return catalog_.back().cnid;
}

/* ── Deletion ─────────────────────────────────────── */

OSErr HostVolume::remove(uint32_t parentDirID, std::string_view macName)
{
	const CatalogEntry *e = findByName(parentDirID, macName);
	if (!e) return kFnfErr;

	/* childCount() may load the folder, which moves the catalog in memory */
	const uint32_t cnid = e->cnid;
	const bool isDir = e->isDirectory, isVirtual = e->isVirtual;
	const std::string hostPath = e->hostPath;

	if (isDir && childCount(cnid) > 0) return kFBsyErr;
	if (std::ranges::any_of(openForks_, [&](const auto &f) { return f.second.cnid == cnid; }))
		return kFBsyErr;
	if (!isVirtual && !appledouble::DeleteWithSidecar(hostPath))
	{
		/* Already gone is fine.  A folder that won't go still holds files
		   the guest can't see. */
		std::error_code ec;
		if (fs::exists(fs::symlink_status(hostPath, ec))) return isDir ? kFBsyErr : kIoErr;
	}

	for (auto it = catalog_.begin(); it != catalog_.end(); ++it)
	{
		if (it->cnid == cnid)
		{
			catalog_.erase(it);
			break;
		}
	}
	return kNoErr;
}

/* ── Move / rename ────────────────────────────────── */

OSErr HostVolume::renameOnHost(const std::string &from, const std::string &to, uint32_t dstDirID)
{
	auto ec = appledouble::RenameWithSidecar(from, to);
	if (!ec) return kNoErr;
	if (ec != std::errc::file_exists) return kIoErr;
	invalidateDir(dstDirID);
	return kDupFNErr;
}

OSErr HostVolume::move(uint32_t srcDirID, std::string_view macName, uint32_t dstDirID)
{
	const CatalogEntry *e = findByName(srcDirID, macName);
	if (!e) return kFnfErr;

	std::string dstPath = resolveParentPath(dstDirID);
	if (dstPath.empty()) return kFnfErr;

	uint32_t cnid = e->cnid;
	std::string oldHostPath = e->hostPath;
	bool isDir = e->isDirectory;
	std::string newHostPath = dstPath + "/" + fs::path(oldHostPath).filename().string();

	if (srcDirID == dstDirID) return kNoErr;
	for (uint32_t dir = dstDirID; dir != kRootDirID;) // not into itself
	{
		if (dir == cnid) return kBadMovErr;
		auto *val = cnidTable_.reverse(dir);
		if (!val) return kDirNFErr;
		dir = val->key.parentDirID;
	}
	if (findByName(dstDirID, macName)) return kDupFNErr; // may invalidate e
	if (OSErr err = renameOnHost(oldHostPath, newHostPath, dstDirID)) return err;

	for (auto &entry : catalog_)
	{
		if (entry.cnid == cnid)
		{
			entry.parentDirID = dstDirID;
			entry.hostPath = newHostPath;
		}
		else if (isDir && entry.hostPath.size() > oldHostPath.size() &&
				 entry.hostPath.compare(0, oldHostPath.size(), oldHostPath) == 0 &&
				 entry.hostPath[oldHostPath.size()] == '/')
		{
			entry.hostPath = newHostPath + entry.hostPath.substr(oldHostPath.size());
		}
	}

	// Keep CnidTable in sync so that re-scans after invalidation
	// match the new location to the existing CNID.
	cnidTable_.updateKey(cnid, dstDirID, macName, newHostPath);
	CACHE_LOG("move: cnid=%u \"%s\" dir=%u -> dir=%u", cnid, std::string(macName).c_str(), srcDirID,
			  dstDirID);

	return kNoErr;
}

OSErr HostVolume::rename(uint32_t dirID, std::string_view oldMacName, std::string_view newMacName)
{
	if (newMacName.empty() || newMacName.size() > 31) return kParamErr;

	const CatalogEntry *e = findByName(dirID, oldMacName);
	if (!e) return kFnfErr;

	if (findByName(dirID, newMacName)) return kDupFNErr;

	std::string parentPath = resolveParentPath(dirID);
	if (parentPath.empty()) return kDirNFErr;

	std::string newHostName = appledouble::HostNameFromMac(newMacName);
	std::string newHostPath = parentPath + "/" + newHostName;

	uint32_t cnid = e->cnid;
	std::string oldHostPath = e->hostPath;
	bool isDir = e->isDirectory;

	if (OSErr err = renameOnHost(oldHostPath, newHostPath, dirID)) return err;

	for (auto &entry : catalog_)
	{
		if (entry.cnid == cnid)
		{
			entry.hostPath = newHostPath;
			entry.macName = std::string(newMacName);
		}
		else if (isDir && entry.hostPath.size() > oldHostPath.size() &&
				 entry.hostPath.compare(0, oldHostPath.size(), oldHostPath) == 0 &&
				 entry.hostPath[oldHostPath.size()] == '/')
		{
			entry.hostPath = newHostPath + entry.hostPath.substr(oldHostPath.size());
		}
	}

	// Keep CnidTable in sync so that re-scans after invalidation
	// match the new name to the existing CNID.
	cnidTable_.updateKey(cnid, dirID, newMacName, newHostPath);
	CACHE_LOG("rename: cnid=%u \"%s\" -> \"%s\" in dir=%u", cnid, std::string(oldMacName).c_str(),
			  std::string(newMacName).c_str(), dirID);

	return kNoErr;
}

/* ── Metadata ─────────────────────────────────────── */

OSErr HostVolume::setFileInfo(uint32_t cnid, uint32_t type, uint32_t creator, uint16_t flags,
							  uint32_t location, uint16_t folder)
{
	CatalogEntry *e = mutableFindByCNID(cnid);
	if (!e || e->isDirectory) return kFnfErr;

	/* A position that can't be stored, on a read-only folder, isn't worth an alert */
	auto ec =
		appledouble::SetFinderInfo(e->hostPath, {type, creator, flags, location, folder}, typeMap_);
	if (ec && (type != e->type || creator != e->creator)) return OSErrFrom(ec);

	const bool toText = (type == classic::FourCC("TEXT"));
	if (toText != e->isText && guestCreated_.contains(cnid))
	{
		ec = toText ? appledouble::ConvertFileToText(e->hostPath)
					: appledouble::ConvertFileFromText(e->hostPath);
		if (ec) return OSErrFrom(ec);
		reopenFiles(cnid);
	}

	e->type = type;
	e->creator = creator;
	e->finderFlags = flags;
	e->fdLocation = location;
	e->fdFldr = folder;

	bool wasText = e->isText;
	e->isText = toText;
	if (e->isText != wasText) invalidateTextSize(*e);

	return kNoErr;
}

bool HostVolume::getDirInfo(uint32_t cnid, std::array<uint8_t, 16> &dinfo,
							std::array<uint8_t, 16> &dxinfo)
{
	if (cnid == kRootDirID)
	{
		std::memcpy(dinfo.data(), rootDirFinderInfo_, 16);
		std::memcpy(dxinfo.data(), rootDirFinderInfo_ + 16, 16);
		return true;
	}
	const CatalogEntry *e = findByCNID(cnid);
	if (!e || !e->isDirectory) return false;
	std::memcpy(dinfo.data(), e->dirFinderInfo, 16);
	std::memcpy(dxinfo.data(), e->dirFinderInfo + 16, 16);
	return true;
}

OSErr HostVolume::setDirInfo(uint32_t cnid, const std::array<uint8_t, 16> &dinfo,
							 const std::array<uint8_t, 16> &dxinfo)
{
	if (cnid == kRootDirID)
	{
		std::memcpy(rootDirFinderInfo_, dinfo.data(), 16);
		std::memcpy(rootDirFinderInfo_ + 16, dxinfo.data(), 16);
		appledouble::SetDirFinderInfo(rootPath_, rootDirFinderInfo_, 32);
		return kNoErr;
	}
	CatalogEntry *e = mutableFindByCNID(cnid);
	if (!e || !e->isDirectory) return kFnfErr;
	std::memcpy(e->dirFinderInfo, dinfo.data(), 16);
	std::memcpy(e->dirFinderInfo + 16, dxinfo.data(), 16);
	appledouble::SetDirFinderInfo(e->hostPath, e->dirFinderInfo, 32);
	return kNoErr;
}

/* ── Fork I/O ─────────────────────────────────────── */

uint32_t HostVolume::openFork(uint32_t cnid, ForkType fork, uint32_t &outSize, OSErr &errOut,
							  uint8_t permission)
{
	const CatalogEntry *e = findByCNID(cnid);
	if (!e || e->isDirectory)
	{
		errOut = kFnfErr;
		return 0;
	}

	/* ── Conflict check (IM IV rules) ─────────────────
	   permission 0 = fsCurPerm (default/write)
	   permission 1 = fsRdPerm  (read only)
	   permission 2 = fsWrPerm  (write)
	   permission 3 = fsRdWrPerm (exclusive read/write) */
	for (auto &[_, of] : openForks_)
	{
		if (of.cnid != cnid || of.fork != fork) continue;
		/* Exclusive open conflicts with any existing open of the same fork */
		if (permission == 3)
		{
			errOut = kOpWrErr;
			return 0;
		}
		/* Write or default open conflicts with existing write path */
		if ((permission == 0 || permission == 2) && of.hasWrite)
		{
			errOut = kOpWrErr;
			return 0;
		}
	}

	/* The host has the last word.  As on a locked file, asking for writing
	   fails, and "whatever is allowed" (0) opens for reading. */
	FILE *fp = nullptr;
	bool canWrite = false;
	if (!e->isVirtual)
	{
		fp = fopen(e->hostPath.c_str(), "r+b");
		canWrite = (fp != nullptr);
		if (!fp) fp = fopen(e->hostPath.c_str(), "rb");
		if (!fp)
		{
			errOut = (errno == ENOENT) ? kFnfErr : (errno == EACCES) ? kPermErr : kIoErr;
			return 0;
		}
		if (!canWrite && permission >= 2)
		{
			fclose(fp);
			errOut = kPermErr;
			return 0;
		}
	}

	const bool hasWrite = canWrite && permission != 1;
	uint32_t handle = nextHandle_++;

	if (fork == ForkType::Data)
	{
		if (e->isVirtual)
		{
			/* Virtual entry: data fork is empty */
			outSize = 0;
			openForks_[handle] = {cnid, ForkType::Data, nullptr, false, {}, false};
			errOut = kNoErr;
			return handle;
		}

		if (e->isText)
		{
			outSize = e->dataForkSize;
		}
		else
		{
			fseek(fp, 0, SEEK_END);
			outSize = static_cast<uint32_t>(ftell(fp));
			fseek(fp, 0, SEEK_SET);
		}

		openForks_[handle] = {cnid, ForkType::Data, fp, hasWrite, e->hostPath, e->isText};
		if (e->isText && hasWrite)
			openForks_[handle].lineEnding = appledouble::LineEndingOf(e->hostPath);
	}
	else
	{
		/* Resource fork: no FILE*, handled by AppleDouble library or virtual data */
		if (fp) fclose(fp);
		openForks_[handle] = {cnid, ForkType::Resource, nullptr, hasWrite, e->hostPath, e->isText};
		if (e->isVirtual)
			outSize = static_cast<uint32_t>(virtualIconFork_.size());
		else
			outSize = appledouble::ResourceForkSize(e->hostPath);
	}

	errOut = kNoErr;
	return handle;
}

OSErr HostVolume::readFork(uint32_t handle, uint32_t offset, std::span<uint8_t> buf,
						   uint32_t &outRead)
{
	auto it = openForks_.find(handle);
	if (it == openForks_.end())
	{
		outRead = 0;
		return kRfNumErr;
	}

	const OpenFork &of = it->second;
	CatalogEntry *e = mutableFindByCNID(of.cnid);

	// Entry may be null if evicted between open and read.
	// Fork I/O uses of.hostPath/of.isText copied at open time.
	const std::string &hostPath = e ? e->hostPath : of.hostPath;
	bool isText = e ? e->isText : of.isText;
	bool isVirtual = e && e->isVirtual;

	if (!e && !of.hostPath.empty())
		CACHE_LOG("readFork: cnid=%u evicted, using of.hostPath", of.cnid);

	if (of.fork == ForkType::Resource)
	{
		if (isVirtual)
		{
			uint32_t available = (offset < virtualIconFork_.size())
									 ? static_cast<uint32_t>(virtualIconFork_.size() - offset)
									 : 0;
			uint32_t toRead = std::min(static_cast<uint32_t>(buf.size()), available);
			std::memcpy(buf.data(), virtualIconFork_.data() + offset, toRead);
			outRead = toRead;
			return kNoErr;
		}

		auto data =
			appledouble::ReadResourceFork(hostPath, offset, static_cast<uint32_t>(buf.size()));
		uint32_t toRead = static_cast<uint32_t>(data.size());
		std::memcpy(buf.data(), data.data(), toRead);
		outRead = toRead;
		return kNoErr;
	}

	if (isText)
	{
		auto converted = appledouble::MacRomanFromUTF8File(hostPath);

		if (e)
		{
			std::error_code ec;
			textStats_.conversions++;
			textStats_.bytesIn += fs::file_size(hostPath, ec);
			textStats_.bytesOut += converted.size();
		}

		uint32_t available =
			(offset < converted.size()) ? static_cast<uint32_t>(converted.size() - offset) : 0;
		uint32_t toRead = std::min(static_cast<uint32_t>(buf.size()), available);
		std::memcpy(buf.data(), converted.data() + offset, toRead);
		outRead = toRead;
		return kNoErr;
	}

	/* Non-TEXT data fork */
	FILE *fp = of.fp;
	if (!fp) // the virtual icon's, always empty
	{
		outRead = 0;
		return kNoErr;
	}
	fseek(fp, static_cast<long>(offset), SEEK_SET);
	size_t got = fread(buf.data(), 1, buf.size(), fp);
	outRead = static_cast<uint32_t>(got);
	return kNoErr;
}

void HostVolume::reopenFiles()
{
	std::unordered_set<uint32_t> cnids;
	for (const auto &[handle, of] : openForks_)
		cnids.insert(of.cnid);
	for (uint32_t cnid : cnids)
		reopenFiles(cnid);
}

void HostVolume::reopenFiles(uint32_t cnid)
{
	const CatalogEntry *e = mutableFindByCNID(cnid);
	for (auto &[handle, of] : openForks_)
	{
		if (!of.fp || of.cnid != cnid) continue;
		const std::string &path = e ? e->hostPath : of.hostPath;
		FILE *again = fopen(path.c_str(), "r+b");
		if (!again) again = fopen(path.c_str(), "rb");
		if (!again) continue; /* gone since: the open one still has its contents */
		fclose(of.fp);
		of.fp = again;
	}
}

OSErr HostVolume::writeFork(uint32_t handle, uint32_t offset, std::span<const uint8_t> data,
							uint32_t &outWritten)
{
	auto it = openForks_.find(handle);
	if (it == openForks_.end())
	{
		outWritten = 0;
		return kRfNumErr;
	}

	const OpenFork &of = it->second;
	CatalogEntry *e = mutableFindByCNID(of.cnid);
	outWritten = 0;
	if (uint64_t{offset} + data.size() > kMaxForkSize) return kDskFulErr;

	// Entry may be null if evicted between open and write.
	// Fork I/O uses of.hostPath/of.isText copied at open time.
	const std::string &hostPath = e ? e->hostPath : of.hostPath;
	bool isText = e ? e->isText : of.isText;
	bool isVirtual = e && e->isVirtual;

	if (!e && !of.hostPath.empty())
		CACHE_LOG("writeFork: cnid=%u evicted, using of.hostPath", of.cnid);

	if (isVirtual) return kWPrErr;
	if (!of.hasWrite) return kWrPermErr;

	if (of.fork == ForkType::Resource)
	{
		if (auto ec = appledouble::WriteResourceFork(hostPath, offset, data)) return OSErrFrom(ec);
		if (e)
		{
			e->rsrcForkSize = appledouble::ResourceForkSize(hostPath);
			e->modDate = currentMacDate();
		}
		outWritten = static_cast<uint32_t>(data.size());
		return kNoErr;
	}

	if (isText)
	{
		uint32_t newSize = 0;
		if (auto ec = appledouble::WriteTextFile(hostPath, offset, data, of.lineEnding, newSize))
			return OSErrFrom(ec);
		reopenFiles(of.cnid);
		outWritten = static_cast<uint32_t>(data.size());
		if (e)
		{
			e->dataForkSize = newSize;
			e->modDate = currentMacDate();
		}
		return kNoErr;
	}

	/* Non-TEXT data fork */
	FILE *fp = of.fp;
	if (!fp) return kWPrErr;
	fseek(fp, static_cast<long>(offset), SEEK_SET);
	size_t wrote = fwrite(data.data(), 1, data.size(), fp);
	if (wrote != data.size() || fflush(fp) != 0) // a full disk may show only here
	{
		std::error_code ec(errno, std::generic_category());
		clearerr(fp);
		return OSErrFrom(ec);
	}

	if (e)
	{
		fseek(fp, 0, SEEK_END);
		e->dataForkSize = static_cast<uint32_t>(ftell(fp));
		e->modDate = currentMacDate();
	}
	outWritten = static_cast<uint32_t>(wrote);
	return kNoErr;
}

OSErr HostVolume::setEOF(uint32_t handle, uint32_t newSize)
{
	auto it = openForks_.find(handle);
	if (it == openForks_.end()) return kRfNumErr;

	const OpenFork &of = it->second;
	CatalogEntry *e = mutableFindByCNID(of.cnid);

	// Entry may be null if evicted between open and setEOF.
	const std::string &hostPath = e ? e->hostPath : of.hostPath;
	bool isText = e ? e->isText : of.isText;
	bool isVirtual = e && e->isVirtual;

	if (newSize > kMaxForkSize) return kDskFulErr;
	if (isVirtual) return kWPrErr;
	if (!of.hasWrite) return kWrPermErr;

	if (!e && !of.hostPath.empty())
		CACHE_LOG("setEOF: cnid=%u evicted, using of.hostPath", of.cnid);

	if (of.fork == ForkType::Resource)
	{
		if (auto ec = appledouble::SetResourceForkSize(hostPath, newSize, typeMap_))
			return OSErrFrom(ec);
		if (e) e->rsrcForkSize = newSize;
	}
	else if (isText)
	{
		/* newSize counts Mac characters, not bytes in the host file */
		if (!appledouble::SetTextFileSize(hostPath, newSize)) return kIoErr;
		if (e) e->dataForkSize = newSize;
	}
	else if (of.fp)
	{
		fflush(of.fp);
		int fd = fileno(of.fp);
		if (fd < 0 || ftruncate(fd, static_cast<off_t>(newSize)) != 0)
		{
			DIAG(ExtFS, "ftruncate failed for cnid=%u newSize=%u: %s\n", of.cnid, newSize,
				 strerror(errno));
			return kIoErr;
		}
		if (e) e->dataForkSize = newSize;
	}
	if (e) e->modDate = currentMacDate();
	return kNoErr;
}

void HostVolume::closeFork(uint32_t handle)
{
	auto it = openForks_.find(handle);
	if (it == openForks_.end()) return;
	if (it->second.fp) fclose(it->second.fp);
	wroteFile_ |= it->second.hasWrite;
	openForks_.erase(it);
}

/* ── Cache invalidation ──────────────────────────── */

void HostVolume::invalidateDir(uint32_t dirID)
{
	// Collect CNIDs with open forks — these entries must survive eviction.
	std::unordered_set<uint32_t> openCnids;
	for (auto &[_, of] : openForks_)
		openCnids.insert(of.cnid);

	auto sizeBefore = catalog_.size();
	uint32_t retained = 0;

	std::erase_if(catalog_,
				  [&](const CatalogEntry &e)
				  {
					  if (e.parentDirID != dirID) return false;
					  if (e.isVirtual)
					  {
						  ++retained;
						  return false;
					  }
					  if (openCnids.contains(e.cnid))
					  {
						  ++retained;
						  return false;
					  }
					  return true;
				  });

	cnidTable_.clearScannedFor(dirID);

	uint32_t evicted = static_cast<uint32_t>(sizeBefore - catalog_.size());
	CACHE_LOG("invalidateDir: dir=%u evicted=%u retained=%u catalogSize=%zu", dirID, evicted,
			  retained, catalog_.size());
}

bool HostVolume::foldersChanged()
{
	bool changed = false;
	for (auto it = folders_.begin(); it != folders_.end();)
	{
		auto &[dirID, state] = *it;
		const std::string hostPath = cnidTable_.hostPathOf(dirID);
		std::error_code ec;
		const auto time = fs::last_write_time(hostPath, ec);
		if (ec) // the folder is gone, which its parent tells
		{
			it = folders_.erase(it);
			continue;
		}
		if (time != state.time || state.recent)
		{
			auto now = ReadFolderState(hostPath);
			changed |= now.names != state.names;
			state = std::move(now);
		}
		++it;
	}
	if (changed || wroteFile_)
	{
		const uint32_t before = info_.freeBlocks;
		measure();
		changed |= info_.freeBlocks != before;
	}
	return changed;
}

void HostVolume::invalidateAll()
{
	// Collect CNIDs with open forks — these entries must survive eviction.
	std::unordered_set<uint32_t> openCnids;
	for (auto &[_, of] : openForks_)
		openCnids.insert(of.cnid);

	auto sizeBefore = catalog_.size();
	uint32_t retained = 0;

	std::erase_if(catalog_,
				  [&](const CatalogEntry &e)
				  {
					  if (e.isVirtual)
					  {
						  ++retained;
						  return false;
					  }
					  if (openCnids.contains(e.cnid))
					  {
						  ++retained;
						  return false;
					  }
					  return true;
				  });

	cnidTable_.clearScanned();

	uint32_t evicted = static_cast<uint32_t>(sizeBefore - catalog_.size());
	CACHE_LOG("invalidateAll: evicted=%u retained=%u openForks=%zu cnids=%zu", evicted, retained,
			  openForks_.size(), cnidTable_.size());
}

/* ── TEXT conversion stats ────────────────────────── */

HostVolume::TextStats HostVolume::textConversionStats() const
{
	return textStats_;
}

void HostVolume::resetTextConversionStats()
{
	textStats_ = {};
}

/* ── Private helpers ──────────────────────────────── */

CatalogEntry HostVolume::buildCatalogEntry(const fs::directory_entry &entry, uint32_t parentDirID,
										   uint32_t cnid, std::string_view macName)
{
	std::error_code ec;
	CatalogEntry ce{};
	ce.cnid = cnid;
	ce.parentDirID = parentDirID;
	ce.hostPath = entry.path().string();
	ce.macName = std::string(macName);

	if (entry.is_directory(ec))
	{
		ce.isDirectory = true;
		auto ftime = fs::last_write_time(entry.path(), ec);
		ce.crDate = ec ? 0 : appledouble::MacDateFromFileTime(ftime);
		ce.modDate = ce.crDate;
		appledouble::GetDirFinderInfo(entry.path(), ce.dirFinderInfo, 32);
	}
	else if (entry.is_regular_file(ec))
	{
		auto info = appledouble::GetFileInfo(entry.path(), typeMap_);
		ce.isDirectory = false;
		ce.type = info.finder.type;
		ce.creator = info.finder.creator;
		ce.finderFlags = info.finder.flags;
		ce.fdLocation = info.finder.location;
		ce.fdFldr = info.finder.folder;
		ce.dataForkSize = info.dataForkSize;
		ce.rsrcForkSize = info.rsrcForkSize;
		ce.crDate = info.crDate;
		ce.modDate = info.modDate;
		ce.isText = info.isText;
	}
	return ce;
}

HostVolume::FolderState HostVolume::ReadFolderState(const fs::path &dir)
{
	FolderState state;
	std::error_code ec;
	state.time = fs::last_write_time(dir, ec); // first: a later change is seen next time
	constexpr auto kLongestStep = std::chrono::seconds(3); // of a disk's clock: FAT has 2 s
	state.recent = std::chrono::abs(fs::file_time_type::clock::now() - state.time) < kLongestStep;
	for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
	{
		std::string name = it->path().filename().string();
		if (!name.starts_with('.')) state.names.push_back(std::move(name));
	}
	std::ranges::sort(state.names);
	return state;
}

/* Lazily populate catalog entries for children of dirID.
   Short-circuits when the directory was already scanned this invalidation
   cycle (tracked by cnidTable_.scanned_).  On the first call for a given
   dirID, walks the host directory with directory_iterator, resolving
   CNIDs for every child via cnidTable_.  Existing catalog entries are
   updated with fresh metadata; new entries are appended.  Children
   whose host file has been deleted since the last scan are pruned. */
void HostVolume::ensureScanned(uint32_t dirID)
{
	// Already scanned this invalidation cycle — nothing to do.
	if (cnidTable_.isScanned(dirID)) return;

	const std::string hostPath = cnidTable_.hostPathOf(dirID);

	// Bail if directory no longer exists on disk.
	std::error_code ec;
	if (hostPath.empty() || !fs::is_directory(hostPath, ec)) return;

	uint32_t added = 0, updated = 0, pruned = 0;

	// Walk one level of the host directory.  Its own error code: a file that
	// vanishes while we look at it must not end the walk.
	std::error_code walkEc;
	std::vector<fs::directory_entry> entries;
	for (fs::directory_iterator it(hostPath, walkEc), end; !walkEc && it != end;
		 it.increment(walkEc))
		entries.push_back(*it);
	// The host's order may change; the names given below must not
	std::ranges::sort(entries, {}, [](const auto &e) { return e.path(); });

	std::unordered_set<CnidKey, CnidKeyHash> taken;
	for (const auto &entry : entries)
	{
		std::string name = entry.path().filename().string();
		if (name.empty() || name[0] == '.') continue;
		if (appledouble::IsSidecar(name)) continue;
		if (TooLarge(entry.path()))
		{
			DIAG(ExtFS, "skipping '%s': too large for a Mac file\n", name.c_str());
			continue;
		}

		auto macName = appledouble::MacNameFromHost(name);
		if (!macName)
		{
			DIAG(ExtFS, "skipping '%s': not representable in MacRoman\n", name.c_str());
			continue;
		}
		const std::string wanted = *macName;
		if (wanted.size() > appledouble::kMaxMacName)
			*macName = appledouble::ShortMacName(name, wanted);
		for (unsigned salt = 1; !taken.insert({dirID, *macName}).second; ++salt)
			*macName = appledouble::ShortMacName(name, wanted, salt);

		uint32_t cnid = cnidTable_.resolve(dirID, *macName, entry.path().string());
		cnidTable_.updateHostPath(cnid, entry.path().string());

		// Already in catalog?  Update metadata in place.
		CatalogEntry *existing = nullptr;
		for (auto &ce : catalog_)
		{
			if (ce.cnid == cnid)
			{
				existing = &ce;
				break;
			}
		}

		if (existing)
		{
			// Refresh metadata from disk (sizes, dates, Finder info)
			if (entry.is_regular_file(ec))
			{
				auto info = appledouble::GetFileInfo(entry.path(), typeMap_);
				existing->dataForkSize = info.dataForkSize;
				existing->rsrcForkSize = info.rsrcForkSize;
				existing->modDate = info.modDate;
				existing->type = info.finder.type;
				existing->creator = info.finder.creator;
				existing->finderFlags = info.finder.flags;
				existing->isText = info.isText;
			}
			else if (entry.is_directory(ec))
			{
				auto ftime = fs::last_write_time(entry.path(), ec);
				existing->modDate =
					ec ? existing->modDate : appledouble::MacDateFromFileTime(ftime);
			}
			existing->hostPath = entry.path().string();
			++updated;
			continue;
		}

		// New entry: build from disk and append.
		catalog_.push_back(buildCatalogEntry(entry, dirID, cnid, *macName));
		++added;
	}

	// Prune deleted: remove entries whose parent is dirID but whose
	// host file no longer exists on disk, or can no longer be shown.
	auto before = catalog_.size();
	std::erase_if(catalog_,
				  [&](const CatalogEntry &e)
				  {
					  if (e.parentDirID != dirID || e.isVirtual) return false;
					  if (!fs::exists(e.hostPath, ec) || TooLarge(e.hostPath))
					  {
						  CACHE_LOG("ensureScanned: pruned cnid=%u name=\"%s\"", e.cnid,
									e.macName.c_str());
						  return true;
					  }
					  return false;
				  });
	pruned = static_cast<uint32_t>(before - catalog_.size());

	// Mark as scanned so subsequent calls this cycle short-circuit.
	cnidTable_.markScanned(dirID);
	if (!folders_.contains(dirID)) folders_[dirID] = ReadFolderState(hostPath);

	CACHE_LOG("ensureScanned: dir=%u added=%u updated=%u pruned=%u total=%zu", dirID, added,
			  updated, pruned, catalog_.size());
}

uint32_t HostVolume::nextCnid() const
{
	return cnidTable_.nextCnid();
}

CatalogEntry *HostVolume::mutableFindByCNID(uint32_t cnid)
{
	for (auto &e : catalog_)
		if (e.cnid == cnid) return &e;

	// Resurrection: entry was evicted or never scanned.
	auto *val = cnidTable_.reverse(cnid);
	if (!val) return nullptr;

	CACHE_LOG("mutableFindByCNID: resurrecting cnid=%u parent=%u name=\"%s\"", cnid,
			  val->key.parentDirID, val->key.macName.c_str());

	ensureScanned(val->key.parentDirID);

	for (auto &e : catalog_)
		if (e.cnid == cnid) return &e;

	CACHE_LOG("mutableFindByCNID: resurrection failed cnid=%u (deleted from disk)", cnid);
	return nullptr;
}

std::string HostVolume::resolveParentPath(uint32_t parentDirID) const
{
	return cnidTable_.hostPathOf(parentDirID);
}

void HostVolume::invalidateTextSize(CatalogEntry &entry)
{
	if (entry.isDirectory) return;
	if (entry.isText)
	{
		entry.dataForkSize = appledouble::MacRomanSizeFromUTF8File(entry.hostPath);
	}
	else
	{
		std::error_code ec;
		auto size = fs::file_size(entry.hostPath, ec);
		entry.dataForkSize = ec ? 0 : static_cast<uint32_t>(size);
	}
}

bool HostVolume::validateCatalog() const
{
	bool ok = true;
	for (const auto &e : catalog_)
	{
		/* Check 1: hostPath must exist on disk */
		std::error_code ec;
		bool exists = fs::exists(e.hostPath, ec);
		if (!exists)
		{
			DIAG(ExtFS, "MISSING: cnid=%u parent=%u \"%s\" -> %s\n", e.cnid, e.parentDirID,
				 e.macName.c_str(), e.hostPath.c_str());
			ok = false;
			continue;
		}

		/* Check 2: directory flag must match */
		bool isDir = fs::is_directory(e.hostPath, ec);
		if (isDir != e.isDirectory)
		{
			DIAG(ExtFS, "TYPE MISMATCH: cnid=%u \"%s\" catalog=%s disk=%s\n", e.cnid,
				 e.macName.c_str(), e.isDirectory ? "dir" : "file", isDir ? "dir" : "file");
			ok = false;
		}

		/* Check 3: hostPath parent must match resolveParentPath(parentDirID) */
		std::string expectedParent = resolveParentPath(e.parentDirID);
		if (expectedParent.empty() && e.parentDirID != kRootParentID)
		{
			fprintf(stderr,
					"[ValidateCatalog] ORPHAN: cnid=%u parent=%u \"%s\" (parent not in catalog)\n",
					e.cnid, e.parentDirID, e.macName.c_str());
			ok = false;
		}
		else if (!expectedParent.empty())
		{
			fs::path actualParent = fs::path(e.hostPath).parent_path();
			fs::path expected = fs::path(expectedParent);
			if (fs::weakly_canonical(actualParent, ec) != fs::weakly_canonical(expected, ec))
			{
				fprintf(stderr,
						"[ValidateCatalog] PATH MISMATCH: cnid=%u \"%s\"\n"
						"  catalog parent=%u -> \"%s\"\n"
						"  hostPath parent  -> \"%s\"\n",
						e.cnid, e.macName.c_str(), e.parentDirID, expectedParent.c_str(),
						path_str(actualParent).c_str());
				ok = false;
			}
		}
	}
	return ok;
}

} // namespace storage
