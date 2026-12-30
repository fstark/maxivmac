# Macintosh LC

The LC of October 1990: a 68020 at 16 MHz without FPU, NuBus or its own monitor. `--model=MacLC`.

It works with Systems 6.0.8, 7.1 and 7.5.3, with floppies, SCSI disks and CDs, the network, shared folders, and sound.

## Its choices

| | | |
|---|---|---|
| Memory | 2, 4, 6 or 10 MB | 2 MB are soldered. The rest is a pair of modules, of 0, 2, 4 or 8 MB together |
| Video memory | 256 or 512 KB | It was sold with 256 KB, and that is the default |
| Monitor | 12-inch, 512 × 384 | 256 colors. With 512 KB, thousands with System 7 |
| | 13-inch, 640 × 480 | 16 colors. With 512 KB, 256 |

- **Another size of screen is refused.** The ROM has the timings of these two only. It also knows a portrait monitor, but
  with tables that fit another Mac with the same ROM: with them, an LC writes after the end of its video memory.
- **No gray monitor in the list.** The 12-inch Monochrome has the pins of the 13-inch, but we found no source that says it
  works on an LC.
- **With 8 MB, it has 6.** A pair of modules can't have 6 MB.
- **With 10 MB,** turn on 32-Bit Addressing in the Memory control panel of System 7, or programs only get 7 MB of them. It
  doesn't need MODE32.
- **Shut Down doesn't quit.** The switch of a real LC is mechanical: the Mac says that you can switch it off.

- **At 1×, ours is still too fast.** The memory of a real LC is 16 bits wide, so its processor waits for each second half.
  We don't count that.

## Its chips

| Chip | File | |
|---|---|---|
| V8 | `src/devices/v8.cpp` | Decodes the addresses, collects the interrupts, draws the screen. Takes the place of a second VIA |
| Ariel | the same | The palette |
| Sound | `src/devices/v8_sound.cpp` | The part of the V8 that plays samples: one channel, 1,024 bytes |
| Egret | `src/devices/egret.cpp` | The keyboard and the mouse (ADB), the clock and the PRAM |

The others are those of a Mac II: VIA 1, SCC, SCSI, and the floppy drives, which use our driver as in every Mac.

### Addresses

The V8 only looks at bits 0 to 23, and at bit 31.

| | |
|---|---|
| `$000000` to `$9FFFFF` | RAM: the modules, then the soldered 2 MB, which are always at `$800000` too |
| `$A00000` | ROM, 512 KB |
| `$F00000`, `$F04000` | VIA 1, SCC |
| `$F06000`, `$F10000`, `$F12000` | SCSI |
| `$F14000`, `$F16000` | Sound, floppies |
| `$F24000`, `$F26000` | Palette, registers of the V8 |
| `$F40000` | Video memory, 256 KB, there twice, or 512 KB |

Our own calls, those of the INIT and of the floppy driver, are at `$F0C000`.

**A line of the screen takes 1,024 bytes with 512 KB of video memory, and 512 with 256 KB,** also when it shows fewer.
With thousands of colors, there is no space between the lines.

**The ROM finds the size of the video memory** by writing at the end of the 512 KB, then at the end of the first 256, and
reading them back. With 256 KB, ours is there twice, as we think that the V8 does. We couldn't check it on a real one.

**The ROM notes the monitor and the size of the memory** in the PRAM, at `$59` and `$5A`. If one has changed since the last
start, the Mac starts in black and white, with any System. That is the ROM's own choice: choose the colors again in
Monitors.

### The Egret

It is a small processor with its own program. We don't have its documentation: `egret.cpp` does what it says, and doesn't
run its program.

The two talk through the shift register of VIA 1, with three lines of port B:

| Line | |
|---|---|
| 3, from the Egret | 0 while it talks |
| 4, from the Mac | A byte is ready, or was taken |
| 5, from the Mac | It talks, or listens |

- **A packet starts with its type:** 0 for the ADB, 1 for the clock and the PRAM, 2 for an error, 3 for each second.
- **An answer to a read of the PRAM has no end.** The Mac stops it.
- **Both can start at the same time.** The Mac then waits until its byte is out, sees that the Egret talks, listens, and says
  it again. When our Egret didn't finish that byte, some LCs stopped for ever on a gray screen.
- **The pulses of the Mac can be shorter** than the time that the Egret takes to look, so it remembers them.

`--diag=egret` shows the packets. The startup of an LC repeats `01 08 00 B3 30 20` some 200 times: its ROM looks 50 times
for two ADB devices with the same address.

### The FPU

The ROM looks for an FPU with `MOVES`, in the space of the coprocessors. Without one, that is a bus error.

## Where this comes from

- The ROM, `MacLC.ROM` (`350EACF0`), read with our debugger.
- Apple's *Designing Cards and Drivers*, for the memory map, in [maxivmac-docs](https://github.com/fstark/maxivmac-docs).
- The sources of MAME (`v8.cpp`) and the Egret driver of Linux (`via-cuda.c`), read as documentation. No code was copied.

**None of this was compared with a real LC.**

## Not there

- The slot for a card (PDS), such as the Apple IIe card.
- The LC II and Classic II use the same chips, or nearly, but have a [68030](M68030.md).

## Tests

`egret_tests`, the unit tests with "LC" in their names, and the script tests that contain `LC` or `lc`, such as
`lc_monitor` and `memory-LC`. `test/net/ping.py` tries its three networks.
