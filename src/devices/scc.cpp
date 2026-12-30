/*
	Serial Communications Controller EMulated DEVice

	Based on a version with additions for LocalTalk networking support,
		Copyright 2011-2012, Michael Fort.
		The LocalTalk code itself was removed from maxivmac; it can be
		found in the original sources (branch origin/reference,
		src/SCCEMDEV.c and src/LTOVR*.h).

	-- original description: --

	Emulates the Z8530 SCC found in the Mac Plus.
		But only the minimum amount needed to emulate
		normal operation in a Mac Plus with nothing
		connected to the serial ports.
		(and not even that much is complete yet)

	This code adapted from "s_scc.c" in vMac by Philip Cummins.
	With additional code by Weston Pawlowski from the Windows
	port of vMac.

	Further information was found in the
	"Zilog SCC/ESCC User's Manual".
*/

#include "core/common.h"

#include "devices/scc.h"
#include "devices/serial_backend.h"
#include "core/wire_bus.h"
#include "core/rig.h"
#include "core/abnormal_ids.h"

/* Serial backends — one per channel (0 = A/modem, 1 = B/printer). */
static std::unique_ptr<SerialBackend> s_serialBackend[2];

/* Global singleton */

/*
	REPORT_ABNORMAL_ID unused 0x074D - 0x07FF
*/

#include "core/diag.h"

#define SER_LOG(fmt, ...) DIAG(SER, fmt "\n", ##__VA_ARGS__)

/* Just to make things a little easier */

/* SCC Interrupts */
#define SCC_A_Rx 8		 /* Rx Char Available */
#define SCC_A_Rx_Spec 7	 /* Rx Special Condition */
#define SCC_A_Tx_Empty 6 /* Tx Buffer Empty */
#define SCC_A_Ext 5		 /* External/Status Change */
#define SCC_B_Rx 4		 /* Rx Char Available */
#define SCC_B_Rx_Spec 3	 /* Rx Special Condition */
#define SCC_B_Tx_Empty 2 /* Tx Buffer Empty */
#define SCC_B_Ext 1		 /* External/Status Change */

struct Channel_Ty
{
	bool TxEnable;
	bool RxEnable;
	bool TxIE; /* Transmit Interrupt Enable */
	bool TxUnderrun;
	bool SyncHunt;
	bool TxIP; /* Transmit Interrupt Pending */
	uint8_t RxBuff;
	/*
		TxBufferEmpty: true when the transmit buffer is empty.
		Without a serial backend this is always true.
	*/
	bool TxBufferEmpty;
	uint8_t RxIntMode;
	bool FirstChar;
	bool RxChrAvail;
};

struct SCC_Ty
{
	Channel_Ty a[2]; /* 0 = channel A, 1 = channel B */
	int SCC_Interrupt_Type;
	int PointerBits;
	uint8_t InterruptVector;
	bool MIE; /* master interrupt enable */
};

static SCC_Ty s_scc;

bool SCCDevice::interruptsEnabled()
{
	return s_scc.MIE;
}

/* ---- */

