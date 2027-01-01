/*
	Real Time Clock EMulated DEVice

	Emulates the RTC found in the Mac Plus.

	This code adapted from "s_rtc.c" in vMac by Philip Cummins.
*/

#include "core/common.h"

#include "devices/via.h"

/* define _RTC_Debug */
#ifdef _RTC_Debug
#include <stdio.h>
#endif

#include "devices/rtc.h"
#include "devices/egret.h"
#include "devices/v8.h"
#include "devices/video.h"
#include "core/wire_bus.h"
#include "core/rig.h"
#include "core/abnormal_ids.h"

/* Global singleton */

/* All supported models (Plus through II) have XPRAM */
#define PARAMRAMSize std::tuple_size_v<Pram>

#define GROUP1_BASE 0x10
#define GROUP2_BASE 0x08

struct RTCState
{
	/* RTC VIA Flags */
	uint8_t WrProtect;
	uint8_t DataOut;
	uint8_t DataNextOut;

	/* RTC Data */
	uint8_t ShiftData;
	uint8_t Counter;
	uint8_t Mode;
	uint8_t SavedCmd;
	uint8_t Sector;

	/* RTC Registers */
	uint8_t Seconds_1[4];
	Pram PARAMRAM;
};

static RTCState s_rtc;
static uint32_t s_pramChanges = 0;

/* Of the Mac, or of what is emulated around it */
static void SetPramByte(uint8_t at, uint8_t value)
{
	if (s_rtc.PARAMRAM[at] == value) return;
	s_rtc.PARAMRAM[at] = value;
	s_pramChanges++;
}

void SetPramByteOfClock(uint8_t at, uint8_t value)
{
	SetPramByte(at, value);
}

uint32_t ClockSeconds()
{
	return static_cast<uint32_t>(s_rtc.Seconds_1[3]) << 24 | s_rtc.Seconds_1[2] << 16 |
		   s_rtc.Seconds_1[1] << 8 | s_rtc.Seconds_1[0];
}

void SetClockSeconds(uint32_t seconds)
{
	for (int i = 0; i < 4; i++)
		s_rtc.Seconds_1[i] = static_cast<uint8_t>(seconds >> (8 * i));
}

/* RTC Functions */

static uint32_t s_lastRealDate;


#ifndef TRACK_SPEED /* in 0..4 */
#define TRACK_SPEED 0
#endif

#ifndef ALARM_ON /* in 0..1 */
#define ALARM_ON 0
#endif

#ifndef DISK_CACHE_SZ /* in 1,2,3,4,6,8,12 */
/* actual cache size is DISK_CACHE_SZ * 32k */
/* 4 for compact Macs, 1 for Mac II (matches reference) */
#define DISK_CACHE_SZ (g_rig->config().hasIILayout() ? 1 : 4)
#endif

#ifndef STARTUP_DISK /* in 0..1 */
#define STARTUP_DISK 0
#endif

#ifndef DISK_CACHE_ON /* in 0..1 */
#define DISK_CACHE_ON 0
#endif

#ifndef MOUSE_SCALING_ON /* in 0..1 */
#define MOUSE_SCALING_ON 0
#endif

/* PRAM defaults — only used in this file */
#define SPEAKER_VOL 0x07
#define MenuBlink 0x03
#define AutoKeyThresh 0x06
#define AutoKeyRate 0x03
#define pr_HilColRed 0x0000
#define pr_HilColGreen 0x0000
#define pr_HilColBlue 0x0000

/* CaretBlinkTime: 8 for Mac II family, 3 for compact Macs (matches reference) */
#ifndef CaretBlinkTime
#define CaretBlinkTime (g_rig->config().hasIILayout() ? 0x08 : 0x03)
#endif

/* DoubleClickTime: 8 for Mac II family, 5 for compact Macs (matches reference) */
#ifndef DoubleClickTime
#define DoubleClickTime (g_rig->config().hasIILayout() ? 0x08 : 0x05)
#endif

#define prb_fontHi 0
#define prb_fontLo 2
#define prb_kbdPrintHi (AutoKeyRate + (AutoKeyThresh << 4))
#define prb_kbdPrintLo 0
#define prb_volClickHi (SPEAKER_VOL + (TRACK_SPEED << 3) + (ALARM_ON << 7))
#define prb_volClickLo (CaretBlinkTime + (DoubleClickTime << 4))
#define prb_miscHi DISK_CACHE_SZ
#define prb_miscLo                                                                                 \
	((MenuBlink << 2) + (STARTUP_DISK << 4) + (DISK_CACHE_ON << 5) + (MOUSE_SCALING_ON << 6))

