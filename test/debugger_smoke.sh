#!/bin/bash
# Debugger smoke tests — feed commands via stdin and verify output.
set -e

MAXIVMAC="${1:-./bld/macos/maxivmac}"
case "$MAXIVMAC" in /* | [A-Za-z]:*) ;; *) MAXIVMAC="$PWD/$MAXIVMAC" ;; esac
ROM=""

# Find a ROM file and determine model
for r in data/roms/MacPlus.ROM data/roms/MacII.ROM roms/MacPlus.ROM roms/MacII.ROM roms/MacSE.ROM MacII.ROM; do
    if [ -f "$r" ]; then
        ROM="$r"
        # Extract model name from ROM filename
        MODEL=$(basename "$r" .ROM)
        break
    fi
done

if [ -z "$ROM" ]; then
    echo "SKIP: no ROM file found"
    exit 0
fi

SERVER_PID=""
cleanup() {
    [ -n "${SOCK:-}" ] && rm -f "$SOCK"
    # It writes to its disk before it ends
    [ -n "$SERVER_PID" ] && kill $SERVER_PID 2>/dev/null && wait $SERVER_PID 2>/dev/null || true
    [ -n "${DISK_TMP:-}" ] && rm -f "$DISK_TMP"
    [ -n "${SERVER_DIR:-}" ] && rm -rf "$SERVER_DIR"
    return 0
}
trap cleanup EXIT

# For the files of the tests, and maxivmac's data folder instead of the user's own
SERVER_DIR="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-smoke.XXXXXX")"
USERDIR="--userdir=$SERVER_DIR/user"

PASS=0
FAIL=0

check() {
    local desc="$1"
    local input="$2"
    local pattern="$3"

    output=$(printf '%s\n' "$input" | $MAXIVMAC "$USERDIR" --debugger --headless --model="$MODEL" --rom "$ROM" 2>/dev/null || true)
    if echo "$output" | grep -qF -- "$pattern"; then
        echo "  PASS: $desc"
        PASS=$((PASS + 1))
    else
        echo "  FAIL: $desc (expected '$pattern')"
        echo "  Output: $(echo "$output" | head -10)"
        FAIL=$((FAIL + 1))
    fi
}

echo "Debugger smoke tests (ROM: $ROM)"
echo "================================"

# Test 1: startup banner and prompt
check "startup banner" "quit" "(dbg)"

# Test 2: help command
check "help command" "help
quit" "Execution:"

# Test 3: info reg
check "info reg" "info reg
quit" "D0="

# Test 4: step and see instruction
check "step command" "step
quit" "step completed"

# Test 5: set breakpoint
check "set breakpoint" "break \$400000
info break
quit" "Breakpoint"

# Test 6: info traps
check "info traps" "info traps Get
quit" "TrapWord"

# Test 7: info globals
check "info globals" "info globals Cur
quit" "CurAp"

# Test 8: print expression
check "print hex" "print \$1234
quit" "00001234"

# Test 9: examine memory
check "examine memory" "x/4b \$400000
quit" "\$00400000:"

# Test 10: watch command
check "watch command" "watch \$0900
info break
quit" "watchpoint"

# Test 11: trace traps replace-all filter
check "trace traps filter" "trace traps GetResource OpenResFile
quit" "+ filter: GetResource"

# Test 12: trace traps incremental add
check "trace traps +add" "trace traps GetResource
trace traps +OpenResFile
quit" "+ filter: OpenResFile"

# Test 12b: trace traps + as first command (only that trap, not all)
check "trace traps + first-use" "trace traps +GetFileInfo
info trace
quit" "+GetFileInfo"

# Test 13: trace traps incremental remove
check "trace traps -remove" "trace traps GetResource OpenResFile
trace traps -GetResource
quit" "- filter: GetResource"

# Test 14: trace traps mixed +/-
check "trace traps +/- mixed" "trace traps GetResource
trace traps +OpenResFile -GetResource
quit" "- filter: GetResource"

# Test 15: info trace (all off)
check "info trace off" "info trace
quit" "Trap tracing: off"

# Test 16: info trace (filtered, shows +list)
check "info trace filtered" "trace traps GetResource
info trace
quit" "+GetResource"

# Test 17: trace traps -name from all removes from all
check "trace -from all" "trace traps on
trace traps -StripAddress
info trace
quit" "-StripAddress"

# Test 18: info trace on (all traps)
check "info trace on" "trace traps on
info trace
quit" "Trap tracing: on"

# Test 19: HOpen is distinct from Open
check "trace traps HOpen distinct" "trace traps +HOpen
info trace
quit" "+HOpen"

# Test 20: Open does not include HOpen
check "trace traps Open not HOpen" "trace traps +Open
info trace
quit" "+Open"

# Test 21: HGetVol resolves (WDParam struct)
check "trace traps HGetVol" "trace traps +HGetVol
info trace
quit" "+HGetVol"

# Test 22: info via
check "info via" "info via
quit" "VIA1:"

# Test 23: info scrap (may be uninitialized at boot, but command must not crash)
check "info scrap" "info scrap
quit" "ScrapState"

# Test 24: info globals --section
check "info globals --section" "info globals --section MemoryMgr
quit" "MemTop"

# Test 25: info console (buffer may be empty at boot)
check "info console" "info console
quit" "console"

# Test 26: help mentions info via
check "help mentions via" "help info
quit" "via"

# Test 27: help mentions info scrap
check "help mentions scrap" "help info
quit" "scrap"

# Test 28: help mentions info console
check "help mentions console" "help info
quit" "console"

# Tests 29-30: PC is the address of the instruction about to run (DBG-1)
# hex OFFSET LENGTH: bytes of the ROM
hex() { od -An -v -tx1 -j "$1" -N "$2" "$ROM" | tr -d ' \n' | tr a-f A-F; }
START=$(hex 4 4)     # reset vector
OPCODE=$(hex $((0x$START & 0xFFFF)) 2)
check "PC at the first instruction" "quit" "\$$START: $OPCODE"
check "info reg PC" "info reg
quit" "PC=$START"

# Test 31: a breakpoint shows its own address
NEXT=$(printf 'step\nquit\n' | $MAXIVMAC "$USERDIR" --debugger --headless --model="$MODEL" --rom "$ROM" 2>/dev/null |
    sed -n 's/^\$\([0-9A-F]*\):.*/\1/p' | tail -1)
