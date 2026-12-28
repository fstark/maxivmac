/*
	cow_file.cpp — copy-on-write disks.

	The file is a header (cow_header.h), a table with one 32-bit entry per
	piece of the disk, then the changed pieces in the order they were first
	written.  A piece is written before its table entry, so a kill between the
	two leaves a piece that nobody refers to, and nothing wrong.
*/

#include "storage/cow_file.h"
#include "core/md5.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;

namespace storage
{

namespace
{

constexpr uint32_t kPieceSize = 4096;
constexpr uint64_t kEntrySize = 4;
constexpr uint64_t kTableOffset = CowHeader::kSize;
/* How much of an image is read or written at once */
constexpr size_t kLargeTransfer = 1024 * 1024;
constexpr std::string_view kExtension = ".cow";

using Kind = CowError::Kind;
using Problem = CowHeader::Problem;
using State = CowHeader::State;
using OriginalKind = CowHeader::OriginalKind;

/* ── Paths and errors ─────────────────────────────────── */

/* path::string() depends on the code page on Windows */
std::string Utf8FromPath(const fs::path &path)
{
	const std::u8string text = path.u8string();
	return {text.begin(), text.end()};
}

fs::path PathFromUtf8(std::string_view text)
{
	return {std::u8string(text.begin(), text.end())};
}

std::string Quoted(const fs::path &path)
{
	return "'" + Utf8FromPath(path) + "'";
}

fs::path FullPath(const fs::path &path)
{
	std::error_code ec;
	fs::path full = fs::canonical(path, ec);
	if (!ec) return full;
	full = fs::absolute(path, ec);
	return ec ? path : full;
}

std::unexpected<CowError> Fail(Kind kind, std::string message, std::error_code code = {})
{
	if (code) message += ": " + code.message();
	return std::unexpected(CowError{kind, std::move(message), code});
}

/* For a file that can't be opened */
std::unexpected<CowError> FailToOpen(std::string_view what, const fs::path &path,
									 std::error_code code, Kind ifMissing)
{
	const std::string name = std::string(what) + " " + Quoted(path);
	if (IsInUse(code)) return Fail(Kind::InUse, name + " is in use by another program");
	if (code == std::errc::no_such_file_or_directory) return Fail(ifMissing, name + " is missing");
	return Fail(Kind::Failed, name + " can't be opened", code);
}

CowError ErrorFor(Problem problem, const fs::path &path)
{
	const std::string name = "The file of disk changes " + Quoted(path);
	switch (problem)
	{
		case Problem::Unfinished:
			return {Kind::Damaged, name + " is empty", {}};
		case Problem::NewerVersion:
			return {Kind::Damaged, name + " was made by another version of maxivmac", {}};
		case Problem::Unreadable:
			return {Kind::Failed, name + " can't be read", {}};
		case Problem::Damaged:
			break;
	}
	return {Kind::Damaged, name + " is damaged", {}};
}

/* ── Where things are ─────────────────────────────────── */

uint64_t PieceCount(uint64_t diskSize)
{
	return diskSize / kPieceSize + (diskSize % kPieceSize != 0 ? 1 : 0);
}

/* The pieces start at a multiple of their size, after the table */
uint64_t PlaceOffset(uint64_t diskSize, uint32_t place)
{
	const uint64_t tablePieces = (PieceCount(diskSize) * kEntrySize + kPieceSize - 1) / kPieceSize;
	return kTableOffset + (tablePieces + place - 1) * kPieceSize;
}

uint32_t PlaceFromEntry(const uint8_t *entry)
{
	return uint32_t{entry[0]} | (uint32_t{entry[1]} << 8) | (uint32_t{entry[2]} << 16) |
		   (uint32_t{entry[3]} << 24);
}

/* ── Images ───────────────────────────────────────────── */

struct OpenedImage
{
	HostFile file;
	bool canWrite;
};

bool IsWriteRefused(std::error_code ec)
{
	return ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted ||
		   ec == std::errc::read_only_file_system;
}

CowResult<OpenedImage> OpenImage(const fs::path &path, bool wantWrite)
{
	if (wantWrite)
	{
		auto file = HostFile::open(path, HostFile::Access::ReadWrite, HostFile::Lock::Exclusive);
		if (file) return OpenedImage{std::move(*file), true};
		if (!IsWriteRefused(file.error()))
			return FailToOpen("The disk image", path, file.error(), Kind::OriginalMissing);
	}
	auto file = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::Shared);
	if (!file) return FailToOpen("The disk image", path, file.error(), Kind::OriginalMissing);
	return OpenedImage{std::move(*file), false};
}

/* Nothing if it can't be read, or was told to stop */
std::optional<CowHeader::Checksum> ChecksumOf(const HostFile &file,
											  const std::atomic<bool> *stop = nullptr)
{
	const auto size = file.size();
	if (!size) return std::nullopt;

	md5_impl::MD5Context context;
	md5_impl::md5_init(&context);
	std::vector<uint8_t> buffer(kLargeTransfer);
	for (uint64_t offset = 0; offset < *size; offset += buffer.size())
	{
		if (stop != nullptr && *stop) return std::nullopt;
		buffer.resize(static_cast<size_t>(std::min<uint64_t>(kLargeTransfer, *size - offset)));
		if (file.read(offset, buffer)) return std::nullopt;
		md5_impl::md5_update(&context, buffer.data(), buffer.size());
	}
	CowHeader::Checksum sum{};
	md5_impl::md5_final(&context, sum.data());
	return sum;
}

/* ── The folder ───────────────────────────────────────── */

struct FoundFile
{
	fs::path path;
	std::expected<CowHeader, Problem> header;
};

/* Reads the headers without a lock: the files may be in use */
CowResult<std::vector<FoundFile>> ListCowFiles(const fs::path &folder)
{
	std::vector<FoundFile> found;
	std::error_code ec;
	fs::directory_iterator it(folder, ec);
	if (ec == std::errc::no_such_file_or_directory) return found;
	for (; !ec && it != fs::directory_iterator(); it.increment(ec))
	{
		const fs::path &path = it->path();
		if (path.extension() != kExtension) continue;
		auto file = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::None);
		if (file)
			found.push_back({path, CowHeader::readFrom(*file)});
		else if (file.error() != std::errc::no_such_file_or_directory) // just deleted
			found.push_back({path, std::unexpected(Problem::Unreadable)});
	}
	if (ec) return Fail(Kind::Failed, "Cannot read the folder " + Quoted(folder), ec);
	return found;
}

