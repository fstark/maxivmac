# Debugger — High-Level Specification

A command-line debugger for the emulated 68K CPU, inspired by GDB.
Runs inside the emulator process, reading commands from stdin and
printing output to stdout.  Designed for debugging classic Mac programs
and ROM code running inside maxivmac.

## Personas

**Beatrix** — vintage Mac developer who wants to step through her code,
set breakpoints on Toolbox traps, and inspect memory in the emulated
environment.

**Dorothee** — emulator developer who needs to trace I/O, catch
unexpected memory accesses, and compare behavior against the reference
build.

---

## Activation

```
maxivmac --debugger [other options…]
```

When `--debugger` is passed, the emulator starts paused at the first
instruction (reset vector target).  A `(dbg)` prompt appears on stdout.
The emulator does not advance until the user issues `run` or `step`.

Without `--debugger`, the emulator runs normally — zero overhead.

### Startup Scripts

```
maxivmac --debugger --dbg-script=shared.dbg disk.hfs
maxivmac --debugserver --dbg-script=trace.dbg disk.hfs
```

`--dbg-script=FILE` loads FILE and executes every line as a debugger
command before the first interactive prompt.  The flag is repeatable;
the scripts run one after the other.

Script parsing rules:
- Lines starting with `#` are comments.
- Empty / whitespace-only lines are skipped.
- ` # text` after a command is a comment too.
- `commands N … end` blocks take the script's lines up to `end`.
- Relative paths (screenshots, reference images, `source`) are relative to
  the script's directory.
- A command that fails stops the script: see "Errors".

The debugger needs `data/debug/` (trap, type and global definitions).
It is found next to the executable, in the macOS app bundle, or in
`./data`; `--datadir=DIR` overrides.

---

## Execution Model

The debugger hooks into the CPU loop at the top of each instruction
dispatch.  When the emulator is **stopped** (breakpoint hit, step
completed, user interrupt), it enters the command loop.  When it is
**running**, the hook checks breakpoints and watchpoints with minimal
cost.

Ctrl-C (SIGINT) pauses a running emulator and drops to the prompt.

---

## Commands

All commands use the shortest unambiguous prefix (e.g. `b` for `break`,
`c` for `continue`).  Arguments in `<>` are required; `[]` optional.

### Execution

| Command | Short | Description |
|---------|-------|-------------|
| `run` / `continue` | `r` / `c` | Resume execution until next breakpoint or Ctrl-C. `continue &` gives a debug client its prompt back at once |
| `interrupt` | | Stop a guest that runs in the background |
| `next [N]` | `n` | Execute N instructions (default 1), stepping *over* calls |
| `step [N]` | `s` | Execute N instructions (default 1), stepping *into* calls |
| `finish` | `fin` | Run until current function or trap handler returns |
| `until <addr>` | `u` | Run until PC reaches addr (address only, not traps) |

`next` runs until the PC is at the instruction *after* the call (or a few
bytes further, as some routines take data placed there) and the stack is
back to its depth before the call, or higher when the routine removed its
arguments.

`finish` works the same way: run until SP ≥ saved SP and the
instruction is RTS, RTD, or RTE.  This works seamlessly with A-line
trap calls: when stopped at a trap breakpoint, `finish` will run
the entire trap handler and stop when it returns to the caller.

### Breakpoints

| Command | Description |
|---------|-------------|
| `break <location>` | Set breakpoint |
| `break <location> if <cond>` | Conditional breakpoint |
| `break #<N>` | Break at instruction number N |
| `break #-<N>` | Break at current insn count minus N |
| `commands [<id>]` | Commands to run when it fires (default: the latest one) |
| `ignore <id> <count>` | Skip next N hits of a breakpoint or watchpoint |
| `delete <id>` | Delete breakpoint/watchpoint by ID |
| `delete` | Delete all |
| `disable <id>` | Disable without deleting |
| `enable <id>` | Re-enable |
| `info break` | List all breakpoints and watchpoints |

A `<location>` is one of:

- **Address**: `$4000`, `0x4000` (without a prefix, numbers are decimal), or
  an expression such as `pc + $10` or `(a7)` — break when PC == addr
- **Trap name**: `GetResource`, `_GetResource`, `$A9A0` — break when
  the trap is dispatched (A-line handler, before the ROM code runs)
- **Low-memory global**: `CurApName`, `ApplZone` — shorthand for the
  global's address (useful with watchpoints)

- **Instruction number**: `#12345` — break when the global instruction
  counter reaches that value (one-shot). Use `info insn` to see the
  current count.
- **Relative instruction number**: `#-50000` — set breakpoint at
  `current_insn_count - 50000`.  Useful for re-running deterministic
  boot sequences to stop just before a known crash point.

Examples:
```
(dbg) break $00401A
Breakpoint 1 at $00401A
(dbg) break GetResource
Breakpoint 2 on trap GetResource ($A9A0)
(dbg) break $4000 if d0 == 0
Breakpoint 3 at $00004000
  condition: d0 == 0
(dbg) break #50000
Breakpoint 4 at instruction #50000
(dbg) break #-50000
Breakpoint 5 at instruction #31401989
(dbg) ignore 2 15
Will ignore the next 15 hits of 2.
```

