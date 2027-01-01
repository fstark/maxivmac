# Building maxivmac

## Source Layout

```
src/core/        — Core emulation (machine config, main loop, extensions)
src/cpu/         — 68000/68020/68030 CPU emulator and instruction decode tables
src/devices/     — Hardware device emulation (VIA, SCC, IWM, SCSI, ADB, etc.)
src/debugger/    — Interactive debugger, scripting, breakpoints
src/guest/       — Guest memory introspection (dialog detection, etc.)
src/storage/     — Host file system, AppleDouble, drive manager
src/launcher/    — Launcher data: machine pictures, snapshots
src/classic/     — Classic Mac OS types, codes and dates
src/lang/        — Type registry and global registry
src/platform/    — Platform backend (ImGui + SDL3 for windowing/audio)
  common/        — Shared platform code: event queue, keyboard map, disk I/O
src/config/      — Build configuration headers and Mac file format
src/util/        — Utilities (MacRoman encoding, etc.)
```

## Quick Start (macOS)

The convenience script builds everything in one step:

```bash
./build-macos.sh
```

This is equivalent to:

```bash
cmake --preset macos
cmake --build --preset macos
```

The binary is at `bld/macos/maxivmac`. To clean, remove the `bld/` directory.

## Running

Without a machine, the launcher opens.  To start one directly, give a model (its ROM is
found automatically) and a disk image, or a `.mac` file:

```bash
# Mac II
./bld/macos/maxivmac --model=MacII disk.hfs

# Mac Plus
./bld/macos/maxivmac --model=MacPlus disk.img
```

ROM auto-detection searches `./`, `--romdir`, `<datadir>/roms/` and `roms/` for `<MODEL>.ROM`.

maxivmac finds its `data/` directory (ROMs, `.mac` machines, debugger
definitions) next to the executable, in `Contents/Resources/data` of a
macOS app bundle, in `<prefix>/share/maxivmac/data`, two levels up from
the binary (`bld/<preset>/maxivmac` in a checkout) or in `./data`.  Use
`--datadir=DIR` to choose another.

### Versions

The version comes from git tags only: `git describe --tags --match "v*"`
at build time.  Tag a commit `v0.1.0-alpha.1` to make it that release;
later commits show as `v0.1.0-alpha.1-3-gabc1234`, and builds before the
first tag as `dev-abc1234`.  `maxivmac --version` prints it, the launcher
and overlay show it, and `build-init.sh` stamps it into the INIT.
`-DMAXIVMAC_VERSION=...` overrides it (package builds without `.git`).
The app's Info.plist shows the leading numbers (`0.1.0`), with the full
string as the build number.

### Installing

`cmake --install <build-dir> --prefix <dir>` produces `maxivmac.app` on
macOS (with `data/` in `Contents/Resources`), or `bin/maxivmac` and
`share/maxivmac/data` elsewhere.  It installs the templates
in `dist/templates`, each with its System disk.

An installed maxivmac never writes to the disks it ships.  What the Mac
writes to a template is forgotten when it is closed.  To keep it, make
the template yours: that copies it, with its disk, to
`~/Library/Application Support/maxivmac/macs/` (macOS),
`$XDG_DATA_HOME/maxivmac/macs` or `~/.local/share/maxivmac/macs`
(Linux).  Disks elsewhere are used in place.

What the Mac writes is kept in a file of its own, in the `cow` folder of
the user data folder, and goes to the disk image when the disk is ejected
or the emulator ends.  After a crash, the image is brought up to date the
next time it is mounted.  With `--discard-disks`, the images are never
written.  See
[COW.md](features/COW.md).

Mounted disk images are locked while the emulator runs, so another
emulator or a tool such as hfsutils can't modify them at the same time.

### Command-Line Options

