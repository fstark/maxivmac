# Intel: what other forks do

What forks of maxivmac have that we don't, what we both did differently, and what is
worth taking. One section per fork; only one has been looked at so far.

---

## matthewdeaves/maxivmac

<https://github.com/matthewdeaves/maxivmac>, looked at on 26 December 2026.

| | |
|---|---|
| Split from us at | `0080ff6` (19 July 2026) |
| Since then | 123 commits on its `master` (`c4a2724`), 79 on ours (`5b91d9d`) |
| Still open there | `council-r4` (their draft PR #12): 98 more commits, up to `e0c9996` (25 December). [What it adds](#the-council-r4-branch) |
| Purpose | Testing 68k network software (PeerTalk, BomberTalk) on an emulated SE before a real one |
| License | GPL-2.0, like ours |

**How this was checked.** By reading their code, documents and history, comparing with
our `master`, and trying cherry-picks in a scratch copy. Nothing from the fork was
compiled or run: test results below are what the fork reports. For `council-r4`, every
commit message was read, and the changes to shared code; not the tests, the scripts or most
of `ethhub`. Faults listed as ours were found in our own code, and some also reproduced with
our own build: the text says which.

### Summary

1. **They wrote the SCSI bus, not SCSI disks.** The NCR 5380 is properly modelled, with a
   clean interface for devices. The only device is a DaynaPORT Ethernet adapter. There is
   no hard disk, no CD-ROM, and nothing on the Mac II.
2. **It is a good start for our SCSI work.** The eight commits of the bus apply to our
   `master` without a conflict. A disk would be one new class.
3. **Ethernet: opposite choices.** They emulate a real adapter with its real driver; we
   have our own driver. Each covers something the other can't.
4. **We fixed many of the same bugs separately.** 19 more are now fixed after reading
   their work, and 13 remain: see [Fixes: list and plan](#fixes-list-and-plan).
5. **Take pieces, don't merge.** A full merge conflicts in 43 files, about half of them in
   the debugger and scripts, which both sides rewrote.

---

### SCSI

#### What they built

```
CPU -> SCSIDevice (scsi.cpp)        address decoding, owns the targets
         -> Ncr5380 (ncr5380.cpp)   registers, phases, handshake, pseudo-DMA, IRQ/DRQ
              -> ScsiTarget         one class per device: gets commands, returns data
```

| File in the fork | Lines | Role |
|---|---:|---|
| `src/devices/ncr5380.{h,cpp}` | 657 | The chip and the bus. Depends on nothing else in the emulator |
| `src/devices/scsi_target.h` | 61 | The interface a device implements |
| `src/devices/scsi_addr.h` | 26 | Address to register, and the pseudo-DMA line |
| `src/devices/scsi_daynaport.{h,cpp}` | 504 | The Ethernet adapter |
| `test/test_ncr5380.cpp` | 572 | 37 tests, driving the registers as a Mac driver does |
| `docs/features/SCSI.md`, `SCSI_DESIGN.md` | | Behaviour, design, open questions |

The parts worth knowing:

- **The interface is small.** A target receives a whole command and answers with a step:
  send this data, receive that much data, or finish with this status. It never sees
  phases or handshakes. That suits a disk well.
- **Without a target, nothing changes.** The old stub still answers, bit for bit, so
  the goldens don't move. The real bus starts when the first target is attached.
- **Covered:** arbitration, selection of IDs 0 to 6, IDENTIFY, ABORT, BUS DEVICE RESET,
  manual handshake, pseudo-DMA, phase-mismatch and busy interrupts.
- **Not covered:** disconnect and reselect, parity, target mode. Fine for a single Mac.
- **`--diag=scsi`** shows every command a target receives.

They report that the real Dayna driver works with it on a Plus and an SE with
System 6.0.8, so the bus has run real Mac code, not only unit tests.

#### What is missing for disks

| Missing | Note |
|---|---|
| The disk itself | INQUIRY, TEST UNIT READY, REQUEST SENSE, READ and WRITE (6 and 10), READ CAPACITY, MODE SENSE, FORMAT UNIT |
| CD-ROM | 2048-byte blocks, READ TOC, ejecting, and a driver in the guest |
| Mac II | Their pseudo-DMA is only decoded on compact Macs, and `--scsiN` is refused on the Mac II. The interrupt lines to VIA2 are written but untested. Their issue #2 |
| Booting | They never boot from SCSI. The disk still comes from the patched `.Sony` driver |
| Options | `--scsiN=` only knows `daynaport` and `none` |

#### To check when we use it

- **Word and long accesses.** `MMDV_Access()` rejects any SCSI access that is not a byte,
  and they didn't change that. Check how each ROM transfers blocks, first on the Mac II.
- **Mac II addresses.** The Mac II has separate address ranges for pseudo-DMA. We map only
  the registers, at `+0x10000`. Take the ranges from Apple's hardware documentation.
- **End of a transfer.** They set the "end of DMA" bit on a phase mismatch; the data sheet
  ties it to another signal. They list this as an open question.
- **`$0B22`.** On a bus reset, the chip code sets a bit in the Mac's low memory. This is an
  old Mini vMac trick to help the stub. With real targets it may be wrong or useless.
- **Speed.** Their bus answers instantly. Our `--disk-cost` should apply to SCSI disks too.

#### What we already have that helps

- **Timeouts are right above 1x.** `9185802` (DEV-18) corrected the delays the ROM measures
  at startup. Before, SCSI timeouts were over 100 times too long on a Mac II at 16x. The
  fork doesn't have this fix.
- **`imgutil` writes partitioned images** with Apple's SCSI driver (`Apple_Driver43`), so
  test disks are easy to make. See [IMGUTIL.md](IMGUTIL.md).
- **Checkpoints and `guest` commands** make boot and Finder tests short to write.

#### Suggested path

1. Cherry-pick the bus, in this order: `cf3a189`, `7787ffe`, `8bca666`, `184c627`,
   `2be7e8e`, `8e1bc71`, `6c28f15`, `12e627e`. All apply cleanly to `5b91d9d`: 13 files,
   1559 lines added, 122 removed. Then build and run the goldens, which should not change.
2. Port by hand two later fixes from `council-r4`; they conflict as they are. `412d56e`: a
   bus reset clears the chip's registers. `9d2c52f`: the bus is freed when the selected
   target is removed. Or copy the chip's files and tests from `council-r4` as they are:
   the old stub is in its own file there, and the tests cover more limits (`b0ef315`).
3. Write `ScsiDisk`, and boot a Plus from an `imgutil` image. Create and attach it in
   `emulator_shell.cpp`; their version is in `717c36d`.
4. Do the Mac II next: it is one of our two main models. No fork of Mini vMac that we know
   of has done it, but Snow and MAME have: see [SCSI.md](features/SCSI.md#mac-ii).
5. CD-ROM last.

Keep the authorship when picking: the commits credit Matthew Deaves, and the chip file
credits Philip Cummins and Yoav Shadmi.

---

### Ethernet

Both sides added Ethernet over libslirp, without knowing about each other.

| | Fork | Us |
|---|---|---|
| Method | DaynaPORT on the SCSI bus | Our own `.ENET0` driver, with registers in the emulator |
| Option | `--scsi4=daynaport --eth=slirp` | `--ethernet` |
| In the guest | Dayna's installer and driver | `maxivmac Ethernet` extension |
| Models | Plus, SE; Classic expected; no Mac II | Mac II and Plus tested |
| System tested | 6.0.8 | 7.0.1 |
| Receiving | The driver polls, about every 10 ms | Interrupt |
| AppleTalk (EtherTalk) | Yes | No: multicast is not supported |
| Several Macs on one network | Yes, through `ethhub` | No: each has its own network, and all have the same address |
| Same disk works on real hardware | Yes, with a real or emulated DaynaPORT | No: the driver only works in maxivmac |
| Tested with | Ping; TCP with their own programs | Ping, UDP, Netscape 2.01 |

**Same discovery on both sides:** MacTCP misses an answer that arrives before the call that
sent the question ends. They hold frames for 10 ms (`--eth-latency`) and measured that
4 ms was not enough. We hold them 1 to 2 ms, which works with our interrupt.

**Our driver stays the simple choice.** Theirs matters in two cases: EtherTalk, and
preparing a disk for a real Mac, which is the need of Beatrix in
[NETWORKING.md](features/NETWORKING.md). Once the SCSI bus is in, the DaynaPORT is cheap to
add: its commits also apply cleanly, except those that rework libslirp, where our
`SlirpNet` does the same job.

**AppleTalk above 1x.** On their SE, starting AppleTalk on the DaynaPORT stops with "divide
by zero" unless `--speed=0`. It measures the CPU against a timer that stands still during
our extra cycles. DEV-18 only covers startup, so we would probably see this too.

**Access to the host, on both sides.** From the Mac, `10.0.2.2` is the host's own
`127.0.0.1`, so programs in the Mac can reach services meant to be private to the host. It
is also how the Mac talks to the host at all. They document it and leave it so; we should
say it in [NETWORKING.md](features/NETWORKING.md).

#### `ethhub`: several Macs on one network

A separate C program (1900 lines) that links emulators over UDP, one Ethernet frame per
packet. It can also record traffic for Wireshark, link to other hubs, and connect to a
Linux network. A large part of it is protection against hostile clients, which we would not
need on one computer.

We have nothing like it. It would give networked games and AppleShare between two emulated
Macs, which our roadmap only considers through LocalTalk. It needs a different hardware
address for each Mac.

---

### Features we don't have

| Feature | What it does | Worth it? |
|---|---|---|
| `--report-odd-access` (`79a9dd8`) | Reports word and long accesses at odd addresses, which crash a real 68000. Once per place in the program | **No longer needed.** Our 68000 now raises the address error, and the debugger stops on it (#48) |
| `--disk-snapshot` (`1bf0187`) | Works on a temporary copy of each disk; the original is never written | **Yes.** Our `checkpoint` also leaves the images alone, but only with `--headless` and from the first checkpoint on |
| `wait text ... recent` | Also matches text drawn just before the command | **Maybe.** Avoids a race in scripts. `guest screen` covers part of it |
| `if text ... then ... else` | Branches on what was drawn recently | **Maybe.** Useful for optional dialogs |
| `on text ... do` | Runs a command each time a text is drawn | No. `break text` with `commands` does this |
| Failure context | A failed script shows its last ten drawn texts | **Maybe.** Saves a second run |
| Static analysis (`tools/static-analysis.sh`) | clang-tidy, cppcheck and others; old findings are listed and may only decrease | Later, with CI (TST-1) |
| Mutation tests (`council-r4`) | Breaks the code on purpose to see if a test notices | Later |
| Windows check in Docker | Cross-compiles for Windows from another system | When Windows is back on the roadmap |
| Tests in containers (`test/e2e/`) | A Mac and a Linux program play a network game together | No, specific to their programs |

### Fixes: list and plan

Every fix in the fork is in one of four lists: done from it, [to do](#to-do),
[done on both sides](#done-on-both-sides), or [not for us](#fixes-that-dont-concern-us).

Each line is one commit. When one lands, move it to "Done" with its commit.

#### Done

Each has tests, except the `--help` one and the trap table, which was checked against Apple's
headers. All were written for our code, with the fork's fix as a reference.

| Fault | Our commit | Their fix |
|---|---|---|
| Clipboard: a picture or text with wrong sizes made the emulator read past its buffers, or stop | `a8e870c` | `726209c` |
| `--record`, `--verify`, `--trace` and `--trace-cpu` did nothing beside a `.mac` file or with the launcher | `bc5e6e5` | `0ce4317` |
| A recording was marked as speed 4 whatever its speed, and `--verify` then failed on it | `1a2997e` | `0ce4317` |
| `--trace` with `--trace-cpu`, or `--record` with `--verify`: the second was dropped | `b409769` | `0ce4317` |
| A trace file that can't be written went to stderr | `4e4ef78` | `3fbacc5` |
| `--help` gave the wrong recording defaults | `edcdfa0` | `3fbacc5` |
| A missing ROM gave no message, and a script ended with status 0 | `557c0c0` | `25177fd` |
| A missing disk was not named, and a script ended with status 0 | `0f5da23` | `25177fd` |
| A `.mac` file with a disk name that is too long stopped the emulator with an uncaught exception | `ae27f58` | `ec55974` |
| `--rom`, `--speed` and `--ram` were ignored beside a `.mac` file: the command line now wins | `5b33021` | `6137c18` refuses them |
| Forwarded ports were open to the whole local network (DEV-8): now 127.0.0.1 unless an address is given | `91bc73c` | `0df9021`, `b26aa82`; `--slip-redir` stays open there |
| Tracer: 47 traps didn't match Apple's headers | `63d09f3` | `749e24f`, 46 entries |
| Tracer: a `Rect` parameter was read as 8 bytes on the stack, not as an address. 74 traps have one | `3245fa4` | `749e24f` |
| `wait text` and `guest showtext` got `$8002CE50 "Special"` instead of `Special`, so a pattern could match the address | `79d18f8` | `9698405` |
| Numbers lost their high digits: `print 0x100000004` showed 4 | `16645ac` | `5a0e3d0`, `088702e` |
| Very long times wrapped round to another time | `f5922c2` | `5a0e3d0`, `e6424bd`, `386cab4` |
| `wait for 0s` never ended | `2752f0d` | `21390f6` |
| `exit 300` exited with 44: only 0 to 255 now | `3b80676` | `b97fde0` |
| Every failure exited with 1: wrong option 2, could not start 3, `wait` timed out 4 | `14766af` | `2c7d6e7`, same numbers |

#### To do

In the order I suggest. "Seen" means reproduced with our own build; the others come from
reading our code. **Pick** means `git cherry-pick` applies cleanly to `edcdfa0`; it was not
compiled. **Port** means doing the same by hand, because the code around it differs too much.

*Start-up: what was asked for must happen, or stop the program*

| # | Fault | Seen | Where | Plan |
|---|---|:---:|---|---|
| 5 | `--speed`, `--scale`, `--ram` and `--screen` accept wrong values (UI-9) | | `config_loader.cpp` | Port `b111c22` for the numbers. Their single table of options (`5ba5730`) cures 4 and 5 at the root, but is a larger change |

*Network*

| # | Fault | Seen | Where | Plan |
|---|---|:---:|---|---|
| 7 | libslirp's timers are stored but never fired. Only IPv6 is known to use them | | `slirp_net.cpp:42` | Port `f98828d` with `8e1192a` |
| 8 | A SLIP frame that never ends grows without limit | | `slip.h` | **Pick** `b3447ff`, then port `06ddd9b` (an escape cut off by the end of its frame) |

*Debugger and scripts*

| # | Fault | Seen | Where | Plan |
|---|---|:---:|---|---|
| 9 | A long answer of the debug server can be cut short: `send()` is called once | | `dbg_io.cpp:227, 304, 352` | Port `4ab0a41` |
| 10 | Other users of the computer may reach the debug socket, depending on the umask | | `dbg_io.cpp:405` | **Pick** `3f5807c` |
| 23 | The tracer and `wait text` can read a device through a bad address, which can change its state. `x` already refuses | | `trap_tracer.cpp` | Port that part of `749e24f` |

*Small ones*

| # | Fault | Seen | Where | Plan |
|---|---|:---:|---|---|
| 22 | Disk Copy 4.2 images keep an old checksum if the emulator quits before the Mac is shut down (DEV-6) | | `disk_io.cpp`, `sony.cpp` | Write. See `b12cff3`, of 26 December |
| 16 | Log formats from the Mac go to `snprintf` unchecked: odd ones are undefined, a huge width is slow | | `extn_clip.cpp:127` | **Pick** `c723270` (the width), then port `6b0af44` (the rest) |
| 17 | Icon tool: a damaged resource fork can pass a size check by overflow, or name the same bytes thousands of times | | `resource_fork.cpp:21` | Port `0beb897` and `ecfc4f7` |
| 18 | `ROL.L` by 1 shifts into the sign bit: undefined in C++, right in practice | | `m68k.cpp:5621` | **Pick** `c2e3e47` |
| 19 | `HostVolume::sidecarMode_` is never read, and stops the Windows ARM build | | `host_volume.h:433` | Write: remove the field. See `276fb5a` |
| 20 | `<array>` and `<cerrno>` are used without being included, in three files | | `host_volume.cpp`, `guest_screen.cpp`, `serial_pty.h` | Write. See `5b3e549` |
| 21 | The build needs `xxd` | | `CMakeLists.txt:405` | **Pick** `0c54e8f` |

Two more need work rather than a fix, and belong with TST-1: the sanitizer build under GCC
(`e8ffe24`; ours was only tried with Clang), and time limits for every CI job (`7162067`).

When picking, keep the author. When porting, name their commit in the message.

#### Fixes that don't concern us

These repair code we don't have, or that is specific to them.

| Subject | Commits |
|---|---|
| SCSI bus. Take them with it: see [Suggested path](#suggested-path) | `412d56e`, `9d2c52f` |
| DaynaPORT and its Ethernet options | `04eb378`, `1339dbf`, `f90637a`, `7b4889d`, `52ef509`, `a43f63a`, `b4729ec`, `ccdd4f6` |
| `--report-odd-access` (not needed, see #48) and `--disk-snapshot` (take them with the feature) | `50b6b57`, `bd920ca`, `d5a0a79`, `4931e7f` |
| `ethhub` and its tests | `2646e94`, `33f911b`, `9e3a908`, `a4d56e2`, `242bce1`, `1869296`, `946b0d7`, `6bf963a`, `6655453` |
| Script commands only they have, such as `if` | `85c07d1` |
| Their debug server's messages without a client; ours are kept for the next one | `f54f269` |
| Order in which the SLIP stack is taken down; ours looks right already, from reading | `8edea8c` |
| Their smoke test removed other programs' sockets; ours removes its own | `d6cf91b` |
| `Color TV?.png`, which Windows can't check out; we don't have this file | `dd9209c` |
| Windows and macOS build repairs of their own code | `21bbb53`, `a82b5e9`, `e0c9996` |
| Their static analysis, containers and network test tools | `b6166ab`, `db56e39`, `1c73068`, `3dcea6b`, `ce6d92d` |

#### Done on both sides

Nothing to take here, but it confirms the bugs were real.

| Problem | Us | Fork |
|---|---|---|
| X flag wrong after `ASL` and `ASR` | `98228b7`, with CPU tests | `c2e3e47`, tested only on `council-r4` |
| No disk after Restart | Disks stay in; hard disks return after the Finder's Restart | The startup disks are inserted again, on all models (`794c991`, `55fc904`) |
| Crash with `--headless` and no model | Fixed | Exits with an error (`f4d4aed`) |
| `data/` found only from the current directory | Looks next to the program | The same, plus the source folder and a variable (`0689553`) |
| Script times and `set default-timeout` | Fixed; no limit by default | Fixed; 60 s by default (`58b540b`) |
| Script errors ignored | Stops | Stops (`b6e99bb`) |
| A script left unfinished when the Mac switches off | Fails | Fails, only on `council-r4` (`2c7d6e7`, `21390f6`) |
| Key presses too short for games | Held 100 ms | Held one tick (`fcc40ca`), or two on `council-r4` (`3e3a2e4`) |
| Mouse: click, drag, press, release | `guest click`, `guest drag`, ... | `click`, `drag`, ... (`c38d8a1`) |
| Bad read for traps such as SCSIDispatch | Fixed, and breakpoints told apart | Fixed (`b35cf16`) |
| A debug client that leaves ends the emulator | Fixed | Fixed (`3f5807c`) |
| Guest asks for a huge file transfer | Refused above 128 MB | Shortened to 64 MB (`4f87172`) |
| Damaged AppleDouble files | Checked | Checked (`0beb897`) |
| Sanitizer covers the unit tests | Yes | Yes, every program (`8d32e8c`) |
| Shared drive: a write far past the end corrupts memory | Refused | Refused, only on `council-r4` (`3a5c4a0`) |
| Shared drive: removing a folder can remove its neighbour | Fixed | Fixed, only on `council-r4` (`3a5c4a0`) |
| Shared drive: opening the made-up `Icon` file crashes | Fixed | Fixed, only on `council-r4` (`3a5c4a0`) |
| Only the first command of a breakpoint runs | Fixed | Fixed, only on `council-r4` (`7f5b87a`) |
| Golden checksum includes unset bytes | Fixed, and differences now fail the test | Bytes fixed (`c44736e`, `6ece2d1`); still a warning |
| `--speed=max` never ends a tick | Fixed, still as fast as possible | `max` now means 32x (`b120330`) |

**Scripts are not compatible.** Their commands have no `guest` prefix, and default
timeouts differ. Their `.dbg` files need changes to run here.

### The `council-r4` branch

98 commits on 24 and 25 December, with a clear aim: a run without a person watching must fail when
something went wrong. No new hardware: no SCSI disk, no Mac II. By subject:

| Subject | What it does | For us |
|---|---|---|
| Options | A missing or misspelt option, file or ROM stops the program and is named | See [To do](#to-do), 1 to 5 |
| Exit codes | 0 done, 1 script failed, 2 wrong option or command, 3 could not start, 4 a `wait` timed out | Done, with the same numbers: `14766af` |
| Scripts | Errors name file, line and command. A script left unfinished fails | We do most of it (DBG-3) |
| Bounds | Sizes from the Mac are checked in the shared drive, clipboard and log | Drive and clipboard done here, log not |
| SCSI, Ethernet | Reset clears everything; the chip and its old stub are separate files | Take with the bus |
| `ethhub` | Fixes, and its tests rewritten in C | Only if we take it |
| Tests | Every command in the documents is run; the unit tests have time limits | **Good idea** for `SCRIPTING.md` and `--help` |
| Code health | `health` limits function length, complexity and repeats, and old excesses may only shrink. `mutants` plants faults: 91 % of those in their own code are caught, they report | Later |
| CI | Adds a sanitizer run, the health check and time limits | When CI is back (TST-1) |

**Don't take the branch as a whole.** It rewrites the option, script and debugger code that
we rewrote too. It is also a draft, and they say its last full check came before two small
refactorings.

### Where we are ahead

Not in the fork: the reworked shared drive, clipboard for text and images, checkpoints,
`guest screen` and use of the Mac by name, `--unthrottled`, `--time-limit`, `--disk-cost`,
`--audio-out`, the launcher's machine pictures, the Homebrew recipe, `STOP`, `BFFFO` and
`CMP2` corrections, and goldens that fail on a device difference.

### Worth reading there

- `docs/FINDINGS.md`: a numbered log of each bug, its cause and what remains unknown. It
  includes what the real Dayna driver sends (F7, F8).
- `docs/features/REAL_HARDWARE_SE.md`: emulator and real adapter compared. Claims about
  real hardware are marked as unverified.
- Their issues #2 (SCSI on the Mac II) and #3 (a trace from a real DaynaPORT).

### Next steps for us

1. Take the SCSI bus when SCSI work starts, as described above.
2. Take `--disk-snapshot`, or do our own. It doesn't need the rest of the fork, but
   conflicts in the option and disk code, so port it by hand.
3. Work through the [fixes to do](#to-do), in order.
4. Tell Matthew Deaves before starting SCSI disks or the Mac II, to avoid doing it twice.
   The only pull request from there to us, #2, was closed within a minute of being opened,
   without a merge.
