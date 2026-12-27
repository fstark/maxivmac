// The commands of the SCSI hard disk.  How it talks to the chip, and its state, are in
// test_ncr5380_state.cpp.
#include <doctest/doctest.h>

#include "devices/scsi_disk.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

using scsi::Status;
using scsi::Step;
using Bytes = std::vector<uint8_t>;

namespace
{
// Each block is full of its own number, until it is written
struct Disk
{
	uint32_t blockCount = 1000;
	uint32_t badBlock = UINT32_MAX;					   // the host can't read or write it
	std::vector<std::pair<uint32_t, uint8_t>> written; // block, and its first byte
	ScsiDisk disk;

	explicit Disk(uint32_t count = 1000)
		: blockCount(count), disk(0, {count,
									  [this](uint32_t block, std::span<uint8_t> data)
									  {
										  CHECK(block < blockCount);
										  CHECK(data.size() == kScsiBlockSize);
										  std::ranges::fill(data, static_cast<uint8_t>(block));
										  return block != badBlock;
									  },
									  [this](uint32_t block, std::span<const uint8_t> data)
									  {
										  CHECK(block < blockCount);
										  if (block == badBlock) return false;
										  written.emplace_back(block, data[0]);
										  return true;
									  }})
	{
	}

	struct Result
	{
		Status status;
		Bytes data;
	};
	// A whole command.  What the Mac sends is the number of the step.
	Result run(const Bytes &cdb, uint8_t lun = 0)
	{
		Bytes data;
		uint8_t sent = 0;
		Step step = disk.command(lun, cdb);
		while (step.kind != Step::StatusPhase)
		{
			const auto part = disk.buffer().first(step.size);
			if (step.kind == Step::DataIn)
			{
				data.insert(data.end(), part.begin(), part.end());
				step = disk.dataInDone();
			}
			else
			{
				std::ranges::fill(part, ++sent);
				step = disk.dataOutDone();
			}
		}
		return {step.status, data};
	}
	// The key and the code of REQUEST SENSE
	std::pair<int, int> sense()
	{
		const auto [status, data] = run({0x03, 0, 0, 0, 18, 0});
		CHECK(status == Status::Good);
		REQUIRE(data.size() == 18);
		return {data[2], data[12]};
	}
	void checkFails(const Bytes &cdb, int key, int code)
	{
		const auto [status, data] = run(cdb);
		CHECK(status == Status::CheckCondition);
		CHECK(sense() == std::pair(key, code));
		CHECK(sense() == std::pair(0, 0)); // told once
	}
};
} // namespace

TEST_CASE("SCSI disk: what it says about itself")
{
	Disk disk(204928); // $32080
	CHECK(disk.run({0x00, 0, 0, 0, 0, 0}).status == Status::Good);

	const auto inquiry = disk.run({0x12, 0, 0, 0, 255, 0}).data;
	REQUIRE(inquiry.size() == 36);
	CHECK(inquiry[0] == 0);
	CHECK(inquiry[4] == 31);
	CHECK(std::string(inquiry.begin() + 8, inquiry.begin() + 16) == "MAXIVMAC");
	CHECK(disk.run({0x12, 0, 0, 0, 5, 0}).data.size() == 5); // the Mac asks for less
	CHECK(disk.run({0x12, 0, 0, 0, 0, 0}).data.empty());

	CHECK(disk.run({0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}).data == Bytes{0, 3, 0x20, 0x7F, 0, 0, 2, 0});

	const Bytes mode{11, 0, 0, 8, 0, 3, 0x20, 0x80, 0, 0, 2, 0};
	CHECK(disk.run({0x1A, 0, 0x3F, 0, 255, 0}).data == mode);
	CHECK(disk.run({0x1A, 0, 0, 0, 4, 0}).data == Bytes(mode.begin(), mode.begin() + 4));
	CHECK(disk.run({0x1A, 8, 0x3F, 0, 255, 0}).data == Bytes{3, 0, 0, 0}); // without the size
}

TEST_CASE("SCSI disk: reads and writes")
{
	Disk disk;
	const auto [status, data] = disk.run({0x28, 0, 0, 0, 0, 7, 0, 0, 3, 0});
	CHECK(status == Status::Good);
	REQUIRE(data.size() == 3 * 512);
	CHECK(data[0] == 7);
	CHECK(data[512] == 8);
	CHECK(data.back() == 9);
	CHECK(disk.run({0x08, 0, 1, 2, 1, 0}).data == Bytes(512, 2)); // block $102

	CHECK(disk.run({0x2A, 0, 0, 0, 0, 5, 0, 0, 2, 0}).status == Status::Good);
	CHECK(disk.run({0x0A, 0, 0, 9, 1, 0}).status == Status::Good);
	CHECK(disk.written == std::vector<std::pair<uint32_t, uint8_t>>{{5, 1}, {6, 2}, {9, 1}});

	/* No blocks: 256 in the short commands, none in the long ones */
	CHECK(disk.run({0x08, 0, 0, 0, 0, 0}).data.size() == 256 * 512);
	CHECK(disk.run({0x28, 0, 0, 0, 0, 0, 0, 0, 0, 0}).data.empty());
}

TEST_CASE("SCSI disk: errors")
{
	Disk disk;
	disk.checkFails({0x04, 0, 0, 0, 0, 0}, 5, 0x20);  // not a command it has
	disk.checkFails({0x12, 1, 0, 0, 36, 0}, 5, 0x24); // nor a page
	disk.checkFails({0x1A, 0, 0x30, 0, 255, 0}, 5, 0x24);
	disk.checkFails({0x28, 0, 0, 0, 3, 0xE7, 0, 0, 2, 0}, 5, 0x21); // 999 is the last
	disk.checkFails({0x2A, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 2, 0}, 5, 0x21);
	CHECK(disk.run({0x28, 0, 0, 0, 3, 0xE7, 0, 0, 1, 0}).status == Status::Good);
	CHECK(disk.written.empty());

	/* There is one unit only */
	CHECK(disk.run({0x12, 0, 0, 0, 36, 0}, 1).data[0] == 0x7F);
	CHECK(disk.run({0x00, 0, 0, 0, 0, 0}, 1).status == Status::CheckCondition);
	CHECK(disk.sense() == std::pair(5, 0x25));

	/* The next command forgets the error */
	CHECK(disk.run({0x04, 0, 0, 0, 0, 0}).status == Status::CheckCondition);
	CHECK(disk.run({0x00, 0, 0, 0, 0, 0}).status == Status::Good);
	CHECK(disk.sense() == std::pair(0, 0));
}

TEST_CASE("SCSI disk: the Mac hears of an error of the host")
{
	Disk disk;
	disk.badBlock = 0x105;
	const Bytes read{0x28, 0, 0, 0, 1, 4, 0, 0, 3, 0}, write{0x2A, 0, 0, 0, 1, 4, 0, 0, 3, 0};
	CHECK(disk.run(read).data.size() == 512); // the block before it
	disk.checkFails(read, 3, 0x11);
	disk.checkFails(write, 3, 0x0C);

	/* And which block it was */
	CHECK(disk.run(write).status == Status::CheckCondition);
	const auto sense = disk.run({0x03, 0, 0, 0, 18, 0}).data;
	CHECK(sense[0] == 0xF0);
	CHECK(Bytes(sense.begin() + 3, sense.begin() + 7) == Bytes{0, 0, 1, 5});

	disk.badBlock = UINT32_MAX; // there is room again
	CHECK(disk.run(write).status == Status::Good);
}
