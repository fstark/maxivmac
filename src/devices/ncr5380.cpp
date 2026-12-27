/*
	NCR5380 SCSI bus controller

	The legacy stub (ncr5380_legacy.cpp) is adapted from "SCSI.c" in vMac by
	Philip Cummins; NCR5380 chip emulation by Yoav Shadmi, 1998.
*/

#include "devices/ncr5380.h"

#include <algorithm>

// The read bank of the legacy stub's register array; ncr5380_legacy.cpp has the rest.
static constexpr int scsiRd = 0;
static constexpr int scsiWr = 1;

Ncr5380::Ncr5380(Lines lines) : lines_(std::move(lines)) {}

/* Back to power on, except the levels of the IRQ and DRQ outputs, which only
   syncLines() changes, so that whoever listens knows. */
void Ncr5380::clearState()
{
	const bool irqOut = state_.irqOut;
	const bool drqOut = state_.drqOut;
	state_ = {};
	state_.irqOut = irqOut;
	state_.drqOut = drqOut;
}

void Ncr5380::reset()
{
	clearState();
	for (auto *t : targets_)
		if (t) t->busReset();
	syncLines();
}

uint8_t Ncr5380::read(uint8_t reg, bool dack)
{
	if (real_)
	{
		const uint8_t v = realRead(reg & 7, dack);
		syncLines();
		return v;
	}
	return state_.stub[(reg & 7) * 2 + scsiRd];
}

void Ncr5380::write(uint8_t reg, uint8_t v, bool dack)
{
	if (real_)
	{
		realWrite(reg & 7, v, dack);
		syncLines();
		return;
	}
	state_.stub[(reg & 7) * 2 + scsiWr] = v;
	legacyCheck();
}

/* ======================================================================
   Real bus model.  Register numbers (A0-A2):
	 read : 0 CSD  1 ICR  2 MR  3 TCR  4 CSBS  5 BSR  6 IDR  7 reset irq
	 write: 0 ODR  1 ICR  2 MR  3 TCR  4 SER   5 DMA tx 6 DMA tgt rx 7 DMA init rx
   ICR: 7 RST 6 AIP(r) 5 LA(r) 4 ACK 3 BSY 2 SEL 1 ATN 0 data bus enable
   MR : 6 target mode 2 monitor busy 1 DMA mode 0 arbitrate
   TCR: 2 MSG 1 C/D 0 I/O (expected phase)
   CSBS: 7 RST 6 BSY 5 REQ 4 MSG 3 C/D 2 I/O 1 SEL
   BSR: 7 end of DMA 6 DRQ 4 IRQ 3 phase match 2 busy error 1 ATN 0 ACK
   ====================================================================== */

namespace
{
constexpr uint8_t kIcrRst = 0x80, kIcrAip = 0x40, kIcrLa = 0x20, kIcrAck = 0x10, kIcrBsy = 0x08,
				  kIcrSel = 0x04, kIcrAtn = 0x02, kIcrData = 0x01;
constexpr uint8_t kMrDma = 0x02, kMrArb = 0x01, kMrMonBusy = 0x04;
constexpr uint8_t kBitIO = 1, kBitCD = 2, kBitMSG = 4;
} // namespace

void Ncr5380::attach(int id, scsi::ScsiTarget *t)
{
	if (id < 0 || id > 6) return;
	const bool dropped = state_.sel == id && targets_[id] != t;
	targets_[id] = t;
	bool any = false;
	for (const auto *p : targets_)
		any = any || p != nullptr;
	if (any != real_)
	{
		real_ = any;
		reset();
	}
	else if (dropped)
	{
		state_.req = state_.ackPending = state_.dmaActive = false;
		state_.sel = -1;
		setPhase(Phase::Free, false);
		syncLines();
	}
}

void Ncr5380::realBusReset()
{
	for (auto *t : targets_)
		if (t) t->busReset();
	/* the chip clears its registers on RST; only the interrupt latch and the
	   Assert RST bit itself survive (reset() is the power-on form) */
	clearState();
	state_.icr = kIcrRst;
	state_.irq = true; /* RST on the bus interrupts the initiator */
}

uint8_t Ncr5380::phaseBits() const
{
	switch (state_.phase)
	{
		case Phase::MsgOut:
			return kBitMSG | kBitCD;
		case Phase::Command:
			return kBitCD;
		case Phase::DataIn:
			return kBitIO;
		case Phase::Status:
			return kBitCD | kBitIO;
		case Phase::MsgIn:
			return kBitMSG | kBitCD | kBitIO;
		default:
			return 0; /* Free, Selected, DataOut */
	}
}