### Watchpoints (memory breakpoints)

| Command | Description |
|---------|-------------|
| `watch <addr> [len]` | Break on write to address (default len=1) |
| `watch <addr> [len] if val == <v>` | Break only when written value matches |
| `rwatch <addr> [len]` | Break on read |
| `awatch <addr> [len]` | Break on read or write |

`<addr>` is an expression.  A low-memory global on its own gives the length
too.

The optional `if val == <v>` condition tests the whole watched value (1, 2 or
4 bytes) after the instruction, with `==`, `!=`, `<`, `>`, `<=`, `>=` or `&`.

```
(dbg) watch CurApRefNum
Watchpoint 4: write $00000900-00000901 (CurApRefNum)
(dbg) awatch $1000 4
Watchpoint 5: access $00001000-00001003
(dbg) watch $DEAD if val == $42
Watchpoint 6: write $0000DEAD-0000DEAD
```

A watchpoint stops after the instruction that made the access, and shows it:
```
Watchpoint 4: write to $00000900 (CurApRefNum) by the instruction at $0040E1C2
  old value: $0002
  new value: $0003
```

### Registers

| Command | Description |
|---------|-------------|
| `info reg` | Print all registers (D0–D7, A0–A7, PC, SR, USP, ISP) |
| `print <expr>` | Print expression value |
| `set <reg> = <val>` | Modify a register (`set pc` resumes from there) |

`<expr>` can reference registers by name (`d0`–`d7`, `a0`–`a7`, `pc`,
`sr`, `sp`) and low-memory globals by name.  Basic arithmetic is
supported: `a0 + 4`, `(a7)` to dereference, `pc - $10`.

```
(dbg) info reg
D0=00000000  D1=00FF4002  D2=00000000  D3=00000000
D4=00000000  D5=00000000  D6=00000000  D7=00000000
A0=00400000  A1=00000000  A2=00000000  A3=00000000
A4=00000000  A5=00000000  A6=00FFFE00  A7=00FFFE00
PC=00400200  SR=2700 [S--Z---]  USP=00000000  ISP=00FFFE00
(dbg) print d0
$00000000 (0)
(dbg) print (a0)
$4E750000 (1316290560)
```

### Memory Examination

| Command | Description |
|---------|-------------|
| `x[/FMT] <addr>` | Examine memory at address |

Format: `x/[count][size][format] <addr>`

- **count**: number of units (default 1)
- **size**: `b` byte, `w` word (2), `l` long (4) — default `w`
- **format**: `x` hex (default), `d` decimal, `s` C string, `p` Pascal string
  (both Mac Roman), `i` disassemble, `t` type-aware struct dump (see below)

A space ends the format.  Examining memory never touches devices, since
reading one can change its state: their addresses show as `--`, and give an
error in an expression.

```
(dbg) x/8w $400
$00000400: 0001 0002 0003 0004 0005 0006 0007 0008
(dbg) x/2i $401A
$0000401A: LINK A6, #$0
$0000401E: MOVE.L D0, -(A7)
(dbg) x/p CurApName
$00000910: "Finder"
(dbg) x/2w a0 + 4
$00012344: 0000 1234
```

#### Structured memory display (`x/t`)

`x/t <addr> <TypeName> [variant]` formats guest memory as a named
Mac OS structure, using definitions from `assets/types.def`.  The
count and size fields are ignored for `t` format.  For unions, pass
the variant tag to select the arm.

```
(dbg) x/t a0 HFileInfo
  header.qLink:          $00000000
  header.ioResult:       0 noErr
  header.ioNamePtr:      $00FC2000
  header.ioVRefNum:      -32000
  ioFlFndrInfo.fdType:   'TEXT'
  ioFlFndrInfo.fdCreator:'ttxt'
  ...
(dbg) x/t a0 CInfoPBRec file
  (displays HFileInfo arm of the union)
(dbg) x/t a0 Point
  v:  100
  h:  -50
```

Available types include `Point`, `Rect`, `FInfo`, `GrafPort`,
`WindowRecord`, `HFileInfo`, `DirInfo`, `CInfoPBRec` (union:
file/dir), and others — see `assets/types.def` for the full list.
New types can be added to the `.def` file without recompiling.

### Memory Modification

| Command | Description |
|---------|-------------|
| `set *<addr> = <val>` | Write byte to address |
| `set *<addr>.w = <val>` | Write word (2 bytes) |
| `set *<addr>.l = <val>` | Write long (4 bytes) |

`<addr>` is an expression.  The `*` already means "memory at", so parentheses
right after it only group: `*(a0 + 4)` writes at a0 + 4, and `*((a0))` at the
address stored at a0.  A value too big for the size, or an address that can't
be written, is an error.

```
(dbg) set *$0900 = $03
(dbg) set *CurApRefNum.w = $0005
(dbg) set *(a0 + 4).l = $00410000
```

This extends the existing `set <reg> = <val>` syntax: a leading `*`
means "write to memory at this address" rather than to a register.