/* Holds nothing that anybody could want, unless a program is using it */
bool IsDisposable(const std::expected<CowHeader, Problem> &header)
{
	if (!header) return header.error() == Problem::Unfinished;
	return header->mode == CowMode::Discard || header->state == State::Done;
}

bool DeleteIfDisposable(const fs::path &path)
{
	auto file = HostFile::open(path, HostFile::Access::ReadWrite, HostFile::Lock::Exclusive);
	if (!file || !file->isLocked()) return false;
	/* Again, now that nobody can change it */
	if (!IsDisposable(CowHeader::readFrom(*file))) return false;
	return !DeleteHostFile(std::move(*file));
}

enum class Owner
{
	ThisImage, // or one that we can't tell from it: checkImage() decides
	OtherImage,
	MissingImage
};

bool IsFile(const fs::path &path, const FileID &id)
{
	const auto file = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::None);
	return file && file->id() == id;
}

/* Was the flush of these changes to this image, or to what it is a copy of, interrupted?
   A flush writes in the order of the disk, so the first changed piece is there.  For a
   Mac's disk, that one has the name and the dates of the volume: another disk differs. */
bool LooksHalfWritten(const HostFile &image, const HostFile &cow, const CowHeader &header)
{
	if (header.state != State::Flushing || image.size() != header.diskSize) return false;
	const auto cowSize = cow.size();
	if (!cowSize || *cowSize < PlaceOffset(header.diskSize, 1)) return false; // damaged

	std::vector<uint8_t> table(static_cast<size_t>(PieceCount(header.diskSize) * kEntrySize));
	if (cow.read(kTableOffset, table)) return false;
	const auto entry = std::ranges::find_if(table, [](uint8_t byte) { return byte != 0; });
	if (entry == table.end()) return false;
	const uint64_t piece = static_cast<uint64_t>(entry - table.begin()) / kEntrySize;
	const uint32_t place = PlaceFromEntry(&table[static_cast<size_t>(piece * kEntrySize)]);

	const uint64_t offset = piece * kPieceSize;
	std::vector<uint8_t> written(
		static_cast<size_t>(std::min<uint64_t>(kPieceSize, header.diskSize - offset)));
	std::vector<uint8_t> found(written.size());
	return !cow.read(PlaceOffset(header.diskSize, place), written) && !image.read(offset, found) &&
		   found == written;
}

/* Could it be the image of these changes, or a copy of it? */
bool LooksLikeOriginal(const HostFile &image, const fs::path &cowPath, const CowHeader &header)
{
	if (image.size() != header.diskSize) return false;
	if (header.state == State::Flushing)
	{
		/* Mounted, it would be damaged */
		const auto cow = HostFile::open(cowPath, HostFile::Access::ReadOnly, HostFile::Lock::None);
		if (cow && LooksHalfWritten(image, *cow, header)) return true;
	}
	/* Not the date if we can do better: FAT counts in steps of 2 s */
	if (header.originalChecksum) return ChecksumOf(image) == header.originalChecksum;
	return image.modified() == header.originalDate;
}

/* Whose changes are they? */
Owner OwnerOf(const fs::path &cowPath, const CowHeader &header, const fs::path &image)
{
	/* Never flushed, see openOn() */
	if (header.originalKind == OriginalKind::CowFile) return Owner::OtherImage;

	std::error_code ec;
	const fs::path recorded = PathFromUtf8(header.originalPath);
	if (fs::equivalent(recorded, image, ec)) return Owner::ThisImage;
	const auto file = HostFile::open(image, HostFile::Access::ReadOnly, HostFile::Lock::None);
	if (file && header.originalFile.isUnique() && file->id() == header.originalFile)
		return Owner::ThisImage; // it was renamed
	/* While the original is there, a copy of it is just another image */
	if (IsFile(recorded, header.originalFile)) return Owner::OtherImage;
	if (file && LooksLikeOriginal(*file, cowPath, header)) return Owner::ThisImage;
	return fs::exists(recorded, ec) ? Owner::OtherImage : Owner::MissingImage;
}

