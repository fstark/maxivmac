/*
	machine_edit.h — what the edit panel changes, and its rules

	No drawing here: which models, memory sizes and monitors work, where a disk goes, which SCSI
	IDs are free, and what one choice forces.  What is in the file stays as it is until the user
	changes it, even if the panel wouldn't offer it.

	A function that returns a string returns a sentence for the user, or nothing to say.
*/

#pragma once

#include "config/mac_file.h"
#include "core/pram.h"
#include "launcher/machine_text.h"
#include "storage/image_kind.h"

#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

/* ── What can be chosen ───────────────────────────────── */

// Without the PowerBook 100, which never starts
std::span<const MacModel> OfferedModels();
bool HasRom(MacModel model);

// In KB: only those that the Mac sees whole.  Tried, see docs/specs/MACHINES.md.
std::vector<uint32_t> MemoryChoices(MacModel model);

struct Monitor
{
	const char *name;
	uint16_t width, height;
	bool isMultipleScan = false; // every size: the Mac chooses
	bool isGray = false;
};
std::span<const Monitor> Monitors(MacModel model); // the gray ones are last
bool CanHaveAnySize(MacModel model); // of screen

enum class NetworkChoice
{
	Off,
	Ethernet, // the extension of maxivmac
	Card,	  // DaynaPORT, on SCSI
	Slip,	  // on the modem port
	Several	  // only in a file written by hand
};

/* ── The machine that is edited ───────────────────────── */

// A volume that is too large for a real floppy, although only the floppy drives take it
constexpr bool IsFatFloppy(uint64_t size)
{
	return size > 1'500'000;
}

class MachineEdit
{
public:
	static constexpr size_t kMostDrives = 6, kMostFolders = 8;
	static constexpr int kDaynaPortId = 4, kCdromId = 3, kDiskId = 6;

	explicit MachineEdit(MacFileEntry existing);
	// Nothing is created before save()
	static MachineEdit fromTemplate(const MacFileEntry &source);
	static MachineEdit empty();

	const MacFileEntry &entry() const { return entry_; }
	// The most that the panel can fill: it has room for kMostDrives, and the Mac may have fewer
	size_t mostDrives() const;
	bool isNew() const { return origin_ != Origin::Existing; }
	bool isPlainFile() const { return origin_ == Origin::Existing && entry_.folder.empty(); }
	bool isChanged() const;

	std::string name; // edited in place
	std::string nameProblem() const;

	std::string setModel(MacModel model);
	void setMemory(uint32_t kilobytes);
	std::string setScreenSize(uint16_t width, uint16_t height);
	void setMonitor(const Monitor &monitor); // one of Monitors()
	void setVideoMemory(uint32_t kilobytes); // one of VideoMemorySizes()
	bool isMonitor(const Monitor &monitor) const;
	void setSpeed(uint8_t speed);
	uint8_t speed() const;

	/* ── Disks ── */
	// In a drive or on SCSI, according to what is in the image
	std::string addImage(const std::string &path);
	std::string addDrive(const std::string &path);
	// It is created by save(), in the folder of the machine
	std::string addNewFloppy(uint64_t size);
	void removeDrive(size_t index);
	void putFirst(size_t index); // the Mac tries them in order
	std::string setDriveKeepsChanges(size_t index, bool keeps);

	/* ── SCSI ── */
	bool hasScsi() const { return HasScsi(entry_.model); }
	bool hasDevices() const;
	int freeId(int wanted) const; // -1 if there is none
	std::string addScsi(int id, MacScsiDevice::Type type, const std::string &path = {});
	static constexpr int kLeastDiskMB = 5, kMostDiskMB = 2000;
	std::string addNewHardDisk(int id, int megabytes);
	std::string setDisc(int id, const std::string &path);
	void moveScsi(int from, int to);
	void removeScsi(int id);
	std::string setScsiKeepsChanges(int id, bool keeps);

	/* ── Network and folders ── */
	NetworkChoice network() const;
	int cardId() const; // -1 without a card
	std::string setNetwork(NetworkChoice choice);
	std::string addPort(const std::string &hostPort, const std::string &guestPort, bool isOpen);
	void removePort(size_t index);
	std::string addFolder(const std::string &path);
	void removeFolder(size_t index);

	/* ── Battery ── */
	// What it keeps, if a setting was ever changed in this Mac
	std::optional<Pram> pram() const;
	// The Mac will start as a new one, once it is saved
	void resetBattery(bool isReset) { isBatteryReset_ = isReset; }
	bool isBatteryReset() const { return isBatteryReset_; }

	/* ── Images ── */
	storage::ImageInfo look(const std::string &image) const; // also of one to create
	bool isToCreate(const std::string &image) const { return newImages_.contains(image); }
	std::string fullPath(const std::string &image) const;
	// Another adapter gives its place to this one
	std::string addCard(int id);
	// What may surprise with these disks, or nothing
	std::string scsiWarning() const;

	// Creates, renames and writes.  Returns the path of the machine, or the problem.
	std::expected<std::string, std::string> save();

private:
	enum class Origin
	{
		Existing,
		Template,
		Nothing
	};
	MachineEdit() = default;
	std::string portable(const std::string &path) const; // as it is written in the file
	int usesOf(const std::string &path) const;
	std::string whyNotTwice(const std::string &path) const;
	std::string whyNoFreeDrive() const;
	std::string nameNewImage(const std::string &base) const;
	std::string createImages(const std::string &folder) const;
	std::string whyNotInADrive(const std::string &path) const;
	std::string whyNotADisc(const std::string &path) const;
	std::string whyNotAtId(int id) const;
	std::string removePram() const;

	Origin origin_ = Origin::Existing;
	MacFileEntry original_, entry_;
	std::string originalName_;
	bool isBatteryReset_ = false;
	std::map<std::string, uint64_t> newImages_; // their sizes
	mutable std::map<std::string, storage::ImageInfo> looked_;
};
