# PRAM

The 256 bytes that the battery of a Mac keeps while it is off: the startup disk, 32-bit addressing, the volume of the
speaker. In the panel it is the **Battery**, see [EDIT_PANEL.md](EDIT_PANEL.md).

## Where it is kept

| Machine | |
|---|---|
| A `.mac` folder of the user | `pram-MODEL.bin` in it, such as `pram-II.bin` |
| A template | Nowhere: each start is that of a new Mac. **Keep this Mac** writes it in the new machine |
| A plain `.mac` file, or `--model` | Nowhere, so a test always starts in the same way |
| Any, with `--pram=FILE` | In that file |
| Any, with `--discard-disks` | Nowhere, except with `--pram` |

- **Each model has its own file.** The bytes don't mean the same on a Plus and on a Mac II. After a change of model, the Mac
  starts as new, and going back to the first model brings its settings back.
- **No file means a new Mac.** One appears with the first change, half a second after it, so a crash loses nothing.
- **Reset deletes the file.** So the panel can do it for a Mac that can't start any more.
- **A new Mac** has the values of `RTCDevice::init()`, most of them from Mini vMac. They aren't those of a dead battery:
  see `$01` below.
- **After `restore`,** the file goes back to what it was at the checkpoint.

The file is read and written by `src/config/pram_file.cpp`, and `src/core/saved_pram.cpp` decides when.

## What the bytes mean

What the control panels of 6.0.8, 7.1 and 7.5.3 wrote, seen on 2026-12-29. The panel shows only these
(`src/launcher/battery.cpp`).

| Byte | Macs | Meaning |
|---|---|---|
| `$01`, bit 7 | SE and later | Set: doesn't wait for a disk at SCSI ID 0. See [SCSI.md](SCSI.md). Seen on an SE and a Mac II |
| `$08`, bits 0 to 2 | All | Volume of the speaker, 0 to 7. Seen on a Plus and a Mac II. The volume of the alerts in 7.5 isn't in the PRAM |
| `$0B` | All | Bits 2 and 3: how many times a menu item blinks, 0 to 3. Seen on a Plus. Bit 4: start from the external floppy drive (*Inside Macintosh*, Operating System Utilities). It also has the speed of the mouse. Not shown in the panel |
| `$58` | LC | Mode of its video at startup: the same values, and `$84` thousands. `$59` and `$5A`: the monitor it was for |
| `$48` | Mac II, IIx, IIcx | Mode of the video card at startup: `$80` black and white, `$81` 4 colors, `$82` 16, `$83` 256. See [VIDEO.md](VIDEO.md) |
| `$49` | Mac II, IIx, IIcx | Size of the screen for the next start, chosen in the Options of Monitors: `$80` plus the number of the size in our card. 0: none chosen. Not shown in the panel. See [VIDEO.md](VIDEO.md#changing-the-size) |
| `$46` to `$75` | II family | 8 bytes for each slot, from `$9` to `$E`. `$48` is in those of slot `$9`. The screen of an SE/30 is in slot `$E`: its mode, always `$80`, is at `$70`, and `$71` stays empty, as it has one size |
| `$77`, bit 1 | PowerBook 100 | Set: it doesn't sleep by itself when it is plugged in, and ours always is. Not shown in the panel |
| `$78` to `$7B` | SE and later | Startup disk. `$7A` and `$7B` are the number of its driver, -33 for SCSI ID 0 to -39 for ID 6. A new Mac has -2: none chosen. Seen on an SE and a Mac II, with IDs 2 and 5 |
| `$8A` | Mac II, IIx, IIcx, SE/30, LC | `$05`: 32-bit addressing is on. `$00`: off |

The PowerBook 100 only has 128 of the 256 bytes: see [POWERBOOK100.md](POWERBOOK100.md#the-pmu). The others read as 0 in
its file.
