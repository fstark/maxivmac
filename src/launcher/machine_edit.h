/*
	machine_edit.h — what the edit panel changes, and its rules

	No drawing here: which models, memory sizes and monitors work, where a disk goes, which SCSI
	IDs are free, and what one choice forces.  What is in the file stays as it is until the user
	changes it, even if the panel wouldn't offer it.

	A function that returns a string returns a sentence for the user, or nothing to say.
*/

#pragma once

#include "config/mac_file.h"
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
};
std::span<const Monitor> Monitors(MacModel model);
bool HasMonitor(MacModel model);	   // a separate one, with colors
bool CanHaveAnySize(MacModel model);   // of screen
uint8_t DeepestScreen(MacModel model); // log2 of the bits per pixel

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
	bool isNew() const { return origin_ != Origin::Existing; }
	bool isPlainFile() const { return origin_ == Origin::Existing && entry_.folder.empty(); }
	bool isChanged() const;

	std::string name; // edited in place
	std::string nameProblem() const;

	std::string setModel(MacModel model);
	void setMemory(uint32_t kilobytes);
	std::string setScreenSize(uint16_t width, uint16_t height);
	void setScreenDepth(uint8_t depth);
	void setSpeed(uint8_t speed);
	uint8_t speed() const;

	/* ── Disks ── */
	// In a drive or on SCSI, according to what is in the image
	std::string addImage(const std::string &path);
	std::string addDrive(const std::string &path);
	// It is created by save(), in the folder of the machine
	std::string addNewFloppy(uint64_t size);
	void removeDrive(size_t index);
	void startFrom(size_t index); // the first one is the startup disk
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

	/* ── Images ── */
	storage::ImageInfo look(const std::string &image) const; // also of one to create
	bool isToCreate(const std::string &image) const { return newImages_.contains(image); }
	std::string fullPath(const std::string &image) const;
	// Another adapter gives its place to this one
	std::string addCard(int id);
	// What may surprise with these disks, or nothing
	std::string scsiWarning() const;
	std::string driveWarning(size_t index) const;

	/* The disk that the Mac starts from: a drive, or a SCSI device.  Neither: it asks for a disk. */
	struct Startup
	{
		std::optional<size_t> drive;
		std::optional<int> scsi;
	};
	Startup startup() const;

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
	std::string nameNewImage(const std::string &base) const;
	std::string createImages(const std::string &folder) const;
	std::string whyNotInADrive(const std::string &path) const;
	std::string whyNotADisc(const std::string &path) const;
	std::string whyNotAtId(int id) const;

	Origin origin_ = Origin::Existing;
	MacFileEntry original_, entry_;
	std::string originalName_;
	std::map<std::string, uint64_t> newImages_; // their sizes
	mutable std::map<std::string, storage::ImageInfo> looked_;
};
