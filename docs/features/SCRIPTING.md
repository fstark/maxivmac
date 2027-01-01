# Scripting

New debugger commands that let you drive the guest Mac — type text,
press keys, wait for things to appear on screen, take screenshots,
launch apps, and shut down.  These compose freely with existing
debugger commands (breakpoints, tracing, memory inspection), so you
can instrument a scripted run.

Commands that act on the guest take the `guest` prefix (`guest type`,
`guest key`, `guest screenshot`, …).  Those that ask the guest to do
something (`guest launch`, `guest exittoshell`, `guest shutdown`)
require the SharedDrive INIT to be loaded in the guest.

## Core model

Scripting is built on two existing debugger concepts:

1. **Breakpoints** — extended with new condition types (text match,
   screen match, power-off).
2. **Script suspension** — when a script hits `wait` or `continue`,
   execution suspends; the remaining lines resume automatically when
   the debugger next stops.

`wait` is sugar for: create a temporary breakpoint + continue.  When
the breakpoint fires, the temp BP is deleted and the script resumes
at the next line.  This means `wait` composes with all existing
breakpoint features (conditions, ignore counts, attached commands).

## Invocation

Scripts are regular `.dbg` files, run with existing flags:

```sh
maxivmac --headless --dbg-script=build.dbg boot.hfs          # no window
maxivmac --debugger --dbg-script=build.dbg boot.hfs          # visible window, drops to prompt on finish
```

`--headless` runs without a display window.  If any command fails (an unknown
name, a wrong argument, a timeout, an explicit `fail`…), the emulator prints the error
with the script line number, saves a screenshot, and exits with an error status.
It also fails if the emulator quits before the script's end, or if the Mac makes an
address error (see DEBUGGER.md to allow it).  With a prompt to
return to (`--debugger`, `--debugserver`) the script stops there instead.  See
"Errors" in DEBUGGER.md.

**Exit status.** It says what went wrong, with or without a script:

| Status | Meaning |
|---|---|
| 0 | Everything was done |
| 1 | The script failed, or `--verify` found a difference |
| 2 | The command line is wrong |
| 3 | The emulator could not start: a ROM, a disk or another file can't be used, or an option doesn't suit this Mac |
| 4 | A `wait` timed out |
| 124 | `--time-limit` was reached |
| 143 | Stopped by `SIGTERM` (129: `SIGHUP`, 130: `SIGINT`) |

`exit 10` in a script gives its own, up to 255.

**Speed.** By default a script runs at 16×: quick, but the Mac gets 16 times
its normal CPU time per tick, so nothing about timing or performance can be
tested.  With `--headless --unthrottled` it runs at 1×, one tick after the
other without waiting for real time: the result is the same as with
`--speed=1x`, about 20 times sooner.  What depends on the outside world (`slip`,
`pty`) may then time out.  `set unthrottled off` goes back to real time from
there: boot the Mac quickly, then test the network at its normal speed.

**Sound.** `--audio-out=PATH` records everything the Mac plays to a WAV file
(16-bit, mono, 22255 Hz), even headless or with `--silent`.  It has exactly 370
samples per tick from the first one, silence included, so sample `n` belongs to
tick `n / 370` since power on: `cycle / 130240` of `info time` on an 8 MHz Mac at
1×.  Above 1× the length is right, but the Mac had too much CPU time and gaps may
be hidden.

**Disk speed.** A disk access normally costs the Mac almost nothing.  To test a
program that reads while it works, `--disk-cost=5ms,250` makes each read or write
take 5 ms, then 250 KB/s:

- the first part is elapsed time: interrupts run meanwhile without making it
  longer;
- the second is CPU time, as the CPU of these Macs moves the bytes itself: what
  interrupts take is added to it.

To start the Mac quickly and measure afterwards, use `--disk-cost=off`, then
`set disk-cost 5ms,250` in the script.  Measure at 1× (`--unthrottled`).  It is a
model: the time doesn't depend on the place on the disk, and never varies.  Shared
folders stay free.

**Files.** Relative paths in a script (`guest screenshot`, `wait screen`
reference images) are relative to the script's directory, not to the
current directory.  Failure screenshots go there too, named after the
script line (`fail-<line>.png`).

