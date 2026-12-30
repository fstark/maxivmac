# VIDEO — Framebuffer and Display Pipeline

## 1. Overview

Every emulated Mac has a framebuffer at some address in the emulated
address space.  The emulator reads that framebuffer once per tick,
detects changes, converts it into a host ARGB8888 buffer, and uploads
it to a GL texture for display.

This document describes the current pipeline from emulated pixels to the
host display, across all supported models.

## 2. Framebuffer sources

### 2.1 Compact Macs (128K, 512K, 512Ke, Plus)

* **Location:** top of main RAM, at `ramSize - 0x5900`
* **Format:** 1 bpp monochrome, 512×342, MSB-first
* **Row stride:** 64 bytes (512/8)
* **Total size:** 21,888 bytes
* **Colour:** mono only; `vMacScreenDepth` = 0

With the screen hack active (non-default resolution via `--screen`),
`ScrnBase` is patched to point at `kVidMem_Base = 0x00540000`, backed
by a separately-allocated VRAM block.

### 2.2 SE family (SE, SEFDHD, Classic)

Same as compact Macs but using the SE/Classic ROM.  Screen hack patches
are at different ROM offsets.  Always 1 bpp.

### 2.3 Mac II

* **Location:** dedicated VRAM at `g_vidMem`, mapped by the NuBus
  address decoder at `0xF9900000`
