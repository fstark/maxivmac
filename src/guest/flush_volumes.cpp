#include "guest/flush_volumes.h"
#include "core/common.h"
#include "core/diag.h"
#include "cpu/m68k.h"
#include "guest/guest_mem.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <utility>
#include <vector>

extern void put_vm_word(uint32_t addr, uint16_t w);

namespace guest
{

bool g_isFlushWanted = false;

namespace
{

constexpr uint16_t kTrapGetNextEvent = 0xA970;
constexpr uint16_t kTrapWaitNextEvent = 0xA860;
constexpr uint16_t kTrapFlushVol = 0xA013;
constexpr uint16_t kAutoPop = 0x0400;
/* Ends our code.  Nothing else sees it: any trap would do. */
constexpr uint16_t kTrapBackToUs = kTrapFlushVol;

/* Low memory: FSQHdr and VCBQHdr, two queues */
constexpr GuestAddr kFileQueue = 0x360;
constexpr GuestAddr kVolumeQueue = 0x356;
constexpr uint32_t kQueueHead = 2;

/* A volume control block: "Inside Macintosh: Files" */
constexpr uint32_t kVolumeSignature = 8;
constexpr uint32_t kVolumeDrive = 72;
constexpr uint32_t kVolumeFileSystem = 76;
constexpr uint32_t kVolumeRefNum = 78;
constexpr uint16_t kSignatureHFS = 0x4244;
constexpr uint16_t kSignatureMFS = 0xD2D7;
constexpr size_t kMostVolumes = 100;

/* A parameter block, and our code after it */
constexpr uint32_t kParamResult = 16;
constexpr uint32_t kParamVolume = 22;
constexpr uint32_t kParamSize = 80;
constexpr uint32_t kCodeSize = 4;

constexpr int kA0 = 8, kA7 = 15;

/* How long the Mac has to be ready, then to be done */
constexpr std::chrono::seconds kWaitLimit{2};
constexpr std::chrono::seconds kFlushLimit{15};

std::function<void()> s_action; // once flushed
std::chrono::steady_clock::time_point s_start;

FlushState s_state = FlushState::None;
std::vector<int16_t> s_volumes; // still to flush
int16_t s_current = 0;
std::array<uint32_t, 16> s_registers;
uint32_t s_trapPC = 0; // of the call that we took the place of

/* The volumes that are in a drive.  None if the list makes no sense. */
std::vector<int16_t> MountedVolumes()
{
	std::vector<int16_t> volumes;
	size_t count = 0;
	for (GuestAddr vcb = peek32(kVolumeQueue + kQueueHead); vcb != 0; vcb = peek32(vcb))
	{
		const uint16_t signature = peek16(vcb + kVolumeSignature);
		/* A shared folder has another file system */
		const bool isForeign = peek16(vcb + kVolumeFileSystem) != 0;
		const bool isKnown = signature == kSignatureHFS || signature == kSignatureMFS;
		if ((vcb & 1) != 0 || ++count > kMostVolumes || (!isKnown && !isForeign)) return {};

		/* The Mac would ask for a disk that was ejected */
		const bool isInDrive = peek16(vcb + kVolumeDrive) != 0;
		if (isInDrive && !isForeign) volumes.push_back(peekS16(vcb + kVolumeRefNum));
	}
	return volumes;
}

bool IsFileManagerBusy()
{
	return (peek16(kFileQueue) & 1) != 0 || peek32(kFileQueue + kQueueHead) != 0;
}

/* Below the stack of the application, where the call to the System would write anyway */
GuestAddr ParamBlock()
{
	return s_registers[kA7] - kCodeSize - kParamSize;
}
GuestAddr Code()
{
	return ParamBlock() + kParamSize;
}

/* Calls FlushVol for the next volume, or goes back to the application */
uint32_t Next()
{
	if (s_volumes.empty())
	{
		for (int i = 0; i < 16; i++)
			m68k_setReg(i, s_registers[i]);
		s_state = FlushState::Done;
		g_isFlushWanted = false;
		return s_trapPC;
	}
	s_current = s_volumes.back();
	s_volumes.pop_back();

	for (uint32_t i = 0; i < kParamSize; i += 2)
		put_vm_word(ParamBlock() + i, 0);
	put_vm_word(ParamBlock() + kParamVolume, static_cast<uint16_t>(s_current));
	put_vm_word(Code(), kTrapFlushVol);
	put_vm_word(Code() + 2, kTrapBackToUs);
	m68k_setReg(kA0, ParamBlock());
	m68k_setReg(kA7, ParamBlock());
	return Code();
}

} // namespace

bool RequestFlush()
{
	g_isFlushWanted = !MountedVolumes().empty();
	s_state = g_isFlushWanted ? FlushState::Waiting : FlushState::None;
	return g_isFlushWanted;
}

FlushState GetFlushState()
{
	return s_state;
}

static void EndFlush()
{
	g_isFlushWanted = false;
	s_state = FlushState::None;
	if (const auto action = std::exchange(s_action, nullptr)) action();
}

void FlushThen(std::function<void()> action)
{
	const bool isImpatient = IsFlushing();
	s_action = std::move(action);
	s_start = std::chrono::steady_clock::now();
	if (isImpatient || !RequestFlush()) EndFlush();
}

bool IsFlushing()
{
	return s_action != nullptr;
}

void PollFlush()
{
	if (!IsFlushing()) return;
	const auto limit = s_state == FlushState::Waiting ? kWaitLimit : kFlushLimit;
	if (s_state != FlushState::Done)
	{
		if (std::chrono::steady_clock::now() - s_start <= limit) return;
		fprintf(stderr, "Warning: the Mac doesn't answer, so its disks may miss the end of the "
						"files that were open.\n");
	}
	EndFlush();
}

std::optional<uint32_t> FlushOnTrap(uint16_t trap, uint32_t pc)
{
	if (s_state == FlushState::Flushing)
	{
		if (pc != Code() + 2) return {}; // one of FlushVol's own
		DIAG(ExtFS, "quitting: FlushVol(%d) -> %d\n", s_current,
			 peekS16(ParamBlock() + kParamResult));
		return Next();
	}

	const uint16_t plain = trap & static_cast<uint16_t>(~kAutoPop);
	if (plain != kTrapGetNextEvent && trap != kTrapWaitNextEvent) return {};
	if (IsFileManagerBusy()) return {};

	m68k_getRegs(s_registers.data(), s_registers.data() + 8);
	s_trapPC = pc;
	s_volumes = MountedVolumes();
	s_state = FlushState::Flushing;
	return Next();
}

} // namespace guest