CowError ErrorForMissingImage(const FoundFile &found)
{
	std::string message = "The disk image " + Quoted(PathFromUtf8(found.header->originalPath)) +
						  " is missing. Its changes are in " + Quoted(found.path);
	if (found.header->state == State::Flushing)
		message += ". They were being written to it when that was interrupted, and only they "
				   "can complete it";
	return {Kind::OriginalMissing, std::move(message), {}, found.path};
}

std::string FileNameFor(const CowHeader::ID &id)
{
	constexpr std::string_view kDigits = "0123456789abcdef";
	std::string name;
	for (const uint8_t byte : id)
	{
		name += kDigits[byte >> 4];
		name += kDigits[byte & 15];
	}
	return name.append(kExtension);
}

/* Until it is locked, another emulator that is starting takes the new file for an
   abandoned one, and deletes it: then try another name. */
CowResult<HostFile> CreateCowFile(const fs::path &folder, CowHeader::ID &id)
{
	constexpr int kAttempts = 20;
	for (int attempt = 1;; ++attempt)
	{
		id = CowHeader::newID();
		const fs::path path = folder / FileNameFor(id);
		auto file = HostFile::open(path, HostFile::Access::CreateNew, HostFile::Lock::Exclusive);
		if (file) return std::move(*file);
		const std::error_code ec = file.error();
		const bool wasTaken = IsInUse(ec) || ec == std::errc::file_exists ||
							  ec == std::errc::no_such_file_or_directory;
		if (!wasTaken || attempt == kAttempts)
			return Fail(Kind::Failed, "Cannot create " + Quoted(path), ec);
	}
}

/* Where the original with this ID is: normally where it was */
CowResult<fs::path> FindByID(const CowHeader::ID &id, const fs::path &recorded,
							 const fs::path &folder)
{
	const auto file = HostFile::open(recorded, HostFile::Access::ReadOnly, HostFile::Lock::None);
	if (file)
	{
		const auto header = CowHeader::readFrom(*file);
		if (header && header->id == id) return recorded;
	}
	const auto files = ListCowFiles(folder);
	if (!files) return std::unexpected(files.error());
	for (const FoundFile &found : *files)
	{
		if (found.header && found.header->id == id) return found.path;
	}
	return Fail(Kind::OriginalMissing,
				"The file of disk changes " + Quoted(recorded) + " is missing");
}

} // namespace

/* ── Opening ──────────────────────────────────────────── */

CowFile::CowFile(HostFile file) : path_(file.path()), file_(std::move(file)) {}

CowFile::~CowFile()
{
	stopChecksum();
	release();
}

/* A new COW file, with no changes and nothing attached yet */
CowResult<std::unique_ptr<CowFile>> CowFile::create(const fs::path &folder, CowHeader header)
{
	std::error_code ec;
	fs::create_directories(folder, ec);
	if (ec) return Fail(Kind::Failed, "Cannot create the folder " + Quoted(folder), ec);

	auto file = CreateCowFile(FullPath(folder), header.id);
	if (!file) return std::unexpected(file.error());

	std::unique_ptr<CowFile> cow(new CowFile(std::move(*file)));
	cow->header_ = std::move(header);
	cow->table_.resize(static_cast<size_t>(cow->pieceCount()));
	/* The header last: until then, the file is known to hold nothing */
	ec = cow->file_->resize(cow->placeOffset(1));
	if (!ec) ec = cow->header_.writeTo(*cow->file_);
	if (!ec) return cow;

	(void)DeleteHostFile(std::move(*cow->file_));
	return Fail(Kind::Failed, "Cannot create " + Quoted(cow->path_), ec);
}

CowResult<std::unique_ptr<CowFile>> CowFile::open(const fs::path &image, const fs::path &folder,
												  CowMode mode, std::span<const CowError> leftAlone)
{
	const auto isAccepted = [&](const fs::path &path)
	{
		return std::ranges::any_of(
			leftAlone, [&](const CowError &left)
			{ return left.kind == Kind::OtherFile && left.leftover == path; });
	};
	const fs::path fullPath = FullPath(image);
	auto opened = OpenImage(fullPath, mode == CowMode::Flush);
	if (!opened) return std::unexpected(opened.error());

	/* Now that the image is locked, nobody else can leave changes for it */
	const auto files = ListCowFiles(folder);
	if (!files) return std::unexpected(files.error());
	for (const FoundFile &found : *files)
	{
		if (found.header && !IsDisposable(found.header) && !isAccepted(found.path) &&
			OwnerOf(found.path, *found.header, fullPath) == Owner::ThisImage)
			return Fail(Kind::NeedsRecovery, "The disk image " + Quoted(fullPath) +
												 " has unsaved changes in " + Quoted(found.path));
	}

	const auto size = opened->file.size();
	const auto date = opened->file.modified();
	const auto id = opened->file.id();
	if (!size) return Fail(Kind::Failed, "Cannot read " + Quoted(fullPath), size.error());
	if (!date) return Fail(Kind::Failed, "Cannot read " + Quoted(fullPath), date.error());
	if (!id) return Fail(Kind::Failed, "Cannot read " + Quoted(fullPath), id.error());

	CowHeader header;
	/* Several emulators can use a read-only image.  Its COW file stays empty, and
	   must not be taken for changes to flush. */
	const bool isReadOnly = mode == CowMode::Flush && !opened->canWrite;
	header.mode = isReadOnly ? CowMode::Discard : mode;
	header.diskSize = *size;
	header.originalPath = Utf8FromPath(fullPath);
	header.originalFile = *id;
	header.originalDate = *date;
	auto cow = create(folder, std::move(header));
	if (!cow) return cow;
	(*cow)->image_ = std::move(opened->file);
	(*cow)->canWriteImage_ = opened->canWrite;
	(*cow)->isReadOnly_ = isReadOnly;
	return cow;
}

