#!/bin/sh
# Read-only post-reboot checks for the graphite system hygiene changes.
# Changes nothing; safe to run with X/mpd/shell up.
#   sh verify.sh

set -u

fail=0

ok() { printf '  OK   %s (%s)\n' "$1" "$2"; }
bad() { printf '  FAIL %s (%s)\n' "$1" "$2"; fail=$((fail + 1)); }
warn() { printf '  WARN %s (%s)\n' "$1" "$2"; }

echo "== mounts =="
# /proc/mounts starts with "rootfs / rootfs rw": take the real block device
# line first, the generic one only as a fallback.
root_opts=$(awk '$2 == "/" && $1 ~ /^\/dev\// { print $4; exit }' /proc/mounts)
[ -n "$root_opts" ] || root_opts=$(awk '$2 == "/" { print $4; exit }' /proc/mounts)
case "$root_opts" in
*noatime*) ok "/ has noatime" "$root_opts" ;;
*) bad "/ has noatime" "$root_opts" ;;
esac
tmp_line=$(awk '$2 == "/tmp" { print $1 " " $4; exit }' /proc/mounts)
if [ -n "$tmp_line" ]; then
	case "$tmp_line" in
	tmpfs*) ok "/tmp is tmpfs" "$tmp_line" ;;
	*) bad "/tmp is tmpfs" "$tmp_line" ;;
	esac
elif grep -Eq '^[^#]*[[:space:]]/tmp[[:space:]]+tmpfs' /etc/fstab 2>/dev/null; then
	bad "/tmp is tmpfs" "fstab asks for it, not mounted this boot"
else
	warn "/tmp is tmpfs" "not installed (fstab has no /tmp tmpfs)"
fi
df -h /tmp 2>/dev/null | sed -n '2p'

echo "== services =="
if rc-service lastkmsg status >/dev/null 2>&1; then
	ok "lastkmsg" "started"
else
	bad "lastkmsg" "not started (rc-service lastkmsg status)"
fi
if rc-service crond status >/dev/null 2>&1; then
	ok "crond" "started"
else
	bad "crond" "not started — hourly/daily rotation will not run"
fi
if rc-service logbookd status >/dev/null 2>&1; then
	ok "logbookd" "started"
else
	warn "logbookd" "not running"
fi

echo "== rotation =="
if command -v logrotate >/dev/null 2>&1; then
	ok "logrotate" "$(logrotate --version 2>&1 | head -n 1)"
	if logrotate -d /etc/logrotate.d/graphite 2>&1 | grep -qi 'error'; then
		bad "logrotate -d" "errors in /etc/logrotate.d/graphite"
	else
		ok "logrotate -d" "no errors"
	fi
else
	bad "logrotate" "not installed"
fi
ls -l /etc/periodic/hourly/graphite-logrotate 2>/dev/null | sed 's/^/  /'

echo "== /var/log size =="
total=$(du -sk /var/log 2>/dev/null | awk '{print $1; exit}')
case "$total" in
'' | *[!0-9]*) total=0 ;;
esac
if [ "$total" -le 2048 ]; then
	ok "/var/log" "${total} KiB <= 2048 KiB"
else
	bad "/var/log" "${total} KiB > 2048 KiB"
fi
du -sk /var/log/* 2>/dev/null | sort -n | tail -n 8 | sed 's/^/  /'

echo "== last_kmsg =="
if [ -e /var/log/last_kmsg.prev ]; then
	ok "last_kmsg.prev" "$(wc -c </var/log/last_kmsg.prev) bytes"
	if grep -Eqi 'panic|Oops|kernel BUG|Unable to handle|PC is at|Call trace' \
		/var/log/last_kmsg.prev 2>/dev/null; then
		warn "last_kmsg.prev" "contains a crash signature"
	fi
else
	warn "last_kmsg.prev" "absent (normal if the previous boot had no last_kmsg)"
fi

echo "== session =="
if rc-service session status >/dev/null 2>&1; then
	ok "session service" "$(rc-service session status 2>&1 | head -n 1 | sed 's/^[[:space:]]*//')"
else
	warn "session service" "not started (image without /etc/init.d/session?)"
fi
if rc-status -a 2>/dev/null | grep -Eq '[[:space:]]local[[:space:]]+\[.*starting'; then
	bad "local service" "still starting — old /etc/local.d/zz-mode.start with exec?"
else
	ok "local service" "not stuck in starting"
fi
if [ -S /tmp/.X11-unix/X0 ]; then
	ok "X socket" "/tmp/.X11-unix/X0"
else
	warn "X socket" "/tmp/.X11-unix/X0 absent (player mode?)"
fi
ls -l /var/log/Xorg.0.log /var/log/Xorg.0.log.1.gz 2>/dev/null | sed 's/^/  /'

echo
if [ "$fail" -eq 0 ]; then
	echo "verify: PASS"
	exit 0
fi
echo "verify: $fail check(s) failed"
exit 1
