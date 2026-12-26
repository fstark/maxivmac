/*
	ethernet.h — Ethernet for the guest, without emulating a card.

	A driver in the guest (macsrc/ethernet) exchanges whole frames with the host
	through a few registers, and gets an interrupt when one arrives.  They follow
	those of the other extensions, apart: the interrupt can come while the guest
	uses the others.  See macsrc/ethernet/ETHERNET.md.
*/
#pragma once

#include "devices/port_forward.h"

#include <cstdint>
#include <string>
#include <vector>

/// Start the network (--ethernet).  False if this build has none.
bool EthernetStart(const std::vector<PortForward> &redirs);

/// Forget the guest's state, when it restarts.
void EthernetReset();

/// Take what came from the network.  Called several times per tick.
void EthernetPoll();

/// True if frames wait for the guest and its driver wants interrupts.
bool EthernetInterrupt();

/// Registers, by word offset: command, result, then p0 and p1 as long words.
inline constexpr uint32_t kEthernetRegs = 32;
uint32_t EthernetAccess(uint32_t data, bool writeMem, uint32_t offset);