CowResult<std::unique_ptr<CowFile>> CowFile::openOn(std::shared_ptr<CowFile> original,
													const fs::path &folder)
{
	if (!original->file_)
		return Fail(Kind::NotAllowed, Quoted(original->path_) + " was flushed or discarded");

	CowHeader header;
	header.mode = CowMode::Discard;
	header.diskSize = original->size();
	header.originalKind = OriginalKind::CowFile;
	header.originalPath = Utf8FromPath(original->path_);
	header.originalID = original->header_.id;
	auto cow = create(folder, std::move(header));
	if (cow) (*cow)->attach(std::move(original));
	return cow;
}

CowResult<std::unique_ptr<CowFile>> CowFile::reopen(const fs::path &path)
{
	return load(path, false);
}

/* "asOriginal": something else is based on it, so it is only read, and others
   can read it too */
CowResult<std::unique_ptr<CowFile>> CowFile::load(const fs::path &path, bool asOriginal)
{
	auto file =
		HostFile::open(path, asOriginal ? HostFile::Access::ReadOnly : HostFile::Access::ReadWrite,
					   asOriginal ? HostFile::Lock::Shared : HostFile::Lock::Exclusive);
	if (!file)
		return FailToOpen("The file of disk changes", path, file.error(), Kind::OriginalMissing);
	auto header = CowHeader::readFrom(*file);
	if (!header) return std::unexpected(ErrorFor(header.error(), path));
	if (header->state == State::Done)
		return Fail(Kind::NotAllowed, Quoted(path) + " was flushed or discarded");

	std::unique_ptr<CowFile> cow(new CowFile(std::move(*file)));
	cow->header_ = std::move(*header);
	cow->isFrozen_ = asOriginal;
	auto result = cow->loadTable();
	if (result)
	{
		result = cow->header_.originalKind == OriginalKind::CowFile
					 ? cow->attachCowFile()
					 : cow->attachImage(PathFromUtf8(cow->header_.originalPath), asOriginal);
	}
	if (!result) return std::unexpected(result.error());
	return cow;
}

CowResult<void> CowFile::loadTable()
{
	const CowError damaged = ErrorFor(Problem::Damaged, path_);
	const auto fileSize = file_->size();
	if (!fileSize) return Fail(Kind::Failed, "Cannot read " + Quoted(path_), fileSize.error());
	/* Before allocating anything of that size */
	if (*fileSize < placeOffset(1)) return std::unexpected(damaged);

	std::vector<uint8_t> bytes(static_cast<size_t>(pieceCount() * kEntrySize));
	if (auto ec = file_->read(kTableOffset, bytes))
		return Fail(Kind::Failed, "Cannot read " + Quoted(path_), ec);

	const uint64_t places = (*fileSize - placeOffset(1)) / kPieceSize;
	std::vector<bool> isUsed(static_cast<size_t>(places) + 1);
	table_.resize(static_cast<size_t>(pieceCount()));
	for (size_t i = 0; i < table_.size(); ++i)
	{
		const uint32_t place = PlaceFromEntry(&bytes[i * kEntrySize]);
		if (place == 0) continue;
		/* Past the end if the file was cut off, twice if it is damaged */
		if (place > places || isUsed[place]) return std::unexpected(damaged);
		isUsed[place] = true;
		table_[i] = place;
		usedPlaces_ = std::max(usedPlaces_, place);
	}
	return {};
}

CowResult<void> CowFile::attachImage(const fs::path &image, bool asOriginal)
{
	auto opened = OpenImage(image, mode() == CowMode::Flush && !asOriginal);
	if (!opened) return std::unexpected(opened.error());
	image_ = std::move(opened->file);
	canWriteImage_ = opened->canWrite;
	return checkImage();
}

CowResult<void> CowFile::attachCowFile()
{
	const auto path =
		FindByID(header_.originalID, PathFromUtf8(header_.originalPath), path_.parent_path());
	if (!path) return std::unexpected(path.error());
	auto original = load(*path, true);
	if (!original) return std::unexpected(original.error());
	if ((*original)->size() != size()) return std::unexpected(ErrorFor(Problem::Damaged, path_));
	attach(std::move(*original));
	return {};
}

void CowFile::attach(std::shared_ptr<CowFile> original)
{
	original_ = std::move(original);
	original_->isFrozen_ = true;
	++original_->basedOnThis_;
}

/* The very same one, perhaps renamed.  Where a number and a creation time are not
   both known, a copy can have the same, so the path must be the same too. */
bool CowFile::isSameFile() const
{
	if (image_->id() != header_.originalFile) return false;
	std::error_code ec;
	return header_.originalFile.isUnique() ||
		   fs::equivalent(PathFromUtf8(header_.originalPath), image_->path(), ec);
}

