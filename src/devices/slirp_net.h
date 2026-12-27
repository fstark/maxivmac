/*
	slirp_net.h — The way from the Mac's network to the internet, using libslirp.

	libslirp plays the host, 10.0.2.2, and a name server, 10.0.2.3.  The Mac's programs go
	through the host's own sockets, so it needs no rights.
*/
#pragma once

#if HAVE_SLIRP

#include "devices/network.h"
#include "devices/port_forward.h"

#include <cstdint>
#include <libslirp.h>
#include <memory>
#include <span>
#include <vector>

class SlirpNet : public Gateway
{
public:
	// Nothing if libslirp can't start
	static std::unique_ptr<SlirpNet> create(Network &network);
	~SlirpNet() override;
	SlirpNet(const SlirpNet &) = delete;
	SlirpNet &operator=(const SlirpNet &) = delete;

	EthernetAddress address() const override { return {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02}; }
	void onFrame(std::span<const uint8_t> frame) override;
	void poll() override;
	bool openPort(const PortForward &forward) override;

	struct PollEntry
	{
		int fd;
		int events;
		int revents;
	};

private:
	explicit SlirpNet(Network &network) : network_(network) {}
	static slirp_ssize_t sendPacket(const void *buf, size_t len, void *opaque);

	Network &network_;
	Slirp *slirp_ = nullptr;
	std::vector<PollEntry> pollFds_;
};

#endif /* HAVE_SLIRP */
