# Tool Disk

A read-only 800KB HFS disk image containing the maxivmac guest-side
tools.  Built from host-side artifacts and mounted on demand via an
overlay button.

## Contents

| File | Source | Description |
|------|--------|-------------|
| README | `macsrc/tooldisk/README` | Plain-text install instructions (ASCII, type `TEXT`/creator `ttxt`) |
| maxivmac INIT | `macsrc/init/maxivmac INIT` | Host-integration INIT (clipboard sync, shared drive, host commands) |
| ImportFl | `macsrc/tooldisk/ImportFl` | Import a file from the host (minivmac utility) |
| ExportFl | `macsrc/tooldisk/ExportFl` | Export a file to the host (minivmac utility) |
| TeachText | `macsrc/tooldisk/TeachText` | Apple's text editor, to read the README and edit text files. The one of 1988, as TeachText 7 needs System 7 |

## README Content

The README includes:

- Version number
- Compatibility: tested with System 6.0.8, 7.0.1, 7.1 and 7.5.3
- INIT installation instructions ("drag into System Folder, restart")
- Clipboard sync: automatic copy/paste, MacOS Roman ↔ UTF-8
  conversion, text and images (PICT) supported; caveat about apps
  with private scraps needing an app switch to discover changes
- Shared drive: host folder mounted as a Mac volume, file name
  mapping, MacOS Roman conversion for text files including line endings, automatic
  Type/Creator assignment, drag-and-drop a host folder to
  automatically mount it
- Host commands: Launch (start an app from host), ExitToShell (quit
  to Finder), ShutDown (clean power-off)
- ImportFl / ExportFl description (these are the minivmac versions)
- What TeachText is for

## Disk Image

- Format: 800KB HFS
- Volume name: `maxivmac Tools`.  The version is in the README: HFS allows 27 characters, too
  few for a version such as `v0.1.0-alpha.1-52-g5115bf9`