std::unexpected<CowError> CowFile::refuseOtherFile() const
{
	const fs::path original = PathFromUtf8(header_.originalPath);
	const fs::path &image = image_->path();
	std::error_code ec;
	std::string message = "The changes in " + Quoted(path_) + " were made for ";
	if (fs::equivalent(original, image, ec))
		message += "another file that was at " + Quoted(image);
	else
		message += Quoted(original) + ", which is missing or was replaced. " + Quoted(image) +
				   " may be that disk, moved, or only a copy";
	const bool isHalfWritten = LooksHalfWritten(*image_, *file_, header_);
	if (isHalfWritten)
		message +=
			". They were being written to the disk when that was interrupted: " + Quoted(image) +
			" has some of them, so it may be incomplete";
	return std::unexpected(
		CowError{isHalfWritten ? Kind::Incomplete : Kind::OtherFile, message, {}, path_});
}

/* Is it still the image that the changes were made for? */
CowResult<void> CowFile::checkImage() const
{
	const auto changed = [this]
	{
		return std::unexpected(
			CowError{Kind::OriginalChanged,
					 "The disk image " + Quoted(image_->path()) +
						 " was changed by another program since the changes in " + Quoted(path_) +
						 " were made",
					 {},
					 path_});
	};
	if (!isSameFile()) return refuseOtherFile();
	if (image_->size() != size()) return changed();
	/* An interrupted flush has changed the date and the contents */
	if (header_.state == State::Flushing) return {};
	if (image_->modified() == header_.originalDate) return {};
	if (header_.originalChecksum && ChecksumOf(*image_) == header_.originalChecksum) return {};
	return changed();
}

/* ── Reading and writing ──────────────────────────────── */

uint64_t CowFile::pieceCount() const
{
	return PieceCount(size());
}

uint64_t CowFile::placeOffset(uint32_t place) const
{
	return PlaceOffset(size(), place);
}

/* How much can be read at once: pieces that are together in the COW file, or
   that are all unchanged */
size_t CowFile::runLength(uint64_t offset, size_t wanted) const
{
	auto piece = static_cast<size_t>(offset / kPieceSize);
	size_t length = kPieceSize - static_cast<size_t>(offset % kPieceSize);
	while (length < wanted)
	{
		const uint32_t next = table_[piece] == 0 ? 0 : table_[piece] + 1;
		if (table_[++piece] != next) break;
		length += kPieceSize;
	}
	return std::min(length, wanted);
}

std::error_code CowFile::readOriginal(uint64_t offset, std::span<uint8_t> buffer) const
{
	return image_ ? image_->read(offset, buffer) : original_->read(offset, buffer).error;
}

std::error_code CowFile::readRun(uint64_t offset, std::span<uint8_t> buffer) const
{
	const uint32_t place = table_[static_cast<size_t>(offset / kPieceSize)];
	if (place == 0) return readOriginal(offset, buffer);
	return file_->read(placeOffset(place) + offset % kPieceSize, buffer);
}

CowFile::Transfer CowFile::read(uint64_t offset, std::span<uint8_t> buffer) const
{
	Transfer transfer;
	if (!file_) return {0, std::make_error_code(std::errc::bad_file_descriptor)};
	while (transfer.done < buffer.size())
	{
		const uint64_t at = offset + transfer.done;
		if (at >= size()) return {transfer.done, std::make_error_code(std::errc::invalid_argument)};
		const auto wanted =
			static_cast<size_t>(std::min<uint64_t>(buffer.size() - transfer.done, size() - at));
		const size_t length = runLength(at, wanted);
		transfer.error = readRun(at, buffer.subspan(transfer.done, length));
		if (transfer.error) break;
		transfer.done += length;
	}
	return transfer;
}

/* The first write to a piece: "data" is inside it, the rest is copied */
std::error_code CowFile::addPiece(uint64_t offset, std::span<const uint8_t> data)
{
	const uint64_t index = offset / kPieceSize;
	const uint64_t start = index * kPieceSize;
	std::array<uint8_t, kPieceSize> piece{};
	/* The last piece may go past the end of the disk */
	const auto inDisk = static_cast<size_t>(std::min<uint64_t>(kPieceSize, size() - start));
	if (data.size() < inDisk)
	{
		if (auto ec = readOriginal(start, std::span(piece).first(inDisk))) return ec;
	}
	std::memcpy(piece.data() + (offset - start), data.data(), data.size());

	const uint32_t place = usedPlaces_ + 1;
	if (auto ec = file_->write(placeOffset(place), piece)) return ec;
	/* From here on the place is taken, even if its entry can't be written: we
	   don't know how much of it was */
	usedPlaces_ = place;
	const std::array<uint8_t, kEntrySize> entry = {
		static_cast<uint8_t>(place), static_cast<uint8_t>(place >> 8),
		static_cast<uint8_t>(place >> 16), static_cast<uint8_t>(place >> 24)};
	if (auto ec = file_->write(kTableOffset + index * kEntrySize, entry)) return ec;
	table_[static_cast<size_t>(index)] = place;
	startChecksum();
	return {};
}

std::error_code CowFile::writePart(uint64_t offset, std::span<const uint8_t> data)
{
	const uint32_t place = table_[static_cast<size_t>(offset / kPieceSize)];
	if (place == 0) return addPiece(offset, data);
	return file_->write(placeOffset(place) + offset % kPieceSize, data);
}

