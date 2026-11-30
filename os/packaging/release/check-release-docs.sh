#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ru="$here/release-notes.ru.md"
en="$here/release-notes.en.md"
iru="$here/README-install.ru.md"
ien="$here/README-install.en.md"
for f in "$ru" "$en" "$iru" "$ien"; do
    [ -f "$f" ] || { echo "missing document: $f" >&2; exit 1; }
done
for token in VERSION ZIP SHA256 DATE COMMIT; do
    for f in "$ru" "$en" "$iru" "$ien"; do
        grep -Fq "{{$token}}" "$f" || { echo "missing {{$token}} in $f" >&2; exit 1; }
    done
done
for f in "$iru" "$ien"; do
    for token in ZIP SHA256; do
        grep -Fq "{{$token}}" "$f" || { echo "missing {{$token}} in $f" >&2; exit 1; }
    done
done
if grep -Eini '147147|password[[:space:]]*[:=][[:space:]]*[^[:space:]]+|secret[[:space:]]*[:=][[:space:]]*[^[:space:]]+|(^|[^[:alnum:]])(10\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}|192\.168\.[0-9]{1,3}\.[0-9]{1,3}|172\.(1[6-9]|2[0-9]|3[01])\.[0-9]{1,3}\.[0-9]{1,3})([^[:alnum:]]|$)|IMEI|S/N|serial[[:space:]_-]*number' "$ru" "$en" "$iru" "$ien"; then
    echo 'release docs contain forbidden test data or credential-like value' >&2
    exit 1
fi
echo 'release document checks: PASS'