extern void DumpRTC();

void DumpRTC()
{
	size_t Counter;

	dbglog_writeln("RTC Parameter RAM");
	for (Counter = 0; Counter < PARAMRAMSize; Counter++)
	{
		dbglog_writeNum(Counter);
		dbglog_writeCStr(", ");
		dbglog_writeHex(s_rtc.PARAMRAM[Counter]);
		dbglog_writeReturn();
	}
	dbglog_writeCStr("RTC Seconds: ");
	dbglog_writeHex((s_rtc.Seconds_1[3] << 24) | (s_rtc.Seconds_1[2] << 16) |
					(s_rtc.Seconds_1[1] << 8) | s_rtc.Seconds_1[0]);
	dbglog_writeReturn();
}

/*
   Initialize PRAM with model-specific defaults and
   set the clock from the host system date.
*/
/*
	The Mac is about to start.  Until the System has loaded 32-Bit QuickDraw, a Mac II can't draw in
	thousands or millions of colors: it stops at a gray screen.  And the card may have less memory, or
	a larger monitor, than when the mode was saved.  A real card sees to it in its PrimaryInit
	("Designing Cards and Drivers", 3rd edition, page 179).  Ours has none, so ask here for 256 colors
	at most.  The System then goes back to the mode that is saved on the disk, once SecondaryInit has
	shown it (video.cpp).
*/
void RTCDevice::reset()
{
	const MachineConfig &config = g_rig->config();
	if (!config.isIIFamily()) return;
	Vid_PrepareToStart(s_rtc.PARAMRAM[config.videoSizeInPRAM()]);
	const auto deepest = static_cast<uint8_t>(0x80 + Vid_DeepestIndexedDepth());
	if (s_rtc.PARAMRAM[config.videoModeInPRAM()] > deepest) SetPramByte(config.videoModeInPRAM(), deepest);
}

Pram CurrentPram()
{
	return s_rtc.PARAMRAM;
}

void SetPram(const Pram &pram)
{
	s_rtc.PARAMRAM = pram;
	if (auto *rtc = g_rig->findDevice<RTCDevice>()) rtc->reset();
}

uint32_t PramChanges()
{
	return s_pramChanges;
}

