#!/bin/sh
# wifi-supervisor — single owner of wlan0 on the LG P700 (WCN1314 + stock
# wlan.ko). Installed as /usr/local/bin/wifi-supervisor by
# packaging/system/install.sh and started by /etc/init.d/wifi (OpenRC,
# boot + default runlevels, after networkmanager/routewrangler, before local).
#
# What it does every WIFI_INTERVAL seconds (default 20):
#   a. wlan0 missing -> load the stock modules (never rmmod/unbind); wlan0
#      down -> `ip link set wlan0 up`;
#   b. no wpa_supplicant -> start it; an already running one is reused, a
#      second one is never started (duplicates are reported, not killed);
#   c. wpa_state SCANNING/INACTIVE/DISCONNECTED or a [TEMP-DISABLED] network
#      -> `enable_network all` + `reassociate`, at most once per 60 s;
#   d. associated but no IPv4 -> `udhcpc -n -q -t 4`, at most once per 30 s;
#   e. IPv4 but no default route via wlan0 and no RNDIS default route ->
#      `udhcpc -n -q -t 3` (renew), at most once per 30 s;
#   f. healthy -> nothing is touched (the link is never flapped).
#
# If wpa_supplicant runs but its control socket does not answer for 180 s,
# the supervisor restarts it once per 10 minutes (the process is ours, see
# notes/WIFI-ROBUSTNESS.md: single owner for the WLAN stack).
#
# The UI reads /run/wifi-supervisor.state (written atomically, no secrets):
#   ts iface_up wpa_state ssid bssid ip gw dns_ok dns_server rssi_dbm
#   reconnects last_error last_change
# dns_ok means "there is an IPv4 address and a nameserver in
# /etc/resolv.conf"; it is not a live DNS query.
#
# Log: /var/log/wifi-supervisor.log, one line per event, the same event is
# logged at most once per 60 s. logrotate-graphite.conf does not list this
# file, so it caps itself at ~64 KiB (keeps the newer half); every line is
# also sent to `logger -t wifi-supervisor`, so /var/log/messages (rotated by
# logrotate-graphite.conf) keeps a bounded copy.
# Passwords are never logged: the supplicant config is only passed by path.
#
# Stop: SIGTERM/SIGINT ends the loop within a second (sleep is chunked); if an
# udhcpc run is in flight, cleanup waits for that one call (bounded by -t).
# The service teardown in /etc/init.d/wifi kills the DHCP client, the
# supplicant and brings wlan0 down. This script removes its pidfile and lock.
#
# Tuning (environment, also useful for host runs):
#   WIFI_IFACE WIFI_CONF WIFI_CTRL WIFI_STATE WIFI_PIDFILE WIFI_LOCKDIR
#   WIFI_LOG WIFI_INTERVAL WIFI_ASSOC_MIN WIFI_DHCP_MIN WIFI_CTRL_RESTART
#   WIFI_LOG_MAX WIFI_MODDIR

PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH

IFACE=${WIFI_IFACE:-wlan0}
CONF=${WIFI_CONF:-/etc/wpa_supplicant_keenetic.conf}
CTRL=${WIFI_CTRL:-/run/wpa_supplicant_manual}
STATE=${WIFI_STATE:-/run/wifi-supervisor.state}
PIDFILE=${WIFI_PIDFILE:-/run/wifi-supervisor.pid}
LOCKDIR=${WIFI_LOCKDIR:-/run/wifi-supervisor.lock}
LOGFILE=${WIFI_LOG:-/var/log/wifi-supervisor.log}
INTERVAL=${WIFI_INTERVAL:-20}
ASSOC_MIN=${WIFI_ASSOC_MIN:-30}
DHCP_MIN=${WIFI_DHCP_MIN:-30}
CTRL_RESTART=${WIFI_CTRL_RESTART:-180}
LOG_MAX=${WIFI_LOG_MAX:-65536}
MODDIR=${WIFI_MODDIR:-/lib/modules/stock}