### Memory Search

| Command | Description |
|---------|-------------|
| `find <start> <end> <pattern>` | Search memory for a byte pattern |

`<pattern>` is a sequence of hex bytes, optionally interspersed with
`??` wildcards that match any byte.  A quoted string searches for the
Mac Roman byte sequence; without quotes, text is an error.

```
(dbg) find $0 $80000 4E56 0000
$00004012: 4E 56 00 00
$0000802A: 4E 56 00 00
2 matches
(dbg) find $0 $80000 A9A0
$0000401C: A9 A0
1 match
(dbg) find $0 $1000 "Finder"
$00000910: 46 69 6E 64 65 72
1 match
(dbg) find $400000 $410000 48E7 ?? ?? 2F00
$00408C00: 48 E7 FF CE 2F 00
1 match
```

The search examines every byte offset in `[start, end)`.  It stops
after 64 matches by default; `find/N` limits to N matches.

### Disassembly

| Command | Description |
|---------|-------------|
| `disas <start> [<end>]` | Disassemble address range |
| `disas <start> +<len>` | Disassemble N bytes from start |

```
(dbg) disas $7C3A60 $7C3AC0
$007C3A60: MOVEA.L (A7)+, A0
$007C3A62: MOVE.L D0, -(A7)
…
(dbg) disas $7C3A60 +20
…
```

If no end address is given, disassembles 64 bytes from start.

All numbers are hexadecimal, and offsets have a sign: `MOVE.W $4E, -$A0(A6)`.
After `(PC)`, the number is the address that it leads to, not the offset:
`LEA $402030(PC), A0`.  Both forms of an index are shown as in Motorola's
manual: `$14(A0,D0.W*4)` and, on a 68020, `([$14,A0],D1.L*4,-$8)`.

`???` stands for the operands of a few 68020 instructions that it only knows by
name: `CAS`, `CAS2`, `CHK2`, `CMP2`, `MOVES`, `PACK`, `UNPK` and those on bit
fields.  It doesn't know their length either, so the lines after them can be
wrong.  FPU instructions are shown as their first word only.  `PMOVE`, `PFLUSH`,
`PLOAD` and `PTEST`, for the MMU of a 68030, are complete.

### Trap Tracing

| Command | Description |
|---------|-------------|
| `trace traps on` | Enable trap call logging to stdout |
| `trace traps off` | Disable trap call logging |
| `trace traps [name…]` | Trace only listed traps (replaces filter) |
| `trace traps [+name… -name…]` | Add/remove individual traps from filter |
| `info trace` | Show current trace settings and trap filter |
| `trace insn on` | Enable instruction logging to stdout |
| `trace insn off` | Disable instruction logging |
| `trace io on` | Enable I/O read/write logging |
| `trace io off` | Disable I/O logging |

Trap trace output uses the TrapTracer's rich hierarchical format with
entry/exit arrows, nesting, parameter decoding, and cycle counts:
```
(dbg) trace traps on
(dbg) c
→ 102844 [2] GetResource(resType:'TEXT', resID:128) [caller:$40802E]
  → 102860 [2] SetResLoad(load:true) [caller:$408C12]
  ← 102870 [2] SetResLoad  (+10 cycles)
← 102944 [2] GetResource → result:$00812400  (+100 cycles)
```

Instruction log output matches the `--log-start` format.

Results that a trap returns through a pointer (VAR parameters) are shown when it
returns, for example `GetNextEvent -> gotEvent:true theEvent:{what:1 …}`.

Traps are described in `data/debug/traps.def`; its first lines explain the
format.  Traps that share a number are told apart by their selector, in a
register or on the stack, and can be traced or broken on by name:
`trace traps FSMakeFSSpec`.

### Breakpoint Commands

Any breakpoint or watchpoint can have a list of commands that execute
automatically when it fires.  At the prompt, commands are entered
interactively after `commands <id>`; in a script, they are the
script's next lines up to `end`:

```
(dbg) break GetResource
Breakpoint 1 on trap GetResource ($A9A0)
(dbg) commands 1
> trace insn on
> finish
> trace insn off
> continue
> end
```

This is the core power feature: attach a script to a breakpoint.
When breakpoint 1 fires, the debugger:
1. Enables instruction logging
2. Runs `finish` (execute until GetResource returns)
3. Disables instruction logging
4. Resumes execution

This lets Beatrix capture exactly the instructions inside a trap call
without drowning in output.

Every kind of breakpoint (address, trap, text, screen, power-off) and
every watchpoint works the same way: it checks its condition and ignore count, stops, runs its commands, and carries on only if the
commands resume execution (`continue`, `step`, `finish`, a `wait`…).
Commands after the one that resumes are not run.  Without a resuming
command, you get the prompt.  Breakpoint commands never resume a
suspended script: a script's `wait` keeps waiting.

Another example — log every call to SetTrapAddress:
```
(dbg) break SetTrapAddress
Breakpoint 2 on trap SetTrapAddress ($A047)
(dbg) commands 2
> print d0
> print a0
> continue
> end
```