**Data directory.** Text matching needs the trap definitions in
`data/debug/`.  maxivmac finds `data/` next to its executable (or in
the app bundle, or `./data`); `--datadir=DIR` overrides.  Without it,
`wait text` and `break text` fail at once instead of waiting forever.

**Log.** The debugger flushes stdout after every line, so a log
redirected to a file can be followed live (`tail -f`) and survives a
kill.

**Watchdogs.** An external watchdog can ask a hung script what it's
looking at (POSIX):

```sh
kill -USR1 <pid>   # saves <script-dir>/signal-<n>.png, keeps running
kill -TERM <pid>   # saves <script-dir>/killed.png, flushes, exits 143
```

Both print the line the script is waiting at.  A second `SIGTERM`
terminates at once.  The disk images are then brought up to date the next time
they are mounted, as after a crash ([COW.md](COW.md)).

**Time limit.** `--time-limit=60` ends the emulator after 60 s of real time,
whatever it is doing, so that a test can't leave one running with its disks
locked.  It prints `TIME LIMIT (60 s)` with the line the script is waiting at,
saves `<script-dir>/time-limit.png` and exits with status 124, as the `timeout`
command does.  If the emulator is blocked, for instance at the debugger prompt,
it ends 2 s later without a screenshot.  Unlike `default-timeout`, it doesn't
depend on the guest's time, and covers more than `wait`.

Since it's just a `.dbg` file, you can also `source build.dbg` from
the interactive debugger prompt.

## New breakpoint types

The existing `break` command gains new condition types.  All
breakpoint features work with these: `commands`, `ignore`, `disable`,
`enable`, `delete`, conditional expressions.

### break text

```
break text "pattern"
```

Fire when a trap passes text matching the substring.  Text is
captured from traps whose `traps.def` parameter type is `Text`:

```
A884 DrawString toolbox
  in  s:Text

A98B ParamText toolbox
  in  param0:Text  param1:Text  param2:Text  param3:Text
```

`Text` is a semantic annotation on `Str255` — a pointer to a Pascal
string in guest memory.  The trap tracer captures `Text` values and
checks them against active text breakpoints.

This piggybacks on the existing `traps.def` → `TypeRegistry` →
`TrapTracer` pipeline.  Adding text capture to a new trap is a
one-line edit in `traps.def` — change the param type to `Text`.

For traps that pass text as `Ptr` + length (e.g. `TextBox`), a
future `TextBuf` type could handle the pair, but `Text` (Pascal
string pointer) covers the common cases.

Script strings are UTF-8, converted to MacRoman for matching.

### break screen

```
break screen "reference.png"
break screen "reference.png" <percent>
```

Fire when the framebuffer matches a reference PNG.  Checked once per
tick (60 Hz).

Match is by percentage of identical pixels.  Default threshold is
99.85% — just enough to ignore a 16×16 cursor anywhere on a 512×342
screen.  Override with a second argument: `break screen "desktop.png"
95` requires 95% of pixels to match.

The reference PNG must be at the same bit depth as the emulated
screen — comparison is raw pixel values, not color-matched.

Future: use the PNG alpha channel as a mask — only non-transparent
pixels are compared.  This lets you match a region of the screen
(e.g. a dialog box) regardless of what's behind it.

### break off

```
break off
```

Fire when the machine powers off (Mac II and later).  On machines
without power-off hardware, this breakpoint will never fire.

## The `wait` command

```
wait <condition> [timeout]
```

Create a temporary breakpoint with the given condition, then continue
execution.  When the breakpoint fires, it's deleted and the script
resumes at the next line.  If the timeout expires first, the command
fails.

`wait` accepts the same conditions as `break`, plus any existing
breakpoint target:

| Form | What it waits for |
|---|---|
| `wait text "pattern"` | Text match |
| `wait text "pattern" <timeout>` | Text match with explicit timeout |
| `wait screen "ref.png"` | Screen match |
| `wait screen "ref.png" <timeout> <pct>` | Screen match with budget + threshold |
| `wait for 2s` | A fixed amount of emulated time |
| `wait off` | Power-off |
| `wait $40122E` | PC hits address |
| `wait main` | PC hits symbol |
| `wait trap GetResource` | Trap fires |

