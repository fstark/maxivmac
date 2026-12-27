// The commands of the SCSI CD-ROM drive.  How a device talks to the chip is in
// test_ncr5380_state.cpp.
#include <doctest/doctest.h>

#include "devices/scsi_cdrom.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

using scsi::Status;
using scsi::Step;
using Bytes = std::vector<uint8_t>;

namespace
{
// Each 512 bytes are full of their number, from a first one
ScsiDisc MakeDisc(uint64_t size, uint8_t first = 0)
{
	return {size, [size, first](uint64_t offset, std::span<uint8_t> data)
			{
				REQUIRE(offset + data.size() <= size);
				for (size_t i = 0; i < data.size(); ++i)
					data[i] = static_cast<uint8_t>(first + (offset + i) / 512);
				return true;
			}};
}

struct Drive
{
	ScsiCdrom cd{3};

	struct Result
	{
		Status status;
		Bytes data;
	};
	// A whole command, with what the Mac sends
	Result run(const Bytes &cdb, const Bytes &parameters = {})
	{
		Bytes data;
		Step step = cd.command(0, cdb);
		while (step.kind != Step::StatusPhase)
		{
			const auto part = cd.buffer().first(step.size);
			if (step.kind == Step::DataIn)
			{
				data.insert(data.end(), part.begin(), part.end());
				step = cd.dataInDone();
			}
			else
			{
				REQUIRE(parameters.size() == part.size());
				std::ranges::copy(parameters, part.begin());
				step = cd.dataOutDone();
			}
		}
		return {step.status, data};
	}
	Bytes read(const Bytes &cdb)
	{
		const auto [status, data] = run(cdb);
		CHECK(status == Status::Good);
		return data;
	}
	void checkFails(const Bytes &cdb, int key, int code)
	{
		CHECK(run(cdb).status == Status::CheckCondition);
		const Bytes sense = read({0x03, 0, 0, 0, 18, 0});
		REQUIRE(sense.size() == 18);
		CHECK(int{sense[2]} == key);
		CHECK(int{sense[12]} == code);
	}
	// As the user does, and the Mac knows it
	void insert(ScsiDisc disc)
	{
		cd.insert(std::move(disc));
		checkFails(kReady, 6, 0x28);
	}
	static inline const Bytes kReady{0x00, 0, 0, 0, 0, 0};
	static inline const Bytes kEject{0x1B, 0, 0, 0, 2, 0};
	static inline const Bytes kReadOne{0x08, 0, 0, 1, 1, 0}; // block 1
};
} // namespace

TEST_CASE("SCSI CD: what it says about itself")
{
	Drive drive;
	const Bytes inquiry = drive.read({0x12, 0, 0, 0, 36, 0});
	REQUIRE(inquiry.size() == 36);
	CHECK(inquiry[0] == 5);
	CHECK(inquiry[1] == 0x80);
	CHECK(std::string(inquiry.begin() + 8, inquiry.end()) == "SONY    CD-ROM CDU-8003A1.9a");

	/* What Apple's driver checks first, without a disc too, with the size it asks for */
	const Bytes apple = drive.read({0x1A, 0, 0x30, 0, 0x24, 0});
	REQUIRE(apple.size() == 0x24);
	CHECK(std::string(apple.begin() + 14, apple.end()) == "APPLE COMPUTER, INC   ");
	drive.checkFails({0x1A, 0, 0x08, 0, 0x1C, 0}, 5, 0x24);		  // the cache: not on this drive
	drive.checkFails({0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0}, 5, 0x20); // WRITE(10)
}

TEST_CASE("SCSI CD: without a disc")
{
	Drive drive;
	for (const Bytes &cdb :
		 {Drive::kReady, Drive::kReadOne, Bytes{0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0},
		  Bytes{0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0}, Bytes{0x43, 2, 0, 0, 0, 0, 0, 0, 4, 0}})
		drive.checkFails(cdb, 2, 0x3A);
	CHECK(drive.run(Drive::kEject).status == Status::Good);
}

TEST_CASE("SCSI CD: reads, in blocks of 2048 bytes")
{
	Drive drive;
	drive.insert(MakeDisc(3 * 2048 + 700)); // the last block isn't whole
	CHECK(drive.read({0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}) == Bytes{0, 0, 0, 3, 0, 0, 8, 0});

	const Bytes one = drive.read(Drive::kReadOne);
	REQUIRE(one.size() == 2048);
	CHECK(one.front() == 4);
	CHECK(one.back() == 7);
	const Bytes end = drive.read({0x28, 0, 0, 0, 0, 2, 0, 0, 2, 0});
	REQUIRE(end.size() == 2 * 2048);
	CHECK(end[0] == 8);
	CHECK(end[2048 + 699] == 13);
	CHECK(
		std::ranges::all_of(end.begin() + 2048 + 700, end.end(), [](uint8_t b) { return b == 0; }));
	drive.checkFails({0x28, 0, 0, 0, 0, 3, 0, 0, 2, 0}, 5, 0x21); // past the end

	drive.cd.insert({4096, [](uint64_t, std::span<uint8_t>) { return false; }}); // a host error
	drive.checkFails(Drive::kReady, 6, 0x28);
	drive.checkFails(Drive::kReadOne, 3, 0x11);
}

