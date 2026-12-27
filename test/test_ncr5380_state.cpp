// The state of the SCSI chip and of a disk can be copied in the middle of a transfer, and put
// back later: see section 3 of docs/features/SNAPSHOTS.md.
#include <doctest/doctest.h>

#include "devices/ncr5380.h"
#include "devices/scsi_disk.h"
#include "scsi_host.h"

#include <cstring>
#include <span>
#include <vector>

namespace
{
constexpr size_t kBlock = kScsiBlockSize;
constexpr size_t kBlocks = 3;
constexpr size_t kBytes = kBlock * kBlocks;

struct Mac
{
	std::vector<uint8_t> blocks = std::vector<uint8_t>(kBytes);
	ScsiDisk disk{0, medium()};
	Ncr5380 chip;
	Host host{chip};
	bool dma;

	explicit Mac(bool useDma) : dma(useDma) { chip.attach(0, &disk); }

	ScsiDiskMedium medium()
	{
		return {kBlocks,
				[this](uint32_t block, std::span<uint8_t> data)
				{
					std::memcpy(data.data(), &blocks[block * kBlock], kBlock);
					return true;
				},
				[this](uint32_t block, std::span<const uint8_t> data)
				{
					std::memcpy(&blocks[block * kBlock], data.data(), kBlock);
					return true;
				}};
	}
	void start(uint8_t opcode)
	{
		REQUIRE(host.select(0, false));
		host.sendCdb({opcode, 0, 0, 0, uint8_t(kBlocks), 0});
		if (!dma) return;
		chip.write(TCR, opcode == 0x08 ? P_DATAIN : P_DATAOUT, false);
		chip.write(MR, 0x02, false);
		chip.write(opcode == 0x08 ? IDMARX : DMATX, 0, false);
	}
	std::vector<uint8_t> receive(size_t count)
	{
		std::vector<uint8_t> bytes(count);
		for (auto &b : bytes)
			b = dma ? chip.read(CDR, true) : host.recvByte();
		return bytes;
	}
	void send(std::span<const uint8_t> bytes)
	{
		for (uint8_t b : bytes)
			dma ? chip.write(ODR, b, true) : host.sendByte(b);
	}
	void finish()
	{
		if (dma) chip.write(MR, 0, false);
		host.finish();
	}
};

struct Saved
{
	Ncr5380State chip;
	ScsiBlockDeviceState disk;
	std::vector<uint8_t> blocks;

	explicit Saved(Mac &mac) : chip(mac.chip.state()), disk(mac.disk.state()), blocks(mac.blocks) {}
	void putBack(Mac &mac) const
	{
		mac.chip.state() = chip;
		mac.disk.state() = disk;
		mac.blocks = blocks;
	}
};

// Bytes that differ from one block to the next
std::vector<uint8_t> pattern(uint8_t seed)
{
	std::vector<uint8_t> bytes(kBytes);
	for (size_t i = 0; i < kBytes; i++)
		bytes[i] = static_cast<uint8_t>(seed + i * 7 + i / kBlock);
	return bytes;
}

// First byte, inside a block, both sides of the end of a block, last byte
constexpr size_t kCuts[] = {0, 1, 200, kBlock - 1, kBlock, kBlock + 1, kBytes - 1};
} // namespace

TEST_CASE("ncr5380 state: a read goes on from the middle with the same bytes")
{
	const auto expected = pattern(1);
	for (const bool dma : {false, true})
		for (const size_t cut : kCuts)
		{
			CAPTURE(dma);
			CAPTURE(cut);
			Mac mac(dma);
			mac.blocks = pattern(1);
			mac.start(0x08);
			mac.receive(cut);
			const Saved saved(mac);
			const std::vector<uint8_t> rest(expected.begin() + cut, expected.end());

			// go on to the end, then use the disk for something else
			CHECK(mac.receive(kBytes - cut) == rest);
			mac.finish();
			mac.blocks = pattern(99);
			mac.start(0x08);
			mac.receive(kBytes);
			mac.finish();

			saved.putBack(mac);
			CHECK(mac.receive(kBytes - cut) == rest);
			mac.finish();

			// in another chip and another disk: nothing points to the first ones
			Mac other(dma);
			saved.putBack(other);
			CHECK(other.receive(kBytes - cut) == rest);
			other.finish();
		}
}