**Timeout:** The timeout defaults to the `default-timeout`
setting (`set default-timeout 30s`; 0 = infinite, the default).

**On timeout failure:**
- Print `TIMEOUT (line N): …` to the debugger output
- Save screenshot to `<script-dir>/fail-<line>.png`
- Exit with status 4, unless there is a prompt to return to

**Interactive use:** If you type `wait` at the prompt with no pending
script, it behaves like `tbreak <condition>` + `continue` — stops
when the condition fires and shows the prompt.

## Other new commands

### timeout

Replaced by the `default-timeout` setting:

```
set default-timeout 30s
```

Default: 0 (no timeout).

Durations take a suffix (`5s`, `500ms`) or a raw count.  Raw counts are
*scaled* cycles (68K cycles × 64, `kCycleScale`): one second is about
501 M on an 8 MHz Plus and 1 G on a 16 MHz Mac II.  A second means one
second of the real machine's CPU time, which matches the guest clock at
1× speed only (see DEBUGGER.md, "Units").

### guest type

```
guest type "hello world"
guest type "a long string for an editor" hold 20ms gap 20ms
```

Inject text as keystrokes.  UTF-8 in the script, converted to MacRoman
key events in the guest.  Each character produces a key-down/key-up
pair (with Shift or Option around it when needed, as on a US keyboard: `π` is
Option-P).  Accented letters, which take two key presses, are an error.  Does not resume the guest —
just enqueues input.  The keys take about 0.2 s of guest time each to arrive, so
give them time (`wait for`, `wait text`) before looking at the result.

### guest key

```
guest key return
guest key cmd-K
guest key cmd-shift-S
guest key escape hold 500ms
```

Inject a single key press, optionally with modifiers.  Does not resume
the guest — just enqueues a key-down/key-up pair into the input queue.

**Modifiers:** `cmd`, `shift`, `opt`, `ctrl` — combined with `-`.

**Special keys:** `return`, `enter`, `tab`, `escape`, `delete`, `space`,
`left`, `right`, `up`, `down`, `f1`–`f15`; the modifiers and `capslock`
can also be pressed on their own.

### guest keydown, guest keyup

```
guest keydown shift
guest key tab
guest keyup shift

guest keydown escape          # held until keyup
wait for 1s
guest keyup escape
```

Press a key (or modifiers and a key, `keydown cmd-Q`) and keep it down
until `guest keyup` with the same keyspec.  Like the mouse commands,
the script waits until the guest has seen the event, so the next
command finds the key down (or up) in `KeyMap` ($174) and `GetKeys`.

#### Key timing

By default a key is held **100 ms** (6 ticks) and `guest type` leaves
100 ms between keys, about 5 keys a second: as long as a human press,
so that code which polls the keyboard once per tick (`GetKeys`, the
`KeyMap` global, a VBL task, "press a key to stop" loops) sees it.
Modifiers go down a tick before the key and up a tick after it.

`hold <duration>` (both commands) and `gap <duration>` (`guest type`)
change that, for instance to type long strings faster into an
application that reads the event queue.  These durations are **guest
time**: `100ms` is 6 guest ticks at any speed and on any model, unlike
`wait for`, whose seconds are CPU time (see "Units" in DEBUGGER.md).
Plain numbers are scaled cycles.

`guest type`, `guest key` and `guest keydown`/`keyup` all push to the
same queue: a command's keys start after the keys already queued, so
you can interleave them freely.

### guest clearkeys

```
guest clearkeys
```

Discard all pending key events from the input queue.

### checkpoint, restore

```
checkpoint "desktop"      # remember the state of the whole Mac
guest menu "File" "New Folder"
wait for 16s
restore "desktop"         # go back: no folder, and the script goes on here
```

Boot once, then run as many experiments as you like from the same state.  Both
names are optional: `checkpoint` numbers them, and `restore` goes back to the
latest.  Restoring one drops the checkpoints taken after it.