CowFile::Transfer CowFile::write(uint64_t offset, std::span<const uint8_t> data)
{
	Transfer transfer;
	if (!file_) return {0, std::make_error_code(std::errc::bad_file_descriptor)};
	if (isReadOnly_ || isFrozen_)
		return {0, std::make_error_code(std::errc::read_only_file_system)};
	while (transfer.done < data.size())
	{
		const uint64_t at = offset + transfer.done;
		if (at >= size()) return {transfer.done, std::make_error_code(std::errc::invalid_argument)};
		const uint64_t length = std::min(
			{uint64_t{data.size() - transfer.done}, size() - at, kPieceSize - at % kPieceSize});
		transfer.error = writePart(at, data.subspan(transfer.done, static_cast<size_t>(length)));
		if (transfer.error) break;
		transfer.done += static_cast<size_t>(length);
	}
	return transfer;
}

/* ── The checksum of the image ────────────────────────── */

void CowFile::startChecksum()
{
	if (checksumThread_.joinable() || !image_ || mode() != CowMode::Flush ||
		header_.state != State::Open || header_.originalChecksum)
		return;
	checksumThread_ = std::thread(&CowFile::computeChecksum, this);
}

void CowFile::computeChecksum()
{
	const auto sum = ChecksumOf(*image_, &stopChecksum_);
	/* A program that ignores our lock may have changed the image: the checksum
	   would then accept what the date refuses */
	if (!sum || image_->modified() != header_.originalDate) return;
	header_.originalChecksum = sum;
	(void)header_.writeTo(*file_); // without it, the date alone decides
}

void CowFile::finishChecksum()
{
	if (checksumThread_.joinable()) checksumThread_.join();
}

void CowFile::stopChecksum()
{
	stopChecksum_ = true;
	finishChecksum();
	stopChecksum_ = false;
}

/* ── Flush or discard ─────────────────────────────────── */

CowResult<void> CowFile::setMode(CowMode mode)
{
	if (auto allowed = checkEnd(); !allowed) return allowed;
	if (mode == this->mode()) return {};
	if (isReadOnly_)
		return Fail(Kind::NotAllowed,
					"The disk image " + Quoted(image_->path()) + " can't be written");
	if (!image_) return Fail(Kind::NotAllowed, Quoted(path_) + " is based on other disk changes");
	return mode == CowMode::Discard ? startDiscarding() : startKeeping();
}

std::error_code CowFile::writeMode(CowMode mode)
{
	const CowMode before = std::exchange(header_.mode, mode);
	const std::error_code ec = header_.writeTo(*file_);
	if (ec) header_.mode = before;
	return ec;
}

/* The mark first: nobody else can use the image before it is there */
CowResult<void> CowFile::moveToCopy(const fs::path &copy)
{
	if (auto allowed = checkEnd(); !allowed) return allowed;
	if (mode() != CowMode::Discard || isReadOnly_ || !image_)
		return Fail(Kind::NotAllowed, "The changes in " + Quoted(path_) + " can't move");
	/* The copy was made from what is there now, perhaps from a newer version of the app */
	const fs::path original = PathFromUtf8(header_.originalPath);
	const auto now = HostFile::open(original, HostFile::Access::ReadOnly, HostFile::Lock::None);
	if (!now || now->id() != header_.originalFile || now->modified() != header_.originalDate)
		return Fail(Kind::OriginalChanged,
					"The disk image " + Quoted(original) + " was replaced since this Mac started");
	const fs::path fullPath = FullPath(copy);
	auto opened = OpenImage(fullPath, true);
	if (!opened) return std::unexpected(opened.error());
	const auto date = opened->file.modified();
	const auto id = opened->file.id();
	if (!opened->canWrite || !date || !id || opened->file.size() != size())
		return Fail(Kind::Failed, "The copy " + Quoted(fullPath) + " can't be used");

	/* All in one write: after a crash, the changes are for one or the other */
	const CowHeader before = header_;
	header_.mode = CowMode::Flush;
	header_.originalPath = Utf8FromPath(fullPath);
	header_.originalFile = *id;
	header_.originalDate = *date;
	header_.originalChecksum.reset();
	if (auto ec = header_.writeTo(*file_))
	{
		header_ = before;
		return Fail(Kind::Failed, "Cannot write " + Quoted(path_), ec);
	}
	image_ = std::move(opened->file);
	canWriteImage_ = true;
	if (usedPlaces_ != 0) startChecksum();
	return {};
}

CowResult<void> CowFile::startDiscarding()
{
	if (header_.state != State::Open)
		return Fail(Kind::NotAllowed,
					"The disk image " + Quoted(image_->path()) + " may be half-written");
	stopChecksum(); // it reads the image, and writes the header
	if (auto ec = writeMode(CowMode::Discard))
		return Fail(Kind::Failed, "Cannot write " + Quoted(path_), ec);
	/* If that fails, the image is only locked more than needed */
	(void)image_->relock(HostFile::Access::ReadOnly, HostFile::Lock::Shared);
	canWriteImage_ = false;
	return {};
}

