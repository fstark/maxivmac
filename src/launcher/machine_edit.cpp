/*
	machine_edit.cpp
*/

#include "launcher/machine_edit.h"
#include "launcher/machine_lock.h"
#include "config/mac_file_write.h"
#include "config/machine_folder.h"
#include "config/pram_file.h"
#include "core/config_loader.h"
#include "core/emulator_config.h"
#include "core/memory_size.h"
#include "core/model_defs.h"
#include "launcher/tips.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <optional>

namespace fs = std::filesystem;
using storage::ImageKind;

/* ── What can be chosen ───────────────────────────────── */

std::span<const MacModel> OfferedModels()
{
	using enum MacModel;
	static constexpr std::array kModels = {Mac128K, Mac512K, Mac512Ke, Plus, SE, SEFDHD, Classic, PB100, II, IIFDHD, IIx, IIcx, SE30, LC};
	return kModels;
}

bool HasRom(MacModel model)
{
	std::error_code ec;
	return fs::exists(DataPath("roms/" + std::string(ModelDefFor(model)->rom.filename)), ec);
}

std::vector<uint32_t> MemoryChoices(MacModel model)
{
	static constexpr uint32_t kMB = 1024;
	switch (model)
	{
		case MacModel::Mac512Ke: return {512, 1 * kMB, 2 * kMB, 4 * kMB};
		case MacModel::Plus:
		case MacModel::SE:
		case MacModel::SEFDHD:
		case MacModel::Classic: return {1 * kMB, 2 * kMB, 2 * kMB + 512, 4 * kMB};
		/* Two equal banks, each of 1, 4, 16 or 64 MB.  The first ROM of the II stops at 4. */
		case MacModel::II: return {2 * kMB, 8 * kMB};
		case MacModel::IIFDHD:
		case MacModel::IIx:
		case MacModel::IIcx:
		case MacModel::SE30: return {2 * kMB, 8 * kMB, 32 * kMB, 128 * kMB};
		/* 2 MB that can't be removed, and two equal modules */
		case MacModel::LC: return {2 * kMB, 4 * kMB, 6 * kMB, 10 * kMB};
		/* 2 MB that can't be removed, and one card */
		case MacModel::PB100: return {2 * kMB, 4 * kMB, 6 * kMB, 8 * kMB};
		default:
		{
			MacFileEntry entry;
			entry.model = model;
			return {MemoryKB(entry)};
		}
	}
}

bool CanHaveAnySize(MacModel model)
{
	return model >= MacModel::Mac512Ke && model <= MacModel::Classic;
}

std::span<const Monitor> Monitors(MacModel model)
{
	/* Those that existed.  A file can ask for any other size. */
	static constexpr std::array<Monitor, 9> kMacII = {{{"12-inch", 512, 384},
													   {"12-inch", 640, 480, false, true},
													   {"13-inch", 640, 480},
													   {"15-inch Portrait", 640, 870, false, true},
													   {"16-inch", 832, 624},
													   {"19-inch", 1024, 768},
													   {"21-inch", 1152, 870},
													   {"21-inch Two-Page", 1152, 870, false, true},
													   {"Multiple Scan", 640, 480, true}}};
	static constexpr std::array<Monitor, 2> kLC = {{{"12-inch", 512, 384}, {"13-inch", 640, 480}}};
	static constexpr std::array<Monitor, 3> kCompact = {
		{{"Built in", 512, 342}, {"Larger", 640, 480}, {"Fits a MacBook Pro", 736, 474}}};
	static constexpr std::array<Monitor, 1> kPowerBook = {{{"Built in", 640, 400}}};
	if (model == MacModel::LC) return kLC;
	if (HasMonitor(model)) return kMacII;
	if (model == MacModel::PB100) return kPowerBook;
	return std::span(kCompact).first(CanHaveAnySize(model) ? kCompact.size() : 1);
}

/* ── The machine ──────────────────────────────────────── */

MachineEdit::MachineEdit(MacFileEntry existing)
	: name(existing.name), original_(existing), entry_(std::move(existing)), originalName_(name)
{
}

MachineEdit MachineEdit::fromTemplate(const MacFileEntry &source)
{
	MachineEdit edit(source);
	edit.origin_ = Origin::Template;
	edit.name = edit.originalName_ = FreeMachineName("My " + source.name);
	return edit;
}

