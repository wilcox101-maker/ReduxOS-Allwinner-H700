#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for redux-brightness and the Menu + Vol triggers: a fake backlight dir and state file. Checks the menu's
# 1-20 scale and raw mapping (frontend/src/brightness.c), clamping, bad input, a missing or junk state file, and that
# the triggerhappy files name the right keys, modifiers and user. No root, no device. Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
RUN=$HERE/image/rootfs/usr/local/bin/redux-brightness
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
export REDUX_BRIGHTNESS_STATE=$T/state/brightness REDUX_BACKLIGHT=$T/bl
mk() { rm -rf "$T/bl" "$T/state"; mkdir -p "$T/bl"; echo 255 > "$T/bl/max_brightness"; echo 50 > "$T/bl/brightness"
       [ $# -gt 0 ] && { mkdir -p "$T/state"; printf '%s' "$1" > "$REDUX_BRIGHTNESS_STATE"; }; return 0; }
chk() { # name, expected level, expected raw
	local l r; l=$(cat "$REDUX_BRIGHTNESS_STATE" 2>/dev/null); r=$(cat "$T/bl/brightness")
	[ "$l" = "$2" ] && [ "$r" = "$3" ] && ok "$1" || bad "$1" "level=$l raw=$r, want $2/$3"
}
for sh in sh bash; do
	echo "== $sh"
	mk;        $sh "$RUN" up;   chk "no state: up from default 5"          6 78
	mk 5;      $sh "$RUN" down; chk "down 5 -> 4"                          4 53
	mk 1;      $sh "$RUN" down; chk "floor at 1 (raw 16, never 0)"         1 16
	mk 20;     $sh "$RUN" up;   chk "ceiling at 20 (raw 255)"              20 255
	mk 7;      $sh "$RUN" set 012; chk "set with leading zero"             12 154
	mk 7;      $sh "$RUN" set 99999999999999999999; chk "set huge clamps" 20 255
	mk 'junk'; $sh "$RUN" up;   chk "junk state = default"                 6 78
	mk 0099;   $sh "$RUN" restore; [ "$(cat "$T/bl/brightness")" = 255 ] && ok "restore clamps 99 to 20" || bad "restore" "$(cat "$T/bl/brightness")"
	mk 9;      [ "$($sh "$RUN" get)" = 9 ] && ok "get" || bad "get" "$($sh "$RUN" get)"
	mk 9;      $sh "$RUN" set x 2>/dev/null; rc=$?; [ $rc = 2 ] && [ "$(cat "$T/bl/brightness")" = 50 ] && ok "bad set refused, nothing written" || bad "bad set" "rc=$rc"
	mk 9;      $sh "$RUN" 2>/dev/null; [ $? = 2 ] && ok "no verb = usage" || bad "no verb" "rc"
	mk 9; echo 100 > "$T/bl/max_brightness"; $sh "$RUN" up; chk "raw clamped to max_brightness" 10 100
done
TR=$HERE/image/rootfs/etc/triggerhappy/triggers.d
n=$(grep -cE '^KEY_VOLUME(UP|DOWN)\+BTN_MODE +[12] +/usr/local/bin/redux-brightness (up|down)$' "$TR/reduxos-brightness.conf")
[ "$n" = 4 ] && ok "Menu + Vol triggers (4 lines)" || bad "brightness triggers" "$n lines"
grep -qE '^KEY_VOLUMEUP +1 +/usr/local/sbin/reduxos-vol.sh up$' "$TR/reduxos-volume.conf" && ok "plain Vol still volume" || bad "volume triggers" "missing"
D=$HERE/image/rootfs/etc/systemd/system/triggerhappy.service.d/60-reduxos-player.conf
grep -q '^ExecStart=$' "$D" && grep -q -- '--user player ' "$D" && ! grep -v "^#" "$D" | grep -q -- "--user nobody" && ok "thd drops to player" || bad "thd drop-in" "user"
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
