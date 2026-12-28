/*
	port_forward.h — a port of the host that leads to the guest (--net-redir)
*/
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

struct PortForward
{
	bool udp = false;
	std::string hostAddr = "127.0.0.1"; // 0.0.0.0: open to the whole network
	uint16_t hostPort = 0;
	std::string guestAddr;
	uint16_t guestPort = 0;
	bool operator==(const PortForward &) const = default;
};

// "tcp:8080:10.0.2.15:80", or "tcp:0.0.0.0:8080:10.0.2.15:80" to choose the
// address of the host.  Also "udp:...".
std::optional<PortForward> ParsePortForward(std::string_view spec);

// "tcp 127.0.0.1:8080 -> 10.0.2.15:80"
std::string FormatPortForward(const PortForward &forward);
