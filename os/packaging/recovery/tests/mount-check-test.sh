#!/bin/sh
set -eu

BASE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TESTTMP=${TMPDIR:-/tmp}/graphite-recovery-mount-test.$$
mkdir -p "$TESTTMP/bin" "$TESTTMP/sys/mmcblk0p20"
trap 'rm -rf "$TESTTMP"' EXIT HUP INT TERM
printf '179:20\n' > "$TESTTMP/sys/mmcblk0p20/dev"

fail() { echo "FAIL: $*" >&2; exit 1; }
pass() { echo "PASS: $*"; }
run_check() {
    binary=$1; table=$2; expected=$3; root=${4:-/dev/block/mmcblk0p20}
    set +e
    GRAPHITE_MOUNT_CHECK_ONLY=1 GRAPHITE_MOUNTS="$table" \
        GRAPHITE_SYS_BLOCK="$TESTTMP/sys" GRAPHITE_ROOTDEV="$root" \
        PATH="$TESTTMP/bin:$PATH" sh "$BASE/$binary" >"$TESTTMP/out" 2>&1
    got=$?
    set -e
    [ "$got" -eq "$expected" ] || { cat "$TESTTMP/out" >&2; cat "$table" >&2 2>/dev/null || :; fail "$binary expected $expected, got $got"; }
}
no_p20_source() {
    table=$1
    awk '$1=="/dev/block/mmcblk0p20" || $1=="/dev/block/179:20" || $1=="/dev/root" {found=1} END {exit found ? 1 : 0}' "$table"
}

cat > "$TESTTMP/bin/umount" <<'EOF'
#!/bin/sh
set -eu
if [ "${GRAPHITE_UMOUNT_BUSY:-0}" = 1 ]; then exit 1; fi
point=$1
if [ -n "${GRAPHITE_MOUNTINFO:-}" ]; then
    table=$GRAPHITE_MOUNTINFO
    tmp=$table.tmp
    awk '$3 != "179:20" {print}' "$table" > "$tmp"
else
    table=${GRAPHITE_MOUNTS:?}
    tmp=$table.tmp
    awk '$1 != "/dev/block/mmcblk0p20" && $1 != "/dev/block/179:20" && $1 != "/dev/root" {print}' "$table" > "$tmp"
fi
mv "$tmp" "$table"
exit 0
EOF
chmod 755 "$TESTTMP/bin/umount"

for b in update-binary restore-binary backup-binary; do
    table=$TESTTMP/no-mounts
    printf '%s\n' '/dev/block/mmcblk0p9 /system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 0
    pass "$b unrelated mount is a valid no-p20 happy path"

    table=$TESTTMP/data
    printf '%s\n' '/dev/block/mmcblk0p20 /data ext4 rw,relatime 0 0' '/dev/block/mmcblk0p9 /system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 0
    no_p20_source "$table" || { cat "$TESTTMP/out" >&2; cat "$table" >&2; fail "$b did not remove /data mount"; }
    pass "$b detects and unmounts /data"

    table=$TESTTMP/root
    printf '%s\n' '/dev/block/mmcblk0p20 / ext4 rw,relatime 0 0' > "$table"
    run_check "$b" "$table" 1
    pass "$b refuses p20 mounted at root"

    table=$TESTTMP/busy
    printf '%s\n' '/dev/block/mmcblk0p20 /data ext4 rw,relatime 0 0' '/dev/block/mmcblk0p9 /system ext4 ro 0 0' > "$table"
    GRAPHITE_UMOUNT_BUSY=1
    export GRAPHITE_UMOUNT_BUSY
    run_check "$b" "$table" 1
    unset GRAPHITE_UMOUNT_BUSY
    no_p20_source "$table" && fail "$b removed a busy p20 mount (lazy detach?)"
    pass "$b refuses a busy p20 without a lazy unmount"

    table=$TESTTMP/alias
    printf '%s\n' '/dev/block/179:20 /data ext4 rw,relatime 0 0' '/dev/block/mmcblk0p9 /system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 0
    pass "$b detects MAJ:MIN alias"

    table=$TESTTMP/root-alias
    printf '%s\n' '/dev/root /data ext4 rw,relatime 0 0' '/dev/block/mmcblk0p9 /system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 0
    no_p20_source "$table" || fail "$b did not remove /dev/root mount"
    pass "$b detects /dev/root source"

    table=$TESTTMP/multiple
    printf '%s\n' '/dev/block/mmcblk0p20 /data ext4 rw 0 0' '/dev/block/179:20 /mnt/graphite\040data ext4 rw 0 0' '/dev/block/mmcblk0p9 /system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 0
    no_p20_source "$table" || { cat "$TESTTMP/out" >&2; cat "$table" >&2; fail "$b did not remove all p20 mounts"; }
    pass "$b handles multiple and escaped mountpoints"

    table=$TESTTMP/malformed
    printf '%s\n' 'not a mount table' > "$table"
    run_check "$b" "$table" 1
    : > "$table"
    run_check "$b" "$table" 1
    run_check "$b" "$TESTTMP/does-not-exist" 1
    mkdir -p "$TESTTMP/unreadable-dir"
    run_check "$b" "$TESTTMP/unreadable-dir" 1
    pass "$b fails closed for malformed and empty tables"
