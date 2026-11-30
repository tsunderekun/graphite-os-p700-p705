#!/bin/sh
# Build graphite-shell for ARMv7 in an Alpine armv7 chroot from WSL/Linux.
# This script is host-only: it does not connect to or require a device.
set -eu

ALPINE_ARM_ROOT=${ALPINE_ARM_ROOT:-/opt/alpine-armv7}
SOURCE_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CHROOT_SOURCE=/work/os

die() {
    echo "error: $*" >&2
    exit 1
}

command -v qemu-arm >/dev/null 2>&1 || die "qemu-arm is required on the host"
command -v chroot >/dev/null 2>&1 || die "chroot is required on the host"
command -v rsync >/dev/null 2>&1 || die "rsync is required on the host"
[ -x "$ALPINE_ARM_ROOT/bin/sh" ] || die "no Alpine rootfs at $ALPINE_ARM_ROOT"
[ -x "$ALPINE_ARM_ROOT/usr/bin/g++" ] || die "build dependencies are missing in the chroot"

echo "Copying $SOURCE_DIR to $ALPINE_ARM_ROOT$CHROOT_SOURCE"
mkdir -p "$ALPINE_ARM_ROOT$CHROOT_SOURCE"
rsync -a --delete --exclude=/build/ --exclude=/.git/ \
    "$SOURCE_DIR/" "$ALPINE_ARM_ROOT$CHROOT_SOURCE/"

echo "Building ARMv7 graphite-shell (OPT=-O2)"
start=$(date +%s)
chroot "$ALPINE_ARM_ROOT" /bin/sh -c \
    "cd '$CHROOT_SOURCE' && rm -rf build && env OPT=-O2 sh build.sh"
elapsed=$(($(date +%s) - start))

binary="$ALPINE_ARM_ROOT$CHROOT_SOURCE/build/graphite-shell"
[ -f "$binary" ] || die "build completed without producing graphite-shell"
echo "Wall time: ${elapsed}s"
file "$binary"
stat -c 'Size: %s bytes' "$binary"
sha256sum "$binary"