MachineEdit MachineEdit::empty()
{
	MacFileEntry entry;
	entry.model = MacModel::Plus;
	entry.name = FreeMachineName("My Mac");
	MachineEdit edit(entry);
	edit.origin_ = Origin::Nothing;
	return edit;
}

bool MachineEdit::isChanged() const
{
	return name != originalName_ || isBatteryReset_ ||
		   MacFileText(original_.rawContent, entry_) != MacFileText(original_.rawContent, original_);
}

std::string MachineEdit::nameProblem() const
{
	/* The Finder allows more than we do: such a name can stay */
	return isPlainFile() || (name == originalName_ && !isNew()) ? "" : WhyNotAMachineName(name);
}

/* ── Model, memory and screen ─────────────────────────── */

static std::string WithSpace(const std::string &text)
{
	return text.empty() ? text : text + " ";
}

/* It stays the default if it was: a file only has what differs */
static std::string FitMemory(MacFileEntry &entry)
{
	const std::vector<uint32_t> choices = MemoryChoices(entry.model);
	const uint32_t wanted = MemoryKB(entry);
	if (entry.memoryKB == 0 || std::ranges::contains(choices, wanted)) return {};
	const bool isTooMuch = wanted > choices.back();
	entry.memoryKB = isTooMuch ? choices.back() : 0;
	const std::string now = "Memory is now " + MemoryText(MemoryKB(entry));
	return now + (isTooMuch ? ", the most this Mac can have." : ": this Mac can't have " + MemoryText(wanted) + ".");
}

/* Of the other model: is it one that this Mac can have too? */
static bool FitsScreen(const MacFileEntry &entry)
{
	const std::span<const Monitor> monitors = Monitors(entry.model);
	return ScreenProblem(entry.model, entry.screenW, entry.screenH, entry.videoMemoryKB).empty() &&
		   (!entry.multipleScan || std::ranges::any_of(monitors, &Monitor::isMultipleScan)) &&
		   (!entry.isMonitorGray || std::ranges::any_of(monitors, &Monitor::isGray));
}

/* "12-inch" */
static std::string MonitorName(const MacFileEntry &entry)
{
	const ScreenSize screen = ScreenOf(entry);
	for (const Monitor &monitor : Monitors(entry.model))
		if (monitor.width == screen.width && monitor.height == screen.height && monitor.isGray == screen.isGray)
			return monitor.name;
	return {};
}

/* It stays the default if it was, although each Mac has its own */
static std::string FitVideoMemory(MacFileEntry &entry)
{
	if (VideoMemoryProblem(entry.model, entry.videoMemoryKB).empty()) return {};
	entry.videoMemoryKB = 0;
	if (!HasMonitor(entry.model)) return {};
	return "It now has " + MemoryText(VideoMemoryKB(entry)) + " of video memory.";
}

std::string MachineEdit::setModel(MacModel model)
{
	const MacModel before = entry_.model;
	if (model == before) return {};
	const uint32_t memoryBefore = MemoryKB(entry_);
	const ScreenSize screenBefore = ScreenOf(entry_);
	entry_.model = model;
	entry_.caseId.reset(); // it was one for the other model
	std::string note = FitMemory(entry_);
	if (note.empty() && entry_.memoryKB == 0 && MemoryKB(entry_) != memoryBefore)
		note = "Memory is now " + MemoryText(MemoryKB(entry_)) + ".";

	const std::string videoNote = FitVideoMemory(entry_);
	const bool isSameKind = HasMonitor(before) == HasMonitor(model) && CanHaveAnySize(before) == CanHaveAnySize(model);
	if (!isSameKind || !FitsScreen(entry_))
	{
		entry_.screenW = entry_.screenH = 0;
		entry_.screenDepth.reset();
		entry_.multipleScan = entry_.isMonitorGray = false;
	}
	if (HasMonitor(before) && !HasMonitor(model))
		note = WithSpace(note) + "It has its own screen, so the monitor is gone.";
	else if (!HasMonitor(before) && HasMonitor(model))
		note = WithSpace(note) + "It needs a monitor: it now has a " + MonitorName(entry_) + " one.";
	else if (HasMonitor(model) && ScreenOf(entry_) != screenBefore)
		note = WithSpace(note) + "It now has a " + MonitorName(entry_) + " monitor.";
	else if (ScreenOf(entry_) != screenBefore)
		note = WithSpace(note) + "It has its original screen.";
	if (!videoNote.empty()) note = WithSpace(note) + videoNote;

	if (hasDevices() && !HasScsi(model))
	{
		entry_.scsi = {};
		note = WithSpace(note) + "It has no SCSI, so its SCSI devices are gone.";
	}
	if (origin_ == Origin::Existing && ReadPram(PramPathFor(entry_.filePath, before)) && !pram())
		note = WithSpace(note) + "Its battery starts with the settings of a new Mac.";
	return note;
}