/* Function used to update the interrupt state of the SCC */
static void CheckSCCInterruptFlag()
{
	uint8_t NewSCCInterruptRequest;

	/* --- Channel A receive interrupts (serial backend) --- */
	bool ReceiveAInterrupt = false;
	bool RxSpclAInterrupt = false;

	if (s_serialBackend[0])
	{
		switch (s_scc.a[0].RxIntMode)
		{
			case 0:
				break;
			case 1:
				if (s_scc.a[0].RxChrAvail && s_scc.a[0].FirstChar) ReceiveAInterrupt = true;
				break;
			case 2:
				if (s_scc.a[0].RxChrAvail) ReceiveAInterrupt = true;
				break;
			case 3:
				break;
		}
	}

	/* --- Channel B receive interrupts (serial backend) --- */
	bool ReceiveBInterrupt = false;
	bool RxSpclBInterrupt = false;

	if (s_serialBackend[1])
	{
		switch (s_scc.a[1].RxIntMode)
		{
			case 0:
				RxSpclBInterrupt = false;
				break;
			case 1:
				if (s_scc.a[1].RxChrAvail && s_scc.a[1].FirstChar) ReceiveBInterrupt = true;
				break;
			case 2:
				if (s_scc.a[1].RxChrAvail) ReceiveBInterrupt = true;
				break;
			case 3:
				break;
		}
	}

	/* Master Interrupt Enable */
	if (!s_scc.MIE)
	{
		s_scc.SCC_Interrupt_Type = 0;
	}
	else
		/* Z8530 priority: A Rx > A Tx > B Rx > B Tx */
		if (ReceiveAInterrupt)
		{
			s_scc.SCC_Interrupt_Type = SCC_A_Rx;
		}
		else if (RxSpclAInterrupt)
		{
			s_scc.SCC_Interrupt_Type = SCC_A_Rx_Spec;
		}
		else if (s_scc.a[0].TxIP && s_scc.a[0].TxIE)
		{
			s_scc.SCC_Interrupt_Type = SCC_A_Tx_Empty;
		}
		else if (ReceiveBInterrupt)
		{
			s_scc.SCC_Interrupt_Type = SCC_B_Rx;
		}
		else if (RxSpclBInterrupt)
		{
			s_scc.SCC_Interrupt_Type = SCC_B_Rx_Spec;
		}
		else if (s_scc.a[1].TxIP && s_scc.a[1].TxIE)
		{
			s_scc.SCC_Interrupt_Type = SCC_B_Tx_Empty;
		}
		else
		{
			s_scc.SCC_Interrupt_Type = 0;
		}

	NewSCCInterruptRequest = (s_scc.SCC_Interrupt_Type != 0) ? 1 : 0;
	if (NewSCCInterruptRequest != SCCInterruptRequest)
	{
		g_wires.set(Wire_SCCInterruptRequest, NewSCCInterruptRequest);
	}
}

static void SCC_InitChannel(int chan)
{
	/* anything not done by ResetChannel */

	s_scc.a[chan].SyncHunt = true;
}

/* Clear all per-channel register state to post-reset defaults. */
static void SCC_ResetChannel(int chan)
{
	/* RR 0 */
	s_scc.a[chan].RxBuff = 0;
	s_scc.a[chan].RxChrAvail = false;
	s_scc.a[chan].TxBufferEmpty = true;
	s_scc.a[chan].TxUnderrun = true;
	s_scc.a[chan].RxIntMode = 0;
	s_scc.a[chan].FirstChar = false;
	s_scc.a[chan].TxIP = false;

	s_scc.a[chan].TxEnable = false;
	s_scc.a[chan].RxEnable = false;
	s_scc.a[chan].TxIE = false;

	s_scc.PointerBits = 0;
}

/* Reset all SCC state: clear interrupt vector, pointer bits, and
   reinitialise both channels to power-on defaults. */
void SCCDevice::reset()
{
	g_wires.set(Wire_VIA1_iA7_SCCwaitrq, 1);

	s_scc.SCC_Interrupt_Type = 0;

	g_wires.set(Wire_SCCInterruptRequest, 0);
	s_scc.PointerBits = 0;
	s_scc.MIE = false;
	s_scc.InterruptVector = 0;

	SCC_InitChannel(1);
	SCC_InitChannel(0);

	SCC_ResetChannel(1);
	SCC_ResetChannel(0);
}

static uint8_t SCC_GetRR0(int chan)
{
	/* happens on boot always */

	return 0 | (s_scc.a[chan].TxUnderrun ? (1 << 6) : 0) | (s_scc.a[chan].SyncHunt ? (1 << 4) : 0) |
		   (s_scc.a[chan].TxBufferEmpty ? (1 << 2) : 0) |
		   (s_scc.a[chan].RxChrAvail ? (1 << 0) : 0)
		   /* When a serial backend is attached, assert DCD (bit 3)
			  and CTS (bit 5) so guest software sees a connected device. */
		   | (s_serialBackend[chan] ? ((1 << 5) | (1 << 3)) : 0);
}