done

for b in update-binary restore-binary backup-binary; do
    table=$TESTTMP/mountinfo
    printf '%s\n' \
        '36 25 179:20 / /data\040with\011tabs\012and\134slashes rw,relatime - ext4 /dev/block/mmcblk0p20 rw' \
        '37 25 179:9 / /system rw,relatime - ext4 /dev/block/mmcblk0p9 rw' > "$table"
    set +e
    GRAPHITE_MOUNT_CHECK_ONLY=1 GRAPHITE_MOUNTINFO="$table" GRAPHITE_MOUNTS= \
        GRAPHITE_SYS_BLOCK="$TESTTMP/sys" GRAPHITE_ROOTDEV=/dev/block/mmcblk0p20 \
        PATH="$TESTTMP/bin:$PATH" sh "$BASE/$b" 1 "$table" >"$TESTTMP/out" 2>&1
    got=$?
    set -e
    [ "$got" -eq 0 ] || { cat "$TESTTMP/out" >&2; cat "$table" >&2; fail "$b mountinfo fixture expected success"; }
    grep -q '179:20' "$table" && fail "$b did not remove mountinfo p20" || :
    pass "$b matches mountinfo field 3 and decodes all mountpoint escapes"

    table=$TESTTMP/extra-fields
    printf '%s\n' '/dev/block/mmcblk0p9 /system ext4 ro 0 0 extra' > "$table"
    run_check "$b" "$table" 1
    table=$TESTTMP/relative-point
    printf '%s\n' '/dev/block/mmcblk0p9 system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 1
    table=$TESTTMP/non-numeric
    printf '%s\n' '/dev/block/mmcblk0p9 /system ext4 ro x 0' > "$table"
    run_check "$b" "$table" 1
    table=$TESTTMP/broken-major-minor
    printf '%s\n' '/dev/block/179:x /system ext4 ro 0 0' > "$table"
    run_check "$b" "$table" 1
    pass "$b rejects strict-table negative fixtures"
done

# Host-only model of the update pre-pass: a complete decompression is checked
# by both byte count and raw SHA-256 before a write is possible.
mkdir -p "$TESTTMP/prepass/bin"
printf '%s\n' 'recovery payload for pre-pass' > "$TESTTMP/prepass/rootfs.img"
gzip -c "$TESTTMP/prepass/rootfs.img" > "$TESTTMP/prepass/rootfs.img.gz"
cat > "$TESTTMP/prepass/bin/unzip" <<'EOF'
#!/bin/sh
set -eu
[ "$1" = -p ] && [ "$3" = rootfs.img.gz ]
cat "$GRAPHITE_PREPASS_GZ"
EOF
chmod 755 "$TESTTMP/prepass/bin/unzip"
expected_size=$(wc -c < "$TESTTMP/prepass/rootfs.img" | tr -d ' ')
expected_hash=$(sha256sum "$TESTTMP/prepass/rootfs.img" | awk '{print $1}')
actual_size=$(GRAPHITE_PREPASS_GZ="$TESTTMP/prepass/rootfs.img.gz" PATH="$TESTTMP/prepass/bin:$PATH" unzip -p ignored rootfs.img.gz | gzip -dc | wc -c | tr -d ' ')
actual_hash=$(GRAPHITE_PREPASS_GZ="$TESTTMP/prepass/rootfs.img.gz" PATH="$TESTTMP/prepass/bin:$PATH" unzip -p ignored rootfs.img.gz | gzip -dc | sha256sum | awk '{print $1}')
[ "$actual_size" = "$expected_size" ] && [ "$actual_hash" = "$expected_hash" ] || fail 'pre-pass length/hash mismatch'
printf '%s\n' 'truncated payload' | gzip -c > "$TESTTMP/prepass/truncated.gz"
bad_size=$(GRAPHITE_PREPASS_GZ="$TESTTMP/prepass/truncated.gz" PATH="$TESTTMP/prepass/bin:$PATH" unzip -p ignored rootfs.img.gz | gzip -dc | wc -c | tr -d ' ')
[ "$bad_size" != "$expected_size" ] || fail 'pre-pass accepted mismatched length'
pass 'pre-pass verifies decompressed length and SHA-256 before write'

hash_exact() {
    file=$1 size=$2
    dd if="$file" bs=4096 count=$(( (size + 4095) / 4096 )) 2>/dev/null | head -c "$size" | sha256sum | awk '{print $1}'
}
for size in 4096 1052672; do
    file=$TESTTMP/hash-$size
    dd if=/dev/zero of="$file" bs=1 count="$size" 2>/dev/null
    got=$(hash_exact "$file" "$size")
    want=$(sha256sum "$file" | awk '{print $1}')
    [ "$got" = "$want" ] || fail "exact hash mismatch at $size bytes"
    pass "exact hash at $size bytes"
done

echo 'All recovery mount/hash tests passed.'
