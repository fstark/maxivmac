/* The first 4 KB of a COW file: what it is, and what it is based on.
   See docs/features/COW.md, section 3. */
#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>

#include "storage/host_file.h"

namespace storage
{

enum class CowMode : uint32_t
{
	Flush = 1,
	Discard = 2
};

struct CowHeader
{
	static constexpr uint32_t kSize = 4096;

	enum class State : uint32_t
	{
		Open = 1,
		Flushing = 2, // the image may be half-written
		Done = 3	  // flushed or discarded: only the deletion is missing
	};
	enum class OriginalKind : uint32_t
	{
		Image = 1,
		CowFile = 2
	};
	enum class Problem
	{
		Unfinished, // the program died while creating it: it holds nothing
		NewerVersion,
		Damaged,
		Unreadable
	};
	using ID = std::array<uint8_t, 16>;
	using Checksum = std::array<uint8_t, 16>;

	ID id{};
	CowMode mode = CowMode::Flush;
	State state = State::Open;
	uint64_t diskSize = 0;
	OriginalKind originalKind = OriginalKind::Image;
	std::string originalPath; // UTF-8
	// For an image.  Its size is the disk's
	FileID originalFile;
	int64_t originalDate = 0; // nanoseconds since 1970
	std::optional<Checksum> originalChecksum;
	// For a COW file
	ID originalID{};

	static ID newID();

	std::error_code writeTo(HostFile &file) const;
	static std::expected<CowHeader, Problem> readFrom(const HostFile &file);

private:
	using Bytes = std::array<uint8_t, kSize>;
	Bytes encode() const;
	static CowHeader decode(const Bytes &bytes);
	bool isValid() const;
};

} // namespace storage