bool RTCDevice::init()
{
	uint32_t secs;

	s_rtc.Mode = s_rtc.ShiftData = s_rtc.Counter = 0;
	s_rtc.DataOut = s_rtc.DataNextOut = 0;
	s_rtc.WrProtect = false;

	secs = g_curMacDateInSeconds;
	s_lastRealDate = secs;

	s_rtc.Seconds_1[0] = secs & 0xFF;
	s_rtc.Seconds_1[1] = (secs & 0xFF00) >> 8;
	s_rtc.Seconds_1[2] = (secs & 0xFF0000) >> 16;
	s_rtc.Seconds_1[3] = (secs & 0xFF000000) >> 24;

	s_rtc.PARAMRAM.fill(0);

	s_rtc.PARAMRAM[0 + GROUP1_BASE] = 168; /* valid */

	if (g_rig->config().hasIILayout())
	{
		s_rtc.PARAMRAM[2 + GROUP1_BASE] = 1;
		/* node id hint for printer port (AppleTalk) */
	}

	s_rtc.PARAMRAM[3 + GROUP1_BASE] = 0x22;
	/*
		serial ports config bits: 4-7 A, 0-3 B
			useFree   0 Use undefined
			useATalk  1 AppleTalk
			useAsync  2 Async
			useExtClk 3 externally clocked
	*/

	s_rtc.PARAMRAM[4 + GROUP1_BASE] = 204; /* portA, high */
	s_rtc.PARAMRAM[5 + GROUP1_BASE] = 10;  /* portA, low */
	s_rtc.PARAMRAM[6 + GROUP1_BASE] = 204; /* portB, high */
	s_rtc.PARAMRAM[7 + GROUP1_BASE] = 10;  /* portB, low */
	s_rtc.PARAMRAM[13 + GROUP1_BASE] = prb_fontLo;
	s_rtc.PARAMRAM[14 + GROUP1_BASE] = prb_kbdPrintHi;
	if (g_rig->config().hasIILayout())
	{
		s_rtc.PARAMRAM[15 + GROUP1_BASE] = 1;
		/*
			printer, if any, connected to modem port
			because printer port used for appletalk.
		*/
	}

#if prb_volClickHi != 0
	s_rtc.PARAMRAM[0 + GROUP2_BASE] = prb_volClickHi;
#endif
	s_rtc.PARAMRAM[1 + GROUP2_BASE] = prb_volClickLo;
	s_rtc.PARAMRAM[2 + GROUP2_BASE] = prb_miscHi;
	s_rtc.PARAMRAM[3 + GROUP2_BASE] = prb_miscLo | ((0 != VMAC_SCREEN_DEPTH) ? 0x80 : 0x00);

	/* XPRAM: extended parameter ram signature */
	if (g_rig->config().hasIILayout())
	{
		s_rtc.PARAMRAM[12] = 0x4e;
		s_rtc.PARAMRAM[13] = 0x75;
		s_rtc.PARAMRAM[14] = 0x4d;
		s_rtc.PARAMRAM[15] = 0x63;
	}
	else
	{
		s_rtc.PARAMRAM[12] = 0x42;
		s_rtc.PARAMRAM[13] = 0x75;
		s_rtc.PARAMRAM[14] = 0x67;
		s_rtc.PARAMRAM[15] = 0x73;
	}

	const bool hasLongPram = g_rig->config().isSEFamily() || g_rig->config().hasIILayout() || g_rig->config().emPMU;
	if (hasLongPram)
	{
		s_rtc.PARAMRAM[0x01] = 0x80;
		s_rtc.PARAMRAM[0x02] = 0x4F;
	}
	if (g_rig->config().hasIILayout()) s_rtc.PARAMRAM[0x03] = 0x48;
	if (g_rig->config().isIIFamily())
	{
		/* video board id */
		const uint32_t at = g_rig->config().videoPramAt();
		s_rtc.PARAMRAM[at] = /* 0x42 */ 0x76;	  /* 'v' */
		s_rtc.PARAMRAM[at + 1] = /* 0x32 */ 0x4D; /* 'M' */
		/* boot mode = 0x80 + boot depth (cap at 8 bpp for direct modes) */
		uint8_t bootDepth = (VMAC_SCREEN_DEPTH >= 4) ? 3 : (uint8_t)VMAC_SCREEN_DEPTH;
		s_rtc.PARAMRAM[g_rig->config().videoModeInPRAM()] = 0x80 + bootDepth;
	}

	if (auto *v8 = rig_->findDevice<V8Device>())
	{
		/* What the ROM keeps about its own video: without it, it starts in black and white */
		constexpr uint8_t kVideoAt = 0x56;
		constexpr uint8_t kBoardOfLC = 0x29;
		s_rtc.PARAMRAM[kVideoAt + 1] = kBoardOfLC;
		s_rtc.PARAMRAM[kVideoAt + 2] = static_cast<uint8_t>(0x80 + VMAC_SCREEN_DEPTH);
		s_rtc.PARAMRAM[kVideoAt + 3] = static_cast<uint8_t>(0xA0 | v8->videoSetup());
		s_rtc.PARAMRAM[kVideoAt + 4] = v8->videoSetup();
	}

	if (g_rig->config().hasIILayout())
	{
		s_rtc.PARAMRAM[0x77] = 0x01;
	}
	if (g_rig->config().emPMU)
	{
		/* No sleep by itself while the charger is connected, and ours always is */
		constexpr uint8_t kStayAwake = 0x02;
		s_rtc.PARAMRAM[0x77] = kStayAwake;
	}

	if (hasLongPram)
	{
		/* start up disk (encoded how?) */
		s_rtc.PARAMRAM[0x78] = 0x00;
		s_rtc.PARAMRAM[0x79] = 0x01;
		s_rtc.PARAMRAM[0x7A] = 0xFF;
		s_rtc.PARAMRAM[0x7B] = 0xFE;
	}

	if (g_rig->config().hasIILayout())
	{
		s_rtc.PARAMRAM[0x80] = 0x09;
		s_rtc.PARAMRAM[0x81] = 0x80;
	}

	if (g_rig->config().hasIILayout())
	{

#define pr_HilColRedHi (pr_HilColRed >> 8)
#if 0 != pr_HilColRedHi
		s_rtc.PARAMRAM[0x82] = pr_HilColRedHi;
#endif
#define pr_HilColRedLo (pr_HilColRed & 0xFF)
#if 0 != pr_HilColRedLo
		s_rtc.PARAMRAM[0x83] = pr_HilColRedLo;
#endif

#define pr_HilColGreenHi (pr_HilColGreen >> 8)
#if 0 != pr_HilColGreenHi
		s_rtc.PARAMRAM[0x84] = pr_HilColGreenHi;
#endif
#define pr_HilColGreenLo (pr_HilColGreen & 0xFF)
#if 0 != pr_HilColGreenLo
		s_rtc.PARAMRAM[0x85] = pr_HilColGreenLo;
#endif

#define pr_HilColBlueHi (pr_HilColBlue >> 8)
#if 0 != pr_HilColBlueHi
		s_rtc.PARAMRAM[0x86] = pr_HilColBlueHi;
#endif
#define pr_HilColBlueLo (pr_HilColBlue & 0xFF)
#if 0 != pr_HilColBlueLo
		s_rtc.PARAMRAM[0x87] = pr_HilColBlueLo;
#endif
	}

	/* XPRAM: location data */
	do_put_mem_long(&s_rtc.PARAMRAM[0xE4], g_curMacLatitude);
	do_put_mem_long(&s_rtc.PARAMRAM[0xE8], g_curMacLongitude);
	do_put_mem_long(&s_rtc.PARAMRAM[0xEC], g_curMacDelta);

	DumpRTC();

	return true;
}

