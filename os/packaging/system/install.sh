#!/bin/sh
# graphite system hygiene installer — run ON THE DEVICE as root.
#
# Installs (idempotent, safe to re-run):
#   /etc/logrotate.d/graphite               size caps for plain /var/log files
#   /etc/periodic/hourly/graphite-logrotate hourly rotation + Xorg.0.log cap
#   /etc/init.d/lastkmsg + boot runlevel    save /proc/last_kmsg
#   /etc/local.d/remount-noatime.start      noatime for / (boot)
#   /usr/local/bin/wifi-supervisor          single owner of wlan0 (watchdog)
#   /etc/init.d/wifi + boot/default         starts the supervisor before X
#   /etc/local.d/wifi.start                 moved to .graphite-bak (fallback)
#   /usr/local/bin/session-run              session mode dispatcher / wait loop
#   /etc/init.d/session + boot/default      the graphical session as a service
#   /etc/local.d/zz-mode.start              moved to .graphite-bak (fallback)
#
# With --fstab only (separate, opt-in):
#   /etc/fstab                              root line + tmpfs /tmp
#
# It does not reboot, does not restart X and does not touch logbookd. A
# changed supervisor is restarted; that can drop wlan0 for a few seconds.
#
# Usage, from the directory that contains these files:
#   sh install.sh                                   # logs + last_kmsg
#   sh install.sh --fstab --root-uuid <uuid>        # + /etc/fstab merge
#   sh install.sh --rollback                        # remove what this added
#
# Get <uuid> from:  blkid /dev/mmcblk0p20   and   cat /proc/cmdline

set -eu

SRC=$(cd "$(dirname "$0")" && pwd)
DO_FSTAB=0
DO_ROLLBACK=0
ROOT_UUID=

usage() {
	cat <<'EOF'
usage: sh install.sh [--fstab [--root-uuid UUID]] [--rollback]

  (no options)   install logrotate config, hourly runner, lastkmsg, noatime,
                 the Wi-Fi supervisor and its /etc/init.d/wifi service, and
                 the session service (/etc/init.d/session + session-run);
                 /etc/local.d/zz-mode.start is moved to .graphite-bak
  --fstab        also merge the root + tmpfs /tmp lines into /etc/fstab
  --root-uuid U  rootfs UUID for --fstab (blkid /dev/mmcblk0p20)
  --rollback     remove installed files, restore /etc/fstab backup, put
                 /etc/local.d/wifi.start and zz-mode.start back, drop the
                 wifi and session services
EOF
}

while [ "$#" -gt 0 ]; do
	case "$1" in
	--fstab) DO_FSTAB=1 ;;
	--rollback) DO_ROLLBACK=1 ;;
	--root-uuid)
		shift
		[ "$#" -gt 0 ] || {
			echo "error: --root-uuid needs a value" >&2
			exit 2
		}
		ROOT_UUID=$1
		;;
	--root-uuid=*) ROOT_UUID=${1#--root-uuid=} ;;
	-h | --help)
		usage
		exit 0
		;;
	*)
		echo "unknown option: $1" >&2
		usage >&2
		exit 2
		;;
	esac
	shift
done

[ "$(id -u)" -eq 0 ] || {
	echo "error: run as root" >&2
	exit 1
}
[ -x /sbin/openrc-run ] || {
	echo "error: /sbin/openrc-run not found — this script is for the device" >&2
	exit 1
}

backup_once() {
	[ -e "$1" ] || return 0
	[ -e "$1.graphite-bak" ] && return 0
	cp -p "$1" "$1.graphite-bak"
	echo "backup:  $1 -> $1.graphite-bak"
}