static uint8_t SCC_GetRR1(int chan)
{
	/* happens in MacCheck */

	uint8_t value;
	UNUSED(chan);

	value = (1 << 2) | (1 << 1) | (1 << 0);

	return value;
}

static uint8_t SCC_GetRR2(int chan)
{
	/* happens in MacCheck */
	/* happens in Print to ImageWriter */

	uint8_t value = s_scc.InterruptVector;

	if (0 != chan)
	{ /* B Channel */
		{
			/* Status Low */
			value = value & ((1 << 0) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7));

			switch (s_scc.SCC_Interrupt_Type)
			{
				case SCC_A_Rx:
					value |= (1 << 3) | (1 << 2);
					break;

				case SCC_A_Rx_Spec:
					value |= (1 << 3) | (1 << 2) | (1 << 1);
					break;

				case SCC_A_Tx_Empty:
					value |= (1 << 3);
					break;

				case SCC_A_Ext:
					value |= (1 << 3) | (1 << 1);
					break;

				case SCC_B_Rx:
					value |= (1 << 2);
					break;

				case SCC_B_Rx_Spec:
					value |= (1 << 2) | (1 << 1);
					break;

				case SCC_B_Tx_Empty:
					value |= 0;
					break;

				case SCC_B_Ext:
					value |= (1 << 1);
					break;

				default:
					value |= (1 << 2) | (1 << 1);
					break;
			}
		}

		/* s_scc.SCC_Interrupt_Type = 0; */
	}

	return value;
}

/* What interrupts, on channel A only.  The PowerBook 100 looks there first, as its sound shares
   the level of this interrupt.  Only the most urgent one is there: the Mac looks again after it. */
static uint8_t SCC_GetRR3(int chan)
{
	if (chan != 0) return 0;
	switch (s_scc.SCC_Interrupt_Type)
	{
		case SCC_A_Rx:
		case SCC_A_Rx_Spec: return 1 << 5;
		case SCC_A_Tx_Empty: return 1 << 4;
		case SCC_A_Ext: return 1 << 3;
		case SCC_B_Rx:
		case SCC_B_Rx_Spec: return 1 << 2;
		case SCC_B_Tx_Empty: return 1 << 1;
		case SCC_B_Ext: return 1 << 0;
		default: return 0;
	}
}

static uint8_t SCC_GetRR8(int chan)
{
	uint8_t value = 0;

	/* Receive Buffer */
	/* happens on boot with appletalk on */
	if (s_scc.a[chan].RxEnable)
	{
		if (s_serialBackend[chan] && s_scc.a[chan].RxChrAvail)
		{
			/* Serial backend path: return buffered byte */
			value = s_scc.a[chan].RxBuff;
			s_scc.a[chan].RxChrAvail = false;
			s_scc.a[chan].FirstChar = false;

			/* Immediately refill from backend so the next read
			   doesn't have to wait for the 1/60s serialTick(). */
			if (s_serialBackend[chan]->rxReady())
			{
				s_scc.a[chan].RxBuff = s_serialBackend[chan]->rxByte();
				s_scc.a[chan].RxChrAvail = true;
			}

			CheckSCCInterruptFlag();
		}
		else
			/* Rx Enable */
			if (!g_rig->config().isSEOrLater())
			{
				REPORT_ABNORMAL_ID(AbnormalID::kSCC_read_rr8_when_RxEnable,
								   "read rr8 when RxEnable");
			}

		/* Input 1 byte from Modem Port/Printer into Data */
	}
	else
	{
		/* happens on boot with appletalk on */
	}

	return value;
}

static uint8_t SCC_GetRR10(int chan)
{
	/* happens on boot with appletalk on */

	uint8_t value = 0;
	UNUSED(chan);

	return value;
}