/*
	Advance the clock by at most one second per tick, with its interrupt: the
	guest counts interrupts to keep time, so after a pause or a host sleep it
	catches up at 60 times normal speed instead of staying behind.
*/
void RTCDevice::interrupt()
{
	uint32_t Seconds = 0;
	uint32_t NewRealDate = g_curMacDateInSeconds;
	int32_t DateDelta = static_cast<int32_t>(NewRealDate - s_lastRealDate);

	if (DateDelta < 0)
	{
		s_lastRealDate = NewRealDate; /* the host clock was set back: carry on from here */
	}
	else if (DateDelta > 0)
	{
		Seconds = (s_rtc.Seconds_1[3] << 24) + (s_rtc.Seconds_1[2] << 16) +
				  (s_rtc.Seconds_1[1] << 8) + s_rtc.Seconds_1[0];
		++Seconds;
		s_rtc.Seconds_1[0] = Seconds & 0xFF;
		s_rtc.Seconds_1[1] = (Seconds & 0xFF00) >> 8;
		s_rtc.Seconds_1[2] = (Seconds & 0xFF0000) >> 16;
		s_rtc.Seconds_1[3] = (Seconds & 0xFF000000) >> 24;

		++s_lastRealDate;

		if (auto *egret = rig_->findDevice<EgretDevice>())
			egret->secondNtfy();
		else if (auto *via1 = rig_->findDevice<VIA1Device>())
			via1->iCA2_PulseNtfy();
	}
}

void RTCDevice::updateAsleep()
{
	const auto passed = static_cast<int32_t>(g_curMacDateInSeconds - s_lastRealDate);
	s_lastRealDate = g_curMacDateInSeconds;
	if (passed > 0) SetClockSeconds(ClockSeconds() + static_cast<uint32_t>(passed));
}

static uint8_t RTC_Access_PRAM_Reg(uint8_t Data, bool WriteReg, uint8_t t)
{
	if (WriteReg)
	{
		if (!s_rtc.WrProtect)
		{
			SetPramByte(t, Data);
#ifdef _RTC_Debug
			printf("Writing Address %2x, Data %2x\n", t, Data);
#endif
		}
	}
	else
	{
		Data = s_rtc.PARAMRAM[t];
	}
	return Data;
}

static uint8_t RTC_Access_Reg(uint8_t Data, bool WriteReg, uint8_t TheCmd)
{
	uint8_t t = (TheCmd & 0x7C) >> 2;
	if (t < 8)
	{
		if (WriteReg)
		{
			if (!s_rtc.WrProtect)
			{
				s_rtc.Seconds_1[t & 0x03] = Data;
			}
		}
		else
		{
			Data = s_rtc.Seconds_1[t & 0x03];
		}
	}
	else if (t < 12)
	{
		Data = RTC_Access_PRAM_Reg(Data, WriteReg, (t & 0x03) + GROUP2_BASE);
	}
	else if (t < 16)
	{
		if (WriteReg)
		{
			switch (t)
			{
				case 12:
					break; /* Test Write, do nothing */
				case 13:
					s_rtc.WrProtect = (Data & 0x80) != 0;
					break; /* Write_Protect Register */
				default:
					REPORT_ABNORMAL_ID(AbnormalID::kRTC_Write_RTC_Reg_unknown,
									   "Write RTC Reg unknown");
					break;
			}
		}
		else
		{
			REPORT_ABNORMAL_ID(AbnormalID::kRTC_Read_RTC_Reg_unknown, "Read RTC Reg unknown");
		}
	}
	else
	{
		Data = RTC_Access_PRAM_Reg(Data, WriteReg, (t & 0x0F) + GROUP1_BASE);
	}
	return Data;
}

