// The state of the SCSI chip can be copied in the middle of a transfer, and put
// back later: see section 3 of docs/features/SNAPSHOTS.md.
#include <doctest/doctest.h>

#include "devices/ncr5380.h"
#include "scsi_host.h"

#include <cstring>
#include <span>
#include <vector>

namespace
{
constexpr size_t kBlock = 512;
constexpr size_t kBlocks = 3;
constexpr size_t kBytes = kBlock * kBlocks;

// A tiny disk: READ(6) and WRITE(6), one block per step.  All its state is in one
// struct, as for a real device, and here the blocks of the disk too.
class TinyDisk : public scsi::ScsiTarget
{
public:
	struct State
	{
		uint8_t buffer[kBlock] = {};
		uint8_t disk[kBlocks][kBlock] = {};
		uint8_t block = 0, left = 0;
	};
	State state;

	scsi::Step command(uint8_t, std::span<const uint8_t> cdb) override
	{
		state.block = cdb[3];
		state.left = cdb[4];
		if (cdb[0] == 0x08) return read();
		return {scsi::Step::DataOut, kBlock};
	}
	scsi::Step dataInDone() override { return read(); }
	scsi::Step dataOutDone() override
	{
		std::memcpy(state.disk[state.block++], state.buffer, kBlock);
		if (--state.left == 0) return {};
		return {scsi::Step::DataOut, kBlock};
	}
	std::span<uint8_t> buffer() override { return state.buffer; }
	void busReset() override {}

private:
	scsi::Step read()
	{
		if (state.left == 0) return {};
		state.left--;
		std::memcpy(state.buffer, state.disk[state.block++], kBlock);
		return {scsi::Step::DataIn, kBlock};
	}
};

struct Mac
{
	TinyDisk disk;
	Ncr5380 chip;
	Host host{chip};
	bool dma;

	explicit Mac(bool useDma) : dma(useDma) { chip.attach(0, &disk); }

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
	std::vector<uint8_t> diskBytes() const
	{
		const uint8_t *first = disk.state.disk[0];
		return {first, first + kBytes};
	}
};

struct Saved
{
	Ncr5380State chip;
	TinyDisk::State disk;

	explicit Saved(Mac &mac) : chip(mac.chip.state()), disk(mac.disk.state) {}
	void putBack(Mac &mac) const
	{
		mac.chip.state() = chip;
		mac.disk.state = disk;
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

void fillDisk(Mac &mac, uint8_t seed)
{
	const auto bytes = pattern(seed);
	std::memcpy(mac.disk.state.disk, bytes.data(), kBytes);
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
			fillDisk(mac, 1);
			mac.start(0x08);
			mac.receive(cut);
			const Saved saved(mac);
			const std::vector<uint8_t> rest(expected.begin() + cut, expected.end());

			// go on to the end, then use the disk for something else
			CHECK(mac.receive(kBytes - cut) == rest);
			mac.finish();
			fillDisk(mac, 99);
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
			CHECK(mac.diskBytes() == bytes);
			mac.start(0x0A);
			mac.send(pattern(99));
			mac.finish();
			CHECK(mac.diskBytes() == pattern(99));

			saved.putBack(mac);
			CHECK(mac.diskBytes() != bytes);
			mac.send(rest);
			mac.finish();
			CHECK(mac.diskBytes() == bytes);

			Mac other(dma);
			saved.putBack(other);
			other.send(rest);
			other.finish();
			CHECK(other.diskBytes() == bytes);
		}
}

TEST_CASE("ncr5380 state: copied while a command or a handshake is half done")
{
	Mac mac(false);
	fillDisk(mac, 1);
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
