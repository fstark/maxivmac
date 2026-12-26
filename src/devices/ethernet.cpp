/*
	ethernet.cpp — Ethernet for the guest.  See ethernet.h.
*/

#include "devices/ethernet.h"

#include "core/diag.h"
#include "core/machine.h"
#include "devices/slirp_net.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <memory>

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

#if HAVE_SLIRP
/* A real card has little memory: it drops what the guest doesn't take in time */
constexpr size_t kMaxWaiting = 32;
#endif

/* The address the SLIP network uses for the guest too */
constexpr uint8_t kGuestMAC[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x0F};

using Frame = std::vector<uint8_t>;

std::deque<Frame> s_sent;	  // arrived since the last EthernetPoll()
std::deque<Frame> s_arriving; // for the next one
std::deque<Frame> s_waiting;  // for the guest
Frame s_current;
size_t s_pos = 0;
bool s_interrupts = false;
uint16_t s_result = 0;
uint32_t s_param[2];

#if HAVE_SLIRP
class EthernetNet : public SlirpNet
{
public:
	void onFrame(const uint8_t *frame, size_t len) override
	{
		if (len < kHeader || len > kMaxFrame) return;
		Frame f(frame, frame + len);
		f.resize(std::max(len, kMinFrame));
		/* libslirp may answer while the guest sends.  No network is that fast, and
		   MacTCP misses answers that come before the end of its call.  They take
		   1 to 2 ms: two calls of EthernetPoll(). */
		s_sent.push_back(std::move(f));
	}
};
std::unique_ptr<EthernetNet> s_net;
#endif

bool Started()
{
#if HAVE_SLIRP
	return s_net != nullptr;
#else
	return false;
#endif
}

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
	std::copy(std::begin(kGuestMAC), std::end(kGuestMAC), f.begin() + 6);
	f.resize(std::max(f.size(), kMinFrame));
	NET_LOG("ethernet: %zu bytes from the guest", f.size());
#if HAVE_SLIRP
	s_net->sendFrame(f.data(), f.size());
#endif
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
	if (!Started()) return kFailed;
	switch (command)
	{
		case kVersion:
			s_param[0] = 1;
			return kOK;
		case kAddress:
			for (uint32_t i = 0; i < 6; i++) put_vm_byte(s_param[0] + i, kGuestMAC[i]);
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

bool EthernetStart(const std::vector<PortForward> &redirs)
{
#if HAVE_SLIRP
	if (!s_net) s_net = std::make_unique<EthernetNet>();
	for (const auto &forward : redirs) s_net->addHostFwd(forward);
	return true;
#else
	(void)redirs;
	return false;
#endif
}

void EthernetReset()
{
	s_sent.clear();
	s_arriving.clear();
	s_waiting.clear();
	s_current.clear();
	s_pos = 0;
	s_interrupts = false;
}

void EthernetPoll()
{
#if HAVE_SLIRP
	if (!s_net) return;
	for (; !s_arriving.empty(); s_arriving.pop_front())
	{
		const size_t len = s_arriving.front().size();
		if (s_waiting.size() >= kMaxWaiting)
		{
			NET_LOG("ethernet: %zu bytes dropped, the guest is late", len);
			continue;
		}
		NET_LOG("ethernet: %zu bytes for the guest", len);
		s_waiting.push_back(std::move(s_arriving.front()));
	}
	s_arriving.swap(s_sent);
	s_net->pollNetwork();
	VIAorSCCinterruptChngNtfy();
#endif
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
