#!/bin/sh
# Script integration tests: boot the reference disk headless and drive the
# emulated Mac with the .dbg scripts in test/scripts/.
#
# Usage:  test/run_script_tests.sh [path/to/maxivmac [NAME...]]   (only these tests, or '*-MacPlus*')
#         (or EMU=path/to/maxivmac test/run_script_tests.sh)
# Exit:   0 if every test passes.  KEEP=1 keeps the work directory.
#
# The tests run in parallel, JOBS at a time (default: one per CPU).
# Each test copies its script into its own directory under a temporary work
# directory and runs the emulator from a different current directory, with
# a fresh copy of extras/disks/6.0.8.hfs (System 6.0.8).  Needs the ROMs in
# data/roms/.  On Windows it needs the shell of MSYS2, and skips the tests of what
# the emulator can't do there.
#
# A test that starts a Mac twice from the same disk must choose Shut Down in between, unless a
# power cut is what it tests.  Quitting is one: the lengths of open files are still in the Mac's
# memory, and a System file that is cut short no longer starts.  See docs/features/COW.md.

set -u

# native PATH: as the emulator understands it, even inside a file.  On Windows, D:/a/b.
WINDOWS=0
native() { printf '%s\n' "$1"; }
case "$(uname -s)" in *_NT*)
	WINDOWS=1
	native() { cygpath -m "$1"; }
	;;
esac

DIR="$(native "$(cd "$(dirname "$0")/.." && pwd)")"
EMU="${1:-${EMU:-$DIR/bld/macos/maxivmac}}"
[ $# -eq 0 ] || shift
ONLY=" $* "
DISK="$DIR/extras/disks/6.0.8.hfs"
SCRIPTS="$DIR/test/scripts"

case "$EMU" in /* | [A-Za-z]:*) ;; *) EMU="$(pwd)/$EMU" ;; esac
if [ ! -x "$EMU" ]; then
	echo "ERROR: emulator not found at $EMU"
	exit 1
fi
if ! command -v cmp >/dev/null; then
	echo "ERROR: cmp not found (it is in diffutils)"
	exit 1
fi
if [ ! -f "$DISK" ] || [ ! -f "$DIR/data/roms/MacPlus.ROM" ]; then
	echo "SKIP: needs $DISK and data/roms/MacPlus.ROM"
	exit 0
fi

WORK="$(native "$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-script-tests.XXXXXX")")"
if [ ! -d "$WORK" ]; then
	echo "ERROR: no folder for the tests"
	exit 1
fi
if [ "${KEEP:-0}" = 1 ]; then
	echo "Work directory: $WORK"
else
	trap 'rm -rf "$WORK"' EXIT
fi

CPUS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"
JOBS="${JOBS:-$CPUS}"
NAMES=""  # tests started or skipped, in order
STARTED=0 # tests started
ENDED=0   # and those that ended
T=""      # current test directory
OK=1      # current test still passing

# now_ms: the time in milliseconds, or in whole seconds where date can't tell
now_ms() {
	now="$(date +%s%N)"
	case "$now" in
	*[!0-9]*) echo $(($(date +%s) * 1000)) ;;
	*) echo $((now / 1000000)) ;;
	esac
}

# is_wanted NAME: no name was asked for, or this one, or a pattern that it matches
FOUND=" " # the names and patterns of ONLY that matched a test
is_wanted() {
	[ "$ONLY" != "  " ] || return 0
	wanted=1
	set -f
	for pattern in $ONLY; do
		# shellcheck disable=SC2254
		case "$1" in $pattern) wanted=0 FOUND="$FOUND$pattern " ;; esac
	done
	set +f
	return $wanted
}

# run NAME FUNCTION [args...]: start a test in the background, in its own
# subshell, once fewer than JOBS are running.  FUNCTION calls begin and end; its
# report goes to NAME.log, and its time to NAME.time.  NAME.done says that it ended,
# whatever the way.
run() {
	is_wanted "$1" || return 0
	name="$1"
	shift
	count_ended
	while [ $((STARTED - ENDED)) -ge "$JOBS" ]; do
		sleep 0.05
		count_ended
	done
	NAMES="$NAMES $name"
	STARTED=$((STARTED + 1))
	(
		RUN_START="$(now_ms)"
		trap 'echo $(($(now_ms) - RUN_START)) >"$WORK/$name.time"; : >"$WORK/$name.done"' EXIT
		"$@" "$name"
	) >"$WORK/$name.log" 2>&1 &
}

count_ended() {
	set -- "$WORK"/*.done
	if [ -e "$1" ]; then ENDED=$#; else ENDED=0; fi
}

# not_on_windows REASON NAME FUNCTION [args...]: the same, except on Windows
not_on_windows() {
	reason="$1"
	shift
	if [ $WINDOWS = 0 ]; then
		run "$@"
	elif is_wanted "$1"; then
		NAMES="$NAMES $1"
		printf '%-28s SKIP (%s)\n' "$1" "$reason" >"$WORK/$1.log"
		: >"$WORK/$1.skipped"
	fi
}

# begin NAME SCRIPT [no-disk]: set up $T with the script and a fresh disk in $T/cwd, and a
# user data folder in $T/user, for --userdir: without it, maxivmac would use the real one.
# The disk is $IMAGE, a copy of $ORIGINAL, with its volume at $START.
begin() {
	T="$WORK/$1"
	OK=1
	IMAGE="$T/cwd/disk.hfs"
	ORIGINAL="$DISK"
	START=0
	DISK_ARG=disk.hfs
	if [ -n "$SCSI" ]; then
		IMAGE="$T/cwd/disk.img"
		ORIGINAL="$SCSI"
		START=$((96 * 512)) # after what "imgutil mkdisk" adds
		DISK_ARG=--scsi0=disk.img
	fi
	mkdir -p "$T/cwd" "$T/user"
	cp "$SCRIPTS/$2.dbg" "$T/"
	[ "${3:-}" = no-disk ] || cp "$ORIGINAL" "$IMAGE" # 100 MB
	printf '%-28s ' "$1"
}

# with_scsi ORIGINAL FUNCTION [args...]: a test whose Mac starts from this SCSI disk
SCSI=""
with_scsi() {
	SCSI="$1"
	shift
	"$@"
}

# on MODEL FUNCTION [args...]: a test for this Mac, instead of a MacPlus
MODEL=MacPlus
on() {
	MODEL="$1"
	shift
	"$@"
}

# emu MODEL SCRIPT [args...]: run headless from $T/cwd, output in $T/out.txt,
# exit status in $RC.  At 1x, unless there is a --speed, and without waiting for real
# time: nearly all the time of a test would be spent waiting.
emu() {
	model="$1"
	script="$2"
	shift 2
	emu_real "$model" "$script" --unthrottled "$@"
}

# emu_real MODEL SCRIPT [args...]: the same in real time, at 16x, as users do
emu_real() {
	model="$1"
	script="$2"
	shift 2
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model="$model" \
		--dbg-script="$T/$script.dbg" "$@" $DISK_ARG </dev/null >"$T/out.txt" 2>&1)
	RC=$?
}

# emu_open SCRIPT [args...]: emu_real on a Plus, with an input that stays open, and
# empty, until the emulator ends
emu_open() {
	script="$1"
	shift
	{
		sleep 60 &
		echo $! >"$T/sleep.pid"
		wait
	} 2>/dev/null | (
		cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus \
			--dbg-script="$T/$script.dbg" "$@" disk.hfs >"$T/out.txt" 2>&1
		rc=$?
		kill "$(cat "$T/sleep.pid")"
		exit $rc
	)
	RC=$?
}

# emu_bg MODEL SCRIPT LOG [args...]: emu_real in the background; PID in $BG
emu_bg() {
	model="$1"
	script="$2"
	log="$3"
	shift 3
	(cd "$T/cwd" && exec "$EMU" --userdir="$T/user" --headless --silent --model="$model" \
		--dbg-script="$T/$script.dbg" "$@" $DISK_ARG </dev/null >"$log" 2>&1) &
	BG=$!
}

# wait_for FILE PATTERN: poll up to 60 s for PATTERN in FILE.  Gives up at
# once if the emulator started by emu_bg has exited.
wait_for() {
	i=0
	while [ $i -lt 600 ]; do
		grep -q "$2" "$1" 2>/dev/null && return 0
		if ! kill -0 $BG 2>/dev/null; then
			grep -q "$2" "$1" 2>/dev/null
			return
		fi
		sleep 0.1
		i=$((i + 1))
	done
	return 1
}

fail() {
	[ $OK = 1 ] && echo "FAIL"
	OK=0
	echo "    $*"
}

expect_rc() { [ "$RC" = "$1" ] || fail "exit status $RC, expected $1"; }
expect_out() { grep -q "$1" "${2:-$T/out.txt}" || fail "output lacks: $1"; }
# near VALUE WANTED MARGIN WHAT
near() {
	[ -n "$1" ] && [ $(($1 - $2)) -ge -"$3" ] && [ $(($1 - $2)) -le "$3" ] ||
		fail "$4 is '$1', expected $2 (+/- $3)"
}
expect_file() { [ -f "$1" ] || fail "missing file: $1"; }
expect_no_file() { [ ! -e "$1" ] || fail "unexpected file: $1"; }
cow_files() { find "$T/user" -name '*.cow'; }
expect_no_changes() { [ -z "$(cow_files)" ] || fail "changes left: $(cow_files)"; }

end() {
	if [ $OK = 1 ]; then
		echo "PASS"
		: >"$WORK/$(basename "$T").ok"
	else
		echo "    --- last lines of $T/out.txt:"
		tail -5 "$T/out.txt" 2>/dev/null | sed 's/^/    /'
	fi
}

# ── Boot ───────────────────────────────────────────────────────────────

t_boot_wait() {
	begin "$2" boot_wait
	emu_real "$1" boot_wait
	expect_rc 0
	expect_out 'text match "Trash"'
	expect_out '^\[text\] [A-Za-z]*: "File"$'  # the text alone, without its address
	expect_file "$T/desktop.png"           # next to the script (#8)
	expect_no_file "$T/cwd/desktop.png"
	expect_no_file "$T/cwd/dbglog.txt"     # opt-in (#8)
	end
}
run boot_wait-MacPlus t_boot_wait MacPlus
run boot_wait-MacII t_boot_wait MacII
run boot_wait-MacIIFDHD t_boot_wait MacIIFDHD
for model in IIx IIcx SE30; do run boot_wait-$model t_boot_wait $model; done
run boot_wait-LC t_boot_wait LC

# On a larger screen, the ROM is patched to draw its icons elsewhere (#78).  720 puts the
# center of the screen at an odd address, and 736 at an even one.
t_large_screen() {
	begin "$3" large_screen no-disk
	DISK_ARG=""
	emu "$1" large_screen --screen="$2x474x1"
	expect_rc 0
	expect_out 'address error: jump to \$00400001'
	errors=$(grep -c 'address error' "$T/out.txt")
	[ "$errors" = 1 ] || fail "$errors address errors, expected only the jump"
	end
}
for model in Mac128K Mac512K MacPlus MacSE; do
	for width in 720 736; do
		run large_screen-$model-$width t_large_screen $model $width
	done
done

# The delays the ROM measures at startup must not depend on --speed
t_cpu_timing() {
	begin "$4" cpu_timing
	emu "$1" cpu_timing --speed="$2"
	expect_rc 0
	expect_out "^\\\$00000D00: $3"
	end
}
for speed in 1x 2x 4x 6x 8x 16x 32x; do
	run cpu_timing-MacSE-$speed t_cpu_timing MacSE $speed '0273 0115'
	run cpu_timing-MacII-$speed t_cpu_timing MacII $speed '04E5 022A'
	run cpu_timing-IIx-$speed t_cpu_timing IIx $speed '04E5 022A'
done

# A program that times a loop must find 1/speed of the time at 1x, and never 0
# (#90).  At Max the speed varies: only check that it isn't 0.
t_timed_loop() {
	begin "$3" timed_loop
	sed "s/= VIA\$/= $2/" "$SCRIPTS/timed_loop.dbg" >"$T/timed_loop.dbg"
	for speed in 1x 2x 6x 16x 32x max; do
		emu "$1" timed_loop --speed=$speed
		expect_rc 0
		times="$(sed -n 's/^\$....\(....\) (.*/0x\1/p' "$T/out.txt")"
		shortest=$(($(echo "$times" | sed -n 1p)))
		longest=$(($(echo "$times" | sed -n 2p)))
		case $speed in
		1x) at_1x=$longest ;;
		max) [ "$shortest" -gt 0 ] || fail "the shortest time at Max is 0" ;;
		*)
			expected=$((at_1x / ${speed%x}))
			near "$shortest" $expected $((expected / 20 + 2)) "shortest time at $speed"
			near "$longest" $expected $((expected / 20 + 2)) "longest time at $speed"
			;;
		esac
	done
	end
}
run timed_loop-MacPlus t_timed_loop MacPlus '$EFE9FE'
run timed_loop-MacSE t_timed_loop MacSE '$EFE9FE'
run timed_loop-MacII t_timed_loop MacII '$50F00800'
run timed_loop-IIx t_timed_loop IIx '$50F00800'
run timed_loop-LC t_timed_loop LC '$50F00800'
run timed_loop-PB100 t_timed_loop PB100 '$F70800'

# ── The ROM and sound registers, as MacTest Pro checks them ────────────

# Our patches must not change the checksum
t_rom_checksum() {
	begin "$3" rom_checksum
	sed "s/= WORDS\$/= $2/" "$SCRIPTS/rom_checksum.dbg" >"$T/rom_checksum.dbg"
	emu "$1" rom_checksum --speed=max ${4:+"$4"}
	expect_rc 0
	sums="$(sed -n 's/^\$\(........\) (.*/\1/p' "$T/out.txt")"
	computed=$(echo "$sums" | sed -n 1p)
	stored=$(echo "$sums" | sed -n 2p)
	[ -n "$stored" ] && [ "$computed" = "$stored" ] || fail "the ROM adds up to $computed, not $stored"
	end
}
run rom_checksum-MacPlus t_rom_checksum MacPlus '$FFFE'
run rom_checksum-MacSE t_rom_checksum MacSE '$1FFFE'
run rom_checksum-MacII t_rom_checksum MacII '$1FFFE'
run rom_checksum-MacIIFDHD t_rom_checksum MacIIFDHD '$1FFFE'
for model in IIx IIcx SE30; do run rom_checksum-$model t_rom_checksum $model '$1FFFE'; done
run rom_checksum-LC t_rom_checksum LC '$3FFFE' rom_checksum-LC --ram=4M
run rom_checksum-PB100 t_rom_checksum PB100 '$1FFFE'

t_asc_registers() {
	begin asc_registers asc_registers
	emu MacII asc_registers --speed=max
	expect_rc 0
	expect_out "^\\\$......A4 "
	expect_out "^\\\$......03 "
	end
}
run asc_registers t_asc_registers

# ── Timeouts and durations (#3, #4, #8) ────────────────────────────────

t_must_timeout() {
	begin must_timeout must_timeout
	emu MacPlus must_timeout
	expect_rc 4
	expect_out 'TIMEOUT (line 4).*(~2.00s)'
	expect_file "$T/fail-4.png"
	end
}
run must_timeout t_must_timeout

t_durations() {
	begin durations durations
	emu MacPlus durations --dbglog="$T/dbglog.txt"
	expect_rc 0
	expect_out 'default-timeout = .*(~5.00s)'
	expect_out 'Waiting .*(~3.00s)'
	expect_file "$T/dbglog.txt"                # --dbglog (#8)
	end
}
run durations t_durations

# ── Errors stop the script ─────────────────────────────────────────────

# t_error LINE PATTERN COMMAND NAME: a script whose line LINE fails.  Without a
# disk: these run from the first instruction on.
t_error() {
	begin "$4" short no-disk
	printf 'print 1\n%s\nprint 222\n' "$3" >"$T/bad.dbg"
	printf '\nprint 1 +\n' >"$T/inner_bad.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus \
		--dbg-script="$T/bad.dbg" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 1
	expect_out "FAIL (line $1): "
	expect_out "$2"
	grep -q '000000DE' "$T/out.txt" && fail "went on after the error"
	end
}
run error-unknown t_error 2 "Unknown command 'bogus'" 'bogus'
run error-usage t_error 2 'Usage: wait for' 'wait for ever'
run error-condition t_error 2 "unknown symbol 'nosuch'" 'break $400000 if d0 == 0 && nosuch == 1'
run error-number t_error 2 "'0x100000004' doesn't fit in 32 bits" 'print 0x100000004'
run error-point t_error 2 'Usage: guest mousemove' 'guest mousemove 65546 10'
run error-no-wait t_error 2 'Usage: wait for' 'wait for 0s'
run error-long-wait t_error 2 'Usage: wait for' 'wait for 40000000000s'
run error-long-timeout t_error 2 "unexpected '40000000000s'" 'wait off 40000000000s'
run error-exit t_error 2 'Usage: exit' 'exit 300'
run error-exit-word t_error 2 'Usage: exit' 'exit failed'
run error-leftover t_error 2 "unexpected 'Trash'" 'wait text The Trash'
run error-source t_error 2 'cannot open the script' 'source nothere.dbg'
run error-nested t_error 2 'print 1 +' 'source inner_bad.dbg'
run error-no-end t_error 3 "has no 'end'" "$(printf 'break $400000\ncommands 1')"

# A script that waits inside a sourced one, two scripts, and a missing one
t_nested() {
	begin nested short no-disk
	printf 'source inner.dbg\nprint $12\n' >"$T/outer.dbg"
	printf 'print $10\nwait for 100ms  # a comment\nprint $11\n' >"$T/inner.dbg"
	printf 'wait for 100ms\nprint $20\n' >"$T/second.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --dbg-script="$T/outer.dbg" \
		--dbg-script="$T/second.dbg" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	got="$(sed -n 's/^\$000000\(..\) (.*/\1/p' "$T/out.txt" | tr '\n' ' ')"
	[ "$got" = "10 11 12 20 " ] || fail "ran '$got' instead of '10 11 12 20 '"
	# Stopping at a breakpoint is fine at the end, but not before
	printf 'break #50\ncontinue\n\n# the end\n' >"$T/end.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --dbg-script="$T/end.dbg" \
		</dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	echo 'print 1' >>"$T/end.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --dbg-script="$T/end.dbg" \
		</dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 1
	expect_out 'stopped before the end of the script'
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --dbg-script="$T/none.dbg" \
		</dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 1
	expect_out 'cannot open the script'
	end
}
run nested t_nested

# ── Breakpoint commands in scripts (#5) ────────────────────────────────

t_bp_continue() {
	begin bp_continue bp_continue
	emu MacPlus bp_continue
	expect_rc 0
	expect_out 'Breakpoint 1: 2 command(s)'
	expect_out 'Breakpoint 2: text match "Trash"'
	expect_file "$T/from-bp.png"
	expect_file "$T/after.png"
	end
}
run bp_continue t_bp_continue

t_bp_fail() {
	begin bp_fail bp_fail
	emu MacPlus bp_fail
	expect_rc 1
	expect_out 'FAIL: error text seen'
	expect_file "$T/error.png"
	end
}
run bp_fail t_bp_fail

# ── Screen match, mouse (#8, #15) ──────────────────────────────────────

t_screen_match() {
	begin screen_match screen_match
	emu MacPlus screen_match
	expect_rc 0
	expect_out 'screen match'
	end
}
run screen_match t_screen_match

t_drag_menu() {
	begin drag_menu drag_menu
	emu MacPlus drag_menu
	expect_rc 0
	expect_out 'text match "Total Memory"'
	expect_file "$T/about.png"
	end
}
run drag_menu t_drag_menu

t_by_name() {
	begin by_name by_name
	emu MacPlus by_name
	expect_rc 0
	expect_out 'Application: "Finder"'
	expect_out '^Menus: "Apple" (22,10) "File"'
	expect_out '^  ([0-9]*,[0-9]*) "Trash"'
	expect_out '^  "About the Finder…"'
	expect_out 'text match "Total Memory"'
	end
}
run by_name t_by_name