### Symbol Lookup

| Command | Description |
|---------|-------------|
| `info traps [prefix]` | List trap names matching prefix |
| `info globals [prefix]` | List low-memory globals matching prefix |
| `info types [prefix]` | List type definitions matching prefix |
| `info symbol <addr>` | Reverse-lookup: what's at this address? |

Two built-in symbol tables are always available:

1. **Traps** — 681 entries from the trap dictionary (`trap_counter.cpp`).
   Both `GetResource` and `_GetResource` forms are accepted.
2. **Low-memory globals** — ~160 entries from Inside Macintosh
   (`GLOBAL_VARS.md` data compiled into the debugger).
   Each entry has name, address, and size.
3. **Types** — struct and union definitions loaded from
   `assets/types.def` (see `x/t` in Memory Examination).

```
(dbg) info traps Get
GetResource      $A9A0
Get1Resource     $A81F
GetNamedResource $A9A1
GetResInfo       $A9A8
GetResAttrs      $A9A6
…
(dbg) info globals Cur
CurApName    $0910  32 bytes
CurApRefNum  $0900  2 bytes
CurMap       $0A5A  2 bytes
CurStackBase $0908  4 bytes
CurrentA5    $0904  4 bytes
…
(dbg) info symbol $0900
CurApRefNum (2 bytes, low-memory global)
(dbg) info types Graf
GrafPort                  struct   108
(dbg) info types CInfo
CInfoPBRec                union    108
```

### Miscellaneous

| Command | Description |
|---------|-------------|
| `info insn` | Print current instruction count |
| `info mmu [addr]` | 68030: the registers of its MMU, or where an address is (see below) |
| `info time` | Print the time, to measure how long something takes (see below) |
| `info script` | Show pending script state, default timeout, active waits |
| `log [N]` | Show last N guest console log lines (default 20) |
| `log grep <pattern>` | Show guest log lines matching pattern |
| `backtrace` / `bt` | Show stack frames (heuristic: scan for LINK/RTS patterns) |
| `source <path>` | Execute debugger commands from a `.dbg` file |
| `set <name> <value>` | Set a debugger setting |
| `show [<name>]` | Show one or all debugger settings |
| `exit [code]` | Exit emulator with given exit code, 0 to 255 (default 0) |
| `help [cmd]` | Show help (see below) |
| `quit` | Exit emulator |

**Timing.** `info time` prints one line:

```
(dbg) info time
cycle=966741153 ticks=7422 since-last=4905
```

- `cycle`: CPU cycles since the start, as in the 68000 manuals.  Not the
  scaled cycles of `wait`, which are 64 times smaller.
- `ticks`: the guest's `Ticks` global.
- `since-last`: CPU cycles since the previous `info time` (0 the first time).

So this times the code between two addresses:

```
wait 0x12340
info time
wait 0x12388
info time
```

The time includes any interrupt in between: measure several times and keep the
smallest.  A tick has 130,240 cycles on an 8 MHz Mac and twice that on a Mac II,
at 1× only (`--speed=1x` or `--unthrottled`).

### Settings

Settings are managed with `set <name> <value>` and `show [<name>]`:

| Setting | Type | Default | Description |
|---------|------|---------|-------------|
| `default-timeout` | duration | 0 (infinite) | Default timeout for `wait` (0 = infinite) |
| `confirm` | bool | off | Require y/n for destructive commands (e.g. `delete` all) |
| `disk-cost` | text | off | Time of each disk read or write, e.g. `5ms,250`. Needs `--disk-cost` at start (see SCRIPTING.md) |
| `stop-on-address-error` | bool | on | Stop, or fail the script, on an address error (see below). Off: print it and go on |
| `unthrottled` | bool | off | Don't wait for real time. Starts on with `--unthrottled`; needs `--headless` |

```
(dbg) set default-timeout 10s
default-timeout = 5013468970 scaled cycles (~10.00s)
(dbg) set confirm on
confirm = on
(dbg) show
default-timeout       = 5013468970  Default timeout for 'wait' commands: 5s, 500ms, or scaled cycles (0 = infinite)
confirm               = on          Require y/n confirmation for destructive commands
disk-cost             = off         Time of each disk read or write: 5ms,250 (5 ms, then 250 KB/s) or off
stop-on-address-error = on          Stop, or fail the script, when the Mac makes an address error
unthrottled           = off         Don't wait for real time (headless only)
```

### Logical and physical addresses

The MMU of a 68030 (IIx, IIcx, SE/30) turns the *logical* addresses of the programs into
*physical* ones.  The debugger only uses logical addresses, everywhere: registers, `x`,
`disas`, breakpoints and watchpoints.  They are those of the program that is stopped.

`info mmu <addr>` gives the physical one, and says why a page can't be used:

```
(dbg) info mmu
TC=80F84500  (on, pages of 32768 bytes)
CRP=7FFF0002 40800050  SRP=00000000 00000000
TT0=00000000  (off)  TT1=00000000  (off)  MMUSR=0000
(dbg) info mmu $812345
Logical $00812345 = physical $40812345, modified, descriptor at physical $40800070
```

