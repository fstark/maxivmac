# Shared Drive

Mount one or more host directories as read-write HFS volumes on the
emulated Mac's desktop — no disk image required.

## Setup

1. Install the SharedDrive INIT in the emulated Mac's System Folder.
2. Mount at least one host directory (see [Mounting](#mounting) below).
3. Boot the emulated Mac.  Each mounted directory appears as a
   separate HFS volume on the desktop.

No directory is mounted automatically — every shared drive must be
explicitly requested.

## [NEW] Multiple shared drives

Any number of host directories (up to the slot limit) can be mounted
simultaneously.  Each appears as a separate HFS volume on the Mac
desktop with its own volume name, drive number, and VCB.

### Mounting

- **Command-line flag.**  Directories are mounted at launch with
  `--shared`:
  ```
  maxivmac --shared ./shared --shared /tmp --shared ~/Pictures
  ```
  Each `--shared` flag mounts the given host path as a new shared
  volume.
- **Debugger command.**  While the emulator is running, the debugger
  can mount or unmount directories on the fly:
  ```
  drive mount /tmp
  drive mount ~/Documents
  drive list
  drive unmount 1
  ```
- **[NEW] Drag-and-drop.**  Dragging a host folder onto the emulator
  window mounts it as a new shared drive.  The volume appears on the
  Mac desktop after a brief delay (disk-inserted event).

### Volume naming

Each mounted drive gets a unique volume name derived from the host
directory's basename — e.g. mounting `/tmp` produces a volume named
**"tmp"**, mounting `~/Pictures` produces **"Pictures"**.  If two
directories share the same basename, a numeric suffix is appended
(**"tmp"**, **"tmp-2"**, etc.).

### Identification

Every mounted drive is assigned a small integer **slot number**
(0, 1, 2, …).  The slot is used consistently:

- In **log messages**: `[drive:0]`, `[drive:1]`, …
- In **debugger output**: listed by `drive list` with slot, host
  path, volume name, and open-fork count.
- In the **register-block protocol** between the guest INIT and the
  emulator, so the guest can address operations to the correct
  volume.

### Unmounting

- **Guest-initiated.**  Dragging a shared volume to the Trash (or
  calling `_UnmountVol` / `_Eject`) unmounts that single drive and
  releases its resources.  Other shared drives remain mounted.
- **Debugger command.**  `drive unmount <slot>` forces an unmount
  from the host side.  The Mac's volume is gone at once; the System 7
  Finder can take a few minutes of its time to remove the icon.
- **Resource cleanup.**  When a drive is unmounted, all open forks
  are closed and the catalog is freed.  The slot can be used again
  once the Mac has let go of the volume.
- **Restarting the Mac** brings back all its drives, also those that
  were dragged to the Trash, but not those the host unmounted.

### Limits

- A maximum of **8** shared drives can be mounted at once.
- Each drive has an independent catalog and CNID counter; CNIDs are
  not shared across drives.

## What it does

- **Browse:** open the volume in Finder, navigate folders, view files
  with correct names, sizes, and dates.
- **Open:** double-click a file — it opens in the appropriate Mac
  application.  The data is served from the real host file.
- **Copy:** drag files between shared volumes and disk images.
- **Edit:** save files, create new files and folders, rename, move,
  and delete — all changes are reflected on the host filesystem.
- **Resource forks:** stored in AppleDouble `._` sidecar files on
  the host, fully readable and writable from the guest.
- **TEXT encoding:** UTF-8 files on the host are transparently
  converted to/from MacRoman for the guest.

## Supported systems

Tested on 25 December 2026 with `macsrc/tests/drive.py`, which opens, saves, copies,
renames, moves and deletes files, makes aliases, ejects the drive, restarts the Mac,
and changes files and drives on the host:

| System | Mac Plus | Mac II |
|--------|----------|--------|
| 6.0.8 | works | works |
| 7.0.1 | works | works |
| 7.1 | works | works |
| 7.5.3 | works | works |

- **System 7 needs an INIT that handles `PBHOpenDF` and `PBMakeFSSpec`.**  With an
  older one, files can't be copied from the drive (error -35) and aliases can't be
  made.  On 7.5.3, SimpleText can't open files either.
- **Unmounting from the host and refreshing open windows need the INIT of the end of
  December 2026.**  With an older one, the volume stays on the desktop, and new files
  show up when the window is opened again.  The window also says "zero K in disk".
- System 7.5.3 on a Plus shows two alerts at start-up, from Foreign File Access and
  QuickTime.  They have nothing to do with the shared drive.
- MultiFinder: supported.  The INIT patches OS traps globally.

## What it looks like

```
┌─────────────────────────────────────────────┐
│ Finder                                      │
│                                             │
│  ┌───────┐  ┌───────┐  ┌──────────┐        │
│  │ HD 20 │  │shared │  │ Pictures │        │
│  └───────┘  └───────┘  └──────────┘        │
│             ┌───────┐                       │
│             │  tmp  │  ┌───────┐            │
│             └───────┘  │ Trash │            │
│                        └───────┘            │
└─────────────────────────────────────────────┘
```

### [NEW] Debugger drive listing

```
> drive list
 Slot  Volume      Host path            Forks
 0     shared      ./shared             2
 1     tmp         /tmp                 0
 2     Pictures    /Users/fred/Pictures 1
```

## File metadata

- **Type/creator codes** are derived from the file extension via a
  configurable mapping table (`assets/typemap.def`).  Guest-side
  changes to Finder info (type, creator, flags) are persisted in
  AppleDouble sidecar files.  The default mappings include:

  | Extension | Type | Creator |
  |-----------|------|---------|
  | `.txt`, `.text`, `.md`, `.csv` | `TEXT` | `ttxt` |
  | `.c`, `.h`, `.p`, `.r`, `.cpp`, `.hpp`, `.s`, `.asm` | `TEXT` | `KAHL` |
  | `.htm`, `.html` | `TEXT` | `MOSS` |
  | `.jpg`, `.jpeg` | `JPEG` | `ogle` |
  | `.gif` | `GIFf` | `ogle` |
  | `.png` | `PNGf` | `ogle` |
  | `.bmp` | `BMPf` | `ogle` |
  | `.tiff` | `TIFF` | `8BIN` |
  | `.bin` | `BINA` | `hDmp` |

- **Dates** are mapped from the host file's modification time to the
  Mac epoch (seconds since 1904-01-01).
- **Resource forks** are stored in AppleDouble `._` sidecar files
  (see [AppleDouble format](#appledouble-format) below).
- **Directory Finder info** (DInfo + DXInfo, 32 bytes) is also
  persisted in sidecar files.

## Supported operations

### Read operations

| Operation | Flat trap | HFS selector |
|-----------|-----------|-------------|
| Open data fork | `_Open` | — |
| Open resource fork | `_OpenRF` | — |
| Read | `_Read` | — |
| GetFileInfo | `_GetFileInfo` | — |
| GetCatInfo | — | `PBGetCatInfo` (indexed + by-name) |
| GetVolInfo | `_GetVolInfo` | `PBHGetVInfo` |
| GetFPos / SetFPos | `_GetFPos` / `_SetFPos` | — |
| GetEOF | `_GetEOF` | — |
| GetFCBInfo | — | `PBGetFCBInfo` |
| GetVolParms | — | `PBGetVolParms` |
| GetVol | `_GetVol` | — |
| OpenWD / CloseWD / GetWDInfo | — | `PBOpenWD` / `PBCloseWD` / `PBGetWDInfo` |

### Write operations

| Operation | Flat trap | HFS selector |
|-----------|-----------|-------------|
| Write (data + resource) | `_Write` | — |
| Create file | `_Create` | — |
| Delete file / empty dir | `_Delete` | — |
| Rename | `_Rename` | — |
| SetFileInfo | `_SetFileInfo` | — |
| SetCatInfo | — | `PBSetCatInfo` |
| SetEOF | `_SetEOF` | — |
| SetVol | `_SetVol` | — |
| SetVInfo | — | `PBSetVInfo` |
| DirCreate | — | `PBDirCreate` |
| CatMove | — | `PBCatMove` |
| Allocate | `_Allocate` | — |
| FlushVol / FlushFile | `_FlushVol` / `_FlushFile` | — |
| Close | `_Close` | — |
| UnmountVol / Eject | `_UnmountVol` / `_Eject` | — |

## Limitations

- **Names over 31 characters** are cut and get a tag, as in
  `Minutes of the plannin#EE59.txt`. The host file keeps its name.
- **Emoji and other characters the Mac doesn't have** show as `?` in text files. If
  you save the file from the Mac, they are saved as `?`. Files whose *name* has
  such characters are not shown.
- **Files over 2 GB** are not shown.
- **The size of the drive** is at most 2 GB for the Mac: up to 1000 MB available, if
  the host has them, and the rest in use.  Only the first 5000 files are counted.
- **Files the host protects** can be opened, but not changed.
- **Host changes appear after about 2 seconds of the Mac's time.**  The Finder then
  updates its open windows when it next looks, which can take a minute.  Only
  new, missing and renamed files count: a file that just got longer shows its
  old size until the window is opened again.
- **No persistent file IDs.**  CNIDs are ephemeral — assigned by a
  monotonic counter starting at 16, re-assigned on each mount.
  Aliases pointing into the volume resolve by name only.
- **Directory delete** requires the directory to be empty.
- **The File System Manager of later System 7 versions** is not used;
  see "Background" in [SHAREDRIVE_DESIGN.md](SHAREDRIVE_DESIGN.md).
- **[NEW] Maximum 8 drives.**  At most 8 shared drives can be
  mounted simultaneously.

## AppleDouble format

Resource forks and non-default Finder info are persisted in
`._<filename>` sidecar files following the AppleDouble v2 format:

```
Header (26 bytes):
  magic:      0x00051607  (big-endian)
  version:    0x00020000  (AppleDouble v2)
  filler:     16 × 0x00
  numEntries: entry count (1 or 2)

Entry descriptor (12 bytes each):
  entryID:    2 = resource fork, 9 = Finder info
  offset:     byte offset in file
  length:     entry byte length

Data:
  [Finder info: 32 bytes if present]
  [Resource fork: variable length if present]
```

If a file's Finder info matches the extension-based default and has
no resource fork, the sidecar is omitted (or removed).

## Architecture

```
┌──────────────────────────────────────────────────┐
│  Guest Mac (68k)                                 │
│                                                  │
│  SharedDrive INIT  (init.c, THINK C)             │
│    patches 23 flat File Manager traps            │
│    patches 11 HFSDispatch selectors              │
│    adds VCB + drive queue entry via _AddDrive    │
│    posts diskInsertEvent                         │
│    intercepts File Manager calls for vRefNum     │
│    dispatches to host via register block I/O     │
└──────────────┬───────────────────────────────────┘
               │  memory-mapped register block
               │  at extnBlockBase + $20
               ▼
┌──────────────────────────────────────────────────┐
│  Emulator (C++)                                  │
│                                                  │
│  extn_extfs.cpp  — command dispatcher            │
│                                                  │
│  host_volume.cpp — in-memory catalog + fork I/O  │
│    recursive host directory scan                 │
│    CNID allocation, working directory table      │
│    data fork I/O via stdio                       │
│    TEXT: transparent UTF-8 ↔ MacRoman conversion │
│                                                  │
│  appledouble.cpp — sidecar file management       │
│    resource fork read/write                      │
│    Finder info (files + directories) persistence │
│    type/creator mapping from typemap.def         │
└──────────────────────────────────────────────────┘
```

### Guest-side design

The INIT patches **23 flat File Manager traps** (`_Open`, `_Close`,
`_Read`, `_Write`, `_Create`, `_Delete`, `_OpenRF`, `_Rename`,
`_GetFileInfo`, `_SetFileInfo`, `_GetVolInfo`, `_Allocate`,
`_GetEOF`, `_SetEOF`, `_FlushVol`, `_GetVol`, `_SetVol`,
`_UnmountVol`, `_Eject`, `_GetFPos`, `_SetFPos`, `_FlushFile`) and
**11 `_HFSDispatch` selectors** (`OpenWD`, `CloseWD`, `CatMove`,
`DirCreate`, `GetWDInfo`, `GetFCBInfo`, `GetCatInfo`, `SetCatInfo`,
`SetVInfo`, `GetVolParms`).

Each trap handler follows the pattern: **extract PB fields → one
register-block RPC → fill PB fields**.  The host resolves all
directory lookups (vRefNum, dirID, name) so the guest never walks the
catalog.

**Constants:**

| Name | Value | Purpose |
|------|-------|---------|
| `kOurVRefNum` | −32000 | Volume reference number |
| `kOurDriveNum` | 40 | Drive queue number, far from those that SCSI drivers take (7 and up) |
| `kOurDrvrRefNum` | −64 | Driver reference number. The driver is empty: it is there for code that follows the number to its name |
| `kRootDirID` | 2 | HFS root directory ID |
| `kAllocBlkSize` | 32 KB | Virtual allocation block size |
| `kTotalAllocBlks` | 32000 | size of the drive until the host gives the real one |

**FCB usage:** the INIT repurposes the standard 94-byte FCB entry.
`fcbHostHandle` (offset 34, normally `fcbBTCBPtr`) stores the opaque
host file handle returned by the emulator.

### Host-side command table

The command codes are in `macsrc/init/defs.h`, and `ExtnExtFSDispatch` in
`src/core/extn_extfs.cpp` handles them:

- **`$200`-`$21A`:** version, forks (open, read, write, close, set EOF), logging,
  and the volume's size and name.
- **`$219`, `$21C`, `$21D`:** the INIT polls for drives to mount, drives to remove,
  and drives with new or missing files.  For the last, it gives the volume another
  modification date, which makes the Finder read its open windows again.
- **`$220`, `$221`:** commands from the host for the guest (`guest launch`).
- **`$21E`:** size, file counts and creation date of a drive, for its VCB.
- **`$23x`, `$24x`:** File Manager calls passed on with their parameter block.

### Host-side catalog

`HostVolume` maintains an in-memory catalog built by recursively
scanning the host `shared/` directory at mount time.

Each entry stores:

- **CNID** — monotonic counter starting at 16 (2 = root).
- **parentDirID** — parent's CNID.
- **hostPath** — absolute path on the host filesystem.
- **macName** — Mac OS Roman name, ≤ 31 bytes.
- **type / creator / finderFlags** — from extension mapping or sidecar.
- **dataForkSize / rsrcForkSize** — byte counts.
- **crDate / modDate** — Mac epoch timestamps.
- **isText** — true when type == `TEXT` (enables encoding conversion).
- **dirFinderInfo** — 32 bytes (DInfo + DXInfo) for directories.

Lookups are linear scans over a flat vector (adequate for typical
shared folder sizes).  After every mutating operation the catalog is
validated for consistency.

### Fork I/O

**Data forks** are backed by `FILE*` handles on the host.  Reads and
writes support absolute, relative, and from-EOF positioning modes.

**Resource forks** are stored in AppleDouble sidecar files.  Opening a
resource fork returns a handle with no backing `FILE*`; reads and
writes go through `appledouble::ReadResourceFork()` /
`appledouble::WriteResourceFork()`.

**TEXT files** (type == `TEXT`): data fork bytes are stored as UTF-8 on
the host but presented as MacRoman to the guest.  Encoding conversion
is transparent in both directions.

### Working directories

The host maintains a WD table (`wdRef → dirID`).  The guest encodes
WD refnums as `-(wdRef + 32000)` (e.g. wdRef 1 → −32001).  A
permanent root WD and a default WD (updated by `_SetVol`) are created
at init time.

### Error mapping

The host sets `regResult` to the positive magnitude of the Mac OS
error code.  The guest negates: `err = -(short)regResult`.  Standard
errors include fnfErr (−43), dupFNErr (−48), paramErr (−50),
fBsyErr (−47), dirNFErr (−120), ioErr (−36).
