/*
	NCR5380 SCSI bus controller

	Self-contained (no dependency on the rig or on emulated memory) so
	that it can be linked into the unit-test binary.

	Register numbers are the chip's A0-A2 select lines (0..7).  Reads and
	writes of the same number address different registers, exactly as on
	the real chip.  `dack` is the pseudo-DMA /DACK line (Mac address bit
	A9); it is ignored by the legacy stub.

	The legacy register-array stub from the original Mini vMac code
	(Yoav Shadmi 1998 / Philip Cummins) is preserved bit-for-bit.
*/
#pragma once

#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>

#include "devices/scsi_target.h"

/* All that the chip remembers.  Plain data: copy it to save the chip, and put
   it back later, or in another chip with the same targets.  The bytes of a
   transfer are not here but in the buffer of the selected target, which belongs
   to the target's own state: the chip only knows how far it is. */
struct Ncr5380State
{
	enum class Phase : uint8_t
	{
		Free,
		Selected,
		MsgOut,
		Command,
		DataIn,
		DataOut,
		Status,
		MsgIn
	};

	// Registers
	uint8_t odr = 0, icr = 0, mr = 0, tcr = 0;
	bool aip = false;
	bool dmaActive = false;
	bool sendEnded = false; // the chip still asks for a byte that the target won't take
	bool irq = false, endDma = false, busyErr = false;
	bool irqOut = false, drqOut = false; // last levels sent to Lines

	// The bus, and the command being done
	Phase phase = Phase::Free;
	bool req = false, ackPending = false;
	int8_t sel = -1; // ID of the selected target
	bool identified = false;
	uint8_t lun = 0;
	bool atnResume = false;			 // MESSAGE OUT was entered because ATN was asserted
	Phase resumePhase = Phase::Free; // phase to return to afterwards
	uint8_t cdb[16] = {};
	uint8_t cdbPos = 0, cdbLen = 0;
	uint8_t status = 0;
	uint32_t pos = 0, size = 0; // DATA IN and OUT: next byte, and end, in the target's buffer

	// Registers of the legacy stub, by number: read, then write
	uint8_t stub[16] = {};
};
static_assert(std::is_trivially_copyable_v<Ncr5380State>);

class Ncr5380
{
public:
	struct Lines
	{
		std::function<void(bool)> irq;	   // IRQ output level changed
		std::function<void(bool)> drq;	   // DRQ output level changed
		std::function<void()> onStubReset; // RST asserted while the legacy stub answers
	};

	explicit Ncr5380(Lines lines = {});

	// Attach a target at SCSI ID 0..6 (non-owning; nullptr detaches).  ID 7
	// is the initiator and cannot be attached.  While no target is attached
	// the chip runs the legacy stub exactly as before.
	void attach(int id, scsi::ScsiTarget *t);
	bool hasTargets() const { return real_; }

	uint8_t read(uint8_t reg, bool dack);
	void write(uint8_t reg, uint8_t v, bool dack);
	void reset();

	// To save the chip and put it back, between two accesses.  Putting it back
	// doesn't call Lines: whoever listens to them has a state too.
	Ncr5380State &state() { return state_; }

private:
	using Phase = Ncr5380State::Phase;

	// ---- legacy stub ----
	void legacyBusReset();
	void legacyCheck();

	// ---- real bus (used only while a target is attached) ----
	uint8_t realRead(uint8_t reg, bool dack);
	void realWrite(uint8_t reg, uint8_t v, bool dack);
	uint8_t busStatus() const;
	uint8_t busAndStatus() const;
	void writeInitiatorCommand(uint8_t v);
	void writeMode(uint8_t v);
	void realBusReset();
	uint8_t phaseBits() const; // MSG<<2 | C/D<<1 | I/O of the current bus phase
	uint8_t busData() const;
	bool phaseMatch() const { return phaseBits() == (state_.tcr & 7); }
	bool dmaRequest() const;
	bool drq() const { return dmaRequest() || state_.sendEnded; }
	void ackRise();
	void ackFall();
	uint8_t commandLength(uint8_t opcode) const;
	void enterStep(const scsi::Step &s);
	void startData(Phase p, uint32_t size);
	void setPhase(Phase p, bool req);
	void checkSelect();
	void handleMessage(uint8_t m);
	void maybeArbitrate();
	void syncLines();

	void clearState();

	Ncr5380State state_;

	// Not in the state: how the Mac is built
	scsi::ScsiTarget *targets_[7] = {};
	bool real_ = false; // there is a target
	Lines lines_;
};
