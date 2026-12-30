/*
	Video — Display output and video mode management
*/
#pragma once

#include "devices/device.h"
#include <cstdint>

class VideoDevice : public Device
{
public:
	uint32_t access(uint32_t data, bool /*writeMem*/, uint32_t /*addr*/) override { return data; }
	void reset() override; // hides the modes that its ROM can't draw in
	const char *name() const override { return "Video"; }

	bool init();
	void update();
	void extnVideoAccess(uint32_t p);
};

/* Set host desktop size before VideoDevice::init() so host-derived
   resolutions (displayModeIDs 100, 101) can be added to the table. */
void Vid_SetHostDesktop(uint16_t w, uint16_t h);

/* The largest width and the largest height that the Mac can ever switch to, for the buffers of the screen.
   Call it after Vid_SetHostDesktop. */
void Vid_MaxResolutionSize(uint32_t *outW, uint32_t *outH);

/* The most colors that the ROM of the Mac can draw in, at the current size: up to 3, for 256 */
int Vid_DeepestIndexedDepth();

/* The Mac is about to start, with the size that its PRAM asks for, if there is one.  Call it before
   Vid_DeepestIndexedDepth. */
void Vid_PrepareToStart(uint8_t savedId);

/* Check/clear the resolution-changed flag (set by SwitchMode). */
bool Vid_ResolutionChanged();
void Vid_ClearResolutionChanged();
uint16_t Vid_CurrentWidth();
uint16_t Vid_CurrentHeight();
