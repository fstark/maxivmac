/*
	test_network.cpp — the network that all the adapters of the Mac are plugged into, SLIP on it,
	and libslirp behind it if this build has it
*/

#include "devices/network.h"
#include "devices/serial_slirp.h"
#include "doctest/doctest.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#if HAVE_SLIRP
#include "devices/slirp_net.h"
#include <arpa/inet.h>
#include <chrono>
#include <sys/socket.h>
#include <unistd.h>
#endif

using Bytes = std::vector<uint8_t>;
using Frames = std::vector<Bytes>;
using InternetAddress = std::array<uint8_t, 4>;

static constexpr EthernetAddress kAll = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static constexpr EthernetAddress kGatewayMAC = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};
static constexpr InternetAddress kGatewayIP = {10, 0, 2, 2};

namespace
{
struct TestAdapter : NetworkAdapter
{
	explicit TestAdapter(Network &network) : own(network.plug(*this)) {}
	EthernetAddress address() const override { return own; }
	void onFrame(std::span<const uint8_t> frame) override
	{
		got.emplace_back(frame.begin(), frame.end());
	}

	EthernetAddress own;
	Frames got;
};

struct TestGateway : Gateway
{
	EthernetAddress address() const override { return kGatewayMAC; }
	void onFrame(std::span<const uint8_t> frame) override
	{
		got.emplace_back(frame.begin(), frame.end());
	}
	void poll() override { ++polls; }
	bool openPort(const PortForward &) override { return true; }

	Frames got;
	int polls = 0;
};

struct Rig
{
	Rig() { network.setGateway(std::unique_ptr<Gateway>(gateway)); }

	Network network;
	TestGateway *gateway = new TestGateway;
};
} // namespace

static void Put(Bytes &to, const auto &bytes)
{
	to.insert(to.end(), std::begin(bytes), std::end(bytes));
}

static Bytes Frame(const EthernetAddress &to, const EthernetAddress &from, uint16_t type,
				   std::string_view text)
{
	Bytes frame;
	Put(frame, to);
	Put(frame, from);
	Put(frame, std::array{static_cast<uint8_t>(type >> 8), static_cast<uint8_t>(type)});
	Put(frame, text);
	return frame;
}

/* "Who has this internet address?" */
static Bytes ArpRequest(const EthernetAddress &from, const InternetAddress &fromIP,
						const InternetAddress &wanted)
{
	Bytes frame = Frame(kAll, from, 0x0806, "");
	Put(frame, std::array<uint8_t, 8>{0, 1, 8, 0, 6, 4, 0, 1});
	Put(frame, from);
	Put(frame, fromIP);
	Put(frame, EthernetAddress{});
	Put(frame, wanted);
	return frame;
}

/* ── The switch ───────────────────────────────────────── */

TEST_CASE("network: every adapter has its own hardware address, the first the usual one")
{
	Rig rig;
	const TestAdapter a(rig.network), b(rig.network);
	CHECK(a.own == EthernetAddress{0x52, 0x55, 0x0A, 0x00, 0x02, 0x0F});
	CHECK(b.own == EthernetAddress{0x52, 0x55, 0x0A, 0x00, 0x02, 0x10});
}

TEST_CASE("network: a frame goes only to the adapter it is for")
{
	Rig rig;
	TestAdapter a(rig.network), b(rig.network), c(rig.network);
	const Bytes frame = Frame(b.own, a.own, 0x809B, "not internet traffic");
	rig.network.send(a, frame);
	CHECK(b.got == Frames{frame});
	CHECK(a.got.empty());
	CHECK(c.got.empty());
	CHECK(rig.gateway->got.empty());
}

TEST_CASE("network: a broadcast goes to all but the sender, and so does a multicast")
{
	for (const EthernetAddress &group : {kAll, EthernetAddress{0x09, 0, 0x07, 0xFF, 0xFF, 0xFF}})
	{
		Rig rig;
		TestAdapter a(rig.network), b(rig.network), c(rig.network);
		const Frames frames{Frame(group, a.own, 0x0806, "who?")};
		rig.network.send(a, frames[0]);
		CHECK(a.got.empty());
		CHECK(b.got == frames);
		CHECK(c.got == frames);
		CHECK(rig.gateway->got == frames);
	}
}

