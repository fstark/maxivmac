#!/bin/bash
# Test of `guest launch` and `guest exittoshell`: Plus and Mac II, with the
# System 6 Finder, MultiFinder and System 7, from a disk and a shared drive.
#
# Usage: macsrc/tests/launch.sh [directory of the INIT, default macsrc/init]
# KEEP=1 keeps the work directory.  Takes about a minute.
#
# Needs hfsutils, python3, and bld/macos/maxivmac and bld/macos/ad2bin.

set -euo pipefail

TESTS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$TESTS/../.." && pwd)"
INIT_DIR="$(cd "${1:-$TESTS/../init}" && pwd)"
INIT="maxivmac INIT"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-launch.XXXXXX")"
if [ "${KEEP:-0}" = 1 ]; then echo "Work directory: $WORK"; else trap 'rm -rf "$WORK"' EXIT; fi

# hfsutils keeps its state in $HOME: only its own processes get another one
hfs() { HOME="$WORK" "$@"; }

# Test disks with the INIT.
cp "$INIT_DIR/$INIT" "$INIT_DIR/._$INIT" "$WORK/"
cp "$TESTS/608.hfs" "$TESTS/701.hfs" "$WORK/"
(
	cd "$WORK"
	"$ROOT/bld/macos/ad2bin" "$INIT" >/dev/null
	for disk in 608 701; do
		hfs hmount $disk.hfs >/dev/null
		hfs hcopy -m "$INIT.bin" ":System Folder:$INIT"
		hfs hcopy -m ":TeachText" $disk.bin
		hfs humount
	done
)

# app SYSTEM DIRECTORY: put that system's TeachText on a host folder
app() {
	python3 - "$WORK/$1.bin" "$2" <<'EOF'
import struct, sys
b = open(sys.argv[1], "rb").read()
data, rsrc = struct.unpack(">II", b[83:91])
start = 128 + (data + 127) // 128 * 128
info = b[65:73] + bytes([b[73], 0]) + bytes(22)
head = struct.pack(">II16xH", 0x51607, 0x20000, 2)
head += struct.pack(">6I", 9, 50, 32, 2, 82, rsrc)
open(sys.argv[2] + "/TeachText", "wb").write(b[128:128 + data])
open(sys.argv[2] + "/._TeachText", "wb").write(head + info + b[start:start + rsrc])
EOF
}

# start NAME MODEL SYSTEM APP [mf]: run the script in the background
NAMES=()
start() {
	local dir="$WORK/$1" mf="" shared=()
	NAMES+=("$1")
	mkdir "$dir"
	if [[ $4 = shared:* ]]; then
		mkdir "$dir/shared"
		app "$3" "$dir/shared"
		shared=(--shared=shared)
	fi
	cp "$WORK/$3.hfs" "$dir/disk.hfs"
	if [ "${5:-}" = mf ]; then
		mf='guest launch "Macintosh:System Folder:MultiFinder"\
wait text "Special"\
wait for 64s'
	fi
	sed "s/%%APP%%/$4/; s/%%MULTIFINDER%%/$mf/" "$TESTS/launch.dbg" >"$dir/run.dbg"
	(cd "$dir" && "$ROOT/bld/macos/maxivmac" --userdir=user --headless --silent --datadir="$ROOT/data" \
		--model="$2" ${shared[@]+"${shared[@]}"} --dbg-script=run.dbg disk.hfs </dev/null >out.txt 2>&1) &
}
for m in MacPlus MacII; do
	start $m-finder $m 608 "Macintosh:TeachText"
	start $m-multifinder $m 608 "Macintosh:TeachText" mf
	start $m-system7 $m 701 "Macintosh:TeachText"
	start $m-finder-shared $m 608 "shared:TeachText"
	start $m-system7-shared $m 701 "shared:TeachText"
done
wait

FAILED=0
for n in "${NAMES[@]}"; do
	out="$WORK/$n/out.txt"
	if grep -q 'text, 5 characters: "hello"' "$out" &&
		grep -qF 'cannot launch "Macintosh:Not there": error -43' "$out"; then
		echo "PASS  $n"
	else
		echo "FAIL  $n: $(grep -aE '^(FAIL|TIMEOUT|GUEST)' "$out" | tail -1)"
		FAILED=1
	fi
done
exit $FAILED