void MachineEdit::setMemory(uint32_t kilobytes)
{
	MacFileEntry standard;
	standard.model = entry_.model;
	entry_.memoryKB = kilobytes == MemoryKB(standard) ? 0 : kilobytes;
}

/* The original size isn't written in the file, unless something else is */
static void SetSize(MacFileEntry &entry, uint16_t width, uint16_t height)
{
	const ScreenDef &original = ModelDefFor(entry.model)->screen;
	const bool isOriginal = width == original.width && height == original.height && !entry.screenDepth && !entry.isMonitorGray;
	entry.screenW = isOriginal ? 0 : width;
	entry.screenH = isOriginal ? 0 : height;
}

void MachineEdit::setMonitor(const Monitor &monitor)
{
	entry_.multipleScan = monitor.isMultipleScan;
	entry_.isMonitorGray = monitor.isGray;
	SetSize(entry_, monitor.width, monitor.height);
}

void MachineEdit::setVideoMemory(uint32_t kilobytes)
{
	entry_.videoMemoryKB = kilobytes == StandardVideoMemory(entry_.model) ? 0 : kilobytes;
}

bool MachineEdit::isMonitor(const Monitor &monitor) const
{
	if (monitor.isMultipleScan || entry_.multipleScan) return monitor.isMultipleScan == entry_.multipleScan;
	const ScreenSize screen = ScreenOf(entry_);
	return monitor.width == screen.width && monitor.height == screen.height && monitor.isGray == screen.isGray;
}

std::string MachineEdit::setScreenSize(uint16_t width, uint16_t height)
{
	static constexpr uint16_t kLeast = 128, kMost = 4096;
	if (width < kLeast || height < kLeast || width > kMost || height > kMost)
		return "A screen has from 128 to 4096 pixels in each direction.";
	if (!ScreenProblem(entry_.model, width, height).empty())
	{
		const int below = width / 16 * 16;
		return "The width must be a multiple of 16, such as " + std::to_string(below) + " or " +
			   std::to_string(below + 16) + ".";
	}
	SetSize(entry_, width, height);
	return {};
}

uint8_t MachineEdit::speed() const
{
	return entry_.speed.value_or(EmulatorConfig{}.speed);
}

void MachineEdit::setSpeed(uint8_t speed)
{
	entry_.speed.reset();
	if (speed != EmulatorConfig{}.speed) entry_.speed = speed;
}

/* ── Images ───────────────────────────────────────────── */

std::string MachineEdit::fullPath(const std::string &image) const
{
	return ResolveMacPath(DataDir(), image, entry_.folder);
}

storage::ImageInfo MachineEdit::look(const std::string &image) const
{
	if (const auto it = newImages_.find(image); it != newImages_.end())
		return {.kind = ImageKind::BlankDisk, .size = it->second};
	const std::string path = fullPath(image);
	const auto known = looked_.find(path);
	if (known != looked_.end()) return known->second;
	return looked_[path] = storage::LookAtImage(path);
}

/* One in the folder of the machine moves with it */
std::string MachineEdit::portable(const std::string &path) const
{
	std::error_code ec;
	const fs::path full = fs::weakly_canonical(fs::absolute(path, ec), ec);
	if (origin_ != Origin::Existing || entry_.folder.empty()) return full.string();
	const fs::path inFolder = full.lexically_relative(fs::weakly_canonical(entry_.folder, ec));
	const bool isInside = !inFolder.empty() && *inFolder.begin() != "..";
	return isInside ? inFolder.generic_string() : full.string();
}

