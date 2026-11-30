#!/bin/sh
# Read-only sanity scan of a staging tree. Values are never printed.
# Focus: user data and credentials, not package defaults under /usr.
set -u
if [ "$#" -ne 1 ] || [ ! -d "$1" ]; then
    echo "Usage: $0 STAGING_DIR" >&2
    exit 2
fi
root=${1%/}
[ -n "$root" ] || root=/
results=$(
    for base in "$root/etc" "$root/home" "$root/root" "$root/var/lib"; do
        [ -d "$base" ] || continue
        find "$base" -type f -size -256k -print 2>/dev/null | while IFS= read -r file; do
            rel=${file#"$root"}; rel=${rel#/}
            base_name=${file##*/}
            case "$rel" in
                etc/machine-id) printf 'machine-id: %s\n' "$rel" ;;
                etc/wpa_supplicant*.conf) printf 'wifi-config: %s\n' "$rel" ;;
                etc/graphite-pin) printf 'pin-file: %s\n' "$rel" ;;
                var/lib/mpd/state) printf 'mpd-state: %s\n' "$rel" ;;
                var/lib/mpd/playlists/*) printf 'mpd-playlist: %s\n' "$rel" ;;
            esac
            case "$base_name" in
                authorized_keys) printf 'authorized-keys: %s\n' "$rel" ;;
                ssh_host_*_key|*host_key*) printf 'host-key: %s\n' "$rel" ;;
                .Xauthority) printf 'xauthority: %s\n' "$rel" ;;
                .bash_history|.ash_history) printf 'shell-history: %s\n' "$rel" ;;
            esac
            case "$rel" in
                etc/*|home/*|root/*)
                    if grep -Iq '147147' "$file" 2>/dev/null; then
                        printf 'literal-password: %s\n' "$rel"
                    fi
                    if grep -Iq 'BEGIN [A-Z ]*PRIVATE KEY' "$file" 2>/dev/null; then
                        printf 'private-key-block: %s\n' "$rel"
                    fi
                    ;;
            esac
            case "$rel" in
                home/*|root/*)
                    if grep -IqE '(^|[^0-9])(192\.168\.[0-9]+\.[0-9]+|172\.(1[6-9]|2[0-9]|3[01])\.[0-9]+\.[0-9]+|10\.[0-9]+\.[0-9]+\.[0-9]+)' "$file" 2>/dev/null; then
                        printf 'private-ip: %s\n' "$rel"
                    fi
                    ;;
            esac
        done
    done
)
if [ -n "$results" ]; then
    printf '%s\n' "$results"
    exit 1
fi
exit 0
