#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for /etc/default/reduxos-portmaster: gl4es must be pointed at the DRM card that has a connector
# (the display), not at a render-only GPU card that happens to be card0. Fake sysfs trees, no root. Exit 0 = pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd); ENVF=$HERE/image/rootfs/etc/default/reduxos-portmaster
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
card() { mkdir -p "$T/$1/class/drm/$2"; [ -z "${3:-}" ] || echo connected > "$T/$1/class/drm/$2/status"; }
get() { (unset LIBGL_DRMCARD PATH_SAVED; REDUX_SYS=$T/$1; . "$ENVF"; echo "${LIBGL_DRMCARD:-unset}|$PM_CAN_MOUNT|${PATH%%:*}"); }
# GPU probed first: card0 = panfrost (no connectors), card1 = sun4i-drm with the DPI panel
card a card0; card a renderD128; card a card1; card a card1-DPI-1 s
o=$(get a); [ "${o%%|*}" = /dev/dri/card1 ] && ok "GPU is card0, panel on card1 -> card1" || bad gpu-first "$o"
# display probed first
card b card0; card b card0-DPI-1 s; card b card1
o=$(get b); [ "${o%%|*}" = /dev/dri/card0 ] && ok "panel on card0 -> card0" || bad disp-first "$o"
# panel + HDMI: first connector wins (both on the display card anyway)
card c card0; card c card1; card c card1-DPI-1 s; card c card1-HDMI-A-1 s
o=$(get c); [ "${o%%|*}" = /dev/dri/card1 ] && ok "panel + HDMI -> display card" || bad hdmi "$o"
# no DRM at all (QEMU): leave gl4es on its default
mkdir -p "$T/d/class/drm"
o=$(get d); [ "${o%%|*}" = unset ] && ok "no connector -> LIBGL_DRMCARD unset" || bad none "$o"
case "$o" in *"|N|/usr/local/libexec/reduxos-pm-bin") ok "PM_CAN_MOUNT=N and pm-bin first in PATH kept";; *) bad keep "$o";; esac
# mod file: the CFW_NAME PortMaster derives on ReduxOS is Ubuntu's NAME (device_info.txt reads OS_NAME, NAME, ID)
M=$HERE/image/portmaster/mod_Ubuntu.txt
o=$(DISPLAY_WIDTH=720 DISPLAY_HEIGHT=480 bash -c ". '$M'; echo \"\$GODOT_OPTS|\$PM_CAN_MOUNT\"")
[ "$o" = "--resolution 720x480 -f|N" ] && ok "mod_Ubuntu.txt: Godot full screen at the panel mode, PM_CAN_MOUNT=N" || bad mod "$o"
# stick count: the merged pad with ABS_X/Y/RX/RY makes it two sticks (device_info.txt can count one, see mod file)
pad() { mkdir -p "$T/$1/class/input/input7/capabilities"; echo "$2" > "$T/$1/class/input/input7/name"; echo "$3" > "$T/$1/class/input/input7/capabilities/abs"; }
caps() { REDUX_SYS=$T/$1 DEVICE_CAPABILITIES="$2" ANALOG_STICKS=1 bash -c ". '$M'; echo \"\$ANALOG_STICKS|\$DEVICE_CAPABILITIES\""; }
pad e "ReduxOS Gamepad" 1b
o=$(caps e "power analog_0 analog_1"); [ "$o" = "2|power analog_0 analog_1 analog_1 analog_2" ] && ok "merged pad -> ANALOG_STICKS=2, analog_2 added" || bad sticks "$o"
o=$(caps e "analog_0 analog_1 analog_2"); [ "$o" = "2|analog_0 analog_1 analog_2" ] && ok "analog_2 already there -> unchanged" || bad sticks2 "$o"
pad f "ReduxOS Gamepad" 3
o=$(caps f "analog_0 analog_1"); [ "$o" = "1|analog_0 analog_1" ] && ok "pad with one stick -> unchanged" || bad one "$o"
pad g "gpio-keys-gamepad" 0
o=$(caps g "analog_0 analog_1"); [ "$o" = "1|analog_0 analog_1" ] && ok "no merged pad -> unchanged" || bad none-pad "$o"
[ $fail = 0 ] && echo "PASS" || echo "FAILED"
exit $fail
