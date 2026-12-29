#!/bin/bash
# Test of `guest screen`, `guest menu` and `guest click` by name: Plus and
# Mac II, with the System 6 Finder, MultiFinder and System 7.  Opens TeachText
# from its icon, types, chooses Quit and answers the alert.
#
# Usage: macsrc/tests/screen.sh [directory of the INIT, default macsrc/init]
# ONLY=text runs the Macs whose name contains it.
# KEEP=1 keeps the work directory.  Takes about a minute.
#
# Needs hfsutils, and bld/macos/maxivmac and bld/macos/ad2bin.

set -euo pipefail

TESTS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$TESTS/../.." && pwd)"
INIT_DIR="$(cd "${1:-$TESTS/../init}" && pwd)"
INIT="maxivmac INIT"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-screen.XXXXXX")"
if [ "${KEEP:-0}" = 1 ]; then echo "Work directory: $WORK"; else trap 'rm -rf "$WORK"' EXIT; fi

# hfsutils keeps its state in $HOME: only its own processes get another one
hfs() { HOME="$WORK" "$@"; }

# Test disks with the INIT.
cp "$INIT_DIR/$INIT" "$INIT_DIR/._$INIT" "$TESTS/608.hfs" "$TESTS/701.hfs" "$WORK/"
(
	cd "$WORK"
	"$ROOT/bld/macos/ad2bin" "$INIT" >/dev/null
	for disk in 608 701; do
		hfs hmount $disk.hfs >/dev/null
		hfs hcopy -m "$INIT.bin" ":System Folder:$INIT"
		hfs humount
	done
)

# start NAME MODEL SYSTEM BUTTON [mf]: run the script in the background
NAMES=()
start() {
	[[ $1 = *"${ONLY:-}"* ]] || return 0
	local dir="$WORK/$1" mf=""
	NAMES+=("$1")
	mkdir "$dir"
	cp "$WORK/$3.hfs" "$dir/disk.hfs"
	if [ "${5:-}" = mf ]; then
		mf='guest launch "Macintosh:System Folder:MultiFinder"\
wait text "Special"\
wait for 64s'
	fi
	sed "s/%%NO%%/$4/; s/%%MULTIFINDER%%/$mf/" "$TESTS/screen.dbg" >"$dir/run.dbg"
	(cd "$dir" && "$ROOT/bld/macos/maxivmac" --userdir=user --headless --silent --datadir="$ROOT/data" \
		--model="$2" --dbg-script=run.dbg disk.hfs </dev/null >out.txt 2>&1) &
}
for m in MacPlus MacII; do
	start $m-finder $m 608 No
	start $m-multifinder $m 608 No mf
	start $m-system7 $m 701 "Don"
done
wait

# part FILE FROM TO: the output between two commands
part() { awk -v from="$2" -v to="$3" 'index($0, to) == 1 {exit} on; index($0, from) == 1 {on = 1}' "$1"; }

FAILED=0
for n in "${NAMES[@]}"; do
	out="$WORK/$n/out.txt"
	why=""
	part "$out" "type " "menu " | grep -q 'Application: "TeachText"' || why="$why, TeachText isn't in front"
	part "$out" "type " "menu " | grep -q '"hello world"' || why="$why, typed text not listed"
	part "$out" "type " "menu " | grep -q '"Quit" cmd-Q' || why="$why, File menu not listed"
	part "$out" "menu " "click button" | grep -q 'button .*"Cancel"' || why="$why, no alert"
	part "$out" "click button" "Exiting" | grep -q 'Application: "Finder"' || why="$why, didn't quit"
	if grep -qE '^(FAIL|TIMEOUT)' "$out"; then why="$why, $(grep -aE '^(FAIL|TIMEOUT)' "$out" | tail -1)"; fi
	if [ -z "$why" ]; then
		echo "PASS  $n"
	else
		echo "FAIL  $n: ${why#, }"
		FAILED=1
	fi
done
exit $FAILED
