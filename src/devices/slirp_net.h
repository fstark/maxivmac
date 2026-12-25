/*
	slirp_net.h — A small network in user space, using libslirp.

	Exchanges Ethernet frames.  What the guest sees depends on who derives from it:
	SLIP on a serial port (serial_slirp.h) or an Ethernet driver (ethernet.h).
*/
#pragma once

#if HAVE_SLIRP

#include <cstddef>
#include <cstdint>
#include <libslirp.h>
#include <string>
#include <vector>

class SlirpNet
{
public:
	SlirpNet();
	virtual ~SlirpNet();
	SlirpNet(const SlirpNet &) = delete;
	SlirpNet &operator=(const SlirpNet &) = delete;

	/// A frame from the guest.
	void sendFrame(const uint8_t *frame, size_t len);

	/// A frame for the guest.
	virtual void onFrame(const uint8_t *frame, size_t len) = 0;

	/// Look at the host's sockets.  Call it often.
	void pollNetwork();

	/// Add a host->guest port forward.
	bool addHostFwd(bool isUDP, uint16_t hostPort, const char *guestIP, uint16_t guestPort);

	/// The same, from "tcp:hostport:guestip:guestport" or "udp:...".
	bool addHostFwd(const std::string &spec);

	struct PollEntry
	{
		int fd;
		int events;
		int revents;
	};

private:
	Slirp *slirp_ = nullptr;
	std::vector<PollEntry> pollFds_;
};

#endif /* HAVE_SLIRP */
