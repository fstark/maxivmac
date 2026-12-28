/*
	via_base.h

	Base class for VIA (Versatile Interface Adapter) emulation.
	VIA1Device and VIA2Device are thin subclasses sharing this
	common implementation.

	This code adapted from vMac by Philip Cummins.
*/

#pragma once

#include "devices/device.h"
#include "core/machine_config.h"
#include <cstdint>

class VIABase : public Device
{
public:
	VIABase(int viaNum, uint16_t abnormalBase, int ictTimer1, int ictTimer2);

	// Device interface
	uint32_t access(uint32_t data, bool writeMem, uint32_t addr) override;
	void zap() override;
	void reset() override;

	// Access the VIA configuration (port masks, wire mapping)
	virtual const VIAConfig &viaConfig() const = 0;

	// Timer ICT callbacks
	void doTimer1Check();
	void doTimer2Check();

	// The timers run this many times slower than the CPU cycles say: the speed of the tick
	void setTimerSlowdown(uint32_t slowdown);

	// Pulse notifications (interrupt sources)
	void iCA1_PulseNtfy();
	void iCA2_PulseNtfy();
	void iCB1_PulseNtfy();
	void iCB2_PulseNtfy();

	// Shift register
	void shiftInData(uint8_t v);
	uint8_t shiftOutData();

	// Timer invert time
	uint16_t getT1InvertTime();

	// Internal state - public for backward compatibility during migration
	struct VIAState
	{
		uint32_t T1C_F; /* Timer 1 Counter Fixed Point */
		uint32_t T2C_F; /* Timer 2 Counter Fixed Point */
		uint8_t ORB;	/* Buffer B */
		uint8_t DDR_B;	/* Data Direction Register B */
		uint8_t DDR_A;	/* Data Direction Register A */
		uint8_t T1L_L;	/* Timer 1 Latch Low */
		uint8_t T1L_H;	/* Timer 1 Latch High */
		uint8_t T2L_L;	/* Timer 2 Latch Low */
		uint8_t SR;		/* Shift Register */
		uint8_t ACR;	/* Auxiliary Control Register */
		uint8_t PCR;	/* Peripheral Control Register */
		uint8_t IFR;	/* Interrupt Flag Register */
		uint8_t IER;	/* Interrupt Enable Register */
		uint8_t ORA;	/* Buffer A */
	};

	VIAState d_{};

	uint8_t T1_Active = 0;
	uint8_t T2_Active = 0;
	bool T1IntReady = false;
	uint64_t T1LastTime = 0;
	/*
		Set when timer 2 is loaded with a short interval.  Above 1x the
		timers are slowed down, but timer 2 must then follow the CPU:
		executing too many instructions during a short interval can crash
		code that plays sounds.  Known cases:
		the completion sound in Jigsaw Puzzle (Captain's Software),
		HyperCard's ballerina demo and "The Manhole", alert sounds in
		the Sound control panel, and ResEdit's "Try Scale With Sound".
		Also set while the ROM measures the CPU speed at startup, see
		measuringCPU().
	*/
	bool T2C_ShortTime = false;
	uint64_t T2LastTime = 0;

	/* True until the ROM turns on the 60 Hz interrupt */
	bool measuringCPU() const;

protected:
	int viaNum_;			// 1 or 2
	uint16_t abnormalBase_; // 0x0400 (VIA1) or 0x0500 (VIA2)
	int ictTimer1_;			// kICT_VIA{1,2}_Timer1Check
	int ictTimer2_;			// kICT_VIA{1,2}_Timer2Check

private:
	uint32_t slowdown_ = 1;

	uint64_t cyclesPerCount(uint32_t slowdown) const;

	uint8_t getORA(uint8_t selection);
	uint8_t getORB(uint8_t selection);
	void putORA(uint8_t selection, uint8_t data);
	void putORB(uint8_t selection, uint8_t data);
	void setDDR_A(uint8_t data);
	void setDDR_B(uint8_t data);
	void checkInterruptFlag();
	void setInterruptFlag(uint8_t viaInt);
	void clrInterruptFlag(uint8_t viaInt);
	void clear();
	void checkT1IntReady();
};