TEST_CASE("SCSI CD: blocks of 512 bytes, if the Mac asks for them")
{
	Drive drive;
	drive.insert(MakeDisc(3 * 2048 + 700));
	const auto select = [&drive](uint8_t high)
	{ return drive.run({0x15, 0, 0, 0, 12, 0}, {0, 0, 0, 8, 0, 0, 0, 0, 0, 0, high, 0}).status; };
	CHECK(select(2) == Status::Good);
	CHECK(drive.read({0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}) == Bytes{0, 0, 0, 13, 0, 0, 2, 0});
	CHECK(drive.read(Drive::kReadOne) == Bytes(512, 1));
	CHECK(select(4) == Status::CheckCondition); // 1024
	CHECK(drive.read(Drive::kReadOne).size() == 512);
	CHECK(select(8) == Status::Good);
	CHECK(drive.read(Drive::kReadOne).size() == 2048);

	/* What Apple's driver sends says nothing about the blocks */
	CHECK(drive.run({0x15, 0, 0, 0, 8, 0}, {0, 0, 0, 0, 0x31, 2, 0xFF, 0}).status == Status::Good);
	CHECK(drive.read(Drive::kReadOne).size() == 2048);

	CHECK(select(2) == Status::Good);
	drive.cd.busReset();
	CHECK(drive.read(Drive::kReadOne).size() == 2048);
}

TEST_CASE("SCSI CD: the settings of an AppleCD 300")
{
	Drive drive;
	drive.insert(MakeDisc(4 * 2048));
	const Bytes all = drive.read({0x1A, 0, 0x3F, 0, 0xFF, 0});
	REQUIRE(all.size() == 88);
	CHECK(all[0] == 87);
	Bytes numbers;
	for (size_t i = 12; i < all.size(); i += 2 + all[i + 1])
		numbers.push_back(all[i]);
	CHECK(numbers == Bytes{0x01, 0x02, 0x0D, 0x0E, 0x30, 0x31});
	CHECK(Bytes(all.end() - 4, all.end()) == Bytes{0x31, 2, 0xFF, 0});
}

TEST_CASE("SCSI CD: the driver on a disc reads the settings, and changes the size of the blocks")
{
	Drive drive;
	drive.insert(MakeDisc(4 * 2048));
	Bytes settings = drive.read({0x1A, 0, 0x01, 0, 0x14, 0});
	CHECK(settings == Bytes{19, 0, 0, 8, 0, 0, 0, 4, 0, 0, 8, 0, 1, 6, 0, 0, 0, 0, 0, 0});
	settings[0] = 0;
	settings[10] = 2; // 512
	CHECK(drive.run({0x15, 0, 0, 0, 0x14, 0}, settings).status == Status::Good);
	CHECK(drive.read(Drive::kReadOne) == Bytes(512, 1));
}

TEST_CASE("SCSI CD: the table of contents, as Apple's driver asks for it")
{
	Drive drive;
	drive.insert(MakeDisc(uint64_t{20000} * 2048)); // ends at 4:28:50, with the first 2 s

	const Bytes tracks = drive.read({0x43, 2, 0, 0, 0, 0, 0, 0, 0x14, 0});
	CHECK(tracks == Bytes{0, 18, 1, 1, 0, 0x14, 1, 0, 0, 0, 2, 0, 0, 0x14, 0xAA, 0, 0, 4, 28, 50});
	CHECK(drive.read({0x43, 2, 0, 0, 0, 0, 0, 0, 4, 0}) == Bytes{0, 18, 1, 1});
	CHECK(drive.read({0x43, 2, 0, 0, 0, 0, 0xAA, 0, 12, 0}) ==
		  Bytes{0, 10, 1, 1, 0, 0x14, 0xAA, 0, 0, 4, 28, 50});
	CHECK(drive.read({0x43, 0, 0, 0, 0, 0, 0xAA, 0, 12, 0}) ==
		  Bytes{0, 10, 1, 1, 0, 0x14, 0xAA, 0, 0, 0, 0x4E, 0x20}); // the same, as a block
	CHECK(drive.read({0x43, 0, 0, 0, 0, 0, 0, 0, 12, 0x40}) ==
		  Bytes{0, 10, 1, 1, 0, 0x14, 1, 0, 0, 0, 0, 0}); // the only session

	const Bytes raw = drive.read({0x43, 2, 0, 0, 0, 0, 1, 0, 0x30, 0x80});
	REQUIRE(raw.size() == 0x30);
	CHECK(raw[1] == 0x2E);
	CHECK(Bytes(raw.begin() + 26, raw.begin() + 37) ==
		  Bytes{1, 0x14, 0, 0xA2, 0, 0, 0, 0, 0x04, 0x28, 0x50});
	CHECK(Bytes(raw.begin() + 37, raw.end()) == Bytes{1, 0x14, 0, 1, 0, 0, 0, 0, 0, 2, 0});

	drive.checkFails({0x43, 2, 0, 0, 0, 0, 2, 0, 12, 0}, 5, 0x24); // there is no track 2
	drive.insert(MakeDisc(uint64_t{1000000} * 2048));			   // more than a CD can hold
	CHECK(drive.read({0x43, 2, 0, 0, 0, 0, 0xAA, 0, 12, 0}).back() == 74);
}