TEST_CASE("ncr5380 state: a write goes on from the middle with the same bytes")
{
	const auto bytes = pattern(1);
	for (const bool dma : {false, true})
		for (const size_t cut : kCuts)
		{
			CAPTURE(dma);
			CAPTURE(cut);
			const auto rest = std::span(bytes).subspan(cut);
			Mac mac(dma);
			mac.start(0x0A);
			mac.send(std::span(bytes).first(cut));
			const Saved saved(mac);

			// go on to the end, then write something else
			mac.send(rest);
			mac.finish();
			CHECK(mac.blocks == bytes);
			mac.start(0x0A);
			mac.send(pattern(99));
			mac.finish();
			CHECK(mac.blocks == pattern(99));

			saved.putBack(mac);
			CHECK(mac.blocks != bytes);
			mac.send(rest);
			mac.finish();
			CHECK(mac.blocks == bytes);

			Mac other(dma);
			saved.putBack(other);
			other.send(rest);
			other.finish();
			CHECK(other.blocks == bytes);
		}
}

TEST_CASE("ncr5380 state: copied while a command or a handshake is half done")
{
	Mac mac(false);
	mac.blocks = pattern(1);
	REQUIRE(mac.host.select(0, false));
	mac.host.sendCdb({0x08, 0, 0});
	const Saved inCommand(mac);
	mac.host.sendCdb({0, uint8_t(kBlocks), 0});
	mac.chip.write(ICR, I_ACK, false); // the first byte is taken, ACK still held
	const Saved inHandshake(mac);
	mac.chip.write(ICR, 0, false);
	mac.receive(kBytes - 1);
	mac.finish();

	const auto expected = pattern(1);
	inHandshake.putBack(mac);
	mac.chip.write(ICR, 0, false);
	CHECK(mac.receive(kBytes - 1) == std::vector<uint8_t>(expected.begin() + 1, expected.end()));
	mac.finish();

	inCommand.putBack(mac);
	mac.host.sendCdb({0, uint8_t(kBlocks), 0});
	CHECK(mac.receive(kBytes) == expected);
	mac.finish();
}

TEST_CASE("ncr5380 state: the parameters of MODE SELECT, copied in the middle")
{
	for (const bool isGood : {true, false})
	{
		/* The size of the blocks: 512, or 1024, which is refused */
		const std::vector<uint8_t> parameters{0, 0, 0, 8, 0, 0, 0, 0, 0, 0, uint8_t(isGood ? 2 : 4),
											  0};
		for (size_t cut = 0; cut < parameters.size(); cut++)
		{
			CAPTURE(cut);
			const auto all = std::span(parameters);
			Mac mac(false);
			mac.blocks = pattern(3);
			REQUIRE(mac.host.select(0, false));
			mac.host.sendCdb({0x15, 0, 0, 0, uint8_t(all.size()), 0});
			mac.send(all.first(cut));
			const Saved saved(mac);

			Mac other(false);
			saved.putBack(other);
			for (Mac *m : {&mac, &other})
			{
				m->send(all.subspan(cut));
				CHECK(m->host.phase() == P_STATUS);
				CHECK(m->host.recvByte() == (isGood ? 0 : 2));
				CHECK(m->host.recvByte() == 0);
				CHECK(m->blocks == pattern(3)); // it isn't a write
			}
		}
	}
}

TEST_CASE("ncr5380 state: a page of MODE SENSE, copied in the middle")
{
	constexpr size_t kSize = 0x22;
	Mac whole(false);
	REQUIRE(whole.host.select(0, false));
	whole.host.sendCdb({0x1A, 0, 0x30, 0, kSize, 0});
	const auto expected = whole.receive(kSize);
	for (size_t cut = 0; cut < kSize; cut++)
	{
		CAPTURE(cut);
		Mac mac(false);
		REQUIRE(mac.host.select(0, false));
		mac.host.sendCdb({0x1A, 0, 0x30, 0, kSize, 0});
		auto bytes = mac.receive(cut);
		const Saved saved(mac);
		Mac other(false);
		saved.putBack(other);
		const auto rest = other.receive(kSize - cut);
		bytes.insert(bytes.end(), rest.begin(), rest.end());
		CHECK(bytes == expected);
		other.finish();
	}
}