check "PC at a breakpoint" "break \$$NEXT
run
print pc
quit" "\$$NEXT ("

# One session for the memory, register and watchpoint commands.  Code goes to
# RAM: at \$600000 on a Plus that has just started, before it switches ROM off \$0.
SESSION=""
expect() {
    if echo "$SESSION" | grep -qF -- "$2"; then
        echo "  PASS: $1"
        PASS=$((PASS + 1))
    else
        echo "  FAIL: $1 (expected '$2')"
        FAIL=$((FAIL + 1))
    fi
}
if [ "$MODEL" = MacPlus ]; then
    SESSION=$($MAXIVMAC "$USERDIR" --debugger --headless --model=MacPlus --rom "$ROM" 2>/dev/null <<'EOF' || true
set *$600100.w = $7605
set *($600100 + 2).l = $33FCBEEF
set *$600106.l = $00600200
set *$60010A.l = $4EB90060
set *$60010E.w = $0200
set *$600110.l = $76077608
set *$600200.w = $4EF9
set *$600206.l = $4E714E75
set *$600202.l = $00600206
set sp = $600400
set pc = $600100
step
print d3
watch $600300 2 if val == $1234
watch $600300 2
set *$600106.l = $00600300
continue
next
next
print d3 + $700
set a0 = $600100
x/2wx a0
set *$400000.w = 1
set *$600000 = $123
x/2b $EFE1FE
print ($EFE1FE).b
x/i $EFE1FE
guest type "日"
find/1 $600100 $600200 76 ??
find $600100 $600200 "3"
break $400000 if (a0).w == $7605
break $400000 if d0 == 1 && foo == 2
tbreak nosuch
info break
wait screen "nothere.png"
quit
EOF
)
    expect "set pc, then step runs there" "\$00000005 (5)"
    expect "watchpoint shows old and new values" "  new value: \$BEEF"
    expect "watchpoint shows who wrote" "by the instruction at \$00600102"
    expect "next steps over a call" "\$00000707 "
    expect "x/2wx" "\$00600100: 7605 33FC"
    expect "writing to ROM is an error" "Error: \$00400000 can't be written"
    expect "a value too big is an error" "Error: \$123 doesn't fit"
    expect "x doesn't read devices" "\$00EFE1FE: -- --"
    expect "print doesn't read devices" "Error: no memory at \$00EFE1FE"
    expect "disassembling a device" "\$00EFE1FE: (no memory here)"
    expect "characters a Mac doesn't have" "characters that a Mac doesn't have"
    expect "find hex bytes" "\$00600100: 76 05"
    expect "find text" "\$00600102: 33"
    expect "condition with a size" "condition: (a0).w == \$7605"
    expect "condition checked when set" "unknown symbol 'foo'"
    expect "missing reference image" "Error: cannot load the reference image"
fi

# refuse DESCRIPTION PATTERN ARGS...: must fail cleanly (exit 2) with PATTERN
refuse() {
    local desc="$1" pattern="$2" rc=0
    shift 2
    output=$($MAXIVMAC "$USERDIR" "$@" 2>&1 </dev/null) || rc=$?
    if [ $rc -eq 2 ] && echo "$output" | grep -qF -- "$pattern"; then
        echo "  PASS: $desc"
        PASS=$((PASS + 1))
    else
        echo "  FAIL: $desc (exit $rc, expected 2 and '$pattern')"
        FAIL=$((FAIL + 1))
    fi
}

# Tests 32-34: no machine, or an unknown one (UI-15)
refuse "headless without a machine" "--headless needs a machine" --headless
refuse "headless with only a disk" "--headless needs a machine" --headless extras/disks/6.0.8.hfs
refuse "unknown model" "unknown model 'MacIIci'" --headless --model=MacIIci

echo ""
echo "Results: $PASS passed, $FAIL failed"

if [ $FAIL -gt 0 ]; then
    exit 1
fi
echo "All debugger smoke tests passed."

# --- Debug Server Tests ---

case "$(uname -s)" in *_NT*)
    echo "SKIP: debug server tests (there is none on Windows)"
    exit 0
    ;;