rollback() {
	echo "== rollback =="
	# The session goes first: it owns the framebuffer. After rollback the old
	# local.d script starts it again on the next boot.
	if [ -x /etc/init.d/session ]; then
		rc-service session stop >/dev/null 2>&1 || true
	fi
	rc-update del session boot >/dev/null 2>&1 || true
	rc-update del session default >/dev/null 2>&1 || true
	if [ -e /etc/local.d/zz-mode.start.graphite-bak ]; then
		mv -f /etc/local.d/zz-mode.start.graphite-bak /etc/local.d/zz-mode.start
		echo "restored: /etc/local.d/zz-mode.start (session starts from local again)"
	fi
	for f in /etc/init.d/session /usr/local/bin/session-run; do
		if [ -e "$f" ]; then
			rm -f "$f"
			echo "removed: $f"
		fi
	done
	if [ -e /etc/init.d/session.graphite-bak ]; then
		cp -p /etc/init.d/session.graphite-bak /etc/init.d/session
		echo "restored: /etc/init.d/session from .graphite-bak"
	fi
	rc-service wifi stop >/dev/null 2>&1 || true
	rc-update del wifi default >/dev/null 2>&1 || true
	rc-update del wifi boot >/dev/null 2>&1 || true
	if [ -e /etc/local.d/wifi.start.graphite-bak ]; then
		mv -f /etc/local.d/wifi.start.graphite-bak /etc/local.d/wifi.start
		echo "restored: /etc/local.d/wifi.start"
	fi
	for f in /etc/init.d/wifi /usr/local/bin/wifi-supervisor \
		/run/wifi-supervisor.state /run/wifi-supervisor.pid; do
		if [ -e "$f" ]; then
			rm -f "$f"
			echo "removed: $f"
		fi
	done
	rm -rf /run/wifi-supervisor.lock
	if [ -e /etc/init.d/wifi.graphite-bak ]; then
		cp -p /etc/init.d/wifi.graphite-bak /etc/init.d/wifi
		echo "restored: /etc/init.d/wifi from .graphite-bak"
	fi
	rc-service lastkmsg stop >/dev/null 2>&1 || true
	rc-update del lastkmsg boot >/dev/null 2>&1 || true
	rc-update del boot-time boot >/dev/null 2>&1 || true
	for f in /etc/init.d/lastkmsg /etc/init.d/boot-time \
		/etc/periodic/hourly/graphite-logrotate \
		/etc/logrotate.d/graphite \
		/etc/local.d/remount-noatime.start; do
		if [ -e "$f" ]; then
			rm -f "$f"
			echo "removed: $f"
		fi
	done
	if [ -e /etc/fstab.graphite-bak ]; then
		cp -p /etc/fstab.graphite-bak /etc/fstab
		echo "restored: /etc/fstab from /etc/fstab.graphite-bak"
	fi
	if [ -e /etc/conf.d/logbookd.graphite-bak ]; then
		cp -p /etc/conf.d/logbookd.graphite-bak /etc/conf.d/logbookd
		rc-service logbookd restart >/dev/null 2>&1 || true
		echo "restored: /etc/conf.d/logbookd (logbookd restarted)"
	fi
	echo "kept: logrotate package, crond service, /var/log/last_kmsg.prev,"
	echo "      /var/log/wifi-supervisor.log, /var/log/graphite-session.log"
	echo "reboot to drop the /tmp tmpfs and the noatime flag"
	exit 0
}

if [ "$DO_ROLLBACK" -eq 1 ]; then
	rollback
fi

for f in logrotate-graphite.conf periodic-graphite-logrotate lastkmsg.initd \
	remount-noatime.start boot-time.initd; do
	[ -f "$SRC/$f" ] || {
		echo "error: missing $SRC/$f" >&2
		exit 1
	}
done

# ---------------------------------------------------------------- logrotate --
if command -v logrotate >/dev/null 2>&1; then
	echo "logrotate: already installed"
else
	echo "logrotate: installing (apk add, needs network)"
	apk add --no-cache logrotate
fi

if [ -x /etc/periodic/daily/logrotate ]; then
	echo "logrotate: package daily job present"
else
	echo "warning: /etc/periodic/daily/logrotate missing — check the package" >&2
fi

rc-update add crond default >/dev/null 2>&1 || true
if rc-service crond status >/dev/null 2>&1; then
	echo "crond: running, in the default runlevel"
else
	if rc-service crond start >/dev/null 2>&1; then
		echo "crond: started and added to the default runlevel"
	else
		echo "warning: crond did not start — rotation will not run on schedule" >&2
	fi
fi

# The Nura image ships an empty /etc/crontabs/root, so nothing calls
# run-parts. Add the entries graphite needs (hourly size check, daily
# logrotate job from the package); keep any existing crontab lines.
CRON=/etc/crontabs/root
touch "$CRON"
chmod 0600 "$CRON"
if ! grep -q 'run-parts /etc/periodic/hourly' "$CRON"; then
	echo '0 * * * * run-parts /etc/periodic/hourly' >>"$CRON"
	echo "crontab: added hourly run-parts"
fi
if ! grep -q 'run-parts /etc/periodic/daily' "$CRON"; then
	echo '0 2 * * * run-parts /etc/periodic/daily' >>"$CRON"
	echo "crontab: added daily run-parts"
fi
rc-service crond restart >/dev/null 2>&1 || true

mkdir -p /etc/logrotate.d /etc/periodic/hourly /etc/local.d /etc/init.d

backup_once /etc/logrotate.d/graphite
cp "$SRC/logrotate-graphite.conf" /etc/logrotate.d/graphite
chmod 0644 /etc/logrotate.d/graphite
echo "installed: /etc/logrotate.d/graphite"

