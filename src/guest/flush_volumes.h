/*
	flush_volumes.h — Before a power cut, the Mac writes what it still has only in memory

	Quitting is a power cut for the Mac, and so is a reset.  The length of a file that is still
	open may not be on its disk yet: System 6 can lose the end of its own System file, and no
	longer starts.  See docs/features/COW.md.

	So when the user closes the window or reboots, the emulator calls FlushVol in the Mac, for
	each volume that is mounted.  It does so when an application asks for its next event: it isn't
	in the middle of anything then.  A Mac that is frozen, or shows a bomb, never asks, and its disks are
	better left alone.
*/
#pragma once

#include <cstdint>
#include <functional>
#include <optional>

namespace guest
{

enum class FlushState : uint8_t
{
	None,
	Waiting, // for an application to ask for an event
	Flushing,
	Done
};

/// Flushes the volumes, then does this.  At once if nothing is mounted, as after Shut Down, or if
/// a flush is under way: the second time, the user doesn't want to wait.
void FlushThen(std::function<void()> action);

/// Several times per second: does the action when its time has come, or when the Mac doesn't answer
void PollFlush();
bool IsFlushing();

/// Asks for a flush.  False if nothing is mounted.
bool RequestFlush();
FlushState GetFlushState();

/// Whether the processor must call FlushOnTrap()
extern bool g_isFlushWanted;

/// The processor is about to call the System, with the trap at pc.  If it has something else to
/// do, returns where; the registers are set.
std::optional<uint32_t> FlushOnTrap(uint16_t trap, uint32_t pc);

} // namespace guest