STOP=0
NOW=$(date +%s)
LAST_ASSOC_TS=0
LAST_DHCP_TS=0
LAST_RENEW_TS=0
LAST_SUPP_RESTART=0
CTRL_BAD_SINCE=0
LAST_STAGE=
LAST_CHANGE=$NOW
RECONN=0
CTRL_MODE=
LAST_BSSID=
NEED_DHCP=0

S_IFACE_UP=0
S_WPA=
S_SSID=
S_BSSID=
S_IP=
S_GW=
S_DNS_OK=0
S_DNS=
S_RSSI=
S_ERR=
S_CHANGE=$NOW

# ------------------------------------------------------------------ helpers --

iface_present() { [ -e "/sys/class/net/$IFACE" ]; }

iface_is_up() {
	flags=$(cat "/sys/class/net/$IFACE/flags" 2>/dev/null)
	case "$flags" in
	0x* | [0-9]*) [ $(($flags & 1)) -eq 1 ] ;;
	*) return 1 ;;
	esac
}

ensure_modules() {
	[ -f "$MODDIR/librasdioif.ko" ] || return 1
	if ! grep -q '^librasdioif ' /proc/modules 2>/dev/null; then
		insmod -f "$MODDIR/librasdioif.ko" 2>/dev/null || return 1
		sleep 1
	fi
	if ! grep -q '^wlan ' /proc/modules 2>/dev/null; then
		insmod -f "$MODDIR/wlan.ko" 2>/dev/null || return 1
	fi
	i=0
	while [ ! -e "/sys/class/net/$IFACE" ] && [ "$i" -lt 10 ]; do
		sleep 1
		i=$((i + 1))
	done
	[ -e "/sys/class/net/$IFACE" ]
}

# wpa_cli: the config uses /run/wpa_supplicant_manual, but a supplicant
# started by hand may sit on the default socket. The first socket that
# answers is remembered, but every cycle verifies it (a stale choice must not
# hide a dead control socket).
detect_ctrl() {
	if [ "$CTRL_MODE" = path ] &&
		timeout 4 wpa_cli -p "$CTRL" -i "$IFACE" ping 2>/dev/null | grep -q '^PONG'; then
		return 0
	fi
	if [ "$CTRL_MODE" = plain ] &&
		timeout 4 wpa_cli -i "$IFACE" ping 2>/dev/null | grep -q '^PONG'; then
		return 0
	fi
	CTRL_MODE=
	if timeout 4 wpa_cli -p "$CTRL" -i "$IFACE" ping 2>/dev/null | grep -q '^PONG'; then
		CTRL_MODE=path
		return 0
	fi
	if timeout 4 wpa_cli -i "$IFACE" ping 2>/dev/null | grep -q '^PONG'; then
		CTRL_MODE=plain
		return 0
	fi
	return 1
}

wpa_ctl() {
	# A scan request can keep the driver busy: never let one wpa_cli call
	# stall the whole loop (it froze the state file for ~90 s during a scan).
	if [ "$CTRL_MODE" = plain ]; then
		timeout 4 wpa_cli -i "$IFACE" "$@" 2>/dev/null
	else
		timeout 4 wpa_cli -p "$CTRL" -i "$IFACE" "$@" 2>/dev/null
	fi
}

start_supplicant() {
	# A release image is sanitized: the Wi-Fi profile is stripped, but the
	# supplicant cannot start without a config file. Create an empty template
	# (control socket + update_config) so the UI can add networks afterwards.
	if [ ! -f "$CONF" ]; then
		mkdir -p "$(dirname "$CONF")" 2>/dev/null
		_old_umask=$(umask)
		umask 077
		printf 'ctrl_interface=%s\nupdate_config=1\ncountry=RU\n' "$CTRL" >"$CONF" 2>/dev/null
		umask "$_old_umask"
		chmod 0600 "$CONF" 2>/dev/null
		log_event conf "создан пустой конфиг $CONF (профиль Wi-Fi не включён в образ)"
	fi
	[ -f "$CONF" ] || return 1
	wpa_supplicant -B -i "$IFACE" -c "$CONF" -D nl80211 >/dev/null 2>&1
	sleep 1
	CTRL_MODE=
	return 0
}