int MachineEdit::usesOf(const std::string &path) const
{
	std::error_code ec;
	const auto isIt = [&](const std::string &image)
	{ return !image.empty() && !isToCreate(image) && fs::equivalent(fullPath(image), path, ec); };
	return static_cast<int>(
		std::ranges::count_if(entry_.drives, isIt, &MacDrive::image) +
		std::ranges::count_if(entry_.box, isIt, &MacDrive::image) +
		std::ranges::count_if(entry_.scsi, [&](const auto &device) { return device && isIt(device->image); }));
}

static std::string Quoted(const std::string &path)
{
	return '"' + ImageName(path) + '"';
}

/* One that is written to can't be there again: the other one would change under the Mac */
std::string MachineEdit::whyNotTwice(const std::string &path) const
{
	std::error_code ec;
	const auto keeps = [&](const auto &disk)
	{ return disk.keepChanges && !isToCreate(disk.image) && fs::equivalent(fullPath(disk.image), path, ec); };
	const bool isKept =
		std::ranges::any_of(entry_.drives, keeps) || std::ranges::any_of(entry_.box, keeps) ||
		std::ranges::any_of(entry_.scsi, [&](const auto &device)
							{ return device && device->type == MacScsiDevice::Type::Disk && keeps(*device); });
	if (!isKept) return {};
	return Quoted(path) + " is already in this Mac. To have it twice, turn off “Keep what the Mac writes” for it first.";
}

static std::string TwiceNote(const std::string &path)
{
	return Quoted(path) + " is in this Mac twice, so what the Mac writes to it is forgotten when you close it.";
}

std::string MachineEdit::setDriveKeepsChanges(size_t index, bool keeps)
{
	MacDrive &drive = entry_.drives.at(index);
	if (keeps && usesOf(fullPath(drive.image)) > 1) return TwiceNote(drive.image);
	drive.keepChanges = keeps;
	return {};
}

std::string MachineEdit::setScsiKeepsChanges(int id, bool keeps)
{
	MacScsiDevice &device = *entry_.scsi.at(id);
	if (keeps && usesOf(fullPath(device.image)) > 1) return TwiceNote(device.image);
	device.keepChanges = keeps;
	return {};
}

size_t MachineEdit::mostDrives() const
{
	return entry_.driveCount == 0 ? kMostDrives : std::min<size_t>(kMostDrives, entry_.driveCount);
}

std::string MachineEdit::whyNoFreeDrive() const
{
	if (entry_.drives.size() < mostDrives()) return {};
	if (entry_.driveCount > kMostDrives)
		return "There is only room for six floppies here. Add the others to the file of this Mac.";
	if (mostDrives() == 1) return "The floppy drive of this Mac is full.";
	static constexpr const char *kNumbers[] = {"two", "three", "four", "five", "six"};
	return std::string("The ") + kNumbers[mostDrives() - 2] + " floppy drives of this Mac are full.";
}

std::string MachineEdit::whyNotInADrive(const std::string &path) const
{
	if (std::string problem = whyNotTwice(path); !problem.empty()) return problem;
	if (std::string problem = whyNoFreeDrive(); !problem.empty()) return problem;
	if (look(path).size == 0) return Quoted(path) + " is empty, or can't be read.";
	return {};
}

std::string MachineEdit::whyNotADisc(const std::string &path) const
{
	if (std::string problem = whyNotTwice(path); !problem.empty()) return problem;
	const storage::ImageInfo disc = look(path);
	if (disc.size == 0) return Quoted(path) + " is empty, or can't be read.";
	if (disc.kind != ImageKind::RawCdrom) return {};
	return Quoted(path) + " is a raw image, with blocks of 2352 bytes. Convert it to an ISO image, with blocks "
						  "of 2048 bytes.";
}

std::string MachineEdit::addDrive(const std::string &path)
{
	if (std::string problem = whyNotInADrive(path); !problem.empty()) return problem;
	if (look(path).kind == ImageKind::HardDisk)
		return Quoted(path) + " is a hard disk, with partitions, so a floppy drive can't read it. " +
			   (hasScsi() ? "Add it to a SCSI ID." : "This Mac has no SCSI.");
	const bool isTwice = usesOf(path) > 0;
	entry_.drives.push_back({portable(path), !isTwice});
	if (look(path).kind == ImageKind::Unknown)
		return Quoted(path) + " doesn't look like the disk of a Mac.";
	return isTwice ? TwiceNote(path) : "";
}

