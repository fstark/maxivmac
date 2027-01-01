/*
	disk_box.cpp
*/

#include "platform/common/disk_box.h"
#include "core/floppy_drives.h"

#include <algorithm>

/* The Mac finishes with the disk that came out.  Some can say which one they want only then. */
static constexpr int kTicksToSettle = 30;

/* ── The drives and the disks ─────────────────────────── */

size_t DiskBox::addDrive(const std::string &name, uint32_t largestKB, int number, bool canAskToEject)
{
	drives_.push_back({.name = name, .largestKB = largestKB, .number = number, .canAskToEject = canAskToEject});
	return drives_.size() - 1;
}

size_t DiskBox::addCdDrive(const std::string &name, int id)
{
	drives_.push_back({.name = name, .isCd = true, .number = id});
	return drives_.size() - 1;
}

std::optional<size_t> DiskBox::find(const std::string &path) const
{
	const auto disk = std::ranges::find(disks_, path, &Disk::path);
	if (disk == disks_.end()) return {};
	return static_cast<size_t>(disk - disks_.begin());
}

size_t DiskBox::addDisk(const Disk &disk)
{
	if (const auto known = find(disk.path)) return *known;
	disks_.push_back(disk);
	return disks_.size() - 1;
}

bool DiskBox::canRead(size_t drive, size_t disk) const
{
	const Drive &reader = drives_[drive];
	if (reader.isCd || disks_[disk].isCd) return reader.isCd && disks_[disk].isCd;
	return disks_[disk].sizeKB <= reader.largestKB;
}

bool DiskBox::isReadable(size_t disk) const
{
	for (size_t i = 0; i < drives_.size(); i++)
		if (canRead(i, disk)) return true;
	return false;
}

std::vector<size_t> DiskBox::emptyDrivesFor(size_t disk) const
{
	std::vector<size_t> empty;
	for (size_t i = 0; i < drives_.size(); i++)
		if (!drives_[i].disk && canRead(i, disk)) empty.push_back(i);
	return empty;
}

/* ── What the user does ───────────────────────────────── */

std::optional<DiskBox::Insertion> DiskBox::click(size_t disk)
{
	if (disks_[disk].drive) return {};
	if (chosen_ == disk)
	{
		chosen_ = {};
		return {};
	}
	const auto empty = emptyDrivesFor(disk);
	if (empty.size() == 1) return Insertion{empty.front(), disk};
	chosen_ = disk;
	return {};
}

void DiskBox::choose(size_t disk)
{
	if (!disks_[disk].drive) chosen_ = disk;
}

DiskBox::Offer DiskBox::offerOf(size_t drive) const
{
	if (!chosen_ || !canRead(drive, *chosen_) || isGoingIn(*chosen_)) return Offer::None;
	if (!drives_[drive].disk) return Offer::Insert;
	/* One that is empty is enough */
	return drives_[drive].canAskToEject && emptyDrivesFor(*chosen_).empty() ? Offer::Eject : Offer::None;
}

/* In a moment, once the Mac has finished with the disk that came out */
bool DiskBox::isGoingIn(size_t disk) const
{
	return std::ranges::any_of(emptyDrivesFor(disk), [&](size_t drive) { return drives_[drive].ticksToSettle != 0; });
}

std::string DiskBox::message() const
{
	if (!chosen_) return {};
	const Disk &disk = disks_[*chosen_];
	if (!isReadable(*chosen_))
		return disk.isCd ? "This Mac has no CD-ROM drive" : "No drive reads " + FloppySizeText(disk.sizeKB);
	if (isGoingIn(*chosen_)) return "Inserting " + disk.label + "…";
	return emptyDrivesFor(*chosen_).empty() ? "Eject one for " + disk.label : "Which drive for " + disk.label + "?";
}

void DiskBox::setInsertsNext(bool inserts)
{
	insertsNext_ = inserts;
	for (Disk &disk : disks_)
		disk.wasInDrive = disk.drive.has_value();
}

/* ── What happens in the Mac ──────────────────────────── */

void DiskBox::noteStart()
{
	for (Drive &drive : drives_)
		drive.startDisk = {};
	/* It started from one that came out at once, or from a hard disk */
	if (std::ranges::none_of(disks_, [](const Disk &disk) { return disk.drive && !disk.isCd; })) return;
	for (Disk &disk : disks_)
		disk.firstDrive = disk.isCd ? std::nullopt : disk.drive;
}

void DiskBox::noteInserted(size_t drive, size_t disk)
{
	Drive &in = drives_[drive];
	in.disk = in.lastDisk = disk;
	in.ticksToSettle = 0;
	disks_[disk].drive = drive;
	disks_[disk].wasInDrive = true;
	if (chosen_ == disk) chosen_ = {};
	if (asked_ == disk) asked_ = {};
}

