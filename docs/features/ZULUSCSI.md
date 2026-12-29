# ZuluSCSI cheat sheet

How to use the disks of maxivmac on a real Mac, with a [ZuluSCSI](https://zuluscsi.com): an adapter
that shows files on an SD card as SCSI devices.

**Tried on real Macs:** a Plus and an SE, with a ZuluSCSI Pico, firmware 25.08.05. What we only
read in [its manual](https://github.com/ZuluSCSI/ZuluSCSI-firmware#readme) or its source is marked
*(manual)*.

## The settings

`zuluscsi.ini`, at the root of the card:

| For a Plus | For the other Macs |
|---|---|
| `[SCSI]`<br>`System = "MacPlus"` | `[SCSI]`<br>`System = "Mac"` |

**A Plus needs its own setting.** With `"Mac"`, ours read one block of the first disk, and didn't
start. Change the line when you move the card to another Mac.

To find out why something fails, add `Debug = 1`, and take it out afterwards.

## The names of the files

The name says what the device is, and its SCSI ID:

`HD50_512 My disk.hda` is a hard disk at ID 5:

| Part | Meaning |
|---|---|
| `HD` | The device: `HD` is a hard disk, `CD` a CD-ROM drive |
| `5` | The SCSI ID |
| `0` | Always 0 |
| `_512` | The size of a block. Leave it out for a CD |
| ` My disk` | Any text, or nothing |

| You want | Name |
|---|---|
| A hard disk at ID 0 | `HD00_512.hda` |
| A hard disk at ID 5 | `HD50_512.hda` |
| A CD-ROM drive at ID 3 | `CD3.iso` |

- **The ID is only the third character.** `HD10` is ID 1, not 10.
- **IDs go from 0 to 6.** The Mac itself is 7.
- **To put a file aside,** start its name with an `x`: `xHD50_512.hda`. Any name that doesn't start
  with `HD`, `CD` or another known device is ignored.
- **One file for each ID.** Beware of copies: `HD50_512 copy.hda` is also ID 5. The ZuluSCSI uses
  the first one it finds, and says "already in use" in its log *(manual)*.

## Which files work

| From maxivmac | On the card |
|---|---|
| A SCSI hard disk | Copy it as it is |
| A CD | Copy it as it is |
| A floppy, even a fat one | It has no partitions and no driver. Make a hard disk from it first: `imgutil mkdisk system.hfs -o HD00_512.hda` |

- **Shut the Mac down first** in maxivmac: what it wrote is only in the file once it is closed.
- **The other way works too:** a hard disk from the card can be used in maxivmac. It has what the
  real Mac wrote.
- **A file over 4 GB** needs a card in exFAT *(manual)*.

## Which ID to choose

| | |
|---|---|
| **ID 0** | The internal hard disk. If there is none, an SE, a Classic or a Mac II can show a gray screen for 15 to 20 seconds. See [SCSI.md](SCSI.md#the-wait-for-a-hard-disk-at-id-0) |
| **ID 3** | The usual place of a CD-ROM drive |
| **An ID that is taken** | Not possible: check the Mac's own hard disk, if it still has one |

**A Plus with several disks** can restart forever. Give the highest ID to a disk with Apple's driver,
from Apple HD SC Setup or `imgutil`. Tried on a real Plus:

| Apple's driver | Silverlining 5.31 | |
|---|---|---|
| ID 5 | ID 0 | Starts |
| ID 0 | ID 5 | Restarts forever |

## Starting from an old CD

A CD from before 1995 may be ejected at startup, because `System = "Mac"` gives a later drive, a
`CR-8004`. Make it an AppleCD SC, by adding this to `zuluscsi.ini`, with the ID of the CD
*(the names of the settings are from the manual)*:

```ini
[SCSI3]
Vendor = "SONY"
Product = "CD-ROM CDU-8001"
```

A real SE starts from the Restoration CD of 9/94 with a CDU-8001, and ejects it with a `CR-8004`.
[SCSI.md](SCSI.md#why-an-old-drive) explains why.

## When it doesn't work

Read `zululog.txt` on the card. It is written again at each start, so copy it before the next try.

| In the log | It means |
|---|---|
| `using system preset "MacPlus"` | The setting that is really used |
| `Opening /HD50_512.hda for id:5` | The file was found, at this ID |
| `Valid Macintosh disk image detected` | It has a driver descriptor, as a Mac needs. Only with `Debug = 1` |
| `is not contiguous` | Only slower |
| `SELECTION: 5`, with `Debug = 1` | The Mac talks to ID 5. Without any, it doesn't see the ZuluSCSI |
| `timeout`, just after the start | Check `System`, above |
| `WATCHDOG TIMEOUT` | The Mac stopped in the middle of an exchange: it probably crashed |

**No sign of life on a Plus?** Other owners say that a Plus doesn't power the terminators of the SCSI
bus, so it may not power the ZuluSCSI either. Try its USB port.
