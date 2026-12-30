// The commands of the DaynaPORT, and what it does with the frames of the network.
#include <doctest/doctest.h>

#include "devices/ncr5380.h"
#include "devices/scsi_daynaport.h"
#include "scsi_host.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

using scsi::Status;
using scsi::Step;
using Bytes = std::vector<uint8_t>;
using Frames = std::vector<Bytes>;

namespace
{
constexpr EthernetAddress kAll = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr EthernetAddress kAppleTalk = {0x09, 0x00, 0x07, 0xFF, 0xFF, 0xFF};

struct Outside : NetworkAdapter
{
	EthernetAddress address() const override { return own; }
	void onFrame(std::span<const uint8_t> frame) override
	{
		got.emplace_back(frame.begin(), frame.end());
	}

	EthernetAddress own;
	Frames got;
};

void Put(Bytes &to, const auto &bytes)
{
	to.insert(to.end(), std::begin(bytes), std::end(bytes));
}

struct Card
{
	Card() { outside.own = network.plug(outside); }

	struct Result
	{
		Status status;
		Bytes data;
	};
	// A whole command, with what the Mac sends in all its steps
	Result run(const Bytes &cdb, const Bytes &sent = {})
	{
		Bytes data;
		size_t at = 0;
		Step step = card.command(0, cdb);
		while (step.kind != Step::StatusPhase)
		{
			const auto part = card.buffer().first(step.size);
			if (step.kind == Step::DataIn)
			{
				Put(data, part);
				step = card.dataInDone();
				continue;
			}
			REQUIRE(at + part.size() <= sent.size());
			std::copy_n(sent.begin() + static_cast<long>(at), part.size(), part.begin());
			at += part.size();
			step = card.dataOutDone();
		}
		CHECK(at == sent.size());
		return {step.status, data};
	}
	Bytes read(const Bytes &cdb)
	{
		const auto [status, data] = run(cdb);
		CHECK(status == Status::Good);
		return data;
	}
	void write(const Bytes &cdb, const Bytes &sent)
	{
		CHECK(run(cdb, sent).status == Status::Good);
	}
	void checkFails(const Bytes &cdb, int key, const Bytes &sent = {})
	{
		CHECK(run(cdb, sent).status == Status::CheckCondition);
		CHECK(int{read(kSense)[2]} == key);
		CHECK(int{read(kSense)[2]} == 0); // only once
	}

	void enable() { CHECK(run({0x0E, 0, 0, 0, 0, 0x80}).status == Status::Good); }
	Bytes readFrame() { return read({0x08, 0, 0, 0x05, 0xF4, 0xC0}); }
	void arrive(const Bytes &frame) { network.send(outside, frame); }
	void waitForFrame() { time += DaynaPort::kDelay; }

	// A frame full of the same byte
	Bytes frame(const EthernetAddress &to, const EthernetAddress &from, size_t size, uint8_t fill)
	{
		Bytes bytes;
		Put(bytes, to);
		Put(bytes, from);
		bytes.resize(size, fill);
		return bytes;
	}
	Bytes frameIn(size_t size, uint8_t fill)
	{
		return frame(card.address(), outside.own, size, fill);
	}
	Bytes frameOut(size_t size, uint8_t fill)
	{
		return frame(outside.own, card.address(), size, fill);
	}

	static inline const Bytes kSense = {0x03, 0, 0, 0, 9, 0};
	static inline const Bytes kNothing = Bytes(6, 0);

	Network network;
	Outside outside;
	uint64_t time = 1'000'000;
	DaynaPort card{4, network, [this] { return time; }};
};
} // namespace

