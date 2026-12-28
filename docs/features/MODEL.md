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

Each of the 11 `MacModel` enum values has exactly one Model
definition.  A Model describes:

- Identity: enum id, internal name (e.g. "Macintosh Plus"), CLI
  slug (e.g. `Plus`).
- CPU: 68000 vs 68020, FPU, MMU.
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

Macintosh definitions live as `.mac` files in the `data/macs/`
directory, in JSON.

The Launcher scans `data/macs/`, parses each `.mac` file, validates
that the referenced ROM and disk(s) exist, and presents every
Macintosh as a card.  Valid Macintoshes are clickable.  Invalid ones
(missing ROM, missing disk) are greyed out with a reason shown so
the user understands why they can't boot.

---

## `.mac` File Format

A `.mac` file is JSON. Only `model` is required:

```json
{
  "format": 1,
  "name": "Mac II · System 7",
  "description": "Color Macintosh with networking.",
  "model": "II",
  "memory": "8M",
  "screen": { "width": 640, "height": 480, "colors": 256 },
  "drives": [
    { "image": "@disks/macii-7.hfs" },
    { "image": "/Users/me/Disks/Games.hfs" }
  ],
  "sharedFolders": ["@shared/shared"],
  "modemPort": "slip"
}
```

| Field | Description |
|---|---|
| `format` | Version of the format, `1`. A file with another number is refused |
| `name` | Label of the Launcher card. Default: the name of the file, without `.mac` |
| `description` | Longer text, for the user |
| `notes` | Never used by maxivmac. JSON has no comments, so they go here |
| `active` | `false` hides the Macintosh from the Launcher. Default: `true` |
| `page` | Launcher page that groups cards. Default: `main` |
| `model` | Identifier of a `MacModel` (`Plus`, `II`, `SE`, etc.) |
| `memory` | Such as `"4M"`. Whole megabytes only, so a 2.5 MB Plus is not possible yet. Default: from the Model |
| `screen` | `width`, `height` and `colors`, all three: 2, 4, 16, 256, 32768 or 16777216 colors. Default: from the Model. A Mac II can't have more colors than its video card. From the 128K to the Classic, the width must be a multiple of 16 |
| `drives` | The disks, each with its `image`. The first is the startup disk. Without any, the Mac asks for a disk |
| `sharedFolders` | Folders of the host, mounted as shared drives |
| `modemPort` | What is on the modem port, as with `--serial-a` (e.g. `slip`) |
| `speed` | `"1x"` to `"32x"`, or `"max"`. Default: `"16x"` |
| `overlayKey` | Key that opens the overlay: `ctrl` (default), `right-ctrl`, `right-option` or `right-command`. See [UI.md](UI.md#overlay-key) |
| `case` | Look of the machine in the Launcher only. See [machine_icons](../machine_icons/README.md) |

**Paths** that start with `@` are in the `data/` folder. Others are used as they are, so a relative one starts from
the current directory. On Windows, write them with `/`, or double each `\`.

**Unknown fields** are ignored, with a warning. A wrong value is an error that names the field, such as
`screen.colors`. `keepChanges` in a drive is reserved: `false` is refused until it works, as ignoring it
would write to the image.

**Not there yet:** SCSI devices, the other network adapters, and forwarded ports. They are only on the command line.

The code is `src/config/mac_file.cpp`, with [JSON for Modern C++](https://github.com/nlohmann/json) in
`libs/nlohmann/`.

---------------|----------|------------|-------------|
| `name`        | yes      | no  | Informal user-facing label for the Launcher card. |
| `description` | no       | no  | Longer descriptive text.  May or may not be displayed. |
| `active`      | no       | no  | Launcher visibility flag (`true`/`false`, `yes`/`no`, `on`/`off`, `1`/`0`).  Default: `true`.  If `false`, the Macintosh is hidden from Launcher pages. |
| `page`        | no       | no  | Launcher page name used to group cards into a sober tab-like switcher.  Default: `main`. |
| `model`       | yes      | no  | Model identifier matching a `MacModel` enum name (`Plus`, `II`, `SE`, etc.). |
| `disk`        | no       | yes | Disk image path.  Prefix with `@` to resolve relative to `data/` (e.g. `@disks/plus-608.hfs`).  Absolute paths (`/…`) are used as-is; bare names are relative to cwd.  First occurrence is the boot disk.  Zero disks is valid — the Mac boots to the "insert disk" screen. |
| `shared`      | no       | yes | Shared drive directory.  Prefix with `@` to resolve relative to `data/` (e.g. `@shared/shared`).  Absolute paths (`/…`) are used as-is; bare names are relative to cwd. |
| `serial-a`    | no       | no  | Serial port A configuration (e.g. `slip`). |
| `ram`          | no       | no  | RAM size override (e.g. `4M`).  Whole megabytes only, so a 2.5 MB Plus is not possible yet.  Replaces the Model default. |
| `screen`       | no       | no  | Screen geometry override (e.g. `640x480x8`).  Replaces the Model default.  Depth is respected for Mac II (clamped to the video card's maximum CLUT depth).  From the 128K to the Classic, the width must be a multiple of 16. |
| `speed`       | no       | no  | `1x` to `32x`, or `max`.  Default: `16x`. |
| `overlay-key` | no       | no  | Key that opens the overlay: `ctrl` (default), `right-ctrl`, `right-option` or `right-command`.  See [UI.md](UI.md#overlay-key). |

Unrecognized keys cause a parse error (fail fast).

---

## Data Directory Layout

All runtime data lives under `data/`, a sibling directory of the
binary.  The binary resolves its own path at startup and looks for
`data/` next to it.

```
maxivmac              (binary)
data/
├── roms/             ROM files (MacPlus.ROM, MacII.ROM, ...)
├── disks/            Boot disk images (plus-608.hfs, macii-7.hfs)
├── macs/             Macintosh definitions (.mac files)
├── shared/           Default shared drive content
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
3. ROM missing → Macintoshes using that Model are greyed out
   ("ROM missing").
4. ROM wrong checksum → Macintoshes using that Model are greyed out
   ("ROM checksum mismatch").

### Disk Validation

Each `.mac` file may reference disk filenames.  The app checks that
each referenced file exists in `data/disks/`.  Any missing disk →
that Macintosh is greyed out in the Launcher with a reason shown.
A `.mac` file with zero disks is valid — the Mac boots to the
"insert disk" screen and the user can drag-and-drop a disk image.

---

## v1.0 Scope

### Models

All 12 `MacModel` values have Model definitions:
Twig43, Twiggy, Mac128K, Mac512Ke, Kanji, Plus, SE, SEFDHD,
Classic, PB100, II, IIFDHD.

The II FDHD is the II after Apple's SuperDrive upgrade. Only its ROM differs
here: `MacIIFDHD.ROM` (`97221136`), where the II has `MacII.ROM` (`9779D2C4`).

The IIx was removed: its ROM file was a copy of `MacII.ROM` (now `MacIIFDHD.ROM`) and it
ran on the 68020 core, so it was a Mac II under another name. A real
IIx needs 68030 emulation.

### Bundled Macintoshes

Two `.mac` files ship with the binary:

| File | Name | Model | Disk | Notes |
|------|------|-------|------|-------|
| `plus-608.mac` | Mac Plus · System 6 | Plus | `@disks/6.0.8.hfs` | Classic compact Mac |
| `macii-71.mac` | Mac II · System 7 | II | `@disks/7.1.hfs` | Color |

### Bundled Assets

- 2 ROM files: `MacPlus.ROM`, `MacII.ROM`
- 2 boot disk images with INIT pre-installed
- 1 tool disk with INIT installer (in `data/system/`)
- 1 `shared/` directory with default content
- Debugger `.def` files (moved from current `assets/`)

Everything is bundled in the distribution archive.  Download → unzip
→ launch → click a card → running Mac.  No setup steps.

---

## Boot Flow

```
Launch (no args) → scan data/macs/*.mac
                  → validate ROM + disks for each
                  → Launcher shows Macintoshes as cards
                  → user clicks card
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