dhcp_running() {
	if command -v pgrep >/dev/null 2>&1; then
		pgrep -f "udhcpc .*-i $IFACE" >/dev/null 2>&1
	else
		pidof udhcpc >/dev/null 2>&1
	fi
}

# $1 tries, $2 minimum interval, $3 log key
run_dhcp() {
	if [ $((NOW - LAST_DHCP_TS)) -lt "$2" ]; then
		return 0
	fi
	if dhcp_running; then
		log_event dhcpbusy "udhcpc для $IFACE уже работает, новый не запускаю"
		return 0
	fi
	LAST_DHCP_TS=$NOW
	timeout 15 udhcpc -i "$IFACE" -n -q -t "$1" >/dev/null 2>&1
	_rc=$?
	log_event "$3" "udhcpc -i $IFACE -n -q -t $1: rc=$_rc"
}

fix_assoc() {
	if [ $((NOW - LAST_ASSOC_TS)) -lt "$ASSOC_MIN" ]; then
		return 0
	fi
	LAST_ASSOC_TS=$NOW
	wpa_ctl enable_network all >/dev/null
	wpa_ctl reassociate >/dev/null
	RECONN=$((RECONN + 1))
	log_event assoc "восстановление ассоциации: enable_network all + reassociate"
}

ipv4_addr() {
	ip addr show dev "$IFACE" 2>/dev/null |
		sed -n 's/.* inet \([0-9][0-9.]*\)\/.*/\1/p' |
		head -n1
}

route_via_iface() {
	ip route show default 2>/dev/null | grep "dev $IFACE" | head -n1
}

rndis_default() {
	ip route show default 2>/dev/null | grep -Eq 'dev (rndis0|usb0)'
}

supp_count() {
	pids=$(pidof wpa_supplicant 2>/dev/null)
	[ -n "$pids" ] || {
		echo 0
		return 0
	}
	echo "$pids" | wc -w
}

log_event() {
	# $1 dedup key, $2 message; the same key is logged at most once per 60 s
	# (independent of other keys, so a boot failure does not flood the log).
	_key=$(printf '%s' "$1" | tr -c 'a-zA-Z0-9' '_')
	eval "_prev=\${LL_$_key:-0}"
	[ $((NOW - _prev)) -lt 60 ] && return 0
	eval "LL_$_key=$NOW"
	line="$(date '+%Y-%m-%d %H:%M:%S') $2"
	if printf '%s\n' "$line" >>"$LOGFILE" 2>/dev/null; then
		size=$(wc -c <"$LOGFILE" 2>/dev/null)
		if [ -n "$size" ] && [ "$size" -gt "$LOG_MAX" ]; then
			tail -c $((LOG_MAX / 2)) "$LOGFILE" >"$LOGFILE.tmp" 2>/dev/null &&
				mv -f "$LOGFILE.tmp" "$LOGFILE"
		fi
	fi
	# mirror to syslog too: /var/log/messages is rotated by logrotate-graphite
	logger -t wifi-supervisor "$2" 2>/dev/null || true
}

write_state() {
	tmp="$STATE.tmp.$$"
	{
		echo "ts=$(date +%s)"
		echo "iface_up=$S_IFACE_UP"
		echo "wpa_state=$S_WPA"
		echo "ssid=$S_SSID"
		echo "bssid=$S_BSSID"
		echo "ip=$S_IP"
		echo "gw=$S_GW"
		echo "dns_ok=$S_DNS_OK"
		echo "dns_server=$S_DNS"
		echo "rssi_dbm=$S_RSSI"
		echo "reconnects=$RECONN"
		echo "last_error=$S_ERR"
		echo "last_change=$S_CHANGE"
	} >"$tmp" 2>/dev/null
	chmod 0644 "$tmp" 2>/dev/null
	mv -f "$tmp" "$STATE" 2>/dev/null || rm -f "$tmp"
}

