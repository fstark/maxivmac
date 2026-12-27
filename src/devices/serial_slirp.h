/*
	serial_slirp.h — SLIP on a serial port, as an adapter on the Mac's network.

	SLIP carries internet packets only.  The network wants Ethernet frames, so this adds and
	removes their headers, and answers the questions about the Mac's hardware address (ARP).
*/
#pragma once

#include "devices/network.h"
#include "devices/serial_backend.h"
#include "devices/slip.h"
#include <array>
#include <cstdint>
#include <queue>
#include <span>

class SlirpBackend : public SerialBackend, public NetworkAdapter
{
public:
	explicit SlirpBackend(Network &network) : network_(network), address_(network.plug(*this)) {}

	void txByte(uint8_t byte) override;
	bool rxReady() override;
	uint8_t rxByte() override;
	void poll() override { network_.poll(); }
	const char *name() const override { return "slip"; }

	EthernetAddress address() const override { return address_; }
	void onFrame(std::span<const uint8_t> frame) override;

private:
	using InternetAddress = std::array<uint8_t, 4>;
	InternetAddress internetAddress() const;
	void learnAddress(std::span<const uint8_t> packet);
	void handleArp(std::span<const uint8_t> frame);
	void sendArpReply(const EthernetAddress &to, const InternetAddress &toIP);

	Network &network_;
	EthernetAddress address_;
	InternetAddress ip_{};			/* the one the Mac uses, once it has sent something */
	slip::Decoder decoder_;			/* guest TX: decode SLIP -> IP */
	std::queue<uint8_t> txToGuest_; /* guest RX: SLIP-encoded queue */
};