Looking doesn't change anything: neither the used bits of the tables, nor MMUSR.

### Address errors

A 68000 can't read or write a word or a long at an odd address, and no Mac can jump
to one.  The Mac then gets an address error, as on real hardware: usually a bomb with
ID 02.  A 68020 or a 68030 (Mac II, IIx) reads and writes anywhere.

The debugger stops at the start of the Mac's handler, and shows the instruction that
did it:

```
[GUEST FATAL: address error: read at $00001001
  by $003F8DA8: 3038  MOVE.W $1001, D0]
```

A script fails there.  To let the Mac show its bomb, or to test a program that
expects the error, use `set stop-on-address-error off`: the error is only printed.

If the error can't be saved, because the stack is at an odd address too, the CPU
halts until the Mac is reset.  The emulator says so, and a script fails, whatever the
setting.

In the information the Mac gets, the address is exact.  The saved PC of a 68000 can
be a word or so away from the real chip's, and registers the instruction had already
changed stay changed.

### Errors

A command that can't do what it was asked prints `Error: …` (or `Usage: …`):
an unknown command or name, an argument it doesn't understand, text left over
after the last argument, a file that can't be read.

- **In a script** the script stops there: `FAIL (line N): <the line>`, and a
  screenshot in `<script-dir>/fail-N.png`.  A `wait` that times out, `fail`, a
  fatal error in the guest, and an emulator that quits before the script's end
  do the same.