TEST_CASE("network: the gateway gets what is for no adapter, and nothing comes back to it")
{
	Rig rig;
	TestAdapter a(rig.network), b(rig.network);
	const EthernetAddress nobody = {2, 0, 0, 0, 0, 1};
	const Frames frames{Frame(kGatewayMAC, a.own, 0x0800, "out"),
						Frame(nobody, a.own, 0x0800, "lost")};
	for (const Bytes &frame : frames)
		rig.network.send(a, frame);
	CHECK(rig.gateway->got == frames);

	rig.gateway->got.clear();
	rig.network.send(*rig.gateway, Frame(nobody, kGatewayMAC, 0x0800, "lost"));
	rig.network.send(*rig.gateway, Frame(b.own, kGatewayMAC, 0x0800, "in"));
	rig.network.send(*rig.gateway, Frame(kAll, kGatewayMAC, 0x0800, "all"));
	CHECK(rig.gateway->got.empty());
	CHECK(a.got.size() == 1);
	CHECK(b.got.size() == 2);
}

TEST_CASE("network: an adapter can change its address, and less than a header is no frame")
{
	Rig rig;
	TestAdapter a(rig.network), b(rig.network);
	const EthernetAddress old = b.own;
	b.own = {2, 0, 0, 0, 0, 1};
	rig.network.send(a, Frame(b.own, a.own, 0x0800, ""));
	rig.network.send(a, Frame(old, a.own, 0x0800, ""));
	rig.network.send(a, Bytes(13, 0xFF));
	CHECK(b.got.size() == 1);
}

TEST_CASE("network: works without a gateway, but opens no port")
{
	Network network;
	TestAdapter a(network), b(network);
	network.poll();
	network.send(a, Frame(kAll, a.own, 0x0800, ""));
	network.send(a, Frame(kGatewayMAC, a.own, 0x0800, ""));
	CHECK(b.got.size() == 1);
	CHECK_FALSE(network.openPort({}));
}

/* ── SLIP ─────────────────────────────────────────────── */

static void SendPacket(SlirpBackend &slip, const Bytes &packet)
{
	Bytes framed;
	slip::encode(packet.data(), packet.size(), framed);
	for (const uint8_t byte : framed)
		slip.txByte(byte);
}

static Bytes PacketFrom(const InternetAddress &ip)
{
	Bytes packet(20);
	packet[0] = 0x45;
	std::ranges::copy(ip, packet.begin() + 12);
	return packet;
}

/* Who answers for that address: nobody, or one hardware address */
static Bytes WhoHas(Rig &rig, const InternetAddress &ip)
{
	rig.gateway->got.clear();
	rig.network.send(*rig.gateway, ArpRequest(kGatewayMAC, kGatewayIP, ip));
	if (rig.gateway->got.empty()) return {};
	REQUIRE(rig.gateway->got.size() == 1);
	const Bytes &reply = rig.gateway->got[0];
	REQUIRE(reply.size() == 42);
	CHECK(std::equal(ip.begin(), ip.end(), reply.begin() + 28));
	return {reply.begin() + 22, reply.begin() + 28};
}

TEST_CASE("SLIP: a packet from the Mac goes to the gateway, and one for the Mac loses its header")
{
	Rig rig;
	SlirpBackend slip(rig.network);
	const Bytes packet = PacketFrom({10, 0, 2, 15});
	SendPacket(slip, packet);
	REQUIRE(rig.gateway->got.size() == 2); // after the Mac's address
	const Bytes &frame = rig.gateway->got[1];
	CHECK(std::equal(kGatewayMAC.begin(), kGatewayMAC.end(), frame.begin()));
	CHECK(Bytes(frame.begin() + 14, frame.end()) == packet);

	Bytes answer = Frame(slip.address(), kGatewayMAC, 0x0800, "");
	Put(answer, packet);
	rig.network.send(*rig.gateway, answer);
	Bytes expected, got;
	slip::encode(packet.data(), packet.size(), expected);
	slip.poll();
	CHECK_FALSE(slip.rxReady()); // too soon for MacTCP
	slip.poll();
	while (slip.rxReady())
		got.push_back(slip.rxByte());
	CHECK(got == expected);
}

