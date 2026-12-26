/*
	port_forward.cpp — a port of the host that leads to the guest (--slip-redir)
*/

#include "devices/port_forward.h"

#include <charconv>
#include <vector>

static std::vector<std::string_view> Split(std::string_view text, char separator)
{
	std::vector<std::string_view> parts;
	for (;;)
	{
		const size_t end = text.find(separator);
		parts.push_back(text.substr(0, end));
		if (end == std::string_view::npos) return parts;
		text.remove_prefix(end + 1);
	}
}

static std::optional<unsigned> ParseNumber(std::string_view text, unsigned max)
{
	unsigned value = 0;
	const char *end = text.data() + text.size();
	const auto [stop, error] = std::from_chars(text.data(), end, value);
	if (error != std::errc{} || stop != end || value > max) return std::nullopt;
	return value;
}

static bool IsAddress(std::string_view text)
{
	const auto parts = Split(text, '.');
	if (parts.size() != 4) return false;
	for (const auto part : parts)
		if (!ParseNumber(part, 255)) return false;
	return true;
}

std::optional<PortForward> ParsePortForward(std::string_view spec)
{
	const auto parts = Split(spec, ':');
	if (parts.size() != 4 && parts.size() != 5) return std::nullopt;
	if (parts[0] != "tcp" && parts[0] != "udp") return std::nullopt;

	PortForward forward;
	forward.udp = parts[0] == "udp";
	size_t next = 1;
	if (parts.size() == 5)
	{
		if (!IsAddress(parts[next])) return std::nullopt;
		forward.hostAddr = parts[next++];
	}
	const auto hostPort = ParseNumber(parts[next++], 65535);
	const auto guestAddr = parts[next++];
	const auto guestPort = ParseNumber(parts[next], 65535);
	if (!hostPort || *hostPort == 0 || !guestPort || *guestPort == 0) return std::nullopt;
	if (!IsAddress(guestAddr)) return std::nullopt;

	forward.hostPort = static_cast<uint16_t>(*hostPort);
	forward.guestAddr = guestAddr;
	forward.guestPort = static_cast<uint16_t>(*guestPort);
	return forward;
}

std::string FormatPortForward(const PortForward &forward)
{
	return std::string(forward.udp ? "udp " : "tcp ") + forward.hostAddr + ":" +
		   std::to_string(forward.hostPort) + " -> " + forward.guestAddr + ":" +
		   std::to_string(forward.guestPort);
}
