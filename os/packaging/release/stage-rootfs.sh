#!/bin/sh
# Create a sanitized release staging tree or tarball. This script never deletes
# from / and never mounts anything.
#
#   stage-rootfs.sh --target DIR      # directory (needs a Linux filesystem)
#   stage-rootfs.sh --tar FILE        # tar archive (works on vfat SD)
#   ... [--dry-run] [--keep-user-state]
set -eu

usage() {
    echo "Usage: $0 --target DIR | --tar FILE [--dry-run] [--keep-user-state]" >&2
}
target=
tar_out=
dry_run=0
keep_user_state=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --target) [ "$#" -ge 2 ] || { usage; exit 2; }; target=$2; shift 2 ;;
        --tar) [ "$#" -ge 2 ] || { usage; exit 2; }; tar_out=$2; shift 2 ;;
        --dry-run) dry_run=1; shift ;;
        --keep-user-state) keep_user_state=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; usage; exit 2 ;;
    esac
done
[ -n "$target" ] || [ -n "$tar_out" ] || { usage; exit 2; }
[ -z "$target" ] || [ -z "$tar_out" ] || { echo 'Use either --target or --tar, not both.' >&2; exit 2; }
case "${target:-$tar_out}" in /|/) echo 'Refusing / as an output path' >&2; exit 2;; esac

if [ -n "$tar_out" ]; then
    echo "Mode: tar archive -> $tar_out"
else
    echo "Mode: directory staging -> $target"
fi
echo 'Always excluded: /proc /sys /dev /run /tmp /mnt /media /var/cache /var/log/* /var/tmp; build trees; .git; swap/cache files; machine-id; SSH/dropbear host keys; Wi-Fi config; history; MPD state/playlists; graphite-pin; dropbear/telnetd runlevel links.'
if [ "$keep_user_state" -eq 1 ]; then
    echo 'Debug option: user state exclusions are relaxed; secrets and credentials remain excluded.'
else
    echo 'Default: user state excluded, including home SSH/history and graphite notes, pins, reader/player state.'
fi
echo 'Settings /etc/lgtest-settings is retained as device configuration (owner review required).'

# A dry run or an unprivileged invocation is deliberately plan-only.
if [ "$dry_run" -eq 1 ] || [ "$(id -u)" -ne 0 ]; then
    echo 'Plan only: no files copied (dry-run requested or not running as root).'
    exit 0
fi

if [ -n "$target" ]; then
    mkdir -p "$target"
    # vfat/exfat cannot store symlinks or ownership; fail before a half copy.
    if command -v stat >/dev/null 2>&1; then
        fs=$(stat -f -c %T "$target" 2>/dev/null || echo unknown)
        case "$fs" in
            vfat|msdos|exfat|fuseblk)
                echo "Target filesystem ($fs) cannot store a rootfs. Use --tar FILE instead." >&2
                exit 2 ;;
        esac
    fi
    command -v df >/dev/null 2>&1 && df -Pk "$target" || true
fi

excludes='--exclude=proc --exclude=sys --exclude=dev --exclude=run --exclude=tmp --exclude=mnt --exclude=media --exclude=var/cache --exclude=var/log/* --exclude=var/tmp --exclude=**/.git --exclude=**/*.swp --exclude=**/.cache --exclude=etc/machine-id --exclude=etc/ssh/ssh_host_* --exclude=**/ssh_host_*_key --exclude=**/*host_key* --exclude=**/*.pem --exclude=**/id_rsa --exclude=**/id_ed25519 --exclude=root/.ssh --exclude=**/.ssh --exclude=etc/wpa_supplicant*.conf --exclude=**/.bash_history --exclude=**/.ash_history --exclude=var/lib/mpd/state --exclude=var/lib/mpd/playlists/* --exclude=etc/graphite-pin --exclude=etc/runlevels/*/dropbear --exclude=etc/runlevels/*/telnetd --exclude=etc/dropbear --exclude=**/build --exclude=**/out --exclude=**/CMakeFiles'
if [ "$keep_user_state" -ne 1 ]; then
    excludes="$excludes --exclude=home/*/os --exclude=home/*/.config/graphite/notes* --exclude=home/*/.config/graphite/pins --exclude=home/*/.config/graphite/reader.state --exclude=home/*/.config/graphite/player.state"
fi

# Do not read the output back while it is being created.
out_rel=
case "${target:-$tar_out}" in /*) out_rel=${target:-$tar_out}; out_rel=${out_rel#/} ;; esac
[ -n "$out_rel" ] && excludes="$excludes --exclude=$out_rel --exclude=$out_rel/**"

# The option list is fixed and intentionally word-split.
# shellcheck disable=SC2086
if [ -n "$tar_out" ]; then
    rm -f "$tar_out"
    if ! (cd / && tar cf "$tar_out" $excludes .); then
        rm -f "$tar_out"
        echo 'tar failed; partial archive removed.' >&2
        exit 1
    fi
    echo 'Archive summary:'
    ls -lh "$tar_out"
    sha256sum "$tar_out" 2>/dev/null || true
    echo 'Review with scan-secrets.sh after unpacking on a Linux host.'
    exit 0
fi

if command -v rsync >/dev/null 2>&1; then
    # shellcheck disable=SC2086
    rsync -aHAX --numeric-ids $excludes / "$target/"
else
    echo 'rsync unavailable; using tar fallback (symlinks/owners require a Linux target FS).' >&2
    set --
    for item in $excludes; do set -- "$@" "$item"; done
    (cd / && tar cf - "$@" .) | (cd "$target" && tar xpf -)
fi

echo 'Staging summary:'
du -sh "$target" 2>/dev/null || true
find "$target" -type f 2>/dev/null | wc -l | awk '{print "regular files: " $1}'
du -k -d 1 "$target" 2>/dev/null | sort -rn | head -10 || true

# Mountpoints and runtime dirs are excluded by content, but the image still
# needs the empty directories for boot (and /tmp//var/tmp modes).
mkdir -p "$target"/proc "$target"/sys "$target"/dev "$target"/run \
         "$target"/tmp "$target"/mnt "$target"/media "$target"/var/log \
         "$target"/var/cache "$target"/var/tmp "$target"/var/lib/mpd/playlists
chmod 1777 "$target"/tmp "$target"/var/tmp 2>/dev/null || true
chmod 755 "$target"/proc "$target"/sys "$target"/dev "$target"/run \
          "$target"/mnt "$target"/media "$target"/var/log "$target"/var/cache \
          "$target"/var/lib/mpd/playlists 2>/dev/null || true
echo 'Review with scan-secrets.sh before image creation.'