std::string MachineEdit::addImage(const std::string &path)
{
	const ImageKind kind = look(path).kind;
	using Type = MacScsiDevice::Type;
	if (kind == ImageKind::RawCdrom) return whyNotADisc(path);
	if (hasScsi() && kind == ImageKind::Cdrom)
	{
		/* In the drive that is there, if it is empty */
		for (int id = 6; id >= 0; id--)
			if (entry_.scsi[id] && entry_.scsi[id]->type == Type::Cdrom && entry_.scsi[id]->image.empty())
				return setDisc(id, path);
		return addScsi(freeId(kCdromId), Type::Cdrom, path);
	}
	if (hasScsi() && (kind == ImageKind::HardDisk || kind == ImageKind::BlankDisk))
		return addScsi(freeId(kDiskId), Type::Disk, path);
	return addDrive(path);
}

void MachineEdit::removeDrive(size_t index)
{
	entry_.drives.erase(entry_.drives.begin() + static_cast<std::ptrdiff_t>(index));
}

void MachineEdit::putFirst(size_t index)
{
	const auto first = entry_.drives.begin();
	std::rotate(first, first + static_cast<std::ptrdiff_t>(index), first + static_cast<std::ptrdiff_t>(index) + 1);
}

std::string MachineEdit::nameNewImage(const std::string &base) const
{
	std::error_code ec;
	const auto isTaken = [&](const std::string &image)
	{ return newImages_.contains(image) || (!entry_.folder.empty() && fs::exists(fs::path(entry_.folder) / image, ec)); };
	std::string image = "disks/" + base + ".img";
	for (int i = 2; isTaken(image); i++)
		image = "disks/" + base + " " + std::to_string(i) + ".img";
	return image;
}

std::string MachineEdit::addNewFloppy(uint64_t size)
{
	if (std::string problem = whyNoFreeDrive(); !problem.empty()) return problem;
	const std::string image = nameNewImage("Floppy");
	newImages_[image] = size;
	entry_.drives.push_back({image, true});
	return {};
}

std::string MachineEdit::createImages(const std::string &folder) const
{
	for (const auto &[image, size] : newImages_)
	{
		const auto hasIt = [&image](const auto &disk) { return disk.image == image; };
		const bool isThere = std::ranges::any_of(entry_.drives, hasIt) ||
							 std::ranges::any_of(entry_.scsi, [&](const auto &d) { return d && hasIt(*d); });
		if (!isThere) continue; // removed meanwhile
		const fs::path path = fs::path(folder) / image;
		std::error_code ec;
		if (fs::exists(path, ec)) continue;
		fs::create_directories(path.parent_path(), ec);
		std::ofstream(path, std::ios::binary).flush();
		if (!ec) fs::resize_file(path, size, ec); // it takes no room until the Mac writes to it
		if (ec) return Quoted(image) + " can't be created: " + ec.message() + ".";
	}
	return {};
}

/* ── SCSI ─────────────────────────────────────────────── */

bool MachineEdit::hasDevices() const
{
	return std::ranges::any_of(entry_.scsi, [](const auto &device) { return device.has_value(); });
}

int MachineEdit::freeId(int wanted) const
{
	if (!entry_.scsi[wanted]) return wanted;
	for (int id = 6; id >= 0; id--)
		if (!entry_.scsi[id]) return id;
	return -1;
}

std::string MachineEdit::whyNotAtId(int id) const
{
	if (!hasScsi()) return "This Mac has no SCSI.";
	if (id < 0) return "All the SCSI IDs of this Mac are taken.";
	return entry_.scsi.at(id) ? "SCSI ID " + std::to_string(id) + " is taken." : "";
}

std::string MachineEdit::addScsi(int id, MacScsiDevice::Type type, const std::string &path)
{
	if (std::string problem = whyNotAtId(id); !problem.empty()) return problem;
	if (!path.empty())
		if (std::string problem = whyNotTwice(path); !problem.empty()) return problem;
	if (type == MacScsiDevice::Type::Cdrom && !path.empty())
		if (std::string problem = whyNotADisc(path); !problem.empty()) return problem;
	if (type == MacScsiDevice::Type::Disk)
	{
		const ImageKind kind = look(path).kind;
		if (kind == ImageKind::Volume || kind == ImageKind::BlankFloppy)
			return Quoted(path) + " has no partitions and no driver, so it can't be a hard disk. It goes in a floppy drive.";
		if (kind != ImageKind::HardDisk && kind != ImageKind::BlankDisk)
			return Quoted(path) + " doesn't look like the hard disk of a Mac.";
	}
	/* A Mac can't start with a hard disk that is locked, unless it forgets the changes */
	const bool isLocked = type == MacScsiDevice::Type::Disk && !look(path).canWrite;
	const bool isTwice = type == MacScsiDevice::Type::Disk && usesOf(path) > 0;
	entry_.scsi[id] = MacScsiDevice{type, path.empty() ? "" : portable(path), !isLocked && !isTwice};
	if (!isLocked) return isTwice ? TwiceNote(path) : "";
	return Quoted(path) + " is read-only, so what the Mac writes to it is forgotten when you close it.";
}