| Flag | Description |
|------|-------------|
| `--model=MODEL` | Mac model: `MacPlus`, `MacSE`, `MacII`, `MacIIFDHD`, `MacIIx`, `MacIIcx`, `MacSE30`, `Classic`, `PB100`, `SEFDHD`, `Mac128K`, `Mac512K`, `Mac512Ke`, `MacLC`.  Without it, or a `.mac` file, the launcher opens (an error with `--headless`) |
| `--rom=PATH` | Path to ROM file (auto-detected from model if omitted) |
| `--romdir=DIR` | Directory to search for ROM files |
| `--ram=SIZE` | RAM size: `512K`, `1M`, `2M`, `2.5M`, `4M`, `8M` (default: model-specific) |
| `--drives=N` | Disk drives that take anything, from 1 to 32 (default: 6), for a Mac described by options. A golden file doesn't record it: give it to `--verify` too |
| `--screen=WxHxD` | Screen geometry: `512x342x1`, `640x480x8`, etc. (D = log₂ bpp) |
| `--video-memory=SIZE` | Video memory, which decides how many colors fit: `512K`, `1M`, `2M` or `4M` (default) for a Mac II, `256K` (default) or `512K` for an LC |
| `--speed=Nx` | CPU speed, compared with a real Mac: any whole number from `1x` to `32x`, or `max` (default: `16x`). The old numbers, `0` to `5` for 1x to 32x, still work with a warning |
| `--scale=N` | Window scale factor (default: 2) |
| `--fullscreen` | Start in fullscreen mode |
| `--headless` | Run without GUI (for testing/automation) |
| `--unthrottled` | With `--headless`: don't wait for real time. Implies `--speed=1x`, so the Mac gets the right CPU time per tick, only sooner |
| `--silent` | Disable audio output |
| `--discard-disks` | Never write to the disk images: what the Mac writes to its disks is lost when it is closed. Several emulators can then use one image. See [COW.md](features/COW.md#2-flush-or-discard) |
| `--scsi0=PATH` to `--scsi6=PATH` | A SCSI hard disk at this ID, from an image with partitions or a blank one. MacPlus, MacSE, SEFDHD, Classic, PB100, MacII, MacIIFDHD, MacIIx, MacIIcx, MacSE30 and MacLC. See [SCSI.md](features/SCSI.md) |
| `--scsi4=daynaport` | An Ethernet card at this ID, a DaynaPORT SCSI/Link. See [ETHERNET.md](features/ETHERNET.md#2-the-scsi-card) |
| `--scsi3=cd:PATH` | A CD-ROM drive at this ID, with a disc: an ISO image, only read. `--scsi3=cd:` is an empty drive. See [SCSI.md](features/SCSI.md#a-cd-rom) |
| `--disk-cost=LATENCYms,RATE` | Make each disk read or write take time, e.g. `5ms,250`: 5 ms, then 250 KB/s (default: none). `off` lets a script set it later |
| `--audio-out=PATH` | Write what the Mac plays to a WAV file, even with `--silent` |
| `--overlay-key=KEY` | Key that opens the overlay: `ctrl` (default), `right-ctrl`, `right-option`, `right-command` |
| `--shared=PATH` | Mount host directory as shared drive (repeatable) |
| `--serial-a=MODE` | Modem port backend: `loopback`, `file:tx=PATH[,rx=PATH]`, `pty`, `slip` |
| `--serial-b=MODE` | Printer port backend (same modes as `--serial-a`) |
| `--ethernet` | Network for the maxivmac Ethernet extension: see [ETHERNET.md](../macsrc/ethernet/ETHERNET.md) |
| `--net-redir=SPEC` | Port forward: `tcp:[hostaddr:]hostport:guestip:guestport`, or `udp:…`. Only this computer can use it, unless `hostaddr` is given: `0.0.0.0` opens it to the whole network. `--slip-redir` is its old name |
| `--debugger` | Start with debugger prompt (paused at first instruction) |
| `--dbg-script=FILE` | Execute `.dbg` script at debugger startup (repeatable) |
| `--time-limit=SECONDS` | Exit with status 124 after this much real time, even if the emulator is stuck |
| `--debugserver[=PATH]` | Start debug server on Unix socket |
| `--trace-traps` | Enable A-line trap tracing to stderr |
| `--diag=LIST` | Enable diagnostic traces (comma-separated: `extfs`, `guest`, `sd`, …) |
| `--record=PATH` | Record golden file for non-regression testing |
| `--verify=PATH` | Verify against golden file (exit 0=pass, 1=fail) |
| `--trace=PATH` | Write CPU+IO text trace to file |
| `--trace-cpu=PATH` | Write CPU-only text trace to file |
| `--snapshot-interval=N` | With `--record`/`--verify`: instructions between snapshots |
| `--max-instructions=N` | With `--record`/`--verify`: instructions to run (no effect otherwise) |
| `--title=TEXT` | Window title |
| `--datadir=DIR` | maxivmac `data/` directory (default: next to the executable, in the app bundle, or `./data`) |
| `--dbglog=PATH` | Write the emulator's internal debug log to PATH (default: none) |
| `-h`, `--help` | Show help |
| positional args | Disk image paths |

## Requirements

- **CMake** ≥ 3.20
- **Ninja** (recommended) or Make
- **SDL3** development libraries
- **OpenGL** (provided by the OS on macOS/Windows; Mesa on Linux)
- **macOS:** Xcode command-line tools (provides Clang)
- **Linux:** X11 development libraries (optional, for X11 support via SDL)
- **Windows:** MinGW or MSVC

Optional:
- **libslirp** — connects the Mac to the internet: `--ethernet`, `--scsi4=daynaport`, `--serial-a=slip` (auto-detected at configure time)

## Build Presets

| Preset | Platform | Type | Notes |
|--------|----------|------|-------|
| `macos` | macOS | Release | Default macOS build |
| `macos-coverage` | macOS | Debug | Clang source-based code coverage |
| `macos-asan` | macOS | Debug | AddressSanitizer + UndefinedBehaviorSanitizer |
| `linux` | Linux | Release | Default Linux build |
| `windows` | Windows | Release | MinGW/MSYS2 |

```bash
cmake --preset <preset>
cmake --build --preset <preset>
```

## Manual Configuration

```bash
cmake -B bld -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build bld
```

## CMake Options

| Option | Default | Description |
|--------|---------|-------------|
| `MINIVMAC_ABNORMAL_REPORTS` | `0` | Enable abnormal-condition reports |
| `MAXIVMAC_COVERAGE` | `OFF` | Clang source-based coverage instrumentation (use `macos-coverage` preset) |
| `MAXIVMAC_SANITIZE` | `OFF` | AddressSanitizer + UBSan (use `macos-asan` preset) |

## Building the INIT (macOS guest code)

`build-init.sh` compiles the classic Mac INIT that runs inside the emulated guest OS. It stamps the current git version into `macsrc/init/version.h`, then launches the emulator to drive THINK C 5.0 via a `.dbg` automation script.

**Prerequisites:**
- A working emulator build at `bld/macos/maxivmac`
- `macsrc/build.mac` — a `.mac` bundle containing the THINK C 5.0 environment and the INIT project

```bash
./build-init.sh
```
