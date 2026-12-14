#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for reduxos-led: a fake /sys (power_supply battery + usb, gpio-leds green:power and red:status) and the
# settings store. Checks the stock rules (allen_my_led_poll: green on USB power or charging, red at 1-4 % or at 0 % with
# the battery at or below 3469 mV, LED left alone with no battery), the fixed colours, led.lowbattery, and the sleep
# hook. No root, no device. Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
RUN=$HERE/image/rootfs/usr/local/sbin/reduxos-led
HOOK=$HERE/image/rootfs/usr/lib/systemd/system-sleep/reduxos-led
export REDUX_LED=$RUN
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
export REDUXOS_ROOT=$T/r
B=$T/r/sys/class/power_supply/axp20x-battery; U=$T/r/sys/class/power_supply/axp20x-usb
mk() {   # $1 capacity, $2 voltage uV, $3 status, $4 usb online
	rm -rf "$T/r"; mkdir -p "$B" "$U" "$T/r/sys/class/leds/green:power" "$T/r/sys/class/leds/red:status" "$T/r/var/lib/reduxos" "$T/r/run"
	echo Battery > "$B/type"; echo 1 > "$B/present"; echo "$1" > "$B/capacity"; echo "$2" > "$B/voltage_now"; echo "$3" > "$B/status"
	echo USB > "$U/type"; echo "$4" > "$U/online"
	echo 1 > "$T/r/sys/class/leds/green:power/brightness"; echo 0 > "$T/r/sys/class/leds/red:status/brightness"
}
led() { echo "$(cat "$T/r/sys/class/leds/green:power/brightness")$(cat "$T/r/sys/class/leds/red:status/brightness")"; }   # GR
set_() { echo "$1=$2" >> "$T/r/var/lib/reduxos/settings.cfg"; }
for sh in sh bash; do
	echo "== $sh"
	mk 50 3800000 Discharging 0; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "50 % on battery: green" || bad "50%" "$(led)"
	mk 4 3600000 Discharging 0; $sh "$RUN" once; [ "$(led)" = 01 ] && ok "4 % on battery: red (stock)" || bad "4%" "$(led)"
	mk 5 3600000 Discharging 0; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "5 % on battery: green (stock)" || bad "5%" "$(led)"
	mk 0 3400000 Discharging 0; $sh "$RUN" once; [ "$(led)" = 01 ] && ok "0 % at 3400 mV: red" || bad "0% low mv" "$(led)"
	mk 0 3600000 Discharging 0; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "0 % at 3600 mV: green (gauge not ready)" || bad "0% high mv" "$(led)"
	mk 0 9000000 Discharging 0; $sh "$RUN" once; [ "$(led)" = 01 ] && ok "0 % with a bad voltage reading: red (stock counts it as 0 mV)" || bad "0% bad mv" "$(led)"
	mk 3 3600000 Discharging 1; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "3 % on USB power: green" || bad "usb" "$(led)"
	mk 3 3600000 Charging 0; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "3 % charging: green" || bad "charging" "$(led)"
	mk 3 3600000 Discharging 0; echo 0 > "$B/present"; echo 0 > "$T/r/sys/class/leds/green:power/brightness"; $sh "$RUN" once
	[ "$(led)" = 00 ] && ok "no battery: LED left alone (stock)" || bad "no battery" "$(led)"
	mk 15 3700000 Discharging 0; set_ led.lowbattery 15; $sh "$RUN" once; [ "$(led)" = 01 ] && ok "led.lowbattery 15: red at 15 %" || bad "low 15" "$(led)"
	mk 2 3500000 Discharging 0; set_ led.lowbattery off; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "led.lowbattery off: no red" || bad "low off" "$(led)"
	mk 50 3800000 Discharging 0; set_ led.mode red; $sh "$RUN" once; [ "$(led)" = 01 ] && ok "led.mode red" || bad "mode red" "$(led)"
	set_ led.mode off; $sh "$RUN" once; [ "$(led)" = 00 ] && ok "led.mode off (last line wins)" || bad "mode off" "$(led)"
	set_ led.mode green; $sh "$RUN" once; [ "$(led)" = 10 ] && ok "led.mode green" || bad "mode green" "$(led)"
	mk 50 3800000 Discharging 0; $sh "$HOOK" pre suspend; [ "$(led)" = 10 ] && ok "sleep, led.sleep default on: LED stays" || bad "sleep on" "$(led)"
	set_ led.sleep off; $sh "$HOOK" pre suspend; [ "$(led)" = 00 ] && [ -e "$T/r/run/reduxos/led.asleep" ] && ok "sleep, led.sleep off: dark" || bad "sleep off" "$(led)"
	$sh "$RUN" once; [ "$(led)" = 00 ] && ok "poll while asleep leaves it dark" || bad "asleep poll" "$(led)"
	$sh "$HOOK" post suspend; [ "$(led)" = 10 ] && [ ! -e "$T/r/run/reduxos/led.asleep" ] && ok "resume: colour back" || bad "resume" "$(led)"
	mk 50 3800000 Discharging 0; REDUX_LED_INTERVAL=0.1 timeout 1 $sh "$RUN" run; [ $? = 124 ] && [ "$(led)" = 10 ] && ok "run loop keeps polling" || bad "run" ""
done
S=$HERE/image/rootfs/etc/systemd/system/reduxos-led.service
grep -q '^ExecStart=/usr/local/sbin/reduxos-led run$' "$S" && grep -q 'reduxos-led.service' "$HERE/image/build-image.sh" && ok "unit runs the loop and is enabled" || bad "unit" ""
grep -q 'LED_COLOR_ID_RED' "$HERE/kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts" && ok "DT names PI11 red" || bad "dt" ""
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
