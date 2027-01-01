# Macintosh PowerBook 100

The smallest of the first PowerBooks, of October 1991: a 68HC000 at 16 MHz, in black and white. `--model=PB100`.

It works with Systems 6.0.8, 7.1 and 7.5.3, with disk images, SCSI disks and CDs, the network, shared folders, sound,
sleep and Shut Down.

## Its choices

| | | |
|---|---|---|
| Memory | 2, 4, 6 or 8 MB | 2 MB are soldered. The rest is one card |
| Screen | 640 × 400, black and white | It has no other |
| Floppy drive | None inside | Ours are external |

- **It can start from a floppy or from any disk image,** although it has no floppy drive. Our driver takes the place of the
  one of the ROM, as in every Mac. The panel calls them "External floppy drives".
- **It has no trackball of its own.** The mouse takes its place: for the Mac, it is the same.
- **It is always plugged in, with a full battery.** So a new one doesn't sleep by itself: its PRAM says to stay awake when
  it is plugged in. The control panel changes that: Portable in System 6, PowerBook in System 7.
- **At 1×, it is twice as fast as our SE,** which is what its clock says. The ROM measures the same at every speed.

## Sleep

| | |
|---|---|
| It sleeps | When the user chooses Sleep in the Special menu, when nobody used it for some minutes if the control panel allows it, and after two minutes without a disk to start from |
| Asleep | The window is black, and the processor doesn't run |
| It wakes | With a key, a click, the wake-up time of the control panel, or when the user adds a disk, a CD or a shared folder |
| Closing the window, Reboot | It wakes first, for a moment, to write its files |
| Shut Down | Switches it off, as on a Mac II |

The Mac doesn't see the key that wakes it. A real one doesn't wake for a disk. Ours does, or a user who adds one would
still see a black window.

- **The clock goes on,** and the Mac reads it when it wakes.
- **The SCSI devices keep their power,** and what the Mac told them: a CD stays locked, for example.
- **The network goes on after a sleep,** except SLIP: the serial chip loses its power, and InterSLIP doesn't notice. Click
  Disconnect, then Connect.

For the ROM, to sleep and to shut down are nearly the same. Before both, it says `$7F` to the PMU, which cuts the power
of the processor. The memory keeps its power. What tells them apart is `$CFC`:

- **Sleep:** the ROM saves the registers, writes `SARA` there, and waits at `$9046BE`. To wake is to start the processor
  again, with the ROM at 0. The ROM finds `SARA` and goes on where it was.
- **Shut Down:** it writes 0 there.
- **No disk to start from,** after two minutes: it leaves `WLSC` there, and waits at `$902846`. So a key or a new disk makes
  the Mac start again.

The ROM looks at `$CFC` whenever the processor starts, and can't tell a reset from the end of a sleep. So before we
restart the Mac, a `SARA` there becomes `WLSC` again, the value that it replaced (`Rig::forgetSleep()`).

The ROM writes `$CFC` after the command, so our PMU leaves it 50 ms before it cuts the power.

After a sleep, the ROM doesn't ask again for the keyboard and the mouse. The PMU goes on with the last one it was asked for.

## Its chips

| Chip | File | |
|---|---|---|
| PMU | `src/devices/pmu.cpp` | Keyboard and mouse (ADB), clock, PRAM, battery, sleep |
| ASC | `src/devices/asc.cpp` | Sound, as on a Mac II. Its interrupt goes to the processor, at level 2, as there is no second VIA |

The others are those of an SE: VIA, SCC and SCSI.

### Addresses

| | |
|---|---|
| `$000000` to `$7FFFFF` | RAM, or the ROM before its first access at its own address |
| `$900000` | ROM, 256 KB |
| `$F60000`, `$F70000` | Floppies, VIA |
| `$F90000`, `$FA0000` | SCSI, video memory (32 KB) |
| `$FB0000`, `$FD0000` | ASC, SCC |

Our own calls, those of the INIT and of the floppy driver, are at `$F40000`.

There is nothing at `$800000`: the ROM looks for memory up to `$900000`.

## The PMU

It is a small processor with its own program. We don't have its documentation: `pmu.cpp` does what it says, and doesn't run
its program.

It talks with the Mac through VIA 1, a byte at a time: port A has the byte, and there are two lines on port B.

| Line | |
|---|---|
| 0, from the Mac | It has put a byte, or it wants one |
| 1, from the PMU | It took the byte, or put one |