- **What goes back:** the Mac, its disks, and the debugger's own state, such as
  breakpoints and settings.  Only the position in the script doesn't.
- **Disk images don't get what the Mac writes** from the first `checkpoint` on.
  Those changes are lost when the emulator exits.  They are in temporary files, in
  the user data folder, which are deleted when you go back or at the end.  What the
  Mac wrote before the first `checkpoint` goes to the images at the end.
- **Shared folders are not part of it.**  Files the guest changes there stay
  changed.
- Needs `--headless`.  A checkpoint lasts as long as the emulator runs: it is a
  process that waits (`src/debugger/checkpoint.h`), not a file.
- `--time-limit` counts from the start of the emulator, whatever is restored.
  `--audio-out` can't be combined with checkpoints.

With a debug server, a startup script can take the checkpoint, and clients use it:

```sh
maxivmac --headless --model=MacPlus --debugserver --dbg-script=boot.dbg disk.hfs &
maxivmac debug 'wait script'       # until boot.dbg is over
maxivmac debug 'restore; guest click icon "Trash" double; wait for 16s; guest screen'
```

`boot.dbg` brings the Mac to where the experiments start:

```
wait text "Special" 600s
wait for 64s
guest click icon "Macintosh" double    # System 6 needs a window for New Folder
wait for 16s
checkpoint "desktop"
```

### guest screen, and using the Mac by name

```
guest screen                         # what is on screen, with positions
guest menu                           # every menu with its items
guest menu "File"                    # one menu
guest menu "File" "Quit"             # choose an item
guest click icon "TeachText" double  # open it from the Finder
guest click button "Don"             # Don't Save
guest click text "Chicago"           # anything drawn as text
```

`guest screen` lists the applications (the front one first), the menu titles, the
windows with their buttons, fields and controls, and the other text that is
visible:

```
Application: "TeachText"  also open: "Finder"
Menus: "Apple" (22,10) "File" (52,10) "Edit" (90,10) "Help" (587,10) "Application" (611,10)
Windows, front first:
  "" active (103,86)-(473,219)
    button   (425,191) "Save" default
    button   (352,191) "Cancel"
    button   (223,191) "Don’t Save"
    static   (319,137) "Save changes to the TeachText document “Untitled” before quitting?"
  "Untitled" (3,22)-(573,478) close (17,31) zoom (558,31)
    control  (564,251)
Other text:
  (44,48) "hello world"
  (600,118) "Trash"
```

Positions are `(x,y)`, ready for `guest click`; windows are
`(left,top)-(right,bottom)`.  Names match in any case.  `guest menu` takes the
same name or the start of one; `guest click` also takes a part of one.  A name
that isn't there, is there several times, or is disabled is an error.

- Menus, windows and buttons are read from the guest's memory.  Text is noted as
  the guest draws it, and listed while its pixels are still on the screen: text
  half covered by a window may be missing.
- `guest click icon` clicks above a name, where the Finder puts the icon.  It
  doesn't work in the Finder's list views: use `guest click text` there.
- A menu whose items open a submenu still needs `guest drag`.
- Some applications enable their items only when the menu is opened, so an item
  can be listed as enabled and still do nothing.
- `macsrc/tests/screen.dbg` is a complete example.

### guest click, guest drag, and the mouse

```
guest click button "OK"          # a button, by title
guest click 100 50               # press, and release 5 ticks later
guest click 100 50 double        # double-click
guest drag 20 10 40 28           # press, move with the button held, release
guest drag 20 10 40 28 16        #   ... in 16 steps (default 8)
guest mousedown 20 10            # lower level: press (moving first if x y given)
guest mousemove 40 28            #   move
guest mouseup                    #   release (moving first if x y given)
```

`guest click` holds the button for 5 ticks (80 ms) without moving: fine for
buttons, but it can't choose a menu item.  To choose one, press on the
menu title and release on the item: `guest drag 20 10 40 28` chooses
the first item of the Apple menu.  `guest menu` does that by name.

