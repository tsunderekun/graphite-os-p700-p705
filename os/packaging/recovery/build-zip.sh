#!/bin/sh
set -eu

usage() { echo 'usage: build-zip.sh <boot.img> <rootfs.img> <version> [out.zip]' >&2; exit 2; }
[ "$#" -ge 3 ] && [ "$#" -le 4 ] || usage
boot=$1 rootfs=$2 version=$3
out=${4:-graphite-recovery-$version.zip}
case $out in
    /*) ;;
    *) out="$(pwd)/$out" ;;
esac
[ -f "$boot" ] && [ -r "$boot" ] && [ -s "$boot" ] || { echo 'boot image missing/empty' >&2; exit 1; }
[ -f "$rootfs" ] && [ -r "$rootfs" ] && [ -s "$rootfs" ] || { echo 'rootfs image missing/empty' >&2; exit 1; }
for tool in gzip zip unzip sha256sum cmp tr od; do command -v "$tool" >/dev/null 2>&1 || { echo "required tool missing: $tool" >&2; exit 1; }; done
# A failed/partial image build (e.g. out of disk) leaves a tiny file, and an
# installer would happily write it over p20. Refuse anything that cannot hold
# a real rootfs and lacks the ext4 magic at offset 0x438.
root_size=$(wc -c < "$rootfs" | tr -d ' ')
min_rootfs=${GRAPHITE_MIN_ROOTFS:-1073741824}
[ "$root_size" -ge "$min_rootfs" ] || { echo "rootfs image is only $root_size bytes (min $min_rootfs); refusing to pack" >&2; exit 1; }
[ "$(dd if="$rootfs" bs=1 skip=1080 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n')" = 53ef ] || { echo 'rootfs image has no ext4 superblock magic; refusing to pack' >&2; exit 1; }
boot_size=$(wc -c < "$boot" | tr -d ' ')
[ "$boot_size" -le 8388608 ] || { echo 'boot.img exceeds 8388608 bytes' >&2; exit 1; }
[ "$(dd if="$boot" bs=1 count=8 2>/dev/null)" = ANDROID! ] || { echo 'boot.img lacks ANDROID! magic' >&2; exit 1; }

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
binary=$script_dir/update-binary
[ -f "$binary" ] || { echo 'update-binary missing' >&2; exit 1; }
tr -d '\r' < "$binary" | cmp -s - "$binary" || { echo 'update-binary has CRLF line endings' >&2; exit 1; }
out_dir=$(dirname -- "$out")
mkdir -p "$out_dir"
tmp_out=$out.tmp
rm -f "$tmp_out"
stage=$(mktemp -d "$out_dir/.recovery-stage.XXXXXX")
cleanup() { [ -n "${stage:-}" ] && [ -d "$stage" ] && rmdir "$stage" 2>/dev/null || :; }
trap 'rm -f "$stage/boot.img" "$stage/rootfs.img.gz" "$stage/manifest.txt" "$stage/META-INF/com/google/android/update-binary"; rmdir "$stage/META-INF/com/google/android" "$stage/META-INF/com/google" "$stage/META-INF" "$stage" 2>/dev/null || : ' EXIT HUP INT TERM
mkdir -p "$stage/META-INF/com/google/android"
cp "$boot" "$stage/boot.img"
gzip -1 -c "$rootfs" > "$stage/rootfs.img.gz"
cp "$binary" "$stage/META-INF/com/google/android/update-binary"
chmod 0755 "$stage/META-INF/com/google/android/update-binary"
root_size=$(wc -c < "$rootfs" | tr -d ' ')
boot_hash=$(sha256sum "$stage/boot.img" | awk '{print $1}')
root_gz_hash=$(sha256sum "$stage/rootfs.img.gz" | awk '{print $1}')
root_raw_hash=$(sha256sum "$rootfs" | awk '{print $1}')
{
    echo "version=$version"
    echo "boot_size=$boot_size"
    echo "rootfs_size=$root_size"
    echo "sha256 boot.img $boot_hash"
    echo "sha256 rootfs.img.gz $root_gz_hash"
    echo "sha256 rootfs.img $root_raw_hash"
} > "$stage/manifest.txt"
trap 'rm -f "$tmp_out"; rm -f "$stage/boot.img" "$stage/rootfs.img.gz" "$stage/manifest.txt" "$stage/META-INF/com/google/android/update-binary"; rmdir "$stage/META-INF/com/google/android" "$stage/META-INF/com/google" "$stage/META-INF" "$stage" 2>/dev/null || :' EXIT HUP INT TERM
(cd "$stage" && zip -X -0 -q -r "$(CDPATH= cd -- "$out_dir" && pwd)/$(basename -- "$tmp_out")" META-INF boot.img rootfs.img.gz manifest.txt)
unzip -t "$tmp_out" >/dev/null
sha256sum "$tmp_out" | awk -v n="$(basename -- "$out")" '{print $1 "  " n}' > "$out.sha256.tmp"
mv "$tmp_out" "$out"
mv "$out.sha256.tmp" "$out.sha256"
echo "Created $out"