- **The Mac says** a command, a length, and that many bytes. The ROM does it in `$904416`, the trap `$A085`.
- **The PMU answers** when bit 3 of the command is set: a type, a length, and the bytes. The Mac gives it time for the
  first byte, but only some 150 µs for each of the others.
- **The PMU can't start to talk.** When it has something to say, it sends a pulse on CB1, and the Mac asks why with `$78`.

| Command | |
|---|---|
| `$10`, `$18` | Power of the chips: set, read |
| `$20` | ADB: a command, flags, a length, bytes. With flag 4, ask this device again and again |
| `$21` | ADB: stop asking |
| `$28` | ADB: the result: the command, a status, a length, bytes. Status `$10`: nobody answered. `$08`: another device calls |
| `$30`, `$38` | Clock: set, read, as 4 bytes |
| `$31`, `$39` | The 20 bytes of PRAM of the first Macs: write, read |
| `$32`, `$3A` | The PRAM: a place, a length, bytes |
| `$40`, `$48`; `$41`, `$49` | Contrast; backlight. Kept, but the window doesn't change |
| `$58` | Modem: ours says that there is none |
| `$68`, `$69` | Battery: the charger, the level |
| `$78` | Why the PMU called: 1 for the ADB, 2 for the battery, 4 for the rest. Ours only has the first |
| `$7F` | Sleep, with `MATT` as a password |
| `$80`, `$82`, `$88` | Wake-up time: set, cancel, read |
| `$90`, `$98` | Power of the sound |
| `$E0`, `$E8`, `$EC` | The memory of the PMU: write, read, test |

- **The interrupt can get lost.** The VIA forgets it whenever the Mac uses port B, and each byte of a command does. So the
  PMU waits for the end of the command, and calls again at each tick until the Mac asks why.
- **Both can start at the same time.** The PMU gives way: it drops what it found, which stays in the queue of keys and
  clicks for the next time.
- **Nothing may stop the Mac in an exchange.** The ROM turns the interrupts off, and then has only 40 µs to see each answer.
  Our floppy driver tells the Mac about a disk even with the interrupts off, so on this Mac it waits for a tick where they are
  on. Before that, about one start in a hundred stayed gray at Max, on a busy computer.
- **If the Mac leaves in the middle of a command,** for example when it restarts, the PMU is ready again after a second.
- **The PRAM has 128 bytes,** not 256: `$00` to `$1F`, `$40` to `$5F`, `$70` to `$8F`, and `$E0` to `$FF`.

`--diag=pmu` shows the packets.

## What we change in its ROM

- **Restart.** The ROM jumps to its beginning, without resetting the chips. Ours need it, to give the disks back. The patch
  takes the place of the search for a test card, at `$900BD8`.
- **The test of the VIA** counts loops while it waits for a timer. At 32× it gave up too soon, and left the timer in a bad
  state. It now waits for as long as it takes, at `$90248E` and `$902534`.
- Our floppy driver, as in every Mac.

Three tests of the serial chip fail, at every speed: ours doesn't imitate what they look at. The ROM notes it in the PRAM,
and starts anyway.

## The Macintosh Portable

[#142](https://github.com/fstark/maxivmac/issues/142) isn't there yet. Its ROM, `Portable.ROM`, has the same code for the
PMU, the PRAM and the disks, at the same places. So the code asks if the Mac has a PMU (`emPMU`), not if it is a
PowerBook 100. What is left is its entry in `model_defs.h`, its memory in `memory_size.cpp`, `HasScsi`, and the lists of
the launcher.

## Where this comes from

- The ROM, `PB100.ROM` (`96645F9C`), read and followed with our debugger. The wake-up time comes from the Portable control
  panel of System 6.0.8.
- Apple's *Designing Cards and Drivers*, for the memory map, in [maxivmac-docs](https://github.com/fstark/maxivmac-docs).
- Nothing comes from MAME or Linux. We didn't need the program of a real PMU.

**None of this was compared with a real PowerBook 100.**

## Not there

- A battery that runs down, and its warnings.
- The backlight and the contrast, in the window.
- The internal modem, and SCSI Disk Mode, where the PowerBook is a disk for another Mac.

## Tests

`pmu_tests`: the PMU with a real VIA, and a Mac that follows the ROM. The unit tests with "PowerBook" in their names. The
script tests that contain `PB100`, `PowerBook_100` or `asleep`, such as `sleep-PB100` and `memory-PB100-8M`.
`test/net/ping.py` tries its three networks, before and after a sleep.
