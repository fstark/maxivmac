# SCSI

What we want from SCSI, and what we know about getting there.

**Status:** steps 1 to 5 of the [order](#8-order) are done: the chip, a hard disk that the Plus,
SE, SE FDHD, Classic and Mac II start from, blank disks that the Mac formats, and a CD-ROM drive
for data discs. There is also an Ethernet card. Devices are chosen on the command line, `--scsi0=PATH` to
`--scsi6=PATH`, or in the [`.mac` file](MODEL.md#mac-file-format).

---

## 1. Today

```sh
imgutil mkdisk system.hfs -o disk.img      # partitions and a driver around a volume
maxivmac --model=MacPlus --scsi0=disk.img
```

The number is the SCSI ID. The image must be a whole disk, as [`imgutil`](../IMGUTIL.md) makes
them, with Apple's driver in it: the Mac loads the driver from there. All its HFS partitions
appear. It can also be [a blank disk](#a-blank-disk).

| | |
|---|---|
| Restart | The disk stays, as it is never ejected |
| When the image is written | When the emulator ends. Everything in [COW.md](COW.md) applies, `--discard-disks` too |
| With `.Sony` disks | The Mac tries those first. It ejects one that it can't start from, even a data disk: add it once the Mac runs |
| Several partitions | The startup volume appears first. In 7.1, the others can come over 10 s later: the driver announces them once the Finder runs |
| Refused | Macs without SCSI, a hard disk image that is neither blank nor starts with a driver descriptor, such as a plain volume, and a read-only file |

A **read-only file** is refused because Apple's driver never asks whether a disk is locked. The
Mac would seem to write to it, and lose everything. `--discard-disks` works with one.

### A blank disk

```sh
imgutil mkblank 100M new.img
maxivmac --model=MacII system.hfs "Disk Tools.dsk" --scsi0=new.img
```

Open **Apple HD SC Setup** in the Mac, and click *Initialize*. It formats the disk, writes Apple's
driver, and makes one volume. Copy a System Folder to it, and the Mac can start from it. *Partition*
makes other partitions.

| Version of the tool | Comes with | Largest disk |
|---|---|---|
| 2.0.3 | 6.0.8, *Utilities 1* | 1 GB |
| 7.0.1 | 7.0.1.1, *Disk Tools* | 1 GB |
| 7.1 | 7.1, *Disk Tools* | 1 GB |
| 7.3.5 | 7.5.3, *Disk Tools 1*. It only runs in System 7.5 | 2 GB tested |

- **The limit of 1 GB** is in the old tools: they check the disk with READ(6), which can't go
  further. On a larger one, they say "Format verification failed".
- **At the speed of a real Mac,** the old tools read 100 MB in 90 s on a Mac II, and in 7 minutes
  on a Plus. The one of 7.5.3 takes 4 s: it lets the disk check itself.
- **On the host,** a blank image takes no room where the file system allows it, and a format adds
  2 to 11 MB, depending on the disk and the tool. Until the emulator ends, that is in the
  [COW file](COW.md).
- **If the emulator is killed in the middle of a format,** the next start works. The disk is blank
  again, or has a volume that the Finder calls damaged and offers to initialize.

### A CD-ROM

```sh
maxivmac --model=MacII system.hfs --scsi3=cd:disc.iso
maxivmac --model=MacII system.hfs --scsi3=cd:           # an empty drive
```

The Mac needs **Apple's driver**, the *Apple CD-ROM* extension. For ISO 9660 discs it also needs
*Foreign File Access* and *ISO 9660 File Access*. System 7.5.3 has them all. Those of 7.5.3 also
work when copied to 6.0.8 or 7.1.

| | |
|---|---|
| Discs | HFS, with or without partitions, and ISO 9660. In an image with blocks of 2048 bytes: raw ones, with 2352, are refused |
| Writing | Never. The image is opened read-only, without a COW file, and several emulators can share it |
| Eject | In the Mac. It also ejects the disc itself when it restarts |
| Insert or change | `guest cd insert 3 other.iso` in the [debugger](SCRIPTING.md#guest-cd). There is no UI yet |
| While the Mac uses a disc | It locks the drive, so the debugger can't take the disc out, as the button of a real drive does nothing |
| Checkpoints | Going back also brings back the disc that was in the drive |

**System 6** refuses an HFS disc without a *Desktop* file: it wants to make one, and can't write.

**Starting from a CD** depends on the driver on the disc. The ROM loads it, as from a hard disk.
Without another disk, these start a Plus, an SE, a Classic and a Mac II:

| Disc | |
|---|---|
| System 7.5.3 (1996), the one sold in shops | |
| MacTest Pro for 68K Macs (February 1996) | System 7.5, and Apple's hardware tests |
| Restoration CD SSW 9/94 | System 7.1 with At Ease. Only with [an old drive](#why-an-old-drive), like ours |

These don't:

| Disc | |
|---|---|
| "InstallMeFirst CD", with a 7.1 for other models | An SE, a Classic and a Mac II say that this System isn't for them. A Plus crashes. Its driver is good: with another System on a copy of that disc, all four start |
| One whose driver map counts in blocks of 512 bytes, like that of a hard disk | An SE and a Mac II ignore it. A Plus runs what it finds at the wrong place: **a sad Mac** (`0F000A`), even with another startup disk |

The ROM prefers the highest ID, for a CD too. If a disc gets in the way, give the hard disk a
higher ID than the CD-ROM drive, or insert the disc once the Mac runs.

### Several disks on a Plus

**Give the highest ID to a disk with Apple's driver**, such as those of `imgutil`. In another
order, a Plus may crash at startup, with a black screen. Other Macs don't.

The ROM loads the driver of each disk, from ID 6 down to 0, into the system heap. At that point,
the heap has 14,836 bytes in all: its end, `$4E00`, is in the ROM. A driver can enlarge it when it
starts, but not all do. If the next one doesn't fit, `_NewPtrSys` answers 0, the ROM of the Plus
doesn't check (`$407DAA`), and it loads the driver at address 0, over the vectors.

| Driver | Takes | When it is first, leaves for the next |
|---|---|---|
| Apple's | 9,728 bytes | 13,112 |
| Lido 7.56 | 9,216 | 9,440 |
| Silverlining 5.31 | 5,632 | 6,954 |
| Apple's for the CD-ROM, on the MacTest Pro disc | 8,192 | 3,606 |

The one for the CD-ROM enlarges the heap too, but it first makes the ROM load the drivers of the
other disks. The SE's ROM has the check, and a larger heap.

A real Plus does the same (tested on 2026-12-29 with a ZuluSCSI Pico, for
[#100](https://github.com/fstark/maxivmac/issues/100)). With Apple's driver at ID 5 and Silverlining's at ID 0, it
starts. With the two swapped, it restarts forever. In the log of the ZuluSCSI, each of the three starts ends in the
same place: Silverlining's driver has run, the Plus reads the 9,728 bytes of Apple's, and never takes the status of
that read. The case of a CD and a hard disk wasn't tried on a real one.

To use our disks on a real Mac, see the [ZuluSCSI cheat sheet](ZULUSCSI.md).

### The wait for a hard disk at ID 0

ID 0 is for the internal hard disk. When it starts, a Mac waits for the driver of that disk, with a gray screen, then
starts from another one.

| | Wait | In the ROM |
|---|---|---|
| SE, SE FDHD, Classic | 15 s | `$400D24` |
| Mac II, II FDHD, IIx, IIcx, SE/30 | 20 s | `$408015EA` |
| LC | 15 s | Measured: 16 s |
| PowerBook 100 | 20 s | `$9028D2`. Measured: 18 s |
| Plus | None | |

**It waits once.** At the end, the ROM sets bit 7 of byte `$01` of the PRAM, and doesn't wait while it is set.

| The bit is clear | |
|---|---|
| After a choice in the **Startup Disk** of System 7.5, and a restart | Measured on the five. The restart after that doesn't wait. The Startup Disk of 7.1 doesn't change the bit |
| When the PRAM is blank: a dead battery, or a reset | Read in the ROM: `$40A16E` on an SE, `$4080DC4C` on a Mac II |

With a hard disk at ID 0, an SE and a Mac II don't wait.

**In maxivmac,** the bit is set in the PRAM that we start with, which comes from Mini vMac: as in a Mac that has already
waited. So a new Mac doesn't wait. After a choice in Startup Disk it does, once, even if
it was closed meanwhile: see [PRAM.md](PRAM.md).

`_InternalWait` (`$A07F`) reads and changes that byte. Apple only documents its first two selectors, in
[Inside Macintosh](https://developer.apple.com/legacy/library/documentation/mac/pdf/Operating_System_Utilities/Start_Mgr.pdf),
page 9-27.

| In A0 | |
|---|---|
| 0, 1 | `GetTimeout` and `SetTimeout`: the seconds, in the low 5 bits. 0 is the default |
| 2, 3 | Read and write the high 3 bits |
| 4, 5 | Set and clear bit 7 |

We haven't tried any of this on a real Mac.

### An Ethernet card

`--scsi4=daynaport` is a DaynaPORT SCSI/Link. See [ETHERNET.md](ETHERNET.md#2-the-scsi-card).

### The other disks

They go through the ROM's floppy driver (`.Sony`), which we patch: the Mac sees each
image as a big floppy. In a partitioned image, only the first HFS partition is used.

---

## 2. Goals

1. **Emulate the bus, not a shortcut.** The Mac's own ROM and drivers talk to an emulated
   chip, as on the real machine. We don't replace them, as we do for the network.
2. **Hard disks.** Start from one, use several partitions, and let Mac utilities see the
   bus, format a disk and write its driver.
3. **Blank disks.** Create an empty disk of a chosen size, so there is something to format.
4. **CD-ROM,** data first. Audio may come later: it needs images with audio tracks, and
   mixing into the Mac's sound.
5. **Changing media** while the Mac runs, from the UI: CDs first. Cartridges such as Zip or
   SyQuest would work the same way.
6. **A network card.** See [ETHERNET.md](ETHERNET.md).
7. **A popular image scanner,** last. It would "scan" a picture from the host. The hard part
   is finding the documentation of its commands.

### For every device

- **Choosing it:** which device is at which SCSI ID (0 to 6), in the `.mac` file (done), and in the
  edit panel ([MACHINES.md](../specs/MACHINES.md)).
- **Saving its state,** so that snapshots remain possible.
- **Tracing:** the debugger can show the commands a device receives. It helps us, and
  people who write Mac drivers.
- **Realistic speed,** as an option. `--disk-cost` should apply to SCSI disks too.

### Out of scope

- Real SCSI hardware connected to the host. We can't test it.
- Several Macs on one SCSI bus.

---

## 3. Next to the current driver

SCSI is a second way to attach a disk. The `.Sony` driver stays: floppies need it, and so
do the Macs that have no SCSI (128K, 512K, 512Ke).

| | `.Sony` driver, patched | SCSI |
|---|---|---|
| The Mac sees | A floppy, whatever the size | A hard disk or a CD-ROM |
| Works with | One volume | A whole disk, with partitions and its own driver |
| Added while the Mac runs | Yes | A CD: yes. Hard disk: to be decided |
| Speed | Fast | Slower, the Mac's own code moves the data |

**Drag and drop** uses the `.Sony` driver today. That is a UX choice, not a limit: a
dropped image could also become a SCSI device.

---

## 4. How it fits together

```
Mac ROM and drivers
   the chip (NCR 5380)      registers, phases, moving bytes
      devices, by SCSI ID   hard disk, CD-ROM, network card, scanner
         image or COW file  for disks, see COW.md
```

- The **bus** carries commands and data. It doesn't know what they mean.
- A **device** gets a command and answers it. It knows nothing about the chip.
- **Disks** read and write their image through the same layer as the `.Sony` driver,
  `DiskImage`, so flush and discard work the same for both. `scsi_disks.cpp`, next to it in
  `src/platform/common/`, checks the image and connects the disk.

| File in `src/devices/` | Role |
|---|---|
| `scsi.{h,cpp}` | Connects the chip to the Mac's memory, and owns the devices |
| `ncr5380.{h,cpp}` | The chip and the bus. Needs nothing else of the emulator |
| `scsi_target.h` | What a device implements, `ScsiTarget` |
| `scsi_block_device.{h,cpp}` | What a hard disk and a CD-ROM drive share: errors, reads, how they describe themselves |
| `scsi_disk.{h,cpp}` | The hard disk: its commands. It gets its blocks from two functions |
| `scsi_cdrom.{h,cpp}` | The CD-ROM drive, the same. `cd_drives.cpp`, next to `scsi_disks.cpp`, opens the images |
| `scsi_daynaport.{h,cpp}` | The Ethernet card |
| `scsi_addr.h` | From an address to a register |

### How the chip and a device talk

The chip gives the device a whole command: `command()`. The device answers with a **step**:

| Step | What the bus does | Then |
|---|---|---|
| `DataIn`, size | The Mac reads that many bytes from the device's buffer | Calls `dataInDone()`, which answers with the next step |
| `DataOut`, size | The Mac writes that many bytes to the buffer | Calls `dataOutDone()`, the same |
| `StatusPhase`, status | Sends the status, and frees the bus | The command is over |

So a disk needs a buffer of one block only: a read of ten blocks is ten `DataIn` steps.

- **The buffer belongs to the device.** The chip calls `buffer()` for each byte, and only
  remembers its position.
- **Everything is immediate:** a device answers before the Mac's next instruction.
- `busReset()` and `abort()` end a command at any point. `powerOn()` is for a Mac that starts again. For most devices, it
  is the same as `busReset()`.
- `cdbLength()` is for commands whose length the standard doesn't give.
- `tick()` is called 16 times per tick of the Mac, for a device that has something to watch.

### State

The chip keeps all its state in `Ncr5380State`, as [SNAPSHOTS.md](SNAPSHOTS.md) asks: plain
data, without pointers, so it can be copied in the middle of a transfer. A device must do
the same, and its buffer is part of its state. Which devices are attached isn't state, nor which
disc is in a CD-ROM drive.

### The hard disk

| Commands | Who sends them |
|---|---|
| READ(6), READ(10), WRITE(10) | The ROMs, Apple's driver, and Systems 6.0.8 and 7.1. That is all they use to start, write and restart |
| TEST UNIT READY, INQUIRY, READ CAPACITY, WRITE(6), REQUEST SENSE | Apple HD SC Setup |
| MODE SENSE(6), pages 1, 3 and $30 | Apple HD SC Setup. It refuses a disk whose page $30 doesn't say `APPLE COMPUTER, INC.` |
| MODE SELECT(6), FORMAT UNIT | Apple HD SC Setup, to format |
| VERIFY(10) | Apple HD SC Setup of 7.5.3, after a format |
| WRITE AND VERIFY(10) | None of those we tested. It is a normal write: the host reports errors |
| SEEK(6) | Hard Disk ToolKit 1.8, at each start. It reports a disk error without it |
| Any other | An error: CHECK CONDITION, then "illegal request" |

- `--diag=scsi` shows every command, and the errors.
- **An error of the host**, such as a full disk, is a medium error for the Mac, and a message
  for the user.
- **MODE SENSE:** the values in pages 1 and 3 are 0, except the size of the blocks. Nothing needed
  the others.
- **MODE SELECT** is accepted and forgotten, but blocks of another size than 512 bytes are refused.
- **FORMAT UNIT does nothing:** all the blocks are good, and they keep what they had, as the
  standard allows. So it costs nothing in the COW file. The tool then erases and writes what it
  needs. A list of bad blocks is refused.
- **READ BUFFER** is refused. The tool asks for it first, and goes on without it.

### The CD-ROM drive

An **AppleCD SC** (`SONY CD-ROM CDU-8001`, 1988), Apple's first. The code also has the AppleCD 300
(`CDU-8003A`, 1993), as another `ScsiCdrom::Model`, but nothing chooses it yet.

What Apple's drivers check, seen in the one on the Restoration CD of 9/94 and in 5.1.7, from System
7.5.3:

| | |
|---|---|
| MODE SENSE, page $30 | It must say `APPLE COMPUTER, INC`. Without it, the driver ignores the drive, whatever its name |
| The name, in INQUIRY | Any. It knows `CDU-8001` to `8005`, `CR-8004`, `CR-8005` and `CDR-8004`, and doesn't use them all in the same way |

| Commands | When |
|---|---|
| READ(6) | The ROM looks for a driver. Then for everything, one block or more at a time |
| INQUIRY, MODE SENSE(6), MODE SELECT(6) | When the driver starts |
| TEST UNIT READY | Again and again, until there is a disc |
| The table of contents, READ CAPACITY | For each new disc |
| PREVENT ALLOW MEDIUM REMOVAL | To lock the disc, and before ejecting it |
| `$C0` on an AppleCD SC, START STOP UNIT on the others | To eject |
| READ(10), REQUEST SENSE | Not specific to CDs |

#### Why an old drive

On a newer drive, the discs that we have from before 1995 don't start any Mac that we emulate.
Apple's driver on them:

- **With a CDU-8001,** asks for blocks of 512 bytes. All the transfers are simple.
- **With the later ones,** keeps blocks of 2048, and throws away what the Mac didn't ask for. For
  that, it gives the ROM a list of steps (a TIB): a loop for the whole blocks, *then* the last one.

**The ROMs of the Plus, SE, SE FDHD, Classic and Mac II have a bug:** at the end of a loop
(`scLoop`), they end the list, without an error. The last block stays in the drive, the driver sees
an error, and the Mac ejects the disc. A Plus crashes.

The IIx, IIcx and SE/30 have the ROM of the II FDHD, so the bug too, at `$408267FE`.
The ROM of the LC doesn't have it: with the later drive too, it starts from our discs of 6.0.8 and 7.1.

The ROM of the PowerBook 100 goes on after a loop. The drivers from 1995 bring their own copy of
that code, so they work with any drive.

A real SE does the same, with a ZuluSCSI and the Restoration CD of 9/94. As a `CR-8004`, it sends
the same 41 commands as ours with an AppleCD 300, and ejects the disc. As a `CDU-8001`, it starts.

#### What changes between the models

The values are in the ROM of each drive: the
[AppleCD SC](https://github.com/fstark/maxivmac-docs/blob/master/hardware/applecd-sc/README.md), version 3.2i, which we have with notes on
its code, and the
[AppleCD 300](https://ftp.mirrorservice.org/sites/www.bitsavers.org/pdf/sony/cdrom/CDU561-25/), the
same in versions 1.7w, 1.8f and 1.9a.

| | AppleCD SC | AppleCD 300 |
|---|---|---|
| INQUIRY | SCSI-1, 54 bytes | SCSI-2, 36 bytes |
| Table of contents | `$C1`, below. No READ TOC | READ TOC |
| Ejecting | `$C0`, or START STOP UNIT | START STOP UNIT |
| No disc | Error 2/B0 | 2/3A |
| Ejecting a locked disc | Error 5/80 | 5/53 |
| MODE SENSE, pages | $00, $01, $02, $20, $30 | $01, $02, $0D, $0E, $30, $31 |

**`$C1`** has 10 bytes. The top two bits of byte 9 say what to send. Everything is in BCD:

| | Answer |
|---|---|
| 0 | The first and last track, and two zeros |
| 1 | The end of the disc: minute, second, frame, and a zero |
| 2 | From the track in byte 5, for each one: what it is, minute, second, frame. We send `$14` for data, as MAME does |

Apple's driver only asks for 1 while starting. If the drive refuses, our Plus hangs, and the others
go on. The other commands of the AppleCD SC (`$C2`, `$C3`, `$C8` to `$CD`) are about sound, or not
used.

#### Both models

- **Blocks** are of 2048 bytes, or 512 after a MODE SELECT.
- **A new disc:** the next command fails with "unit attention", once. The driver reads the disc
  again when it sees that.
- **The table of contents** always describes one track of data.
- **MODE SENSE** knows the pages of the real drive, with its values. MODE SELECT accepts them, but
  only changes the size of the blocks.

  | Page | |
  |---|---|
  | $01 | Errors: how many times to read again. Apple's drivers ask for it, probably just to change the size of the blocks, and give up without it |
  | $02 | When to leave the bus to others |
  | $0D | Seconds in a minute, and sectors in a second |
  | $0E | Sound: channels and volumes. There is no sound yet |
  | $00, $20 | Unknown |
  | $30 | `APPLE COMPUTER, INC` |
  | $31 | Speed: 0, 1 or $FF, which is the value at the start and the one that Apple's driver sets. The firmware's command $DA sets it too; we don't have that one |

### The network card

A DaynaPORT SCSI/Link. Its commands come from the fork ([section 7](#7-existing-work)). What Dayna's
driver 1.2.5 sends:

| Command | What it does |
|---|---|
| READ (`$08`) of 1 byte, and INQUIRY (`$12`) | While the Mac starts, to find the card. The READ must fail: it isn't a disk |
| ENABLE (`$0E`) | On and off. Both drop the frames that wait |
| `$09` | The hardware address, and three counters. The last is the frames that were lost |
| SET MULTICAST (`$0D`) | The groups that the Mac listens to |
| WRITE (`$0A`) | Sends frames, each after its size, until a size of 0 |
| READ (`$08`) of 1524 bytes, every 4 to 10 ms | The next frame, or a size of 0 |

- **It stays enabled when the Mac resets the bus.** Dayna's driver does that when a PowerBook wakes, and then goes on. Only a
  restart turns the card off.
- **A frame** in a READ comes after 6 bytes, its size and flags, and ends with its checksum. Flag
  `$10` says that another one is ready. The real card can send several in one READ: ours sends one.
- **Also answered,** from the fork, but not seen: SET MODE (`$0C`), which changes the hardware
  address, WRITE of one frame without its size, `$80`, MODE SENSE and TEST UNIT READY.
- **The frames that wait** aren't in the state: a checkpoint loses them, as a real network can.

### Fast reads and writes

In a fast transfer, the Mac moves bytes without handling the signals of the bus (pseudo-DMA). Two
details of the real chip matter, as the Mac waits for them:

**In a read,** the chip takes each byte before the Mac asks for it, so the disk has already
dropped its request (REQ). After each block, the System of a Mac II waits until REQ is low. Without
this, it hangs while starting.

**At the end of a write,** the ROM of the Plus waits until the chip asks for one more byte (DRQ),
although the disk is already in its next phase. The real chip does ask, until the next byte or the
end of DMA mode. It doesn't after a read. Without this, a Plus hangs at its first write.

### What is not emulated

| Missing | Consequence |
|---|---|
| Time | The bus is always ready at once |
| CD audio | The commands are refused, and there are no images with audio tracks |
| Disconnect and reselect | A device keeps the bus until its command is over |
| Other computers on the bus, target mode | The Mac always wins the bus, and is never addressed |
| Parity | Never an error |
| Messages, except IDENTIFY, ABORT and BUS DEVICE RESET | Ignored, not refused. Those of several bytes are read as several messages |
| Commands of more than 16 bytes | Cut to 16 |
| Interrupts | The chip computes its two lines, but they go nowhere. On a real Mac II they go to VIA2, but the ROM, 6.0.8, 7.1 and 7.5.3 never enable them |
| Bus errors, on the Mac II | See section 5 |

**To check with real drivers:** the chip sets "end of DMA" when the phase changes during a fast
transfer. The data sheet ties that bit to another signal.

---

## 5. Models

| Models | What it takes |
|---|---|
| Plus | Done |
| SE, SE FDHD, Classic | Done. Same chip, and their ROMs only use single bytes too |
| Mac II | Done. Same chip, other ways to reach it: see below |
| 128K, 512K, 512Ke | No SCSI |
| PowerBook 100 | Done. Same chip as an SE. It starts from a SCSI disk with 6.0.8 and 7.1 |

### Mac II

What its ROM, Apple's driver, and Systems 6.0.8, 7.1 and 7.5.3 use. It starts from a SCSI disk with
all three:

| Address | What for | Sizes |
|---|---|---|
| `$50F10000` | The registers | Bytes. Others are refused |
| `$50F12060` | Reads that check each byte: the first blocks, while starting | Bytes |
| `$50F06060` | Fast reads | Longs, with bytes before and after |
| `$50F06000` | Fast writes | The same |

- **The driver** only calls the SCSI Manager. The System replaces the ROM's transfer routines with
  its own, which use the same addresses.
- **We ignore the rest of the address** in the two fast ranges, `$50006000` and `$50012000`. They
  work in 24-bit and 32-bit modes.
- **Longs** are split into bytes, the high byte first.
- **The end of a transfer in the middle of a long:** these routines never go past the size that
  their caller gives, and read the last bytes one by one. It happens only if the disk sends less
  than expected.

  | | The missing bytes |
  |---|---|
  | A real Mac II | The CPU waits for them, then gets a bus error |
  | Here | Reads give what is on the bus, normally 0. Writes are lost. The Mac goes on at once, and still gets the status |

- **Bus errors** aren't needed ([#49](https://github.com/fstark/maxivmac/issues/49)). The System
  has a handler for them, for a disk that is too slow, and ours always answers at once.
- **Shut Down** turns a Mac II off, and the emulator stops, with SCSI disks only too.

The IIx, IIcx and SE/30 work as the Mac II, except that an access to an empty address is a bus
error: see [M68030.md](M68030.md). The LC is a different machine
([#12](https://github.com/fstark/maxivmac/issues/12)).

---

## 6. Open questions

- **Which way by default?** A plain volume should keep using the `.Sony` driver. For a
  partitioned image, SCSI makes more sense, but it would change how existing Macs start.
- **When has the Mac shut down?** A Mac ejects its floppies, and so our disks, when it shuts
  down. A tool in the Mac can ask the emulator to stop at the last one. SCSI disks don't count,
  so they don't prevent it. But with SCSI disks only, nothing is ejected, and a compact Mac stays
  at "You may now switch off your Macintosh". The disks are flushed when the user quits.

---

## 7. Existing work

| Project | Licence | What is useful |
|---|---|---|
| [The fork by matthewdeaves](https://github.com/matthewdeaves/maxivmac) | GPL 2 | The bus, for the Plus and SE type of Mac, written for our code. One device, the network card: Mikhail Kandel's [DaynaPORT for Mini vMac](https://github.com/MikhailKandel/minivmac). No disk, no Mac II. See [INTEL.md](../INTEL.md#scsi) |
| [Snow](https://github.com/twvd/snow) | MIT | The Plus to the Mac II and later. Hard disk, CD-ROM with audio, DaynaPORT, printer. In Rust, so a reference rather than code to copy |
| [MAME](https://github.com/mamedev/mame) | BSD, for the two files read | Mac II addresses (`macii.cpp`), and a clear description of fast transfers (`macscsi.cpp`) |
| [BlueSCSI](https://github.com/BlueSCSI/BlueSCSI-v2) | GPL 3 | Behaviour of real devices |

**Licences:** Mini vMac's files are under version 2 of the GPL only, so GPL 3 code can't be
copied here. That includes BlueSCSI's CD-ROM code. Its `network.c` has its own permissive
licence, and can be used. Check the header of each file before taking anything.

---

## 8. Order

1. The bus, from the fork: done.
2. A hard disk, for the 68000 Macs: done. [`imgutil`](../IMGUTIL.md) makes the images.
3. The Mac II: done.
4. Blank disks and formatting: done.
5. CD-ROM, and changing it while the Mac runs: done, with data only.
6. Scanner.

The network card is done too.
