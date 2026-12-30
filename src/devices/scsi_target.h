/*
	ScsiTarget: the seam between the NCR5380 bus model and a SCSI device.

	The bus (Ncr5380) owns registers, phases, arbitration/selection, the
	REQ/ACK handshake, pseudo-DMA and all messages.  A target only sees
	whole CDBs and whole data records, and answers with the next "step".
	Everything is synchronous and in emulated time.

	A target can be saved in the middle of a transfer: it keeps all its state,
	the buffer too, in one struct of plain data (docs/features/SNAPSHOTS.md).
*/
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace scsi
{
enum class Status : uint8_t
{
	Good = 0x00,
	CheckCondition = 0x02,
	Busy = 0x08
};

struct Step
{
	enum Kind : uint8_t
	{
		DataIn,		// the Mac reads `size` bytes of the buffer, then the bus calls dataInDone()
		DataOut,	// the Mac writes `size` bytes in the buffer, then the bus calls dataOutDone()
		StatusPhase // the bus sends `status`, then COMMAND COMPLETE
	} kind = StatusPhase;
	uint32_t size = 0;
	Status status = Status::Good;
};

class ScsiTarget
{
public:
	virtual ~ScsiTarget() = default;

	// CDB length for `opcode`, or 0 to use the standard length for its group.
	// Lets a target with vendor opcodes (e.g. 0x40, 0x80) say how long they are.
	virtual size_t cdbLength(uint8_t /*opcode*/) const { return 0; }
	// A complete CDB arrived.
	virtual Step command(uint8_t lun, std::span<const uint8_t> cdb) = 0;
	// One DataOut record has been received; may return another DataOut.
	virtual Step dataOutDone() = 0;
	// One DataIn record has been consumed; may return another DataIn.
	virtual Step dataInDone() { return {}; }
	// Where the bytes of a data step are, from the first one.  The bus asks again
	// for each byte and never keeps it, so it can be a plain array in the target's
	// state.  The target leaves it alone until the step is done, or the command is
	// ended by busReset() or abort().
	virtual std::span<uint8_t> buffer() = 0;

	// Called about a thousand times per second, for a device with something to watch
	virtual void tick() {}

	virtual void busReset() = 0;
	// The Mac starts again: for the devices too, as if they were switched on
	virtual void powerOn() { busReset(); }
	virtual void abort() {}
};
} // namespace scsi