static uint8_t SCC_GetRR12(int chan)
{
	uint8_t value = 0;

	UNUSED(chan);
	REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_12, "RR 12");

	return value;
}

static uint8_t SCC_GetRR13(int chan)
{
	uint8_t value = 0;

	UNUSED(chan);
	REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_13, "RR 13");

	return value;
}

static uint8_t SCC_GetRR15(int chan)
{
	uint8_t value = 0;

	UNUSED(chan);
	REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_15, "RR 15");

	return value;
}

static void SCC_PutWR0(uint8_t Data, int chan)
/*
	"CRC initialize, initialization commands for the various modes,
	Register Pointers"
*/
{
	switch ((Data >> 6) & 3)
	{
		case 1:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_Reset_Rx_CRC_Checker, "Reset Rx CRC Checker");
			break;
		case 2:
			/* happens on boot with appletalk on */
			break;
		case 3:
			/* happens on boot with appletalk on */
			break;
		case 0:
		default:
			/* Null Code */
			break;
	}
	s_scc.PointerBits = Data & 0x07;
	switch ((Data >> 3) & 7)
	{
		case 1: /* Point High */
			s_scc.PointerBits |= 8;
			break;
		case 2:
			/* happens on boot always */
			s_scc.a[chan].SyncHunt = false;
			break;
		case 3:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_Send_Abort_SDLC, "Send Abort (SDLC)");
			break;
		case 4:
			/* happens in MacCheck */
			break;
		case 5:
			/* happens in MacCheck */
			/* happens in Print to ImageWriter */
			s_scc.a[chan].TxIP = false;
			CheckSCCInterruptFlag();
			break;
		case 6:
			/* happens on boot with appletalk on */
			break;
		case 7:
			/* happens in "Network Watch" program (Cayman Systems) */
			break;
		case 0:
		default:
			/* Null Code */
			break;
	}
}

static void SCC_PutWR1(uint8_t Data, int chan)
/*
	"Transmit/Receive interrupt and data transfer mode definition"
*/
{
	{
		bool NewTxIE = (Data & (1 << 1)) != 0;
		if (s_scc.a[chan].TxIE != NewTxIE)
		{
			/* happens in MacCheck */
			/* happens in Print to ImageWriter */
			s_scc.a[chan].TxIE = NewTxIE;
			CheckSCCInterruptFlag();
		}
	}

	{
		uint8_t NewRxIntMode = (Data >> 3) & 3;
		if (s_scc.a[chan].RxIntMode != NewRxIntMode)
		{
			s_scc.a[chan].RxIntMode = NewRxIntMode;

			switch (NewRxIntMode)
			{
				case 0:
					/* happens on boot always */
					break;
				case 1:
					s_scc.a[chan].FirstChar = true;
					/* happens on boot with appletalk on */
					break;
				case 2:
					/* happens in MacCheck */
					/* happens in Print to ImageWriter */
					break;
				case 3:
					REPORT_ABNORMAL_ID(AbnormalID::kSCC_Rx_INT_on_special_condition_only,
									   "Rx INT on special condition only");
					break;
			}
		}
	}
}

