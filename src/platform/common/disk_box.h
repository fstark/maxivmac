/*
	disk_box.h — the floppies and CDs of a Mac, and its drives: which disk is where, and which
	one goes in next.  See docs/features/DISK_BOX.md.

	Only the rules: it knows nothing of the emulator.  What it returns, mac_disk_box.h does, and it
	is told what happens.
*/

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class DiskBox
{
public:
	struct Disk
	{
		std::string path;
		std::string label = {}; // the name of the volume, or of the file
		uint32_t sizeKB = 0; // of a floppy
		bool isCd = false;
		std::optional<size_t> drive = {}; // the one it is in

		std::optional<size_t> firstDrive = {}; // the Mac started with it there
		bool wasInDrive = false;		  // since the box inserts the next one
		uint32_t volume = 0;			  // its address in the Mac, once mounted
	};
	struct Drive
	{
		std::string name;
		uint32_t largestKB = 0; // of a floppy
		bool isCd = false;
		int number = 0; // for the disk driver, or the SCSI ID of a CD-ROM drive
		bool canAskToEject = true;
		std::optional<size_t> disk = {};

		std::optional<size_t> lastDisk = {};
		std::optional<size_t> startDisk = {}; // goes back if the Mac can't start from what is there
		int ticksToSettle = 0; // something just came out: then it's decided what goes in
	};
	enum class Reason : uint8_t
	{
		User,	// just now
		Chosen, // it waited for the drive
		Asked,	// by the Mac
		Next,
		Start // the Mac starts with it
	};
	struct Insertion
	{
		size_t drive, disk;
		Reason reason = Reason::User;
		bool operator==(const Insertion &other) const { return drive == other.drive && disk == other.disk; }
	};

	size_t addDrive(const std::string &name, uint32_t largestKB, int number, bool canAskToEject = true);
	size_t addCdDrive(const std::string &name, int id);
	// The one that is there already if it has the same path
	size_t addDisk(const Disk &disk);

	const std::vector<Disk> &disks() const { return disks_; }
	const std::vector<Drive> &drives() const { return drives_; }
	std::optional<size_t> find(const std::string &path) const;
	bool canRead(size_t drive, size_t disk) const;
	bool isReadable(size_t disk) const; // by one of the drives

	/* ── What the user does ── */
	// The only empty drive that can read it gets it.  Otherwise it is chosen, or not any more.
	std::optional<Insertion> click(size_t disk);
	std::optional<size_t> chosen() const { return chosen_; }
	void choose(size_t disk);
	void chooseNone() { chosen_ = {}; }
	enum class Offer
	{
		None,
		Insert, // the chosen disk, here
		Eject	// this one, for the chosen disk
	};
	Offer offerOf(size_t drive) const;
	// About the chosen disk, or an empty string
	std::string message() const;
	bool isGoingIn(size_t disk) const; // in a moment

	bool insertsAsked() const { return insertsAsked_; }
	void setInsertsAsked(bool inserts) { insertsAsked_ = inserts; }
	bool insertsNext() const { return insertsNext_; }
	void setInsertsNext(bool inserts); // forgets which ones were in a drive

	/* ── What happens in the Mac ── */
	// The disks that are in the drives are those that it starts with.  Again once it has started: the
	// user may have given it another one.
	void noteStart();
	void noteInserted(size_t drive, size_t disk);
	void noteEjected(size_t drive);
	void noteVolume(size_t drive, uint32_t volume, const std::string &name);
	void noteVolumeGone(size_t disk) { disks_[disk].volume = 0; }
	// "Please insert the disk".  False if it can't have it.
	bool noteAsked(uint32_t volume);

	// Sixty times per second of the Mac
	std::optional<Insertion> tick();
	// What came out, if nothing took its place: once
	std::optional<size_t> takeCameOut() { return std::exchange(cameOut_, {}); }
	// What goes in the drives when it starts again.  With a hard disk, no floppy must be in its way.
	std::vector<Insertion> restart(bool hasHardDisk);

private:
	std::vector<size_t> emptyDrivesFor(size_t disk) const;
	std::optional<Insertion> insertionFor(size_t drive) const;
	std::optional<size_t> nextFor(size_t drive) const;
	std::optional<Insertion> settle(size_t drive);

	std::vector<Disk> disks_;
	std::vector<Drive> drives_;
	std::optional<size_t> chosen_, asked_, cameOut_;
	bool insertsAsked_ = true, insertsNext_ = false;
};