void DiskBox::noteEjected(size_t drive)
{
	Drive &from = drives_[drive];
	if (!from.disk) return;
	disks_[*from.disk].drive = {};
	from.disk = {};
	from.ticksToSettle = kTicksToSettle;
}

void DiskBox::noteVolume(size_t drive, uint32_t volume, const std::string &name)
{
	if (!drives_[drive].disk) return;
	const size_t mounted = *drives_[drive].disk;
	for (size_t i = 0; i < disks_.size(); i++)
		if (disks_[i].volume == volume && i != mounted) disks_[i].volume = 0;
	disks_[mounted].volume = volume;
	if (!name.empty()) disks_[mounted].label = name; // the Mac can change it
}

bool DiskBox::noteAsked(uint32_t volume)
{
	const auto disk = std::ranges::find(disks_, volume, &Disk::volume);
	if (!insertsAsked_ || volume == 0 || disk == disks_.end()) return false;
	if (disk->drive) return true;
	asked_ = static_cast<size_t>(disk - disks_.begin());
	/* If it finds a drive that is empty, it ejects nothing.  One is enough. */
	const auto empty = emptyDrivesFor(*asked_);
	const bool isSettling = std::ranges::any_of(empty, [&](size_t i) { return drives_[i].ticksToSettle != 0; });
	if (!empty.empty() && !isSettling) drives_[empty.front()].ticksToSettle = kTicksToSettle;
	return true;
}

/* The first one after the last, that this drive didn't read yet.  None once it gets to the end. */
std::optional<size_t> DiskBox::nextFor(size_t drive) const
{
	const auto last = drives_[drive].lastDisk;
	if (!insertsNext_ || !last) return {};
	for (size_t i = *last + 1; i < disks_.size(); i++)
		if (!disks_[i].wasInDrive && !disks_[i].drive && canRead(drive, i)) return i;
	return {};
}

std::optional<DiskBox::Insertion> DiskBox::insertionFor(size_t drive) const
{
	if (asked_ && canRead(drive, *asked_)) return Insertion{drive, *asked_, Reason::Asked};
	if (chosen_ && canRead(drive, *chosen_)) return Insertion{drive, *chosen_, Reason::Chosen};
	if (const auto next = nextFor(drive)) return Insertion{drive, *next, Reason::Next};
	const auto start = drives_[drive].startDisk;
	if (start && !disks_[*start].drive) return Insertion{drive, *start, Reason::Start};
	return {};
}

std::optional<DiskBox::Insertion> DiskBox::settle(size_t drive)
{
	drives_[drive].ticksToSettle = 0;
	const auto insertion = insertionFor(drive);
	if (!insertion)
	{
		cameOut_ = drives_[drive].lastDisk;
		return {};
	}
	/* Once only, even if its image can't be opened */
	const size_t disk = insertion->disk;
	if (drives_[drive].startDisk == disk) drives_[drive].startDisk = {};
	if (asked_ == disk) asked_ = {};
	if (chosen_ == disk) chosen_ = {};
	disks_[disk].wasInDrive = true;
	return insertion;
}

std::optional<DiskBox::Insertion> DiskBox::tick()
{
	std::optional<Insertion> insertion;
	for (size_t i = 0; i < drives_.size(); i++)
	{
		if (drives_[i].ticksToSettle == 0) continue;
		if (drives_[i].ticksToSettle > 1)
			--drives_[i].ticksToSettle;
		else if (!insertion) // the next one in a moment
			insertion = settle(i);
	}
	return insertion;
}

std::vector<DiskBox::Insertion> DiskBox::restart(bool hasHardDisk)
{
	asked_ = {};
	for (Disk &disk : disks_)
		disk.volume = 0;
	for (Drive &drive : drives_)
		drive.startDisk = {};

	std::vector<Insertion> insertions;
	const auto isTaken = [&](size_t disk) { return std::ranges::contains(insertions, disk, &Insertion::disk); };
	for (size_t i = 0; i < drives_.size(); i++)
		if (drives_[i].ticksToSettle != 0)
			if (const auto insertion = settle(i); insertion && !isTaken(insertion->disk))
				insertions.push_back(*insertion);
	cameOut_ = {}; // on purpose
	if (hasHardDisk) return insertions;

	for (size_t i = 0; i < disks_.size(); i++)
	{
		const auto drive = disks_[i].firstDrive;
		if (!drive || disks_[i].drive || isTaken(i)) continue;
		const bool isFree = !drives_[*drive].disk && !std::ranges::contains(insertions, *drive, &Insertion::drive);
		if (isFree)
			insertions.push_back({*drive, i, Reason::Start});
		else
			drives_[*drive].startDisk = i;
	}
	return insertions;
}
