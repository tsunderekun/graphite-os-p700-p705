#!/bin/sh
# session-run — the one graphical session, supervised by OpenRC.
#
# Installed as /usr/local/bin/session-run and started by /etc/init.d/session
# (session.initd). Replaces /etc/local.d/zz-mode.start, which used `exec`:
# that kept the `local` service in "starting" for the whole boot (and held the
# openrc lock), and there was nothing to stop or restart.
#
# Mode comes from GRAPHITE_SESSION_MODE (exported by the init script when it
# reads /etc/lgtest-mode), or from /etc/lgtest-mode here:
#   shell   -> session-shell    X :0 + graphite-shell; on any failure that
#                               script itself execs lp7player (it has its own
#                               restart-loop guard, /run/graphite-session.starts)
#   desktop -> session-desktop  X + openbox/tint2, developer mode
#   player  -> session-player   fb player, no X
#   other   -> player           (same as the old zz-mode.start)
#
# The pid OpenRC writes to /run/session.pid stays the session pid in every
# mode: shell mode `exec`s, so the pid never changes; desktop/player start
# their payload in the background and exit, so this script waits for the real
# anchor (Xorg or lp7player) instead of returning straight away. That keeps
# `rc-service session status|stop|restart` and `rc-status` honest.
#
# No automatic respawn on purpose: lp7player exits when the user powers off,
# and a supervisor would fight the shutdown or start another session on top of
# a half-dead X. If a respawn is ever wanted, use supervise-daemon with
# respawn_max in the init script (the kernel is 3.4 — supervise-daemon has a
# history of respawn loops there, see notes/SYSTEM-SERVICES.md).

LOG=/var/log/graphite-session.log

log() {
	printf 'session-run[%s] %s %s\n' "$$" "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >>"$LOG" 2>/dev/null
}

# First pid with this name; prints nothing when there is none.
pid_of() {
	_pids=$(pidof "$1" 2>/dev/null) || return 0
	set -- $_pids
	[ "$#" -gt 0 ] && printf '%s\n' "$1"
	return 0
}

# wait_for_anchor NAME [SECONDS] — wait for the process that actually lives as
# long as the session; return 0 once it appeared and then went away, 1 if it
# never appeared. Two consecutive misses are treated as "gone": `pidof` can
# blink while a process re-execs itself.
wait_for_anchor() {
	_anchor=$1
	_wait=${2:-20}
	_pid=
	_i=0
	while [ "$_i" -lt "$_wait" ]; do
		_pid=$(pid_of "$_anchor")
		[ -n "$_pid" ] && break
		sleep 1
		_i=$((_i + 1))
	done
	if [ -z "$_pid" ]; then
		log "anchor $_anchor did not appear within ${_wait}s"
		return 1
	fi
	log "anchor $_anchor pid $_pid"
	_missing=0
	while :; do
		sleep 2
		if [ -n "$(pid_of "$_anchor")" ]; then
			_missing=0
		else
			_missing=$((_missing + 1))
			if [ "$_missing" -ge 2 ]; then
				log "anchor $_anchor is gone"
				return 0
			fi
		fi
	done
}

# fb player: the fallback target of every mode, never starts X.
run_player() {
	if [ ! -x /usr/local/bin/session-player ]; then
		log "session-player missing; nothing to run"
		return 1
	fi
	log "starting session-player"
	/usr/local/bin/session-player </dev/null >>"$LOG" 2>&1
	_rc=$?
	[ "$_rc" -eq 0 ] || log "session-player rc=$_rc (fbset16 failed?)"
	wait_for_anchor lp7player 20
}

MODE=${GRAPHITE_SESSION_MODE:-}
if [ -z "$MODE" ]; then
	if [ -r /etc/lgtest-mode ]; then
		MODE=$(sed -n '1{s/[[:space:]]*$//;p;}' /etc/lgtest-mode 2>/dev/null)
	else
		# No file: shell, exactly like zz-mode.start's `|| echo shell`.
		MODE=shell
	fi
fi
# Empty or unknown value means player, as in zz-mode.start. X is never
# started for a stale or misspelled mode.
case "$MODE" in
shell | desktop | player) ;;
*)
	log "unknown mode '$MODE'; using player"
	MODE=player
	;;
esac
log "mode $MODE"

case "$MODE" in
shell)
	if [ ! -x /usr/local/bin/session-shell ]; then
		log "session-shell missing; falling back to player"
		run_player
		exit $?
	fi
	log "exec session-shell"
	# exec keeps the pid: /run/session.pid still names the session after
	# session-shell switches to lp7player on a failure.
	exec /usr/local/bin/session-shell </dev/null >>"$LOG" 2>&1
	;;
desktop)
	if [ ! -x /usr/local/bin/session-desktop ]; then
		log "session-desktop missing; falling back to player"
		run_player
		exit $?
	fi
	log "starting session-desktop"
	/usr/local/bin/session-desktop </dev/null >>"$LOG" 2>&1
	_rc=$?
	if [ "$_rc" -ne 0 ]; then
		log "session-desktop rc=$_rc; falling back to player"
		run_player
		exit $?
	fi
	# session-desktop exits right after spawning X; Xorg is the real anchor.
	if ! wait_for_anchor Xorg 25; then
		log "X did not come up; falling back to player"
		run_player
		exit $?
	fi
	exit 0
	;;
*)
	run_player
	exit $?
	;;
esac