std::string MachineEdit::addNewHardDisk(int id, int megabytes)
{
	if (megabytes < kLeastDiskMB || megabytes > kMostDiskMB)
		return "A disk has from " + std::to_string(kLeastDiskMB) + " to " + std::to_string(kMostDiskMB) + " MB.";
	if (std::string problem = whyNotAtId(id); !problem.empty()) return problem;
	const std::string image = nameNewImage("Hard disk");
	newImages_[image] = static_cast<uint64_t>(megabytes) << 20;
	entry_.scsi[id] = MacScsiDevice{MacScsiDevice::Type::Disk, image, true};
	return {};
}

std::string MachineEdit::setDisc(int id, const std::string &path)
{
	auto &drive = entry_.scsi.at(id);
	if (!drive || drive->type != MacScsiDevice::Type::Cdrom)
		return "There is no CD-ROM drive at SCSI ID " + std::to_string(id) + " any more.";
	if (!path.empty())
		if (std::string problem = whyNotADisc(path); !problem.empty()) return problem;
	drive->image = path.empty() ? "" : portable(path);
	return {};
}

void MachineEdit::moveScsi(int from, int to)
{
	if (!entry_.scsi.at(to)) std::swap(entry_.scsi.at(from), entry_.scsi.at(to));
}

void MachineEdit::removeScsi(int id)
{
	entry_.scsi.at(id).reset();
}

/* The two in docs/features/SCSI.md */
std::string MachineEdit::scsiWarning() const
{
	if (entry_.model == MacModel::Plus && HasSeveralScsiDisks(entry_))
		return "Give the highest ID to a disk with Apple's driver. With another one there, a Plus can crash when "
			   "it starts.";
	return {};
}

/* ── Network and folders ──────────────────────────────── */

int MachineEdit::cardId() const
{
	for (int id = 0; id < static_cast<int>(entry_.scsi.size()); id++)
		if (entry_.scsi[id] && entry_.scsi[id]->type == MacScsiDevice::Type::DaynaPort) return id;
	return -1;
}

static constexpr const char *kSlip = "slip";

NetworkChoice MachineEdit::network() const
{
	const bool hasCard = cardId() >= 0, hasSlip = entry_.serialA == kSlip;
	if (int{hasCard} + int{hasSlip} + int{entry_.ethernet} > 1) return NetworkChoice::Several;
	if (hasCard) return NetworkChoice::Card;
	if (hasSlip) return NetworkChoice::Slip;
	return entry_.ethernet ? NetworkChoice::Ethernet : NetworkChoice::Off;
}

std::string MachineEdit::setNetwork(NetworkChoice choice)
{
	if (choice == NetworkChoice::Several) return {};
	if (choice == NetworkChoice::Card && cardId() < 0)
		if (std::string problem = addScsi(freeId(kDaynaPortId), MacScsiDevice::Type::DaynaPort); !problem.empty())
			return problem;
	while (choice != NetworkChoice::Card && cardId() >= 0)
		removeScsi(cardId());
	entry_.ethernet = choice == NetworkChoice::Ethernet;

	std::string note;
	const bool isPortUsed = !entry_.serialA.empty() && entry_.serialA != kSlip;
	if (choice == NetworkChoice::Slip && isPortUsed)
		note = "The modem port was used for \"" + entry_.serialA + "\". It is now for SLIP.";
	if (choice == NetworkChoice::Slip)
		entry_.serialA = kSlip;
	else if (!isPortUsed)
		entry_.serialA.clear();
	return note;
}

