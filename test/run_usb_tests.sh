#!/bin/sh
# Disk images on a USB stick: the unit tests named "USB stick", on real FAT and
# exFAT disks that are taken out and put back.  Linux only, needs sudo.
#
# Usage:  test/run_usb_tests.sh path/to/tests

TESTS="${1:?usage: $0 path/to/tests}"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/maxivmac-usb.XXXXXX")" || exit 1
STICK="$WORK/stick"
mkdir "$STICK"
trap 'sudo umount "$STICK" 2>/dev/null; rm -f "$WORK"/*.img; rmdir "$STICK" "$WORK"' EXIT

STATUS=0
for FS in vfat exfat; do
    IMAGE="$WORK/$FS.img"
    MOUNT="sudo mount -t $FS -o loop,uid=$(id -u),gid=$(id -g) $IMAGE $STICK"
    truncate -s 64M "$IMAGE" && "mkfs.$FS" "$IMAGE" >/dev/null && $MOUNT || exit 1
    echo "== $FS"
    TMPDIR="$STICK" MAXIVMAC_TEST_REMOUNT="sudo umount $STICK && $MOUNT" \
        "$TESTS" --test-case="*USB stick*" || STATUS=1
    sudo umount "$STICK" || exit 1
done
exit $STATUS
