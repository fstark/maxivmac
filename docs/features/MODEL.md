# Model and Macintosh Definitions

Two complementary data structures describe what maxivmac can emulate
and what configurations are ready to boot.

See [GLOSSARY.md](../GLOSSARY.md) for terminology: **Model**,
**Macintosh**, **Rig**, **Launcher**.

---

## Concepts

### Model

A static, immutable description of a Macintosh hardware platform.
Defined in C++ as `constexpr` data.  Ships compiled into the binary.
The user never edits a Model.

Each of the 14 `MacModel` enum values has exactly one Model
definition.  A Model describes:

- Identity: enum id, internal name (e.g. "Macintosh Plus"), CLI
  slug (e.g. `Plus`).
- CPU: 68000, 68020 or 68030, and FPU.
- ROM: filename, expected MD5 checksum, size, base address.
- Memory: default RAM size.
- Screen: default width, height, depth (log₂ bpp).
- Devices: VIA1/VIA2, ADB, classic keyboard, RTC, PMU, ASC, classic
  sound, video card.
- Wiring: VIA port-to-wire mappings.
- Timing: clock multiplier, auto-slow parameters.

Models are the authoritative source for hardware truth.  Nothing
outside the Model definition may hard-code hardware facts.

### Macintosh

A bootable configuration that references a Model and adds everything
needed to boot: disk image(s), optional RAM/screen overrides, shared
drive(s), serial port configuration.

A Macintosh is a folder whose name ends with `.mac`, with a
`machine.json` and what belongs to it. A plain `.mac` file with the
same JSON works too.

The Launcher scans the places below, parses each `.mac`, validates
that the referenced ROM and disk(s) exist, and presents every
Macintosh on a shelf.  Those that can't boot (missing ROM, missing
disk) can't be started, and their card gives the reason.

---

## Machine Folders

```
My Mac II.mac/
├── machine.json     what the machine is
├── icon.png         its picture in the Launcher, if you chose one
├── state.json       what maxivmac noted: the System version it saw last
├── pram-II.bin      the settings that its battery keeps, once one has changed: see PRAM.md
└── disks/           the disks that belong to it
```

The name of the folder is the name of the machine.

| Where | What |
|---|---|
| `macs/` in the user's data folder (`~/Library/Application Support/maxivmac` on macOS) | The user's machines |
| `data/templates/`, from `dist/templates/` | Templates, which come with maxivmac. **They never change:** what the Mac writes is lost when it is closed. In a development build, they are in `bld/<preset>/templates` |

The same goes for every other disk of an installed app: it is never written. The code is in
`src/config/machine_folder.cpp`, and the plan in [MACHINES.md](../specs/MACHINES.md).

---

## `.mac` File Format

A `machine.json`, or a plain `.mac` file, is JSON. Only `model` is required:

```json
{
  "format": 1,
  "name": "Mac II · System 7",
  "description": "Color Macintosh with networking.",
  "model": "II",
  "memory": "8M",
  "video": [ { "memory": "1M", "monitor": { "width": 832, "height": 624 } } ],
  "drives": [
    { "image": "disks/7.1.hfs" },
    { "image": "/Users/me/Disks/Games.hfs", "keepChanges": false }
  ],
  "box": [
    { "image": "disks/Letters.dsk" }
  ],
  "scsi": {
    "3": { "type": "cdrom", "image": "/Users/me/Disks/MacTest.iso" },
    "6": { "type": "disk", "image": "disks/big.img" }
  },
  "network": {
    "ethernet": true,
    "forwardedPorts": [ { "host": 8080, "guest": "10.0.2.15:80" } ]
  },
  "sharedFolders": ["/Users/me/Documents/Mac"],
  "modemPort": "slip"
}
```

