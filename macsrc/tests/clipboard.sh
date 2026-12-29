#!/bin/bash
# Clipboard test for the maxivmac INIT, on System 6.0.8: Plus and Mac II.
#
# Usage: macsrc/tests/clipboard.sh [directory of the INIT, default macsrc/init]
# KEEP=1 keeps the work directory.  Takes about a minute.
#
# Needs hfsutils, and bld/macos/maxivmac and bld/macos/ad2bin.

set -euo pipefail

TESTS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$TESTS/../.." && pwd)"
INIT_DIR="$(cd "${1:-$TESTS/../init}" && pwd)"
INIT="maxivmac INIT"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-clipboard.XXXXXX")"
if [ "${KEEP:-0}" = 1 ]; then echo "Work directory: $WORK"; else trap 'rm -rf "$WORK"' EXIT; fi

# hfsutils keeps its state in $HOME: only its own processes get another one
hfs() { HOME="$WORK" "$@"; }

# A test disk with the INIT.
cp "$INIT_DIR/$INIT" "$INIT_DIR/._$INIT" "$WORK/"
cp "$TESTS/608.hfs" "$WORK/608.hfs"
(
	cd "$WORK"
	"$ROOT/bld/macos/ad2bin" "$INIT" >/dev/null
	hfs hmount 608.hfs >/dev/null
	hfs hcopy -m "$INIT.bin" ":System Folder:$INIT"
	hfs humount
)

# start NAME MODEL SCRIPT SED: run a script in the background, in $WORK/NAME
start() {
	mkdir "$WORK/$1"
	cp "$WORK/608.hfs" "$TESTS/clip-a.png" "$TESTS/clip-b.png" "$WORK/$1/"
	sed "$4" "$TESTS/$3.dbg" >"$WORK/$1/run.dbg"
	(cd "$WORK/$1" && "$ROOT/bld/macos/maxivmac" --userdir=user --headless --silent --diag=CLIP \
		--datadir="$ROOT/data" --model="$2" --dbg-script=run.dbg 608.hfs \
		</dev/null >out.txt 2>&1) &
}
start plus-apps MacPlus clip-apps 's/%%SWITCH%%/488/'
start ii-apps MacII clip-apps 's/%%SWITCH%%/616/'
start plus-images MacPlus clip-images 's/%%NEXT%%/430 267/'
start ii-images MacII clip-images 's/%%NEXT%%/492 302/'
wait

FAILED=0
# check NAME EXPECTED: the clipboard contents shown by the script, in order
check() {
	got="$(sed -nE 's/^  text, [0-9]+ characters: //p; s/^  image, .*/image/p' "$WORK/$1/out.txt" |
		tr '\n' ' ')"
	if [ "$got" = "$2 " ]; then echo "PASS  $1"; else
		echo "FAIL  $1"
		echo "      expected: $2"
		echo "      got:      $got"
		FAILED=1
	fi
}
for m in plus ii; do
	check $m-apps '"hello" "HOST" "HOST" "HOSTx"'
	check $m-images 'image "CAPTION" image "between" "CAPTION" image image'
	if cmp -s "$WORK/$m-images/back-a.png" "$WORK/$m-images/back-b.png"; then
		echo "FAIL  $m-images: the second image was missed"
		FAILED=1
	fi
done
exit $FAILED