static void SCC_PutWR2(uint8_t Data, int chan)
/* "Interrupt Vector (accessed through either channel)" */
{
	/*
		Only 1 interrupt vector for the SCC, which
		is stored in channels A and B. B is modified
		when read.
	*/

	/* happens on boot always */

	UNUSED(chan);

	if (s_scc.InterruptVector != Data)
	{
		s_scc.InterruptVector = Data;
	}
	if ((Data & (1 << 0)) != 0)
	{ /* interrupt vector 0 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_interrupt_vector_0, "interrupt vector 0");
	}
	if ((Data & (1 << 1)) != 0)
	{ /* interrupt vector 1 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_interrupt_vector_1, "interrupt vector 1");
	}
	if ((Data & (1 << 2)) != 0)
	{ /* interrupt vector 2 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_interrupt_vector_2, "interrupt vector 2");
	}
	if ((Data & (1 << 3)) != 0)
	{ /* interrupt vector 3 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_interrupt_vector_3, "interrupt vector 3");
	}
	if ((Data & (1 << 4)) != 0)
	{	/* interrupt vector 4 */
		/* happens on boot with appletalk on */
	}
	if ((Data & (1 << 5)) != 0)
	{	/* interrupt vector 5 */
		/* happens on boot with appletalk on */
	}
	if ((Data & (1 << 6)) != 0)
	{ /* interrupt vector 6 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_interrupt_vector_6, "interrupt vector 6");
	}
	if ((Data & (1 << 7)) != 0)
	{ /* interrupt vector 7 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_interrupt_vector_7, "interrupt vector 7");
	}
}

static void SCC_PutWR3(uint8_t Data, int chan)
/* "Receive parameters and control" */
{
	if ((Data & (1 << 5)) != 0)
	{ /* Auto Enables */
		/*
			use DCD input as receiver enable,
			and set RTS output when transmit buffer empty
		*/
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_Auto_Enables, "Auto Enables");
	}

	if ((Data & (1 << 4)) != 0)
	{ /* Enter Hunt Mode */
		/* happens on boot with appletalk on */
		if (!(s_scc.a[chan].SyncHunt))
		{
			s_scc.a[chan].SyncHunt = true;
		}
	}

	{
		bool NewRxEnable = (Data & (1 << 0)) != 0;
		if (s_scc.a[chan].RxEnable != NewRxEnable)
		{
			s_scc.a[chan].RxEnable = NewRxEnable;
			/* true on boot with appletalk on */
			/* true on Print to ImageWriter */
		}
	}
}

static void SCC_PutWR4(uint8_t Data, int chan)
/* "Transmit/Receive miscellaneous parameters and modes" */
{
	UNUSED(Data);
	UNUSED(chan);
}

static void SCC_PutWR5(uint8_t Data, int chan)
/* "Transmit parameters and controls" */
{
	/* happens on boot with appletalk on */
	/* happens in Print to ImageWriter */

	if ((Data & (1 << 2)) != 0)
	{ /* SDLC/CRC-16 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_SDLC_CRC_16, "SDLC/CRC-16");
	}

	{
		bool NewTxEnable = (Data & (1 << 3)) != 0;
		if (s_scc.a[chan].TxEnable != NewTxEnable)
		{
			s_scc.a[chan].TxEnable = NewTxEnable;

			/* set on boot with appletalk on */
			/* set in Print to ImageWriter */
		}
	}
}

static void SCC_PutWR6(uint8_t Data, int chan)
/* "Sync characters or SDLC address field" */
{
	/* happens on boot with appletalk on */

	UNUSED(Data);
	UNUSED(chan);
}

static void SCC_PutWR7(uint8_t Data, int chan)
/* "Sync character or SDLC flag" */
{
	/* happens on boot with appletalk on */

	UNUSED(Data);
	UNUSED(chan);
}

static void SCC_PutWR8(uint8_t Data, int chan)
/* "Transmit Buffer" */
{
	/* happens on boot with appletalk on */
	/* happens in Print to ImageWriter */

	if (s_scc.a[chan].TxEnable)
	{ /* Tx Enable */
		/* Output (Data) to Modem(B) or Printer(A) Port */

		if (s_serialBackend[chan])
		{
			SER_LOG("ch%d TX 0x%02X '%c'", chan, Data,
					(Data >= 0x20 && Data < 0x7F) ? (char)Data : '.');
			s_serialBackend[chan]->txByte(Data);
		}
		else
		{
			/* happens on boot with appletalk on */
			s_scc.a[chan].TxUnderrun = true; /* underrun ? */
		}

		s_scc.a[chan].TxIP = true;
		CheckSCCInterruptFlag();
	}
	else
	{
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_write_when_Transmit_Buffer_not_Enabled,
						   "write when Transmit Buffer not Enabled");
	}
}