t_checkpoint() {
	begin checkpoint checkpoint
	cp "$SCRIPTS/checkpoint_inner.dbg" "$T/"
	emu_bg MacPlus checkpoint "$T/out.txt"
	wait_for "$T/out.txt" '^Checkpoint "desktop"' || fail "no checkpoint"
	cmp -s "$DISK" "$T/cwd/disk.hfs" || fail "the disk image was written"
	wait $BG
	RC=$?
	# The second checkpoint is gone after going back to the first
	expect_rc 1
	expect_out 'FAIL (line 21): restore "2"'
	expect_out 'no checkpoint "2"; there is "desktop"'
	got="$(sed -n 's/^\$000000\(..\) (.*/\1/p' "$T/out.txt" | tr '\n' ' ')"
	[ "$got" = "11 12 13 14 15 " ] || fail "ran '$got' instead of '11 12 13 14 15 '"
	sed -n '/^Restored/,/^\$00000012/p' "$T/out.txt" >"$T/after.txt"
	expect_out '"System Folder"' "$T/after.txt"
	grep -q 'Empty Folder' "$T/after.txt" && fail "the folder is still there"
	[ "$(grep -c 'text match "Empty Folder"' "$T/out.txt")" = 2 ] || fail "no second folder"
	# The image gets what the Mac wrote before the checkpoint, not the folders
	folders() { LC_ALL=C grep -a -o 'Empty Folder' "$1" | wc -l; }
	cmp -s "$DISK" "$T/cwd/disk.hfs" && fail "the disk image was not written"
	[ $(folders "$T/cwd/disk.hfs") -eq $(folders "$DISK") ] || fail "a folder is in the image"
	expect_no_changes
	end
}
not_on_windows 'no checkpoints' checkpoint t_checkpoint

# Clients of a server whose script took a checkpoint
t_checkpoint_server() {
	begin checkpoint_server checkpoint_server
	mkdir "$T/cwd/shared"
	emu_bg MacPlus checkpoint_server "$T/server.txt" --debugserver="$T/s"
	client() { "$EMU" debug --socket="$T/s" "$1" >"$T/out.txt" 2>&1 || fail "client: $1"; }
	i=0
	while [ ! -S "$T/s" ] && [ $i -lt 50 ]; do
		sleep 0.1
		i=$((i + 1))
	done
	client 'wait script'
	expect_out 'Checkpoint "desktop"'
	try='restore; guest menu "File" "New Folder"; wait text "Empty Folder" 60s; wait for 8s; info reg'
	client "$try"
	sed -n '/Restored/,$p' "$T/out.txt" >"$T/first.txt"
	client "$try"
	sed -n '/Restored/,$p' "$T/out.txt" >"$T/second.txt"
	expect_out 'text match "Empty Folder"' "$T/second.txt"
	cmp -s "$T/first.txt" "$T/second.txt" || fail "the second time was different"
	client 'checkpoint "two"; restore "desktop"; continue &'
	client 'restore; guest screen'
	expect_out '"System Folder"'
	grep -q 'Empty Folder' "$T/out.txt" && fail "the folder is still there"
	"$EMU" debug --socket="$T/s" 'exit 7' >/dev/null 2>&1
	wait $BG
	RC=$?
	expect_rc 7
	expect_no_file "$T/s"
	expect_no_changes
	end
}
not_on_windows 'no checkpoints' checkpoint_server t_checkpoint_server

# Signals reach the emulator that runs, and nothing is left behind
t_checkpoint_signals() {
	begin checkpoint_signals checkpoint_server
	echo 'wait for 100000s' >>"$T/checkpoint_server.dbg"
	emu_bg MacPlus checkpoint_server "$T/out.txt"
	wait_for "$T/out.txt" '^Waiting .*(~100000' || fail "not waiting"
	child="$(pgrep -P $BG)"
	kill -USR1 $BG
	wait_for "$T/out.txt" '^SIGUSR1' || fail "SIGUSR1 did not arrive"
	expect_file "$T/signal-1.png"
	kill -TERM $BG
	wait $BG
	RC=$?
	expect_rc 143
	expect_file "$T/killed.png"
	expect_no_changes

	emu_bg MacPlus checkpoint_server "$T/out2.txt"
	wait_for "$T/out2.txt" '^Waiting .*(~100000' || fail "not waiting"
	orphan="$(pgrep -P $BG)"
	kill -KILL $BG
	wait $BG 2>/dev/null
	sleep 0.5
	kill -0 "$child" 2>/dev/null && fail "the emulator is still running after SIGTERM"
	kill -0 "$orphan" 2>/dev/null && fail "the emulator outlived its keeper"
	expect_no_changes
	end
}
not_on_windows 'no checkpoints' checkpoint_signals t_checkpoint_signals

run error-restore t_error 2 'no checkpoint yet' 'restore'
run error-menu t_error 2 'no menu "Fiel"' 'guest menu "Fiel" "Open"'
run error-item t_error 2 'no menu "File"' 'guest menu "File" "Open"' # none at start-up
run error-icon t_error 2 'no visible text matching "Trash"' 'guest click icon "Trash"'
run error-button t_error 2 'no button matching "OK"' 'guest click button "OK"'

# ── Keyboard (#37) ─────────────────────────────────────────────────────

t_key_hold() {
	begin "$2" key_hold
	emu "$1" key_hold
	expect_rc 0
	# Escape ($35) down: KeyMap $174 byte 6 = $20; up: all clear; Shift ($38)
	expect_out '^\$00000174: 00 00 00 00 00 00 20 00 00 00 00 00 00 00 00 00'
	expect_out '^\$00000174: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00'
	expect_out '^\$00000174: 00 00 00 00 00 00 00 01 00 00 00 00 00 00 00 00'
	end
}
run key_hold-MacPlus t_key_hold MacPlus
run key_hold-MacII t_key_hold MacII
run key_hold-PB100 t_key_hold PB100

t_type_finder() {
	begin "$2" type_finder
	emu_real "$1" type_finder
	expect_rc 0
	expect_out 'text match "Hi There ƒπ"'
	expect_file "$T/typed.png"
	end
}
run type_finder-MacPlus t_type_finder MacPlus
run type_finder-MacII t_type_finder MacII
run type_finder-PB100 t_type_finder PB100

# ── Data directory (#7) ────────────────────────────────────────────────

t_no_datadir() {
	begin no_datadir boot_wait
	mkdir -p "$T/bin"
	cp "$EMU" "$T/bin/maxivmac"
	(cd "$T/cwd" && "$T/bin/maxivmac" --userdir="$T/user" --headless --silent --model=MacPlus \
		--romdir="$DIR/data/roms" --dbg-script="$T/boot_wait.dbg" disk.hfs \
		</dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 1
	expect_out 'data directory not found'
	expect_out 'FAIL (line 4): wait text "Trash"'
	end
}
run no_datadir t_no_datadir

t_datadir_option() {
	begin datadir_option boot_wait
	mkdir -p "$T/bin"
	cp "$EMU" "$T/bin/maxivmac"
	(cd "$T/cwd" && "$T/bin/maxivmac" --userdir="$T/user" --headless --silent --model=MacPlus \
		--datadir="$DIR/data" --dbg-script="$T/boot_wait.dbg" disk.hfs \
		</dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	expect_out 'text match "Trash"'
	end
}
run datadir_option t_datadir_option

# ── Restart: the disks must still be there ─────────────────────────────

# t_restart MODEL SCRIPT NAME, in real time if NAME starts with "restart-"
t_restart() {
	begin "$3" "$2"
	case "$3" in
	restart-*) emu_real "$1" "$2" ;;
	*) emu "$1" "$2" ;;
	esac
	expect_rc 0
	expect_out 'text match "Welcome to Macintosh"'
	end
}
run restart-MacPlus t_restart MacPlus restart
run restart-MacII t_restart MacII restart
for model in IIx IIcx SE30; do run restart-$model t_restart $model restart; done
run restart-LC t_restart LC restart
run restart-PB100 t_restart PB100 restart
run restart_reset-MacPlus t_restart MacPlus restart_reset
run restart_reset-MacSE t_restart MacSE restart_reset
run reset-MacPlus t_restart MacPlus reset
run reset-MacII t_restart MacII reset
for model in IIx SE30; do run reset-$model t_restart $model reset; done
run reset-LC t_restart LC reset
run reset-PB100 t_restart PB100 reset

t_reset_mouse() {
	begin "reset_mouse-$1" reset_mouse
	emu "$1" reset_mouse
	expect_rc 0
	# The vertical position: 100, still 100 although the mouse went to 150, then 70
	[ "$(sed -n 's/^\$00000828: //p' "$T/out.txt" | tr '\n' ' ')" = "0064 0064 0046 " ] ||
		fail "the mouse moved during the memory test, or not after it"
	end
}
run reset_mouse-MacPlus t_reset_mouse MacPlus
run reset_mouse-MacII t_reset_mouse MacII
run reset_mouse-PB100 t_reset_mouse PB100

# ── Host clipboard commands ────────────────────────────────────────────

t_clipboard() {
	begin clipboard clipboard
	cp "$SCRIPTS/clip.png" "$T/"
	emu MacPlus clipboard
	expect_rc 1
	expect_out '  empty'
	expect_out 'text, 4 characters: "Café"'
	expect_out 'image, 120x80'
	cmp -s "$T/clip.png" "$T/saved.png" || fail "saved image differs"
	expect_out 'Error: the clipboard has no image'
	expect_out 'FAIL (line 8)'
	expect_no_file "$T/none.png"
	end
}
run clipboard t_clipboard

# ── Max speed: used to run for ever inside one tick ────────────────────

t_max_speed() {
	begin max_speed boot_wait
	printf '{"model": "Plus", "speed": "max", "drives": [{"image": "%s"}]}\n' "$T/cwd/disk.hfs" >"$T/max.mac"
	(cd "$T/cwd" && exec "$EMU" --userdir="$T/user" --headless --silent --datadir="$DIR/data" \
		--dbg-script="$T/boot_wait.dbg" "$T/max.mac" </dev/null >"$T/out.txt" 2>&1) &
	BG=$!
	wait_for "$T/out.txt" 'text match "Trash"' || fail "did not boot"
	kill -KILL $BG 2>/dev/null
	wait $BG 2>/dev/null
	end
}
run max_speed t_max_speed

# ── Clock: the host's time, except in scripts ──────────────────────────

