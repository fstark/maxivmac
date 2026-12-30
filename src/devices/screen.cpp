/*
	SCReeN EMulated DeVice

	Emulation of the screen in the Mac Plus.

	This code descended from "Screen-MacOS.c" in Richard F. Bannister's
	Macintosh port of vMac, by Philip Cummins.
*/

#include "core/memory_size.h"
#include "core/common.h"
#include "core/rig.h"

#include "devices/screen.h"
#include "devices/v8.h"

#include <vector>


static constexpr int kMain_Offset = 0x5900;
#define kAlternate_Offset 0xD900

/* Select the active framebuffer (VRAM for NuBus Macs, main RAM
   for compacts) and push the frame to the platform display layer. */
void ScreenDevice::endTickNotify()
{
	uint8_t *screencurrentbuff;

	if (auto *v8 = g_rig->findDevice<V8Device>())
	{
		screencurrentbuff = v8->frame();
	}
	else if (g_rig->config().includeVidMem)
	{
		screencurrentbuff = g_vidMem;
	}
	else
	{
		/* Compact Macs: screen buffer in main RAM.
		   VIA1 port A bit 6 (vPage2): 1 = main, 0 = alternate. */
		uint32_t offset = g_wires.get(Wire_VIA1_iA6) ? kMain_Offset : kAlternate_Offset;
		screencurrentbuff = g_ram + CompactRamOffset(g_rig->config(), 0x400000 - offset);
	}

	if (g_rig->isAsleep())
	{
		static std::vector<uint8_t> s_black;
		s_black.assign(g_rig->config().vidMemSize, 0xFF);
		screencurrentbuff = s_black.data();
	}
	Screen_OutputFrame(screencurrentbuff);
}