static void SCC_PutWR9(uint8_t Data, int chan)
/*
	"Master interrupt control and reset
	(accessed through either channel)"
*/
{
	/* Only 1 WR9 in the SCC */

	UNUSED(chan);

	if ((Data & (1 << 0)) != 0)
	{ /* VIS */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_VIS, "VIS");
	}

	if ((Data & (1 << 2)) != 0)
	{ /* DLC */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_DLC, "DLC");
	}

	{
		bool NewMIE = (Data & (1 << 3)) != 0;
		/* has both values on boot always */
		if (s_scc.MIE != NewMIE)
		{
			s_scc.MIE = NewMIE;
			CheckSCCInterruptFlag();
		}
	}

	if ((Data & (1 << 4)) != 0)
	{ /* Status high/low */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_Status_high_low, "Status high/low");
	}
	if ((Data & (1 << 5)) != 0)
	{ /* WR9 b5 should be 0 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_WR9_b5_should_be_0, "WR9 b5 should be 0");
	}

	switch ((Data >> 6) & 3)
	{
		case 1:
			/* happens on boot always */
			SCC_ResetChannel(1);
			CheckSCCInterruptFlag();
			break;
		case 2:
			/* happens on boot always */
			SCC_ResetChannel(0);
			CheckSCCInterruptFlag();
			break;
		case 3:
			if (!g_rig->config().isSEOrLater())
			{
				REPORT_ABNORMAL_ID(AbnormalID::kSCC_SCC_Reset, "SCC_Reset");
			}
			g_rig->findDevice<SCCDevice>()->reset();
			CheckSCCInterruptFlag();
			break;
		case 0: /* No Reset */
		default:
			break;
	}
}

static void SCC_PutWR10(uint8_t Data, int chan)
/* "Miscellaneous transmitter/receiver control bits" */
{
	/* happens on boot with appletalk on */
	/* happens in Print to ImageWriter */

	UNUSED(chan);

	if ((Data & (1 << 0)) != 0)
	{ /* 6 bit/8 bit sync */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_6_bit_8_bit_sync, "6 bit/8 bit sync");
	}
	if ((Data & (1 << 1)) != 0)
	{ /* loop mode */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_loop_mode, "loop mode");
	}
	if ((Data & (1 << 2)) != 0)
	{ /* abort/flag on underrun */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_abort_flag_on_underrun, "abort/flag on underrun");
	}
	if ((Data & (1 << 3)) != 0)
	{ /* mark/flag idle */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_mark_flag_idle, "mark/flag idle");
	}
	if ((Data & (1 << 4)) != 0)
	{ /* go active on poll */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_go_active_on_poll, "go active on poll");
	}
}

static void SCC_PutWR11(uint8_t Data, int chan)
/* "Clock mode control" */
{
	/* happens on boot with appletalk on */
	/* happens in Print to ImageWriter */
	/* happens in MacCheck */

	UNUSED(chan);

	if ((Data & (1 << 2)) != 0)
	{
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_TRxC_O_I, "TRxC O/I");
	}

	if ((Data & (1 << 7)) != 0)
	{
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_RTxC_XTAL_NO_XTAL, "RTxC XTAL/NO XTAL");
	}
}

static void SCC_PutWR12(uint8_t Data, int chan)
/* "Lower byte of baud rate generator time constant" */
{
	/* happens on boot with appletalk on */
	/* happens in Print to ImageWriter */

	UNUSED(Data);
	UNUSED(chan);
}

static void SCC_PutWR13(uint8_t Data, int chan)
/* "Upper byte of baud rate generator time constant" */
{
	/* happens on boot with appletalk on */
	/* happens in Print to ImageWriter */

	UNUSED(Data);
	UNUSED(chan);
}

