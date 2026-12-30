# Project Analysis and Roadmap

A full review of maxivmac: what is broken, what is missing, what needs
restructuring, and in which order to fix it.

- **Date:** 2026-12-25
- **Reviewed at:** `a530384`, plus the uncommitted launcher and `.mac` changes
  in the working tree
- **Scope:** `src/`, `test/`, `macsrc/init/`, `data/`, build, CI, packaging, docs

**Contents:** [1. Summary](#1-summary) ·
[2. How to read the findings](#2-how-to-read-the-findings) ·
[3. Measurements](#3-measurements) ·
[4. Findings](#4-findings) ·
[5. Missing features](#5-missing-features) ·
[6. Refactoring](#6-refactoring) ·
[7. Performance](#7-performance) ·
[8. Documentation](#8-documentation) ·
[9. Roadmap](#9-roadmap) ·
[10. What to keep](#10-what-to-keep) ·
[Appendix: reproductions](#appendix-reproductions)

---

## 1. Summary

The project is in much better shape than its origins suggest. It builds without
warnings under `-Wall -Wextra -Werror`, all tests pass, and the new layers
(storage, type system, scripting, launcher) are readable, typed and tested.

The weak points are elsewhere:

- **The shared drive can destroy host files.** This is the most urgent problem.
- **The safety net has holes.** CI is switched off (on again since), golden tests ignore I/O
  differences, and there is no CPU instruction test. Four CPU bugs turned up
  with two hand-made ROMs of a few instructions each.
- **The inherited core still runs on global state.** That makes reset
  incomplete and most devices untestable.
- **Raw speed is not a problem.** The usual compiler and hot-loop tweaks gain
  3 to 7% each.

### The twelve most glaring issues

| # | Issue | Evidence | Size | ID |
|--:|-------|:--------:|:----:|----|
| 1 | The shared drive truncates or overwrites host files in ordinary use | R | S-M | [SD-1](#41-shared-drive-and-host-integration), SD-2, SD-3 |
| 2 | A bad write offset from the guest crashes the host process | R | S | SD-4 |
| 3 | CI has been off since June 2026 | R | S | [TST-1](#46-tests-and-ci) (done) |
| 4 | Golden tests report PASS when device I/O diverges, and the I/O checksum itself includes uninitialised bytes | R | S | TST-2 |
| 5 | "Max" speed freezes the app, one click or key away ([#28](https://github.com/fstark/maxivmac/issues/28)) | C | S | [UI-1](#44-application-and-ui) |
| 6 | Wrong CPU results: X flag after shifts, `BFFFO`, `CMP2`/`CHK2`, `STOP` | R | S-M | [CPU-1](#42-cpu-and-fpu) to CPU-4 (done) |
| 7 | The guest Control key is unreachable, and a right-click types "a" | C | S | UI-2 |
| 8 | ~~Restart resets only some devices~~ done | C | M | [DEV-1](#43-devices-and-machine) |
| 9 | ~~The clock always starts on 14 March 1990, and PRAM is never saved~~ done | C | S-M | DEV-2, DEV-3 |
| 10 | Mac II sound uses 8-bit constants in a 16-bit stream | C | S | DEV-4 |
| 11 | The debugger shows a PC 2 bytes too high at every stop | R | S | [DBG-1](#45-debugger-and-scripting) |
| 12 | Startup and disk errors go only to stderr, so a Finder launch just exits | C | M | UI-3 |

Most of these are small. Phases 0 and 1 of the [roadmap](#9-roadmap) cover
the twelve.

---

## 2. How to read the findings

**Evidence**

| Tag | Meaning |
|:---:|---------|
| **R** | Reproduced or measured during this review. See the [appendix](#appendix-reproductions). |
| **C** | Traced in the source, but not executed. |
| **S** | Suspected. The code looks wrong, but the effect is not established. |

Every C item in the top twelve was read twice. Other C items were traced once,
so confirm them with a failing test before fixing.

**Size:** S is up to a day, M is a few days, L is a week or more, for one
developer who knows the code. These are rough guesses.

**Origin:** *inherited* means the same bug exists in the original Mini vMac code
(branch `origin/reference`).

---

## 3. Measurements

Taken on an 18-core arm64 Mac.

### Health

| Check | Result |
|-------|--------|
| Unit tests | 461 cases, 3,835 assertions, all pass; also clean under ASan and UBSan |
| Golden tests | 5 of 5 pass, about 5 s in total |
| Smoke and script tests | Pass, about 40 s |
| Golden tests under ASan and UBSan | Pass, no memory error. Three undefined-behaviour sites in `m68k.cpp`: `:5599` (signed overflow), `:4278` and `:8748` (offset applied to a null pointer) |

### Emulation speed

Time to verify 30 million instructions, best of 5 runs, including startup:

| Build | Mac Plus | Mac II | Gain over `-Os` |
|-------|---------:|-------:|----:|
| `-Os` (current) | 935 ms | 821 ms | |
| `-O2` | 900 ms | 800 ms | 3-4% |
| `-O2` + LTO | 870 ms | 793 ms | 3-7% |
| `-O2`, no PC history store | 882 ms | 775 ms | 6% |

That is more than 30 million guest instructions per second.

A headless run without `--verify` spends most of its time asleep, until the next
tick.  `--unthrottled` uses that time: a Plus at 1× then runs about 20 times faster
than a real one.

### Line coverage

Unit, golden and script tests together cover **45%** of the lines in `src/`. The
smoke tests were not included, so the debugger figure is slightly low.

| Folder | Covered | Folder | Covered |
|--------|--------:|--------|--------:|
| `lang` | 88% | `cpu` | 45% |
| `util` | 88% | `devices` | 44% |
| `storage` | 82% | `core` | 43% |
| `guest` | 79% | `debugger` | 37% |
| `config` | 78% | `platform` | 21% |
| `launcher` | 74% | | |

Files with almost no coverage: `fpu_math.h`, `fpu_emdev.h`,
`extn_extfs.cpp`, `extn_clip.cpp`, `serial_slirp.cpp`, `pmu.cpp`,
`imgui_backend.cpp`, `launcher_view.cpp`, `imgui_overlay.cpp`.

### Remaining legacy

| Item in `src/` | Count |
|------|------:|
| References to `g_rig` / `g_wires` / `g_ict` | 224 / 132 / 65 |
| `extern` variable declarations | 84 |
| `#if` lines testing `SCC_dolog`, `SCC_TrackMore`, `EmLocalTalk` | 98 / 102 / 44 |
| `#if` lines testing `ASC_dolog` | 30 |
| `findDevice<T>()` uses (linear `dynamic_cast` scan) | 86 |
| `fprintf(stderr, …)` | 137 |

---

## 4. Findings

### 4.1 Shared drive and host integration

This is the newest code and the best structured. It is also the only part that
writes to the user's real files, so its bugs cost the most.

Files: HV = `src/storage/host_volume.cpp`, AD = `src/storage/appledouble.cpp`,
EX = `src/core/extn_extfs.cpp`, DR = `macsrc/init/drive.c`.

#### Data loss and crashes

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| SD-1 | **SetEOF cuts text files short.** The guest's MacRoman length is applied to the UTF-8 file (HV:955). Saving `café café END` leaves `café café E`. | **Done.** The file is cut or extended in place, so nothing is re-encoded | R | S |
| SD-2 | **Create and move silently overwrite.** `createFile` checks only the cached catalog, then opens with `"wb"` (HV:397). `move` never checks the destination (HV:507). `rename` checks only the catalog. Files the host added since the last scan are lost; so are dotfiles and names that don't map to MacRoman (C). | **Done.** Exclusive create and rename; the guest gets `dupFNErr` | R | S |
| SD-3 | **Writing one byte rewrites the whole text file, with losses.** Emoji and CJK become `?`, and CRLF becomes LF, even in untouched parts (HV:902). A type change while a file is open also flips the conversion mode (HV:662, C). | **Done.** Only the characters written change, and line endings keep their host form. What the guest writes is saved as it saw it, `?` included (see Decisions). If the guest created the file, a type change converts the contents | R | M |
| SD-4 | **Guest-triggered host crash.** `offset + size` wraps in 32 bits, then `memcpy` writes out of bounds (AD:430). The offset comes from guest registers. | **Done.** 64-bit checks, forks capped at 2 GB (resource forks 16 MB), transfers at 128 MB | R | S |
| SD-5 | **Failed writes report success.** Sidecar and text writers return `void`, so a full disk gives `noErr`. On error, the INIT also reads the file handle as the byte count (DR:203, DR:270). | **Done.** Every writer returns its error, and a full disk gives `dskFulErr` | C | S-M |
| SD-6 | **Files are rewritten in place.** A crash or a full disk loses the whole file or resource fork (AD:222, AD:379). | **Done.** `ReplaceFile()`: temporary file, then rename. Permissions, attributes, dates and links are kept | C | S |
| SD-7 | **Sidecar rewrites drop data.** Only 16 bytes of Finder info and the resource fork survive (AD:163). An unreadable sidecar is overwritten. | **Done.** Everything else is kept, including the extended attributes that macOS stores there. A sidecar we don't understand is never replaced | C | M |
| SD-8 | **Filesystem exceptions are not caught.** `file_size`, `last_write_time` and directory iteration can throw (AD:294, AD:527, HV:1128). A file vanishing during a scan can end the emulator. | **Done.** `error_code` overloads | C | S |
| SD-9 | **Dangling pointer when listing folders.** `childCount` can grow the catalog vector while `pbWriteDirFields` holds a pointer into it (EX:464). | **Done.** The entry is copied | C | S |

#### Wrong behaviour

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| SD-10 | **Renaming a folder empties its subfolders.** Paths are updated only for cached entries, and the cache is dropped about every 2 s (HV:553, HV:625). | **Done.** Paths come from the parent chain. Moving a folder into itself is refused | R | S-M |
| SD-11 | **Names sharing 31 characters collide.** One file is hidden, and edits can hit the wrong one (HV:1141). `APPLEDOUBLE.md` describes a `~N` scheme that was never built. | **Done.** Long names always get a tag made from the full name, as in Mac OS 9: `Minutes of the plannin#EE59.txt` | R | M |
| SD-12 | **Two shared folders get mixed up.** Working directory 1 and drive slot 1 both encode to -32001 (`drive_constants.h`). `WD_DESIGN.md` says this cannot happen. Each `HSetVol` also uses up a new number (EX:932). | **Done.** Folders are numbered after the drives, and reused | C | M |
| SD-13 | **Shared drives vanish after a guest restart.** Mounts are queued once and never again (`drive_manager.cpp:90, 217`). | **Done.** All drives come back, ejected ones too | C | S |
| SD-14 | **Partial paths fail** in Create, Delete, Rename, DirCreate and CatMove (EX:656-750). This probably explains "files end up at root". | **Done.** One resolver for all calls, with `::` and full paths | C | S-M |
| SD-15 | **Folder layout is lost** when a folder is renamed or moved: its sidecar stays behind (HV:520, HV:592). | **Done.** The sidecar moves too | C | S |
| SD-16 | Read-only opens can still write. | **Done.** `wrPermErr`, also for files the host protects | C | S |
| SD-17 | Symlinks inside a shared folder give the guest access outside it. | Containment check, or document it | C | S |
| SD-18 | Every drive reports slot 0's size and counts (DR:608); totals wrap at 4 GB. | **Done.** Each drive has its own size, up to 2 GB, and the free space of the host up to 1000 MB | C | S |
| SD-19 | Image import clears text imported just before, so a clipboard holding both loses the text (`macsrc/init/pict.c:261`). | **Done** with CLP-2 | C | S |
| SD-20 | INIT: async calls never run their completion routine, and a full system heap makes the host exit (EX:1144). | Call `ioCompletion`; return an error | C | M |
| SD-21 | **Flat `SetVol` ignores the folder it is given** and always selects the root (`extn_extfs.cpp:947`). Selecting the folder returned by a Standard File dialog is common on System 6, so this is a likely second cause of "files end up at root" (with SD-14). It also accepts only a bare volume name, not `Shared:Folder:`. | **Done.** Working directories and paths both work | C | S |
| SD-22 | **System 7 File Manager calls were not handled:** `PBHOpenDF` ($1A), `PBMakeFSSpec` ($1B), file IDs ($14-$16), `PBExchangeFiles` ($17), `PBCatSearch` ($18). They fall through to the system, which finds no HFS volume behind ours. | `PBHOpenDF` and `PBMakeFSSpec` are done in the INIT source: without them System 7 could not copy a file from the drive (error -35), and 7.5.3 could not open one. File IDs, exchange and search still go to the system: the Finder and Find File do without them. See `SHAREDRIVE_DESIGN.md`, "Tested on each System" | C | M |
| SD-23 | **Host changes never appear in headless runs.** Only the GUI loop calls `ExtFS_RefreshCatalogs` (`imgui_backend.cpp:434`). | **Done.** The guest poll refreshes, and open Finder windows follow | C | S |
| SD-24 | **Unmounting from the host leaves a ghost volume in the guest.** `drive unmount` frees only the host side. A reused slot shows the new folder under the old name (`drive.c:1080`). | **Done.** The INIT polls for it, and the slot stays taken until then | C | S-M |
| SD-25 | Small gaps: Read ignores newline mode (a host log line is enough), `ioVNxtCNID` is made up, and `FreeFCB` clears only one field. | Fill in the fields | C | S |
| SD-26 | Text conversion depends only on type `TEXT` and can't be turned off for some files, such as C sources. | Per-type or per-folder setting, decided with SD-3 | C | S-M |
| SD-27 | Host files of 4 GB or more show a wrapped size, so a copy made in the guest is silently cut short. | **Done.** Files over 2 GB are left out, with a log line | C | S |
| SD-28 | **File dates were converted as UTC**, but a classic Mac works in local time. Harmless while its clock was wrong too; with the right time every file would be off by the time zone, and wrong dates written back to the host. | **Done.** One conversion, with the offset the guest clock uses (`classic/mac_time.h`) | C | S |
| SD-29 | **The Finder reports that a shared drive "needs minor repairs"**, then that the desktop could not be completely rebuilt (System 6). At the end of a rebuild it looks up the drive by name in directory 1, the root's parent, and we answered "file not found". | **Done.** `GetCatInfo` finds the root by its name | C | S |
| SD-30 | **Full paths without a volume reference are not recognised on System 7:** `PBGetCatInfo("shared:File")` with `ioVRefNum` 0 goes to the ROM, which answers -58. | **Done**, also for `PBMakeFSSpec` | C | S |
| SD-31 | **An open file could be deleted.** SimpleText tries to delete the document it is saving and counts on the refusal: Save As lost the document, without a message. | **Done.** `fBsyErr` (-47), as on HFS. Files left open are closed when the Mac restarts | R | S |
| SD-32 | On System 7 the drive's window says "zero K in disk", and "1,000 MB available" whatever the host has. | **Done**, on System 6 too: the Finder reads the size from the VCB, which the INIT now keeps up to date. (The "plain icon" first noted here was the pattern of an open window: System 7 does show our icon.) | R | S |
| CLP-1 | **The clipboard redesign was lost by accident.** It was finished on 2026-05-10 (`c98a49c`, `7a70d00`). Three hours later `18f46c8`, a logging change, overwrote `clip.c` with an older copy, and `0f455b5` dropped the host half. Causes CLP-2 to CLP-4. | **Done**, with a different guest side: the lost one let a background application overwrite a host copy under MultiFinder. See `CLIPBOARD.md`; `macsrc/tests/clipboard.sh` guards it | R (git) | M |
| CLP-2 | Copying text and an image together from the Mac loses the text: each one replaces the whole host clipboard (`host_pasteboard.cpp:90, 141`). The lost version made two calls too. | **Done.** Staged, then written in one go | C | S |
| CLP-3 | Image changes are missed: only dimensions are compared, in both directions (`extn_clip.cpp:238`, `extn_clip_pict.cpp:127`). | **Done.** Contents are compared | C | S |
| CLP-4 | An app not seen before re-imports the host clipboard over the Mac's, losing styles and private types, because sync state is kept per app. | **Done.** Only host copies are imported. State stays per application, as MultiFinder needs | C | S |
| CLP-5 | Transparent areas of an imported image turn black: alpha is ignored (`pict_convert.cpp:143-189`). | **Done.** Composited over white | C | S |
| CLP-6 | Image copy on a Mac II with System 6 and no 32-Bit QuickDraw crashes ("unimplemented trap" at 256 colours): 8-bit QuickDraw is accepted, then `NewGWorld` is called (`pict.c:23, 125, 280`). | **Done.** Checks for 32-Bit QuickDraw | C | S |
| CLP-7 | On a Plus, the INIT rewrites the scrap inside `WaitNextEvent`, which disturbs the selection in ResEdit's icon editor. Not seen on a Mac II. The new INIT writes the scrap only for a new host copy, so this is probably fixed. **Retest by hand.** | | S | S |

### 4.2 CPU and FPU

`src/cpu/m68k.cpp` unless noted.

| ID | Problem | Effect | Ev. | Size |
|----|---------|--------|:---:|:----:|
| CPU-1 | **X flag is wrong after ASL/ASR** if another flag-setting instruction runs first. The lazy X code reads the wrong operand copies (`:3423-3451`). *Inherited.* | **Done.** Multi-word shifts and arithmetic gave wrong results. ADD, SUB, NEG and the other shifts and rotates were right | R | S |
| CPU-2 | **`BFFFO` returns the wrong bit number** for memory operands at offset 8 or more, and for registers at offset 32 or more (`:7805`). *Inherited.* | **Done.** The result counts from the full offset, as in WinUAE | R | S |
| CPU-3 | **`CMP2`/`CHK2` report in-range values as out of range** when the unsigned range crosses the sign bit (`:7045`). *Inherited.* | **Done.** Caused false bounds exceptions | R | S |
| CPU-4 | **`STOP` raises an illegal-instruction exception** (`:6874`). | **Done.** It now waits for an interrupt. Software using it failed; the 128K to SE FDHD ROMs never use it. The host could also sleep while the guest is stopped | R | M |
| CPU-5 | **`DIVS.W` of 0x80000000 by -1** was undefined behaviour. | **Done** (#112). It ended the emulator on Intel hosts | R | S |
| CPU-6 | `CAS2` long form wrote only words, and loaded the update registers on failure. *Inherited.* | **Done** (#114). Wrong results | R | S |
| CPU-7 | 68020 `MOVEM` with predecrement stored the wrong value for its own address register. | **Done** (#114). Wrong value in memory | R | S |
| CPU-8 | `MOVEC` with an unknown register, and format-2 frames, stacked a wrong address. | **Done** (#115). CPU detection code could fail | R | S |
| CPU-9 | **No bus errors.** Unmapped reads return 0. Address errors are **done** (#48): odd accesses crash on the 68000, odd jumps on every model. Bus errors are **done** on the 68030 ([M68030.md](features/M68030.md)). Not on the 68000 and 68020, where they also exist | Buggy guest software appears to work. The address errors found two such bugs in our own code, in the disk driver and the INIT | C | M |
| ~~CPU-10~~ | ~~**FPU gaps** (`fpu_emdev.h`): no exceptions, no packed decimal, `FSAVE`/`FRESTORE` accept two addressing modes each, 68040 opcodes are accepted.~~ Done; the few differences left are in [FPU.md](features/FPU.md). | Wrong results or F-line exceptions | C | M |
| CPU-11 | **The Mac II uses the times of a 68000**, with no instruction cache. The errors in `LEA`, `PEA`, `MULU` and `MULS` are done (#118). | Timing | C | L |

### 4.3 Devices and machine

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| DEV-1 | **Restart is partial.** Only IWM, SCC, SCSI, the VIAs and Sony are reset. ASC, ADB, video, RTC and mouse keep old state. | **Done.** `Rig::reset()` resets every device, and is the only list: `Rig::start()` (power on and restart) and the RESET instruction both use it. The mouse wrote in memory while the ROM tested it, if it moved during a restart. Left: the video card keeps its size and depth across a restart | C | M |
| DEV-2 | **The clock always starts on 14 March 1990** (`tick_timer.cpp:176`) and gains about 3.5 minutes a day, counting 60 ticks per second instead of 60.147. | **Done.** Host time by default, in the host's time zone; the fixed date is kept for record, verify, traces and scripts. After a pause the guest catches up at 60 times normal speed | C | S |
| DEV-3 | **PRAM is rebuilt at every launch** (`rtc.cpp:136`), so Control Panel settings are lost. | **Done.** One PRAM file per machine: see [PRAM.md](features/PRAM.md) | C | S-M |
| DEV-4 | **Mac II sound is scaled wrongly.** Silence is written as `0x80` instead of `0x8000` (`asc.cpp:634, 685`), and wavetable output is `v >> 2` instead of `v << 6` (`asc.cpp:780`). *Inherited.* This may explain much of the "no sound" in `ROADMAP.md` (S). Mini vMac's setup defaults to 8-bit samples, for which these constants are right; this project uses 16-bit (`-sss 4`), so sound can have worked in stock Mini vMac. | **Done**, and listened to. The wavetable needed `v << 8`: each voice is stored at a quarter of the range. The ROM fades the startup sound with a CPU loop, so it now plays at 1x whatever the speed. Left: the Mac turns the chip off up to 10 ms before the end of some alerts; the emulator fades out instead of clicking | C | S |
| DEV-5 | **Restart ejects every disk**, so a reboot from the UI comes back with none (`main.cpp:77`). | **Done.** The disks stay in. The Finder's own Restart also ejects them, through the driver, so the hard disks go back in when the machine resets (floppies only if there is nothing else, as on a real Mac) | C | S |
| DEV-6 | **DiskCopy 4.2 checksums go stale on quit:** shutdown skips the update (`disk_io.cpp:168`). A stale offset can also overwrite 8 bytes in the boot blocks of a raw image that was inserted but never mounted (`sony.cpp:589`). | **Done.** The checksums are corrected at every [flush](features/COW.md), also after a crash, and the driver doesn't write them any more | C | S |
| DEV-7 | **ROMs are patched without identification.** `ROM_IsValid()` always succeeds (`keyboard_map.cpp:134`), so an unexpected revision is silently corrupted. | Identify by checksum; check the original bytes | C | S-M |
| DEV-8 | **`--slip-redir` listens on every network interface** (`serial_slirp.cpp:384`), exposing the guest to the local network. | **Done.** It listens on 127.0.0.1, unless an address is given | C | S |
| DEV-9 | **The alternate sound buffer is lost** on the 128K to Plus: `#ifdef SoundBuffer` is never defined (`sound.cpp:89`). This is a regression from the reference. | Read `Wire_VIA1_iA3` at run time | C | S |
| DEV-10 | Serial: the PTY is not in raw mode, there is no baud pacing, the network is polled at 60 Hz, and buffers are unbounded. | See section 6 | C | M |
| DEV-11 | Video: palette changes ignore the first and last entries, `SetGamma` does nothing, and host-derived widths can give invalid row sizes (`video.cpp:246, 856, 922`). | Complete the calls; round widths to 32 | C | S-M |
| DEV-12 | Partitioned images: only the first HFS partition is mounted, and sizes overflow from 2 GB (`sony.cpp:391`). | Unsigned maths; check against the file size | C | M |
| DEV-13 | Disk writes were not flushed or synced, and `fclose` errors were ignored. | **Partly done** with [COW files](features/COW.md): errors are reported, and killing the emulator loses nothing. A power cut on the host can still lose recent changes | C | S |
| DEV-14 | **The PowerBook 100 never boots.** The ROM loops forever at `$905402`, waiting for ADB start-up to finish (the Mac SE ROM has the same code, see section 8); `pmu.cpp` has no ADB command. Past that, it would have no disk: the `.Sony` patch is skipped for this model (`rom.cpp:441`), and IWM and SCSI are stubs. *Inherited.* | Hide the model. To support it: PMU ADB commands, then a `.Sony` patch for its ROM | R | S to hide, L to support |
| DEV-15 | **`MacII.ROM` was the ROM of the later Mac II.** Its checksum is `97221136`: the Mac II with the FDHD upgrade, the IIx, the IIcx and the SE/30. The reference setup accepts it for the II, but its first choice is `9779D2C4`, the second ROM of the 800K Mac II. | **Done.** `MacII.ROM` is now `9779D2C4`. The other one is `MacIIFDHD.ROM`, for the new `MacIIFDHD` model, and the IIx, IIcx and SE/30 use it | R | S |
| DEV-16 | SE FDHD: the ROM's own disk driver answers status calls 6 (format list) and 10 (MFM status). The replacement returns `statusErr` for both (`sony.cpp:1391`). | Answer both calls | C | S |
| DEV-17 | Mac II, System 6 without 32-Bit QuickDraw: Monitors offers "Thousands", and choosing it garbles the screen and hangs the Mac. | Plain System 6 stops at 256 colours: direct colour came with 32-Bit QuickDraw (1989), which is built into System 7. **Done.** Our card now hides these modes until 32-Bit QuickDraw is there, as a real one: see [VIDEO.md](features/VIDEO.md#who-chooses-the-colours-and-the-size) | C | S |
| DEV-18 | **The delays the ROM measures at startup were wrong above 1x:** on the Mac II from 8x (so at the default 16x), on the SE and Classic at 32x. The VIA timer stood still during the extra cycles, so the count behind `TimeDBRA` wrapped. SCSI timeouts were over 100 times too long, and the SE took 10 s to boot at 32x instead of 1 s. | **Done.** Timer 2 keeps running until the ROM turns on the 60 Hz interrupt | R | S |
| DEV-19 | **Above 1x, a program that timed a loop could find 0** ([#90](https://github.com/fstark/maxivmac/issues/90)). The VIA timers stood still during the extra CPU time. AppleTalk 58 divides by the result, so an SE or a Mac II stopped with "divide by zero" when AppleTalk started. | **Done.** The timers run through the whole tick, slowed down by the speed | R | S |

#### Device completeness

| Device | State | Missing |
|---|---|---|
| Sony (patched driver) | Good | Format, NDIF/MOOF images, several partitions |
| Classic sound | Good | Alternate buffer (DEV-9) |
| VIA 1 and 2 | Good | Pulse counting, some shift modes |
| Video | Fair | Gamma, full palettes, second card |
| SCC | Fair | Baud rate, modem lines, status interrupts, LocalTalk |
| ADB | Fair | Keyboard LEDs, extended keyboard |
| ASC | Partial | Scaling, reset, stereo |
| RTC and PRAM | Good | |
| FPU | Good | No busy frame, see [FPU.md](features/FPU.md) |
| PMU (PowerBook 100) | Partial | ADB commands, real clock (see DEV-14) |
| SCSI | Partial | CD audio, network card, scanner: see [SCSI.md](features/SCSI.md) |
| IWM | Stub | Real floppy I/O, copy-protected disks |
| PMMU / 68030 | **Done**, for the IIx, IIcx and SE/30: see [M68030.md](features/M68030.md) | Without its caches |

### 4.4 Application and UI

`src/platform/` unless noted.

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| UI-1 | **"Max" speed freezes the app.** It queues 4 billion sub-ticks and runs them all before handling events (`src/core/main.cpp:408-466`). The overlay button, key 9 and `speed = max` all reach it. | **Done.** Each tick may use 12 ms of host time at Max | C | S |
| UI-2 | **Control is mapped to a Mini vMac pseudo-key**, `0x80`, which is masked to `0x00`, the A key (`platform_config.h:9`, `osglu_common.cpp:542`). Right-click sends it too. The documented workaround, Right Option, maps to Option. | **Done.** Control works, and a right-click is a Control-click. `--overlay-key=`, or `overlayKey` in a `.mac` file, frees the left Control key for the guest | C | S |
| UI-3 | **Errors go only to stderr:** missing data folder, invalid `.mac`, failed start, failed disk or shared-folder mount (`app_main.cpp:76-130`). | **Partly done:** a disk that can't be opened, at the start or later, gives a message with the reason. Still to do: the rest, with one `notify()` call feeding toasts and dialogs | C | M |
| UI-4 | **One key can end the session.** After a tap on Ctrl, Q powers off and R restarts without asking, even with disks mounted (`imgui_backend.cpp:70`). | Confirm when disks are mounted | C | S |
| UI-5 | **The open overlay swallows system events**, including window close, focus loss, file drop and key release (`imgui_backend.cpp:308`). | **Done.** Only presses, moves and scrolling are kept from the guest | C | S |
| UI-6 | The mouse button sticks if released outside the guest image (`imgui_backend.cpp:637, 743`). | **Done.** The release is always forwarded | C | S |
| UI-7 | `speed =` in a `.mac` file is ignored when started from the launcher: it is applied before the machine is chosen (`emulator_shell.cpp:201`). | **Done.** Applied when the machine is chosen | C | S |
| UI-8 | `--fullscreen`, `--scale` and the "Slow" background mode do nothing. "Slow" once dropped the Mac to 1x when idle, measured in emulated time; it was removed with the wall-clock check but can come back without it. Its counters (`main.cpp:396-410, 453-458`) and `model_defs.h` fields are now unused. | Implement or remove | C | S |
| UI-9 | **Bad options are accepted.** `--ram=3M` and `--screen=640x480` give broken setups (`config_loader.cpp`). | **Done for `--ram`:** any size works, and what isn't a size is an error. Make `--screen=640x480` an error too, as is now done for an unknown `--model` and `--speed` | C | S |
| UI-10 | File dialog results are handled in SDL's callback, which may be on another thread (`imgui_backend.cpp:1045`). | Post an event to the main loop | S | S |
| UI-11 | The audio ring buffer is shared between threads with `volatile` (`sdl_sound.cpp:51`), and holds about 184 ms before playing. | Atomic single-producer queue | C | M |
| UI-12 | Large machine lists were cut off, and the launcher was mouse-only. | **Done.** The shelves scroll, and the arrows and Return work | C | S |
| UI-13 | Nothing is remembered between runs: scaling, CRT effect, speed, window position. | Settings file | C | M |
| UI-14 | No Forward Delete key, nor the extra `<` `>` key of European keyboards. | Add both mappings | C | S |
| UI-15 | **`--headless` without a model crashes**, with or without a disk (`EmulatorShell::initMachine`). In the GUI, a disk without a model opens the launcher, and choosing a machine then drops the disk (C). `--help`, `README.md` and `BUILDING.md` still say "default: MacII". | **Done.** Clear errors, also for an unknown `--model`. Disks and shared folders from the command line are added after those of the chosen machine | R | S |
| UI-16 | The green zoom button and some guest resolutions (those matching the host's) leave the window at a size that isn't Pixel Perfect. The second case needs a retest. | Snap to the largest multiple that fits the display | C | S |

### 4.5 Debugger and scripting

Scripting (`wait`, `guest`, timeouts) is solid. The classic debugger commands
are weaker than `DEBUGGER.md` claims, mainly because nothing tests them.

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| DBG-1 | **The PC is 2 bytes too high at every instruction stop** (`m68k.cpp:8896`). A breakpoint at `$400` shows `$402` and disassembles the wrong bytes. `info reg` and `x/i pc` use the same value, and `next` steps into calls because it reads the wrong opcode. | **Done.** The address of the instruction about to run is used everywhere | R | S |
| DBG-2 | **Documented memory commands don't work.** `set *(a0 + 4).l = v` writes to the wrong address; `find` rejects its own examples; `(a0).w` conditions never fire (`cmd_memory.cpp`, `cmd_break.cpp`). | **Done.** One expression parser, given the raw text; the documented examples are tests | C | M |
| DBG-3 | **Script errors don't fail the script.** An unknown command prints a message and the run can still exit 0. | **Done.** A command that fails stops the script (exit 1), and the debug client exits 1 | C | S-M |
| DBG-4 | Bad breakpoint conditions are accepted and never fire. | **Done.** Checked when set, including the part after a false comparison | C | S |
| DBG-5 | Watchpoints report an old value of 0, unmasked new values, and longs as two words. | **Done.** Whole old and new values, and the address of the instruction | C | M |
| DBG-6 | Out-of-bounds read for traps that take their selector on the stack, such as SCSIDispatch (`debugger.cpp`, `trapHook`). | **Done.** No more bad read. Breakpoints on those selectors still never fire (DBG-10) | C | S |
| DBG-7 | Examining memory performs real device reads, which can change device state. | **Done.** `PeekMem()`: devices show as `--`, or give an error. Trace dumps still use device reads | C | M |
| DBG-8 | A client disconnect can end the emulator (no SIGPIPE handling), and a client cannot interrupt a running guest. | **Done.** Clients may connect, give commands, `interrupt` and leave while the guest runs | C | S-M |
| DBG-9 | SIGTERM does not stop a headless script that is waiting at the debugger prompt. Seen once; it needed `kill -9`. | **Done.** Signals are handled at the prompt | R | S |
| DBG-10 | **Selectors passed on the stack are read from address 0** (`trap_tracer.cpp:131`): SCSIDispatch, TEDispatch, Shutdown, ScriptUtil. Parameters are then off by the selector's size, and selector 0 can't be told from "none". | **Done.** Selector 0 is told apart from "none" too | C | S |
| DBG-11 | **Event, window and dialog traps decode wrongly.** VAR parameters are pointers pushed by the caller, but `traps.def` lists them as `out` or leaves them out: `GetNextEvent`, `FindWindow`, `DialogSelect`, `GetDItem`, `ModalDialog` and others. | **Done.** `name:&type` in `traps.def` is shown at exit; one-byte values are read from the right half of their word | C | M |
| DBG-12 | **System 7 traps are missing from `traps.def`:** `WaitNextEvent`, `Gestalt`, `OSDispatch`, `AliasDispatch`, `HighLevelFSDispatch`. HFS selectors $10 and $11 are named as file-ID calls but are `PBLockRange` and `PBUnlockRange`. | **Done.** Selectors taken from the THINK C 5 headers | C | S |
| DBG-13 | **`wait text` misses some text:** `TextBox` (its length is a long, read as a word), text over 255 bytes, `SetIText`, `TESetText`, window titles and menu items. | **Done.** Text of up to 4096 bytes, when it is drawn: titles and menu items are seen then, not when a program prepares them | C | S-M |
| DBG-14 | Conditions are ignored on text and screen breakpoints, and ignore counts on screen breakpoints. A reference image of the wrong size never matches, without an error. | **Done.** Every breakpoint fires through the same code; a wrong size is an error | C | S |
| DBG-15 | `guest type` silently drops characters outside ASCII, such as the π in THINK C project names. | **Done.** Option characters are typed; anything else is an error | C | S |
| DBG-16 | Trace filters on a structure field, such as `ioFlFndrInfo`, never match: only the names of the innermost fields are compared (`trap_tracer.cpp:455`). `PBCatMove` uses the wrong record, and `errors.def` has only 17 codes. | Fix the filter; complete the `.def` files | C | S |
| DBG-17 | Mouse moves can be merged across a click, so a fast click-drag may press in the wrong place (`event_queue.cpp:62`). | Merge only with the last event, as `EVENTS.md` says | C | S |
| DBG-18 | `next` over a Toolbox call can stop inside the routine, just before it returns: Pascal routines remove their arguments, and `next` only watches the stack pointer. | **Done.** Waits for the address after the call too | R | S |
| DBG-19 | **`guest launch` hangs the System 7 Finder.** The INIT uses the old `_Launch` parameters, which replace the current application (`init.c`, `PollGuestCmd`). Scripts can open applications by typing their name in the Finder and pressing Cmd-O. | **Done.** Also starts applications beside the current one under MultiFinder, and reports failures | C | S |
| DBG-20 | **Commands to the INIT wait while every application sleeps.** Under MultiFinder an idle application may ask for no event until a key or click, so `guest launch`, `guest exittoshell` and new mounts wait too. | Scripts can send a key first. A VBL task in the INIT could post an event | C | S |
| DBG-21 | `--debugserver` with `--dbg-script` ended the emulator after the script, although clients were to use it. | **Done.** It stays at its prompt; `wait script` tells a client when | R | S |
| DBG-22 | **A guest string could cut an answer of the debug server short:** the bytes that end an answer ($04, $15) can be in it, and what followed was lost without a message. | **Done.** They are shown as dots | R | S |

### 4.6 Tests and CI

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| TST-1 | **CI is off.** The repository variable `CI_ENABLED` has been `false` since 1 June 2026. The `commit-msg` hook in `.githooks/` also adds `[skip ci]` to every commit when it is installed. Linux and Windows are therefore unverified. | **Done.** On since 26 December 2026: Linux, macOS, Windows x64 and ARM ([#61](https://github.com/fstark/maxivmac/pull/61)). It found three bugs. macOS runs on `master` only. Don't install the hook. On Windows, the tests of checkpoints, signals and the debug server are skipped: the emulator can't do them there | R | S |
| TST-2 | **Golden tests ignore device I/O.** A mismatch prints a warning and still passes (`state_recorder.cpp:483`). The checksum also covers 2 bytes of uninitialised padding in `rec` (`:526`): `-Os` gives 0 warnings, `-O2` and `-O3` give 658 to 801 on the same code. | Zero the padding, record again, then make it fatal | R | S |
| TST-3 | **Hardly any CPU tests.** `test/test_cpu.cpp` runs the CPU core on its own, and so far covers shifts, X, `BFFFO`, `CMP2`/`CHK2`, address errors, and one case for the FPU. It also compares the length of every instruction with that of the disassembler, which still lacks the operands of a few 68020 instructions and of the FPU. | Run public 68000 test vectors (such as github.com/TomHarte/ProcessorTests, JSON), with the same setup | C | M |
| TST-4 | **No device tests:** VIA, SCC, Sony, RTC, ADB, ASC, video, interrupt and timer logic. | Start with RTC, VIA and Sony | C | M-L |
| TST-5 | Golden files cover 5 of 11 models and compare registers only. | Add RAM and screen hashes, and the other models | C | S |
| TST-6 | ~~Some tests check a copy of the code: `test_ui.cpp` has its own speed table, different from the real one.~~ | **Done:** they test `core/speed.cpp` | C | S |
| TST-7 | Smoke tests use `\|\| true`, and count missing ROMs or disks as a pass. | Fail or report a skip | C | S |
| TST-8 | Sanitizers are not in CI, though the CMake option now covers `tests` too. Nothing is fuzzed. | Sanitizer job; fuzz AppleDouble, PICT, `.mac` and SLIP | C | S-M |

### 4.7 Build, packaging and repository

| ID | Problem | Fix | Ev. | Size |
|----|---------|-----|:---:|:----:|
| PKG-1 | **Homebrew: ready locally, nothing published.** Done: the recipe (`dist/homebrew/maxivmac.rb`), a 6.6 MB source archive (`.gitattributes`), a Mac II with System 7.1 in `dist/templates`, the right minimum macOS version. Left: a real `brew install` test, a version tag, and the repository `fstark/homebrew-tap`. The System disks we install don't contain the INIT, so the clipboard and shared drives don't work until the user installs it from the Tool Disk | **Decided:** `brew install fstark/tap/maxivmac`, built from source, Apple silicon only (Homebrew dropped Intel); no Apple Developer account, so no signing or notarisation | R | M |
| PKG-2 | No release workflow, although `CICD.md` describes one. No Windows DLL copy, and no Linux desktop file. | Add a tag-triggered release job | C | M |
| PKG-3 | `BUILDING.md` lists MSVC, but the compiler flags are GCC-style with no condition. | Drop the claim or support it | C | S |
| PKG-4 | **The ROM policy contradicts itself.** ROMs are committed (twice: `data/roms/`, `extras/roms/`) and installed; `ROADMAP.md` says users supply them. | **Decided: ship them.** Done: `ROADMAP.md` updated, duplicate set removed | R | S |
| PKG-5 | The System disks in `extras/disks/` are exactly 100 MiB each, GitHub's limit for one file. | **Done:** only those that the app installs for its templates (1.1, 2.0, 3.2, 6.0.8 and 7.1) stay here. The others, and the floppies, are in the `maxivmac-disks` repository | R | S |
| PKG-6 | Leftovers: `foo/`, eight `debug_*.dbg` at the root, `src/resources/`, unbuilt sources (`imgui_main.cpp`, `headless_main.cpp`, `null_keyboard.cpp`), and scripts that need the absent `reference/` folder. | **Done**, except the scripts that need `reference/` | R | S |

---

## 5. Missing features

Ordered by value to users, given the personas in `FEATURES.md`.

| Feature | Why it matters | Depends on | Size |
|---------|----------------|------------|:----:|
| In-app error messages (toasts) | Users can't see why something failed | | M |
| ~~Host clock and saved PRAM~~ done | Correct dates; settings that survive | | S-M |
| Working Mac II sound, volume and mute | Listed as missing in `ROADMAP.md` | DEV-4 | S-M |
| Create, edit and reset machines from the launcher ([#20](https://github.com/fstark/maxivmac/issues/20), [#22](https://github.com/fstark/maxivmac/issues/22), [#23](https://github.com/fstark/maxivmac/issues/23)) | The app can't be configured without a text editor | User machine folder ([#27](https://github.com/fstark/maxivmac/issues/27)) | M-L |
| Return to the launcher | Switching machines means restarting the app | Full reset and teardown | M |
| Saved settings and a configurable overlay key | Daily comfort | | M |
| Downloadable builds | Today, installing means compiling | PKG-1, PKG-2 | M |
| **Save states** | High value for players and for debugging. Headless runs have `checkpoint` and `restore`, which fork the process: gone when the emulator exits, and they rule out threads (only `--time-limit` has one, started again after each fork). Saved states could take over behind the same commands | Device state in objects (section 6) | L |
| SCSI hard disk and CD-ROM | Several volumes, System installers | **Done**, on the command line ([#55](https://github.com/fstark/maxivmac/issues/55)) | L |
| 68030: IIx, IIcx, SE/30 ([#16](https://github.com/fstark/maxivmac/issues/16)) | Models named in the personas (`FEATURES.md`) | **Done**: [M68030.md](features/M68030.md) | L |
| MCP server for the debugger | Specified in `MCP.md`; nothing exists yet | DBG-3, DBG-7, DBG-8 | M |
| Low-memory snapshot as debugger commands (later) | "What changed since I clicked?": copy $000-$FFF, then list the globals that differ, with typed values, or break when one changes. The old graphical debugger had a version of this, but that debugger was unusable and was removed. `info globals` shows no values today | | S-M |
| ~~Audio capture to a file~~ ([#39](https://github.com/fstark/maxivmac/issues/39)) | Makes sound testable. **Done**: `--audio-out`. Its first find: the Mac II startup sound is almost flat | DEV-4 | S-M |
| Classic II ([#12](https://github.com/fstark/maxivmac/issues/12)) | Sound Manager testing | The 68030 is there; its chips are nearly those of the LC | L |
| LocalTalk between instances | Networked games | New SCC packet layer. The old code is in `7618a0d^:src/devices/scc.cpp`, its transports in `origin/reference:src/LTOVRUDP.h` (UDP) and `LTOVRBPF.h` (macOS, needs root) | L |
| Real floppy emulation | Copy-protected disks | Real IWM | L |
| Gamepad, multi-monitor choice, accessibility | Comfort | | M |

**Models:** ~~the original 512K (64 KB ROM) is missing~~. **Done.**

---

## 6. Refactoring

In dependency order. Each step should be useful by itself.

**1. Device state into objects (L).** RTC, SCC, ASC, IWM, SCSI, Sony, ADB and
video keep their state in file statics. VIA, PMU, keyboard and classic sound
already use members and show the target. This is what makes a full reset, unit
tests and save states possible. Do one device at a time, starting with the RTC.

**2. Finish or remove `Rig` (M).** `Rig` holds unused copies of RAM, VRAM, wires
and scheduler, while the live ones are globals. Move the live state in, pass
typed device pointers instead of calling `findDevice<T>()`, and delete the rest.

**3. Clean `scc.cpp`. Done.** The branches that never compiled are gone (2,703
lines to 1,097), as are those in `asc.cpp` and `iwm.cpp`. Rebuild LocalTalk later
as a separate module.

**4. Break the circular layering (M-L).** `src/core/common.h` includes
`platform/platform.h`, and core, devices, storage and debugger all depend on it.
Extract a small host interface (time, audio, input, notifications) that the
platform implements.

**5. Split the large files (M each).**

| File | Lines | Suggested split |
|------|------:|-----------------|
| `cpu/m68k.cpp` | 8,921 | Memory access, integer, 68020, exceptions, main loop. **Only after TST-3.** |
| `core/machine.cpp` | 2,032 | Address map, device dispatch, extensions, logging |
| `platform/imgui_backend.cpp` | 1,533 | Events, overlay state, rendering (`runLoop` is 245 lines) |
| `core/extn_extfs.cpp` | 1,441 | Path resolution, catalog calls, fork calls |

**6. Rework the shared-drive catalog and fork buffers (M).** Index by ID and
parent, derive paths from the parent chain, and buffer each open fork until it is
closed or flushed. This fixes SD-10 and SD-11, and the performance items below.

**7. One error channel.** Replace the 137 `fprintf(stderr)` calls with
`notify()` for users and `DIAG` for developers. Turn `WantAbnormalReports`, now
compiled out, into a run-time diagnostic so unsupported operations become
visible.

---

## 7. Performance

CPU emulation is already fast enough, and its profile is flat. The gains are in
idle use and host integration.

| Item | Current state | Expected gain | Size |
|------|---------------|---------------|:----:|
| ~~Headless loop~~ | ~~Never sleeps; uses a full core~~ | **Done:** it sleeps until the next tick, and `--unthrottled` doesn't wait | S |
| Shared-drive rescans | Whole cache dropped every 120 frames; every text file converted again to get its size | Large with big folders. Cache by date and size, then use file-system events | M |
| Text and resource fork I/O | Every read converts the whole file; every write rewrites it, so copying is quadratic | Large on big files. Buffer per open fork | M |
| Idle guest | No idle detection: the auto-slow code is gone, and `STOP` is not implemented | Lower power use | M |
| File Manager trap logging | Formats every call before checking whether logging is on | Small; trivial fix | S |
| `-O2` with LTO | `-Os` is inherited from the original project | 3-7% measured. Fix TST-2 first | S |
| Per-instruction bookkeeping | Log window, recorder, tracer, PC history and debugger checks on each instruction | About 3% measured for the PC history alone. Use one "attention" flag | M |
| Main loop | Emulation, UI and vsync share one thread. At 60 Hz the Mac's 60.147 Hz can't be met, which probably starves audio (S) | Smoother sound and UI. Pace from audio, then use a separate thread | L |

Not recommended now: a JIT, or specialised opcode handlers. The cost is high, and
speed isn't what users are missing.

---

## 8. Documentation

Finished plans, designs, audits and TODO lists were deleted on 2026-12-25, after
moving what still mattered into the remaining pages. Git history has the rest.

**Still to correct**

| Document | What is wrong |
|----------|---------------|
| `WD_DESIGN.md` | Describes behaviour the code doesn't have (see SD-12) |

**Kept until the shared drive is redesigned:** `SHAREDRIVE_DESIGN.md`,
`HOSTVOLUME_DESIGN.md`, `APPLEDOUBLE_DESIGN.md`, `CACHE_DESIGN.md`, `WD_DESIGN.md`
and `HFS_TRAPS.md`.

**External reference: [mac_rom](https://github.com/jonathanschilling/mac_rom)**

Reverse-engineered, commented source that rebuilds seven ROMs bit for bit. Five of
our files match by MD5: `Mac128K` (its 512K version), `Mac512Ke`, `MacPlus`, `MacSE`
and `SEFDHD`. It does not cover the Classic, PowerBook 100 or Mac II.

- **ROM symbols for the debugger:** `maps/*.lst.txt` lists every label and offset.
- **What the ROM expects** from the VIA, SCC, IWM, SCSI, RTC and ADB, as a basis for
  device tests (TST-4).
- **Names for our patch offsets** in `rom.cpp` and `screen_hack.h`. The `rom.cpp`
  offsets checked for the 128K, Plus, SE and SE FDHD all fall in the expected
  routines.

The instructions are exact, but the comments are interpretation and some are wrong.
It is derived from Apple's code, so consult it, but don't copy it into this repository.

---

## 9. Roadmap

### Current order (agreed 2026-12-25)

The next release is for macOS only, and new features wait until it is out, except
creating and editing machines (added on 2026-12-28). This order takes priority over the
phases below, which still list the items in detail.

1. [x] Make the golden tests trustworthy (TST-2)
2. [x] Delete dead code
3. [x] Clean up the documentation
4. [x] Small bugs: ~~shared drive guards (SD-1, 2, 4, 8, 9, 12, 15, 21)~~ done;
   ~~Max speed, Control key, clock, disks ejected on restart, debugger PC, headless
   crash~~ done; ~~CPU-1 to CPU-4~~ done; ~~clipboard (CLP-1 to CLP-6)~~ done
5. [x] Debugger, scripting and LLM support, so that an agent can use the Mac and
   see what happens without help: ~~errors stop scripts, documented commands work
   (DBG-2 to 5, 7, 14, 15, 18)~~ done; ~~interrupt a running Mac and `guest launch` on
   System 7 (DBG-8, 9, 19)~~ done; ~~list windows, menus and
   buttons, and use them by name (DBG-10 to 13)~~ done; ~~restart
   quickly from a known state (`checkpoint`, `restore`)~~ done
6. [x] ~~Test the shared drive on a Plus and a Mac II with System 6.0.8, 7.0.1, 7.1 and
   7.5.3 (`macsrc/tests/drive.py`)~~ done
7. [x] Rework the shared drive. Decided: keep patching File Manager calls, without the
   File System Manager
   - [x] ~~Protect host files (SD-3, 5, 6, 7, 11, 16, 27)~~ done
   - [x] ~~Make it reliable (SD-10, 13, 14, 23, 24, 30)~~ done
   - [x] ~~Polish on System 7 (SD-32, and SD-18)~~ done
8. [x] ~~Let users create and edit machines (#27, #20, #22, #23): agree on the UI, then on
   the `.mac` format it needs~~ done, see [MACHINES.md](specs/MACHINES.md)
9. [ ] Publish through Homebrew (PKG-1), with errors shown in the app (UI-3), and make the
   README images, which are all missing (`media/MEDIA_NEEDED.md`)

**Ready when:** the Plus and Mac II machines run from the launcher, a user can create
and edit a machine without a text editor, no known bug can damage host files, and
`brew install` gives a working app.

Each phase ends with a check, so it is clear when it is done. Phases 0 and 1 are
mostly small fixes and give the best return.

### Phase 0: Trust the tests

Everything after this depends on being able to change code safely.

- [x] Turn CI on (TST-1) and fix what Linux and Windows report
- [x] Fix the I/O checksum, make mismatches fatal (TST-2). The existing goldens
      were still valid, so nothing was recorded again
- [x] Make script errors fail the script (DBG-3)
- [ ] Make the existing tests stricter (TST-5 to TST-7)
- [ ] Add a sanitizer job (TST-8) and fix the three undefined-behaviour sites
- [ ] Turn the appendix into permanent tests, starting with SD-1 to SD-4

**Done when:** CI is green on three platforms, and a deliberate device bug turns
it red.

### Phase 1: Stop the damage

- [x] Clipboard (CLP-1 to CLP-6)
- [ ] Shared drive: SD-1, SD-2, SD-4, SD-5, SD-6, SD-8, SD-9, SD-21, and lock
      files that can't be converted back (SD-3)
- [x] CPU: CPU-1 to CPU-8, each with a test in `test/test_cpu.cpp`
- [ ] App: Max speed, Control key, quit confirmation, overlay events, mouse
      release, launcher speed, headless crash (UI-1, UI-2, UI-4 to UI-7, UI-15)
- [ ] Errors visible in the app (UI-3)
- [ ] Devices: clock, sound constants, disks kept on restart, ~~checksums~~, local
      port forwards (DEV-2, DEV-4, DEV-5, ~~DEV-6~~, ~~DEV-8~~, DEV-9)
- [x] ~~Full restart through `Rig` (DEV-1)~~ done
- [ ] Disk writes flushed and checked (DEV-13), file dialogs on the main loop (UI-10)
- [ ] Debugger PC and SIGTERM (DBG-1, DBG-9)

**Done when:** no known bug can lose host data, crash or freeze the app.

### Phase 2: A release people can install

- [ ] Self-contained macOS app, Windows ZIP, Linux package (PKG-1, PKG-2)
- [ ] One set of ROMs in the repository, shipped with the app (PKG-4),
      correctly named (DEV-15) and identified at load (DEV-7)
- [ ] Bad options rejected (UI-8, UI-9), PowerBook 100 hidden (DEV-14)
- [ ] Repository and documentation cleanup (PKG-3, PKG-5, PKG-6, section 8)

**Done when:** a tag produces downloads that start on a clean machine of each
platform.

### Phase 3: A complete everyday Mac

- [ ] Saved settings (UI-13). ~~PRAM (DEV-3)~~ done
- [x] ~~User machines, then the launcher's create, edit and reset (#27, #20, #22, #23)~~ done
- [x] ~~Return to the launcher~~ done: it stays open, and each Mac is its own process
- [ ] Shared drive: new catalog and fork buffers, several drives, restart,
      partial paths (SD-7, SD-10 to SD-20, SD-22 to SD-26)
- [ ] Sound: lower latency, volume, thread-safe queue (UI-11)
- [ ] Palettes, partitioned images, serial fidelity (DEV-10 to DEV-12, DEV-16)
- [ ] Missing keys, launcher scrolling (UI-12, UI-14)

**Done when:** a new user can create a machine, share a folder and work for a
week without a text editor or a terminal.

### Phase 4: Clean foundations

- [ ] CPU test vectors (TST-3), then device tests (TST-4)
- [x] FPU gaps (CPU-10)
- [ ] FPU cycle counts (CPU-11)
- [ ] Device state into objects, one device at a time
- [ ] `Rig` finished, `findDevice` gone, `scc.cpp` cleaned
- [ ] Host interface extracted; `m68k.cpp` and `machine.cpp` split
- [ ] Debugger commands rebuilt on one parser, with `peek`: done except DBG-16 and 17

**Done when:** two machines can exist in one process, and every device has a
unit test.

### Phase 5: Beyond Mini vMac

Pick by interest; each item is independent once phase 4 is done.

- [ ] Save states
- [x] Address errors (CPU-9, #48)
- [x] The 68030, with the IIx, IIcx and SE/30 (#16)
- [ ] Bus errors on the 68000 and 68020 (CPU-9)
- [x] SCSI disks and CD-ROM (#55), on the command line
- [ ] MCP server on the debug server
- [ ] Emulation on its own thread
- [ ] LocalTalk, real floppies, Classic II

### Suggested first ten changes

1. Zero the padding in `StateRecorder::ioSlow` and make I/O mismatches fatal
2. Turn CI on
3. No overwrite on create, move or rename (SD-2)
4. Correct SetEOF for text files (SD-1)
5. Bounds check in `WriteResourceFork` (SD-4)
6. Time limit for Max speed (UI-1)
7. `MKC_formac_Control = MKC_Control` (UI-2)
8. ~~X flag, `BFFFO`, `CMP2` (CPU-1 to CPU-3)~~ done
9. Debugger PC (DBG-1)
10. ~~ASC constants, then listen to a Mac II (DEV-4)~~

### Decisions

**Made (2026-12-25)**

- **ROMs:** the app ships them.
- **Mini vMac parity:** no longer a goal. Inherited CPU bugs and cycle counts can
  be fixed freely; record new goldens when they change.
- **Text conversion (SD-3):** you save what you see. Characters MacRoman doesn't
  have (emoji, CJK) show as `?`, and saving the file from the Mac writes `?`. The
  file is not locked. Opening it without saving changes nothing, and line endings
  keep their host form. This replaces an earlier decision to lock such files.

**Open**

- **PowerBook 100 (DEV-14):** hide it until it boots?

---

## 10. What to keep

These parts work well and are good models for the rest:

- **One binary, one table.** `kModelDefs` with compile-time checks, and
  `VIABase` with per-model configuration.
- **Deterministic emulation** with record and verify. It finds regressions in
  seconds.
- **The CPU's basic design:** predecoded opcode table, lazy flags, direct PC
  pointer.
- **Storage layering:** thin guest INIT, extension, `DriveManager`,
  `HostVolume`, AppleDouble library.
- **`.def` files** for traps, types and globals, with the tracer built on them.
- **The script test runner:** isolated folders, polling instead of sleeps,
  screenshots on failure.
- **`PlatformBackend` and `EmulatorShell`**, which let GUI and headless share one
  binary.
- **Disk image locking** and per-user copies of shipped disks.
- **`slip.h`, `SlotROMWriter`, `ui_math`, `machine_picture`:** small, pure and
  easy to test.

---

## Appendix: reproductions

### CPU (CPU-1 to CPU-4)

A ROM image filled with `NOP`: initial SP `$2000` and PC `$400` at address 0, all
exception vectors pointing to a `BRA *` at `$600`, and test code at `$400`. Run
with:

```sh
maxivmac --model=MacPlus --rom=test.ROM --headless --silent \
         --log-start=0 --log-count=20
```

The log prints all registers before each instruction.

| Code | Model | Expected | Actual |
|------|-------|----------|--------|
| `MOVE.L #$80000000,D0; ASL.L #1,D0; MOVE.L D2,D3; ROXL.L #1,D1` (D1, D2 = 0) | Plus | D1 = 1 | D1 = 0 |
| `BFFFO (A0){16:8},D1` on bytes `00 00 01` | II | D1 = 23 | D1 = 7 |
| `CMP2.W (A0),D2; SCS D6`, bounds `$1000`-`$9000`, D2 = `$5000` | II | D6 = 0 | D6 = `$FF` |
| `STOP #$2700` in supervisor mode | Plus | stops | jumps to the exception handler |

### Shared drive (SD-1 to SD-4, SD-10, SD-11)

A small program linked with the real `src/storage/` sources, calling
`HostVolume` directly:

| Steps | Expected | Actual |
|-------|----------|--------|
| Write `café café END` (13 MacRoman bytes) to a text file, then `setEOF(13)` | unchanged | `café café E` |
| List a folder, add `report` on the host, then `createFile("report")` | `dupFNErr` | success, host file now 0 bytes |
| `move("a", sub)` where `sub/a` exists | `dupFNErr` | success, `sub/a` replaced |
| Write 1 byte into a UTF-8 file with an emoji, a kanji and CRLF | other bytes unchanged | `? ?`, LF |
| Rename `p` when `p/q/f` is no longer cached, then list `q` | 1 child | 0 children |
| Two files whose names share the first 31 characters | 2 entries | 1 entry |
| Write 32 bytes to a resource fork at offset `$FFFFFFF0` | error | host process crashes |

### Golden I/O checksum (TST-2)

Same sources and golden files, different optimisation level:

| Build | Plus warnings | II warnings | Result |
|-------|--------------:|------------:|--------|
| `-Os`, or `-O1` with ASan | 0 | 0 | PASS |
| `-O2` | 801 | 658 | PASS |
| `-O3` | 801 | 658 | PASS |

### PowerBook 100 (DEV-14)

`--model=PB100 --headless --speed=32x` with the 6.0.8 disk stays on the grey startup
screen. After 300 and after 400 emulated seconds, the PC and all registers are
identical. The loop is `BTST #5,$15D(A3); BNE`. In the same setup, a Mac SE reaches
the Finder within 20 emulated seconds.

### Debugger PC (DBG-1)

With the Plus test ROM and a script containing `break $400` and `continue`:

```
Breakpoint 1 at $00000400
$00000402: 2700  MOVE.L D0, -(A3)
```

The instruction at `$400` is `46FC 2700`, `MOVE #$2700,SR`.
