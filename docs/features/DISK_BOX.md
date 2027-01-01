# The box of disks

Each Mac has its real floppy drives, and a box with its other floppies and CDs, in a window beside it. The code is in
`src/platform/common/disk_box.cpp` (the rules), `mac_disk_box.cpp` (the Mac that is on) and `src/platform/box_window.cpp`.

---

## The drives

| Mac | Inside | It can have | Floppies |
|---|---|---|---|
| 128K, 512K | 1 | 1 external | 400K |
| 512Ke, Plus | 1 | 1 external | up to 800K |
| SE | 1 | 1 more inside, 1 external | up to 800K |
| SE FDHD | 1 | 1 more inside, 1 external | up to 1.4 MB |
| Classic, SE/30, IIcx | 1 | 1 external | up to 1.4 MB |
| II | 1 | 1 more inside | up to 800K |
| II FDHD, IIx, LC | 1 | 1 more inside | up to 1.4 MB |
| PowerBook 100 | None | 1 external, which it starts with here | up to 1.4 MB |

From the SE on, this comes from Apple's *Designing Cards and Drivers*. The older ones are from memory. See
`src/core/floppy_drives.cpp`.

- **A Mac has one drive,** or `driveCount` in its [file](MODEL.md). One with more floppies than that in `drives` has a drive for
  each. The panel can't add one yet.
- **A Mac described by options** has 6 drives that take anything, or `--drives`, and no box. It is the same while a golden file
  is recorded or checked.

### Large volumes

An image that isn't the size of a real floppy, or that the drives of the Mac can't read, such as `7.1.hfs`, goes in one of 6
drives that come **after** the real ones, or more if its file has more of them. So on a Mac with one drive, a floppy is in drive 0, and `7.1.hfs` in drive 1. The Mac still
starts from the first disk of its file, also after a restart: see `DriveRank()`. The window doesn't show these drives.

*Exception:* a floppy of the box, or one dropped on the window, never goes there. The window says that no drive reads it.

---

## The window

It opens by itself when a disk of the box isn't in a drive at the start. Otherwise, it is **Disks…** in the
[overlay](UI.md#control-overlay). Closing it doesn't close the Mac. After a click in
it, the keyboard goes back to the Mac.

- **The drives** are on the left, and **the disks** on the right. A disk in a drive stays in its place, faded, with the name of its
  drive.
- **Click a disk:** if one empty drive can read it, it goes in. Otherwise it is *chosen*, with a blue frame, and each drive that
  could take it has a button: **Insert here**, or **Try to eject**. Click it again to change your mind.
- **Or drag it** to a drive.
- **Try to eject** presses Cmd-Shift-1 or Cmd-Shift-2 in the Mac, so that the Mac finishes with the disk first. It can be busy. Once
  a drive is empty, the chosen disk goes in, whoever ejected. From the fourth drive on, there is no such key, and no button.
- **Click a disk that is in a drive:** the frame of its drive lights up for a second.
- **Drop an image on the Mac,** or **Add a disk…**: it joins the box until the Mac is closed, and the same happens as with a click.

### The disk that the Mac asks for

With one drive, a Mac can ask for its startup disk, then the other, then the first again, dozens of times. The box gives it each one.

- The Mac calls `_SysError` with 30 in D0. At that moment, `ReqstVol` (`$3EE`) is the volume that it wants.
- It only asks for a volume that it has seen. So we note the address of each volume while its disk is in a drive, and don't
  search the box.
- If we don't know the volume, the dialog stays, and nothing happens.

It is on by default. `"insertAskedDisk": false` in the [file](MODEL.md) turns it off.

**It goes before the chosen disk.** With System 7.1 on a floppy, a Classic can eject its startup disk and ask for it at once. The chosen
disk then waits, and a second **Try to eject** works.

### Insert the next one

**When one comes out, insert the next** is for an installation from many floppies. It is off when the Mac starts. The next is the
first one after it in the box that hasn't been in a drive yet, and that this drive reads. It stops after the last.

### After a restart

- **Without a hard disk,** the floppies that the Mac last started with go back in their drives. If another one is there, and the Mac
  can't start from it, it ejects it, and then gets its own.
- **With one,** on SCSI or a large volume, they stay in the box. A blank SCSI disk, that nobody has formatted yet, doesn't count.

---

## For scripts

`guest disk box` shows the box, and does what a click does: see [SCRIPTING.md](SCRIPTING.md#guest-disk). The tests are
`box_*` in `test/run_script_tests.sh` and `test/test_disk_box.cpp`.

## Not there yet

Keeping a dropped disk, removing one, write protection, drives to add in the panel, full screen, and large volumes on SCSI.
