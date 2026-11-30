#!/bin/sh
# Installed package inventory from the Alpine apk database.
#   sbom.sh [installed-db]
# Default: /lib/apk/db/installed. Writes sbom.tsv and sbom.md in the current dir.
set -eu
db=${1:-/lib/apk/db/installed}
[ -r "$db" ] || { echo "sbom: cannot read $db" >&2; exit 1; }

tmp=${TMPDIR:-/tmp}/graphite-sbom.$$
trap 'rm -f "$tmp"' EXIT HUP INT TERM

# Record fields: P package, V version, L license, U url; blank line ends a record.
awk -F: '
    $1 == "P" { pkg = substr($0, 3) }
    $1 == "V" { ver = substr($0, 3) }
    $1 == "L" { lic = substr($0, 3) }
    $1 == "U" { url = substr($0, 3) }
    $0 == "" {
        if (pkg != "") print pkg "\t" ver "\t" lic "\t" url
        pkg = ver = lic = url = ""
    }
    END { if (pkg != "") print pkg "\t" ver "\t" lic "\t" url }
' "$db" | {
    printf 'package\tversion\tlicense\turl\n'
    cat
} > "$tmp"

mv "$tmp" sbom.tsv
{
    printf '# Installed package inventory\n\n'
    printf 'Generated from `%s`; metadata is best-effort.\n\n' "$db"
    printf '| Package | Version | License | URL |\n|---|---|---|---|\n'
    awk -F '\t' 'NR > 1 { for (i = 1; i <= 4; i++) gsub(/\|/, "\\|", $i); printf "| %s | %s | %s | %s |\n", $1, $2, $3, $4 }' sbom.tsv
} > sbom.md
echo "sbom: $(($(wc -l < sbom.tsv) - 1)) packages"
