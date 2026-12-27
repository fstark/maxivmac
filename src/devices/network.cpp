/*
	network.cpp — the network that all the adapters of the Mac are plugged into
*/

#include "devices/network.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>

EthernetAddress Network::plug(NetworkAdapter &adapter)
{
	/* As libslirp makes its own, from the internet address: this is 10.0.2.15, the usual one
	   of the first adapter */
	EthernetAddress address = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x0F};
	address.back() = static_cast<uint8_t>(address.back() + adapters_.size());
	adapters_.push_back(&adapter);
	return address;
}

void Network::send(const NetworkAdapter &from, std::span<const uint8_t> frame)
{
	static constexpr size_t kHeader = 14;
	if (frame.size() < kHeader) return;

	const auto to = frame.first<std::tuple_size_v<EthernetAddress>>();
	const bool isForGroup = (to[0] & 1) != 0; // a broadcast is the group of all
	bool isDelivered = false;
	for (NetworkAdapter *adapter : adapters_)
	{
		if (adapter == &from) continue;
		if (!isForGroup && !std::ranges::equal(to, adapter->address())) continue;
		adapter->onFrame(frame);
		isDelivered = true;
	}
	if (gateway_ && gateway_.get() != &from && (isForGroup || !isDelivered))
		gateway_->onFrame(frame);
}

void Network::poll()
{
	if (gateway_) gateway_->poll();
}

bool Network::openPort(const PortForward &forward)
{
	if (gateway_) return gateway_->openPort(forward);
	fprintf(stderr, "[NET] this build has no libslirp: no port is forwarded\n");
	return false;
}
