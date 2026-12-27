/*
	network.h — the network that all the adapters of the Mac are plugged into

	It works like a switch: it passes whole Ethernet frames, whatever is in them, each to the
	adapter it is for.  See docs/features/ETHERNET.md.
*/
#pragma once

#include "devices/port_forward.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

using EthernetAddress = std::array<uint8_t, 6>;

class NetworkAdapter
{
public:
	virtual ~NetworkAdapter() = default;

	virtual EthernetAddress address() const = 0;

	// A frame for this adapter, or for a group: the adapter decides if it is in it.  It can
	// come while the adapter is still sending one.
	virtual void onFrame(std::span<const uint8_t> frame) = 0;
};

/* The way out of the network.  It also gets the frames that are for no adapter. */
class Gateway : public NetworkAdapter
{
public:
	// Look at what comes from outside, without waiting
	virtual void poll() = 0;

	// Make a port of the host lead to the Mac.  If it can't, the user is told why.
	virtual bool openPort(const PortForward &forward) = 0;
};

class Network
{
public:
	void setGateway(std::unique_ptr<Gateway> gateway) { gateway_ = std::move(gateway); }
	bool hasGateway() const { return gateway_ != nullptr; }

	// Until the program ends.  Answers with a hardware address that no other adapter has.
	EthernetAddress plug(NetworkAdapter &adapter);
	bool hasAdapters() const { return !adapters_.empty(); }

	void send(const NetworkAdapter &from, std::span<const uint8_t> frame);

	// Call it often: the time between two calls is a delay for the Mac
	void poll();
	bool openPort(const PortForward &forward);

private:
	std::unique_ptr<Gateway> gateway_;
	std::vector<NetworkAdapter *> adapters_;
};

// The one of this Mac.  Its gateway leads to the internet, if this build has libslirp.
Network &TheNetwork();