esac

echo ""
echo "Debug server tests (ROM: $ROM)"
echo "=============================="

# Find a disk image for the server tests (a copy: the emulator writes to it)
DISK=""
for d in extras/disks/6.0.8.hfs 608.hfs disk.hfs; do
    if [ -f "$d" ]; then
        DISK_TMP="$(mktemp "${TMPDIR:-/tmp}/maxivmac-smoke.XXXXXX")"
        cp "$d" "$DISK_TMP"
        DISK="$DISK_TMP"
        break
    fi
done

if [ -z "$DISK" ]; then
    echo "SKIP: no disk image found for server tests"
    exit 0
fi

# Start emulator in server mode
# From a directory of its own: a wait that times out saves a screenshot there
(cd "$SERVER_DIR" && exec $MAXIVMAC "$USERDIR" --debugserver --headless --model="$MODEL" "$DISK") &
SERVER_PID=$!

# Wait for socket to appear
SOCK="/tmp/maxivmac-dbg-${SERVER_PID}.sock"
for i in $(seq 1 30); do
    [ -S "$SOCK" ] && break
    sleep 0.1
done

if [ ! -S "$SOCK" ]; then
    echo "  FAIL: debug server socket did not appear"
    exit 1
fi

SPASS=0
SFAIL=0

scheck() {
    local desc="$1"
    local cmd="$2"
    local pattern="$3"

    output=$($MAXIVMAC debug --socket="$SOCK" "$cmd" 2>/dev/null || true)
    if echo "$output" | grep -q "$pattern"; then
        echo "  PASS: $desc"
        SPASS=$((SPASS + 1))
    else
        echo "  FAIL: $desc (expected '$pattern')"
        echo "  Output: $(echo "$output" | head -10)"
        SFAIL=$((SFAIL + 1))
    fi
}

# Test: one-shot info reg
scheck "server info reg" "info reg" "D0="

# Test: step and verify PC changes
PC1=$($MAXIVMAC debug --socket="$SOCK" "print pc" 2>/dev/null | head -1)
$MAXIVMAC debug --socket="$SOCK" "step" >/dev/null 2>&1
PC2=$($MAXIVMAC debug --socket="$SOCK" "print pc" 2>/dev/null | head -1)
if [ "$PC1" != "$PC2" ]; then
    echo "  PASS: step advances PC"
    SPASS=$((SPASS + 1))
else
    echo "  FAIL: PC did not change after step ($PC1 -> $PC2)"
    SFAIL=$((SFAIL + 1))
fi

# Test: set and read breakpoint
scheck "server break command" "break \$400000" "Breakpoint"
scheck "server info break" "info break" "400000"

# Test: auto-discovery (no --socket)
output=$($MAXIVMAC debug "info reg" 2>/dev/null || true)
if echo "$output" | grep -q "D0="; then
    echo "  PASS: auto-discovery"
    SPASS=$((SPASS + 1))
else
    echo "  FAIL: auto-discovery (expected 'D0=')"
    echo "  Output: $(echo "$output" | head -10)"
    SFAIL=$((SFAIL + 1))
fi

# status DESCRIPTION EXPECTED_STATUS EXPECTED_LINE COMMANDS
status() {
    local rc=0
    output=$($MAXIVMAC debug --socket="$SOCK" "$4" 2>/dev/null) || rc=$?
    if [ $rc -eq "$2" ] && echo "$output" | grep -qF -- "$3" && ! echo "$output" | grep -qF "000000DE"; then
        echo "  PASS: $1"
        SPASS=$((SPASS + 1))
    else
        echo "  FAIL: $1 (exit $rc, expected $2 and '$3')"
        SFAIL=$((SFAIL + 1))
    fi
}