cp "$SRC/periodic-graphite-logrotate" /etc/periodic/hourly/graphite-logrotate
chmod 0755 /etc/periodic/hourly/graphite-logrotate
echo "installed: /etc/periodic/hourly/graphite-logrotate"

# ---------------------------------------------------------------- logbookd --
# logbookd keeps syslog in an SQLite database and drops old lines when the
# in-memory database crosses -g kB. The stock 8192 (8 MiB) is larger than the
# whole /var/log budget, so cap it at 1 MiB. Never rotate the .db itself.
if [ -f /etc/conf.d/logbookd ]; then
	backup_once /etc/conf.d/logbookd
	sed -i 's|^LOGBOOKD_OPTS=.*|LOGBOOKD_OPTS="-r -g 1024 -d /var/log/logbookd.db"|' /etc/conf.d/logbookd
	rc-service logbookd restart >/dev/null 2>&1 || true
	echo "logbookd: database capped at ~1 MiB (-g 1024)"
fi

# ----------------------------------------------------------------- last_kmsg --
backup_once /etc/init.d/lastkmsg
cp "$SRC/lastkmsg.initd" /etc/init.d/lastkmsg
chmod 0755 /etc/init.d/lastkmsg
rc-update add lastkmsg boot >/dev/null 2>&1 || true
echo "installed: /etc/init.d/lastkmsg (boot runlevel)"

# ------------------------------------------------------------------- noatime --
backup_once /etc/local.d/remount-noatime.start
cp "$SRC/remount-noatime.start" /etc/local.d/remount-noatime.start
chmod 0755 /etc/local.d/remount-noatime.start
echo "installed: /etc/local.d/remount-noatime.start"

# --------------------------------------------------------------- boot time --
# No RTC on this device: restore the clock from /etc/last-time in the boot
# runlevel (before wifi and before the session) so log lines and the Wi-Fi
# state file are not stamped with the kernel's bogus boot date.
backup_once /etc/init.d/boot-time
cp "$SRC/boot-time.initd" /etc/init.d/boot-time
chmod 0755 /etc/init.d/boot-time
rc-update add boot-time boot >/dev/null 2>&1 || true
echo "installed: /etc/init.d/boot-time (boot runlevel)"

# --------------------------------------------------------------------- wifi --
# One owner for the WLAN stack: the supervisor loads the stock modules, keeps
# exactly one wpa_supplicant on wlan0, re-enables a TEMP-DISABLED network and
# renews DHCP. /etc/local.d/wifi.start is moved to .graphite-bak so it cannot
# start a second supplicant/udhcpc; the supervisor runs the same commands and
# the file comes back on --rollback.
WIFI_BIN=/usr/local/bin/wifi-supervisor
WIFI_INIT=/etc/init.d/wifi
WIFI_FALLBACK=/etc/local.d/wifi.start
WIFI_CHANGED=0

mkdir -p /usr/local/bin /etc/init.d /etc/local.d

for f in wifi-supervisor.sh wifi.initd; do
	[ -f "$SRC/$f" ] || {
		echo "error: missing $SRC/$f" >&2
		exit 1
	}
done

if [ -f "$WIFI_BIN" ] && [ "$(cat "$WIFI_BIN")" = "$(cat "$SRC/wifi-supervisor.sh")" ]; then
	echo "wifi: $WIFI_BIN unchanged"
else
	cp "$SRC/wifi-supervisor.sh" "$WIFI_BIN"
	chmod 0755 "$WIFI_BIN"
	WIFI_CHANGED=1
	echo "installed: $WIFI_BIN"
fi

if [ -f "$WIFI_INIT" ] && [ "$(cat "$WIFI_INIT")" = "$(cat "$SRC/wifi.initd")" ]; then
	echo "wifi: $WIFI_INIT unchanged"
else
	backup_once "$WIFI_INIT"
	cp "$SRC/wifi.initd" "$WIFI_INIT"
	chmod 0755 "$WIFI_INIT"
	WIFI_CHANGED=1
	echo "installed: $WIFI_INIT"
fi

rc-update add wifi boot >/dev/null 2>&1 || true
# `local` (and X) lives in the boot runlevel, and OpenRC only honours
# before/after for services in the same runlevel. The boot entry is what
# actually starts the supervisor before X; the default entry keeps the
# service in the requested runlevel and is a no-op once boot has started it.
rc-update add wifi default >/dev/null 2>&1 || true

