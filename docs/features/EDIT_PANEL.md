# Edit Panel

How to change a Mac: its model, its screen, its disks, and what is plugged into it. For the reasons behind the design, see
[MACHINES.md](../specs/MACHINES.md).

![The edit panel](machines/panel.png)

**Nothing on the page is a control. You click the thing you want to change**, and a small panel opens beside it. The mouse
outlines what can be clicked.

| You click | You can change |
|---|---|
| The monitor, or the text about the screen | The monitor, and the video memory. Each monitor has one size, except **Multiple Scan**, where the Mac chooses. Three dots tell the color monitors from the gray ones, which show the colors of the Mac [as grays](VIDEO.md#gray-monitors). The memory decides how many colors there can be: the last line says it, as under the Mac. The colors are then chosen in the Mac, in Monitors, and the size of a Multiple Scan in its Options. On a compact Mac, the size of its screen |
| The **i** beside that text, with a Multiple Scan monitor | Nothing: it lists the largest size for each number of colors |
| The Mac, or the text about it | The model and the memory |
| A floppy | Whether what the Mac writes is kept, and which one the Mac tries first |
| **Saves** or **Forgets** on a floppy or a hard disk | The same, in one click |
| **Add a floppy** | An image, or a new empty floppy that the Mac formats |
| A SCSI device | Its ID, its disc, and whether what the Mac writes is kept |
| An empty SCSI ID | A hard disk, a new empty one, a CD-ROM drive, or a network card. An empty hard disk has from 5 to 2000 MB |
| **Network** | One adapter, and the forwarded ports. It says what the Mac needs |
| **Shared folders**, **Speed** | The folders, and the speed |
| **Battery** | Nothing, but you see what the Mac keeps in its [PRAM](PRAM.md), and can reset it to the settings of a new Mac |

![A change of model](machines/panel-model.png)

- **Dropping** an image on the page puts it where the Mac can use it: a volume in a drive, a partitioned disk or a CD on SCSI.
  On an empty SCSI ID, it goes there. A folder becomes a shared folder.
- **When one choice forces another,** a yellow note says so.
- **An orange light** on a SCSI device means that something can go wrong. Click it to read what.
- **Floppies and hard disks aren't the same.** A floppy is a volume without partitions, and goes in a floppy drive. A hard
  disk has partitions, and goes on SCSI. The panel refuses one in the place of the other. An image such as `7.1.hfs` is a
  **fat floppy**: a volume that is too large for a real floppy. Its icon has sides that bulge.
- **"Saves"** on a disk: what the Mac writes to it is there the next time. **"Forgets"**: it is lost when you close the Mac.
  The launcher's card shows the disks that forget.
- **The same image can be there twice** only if both forget. Otherwise the Mac would see one disk change under the other.
- **Removing** a disk never deletes its file.
- **An edit made in a text editor meanwhile stays,** except for what you changed in the panel too. A file with a mistake is
  never replaced: the panel says what to correct.
- **Save and start** also starts the Mac, and the panel stays: close the Mac, change something, and start it again. If it
  can't start, the panel says why. While the Mac is on, the button shows it.
- **Nothing is written before Save**, or before **Create** for a new Mac, not even its empty disks.
- **Values written by hand** that the panel doesn't offer, such as 8 MB in a Plus, are shown and stay until you change them.

**Under its name** are **Show in Finder**, **Edit the file**, and **Delete**, which asks first and moves the machine to the
Trash.

## Need to know

**Need to know…**, above the SCSI devices, explains a surprise that this Mac can have, such as a screen that stays gray.
It is only there when a tip applies, so it can come and go as you change the Mac.

Each tip is a text file in `data/tips`:

```
title: Your Mac waits for its internal hard disk
roms: MacSE SEFDHD Classic MacII MacIIFDHD MacIIx MacIIcx MacSE30 MacLC
roms-ok: Mac128K Mac512K Mac512Ke MacPlus
when: hard-disk no-hard-disk-at-0

The text. An empty line starts a new paragraph.
```

| | |
|---|---|
| `roms` | The Macs that have it, by the name of their ROM file. One is enough |
| `roms-ok` | Those that we checked, and that don't have it. The panel doesn't use it |
| `when` | What else must be true, all of it. Optional |

| Condition | |
|---|---|
| `hard-disk` | There is a SCSI hard disk |
| `no-hard-disk-at-0` | None is at ID 0 |
| `several-scsi-disks` | More than one SCSI disk, or a disk and a CD |
| `cd-drive` | There is a CD-ROM drive |
| `more-than-8-mb` | It has more than 8 MB of memory |
| `faster-than-real` | Its speed isn't 1× |
| `12-inch-monitor` | It has the 12-inch monitor |
| `gray-12-inch-monitor` | It has the gray 12-inch monitor |
| `multiple-scan-monitor` | Its monitor is a Multiple Scan |

A tip protects the user from a known problem first, and teaches something second. In this order:

1. **What happens, and on which Macs.** It is about the real Mac.
2. **How to avoid it.**
3. **Why,** if it is worth knowing.
4. **What is different in maxivmac,** such as a workaround. Also say if we never saw it on a real Mac.

`the-lc-experience.txt` is there for fun, and goes away at 1×. One is enough.

The addresses in the ROM and the measurements go in [SCSI.md](SCSI.md).

**With a new ROM,** a unit test fails until it is checked for each tip, and added to `roms` or `roms-ok`. Until that can be
done, add it to the list in `test/test_tips.cpp`: it says what is left to check. For now, that is the PowerBook 100, for
two of the tips.

A new condition is a line in `src/launcher/tips.cpp`.

## A Mac that is on

**Manage this Mac** in the [overlay](UI.md#control-overlay), or **Manage** in the launcher, opens the panel in a window beside it.

| At once | When you start it again |
|---|---|
| New floppies, keeping changes on those in the drives, the speed | Everything else |

The panel shows the Mac as it is now. Saving therefore also saves the speed and the disk settings that you changed in the
overlay.

The Mac keeps running while you use the panel.

It can't be renamed while it is on, because that renames its folder.

## Code

| | |
|---|---|
| `src/launcher/machine_edit` | The rules, without drawing: what works on each model, where an image goes, what forces what |
| `src/launcher/tips` | Which tips of `data/tips` apply |
| `src/platform/machine_panel` | The page. The popups are in `machine_panel_popups.cpp` |
| `src/platform/running_panel` | Its window beside a Mac that is on |
| `src/storage/image_kind` | What a disk image is |

`--ui-script` can click through it: see `panel`, `panel_start` and `panel_running` in `test/run_script_tests.sh`.
