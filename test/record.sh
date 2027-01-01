#!/bin/sh
# Record golden files for all listed models.
# Re-run this whenever you intentionally change emulator behaviour.
#
# Usage:  ./test/record.sh                    # record all listed models
#         ./test/record.sh MacPlus             # record only MacPlus
#         ./test/record.sh MacPlus MacII  # record specific models

set -e

DIR="$(cd "$(dirname "$0")/.." && pwd)"
EMU="${EMU:-$DIR/bld/macos/maxivmac}"
ROMS="$DIR/data/roms"
DISK_SRC="$DIR/extras/disks/6.0.8.hfs"
TESTDIR="$DIR/test"
DISK_TMP="$TESTDIR/.608_record.hfs"
# maxivmac's data folder, instead of the user's own: disk changes go there during a run
WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-record.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# ── Models to record ──────────────────────────────────
# Add new models here as they become bootable.
ALL_MODELS="MacPlus MacSE MacII MacIIFDHD MacIIx MacIIcx MacSE30 Classic Mac512Ke"
# PB100 Mac128K

if [ $# -gt 0 ]; then
    MODELS="$*"
else
    MODELS="$ALL_MODELS"
fi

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

# The ROM of a model, whose name is that of the model, except for those that share one
rom_of() {
    case "$1" in
        MacIIx | MacIIcx | MacSE30) echo "$ROMS/MacIIFDHD.ROM" ;;
        *) echo "$ROMS/$1.ROM" ;;
    esac
}

# ── Record ─────────────────────────────────────────────
for MODEL in $MODELS; do
    ROM_PATH="$(rom_of "$MODEL")"
    if [ ! -f "$ROM_PATH" ]; then
        echo "ERROR: ROM not found: $ROM_PATH"
        exit 1
    fi

    GOLDEN="$TESTDIR/$MODEL.golden"

    # Fresh disk copy (emulator writes to disk)
    cp "$DISK_SRC" "$DISK_TMP"

    printf "Recording %-14s → %s ... " "$MODEL" "$GOLDEN"
    "$EMU" --userdir="$WORK" --headless --silent --model="$MODEL" --rom="$ROM_PATH" \
           --record="$GOLDEN" "$DISK_TMP" 2>&1 \
    | grep -E "^StateRecorder: recorded" || true
done

# ── Cleanup ────────────────────────────────────────────
rm -f "$DISK_TMP"

echo ""
echo "Done. Verify with: ./test/verify.sh"