TEST_CASE("SLIP: says where the Mac is, but not where the others are")
{
	Rig rig;
	TestAdapter other(rig.network);
	SlirpBackend slip(rig.network);
	const EthernetAddress address = slip.address();
	const Bytes mine(address.begin(), address.end());

	/* Before the Mac has sent anything: the address of the second adapter */
	CHECK(WhoHas(rig, {10, 0, 2, 16}) == mine);
	CHECK(WhoHas(rig, {10, 0, 2, 15}).empty());

	/* The Mac takes the address that the other adapter had: the gateway hears of it at once */
	rig.gateway->got.clear();
	SendPacket(slip, PacketFrom({10, 0, 2, 15}));
	REQUIRE(rig.gateway->got.size() == 2);
	CHECK(rig.gateway->got[0][13] == 0x06);
	CHECK(Bytes(rig.gateway->got[0].begin() + 22, rig.gateway->got[0].begin() + 28) == mine);
	CHECK(WhoHas(rig, {10, 0, 2, 15}) == mine);
	CHECK(WhoHas(rig, {10, 0, 2, 16}).empty());

	/* Only once */
	rig.gateway->got.clear();
	SendPacket(slip, PacketFrom({10, 0, 2, 15}));
	CHECK(rig.gateway->got.size() == 1);
}

/* ── libslirp ─────────────────────────────────────────── */

#if HAVE_SLIRP

static uint16_t Checksum(std::span<const uint8_t> bytes)
{
	uint32_t sum = 0;
	for (size_t i = 0; i < bytes.size(); i++)
		sum += i % 2 ? bytes[i] : bytes[i] << 8;
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	return static_cast<uint16_t>(~sum);
}

static void PutChecksum(Bytes &bytes, size_t at)
{
	const uint16_t sum = Checksum(bytes);
	bytes[at] = static_cast<uint8_t>(sum >> 8);
	bytes[at + 1] = static_cast<uint8_t>(sum);
}

static Bytes Ping(const EthernetAddress &from, const InternetAddress &fromIP)
{
	Bytes echo = {8, 0, 0, 0, 0, 1, 0, 1};
	PutChecksum(echo, 2);
	Bytes ip = {0x45, 0, 0, 28, 0, 0, 0, 0, 64, 1, 0, 0};
	Put(ip, fromIP);
	Put(ip, kGatewayIP);
	PutChecksum(ip, 10);
	Bytes frame = Frame(kGatewayMAC, from, 0x0800, "");
	Put(frame, ip);
	Put(frame, echo);
	return frame;
}

/* All its adapters depend on this: libslirp serves several addresses of its own network */
TEST_CASE("libslirp: answers each adapter at its own address, and finds one it doesn't know")
{
	Network network;
	auto gateway = SlirpNet::create(network);
	REQUIRE(gateway);
	network.setGateway(std::move(gateway));
	TestAdapter a(network), b(network);
	const InternetAddress ipA = {10, 0, 2, 15}, ipB = {10, 0, 2, 77};

	for (auto [adapter, ip] : {std::pair(&a, ipA), std::pair(&b, ipB)})
	{
		network.send(*adapter, ArpRequest(adapter->own, ip, kGatewayIP));
		network.send(*adapter, Ping(adapter->own, ip));
	}
	for (auto [adapter, ip] : {std::pair(&a, ipA), std::pair(&b, ipB)})
	{
		/* The other's question, the answer to its own, and the one to its ping */
		std::erase_if(adapter->got, [](const Bytes &f) { return f[0] == 0xFF; });
		REQUIRE(adapter->got.size() == 2);
		CHECK(adapter->got[0][21] == 2);
		CHECK(adapter->got[1][34] == 0);
		CHECK(std::equal(ip.begin(), ip.end(), adapter->got[1].begin() + 30));
	}

	/* A port that leads to an address nobody has used yet: libslirp asks who has it */
	const int probe = socket(AF_INET, SOCK_DGRAM, 0);
	sockaddr_in at{};
	at.sin_family = AF_INET;
	at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t size = sizeof(at);
	REQUIRE(bind(probe, reinterpret_cast<sockaddr *>(&at), size) == 0);
	REQUIRE(getsockname(probe, reinterpret_cast<sockaddr *>(&at), &size) == 0);
	PortForward forward;
	forward.udp = true;
	forward.hostPort = ntohs(at.sin_port);
	forward.guestAddr = "10.0.2.99";
	forward.guestPort = 7;
	close(probe);
	REQUIRE(network.openPort(forward));

	const int client = socket(AF_INET, SOCK_DGRAM, 0);
	REQUIRE(sendto(client, "x", 1, 0, reinterpret_cast<sockaddr *>(&at), size) == 1);
	a.got.clear();
	b.got.clear();
	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (b.got.empty() && std::chrono::steady_clock::now() < end)
		network.poll();
	close(client);
	REQUIRE(b.got.size() == 1);
	CHECK(b.got == a.got);
	CHECK(b.got[0][41] == 99);
}

#endif
