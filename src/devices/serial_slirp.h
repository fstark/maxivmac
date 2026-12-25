/*
	serial_slirp.h — SLIP networking backend using libslirp.

	When HAVE_SLIRP is defined, provides a SerialBackend that bridges
	SLIP-framed serial I/O to libslirp's user-space TCP/IP stack.
*/
#pragma once

#if HAVE_SLIRP

#include "devices/serial_backend.h"
#include "devices/slip.h"
#include "devices/slirp_net.h"
#include <memory>
#include <queue>
#include <string>
#include <vector>

class SlirpBackend : public SerialBackend, public SlirpNet
{
public:
	void txByte(uint8_t byte) override;
	bool rxReady() override;
	uint8_t rxByte() override;
	void poll() override { pollNetwork(); }
	const char *name() const override { return "slip"; }

	void onFrame(const uint8_t *pkt, size_t len) override;

private:
	void handleArp(const uint8_t *frame, size_t len);

	slip::Decoder decoder_;			/* guest TX: decode SLIP -> IP */
	std::queue<uint8_t> txToGuest_; /* guest RX: SLIP-encoded queue */
};

#endif /* HAVE_SLIRP */