/* The mark last: once it is there, the image is ours and still the same */
CowResult<void> CowFile::startKeeping()
{
	if (auto ec = image_->relock(HostFile::Access::ReadWrite, HostFile::Lock::Exclusive))
		return FailToOpen("The disk image", image_->path(), ec, Kind::OriginalMissing);
	auto result = checkImage();
	if (result)
	{
		if (auto ec = writeMode(CowMode::Flush))
			result = Fail(Kind::Failed, "Cannot write " + Quoted(path_), ec);
	}
	if (!result)
	{
		(void)image_->relock(HostFile::Access::ReadOnly, HostFile::Lock::Shared);
		return result;
	}
	canWriteImage_ = true;
	if (usedPlaces_ != 0) startChecksum();
	return {};
}

/* ── The end ──────────────────────────────────────────── */

CowResult<void> CowFile::checkEnd() const
{
	if (!file_) return Fail(Kind::NotAllowed, Quoted(path_) + " was already flushed or discarded");
	if (basedOnThis_ > 0)
		return Fail(Kind::NotAllowed, "Other disk changes are based on " + Quoted(path_));
	return {};
}

/* Copies the changed pieces to the image, in the order of the disk */
std::error_code CowFile::applyChanges()
{
	std::vector<uint8_t> buffer;
	for (size_t i = 0; i < table_.size();)
	{
		size_t end = i;
		while (end < table_.size() && table_[end] != 0 && end - i < kLargeTransfer / kPieceSize)
			++end;
		if (end == i)
		{
			++i;
			continue;
		}
		const uint64_t offset = uint64_t{i} * kPieceSize;
		const uint64_t length = std::min<uint64_t>((end - i) * kPieceSize, size() - offset);
		buffer.resize(static_cast<size_t>(length));
		if (auto ec = read(offset, buffer).error) return ec;
		if (auto ec = image_->write(offset, buffer)) return ec;
		i = end;
	}
	return image_->sync();
}

CowResult<void> CowFile::flush(const BeforeFlush &beforeFlush)
{
	if (isReadOnly_) return discard();
	if (auto allowed = checkEnd(); !allowed) return allowed;
	if (mode() != CowMode::Flush)
		return Fail(Kind::NotAllowed, "The changes in " + Quoted(path_) + " are to be discarded");
	stopChecksum();
	/* An image that didn't change keeps its date */
	if (usedPlaces_ == 0) return finish();
	if (!canWriteImage_)
		return Fail(Kind::Failed,
					"Cannot write the changes in " + Quoted(path_) + " to the disk image " +
						Quoted(image_->path()),
					std::make_error_code(std::errc::permission_denied));
	if (auto same = checkImage(); !same) return same;

	if (beforeFlush)
	{
		isFrozen_ = false; // checkEnd(): nothing is based on it any more
		if (auto ec = beforeFlush(*this))
			return Fail(Kind::Failed,
						"The changes are still in " + Quoted(path_) + ", because the disk image " +
							Quoted(image_->path()) + " can't be completed",
						ec);
		stopChecksum(); // a write starts it
	}

	const auto failed = [this](std::error_code ec)
	{
		return Fail(Kind::Failed,
					"The changes are still in " + Quoted(path_) + ", because the disk image " +
						Quoted(image_->path()) + " can't be written",
					ec);
	};
	header_.state = State::Flushing;
	if (auto ec = header_.writeTo(*file_)) return failed(ec);
	if (auto ec = file_->sync()) return failed(ec);
	(void)SyncFolder(path_.parent_path()); // some file systems can't
	if (auto ec = applyChanges()) return failed(ec);
	return finish();
}

CowResult<void> CowFile::discard()
{
	if (auto allowed = checkEnd(); !allowed) return allowed;
	if (header_.state == State::Flushing)
		return Fail(Kind::NotAllowed, "The disk image " + Quoted(image_->path()) +
										  " may be half-written, and only " + Quoted(path_) +
										  " can complete it");
	stopChecksum();
	return finish();
}

/* The changes must never be applied after this, even if the deletion fails:
   somebody may use the image in between.  Hence the mark. */
CowResult<void> CowFile::finish()
{
	header_.state = State::Done;
	const bool isMarked = !header_.writeTo(*file_);
	/* The image stays locked until the COW file is gone */
	const std::error_code ec = DeleteHostFile(std::move(*file_));
	release();
	if (ec && !isMarked) return Fail(Kind::Failed, "Cannot delete " + Quoted(path_), ec);
	return {};
}

void CowFile::release()
{
	file_.reset();
	image_.reset();
	if (original_) --original_->basedOnThis_;
	original_.reset();
}

/* ── After a crash ────────────────────────────────────── */

/* Nothing if another program was faster */
CowResult<std::unique_ptr<CowFile>> CowFile::lockLeftover(const fs::path &path)
{
	auto file = HostFile::open(path, HostFile::Access::ReadWrite, HostFile::Lock::Exclusive);
	if (!file && file.error() == std::errc::no_such_file_or_directory) return nullptr;
	if (!file) return FailToOpen("The file of disk changes", path, file.error(), Kind::Failed);
	if (!file->isLocked())
		return Fail(Kind::Failed, "Cannot know if another program uses the file of disk changes " +
									  Quoted(path) + ", because its disk has no locks");
	auto header = CowHeader::readFrom(*file);
	if (!header) return std::unexpected(ErrorFor(header.error(), path));

	std::unique_ptr<CowFile> cow(new CowFile(std::move(*file)));
	cow->header_ = std::move(*header);
	return cow;
}

