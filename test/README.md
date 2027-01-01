# Tests

| What | How to run | Time |
|------|------------|------|
| Unit tests (doctest) | `./bld/macos/tests` | ~1 s |
| CPU core tests, without a ROM or devices (doctest) | `./bld/macos/cpu_tests` | ~1 s |
| The Egret of the LC, with a VIA and no Mac (doctest) | `./bld/macos/egret_tests` | < 1 s |
| The power manager of the PowerBook 100, the same way (doctest) | `./bld/macos/pmu_tests` | < 1 s |
| Golden-file non-regression | `./test/verify.sh` | ~2 s |
| Debugger smoke tests (prompt and debug server) | `bash test/debugger_smoke.sh` | ~5 s |
| Script integration tests | `sh test/run_script_tests.sh` | ~40 s |
| Network tests with Apple's MacTCP, not in CI | `python3 test/net/ping.py` | ~60 s |
| 32-bit addressing with MODE32, not in CI | `python3 test/mode32.py` | ~60 s |

`ctest --test-dir bld/macos` runs the unit, CPU, Egret and power manager tests and, on macOS and Linux,
the golden, smoke and script tests.  Add `-j4` to run the small ones side by side.

## Script integration tests

`test/run_script_tests.sh [maxivmac]` boots `extras/disks/6.0.8.hfs`
headless and drives it with the `.dbg` scripts in `test/scripts/`: boot
on a Plus and a Mac II, the CPU speed the ROM measures at each `--speed`, timeouts and durations, errors that must stop the
script, scripts that call scripts, breakpoint commands in a script, screen matching, choosing a menu item with `guest drag`, finding
the data directory (and `--datadir`), virtual memory, restarting from the Finder and with
`guest reset`, `guest clipboard`, Max speed, `--unthrottled`, `set unthrottled`, `info time`, sound recording, `--disk-cost`, the host clock, the watchdog signals, `--time-limit`, and disks: locking, `kill -9` while
the Mac writes, every way out of the emulator, and images that changed after a crash.  Each test runs in its own temporary directory, from a
different current directory, so script-relative paths are checked too.
Each has its own user data folder.

Most tests run with `--unthrottled`: the Mac runs at 1×, and nothing waits for real
time.  Use `emu_real` in a test that needs real time, or 16×, the default speed of
users: the boot of each model, restarting, typing, and what other programs do to a
running emulator.

The tests run in parallel, one per CPU; `JOBS=1`
runs them one at a time.
`KEEP=1` keeps the work directory (screenshots, logs) for inspection.

After the path of maxivmac, name the tests to run only these, such as `error-point`, or `'*-SE30*'` in
quotes for all those of a Mac. A name that matches no test is an error.

The report shows the time of each test, which depends on what else is running, and the
slowest ones.

## Network tests

`test/net/ping.py` pings the host with MacTCP Ping, through our Ethernet driver, the DaynaPORT and
SLIP, on a Plus with 6.0.8, and a Mac II, a IIx, an SE/30 and an LC with 7.1.  Each one starts from a clean System: the test
installs the software and configures MacTCP in the Mac, as a user would.

Run it before merging a change to the network.  The software isn't ours, so it comes from
[maxivmac-disks](https://github.com/fstark/maxivmac-disks), in `~/Development/maxivmac-disks` or
`$MAXIVMAC_DISKS`.  Without it, the test says `SKIPPED` and ends with the code 77.

It needs a build with libslirp, and hfsutils.  `--only slip` runs some of them, and `--keep` keeps
the disks, logs and screenshots.

## 32-bit addressing

`test/mode32.py` installs MODE32 in System 7.1, and turns on 32-bit addressing. Then it starts the II FDHD, the IIx, the IIcx and
the SE/30 with 2 and 32 MB, and tries virtual memory on those that have an MMU. Run it before merging a change to the 68030, to the
memory map of the Mac II, or to the disk driver. It needs maxivmac-disks too, and hfsutils.

# Non-Regression Tests

Binary golden-file tests that verify the emulator produces identical CPU state
and identical device I/O across builds.  Each `.golden` file contains compact snapshots (CPU registers
and an I/O checksum every 10K instructions for 30M instructions) recorded against a specific
model, ROM and disk combination.

## Prerequisites

- The emulator must be built: `cmake --build --preset macos`
- ROMs must exist in `data/roms/` (one per model)
- The reference disk `extras/disks/6.0.8.hfs` must exist

## Quick Start

```sh
./test/verify.sh           # verify all models
./test/record.sh           # re-record all models
./test/record.sh Plus      # re-record one model
```

`verify.sh` discovers all `test/*.golden` files, copies a fresh `6.0.8.hfs`
for each run, and reports PASS/FAIL per model (exit nonzero on any failure).
All models run at once.  Pass model names to verify only some of them.

`record.sh` re-records golden files for the models listed in the script
(currently Plus, SE, II, II FDHD, IIx, IIcx, SE/30, Classic and 512Ke).  Pass model names as arguments to record specific ones.

## Golden File Naming

Golden files are named `<MODEL>.golden` where `<MODEL>` is the canonical
model name (= ROM base name), matching the `--model=` CLI argument:

| File | `--model=` | ROM |
|------|-----------|-----|
| `MacPlus.golden` | `MacPlus` | `data/roms/MacPlus.ROM` |
| `MacII.golden` | `MacII` | `data/roms/MacII.ROM` |
| `MacIIFDHD.golden` | `MacIIFDHD` | `data/roms/MacIIFDHD.ROM` |
| `MacIIx.golden`, `MacIIcx.golden`, `MacSE30.golden` | the same | `data/roms/MacIIFDHD.ROM` too: see `rom_of` in both scripts |

To add a new model:

1. Add it to the `ALL_MODELS` list in `record.sh`
2. Run `./test/record.sh <MODEL>`
3. Verify: `./test/verify.sh`

## Recording Options

| Flag | Default | Purpose |
|------|---------|---------|
| `--record=PATH` | — | Record golden file |
| `--verify=PATH` | — | Verify against golden file (exit 0=pass) |
| `--snapshot-interval=N` | 10000 | Instructions between snapshots |
| `--max-instructions=N` | 30000000 | Total instruction budget (record/verify only) |

These work with `--model` and with a `.mac` file.  A golden file also stores
the speed, RAM and screen size of the recording, and `--verify` uses those,
whatever the command line or the `.mac` file says.

## How It Works

The `StateRecorder` (`src/core/state_recorder.hpp`) captures a fixed-size
snapshot of CPU state (PC, SR, D0–D7, SP) plus a rolling CRC32 of all I/O
operations at regular intervals.  The golden file header includes MD5
hashes of the ROM and disk image, so misconfigured runs are caught
immediately.

On verify, any mismatch, in the CPU state or in the I/O checksum, prints a field-by-field diff and exits nonzero.
Use `--log-start=N --log-count=M` to get a full text trace around the
divergence point for debugging.

## Event Queue Coverage

Golden tests implicitly validate event queue delivery — keyboard and mouse
input during boot affects the state recorder's I/O CRC output.  The event
queue refactor (`src/platform/common/event_queue.h`) was validated by
confirming all the golden files of the time pass unchanged.