# mac_time TIME: a Unix time as the guest shows it: local, from 1904
mac_time() {
	tz="$(date +%z)" # +hhmm
	mins=$((1${tz#[+-]} - 10000))
	mins=$((mins / 100 * 60 + mins % 100))
	case "$tz" in -*) mins=-$mins ;; esac
	echo $(($1 + mins * 60 + 2082844800))
}

t_clock() {
	begin clock boot_wait
	(cd "$T/cwd" && printf 'wait text "Trash" 120s\nwait for 5s\nx/1l 0x20C\nquit\n' |
		"$EMU" --userdir="$T/user" --debugger --headless --silent --model=MacPlus disk.hfs >"$T/out.txt" 2>&1)
	guest="$(sed -n 's/.*\$0000020C: *\([0-9A-F]*\).*/\1/p' "$T/out.txt" | tail -1)"
	guest=$((0x${guest:-0}))
	host="$(mac_time "$(date +%s)")"
	off=$((host - guest))
	[ $off -ge -5 ] && [ $off -le 5 ] || fail "guest clock is $off s behind the host"
	end
}
run clock t_clock

# ── Without waiting for real time (#38) ────────────────────────────────

# ticks FILE: the guest's Ticks shown by the script, as hex digits
ticks() { sed -n 's/.*\$0000016A: *\([0-9A-F]*\).*/\1/p' "$1" | tail -1; }

# children_cpu: seconds of processor time, rounded down, of the commands this test ran.
# Not in a pipe or $(...), which would count their own.
children_cpu() {
	times >"$T/times.txt"
	CPU=$(sed -n '2s/[ms]/ /gp' "$T/times.txt" | awk '{ print int($1 * 60 + $2 + $3 * 60 + $4) }')
}

# The same script takes the guest to the same place, only sooner.  In real time, the
# emulator sleeps between two ticks.
t_unthrottled() {
	begin unthrottled ticks
	emu_real MacPlus ticks --speed=1x
	expect_rc 0
	normal="$(ticks "$T/out.txt")"
	children_cpu
	[ "$CPU" -lt 5 ] || fail "10 s in real time used $CPU s of processor time"
	start="$(date +%s)"
	emu MacPlus ticks
	expect_rc 0
	[ $(($(date +%s) - start)) -le 5 ] || fail "10 s of guest time took more than 5 s"
	fast="$(ticks "$T/out.txt")"
	[ -n "$normal" ] && [ "$normal" = "$fast" ] || fail "Ticks is '$fast' instead of '$normal'"
	"$EMU" --userdir="$T/user" --unthrottled --model=MacPlus </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 2
	expect_out 'needs --headless'
	end
}
run unthrottled t_unthrottled

# A script can go back to real time: 20 s sooner, then 3 s as they are
t_set_unthrottled() {
	begin set_unthrottled set_unthrottled
	start="$(date +%s)"
	emu MacPlus set_unthrottled
	took=$(($(date +%s) - start))
	expect_rc 0
	expect_out 'unthrottled = off'
	[ $took -ge 3 ] && [ $took -le 7 ] || fail "took $took s instead of 3 to 7 s"
	end
}
run set_unthrottled t_set_unthrottled

# ── info time (#41) ────────────────────────────────────────────────────

# time_field FILE FIELD LINE: a value of the LINE-th "info time" of the script
time_field() { sed -n "s/.*$2=\([0-9]*\).*/\1/p" "$1" | sed -n "$3p"; }

t_info_time() {
	begin info_time time
	emu MacPlus time
	expect_rc 0
	[ "$(time_field "$T/out.txt" since-last 1)" = 0 ] || fail "the first since-last isn't 0"
	near "$(time_field "$T/out.txt" since-last 2)" 7833545 200 "one second"
	near "$(($(time_field "$T/out.txt" ticks 2) - $(time_field "$T/out.txt" ticks 1)))" 60 1 "Ticks"
	end
}
run info_time t_info_time

# ── Sound recording (#39) ──────────────────────────────────────────────

# loud FILE FROM_TICK TICKS: how many samples aren't silent, in part of a recording
loud() {
	tail -c +$((45 + $2 * 740)) "$1" | head -c $(($3 * 740)) | od -An -v -t d2 |
		awk '{ for (i = 1; i <= NF; i++) if ($i != 0) n++ } END { print n + 0 }'
}

# The Mac beeps when it starts, then the idle Finder is silent
t_audio_out() {
	begin audio_out time
	emu MacPlus time --audio-out=one.wav
	expect_rc 0
	cp "$DISK" "$T/cwd/disk.hfs" # the first run wrote to it
	emu MacPlus time --audio-out=two.wav
	cmp -s "$T/cwd/one.wav" "$T/cwd/two.wav" || fail "two runs give different sounds"
	end="$(time_field "$T/out.txt" cycle 2)"
	end=$((${end:-0} / 130240))
	size="$(wc -c <"$T/cwd/one.wav")"
	near "$(((size - 44) / 740))" "$end" 1 "length in ticks"
	[ "$(loud "$T/cwd/one.wav" 0 60)" -gt 1000 ] || fail "no startup beep"
	[ "$(loud "$T/cwd/one.wav" $((end - 60)) 58)" = 0 ] || fail "the idle Mac isn't silent"
	emu MacPlus time --audio-out=nowhere/a.wav
	expect_rc 3
	expect_out "cannot write to 'nowhere/a.wav'"
	end
}
run audio_out t_audio_out

# The Mac II ROM fades its startup sound with a CPU loop, so it must play at 1x
# even when the Mac is faster.  It lasts 1.5 s, or 92 ticks, around silence.
t_startup_sound() {
	begin "startup_sound-$1" time
	emu "$1" time --audio-out=boot.wav
	expect_rc 0
	[ "$(loud "$T/cwd/boot.wav" 80 8)" -gt 2000 ] || fail "the startup sound is too short"
	[ "$(loud "$T/cwd/boot.wav" 100 20)" = 0 ] || fail "the startup sound doesn't stop"
	mean="$(tail -c +45 "$T/cwd/boot.wav" | head -c $((20 * 740)) | od -An -v -t d2 |
		awk '{ for (i = 1; i <= NF; i++) { s += $i; n++ } } END { printf "%d", s / n }')"
	near "$mean" 0 1000 "average level of the startup sound"
	end
}
for model in MacII IIx SE30; do run startup_sound-$model t_startup_sound $model; done

# The Sound Manager of System 7.1, through the interrupts of the sound chip
t_beep_find() {
	begin "beep_find-$1" beep_find no-disk
	cp "$DIR/extras/disks/7.1.hfs" "$T/cwd/7.1.hfs"
	chmod u+w "$T/cwd/7.1.hfs"
	DISK_ARG=7.1.hfs
	emu "$1" beep_find --audio-out=beep.wav
	expect_rc 0
	[ "$(loud "$T/cwd/beep.wav" 120 1200)" = 0 ] || fail "there is a sound before the beep"
	[ "$(loud "$T/cwd/beep.wav" 1320 20000)" -gt 2000 ] || fail "no beep"
	end
}
for model in MacII IIx SE30; do run beep_find-$model t_beep_find $model; done

# The PowerBook 100 beeps with its own sound chip, without a VIA2 to tell the Mac
t_beep() {
	begin beep beep
	emu PB100 beep --audio-out=beep.wav
	expect_rc 0
	[ "$(loud "$T/cwd/beep.wav" 27 40)" -gt 2000 ] || fail "no startup sound"
	volume="$(time_field "$T/out.txt" cycle 1)"
	volume=$((${volume:-0} / 261120)) # cycles per tick
	[ "$(loud "$T/cwd/beep.wav" "$((volume - 60))" 50)" = 0 ] || fail "the idle Mac isn't silent"
	[ "$(loud "$T/cwd/beep.wav" "$volume" 200)" -gt 2000 ] || fail "no beep"
	end
}
run beep t_beep

# ── Disk cost (#40) ────────────────────────────────────────────────────

# The script times, on an idle Mac: a read of 100 KB, a write, a read of 512
# bytes, then a read without any cost
t_disk_cost() {
	begin disk_cost disk_cost
	emu MacPlus disk_cost --disk-cost=off
	expect_rc 0
	expect_out '^disk-cost = 5ms,250$'
	out="$T/out.txt"
	near "$(time_field "$out" since-last 2)" 3172586 158629 "100 KB read, in cycles (405 ms)"
	near "$(($(time_field "$out" ticks 2) - $(time_field "$out" ticks 1)))" 24 1 "Ticks in the read"
	near "$(time_field "$out" since-last 4)" 3172586 158629 "100 KB write, in cycles (405 ms)"
	free="$(time_field "$out" since-last 8)" # what a read takes anyway
	near "$free" 3300 1000 "free read, in cycles"
	near "$(($(time_field "$out" since-last 6) - ${free:-0}))" 54835 2742 \
		"512 byte read, in cycles (7 ms)"
	end
}
run disk_cost t_disk_cost

t_disk_cost_errors() {
	begin disk_cost_errors disk_cost
	emu MacPlus disk_cost
	expect_rc 1
	expect_out 'start the emulator with --disk-cost=off'
	emu MacPlus disk_cost --disk-cost=5,250
	expect_rc 2
	expect_out "is LATENCYms,RATE"
	end
}
run disk_cost_errors t_disk_cost_errors

# ── Watchdog signals (#9) ──────────────────────────────────────────────

t_signals() {
	begin signals hang
	emu_bg MacPlus hang "$T/out.txt"
	if wait_for "$T/out.txt" 'text match "Trash"'; then
		kill -USR1 $BG
		wait_for "$T/out.txt" 'SIGUSR1' || fail "no SIGUSR1 message"
		kill -TERM $BG
	fi
	wait $BG
	RC=$?
	expect_rc 143
	expect_out 'SIGUSR1 (script waiting at line 3)'
	expect_out 'SIGTERM (script waiting at line 3)'
	expect_file "$T/signal-1.png"
	expect_file "$T/killed.png"
	end
}
not_on_windows 'no signals' signals t_signals

# ── Time limit (#42) ───────────────────────────────────────────────────

# seconds_of COMMAND...: run it, and set SECS to its time and RC to its status
seconds_of() {
	secs_start="$(date +%s)"
	"$@"
	SECS=$(($(date +%s) - secs_start))
}

# A script that waits for ever, then one that ends at the prompt with nobody there
t_time_limit() {
	begin time_limit hang
	seconds_of emu MacPlus hang --time-limit=3
	expect_rc 124
	[ $SECS -le 6 ] || fail "took $SECS s instead of 3"
	expect_out 'TIME LIMIT (3 s) (script waiting at line 3): screenshot saved'
	expect_file "$T/time-limit.png"

	printf 'wait for 1s\ndebugger\n' >"$T/prompt.dbg"
	emu_open prompt --time-limit=2
	expect_rc 124
	expect_out 'TIME LIMIT (2 s)'

	# The disk is free again, and a script that ends in time is not affected
	cp "$SCRIPTS/short.dbg" "$T/"
	emu MacPlus short --time-limit=60
	expect_rc 0
	grep -q 'in use' "$T/out.txt" && fail "the disk is still locked"
	emu MacPlus short --time-limit=0
	expect_rc 2
	expect_out 'needs a number of seconds'
	end
}
run time_limit t_time_limit

# After going back, --time-limit still counts from the start, and ends the emulator
# that runs, not only the process that keeps the checkpoint
t_checkpoint_time_limit() {
	begin checkpoint_time_limit hang
	printf 'checkpoint\nrestore\nwait text "Nowhere"\n' >"$T/hang.dbg"
	seconds_of emu MacPlus hang --time-limit=3
	expect_rc 124
	[ $SECS -le 6 ] || fail "took $SECS s instead of 3"
	expect_out '^Restored'
	expect_out 'TIME LIMIT (3 s) (script waiting at line 3): screenshot saved'
	expect_file "$T/time-limit.png"
	expect_no_changes

	# Blocked at a prompt
	printf 'checkpoint\ndebugger\n' >"$T/prompt.dbg"
	mkfifo "$T/stdin"
	(cd "$T/cwd" && exec "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --time-limit=2 \
		--dbg-script="$T/prompt.dbg" disk.hfs <>"$T/stdin" >"$T/out.txt" 2>&1) &
	BG=$!
	wait_for "$T/out.txt" '^Checkpoint' || fail "no checkpoint"
	child="$(pgrep -P $BG)"
	wait $BG
	RC=$?
	expect_rc 124
	[ "$(grep -c 'TIME LIMIT (2 s)' "$T/out.txt")" = 1 ] || fail "not one message"
	sleep 0.2
	kill -0 "$child" 2>/dev/null && { fail "the emulator is still running"; kill "$child"; }
	expect_no_changes

	printf 'checkpoint\n' >"$T/sound.dbg"
	emu MacPlus sound --audio-out="$T/a.wav"
	expect_rc 1
	expect_out "checkpoints don't work with --audio-out"
	end
}
not_on_windows 'no checkpoints' checkpoint_time_limit t_checkpoint_time_limit

# ── What was asked for can't be used: say so, and don't start ──────────

# t_no_start STATUS TEXT ARGS: must stop at once with both.  ARGS is split at spaces.
t_no_start() {
	begin "$4" short
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --time-limit=20 --dbg-script="$T/short.dbg" \
		$3 </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc "$1"
	expect_out "$2"
	end
}
mkdir -p "$WORK/no-roms/debug"
cp "$DIR/data/debug/"* "$WORK/no-roms/debug/"
run no_rom_given t_no_start 3 "the ROM 'nope.ROM' can't be used" \
	"--model=MacPlus --rom=nope.ROM disk.hfs"
run no_rom_found t_no_start 3 'no ROM: put MacPlus.ROM in .*no-roms/roms' \
	"--model=MacPlus --datadir=$WORK/no-roms disk.hfs"
run no_disk t_no_start 3 "The disk image 'nope.hfs' can't be opened: No such file" \
	"--model=MacPlus disk.hfs nope.hfs"
run no_disks t_no_start 3 "The disk image 'nope2.hfs' can't be opened" \
	"--model=MacPlus nope.hfs disk.hfs nope2.hfs" # not only the first
mkdir -p "$WORK/folder"
run folder_disk t_no_start 3 "The disk image '$WORK/folder' can't be opened" \
	"--model=MacPlus $WORK/folder"
printf '{"model": "Plus", "drives": [{"image": "%s"}]}\n' "$WORK/nope.hfs" >"$WORK/no-disk.mac"
run no_disk_mac t_no_start 3 "The disk image '$WORK/nope.hfs' can't be opened: No such file" \
	"--datadir=$DIR/data $WORK/no-disk.mac"

run bad_option t_no_start 2 "unknown option '--bogus'" "--model=MacPlus --bogus disk.hfs"
run bad_memory t_no_start 2 "takes a size from 128K, such as 4M or 2.5M, not 'lots'" "--model=MacPlus --ram=lots"
run bad_width t_no_start 2 "can't be 728 pixels wide on a MacPlus: .* 720 or 736" \
	"--model=MacPlus --screen=728x474x1 disk.hfs"
run bad_video_memory t_no_start 2 "a MacII can't have 3M of video memory: use 512K, 1M, 2M or 4M" \
	"--model=MacII --video-memory=3M disk.hfs"
run too_large_screen t_no_start 2 "a screen of 2560x1800 needs more than 512K of video memory" \
	"--model=MacII --video-memory=512K --screen=2560x1800x1 disk.hfs"
printf '{"model": "Plus", "screen": {"width": 728, "height": 474, "colors": 2}}\n' >"$WORK/bad-width.mac"
run bad_width_mac t_no_start 2 "can't be 728 pixels wide on a MacPlus" \
	"--datadir=$DIR/data $WORK/bad-width.mac"
run bad_drives t_no_start 2 "takes a number of disk drives from 1 to 32, not .33." "--model=MacPlus --drives=33"
run bad_speed t_no_start 2 "'16' is not a speed: did you mean 16x?" "--model=MacPlus --speed=16 disk.hfs"
run bad_speed_word t_no_start 2 "'fast' is not a speed: it is 1x to 32x, or max" \
	"--model=MacPlus --speed fast disk.hfs"
printf '{"model": "Plus", "speed": "40x"}\n' >"$WORK/bad-speed.mac"
run bad_speed_mac t_no_start 3 "bad-speed.mac: speed: '40x' is not a speed" \
	"--datadir=$DIR/data $WORK/bad-speed.mac"
run bad_redir t_no_start 2 "net-redir is tcp:.* not 'tcp:8080'" \
	"--model=MacPlus --ethernet --net-redir=tcp:8080 disk.hfs"

# ── Forwarded ports: closed to the network unless asked (DEV-8) ─────────

# With two adapters, each port is still opened once
t_redir() {
	begin "$1" hang
	port=$((20000 + $$ % 20000))
	emu_bg MacPlus hang "$T/first.txt" --ethernet --serial-a=slip --net-redir=tcp:$port:10.0.2.15:80 \
		--slip-redir=udp:0.0.0.0:$port:10.0.2.15:80
	if ! wait_for "$T/first.txt" 'text match "Trash"'; then
		fail "did not boot"
	elif ! grep -q 'this build has no network' "$T/first.txt"; then
		lsof -nP -a -p $BG -i >"$T/ports.txt"
		expect_out "TCP 127.0.0.1:$port (LISTEN)" "$T/ports.txt"
		expect_out "UDP \*:$port" "$T/ports.txt"
		! grep -q 'cannot forward' "$T/first.txt" || fail "a port was opened twice"
		cp "$DISK" "$T/cwd/disk2.hfs"
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --ethernet \
			--slip-redir=tcp:$port:10.0.2.15:80 --dbg-script="$SCRIPTS/short.dbg" disk2.hfs \
			</dev/null >"$T/out.txt" 2>&1)
		expect_out "cannot forward tcp 127.0.0.1:$port -> 10.0.2.15:80: Address already in use"
	fi
	kill -TERM $BG
	wait $BG
	end
}
command -v lsof >/dev/null && run redir t_redir

# ── Disk locking (#13) ─────────────────────────────────────────────────

t_disk_lock() {
	begin disk_lock hang
	cp "$SCRIPTS/short.dbg" "$T/"
	emu_bg MacPlus hang "$T/first.txt"
	if wait_for "$T/first.txt" 'text match "Trash"'; then
		emu MacPlus short
		expect_rc 3
		expect_out 'Cannot start: "disk.hfs" is already in use'
	else
		fail "first emulator did not boot"
	fi
	kill -TERM $BG
	wait $BG
	end
}
run disk_lock t_disk_lock

# ── Copy-on-write disks (#53) ──────────────────────────────────────────

# written: how many sectors disk_write.dbg wrote to the image.  Fails if one is
# missing before the last.  od leaves out the lines that repeat, as in empty space: all of
# them would be half a million, which takes 7 s on Windows ARM.
written() {
	od -Ad -tx1 -j $((START + 1048576)) -N 8388608 "$IMAGE" |
		awk -v start=$((START + 1048576)) '
		$6 $7 $8 $9 == "57524954" && ($1 - start) % 8192 == 0 {
			if ($1 - start != n * 8192 || $2 $3 $4 $5 != sprintf("%08x", n + 1)) bad = 1
			n++
		}
		END { print bad ? "wrong" : n + 0 }'
}

# expect_flushed: the image has what the Mac wrote, and nothing is left
expect_flushed() {
	n="$(written)"
	[ "$n" != wrong ] && [ "$n" -ge "${1:-20}" ] || fail "$n sectors are in the image"
	expect_no_changes
}

# start_writing [args...]: the Mac writes, in the background, until it is stopped
start_writing() {
	echo 'wait for 100000s' >>"$T/disk_write.dbg"
	emu_bg "$MODEL" disk_write "$T/out.txt" --disk-cost=off "$@"
	wait_for "$T/out.txt" '^Waiting .*(~100000' || fail "not writing"
	sleep 0.5
	cmp -s "$ORIGINAL" "$IMAGE" || fail "the image was written during the run"
}

# kill_writing: leaves changes behind, and checks that the image doesn't have them
kill_writing() {
	start_writing
	kill -KILL $BG
	wait $BG 2>/dev/null
	sleep 0.2
	cmp -s "$ORIGINAL" "$IMAGE" || fail "the image was written"
	[ "$(cow_files | wc -l)" -eq 1 ] || fail "not one file of changes"
	cp "$SCRIPTS/short.dbg" "$T/"
}

t_disk_killed() {
	begin "$1" disk_write
	kill_writing
	emu "$MODEL" short
	expect_rc 0
	expect_out 'added the changes of the last run'
	expect_flushed
	end
}
run disk_killed t_disk_killed

# t_disk_exit RC LINES ARGS NAME: LINES end the script.  ARGS is split at spaces.
t_disk_exit() {
	begin "$4" disk_write
	printf "$2" >>"$T/disk_write.dbg"
	emu MacPlus disk_write --disk-cost=off $3
	expect_rc "$1"
	expect_flushed
	end
}
run disk_exit-exit t_disk_exit 7 'exit 7\n' ''
run disk_exit-end t_disk_exit 0 '' ''
run disk_exit-error t_disk_exit 1 'bogus\n' ''
run disk_exit-timeout t_disk_exit 4 'wait text "Nowhere" 1s\n' ''
run disk_exit-time_limit t_disk_exit 124 'wait for 100000s\n' '--time-limit=6'
run disk_exit-prompt t_disk_exit 0 'debugger\n' '--debugger'

t_disk_verify() {
	begin disk_verify short
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus \
		--verify="$DIR/test/MacPlus.golden" disk.hfs </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	cmp -s "$DISK" "$T/cwd/disk.hfs" && fail "the image was not written"
	[ -z "$(cow_files)" ] || fail "changes left"
	end
}
run disk_verify t_disk_verify

# Blocked at a prompt when the time is over
t_disk_blocked() {
	begin disk_blocked disk_write
	echo debugger >>"$T/disk_write.dbg"
	emu_open disk_write --disk-cost=off --time-limit=6
	expect_rc 124
	expect_flushed
	end
}
run disk_blocked t_disk_blocked

# t_disk_signal SIGNAL RC NAME: with a script, then without a debugger
t_disk_signal() {
	begin "$3" disk_write
	start_writing
	kill -$1 $BG
	wait $BG
	RC=$?
	expect_rc $2
	expect_flushed

	cp "$DISK" "$T/cwd/disk.hfs"
	(cd "$T/cwd" && exec "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --unthrottled disk.hfs \
		</dev/null >"$T/out.txt" 2>&1) &
	BG=$!
	i=0
	while [ $i -lt 300 ]; do # until the Mac has written something
		size="$(cow_files | while read -r f; do wc -c <"$f"; done)"
		[ "${size:-0}" -gt 106496 ] && break # header, table: 4 KB + 4 bytes for each 4 KB
		sleep 0.1
		i=$((i + 1))
	done
	[ $i -lt 300 ] || fail "the Mac wrote nothing"
	kill -$1 $BG
	wait $BG
	RC=$?
	expect_rc $2
	cmp -s "$DISK" "$T/cwd/disk.hfs" && fail "the image was not written"
	[ -z "$(cow_files)" ] || fail "changes left"
	end
}
not_on_windows 'no signals' disk_signal-TERM t_disk_signal TERM 143
not_on_windows 'no signals' disk_signal-HUP t_disk_signal HUP 129

# What the Mac wrote before the first checkpoint is in the image, and nothing after it
t_disk_checkpoint() {
	begin "$1" disk_write
	printf '%s\n' 'print (0x310000).l' checkpoint 'wait for 2s' 'print (0x310000).l' restore \
		'wait for 2s' 'print (0x310000).l' >>"$T/disk_write.dbg"
	emu "$MODEL" disk_write --disk-cost=off
	expect_rc 0
	expect_flushed
	set -- $(sed -n 's/^\$[0-9A-F]* (\([0-9]*\)).*/\1/p' "$T/out.txt")
	[ $# = 3 ] && [ "$2" -gt $(($1 + 20)) ] && [ "$3" -gt $(($1 + 20)) ] || fail "numbers: $*"
	[ "$n" -le $(($1 + 1)) ] || fail "$n sectors in the image, $1 before the checkpoint"
	end
}
not_on_windows 'no checkpoints' disk_checkpoint t_disk_checkpoint

# All the processes are killed, after going back.  The next run adds what came before the
# first checkpoint, and until then the image was locked.
t_disk_checkpoint_killed() {
	begin disk_checkpoint_killed disk_write
	cp "$SCRIPTS/short.dbg" "$T/"
	printf '%s\n' 'print (0x310000).l' checkpoint 'wait for 1s' 'checkpoint "b"' 'wait for 1s' \
		'restore "b"' 'wait for 1s' 'restore "1"' 'wait for 1s' 'checkpoint "c"' 'wait for 1s' \
		'wait for 100000s' >>"$T/disk_write.dbg"
	emu_bg MacPlus disk_write "$T/bg.txt" --disk-cost=off
	wait_for "$T/bg.txt" '^Waiting .*(~100000' || fail "not waiting"
	keeper="$(pgrep -P $BG)"
	child="$(pgrep -P "$keeper")"
	[ -n "$child" ] || fail "not three processes"
	[ "$(cow_files | wc -l)" -eq 3 ] || fail "not three files: $(cow_files)"
	emu MacPlus short
	expect_rc 3
	expect_out 'is already in use'
	cmp -s "$DISK" "$T/cwd/disk.hfs" || fail "the image was written during the run"
	kill -KILL $BG "$keeper" "$child"
	wait $BG 2>/dev/null
	sleep 0.2
	emu MacPlus short
	expect_rc 0
	expect_out 'added the changes of the last run'
	before="$(sed -n 's/^\$[0-9A-F]* (\([0-9]*\)).*/\1/p' "$T/bg.txt")"
	expect_flushed
	[ "$n" -le $((before + 1)) ] || fail "$n sectors in the image, $before before the checkpoint"
	end
}
not_on_windows 'no checkpoints' disk_checkpoint_killed t_disk_checkpoint_killed

# expect_numbers SCRIPT: what it printed is the number at the end of each of its lines that
# say "expect"
expect_numbers() {
	want="$(sed -n 's/^# expect //p' "$T/$1.dbg" | tr '\n' ' ')"
	got="$(sed -n 's/^\$\([0-9A-F]*\) (.*/\1/p' "$T/out.txt" | sed 's/^0*//; s/^$/0/' | tr '\n' ' ')"
	[ "$got" = "$want" ] || fail "read '$got' instead of '$want'"
}

# t_checkpoint_disks MODE NAME: the Mac writes numbers to two disks, and reads them after
# going back.  Both disks are exactly as they were, and the Tool Disk stays locked.
t_checkpoint_disks() {
	begin "$2" checkpoint_disks
	cp "$SCRIPTS/disk_op.dbg" "$T/"
	cp "$DIR/extras/utils/importfl-1.2.2.dsk" "$T/cwd/two.dsk"
	mkdir -p "$T/data"
	cp -R "$DIR/data/debug" "$DIR/data/roms" "$DIR/data/system" "$T/data/"
	chmod 644 "$T/data/system/tools.hfs" "$T/cwd/two.dsk"
	[ "$1" = flush ] || discard=--discard-disks
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --unthrottled ${discard:-} \
		--datadir="$T/data" --dbg-script="$T/checkpoint_disks.dbg" \
		disk.hfs two.dsk ../data/system/tools.hfs </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	expect_numbers checkpoint_disks
	number() { od -An -tx1 -j 65536 -N 4 "$1" | tr -d ' '; }
	if [ "$1" = flush ]; then
		[ "$(number "$T/cwd/disk.hfs")" = 000000a1 ] || fail "wrong number in disk.hfs"
		[ "$(number "$T/cwd/two.dsk")" = 000000a2 ] || fail "wrong number in two.dsk"
	else
		cmp "$DISK" "$T/cwd/disk.hfs" || fail "disk.hfs was written"
		cmp "$DIR/extras/utils/importfl-1.2.2.dsk" "$T/cwd/two.dsk" || fail "two.dsk was written"
	fi
	cmp "$DIR/data/system/tools.hfs" "$T/data/system/tools.hfs" || fail "the Tool Disk was written"
	expect_no_changes
	end
}
not_on_windows 'no checkpoints' checkpoint_disks-flush t_checkpoint_disks flush
not_on_windows 'no checkpoints' checkpoint_disks-discard t_checkpoint_disks discard

# t_disk_refused CHANGE TEXT NAME: CHANGE is done to the image after a crash.  Without a
# window, there is only a message.
t_disk_refused() {
	begin "$3" disk_write
	kill_writing
	(cd "$T/cwd" && eval "$1")
	before="$(cksum <"$T/cwd/disk.hfs")"
	emu MacPlus short
	expect_rc 3
	expect_out "$2"
	expect_out "and lose these changes, delete '.*cow'"
	[ "$before" = "$(cksum <"$T/cwd/disk.hfs")" ] || fail "the image was written"
	[ "$(cow_files | wc -l)" -eq 1 ] || fail "the changes are gone"

	rm "$(cow_files)" # as the message says
	emu MacPlus short
	expect_rc 0
	end
}
run disk_changed t_disk_refused \
	'printf x | dd of=disk.hfs bs=1 seek=5000000 conv=notrunc 2>/dev/null' \
	'was changed by another program'

# t_disk_fresh IMAGE NAME: after a crash the disk is deleted, and IMAGE is a new copy.
# Without a window it is used as it is, at every run, and the old changes are kept.
t_disk_fresh() {
	begin "$2" disk_write
	kill_writing
	old="$(cow_files)"
	sum="$(cksum <"$old")"
	rm "$T/cwd/disk.hfs"
	for i in 1 2; do
		cp "$DISK" "$T/cwd/$1"
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus \
			--dbg-script="$T/short.dbg" "$1" \
			</dev/null >"$T/out.txt" 2>&1)
		RC=$?
		expect_rc 0
		expect_out "^Warning: \"$1\" is used as it is now"
		[ "$(wc -c <"$T/cwd/$1")" -eq "$(wc -c <"$DISK")" ] || fail "the size changed"
		[ "$(cow_files)" = "$old" ] || fail "changes: $(cow_files)"
		[ "$(cksum <"$old")" = "$sum" ] || fail "the old changes are different"
		n="$(od -An -tx1 -j 1048576 -N 8 "$T/cwd/$1")"
		[ "$n" = "$(od -An -tx1 -j 1048576 -N 8 "$DISK")" ] || fail "old changes were added"
	done
	end
}
run disk_fresh-same_place t_disk_fresh disk.hfs
run disk_fresh-elsewhere t_disk_fresh fresh.hfs

# expect_checksum FILE: the header of this Disk Copy 4.2 image, of 800 KB and without tags,
# has the right checksums.  Each word is added, then the sum is rotated right by one bit.
expect_checksum() {
	sums="$({
		od -An -v -tu1 -j 72 -N 8 "$1"
		od -An -v -tu1 -j 84 -N 819200 "$1"
	} | awk '
		NR == 1 {
			printf "%.0f %.0f ", (($1 * 256 + $2) * 256 + $3) * 256 + $4, $5 + $6 + $7 + $8
			next
		}
		{
			for (i = 1; i < NF; i += 2) {
				sum = (sum + $i * 256 + $(i + 1)) % 4294967296
				sum = sum % 2 ? (sum - 1) / 2 + 2147483648 : sum / 2
			}
		}
		END { printf "%.0f\n", sum }')"
	set -- $sums
	[ $# = 3 ] && [ "$1" = "$3" ] && [ "$2" = 0 ] || fail "checksums, then the right one: $sums"
}

# make_disk_copy HOW: a Disk Copy image with a wrong checksum, in $image, a copy of it in
# $T/before.image, and the script $T/run.dbg.  The Mac mounts the image, which changes it,
# and ejects it if HOW is "eject".
make_disk_copy() {
	image="$T/cwd/floppy.image"
	{
		printf '\004Test'
		dd if=/dev/zero bs=59 count=1 2>/dev/null
		printf '\000\014\200\000\000\000\000\000\001\002\003\004\000\000\000\000\001\042\001\000'
		cat "$DIR/extras/utils/importfl-1.2.2.dsk"
	} >"$image"
	cp "$image" "$T/before.image"
	case "$1" in
	eject) cp "$SCRIPTS/disk_eject.dbg" "$T/run.dbg" ;;
	*) printf 'wait text "Trash" 120s\nwait for 5s\n' >"$T/run.dbg" ;;
	esac
}

