#!/bin/sh
# Build an unmounted ext4 image from a sanitized staging tree.
set -eu
usage() { echo "Usage: $0 STAGING_DIR OUTPUT.img [--size SIZE]"; }
[ "$#" -ge 2 ] || { usage >&2; exit 2; }
src=$1; output=$2; shift 2
size=2973761536
while [ "$#" -gt 0 ]; do
    case "$1" in
        --size) [ "$#" -ge 2 ] || { usage >&2; exit 2; }; size=$2; shift 2;;
        *) echo "Unknown argument: $1" >&2; usage >&2; exit 2;;
    esac
done
[ -d "$src" ] || { echo "Not a staging directory: $src" >&2; exit 2; }
command -v mke2fs >/dev/null 2>&1 || { echo 'mke2fs not found' >&2; exit 1; }
command -v e2fsck >/dev/null 2>&1 || { echo 'e2fsck not found' >&2; exit 1; }
command -v tune2fs >/dev/null 2>&1 || { echo 'tune2fs not found' >&2; exit 1; }
case "$size" in *[!0-9]*|'') echo '--size must be bytes (integer), e.g. 16777216 for 16 MiB' >&2; exit 2;; esac
if [ "$(id -u)" -eq 0 ]; then
    echo 'WARNING: running as root. Image creation itself does not mount or modify the source tree.' >&2
fi
mkdir -p "$(dirname "$output")"
truncate -s "$size" "$output"
# The boot image (p9) passes pmos_root_uuid=<uuid> in the kernel cmdline and the
# staged /etc/fstab mounts root by this UUID, so the image must keep it.
uuid=${ROOTFS_UUID:-9f96293a-b54f-4141-ad43-02fb21d505a2}
# Kernel 3.4 ext4 on P705 cannot mount metadata_csum/orphan_file images
# (observed: "mount ... failed: Invalid argument" and an initramfs debug shell).
mke2fs -t ext4 -d "$src" -L pmOS_root -F -U "$uuid" \
    -O ^metadata_csum,^metadata_csum_seed,^orphan_file "$output"
# A full disk or an interrupted mke2fs must not leave a short image behind.
got_size=$(stat -c %s "$output" 2>/dev/null || echo 0)
if [ "$got_size" != "$size" ]; then
    echo "ERROR: image is $got_size bytes, expected $size" >&2
    rm -f "$output"
    exit 1
fi
features=$(tune2fs -l "$output" 2>/dev/null | sed -n 's/^Filesystem features:[[:space:]]*//p')
case "$features" in
    *metadata_csum*|*orphan_file*)
        echo "ERROR: unsupported ext4 features for kernel 3.4: $features" >&2
        rm -f "$output"
        exit 1 ;;
esac
got_uuid=$(tune2fs -l "$output" 2>/dev/null | sed -n 's/^Filesystem UUID:[[:space:]]*//p')
if [ "$got_uuid" != "$uuid" ]; then
    echo "ERROR: rootfs UUID is '$got_uuid', expected '$uuid'" >&2
    rm -f "$output"
    exit 1
fi
e2fsck -fn "$output"
echo 'Image summary:'
stat -c 'image bytes: %s' "$output"
tune2fs -l "$output" 2>/dev/null | grep -E '^(Filesystem volume name|Filesystem UUID|Inode count|Free inodes|Block count|Free blocks|Block size):' || true
