#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for redux-stop (quit hotkey) with real processes: a stand-in "redux-run" shell writes its pid file and runs
# a game that has a child, and one that ignores SIGTERM. Checks the game tree ends, redux-run itself survives and logs,
# a stale or foreign pid file does nothing, and the triggers cover every press order. No root, no device.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
STOP=$HERE/image/rootfs/usr/local/bin/redux-stop
T=$(mktemp -d); fail=0
cleanup() { pkill -KILL -f "$T/" 2>/dev/null; rm -rf "$T"; }; trap cleanup EXIT
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
export REDUX_RUN_PIDFILE=$T/redux-run.pid REDUX_STOP_GRACE=2
mkdir -p "$T/bin"
cat > "$T/bin/redux-run" <<'X'
#!/bin/bash
echo $$ > "$REDUX_RUN_PIDFILE"
"$@"
echo "exit $?" > "$REDUX_RUN_PIDFILE.done"; rm -f "$REDUX_RUN_PIDFILE"
X
cat > "$T/bin/game" <<'X'
#!/bin/bash
[ "${1:-}" = stubborn ] && trap '' TERM
sleep 300 & sleep 300 & wait
X
chmod +x "$T/bin/"*
wait_gone() { for _ in $(seq 1 40); do [ -e "$REDUX_RUN_PIDFILE.done" ] && return 0; sleep 0.2; done; return 1; }
for mode in normal stubborn; do
	rm -f "$REDUX_RUN_PIDFILE.done"
	"$T/bin/redux-run" "$T/bin/game" $([ $mode = stubborn ] && echo stubborn) & rr=$!
	for _ in $(seq 1 20); do [ -s "$REDUX_RUN_PIDFILE" ] && break; sleep 0.1; done; sleep 0.3
	n=$(pgrep -f "sleep 300" | wc -l)
	sh "$STOP"
	sleep 0.3; if wait_gone && [ "$(pgrep -f "$T/bin/game" | wc -l)" = 0 ] && [ "$(pgrep -f "sleep 300" | wc -l)" = 0 ]; then ok "$mode game ended ($n sleeps), redux-run logged its exit"; else bad "$mode" "still running"; fi
	wait $rr 2>/dev/null
done
pkill -f 'sleep 300' 2>/dev/null
sleep 300 & other=$!; echo $other > "$REDUX_RUN_PIDFILE"
sh "$STOP"; kill -0 $other 2>/dev/null && ok "pid file naming a non-redux-run process: nothing killed" || bad "foreign pid" "killed"
kill $other 2>/dev/null
echo 999999 > "$REDUX_RUN_PIDFILE"; sh "$STOP"; [ $? = 0 ] && ok "stale pid: no-op" || bad "stale" ""
rm -f "$REDUX_RUN_PIDFILE"; sh "$STOP"; [ $? = 0 ] && ok "nothing running: no-op" || bad "none" ""
Q=$HERE/image/rootfs/etc/triggerhappy/triggers.d/reduxos-quit.conf
for k in BTN_TL BTN_SELECT BTN_START; do
	grep -qE "^$k\+[A-Z_]+\+[A-Z_]+ +1 +/usr/local/bin/redux-stop$" "$Q" || bad "trigger for $k last" "missing"
done; ok "quit trigger for each press order"
grep -q 'redux-run.pid' "$HERE/image/rootfs/usr/local/bin/redux-run" && ok "redux-run writes its pid file" || bad "redux-run pid" ""
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