- Created from scratch at build time using `hformat` + `hcopy`
- Always locked for the Mac, whatever the permissions of the file, see
  [below](#always-locked)
- No custom Finder icon positions (auto-arranged by Finder)

## Source Layout

```
macsrc/tooldisk/
├── README              (plain text, LF — converted to CR at build time)
├── ExportFl            (pre-built binary, checked in)
├── ._ExportFl          (AppleDouble resource fork)
├── ImportFl            (pre-built binary, checked in)
├── ._ImportFl          (AppleDouble resource fork)
├── TeachText           (pre-built binary, checked in)
├── ._TeachText         (AppleDouble resource fork)
└── build-tooldisk.dbg  (debug script: wait for Finder, quit)
```

The INIT is not stored here — it comes from `macsrc/init/maxivmac INIT`
(+ `._maxivmac INIT`) after running `build-init.sh`.

## Build Script

`build-tooldisk.sh` at the repository root.  Separate from
`build-init.sh` because the Tool Disk is a packaging layer above the
INIT — future guest-side apps (cdev, reimplemented import/export)
will be additional inputs.

### Prerequisites

- `hfsutils` installed (`brew install hfsutils`)
- `ad2bin` built (`bld/macos/ad2bin`)
- `build-init.sh` has been run (INIT compiled)
- `macsrc/tests/608.hfs` (System 6.0.8; a temporary copy, with the INIT, is
  booted to create the Desktop file)
- `bld/macos/maxivmac` built (for the headless Finder step)

### Flow

```bash
# 1. Create fresh 800K HFS image, as a temporary file
dd if=/dev/zero of=/tmp/tools.hfs bs=1024 count=800
hformat -l "maxivmac Tools" /tmp/tools.hfs

# 2. Convert AppleDouble files to MacBinary via ad2bin
ad2bin "macsrc/init/maxivmac INIT"
ad2bin "macsrc/tooldisk/ImportFl"
ad2bin "macsrc/tooldisk/ExportFl"
ad2bin "macsrc/tooldisk/TeachText"

# 3. Mount and copy artifacts
hmount /tmp/tools.hfs
hcopy -r /tmp/README.mac ":README"
hattrib -t TEXT -c ttxt ":README"
hcopy -m "macsrc/init/maxivmac INIT.bin" ":maxivmac INIT"
hcopy -m "macsrc/tooldisk/ImportFl.bin" ":ImportFl"
hcopy -m "macsrc/tooldisk/ExportFl.bin" ":ExportFl"
hcopy -m "macsrc/tooldisk/TeachText.bin" ":TeachText"
humount

# 4. Boot emulator to let Finder create Desktop file.  This needs the temporary file:
#    the Mac can't write to data/system/tools.hfs
maxivmac --headless --model=MacII --dbg-script=macsrc/tooldisk/build-tooldisk.dbg \
    /tmp/boot.hfs /tmp/tools.hfs

# 5. Copy it into place, as a new file, and make it read-only
rm -f data/system/tools.hfs
cp /tmp/tools.hfs data/system/tools.hfs
chmod 444 data/system/tools.hfs
```

The README is converted from LF to CR before copy:
```bash
tr '\n' '\r' < macsrc/tooldisk/README > /tmp/README.mac
```

`ad2bin` (in `tools/ad2bin/`) converts macOS AppleDouble (._file + data
file) to MacBinary II format, which `hcopy -m` can inject with both
forks and correct type/creator metadata.

### Output

`data/system/tools.hfs` — ready to be mounted in the guest.

## Runtime Location

`data/system/tools.hfs` relative to the binary, resolved via the
standard Data Directory mechanism.

## Always Locked

The Mac can never write to the Tool Disk.  The file permissions are not enough: git doesn't
keep the `chmod 444` of the build script, so in a checkout the file is writable, and the Finder
changed it at each use.

- `Sony_Insert1()` recognises the file by its path (`IsToolDisk()`), so it doesn't matter
  whether it comes from the overlay, a dropped file or the command line, or is put back after a
  restart.  A copy elsewhere is an ordinary disk.
- The Mac sees a locked disk, and gets "write protected" if it tries to write.
- It is opened as in [discard mode](COW.md#2-flush-or-discard), so the file can't change and
  several emulators can use it at the same time.
- In the overlay's list of disks it is shown as *Locked*, without the *Keep changes* checkbox.
  `guest disk keep` refuses it.

## Overlay UI

### Button Placement

In the Information section of the control overlay, right-aligned on
the same line as the INIT version display.  The flow reads left to
right: "status → action."  The button includes the maxivmac floppy
icon (`data/defaults/floppy-color.png`) alongside the text label.

### Button States

| INIT state | Button label | Enabled? |
|---|---|---|
| No INIT reported | Install Tools (T) | Yes |
| Any INIT present | Update Tools (T) | Yes |
| Tool Disk already mounted | Tools Mounted | No (greyed) |
| `tools.hfs` not found | Install Tools (T) | No (greyed, tooltip: "Tool Disk not found") |

### Keyboard Shortcut

**T** — available in the overlay context.

### Behaviour

- Calls `Sony_Insert1()` with the path of `data/system/tools.hfs`, which mounts it locked
- Disk stays mounted until the user ejects from the guest (standard
  Mac behaviour)

## INIT Version Display

The Information section already shows the INIT version string
(reported via `kCmdInitIdent` at boot).  Extend this to show
freshness:

```
Mac Plus • System 6.0.7 • INIT dev-0054e84 (up to date)
Mac Plus • System 6.0.7 • INIT dev-0054e84 (outdated)
Mac Plus • System 6.0.7 • No INIT installed
```

The INIT is up to date when it reports the version of the INIT we ship,
which is compiled into the app (see [INIT_VERSION.md](INIT_VERSION.md)).

## Future Work

- Custom guest-side apps (cdev for emulator control, reimplemented
  import/export) added as new inputs to `build-tooldisk.sh`
- Auto-mount on first boot (detect missing INIT, mount Tool Disk
  automatically)
- INIT auto-update (host writes updated INIT directly to guest boot
  disk)
