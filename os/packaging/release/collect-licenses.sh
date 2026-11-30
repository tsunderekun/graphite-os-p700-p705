#!/bin/sh
# Collect third-party license texts for the release.
#   collect-licenses.sh [STAGING_DIR] [OUT_DIR]
# STAGING_DIR is an unpacked rootfs tree (default: /); OUT_DIR defaults to notices.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo=$(CDPATH= cd -- "$here/../.." && pwd)      # the os/ tree on host and on device
stage=${1:-/}
out=${2:-notices}
mkdir -p "$out"
index=$out/INDEX.md
printf '# Third-party license notices\n\nText notices only; binaries are not copied.\n\n| Source | Collected file | Status |\n|---|---|---|\n' > "$index"

is_text() {
    [ -f "$1" ] || return 1
    if command -v file >/dev/null 2>&1; then
        ! file -b "$1" 2>/dev/null | grep -qiE 'executable|image|font|binary'
    else
        return 0
    fi
}
copy_text() {
    src=$1; label=$2; dest=$3
    if is_text "$src"; then
        cp "$src" "$out/$dest"
        printf '| %s | `%s` | collected |\n' "$label" "$dest" >> "$index"
    else
        printf '| %s | — | missing or non-text |\n' "$label" >> "$index"
    fi
}

licdir=${stage%/}/usr/share/licenses
if [ -d "$licdir" ]; then
    find "$licdir" -type f \( -iname 'license*' -o -iname 'copying*' -o -iname 'notice*' -o -iname 'copyright*' -o -iname 'ofl.txt' \) -print | sort | while IFS= read -r src; do
        rel=${src#"$licdir"/}; safe=$(printf '%s' "$rel" | tr '/ ' '__')
        if is_text "$src"; then
            cp "$src" "$out/alpine-$safe"
            printf '| `%s` | `alpine-%s` | collected |\n' "$src" "$safe" >> "$index"
        fi
    done
else
    printf '| `%s/**` | — | missing |\n' "$licdir" >> "$index"
fi

copy_text "$repo/fonts/medeo/OFL.txt" 'Medeo SIL OFL' 'Medeo-OFL.txt'
copy_text "$repo/icons/ph/LICENSE" 'Phosphor Icons MIT' 'Phosphor-MIT.txt'
copy_text "$repo/src/stb_image.h" 'stb_image embedded license' 'stb_image-license.txt'

found=0
for candidate in "$repo/../shell/fonts/LICENSE-DejaVu.txt" "$repo/../shell/fonts/LICENSE" "$repo/../shell/fonts/COPYING" "$repo/../shell/fonts/DejaVu-LICENSE"; do
    if [ -f "$candidate" ]; then
        copy_text "$candidate" 'DejaVu OFL/Bitstream notice' 'DejaVu-license.txt'
        found=1
        break
    fi
done
if [ "$found" -eq 0 ]; then
    printf '| DejaVu fonts (OFL/Bitstream notice) | — | missing from repository |\n' >> "$index"
fi