* **Default:** 640×480, 8 bpp (256-colour CLUT)
* **VRAM size:** chosen by the user: 512 KB, 1, 2 or 4 MB (default). It sets the
  most colors at each size. See [Video memory](#video-memory)
* **Colour:** depths 0–5 (1/2/4/8/16/32 bpp) configurable via `--screen`
* **NuBus slot ROM:** built at runtime by `VideoDevice::init()` using
  `SlotROMWriter`, with mode parameter blocks for depths 0x80 (1 bpp)
  through 0x85 (32 bpp) for each size
* **Boot depth:** capped at 8 bpp (depth 3) when maxDepth ≥ 4, because
  direct colour requires 32-Bit QuickDraw (System 7+).  User can
  switch to Thousands/Millions via Monitors CP after boot.
* **PRAM gate:** `PRAM[0x48]` = `0x80 + bootDepth`

The IIx and IIcx have the same card. **The SE/30 has a small one inside**, in slot `$E`: 512×342, black and white, with
32 KB of video memory. It is the same code, with a single mode. Its byte of the PRAM is `$70`. See [M68030.md](M68030.md#the-screen-of-the-se30).

### 2.4 PowerBook 100

* **Location:** dedicated VRAM at `g_vidMem`, address `0x00FA0000`
* **Format:** 640×400, 1 bpp
* **VRAM size:** 32 KB

### 2.5 Summary table

| Model family | FB source | Default WxH | Depth | Colour? |
|---|---|:---:|:---:|:---:|
| 128K–Plus | main RAM top | 512×342 | 0 (1 bpp) | no |
| SE–Classic | main RAM top | 512×342 | 0 (1 bpp) | no |
| Mac II | VRAM (NuBus) | 640×480 | 3 (8 bpp) | yes |
| PB100 | VRAM | 640×400 | 0 (1 bpp) | no |

## 3. Depth encoding

`vMacScreenDepth` is the log₂ of bits-per-pixel, stored in
`DisplayState::screenDepth` and used everywhere via the `vMacScreenDepth`
macro.

| vMacScreenDepth | bpp | Type | Pixels/byte | CLUT entries |
|:---:|:---:|---|:---:|:---:|
| 0 | 1 | Monochrome | 8 | 2 (B&W) |
| 1 | 2 | 4-colour indexed | 4 | 4 |
| 2 | 4 | 16-colour indexed | 2 | 16 |
| 3 | 8 | 256-colour indexed | 1 | 256 |
| 4 | 16 | Direct 5-5-5 RGB | — | — |
| 5 | 32 | Direct xRGB8888 | — | — |

Derived macros (`platform.h`):

```
vMacScreenNumPixels  = Width × Height
vMacScreenNumBits    = NumPixels << Depth
vMacScreenNumBytes   = NumBits / 8
vMacScreenByteWidth  = (Width << Depth) / 8
vMacScreenMonoByteWidth = Width / 8
```

## 4. Frame output flow

```
┌──────────────────────────────────────────────────────────────┐
│  Emulated Mac writes to framebuffer (RAM or VRAM)            │
└──────────────────┬───────────────────────────────────────────┘
                   │  once per tick
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  ScreenDevice::endTickNotify()         [screen.cpp]          │
│    • selects FB pointer (g_vidMem or main RAM)               │
│    • calls Screen_OutputFrame(ptr)                           │
└──────────────────┬───────────────────────────────────────────┘
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  ScreenFindChanges()                   [osglu_common.cpp]    │
│    • memcmp screenCompareBuff vs live FB                     │
│    • if changed: memcpy snapshot, set g_screenChanged        │
│    • also triggers on g_colorMappingChanged                  │
└──────────────────┬───────────────────────────────────────────┘
                   │  g_screenChanged = true
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  EmulatorShell::drawChangesAndClear()  [emulator_shell.cpp]  │
│    • if indexed depth: calls BuildPalette()                  │
│    • calls ConvertScreen()                                   │
│    • sets framebufferDirty_ = true                           │
└──────────────────┬───────────────────────────────────────────┘
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  argbBuffer_ (Width × Height × 4 bytes, ARGB8888)            │
└──────────────────┬───────────────────────────────────────────┘
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  ImGuiBackend::uploadFramebuffer()     [imgui_backend.cpp]   │
│    • applies textureFilter_ (GL_NEAREST or GL_LINEAR)        │
│    • glTexSubImage2D(GL_BGRA, UNSIGNED_INT_8_8_8_8_REV, …)  │
│    → GL texture (emuTextureId_)                              │
└──────────────────┬───────────────────────────────────────────┘
                   │  if a RenderEffect is active
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  RenderEffect::process()               [e.g. crt_effect.cpp] │
│    • renders emuTextureId_ through a GLSL shader into an FBO │
│    • returns FBO colour texture (fboTexId_)                  │
│                                                              │
│  Example: CRTEffect — barrel distortion, scanline gaps,      │
│  corner vignette.  Inactive by default; toggled via the      │
│  CRT checkbox in the Ctrl overlay.                           │
└──────────────────┬───────────────────────────────────────────┘
                   │
                   ▼
┌──────────────────────────────────────────────────────────────┐
│  ImGui::Image(texId)                   [imgui_backend.cpp]   │
│    • texId = fboTexId_ (effect active) or emuTextureId_      │
│    → rendered via OpenGL                                     │
│                                                              │
│  HeadlessBackend: no upload, conversion still runs for       │
│  dirty-tracking / regression tests                           │
└──────────────────────────────────────────────────────────────┘
```

## 5. Palette and conversion

### 5.1 Palette — `BuildPalette()`

Builds a flat `uint32_t clut32[256]` palette in `DisplayState` from the
16-bit `clutReds/clutGreens/clutBlues` arrays.

* **B&W mode (depth 0):** `clut32[0] = white`, `clut32[1] = black`
* **Indexed colour (depth 1–3):** packs `(R,G,B) >> 8` into ARGB8888

Called every frame when the screen is dirty and depth < 4.

### 5.2 Conversion — `ConvertScreen()`

Single unified function in `screen_convert.cpp`.  Always converts the
full Mac framebuffer to ARGB8888.  No rect parameters, no bpp parameter,
no scaling.

```cpp
void ConvertScreen(
    const uint8_t* src, uint32_t* dst,
    const uint32_t* palette, int depth,
    int width, int height);
```

Implementation uses a template-on-depth dispatcher for indexed colour
(`ConvertScreenIndexed<Depth>`) and direct functions for 16/32 bpp.

| Depth | Method | Source unit | Decode |
|:---:|---|:---:|---|
| 0 | `ConvertScreenIndexed<0>` | 1 byte → 8 px | `palette[bit]` |
| 1 | `ConvertScreenIndexed<1>` | 1 byte → 4 px | `palette[2-bit index]` |
| 2 | `ConvertScreenIndexed<2>` | 1 byte → 2 px | `palette[4-bit index]` |
| 3 | `ConvertScreenIndexed<3>` | 1 byte → 1 px | `palette[byte]` |
| 4 | `ConvertScreenDepth4` | 2 bytes → 1 px | 5-5-5 → 8-8-8 expansion |
| 5 | `ConvertScreenDepth5` | 4 bytes → 1 px | set alpha to 0xFF |

With a [gray monitor](#gray-monitors), `TurnGray()` then replaces each pixel by its brightness.

### 5.3 GL texture filter

The `ImGuiBackend` has a runtime-switchable `TextureFilter` (Nearest or
Linear), toggled from the Display tab of the Ctrl overlay:

* **GL_NEAREST** — crisp pixel art, integer-scale look
* **GL_LINEAR** — smooth, avoids moiré on Retina at non-integer scales

Default is Linear.

## 6. Buffer inventory

| Buffer | Type | Size | Owner | Lifetime |
|---|---|---|---|---|
| `screenCompareBuff` | Shadow of Mac FB | `vMacScreenNumBytes` | DisplayState | init→shutdown |
| `clut32[256]` | ARGB8888 palette | 1024 bytes | DisplayState | init→shutdown |
| `argbBuffer_` | Host ARGB8888 | W × H × 4 | EmulatorShell | init→shutdown |

`screenCompareBuff` is initialised to 0xFF so the entire screen is
dirty on the first tick.

## 7. Mac II video card emulation

The Mac II video card (`VideoDevice`) builds a NuBus declaration ROM
containing:

* Board resource (vendor "maxivmac", board "maxivmac video card")
* **Modes 0x80 through 0x85** — depths from 1 bpp mono to millions. The
  list ends after the last one that fits in VRAM at the current size
  (`ListModes()`). On a large screen of a IIx or IIcx,
  [thousands are 0x83](#on-a-iix-and-iicx)

The slot ROM is built once at `VideoDevice::init()` using
`SlotROMWriter` (in `slot_rom.h`) and checksummed.  `VPBlock::forMode()`
generates the mode parameter blocks describing resolution, row bytes,
pixel size, component count/size, and device type (CLUT vs direct).

### 7.1 Video driver traps

**Status calls (kCmndVideoStatus):**

| csCode | Name | Status |
|:---:|---|:---:|
| 2 | GetMode | ✅ current mode, page, base address |
| 3 | GetEntries | stub (logs abnormal) |
| 4 | GetPages | ✅ returns 1 |
| 5 | GetPageAddr | ✅ returns VidBaseAddr |
| 6 | GetGray | ✅ |
| 8 | GetGamma | stub (returns statusErr) |
| 9 | GetDefaultMode | ✅ the sResource, so the size, of the next start |
| 10 | GetCurrentMode | ✅ mode, displayModeID, page, base |
| 12 | GetConnection | ✅ kFixedModeCRTConnect with one size, kMultiModeCRT3Connect (Multiple Scan) with several |
| 13 | GetModeTiming | ✅ timing format + valid/safe/default flags |
| 14 | GetModeBaseAddress | ✅ VidBaseAddr |
| 16 | GetPreferredConfiguration | ✅ preferred mode + displayModeID |
| 17 | GetNextResolution | ✅ full resolution enumeration (DM2 sentinels) |
| 18 | GetVideoParameters | ✅ VPBlock + page count for any mode/res |

**Control calls (kCmndVideoControl):**

| csCode | Name | Status |
|:---:|---|:---:|
| 0 | VidReset | ✅ returns current mode (no state reset) |
| 1 | KillIO | ✅ |
| 2 | SetVidMode | ✅ full depth switching (0x80–0x85) |
| 3 | SetEntries | ✅ CLUT update for indexed depths |
| 4 | SetGamma | stub (returns noErr) |
| 5 | GrayScreen | ✅ fills VRAM with gray pattern |
| 6 | SetGray | ✅ |
| 9 | SetDefaultMode | ✅ saves the sResource of the next start in the PRAM |
| 10 | SwitchMode | ✅ live resolution + depth switching (DM2) |
| 16 | SavePreferredConfiguration | ✅ saves preferred depth + resolution |

### 7.2 Mode switching

#### Depth switching

`Vid_SetMode(modeID)` switches depth by updating `s_currentDepth`,
`g_screenDepth`, and `g_useColorMode`.  For indexed modes (depth 1–3),
it re-initializes the CLUT with white at index 0 and black at the
last index.  The mode change propagates via `g_colorMappingChanged`
→ palette rebuild + full-screen redraw.

The list of modes in the slot ROM is cut again for each new size.
For the sizes that aren't shown now, the available depths are
advertised dynamically via `GetNextResolution` (csCode 17) and
`GetVideoParameters` (csCode 18), which compute per-resolution
max depth from VRAM capacity at runtime.

**System requirements for depth switching:**

| Depth range | Minimum System |
|---|---|
| 1–8 bpp (indexed) | System 6.0.2+ with Monitors CP |
| 16/32 bpp (direct) | System 7.0+ (built-in 32-Bit QuickDraw) or System 6 + 32-Bit QuickDraw 1.0 INIT |

#### Changing the size

With a Multiple Scan monitor, the card has several sizes, and there are two ways to choose one:

| | System 7.1, or 6.0.8 with 32-Bit QuickDraw | System 7.5 |
|---|---|---|
| Where | Monitors > Options | Monitors > Options |
| When | After a restart | At once |
| Saved in | The PRAM | The System file of the disk |
| Through | The sResources of the card | The driver: Display Manager 2.0 |

6.0.8 alone can't do it. `--screen=WxHxD` sets the size of the first start.

**One sResource for each size.** The ROM of the card has a video sResource for each, with its modes. The ROM of a Mac II
takes each one that it finds for another monitor, and freezes. So the directory lists only the one that the Mac
starts in. `SecondaryInit` runs once the System is loaded. It adds the others to the Slot Manager with `_InsertSRTRec`, as
*inactive*: they exist, but no monitor uses them. This is what Apple asks for in *Designing Cards and Drivers for the
Macintosh Family*, 3rd edition, pages 209 and 210. System 6 only runs `SecondaryInit` with 32-Bit QuickDraw.

**The names in Options** are in the list `sRsrcVidNames` of the board sResource. A card with one size doesn't have it, and
Monitors shows no list.

**The next start.** Monitors calls `SetDefaultMode` with the ID of the sResource: `$80` plus the number of the size. The card saves
it in its byte `$49` of the [PRAM](PRAM.md). At each reset, `Vid_PrepareToStart()` reads it, as the `PrimaryInit` of a real
card would. If the monitor or the video memory changed and the size isn't there any more, the Mac starts in the one of its machine.

**The first start is in black and white.** The PRAM still says 256 colors, but the System then goes to black and white. In 7.1, an untouched
disk with the same PRAM starts in 256 colors, so that choice is on the disk, where Monitors saved it. 6.0.8 starts in black
and white too. A tip in **Need to know** says so. We don't know yet if a real card did better.

**Any width works.** `ScreenRowBytes()`, in `machine_config.h`, is the length of a line for the Mac and for the window: a
whole and even number of bytes. In black and white, 756 pixels take 96 bytes, not 94 and a half.

**The sizes:** six classic ones (512×342 through
1152×870) plus up to two of the host (its size, and half of it), and the one asked for if it is another, built at init
by `buildResolutionTable()`.
The launcher shows the same ones: both use `MultipleScanSizes()` (`src/core/monitor_sizes.cpp`).

**DM2 protocol:**  The driver implements `GetNextResolution` (status
csCode 17), `GetVideoParameters` (csCode 18), `GetModeTiming`
(csCode 13), and `SwitchMode` (control csCode 10) to support live
resolution enumeration and switching.

**Slot ROM VPBlock patching (hack):**  On SwitchMode, the VPBlock
entries in the slot ROM buffer are rewritten in-place to reflect the
new resolution, and the ROM checksum is recomputed.  This is necessary
because the System's Graphics Device Manager re-reads VPBlocks from
the ROM (via Slot Manager) after a mode switch, ignoring the driver's
status call responses.  See `VIDEO_ISSUE.md`.

**maxDepth per resolution:**  The maximum advertised depth for each
resolution is computed from VRAM capacity, not from the boot depth.
The rule is `DeepestDepth()`, in `machine_config.h`.

#### Video memory

`--video-memory=1M`, or `video` in a [`.mac` file](MODEL.md#mac-file-format). The card never grows by itself: a larger
screen has fewer colors.

| Size | 512 KB | 1 MB | 2 MB | 4 MB |
|---|---|---|---|---|
| 512 × 384 | thousands | millions | millions | millions |
| 640 × 480 | 256 | thousands | millions | millions |
| 640 × 870 | 16 | 256 | thousands | millions |
| 832 × 624 | 256 | thousands | millions | millions |
| 1024 × 768 | 16 | 256 | thousands | millions |
| 1152 × 870 | 16 | 256 | thousands | millions |

A size that doesn't fit in black and white is an error for a fixed monitor, and isn't offered by a Multiple Scan.

#### On a IIx and IIcx

**With 256 colors or fewer, a screen must need less than 1 MB of the video memory.** Apple's sizes all fit: 1152 × 870 needs 979 KB. On a larger
one, thousands of colors come after 16 colors, and it starts in 16 colors the first time.

- **Why:** the System draws in these modes with 24-bit addresses. The MMU tables in the ROM then give 1 MB to each slot, as on a real
  Mac II. Our Mac II gives the next three slots to the card, and so has 256 colors.
- **Why not do the same here:** virtual memory uses the empty slots for programs, and the System drew over them.
- **Thousands and millions of colors don't have this limit:** the System draws them with 32-bit addresses.
- **The numbers of the modes** have no gap: Monitors stops at the first one missing. So `$83` is thousands there
  (`VideoModeOf()`). The Battery panel still calls it 256 colors, until the next start.
- **A screen can't fill the memory to the last byte:** QuickDraw reads just after it, and that is a bus error. So 1024 × 1024 has no
  256 colors.

The rules are `PaletteMemory()` and `IsDepthThere()`, in `machine_config.h`. MODE32 doesn't change it: the Mac still starts with 24-bit addresses.

**If the disk or the PRAM remembers more colors than there are now,** the Mac starts with the most that it has: the reset
lowers the mode in the PRAM, and the System doesn't find the mode of the disk in the list. Tried with 6.0.8, 7.1 and 7.5.3.

#### Gray monitors

Apple sold three for the Mac II. `"gray": true` in a [`.mac` file](MODEL.md#mac-file-format) makes a monitor gray:

| Monitor | Size | What the card knows | What Monitors offers |
|---|---|---|---|
| 12-inch, B&W | 640 × 480 | Nothing: its cable has the pins of the 13-inch color one | As with the 13-inch, up to millions |
| 15-inch Portrait, B&W | 640 × 870 | Its own pins | 256 at most |
| 21-inch Two-Page, B&W | 1152 × 870 | Its own pins | 256 at most |

The pins are in Apple's technical note [qa405](../../macdocs/tech_doc/qa405.html). `MachineConfig::isMonitorKnownGray()`
is the rule, for any size but 640 × 480.

**The glass shows the brightness of the colors,** and the Mac doesn't know it. `convertFramebuffer()` turns the whole
picture gray (`TurnGray`), so the window, the pictures of `guest screenshot` and the one that the launcher keeps are all gray.
The formula is `GrayOf()` in `src/core/gray.h`, and only there: 30% red, 59% green, 11% blue. It is the one that Apple
gives to the drivers of gray monitors (*Designing Cards and Drivers for the Macintosh Family*, 3rd edition, page 572).

**On a real one:** a Portrait on the built-in video of a Macintosh IIsi, with System 7.0.1. Monitors offers up to 16, lets
one choose "Colors" as well as "Grays", and the 16 colors show as grays. Ours does the same, up to 256.

**Still to check on real ones:**
- How many grays the first cards of the Mac II gave.
- What a Portrait shows for a color. According to qa405, its cable only carries the blue signal, so the card must
  mix the colors itself. Ours keeps the colors, and the glass mixes them.

#### The `--screen` option and boot flow

The `--screen=WxHxD` CLI flag sets the initial screen geometry and
depth.  Its behaviour differs by model family:

**Compact Macs (Plus, SE, Classic):**  `--screen` sets the
screen geometry via ROM patches (the "screen hack").  Depth is ignored
— compact Macs are always 1 bpp monochrome.  The geometry set by
`--screen` is the only resolution for the entire session; there is no
resolution switching.  The width must be a multiple of
16: a 68000 can only draw words at even addresses, so each line must start at
one.  Other widths are refused.

**PowerBook 100:**  it has its own screen, and `--screen` refuses any other size.

**Mac II family:**  `--screen` sets the **boot resolution and depth**.
The boot depth is capped at 8 bpp (depth 3) even if a higher depth is
specified, because direct-colour modes require 32-Bit QuickDraw to be
fully initialised.  A size that is not in the resolution table is added to it,
so a monitor that never existed works too.  One that doesn't fit in the video
memory in black and white is an error.

The Mac II boots into the `--screen` resolution and remains there
until a resolution change is triggered.  Three mechanisms can change
the active resolution:

1. **DM2 disk preference:** On System 7.5.3+, the Monitors CP saves
   the user's preferred resolution into the System file on the disk
   image.  On the next boot, Display Manager 2.0 reads this
   preference and issues a `SwitchMode` call shortly after init,
   live-switching to the saved resolution.  The boot sequence is
   therefore: start at `--screen` resolution → DM2 reads disk
   preference → `SwitchMode` → resolution changes.
2. **PRAM:** on System 7.1, the Mac starts at once in the size that Monitors
   saved. See [Changing the size](#changing-the-size).
3. **User action:** The user switches resolution via Monitors CP →
   Options during the current session.

### 7.3 VRAM mapping

VRAM is mapped into NuBus slot 9 address space in 1 MB banks.
The number of accessible banks depends on the CPU addressing mode.

**24-bit mode** (boot default, System 6, or 32-bit mode disabled):

```
Slot 9 (24-bit):      Max 4 MB mapped
  0x900000  VRAM bank 1           (always)
  0xA00000  VRAM bank 2           (if vidMemSize ≥ 2 MB)
  0xB00000  VRAM bank 3           (if vidMemSize ≥ 4 MB)
  0xC00000  VRAM bank 4           (if vidMemSize ≥ 4 MB)
```

**32-bit mode** (System 7 with 32-bit addressing enabled):

```
NuBus super-slot 9:   Max 4 MB mapped (ROM at 0xF9F00000)
  0xF9900000  VRAM bank 1         (always)
  0xF9A00000  VRAM bank 2         (if vidMemSize ≥ 2 MB)
  0xF9B00000  VRAM bank 3         (if vidMemSize ≥ 3 MB)
  0xF9C00000  VRAM bank 4         (if vidMemSize ≥ 4 MB)
  0xF9F00000  Slot declaration ROM (cannot be used for VRAM)
```

The same banks are also at `0xF9000000`–`0xF93FFFFF`. That is where a real card has its memory: in 24-bit mode, the Mac
turns `$9x xxxx` into `$F90x xxxx` (*Designing Cards and Drivers for the Macintosh Family*, 3rd edition, table 7-2,
page 134), and the offset in the card's ROM, `MinorBaseOS`, counts from `$F900 0000` (page 170).

| Who | Address of the screen |
|---|---|
| The ROM of the Mac II | `$F9900000`, always (`SFindDevBase`, at `$408040FC` in the FDHD one) |
| MODE32, in 32-bit mode | It compares the end of the card's ROM with what is 15 MB lower. If that is the same, the card ignores the bits 20 to 23 of the address, and it is `$F9900000`. If not, as here, it is `$F9000000` |

Without the second address, the Mac ran with MODE32, but the screen stayed gray.

**4 MB is the most:** in 24-bit mode, our Mac II can't reach more of a card.

A IIx or IIcx has the 32-bit map only, and its MMU makes the 24-bit one: `$90 0000` is `$F900 0000`, but `$A0 0000` is
`$FA00 0000`, in the next slot. See [On a IIx and IIcx](#on-a-iix-and-iicx).

### 7.4 VBL interrupt flow

On compact Macs (Plus, SE), the 60 Hz VBL heartbeat comes directly
from VIA1 CA1.  On the Mac II, it comes from the **video card** via a
NuBus slot interrupt.  The guest video driver is responsible for
acknowledging the interrupt and calling the system VBL task manager.

The full chain:

```
Host tick (60 Hz)
  → VideoDevice::update()
    → sets Wire_VBLinterrupt = 0 (active-low)
    → pulses VIA2 CA1  (NuBus slot interrupt, IRQ level 2)
      → 68020 takes interrupt
      → Slot Manager walks slot interrupt queue
      → calls our driver's BeginIH handler
        → host extension trap: kCmndVideoClearInt
          → sets Wire_VBLinterrupt = 1 (acknowledged)
        → extracts slot # from DCE
        → JSR (JVBLTask)  ← runs all VBL tasks for this slot
      → RTS with D0 = 1 (interrupt serviced)
```

The guest driver (source: `extras/mydriver/video/firmware.a`) is a thin
shim.  Its interrupt handler does exactly two things:

1. **Acknowledge** the interrupt by calling the host via extension trap
   (`kCmndVideoClearInt`), which de-asserts the VIA2 IRQ line.
2. **Dispatch VBL tasks** by calling `JVBLTask` (low-memory global
   `$0D28`) with the slot number in D0.  This is how the Mac II runs
   cursor blinking, `Delay()`, animation, and all time-based tasks.

This design seems backwards — the host generates the interrupt, the
guest acknowledges it, then calls the system VBL handler — but it
mirrors real Mac II hardware, where the video card's vertical retrace
interrupt was the only source of the 60 Hz heartbeat.  Without this
chain, VBL tasks would not run and the system would freeze.

The driver's **Open** allocates 4 bytes of private storage (just to
save the slot queue element pointer for later removal) and installs
the interrupt handler via `_SIntInstall`.  **Close** removes it.
**Control** and **Status** simply forward the parameter block to the
host extension trap without interpreting csCode values — making the
binary mode-agnostic.

## 8. Host pixel format

`argbBuffer_` is uploaded via:

```c
glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h,
    GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, argbBuffer_);
```

The packing `0xFF000000 | (r << 16) | (g << 8) | b` produces uint32
`0xFFRRGGBB`.  On little-endian this is bytes `[BB, GG, RR, FF]`,
matching `GL_BGRA + UNSIGNED_INT_8_8_8_8_REV`.

## 9. Limitations

### Who chooses the colours and the size

Measured on a Mac II with 7.1 and 7.5.3, on 2026-12-29:

| When | The colours | The size |
|---|---|---|
| The ROM starts | PRAM byte `$48` (VendorUse1 of slot 9), which Monitors sets. A new Mac starts at the depth of the machine, 256 at most | The machine |
| 7.1 has loaded | The disk: the `'scrn'` resource of the System file, if the size is still the same | The machine |
| 7.5.3 has loaded | The disk | The disk: its Display Manager switches back to the last size, whatever the machine says |

So the depth of the machine only counts until the System finds its own setting on the disk.

**The ROM of a Mac II can't draw in thousands or millions:** 32-Bit QuickDraw comes with the System.
Monitors saves that mode in the PRAM all the same, and the next start stopped at a gray screen. On a
reset, `RTCDevice::reset()` brings the mode back to 256 colours, or fewer if the memory is too small for them. In 7.1 and 7.5.3, the disk then restores
the others.

**The card hides the direct modes until the System can use them,** as a real one does in its declaration ROM (*Designing Cards and Drivers for the Macintosh
Family*, 3rd edition, pages 177 to 180): PrimaryInit starts in an indexed mode, and SecondaryInit adds
the direct ones once the System is loaded, if it finds 32-Bit QuickDraw (trap `$AB03`). Ours has no PrimaryInit:
`VideoDevice::reset()` hides the modes on each reset, by ending the list of modes in the ROM before
them. Its SecondaryInit makes the same check, then asks the host to show them (`kCmndVideoShowDirectModes`).
System 7 runs it. System 6 alone doesn't have it, so its Monitors ends at 256. With the extension of the same name,
that is on the "Printing Tools" floppy of 6.0.8, it offers thousands and millions, and goes back to them after a
restart. `extras/disks/6.0.8-color.hfs`, the disk of the template "Macintosh II, System 6", has it.

**The monitor decides the sizes.** With a fixed monitor (a `.mac` file without `multipleScan`), the card only
has one, so a disk that remembers another can't leave it: 7.5.3 then starts in the size of the monitor. With
Multiple Scan, and from the command line, the card has them all.

### L1 — Direct-colour boot requires System 7

Direct-colour modes (16/32 bpp) require 32-Bit QuickDraw, available
in System 7.0+ or System 6 with the separate 32-Bit QuickDraw INIT.
The emulator boots at 8 bpp, and the System goes back to the mode saved on its disk.

### L2 — No gamma support

GetGamma returns statusErr, SetGamma is a no-op stub.

### L3 — The resolution isn't in the PRAM

The PRAM of a machine is saved, with the depth that the ROM starts in:
see [PRAM.md](PRAM.md).  The resolution survives via the System file on
the disk image (read by Display Manager 2.0 at boot), so the Mac
starts in the one of the machine, then switches.

### L4 — Compact Macs are always 1 bpp

The screen hack patches geometry only; `--screen=512x342x8` on a
MacPlus would silently misbehave.

### L5 — Slot ROM VPBlock patching hack

Changing the size at once, in System 7.5, requires mutating the slot ROM buffer
at runtime.  This is an emulator workaround, not how real hardware
behaved.  See `VIDEO_ISSUE.md`.

### L6 — Single monitor

One NuBus video card in slot 9.  Multi-monitor (multiple cards in
different NuBus slots) is not yet implemented.

### L7 — Host display is read once

The host-derived resolutions are computed when the machine starts.  Moving
to another display, or changing its size, has no effect until restart.
