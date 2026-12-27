#!/bin/sh
# Non-regression test runner.
# Verifies every model that has a .golden file in test/, all at once.
# Golden files are named <MODEL>.golden where MODEL = ROM base name.
# A difference in CPU state or in device I/O is a failure.
#
# Usage:  ./test/verify.sh [MODEL...]
# Exit:   0 if all models pass, 1 if any fails or if nothing was verified.
#
# Override the emulator binary:  EMU=./bld/macos/maxivmac ./test/verify.sh

DIR="$(cd "$(dirname "$0")/.." && pwd)"
EMU="${EMU:-$DIR/bld/macos/maxivmac}"
ROMS="$DIR/data/roms"
DISK_SRC="$DIR/extras/disks/6.0.8.hfs"
TESTDIR="$DIR/test"

# ── Sanity checks ──────────────────────────────────────
if [ ! -x "$EMU" ]; then
    echo "ERROR: emulator not found at $EMU"
    echo "       Run: cmake --build --preset macos"
    exit 1
fi
if [ ! -f "$DISK_SRC" ]; then
    echo "ERROR: reference disk not found at $DISK_SRC"
    exit 1
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-verify.XXXXXX")" || exit 1
trap 'rm -rf "$WORK"' EXIT
trap 'exit 1' INT TERM
# Not the user's own data folder: disk changes go there during a run
export HOME="$WORK" XDG_DATA_HOME="$WORK" APPDATA="$WORK"

if [ $# -gt 0 ]; then
    MODELS="$*"
else
    MODELS=""
    for golden in "$TESTDIR"/*.golden; do
        [ -f "$golden" ] && MODELS="$MODELS $(basename "$golden" .golden)"
    done
fi

# ── Run tests ──────────────────────────────────────────
# Each model gets its own disk copy, because the emulator writes to it.
verify_model() {
    cp "$DISK_SRC" "$WORK/$1.hfs" || return 1
    "$EMU" --model="$1" --rom="$ROMS/$1.ROM" --headless --silent \
           --verify="$TESTDIR/$1.golden" "$WORK/$1.hfs" \
           >"$WORK/$1.log" 2>&1 &&
        grep -q "^PASS" "$WORK/$1.log" && : >"$WORK/$1.ok"
}

for MODEL in $MODELS; do
    [ -f "$ROMS/$MODEL.ROM" ] && verify_model "$MODEL" &
done
wait

# ── Summary ────────────────────────────────────────────
PASS=0
FAIL=0
SKIP=0
for MODEL in $MODELS; do
    if [ ! -f "$ROMS/$MODEL.ROM" ]; then
        printf "%-14s SKIP  (%s.ROM not found)\n" "$MODEL" "$MODEL"
        SKIP=$((SKIP + 1))
    elif [ -f "$WORK/$MODEL.ok" ]; then
        printf "%-14s PASS\n" "$MODEL"
        PASS=$((PASS + 1))
    else
        printf "%-14s FAIL\n" "$MODEL"
        cat "$WORK/$MODEL.log"
        FAIL=$((FAIL + 1))
    fi
done

echo ""
echo "────────────────────────"
echo "PASS: $PASS  FAIL: $FAIL  SKIP: $SKIP"

if [ "$FAIL" -gt 0 ] || [ "$PASS" -eq 0 ]; then
    exit 1
fi
echo "ALL PASS"
