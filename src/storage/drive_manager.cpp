/*
	DriveManager — slot lifecycle, lookup, mount/unmount.
*/
#include "storage/drive_manager.h"
#include "storage/icon_builder.h"
#include "core/diag.h"
#include "config/mac_file.h"
#include "platform/common/path_utils.h"

#include <algorithm>
#include <cctype>
#include <ranges>
#include <utility>

/* Guest RAM access — needed for isDefaultOurs(). */
extern uint16_t get_vm_word(uint32_t addr);
extern uint32_t get_vm_long(uint32_t addr);

namespace storage
{

namespace fs = std::filesystem;

/* ── Mount / unmount ──────────────────────────────── */

int DriveManager::mount(const std::filesystem::path &hostDir, int wantedSlot)
{
	std::error_code ec;
	if (!fs::is_directory(hostDir, ec)) return -1;

	// Find first empty slot.
	auto isFree = [this](int i)
	{ return !slots_[i].vol && std::ranges::find(pendingUnmounts_, i) == pendingUnmounts_.end(); };
	int slot = -1;
	if (wantedSlot >= 0 && wantedSlot < kMaxDrives && isFree(wantedSlot)) slot = wantedSlot;
	for (int i = 0; i < kMaxDrives && slot < 0; ++i)
		if (isFree(i)) slot = i;
	if (slot < 0) return -1;

	auto &s = slots_[slot];
	s.vol.emplace();
	if (!s.vol->mount(hostDir))
	{
		s.vol.reset();
		return -1;
	}
	s.vol->setSlot(slot);

	/* Inject virtual Icon\r if no real one exists on the volume */
	{
		std::string iconName = std::string("Icon\r");
		auto *realIcon = s.vol->findByName(HostVolume::kRootDirID, iconName);
		printf("[VIcon] slot %d: real Icon\r %s\n", slot,
			   realIcon ? "found — skipping" : "not found");
		if (!realIcon)
		{
			/* Try .maxivmac/ per-volume icons first, then global defaults */
			auto perVol = hostDir / ".maxivmac";
			auto bw = perVol / "icon-bw.png";
			auto col = perVol / "icon-color.png";
			if (!fs::is_regular_file(bw, ec) || !fs::is_regular_file(col, ec))
			{
				bw = DataPath("defaults/floppy-bw.png");
				col = DataPath("defaults/floppy-color.png");
			}
			printf("[VIcon] loading: %s + %s\n", path_str(bw).c_str(), path_str(col).c_str());
			auto fork = BuildIconResourceFork(bw, col);
			printf("[VIcon] resource fork: %zu bytes\n", fork.size());
			if (!fork.empty())
			{
				s.vol->setVirtualIcon(std::move(fork));
				printf("[VIcon] injected virtual Icon\r for slot %d\n", slot);
			}
			else
			{
				printf("[VIcon] BuildIconResourceFork FAILED\n");
			}
		}
	}

	// Derive volume name from directory basename, deduplicate.
	std::string baseName = hostDir.filename().string();
	if (baseName.empty()) baseName = "Shared";
	s.volumeName = deduplicateName(baseName);

	// Create a permanent root WD for this slot.
	rootWD_[slot] = openWD(slot, HostVolume::kRootDirID, 0);
	if (mountedCount() == 1) setDefaultWD(rootWD_[slot]);

	queuePendingMount(slot);

	DIAG(ExtFS, "DriveManager: mounted slot %d \"%s\" → %s\n", slot, s.volumeName.c_str(),
		 path_str(hostDir).c_str());
	return slot;
}

bool DriveManager::unmount(int slot)
{
	if (slot < 0 || slot >= kMaxDrives) return false;
	auto &s = slots_[slot];
	if (!s.vol.has_value()) return false;

	s.vol->closeAllForks();
	s.vol.reset();
	s.volumeName.clear();
	std::erase_if(wdTable_, [slot](const auto &wd) { return wd.second.slot == slot; });
	rootWD_[slot] = 0;

	// Remove from pending queue if present.
	std::erase(pendingMounts_, slot);
	if (s.guestKnows) pendingUnmounts_.push_back(slot);
	s.guestKnows = false;

	DIAG(ExtFS, "DriveManager: unmounted slot %d\n", slot);
	return true;
}

bool DriveManager::eject(int slot)
{
	const fs::path hostDir = hostPath(slot); // a copy: unmount() frees it
	if (hostDir.empty()) return false;
	slots_[slot].guestKnows = false;
	if (!unmount(slot)) return false;
	ejected_.push_back({slot, hostDir});
	return true;
}

void DriveManager::guestRestarted()
{
	pendingUnmounts_.clear();
	for (const auto &e : std::exchange(ejected_, {}))
	{
		bool again = false; // mounted again by the user since
		forEach([&](int, HostVolume &vol) { again |= vol.rootPath() == e.hostDir; });
		if (!again) mount(e.hostDir, e.slot);
	}

	pendingMounts_.clear();
	forEach(
		[this](int slot, HostVolume &vol)
		{
			vol.closeAllForks();
			slots_[slot].guestKnows = false;
			queuePendingMount(slot);
		});

	std::erase_if(wdTable_, [this](const auto &wd)
				  { return std::ranges::find(rootWD_, wd.first) == rootWD_.end(); });
	defaultWD_ = pendingMounts_.empty() ? 0 : rootWD_[pendingMounts_.front()];
}

/* ── Lookup ───────────────────────────────────────── */

HostVolume *DriveManager::volume(int slot)
{
	if (slot < 0 || slot >= kMaxDrives) return nullptr;
	auto &s = slots_[slot];
	return s.vol.has_value() ? &*s.vol : nullptr;
}

const HostVolume *DriveManager::volume(int slot) const
{
	if (slot < 0 || slot >= kMaxDrives) return nullptr;
	auto &s = slots_[slot];
	return s.vol.has_value() ? &*s.vol : nullptr;
}

int DriveManager::slotFromVRefNum(int16_t vRefNum) const
{
	int slot = -(static_cast<int>(vRefNum)) - kBaseVRefNum;
	if (slot < 0 || slot >= kMaxDrives) return -1;
	if (!slots_[slot].vol.has_value()) return -1;
	return slot;
}

HostVolume *DriveManager::volumeByVRefNum(int16_t vRefNum)
{
	int slot = slotFromVRefNum(vRefNum);
	return slot >= 0 ? volume(slot) : nullptr;
}

const HostVolume *DriveManager::volumeByVRefNum(int16_t vRefNum) const
{
	int slot = slotFromVRefNum(vRefNum);
	return slot >= 0 ? volume(slot) : nullptr;
}

HostVolume *DriveManager::volumeByDriveNum(int16_t driveNum)
{
	int slot = driveNum - kBaseDriveNum;
	if (slot < 0 || slot >= kMaxDrives) return nullptr;
	return volume(slot);
}

int DriveManager::mountedCount() const
{
	int n = 0;
	for (int i = 0; i < kMaxDrives; ++i)
		if (slots_[i].vol.has_value()) ++n;
	return n;
}

std::string_view DriveManager::volumeName(int slot) const
{
	if (slot < 0 || slot >= kMaxDrives) return {};
	return slots_[slot].volumeName;
}

const std::filesystem::path &DriveManager::hostPath(int slot) const
{
	static const std::filesystem::path kEmpty;
	if (slot < 0 || slot >= kMaxDrives) return kEmpty;
	auto &s = slots_[slot];
	if (!s.vol.has_value()) return kEmpty;
	return s.vol->rootPath();
}

int DriveManager::openForkCount(int slot) const
{
	auto *v = volume(slot);
	return v ? v->openForkCount() : 0;
}

void DriveManager::invalidateAll()
{
	forEach(
		[this](int slot, HostVolume &vol)
		{
			vol.invalidateAll();
			if (vol.foldersChanged()) slots_[slot].changed = true;
		});
}

int DriveManager::popChanged()
{
	for (int i = 0; i < kMaxDrives; ++i)
		if (std::exchange(slots_[i].changed, false) && slots_[i].vol) return i;
	return -1;
}

/* ── Fork handle encoding ─────────────────────────── */

uint32_t DriveManager::openFork(int slot, uint32_t cnid, ForkType fork, uint32_t &outSize,
								OSErr &errOut, uint8_t perm)
{
	auto *vol = volume(slot);
	if (!vol)
	{
		errOut = kNsvErr;
		return 0;
	}
	uint32_t local = vol->openFork(cnid, fork, outSize, errOut, perm);
	if (local == 0) return 0;
	return EncodeHandle(slot, local);
}

std::pair<HostVolume *, uint32_t> DriveManager::resolveHandle(uint32_t handle)
{
	int slot = SlotFromHandle(handle);
	uint32_t local = LocalHandle(handle);
	auto *vol = volume(slot);
	return {vol, local};
}

/* ── Pending mount queue ──────────────────────────── */

int DriveManager::popPendingMount()
{
	if (pendingMounts_.empty()) return -1;
	int slot = pendingMounts_.front();
	pendingMounts_.erase(pendingMounts_.begin());
	slots_[slot].guestKnows = true;
	return slot;
}

int DriveManager::popPendingUnmount()
{
	if (pendingUnmounts_.empty()) return -1;
	int slot = pendingUnmounts_.front();
	pendingUnmounts_.erase(pendingUnmounts_.begin());
	return slot;
}

void DriveManager::queuePendingMount(int slot)
{
	pendingMounts_.push_back(slot);
}

/* ── Name deduplication ───────────────────────────── */

std::string DriveManager::deduplicateName(std::string_view baseName) const
{
	// Truncate to 27 chars (HFS volume name limit).
	std::string name(baseName.substr(0, 27));

	// Check for collision with existing slot names.
	auto collides = [&](const std::string &candidate) -> bool
	{
		for (int i = 0; i < kMaxDrives; ++i)
			if (slots_[i].vol.has_value() && slots_[i].volumeName == candidate) return true;
		return false;
	};

	if (!collides(name)) return name;

	for (int suffix = 2; suffix < 100; ++suffix)
	{
		std::string candidate = std::string(baseName.substr(0, 24)) + "-" + std::to_string(suffix);
		if (!collides(candidate)) return candidate;
	}

	// Should not happen with 8 max drives.
	return name;
}

/* ── Working directories ──────────────────────────── */

uint32_t DriveManager::openWD(int slot, uint32_t dirID, uint32_t procID)
{
	/* Same folder and owner: same refnum, as HFS does (IM IV-158) */
	for (const auto &[ref, wd] : wdTable_)
		if (wd.slot == slot && wd.dirID == dirID && wd.procID == procID) return ref;

	/* Numbers of closed WDs come round again only after all others */
	for (uint32_t tries = kFirstWDRef; tries <= kLastWDRef; ++tries)
	{
		uint32_t ref = nextWD_;
		nextWD_ = (ref == kLastWDRef) ? kFirstWDRef : ref + 1;
		if (wdTable_.try_emplace(ref, WDEntry{slot, dirID, procID}).second) return ref;
	}
	return 0;
}

uint32_t DriveManager::wdToDirID(uint32_t wdRef) const
{
	auto it = wdTable_.find(wdRef);
	return (it != wdTable_.end()) ? it->second.dirID : 0;
}

uint32_t DriveManager::wdToProcID(uint32_t wdRef) const
{
	auto it = wdTable_.find(wdRef);
	return (it != wdTable_.end()) ? it->second.procID : 0;
}

int DriveManager::wdToSlot(uint32_t wdRef) const
{
	auto it = wdTable_.find(wdRef);
	return (it != wdTable_.end()) ? it->second.slot : -1;
}

void DriveManager::closeWD(uint32_t wdRef)
{
	/* A drive's root WD lives as long as the drive */
	if (std::find(std::begin(rootWD_), std::end(rootWD_), wdRef) != std::end(rootWD_)) return;
	wdTable_.erase(wdRef);
}

bool DriveManager::isOurWD(uint32_t wdRef) const
{
	return wdTable_.contains(wdRef);
}

void DriveManager::setDefaultWD(uint32_t wdRef)
{
	defaultWD_ = wdRef;
}

uint32_t DriveManager::defaultWD() const
{
	return defaultWD_;
}

uint32_t DriveManager::rootWD(int slot) const
{
	if (slot < 0 || slot >= kMaxDrives) return 0;
	return rootWD_[slot];
}

/* ── Default volume detection ─────────────────────── */

bool DriveManager::isDefaultOurs(int &outSlot) const
{
	uint32_t vcbPtr = get_vm_long(0x0352); // DefVCBPtr
	if (vcbPtr == 0)
	{
		outSlot = -1;
		return false;
	}
	auto vRef = static_cast<int16_t>(get_vm_word(vcbPtr + 78)); // vcbVRefNum
	outSlot = slotFromVRefNum(vRef);
	return outSlot >= 0;
}

/* ── Directory resolution ─────────────────────────── */

uint32_t DriveManager::resolveDir(int16_t vRefNum, uint32_t rawDirID, int &outSlot) const
{
	// Explicit dirID always wins.
	if (rawDirID != 0)
	{
		// Determine slot from vRefNum.
		if (vRefNum == 0)
		{
			if (!isDefaultOurs(outSlot)) return 0;
		}
		else
		{
			outSlot = slotFromVRefNum(vRefNum);
			if (outSlot < 0)
			{
				// Try drive number.
				int dnSlot = vRefNum - kBaseDriveNum;
				if (dnSlot >= 0 && dnSlot < kMaxDrives && slots_[dnSlot].vol.has_value())
					outSlot = dnSlot;
				else
				{
					// Try WD refnum.
					auto wdRef = DecodeGuestWDRef(vRefNum);
					outSlot = wdToSlot(wdRef);
				}
			}
		}
		return (outSlot >= 0) ? rawDirID : 0;
	}

	// rawDirID == 0: derive directory from vRefNum.
	if (vRefNum == 0)
	{
		// Default volume.
		if (!isDefaultOurs(outSlot)) return 0;
		uint32_t dirID = wdToDirID(defaultWD_);
		return dirID != 0 ? dirID : HostVolume::kRootDirID;
	}

	// Direct volume ref?
	outSlot = slotFromVRefNum(vRefNum);
	if (outSlot >= 0)
	{
		// dirID=0 means "default directory".  If the default WD belongs
		// to this volume, use its directory; otherwise fall back to root.
		int defSlot = wdToSlot(defaultWD_);
		if (defSlot == outSlot)
		{
			uint32_t defDir = wdToDirID(defaultWD_);
			return defDir != 0 ? defDir : HostVolume::kRootDirID;
		}
		return HostVolume::kRootDirID;
	}

	// Drive number?
	int dnSlot = vRefNum - kBaseDriveNum;
	if (dnSlot >= 0 && dnSlot < kMaxDrives && slots_[dnSlot].vol.has_value())
	{
		outSlot = dnSlot;
		return HostVolume::kRootDirID;
	}

	// WD refnum?
	auto wdRef = DecodeGuestWDRef(vRefNum);
	int wdSlot = wdToSlot(wdRef);
	if (wdSlot >= 0)
	{
		outSlot = wdSlot;
		return wdToDirID(wdRef);
	}

	// Unknown.
	outSlot = -1;
	return 0;
}

/* ── Name lookup ──────────────────────────────────── */

int DriveManager::slotFromName(std::string_view name) const
{
	for (int i = 0; i < kMaxDrives; ++i)
	{
		if (!slots_[i].vol.has_value()) continue;
		auto &vn = slots_[i].volumeName;
		if (vn.size() != name.size()) continue;
		bool match = true;
		for (size_t j = 0; j < vn.size(); ++j)
		{
			if (std::tolower(static_cast<unsigned char>(vn[j])) !=
				std::tolower(static_cast<unsigned char>(name[j])))
			{
				match = false;
				break;
			}
		}
		if (match) return i;
	}
	return -1;
}

} // namespace storage