sanitize() {
	printf '%s' "$1" | tr -d '\r\n' | cut -c1-64
}

cleanup() {
	S_IFACE_UP=0
	S_WPA=STOPPED
	S_SSID=
	S_BSSID=
	S_IP=
	S_GW=
	S_DNS_OK=0
	S_DNS=
	S_RSSI=
	S_ERR=
	write_state
	log_event stop "остановлен"
	rm -f "$PIDFILE"
	rm -rf "$LOCKDIR"
}

on_signal() { STOP=1; }

# -------------------------------------------------------------------- start --

mkdir -p /run 2>/dev/null

# single instance: pidfile + mkdir lock. A repeated start (rc-service or a
# manual run) exits 0 and leaves the original process and pidfile alone.
if [ -s "$PIDFILE" ]; then
	old=$(cat "$PIDFILE" 2>/dev/null)
	if [ -n "$old" ] && [ "$old" != "$$" ] && kill -0 "$old" 2>/dev/null; then
		echo "wifi-supervisor: already running (pid $old)" >&2
		exit 0
	fi
	[ "$old" != "$$" ] && rm -f "$PIDFILE"
fi
if ! mkdir "$LOCKDIR" 2>/dev/null; then
	old=$(cat "$LOCKDIR/pid" 2>/dev/null)
	if [ -n "$old" ] && kill -0 "$old" 2>/dev/null; then
		echo "wifi-supervisor: already running (pid $old)" >&2
		echo "$old" >"$PIDFILE" 2>/dev/null
		exit 0
	fi
	rm -rf "$LOCKDIR"
	mkdir "$LOCKDIR" 2>/dev/null || {
		echo "wifi-supervisor: cannot create $LOCKDIR" >&2
		exit 1
	}
fi
echo $$ >"$LOCKDIR/pid"
echo $$ >"$PIDFILE" 2>/dev/null

trap on_signal TERM INT

log_event start "запущен (интервал ${INTERVAL} с)"

# --------------------------------------------------------------------- loop --