static void SCC_PutWR14(uint8_t Data, int chan)
/* "Miscellaneous control bits" */
{
	/* happens on boot with appletalk on */

	UNUSED(chan);

	if ((Data & (1 << 1)) != 0)
	{ /* BR generator source */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_BR_generator_source, "BR generator source");
	}
	if ((Data & (1 << 2)) != 0)
	{ /* DTR/request function */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_DTR_request_function, "DTR/request function");
	}
	if ((Data & (1 << 3)) != 0)
	{ /* auto echo */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_auto_echo, "auto echo");
	}
	if ((Data & (1 << 4)) != 0)
	{ /* local loopback */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_local_loopback, "local loopback");
	}

	switch ((Data >> 5) & 7)
	{
		case 1:
			/* happens on boot with appletalk on */
			break;
		case 2:
			/* happens on boot with appletalk on */
			/*
				should clear Bit 6 and Bit 7 of RR[10], but
				since these are never set, don't need
				to do anything
			*/
			break;
		case 3:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_disable_dpll, "disable dpll");
			/*
				should clear Bit 6 and Bit 7 of RR[10], but
				since these are never set, don't need
				to do anything
			*/
			break;
		case 4:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_set_source_br_generator,
							   "set source = br generator");
			break;
		case 5:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_set_source_RTxC, "set source = RTxC");
			break;
		case 6:
			/* happens on boot with appletalk on */
			break;
		case 7:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_set_NRZI_mode, "set NRZI mode");
			break;
		case 0: /* No Reset */
		default:
			break;
	}
}

static void SCC_PutWR15(uint8_t Data, int chan)
/* "External/Status interrupt control" */
{
	/* happens on boot always */

	UNUSED(chan);

	if ((Data & (1 << 0)) != 0)
	{ /* WR15 b0 should be 0 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_WR15_b0_should_be_0, "WR15 b0 should be 0");
	}
	if ((Data & (1 << 1)) != 0)
	{ /* zero count IE */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_zero_count_IE, "zero count IE");
	}
	if ((Data & (1 << 2)) != 0)
	{ /* WR15 b2 should be 0 */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_WR15_b2_should_be_0, "WR15 b2 should be 0");
	}

	if ((Data & (1 << 3)) == 0)
	{ /* DCD_IE */
		if (!g_rig->config().isSEOrLater())
		{
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_not_DCD_IE, "not DCD IE");
		}
	}

	if ((Data & (1 << 4)) != 0)
	{
		/* SYNC/HUNT IE */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_SYNC_HUNT_IE, "SYNC/HUNT IE");
	}

	if ((Data & (1 << 6)) != 0)
	{ /* Tx underrun/EOM IE */
		REPORT_ABNORMAL_ID(AbnormalID::kSCC_Tx_underrun_EOM_IE, "Tx underrun/EOM IE");
	}
}

static uint8_t SCC_GetReg(int chan, uint8_t SCC_Reg)
{
	uint8_t value;

	switch (SCC_Reg)
	{
		case 0:
			value = SCC_GetRR0(chan);
			break;
		case 1:
			value = SCC_GetRR1(chan);
			break;
		case 2:
			value = SCC_GetRR2(chan);
			break;
		case 3:
			value = SCC_GetRR3(chan);
			break;
		case 4:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_4, "RR 4"); /* same as RR0 */
			value = SCC_GetRR0(chan);
			break;
		case 5:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_5, "RR 5"); /* same as RR1 */
			value = SCC_GetRR1(chan);
			break;
		case 6:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_6, "RR 6"); /* same as RR2 */
			value = SCC_GetRR2(chan);
			break;
		case 7:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_7, "RR 7"); /* same as RR3 */
			value = SCC_GetRR3(chan);
			break;
		case 8:
			value = SCC_GetRR8(chan);
			break;
		case 9:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_9, "RR 9"); /* same as RR13 */
			value = SCC_GetRR13(chan);
			break;
		case 10:
			value = SCC_GetRR10(chan);
			break;
		case 11:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_11, "RR 11"); /* same as RR15 */
			value = SCC_GetRR15(chan);
			break;
		case 12:
			value = SCC_GetRR12(chan);
			break;
		case 13:
			value = SCC_GetRR13(chan);
			break;
		case 14:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_RR_14, "RR 14");
			value = 0;
			break;
		case 15:
			value = SCC_GetRR15(chan);
			break;
		default:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_unexpected_SCC_Reg_in_SCC_GetReg,
							   "unexpected SCC_Reg in SCC_GetReg");
			value = 0;
			break;
	}

	return value;
}