uint8_t Ncr5380::busData() const
{
	switch (state_.phase)
	{
		case Phase::DataIn:
			return state_.pos < state_.size ? targets_[state_.sel]->buffer()[state_.pos] : 0;
		case Phase::Status:
			return state_.status;
		case Phase::MsgIn:
			return 0; /* COMMAND COMPLETE */
		default:
			return (state_.aip || (state_.icr & kIcrData)) ? state_.odr : 0;
	}
}

bool Ncr5380::dmaRequest() const
{
	return state_.dmaActive && (state_.mr & kMrDma) && state_.req && phaseMatch();
}

void Ncr5380::setPhase(Phase p, bool req)
{
	const bool wasBusy = state_.phase != Phase::Free;
	state_.phase = p;
	state_.req = req;
	if (p == Phase::Free)
	{
		/* BSY dropped.  With MONITOR BUSY set the chip interrupts and ends DMA. */
		if (wasBusy && (state_.mr & kMrMonBusy))
		{
			state_.irq = state_.busyErr = true;
			state_.dmaActive = state_.sendEnded = false;
		}
		maybeArbitrate();
	}
}

/* Arbitration can only begin once the bus is free; the chip then drives
   BSY and its ID (ODR) onto the bus and reports AIP.  There is only one
   initiator on this bus, so nobody can beat us: LA always reads 0. */
void Ncr5380::maybeArbitrate()
{
	if (!(state_.mr & kMrArb) || state_.aip) return;
	if (state_.phase != Phase::Free || (state_.icr & kIcrBsy)) return;
	state_.aip = true;
}

void Ncr5380::checkSelect()
{
	if (state_.phase != Phase::Free) return;
	if (!(state_.icr & kIcrSel) || (state_.icr & kIcrBsy) || state_.aip) return;
	const uint8_t data = (state_.icr & kIcrData) ? state_.odr : 0;
	for (int id = 0; id < 7; id++)
	{
		if ((data & (1 << id)) && targets_[id])
		{
			state_.sel = id;
			state_.identified = false;
			state_.atnResume = false;
			setPhase(Phase::Selected, false); /* target asserts BSY */
			return;
		}
	}
	/* Absent ID: nobody answers, BSY never rises, the driver times out. */
}

void Ncr5380::handleMessage(uint8_t m)
{
	if (m & 0x80)
	{
		state_.identified = true;
		state_.lun = m & 7;
	}
	else if (m == 0x06) /* ABORT */
	{
		targets_[state_.sel]->abort();
		setPhase(Phase::Free, false);
	}
	else if (m == 0x0C) /* BUS DEVICE RESET */
	{
		targets_[state_.sel]->busReset();
		setPhase(Phase::Free, false);
	}
	/* other messages (NOP etc.) are accepted and ignored */
}

/* Data: the bytes stay in the target's buffer, and the chip only counts them. */
void Ncr5380::startData(Phase p, uint32_t size)
{
	state_.size = size;
	state_.pos = 0;
	setPhase(p, true);
}

void Ncr5380::enterStep(const scsi::Step &first)
{
	scsi::Step s = first;
	scsi::ScsiTarget *t = targets_[state_.sel];
	for (int guard = 0; guard < 4096; guard++)
	{
		/* a target that asks for more than its buffer gets no more than that */
		const auto size = static_cast<uint32_t>(std::min<size_t>(s.size, t->buffer().size()));
		switch (s.kind)
		{
			case scsi::Step::DataIn:
				if (size == 0)
				{
					s = t->dataInDone();
					continue;
				}
				startData(Phase::DataIn, size);
				return;
			case scsi::Step::DataOut:
				if (size == 0)
				{
					s = t->dataOutDone();
					continue;
				}
				startData(Phase::DataOut, size);
				return;
			case scsi::Step::StatusPhase:
				state_.status = static_cast<uint8_t>(s.status);
				setPhase(Phase::Status, true);
				return;
		}
	}
	/* Runaway target: terminate the command. */
	state_.status = static_cast<uint8_t>(scsi::Status::CheckCondition);
	setPhase(Phase::Status, true);
}