std::string MachineEdit::addCard(int id)
{
	const NetworkChoice before = network();
	if (std::string problem = whyNotAtId(id); !problem.empty()) return problem;
	(void)setNetwork(NetworkChoice::Off);
	(void)addScsi(id, MacScsiDevice::Type::DaynaPort);
	if (before == NetworkChoice::Off || before == NetworkChoice::Card) return {};
	const std::string old = before == NetworkChoice::Slip		? "SLIP"
							: before == NetworkChoice::Ethernet ? "maxivmac's Ethernet"
																: "the other adapters";
	return "It replaces " + old + ": a Mac uses one network adapter at a time.";
}

static std::optional<uint16_t> PortIn(const std::string &text)
{
	uint16_t port = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), port);
	if (error != std::errc{} || end != text.data() + text.size() || port == 0) return {};
	return port;
}

std::string MachineEdit::addPort(const std::string &hostPort, const std::string &guestPort, bool isOpen)
{
	static constexpr const char *kGuest = "10.0.2.15";
	const auto host = PortIn(hostPort), guest = PortIn(guestPort);
	if (!host || !guest) return "A port is a number from 1 to 65535.";
	const auto isIt = [&](const PortForward &f) { return !f.udp && f.hostPort == *host; };
	if (std::ranges::any_of(entry_.forwardedPorts, isIt))
		return "Port " + std::to_string(*host) + " of this computer is already forwarded.";
	PortForward forward;
	if (isOpen) forward.hostAddr = "0.0.0.0";
	forward.hostPort = *host;
	forward.guestAddr = kGuest;
	forward.guestPort = *guest;
	entry_.forwardedPorts.push_back(forward);
	return {};
}

void MachineEdit::removePort(size_t index)
{
	entry_.forwardedPorts.erase(entry_.forwardedPorts.begin() + static_cast<std::ptrdiff_t>(index));
}

std::string MachineEdit::addFolder(const std::string &path)
{
	std::error_code ec;
	const auto isIt = [&](const std::string &folder) { return fs::equivalent(fullPath(folder), path, ec); };
	if (std::ranges::any_of(entry_.sharedDirs, isIt)) return Quoted(path) + " is already shared with this Mac.";
	if (entry_.sharedDirs.size() >= kMostFolders) return "A Mac can't have more shared folders.";
	entry_.sharedDirs.push_back(portable(path));
	return {};
}

void MachineEdit::removeFolder(size_t index)
{
	entry_.sharedDirs.erase(entry_.sharedDirs.begin() + static_cast<std::ptrdiff_t>(index));
}

/* ── Save ─────────────────────────────────────────────── */

/* ── Battery ──────────────────────────────────────────── */

std::optional<Pram> MachineEdit::pram() const
{
	if (origin_ != Origin::Existing) return std::nullopt;
	return ReadPram(PramPathFor(entry_.filePath, entry_.model));
}

/* While it is on, the Mac would write it again */
std::string MachineEdit::removePram() const
{
	const fs::path path = PramPathFor(entry_.filePath, entry_.model);
	if (path.empty()) return {};
	if (RunningMac(entry_.filePath)) return "The battery can't be reset while the Mac is on.";
	std::error_code ec;
	fs::remove(path, ec);
	return ec ? "The battery can't be reset: " + ec.message() + "." : std::string{};
}

std::expected<std::string, std::string> MachineEdit::save()
{
	std::expected<std::string, std::string> path = entry_.filePath;
	if (origin_ == Origin::Template)
		path = CopyMachine(entry_.filePath, name);
	else if (origin_ == Origin::Nothing)
		path = CreateMachine(name, MacFileText("", entry_));
	else if (!isPlainFile() && name != originalName_)
	{
		path = RenameMachine(entry_.filePath, name);
		if (path) MoveLastUsed(entry_.filePath, *path);
	}
	if (!path) return path;

	/* It exists from here, so if the rest fails, another save() goes on with it */
	origin_ = Origin::Existing;
	entry_.filePath = *path;
	std::error_code ec;
	if (fs::is_directory(*path, ec)) entry_.folder = *path;
	entry_.name = originalName_ = name;
	std::string problem = entry_.folder.empty() ? "" : createImages(entry_.folder);
	if (problem.empty() && isBatteryReset_) problem = removePram();
	if (problem.empty()) problem = WriteMacFile(original_, entry_);
	if (!problem.empty()) return std::unexpected(problem);
	newImages_.clear();
	isBatteryReset_ = false;
	return path;
}
