#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for reduxos-settings: a fake root (cpufreq policies, zoneinfo, /etc, /run, /var). Checks each key's
# allowlist, that refused values are neither stored nor applied, apply at boot, unset/defaults, and that a hand-edited
# bad line in the store is ignored. No root, no device. Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
RUN=$HERE/image/rootfs/usr/local/sbin/reduxos-settings
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
export REDUXOS_ROOT=$T/r
mk() {
	rm -rf "$T/r"; for p in 0 4; do d=$T/r/sys/devices/system/cpu/cpufreq/policy$p; mkdir -p "$d"
		echo "conservative ondemand userspace powersave performance schedutil" > "$d/scaling_available_governors"
		echo schedutil > "$d/scaling_governor"; done
	g=$T/r/sys/class/devfreq/1800000.gpu; mkdir -p "$g"; echo "420000000 456000000 504000000 552000000 600000000 648000000 " > "$g/available_frequencies"; echo 648000000 > "$g/max_freq"
	mkdir -p "$T/r/usr/share/zoneinfo/America" "$T/r/etc" "$T/r/run" "$T/r/var/lib"
	printf 'TZif2...' > "$T/r/usr/share/zoneinfo/UTC"; printf 'TZif2...' > "$T/r/usr/share/zoneinfo/America/New_York"
	printf 'nope' > "$T/r/usr/share/zoneinfo/zone1970.tab"
}
gov() { cat "$T/r/sys/devices/system/cpu/cpufreq/policy$1/scaling_governor"; }
cfg() { cat "$T/r/var/lib/reduxos/settings.cfg" 2>/dev/null; }
DROP=$T/r/run/systemd/sleep.conf.d/60-reduxos.conf
for sh in sh bash; do
	echo "== $sh"
	mk; $sh "$RUN" set system.cpugovernor performance
	[ "$(gov 0)$(gov 4)" = performanceperformance ] && [ "$(cfg)" = system.cpugovernor=performance ] && ok "governor set on every policy" || bad "governor" "$(gov 0) $(gov 4) / $(cfg)"
	$sh "$RUN" set system.cpugovernor turbo 2>/dev/null; rc=$?
	[ $rc = 2 ] && [ "$(gov 0)" = performance ] && [ "$(cfg)" = system.cpugovernor=performance ] && ok "unlisted governor refused" || bad "bad governor" "rc=$rc"
	$sh "$RUN" set system.cpugovernor 'x;reboot' 2>/dev/null; [ $? = 2 ] && ok "governor with shell chars refused" || bad "shell chars" ""
	G=$T/r/sys/class/devfreq/1800000.gpu/max_freq
	mk; $sh "$RUN" set system.gpumaxfreq 600000000; [ "$(cat "$G")" = 600000000 ] && ok "GPU capped at 600 MHz" || bad "gpu cap" "$(cat "$G")"
	$sh "$RUN" set system.gpumaxfreq 700000000 2>/dev/null; [ $? = 2 ] && [ "$(cat "$G")" = 600000000 ] && ok "unlisted GPU freq refused" || bad "gpu bad" ""
	$sh "$RUN" unset system.gpumaxfreq; [ "$(cat "$G")" = 648000000 ] && ok "unset GPU -> top OPP" || bad "gpu unset" "$(cat "$G")"
	mk; $sh "$RUN" set system.suspendmode off
	grep -q '^AllowSuspend=no$' "$DROP" && ok "sleep off -> AllowSuspend=no in /run" || bad "sleep off" "no drop-in"
	$sh "$RUN" set system.suspendmode s2idle; [ ! -e "$DROP" ] && ok "s2idle removes the drop-in" || bad "s2idle" "drop-in left"
	$sh "$RUN" set system.suspendmode mem 2>/dev/null; [ $? = 2 ] && ok "mem refused (s2idle only)" || bad "mem" "accepted"
	mk; $sh "$RUN" set system.timezone America/New_York
	[ "$(readlink "$T/r/etc/localtime")" = /usr/share/zoneinfo/America/New_York ] && [ "$(cat "$T/r/etc/timezone")" = America/New_York ] && ok "timezone link + /etc/timezone" || bad "timezone" "$(readlink "$T/r/etc/localtime")"
	for z in ../../etc/passwd America/../UTC /UTC zone1970.tab Mars/Base ''; do
		$sh "$RUN" set system.timezone "$z" 2>/dev/null; [ $? = 2 ] || bad "timezone '$z'" "accepted"
	done; ok "bad zones refused (traversal, absolute, non-TZif, missing, empty)"
	$sh "$RUN" unset system.timezone; [ "$(readlink "$T/r/etc/localtime")" = /usr/share/zoneinfo/UTC ] && ! cfg | grep -q timezone && ok "unset -> UTC" || bad "unset tz" ""
	mk; mkdir -p "$T/r/var/lib/reduxos"; printf 'system.cpugovernor=powersave\nsystem.suspendmode=off\nsystem.timezone=America/New_York\n' > "$T/r/var/lib/reduxos/settings.cfg"
	$sh "$RUN" apply && [ "$(gov 4)" = powersave ] && [ -e "$DROP" ] && [ "$(cat "$T/r/etc/timezone")" = America/New_York ] && ok "apply at boot sets all three" || bad "apply" ""
	mk; mkdir -p "$T/r/var/lib/reduxos"; printf 'system.cpugovernor=$(reboot)\nsystem.timezone=../../../etc/shadow\n' > "$T/r/var/lib/reduxos/settings.cfg"
	$sh "$RUN" apply 2>/dev/null; [ "$(gov 0)" = schedutil ] && [ ! -e "$T/r/etc/localtime" ] && ok "hand-edited bad lines ignored, nothing written" || bad "bad store" "$(gov 0)"
	mk; $sh "$RUN" apply && [ ! -e "$T/r/etc/localtime" ] && [ "$(gov 0)" = schedutil ] && ok "empty store: apply changes nothing" || bad "empty apply" ""
	mk; $sh "$RUN" set system.hostname x 2>/dev/null; [ $? = 2 ] && ok "unknown key refused" || bad "unknown key" ""
	[ "$($sh "$RUN" list | wc -l)" = 4 ] && ok "list shows 4 keys" || bad "list" ""
done
U=$HERE/image/rootfs/etc/systemd/system/reduxos-settings.service
grep -q '^ExecStart=/usr/local/sbin/reduxos-settings apply$' "$U" && grep -q 'reduxos-settings.service' "$HERE/image/build-image.sh" && ok "unit runs apply and is enabled" || bad "unit" ""
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
