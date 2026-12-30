/*
	scsi_daynaport.h — a DaynaPORT SCSI/Link: an Ethernet adapter on the SCSI bus.

	The Mac uses it with Dayna's own driver.  It is an adapter like the others on the network of
	the Mac: see docs/features/ETHERNET.md.

	The commands and the layout of the records follow the Mini vMac fork of Mikhail Kandel
	(github.com/MikhailKandel/minivmac, src/DAYNAPRT.h, GPL version 2), as adapted by Matthew
	Deaves (github.com/matthewdeaves/maxivmac, src/devices/scsi_daynaport.*, GPL version 2).
*/
#pragma once

#include "devices/network.h"
#include "devices/scsi_target.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <type_traits>
#include <vector>

/* All that changes in the card: it can be copied at any time, even in the middle of a transfer.
   The frames that the Mac hasn't read yet aren't in it: they are lost, as on a real network. */
struct DaynaPortState
{
	std::array<uint8_t, 1524> buffer; // the largest frame, with a header and a checksum
	uint32_t size;					  // what the Mac is sending now
	uint8_t opcode;					  // of the last command
	uint8_t flags;					  // its last byte
	bool isSizeNext;				  // the Mac sends the size of its next frame, not a frame
	bool isEnabled;
	EthernetAddress address;
	std::array<EthernetAddress, 64> groups; // the multicast addresses that the Mac listens to
	uint8_t groupCount;
	uint32_t lostFrames; // the Mac didn't read them in time
	uint8_t senseKey;	 // why the last command failed, for REQUEST SENSE
};
static_assert(std::is_trivially_copyable_v<DaynaPortState>);

class DaynaPort : public scsi::ScsiTarget, public NetworkAdapter
{
public:
	/* No network answers at once, and MacTCP misses an answer that comes too early: up to 6 ms
	   after the question on a Plus, and 10 ms on an SE.  In time of the Mac's CPU. */
	static constexpr uint64_t kDelay = 12'000; // µs

	// The ID is only for the traces.  `now` is the time of the Mac's CPU, in µs.
	DaynaPort(int id, Network &network, std::function<uint64_t()> now);

	/* ── On the SCSI bus ──────────────────────────────── */

	size_t cdbLength(uint8_t opcode) const override;
	scsi::Step command(uint8_t lun, std::span<const uint8_t> cdb) override;
	scsi::Step dataOutDone() override;
	std::span<uint8_t> buffer() override { return state_.buffer; }
	void busReset() override;
	void powerOn() override;
	void tick() override { network_.poll(); }

	/* ── On the network ───────────────────────────────── */

	EthernetAddress address() const override { return state_.address; }
	void onFrame(std::span<const uint8_t> frame) override;

	// To save it, or put it back
	DaynaPortState &state() { return state_; }

private:
	scsi::Step inquiry(uint8_t lun, uint32_t asked);
	scsi::Step requestSense(uint32_t asked);
	scsi::Step read(uint32_t asked);
	scsi::Step addressAndCounters();
	scsi::Step write(uint32_t size);
	scsi::Step setGroups(uint32_t size);
	scsi::Step receive(uint32_t size); // from the Mac
	scsi::Step fail(uint8_t senseKey, const char *text);
	bool isFrameReady() const;
	bool isInGroup(std::span<const uint8_t> address) const;

	struct Frame
	{
		uint64_t arrival;
		std::vector<uint8_t> bytes;
	};

	int id_;
	Network &network_;
	std::function<uint64_t()> now_;
	EthernetAddress ownAddress_; // until the Mac chooses another one
	DaynaPortState state_{};
	std::deque<Frame> waiting_;
};
