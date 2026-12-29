/*
	flush_volumes.h — Before quitting, the Mac writes what it still has only in memory

	Quitting is a power cut for the Mac.  The length of a file that is still open may not be on
	its disk yet: System 6 can lose the end of its own System file, and no longer starts.  See
	docs/features/COW.md.

	So when the user closes the window, the emulator calls FlushVol in the Mac, for each volume
	that is mounted.  It does so when an application asks for its next event: it isn't in the
	middle of anything then.  A Mac that is frozen, or shows a bomb, never asks, and its disks are
	better left alone.
*/
#pragma once

#include <cstdint>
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

/// Asks for it.  False if nothing is mounted, as after Shut Down.
bool RequestFlush();
FlushState GetFlushState();

/// Whether the processor must call FlushOnTrap()
extern bool g_isFlushWanted;

/// The processor is about to call the System, with the trap at pc.  If it has something else to
/// do, returns where; the registers are set.
std::optional<uint32_t> FlushOnTrap(uint16_t trap, uint32_t pc);

} // namespace guest
