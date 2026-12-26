/*
	test_port_forward.cpp — the specs of --slip-redir
*/

#include "doctest/doctest.h"
#include "devices/port_forward.h"

TEST_CASE("port forward: only this computer unless an address is given")
{
	const auto usual = ParsePortForward("tcp:8080:10.0.2.15:80");
	REQUIRE(usual);
	CHECK(FormatPortForward(*usual) == "tcp 127.0.0.1:8080 -> 10.0.2.15:80");

	const auto open = ParsePortForward("udp:0.0.0.0:53:10.0.2.15:5353");
	REQUIRE(open);
	CHECK(open->udp);
	CHECK(FormatPortForward(*open) == "udp 0.0.0.0:53 -> 10.0.2.15:5353");
}

TEST_CASE("port forward: refused")
{
	for (const char *spec :
		 {"", "tcp", "8080:10.0.2.15:80", "icmp:8080:10.0.2.15:80", "tcp:8080:10.0.2.15",
		  "tcp:0:10.0.2.15:80", "tcp:65536:10.0.2.15:80", "tcp:8080:10.0.2.15:0",
		  "tcp:80x:10.0.2.15:80", "tcp:-1:10.0.2.15:80", "tcp:8080:10.0.2:80",
		  "tcp:8080:10.0.2.256:80", "tcp:8080:mac:80", "tcp::8080:10.0.2.15:80",
		  "tcp:localhost:8080:10.0.2.15:80", "tcp:1.2.3.4:8080:10.0.2.15:80:90"})
	{
		CAPTURE(spec);
		CHECK_FALSE(ParsePortForward(spec));
	}
}
