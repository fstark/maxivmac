/*
	The NCR5380 stub from the original Mini vMac code, used while no SCSI target
	is attached.  Adapted from "SCSI.c" in vMac by Philip Cummins; NCR5380 chip
	emulation by Yoav Shadmi, 1998.  Kept bit for bit; the real bus model is in
	ncr5380.cpp.
*/

#include "devices/ncr5380.h"

#define scsiRd 0x00
#define scsiWr 0x01

#define sCDR 0x00	 /* current scsi data register  (r/o) */
#define sODR 0x00	 /* output data register        (w/o) */
#define sICR 0x02	 /* initiator command register  (r/w) */
#define sMR 0x04	 /* mode register               (r/w) */
#define sTCR 0x06	 /* target command register     (r/w) */
#define sCSR 0x08	 /* current SCSI bus status     (r/o) */
#define sSER 0x08	 /* select enable register      (w/o) */
#define sBSR 0x0A	 /* bus and status register     (r/o) */
#define sDMAtx 0x0A	 /* start DMA send              (w/o) */
#define sIDR 0x0C	 /* input data register         (r/o) */
#define sTDMArx 0x0C /* start DMA target receive    (w/o) */
#define sRESET 0x0E	 /* reset parity/interrupt      (r/o) */
#define sIDMArx 0x0E /* start DMA initiator receive (w/o) */

/* Reset all NCR5380 registers to post-RST defaults and tell the host
   (via the onStubReset hook) that a reset occurred. */
void Ncr5380::legacyBusReset()
{
	state_.stub[scsiRd + sCDR] = 0;
	state_.stub[scsiWr + sODR] = 0;
	state_.stub[scsiRd + sICR] = 0x80;
	state_.stub[scsiWr + sICR] &= 0x80;
	state_.stub[scsiRd + sMR] &= 0x40;
	state_.stub[scsiWr + sMR] &= 0x40;
	state_.stub[scsiRd + sTCR] = 0;
	state_.stub[scsiWr + sTCR] = 0;
	state_.stub[scsiRd + sCSR] = 0x80;
	state_.stub[scsiWr + sSER] = 0;
	state_.stub[scsiRd + sBSR] = 0x10;
	state_.stub[scsiWr + sDMAtx] = 0;
	state_.stub[scsiRd + sIDR] = 0;
	state_.stub[scsiWr + sTDMArx] = 0;
	state_.stub[scsiRd + sRESET] = 0;
	state_.stub[scsiWr + sIDMArx] = 0;

	/* The missing piece of the puzzle.. :) */
	if (lines_.onStubReset) lines_.onStubReset();
}

/* Run the NCR5380 state machine: handle arbitration, selection,
   and bus-free phases based on written register values. */
void Ncr5380::legacyCheck()
{
	/*
		The arbitration select/reselect scenario
		[stub.. doesn't really work...]
	*/
	if ((state_.stub[scsiWr + sODR] >> 7) == 1)
	{
		/* Check if the Mac tries to be an initiator */
		if ((state_.stub[scsiWr + sMR] & 1) == 1)
		{
			/* the Mac set arbitration in progress */
			/*
				stub! tell the mac that there
				is arbitration in progress...
			*/
			state_.stub[scsiRd + sICR] |= 0x40;
			/* ... that we didn't lose arbitration ... */
			state_.stub[scsiRd + sICR] &= ~0x20;
			/*
				... and that there isn't a higher priority ID present...
			*/
			state_.stub[scsiRd + sCDR] = 0x00;

			/*
				... the arbitration and selection/reselection is
				complete. the initiator tries to connect to the SCSI
				device, fails and returns after timeout.
			*/
		}
	}

	/* check the chip registers, AS SET BY THE CPU */
	if ((state_.stub[scsiWr + sICR] >> 7) == 1)
	{
		/* Check Assert RST */
		legacyBusReset();
	}
	else
	{
		state_.stub[scsiRd + sICR] &= ~0x80;
		state_.stub[scsiRd + sCSR] &= ~0x80;
	}

	if ((state_.stub[scsiWr + sICR] >> 2) == 1)
	{
		/* Check Assert SEL */
		state_.stub[scsiRd + sCSR] |= 0x02;
		state_.stub[scsiRd + sBSR] = 0x10;
	}
	else
	{
		state_.stub[scsiRd + sCSR] &= ~0x02;
	}
}
