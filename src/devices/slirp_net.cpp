/*
	slirp_net.cpp — The way from the Mac's network to the internet, using libslirp.
*/

#include "devices/network.h"

#if HAVE_SLIRP

#include "devices/slirp_net.h"
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <poll.h>

#include "core/diag.h"
#define NET_LOG(fmt, ...) DIAG(NET, fmt "\n", ##__VA_ARGS__)

/* -----------------------------------------------------------------------
   libslirp C callbacks
   ----------------------------------------------------------------------- */

slirp_ssize_t SlirpNet::sendPacket(const void *buf, size_t len, void *opaque)
{
	auto *self = static_cast<SlirpNet *>(opaque);
	self->network_.send(*self, {static_cast<const uint8_t *>(buf), len});
	return static_cast<slirp_ssize_t>(len);
}

static void cb_guest_error(const char *msg, void * /*opaque*/)
{
	(void)msg;
	NET_LOG("guest error: %s", msg);
}

static int64_t cb_clock_get_ns(void * /*opaque*/)
{
	using namespace std::chrono;
	return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

/* Timer support — we use the v4 timer_new_opaque interface.
   libslirp only creates a small number of timers (typically 1 for RA).
   We store the expiry time and fire them during poll(). */
struct SlirpTimer
{
	SlirpTimerId id;
	void *cb_opaque;
	int64_t expire_ms; /* -1 = inactive */
	Slirp *slirp;
};

static void *cb_timer_new_opaque(SlirpTimerId id, void *cb_opaque, void *opaque)
{
	(void)opaque;
	auto *t = new SlirpTimer;
	t->id = id;
	t->cb_opaque = cb_opaque;
	t->expire_ms = -1;
	t->slirp = nullptr; /* set in init_completed */
	return t;
}

static void cb_timer_free(void *timer, void * /*opaque*/)
{
	delete static_cast<SlirpTimer *>(timer);
}

static void cb_timer_mod(void *timer, int64_t expire_time, void * /*opaque*/)
{
	auto *t = static_cast<SlirpTimer *>(timer);
	t->expire_ms = expire_time;
}

static void cb_register_poll_socket(slirp_os_socket /*fd*/, void * /*opaque*/)
{
	/* nothing — we collect fds during pollfds_fill */
}

static void cb_unregister_poll_socket(slirp_os_socket /*fd*/, void * /*opaque*/)
{
	/* nothing */
}

static void cb_notify(void * /*opaque*/)
{
	/* nothing — we poll synchronously */
}

static void cb_init_completed(Slirp *slirp, void * /*opaque*/)
{
	(void)slirp;
}

/* ------- poll helpers for slirp_pollfds_fill_socket / slirp_pollfds_poll --- */

static int cb_add_poll(slirp_os_socket fd, int events, void *opaque)
{
	auto *fds = static_cast<std::vector<SlirpNet::PollEntry> *>(opaque);
	/* Return the index that get_revents will use. */
	int idx = static_cast<int>(fds->size());
	/* Use a temporary struct to avoid aggregate init issues */
	SlirpNet::PollEntry entry;
	entry.fd = fd;
	entry.events = events;
	entry.revents = 0;
	fds->push_back(entry);
	return idx;
}

static int cb_get_revents(int idx, void *opaque)
{
	auto *fds = static_cast<std::vector<SlirpNet::PollEntry> *>(opaque);
	if (idx < 0 || idx >= static_cast<int>(fds->size())) return 0;
	return (*fds)[static_cast<size_t>(idx)].revents;
}

std::unique_ptr<SlirpNet> SlirpNet::create(Network &network)
{
	SlirpConfig cfg;
	std::memset(&cfg, 0, sizeof(cfg));
	cfg.version = 6;
	cfg.restricted = false;
	cfg.in_enabled = true;
	cfg.in6_enabled = false; /* keep it simple — IPv4 only for classic Mac */

	/* Network: 10.0.2.0/24 */
	cfg.vnetwork.s_addr = htonl(0x0A000200);	/* 10.0.2.0 */
	cfg.vnetmask.s_addr = htonl(0xFFFFFF00);	/* 255.255.255.0 */
	cfg.vhost.s_addr = htonl(0x0A000202);		/* 10.0.2.2 (gateway) */
	cfg.vdhcp_start.s_addr = htonl(0x0A00020F); /* 10.0.2.15 */
	cfg.vnameserver.s_addr = htonl(0x0A000203); /* 10.0.2.3 (DNS) */

	static SlirpCb callbacks;
	static bool callbacks_init = false;
	if (!callbacks_init)
	{
		std::memset(&callbacks, 0, sizeof(callbacks));
		callbacks.send_packet = sendPacket;
		callbacks.guest_error = cb_guest_error;
		callbacks.clock_get_ns = cb_clock_get_ns;
		callbacks.timer_free = cb_timer_free;
		callbacks.timer_mod = cb_timer_mod;
		callbacks.notify = cb_notify;
		callbacks.init_completed = cb_init_completed;
		callbacks.timer_new_opaque = cb_timer_new_opaque;
		callbacks.register_poll_socket = cb_register_poll_socket;
		callbacks.unregister_poll_socket = cb_unregister_poll_socket;
		callbacks_init = true;
	}

	std::unique_ptr<SlirpNet> net(new SlirpNet(network));
	net->slirp_ = slirp_new(&cfg, &callbacks, net.get());
	if (!net->slirp_)
	{
		NET_LOG("FATAL: slirp_new() failed");
		return nullptr;
	}

	NET_LOG("init: network 10.0.2.0/24 gateway 10.0.2.2 dns 10.0.2.3");
	return net;
}

SlirpNet::~SlirpNet()
{
	if (!slirp_) return;
	slirp_cleanup(slirp_);
	NET_LOG("shutdown");
}

void SlirpNet::onFrame(std::span<const uint8_t> frame)
{
	slirp_input(slirp_, frame.data(), static_cast<int>(frame.size()));
}

void SlirpNet::poll()
{
	/* Phase 1: ask libslirp which fds to watch */
	pollFds_.clear();
	uint32_t timeout = UINT32_MAX;
	slirp_pollfds_fill_socket(slirp_, &timeout, cb_add_poll, &pollFds_);

	/* Phase 2: poll (non-blocking) */
	int ret = 0;
	if (!pollFds_.empty())
	{
		/* Build a pollfd array from our entries */
		std::vector<struct pollfd> pfds(pollFds_.size());
		for (size_t i = 0; i < pollFds_.size(); ++i)
		{
			pfds[i].fd = pollFds_[i].fd;
			pfds[i].events = 0;
			if (pollFds_[i].events & SLIRP_POLL_IN) pfds[i].events |= POLLIN;
			if (pollFds_[i].events & SLIRP_POLL_OUT) pfds[i].events |= POLLOUT;
			if (pollFds_[i].events & SLIRP_POLL_PRI) pfds[i].events |= POLLPRI;
			pfds[i].revents = 0;
		}

		ret = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 0);

		/* Convert revents back to SLIRP_POLL_* flags */
		if (ret > 0)
		{
			for (size_t i = 0; i < pfds.size(); ++i)
			{
				int rev = 0;
				if (pfds[i].revents & POLLIN) rev |= SLIRP_POLL_IN;
				if (pfds[i].revents & POLLOUT) rev |= SLIRP_POLL_OUT;
				if (pfds[i].revents & POLLPRI) rev |= SLIRP_POLL_PRI;
				if (pfds[i].revents & POLLERR) rev |= SLIRP_POLL_ERR;
				if (pfds[i].revents & POLLHUP) rev |= SLIRP_POLL_HUP;
				pollFds_[i].revents = rev;
			}
		}
	}

	/* Phase 3: tell libslirp what happened */
	slirp_pollfds_poll(slirp_, (ret < 0) ? 1 : 0, cb_get_revents, &pollFds_);
}

bool SlirpNet::openPort(const PortForward &forward)
{
	const std::string text = FormatPortForward(forward);
	struct in_addr hostAddr, guestAddr;
	if (inet_pton(AF_INET, forward.hostAddr.c_str(), &hostAddr) != 1 ||
		inet_pton(AF_INET, forward.guestAddr.c_str(), &guestAddr) != 1 ||
		slirp_add_hostfwd(slirp_, forward.udp ? 1 : 0, hostAddr, forward.hostPort, guestAddr,
						  forward.guestPort) < 0)
	{
		fprintf(stderr, "Error: cannot forward %s: %s\n", text.c_str(), std::strerror(errno));
		return false;
	}

	NET_LOG("hostfwd: %s", text.c_str());
	return true;
}

#endif /* HAVE_SLIRP */

Network &TheNetwork()
{
	static Network network;
#if HAVE_SLIRP
	[[maybe_unused]] static const bool isStarted = []
	{
		network.setGateway(SlirpNet::create(network));
		return true;
	}();
#endif
	return network;
}