TEST_CASE("SCSI CD: the Mac locks the disc, and ejects it")
{
	Drive drive;
	drive.insert(MakeDisc(8192));
	CHECK(!drive.cd.isLocked());
	CHECK(drive.run({0x1E, 0, 0, 0, 1, 0}).status == Status::Good);
	CHECK(drive.cd.isLocked());
	drive.checkFails(Drive::kEject, 5, 0x53);
	CHECK(drive.cd.hasDisc());
	CHECK(drive.run({0x1E, 0, 0, 0, 0, 0}).status == Status::Good);
	CHECK(drive.run({0x1B, 0, 0, 0, 0, 0}).status == Status::Good); // only stops the motor
	CHECK(drive.cd.hasDisc());
	CHECK(drive.run(Drive::kEject).status == Status::Good);
	CHECK(!drive.cd.hasDisc());

	/* A restart unlocks it */
	drive.insert(MakeDisc(8192));
	CHECK(drive.run({0x1E, 0, 0, 0, 1, 0}).status == Status::Good);
	drive.cd.busReset();
	CHECK(!drive.cd.isLocked());
	CHECK(drive.cd.hasDisc());
}

TEST_CASE("SCSI CD: the user changes the disc")
{
	Drive drive;
	drive.insert(MakeDisc(8192));
	drive.cd.insert(MakeDisc(8192, 100));
	CHECK(drive.run({0x12, 0, 0, 0, 36, 0}).status == Status::Good); // doesn't tell
	drive.checkFails(Drive::kReadOne, 6, 0x28);						 // tells, once
	CHECK(drive.read(Drive::kReadOne)[0] == 104);

	/* In the middle of a read, the Mac never gets blocks of both */
	const Bytes readTwo{0x08, 0, 0, 0, 2, 0};
	REQUIRE(drive.cd.command(0, readTwo).kind == Step::DataIn);
	drive.cd.insert(MakeDisc(8192));
	CHECK(drive.cd.dataInDone().status == Status::CheckCondition);
	drive.checkFails(Drive::kReady, 6, 0x28);
	REQUIRE(drive.cd.command(0, readTwo).kind == Step::DataIn);
	drive.cd.eject();
	CHECK(drive.cd.dataInDone().status == Status::CheckCondition);
	drive.checkFails(Drive::kReady, 2, 0x3A);
}

TEST_CASE("SCSI CD: its state, saved and put back in the middle of a read")
{
	Drive drive;
	drive.insert(MakeDisc(8192));
	const Bytes cdb{0x08, 0, 0, 0, 3, 0};
	const auto rest = [](ScsiCdrom &cd)
	{
		Bytes data;
		for (Step step{Step::DataIn, 2048, Status::Good}; step.kind == Step::DataIn;
			 step = cd.dataInDone())
			data.insert(data.end(), cd.buffer().begin(), cd.buffer().begin() + step.size);
		return data;
	};
	drive.cd.command(0, cdb);
	REQUIRE(drive.cd.dataInDone().kind == Step::DataIn);
	const ScsiBlockDeviceState saved = drive.cd.state();
	const Bytes expected = rest(drive.cd);
	CHECK(expected.size() == 2 * 2048);

	drive.cd.state() = saved;
	CHECK(rest(drive.cd) == expected);
	ScsiCdrom other(3); // the same disc, in a new drive
	other.insert(MakeDisc(8192));
	other.state() = saved;
	CHECK(rest(other) == expected);
}
