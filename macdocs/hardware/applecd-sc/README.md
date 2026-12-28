# The firmware of the AppleCD SC

`cdu-8001-3.2i.bin` is the ROM of the SCSI board of Apple's first CD-ROM drive (1988), which
[maxivmac emulates](../../../docs/features/SCSI.md#the-cd-rom-drive). The drive is a Sony CDU-8001.
The ROM says when a real drive refuses a command, and what it answers exactly.

| | |
|---|---|
| Chip | AM27C128, 16 KB |
| Text in it | `Copyright (c) SONY , 1987-12-29 Ver 3.2i , PM 03:38 , No. 0001` |
| SHA-256 | `dccc64ced19ea312895512d08ee9a993db01ebbd6f3399c41c78d5a0844f33e0` |
| From | [archive.org](https://archive.org/details/apple-cd-sc-audio-board_202203), as `AM27C128@DIP28 Sony CD-ROM Apple CD SC.BIN` |

It belongs to Sony.

The code is for an 8051, and starts at address 0 of the file. Any 8051 disassembler reads it, Ghidra
for example. What follows was read from the code. It was never compared with a real drive.

## Where things are

| Address | |
|---|---|
| `$00B4` | The default values of the settings (MODE SENSE) |
| `$0330` | Receives a command, and finds its length from the first byte |
| `$03C4` | Jump table for the commands `$00` to `$3F`, 3 bytes each |
| `$0484` | The same for `$C0` and up |
| `$07F1` | Sets the error: the key is in R2, the code in R3 |
| `$0833` | From the state of the mechanism to an error, 2 bytes each: key, code |
| `$1E55` | A command that doesn't exist: error 5/20 |
| `$2B2E` | MODE SENSE. The pages start at `$2BB7` |
| `$261E` | MODE SELECT. The sizes of blocks are at `$26E4` |
| `$256E` | INQUIRY. Its answer is at `$3929`, 54 bytes |
| `$327E` | `$C0`, eject |
| `$3379` | `$C1`, table of contents |

While a command runs, its bytes are in the internal memory from `$38`: byte 1 is in `$39`, and so
on.

## Commands

**Length:** 6 bytes for `$00` to `$1F`, 10 for `$20` to `$3F` and `$C0` to `$CF`. All the others are
refused, READ TOC (`$43`) too.

| Command | | Code |
|---|---|---|
| `$00` | TEST UNIT READY | `$0C2A` |
| `$01` | REZERO UNIT | `$0E40` |
| `$03` | REQUEST SENSE | `$0EAA` |
| `$08`, `$28` | READ | `$10AF`, with `$2F` and `$C3` |
| `$0B`, `$2B` | SEEK | `$2D4F` |
| `$12` | INQUIRY | `$256E` |
| `$15`, `$1A` | MODE SELECT, MODE SENSE | `$261E`, `$2B2E` |
| `$16`, `$17` | RESERVE, RELEASE | `$23D6`, `$24C5` |
| `$1B` | START STOP UNIT | `$2EB2` |
| `$1C`, `$1D` | Diagnostics | `$1E5F`, `$1F0B` |
| `$1E` | PREVENT ALLOW MEDIUM REMOVAL | `$2E4D` |
| `$25` | READ CAPACITY | `$2A3E` |
| `$2F` | VERIFY | `$10AF` |
| `$3B`, `$3C` | WRITE BUFFER, READ BUFFER | `$3074`, `$2F80` |
| `$C0` | Eject | `$327E` |
| `$C1` | Table of contents | `$3379` |
| `$C2` | Q subcode: where the head is | `$3490` |
| `$C3` | Header of a sector | `$10AF` |
| `$C8` to `$CD` | Sound: search, play, pause, stop, status, scan | `$365E` |

The names of `$C0` to `$CD` are from [MAME](https://github.com/mamedev/mame/blob/master/src/devices/bus/nscsi/cd.cpp),
which has them from Apple's *CD-ROM SCSI Command Set* (1988).

### `$C1`, table of contents

| Byte | |
|---|---|
| 5 | The first track wanted, in BCD, for format 2. Else 0 |
| 7, 8 | How many bytes the Mac wants |
| 9 | The format, in the top two bits |

| Format | Answer, in BCD |
|---|---|
| 0 | 4 bytes: the first track, the last one, and two bytes that are 0 on a normal disc |
| 1 | 4 bytes: where the disc ends (minute, second, frame), and 0 |
| 2 | For each track up to the last one, 4 bytes: what it is, minute, second, frame |

- It never sends more than there is.
- Error 5/24 for format 3, for a track that isn't on the disc, or if another byte isn't 0.
- **What a track is:** the ROM passes on the byte that it gets from the mechanism. Its two halves
  are known from the CD standard, but not their order: `$14` or `$41` for data. MAME and maxivmac
  send `$14`.

### `$C0`, eject

All its bytes must be 0, except the lowest bit of byte 1: not to wait until the disc is out. Error
5/80 if the Mac has locked the disc. START STOP UNIT uses the same code.

## Settings

| Page | Size | Values |
|---|---|---|
| `$00` | 2 | `10 00` |
| `$01`, errors | 6 | All 0 |
| `$02`, when to leave the bus | 10 | `08`, then 0 |
| `$20` | 2 | `00 05` |
| `$30` | 22 | `APPLE COMPUTER, INC   ` |

**Blocks** can be of 256, 512, 1024, 2048, 2336 or 2340 bytes. Other sizes are error 5/26. maxivmac
only takes 512 and 2048.

## Errors

| Key/code | |
|---|---|
| 2/B0 | No disc |
| 2/B1, 2/B2 | It can't read the table of contents, or can't eject |
| 3/02, 4/B4, 4/B5 | Seek, focus, motor |
| 4/44, 4/47 | The electronics, or the SCSI bus |
| 5/20, 5/21, 5/24, 5/26 | Bad command, block, byte in a command, or setting |
| 5/80 | The Mac has locked the disc |
| 5/84, 5/85 | Not possible on this track, or a bad address for sound |
| 6/28, 6/29, 6/2A | New disc, reset, settings changed by another computer |
| B/48 | The Mac saw an error |

The ROM only has the numbers. What they mean is from the manual of a close drive, the
[CDU-541](http://bitsavers.org/pdf/sony/cdrom/CDU541-25_AppleCD_150/).