# t_disk_copy HOW NAME
t_disk_copy() {
	begin "$2" short
	make_disk_copy "$1"
	[ "$1" = exit ] || echo 'wait for 100000s' >>"$T/run.dbg"
	(cd "$T/cwd" && exec "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --unthrottled \
		--dbg-script="$T/run.dbg" disk.hfs floppy.image </dev/null >"$T/out.txt" 2>&1) &
	BG=$!
	if [ "$1" != exit ]; then
		wait_for "$T/out.txt" '^Waiting .*(~100000' || fail "the script didn't end"
		[ "$1" = eject ] || cmp -s "$image" "$T/before.image" || fail "the image was written"
		kill -KILL $BG
	fi
	wait $BG 2>/dev/null
	RC=$?
	[ "$1" != exit ] || expect_rc 0
	if [ "$1" = killed ]; then
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --dbg-script="$T/short.dbg" \
			disk.hfs floppy.image </dev/null >"$T/out.txt" 2>&1)
		RC=$?
		expect_rc 0
		expect_out 'floppy.image.*added the changes of the last run'
	fi
	# More than the 4 bytes of the checksum
	[ "$(cmp -l "$image" "$T/before.image" | wc -l)" -gt 4 ] || fail "the Mac changed nothing"
	expect_checksum "$image"
	end
}
run disk_copy-exit t_disk_copy exit
run disk_copy-eject t_disk_copy eject
run disk_copy-killed t_disk_copy killed

# ── Discard mode (#53) ─────────────────────────────────────────────────

# expect_untouched [IMAGE]: not one byte is different, and nothing is left
expect_untouched() {
	cmp "$DISK" "${1:-$T/cwd/disk.hfs}" || fail "the image was written"
	expect_no_changes
}

t_discard_restart() {
	begin discard_restart discard_restart
	emu MacPlus discard_restart --discard-disks
	expect_rc 0
	[ "$(grep -c '^drive 0: disk.hfs, changes discarded' "$T/out.txt")" -eq 2 ] ||
		fail "not in discard mode before and after"
	expect_untouched
	end
}
run discard_restart t_discard_restart

# t_discard_exit RC LINES NAME: LINES end the script, after many writes
t_discard_exit() {
	begin "$3" disk_write
	printf "$2" >>"$T/disk_write.dbg"
	emu MacPlus disk_write --disk-cost=off --discard-disks --time-limit=6
	expect_rc "$1"
	[ "$1" != 124 ] || expect_out '^Waiting .*(~100000' # the Mac was writing
	expect_untouched
	end
}
run discard_exit t_discard_exit 7 'exit 7\n'
run discard_time_limit t_discard_exit 124 'wait for 100000s\n'

# t_discard_disk_copy HOW NAME: not even the wrong checksum is changed
t_discard_disk_copy() {
	begin "$2" short
	make_disk_copy "$1"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --unthrottled --discard-disks \
		--dbg-script="$T/run.dbg" disk.hfs floppy.image </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	cmp "$T/before.image" "$image" || fail "the Disk Copy image was written"
	expect_untouched
	end
}
run discard_disk_copy-exit t_discard_disk_copy exit
run discard_disk_copy-eject t_discard_disk_copy eject

t_discard_killed() {
	begin discard_killed disk_write
	cp "$SCRIPTS/short.dbg" "$T/"
	start_writing --discard-disks
	kill -KILL $BG
	wait $BG 2>/dev/null
	sleep 0.2
	cmp -s "$DISK" "$T/cwd/disk.hfs" || fail "the image was written"
	emu MacPlus short --discard-disks
	expect_rc 0
	expect_untouched
	end
}
run discard_killed t_discard_killed

# Two emulators write to one image.  While they do, nobody can keep changes to it.
t_discard_two() {
	begin discard_two disk_write
	cp "$SCRIPTS/short.dbg" "$T/"
	{
		grep -v '^exit' "$SCRIPTS/disk_write.dbg"
		echo 'guest disk keep 0 on'
	} >"$T/keep.dbg"
	start_writing --discard-disks
	emu MacPlus keep --disk-cost=off --discard-disks
	expect_rc 1
	expect_out 'The changes to "disk.hfs" can.t be kept. .* is in use by another program'
	emu MacPlus short
	expect_rc 3
	expect_out 'is already in use'
	kill -KILL $BG
	wait $BG 2>/dev/null
	emu MacPlus short --discard-disks
	expect_untouched
	end
}
run discard_two t_discard_two

# The mode is changed while the Mac runs, for what it wrote before too
t_discard_change() {
	begin discard_change disk_write
	cp "$T/disk_write.dbg" "$T/keep.dbg"
	echo 'guest disk keep 0 off' >>"$T/disk_write.dbg"
	emu MacPlus disk_write --disk-cost=off
	expect_rc 0
	expect_out '^drive 0: disk.hfs, changes discarded'
	expect_untouched

	echo 'guest disk keep 0 on' >>"$T/keep.dbg"
	emu MacPlus keep --disk-cost=off --discard-disks
	expect_rc 0
	expect_out '^drive 0: disk.hfs, changes kept'
	expect_flushed
	end
}
run discard_change t_discard_change

# An installed maxivmac: the disk that comes with it is never written
t_discard_shipped() {
	begin discard_shipped short no-disk
	mkdir -p "$T/data/disks"
	cp -R "$DIR/data/debug" "$DIR/data/roms" "$T/data/"
	cp "$DISK" "$T/data/disks/disk.hfs"
	: >"$T/data/.installed"
	printf '{"model": "Plus", "drives": [{"image": "@disks/disk.hfs"}]}\n' >"$T/x.mac"
	echo 'wait text "Trash" 120s
guest disk keep 1 on' >"$T/keep.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --datadir="$T/data" \
		--dbg-script="$T/keep.dbg" "$T/x.mac" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 1
	expect_out 'can.t be kept: this disk comes with maxivmac'
	expect_untouched "$T/data/disks/disk.hfs"
	[ -z "$(find "$T/user" -name disk.hfs)" ] || fail "a copy was made"
	end
}
run discard_shipped t_discard_shipped

# A template is a folder with its disk inside.  What the Mac writes is kept while it runs.
t_template() {
	begin template short no-disk
	mkdir -p "$T/data/templates/Try me.mac/disks"
	cp -R "$DIR/data/debug" "$DIR/data/roms" "$T/data/"
	cp "$DISK" "$T/data/templates/Try me.mac/disks/disk.hfs"
	printf '{"model": "Plus", "drives": [{"image": "disks/disk.hfs"}]}\n' \
		>"$T/data/templates/Try me.mac/machine.json"
	echo 'wait text "Trash" 120s
guest disk list' >"$T/try.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --datadir="$T/data" \
		--dbg-script="$T/try.dbg" "$T/data/templates/Try me.mac/" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	expect_out '^drive 1: disk.hfs, changes discarded' # drive 0 is for floppies
	expect_untouched "$T/data/templates/Try me.mac/disks/disk.hfs"
	end
}
run template t_template

# The templates that come with maxivmac, beside the executable of a development build: each Mac
# starts, from a disk that it shares with others
TEMPLATES="$(dirname "$EMU")/templates"
t_shipped_template() {
	begin "$1" short no-disk
	echo 'wait text "Trash" 120s
guest disk list' >"$T/try.dbg"
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled \
		--dbg-script="$T/try.dbg" "$TEMPLATES/$2.mac" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	expect_out "^drive [01]: $3, changes discarded" # drive 0 is for real floppies
	expect_same_disk "$TEMPLATES/disks/$3"
	end
}
# expect_same_disk FILE: it is still the one of extras/disks
expect_same_disk() { cmp -s "$1" "$DIR/extras/disks/$(basename "$1")" || fail "$1 was changed"; }

for template in "128K 1.1.dsk" "512K 2.0.dsk" "512Ke 3.2.dsk" "Plus 6.0.8.hfs" "SE 6.0.8.hfs" "SE FDHD 6.0.8.hfs" \
	"Classic 6.0.8.hfs" "LC 7.1.hfs" "II 7.1.hfs" "II FDHD 7.1.hfs"; do
	name="${template% *}"
	run "template_$(echo "$name" | tr ' ' '_')" t_shipped_template \
		"template_$(echo "$name" | tr ' ' '_')" "Macintosh $name" "${template##* }"
done
run template_PowerBook_100 t_shipped_template template_PowerBook_100 "PowerBook 100" 7.1.hfs
run template_II_System_6 t_shipped_template template_II_System_6 "Macintosh II, System 6" 6.0.8-color.hfs

# A machine is only on once, and a template as often as the user wants
t_machine_twice() {
	begin machine_twice short no-disk
	mkdir -p "$T/My Mac.mac"
	printf '{"model": "Plus"}\n' >"$T/My Mac.mac/machine.json"
	echo 'wait text "never" 600s' >"$T/first.dbg"
	echo 'exit 0' >"$T/second.dbg"
	"$EMU" --userdir="$T/user" --headless --silent --time-limit=8 --dbg-script="$T/first.dbg" "$T/My Mac.mac" \
		</dev/null >"$T/first.txt" 2>&1 &
	first=$!
	for i in 1 2 3 4 5 6 7 8 9 10; do
		[ -n "$(find "$T/user" -name '*.lock')" ] || sleep 0.3
	done
	"$EMU" --userdir="$T/user" --headless --silent --dbg-script="$T/second.dbg" "$T/My Mac.mac" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 3
	expect_out '^"My Mac" is already on.'
	wait $first
	"$EMU" --userdir="$T/user" --headless --silent --dbg-script="$T/second.dbg" "$T/My Mac.mac" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	end
}
run machine_twice t_machine_twice

# The PRAM: a machine of the user keeps it, a template and a plain .mac file don't
t_battery() {
	begin battery battery no-disk
	machine() {
		mkdir -p "$1"
		cp "$DIR/extras/disks/7.1.hfs" "$1/system.hfs"
		printf '{"model": "II", "speed": "max", "drives": [{"image": "system.hfs"}]}\n' >"$1/machine.json"
	}
	# play MACHINE SCRIPT OUTPUT
	play() {
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled --datadir="$T/data" \
			--dbg-script="$T/$2.dbg" "$1" </dev/null >"$T/$3.txt" 2>&1)
	}
	mkdir -p "$T/data/templates"
	cp -R "$DIR/data/debug" "$DIR/data/roms" "$T/data/"
	machine "$T/Mine.mac"
	machine "$T/data/templates/Try me.mac"
	machine "$T/plain"
	sed "s|system.hfs|$T/plain/system.hfs|" "$T/plain/machine.json" >"$T/plain/plain.mac"
	# The ROM copies the volume of the PRAM there
	printf 'wait text "Trash" 300s\nx/1bx $260\nexit 0\n' >"$T/volume.dbg"

	play "$T/Mine.mac" volume before
	expect_out '^\$00000260: 07' "$T/before.txt"
	expect_no_file "$T/Mine.mac/pram-II.bin" # nothing changed yet
	play "$T/plain/plain.mac" battery plain &
	play "$T/Mine.mac" battery out &
	play "$T/data/templates/Try me.mac" battery try &
	wait
	for output in out try plain; do expect_out 'power-off detected' "$T/$output.txt"; done
	expect_file "$T/Mine.mac/pram-II.bin"
	play "$T/Mine.mac" volume after &
	play "$T/data/templates/Try me.mac" volume again &
	play "$T/plain/plain.mac" volume plain &
	wait
	expect_out '^\$00000260: 02' "$T/after.txt"
	expect_out '^\$00000260: 07' "$T/again.txt"
	expect_out '^\$00000260: 07' "$T/plain.txt"
	[ "$(find "$T" -name '*pram*')" = "$T/Mine.mac/pram-II.bin" ] || fail "another PRAM was kept"
	end
}
run battery t_battery

# Its PRAM is in the power manager, but the user's machine keeps it in the same way
t_battery_pb100() {
	begin battery-PB100 beep no-disk
	mkdir "$T/Mine.mac"
	cp "$DISK" "$T/Mine.mac/system.hfs"
	printf '{"model": "PB100", "drives": [{"image": "system.hfs"}]}\n' >"$T/Mine.mac/machine.json"
	play() {
		"$EMU" --userdir="$T/user" --headless --silent --unthrottled --dbg-script="$T/$1.dbg" \
			"$T/Mine.mac" </dev/null >"$T/out.txt" 2>&1
		RC=$?
		expect_rc 0
	}
	printf 'wait text "Special" 300s\nx/1bx $260\nexit 0\n' >"$T/volume.dbg"
	sed 's/^exit 0$/guest menu "Special" "Shut Down"\nwait off/' "$SCRIPTS/beep.dbg" >"$T/change.dbg"
	play volume
	expect_out '^\$00000260: 07'
	play change
	expect_file "$T/Mine.mac/pram-PB100.bin"
	play volume
	expect_out '^\$00000260: 05'
	end
}
run battery-PB100 t_battery_pb100

# ── SCSI hard disks (#55) ──────────────────────────────────────────────

# The images of the tests: the volumes of extras/disks, with partitions and a driver
imgutil="$(dirname "$EMU")/imgutil"
for system in 6.0.8 7.1; do
	"$imgutil" mkdisk "$DIR/extras/disks/$system.hfs" -o "$WORK/$system.img" >/dev/null ||
		echo "ERROR: imgutil can't make $system.img"
done
cp "$DIR/data/system/tools.hfs" "$WORK/tools.hfs"
"$imgutil" mkdisk "$DISK" "$WORK/tools.hfs" -o "$WORK/two.img" >/dev/null

# t_scsi_restart MODEL PICTURE ARGS NAME: the Mac starts from its SCSI disk, with no other,
# writes a file, restarts, and finds it.  Then the image has it too, for the next run.
t_scsi_restart() {
	begin "$4" scsi_restart
	sed "s/PICTURE/$2/" "$SCRIPTS/scsi_restart.dbg" >"$T/scsi_restart.dbg"
	emu "$1" scsi_restart $3
	expect_rc 0
	expect_out "text match \"$2\""
	expect_no_changes
	printf 'wait text "%s" 120s\nexit 0\n' "$2" >"$T/again.dbg"
	emu "$1" again $3
	expect_rc 0
	expect_no_changes
	end
}
# The same from a .mac file, that says not to keep the changes: they last until the end
t_mac_scsi() {
	begin mac_scsi scsi_restart no-disk
	cp "$WORK/6.0.8.img" "$T/disk.img"
	mkdir -p "$T/My Plus.mac"
	printf '{"model": "Plus", "scsi": {"6": {"type": "disk", "image": "../disk.img", "keepChanges": false},
		"4": {"type": "daynaport"}, "3": {"type": "cdrom"}},
		"network": {"forwardedPorts": [{"host": 28080, "guest": "10.0.2.15:80"}]}}\n' \
		>"$T/My Plus.mac/machine.json"
	sed "s/PICTURE/Screen 0/" "$SCRIPTS/scsi_restart.dbg" >"$T/scsi_restart.dbg"
	"$EMU" --headless --silent --unthrottled --userdir="$T/user" --dbg-script="$T/scsi_restart.dbg" \
		"$T/My Plus.mac" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out 'text match "Screen 0"'
	cmp -s "$WORK/6.0.8.img" "$T/disk.img" || fail "the image changed"
	[ -d "$T/user/running" ] || fail "--userdir isn't used"
	end
}
run mac_scsi t_mac_scsi

for model in MacPlus MacSE Classic; do
	run scsi-$model-6.0.8 with_scsi "$WORK/6.0.8.img" t_scsi_restart $model 'Screen 0' ''
	run scsi-$model-7.1 with_scsi "$WORK/7.1.img" t_scsi_restart $model 'Picture 1' ''
done
# In colours, System 6 can't save a picture of the screen
run scsi-MacII-6.0.8 with_scsi "$WORK/6.0.8.img" t_scsi_restart MacII 'Screen 0' --screen=640x480x1
run scsi-MacII-7.1 with_scsi "$WORK/7.1.img" t_scsi_restart MacII 'Picture 1' ''
run scsi-LC-7.1 with_scsi "$WORK/7.1.img" t_scsi_restart LC 'Picture 1' ''
run scsi-PB100-6.0.8 with_scsi "$WORK/6.0.8.img" t_scsi_restart PB100 'Screen 0' ''
run scsi-PB100-7.1 with_scsi "$WORK/7.1.img" t_scsi_restart PB100 'Picture 1' ''
run scsi-MacIIFDHD-7.1 with_scsi "$WORK/7.1.img" t_scsi_restart MacIIFDHD 'Picture 1' ''
for model in IIx IIcx SE30; do
	screen='--screen=640x480x1'
	[ $model != SE30 ] || screen=''
	run scsi-$model-6.0.8 with_scsi "$WORK/6.0.8.img" t_scsi_restart $model 'Screen 0' "$screen"
	run scsi-$model-7.1 with_scsi "$WORK/7.1.img" t_scsi_restart $model 'Picture 1' ''
done

# The ROM can't draw in millions of colors: it starts in 256 (mode 83), then the System goes back (85)
t_restart_millions() {
	begin "restart_millions-$1" restart_millions
	emu "$1" restart_millions --diag=vid
	expect_rc 0
	modes=$(sed -n 's/.*SetVidMode.*mode=0x//p' "$T/out.txt" | tr '\n' ' ')
	[ "$modes" = "83 85 83 85 " ] || fail "the modes of the screen are $modes"
	end
}
for model in MacII IIx IIcx; do run restart_millions-$model with_scsi "$WORK/7.1.img" t_restart_millions $model; done

# The Mac shows the disk of the second drive, also when it takes long to start
t_second_floppy() {
	begin "second_floppy-$1" short
	printf 'set default-timeout 200s\nwait text "ImportFl"\nexit 0\n' >"$T/second.dbg"
	cp "$DIR/extras/utils/importfl-1.2.2.dsk" "$T/cwd/floppy.dsk"
	DISK_ARG='disk.hfs floppy.dsk'
	emu "$1" second
	expect_rc 0
	end
}
run second_floppy-LC t_second_floppy LC
for model in PB100 IIx IIcx SE30; do run second_floppy-$model t_second_floppy $model; done

# At 16x, because at 1x the Mac knows about the disk before this
t_disk_while_busy() {
	begin disk_while_busy disk_while_busy
	emu PB100 disk_while_busy --speed=16x
	expect_rc 0
	expect_out '^\$55555555'
	end
}
run disk_while_busy t_disk_while_busy
run second_floppy-Mac512Ke t_second_floppy Mac512Ke