/*
	Process a complete RTC serial command.  Decodes standard
	and extended commands, then reads/writes the target
	register or PRAM byte.
*/
static void RTC_DoCmd()
{
	switch (s_rtc.Mode)
	{
		case 0: /* This Byte is a RTC Command */
			if ((s_rtc.ShiftData & 0x78) == 0x38)
			{ /* Extended Command */
				s_rtc.SavedCmd = s_rtc.ShiftData;
				s_rtc.Mode = 2;
#ifdef _RTC_Debug
				printf("Extended command %2x\n", s_rtc.ShiftData);
#endif
			}
			else
			{
				if ((s_rtc.ShiftData & 0x80) != 0x00)
				{ /* Read Command */
					s_rtc.ShiftData = RTC_Access_Reg(0, false, s_rtc.ShiftData);
					s_rtc.DataNextOut = 1;
				}
				else
				{ /* Write Command */
					s_rtc.SavedCmd = s_rtc.ShiftData;
					s_rtc.Mode = 1;
				}
			}
			break;
		case 1: /* This Byte is data for RTC Write */
			(void)RTC_Access_Reg(s_rtc.ShiftData, true, s_rtc.SavedCmd);
			s_rtc.Mode = 0;
			break;
		case 2: /* This Byte is rest of Extended RTC command address */
#ifdef _RTC_Debug
			printf("Mode 2 %2x\n", s_rtc.ShiftData);
#endif
			s_rtc.Sector = ((s_rtc.SavedCmd & 0x07) << 5) | ((s_rtc.ShiftData & 0x7C) >> 2);
			if ((s_rtc.SavedCmd & 0x80) != 0x00)
			{ /* Read Command */
				s_rtc.ShiftData = s_rtc.PARAMRAM[s_rtc.Sector];
				s_rtc.DataNextOut = 1;
				s_rtc.Mode = 0;
#ifdef _RTC_Debug
				printf("Reading X Address %2x, Data  %2x\n", s_rtc.Sector, s_rtc.ShiftData);
#endif
			}
			else
			{
				s_rtc.Mode = 3;
#ifdef _RTC_Debug
				printf("Writing X Address %2x\n", s_rtc.Sector);
#endif
			}
			break;
		case 3: /* This Byte is data for an Extended RTC Write */
			(void)RTC_Access_PRAM_Reg(s_rtc.ShiftData, true, s_rtc.Sector);
			s_rtc.Mode = 0;
			break;
	}
}

void RTCDevice::unEnabledChangeNtfy()
{
	if (RTCunEnabled)
	{
		/* abort anything going on */
		if (s_rtc.Counter != 0)
		{
#ifdef _RTC_Debug
			printf("aborting, %2x\n", s_rtc.Counter);
#endif
			REPORT_ABNORMAL_ID(AbnormalID::kRTC_RTC_aborting, "RTC aborting");
		}
		s_rtc.Mode = 0;
		s_rtc.DataOut = 0;
		s_rtc.DataNextOut = 0;
		s_rtc.ShiftData = 0;
		s_rtc.Counter = 0;
	}
}

void RTCDevice::clockChangeNtfy()
{
	if (!RTCunEnabled)
	{
		if (RTCclock)
		{
			s_rtc.DataOut = s_rtc.DataNextOut;
			s_rtc.Counter = (s_rtc.Counter - 1) & 0x07;
			if (s_rtc.DataOut)
			{
				g_wires.set(Wire_VIA1_iB0_RTCdataLine, (s_rtc.ShiftData >> s_rtc.Counter) & 0x01);
				/*
					should notify VIA if changed, so can check
					data direction
				*/
				if (s_rtc.Counter == 0)
				{
					s_rtc.DataNextOut = 0;
				}
			}
			else
			{
				s_rtc.ShiftData = (s_rtc.ShiftData << 1) | RTCdataLine;
				if (s_rtc.Counter == 0)
				{
					RTC_DoCmd();
				}
			}
		}
	}
}

void RTCDevice::dataLineChangeNtfy()
{
	if (s_rtc.DataOut)
	{
		if (!s_rtc.DataNextOut)
		{
			/*
				ignore. The g_rom doesn't read from the RTC the
				way described in the Hardware Reference.
				It reads the data after setting the clock to
				one instead of before, and then immediately
				changes the VIA direction. So the RTC
				has no way of knowing to stop driving the
				data line, which certainly can't really be
				correct.
			*/
		}
		else
		{
			REPORT_ABNORMAL_ID(AbnormalID::kRTC_write_RTC_Data_unexpected_direction,
							   "write RTC Data unexpected direction");
		}
	}
}
