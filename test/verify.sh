#!/bin/sh
# Non-regression test runner.
# Verifies every model that has a .golden file in test/, all at once.
# Golden files are named <MODEL>.golden.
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

# It is also maxivmac's data folder, instead of the user's own: disk changes go there
WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-verify.XXXXXX")" || exit 1
trap 'rm -rf "$WORK"' EXIT
trap 'exit 1' INT TERM

if [ $# -gt 0 ]; then
    MODELS="$*"
else
    MODELS=""
    for golden in "$TESTDIR"/*.golden; do
        [ -f "$golden" ] && MODELS="$MODELS $(basename "$golden" .golden)"
    done
fi

# The ROM of a model, whose name is that of the model, except for those that share one
rom_of() {
    case "$1" in
        MacIIx | MacIIcx | MacSE30) echo "$ROMS/MacIIFDHD.ROM" ;;
        *) echo "$ROMS/$1.ROM" ;;
    esac
}

# ── Run tests ──────────────────────────────────────────
# Each model gets its own disk copy, because the emulator writes to it.
verify_model() {
    cp "$DISK_SRC" "$WORK/$1.hfs" || return 1
    "$EMU" --userdir="$WORK/$1" --model="$1" --rom="$(rom_of "$1")" --headless --silent \
           --verify="$TESTDIR/$1.golden" "$WORK/$1.hfs" \
           >"$WORK/$1.log" 2>&1 &&
        grep -q "^PASS" "$WORK/$1.log" && : >"$WORK/$1.ok"
}

for MODEL in $MODELS; do
    [ -f "$(rom_of "$MODEL")" ] && verify_model "$MODEL" &
done
wait

# ── Summary ────────────────────────────────────────────
PASS=0
FAIL=0
SKIP=0
for MODEL in $MODELS; do
    if [ ! -f "$(rom_of "$MODEL")" ]; then
        printf "%-14s SKIP  (%s not found)\n" "$MODEL" "$(rom_of "$MODEL")"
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