# t_memory MODEL SIZE KILOBYTES: the size that the Finder shows
t_memory() {
	begin "memory-$1-$2" memory
	sed "s/2,560K/$3/" "$T/memory.dbg" >"$T/size.dbg"
	emu "$1" size "--ram=$2"
	expect_rc 0
	end
}
for model in MacPlus MacSE SEFDHD Classic; do run memory-$model-2.5M t_memory $model 2.5M 2,560K; done
# No such Mac was ever sold
run memory-MacPlus-3M t_memory MacPlus 3M 3,072K
run memory-MacPlus-8M t_memory MacPlus 8M 4,096K
run memory-MacII-5M t_memory MacII 5M 5,120K
for model in IIx IIcx SE30; do run memory-$model-8M t_memory $model 8M 8,192K; done
for size in "2M 2,048K" "4M 4,096K" "6M 6,144K" "10M 10,240K"; do
	run "memory-LC-${size% *}" t_memory LC ${size}
done
for size in "2M 2,048K" "4M 4,096K" "6M 6,144K" "8M 8,192K"; do
	run "memory-PB100-${size% *}" t_memory PB100 ${size}
done

# t_lc_monitor SCREEN MEMORY COLORS: the monitors of the LC, and the most colors that Monitors offers
t_lc_monitor() {
	begin "lc_monitor-$1-$2" lc_monitor
	emu LC lc_monitor "--screen=$1" "--video-memory=$2"
	expect_rc 0
	colors="$(sed -nE 's/^ .* "(4|16|256|Thousands)"$/\1/p' "$T/out.txt" | tail -n 1)"
	[ "$colors" = "$3" ] || fail "the most colors are '$colors', not '$3'"
	expect_file "$T/16.png"
	end
}
run lc_monitor-512x384x8-256K with_scsi "$WORK/7.1.img" t_lc_monitor 512x384x8 256K 256
run lc_monitor-640x480x4-256K with_scsi "$WORK/7.1.img" t_lc_monitor 640x480x4 256K 16
run lc_monitor-512x384x16-512K with_scsi "$WORK/7.1.img" t_lc_monitor 512x384x16 512K Thousands
run lc_monitor-640x480x8-512K with_scsi "$WORK/7.1.img" t_lc_monitor 640x480x8 512K 256

# A line of the screen isn't as long with 256 KB, but the picture must be the same
t_lc_picture() {
	begin lc_picture short
	for size in 256K 512K; do
		printf 'set default-timeout 200s\nwait text "Trash"\nwait for 8s\nguest screenshot "%s.png"\nexit 0\n' $size \
			>"$T/picture.dbg"
		emu LC picture --discard-disks --video-memory=$size
		expect_rc 0
	done
	expect_file "$T/256K.png"
	cmp -s "$T/256K.png" "$T/512K.png" || fail "the pictures differ"
	end
}
run lc_picture with_scsi "$WORK/7.1.img" t_lc_picture

# The disk and the PRAM of the Mac ask for millions of colors, but there is only enough memory for 16 now (mode 82)
t_less_video_memory() {
	begin less_video_memory less_video_memory no-disk
	mac="$T/Mine.mac"
	mkdir -p "$mac"
	cp "$DIR/extras/disks/7.1.hfs" "$mac/system.hfs"
	# play SCRIPT VIDEO_MEMORY
	play() {
		printf '{"model": "II", "video": [{"memory": "%s", "monitor": {"width": 1152, "height": 870}}], %s}\n' \
			"$2" '"drives": [{"image": "system.hfs"}]' >"$mac/machine.json"
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled --diag=vid \
			--dbg-script="$T/$1.dbg" "$mac" </dev/null >"$T/$1.txt" 2>&1)
		modes=$(sed -n 's/.*SetVidMode.*mode=0x//p' "$T/$1.txt" | tr '\n' ' ')
	}
	sed 's/"Restart"/"Shut Down"/; /"Shut Down"/q' "$SCRIPTS/restart_millions.dbg" >"$T/millions.dbg"
	echo 'wait off' >>"$T/millions.dbg"
	play millions 4M
	expect_out 'power-off detected' "$T/millions.txt"
	[ "$modes" = "83 85 " ] || fail "with 4 MB, the modes of the screen are $modes"
	expect_file "$mac/pram-II.bin"
	play less_video_memory 512K
	expect_out 'Exiting with code 0' "$T/less_video_memory.txt"
	[ "$modes" = "82 82 " ] || fail "with 512 KB, the modes of the screen are $modes"
	end
}
run less_video_memory t_less_video_memory

# t_gray_monitor WIDTH HEIGHT COLORS: Monitors in 7.1, with a gray monitor and with a color one of the same size.
# The card knows some gray monitors, and offers COLORS at most.  All show the colors of the Mac as grays.
t_gray_monitor() {
	begin "gray_monitor-$1x$2" lc_monitor no-disk
	mac="$T/Mine.mac"
	mkdir -p "$mac"
	cp "$DIR/extras/disks/7.1.hfs" "$mac/system.hfs"
	for gray in true false; do
		printf '{"model": "II", "video": [{"monitor": {"width": %s, "height": %s, "gray": %s}}], %s}\n' \
			"$1" "$2" $gray '"drives": [{"image": "system.hfs"}]' >"$mac/machine.json"
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled --discard-disks \
			--dbg-script="$T/lc_monitor.dbg" "$mac" </dev/null >"$T/$gray.txt" 2>&1)
		expect_out 'Exiting with code 0' "$T/$gray.txt"
		expect_file "$T/16.png"
		mv "$T/16.png" "$T/$gray.png"
		colors="$(sed -nE 's/^ .* "(16|256|Thousands|Millions)"$/\1/p' "$T/$gray.txt" | tail -n 1)"
		most=Thousands # the last one in view
		[ $gray = false ] || most="$3"
		[ "$colors" = "$most" ] || fail "with gray $gray, the most colors are '$colors', not '$most'"
	done
	cmp -s "$T/true.png" "$T/false.png" && fail "the gray monitor shows the colors"
	end
}
run gray_monitor-640x870 t_gray_monitor 640 870 256
run gray_monitor-640x480 t_gray_monitor 640 480 Thousands

t_shut_down() {
	begin "shut_down-$1" shut_down
	emu "$1" shut_down
	expect_rc 0
	end
}
run shut_down-LC t_shut_down LC
run shut_down-SE30 t_shut_down SE30

# Those that switch themselves off, or sleep, with a disk image and with a SCSI disk
t_power() {
	begin "$2" "$1"
	emu PB100 "$1"
	expect_rc 0
	if [ "$1" = sleep ]; then
		pcs="$(sed -n 's/^\$\(........\) (.*/\1/p' "$T/out.txt" | tr '\n' ' ')"
		[ "$pcs" = "009046BE 009046BE " ] || fail "the Mac doesn't sleep, it is at $pcs"
	fi
	end
}
run power_off-PB100 t_power power_off
run power_off_scsi-PB100 with_scsi "$WORK/7.1.img" t_power power_off
run sleep-PB100 t_power sleep
run sleep_scsi-PB100 with_scsi "$WORK/6.0.8.img" t_power sleep

