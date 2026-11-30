#!/bin/sh
# Build a read-only recovery preflight ZIP (no partition writes).
set -eu
out=${1:-graphite-preflight.zip}
case $out in
    /*) ;;
    *) out="$(pwd)/$out" ;;
esac
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
stage=$(mktemp -d "${TMPDIR:-/tmp}/graphite-preflight.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT HUP INT TERM
mkdir -p "$stage/META-INF/com/google/android"
cp "$script_dir/preflight-binary" "$stage/META-INF/com/google/android/update-binary"
chmod 0755 "$stage/META-INF/com/google/android/update-binary"
rm -f -- "$out"
(cd "$stage" && zip -X -0 -q -r "$out" META-INF)
echo "Created $out"
