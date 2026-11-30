#!/bin/sh
# Cross-build graphite-shell for ARMv7 from a Linux host. Never contacts device.
set -eu

CROSS_PREFIX=${CROSS_PREFIX:-arm-linux-musleabihf-}
SYSROOT=${SYSROOT:-/opt/alpine-armv7}
OUT=${OUT:-build-arm}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

die() { echo "error: $*" >&2; exit 1; }
command -v "${CROSS_PREFIX}g++" >/dev/null 2>&1 || die "${CROSS_PREFIX}g++ not found in PATH"
command -v file >/dev/null 2>&1 || die "file is required"
command -v readelf >/dev/null 2>&1 || die "readelf is required"
[ -d "$SYSROOT/usr/include" ] || die "missing sysroot headers: $SYSROOT/usr/include"
[ -f "$SYSROOT/usr/lib/crt1.o" ] || die "missing sysroot crt1.o"
[ -e "$SYSROOT/lib/ld-musl-armhf.so.1" ] || die "missing ARM musl loader"
for lib in X11 Xtst Xext freetype xml2 zip; do
    [ -e "$SYSROOT/usr/lib/lib$lib.so" ] || die "missing $SYSROOT/usr/lib/lib$lib.so"
done

cd "$HERE/.."
case "$OUT" in /*) out=$OUT ;; *) out="$PWD/$OUT" ;; esac
mkdir -p "$out"
rm -f "$out"/*.o "$out/graphite-shell"

echo "Compiler: $("${CROSS_PREFIX}g++" --version | head -n 1)"
echo "Sysroot: $SYSROOT"
start=$(date +%s)
"${CROSS_PREFIX}g++" --sysroot="$SYSROOT" -O2 -std=c++17 -Wall -Wextra \
    -Iinclude -Iscreens \
    -I"$SYSROOT/usr/include/freetype2" \
    -I"$SYSROOT/usr/include/libpng16" \
    -I"$SYSROOT/usr/include/libxml2" \
    src/*.cpp screens/*.cpp -L"$SYSROOT/usr/lib" \
    -lX11 -lXtst -lXext -lfreetype -lxml2 -lzip -o "$out/graphite-shell"
elapsed=$(($(date +%s) - start))
echo "Wall time: ${elapsed}s"
file "$out/graphite-shell"
stat -c 'Size: %s bytes' "$out/graphite-shell"
readelf -d "$out/graphite-shell" | grep NEEDED
sha256sum "$out/graphite-shell"