# Tests: exit status of the client
status "commands that work" 0 "00000002" "print 1; print 2"
status "stops at the first error" 1 "Unknown command 'bogus'" "print 1; bogus; print 222"
status "semicolon in quotes" 0 'type "a;b"' 'guest type "a;b"'
status "a wait that times out" 1 "TIMEOUT" 'wait text "never" 50ms'
status "still there after a timeout" 0 "00000003" "print 3"

# Tests: a running guest.  Clients come and go while it runs.
status "continue in the background" 0 "[running]" "continue &"
status "commands while it runs" 0 "00000004" "print 4; info reg"
REFUSED=0
for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    $MAXIVMAC debug --socket="$SOCK" "print 8" >/dev/null 2>&1 || REFUSED=$((REFUSED + 1))
done
if [ $REFUSED -eq 0 ]; then
    echo "  PASS: clients one right after the other"
    SPASS=$((SPASS + 1))
else
    echo "  FAIL: clients one right after the other ($REFUSED of 20 refused)"
    SFAIL=$((SFAIL + 1))
fi
status "no step while it runs" 1 "interrupt' it first" "step"
status "a wait while it runs" 0 "00000005" "wait for 200ms; print 5"
status "still running after the wait" 1 "interrupt' it first" "next"
status "interrupt" 0 "[interrupted]" "interrupt"
status "interrupt when stopped" 0 "already stopped" "interrupt"

# Test: a second client is refused; Ctrl-C in the first stops the guest.
# Background jobs of a script ignore SIGINT, hence the -m.
set -m
$MAXIVMAC debug --socket="$SOCK" "continue; print 6" >"$SERVER_DIR/ctrlc.txt" 2>/dev/null &
CLIENT=$!
set +m
sleep 0.5
status "a second client is refused" 1 "another client is connected" "print 7"
kill -INT $CLIENT
RC=0
wait $CLIENT || RC=$?
if [ $RC -eq 0 ] && grep -qF "[interrupted]" "$SERVER_DIR/ctrlc.txt" && grep -qF 00000006 "$SERVER_DIR/ctrlc.txt"; then
    echo "  PASS: Ctrl-C in the client"
    SPASS=$((SPASS + 1))
else
    echo "  FAIL: Ctrl-C in the client (exit $RC)"
    SFAIL=$((SFAIL + 1))
fi

# Test: a client killed while it waits leaves the guest running
$MAXIVMAC debug --socket="$SOCK" "continue" >/dev/null 2>&1 &
CLIENT=$!
sleep 0.3
kill -9 $CLIENT
wait $CLIENT 2>/dev/null || true
sleep 0.2
status "still running without its client" 1 "interrupt' it first" "step"
status "interrupt it later" 0 "[interrupted]" "interrupt"

# Test: a guest string may contain the bytes that end an answer ($04, $15)
status "control characters in a string" 0 'x..y"' \
    'set *$320.l = $04780415; set *$324.b = $79; set *$312.l = $320; x/t $300 IOParam'

# Test: SIGTERM ends a server that waits for a command.  Not this one: quit is
# tested below.
$MAXIVMAC "$USERDIR" --debugserver="$SERVER_DIR/term.sock" --headless --model="$MODEL" >/dev/null 2>&1 &
TERM_PID=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do
    [ -S "$SERVER_DIR/term.sock" ] && break
    sleep 0.1
done
sleep 0.3
kill -TERM $TERM_PID
for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
    kill -0 $TERM_PID 2>/dev/null || break
    sleep 0.1
done
if kill -0 $TERM_PID 2>/dev/null; then
    echo "  FAIL: SIGTERM at the prompt"
    SFAIL=$((SFAIL + 1))
    kill -9 $TERM_PID
else
    echo "  PASS: SIGTERM at the prompt"
    SPASS=$((SPASS + 1))
fi
wait $TERM_PID 2>/dev/null || true

# Test: quit (terminates server)
status "quit" 0 "Quitting" "quit; print 222"
wait $SERVER_PID 2>/dev/null || true
SERVER_PID=""

# Verify socket cleaned up
if [ -S "$SOCK" ]; then
    echo "  WARN: socket not cleaned up"
    rm -f "$SOCK"
fi

echo ""
echo "Server results: $SPASS passed, $SFAIL failed"

TOTAL_PASS=$((PASS + SPASS))
TOTAL_FAIL=$((FAIL + SFAIL))
echo "Total results: $TOTAL_PASS passed, $TOTAL_FAIL failed"

if [ $TOTAL_FAIL -gt 0 ]; then
    exit 1
fi
echo "All debugger + server smoke tests passed."