t_sleep_no_disk() {
	begin sleep_no_disk-PB100 sleep_no_disk no-disk
	(cd "$T/cwd" && "$EMU" --model=PB100 --userdir="$T/user" --headless --silent --unthrottled --time-limit=60 \
		--dbg-script="$T/sleep_no_disk.dbg" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
	pcs=$(sed -n 's/^\$\(009[0-9A-F]*\) .*/\1/p' "$T/out.txt" | sed 's/00902846/asleep/; s/^009.*/awake/' | tr '\n' ' ')
	[ "$pcs" = "awake asleep awake " ] || fail "the Mac is $pcs"
	end
}
run sleep_no_disk-PB100 t_sleep_no_disk

t_sleep_alarm() {
	begin sleep_alarm-PB100 sleep_alarm
	emu PB100 sleep_alarm --diag=pmu
	expect_rc 0
	# When to wake, PC, the time after that, PC, the time after five more minutes
	set -- $(sed -n 's/^\$\([0-9A-F]*\) (.*/0x\1/p' "$T/out.txt")
	[ $# = 5 ] || fail "it printed $# numbers"
	[ "$2 $4" = "0x009046BE 0x009046BE" ] || fail "it is awake at $2 or $4"
	near $(($3 - $1)) 11 5 "the time after it woke"
	near $(($5 - $3)) 306 5 "the time that passed in five minutes of sleep"
	end
}
run sleep_alarm-PB100 t_sleep_alarm

t_set_clock() {
	begin set_clock-PB100 set_clock
	emu PB100 set_clock
	expect_rc 0
	expect_out '^\$A0000000 ' # at once
	expect_out '^\$A00000[0-3][0-9A-F] ' # after a restart
	end
}
run set_clock-PB100 t_set_clock

t_odd_monitor() {
	begin odd_monitor memory
	sed 's/2,560K/8,192K/' "$T/memory.dbg" >"$T/size.dbg"
	emu MacII size --screen=1600x1200x8 --diag=vid
	expect_rc 0
	expect_out 'boot=1600x1200'
	end
}
run odd_monitor t_odd_monitor

# The card has 4 MB at most, so this screen can't have 256 colors
t_big_monitor() {
	begin big_monitor memory
	sed 's/2,560K/8,192K/' "$T/memory.dbg" >"$T/size.dbg"
	emu MacII size --screen=2880x1800x8 --diag=vid
	expect_rc 0
	expect_out 'boot=2880x1800 depth=2 '
	end
}
run big_monitor t_big_monitor

t_system6_colors() {
	begin "system6_colors-$1" system6_colors
	emu "$1" system6_colors --diag=vid
	expect_rc 0
	modes=$(sed -n 's/.*SetVidMode.*mode=0x//p' "$T/out.txt" | tr '\n' ' ')
	[ "$modes" = "83 83 " ] || fail "the modes of the screen are $modes"
	end
}
for model in MacII IIcx; do run system6_colors-$model with_scsi "$WORK/6.0.8.img" t_system6_colors $model; done

# The disk of the template "Macintosh II, System 6"
t_system6_millions() {
	begin "system6_millions-$1" system6_millions no-disk
	cp "$DIR/extras/disks/6.0.8-color.hfs" "$T/cwd/disk.hfs"
	emu "$1" system6_millions --diag=vid
	expect_rc 0
	modes=$(sed -n 's/.*SetVidMode.*mode=0x//p' "$T/out.txt" | tr '\n' ' ')
	[ "$modes" = "83 85 83 85 " ] || fail "the modes of the screen are $modes"
	end
}
for model in MacII IIx; do run system6_millions-$model t_system6_millions $model; done

# size_of FILE.png: its width and height
size_of() { od -An -tu1 -j16 -N8 "$1" | awk 'NF { print $3 * 256 + $4 "x" $7 * 256 + $8 }'; }
expect_size() {
	expect_file "$1"
	[ "$(size_of "$1")" = "$2" ] || fail "$(basename "$1") is $(size_of "$1"), not $2"
}

# Monitors of System 6 can also change the size, with 32-Bit QuickDraw
t_system6_size() {
	begin "system6_size-$1" system6_size no-disk
	cp "$DIR/extras/disks/6.0.8-color.hfs" "$T/cwd/disk.hfs"
	emu "$1" system6_size --diag=vid
	expect_rc 0
	expect_size "$T/restarted.png" 832x624
	end
}
for model in MacII IIx; do run system6_size-$model t_system6_size $model; done

# A size chosen in Monitors of 7.1 is used after a restart, and kept while the Mac is off.  If the monitor
# doesn't have it any more, the Mac starts in the size of that monitor, and Options has no list.
t_screen_size() {
	begin "screen_size-$1" screen_size no-disk
	mac="$T/Mine.mac"
	mkdir -p "$mac"
	cp "$DIR/extras/disks/7.1.hfs" "$mac/system.hfs"
	cp "$SCRIPTS/screen_size_kept.dbg" "$SCRIPTS/screen_size_fixed.dbg" "$T/"
	for step in screen_size screen_size_kept screen_size_fixed; do
		monitor='"multipleScan": true'
		[ $step != screen_size_fixed ] || monitor='"width": 640, "height": 480'
		printf '{"model": "%s", "video": [{"monitor": {%s}}], "drives": [{"image": "system.hfs"}]}\n' \
			"$1" "$monitor" >"$mac/machine.json"
		(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled --diag=vid \
			--dbg-script="$T/$step.dbg" "$mac" </dev/null >"$T/$step.txt" 2>&1)
		expect_out 'Exiting with code 0' "$T/$step.txt"
	done
	expect_size "$T/restarted.png" 832x624
	expect_size "$T/kept.png" 832x624
	expect_size "$T/fixed.png" 640x480
	expect_out 'saved: 0x84, 640x480' "$T/screen_size_fixed.txt"
	grep -q '"512 x 384"' "$T/screen_size_fixed.txt" && fail "a fixed monitor has a list of sizes"
	end
}
for model in II IIFDHD IIx IIcx; do run screen_size-$model t_screen_size $model; done

# The SE/30 has the same card code, in slot $E, with one size: the Options have no list
t_screen_size_built_in() {
	begin "$1" screen_size no-disk
	cp "$DIR/extras/disks/7.1.hfs" "$T/cwd/disk.hfs"
	sed '/^guest click text "832 x 624"/,$d' "$SCRIPTS/screen_size.dbg" >"$T/screen_size.dbg"
	printf 'guest screenshot "options.png"\nexit 0\n' >>"$T/screen_size.dbg"
	emu MacSE30 screen_size --diag=vid
	expect_rc 0
	expect_size "$T/options.png" 512x342
	expect_out 'res\[0\]: id=1 512x342'
	! grep -q 'res\[1\]\|"[0-9]* x [0-9]*"' "$T/out.txt" || fail "a list of sizes"
	end
}
run screen_size-SE30 t_screen_size_built_in

# t_thousands_after_16 MODEL DEPTH CHOSEN: with 24-bit addresses, a 68030 Mac reaches 1 MB of the card.  256 colors would need
# more here, so thousands come after 16 colors.  Our Mac II has 256.  A bus error in the card's slot, or in the next
# one, is a screen drawn too far.
t_thousands_after_16() {
	begin "thousands_after_16-$1" thousands_after_16 no-disk
	cp "$DIR/extras/disks/7.1.hfs" "$T/cwd/disk.hfs"
	emu "$1" thousands_after_16 --screen=1600x1200x8 --diag=vid,bus
	expect_rc 0
	expect_out "boot=1600x1200 depth=$2 "
	[ "$(grep -A1 'SetVidMode → mode=0x83' "$T/out.txt" | grep -c "the depth is now $3")" = 2 ] || fail "the mode isn't used, or isn't kept"
	! grep 'bus error' "$T/out.txt" | grep -q '\$F9\|\$FA0' || fail "drawn outside of the card"
	end
}
run thousands_after_16-MacII t_thousands_after_16 MacII 3 3
for model in MacIIx MacIIcx; do run thousands_after_16-$model t_thousands_after_16 $model 2 4; done

# QuickDraw reads past the last pixel, so a screen of exactly 1 MB is too large for 256 colors on these
t_screen_of_1MB() {
	begin "screen_of_1MB-$1" memory
	sed 's/2,560K/8,192K/' "$T/memory.dbg" >"$T/size.dbg"
	emu "$1" size --screen=1024x1024x8 --diag=vid
	expect_rc 0
	expect_out "boot=1024x1024 depth=$2 "
	end
}
run screen_of_1MB-MacII t_screen_of_1MB MacII 3
run screen_of_1MB-MacIIx t_screen_of_1MB MacIIx 2

# A restart in a size with fewer colors looks like any other start in that size: white and black are right
t_screen_size_colors() {
	begin screen_size_colors screen_size_colors no-disk
	cp "$SCRIPTS/welcome.dbg" "$T/"
	cp "$DIR/extras/disks/7.1.hfs" "$T/cwd/disk.hfs"
	emu MacII screen_size_colors --video-memory=512K
	expect_rc 0
	expect_size "$T/welcome.png" 1024x768
	mv "$T/welcome.png" "$T/restarted.png"
	mv "$T/user" "$T/user-restarted"
	mkdir "$T/user"
	cp "$DIR/extras/disks/7.1.hfs" "$T/cwd/disk.hfs"
	emu MacII welcome --video-memory=512K --screen=1024x768x4
	expect_rc 0
	cmp -s "$T/restarted.png" "$T/welcome.png" || fail "the colors are wrong after the restart"
	end
}
run screen_size_colors t_screen_size_colors

# t_video_address MODEL SLOT: the SE/30 has its screen in slot $E, and the others in slot 9
t_video_address() {
	begin "video_address-$1" video_address
	sed "s/F9/F$2/g; s/F${2}9/F$2$2/g" "$SCRIPTS/video_address.dbg" >"$T/video_address.dbg"
	emu "$1" video_address
	expect_rc 0
	expect_out 'CB2: 01'
	expect_out "F${2}000004: 12345678"
	expect_out "F$2${2}00004: 9ABCDEF0"
	end
}
for model in MacII MacIIFDHD IIx IIcx; do run video_address-$model t_video_address $model 9; done
run video_address-SE30 t_video_address SE30 E

# The emulator looks at the mouse itself, all the time: no watchpoint must stop on that
t_watch_mouse() {
	begin "watch_mouse-$1" watch_mouse
	emu "$1" watch_mouse
	expect_rc 0
	! grep -q 'read of \$0000082C' "$T/out.txt" || fail "a watchpoint saw the emulator"
	end
}
for model in MacPlus MacII IIx; do
	run watch_mouse-$model t_watch_mouse $model
done

# A program fills more memory than the Mac has, and checks it (macsrc/tests/bigmemory)
t_virtual_memory() {
	begin "virtual_memory-$1" virtual_memory
	cp "$DIR/macsrc/tests/bigmemory/Big Memory.dsk" "$T/cwd/floppy.dsk"
	# An SE/30 can't turn itself off
	[ "$1" != SE30 ] || sed -i.bak 's/^wait off$/wait for 20s/' "$T/virtual_memory.dbg"
	emu "$1" virtual_memory --ram=2M --diag=bus
	expect_rc 0
	expect_out 'pages of 4096 bytes'
	expect_out 'text match "Memory good"'
	faults=$(grep -c 'BUS.*function code 1$' "$T/out.txt")
	[ "$faults" -gt 2000 ] || fail "only $faults absent pages"
	end
}
for model in IIx IIcx SE30; do
	run virtual_memory-$model with_scsi "$WORK/7.1.img" t_virtual_memory $model
done

# The same tests as for the .Sony disks: every sector is there, or none
run scsi_killed with_scsi "$WORK/6.0.8.img" t_disk_killed
run scsi_exit-exit with_scsi "$WORK/6.0.8.img" t_disk_exit 7 'exit 7\n' ''
run scsi_exit-time_limit with_scsi "$WORK/6.0.8.img" t_disk_exit 124 'wait for 100000s\n' \
	'--time-limit=6'
not_on_windows 'no checkpoints' scsi_checkpoint with_scsi "$WORK/6.0.8.img" t_disk_checkpoint
run scsi_killed-MacII on MacII with_scsi "$WORK/6.0.8.img" t_disk_killed
not_on_windows 'no checkpoints' scsi_checkpoint-MacII \
	on MacII with_scsi "$WORK/6.0.8.img" t_disk_checkpoint
not_on_windows 'no checkpoints' scsi_checkpoint-PB100 \
	on PB100 with_scsi "$WORK/6.0.8.img" t_disk_checkpoint

# number_at FILE OFFSET: the long there, as hex digits
number_at() { od -An -tx1 -j "$2" -N 4 "$1" | tr -d ' '; }

t_scsi_discard() {
	begin "$1" disk_write
	emu MacPlus disk_write --disk-cost=off --discard-disks
	expect_rc 0
	cmp -s "$ORIGINAL" "$IMAGE" || fail "the image was written"
	expect_no_changes
	end
}
run scsi_discard with_scsi "$WORK/6.0.8.img" t_scsi_discard

# A .Sony disk, and two volumes on the SCSI disk: each driver writes to its own
t_scsi_and_sony() {
	begin "$1" scsi_and_sony
	cp "$SCRIPTS/disk_op.dbg" "$T/"
	cp "$DISK" "$T/cwd/disk.hfs"
	emu "$MODEL" scsi_and_sony disk.hfs
	expect_rc 0
	[ "$(grep -c '^  ([0-9]*,[0-9]*) "Macintosh"$' "$T/out.txt")" = 2 ] || fail "not two startup disks"
	expect_out '^  ([0-9]*,[0-9]*) "maxivmac Tools"$'
	[ "$(number_at "$T/cwd/disk.hfs" 65536)" = 000000a1 ] || fail "not in the .Sony disk"
	[ "$(number_at "$IMAGE" $((START + 65536)))" = 000000a2 ] || fail "not in the first volume"
	second=$((START + $(wc -c <"$DISK")))
	[ "$(number_at "$IMAGE" $((second + 65536)))" = 000000a3 ] || fail "not in the second volume"
	expect_no_changes
	end
}
run scsi_and_sony with_scsi "$WORK/two.img" t_scsi_and_sony
run scsi_and_sony-MacII on MacII with_scsi "$WORK/two.img" t_scsi_and_sony
run scsi_and_sony-IIx on IIx with_scsi "$WORK/two.img" t_scsi_and_sony

# The Mac shuts down, and the emulator stops although the SCSI disk is never ejected
t_scsi_shutdown() {
	begin "$1" scsi_shutdown
	cp "$DISK" "$T/cwd/disk.hfs"
	emu MacPlus scsi_shutdown disk.hfs
	expect_rc 1
	expect_out 'the emulator quit before the end of the script'
	cmp -s "$ORIGINAL" "$IMAGE" && fail "the SCSI disk was not written"
	expect_no_changes
	end
}
run scsi_shutdown with_scsi "$WORK/6.0.8.img" t_scsi_shutdown

# never_opened IMAGE: puts back the 30 blocks of 6.0.8.hfs that opening its Control Panel for the
# first time changed, so that the next time is the first one again
never_opened() {
	from=0
	for run in "2 2" "1613 2" "1616 4" "3208 4" "3608 1" "4369 1" "4846 14" "4972 2"; do
		dd if="$SCRIPTS/first_control_panel.bin" of="$1" bs=512 conv=notrunc \
			skip=$from seek="${run% *}" count="${run#* }" 2>/dev/null
		from=$((from + ${run#* }))
	done
}

# The user closes the window: the Mac flushes its disks first, so the next start works.  The
# Control Panel of System 6 doesn't do it right: see docs/features/COW.md.
t_close_window() {
	begin "close_window-$1" close_window
	never_opened "$IMAGE"
	printf 'wait text "Special" 60s\nexit 0\n' >"$T/again.dbg"
	emu "$1" close_window --diag=extfs
	expect_rc 0
	expect_out 'FlushVol(-1) -> 0'
	emu "$1" again
	expect_rc 0
	end
}
run close_window-MacPlus t_close_window MacPlus
run close_window-MacII t_close_window MacII
run close_window-SE30 t_close_window SE30
run close_window-LC t_close_window LC
run close_window-PB100 t_close_window PB100

# The same while the Mac sleeps: it has to wake, or it never writes what it has in memory
t_close_asleep() {
	begin "$1" close_window
	never_opened "$IMAGE"
	printf 'wait text "Special" 60s\nexit 0\n' >"$T/again.dbg"
	sed 's/^close$/guest menu "Special" "Sleep"\nwait for 5s\nprint pc\nclose/' "$T/close_window.dbg" >"$T/asleep.dbg"
	emu PB100 asleep --diag=extfs
	expect_rc 0
	expect_out '^\$009046BE ' # it slept
	expect_out 'FlushVol(-1) -> 0'
	emu PB100 again
	expect_rc 0
	end
}
run close_asleep-PB100 t_close_asleep

# The same as a power cut, or the test above proves nothing
t_power_cut() {
	begin power_cut close_window
	never_opened "$IMAGE"
	printf 'wait text "Special" 60s\nexit 0\n' >"$T/again.dbg"
	sed 's/^close$/exit 0/' "$T/close_window.dbg" >"$T/cut.dbg"
	emu MacPlus cut
	expect_rc 0
	emu MacPlus again
	expect_rc 4 # it never gets there
	end
}
run power_cut t_power_cut

# The disks that we ship survive it: their Control Panel was already opened (#131)
t_shipped_disk() {
	begin "shipped_disk-$1-$2" close_window no-disk
	cp "$DIR/extras/disks/$2" "$IMAGE"
	printf 'wait text "Special" 60s\nexit 0\n' >"$T/again.dbg"
	sed 's/^close$/exit 0/' "$T/close_window.dbg" >"$T/cut.dbg"
	emu "$1" cut
	expect_rc 0
	emu "$1" again
	expect_rc 0
	end
}
for setup in "MacPlus 6.0.8.hfs" "MacII 6.0.8.hfs" "MacII 6.0.8-color.hfs"; do
	run "shipped_disk-$(echo "$setup" | tr ' ' '-')" t_shipped_disk ${setup}
done

# Reboot flushes the disks too.  "guest reset" doesn't: the Mac never gets back to the Finder.
t_reboot() {
	begin "$1" close_window
	never_opened "$IMAGE"
	command=$2 code=$3
	sed "s/^close\$/guest $command\nwait for 5s\nwait text \"Special\" 60s\nexit 0/" "$T/close_window.dbg" >"$T/restart.dbg"
	emu MacPlus restart --diag=extfs
	expect_rc "$code"
	end
}
run reboot t_reboot reboot reboot 0
run reset_cuts t_reboot reset_cuts reset 4

# Both restart a Mac that sleeps, instead of only waking it.  Reboot flushes the disks first.
t_restart_asleep() {
	begin "$2" restart_asleep
	sed "s/^guest reboot\$/guest $1/" "$SCRIPTS/restart_asleep.dbg" >"$T/restart_asleep.dbg"
	emu PB100 restart_asleep --diag=extfs
	expect_rc 0
	expect_out '^\$009046BE ' # it slept
	expect_out 'text match "Welcome to Macintosh"'
	if [ "$1" = reboot ]; then
		expect_out 'FlushVol(-1) -> 0'
	else
		grep FlushVol "$T/out.txt" && fail "a reset doesn't flush"
	fi
	end
}
run reboot_asleep-PB100 t_restart_asleep reboot
run reset_asleep-PB100 t_restart_asleep reset

# The Mac has told the PMU that it sleeps, and the PMU still leaves it 50 ms
t_reset_falling_asleep() {
	begin "$1" restart_asleep
	sed 's/^guest reboot$/guest reset/; s/^wait for 5s$/wait $9046BE/' "$SCRIPTS/restart_asleep.dbg" >"$T/restart_asleep.dbg"
	emu PB100 restart_asleep --diag=pmu
	expect_rc 0
	expect_out 'text match "Welcome to Macintosh"'
	grep 'the Mac sleeps' "$T/out.txt" && fail "it was already asleep"
	end
}
run reset_falling_asleep-PB100 t_reset_falling_asleep

# After Shut Down, a Plus waits for the user to switch it off: there is nothing to flush
t_close_after_shutdown() {
	begin close_after_shutdown close_window
	sed 's/^close$/guest menu "Special" "Shut Down"\nwait for 20s\nclose/' "$T/close_window.dbg" >"$T/shutdown.dbg"
	emu MacPlus shutdown --diag=extfs
	expect_rc 0
	grep -E "FlushVol|doesn't answer" "$T/out.txt" && fail "it tried to flush"
	end
}
run close_after_shutdown t_close_after_shutdown

# --diag=scsi shows the commands
t_scsi_diag() {
	begin "$1" boot_wait
	emu MacPlus boot_wait --discard-disks --diag=scsi
	expect_rc 0
	expect_out '^\[SCSI\] ID 0: 08 .*, READ(6)$'
	expect_out '^\[SCSI\] ID 0: 28 .*, READ(10)$'
	grep -q 'error [0-9A-F]/\|not emulated' "$T/out.txt" && fail "a command failed"
	end
}
run scsi_diag with_scsi "$WORK/6.0.8.img" t_scsi_diag

# Two DaynaPORT cards: each sends a frame to the other
t_daynaport() {
	begin "$1" daynaport
	emu MacPlus daynaport --discard-disks --scsi3=daynaport --scsi4=daynaport disk.hfs
	expect_rc 0
	expect_out '^\$00100500: 00 40 00 00 00 00 FF FF FF FF FF FF 52 55 0A 00'
	expect_out '^\$00100510: 02 0F 88 B5 70 69 6E 67'
	expect_out '^\$00100600: 00 40 00 00 00 00 52 55 0A 00 02 0F 52 55 0A 00'
	expect_out '^\$00100610: 02 10 88 B5 70 6F 6E 67'
	end
}
run daynaport t_daynaport

disk="--scsi0=$WORK/6.0.8.img"
run scsi_no_scsi t_no_start 3 "SCSI device 0 can't be used: Mac512Ke has no SCSI" "--model=Mac512Ke $disk"
run scsi_id t_no_start 2 "to --scsi6=PATH, .* not '--scsi7=x'" \
	"--model=MacPlus --scsi7=x"
run scsi_two_same_id t_no_start 2 "two devices for --scsi0" "--model=MacPlus $disk $disk"
run scsi_volume t_no_start 3 'can.t be a SCSI disk: it is a volume.*"imgutil mkdisk"' \
	"--model=MacPlus --scsi0=$DISK"
run scsi_not_a_disk t_no_start 3 'it has no driver descriptor' \
	"--model=MacPlus --scsi0=$DIR/test/run_script_tests.sh"
run scsi_missing t_no_start 3 "'nope.img' can't be opened: No such file" \
	"--model=MacPlus --scsi3=nope.img"
# A blank disk next to the startup disk: the Mac starts as usual, and leaves it alone
"$imgutil" mkblank 20M "$WORK/blank.img" >/dev/null || echo "ERROR: imgutil can't make blank.img"
t_scsi_blank() {
	begin "$1" boot_wait
	cp "$DISK" "$T/cwd/disk.hfs"
	emu "$MODEL" boot_wait --diag=scsi disk.hfs
	expect_rc 0
	expect_out '^\[SCSI\] ID 0: 08 .*, READ(6)$'
	cmp -s "$ORIGINAL" "$IMAGE" || fail "the blank disk was written"
	expect_no_changes
	end
}
run scsi_blank-MacPlus with_scsi "$WORK/blank.img" t_scsi_blank
run scsi_blank-MacII on MacII with_scsi "$WORK/blank.img" t_scsi_blank

# What is left when Apple's tool is stopped while it erases an old partition map: the first
# blocks are erased, and two entries of the map aren't
{ head -c 1536 /dev/zero && tail -c +1537 "$WORK/two.img" | head -c 1024 &&
	head -c 1000448 /dev/zero; } >"$WORK/erased.img"
run scsi_blank_erased with_scsi "$WORK/erased.img" t_scsi_blank

# Almost blank: something in the first blocks, a volume without its first two blocks, and
# nothing at all
{ head -c 20000 /dev/zero && echo something && head -c 45004 /dev/zero; } >"$WORK/almost.img"
run scsi_blank_almost t_no_start 3 'it has no driver descriptor' \
	"--model=MacPlus --scsi0=$WORK/almost.img"
{ head -c 1024 /dev/zero && tail -c +1025 "$WORK/tools.hfs"; } >"$WORK/no_boot.hfs"
run scsi_blank_volume t_no_start 3 'can.t be a SCSI disk: it is a volume' \
	"--model=MacPlus --scsi0=$WORK/no_boot.hfs"
: >"$WORK/empty.img"
run scsi_blank_empty t_no_start 3 'it has no driver descriptor' \
	"--model=MacPlus --scsi0=$WORK/empty.img"
cp "$WORK/blank.img" "$WORK/blank_locked.img" && chmod a-w "$WORK/blank_locked.img"
run scsi_blank_read_only t_no_start 3 'the file is read-only' \
	"--model=MacPlus --scsi0=$WORK/blank_locked.img"

t_mkblank() {
	begin "$1" short no-disk
	[ "$(wc -c <"$WORK/blank.img")" -eq 20971520 ] || fail "not 20 MB"
	"$imgutil" mkblank 5G "$T/large.img" >"$T/out.txt" 2>&1 # over 32 bits
	[ "$(wc -c <"$T/large.img")" -eq 5368709120 ] || fail "not 5 GB"
	rm -f "$T/large.img"
	echo mine >"$T/mine.img"
	"$imgutil" mkblank 1M "$T/mine.img" >"$T/out.txt" 2>&1 && fail "a file was replaced"
	expect_out 'cannot create'
	[ "$(cat "$T/mine.img")" = mine ] || fail "a file was changed"
	for size in 100 0M 1025G 5K M -1M; do
		"$imgutil" mkblank "$size" "$T/new.img" >"$T/out.txt" 2>&1 && fail "size $size accepted"
		expect_out 'the size must be'
	done
	[ ! -e "$T/new.img" ] || fail "a file was made"
	end
}
run mkblank t_mkblank

cp "$WORK/two.img" "$WORK/twice.img"
run scsi_twice t_no_start 3 'is already in use' \
	"--model=MacPlus --scsi0=$WORK/twice.img --scsi1=$WORK/twice.img"
cp "$WORK/two.img" "$WORK/locked.img"
chmod 444 "$WORK/locked.img"
run scsi_read_only t_no_start 3 'the file is read-only' "--model=MacPlus --scsi0=$WORK/locked.img"

# ── CD-ROM ─────────────────────────────────────────────────────────────

# Apple's CD-ROM driver isn't in this repository, so the Mac reads the discs without it.  Two
# small ones, with letters in the sixth block.  They can't be written, and all the tests use
# them at the same time.
for letter in A B; do
	disc="$WORK/$(echo $letter | tr AB ab).iso"
	{ head -c 10240 /dev/zero && printf "$letter$letter$letter$letter" &&
		head -c 5000 /dev/zero; } >"$disc"
	chmod a-w "$disc"
done
begin_cd() {
	begin "$1" "$2"
	cp "$SCRIPTS/cd_setup.dbg" "$SCRIPTS/cd_read.dbg" "$T/"
}
# in_discs [args...]: like emu, from the folder of the discs
in_discs() {
	(cd "$WORK" && "$EMU" --userdir="$T/user" --headless --silent --model="$MODEL" --unthrottled "$@" \
		"$T/cwd/disk.hfs" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_no_changes
}

t_scsi_cd() {
	begin_cd "$1" scsi_cd
	ram=""
	[ "$MODEL" = LC ] && ram=--ram=4M # the script puts its code after the first 2 MB
	in_discs $ram --dbg-script="$T/scsi_cd.dbg" --scsi3=cd:a.iso --scsi5=cd:a.iso --scsi6=cd: --diag=scsi
	expect_rc 1
	expect_numbers scsi_cd
	expect_out '^ID 3: a.iso$'
	expect_out '^ID 5: a.iso$'
	expect_out '^ID 6: no disc$'
	expect_out '^\[SCSI\] ID 3:   error 2/B0, there is no disc$'
	expect_out '^\[SCSI\] ID 3:   error 6/28, there is a new disc$'
	expect_out 'The Mac uses the disc in the drive: eject it in the Mac first'
	end
}
run scsi_cd-MacPlus t_scsi_cd
run scsi_cd-MacSE on MacSE t_scsi_cd
run scsi_cd-MacII on MacII t_scsi_cd
run scsi_cd-LC on LC t_scsi_cd
run scsi_cd-PB100 on PB100 t_scsi_cd

# The last command of the script is refused, which ends it
t_cd_asleep() {
	begin_cd "$1" cd_asleep
	cp "$SCRIPTS/cd_asleep_read.dbg" "$T/"
	in_discs --dbg-script="$T/cd_asleep.dbg" --scsi3=cd:a.iso --diag=scsi
	expect_rc 1
	expect_numbers cd_asleep
	expect_out 'The Mac uses the disc in the drive: eject it in the Mac first'
	end
}
run cd_asleep-PB100 on PB100 t_cd_asleep

# A shared folder that the user adds wakes the Mac too
t_folder_asleep() {
	begin "$1" sleep
	mkdir "$T/shared"
	printf '%s\n' 'wait text "Special" 60s' 'wait for 8s' 'guest menu "Special" "Sleep"' 'wait for 5s' 'print pc' \
		"guest drive mount $T/shared" 'wait for 5s' 'print pc' 'exit 0' >"$T/folder.dbg"
	emu PB100 folder --diag=pmu
	expect_rc 0
	expect_out '^\$009046BE '
	expect_out 'the Mac wakes'
	end
}
run folder_asleep-PB100 t_folder_asleep

t_scsi_cd_checkpoint() {
	begin_cd "$1" scsi_cd_checkpoint
	in_discs --dbg-script="$T/scsi_cd_checkpoint.dbg" --scsi3=cd:a.iso
	expect_rc 0
	expect_numbers scsi_cd_checkpoint
	expect_out '^ID 3: no disc$'
	end
}
not_on_windows 'no checkpoints' scsi_cd_checkpoint t_scsi_cd_checkpoint
not_on_windows 'no checkpoints' scsi_cd_checkpoint-MacII on MacII t_scsi_cd_checkpoint

run scsi_cd_no_scsi t_no_start 3 "SCSI device 3 can't be used: Mac512Ke has no SCSI" \
	"--model=Mac512Ke --scsi3=cd:"
run scsi_cd_missing t_no_start 3 "'nope.iso' can't be used: No such file" \
	"--model=MacPlus --scsi3=cd:nope.iso"
run scsi_cd_empty t_no_start 3 'can.t be used: it is empty' \
	"--model=MacPlus --scsi3=cd:$WORK/empty.img"
{ printf '\000\377\377\377\377\377\377\377\377\377\377\000' && head -c 5000 /dev/zero; } \
	>"$WORK/raw.iso"
run scsi_cd_raw t_no_start 3 'it is a raw image, with blocks of 2352 bytes' \
	"--model=MacPlus --scsi3=cd:$WORK/raw.iso"

# ── Tool Disk ──────────────────────────────────────────────────────────

# Two emulators use it at the same time.  Its file can be written, as in a checkout.
t_tool_disk() {
	begin tool_disk tool_disk
	tools="$T/data/system/tools.hfs"
	mkdir -p "$T/data"
	cp -R "$DIR/data/debug" "$DIR/data/roms" "$DIR/data/system" "$T/data/"
	chmod 644 "$tools"
	cp "$DISK" "$T/cwd/other.hfs"
	for disk in other disk; do
		(cd "$T/cwd" && exec "$EMU" --userdir="$T/user" --headless --silent --model=MacPlus --unthrottled \
			--datadir="$T/data" --dbg-script="$T/tool_disk.dbg" $disk.hfs \
			../data/system/tools.hfs </dev/null >"$T/$disk.txt" 2>&1) &
		[ $disk = disk ] || other=$!
	done
	for pid in $! $other; do
		wait $pid
		RC=$?
		expect_rc 1
	done
	for disk in other disk; do
		cp "$T/$disk.txt" "$T/out.txt"
		[ "$(grep -c '^drive 1: tools.hfs, locked' "$T/out.txt")" -eq 2 ] ||
			fail "not locked before and after the reset"
		expect_out 'FFD4'
		expect_out '"tools.hfs" is always locked'
	done
	cmp "$DIR/data/system/tools.hfs" "$tools" || fail "the Tool Disk was written"
	expect_no_changes
	end
}
run tool_disk t_tool_disk

# ── More than six drives (#44) ──────────────────────────────────────────

# t_many_drives MODEL [args...]: each disk reaches the Finder, on a desk with nothing else.
# The last argument is the name of the test.
t_many_drives() {
	begin "many_drives-$1" many_drives
	cp "$DIR"/extras/utils/*.dsk "$DIR/extras/disks/3.2.dsk" "$DIR/data/system/tools.hfs" \
		"$WORK/6.0.8.img" "$T/cwd/"
	cp "$DIR/extras/disks/2.0.dsk" "$T/cwd/2.0.dsk"
	chmod u+w "$T"/cwd/*
	DISK_ARG="disk.hfs clipin-1.1.0.dsk clipout-1.1.0.dsk exportfl-1.3.1.dsk importfl-1.2.2.dsk
		3.2.dsk 2.0.dsk tools.hfs"
	emu "$1" many_drives --drives=32 --scsi0=6.0.8.img
	expect_rc 0
	[ "$(grep -c '^drive [0-7]: ' "$T/out.txt")" = 8 ] || fail "not all eight disks are there"
	expect_out '"maxivmac Tools"'
	expect_out '"System Disk"'
	emu "$1" many_drives
	expect_rc 3
	expect_out '"tools.hfs" can.t be inserted: all 6 drives have a disk'
	end
}
for model in MacPlus MacII PB100 IIx SE30; do run many_drives-$model t_many_drives $model; done

# t_read_me MODEL SYSTEM: TeachText shows the README
t_read_me() {
	begin "read_me-$1" read_me no-disk
	cp "$DIR/extras/disks/$2.hfs" "$T/cwd/disk.hfs"
	cp "$DIR/data/system/tools.hfs" "$T/cwd/"
	DISK_ARG='disk.hfs tools.hfs'
	emu "$1" read_me
	expect_rc 0
	end
}
run read_me-MacPlus t_read_me MacPlus 6.0.8
run read_me-MacII t_read_me MacII 7.1

# ── The INIT ───────────────────────────────────────────────────────────

# Installed from the Tool Disk.  Then the Mac has a SCSI disk and a shared folder too.
t_init() {
	begin "init-$MODEL" init_install
	cp "$SCRIPTS/init_disks.dbg" "$T/"
	cp "$DIR/data/system/tools.hfs" "$WORK/6.0.8.img" "$T/cwd/"
	mkdir "$T/cwd/shared"
	echo a >"$T/cwd/shared/a"
	DISK_ARG='disk.hfs tools.hfs'
	# A PowerBook switches itself off at Shut Down, which would end the script too early
	installer="$MODEL"
	[ "$MODEL" = PB100 ] && installer=MacPlus
	emu "$installer" init_install
	expect_rc 0
	DISK_ARG=disk.hfs
	emu "$MODEL" init_disks --diag=extfs,init --scsi0=6.0.8.img --shared=shared
	expect_rc 0
	expect_out '1 drives mounted'
	expect_out '^\$54455354'
	[ "$(grep -c '^\$00000000 (0)' "$T/out.txt")" -eq 3 ] || fail "a call failed"
	grep -q 'guest unmount' "$T/out.txt" && fail "the shared folder was ejected"
	end
}
for model in MacPlus PB100 SE30; do run init-$model on $model t_init; done

# ── The mouse ──────────────────────────────────────────────────────────

# The Plus reads the button of its mouse from the VIA, the SE from the ADB
t_click_hold() {
	begin "click_hold-$1" click_hold
	emu "$1" click_hold
	expect_rc 0
	states=$(sed -n 's/^\$00000172: *\(..\).*/\1/p' "$T/out.txt" | tr '\n' ' ')
	[ "$states" = "00 80 " ] || fail "the button was $states"
	end
}
for model in MacPlus MacSE; do run click_hold-$model t_click_hold $model; done

# What follows a click waits until the button is up: at once, just as it goes up (5 ticks are
# 83 ms at 1x), or 1 s later at 16x
t_after_click() {
	begin "after_click-$1" after_click
	emu "$1" after_click
	expect_rc 0
	sed 's/^guest click 300 200$/&\nwait for 88ms/' "$SCRIPTS/after_click.dbg" >"$T/after_click.dbg"
	emu "$1" after_click
	expect_rc 0
	sed 's/^guest click 300 200$/&\nwait for 1s/' "$SCRIPTS/after_click.dbg" >"$T/after_click.dbg"
	emu_real "$1" after_click
	expect_rc 0
	end
}
for model in MacPlus MacSE; do run after_click-$model t_after_click $model; done

# ── Address errors (#48) ───────────────────────────────────────────────

# t_address_error SCRIPT MODEL RC TEXT: the script sources address_error.dbg
t_address_error() {
	begin "$5" "$1"
	cp "$SCRIPTS/address_error.dbg" "$T/"
	emu "$2" "$1"
	expect_rc "$3"
	expect_out "$4"
	end
}
run address_error_bomb-MacPlus t_address_error address_error_bomb MacPlus 0 'text match "address error"'
run address_error_bomb-MacSE t_address_error address_error_bomb MacSE 0 'text match "address error"'
run address_error_none-MacII t_address_error address_error_none MacII 0 'FFFFFC04'
run address_error_stop t_address_error address_error_stop MacPlus 1 \
	'by .*: 3038  MOVE.W [$]1001, D0'
run address_error_halt t_address_error address_error_halt MacPlus 1 'the CPU halted: double fault'

# ── Recording and tracing ──────────────────────────────────────────────

# rec MACHINE [args...]: run a MODEL or a .mac file, without a script, on a
# fresh disk in $T/cwd, output in $T/out.txt, exit status in $RC
rec() {
	machine="$1"
	shift
	cp "$DISK" "$T/cwd/disk.hfs"
	case "$machine" in
	*.mac) ;;
	*) set -- --model="$machine" "$@" disk.hfs && machine= ;;
	esac
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled --time-limit=20 "$@" $machine \
		</dev/null >"$T/out.txt" 2>&1)
	RC=$?
}

# A .mac file is recorded, verified and traced like --model
t_record_mac_file() {
	begin "$1" short
	printf '{"model": "Plus", "drives": [{"image": "%s"}]}\n' "$T/cwd/disk.hfs" >"$T/cwd/rec.mac"
	rec rec.mac --record=a.golden --max-instructions=1000000
	expect_rc 0
	expect_file "$T/cwd/a.golden"
	rec rec.mac --verify=a.golden
	expect_rc 0
	expect_out '^PASS'
	rec rec.mac --trace-cpu=t.txt --time-limit=2
	expect_out '^CPU @' "$T/cwd/t.txt"
	rec MacSE --verify=a.golden
	expect_rc 3
	expect_out 'model mismatch'
	end
}
run record_mac_file t_record_mac_file

# The video card gets the same memory when verifying: it depends on the screen
t_record_screen() {
	begin "$1" short
	rec MacII --screen=1400x1100x8 --record=a.golden --max-instructions=4000000
	expect_rc 0
	rec MacII --verify=a.golden
	expect_rc 0
	expect_out '^PASS'
	end
}
run record_screen t_record_screen

# The command line wins over the .mac file
t_mac_file_options() {
	begin "$1" short
	printf '{"model": "Plus", "memory": "4M", "speed": "max", "drives": [{"image": "%s"}]}\n' "$T/cwd/disk.hfs" \
		>"$T/cwd/rec.mac"
	rec MacPlus --speed=2x --ram=1M --record=a.golden --max-instructions=1000000
	expect_rc 0
	rec rec.mac --speed=2x --ram=1M --record=b.golden --max-instructions=1000000
	expect_rc 0
	cmp "$T/cwd/a.golden" "$T/cwd/b.golden" || fail "--speed or --ram had no effect"
	rec rec.mac --rom=nope.ROM --max-instructions=1000
	expect_rc 3
	expect_out "the ROM 'nope.ROM' can't be used"
	end
}
run mac_file_options t_mac_file_options

# The Mac gets more CPU time per tick at higher speeds, so a recording only
# matches at its own
t_record_speed() {
	begin "$1" short
	for speed in 1x 6x 16x; do
		rec MacPlus --speed=$speed --record=$speed.golden --max-instructions=3000000
		expect_rc 0
		rec MacPlus --verify=$speed.golden
		expect_rc 0
		expect_out '^PASS'
	done
	cmp -s "$T/cwd/1x.golden" "$T/cwd/16x.golden" && fail "1x and 16x recorded the same"
	end
}
run record_speed t_record_speed

# 0 to 5, powers of two, are the old way to give a speed
t_old_speed() {
	begin "$1" short
	rec MacPlus --speed=16x --record=new.golden --max-instructions=100000
	expect_rc 0
	! grep -q 'Warning: --speed' "$T/out.txt" || fail "a warning for the new way"
	rec MacPlus --speed=4 --record=old.golden --max-instructions=100000
	expect_rc 0
	expect_out 'Warning: --speed: 4 is the old way to write 16x'
	cmp "$T/cwd/new.golden" "$T/cwd/old.golden" || fail "4 isn't 16x"
	end
}
run old_speed t_old_speed

t_record_refused() {
	begin "$1" short
	rec MacPlus --trace=a.txt --trace-cpu=b.txt
	expect_rc 2
	expect_out 'trace and --trace-cpu are mutually exclusive'
	rec MacPlus --record=a.golden --verify=b.golden
	expect_rc 2
	expect_out 'record and --verify are mutually exclusive'
	expect_no_file "$T/cwd/a.golden"
	rec MacPlus --trace=no/such/folder.txt --time-limit=5
	expect_rc 3
	expect_out "cannot write the trace 'no/such/folder.txt'"
	end
}
run record_refused t_record_refused

# The launcher.  Its window is never shown, but it needs a display and OpenGL.
t_launcher() {
	begin launcher short no-disk
	mkdir -p "$T/user/macs/Letters.mac" "$T/user/macs/Broken.mac"
	cp "$DISK" "$T/user/macs/Letters.mac/letters.hfs"
	printf '{"model": "Plus", "drives": [{"image": "letters.hfs"}]}\n' >"$T/user/macs/Letters.mac/machine.json"
	printf '{"model": "Plus"' >"$T/user/macs/Broken.mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/launcher.skipped"
		return
	fi
	cat >"$T/ui.txt" <<-EOF
		click Broken
		wait 100
		expect Edit the file
		absent Duplicate
		click Letters
		wait 100
		expect Start
		click Duplicate
		wait 300
		expect Letters 2
		click Manage…
		wait 100
		answer yes
		click Delete…
		wait 300
		absent Letters 2
	EOF
	"$EMU" --userdir="$T/user" --ui-script="$T/ui.txt" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out 'Move "Letters 2" to the Trash'
	cmp -s "$T/user/trash/Letters 2.mac/letters.hfs" "$DISK" || fail "the copy has no disk"
	end
}
run launcher t_launcher

# The "i" in the list of monitors opens on top of it: closing it goes back to the list
t_popup_on_top() {
	begin popup_on_top short no-disk
	mkdir -p "$T/user/macs/Scan.mac"
	echo '{ "model": "II", "video": [ { "monitor": { "multipleScan": true } } ] }' >"$T/user/macs/Scan.mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/popup_on_top.skipped"
		return
	fi
	cat >"$T/ui.txt" <<-EOF
		click Scan
		wait 100
		click Manage…
		wait 100
		click Monitor
		wait 100
		click Every size of this monitor
		wait 100
		absent 512 KB
		key Escape
		wait 100
		click 512 KB
		absent Save
		key Escape
		wait 100
		click Save
		wait 200
		quit
	EOF
	"$EMU" --userdir="$T/user" --ui-script="$T/ui.txt" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	grep -q 512 "$T/user/macs/Scan.mac/machine.json" || fail "the monitors were not back under the list of sizes"
	end
}
run popup_on_top t_popup_on_top

# "Make it mine" and "Keep this Mac" give the new machine its own copy of a shared disk
t_template_mine() {
	begin template_mine short no-disk
	mkdir -p "$T/user/macs"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/template_mine.skipped"
		return
	fi
	cat >"$T/ui.txt" <<-EOF
		click Macintosh 128K
		wait 100
		click Make it mine
		wait 500
		expect My Macintosh 128K
	EOF
	"$EMU" --userdir="$T/user" --ui-script="$T/ui.txt" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	cmp -s "$T/user/macs/My Macintosh 128K.mac/disks/1.1.dsk" "$DIR/extras/disks/1.1.dsk" ||
		fail "Make it mine: the new Mac has no disk"
	printf 'wait 5000\naction keep\nwait 2000\nquit\n' >"$T/ui.txt"
	"$EMU" --silent --userdir="$T/user" --ui-script="$T/ui.txt" "$TEMPLATES/Macintosh 512Ke.mac" \
		</dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out 'It is now one of your Macs, "My Macintosh 512Ke"'
	local disk="$T/user/macs/My Macintosh 512Ke.mac/disks/3.2.dsk"
	[ -f "$disk" ] || fail "Keep this Mac: the new Mac has no disk"
	! cmp -s "$disk" "$TEMPLATES/disks/3.2.dsk" || fail "Keep this Mac: what the Mac wrote is lost"
	expect_same_disk "$TEMPLATES/disks/1.1.dsk"
	expect_same_disk "$TEMPLATES/disks/3.2.dsk"
	end
}
run template_mine t_template_mine

# ── The box of disks ──────────────────────────────────────────────────
# A Plus with one drive, which starts from System 3.2, and the Tool Disk in its box

# box_mac MODEL [JSON]: in $T/Mine.mac
box_mac() {
	mkdir -p "$T/Mine.mac/disks"
	cp "$DIR/extras/disks/3.2.dsk" "$T/Mine.mac/disks/system.dsk"
	cp "$DIR/data/system/tools.hfs" "$T/Mine.mac/disks/tools.dsk"
	chmod u+w "$T/Mine.mac/disks/system.dsk" "$T/Mine.mac/disks/tools.dsk"
	printf '{"model": "%s", "drives": [{"image": "disks/system.dsk"}], "box": [{"image": "disks/tools.dsk"}]%s}\n' \
		"$1" "${2:-}" >"$T/Mine.mac/machine.json"
}
box_emu() {
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --headless --silent --unthrottled --dbg-script="$T/box.dbg" "$@" \
		"$T/Mine.mac" </dev/null >"$T/out.txt" 2>&1)
	RC=$?
	expect_rc 0
}

# One drive: the Mac ejects a disk, the chosen one goes in, and then the Mac gets back the one that it asks for
t_box_asked() {
	begin box_asked short no-disk
	box_mac Plus
	cat >"$T/box.dbg" <<-'EOF'
		wait text "Trash" 60s
		wait for 10s
		guest disk box
		guest disk box disk maxivmac Tools
		guest disk box drive Internal
		wait for 12s
		print $C0DE1
		guest disk box
		guest click 472 45 double
		wait for 12s
		print $C0DE2
		guest disk box
	EOF
	box_emu
	expect_out '^Eject one for maxivmac Tools'
	sed -n '/C0DE1/,/C0DE2/p' "$T/out.txt" >"$T/chosen.txt"
	expect_out '^maxivmac Tools, Internal' "$T/chosen.txt"
	expect_out '^System Tools, in the box' "$T/chosen.txt"
	sed -n '/C0DE2/,$p' "$T/out.txt" >"$T/asked.txt"
	expect_out '^System Tools, Internal' "$T/asked.txt"
	end
}
run box_asked t_box_asked

# The same when the user does the swaps
t_box_not_asked() {
	begin box_not_asked short no-disk
	box_mac Plus ', "insertAskedDisk": false'
	cat >"$T/box.dbg" <<-'EOF'
		wait text "Trash" 60s
		wait for 10s
		guest disk box disk maxivmac Tools
		guest disk box drive Internal
		wait for 12s
		guest click 472 45 double
		wait for 12s
		print $C0DE2
		guest disk box
	EOF
	box_emu
	sed -n '/C0DE2/,$p' "$T/out.txt" >"$T/asked.txt"
	expect_out '^System Tools, in the box' "$T/asked.txt"
	expect_out '^maxivmac Tools, in the box' "$T/asked.txt"
	end
}
run box_not_asked t_box_not_asked

# Without a hard disk, the Mac starts again from the same floppy
t_box_restart() {
	begin box_restart short no-disk
	box_mac Plus
	cat >"$T/box.dbg" <<-'EOF'
		wait text "Trash" 60s
		wait for 10s
		guest key cmd-shift-1
		wait for 5s
		guest disk box
		guest reset
		wait text "Trash" 60s
		print $C0DE3
		guest disk box
	EOF
	box_emu
	expect_out '^System Tools, in the box'
	sed -n '/C0DE3/,$p' "$T/out.txt" >"$T/again.txt"
	expect_out '^System Tools, Internal' "$T/again.txt"
	end
}
run box_restart t_box_restart

# A hard disk is in a drive of its own, and the Mac starts from it if it comes first.  A floppy that
# was ejected isn't in its way.
t_box_hard_disk() {
	begin box_hard_disk short no-disk
	box_mac Plus
	cp "$DISK" "$T/Mine.mac/disks/hard.hfs"
	printf '{"model": "Plus", "drives": [{"image": "disks/hard.hfs"}, {"image": "disks/system.dsk"}]}\n' \
		>"$T/Mine.mac/machine.json"
	cat >"$T/box.dbg" <<-'EOF'
		wait text "Trash" 60s
		wait for 10s
		guest disk list
		guest key cmd-shift-1
		wait for 5s
		guest reset
		wait text "Trash" 60s
		print $C0DE3
		guest disk list
		guest disk box
		x/1bp $910
	EOF
	box_emu
	expect_out '^drive 0: system.dsk'
	expect_out '^drive 1: hard.hfs'
	sed -n '/C0DE3/,$p' "$T/out.txt" >"$T/again.txt"
	expect_out '^drive 1: hard.hfs' "$T/again.txt"
	expect_out '^System Tools, in the box' "$T/again.txt"
	end
}
run box_hard_disk t_box_hard_disk

# A drive can't read all floppies, and a large volume isn't a floppy
t_box_refused() {
	begin box_refused short no-disk
	box_mac 512K
	cp "$DIR/extras/disks/2.0.dsk" "$T/Mine.mac/disks/system.dsk"
	cat >"$T/box.dbg" <<-'EOF'
		guest disk box disk maxivmac Tools
		guest disk box
	EOF
	box_emu
	expect_out '^No drive reads 800K'
	end
}
run box_refused t_box_refused

# Three floppies to start with: a Mac from before the box keeps its three drives
t_box_old_mac() {
	begin box_old_mac short no-disk
	box_mac Plus
	for i in 1 2 3; do dd if=/dev/zero of="$T/Mine.mac/disks/$i.dsk" bs=1024 count=800 2>/dev/null; done
	printf '{"model": "Plus", "drives": [{"image": "disks/1.dsk"}, {"image": "disks/2.dsk"}, {"image": "disks/3.dsk"}]}\n' \
		>"$T/Mine.mac/machine.json"
	echo 'guest disk box' >"$T/box.dbg"
	box_emu
	expect_out '^1, Internal'
	expect_out '^2, External'
	expect_out '^3, Drive 3'
	end
}
run box_old_mac t_box_old_mac

# box_start_again SETUP: what the script does before the reset, and then the disks in $T/again.txt
box_start_again() {
	{
		printf 'wait text "Trash" 60s\nwait for 10s\n'
		printf '%s\n' "$1"
		printf 'guest reset\nwait text "Trash" 60s\nprint $C0DE3\nguest disk list\nguest disk box\n'
	} >"$T/box.dbg"
	box_emu
	sed -n '/C0DE3/,$p' "$T/out.txt" >"$T/again.txt"
}

# It can't start from the floppy that is in the drive, and gets its own back.  The Tool Disk has no System.
t_box_wrong_floppy() {
	begin "$2" short no-disk
	box_mac "$1" ', "insertAskedDisk": false'
	box_start_again 'guest disk box disk maxivmac Tools
guest disk box drive Internal
wait for 4s
guest disk box'
	expect_out '^maxivmac Tools, Internal'
	expect_out '^System Tools, Internal' "$T/again.txt"
	end
}
run box_wrong_floppy-Plus t_box_wrong_floppy Plus
run box_wrong_floppy-SE t_box_wrong_floppy SE

# A disk that was ejected long before the restart isn't part of it
t_box_old_eject() {
	begin box_old_eject short no-disk
	box_mac Plus
	cp "$DISK" "$T/Mine.mac/disks/hard.hfs"
	printf '{"model": "Plus", "drives": [{"image": "disks/system.dsk"}, {"image": "disks/hard.hfs"}]}\n' \
		>"$T/Mine.mac/machine.json"
	box_start_again 'guest key cmd-shift-2
wait for 60s
guest disk list
guest key cmd-shift-1
wait for 3s'
	expect_out '^System Tools, Internal' "$T/again.txt"
	grep -q hard.hfs "$T/again.txt" && fail "a disk ejected long ago came back"
	end
}
run box_old_eject t_box_old_eject

# A 1.4 MB floppy in a Mac that can't read it isn't a hard disk
t_box_large_floppy() {
	begin box_large_floppy short no-disk
	box_mac Plus
	dd if=/dev/zero of="$T/Mine.mac/disks/large.dsk" bs=1024 count=1440 2>/dev/null
	printf '{"model": "Plus", "drives": [{"image": "disks/system.dsk"}, {"image": "disks/large.dsk"}]}\n' \
		>"$T/Mine.mac/machine.json"
	box_start_again 'guest key cmd-shift-1
wait for 3s'
	expect_out '^System Tools, Internal' "$T/again.txt"
	end
}
run box_large_floppy t_box_large_floppy

# A Mac without disks gets one, and then starts from it
t_box_first_floppy() {
	begin box_first_floppy short no-disk
	box_mac Plus
	printf '{"model": "Plus", "box": [{"image": "disks/system.dsk"}]}\n' >"$T/Mine.mac/machine.json"
	cat >"$T/box.dbg" <<-'EOF'
		wait for 20s
		guest disk box disk System Tools
		wait text "Trash" 60s
		wait for 10s
		guest key cmd-shift-1
		wait for 3s
		guest reset
		wait text "Trash" 60s
		print $C0DE3
		guest disk box
	EOF
	box_emu
	sed -n '/C0DE3/,$p' "$T/out.txt" >"$T/again.txt"
	expect_out '^System Tools, Internal' "$T/again.txt"
	end
}
run box_first_floppy t_box_first_floppy

# As many drives as a file can ask for, and more large volumes than drives by default
t_box_many_drives() {
	begin box_many_drives short no-disk
	box_mac Plus
	for i in 1 2 3 4 5 6 7 8; do dd if=/dev/zero of="$T/Mine.mac/disks/$i.hfs" bs=1024 count=2000 2>/dev/null; done
	printf '{"model": "Plus", "driveCount": 32, "drives": [%s{"image": "disks/8.hfs"}]}\n' \
		"$(for i in 1 2 3 4 5 6 7; do printf '{"image": "disks/%s.hfs"}, ' $i; done)" >"$T/Mine.mac/machine.json"
	echo 'guest disk list' >"$T/box.dbg"
	box_emu
	expect_out '^drive 24: 1.hfs'
	expect_out '^drive 31: 8.hfs'
	end
}
run box_many_drives t_box_many_drives

# While a PowerBook sleeps, "Try to eject" wakes it
t_box_asleep() {
	begin box_asleep short no-disk
	box_mac PB100
	cat >"$T/box.dbg" <<-'EOF'
		wait text "Trash" 90s
		wait for 10s
		guest menu "Special" "Sleep"
		wait for 10s
		guest disk box disk maxivmac Tools
		guest disk box drive External
		wait for 15s
		guest disk box
	EOF
	cp "$DIR/extras/disks/6.0.8.hfs" "$T/Mine.mac/disks/hard.hfs"
	printf '{"model": "PB100", "drives": [{"image": "disks/hard.hfs"}, {"image": "disks/system.dsk"}], "box": [{"image": "disks/tools.dsk"}]}\n' \
		>"$T/Mine.mac/machine.json"
	box_emu
	expect_out '^maxivmac Tools, External'
	end
}
run box_asleep t_box_asleep

# The drawer, over the Mac, which follows box.dbg and ui.txt in a hidden window, at 16x
can_show() {
	echo quit >"$T/quit.txt"
	"$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1 && return 0
	echo "SKIP (no display)"
	: >"$WORK/$1.skipped"
	return 1
}
box_shown() {
	(cd "$T/cwd" && "$EMU" --userdir="$T/user" --silent --time-limit=60 --dbg-script="$T/box.dbg" \
		--ui-script="$T/ui.txt" "$T/Mine.mac" </dev/null >"$T/out.txt" 2>&1)
	expect_file "$T/done.png"
	grep -q 'ui-script' "$T/out.txt" && fail "$(grep 'ui-script' "$T/out.txt")"
}

# It opens with Ctrl-D, closes once a disk went in, and comes by itself when one came out
t_box_drawer() {
	begin box_drawer short no-disk
	can_show box_drawer || return
	box_mac Plus ', "speed": "16x"'
	dd if=/dev/zero of="$T/large.dsk" bs=1024 count=1440 2>/dev/null
	printf 'wait text "Trash" 60s\nwait for 10s\nguest screenshot "%s/ready.png"\nwait for 600s\n' "$T" >"$T/box.dbg"
	cat >"$T/ui.txt" <<-EOF
		after $T/ready.png
		wait 300
		absent maxivmac Tools
		action disks
		wait 400
		absent Internal: Try to eject
		click maxivmac Tools
		wait 200
		click maxivmac Tools
		wait 200
		absent Internal: Try to eject
		click maxivmac Tools
		wait 200
		click Internal: Try to eject
		wait 3000
		absent maxivmac Tools
		action disks
		wait 400
		absent Internal: Try to eject
		expect System Tools
		action disks
		wait 400
		absent System Tools
		drop 100 100 $T/large.dsk
		wait 600
		expect large
		shot $T/done.png
		wait 100
		quit
	EOF
	box_shown
	end
}
run box_drawer t_box_drawer

# Nothing to start from: it comes by itself.  Its disk makes the Mac start.
t_box_drawer_empty() {
	begin box_drawer_empty short no-disk
	can_show box_drawer_empty || return
	box_mac Plus
	printf '{"model": "Plus", "speed": "16x", "box": [{"image": "disks/system.dsk"}]}\n' >"$T/Mine.mac/machine.json"
	printf 'wait text "Trash" 300s\nguest screenshot "%s/started.png"\nwait for 600s\n' "$T" >"$T/box.dbg"
	cat >"$T/ui.txt" <<-EOF
		wait 2500
		click System Tools
		after $T/started.png
		wait 1500
		absent System Tools
		shot $T/done.png
		wait 100
		quit
	EOF
	box_shown
	end
}
run box_drawer_empty t_box_drawer_empty

# A disk that isn't for a real drive is enough to start from.  One that was dropped keeps the drawer open.
t_box_drawer_choice() {
	begin box_drawer_choice short no-disk
	can_show box_drawer_choice || return
	box_mac Plus
	cp "$T/Mine.mac/disks/system.dsk" "$T/Mine.mac/disks/odd.dsk"
	dd if=/dev/zero bs=1024 count=50 2>/dev/null >>"$T/Mine.mac/disks/odd.dsk"
	dd if=/dev/zero of="$T/other.dsk" bs=1024 count=800 2>/dev/null
	dd if=/dev/zero of="$T/large.dsk" bs=1024 count=1440 2>/dev/null
	printf '{"model": "Plus", "speed": "16x", "drives": [{"image": "disks/odd.dsk"}]}\n' >"$T/Mine.mac/machine.json"
	printf 'wait text "Trash" 60s\nguest screenshot "%s/ready.png"\nwait for 600s\n' "$T" >"$T/box.dbg"
	cat >"$T/ui.txt" <<-EOF
		after $T/ready.png
		wait 1800
		absent Add a disk…
		action disks
		wait 400
		drop 100 100 $T/other.dsk
		wait 250
		drop 100 100 $T/large.dsk
		wait 1500
		expect large
		shot $T/done.png
		wait 100
		quit
	EOF
	box_shown
	end
}
run box_drawer_choice t_box_drawer_choice

# With a hard disk, the drawer stays closed: a few words say that a floppy came out
t_box_toast() {
	begin box_toast short no-disk
	can_show box_toast || return
	box_mac Plus
	cp "$DISK" "$T/Mine.mac/disks/hard.hfs"
	printf '{"model": "Plus", "speed": "16x", "drives": [{"image": "disks/hard.hfs"}, {"image": "disks/tools.dsk"}]}\n' \
		>"$T/Mine.mac/machine.json"
	cat >"$T/box.dbg" <<-EOF
		wait text "Trash" 60s
		wait for 10s
		guest key cmd-shift-1
		guest screenshot "$T/ejected.png"
		wait for 600s
	EOF
	cat >"$T/ui.txt" <<-EOF
		after $T/ejected.png
		wait 1900
		expect maxivmac Tools came out
		shot $T/done.png
		absent maxivmac Tools
		wait 3500
		absent maxivmac Tools came out
		quit
	EOF
	box_shown
	end
}
run box_toast t_box_toast

# The edit panel: a new Mac with a floppy to create, then a change of model
t_panel() {
	begin panel short no-disk
	mkdir -p "$T/user/macs"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel.skipped"
		return
	fi
	cat >"$T/ui.txt" <<-EOF
		click New Mac…
		wait 100
		click An empty Mac
		wait 100
		click Name
		wait 100
		type Letters
		wait 100
		key Enter
		click Add a floppy…
		wait 100
		click New empty floppy
		wait 100
		expect Floppy.img
		click SCSI 3
		wait 100
		click CD-ROM drive
		wait 100
		key Escape
		wait 100
		click Need to know…
		wait 100
		key Escape
		click Create
		wait 300
		expect Letters
		click Manage…
		wait 100
		click Mac
		wait 100
		click Macintosh 512Ke
		wait 100
		key Escape
		absent SCSI 3
		absent Need to know…
		click Mac
		wait 100
		click Macintosh II
		wait 100
		key Escape
		click Monitor
		wait 100
		click 512 KB
		wait 100
		key Escape
		click Save
		wait 300
		click New Mac…
		wait 100
		click An empty Mac
		wait 100
		click Cancel
		wait 100
	EOF
	"$EMU" --userdir="$T/user" --ui-script="$T/ui.txt" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out '"model": "II"' "$T/user/macs/Letters.mac/machine.json"
	expect_out '"memory": "512K"' "$T/user/macs/Letters.mac/machine.json"
	expect_file "$T/user/macs/Letters.mac/disks/Floppy.img"
	! grep -q scsi "$T/user/macs/Letters.mac/machine.json" || fail "the SCSI devices of the first model are back"
	[ "$(ls "$T/user/macs")" = Letters.mac ] || fail "Cancel left a machine"
	end
}
run panel t_panel

# With the mouse of ImGui: a popup that another one opens doesn't take the same click
t_panel_mouse() {
	begin panel_mouse short no-disk
	mac="$T/user/macs/A.mac"
	mkdir -p "$mac"
	echo '{"model": "Plus"}' >"$mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel_mouse.skipped"
		return
	fi
	cat >"$T/ui.txt" <<-EOF
		pointer
		click Manage…
		wait 200
		click Monitor
		wait 200
		click Another size…
		wait 200
		click Width
		wait 200
		type 800
		click Height
		wait 200
		type 600
		click Use this size
		wait 200
		absent Use this size
		click SCSI 6
		wait 200
		click New empty hard disk…
		wait 200
		click 160 MB
		wait 200
		key Escape
		wait 200
		click Network
		wait 200
		click SLIP
		wait 200
		click Forward a port…
		wait 200
		click Port of this computer
		wait 200
		type 8080
		click leads to port of the Mac
		wait 200
		type 80
		click Forward it
		wait 200
		key Escape
		wait 200
		click Save
		wait 300
	EOF
	"$EMU" --userdir="$T/user" --ui-script="$T/ui.txt" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out '"width": 800, "height": 600' "$mac/machine.json"
	expect_out '"host": 8080' "$mac/machine.json"
	expect_out '"6": { "type": "disk"' "$mac/machine.json"
	size=$(wc -c <"$mac/disks/Hard disk.img" | tr -d ' ')
	[ "$size" = 167772160 ] || fail "the hard disk has $size bytes"
	end
}
run panel_mouse t_panel_mouse

# --discard-disks isn't in the file: saving the speed doesn't change what is kept
t_panel_discard() {
	begin panel_discard short
	mac="$T/user/macs/My Mac.mac"
	mkdir -p "$mac"
	printf '{"model": "Plus", "drives": [{"image": "%s"}]}\n' "$IMAGE" >"$mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel_discard.skipped"
		return
	fi
	printf '%s\n' 'wait 1000' 'action panel' 'wait 300' 'click Speed' 'wait 100' 'click 32×' 'key Escape' \
		'click Save' 'wait 100000' >"$T/ui.txt"
	printf 'wait text "Special" 300s\nwait for 60s\nexit 0\n' >"$T/s.dbg"
	"$EMU" --silent --discard-disks --userdir="$T/user" --ui-script="$T/ui.txt" --dbg-script="$T/s.dbg" \
		--time-limit=60 "$mac" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out '"speed": "32x"' "$mac/machine.json"
	expect_untouched
	end
}
run panel_discard t_panel_discard

# Cancel in the question: this run keeps the changes, so the file must say so
t_panel_cancel() {
	begin panel_cancel short
	mac="$T/user/macs/My Mac.mac"
	mkdir -p "$mac"
	printf '{"model": "Plus", "drives": [{"image": "%s"}]}\n' "$IMAGE" >"$mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel_cancel.skipped"
		return
	fi
	printf '%s\n' 'wait 1000' 'action panel' 'wait 300' 'click disk.hfs' 'wait 100' \
		'click Keep what the Mac writes' 'key Escape' 'answer no' 'click Save' 'wait 1000' 'quit' >"$T/ui.txt"
	"$EMU" --silent --userdir="$T/user" --ui-script="$T/ui.txt" "$mac" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out "question: Discard the changes"
	! grep -q '"keepChanges": false' "$mac/machine.json" || fail "the file says that changes are lost"
	end
}
run panel_cancel t_panel_cancel

# The panel of a Mac that is on: the floppy it creates is inserted at once
t_panel_running() {
	begin panel_running short
	mac="$T/user/macs/My Mac.mac"
	mkdir -p "$mac"
	mv "$T/cwd/disk.hfs" "$mac/system.hfs"
	printf '{"model": "Plus", "drives": [{"image": "system.hfs"}]}\n' >"$mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel_running.skipped"
		return
	fi
	cat >"$T/ui.txt" <<-EOF
		wait 1000
		action panel
		wait 300
		click Add a floppy…
		wait 100
		click New empty floppy
		wait 100
		click Speed
		wait 100
		click 32×
		key Escape
		click Save
		wait 100000
	EOF
	printf 'wait text "Do you want" 300s\nexit 0\n' >"$T/s.dbg"
	"$EMU" --silent --userdir="$T/user" --ui-script="$T/ui.txt" --dbg-script="$T/s.dbg" --time-limit=60 "$mac" \
		</dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out '"speed": "32x"' "$mac/machine.json"
	expect_file "$mac/disks/Floppy.img"
	end
}
run panel_running t_panel_running

# A sleeping PowerBook has a black screen: the disk that the user adds wakes it
t_panel_asleep() {
	begin panel_asleep short
	mac="$T/user/macs/My Mac.mac"
	mkdir -p "$mac"
	mv "$T/cwd/disk.hfs" "$mac/system.hfs"
	printf '{"model": "PB100", "speed": "8x", "drives": [{"image": "system.hfs"}]}\n' >"$mac/machine.json"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel_asleep.skipped"
		return
	fi
	printf '%s\n' "after $T/asleep.png" 'action panel' 'wait 300' 'click Add a floppy…' 'wait 100' 'click New empty floppy' \
		'wait 100' 'click Save' 'wait 100000' >"$T/ui.txt"
	printf '%s\n' 'wait text "Special" 300s' 'wait for 8s' 'guest menu "Special" "Sleep"' 'wait for 5s' 'print pc' \
		'guest screenshot "asleep"' 'wait text "Do you want" 900s' 'exit 0' >"$T/s.dbg"
	"$EMU" --silent --userdir="$T/user" --ui-script="$T/ui.txt" --dbg-script="$T/s.dbg" --time-limit=60 "$mac" \
		</dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	expect_out '^\$009046BE '
	end
}
run panel_asleep t_panel_asleep

# A disk that is there twice, a size of one's own, and "Save and start", twice from the same panel
t_panel_start() {
	begin panel_start short no-disk
	mac="$T/user/macs/A.mac"
	mkdir -p "$mac"
	cp "$DISK" "$mac/system.hfs"
	echo '{"model": "Plus", "drives": [{"image": "system.hfs"}]}' >"$mac/machine.json"
	# A volume of 3, that the panel resets
	{ head -c 8 /dev/zero; printf '\003'; head -c 247 /dev/zero; } >"$mac/pram-Plus.bin"
	echo quit >"$T/quit.txt"
	if ! "$EMU" --userdir="$T/user" --ui-script="$T/quit.txt" >"$T/out.txt" 2>&1; then
		echo "SKIP (no display)"
		: >"$WORK/panel_start.skipped"
		return
	fi
	printf '%s\n' 'wait 1500' 'action panel' 'wait 500' "shot $T/mac.png" 'wait 300' 'quit' >"$T/mac.txt"
	cat >"$T/ui.txt" <<-EOF
		macs $T/mac.txt
		click A
		wait 100
		click Manage…
		wait 100
		click Keep system.hfs
		wait 100
		drop 100 500 $mac/system.hfs
		wait 100
		key Escape
		wait 100
		click SCSI 6
		wait 100
		click New empty hard disk…
		wait 100
		click Disk size
		wait 100
		type 33
		wait 100
		click Add it
		wait 100
		key Escape
		wait 100
		expect SCSI 6
		click Battery
		wait 100
		click Reset to a new Mac's settings
		wait 100
		expect Keep its settings
		key Escape
		wait 100
		click Save and start
		wait 1500
		expect Show the Mac
		absent Save and start
		wait 3500
		click Speed
		wait 100
		click 32×
		key Escape
		wait 100
		click Save and start
		wait 1500
		expect Show the Mac
		wait 3500
		click Close
		wait 200
		expect Duplicate
	EOF
	"$EMU" --silent --userdir="$T/user" --ui-script="$T/ui.txt" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	expect_rc 0
	[ "$(grep -c '"keepChanges": false' "$mac/machine.json")" = 2 ] || fail "the disk isn't there twice, forgetting"
	[ "$(wc -c <"$mac/disks/Hard disk.img")" -eq $((33 * 1024 * 1024)) ] || fail "the disk doesn't have 33 MB"
	expect_file "$T/mac.png"
	[ ! -f "$mac/pram-Plus.bin" ] || [ "$(od -An -tu1 -j 8 -N 1 "$mac/pram-Plus.bin" | tr -d " ")" = 7 ] ||
		fail "the battery was not reset"
	expect_out '"speed": "32x"' "$mac/machine.json"
	cmp -s "$mac/system.hfs" "$DISK" || fail "the disk was changed"
	end
}
run panel_start t_panel_start

# Twice the same disk, when one keeps the changes: the other would see its disk change
t_disk_twice() {
	begin disk_twice short
	printf '{"model": "Plus", "drives": [{"image": "%s"}, {"image": "%s", "keepChanges": false}]}\n' "$IMAGE" "$IMAGE" >"$T/twice.mac"
	"$EMU" --headless --userdir="$T/user" --time-limit=5 "$T/twice.mac" </dev/null >"$T/out.txt" 2>&1
	RC=$?
	[ "$RC" -ne 0 ] || fail "it started"
	expect_out "in this Mac twice"
	expect_untouched
	end
}
run disk_twice t_disk_twice

# ── Report ─────────────────────────────────────────────────────────────

wait
PASS=0
FAIL=0
UNKNOWN=0
set -f
for pattern in $ONLY; do
	case "$FOUND" in
	*" $pattern "*) ;;
	*)
		echo "ERROR: no test is called $pattern"
		UNKNOWN=1
		;;
	esac
