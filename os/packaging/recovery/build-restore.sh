#!/bin/sh
# Build a small restore ZIP that writes p9/p20 from a raw backup folder already
# on the phone's external SD. The manifest records the backup folder name, file
# names, sizes and SHA-256 hashes; update-binary verifies all of it before and
# after writing. The payload stays on the SD, so the ZIP is a few kilobytes.
#
# usage: build-restore.sh <manifest> [out.zip]
set -eu

usage() { echo 'usage: build-restore.sh <manifest> [out.zip]' >&2; exit 2; }
[ "$#" -ge 1 ] && [ "$#" -le 2 ] || usage
manifest=$1
out=${2:-graphite-restore.zip}
case $out in /*) ;; *) out="$(pwd)/$out" ;; esac

[ -f "$manifest" ] && [ -r "$manifest" ] || { echo 'manifest missing' >&2; exit 1; }
for tool in zip unzip sha256sum awk cmp tr; do
    command -v "$tool" >/dev/null 2>&1 || { echo "required tool missing: $tool" >&2; exit 1; }
done
for key in backup p9_file p20_file p9_size p20_size; do
    val=$(awk -F= -v k="$key" '$1==k {sub(/^[^=]*=/, ""); print; exit}' "$manifest")
    [ -n "$val" ] || { echo "manifest lacks $key" >&2; exit 1; }
done
for f in p9_file p20_file; do
    name=$(awk -F= -v k="$f" '$1==k {sub(/^[^=]*=/, ""); print; exit}' "$manifest")
    awk -v n="$name" '$1=="sha256" && $2==n {found=1} END {exit found?0:1}' "$manifest" \
        || { echo "manifest lacks sha256 for $name" >&2; exit 1; }
done

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
binary=$script_dir/restore-binary
[ -f "$binary" ] || { echo 'restore-binary missing' >&2; exit 1; }
tr -d '\r' < "$binary" | cmp -s - "$binary" || { echo 'restore-binary has CRLF line endings' >&2; exit 1; }

out_dir=$(dirname -- "$out")
mkdir -p "$out_dir"
tmp_out=$out.tmp
rm -f "$tmp_out"
stage=$(mktemp -d "$out_dir/.restore-stage.XXXXXX")
cleanup() {
    rm -f "$stage/manifest.txt" "$stage/META-INF/com/google/android/update-binary" 2>/dev/null || :
    rmdir "$stage/META-INF/com/google/android" "$stage/META-INF/com/google" "$stage/META-INF" "$stage" 2>/dev/null || :
}
trap cleanup EXIT HUP INT TERM
mkdir -p "$stage/META-INF/com/google/android"
cp "$manifest" "$stage/manifest.txt"
cp "$binary" "$stage/META-INF/com/google/android/update-binary"
chmod 0755 "$stage/META-INF/com/google/android/update-binary"
(cd "$stage" && zip -X -0 -q -r "$(CDPATH= cd -- "$out_dir" && pwd)/$(basename -- "$tmp_out")" META-INF manifest.txt)
unzip -t "$tmp_out" >/dev/null
sha256sum "$tmp_out" | awk -v n="$(basename -- "$out")" '{print $1 "  " n}' > "$out.sha256.tmp"
mv "$tmp_out" "$out"
mv "$out.sha256.tmp" "$out.sha256"
echo "Created $out"