/* The length of a command, from its first byte.  Vendor-specific ones may have a
   length that only the target knows. */
uint8_t Ncr5380::commandLength(uint8_t opcode) const
{
	static constexpr uint8_t kByGroup[8] = {6, 10, 10, 6, 16, 12, 6, 6};
	const size_t own = targets_[state_.sel]->cdbLength(opcode);
	return own ? static_cast<uint8_t>(std::min(own, sizeof state_.cdb)) : kByGroup[opcode >> 5];
}

/* ACK asserted: the byte offered (or requested) in the current phase is
   transferred.  REQ drops. */
void Ncr5380::ackRise()
{
	if (!state_.req) return;
	switch (state_.phase)
	{
		case Phase::MsgOut:
			handleMessage(state_.odr);
			break;
		case Phase::Command:
			if (state_.cdbPos == 0) state_.cdbLen = commandLength(state_.odr);
			state_.cdb[state_.cdbPos++] = state_.odr;
			break;
		case Phase::DataOut:
			if (state_.pos < state_.size) targets_[state_.sel]->buffer()[state_.pos++] = state_.odr;
			break;
		case Phase::DataIn:
			state_.pos++;
			break;
		default:
			break;
	}
	state_.req = false;
	state_.ackPending = true;
}

/* ACK released: the target moves on and asserts REQ for the next byte or
   phase. */
void Ncr5380::ackFall()
{
	if (!state_.ackPending) return;
	state_.ackPending = false;
	scsi::ScsiTarget *t = state_.sel >= 0 ? targets_[state_.sel] : nullptr;
	if (!t || state_.phase == Phase::Free) return;
	switch (state_.phase)
	{
		case Phase::MsgOut:
			if (state_.icr & kIcrAtn)
				state_.req = true; /* more message bytes */
			else if (state_.atnResume)
			{
				/* Message sent in answer to ATN: carry on where we were. */
				state_.atnResume = false;
				setPhase(state_.resumePhase, true);
			}
			else
				setPhase(Phase::Command, true); // no byte of it yet, since the selection
			break;
		case Phase::Command:
			if (state_.cdbPos < state_.cdbLen)
				state_.req = true;
			else
			{
				const uint8_t lun = state_.identified ? state_.lun : state_.cdb[1] >> 5;
				enterStep(t->command(lun, {state_.cdb, state_.cdbPos}));
			}
			break;
		case Phase::DataOut:
			if (state_.pos < state_.size)
				state_.req = true;
			else
				enterStep(t->dataOutDone());
			break;
		case Phase::DataIn:
			if (state_.pos < state_.size)
				state_.req = true;
			else
				enterStep(t->dataInDone());
			break;
		case Phase::Status:
			setPhase(Phase::MsgIn, true);
			break;
		case Phase::MsgIn:
			setPhase(Phase::Free, false);
			state_.sel = -1;
			break;
		default:
			break;
	}
	/* ATN held while the target is about to ask for the next COMMAND, DATA or
	   STATUS byte: go to MESSAGE OUT first (SCSI-2 6.1.9), then resume. */
	if ((state_.icr & kIcrAtn) && state_.req && !state_.atnResume &&
		(state_.phase == Phase::Command || state_.phase == Phase::DataIn ||
		 state_.phase == Phase::DataOut || state_.phase == Phase::Status))
	{
		state_.resumePhase = state_.phase;
		state_.atnResume = true;
		setPhase(Phase::MsgOut, true);
	}
}

/* Register 4 read: the current SCSI bus status */
uint8_t Ncr5380::busStatus() const
{
	const bool bsy = state_.phase != Phase::Free || (state_.icr & kIcrBsy) || state_.aip;
	uint8_t v = state_.icr & kIcrRst;
	if (bsy) v |= 0x40;
	if (state_.req) v |= 0x20;
	v |= static_cast<uint8_t>(phaseBits() << 2);
	if (state_.icr & kIcrSel) v |= 0x02;
	return v;
}

/* Register 5 read: the Bus and Status register */
uint8_t Ncr5380::busAndStatus() const
{
	uint8_t v = 0;
	if (state_.endDma) v |= 0x80;
	if (drq()) v |= 0x40;
	if (state_.irq) v |= 0x10;
	if (phaseMatch()) v |= 0x08;
	if (state_.busyErr) v |= 0x04;
	if (state_.icr & kIcrAtn) v |= 0x02;
	if (state_.icr & kIcrAck) v |= 0x01;
	return v;
}