/* True if there were changes to flush */
CowResult<bool> CowFile::flushLeftover(const fs::path &path, const fs::path &image,
									   const BeforeFlush &beforeFlush)
{
	auto locked = lockLeftover(path);
	if (!locked) return std::unexpected(locked.error());
	CowFile *cow = locked->get();
	if (cow == nullptr) return false;
	if (auto loaded = cow->loadTable(); !loaded) return std::unexpected(loaded.error());
	/* Without changes, it doesn't matter what became of the image */
	const bool hasChanges = cow->usedPlaces_ != 0 && cow->header_.state != State::Done;
	CowResult<void> result;
	if (hasChanges) result = cow->attachImage(image, false);
	if (result) result = hasChanges ? cow->flush(beforeFlush) : cow->finish();
	if (!result) return std::unexpected(result.error());
	return hasChanges;
}

/* The error if there are changes, but for another file than this image.  Without a lock,
   as several emulators that start together may all look at the same leftover. */
std::optional<CowError> CowFile::findOtherFile(const fs::path &path, const fs::path &image)
{
	auto file = HostFile::open(path, HostFile::Access::ReadOnly, HostFile::Lock::None);
	auto opened = HostFile::open(image, HostFile::Access::ReadOnly, HostFile::Lock::None);
	if (!file || !opened) return std::nullopt;
	auto header = CowHeader::readFrom(*file);
	if (!header) return std::nullopt;

	CowFile cow(std::move(*file));
	cow.header_ = std::move(*header);
	cow.image_ = std::move(*opened);
	if (!cow.loadTable() || cow.usedPlaces_ == 0 || cow.isSameFile()) return std::nullopt;
	return cow.refuseOtherFile().error();
}

/* Changes whose image is missing: false if there are none, or if the emulator that
   made them still runs.  A file without changes is deleted. */
bool CowFile::isWorthKeeping(const fs::path &path)
{
	auto locked = lockLeftover(path);
	if (!locked) return locked.error().kind != Kind::InUse;
	CowFile *cow = locked->get();
	if (cow == nullptr) return false;
	if (!cow->loadTable() || cow->usedPlaces_ != 0) return true;
	(void)cow->finish();
	return false;
}

CowResult<void> CowFile::discardLeftover(const fs::path &image, const fs::path &leftover)
{
	const fs::path fullPath = FullPath(image);
	auto locked = lockLeftover(leftover);
	if (!locked) return std::unexpected(locked.error());
	CowFile *cow = locked->get();
	if (cow == nullptr) return {};

	/* Only to see which file it is */
	auto file = HostFile::open(fullPath, HostFile::Access::ReadOnly, HostFile::Lock::None);
	if (!file) return FailToOpen("The disk image", fullPath, file.error(), Kind::OriginalMissing);
	cow->image_ = std::move(*file);
	const Owner owner = OwnerOf(leftover, cow->header_, fullPath);
	if (owner == Owner::OtherImage || (owner == Owner::ThisImage && cow->checkImage()))
		return Fail(Kind::NotAllowed,
					"The changes in " + Quoted(leftover) + " can still be used, so they are kept");
	/* Even if half flushed: the image that needs them is not this one, or not any more */
	return cow->finish();
}

bool CowFile::areLeftFor(const fs::path &machine, const fs::path &folder)
{
	const auto files = ListCowFiles(folder);
	if (!files) return false;
	const fs::path inside = FullPath(machine);
	return std::ranges::any_of(
		*files,
		[&](const FoundFile &found)
		{
			if (!found.header || IsDisposable(found.header)) return false;
			const fs::path image = PathFromUtf8(found.header->originalPath);
			return std::ranges::mismatch(inside, image).in1 == inside.end();
		});
}

CowResult<CowFile::Recovery> CowFile::recover(const fs::path &image, const fs::path &folder,
											  IfOtherFile ifOtherFile,
											  const BeforeFlush &beforeFlush)
{
	const fs::path fullPath = FullPath(image);
	const auto files = ListCowFiles(folder);
	if (!files) return std::unexpected(files.error());

	Recovery recovery;
	for (const FoundFile &found : *files)
	{
		if (IsDisposable(found.header))
		{
			recovery.deleted += DeleteIfDisposable(found.path) ? 1 : 0;
			continue;
		}
		if (!found.header)
		{
			recovery.leftAlone.push_back(ErrorFor(found.header.error(), found.path));
			continue;
		}
		const Owner owner = OwnerOf(found.path, *found.header, fullPath);
		if (owner == Owner::ThisImage)
		{
			if (ifOtherFile == IfOtherFile::LeaveAlone)
			{
				auto other = findOtherFile(found.path, fullPath);
				if (other && other->kind == Kind::OtherFile)
				{
					recovery.leftAlone.push_back(std::move(*other));
					continue;
				}
			}
			const auto flushed = flushLeftover(found.path, fullPath, beforeFlush);
			if (!flushed) return std::unexpected(flushed.error());
			++(*flushed ? recovery.flushed : recovery.deleted);
		}
		else if (owner == Owner::MissingImage && isWorthKeeping(found.path))
			recovery.leftAlone.push_back(ErrorForMissingImage(found));
	}
	return recovery;
}

} // namespace storage
