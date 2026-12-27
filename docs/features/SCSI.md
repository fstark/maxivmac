# SCSI

What we want from SCSI, and what we know about getting there.

**Status:** step 1 of the [order](#8-order) is done: the chip and the interface for devices.
There is no device yet, and no option to add one, so nothing changes for the Mac.

---

## 1. Today

The chip is emulated (section 4), but it only answers once a device is attached, and
nothing attaches one. Until then the stub from Mini vMac answers
(`src/devices/ncr5380_legacy.cpp`). It lets a Mac's ROM look for SCSI devices at start-up
and find none. It could go: see the [open questions](#6-open-questions).

Disks go through the ROM's floppy driver (`.Sony`), which we patch: the Mac sees each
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
6. **A network card.** See [NETWORKING.md](NETWORKING.md) for what we have today.
7. **A popular image scanner,** last. It would "scan" a picture from the host. The hard part
   is finding the documentation of its commands.

### For every device

- **Choosing it:** which device is at which SCSI ID (0 to 6), in the `.mac` file, and later
  in a visual inspector and editor. A `disk` line holds only a path today, so this waits
  for a more structured `.mac` format, like the settings in [COW.md](COW.md).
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
| Added while the Mac runs | Yes | CD-ROM: yes. Hard disk: to be decided |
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
- **Disks** read and write their image through the same layer as the `.Sony` driver. Once that
  layer uses COW files, flush and discard work the same for both.

| File in `src/devices/` | Role |
|---|---|
| `scsi.{h,cpp}` | Connects the chip to the Mac's memory, and owns the devices |
| `ncr5380.{h,cpp}` | The chip and the bus. Needs nothing else of the emulator |
| `ncr5380_legacy.cpp` | The old stub |
| `scsi_target.h` | What a device implements, `ScsiTarget` |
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
- `busReset()` and `abort()` end a command at any point.
- `cdbLength()` is for commands whose length the standard doesn't give.

### State

The chip keeps all its state in `Ncr5380State`, as [SNAPSHOTS.md](SNAPSHOTS.md) asks: plain
data, without pointers, so it can be copied in the middle of a transfer. A device must do
the same, and its buffer is part of its state. Which devices are attached isn't state.

### What is not emulated

| Missing | Consequence |
|---|---|
| Time | The bus is always ready at once |
| Disconnect and reselect | A device keeps the bus until its command is over |
| Other computers on the bus, target mode | The Mac always wins the bus, and is never addressed |
| Parity | Never an error |
| Messages, except IDENTIFY, ABORT and BUS DEVICE RESET | Ignored, not refused. Those of several bytes are read as several messages |
| Commands of more than 16 bytes | Cut to 16 |
| Interrupts | The chip computes its two lines, but they go nowhere yet. On the Mac II they go to VIA2 |
| Fast transfers on the Mac II | See section 5 |

**To check with real drivers:** the chip sets "end of DMA" when the phase changes during a fast
transfer. The data sheet ties that bit to another signal.

---

## 5. Models

| Models | What it takes |
|---|---|
| Plus | The first target |
| SE, SE FDHD, Classic | Same chip. Their ROMs move data in larger blocks, so test them early |
| Mac II | Same chip, other ways to reach it: see below |
| 128K, 512K, 512Ke | No SCSI |
| PowerBook 100 | Doesn't start today (DEV-14) |

### Mac II

It's a modest addition. MAME and Snow both do it.

- **Addresses:** the registers are at `$50010000`, which we map. Fast transfers use
  `$50006000` and `$50012000`, which we don't.
- **Long accesses:** the CPU reads or writes four bytes at once there, and the hardware
  splits them. `MMDV_Access()` accepts only single bytes for SCSI.
- **Waiting:** a real Mac pauses the CPU until the next byte is ready, then raises a bus
  error if it takes too long. If our devices always answer at once, we should need neither,
  so this probably doesn't depend on
  [bus errors](https://github.com/fstark/maxivmac/issues/49).
- **Interrupts** go through VIA2.

The IIx, IIcx and SE/30 need a 68030 first
([#16](https://github.com/fstark/maxivmac/issues/16)). The LC is a different machine
([#12](https://github.com/fstark/maxivmac/issues/12)).

---

## 6. Open questions

- **Which way by default?** A plain volume should keep using the `.Sony` driver. For a
  partitioned image, SCSI makes more sense, but it would change how existing Macs start.
- **When has the Mac shut down?** A Mac ejects its floppies, and so our disks, when it shuts
  down, and the emulator can use that to stop. A SCSI hard disk isn't ejected. A Plus can't
  switch itself off either, so its disks would be flushed only when the emulator quits.
- **Apple's formatting tool** is known to refuse drives that Apple didn't sell. Snow answers
  a special request (MODE SENSE, page `$30`) with `APPLE COMPUTER, INC.`. To be tested.
- **Can the old stub go?** Probably. We tried the real chip without any device: the Plus, SE,
  SE FDHD, Classic and Mac II start in exactly the same time. The goldens would have to be
  recorded again, because a few registers read differently.
- **The 512Ke has SCSI registers,** and shouldn't. On a bus reset, the stub also sets the bit
  of low memory that says "this Mac has SCSI" (`$0B22`), so a 512Ke looks for devices. Real
  Macs don't need this: their ROM sets the bit. The real chip doesn't do it.

---

## 7. Existing work

| Project | Licence | What is useful |
|---|---|---|
| [The fork by matthewdeaves](https://github.com/matthewdeaves/maxivmac) | GPL 2 | The bus, for the Plus and SE type of Mac, written for our code. One device, a DaynaPORT network card. No disk, no Mac II. See [INTEL.md](../INTEL.md#scsi) |
| [Snow](https://github.com/twvd/snow) | MIT | The Plus to the Mac II and later. Hard disk, CD-ROM with audio, DaynaPORT, printer. In Rust, so a reference rather than code to copy |
| [MAME](https://github.com/mamedev/mame) | BSD, for the two files read | Mac II addresses (`macii.cpp`), and a clear description of fast transfers (`macscsi.cpp`) |
| [BlueSCSI](https://github.com/BlueSCSI/BlueSCSI-v2) | GPL 3 | Behaviour of real devices |

**Licences:** Mini vMac's files are under version 2 of the GPL only, so GPL 3 code can't be
copied here. That includes BlueSCSI's CD-ROM code. Its `network.c` has its own permissive
licence, and can be used. Check the header of each file before taking anything.

---

## 8. Order

1. The bus, from the fork: done. No device yet, so nothing changes for the Mac.
2. A hard disk, and a Plus that starts from it. [`imgutil`](../IMGUTIL.md) makes the images.
3. SE and Classic, then blank disks and formatting.
4. Mac II.
5. CD-ROM, and changing it while the Mac runs.
6. Scanner.

The network card can come at any time after the bus.

SCSI and [COW files](COW.md) don't depend on each other, and can come in either order. A
disk only asks to read or write blocks, and says when it is done with the image, through the
same few functions as the `.Sony` driver. COW can then be added under both without touching
the SCSI code much. "Done" is when the changes are flushed or discarded: at eject for a CD or
a cartridge, but a hard disk is never ejected (see the open questions).
