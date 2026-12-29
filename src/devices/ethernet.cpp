/*
	ethernet.cpp — Ethernet for the guest.  See ethernet.h.
*/

#include "devices/ethernet.h"

#include "core/diag.h"
#include "core/machine.h"
#include "devices/network.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <memory>
#include <span>
#include <vector>

#define NET_LOG(fmt, ...) DIAG(NET, fmt "\n", ##__VA_ARGS__)

extern uint8_t get_vm_byte(uint32_t addr);
extern void put_vm_byte(uint32_t addr, uint8_t b);
extern uint16_t get_vm_word(uint32_t addr);
extern uint32_t get_vm_long(uint32_t addr);

namespace
{
enum Command : uint16_t
{
	kVersion = 1,  // -> p0: 1
	kAddress = 2,  // p0: where to put the 6 bytes
	kSend = 3,	   // p0: list of (length, address), ended by a length of 0
	kNext = 4,	   // p0: where to put the 14-byte header -> p0: bytes left, or -1 if no frame
	kRead = 5,	   // p0: where, p1: count -> p0: bytes left
	kDone = 6,	   // forget the current frame
	kInterrupt = 7 // p0: 1 to get interrupts
};

constexpr uint16_t kOK = 0;
constexpr uint16_t kFailed = 0xFFFF;

constexpr size_t kHeader = 14;
constexpr size_t kMinFrame = 60;
constexpr size_t kMaxFrame = 1514;

/* A real card has little memory: it drops what the guest doesn't take in time */
constexpr size_t kMaxWaiting = 32;

using Frame = std::vector<uint8_t>;

/* A frame takes 5 to 6 ms to arrive: 6 calls of EthernetPoll().  libslirp may answer while the
   guest sends.  No network is that fast, and MacTCP misses the answers that come before the end
   of its call.  In 1000 pings, a Plus missed 110 with a delay of 2 calls, 2 with 3, and none
   with 4. */
constexpr size_t kDelay = 6;

std::array<std::deque<Frame>, kDelay> s_arriving; // the first ones at the next EthernetPoll()
std::deque<Frame> s_waiting;					  // for the guest
Frame s_current;
size_t s_pos = 0;
bool s_interrupts = false;
uint16_t s_result = 0;
uint32_t s_param[2];

class DriverAdapter : public NetworkAdapter
{
public:
	DriverAdapter() : address_(TheNetwork().plug(*this)) {}

	EthernetAddress address() const override { return address_; }

	void onFrame(std::span<const uint8_t> frame) override
	{
		if (frame.size() < kHeader || frame.size() > kMaxFrame) return;
		Frame f(frame.begin(), frame.end());
		f.resize(std::max(f.size(), kMinFrame));
		s_arriving.back().push_back(std::move(f));
	}

private:
	EthernetAddress address_;
};
std::unique_ptr<DriverAdapter> s_adapter;

uint16_t Send(uint32_t list)
{
	Frame f;
	while (const uint16_t len = get_vm_word(list))
	{
		if (f.size() + len > kMaxFrame) return kFailed;
		const uint32_t from = get_vm_long(list + 2);
		for (uint32_t i = 0; i < len; i++) f.push_back(get_vm_byte(from + i));
		list += 6;
	}
	if (f.size() < kHeader) return kFailed;
	std::ranges::copy(s_adapter->address(), f.begin() + 6);
	f.resize(std::max(f.size(), kMinFrame));
	NET_LOG("ethernet: %zu bytes from the guest", f.size());
	TheNetwork().send(*s_adapter, f);
	return kOK;
}

void Copy(uint32_t to, size_t count)
{
	count = std::min(count, s_current.size() - s_pos);
	for (size_t i = 0; i < count; i++) put_vm_byte(to + static_cast<uint32_t>(i), s_current[s_pos + i]);
	s_pos += count;
}

uint16_t Execute(uint16_t command)
{
	if (!s_adapter) return kFailed;
	switch (command)
	{
		case kVersion:
			s_param[0] = 1;
			return kOK;
		case kAddress:
			for (uint32_t i = 0; i < 6; i++)
				put_vm_byte(s_param[0] + i, s_adapter->address()[i]);
			return kOK;
		case kSend:
			return Send(s_param[0]);
		case kNext:
			if (s_waiting.empty())
			{
				s_param[0] = 0xFFFFFFFF;
				return kOK;
			}
			s_current = std::move(s_waiting.front());
			s_waiting.pop_front();
			s_pos = 0;
			Copy(s_param[0], kHeader);
			s_param[0] = static_cast<uint32_t>(s_current.size() - s_pos);
			VIAorSCCinterruptChngNtfy();
			return kOK;
		case kRead:
			Copy(s_param[0], s_param[1]);
			s_param[0] = static_cast<uint32_t>(s_current.size() - s_pos);
			return kOK;
		case kDone:
			s_current.clear();
			s_pos = 0;
			return kOK;
		case kInterrupt:
			s_interrupts = s_param[0] != 0;
			VIAorSCCinterruptChngNtfy();
			return kOK;
		default:
			return kFailed;
	}
}
} // namespace

bool EthernetStart()
{
	if (!TheNetwork().hasGateway()) return false;
	s_adapter = std::make_unique<DriverAdapter>();
	return true;
}

void EthernetReset()
{
	for (auto &frames : s_arriving) frames.clear();
	s_waiting.clear();
	s_current.clear();
	s_pos = 0;
	s_interrupts = false;
}

void EthernetPoll()
{
	if (!s_adapter) return;
	for (Frame &frame : s_arriving.front())
	{
		const size_t len = frame.size();
		if (s_waiting.size() >= kMaxWaiting)
		{
			NET_LOG("ethernet: %zu bytes dropped, the guest is late", len);
			continue;
		}
		NET_LOG("ethernet: %zu bytes for the guest", len);
		s_waiting.push_back(std::move(frame));
	}
	s_arriving.front().clear();
	std::ranges::rotate(s_arriving, s_arriving.begin() + 1);
	TheNetwork().poll();
	VIAorSCCinterruptChngNtfy();
}

bool EthernetInterrupt()
{
	return s_interrupts && !s_waiting.empty();
}

uint32_t EthernetAccess(uint32_t data, bool writeMem, uint32_t offset)
{
	if (offset == 0)
	{
		if (writeMem) s_result = Execute(static_cast<uint16_t>(data));
		return 0;
	}
	if (offset == 1) return s_result;
	const uint32_t i = (offset - 2) / 2;
	if (i >= std::size(s_param)) return 0;
	const int shift = offset % 2 ? 0 : 16;
	if (writeMem) s_param[i] = (s_param[i] & ~(0xFFFFu << shift)) | ((data & 0xFFFF) << shift);
	return (s_param[i] >> shift) & 0xFFFF;
}