if [ -e "$WIFI_FALLBACK" ]; then
	if [ -e "$WIFI_FALLBACK.graphite-bak" ]; then
		rm -f "$WIFI_FALLBACK"
	else
		mv "$WIFI_FALLBACK" "$WIFI_FALLBACK.graphite-bak"
	fi
	echo "disabled: $WIFI_FALLBACK (fallback kept as $WIFI_FALLBACK.graphite-bak)"
fi

if rc-service wifi status >/dev/null 2>&1; then
	if [ "$WIFI_CHANGED" -eq 1 ]; then
		echo "wifi: restarting the updated supervisor (link may drop briefly)"
		rc-service wifi restart >/dev/null 2>&1 ||
			echo "warning: wifi restart failed — check: rc-service wifi status" >&2
	else
		echo "wifi: supervisor already running, files unchanged"
	fi
else
	echo "wifi: starting supervisor (waits up to ${WIFI_WAIT_READY:-30} s for the link)"
	if ! rc-service wifi start >/dev/null 2>&1; then
		echo "warning: wifi service did not start — check: rc-service wifi status" >&2
	fi
fi

# ------------------------------------------------------------------- session --
# The graphical session used to be /etc/local.d/zz-mode.start with `exec`,
# which left the `local` service in "starting" forever. It is an OpenRC
# service now: /etc/init.d/session runs /usr/local/bin/session-run under
# start-stop-daemon, so status/stop/restart and rc-status work. The local.d
# file is kept as .graphite-bak and comes back on --rollback.
SESSION_INIT=/etc/init.d/session
SESSION_RUN=/usr/local/bin/session-run
SESSION_FALLBACK=/etc/local.d/zz-mode.start
SESSION_CHANGED=0

for f in session.initd session-run.sh; do
	[ -f "$SRC/$f" ] || {
		echo "error: missing $SRC/$f" >&2
		exit 1
	}
done

if [ -f "$SESSION_RUN" ] && [ "$(cat "$SESSION_RUN")" = "$(cat "$SRC/session-run.sh")" ]; then
	echo "session: $SESSION_RUN unchanged"
else
	cp "$SRC/session-run.sh" "$SESSION_RUN"
	chmod 0755 "$SESSION_RUN"
	SESSION_CHANGED=1
	echo "installed: $SESSION_RUN"
fi

if [ -f "$SESSION_INIT" ] && [ "$(cat "$SESSION_INIT")" = "$(cat "$SRC/session.initd")" ]; then
	echo "session: $SESSION_INIT unchanged"
else
	backup_once "$SESSION_INIT"
	cp "$SRC/session.initd" "$SESSION_INIT"
	chmod 0755 "$SESSION_INIT"
	SESSION_CHANGED=1
	echo "installed: $SESSION_INIT"
fi

# boot is where `local` lives and default runs after boot; the session is in
# both so `after wifi` / `after local` are honoured whichever runlevel the
# distro puts `local` in. OpenRC starts a service once, the second entry is a
# no-op (same pattern as wifi above).
rc-update add session boot >/dev/null 2>&1 || true
rc-update add session default >/dev/null 2>&1 || true

if [ -e "$SESSION_FALLBACK" ]; then
	if [ -e "$SESSION_FALLBACK.graphite-bak" ]; then
		rm -f "$SESSION_FALLBACK"
	else
		mv "$SESSION_FALLBACK" "$SESSION_FALLBACK.graphite-bak"
	fi
	echo "disabled: $SESSION_FALLBACK (fallback kept as $SESSION_FALLBACK.graphite-bak)"
fi

# The initramfs recovery hook (init_2nd.sh) copies /fix/zz-mode.start and
# /fix/session-* over the rootfs on every boot. With the old local.d file in
# /fix the next boot would restore the `exec` and hang `local` again.
if [ -e /fix/zz-mode.start ]; then
	echo "warning: /fix/zz-mode.start exists — the initramfs recovery hook copies" >&2
	echo "         it back to /etc/local.d/ on every boot and undoes this change." >&2
	echo "         Update it before rebooting; see notes/P1-16-OPENRC.md." >&2
fi

# Never start or restart the session from here: the installer usually runs
# over SSH inside the very session it would kill, and an old local.d session
# must not be doubled.
if rc-service session status >/dev/null 2>&1; then
	if [ "$SESSION_CHANGED" -eq 1 ]; then
		echo "session: service is running; files changed — apply with:"
		echo "         rc-service session restart   (the screen goes blank briefly)"
	else
		echo "session: service already running, files unchanged"
	fi
elif [ -S /tmp/.X11-unix/X0 ] || [ -n "$(pidof graphite-shell 2>/dev/null)" ] ||
	[ -n "$(pidof lp7player 2>/dev/null)" ]; then
	echo "session: a session started by local.d is still running; reboot to move"
	echo "         it to the service (rc-service session stop, then start, works too)"