while [ "$STOP" -eq 0 ]; do
	NOW=$(date +%s)
	# A UI connect may legitimately sit in SCANNING (hidden network) for a
	# while; do not force enable_network/reassociate during that window.
	BUSY=0
	if [ -f /run/wifi-connect.busy ]; then
		_bts=$(stat -c %Y /run/wifi-connect.busy 2>/dev/null || echo 0)
		[ "$_bts" -gt 0 ] && [ $((NOW - _bts)) -lt 90 ] && BUSY=1
	fi
	CTRL_OK=0
	SUPP_PIDS=
	S_ERR=
	S_IFACE_UP=0
	S_WPA=
	S_SSID=
	S_BSSID=

	# (a) interface: modules, then link
	if ! iface_present; then
		if ensure_modules; then
			log_event mod "модули wlan загружены, $IFACE появился"
		else
			S_ERR="нет $IFACE: модули wlan не загрузились"
			log_event mod "нет $IFACE: insmod $MODDIR не удался"
		fi
	fi

	if iface_present; then
		if iface_is_up; then
			S_IFACE_UP=1
		elif ip link set "$IFACE" up 2>/dev/null; then
			S_IFACE_UP=1
			log_event link "$IFACE: link up"
		else
			S_IFACE_UP=0
			S_ERR="не удалось поднять $IFACE"
			log_event link "не удалось поднять $IFACE"
		fi
	fi

	# (b) supplicant: reuse, never duplicate
	if [ "$S_IFACE_UP" -eq 1 ]; then
		SUPP_PIDS=$(pidof wpa_supplicant 2>/dev/null)
		if [ -z "$SUPP_PIDS" ]; then
			if start_supplicant; then
				log_event supp "wpa_supplicant запущен"
				# Bounded wait for the first association: X/local starts
				# right after this service returns, and it should see a
				# working link when the access point is reachable.
				j=0
				while [ "$STOP" -eq 0 ] && [ "$j" -lt 12 ]; do
					if detect_ctrl &&
						wpa_ctl status | grep -q '^wpa_state=COMPLETED'; then
						break
					fi
					sleep 1
					j=$((j + 1))
				done
			else
				S_ERR="wpa_supplicant не запустился"
				log_event conf "wpa_supplicant не запустился ($CONF)"
			fi
			SUPP_PIDS=$(pidof wpa_supplicant 2>/dev/null)
		else
			n=$(supp_count)
			if [ "$n" -gt 1 ]; then
				S_ERR="несколько wpa_supplicant: $SUPP_PIDS"
				log_event suppdup "найдено $n wpa_supplicant: $SUPP_PIDS"
			fi
		fi

		if detect_ctrl; then
			CTRL_OK=1
			CTRL_BAD_SINCE=0
			st=$(wpa_ctl status)
			S_WPA=$(printf '%s\n' "$st" | sed -n 's/^wpa_state=//p' | head -n1)
			S_BSSID=$(printf '%s\n' "$st" | sed -n 's/^bssid=//p' | head -n1)
			S_SSID=$(sanitize "$(printf '%s\n' "$st" | sed -n 's/^ssid=//p' | head -n1)")
			# A UI-driven switch to another network changes the BSSID; the
			# old lease from the previous network is still on the interface
			# and looks "healthy", so force a fresh DHCP after the change.
			if [ "$S_WPA" = COMPLETED ] && [ -n "$S_BSSID" ] &&
				[ "$S_BSSID" != "$LAST_BSSID" ]; then
				[ -n "$LAST_BSSID" ] &&
					log_event roam "смена AP: $LAST_BSSID → $S_BSSID, обновляю DHCP"
				LAST_BSSID=$S_BSSID
				NEED_DHCP=1
			fi
		else
			CTRL_BAD_SINCE=$([ "$CTRL_BAD_SINCE" -eq 0 ] && echo "$NOW" || echo "$CTRL_BAD_SINCE")
			S_ERR="wpa_supplicant без control socket"
			if [ $((NOW - CTRL_BAD_SINCE)) -ge "$CTRL_RESTART" ] &&
				[ $((NOW - LAST_SUPP_RESTART)) -ge 600 ] && [ -n "$SUPP_PIDS" ]; then
				log_event supprestart "перезапуск wpa_supplicant: control socket не отвечает"
				kill -TERM $SUPP_PIDS 2>/dev/null
				sleep 2
				if pidof wpa_supplicant >/dev/null 2>&1; then
					log_event suppstuck "wpa_supplicant не завершился по TERM"
				else
					start_supplicant
					log_event supp "wpa_supplicant запущен заново"
				fi
				LAST_SUPP_RESTART=$NOW
				CTRL_BAD_SINCE=$NOW
			fi
		fi

		# (c) association recovery, rate-limited per reason
		if [ "$CTRL_OK" -eq 1 ]; then
			need_fix=0
			case "$S_WPA" in
			SCANNING | INACTIVE | DISCONNECTED) need_fix=1 ;;
			esac
			if [ "$need_fix" -eq 0 ] && [ "$S_WPA" != COMPLETED ]; then
				wpa_ctl list_networks | grep -q 'TEMP-DISABLED' && need_fix=1
			fi
			[ "$need_fix" -eq 1 ] && [ "$BUSY" -eq 0 ] && fix_assoc
		fi
	fi

	# (d/e) IPv4 and default route
	S_IP=
	S_GW=
	ROUTE=0
	if [ "$S_IFACE_UP" -eq 1 ]; then
		S_IP=$(ipv4_addr)
		if [ "$S_WPA" = COMPLETED ] && [ "$NEED_DHCP" -eq 1 ]; then
			# New network: drop the previous lease/route and ask again.
			if [ -n "$S_IP" ]; then
				ip addr flush dev "$IFACE" 2>/dev/null
				S_IP=
				log_event roam "старый адрес сброшен после смены сети"
			fi
			run_dhcp 4 0 ip
			S_IP=$(ipv4_addr)
			NEED_DHCP=0
			[ -n "$S_IP" ] && log_event ip "IPv4 получен: $S_IP"
		elif [ "$S_WPA" = COMPLETED ] && [ -z "$S_IP" ]; then
			run_dhcp 4 "$DHCP_MIN" ip
			S_IP=$(ipv4_addr)
			[ -n "$S_IP" ] && log_event ip "IPv4 получен: $S_IP"
		fi
		if [ -n "$S_IP" ]; then
			line=$(route_via_iface)
			if [ -z "$line" ]; then
				if rndis_default; then
					: # RNDIS owns the default route, do not fight it
				elif [ $((NOW - LAST_RENEW_TS)) -ge "$DHCP_MIN" ]; then
					LAST_RENEW_TS=$NOW
					run_dhcp 3 "$DHCP_MIN" renew
					line=$(route_via_iface)
				fi
			fi
			if [ -n "$line" ]; then
				ROUTE=1
				S_GW=$(printf '%s\n' "$line" | sed -n 's/^default via \([0-9][0-9.]*\).*/\1/p')
				[ -n "$S_GW" ] || S_GW=direct
			fi
		fi
	fi

	# DNS: configured resolver for the current lease (not a live query)
	S_DNS_OK=0
	S_DNS=$(sed -n 's/^nameserver[[:space:]]*//p' /etc/resolv.conf 2>/dev/null | head -n1)
	if [ -n "$S_IP" ] && [ -n "$S_DNS" ]; then
		S_DNS_OK=1
	fi

	S_RSSI=
	if [ "$S_WPA" = COMPLETED ]; then
		S_RSSI=$(awk -v i="$IFACE:" '$1 == i { v = $4; sub(/\.$/, "", v); print int(v); exit }' \
			/proc/net/wireless 2>/dev/null)
		# The stock wlan.ko reports all-zero counters in /proc/net/wireless;
		# treat 0 as "unknown" so the UI does not show a fake 0 dBm.
		[ "$S_RSSI" = 0 ] && S_RSSI=
	fi

	# error priority: interface > control > address > route > DNS
	if [ -z "$S_ERR" ] && [ "$S_IFACE_UP" -eq 0 ]; then
		S_ERR="нет $IFACE"
	fi
	if [ -z "$S_ERR" ] && [ "$CTRL_OK" -eq 0 ] && [ "$S_IFACE_UP" -eq 1 ]; then
		S_ERR="wpa_supplicant без control socket"
	fi
	if [ -z "$S_ERR" ] && [ "$S_WPA" = COMPLETED ] && [ -z "$S_IP" ]; then
		S_ERR="нет IPv4 после DHCP"
	fi
	if [ -z "$S_ERR" ] && [ -n "$S_IP" ] && [ "$ROUTE" -eq 0 ] && ! rndis_default; then
		S_ERR="нет default route через $IFACE"
	fi
	if [ -z "$S_ERR" ] && [ -n "$S_IP" ] && [ -z "$S_DNS" ]; then
		S_ERR="нет nameserver в /etc/resolv.conf"
	fi

	stage="$S_IFACE_UP|$S_WPA|$S_IP|$ROUTE|$S_DNS_OK"
	if [ "$stage" != "$LAST_STAGE" ]; then
		LAST_STAGE=$stage
		LAST_CHANGE=$NOW
		log_event stage "state: iface=$S_IFACE_UP wpa=${S_WPA:-none} ip=${S_IP:-none} route=$ROUTE dns=$S_DNS_OK"
	fi
	S_CHANGE=$LAST_CHANGE

	write_state

	i=0
	while [ "$STOP" -eq 0 ] && [ "$i" -lt "$INTERVAL" ]; do
		sleep 1
		i=$((i + 1))
	done
done

cleanup
exit 0