| Field | Description |
|---|---|
| `format` | Version of the format, `1`. A file with another number is refused |
| `name` | Name of the machine, for a plain file only. Default: the name of the file, without `.mac` |
| `description` | Longer text, for the user |
| `notes` | Never used by maxivmac. JSON has no comments, so they go here |
| `model` | Identifier of a `MacModel` (`Plus`, `II`, `SE`, etc.) |
| `memory` | Such as `"4M"`, `"2.5M"` or `"512K"`. Default: from the Model. Any size from `"128K"` will do, even one that no Mac had. The Mac may only see a part of it: a Plus with 8 MB uses 4. The panel only offers those that existed |
| `video` | II, II FDHD, IIx, IIcx and LC: a list of what a monitor is plugged into, with exactly one item for now. `memory`: its video memory, `"512K"`, `"1M"`, `"2M"` or `"4M"` (default) for a Mac II, `"256K"` (default) or `"512K"` for an LC. It decides [how many colors there can be](VIDEO.md#video-memory). `monitor`: its `width` and `height`, even of one that never existed, such as 1600 × 1200 on a Mac II. The Mac can only use that size, unless `multipleScan` is `true`: it then chooses among all those of the card, and the width and height, now optional, are the ones it starts in. `gray`: `true` for a [gray monitor](VIDEO.md#gray-monitors), which shows 256 grays at most. A fixed 640 × 870 is gray without it, as Apple's Portrait Display: write `"gray": false` for a color monitor of that size, which the panel doesn't offer. `colors`, beside `memory`, is rarely useful: it is the number of colors a Mac II starts in, 256 by default and at most, until its System finds its own setting on the disk. See [VIDEO.md](VIDEO.md#who-chooses-the-colours-and-the-size) |
| `screen` | The other Macs: `width` and `height` of the screen, for one that never existed. From the 128K to the Classic, the width must be a multiple of 16. On a Mac II or an LC, it is the old way to write the monitor, with `multipleScan` and `colors`. It still works, but not together with `video` |
| `drives` | The disks, each with its `image`. The Mac tries them in order. Without any, the Mac asks for a disk. `keepChanges`: `false` loses what the Mac writes to it when it is closed. Default: `true`. The same image can be there twice only if both have `false` |
| `box` | The floppies and CDs that aren't in a drive when the Mac starts, each with its `image` and `keepChanges`. See [DISK_BOX.md](DISK_BOX.md) |
| `insertAskedDisk` | `false`: when the Mac says "Please insert the disk", the user does it. Default: `true`, the disk goes in by itself |
| `driveCount` | How many floppy drives there are, up to 32. Default: one, or one for each floppy in `drives`. Large volumes don't count |
| `scsi` | The devices, by ID, `"0"` to `"6"`. The `type` is `disk`, with an `image` and `keepChanges`, `cdrom`, with an `image` or none for an empty drive, or `daynaport`, an Ethernet card. See [SCSI.md](SCSI.md) |
| `network` | `ethernet`: `true` for the network of maxivmac's own driver. `forwardedPorts`: each `host` port, such as `8080`, leads to a `guest` address and port. `"0.0.0.0:8080"` opens it to the whole network. `"protocol": "udp"` is possible. See [ETHERNET.md](ETHERNET.md) |
| `sharedFolders` | Folders of the host, mounted as shared drives |
| `modemPort` | What is on the modem port, as with `--serial-a` (e.g. `slip`) |
| `speed` | `"1x"` to `"32x"`, or `"max"`. Default: `"16x"` |
| `overlayKey` | Key that opens the overlay: `ctrl` (default), `right-ctrl`, `right-option` or `right-command`. See [UI.md](UI.md#overlay-key) |
| `case` | Look of the machine in the Launcher only. See [machine_icons](../machine_icons/README.md) |

**Paths** that start with `@` are in the `data/` folder. A relative one starts from the machine's folder, or from the
current directory for a plain file. On Windows, write them with `/`, or double each `\`.

**Unknown fields** are ignored, with a warning. A wrong value is an error that names the field, such as
`screen.width`.

**When maxivmac writes the file,** it only changes what you changed: the order, the notes and the unknown fields stay.

The code is `src/config/mac_file.cpp` and `mac_file_write.cpp`, with [JSON for Modern C++](https://github.com/nlohmann/json) in
`libs/nlohmann/`.


---

## Data Directory Layout

All runtime data lives under `data/`, a sibling directory of the
binary.  The binary resolves its own path at startup and looks for
`data/` next to it.

```
maxivmac              (binary)
data/
├── roms/             ROM files (MacPlus.ROM, MacII.ROM, ...)
├── templates/        The templates, and the disks they share
├── system/           maxivmac internal assets (tool disk with INIT, etc.)
└── debug/            Debugger .def files (traps.def, globals.def, ...)
```

### Tool Disk

The `data/system/` directory holds maxivmac's own internal assets,
notably the tool disk containing the INIT installer.  This disk is
not referenced by any `.mac` file — the code mounts it on demand
when the user requests it (e.g. "Install maxivmac extensions").

### ROM Validation

Each Model declares a ROM filename and an expected MD5 checksum.
At startup (or when the Launcher is displayed), the app:

1. Checks that `data/roms/<romFile>` exists.
2. Computes its MD5 and compares against the Model's expected hash.
3. ROM missing → Macintoshes using that Model can't be started
   ("ROM missing").
4. ROM wrong checksum → Macintoshes using that Model can't be started
   ("ROM checksum mismatch").

### Disk Validation

The app checks that each disk of a `.mac` file exists.  Any missing disk →
that Macintosh can't be started, and its card gives the reason.
A `.mac` file with zero disks is valid — the Mac boots to the
"insert disk" screen and the user can drag-and-drop a disk image.

---

## v1.0 Scope

### Models

All 14 `MacModel` values have Model definitions:
Mac128K, Mac512K, Mac512Ke, Plus, SE, SEFDHD,
Classic, PB100, II, IIFDHD, IIx, IIcx, SE30, LC.

The 512K is the 128K with four times the memory, and the same ROM: `Mac128K.ROM` (`28BA4E50`). That ROM knows neither HFS
nor 800 KB floppies, which is probably why our floppy of System 3.2 shows a sad Mac, `0F0064`. Systems 1.1 and 2.0 start.

The II FDHD is the II after Apple's SuperDrive upgrade. Only its ROM differs
here: `MacIIFDHD.ROM` (`97221136`), where the II has `MacII.ROM` (`9779D2C4`).

The Twiggy prototypes and the Japanese Plus were removed. They weren't tested, and a Japanese Mac needs more than its
ROM, starting with its keyboard.

The IIx, IIcx and SE/30 have the same ROM as the II FDHD, and a 68030: see [M68030.md](M68030.md).

The LC has its own chips and two monitors: see [LC.md](LC.md).

The PowerBook 100 has a power manager, and sleeps: see [POWERBOOK100.md](POWERBOOK100.md).

`Portable.ROM` (`96CA3846`) is here for a model to come, and nothing uses it yet.

### Bundled Macintoshes

One template for each Mac, and a second Mac II, ship with the binary, in the order of the launcher:

| Template | Disk |
|------|------|
| `Macintosh 128K.mac` | `1.1.dsk` |
| `Macintosh 512K.mac` | `2.0.dsk` |
| `Macintosh 512Ke.mac` | `3.2.dsk` |
| `Macintosh Plus.mac`, `SE`, `SE FDHD`, `Classic` | `6.0.8.hfs` |
| `PowerBook 100.mac` | `7.1.hfs` |
| `Macintosh II, System 6.mac` | `6.0.8-color.hfs`: `6.0.8.hfs` with 32-Bit QuickDraw, see [VIDEO.md](VIDEO.md) |
| `Macintosh II.mac`, `II FDHD`, `IIx`, `IIcx`, `SE30`, `LC` | `7.1.hfs` |

**They share their disks,** as they never change. A template says `disks/7.1.hfs`, like any machine. If it doesn't have
that file, maxivmac takes `templates/disks/7.1.hfs`. "Make it mine" and "Keep this Mac" copy it into the new machine. Only
templates look there.

To add one: a folder in `dist/templates`, with `machine.json` and `state.json`. A new disk goes in `extras/disks`, and its
name in `CMakeLists.txt` and `.gitattributes`.

### Bundled Assets

- The ROM files, in `data/roms/`
- 5 startup disks, shared by the templates
- 1 tool disk with INIT installer (in `data/system/`)
- 1 `shared/` directory with default content
- Debugger `.def` files (moved from current `assets/`)

Everything is bundled in the distribution archive.  Download → unzip
→ launch → click a card → running Mac.  No setup steps.

---

## Boot Flow

```
Launch (no args) → scan the machines and the templates
                  → validate ROM + disks for each
                  → Launcher shows them on shelves
                  → user clicks Start: a new process, with this .mac
                  → build MachineConfig from Model
                  → apply .mac overrides (ram, screen)
                  → attach disks, shared drives, serial
                  → create Rig → boot

Launch foo.mac                     → load .mac file, bypass Launcher, boot directly
Launch --model=Plus --disk=foo.hfs → bypass Launcher, boot directly
Launch --speed=1x foo.mac          → the command line wins over the .mac file
Launch --model=Plus foo.mac        → error: --model and .mac file cannot be used together
Launch foo.hfs (no --model)        → error with clear message
```

---

## Relationship to Existing Code

`MachineConfigForModel()` in `machine_config.cpp` is the current
implementation of Model data.  A2 restructures this into declarative
`constexpr` Model definitions while preserving the same hardware
configuration output.  The existing `MachineConfig` struct remains
the runtime representation consumed by the Rig — Models populate it,
Macintosh overrides modify it.