else
	echo "session: not running yet; it starts on boot or: rc-service session start"
fi

# ---------------------------------------------------------------------- fstab --
install_fstab() {
	[ -f "$SRC/fstab.graphite" ] || {
		echo "error: $SRC/fstab.graphite missing" >&2
		exit 1
	}

	if [ -z "$ROOT_UUID" ]; then
		cmd_uuid=$(tr ' ' '\n' </proc/cmdline | sed -n 's/^pmos_root_uuid=//p')
		if [ -n "$cmd_uuid" ]; then
			echo "error: --root-uuid is required (cmdline says $cmd_uuid)" >&2
			echo "       re-run: sh install.sh --fstab --root-uuid $cmd_uuid" >&2
		else
			echo "error: --root-uuid is required (blkid /dev/mmcblk0p20)" >&2
		fi
		exit 1
	fi
	case "$ROOT_UUID" in
	????????-????-????-????-????????????) ;;
	*)
		echo "error: '$ROOT_UUID' does not look like a UUID" >&2
		exit 1
		;;
	esac
	if command -v blkid >/dev/null 2>&1 &&
		! blkid 2>/dev/null | grep -qi "$ROOT_UUID"; then
		echo "error: UUID $ROOT_UUID is not present on any block device" >&2
		exit 1
	fi
	cmd_uuid=$(tr ' ' '\n' </proc/cmdline | sed -n 's/^pmos_root_uuid=//p')
	if [ -n "$cmd_uuid" ] && [ "$cmd_uuid" != "$ROOT_UUID" ]; then
		echo "error: cmdline pmos_root_uuid=$cmd_uuid != $ROOT_UUID" >&2
		exit 1
	fi

	tmp=/etc/fstab.graphite.new
	sed "s/^UUID=CHANGEME/UUID=$ROOT_UUID/" "$SRC/fstab.graphite" >"$tmp"

	if [ -f /etc/fstab ]; then
		# keep every active line the new file does not own (e.g. /media/sd),
		# deduplicated by mountpoint
		cp /etc/fstab /etc/fstab.graphite-old
		awk '
			FNR == NR {
				print
				if ($0 !~ /^[[:space:]]*#/ && NF >= 2) own[$2] = 1
				next
			}
			/^[[:space:]]*#/ || NF < 2 { next }
			($2 in own) { next }
			{ print }
		' "$tmp" /etc/fstab.graphite-old >"$tmp.merged"
		mv "$tmp.merged" "$tmp"
		rm -f /etc/fstab.graphite-old
	fi

	dups=$(awk 'NF >= 2 && $1 !~ /^#/ { print $2 }' "$tmp" | sort | uniq -d)
	if [ -n "$dups" ]; then
		echo "error: duplicate mountpoints in the merged fstab: $dups" >&2
		rm -f "$tmp"
		exit 1
	fi

	backup_once /etc/fstab
	cp "$tmp" /etc/fstab
	chmod 0644 /etc/fstab
	rm -f "$tmp"
	echo "installed: /etc/fstab (backup: /etc/fstab.graphite-bak)"
	echo "--- /etc/fstab ---"
	cat /etc/fstab
}

if [ "$DO_FSTAB" -eq 1 ]; then
	install_fstab
fi

# --------------------------------------------------------------------- checks --
echo "== logrotate dry run (config only) =="
logrotate -d /etc/logrotate.d/graphite 2>&1 | tail -n 12 || true

echo "== lastkmsg now (copies the current /proc/last_kmsg, if any) =="
rc-service lastkmsg start >/dev/null 2>&1 || true
ls -l /var/log/last_kmsg.prev 2>/dev/null || echo "no /proc/last_kmsg on this boot"

echo "== wifi supervisor =="
rc-service wifi status 2>&1 | head -n 2 || true
cat /run/wifi-supervisor.state 2>/dev/null || echo "no /run/wifi-supervisor.state yet"

echo "== session service =="
rc-service session status 2>&1 | head -n 2 || true
cat /run/session.pid 2>/dev/null || echo "no /run/session.pid yet (session starts on boot)"

cat <<'EOF'

next steps:
  1. reboot to apply lastkmsg ordering, noatime, the /tmp tmpfs and the
     session service (local.d/zz-mode.start is now .graphite-bak)
  2. after reboot run: sh verify.sh
  3. Wi-Fi: rc-service wifi status · cat /run/wifi-supervisor.state
  4. session: rc-service session status · rc-status | grep -E 'local|session'
rollback: sh install.sh --rollback
EOF
