# maxivmac

> Just works. Finally hackable.

---

## What is maxivmac?

maxivmac is a 68K Macintosh emulator built on the foundation of
[Mini vMac](https://www.gryphel.com/c/minivmac/) (by Paul C. Pratt).
A single binary covering the full classic Mac lineup — from
the original 128K through the Mac II family — with a graphical launcher,
transparent text and image clipboard sync, shared-drive file exchange, SLIP networking,
and an integrated 68K debugger.

It builds with standard CMake and C++. Just clone the repo, run one command,
and you can be reading — or changing — the code within minutes. Full
build time is less than 10 seconds on modern hardware.

**Supported platforms:** macOS (Apple silicon) · Windows (x86_64 + arm64) · Linux

---

## Who is maxivmac for?

Do you want to relive the 80s? Just boot fullscreen and do a full Ultima III run under system 6. Toggle the CRT effect for an authentic Trinitron glow. Drag a folder onto the window and
it mounts on the desktop — getting files onto the Mac never gets in your way.

Or maybe you have maxivmac in a window next to your modern setup. Copy on the host, paste
in the guest, text is converted, images to, with sensible defautls. Fourteen Mac models wait in the launcher so you can understand how different the Plus and SE were.

If like me, you're still writing software for Mac OS 6 or 7, this is designed for you. Your modern workflow can now apply to vintage macs. Edit in VSCode, share the folder, your code appears on the Mac ready to build — encoding handled. You can git add the AppleDouble files, everything, just work. You can script the emulator for automated builds or watch decoded trap calls stream by as the program runs, set breakpoints, and catch that nasty Ptr leak. And if you are into that kind of thing, an AI assistant can help you debug — it knows the Toolbox surprisingly well.

Or emulators fascinates you and you want to add a device, fix a bug, or extend the platform? The C++ codebase is written to be read and changed. It is not perfect, far from it, but it is now possible to improve collectively. Clone it, build in seconds, start hacking.

---

## Features

### Visual launcher

Your Macs are on a shelf: pick one and start it, or start several. Try a System from the templates, and make it yours if you like it. Each Mac is a folder that you can copy, move or send to a friend. You can also skip the launcher with command line flags.

---

### Transparent clipboard sync

Copy on the host, paste in the guest — and vice versa — with no manual
steps.  Supports both **text** (UTF-8 ↔ Mac OS Roman with automatic
line-ending translation) and **images** (PICT ↔ PNG with alpha compositing).

---

### Shared drive

Drag any host folder onto the emulator window and it instantly mounts as
a read-write HFS volume on the Mac desktop — no disk image required.  Mount
up to six drives simultaneously.  Unmount by dragging to the Trash. Add one by dragging a folder from the host onto the emulated mac.

```sh
maxivmac --shared ~/Documents --shared /tmp disk.img
```

---

### Dynamic Mac II video

The Mac II goes from black and white to millions of colors, chosen in its
Monitors control panel, on screens up to 1152×870.  With a Multiple Scan
monitor, it also changes size, and the host window follows: at once with
System 7.5, after a restart with System 7.1.

---

### Networking

Connect the emulated Mac to the host's internet with MacTCP: over a virtual
serial port with InterSLIP, or through [Ethernet](docs/features/ETHERNET.md).
MacTCP works from a Mac Plus with System 6.0.8 up.  Netscape 2.01 needs a
Mac II: it doesn't run on a 68000.

```sh
maxivmac --serial-a=slip --net-redir=tcp:8080:10.0.2.15:80 disk.img
```

---

### CRT post-process effect

Toggle a GLSL shader that adds scanline gaps, barrel (pincushion)
distortion, and a corner vignette — the closest a flat panel gets to a
vintage Trinitron.  Press **Ctrl** to open the overlay, then hit the CRT
button.

---

### Built-in 68K debugger

Set breakpoints on addresses or Toolbox trap numbers, step through 68K
instructions, inspect memory and registers, watch trap calls with decoded
arguments, and explore Low Memory globals — all from a `(dbg)` prompt or
via `.dbg` script files.

```sh
maxivmac --debugger --dbg-script=my_script.dbg disk.img
```

---

### Scriptable builds

maxivmac can be scripted end-to-end — boot a Mac, compile your project, grab the output,
shut down. No human in the loop. The same pipeline that builds the maxivmac INIT runs
unattended in CI.

```sh
maxivmac --dbg-script=build.dbg --verify=expected.golden disk.img
```

---

## Getting Started

There are no packages to download yet: build maxivmac from source.

```sh
git clone https://github.com/fstark/maxivmac.git
cd maxivmac
```

**macOS** (with the Xcode command-line tools)

```sh
brew install cmake ninja sdl3
./build-macos.sh
```

**Linux** (with CMake, Ninja and SDL3)

```sh
cmake --preset linux
cmake --build --preset linux
```

**Windows** (in an [MSYS2](https://www.msys2.org/) shell, with its compiler, CMake, Ninja and SDL3 packages)

```sh
cmake --preset windows
cmake --build --preset windows
```

The binary is `bld/<preset>/maxivmac`, for example `bld/macos/maxivmac`.
See [docs/BUILDING.md](docs/BUILDING.md) for dependencies and options.

---

## Quick Start

Launch the graphical launcher (no arguments):

```sh
maxivmac
```

Boot a specific machine directly:

```sh
# Mac Plus with System 6.0.8
maxivmac MacPlus+System6.mac

# Mac II from the command line
maxivmac --model=MacII --rom=MacII.ROM system7.img

# Share a host directory
maxivmac --shared ~/Desktop/shared MacPlus+System6.mac
```

Disks for more Systems, from 1.1 to 7.5.3, are in
[maxivmac-disks](https://github.com/fstark/maxivmac-disks), with the original floppies.

---

## CLI Reference

| Flag | Description |
|------|-------------|
| `--model=MODEL` | `MacPlus` `MacSE` `MacII` `Classic` `PB100` `Mac128K` `Mac512K` `Mac512Ke` `MacLC` `MacIIx` `MacSE30` …  Without it, or a `.mac` file, the launcher opens |
| `--rom=PATH` | ROM file (auto-detected from model name if omitted) |
| `--romdir=DIR` | Additional directory to search for ROMs |
| `--datadir=DIR` | maxivmac `data/` directory (default: found next to the executable) |
| `--pram=FILE` | Keep the settings of the Mac, its PRAM, in this file. One of your Macs has its own |
| `--ram=SIZE` | `1M` `2M` `2.5M` `4M` `8M` (default: model-specific) |
| `--drives=N` | Disk drives, from 1 to 32 (default: 6), for a System with many install floppies |
| `--screen=WxHxD` | e.g. `512x342x1`, `640x480x8`. From the 128K to the Classic, W must be a multiple of 16 |
| `--video-memory=SIZE` | How many colors fit: `512K` `1M` `2M` `4M` (default) for a Mac II, `256K` (default) `512K` for an LC |
| `--speed=Nx` | `1x` to `32x`, or `max` (default: `16x`) |
| `--fullscreen` | Start in fullscreen mode |
| `--overlay-key=KEY` | Key that opens the overlay: `ctrl` (default), `right-ctrl`, `right-option`, `right-command`.  Any but `ctrl` leaves the left Control key to the guest |
| `--shared=PATH` | Mount host directory as HFS volume (repeatable) |
| `--serial-a=MODE` | Modem port: `loopback` `slip` `pty` `file:tx=…` |
| `--net-redir=SPEC` | Port forward: `tcp:[hostaddr:]hostport:guestip:guestport`, or `udp:…`. Only this computer can use it, unless `hostaddr` is given: `0.0.0.0` opens it to the whole network. `--slip-redir` is its old name |
| `--debugger` | Start paused at first instruction with `(dbg)` prompt |
| `--dbg-script=FILE` | Load and execute a `.dbg` script at startup (repeatable) |
| `--record=PATH` | Record a golden file for non-regression testing |
| `--verify=PATH` | Verify against a golden file (exit 0 = pass) |
| `-h` / `--help` | Full option list |

---

## Keyboard Shortcuts

| Shortcut | Action |
|----------|--------|
| **Ctrl** (tap) | Open control overlay (sticky — click buttons freely) |
| **Ctrl** (hold) | Peek at overlay (dismisses on release) |
| **Ctrl+F** | Toggle fullscreen |
| **Ctrl+P** | Toggle scaling mode (Pixel Perfect ↔ Stretched) |
| **Ctrl+Z** | Zoom to largest integer scale that fits the screen |
| **Ctrl+D** | Show or hide the drives and the box of disks |
| **Ctrl+S** | Save screenshot to clipboard |
| **Escape** | Dismiss overlay |

---

## License & Credits

maxivmac is released under the **GNU General Public License v2** (inherited
from Mini vMac).

- **Mini vMac** — original emulator core by [Paul C. Pratt](https://www.gryphel.com/)
- **vMac** — the project Mini vMac grew from
- **UAE** — 68K CPU emulator lineage
- UI built with [Dear ImGui](https://github.com/ocornut/imgui) and
  [SDL3](https://libsdl.org/)

## Source Tree

```
src/
├── core/           Core emulation: machine configuration, main loop, guest extensions
├── cpu/            Motorola 68000/68020/68030 emulator and instruction tables
├── devices/        Hardware device emulation (VIA, SCC, IWM, SCSI, ADB, etc.)
├── debugger/       68K debugger, scripting, breakpoints
├── guest/          Reading the guest's memory, screen and dialogs
├── storage/        Host files, AppleDouble, drive manager
├── launcher/       Launcher data: machine pictures, snapshots
├── platform/       The application: SDL3 and Dear ImGui, or headless
│   └── common/     Shared platform code: event queue, keyboard map, disk I/O
├── classic/        Classic Mac OS types, codes and dates
├── config/         The .mac file format
├── lang/           Type and global registries, used by the debugger
└── util/           Utilities (MacRoman encoding, WAV writer, etc.)
```

## Contributing

Bug reports, ideas and pull requests are welcome.
[Open an issue](https://github.com/fstark/maxivmac/issues) to report a bug or discuss
a larger change before you start on it.

- [docs/BUILDING.md](docs/BUILDING.md) — how to build and run maxivmac
- [docs/STYLE.md](docs/STYLE.md) and [docs/NAMING.md](docs/NAMING.md) — how the code is written
- [docs/GLOSSARY.md](docs/GLOSSARY.md) — the project's terms

## Further Reference

- [docs/INSIGHTS.md](docs/INSIGHTS.md) — how the emulator is organised
- [docs/features/DEBUGGER.md](docs/features/DEBUGGER.md) and
  [docs/features/SCRIPTING.md](docs/features/SCRIPTING.md) — the debugger and its scripts
- [docs/roadmap/ROADMAP.md](docs/roadmap/ROADMAP.md) — where the project is going
- [maxivmac-disks](https://github.com/fstark/maxivmac-disks) — System disks and original floppies
- [maxivmac-docs](https://github.com/fstark/maxivmac-docs) — books and manuals on the classic Macs