A click doesn't suspend the script, so a `wait text` right after it misses nothing.  Another mouse
command does wait until the button is up and the Mac has seen it, 10 ticks after the click: 170 ms
at 1×, but almost 3 seconds of `wait for` at 16×.  The guest receives mouse events at
most once per tick, so these commands space their events in guest
ticks and suspend the script until the last one has been delivered.

The application must be idle: a gesture made while it is busy (e.g. the
Finder still drawing its windows after boot) is over before it calls
`MenuSelect`.  Wait for the screen to settle first (`wait for 5s`).

### guest clipboard

```
guest clipboard                          # show the contents, and who copied them
guest clipboard set "text"               # as if copied in a host application
guest clipboard set "text" "image.png"   # text and image
guest clipboard set "" "image.png"       # image only
guest clipboard save "image.png"         # write the image to a file
```

A headless run doesn't touch the system clipboard: this is the host
clipboard as the guest sees it.  With a window, `set` also changes the
system clipboard.  File names are relative to the script.  The guest needs
the maxivmac INIT, and takes about half a second to import a copy: wait
before pasting.

### guest disk

```
guest disk list
guest disk insert <path>
guest disk keep <drive> on|off
guest disk box [disk <name> | drive <name> | next on|off | asked on|off]
```

`list` shows the disks in the drives, counted from 0, e.g.
`drive 0: disk.hfs, changes kept`.  The Tool Disk is `locked`.  `insert` puts an image in the first
free drive, as a drop on the window does.  `keep` does what
the overlay's *Keep changes* does, without asking.  With `off`, what the guest wrote to the disk
since it was inserted, and writes from then on, is lost when the emulator ends, and the image stays as it was.  With `on`, it goes
to the image.  It is an error if that can't be done, for instance because another emulator uses
the image, or after a `checkpoint`.

A script that must not change its disks is simpler with `--discard-disks`: no need to copy them
first, and several can run from one image at the same time.

`box` is for a Mac that comes from a `.mac` file. Alone, it shows each disk of the
[box](DISK_BOX.md), e.g. `Projects, in the box` or `System Tools, Internal`, and what the drawer says. `disk` and `drive`
click on one, by the name that it shows. `next` and `asked` are the two checkboxes. To insert, the Mac may have to eject first:
wait a few seconds.

On such a Mac, drive 0 is a floppy drive, and large volumes come after the real drives.

### guest cd

```
guest cd list
guest cd insert <id> <path>
guest cd eject <id>
```

For the CD-ROM drives of `--scsi3=cd:`. `list` shows them by SCSI ID, e.g. `ID 3: disc.iso`, or
`ID 3: no disc`. `insert` puts a disc image in the drive, in the place of the one that is there.

It is an error to insert or eject while the guest uses the disc, as it has locked the drive. Eject
it in the guest first, for example in the Finder:

```
guest click text "My Disc"
guest key cmd-Y
wait for 5s
guest cd insert 3 other.iso
```

### guest showtext

```
guest showtext on
guest showtext off
guest showtext
```

Toggle live display of captured text to the console.  When enabled,
every `Text`-typed trap parameter is printed as it fires:

```
[text] DrawString: "Open"
[text] ParamText: "Save changes to \"MyFile\"?"
```

Useful for discovering what strings to match with `wait text` or
`break text`.  With no argument, toggles.

### guest launch

```
guest launch "Shared Drive:My App"
```

Launch an application by its full Mac path, from a disk or a shared drive.
This needs the maxivmac INIT.  System 7 and MultiFinder start the
application next to the current one; the System 6 Finder is replaced by it,
as when you open an application yourself.