TEST_CASE("daynaport: what it says about itself")
{
	Card c;
	const Bytes inquiry = c.read({0x12, 0, 0, 0, 0xFF, 0});
	REQUIRE(inquiry.size() == 37);
	CHECK(int{inquiry[0]} == 3);
	CHECK(std::string(inquiry.begin() + 8, inquiry.begin() + 32) == "Dayna   SCSI/Link       ");
	CHECK(c.read({0x12, 0, 0, 0, 5, 0}).size() == 5);
	CHECK(c.read({0x12, 0, 0, 0, 0, 0}).empty());
	CHECK(c.read(Card::kSense).size() == 9);
	CHECK(c.read({0x03, 0, 0, 0, 0, 0}).size() == 9);
	for (const uint8_t opcode : {0x00, 0x1A, 0x80})
		CHECK(c.run({opcode, 0, 0, 0, 0, 0}).status == Status::Good);
	CHECK(c.card.cdbLength(0x80) == 6);
	c.checkFails({0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 5);
	CHECK(c.card.command(1, Bytes{0x00, 0, 0, 0, 0, 0}).status == Status::CheckCondition);

	Bytes address = c.read({0x09, 0, 0, 0, 6, 0});
	CHECK(address.size() == 18);
	address.resize(6);
	CHECK(std::ranges::equal(address, c.card.address()));
}

TEST_CASE("daynaport: a frame for the Mac")
{
	Card c;
	c.enable();
	CHECK(c.readFrame() == Card::kNothing);

	// A short one is filled with zeros, and followed by its checksum, with the low byte first
	c.arrive({0x52, 0x55, 0x0A, 0x00, 0x02, 0x0F, 1, 2, 3, 4, 5, 6, 0x88, 0xB5, 'h', 'i'});
	c.waitForFrame();
	const Bytes got = c.readFrame();
	REQUIRE(got.size() == 6 + 64);
	CHECK(Bytes(got.begin(), got.begin() + 6) == Bytes{0, 64, 0, 0, 0, 0});
	CHECK(int{got[6 + 15]} == 'i');
	CHECK(std::all_of(got.begin() + 6 + 16, got.begin() + 6 + 60, [](int b) { return b == 0; }));
	uint32_t sum = ~0U; // with its checksum, any frame gives this number
	for (size_t i = 6; i < got.size(); ++i)
	{
		sum ^= got[i];
		for (int bit = 0; bit < 8; ++bit)
			sum = (sum >> 1) ^ ((sum & 1) != 0 ? 0xEDB88320 : 0);
	}
	CHECK(sum == 0xDEBB20E3);

	// The longest one
	c.arrive(c.frameIn(1514, 7));
	c.waitForFrame();
	const Bytes longest = c.readFrame();
	REQUIRE(longest.size() == 1524);
	CHECK(longest[0] * 256 + longest[1] == 1518);
	CHECK(std::ranges::equal(std::span(longest).subspan(6, 1514), c.frameIn(1514, 7)));
	CHECK(c.readFrame() == Card::kNothing);
}

TEST_CASE("daynaport: a frame waits, and the Mac knows if another one is ready")
{
	Card c;
	c.enable();
	c.arrive(c.frameIn(60, 1));
	c.time += DaynaPort::kDelay - 1;
	c.arrive(c.frameIn(60, 2));
	CHECK(c.readFrame() == Card::kNothing);
	c.time += 1;
	Bytes got = c.readFrame();
	REQUIRE(got.size() == 70);
	CHECK(int{got[5]} == 0); // the other one isn't ready
	CHECK(int{got[69 - 4]} == 1);
	c.arrive(c.frameIn(60, 3));
	c.waitForFrame();
	got = c.readFrame();
	CHECK(int{got[5]} == 0x10);
	CHECK(int{got[69 - 4]} == 2);
	CHECK(int{c.readFrame()[5]} == 0);
}

TEST_CASE("daynaport: frames that are lost")
{
	Card c;
	const auto lost = [&c] { return int{c.read({0x09, 0, 0, 0, 18, 0})[17]}; };
	c.arrive(c.frameIn(60, 1)); // not enabled yet
	c.enable();
	c.waitForFrame();
	CHECK(c.readFrame() == Card::kNothing);
	CHECK(lost() == 0);

	for (uint8_t i = 0; i < 40; ++i)
		c.arrive(c.frameIn(60, i));
	CHECK(lost() == 8);
	c.waitForFrame();
	for (int i = 0; i < 32; ++i)
		CHECK(int{c.readFrame()[65]} == i);
	CHECK(c.readFrame() == Card::kNothing);

	c.arrive(c.frameIn(200, 1));
	c.arrive(c.frameIn(60, 2));
	c.waitForFrame();
	CHECK(c.read({0x08, 0, 0, 0, 100, 0}) == Card::kNothing); // too small for it
	CHECK(lost() == 9);
	CHECK(int{c.readFrame()[65]} == 2);
	c.checkFails({0x08, 0, 0, 0, 1, 0}, 5); // "is it a disk?"
}

TEST_CASE("daynaport: a restart, a reset of the bus, or turning the card off, drops the frames that wait")
{
	Card c;
	c.enable();
	c.write({0x0C, 0, 0, 0, 6, 0x40}, {2, 0, 0, 0, 0, 1});
	CHECK(c.card.address() == EthernetAddress{2, 0, 0, 0, 0, 1});
	c.arrive(c.frameIn(60, 1));
	SUBCASE("reset of the bus")
	{
		c.card.busReset();
		CHECK(c.card.address() == EthernetAddress{2, 0, 0, 0, 0, 1});
		c.write({0x0A, 0, 0, 0, 60, 0}, c.frameOut(60, 1)); // still on
	}
	SUBCASE("restart")
	{
		c.card.powerOn();
		CHECK(c.card.address() == EthernetAddress{0x52, 0x55, 0x0A, 0x00, 0x02, 0x0F});
		c.checkFails({0x0A, 0, 0, 0, 60, 0}, 2); // off
	}
	SUBCASE("off")
	{
		CHECK(c.run({0x0E, 0, 0, 0, 0, 0}).status == Status::Good);
	}
	c.waitForFrame();
	CHECK(c.readFrame() == Card::kNothing);
	c.enable();
	CHECK(c.readFrame() == Card::kNothing);
}

TEST_CASE("daynaport: frames from the Mac")
{
	Card c;
	c.checkFails({0x0A, 0, 0, 0, 60, 0}, 2);
	c.enable();
	c.write({0x0A, 0, 0, 0, 60, 0}, c.frameOut(60, 1));
	c.write({0x0A, 0, 0, 0x05, 0xEA, 0}, c.frameOut(1514, 2));
	CHECK(c.outside.got == Frames{c.frameOut(60, 1), c.frameOut(1514, 2)});
	c.checkFails({0x0A, 0, 0, 0, 13, 0}, 5);
	c.checkFails({0x0A, 0, 0, 0x05, 0xEB, 0}, 5);

	// Several in one command, each after its size, until a size of 0
	c.outside.got.clear();
	Bytes sent = {0, 60, 0, 0};
	Put(sent, c.frameOut(60, 3));
	Put(sent, Bytes{0, 100, 0, 0});
	Put(sent, c.frameOut(100, 4));
	Put(sent, Bytes{0, 0, 0, 0});
	c.write({0x0A, 0, 0, 0, 168, 0x80}, sent);
	CHECK(c.outside.got == Frames{c.frameOut(60, 3), c.frameOut(100, 4)});
	c.checkFails({0x0A, 0, 0, 0, 168, 0x80}, 5, {0x05, 0xEB, 0, 0});
}

TEST_CASE("daynaport: the groups that the Mac listens to")
{
	Card c;
	c.enable();
	const auto hears = [&c](const EthernetAddress &to)
	{
		c.arrive(c.frame(to, c.outside.own, 60, 1));
		c.waitForFrame();
		return c.readFrame() != Card::kNothing;
	};
	CHECK(hears(kAll));
	CHECK_FALSE(hears(kAppleTalk));
	Bytes groups = {1, 2, 3, 4, 5, 6};
	Put(groups, kAppleTalk);
	c.write({0x0D, 0, 0, 0, 12, 0}, groups);
	CHECK(hears(kAppleTalk));
	CHECK(hears({1, 2, 3, 4, 5, 6}));
	CHECK_FALSE(hears({1, 2, 3, 4, 5, 7}));
	CHECK(hears(kAll));
	c.write({0x0D, 0, 0, 0, 6, 0}, {1, 2, 3, 4, 5, 7}); // the list takes the place of the last
	CHECK_FALSE(hears(kAppleTalk));
	c.write({0x0D, 0, 0, 0x01, 0x80, 0}, Bytes(64 * 6, 1));
	c.checkFails({0x0D, 0, 0, 0x01, 0x86, 0}, 5);
	c.checkFails({0x0D, 0, 0, 0, 7, 0}, 5);
}

TEST_CASE("daynaport: two cards")
{
	Card c;
	DaynaPort other(3, c.network, [&c] { return c.time; });
	CHECK(other.address() != c.card.address());
	CHECK(other.command(0, Bytes{0x0E, 0, 0, 0, 0, 0x80}).status == Status::Good);
	c.enable();
	c.write({0x0A, 0, 0, 0, 60, 0}, c.frame(other.address(), c.card.address(), 60, 5));
	c.waitForFrame();
	CHECK(c.readFrame() == Card::kNothing);
	CHECK(other.command(0, Bytes{0x08, 0, 0, 5, 0xF4, 0}).size == 70);
	CHECK(c.outside.got.empty());
}

TEST_CASE("daynaport: saved in the middle of a transfer, on the bus")
{
	Card c;
	Ncr5380 chip;
	chip.attach(4, &c.card);
	Host host{chip};
	c.enable();

	SUBCASE("READ")
	{
		c.arrive(c.frameIn(300, 9));
		c.waitForFrame();
		REQUIRE(host.select(4, false));
		host.sendCdb({0x08, 0, 0, 0x05, 0xF4, 0xC0});
		for (int i = 0; i < 100; ++i)
			host.recvByte();
		const auto savedChip = chip.state();
		const DaynaPortState savedCard = c.card.state();
		const auto rest = [&]
		{
			Bytes bytes;
			while (host.phase() == P_DATAIN)
				bytes.push_back(host.recvByte());
			host.finish();
			return bytes;
		};
		const Bytes first = rest();
		CHECK(first.size() == 6 + 300 + 4 - 100);
		c.arrive(c.frameIn(60, 1));
		c.waitForFrame();
		c.readFrame(); // the buffer has something else
		chip.state() = savedChip;
		c.card.state() = savedCard;
		CHECK(rest() == first);
	}
	SUBCASE("WRITE")
	{
		const Bytes frame = c.frameOut(100, 8);
		REQUIRE(host.select(4, false));
		host.sendCdb({0x0A, 0, 0, 0, 108, 0x80});
		for (const int b : {0, 100, 0, 0})
			host.sendByte(static_cast<uint8_t>(b));
		for (size_t i = 0; i < 50; ++i)
			host.sendByte(frame[i]);
		const auto savedChip = chip.state();
		const DaynaPortState savedCard = c.card.state();
		const auto rest = [&]
		{
			for (size_t i = 50; i < frame.size(); ++i)
				host.sendByte(frame[i]);
			for (int i = 0; i < 4; ++i)
				host.sendByte(0);
			host.finish();
		};
		rest();
		c.read({0x12, 0, 0, 0, 37, 0});
		chip.state() = savedChip;
		c.card.state() = savedCard;
		rest();
		CHECK(c.outside.got == Frames{frame, frame});
	}
}
