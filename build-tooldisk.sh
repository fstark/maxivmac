#!/bin/bash
# Build the Tool Disk — assembles data/system/tools.hfs from
# the INIT and pre-built utilities.
#
# Prerequisites:
#   - hfsutils installed (brew install hfsutils)
#   - build-init.sh has been run (INIT at macsrc/init/maxivmac INIT)
#
# Output:
#   data/system/tools.hfs

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TOOLDISK_DIR="$SCRIPT_DIR/macsrc/tooldisk"
INIT_DIR="$SCRIPT_DIR/macsrc/init"
OUTPUT_DIR="$SCRIPT_DIR/data/system"
OUTPUT="$OUTPUT_DIR/tools.hfs"

# Get version from git (same logic as build-init.sh)
VERSION=$(git describe --tags --match "v*" --always 2>/dev/null || echo "dev-unknown")
if [[ ! "$VERSION" =~ ^v ]]; then
    VERSION="dev-$VERSION"
fi

# Verify prerequisites
if ! command -v hformat &>/dev/null; then
    echo "Error: hfsutils not installed. Run: brew install hfsutils" >&2
    exit 1
fi

if [[ ! -f "$INIT_DIR/maxivmac INIT" ]]; then
    echo "Error: INIT not found at $INIT_DIR/maxivmac INIT" >&2
    echo "       Run build-init.sh first." >&2
    exit 1
fi

if [[ ! -f "$TOOLDISK_DIR/ImportFl" ]]; then
    echo "Error: ImportFl not found at $TOOLDISK_DIR/ImportFl" >&2
    exit 1
fi

if [[ ! -f "$TOOLDISK_DIR/ExportFl" ]]; then
    echo "Error: ExportFl not found at $TOOLDISK_DIR/ExportFl" >&2
    exit 1
fi

if [[ ! -f "$TOOLDISK_DIR/TeachText" ]]; then
    echo "Error: TeachText not found at $TOOLDISK_DIR/TeachText" >&2
    exit 1
fi

TMPREADME=$(mktemp)
TMPBOOT=$(mktemp -d)
trap 'rm -rf "$TMPBOOT"; rm -f "$TMPREADME" "$INIT_DIR/maxivmac INIT.bin" "$TOOLDISK_DIR/ImportFl.bin" "$TOOLDISK_DIR/ExportFl.bin" "$TOOLDISK_DIR/TeachText.bin"' EXIT

# Work on a temporary file: the emulator never lets the Mac write to $OUTPUT
DISK="$TMPBOOT/tools.hfs"

# Create 800K blank image and format as HFS.  The version is in the README: with it, the
# name could be longer than the 27 characters that HFS allows.
dd if=/dev/zero of="$DISK" bs=1024 count=800 2>/dev/null
hformat -l "maxivmac Tools" "$DISK"

# Convert README: LF -> CR, substitute version
sed "s/%%VERSION%%/$VERSION/" "$TOOLDISK_DIR/README" | tr '\n' '\r' > "$TMPREADME"

# Convert AppleDouble files to MacBinary for hcopy -m
AD2BIN="${SCRIPT_DIR}/bld/macos/ad2bin"
if [[ ! -x "$AD2BIN" ]]; then
    echo "Error: ad2bin not found at $AD2BIN. Build it first." >&2
    exit 1
fi

echo "Converting to MacBinary..."
"$AD2BIN" "$INIT_DIR/maxivmac INIT"
"$AD2BIN" "$TOOLDISK_DIR/ImportFl"
"$AD2BIN" "$TOOLDISK_DIR/ExportFl"
"$AD2BIN" "$TOOLDISK_DIR/TeachText"

# Mount and copy artifacts
hmount "$DISK"
hcopy -r "$TMPREADME" ":README"
hattrib -t TEXT -c ttxt ":README"
hcopy -m "$INIT_DIR/maxivmac INIT.bin" ":maxivmac INIT"
hcopy -m "$TOOLDISK_DIR/ImportFl.bin" ":ImportFl"
hcopy -m "$TOOLDISK_DIR/ExportFl.bin" ":ExportFl"
hcopy -m "$TOOLDISK_DIR/TeachText.bin" ":TeachText"
humount

# Boot emulator to let Finder create the Desktop file, from a copy of the
# System 6.0.8 test disk with the INIT, which the script needs to shut down
MAXIVMAC="${SCRIPT_DIR}/bld/macos/maxivmac"
DBG_SCRIPT="$TOOLDISK_DIR/build-tooldisk.dbg"

if [[ -x "$MAXIVMAC" ]]; then
    cp "$SCRIPT_DIR/macsrc/tests/608.hfs" "$TMPBOOT/boot.hfs"
    hmount "$TMPBOOT/boot.hfs"
    hcopy -m "$INIT_DIR/maxivmac INIT.bin" ":System Folder:maxivmac INIT"
    humount
    echo "Booting emulator to create Desktop file..."
    "$MAXIVMAC" --userdir="$TMPBOOT/user" --headless --silent --model=MacII --dbg-script="$DBG_SCRIPT" \
        "$TMPBOOT/boot.hfs" "$DISK"
else
    echo "Warning: maxivmac not found at $MAXIVMAC — skipping Desktop file creation."
    echo "         The Finder will show a warning on first mount."
fi

# Copy it into place.  A new file: an emulator may have the old one open.
mkdir -p "$OUTPUT_DIR"
rm -f "$OUTPUT"
cp "$DISK" "$OUTPUT"

# Make read-only
chmod 444 "$OUTPUT"

echo "Tool Disk built: $OUTPUT"
echo "  Volume: maxivmac Tools, version $VERSION"
echo "  Contents: README, maxivmac INIT, ImportFl, ExportFl, TeachText"