static void SCC_PutReg(uint8_t Data, int chan, uint8_t SCC_Reg)
{
	switch (SCC_Reg)
	{
		case 0:
			SCC_PutWR0(Data, chan);
			break;
		case 1:
			SCC_PutWR1(Data, chan);
			break;
		case 2:
			SCC_PutWR2(Data, chan);
			break;
		case 3:
			SCC_PutWR3(Data, chan);
			break;
		case 4:
			SCC_PutWR4(Data, chan);
			break;
		case 5:
			SCC_PutWR5(Data, chan);
			break;
		case 6:
			SCC_PutWR6(Data, chan);
			break;
		case 7:
			SCC_PutWR7(Data, chan);
			break;
		case 8:
			SCC_PutWR8(Data, chan);
			break;
		case 9:
			SCC_PutWR9(Data, chan);
			break;
		case 10:
			SCC_PutWR10(Data, chan);
			break;
		case 11:
			SCC_PutWR11(Data, chan);
			break;
		case 12:
			SCC_PutWR12(Data, chan);
			break;
		case 13:
			SCC_PutWR13(Data, chan);
			break;
		case 14:
			SCC_PutWR14(Data, chan);
			break;
		case 15:
			SCC_PutWR15(Data, chan);
			break;
		default:
			REPORT_ABNORMAL_ID(AbnormalID::kSCC_unexpected_SCC_Reg_in_SCC_PutReg,
							   "unexpected SCC_Reg in SCC_PutReg");
			break;
	}
}

uint32_t SCCDevice::access(uint32_t Data, bool WriteMem, uint32_t addr)
{
	uint8_t SCC_Reg;
	int chan = (~addr) & 1; /* 0=modem, 1=printer */
	if (((addr >> 1) & 1) == 0)
	{
		/* Channel Control */
		SCC_Reg = s_scc.PointerBits;
		s_scc.PointerBits = 0;
	}
	else
	{
		/* Channel Data */
		SCC_Reg = 8;
	}
	if (WriteMem)
	{
		SCC_PutReg(Data, chan, SCC_Reg);
	}
	else
	{
		Data = SCC_GetReg(chan, SCC_Reg);
	}

	return Data;
}

/* --- Serial backend support --- */

void SCCDevice::setBackend(int chan, std::unique_ptr<SerialBackend> backend)
{
	if (chan < 0 || chan > 1) return;
	s_serialBackend[chan] = std::move(backend);
}

void SCCDevice::serialTick()
{
	for (int chan = 0; chan < 2; ++chan)
	{
		if (!s_serialBackend[chan]) continue;

		s_serialBackend[chan]->poll();

		/* Deliver one received byte if the channel is ready. */
		if (s_scc.a[chan].RxEnable && !s_scc.a[chan].RxChrAvail && s_serialBackend[chan]->rxReady())
		{
			s_scc.a[chan].RxBuff = s_serialBackend[chan]->rxByte();
			s_scc.a[chan].RxChrAvail = true;
			SER_LOG("ch%d RX 0x%02X '%c' (RxIntMode=%d)", chan, s_scc.a[chan].RxBuff,
					(s_scc.a[chan].RxBuff >= 0x20 && s_scc.a[chan].RxBuff < 0x7F)
						? (char)s_scc.a[chan].RxBuff
						: '.',
					s_scc.a[chan].RxIntMode);
			CheckSCCInterruptFlag();
		}
	}
}