done
set +f
[ -n "$NAMES" ] || exit 1
SKIP=0
set --
for name in $NAMES; do
	set -- "$@" "$WORK/$name.log"
	if [ -f "$WORK/$name.ok" ]; then
		PASS=$((PASS + 1))
	elif [ -f "$WORK/$name.skipped" ]; then
		SKIP=$((SKIP + 1))
	else
		FAIL=$((FAIL + 1))
	fi
done

# All the logs, with the time of each test after its PASS or FAIL.  In one command: on
# Windows, starting one for each test takes seconds.
awk '
	FNR == 1 {
		file = FILENAME
		sub(/\.log$/, ".time", file)
		ms = ""
		getline ms <file
		close(file)
		name = $1
		shown = 0
	}
	!shown && ms != "" && /(PASS|FAIL)$/ {
		printf "%s %6.1f s\n", $0, ms / 1000
		shown = 1
		total += ms
		time[name] = ms + 0
		next
	}
	{ print }
	END {
		printf "\nTime of all the tests: %.0f s.  Slowest:", total / 1000
		for (i = 0; i < 10; i++) {
			slowest = ""
			for (name in time)
				if (slowest == "" || time[name] > time[slowest]) slowest = name
			if (slowest == "") break
			printf "%s %s %.1f", i ? "," : "", slowest, time[slowest] / 1000
			delete time[slowest]
		}
		print ""
	}' "$@"

echo ""
echo "Script tests: $PASS passed, $FAIL failed, $SKIP skipped"
[ $FAIL = 0 ] && [ $PASS -gt 0 ] && [ $UNKNOWN = 0 ]
