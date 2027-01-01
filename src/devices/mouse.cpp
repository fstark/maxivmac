/*
	MOUSe EMulated DeVice

	Emulation of the mouse in the Mac Plus.

	This code descended from "Mouse-MacOS.c" in Richard F. Bannister's
	Macintosh port of vMac, by Philip Cummins.
*/

#include "core/common.h"
#include "core/rig.h"
#include "core/wire_bus.h"
#include "core/wire_ids.h"
#include "cpu/m68k.h"
#include "devices/scc.h"
#include "platform/common/event_queue.h"

#include "devices/mouse.h"

/*
	Mouse_Enabled() — model-dependent mouse gate.

	On Mac Plus/SE/128K (emClassicKbrd): the SCC.MIE bit prevents
	mouse updates from corrupting the boot-time memory test.  Once
	MIE has been set for the first time the boot test is over, so we
	latch that and never block mouse again — driver-level SCC resets
	(e.g. AppleTalk init) must not kill the cursor.

	On Mac II (emADB, !emClassicKbrd): the original code used
	!ADBMouseDisabled.  ADBMouseDisabled starts at 1 (wire default)
	and is cleared to 0 when the ADB manager first polls the mouse,
	or, on the LC, when it tells the Egret to do it.
*/
static bool s_mouseEnabledLatch = false;

bool Mouse_Enabled()
{
	if (g_rig->config().emClassicKbrd)
	{
		if (s_mouseEnabledLatch) return true;
		if (auto *scc = g_rig->findDevice<SCCDevice>())
		{
			if (scc->interruptsEnabled())
			{
				s_mouseEnabledLatch = true;
				return true;
			}
		}
		return false;
	}
	return !ADBMouseDisabled;
}

// The mouse must not write in memory while the ROM tests it, also after a restart.
void MouseDevice::reset()
{
	s_mouseEnabledLatch = false;
	ADBMouseDisabled = 1;
}

/* The variables of the System, at the start of the RAM.  Virtual memory can put them elsewhere. */
template <typename Ram, typename Logical> static auto Access(Ram ram, Logical logical)
{
	if (!g_rig->config().has68030()) return ram();
	const UnwatchedScope scope;
	return logical();
}

static uint8_t GetByte(uint32_t addr)
{
	return Access([&]() -> uint8_t { return get_ram_byte(addr); }, [&] { return get_vm_byte(addr); });
}
static uint16_t GetWord(uint32_t addr)
{
	return Access([&]() -> uint16_t { return get_ram_word(addr); },
				  [&] { return get_vm_word(addr); });
}
static uint32_t GetLong(uint32_t addr)
{
	return Access([&]() -> uint32_t { return get_ram_long(addr); },
				  [&] { return get_vm_long(addr); });
}
static void PutByte(uint32_t addr, uint8_t v)
{
	Access([&] { put_ram_byte(addr, v); }, [&] { put_vm_byte(addr, v); });
}
static void PutWord(uint32_t addr, uint16_t v)
{
	Access([&] { put_ram_word(addr, v); }, [&] { put_vm_word(addr, v); });
}
static void PutLong(uint32_t addr, uint32_t v)
{
	Access([&] { put_ram_long(addr, v); }, [&] { put_vm_long(addr, v); });
}

/* Process queued mouse events: apply position deltas or absolute
   coordinates into Mac low-memory globals, and handle button state
   for Classic keyboard models via VIA1 wire. */
void MouseDevice::update()
{
	if (0 != g_masterEvtQLock)
	{
		--g_masterEvtQLock;
	}

	/*
		Check mouse position first. After mouse button or key event,
		can't process another mouse position until following tick,
		otherwise button or key will be in wrong place.
	*/

	/*
		if start doing this too soon after boot,
		will mess up memory check
	*/
	if (Mouse_Enabled())
	{
		if (0 == g_masterEvtQLock)
		{
			TimedEvent *p = EventQ_Peek(g_ict.nextCount);
			if (p != nullptr)
			{
				if (g_rig->config().emClassicKbrd && EvtQElKind::MouseDelta == p->kind)
				{
					if ((p->u.pos.h != 0) || (p->u.pos.v != 0))
					{
						PutWord(0x0828, GetWord(0x0828) + p->u.pos.v);
						PutWord(0x082A, GetWord(0x082A) + p->u.pos.h);
						PutByte(0x08CE, GetByte(0x08CF));
						/* Tell MacOS to redraw the Mouse */
					}
					EventQ_Pop();
				}
				else if (EvtQElKind::MousePos == p->kind)
				{
					uint32_t NewMouse = (p->u.pos.v << 16) | p->u.pos.h;

					if (GetLong(0x0828) != NewMouse)
					{
						PutLong(0x0828, NewMouse);
						/* Set Mouse Position */
						PutLong(0x082C, NewMouse);
						if (g_rig->config().emClassicKbrd)
						{
							PutByte(0x08CE, GetByte(0x08CF));
							/* Tell MacOS to redraw the Mouse */
						}
						else
						{
							PutLong(0x0830, NewMouse);
							PutByte(0x08CE, 0xFF);
							/* Tell MacOS to redraw the Mouse */
						}
					}
					EventQ_Pop();
				}
			}
		}
	}

	if (rig_->config().emClassicKbrd)
	{
		if (0 == g_masterEvtQLock)
		{
			TimedEvent *p = EventQ_Peek(g_ict.nextCount);
			if (p != nullptr && EvtQElKind::MouseButton == p->kind)
			{
				g_wires.set(Wire_VIA1_iB3, p->u.press.down ? 0 : 1);
				EventQ_Pop();
				g_masterEvtQLock = 4;
			}
		}
	}
}

/* Feed current mouse position from Mac RAM back to the platform
   layer so the host cursor can track the emulated pointer. */
void MouseDevice::endTickNotify()
{
	if (Mouse_Enabled())
	{
		/* tell platform specific code where the mouse went */
		g_curMouseV = GetWord(0x082C);
		g_curMouseH = GetWord(0x082E);
	}
}