void Ncr5380::writeInitiatorCommand(uint8_t v)
{
	const uint8_t old = state_.icr;
	state_.icr = v & ~(kIcrAip | kIcrLa);
	if ((v & kIcrRst) && !(old & kIcrRst))
	{
		realBusReset();
		return;
	}
	if (!(old & kIcrAck) && (v & kIcrAck)) ackRise();
	if ((old & kIcrAck) && !(v & kIcrAck)) ackFall();
	if (state_.phase == Phase::Selected && !(v & kIcrSel))
	{
		state_.cdbPos = 0;
		setPhase((v & kIcrAtn) ? Phase::MsgOut : Phase::Command, true);
	}
	checkSelect();
}

void Ncr5380::writeMode(uint8_t v)
{
	const uint8_t old = state_.mr;
	state_.mr = v;
	if ((v & kMrArb) && !(old & kMrArb)) maybeArbitrate();
	if (!(v & kMrArb)) state_.aip = false;
	if (!(v & kMrDma)) state_.dmaActive = state_.endDma = state_.sendEnded = false;
	checkSelect();
}

// The chip's read registers, one case per register number, as the data sheet
// lists them.
uint8_t Ncr5380::realRead(uint8_t reg, bool dack)
{
	/* /DACK selects the data register and ignores A0-A2: on the real chip a
	   pseudo-DMA read is the input data register whatever register number the
	   address decodes to. */
	if (dack)
	{
		reg = 0;
		state_.sendEnded = false;
	}
	switch (reg)
	{
		case 0:
		case 6:
			if (dack && dmaRequest() && (phaseBits() & kBitIO))
			{
				const uint8_t b = busData();
				ackRise();
				ackFall();
				return b;
			}
			return busData();
		case 1:
			return (state_.icr & ~(kIcrAip | kIcrLa)) | (state_.aip ? kIcrAip : 0);
		case 2:
			return state_.mr;
		case 3:
			return state_.tcr;
		case 4:
			return busStatus();
		case 5:
			return busAndStatus();
		case 7: /* reading resets parity / interrupt / busy-error state */
			state_.irq = state_.busyErr = false;
			return 0;
		default:
			return 0;
	}
}

/* Evaluate DMA phase mismatch, then drive the IRQ/DRQ output lines. */
void Ncr5380::syncLines()
{
	/* A phase mismatch (REQ asserted for a phase other than TCR's) while a
	   DMA transfer is running ends the DMA and raises an interrupt.  After a
	   send, the chip has already asked for the next byte, and DRQ stays: the ROM
	   of the Plus waits for it.  After a receive, the last byte was taken.
	   MAME's ncr5380.cpp explains it, from the design manual SP-1051, 6.7. */
	if (state_.dmaActive && (state_.mr & kMrDma) && state_.req && !phaseMatch())
	{
		state_.dmaActive = false;
		state_.endDma = true;
		state_.irq = true;
		state_.sendEnded = !(state_.tcr & kBitIO);
	}
	const bool drq = this->drq();
	if (state_.irq != state_.irqOut)
	{
		state_.irqOut = state_.irq;
		if (lines_.irq) lines_.irq(state_.irqOut);
	}
	if (drq != state_.drqOut)
	{
		state_.drqOut = drq;
		if (lines_.drq) lines_.drq(state_.drqOut);
	}
}

// The chip's write registers, one case per register number, as the data sheet
// lists them.
void Ncr5380::realWrite(uint8_t reg, uint8_t v, bool dack)
{
	if (dack) /* pseudo-DMA write: output data register, A0-A2 ignored */
	{
		reg = 0;
		state_.sendEnded = false;
	}
	switch (reg)
	{
		case 0:
			state_.odr = v;
			if (dack && dmaRequest() && !(phaseBits() & kBitIO))
			{
				ackRise();
				ackFall();
			}
			break;
		case 1:
			writeInitiatorCommand(v);
			break;
		case 2:
			writeMode(v);
			break;
		case 3:
			state_.tcr = v & 0x0F;
			break;
		case 4:
			break; // select enable: nothing on this bus reselects
		case 5:
		case 6:
		case 7:
			if (state_.mr & kMrDma)
			{
				state_.dmaActive = true;
				state_.endDma = state_.sendEnded = false;
			}
			break;
		default:
			break;
	}
}
