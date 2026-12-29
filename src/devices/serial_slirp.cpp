/*
	serial_slirp.cpp — SLIP on a serial port, as an adapter on the Mac's network.
*/

#include "devices/serial_slirp.h"
#include <algorithm>
#include <cstdio>
#include <vector>

/* -----------------------------------------------------------------------
   LOG — NET subsystem (networking)
   ----------------------------------------------------------------------- */
#include "core/diag.h"
#define NET_LOG(fmt, ...) DIAG(NET, fmt "\n", ##__VA_ARGS__)

/* -----------------------------------------------------------------------
   SlirpBackend implementation
   ----------------------------------------------------------------------- */

/* Ethernet header size */
static constexpr size_t ETH_HLEN = 14;
static constexpr size_t ARP_PKT_LEN = 28; /* ARP payload for IPv4/Ethernet */
static constexpr uint16_t ETHERTYPE_IP = 0x0800;
static constexpr uint16_t ETHERTYPE_ARP = 0x0806;

/* The Mac sends everything to the gateway: with SLIP, it knows no other neighbour */
static constexpr EthernetAddress kGatewayMAC = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};

/* Read big-endian uint16 from buffer */
static uint16_t readU16BE(const uint8_t *p)
{
	return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

void SlirpBackend::txByte(uint8_t byte)
{
	if (decoder_.feed(byte))
	{
		auto pkt = decoder_.packet();
		if (pkt.empty()) return;

		/* Determine EtherType from IP version nibble */
		uint16_t etherType = ETHERTYPE_IP;
		uint8_t ipVer = (pkt[0] >> 4) & 0x0F;
		if (ipVer == 6) etherType = 0x86DD; /* IPv6 */

		if (ipVer == 4) learnAddress(pkt);

		/* Wrap raw IP in an Ethernet frame */
		std::vector<uint8_t> frame;
		frame.reserve(ETH_HLEN + pkt.size());
		frame.insert(frame.end(), kGatewayMAC.begin(), kGatewayMAC.end()); /* dst */
		frame.insert(frame.end(), address_.begin(), address_.end());	   /* src */
		frame.push_back(static_cast<uint8_t>(etherType >> 8));
		frame.push_back(static_cast<uint8_t>(etherType & 0xFF));
		frame.insert(frame.end(), pkt.begin(), pkt.end());

		SLP_LOG("tx packet: %zu IP bytes -> %zu eth frame", pkt.size(), frame.size());
		network_.send(*this, frame);
	}
}

/* What the Mac chose in MacTCP.  The gateway hears of it at once: another adapter of this Mac
   may have used that address before. */
void SlirpBackend::learnAddress(std::span<const uint8_t> packet)
{
	static constexpr size_t kSource = 12; /* in the IP header */
	InternetAddress ip;
	if (packet.size() < kSource + ip.size()) return;
	std::copy_n(packet.begin() + kSource, ip.size(), ip.begin());
	if (ip == ip_ || ip == InternetAddress{}) return;
	ip_ = ip;
	sendArpReply(kGatewayMAC, {10, 0, 2, 2});
}

/* Someone asks who has the address of the Mac: its answer is needed to send anything here.
   MacTCP doesn't know about it, so we answer. */
void SlirpBackend::handleArp(std::span<const uint8_t> frame)
{
	if (frame.size() < ETH_HLEN + ARP_PKT_LEN) return;

	const uint8_t *arp = frame.data() + ETH_HLEN;

	uint16_t htype = readU16BE(arp + 0); /* hardware type: 1 = Ethernet */
	uint16_t ptype = readU16BE(arp + 2); /* protocol type: 0x0800 = IPv4 */
	uint16_t oper = readU16BE(arp + 6);	 /* operation: 1 = request */

	if (htype != 1 || ptype != ETHERTYPE_IP || oper != 1)
	{
		NET_LOG("arp: ignoring htype=%u ptype=0x%04X oper=%u", htype, ptype, oper);
		return;
	}

	/* ARP request fields (after htype/ptype/hlen/plen/oper):
	   offset  8: sender MAC (6)
	   offset 14: sender IP  (4)
	   offset 18: target MAC (6) — zeroed in request
	   offset 24: target IP  (4) */
	EthernetAddress sender;
	InternetAddress senderIP, targetIP;
	std::copy_n(arp + 8, sender.size(), sender.begin());
	std::copy_n(arp + 14, senderIP.size(), senderIP.begin());
	std::copy_n(arp + 24, targetIP.size(), targetIP.begin());

	NET_LOG("arp: who-has %u.%u.%u.%u? tell %u.%u.%u.%u", targetIP[0], targetIP[1], targetIP[2],
			targetIP[3], senderIP[0], senderIP[1], senderIP[2], senderIP[3]);
	if (targetIP == internetAddress()) sendArpReply(sender, senderIP);
}

/* As long as the Mac is silent, count on the usual address: see Network::plug().  A
   connection to a forwarded port may come first. */
SlirpBackend::InternetAddress SlirpBackend::internetAddress() const
{
	return ip_ == InternetAddress{}
			   ? InternetAddress{address_[2], address_[3], address_[4], address_[5]}
			   : ip_;
}

void SlirpBackend::sendArpReply(const EthernetAddress &to, const InternetAddress &toIP)
{
	const InternetAddress ip = internetAddress();
	std::vector<uint8_t> reply;
	const auto put = [&reply](const auto &bytes)
	{ reply.insert(reply.end(), std::begin(bytes), std::end(bytes)); };
	/* hardware type Ethernet, protocol IPv4, the sizes of their addresses, reply */
	static constexpr uint8_t kReply[] = {0, 1, 8, 0, 6, 4, 0, 2};
	put(to);
	put(address_);
	put(std::array<uint8_t, 2>{ETHERTYPE_ARP >> 8, ETHERTYPE_ARP & 0xFF});
	put(kReply);
	put(address_);
	put(ip);
	put(to);
	put(toIP);

	NET_LOG("arp: %u.%u.%u.%u is-at %02X:%02X:%02X:%02X:%02X:%02X", ip[0], ip[1], ip[2], ip[3],
			address_[0], address_[1], address_[2], address_[3], address_[4], address_[5]);

	network_.send(*this, reply);
}

void SlirpBackend::onFrame(std::span<const uint8_t> frame)
{
	const uint8_t *pkt = frame.data();
	const size_t len = frame.size();
	if (len < ETH_HLEN)
	{
		NET_LOG("rx: runt frame (%zu bytes), dropped", len);
		return;
	}

	uint16_t etherType = readU16BE(pkt + 12);

	if (etherType == ETHERTYPE_ARP)
	{
		/* ARP — handle internally, don't pass to guest SLIP layer */
		handleArp(frame);
		return;
	}

	if (etherType != ETHERTYPE_IP && etherType != 0x86DD)
	{
		NET_LOG("rx: unknown EtherType 0x%04X, dropped", etherType);
		return;
	}

	/* Strip Ethernet header — SLIP carries raw IP only */
	const uint8_t *ip = pkt + ETH_HLEN;
	size_t ipLen = len - ETH_HLEN;

	SLP_LOG("rx packet: %zu eth -> %zu IP bytes -> SLIP encode", len, ipLen);
	slip::encode(ip, ipLen, justCame_);
}

void SlirpBackend::poll()
{
	for (const uint8_t byte : arriving_)
		txToGuest_.push(byte);
	arriving_.clear();
	arriving_.swap(justCame_);
	network_.poll();
}

bool SlirpBackend::rxReady()
{
	return !txToGuest_.empty();
}

uint8_t SlirpBackend::rxByte()
{
	uint8_t b = txToGuest_.front();
	txToGuest_.pop();
	return b;
}