If the application can't be started, the script fails, e.g. with `cannot
launch "Macintosh:Nope": error -43` (file not found).

The command waits until the front application asks for an event.  Under
MultiFinder an idle application may sleep until you type or click, so send a
harmless key first if it has been idle: `guest key Right`.

### guest screenshot

```
guest screenshot "label"
```

Save the current framebuffer to `<script-dir>/label.png` (a relative
name is relative to the script's directory; outside a script, to the
current directory).  The picture is what the glass shows: all in gray with a
[gray monitor](VIDEO.md#gray-monitors).  `wait screen` compares the same.

Also saved automatically on timeout/failure (`<script-dir>/fail-<line>.png`).

### guest exittoshell

```
guest exittoshell
```

Queue an `_ExitToShell` command to the INIT, terminating the current
application.  Under non-MultiFinder this returns to the Finder (or
whatever launched the app).

### guest shutdown

```
guest shutdown
```

Queue a `_ShutDown` command to the INIT — the Mac goes through its
normal shutdown sequence.  This is guest-side shutdown, not emulator
termination.

The script must wait for shutdown to complete:
- Mac Plus/SE: displays "You may now switch off your Macintosh
  safely" — use `wait text` to detect it.
- Mac II: powers off — use `wait off`.

### close

```
close
```

Close the window, as the user does: the Mac flushes its disks, then the emulator quits with the
code 0.  Use it as the last command.  `exit` is a power cut instead: the end of a file that is
still open may be missing on the disk (see [COW.md](COW.md)).

### fail

```
fail "something went wrong"
```

Fail the script with this message.  Useful in `commands` blocks on breakpoints to catch error
conditions early.

## Script suspension and resumption

When a script (`source` or `--dbg-script`) encounters a command that
resumes the CPU (`wait`, `continue`, `run`), execution **suspends**:
the remaining lines are saved.  When the debugger next stops (any
breakpoint, timeout, or manual interrupt), the script **resumes**
from the next line.

This means scripts are linear sequences of commands interspersed with
wait points.  A script can `source` another one, which may wait too: the first
carries on when it is finished.

**What happens at a user breakpoint during a `wait`:**

If you have `break GetResource` active and a `wait text "Open"` is
running, the address breakpoint fires first.  The script is still
suspended.  You get the interactive prompt.  When you type `continue`,
the CPU resumes and the `wait text` timeout keeps ticking.  When the
text breakpoint eventually fires (or times out), the script resumes.

This means user breakpoints compose: they interrupt execution, you
inspect, you continue, and the script picks up where it left off.
`continue` only resumes the script itself when it isn't waiting on a
condition of its own.

**Breakpoint commands during a script.**  A breakpoint with `commands`
stops, runs its commands, and carries on only if they resume (`continue`,
`step`, a `wait`); otherwise you get the prompt, as above.  The commands
never touch the suspended script: the `wait` it's in keeps waiting.  So
to react to something and carry on, end the list with `continue`; to
abort, end it with `fail`.

In a script, `commands N` takes the script's next lines, up to `end`,
as the command list.

## Composability with existing commands

Because `break text` and `break screen` are regular breakpoints, all
existing features work:

```
# Persistent text breakpoint with auto-commands (≈ "ontext")
break text "Replace existing"          # breakpoint 1
commands 1
  guest key return
  continue
end

# Catch errors — persistent, never deleted
break text "Error"                     # breakpoint 2
commands 2
  guest screenshot "error"
  fail "compile error"
end

# Trace every instruction between two UI events
wait text "Open"
trace insn on
guest key return
wait text "MyFile.c"
trace insn off

# Break on a trap during a compile
wait text "SharedDrive.c"
break GetResource
guest key cmd-K
wait text "Build succeeded" 60s
delete 1
```

Note: persistent breakpoints with `commands` that end with `continue`
give you reactive handlers — the old `ontext` concept falls out for
free.  `commands` takes the breakpoint's number, as printed by `break`, or
without a number the latest breakpoint.

## Example: build an INIT with THINK C

```
# build.dbg — Build SharedDrive INIT with THINK C
# Boot disk: thinkc-build.hfs (THINK C as startup app)
# SharedDrive: shared/ (contains project + source)

set default-timeout 5s

# Dismiss unexpected "Replace?" dialogs automatically
break text "Replace existing"
commands 1
  guest key return
  continue
end

# THINK C launches, shows Open dialog
wait text "Open"
guest key tab                      # switch to SharedDrive volume
guest type "Shared Drive"
guest key return

# Project opens, source window visible
wait text "SharedDrive.c"

# Build
guest key cmd-K
wait text "Save code resource" 60s # long compile
guest key return

# Back to editor = build complete
wait text "SharedDrive.c"
guest shutdown
```