- **With `--dbg-script` alone**, the emulator then exits with status 1, or 4 if a `wait`
  timed out.  See "Exit status" in [SCRIPTING.md](SCRIPTING.md#invocation).
- **At a prompt** (`--debugger`, `--debugserver`), it stops the guest, drops the
  rest of the script and returns to the prompt.
- **`maxivmac debug`** stops at the first command that fails, with status 1.

Finding nothing (`find`, `log grep`, `guest dialog` without a dialog) is an
answer, not an error.

### Script Auto-Exit

When `--dbg-script` is used without `--debugger` or `--debugserver`, scripts auto-exit
with code 0 when all lines are consumed and the CPU is stopped.  This
means test scripts no longer need a trailing `quit` command.

The `debugger` command in a script overrides auto-exit and drops to
the interactive prompt.  Using `--debugger --dbg-script=FILE` also
keeps the interactive prompt after the script completes.

#### help

`help` with no arguments prints all commands grouped by category
(Execution, Breakpoints, Memory, Tracing, Information, Scripting,
Guest, Other).  The help output is auto-generated from the command
table, so adding a new command automatically includes it in `help`.

`help <cmd>` prints usage and a short example for that command:

```
(dbg) help break
break <location>            -- set breakpoint at address or trap name
break <location> if <cond>  -- set conditional breakpoint

<location>: hex address ($4000), trap name (GetResource), or global name (CurApName)
<cond>:     <reg> <op> <value> [&& ...],  e.g. d0 == 0 && a0 > $1000

Example:
  break GetResource
  break $408000 if d0 != 0
```

---

## Conditions

Conditional breakpoints support a minimal expression language:

```
<reg> <op> <value>
```

- `<reg>` — `d0`–`d7`, `a0`–`a7`, `pc`, `sr`, `sp`, or a global name
- `<op>` — `==`, `!=`, `<`, `>`, `<=`, `>=`, `&` (bitwise AND nonzero)
- `<value>` — hex (`$FF`, `0xFF`) or decimal

Multiple conditions can be joined with `&&`:
```
(dbg) break $4000 if d0 == 0 && a0 > $1000
```

Parenthesized dereferences support size suffixes:
- `(a0 + 22).b` — read byte at A0+22
- `(a0 + 22).w` — read word at A0+22
- `(a0 + 22).l` — read long at A0+22 (default when no suffix)

```
(dbg) break HFSDispatch if d0 == 9 && (a0 + 22).w == $8300
(dbg) print (a0 + 22).w
$00008300 (33536)
```

---

## Implementation

- `m68k_go_MaxCycles()` calls `Debugger::instructionHook()` before each
  instruction.  Watchpoints, stepping, breakpoints and the prompt all happen
  there.  After it, the CPU fetches the instruction again if a command changed
  the PC or memory.
- `DoCodeA()` calls `trapHook()`: trap breakpoints, and text capture.
- `get_byte_ext()` and friends call `memoryHook()`, which only notes the hit.
  An active watchpoint turns off the CPU's memory shortcuts, so that every
  access gets there.
- Screen breakpoints, timeouts and signals are checked once per tick.
- Every breakpoint goes through `Debugger::shouldFire()` and `fire()`, and every
  command line through `runLine()`.
- `cmd_util.h` has what commands share: `PeekMem()` to read memory without side
  effects, and argument parsing that reports what it doesn't understand.

Without `--debugger` or `--debugserver` the cost is one test per instruction.

---

## Debug Server Mode

### Motivation

The interactive `--debugger` mode reads from stdin and writes to
stdout.  This is ideal for a human sitting at a terminal, but awkward
for automation agents (CI scripts, AI coding assistants, test harnesses)
that want to send a single command and get a single response.

Debug server mode exposes the same command set over a Unix domain
socket, separating the emulator process from the debugger client.

### Activation

```
maxivmac --debugserver[=PATH] [other options…]
```

When `--debugserver` is passed, the emulator starts paused (same as
`--debugger`) but instead of reading stdin, it listens on a Unix
domain socket at `PATH`.  If `PATH` is omitted, the default is
`/tmp/maxivmac-dbg-<PID>.sock`.  The socket path is printed to stderr
on startup:

```
debugserver: listening on /tmp/maxivmac-dbg-42.sock
```

The `--debugger` and `--debugserver` flags are mutually exclusive.

### Client Mode

When `argv[1]` is `debug`, the binary acts as a thin debugger client
instead of an emulator.  No emulator initialization occurs — the
`debug` subcommand is intercepted before any emulator setup.

```
# One-shot: send command, print response, exit
maxivmac debug "info reg"
maxivmac debug 'break $00400000'
maxivmac debug "step 5"

# Multi-command: semicolons separate commands in one-shot mode
maxivmac debug 'break $4000; run'
maxivmac debug "info reg; info insn"

# Script file: read commands from file
maxivmac debug --script=session.dbg

# Interactive: readline loop talking to the server
maxivmac debug

# Explicit socket path (when multiple servers are running)
maxivmac debug --socket=/tmp/maxivmac-dbg-42.sock "print d0"
```

Quote commands with single quotes when they contain `$`, or the shell replaces
it: `maxivmac debug 'print $d0'` prints the number $D0.

One-shot commands and `--script` stop at the first command that fails, and the
client then exits with status 1.  It also does when a `wait` times out, or when
the emulator goes away without being told to `quit` or `exit`.

**Socket auto-discovery:** when `--socket` is not provided, the client
looks for a single `/tmp/maxivmac-dbg-*.sock` file, after deleting those of
emulators that are gone.  If exactly one exists, it connects.  If multiple exist, it lists them and exits with
an error asking the user to specify `--socket=`.

### Working with a running guest

`continue &` answers at once and leaves the guest running.  Clients can then
come and go:

```sh
maxivmac debug "continue &"
maxivmac debug "info reg"                     # paused only while this runs
maxivmac debug 'guest click icon "TeachText" double; wait for 2s; guest screen'
maxivmac debug "interrupt"                    # stop it, e.g. to step
```

- A `wait` started this way leaves the guest running when it is over.
- `wait script` answers when the script that is running is over, and at once if
  there is none.
- `checkpoint` and `restore` go back to an earlier state of the whole Mac: see
  [SCRIPTING.md](SCRIPTING.md#checkpoint-restore).
- `step`, `next` and `finish` need a stopped guest.
- If a breakpoint stops the guest while no client is connected, the next
  client is told why.
- Ctrl-C in a client that waits for an answer stops the guest; a second one
  ends the client.
- A client that leaves, even in the middle of a `continue`, doesn't affect
  the guest.

`SIGTERM` ends the server, running or stopped.

### Protocol

Text-based, one command per line.  Each response is terminated by an
ASCII EOT byte (`\x04`) on a line by itself, with a NAK byte (`\x15`) before it
if the command failed:

```
Client → Server:  step 5\n
Server → Client:  $00400E2A: 4E75  RTS\n
                   $0040087C: 2F00  MOVE.L D0, -(A7)\n
                   \x04\n
```

The server accepts one client connection at a time (serialized).
A second one is refused with an error.  The emulator is single-threaded:
it looks for commands once per tick while the guest runs.  While a client
waits for an answer, the server accepts only `interrupt` from it.

**One-shot mode:** connect → send → read until EOT → print → close.

**Interactive client mode:** keep the connection open, loop on
readline, send each line, read until EOT, print.

### Personas

**Colin** — an AI coding assistant that needs to inspect emulated Mac
state.  Colin launches the emulator with `--debugserver`, then sends
individual commands and parses the responses programmatically.

---

## Scripting & Automation

The debugger includes high-level scripting commands for driving the
guest OS — launching apps, typing text, waiting for screen output,
and clicking dialog buttons.  Combined with `--dbg-script`, these
enable fully automated test scenarios.

### Input Injection

| Command | Description |
|---------|-------------|
| `guest type "text"` | Type a string as keyboard input (MacRoman) |
| `guest key <name>` | Press a named key (Return, Escape, Tab, F1–F15, arrows, etc.) |
| `guest key cmd-<k>` | Key with modifiers (cmd, shift, option, ctrl) |
| `guest key <name> hold <duration>` | Hold the key longer (default 100 ms) |
| `guest keydown <keyspec>` / `guest keyup <keyspec>` | Press and keep down, then release (`shift`, `escape`, `cmd-Q`) |
| `guest clearkeys` | Flush all pending key events from the queue |

```
(dbg) guest type "Hello, world!"
type "Hello, world!"
(dbg) guest key Return
(dbg) guest key cmd-s
```

Keys are injected as timed events into the event queue.  Each key is
held 100 ms of guest time (6 ticks, at any speed) with 100 ms between
the keys of `guest type`, so code that polls `KeyMap`/`GetKeys` once
per tick sees it; `hold <duration>` and `gap <duration>` change that.
`guest keydown`/`keyup` wait until the guest has seen the event.
See SCRIPTING.md, "Key timing".

### Wait Commands

| Command | Description |
|---------|-------------|
| `wait text "pattern" [timeout]` | Suspend script until captured text contains pattern |
| `wait screen "ref.png" [timeout] [pct]` | Suspend script until screen matches reference |
| `wait for <duration>` | Suspend script for an amount of emulated time (`2s`, `500ms`) |
| `wait off [timeout]` | Suspend script until guest power-off |
| `wait <addr\|symbol> [timeout]` | Suspend script until address is reached |
| `wait trap <name> [timeout]` | Suspend script until trap fires |
| `fail "message"` | Immediately fail the script with an error |

Timeout and duration values accept human-readable formats:
- `5s` — 5 seconds of emulated time
- `500ms` — 500 milliseconds
- `5M` — 5 million scaled cycles
- `100k` — 100 thousand scaled cycles
- `40000000` — raw scaled cycle count
- `off` / `none` — no timeout (infinite)

**Units.** Raw counts are *scaled* cycles: 68K cycles × 64
(`kCycleScale`), the unit of the emulator's internal clock.  A second
is the CPU time of one second on the real machine: about 501 M scaled
cycles on an 8 MHz Plus/SE, 1 G on a 16 MHz Mac II.  At 1× speed this is
exactly the guest's clock (`Ticks`, `Time`).  At higher speeds the guest
gets more CPU per tick, so its clock advances more slowly than the
duration: `wait for 10s` at 16× moves `Ticks` by about 38, not 600.
To run a script quickly at 1×, use `--headless --unthrottled`: `wait for 10s`
is then 10 s for the Mac too, and takes about half a second.
Messages print both forms, e.g. `5013468970 scaled cycles (~10.00s)`.

```
(dbg) set default-timeout 10s
(dbg) wait text "Save changes"
(dbg) wait for 1M
(dbg) wait text "File" 5s
```

`wait text` matches against text captured from DrawString, DrawText,
StdText, and TextBox traps.  Text is converted from MacRoman to UTF-8
before matching.

`wait screen` compares the current frame buffer with a reference PNG,
pixel by pixel.  It does not recognise text.

`wait for` simply pauses script execution for the given duration,
allowing the guest to run freely.

On a timeout the script fails with `TIMEOUT (line N): …`: see "Errors".

### Guest OS Control

All guest interaction commands use the `guest` prefix.

| Command | Description |
|---------|-------------|
| `guest launch "path"` | Launch application via SharedDrive INIT |
| `guest exittoshell` | Quit current app (ExitToShell via INIT) |
| `guest shutdown` | Shut down the guest (via INIT) |
| `guest reboot` | Flush the disks, then restart, like the overlay's Reboot |
| `guest reset` | Restart at once, a power cut; disks stay in |
| `guest disk list` | Show the disks in the drives, and if their changes are kept |
| `guest disk insert <path>` | Put a disk image in the first free drive |
| `guest disk keep <drive> on\|off` | Keep or discard the changes to a disk (see SCRIPTING.md) |
| `guest disk box` | Show or use the box of disks (see SCRIPTING.md) |
| `guest cd list` | Show the CD-ROM drives, and their discs |
| `guest cd insert <id> <path>` | Insert or change the disc of a drive (see SCRIPTING.md) |
| `guest cd eject <id>` | Take the disc out |
| `guest clipboard` | Show, `set` or `save` the host clipboard as the guest sees it (see SCRIPTING.md) |

```
(dbg) guest launch "Shared:Apps:THINK C 5:THINK Project Manager"
(dbg) guest exittoshell
(dbg) guest shutdown
```

`launch` queues a command for the INIT, which starts the application
the next time the front application asks for an event.  The path uses Mac
`:` separators.  See [SCRIPTING.md](SCRIPTING.md#guest-launch).

### What is on screen, and clicking it by name

| Command | Description |
|---------|-------------|
| `guest screen` | List applications, menus, windows, buttons and text, with positions |
| `guest menu ["title"]` | List all menus, or one, with their items |
| `guest menu "title" "item"` | Choose a menu item |
| `guest click button "title"` | Click a button, checkbox or radio button of the front window |
| `guest click icon "name" [double]` | Click an icon in the Finder |
| `guest click text "text" [double]` | Click visible text |
| `guest click <x> <y> [double]` | Click at a position |
| `guest dialog` | Dump the front dialog's item list, with its raw rectangles |

See [SCRIPTING.md](SCRIPTING.md#guest-screen-and-using-the-mac-by-name) for the
listing and how names match.

Under MultiFinder and System 7 each application has its own window and menu
lists, which are in low memory only while it runs.  The emulator notes them each
time an application asks for an event, so the listing covers all of them.

### Mouse

| Command | Description |
|---------|-------------|
| `guest drag <x1> <y1> <x2> <y2> [steps]` | Press at (x1,y1), move with the button held, release at (x2,y2) |
| `guest mousedown [<x> <y>]` | Press the button (moving first if a point is given) |
| `guest mousemove <x> <y>` | Move the mouse |
| `guest mouseup [<x> <y>]` | Release the button (moving first if a point is given) |

`guest click` holds the button for 5 ticks (80 ms) in one place, so it can't choose a menu item: use
`guest drag` from the menu title to the item, e.g. `guest drag 20 10 40 28`
for the first item of the Apple menu, or `guest menu`.  Events are spaced in guest ticks
(the guest takes at most one mouse event per tick), and the script
waits until the last one is delivered.  The application must be idle
when the gesture starts.

### Screenshots and watchdogs

| Command / signal | Description |
|------------------|-------------|
| `guest screenshot "name"` | Save the screen to `<script-dir>/name.png` |
| `kill -USR1 <pid>` | Save `<script-dir>/signal-<n>.png` and keep running |
| `kill -TERM <pid>` | (script mode) save `<script-dir>/killed.png`, flush, exit 143 |
| `--time-limit=SECONDS` | After this much real time, save `<script-dir>/time-limit.png` and exit 124 |

The signal messages say which script line is waiting, which is what a
watchdog wants to know about a hung script.  Debugger output is flushed
after every line, so a redirected log is complete when the emulator is
killed.

### Text Display

| Command | Description |
|---------|-------------|
| `guest showtext on` | Echo all captured guest text to console |
| `guest showtext off` | Stop echoing captured text |

```
(dbg) guest showtext on
showtext on
(dbg) c
[text] DrawString: "Shared Drive.π"
[text] DrawString: "Finder"
[text] TextBox: "Welcome to Macintosh"
```

Text is captured from DrawString, DrawText, StdText, and TextBox traps.
MacRoman characters are converted to UTF-8 for display (e.g. `0xB9` →
`π`).  This is useful for debugging dialog content and verifying what
text the guest is rendering.

### Example: Automated Build Script

```bash
# build.dbg — compile a THINK C project automatically
run
wait text "Shared Drive"
set default-timeout 20s
guest launch "Shared:Apps:THINK C 5:THINK Project Manager"
wait text "THINK Project"
guest key cmd-o
wait text "Open"
guest type "MyProject.π"        # Option characters work too
guest key Return
wait for 1M
guest key cmd-k
wait text "Done"
# handle "Save?" dialog
wait text "Save"
guest dialog
guest click button "Yes"
wait for 5M
guest shutdown
```

---

## Non-Goals (for now)

- **Source-level debugging** — no C/Pascal source correlation.
- **GDB RSP / MI protocol** — the debug server uses a simpler
  text protocol suited to the single-threaded emulator.
- **GUI** — command-line only; a future ImGui panel may wrap this.
- **Multi-threading** — the 68K is single-core; no thread awareness.
- **Script files** — supported via `--dbg-script=FILE`,
  the interactive `source` command, and `maxivmac debug --script=FILE`.

---

## Example Session

```
$ maxivmac --debugger --rom MacPlus.ROM --disk system6.hfs

maxivmac debugger — type 'help' for commands
Loaded 681 trap symbols, 160 low-memory globals
Stopped at $00400000 (reset vector)

(dbg) break GetResource
Breakpoint 1 on trap GetResource ($A9A0)

(dbg) break $00408000
Breakpoint 2 at $00408000

(dbg) watch CurApRefNum
Watchpoint 3 on write to CurApRefNum ($0900, 2 bytes)

(dbg) run
[running]
Watchpoint 3 hit: CurApRefNum ($0900)
  Old value: $0000
  New value: $0002
Stopped at $00401C2E (insn #48201)

(dbg) info reg
D0=00000002  D1=00000000  …
PC=00401C2E  SR=0000 [--------]

(dbg) c
[running]
Breakpoint 1 hit: GetResource ($A9A0)
Stopped at $00408C00 (insn #102844)

(dbg) x/2w (a7)
$FFFE00: 5459 5854

(dbg) commands 1
> trace insn on
> finish
> trace insn off
> continue
> end

(dbg) c
[running]
Breakpoint 1 hit: GetResource ($A9A0)
102900 00408C00: 48E7 …
102901 00408C04: 2F00 …
… (instruction log of GetResource internals) …
102988 00408CFA: 4E75   RTS
[finished GetResource, 88 instructions]
[running]
Breakpoint 1 hit: GetResource ($A9A0)
103500 00408C00: 48E7 …
…

(dbg) delete 1
(dbg) trace traps GetResource Get1Resource
Tracing 2 traps

(dbg) trace traps +OpenResFile -GetResource
  + filter: OpenResFile ($A997)
  - filter: GetResource ($A9A0)
Trap tracing enabled (filtered)

(dbg) c
[running]
[TRAP] $A9A0 GetResource  pc=$40A010 sp=$FFFC00
[TRAP] $A81F Get1Resource  pc=$40A044 sp=$FFFC00
…

(dbg) quit
```
