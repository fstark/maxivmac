/*
	asked_disk.h — the volumes that the Mac knows, and the one it asks for

	With one drive, the Mac can need a disk that was ejected: "Please insert the disk".  It calls
	SysError with 30, and the variable ReqstVol is then the volume that it wants.  A few seconds
	later it can be another one.  See docs/features/DISK_BOX.md.
*/
#pragma once

#include "guest/guest_types.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace guest
{

/// The processor is about to call SysError
void NoteSystemError(uint16_t code);

/// What the Mac asked for since the last call: the address of a volume, or 0
GuestAddr TakeAskedVolume();

/// "You may now switch off your Macintosh safely": true once
bool TakeShutDown();

struct Volume
{
	GuestAddr address;
	uint16_t drive; // 0: its disk was ejected
	std::string name;
};
/// Nothing if its list can't be read now, as when it starts
std::optional<std::vector<Volume>> KnownVolumes();

/// It has a System, and opened its first program.  The ROM alone can already mount a volume.
bool HasOpenedProgram();

/// At a reset: the memory still says what was there before, until the ROM has checked it
void ForgetVolumes(uint8_t *ram);

} // namespace guest
