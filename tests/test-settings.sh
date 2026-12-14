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
	echo 0 > "$T/r/sys/devices/system/cpu/cpufreq/boost"
	for i in 0 1 2 3; do mkdir -p "$T/r/sys/devices/system/cpu/cpu$i"; [ $i = 0 ] || echo 1 > "$T/r/sys/devices/system/cpu/cpu$i/online"; done
	for i in 0 1 2; do r=$T/r/sys/class/rfkill/rfkill$i; mkdir -p "$r"; echo 0 > "$r/soft"; done
	echo wlan > "$T/r/sys/class/rfkill/rfkill0/type"; echo bluetooth > "$T/r/sys/class/rfkill/rfkill1/type"; echo wwan > "$T/r/sys/class/rfkill/rfkill2/type"
	g=$T/r/sys/class/devfreq/1800000.gpu; mkdir -p "$g"; echo "420000000 456000000 504000000 552000000 600000000 648000000 " > "$g/available_frequencies"; echo 648000000 > "$g/max_freq"
	mkdir -p "$T/r/usr/share/zoneinfo/America" "$T/r/etc" "$T/r/run" "$T/r/var/lib"
	printf 'TZif2...' > "$T/r/usr/share/zoneinfo/UTC"; printf 'TZif2...' > "$T/r/usr/share/zoneinfo/America/New_York"
	printf '# c\nUS\t+1\tAmerica/New_York\nXX\t+0\tMars/Base\n' > "$T/r/usr/share/zoneinfo/zone1970.tab"
}
gov() { cat "$T/r/sys/devices/system/cpu/cpufreq/policy$1/scaling_governor"; }
cfg() { cat "$T/r/var/lib/reduxos/settings.cfg" 2>/dev/null; }
DROP=$T/r/run/systemd/sleep.conf.d/60-reduxos.conf
cat > "$T/systemctl" <<'SC'
#!/bin/sh
# stand-in: state in $U/<unit>.en / .act; writes logged to sc.log
D=$(dirname "$0")/units; L=$(dirname "$0")/sc.log
[ "$1" = -q ] && shift; [ "$1" = --no-block ] && shift
cmd=$1; shift; [ "${1:-}" = -q ] && shift
for u in "$@"; do case $cmd in
	is-enabled) [ -e "$D/$u.en" ] || exit 1 ;;  is-active) [ -e "$D/$u.act" ] || exit 1 ;;
	enable) touch "$D/$u.en"; echo "enable $u" >> "$L" ;;  disable) rm -f "$D/$u.en"; echo "disable $u" >> "$L" ;;
	start) touch "$D/$u.act"; echo "start $u" >> "$L" ;;   stop) rm -f "$D/$u.act"; echo "stop $u" >> "$L" ;;
	*) exit 2 ;;
esac; done
SC
chmod +x "$T/systemctl"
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
	$sh "$RUN" set system.suspendmode mem 2>/dev/null; [ $? = 2 ] && ok "mem refused (the name is deep)" || bad "mem" "accepted"
	$sh "$RUN" set system.suspendmode deep 2>/dev/null; [ $? = 2 ] && ok "deep refused when the kernel lacks it" || bad "deep" "accepted"
	M=$T/r/sys/power/mem_sleep; mk; mkdir -p "$T/r/sys/power"; echo 's2idle [deep]' > "$M"
	$sh "$RUN" apply; [ "$(cat "$M")" = s2idle ] && ok "default writes s2idle over the kernel's deep" || bad "default" "$(cat "$M")"
	echo 's2idle [deep]' > "$M"; [ "$($sh "$RUN" choices system.suspendmode | tr '\n' ' ')" = "s2idle deep off " ] && ok "deep listed when offered" || bad "choices" ""
	echo 's2idle [deep]' > "$M"; $sh "$RUN" set system.suspendmode s2idle; echo '[s2idle] deep' > "$M"
	$sh "$RUN" set system.suspendmode deep; [ "$(cat "$M")" = deep ] && [ "$(cfg)" = system.suspendmode=deep ] && ok "deep set" || bad "deep" "$(cat "$M") / $(cfg)"
	echo '[s2idle] deep' > "$M"; $sh "$RUN" apply; [ "$(cat "$M")" = deep ] && ok "deep re-applied at boot" || bad "deep apply" "$(cat "$M")"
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
	B=$T/r/sys/devices/system/cpu/cpufreq/boost
	mk; $sh "$RUN" set system.turbo on; [ "$(cat "$B")" = 1 ] && ok "turbo on -> boost 1" || bad "turbo" "$(cat "$B")"
	$sh "$RUN" unset system.turbo; [ "$(cat "$B")" = 0 ] && ok "turbo unset -> boost 0" || bad "turbo unset" ""
	rm "$B"; $sh "$RUN" set system.turbo on 2>/dev/null; [ $? = 2 ] && ok "turbo refused without boost file" || bad "turbo no boost" ""
	mk; [ "$($sh "$RUN" choices system.timezone | tr '\n' ' ')" = "America/New_York UTC " ] && ok "timezone choices = valid zones only" || bad "tz choices" "$($sh "$RUN" choices system.timezone | tr '\n' ' ')"
	[ "$($sh "$RUN" choices system.gpumaxfreq | tail -n 1)" = 648000000 ] && [ "$($sh "$RUN" choices system.cpugovernor | wc -l)" = 6 ] && [ "$($sh "$RUN" choices system.threads | tr '\n' ' ')" = "1 2 3 4 " ] && ok "gpu/governor choices" || bad "choices" ""
	# request path: the player writes KEY=VALUE; root checks it like set
	Q=$T/r/run/reduxos/request; S=$T/r/run/reduxos/setting.status; mkdir -p "$Q"
	echo system.cpugovernor=powersave > "$Q/setting"; $sh "$RUN" request
	[ "$(gov 0)" = powersave ] && [ ! -e "$Q/setting" ] && grep -q ' ok system.cpugovernor$' "$S" && ok "request applied, file consumed, status ok" || bad "request" "$(cat "$S")"
	echo 'system.cpugovernor=$(reboot)' > "$Q/setting"; $sh "$RUN" request
	[ "$(gov 0)" = powersave ] && grep -q ' refused system.cpugovernor$' "$S" && ! grep -q reboot "$S" && ok "bad request refused, input not echoed" || bad "bad request" "$(cat "$S")"
	echo 'secret-junk' > "$T/r/secret"; ln -s "$T/r/secret" "$Q/setting"; $sh "$RUN" request
	[ -e "$T/r/secret" ] && grep -q ' refused$' "$S" && ! grep -q junk "$S" && [ ! -e "$Q/setting" ] && ok "symlink request refused, target untouched" || bad "symlink" "$(cat "$S")"
	head -c 400 /dev/zero | tr '\0' a > "$Q/setting"; $sh "$RUN" request; grep -q ' refused$' "$S" && ok "oversized request refused" || bad "big" ""
	echo 'system.turbo=' > "$Q/setting"; $sh "$RUN" request; grep -q ' ok system.turbo$' "$S" && ok "KEY= resets" || bad "reset req" "$(cat "$S")"
	echo 'system.hostname=x' > "$Q/setting"; $sh "$RUN" request; grep -q ' refused$' "$S" && ok "unknown key request refused" || bad "unknown req" ""
	rm -f "$S"; $sh "$RUN" request; [ ! -e "$S" ] && ok "no request = no-op" || bad "noop" ""
	on() { local o=""; for i in 1 2 3; do o="$o$(cat "$T/r/sys/devices/system/cpu/cpu$i/online")"; done; echo "$o"; }
	mk; $sh "$RUN" set system.threads 2; [ "$(on)" = 100 ] && ok "threads 2: cpu1 on, cpu2-3 off, cpu0 untouched" || bad "threads" "$(on)"
	$sh "$RUN" set system.threads 5 2>/dev/null; [ $? = 2 ] && [ "$(on)" = 100 ] && ok "threads above core count refused" || bad "threads 5" ""
	$sh "$RUN" set system.threads 0 2>/dev/null; [ $? = 2 ] && ok "threads 0 refused" || bad "threads 0" ""
	$sh "$RUN" unset system.threads; [ "$(on)" = 111 ] && ok "threads unset: all online" || bad "threads unset" "$(on)"
	rf() { cat "$T/r/sys/class/rfkill/rfkill$1/soft"; }
	mk; $sh "$RUN" set wifi.enabled off; [ "$(rf 0)$(rf 1)$(rf 2)" = 100 ] && ok "wifi off blocks only wlan" || bad "wifi off" "$(rf 0)$(rf 1)$(rf 2)"
	$sh "$RUN" set bluetooth.enabled off; [ "$(rf 0)$(rf 1)$(rf 2)" = 110 ] && ok "bt off blocks only bluetooth" || bad "bt off" ""
	echo 0 > "$T/r/sys/class/rfkill/rfkill1/soft"; $sh "$RUN" apply-rfkill; [ "$(rf 1)" = 1 ] && ok "apply-rfkill re-blocks a new hci switch" || bad "apply-rfkill" ""
	$sh "$RUN" set wifi.enabled maybe 2>/dev/null; [ $? = 2 ] && ok "wifi value checked" || bad "wifi maybe" ""
	$sh "$RUN" unset wifi.enabled; [ "$(rf 0)" = 0 ] && ok "wifi unset: on" || bad "wifi unset" ""
	mk; $sh "$RUN" set system.hostname x 2>/dev/null; [ $? = 2 ] && ok "unknown key refused" || bad "unknown key" ""
	mk; $sh "$RUN" set led.mode red && $sh "$RUN" set led.lowbattery 15 && $sh "$RUN" set led.sleep off
	[ "$(cfg | tr '\n' ' ')" = "led.mode=red led.lowbattery=15 led.sleep=off " ] && ok "led keys stored" || bad "led keys" "$(cfg)"
	$sh "$RUN" set led.mode blue 2>/dev/null; r1=$?; $sh "$RUN" set led.lowbattery 3 2>/dev/null; r2=$?
	[ "$r1$r2" = 22 ] && [ "$($sh "$RUN" get led.mode)" = red ] && ok "led values checked" || bad "led bad values" "$r1$r2"
	[ "$($sh "$RUN" choices led.lowbattery | head -n 1)" = 4 ] && ok "led.lowbattery choices start at stock 4" || bad "led choices" ""
	# ssh.enabled: a stand-in systemctl keeps enabled/active state as files and logs every write
	U=$T/units; export REDUXOS_SYSTEMCTL=$T/systemctl
	ul() { for u in ssh.socket ssh.service; do printf '%s:%s%s ' "$u" "$([ -e "$U/$u.en" ] && echo E || echo -)" "$([ -e "$U/$u.act" ] && echo A || echo -)"; done; }
	mk; rm -rf "$U"; mkdir -p "$U"; : > "$T/sc.log"
	$sh "$RUN" set ssh.enabled on 2>"$T/err"; [ "$(ul)" = "ssh.socket:EA ssh.service:-- " ] && grep -q 'no key is installed' "$T/err" && ok "ssh on: socket enabled + started, warns with no key" || bad "ssh on" "$(ul) / $(cat "$T/err")"
	mkdir -p "$T/r/home/redux/.ssh"; echo 'ssh-ed25519 AAAA test' > "$T/r/home/redux/.ssh/authorized_keys"; : > "$T/sc.log"
	$sh "$RUN" apply 2>"$T/err"; [ ! -s "$T/sc.log" ] && ! grep -q 'no key' "$T/err" && ok "ssh on again at boot: no writes, no warning with a key" || bad "ssh idempotent" "$(cat "$T/sc.log")"
	touch "$U/ssh.service.act"; $sh "$RUN" set ssh.enabled off; [ "$(ul)" = "ssh.socket:-- ssh.service:-- " ] && ok "ssh off: socket and service disabled and stopped" || bad "ssh off" "$(ul)"
	touch "$U/ssh.socket.en" "$U/ssh.socket.act"; : > "$T/sc.log"; $sh "$RUN" unset ssh.enabled; $sh "$RUN" apply
	[ "$(ul)" = "ssh.socket:EA ssh.service:-- " ] && [ ! -s "$T/sc.log" ] && ok "ssh unset: first boot's state kept" || bad "ssh unset" "$(ul) $(cat "$T/sc.log")"
	$sh "$RUN" set ssh.enabled yes 2>/dev/null; [ $? = 2 ] && ok "ssh value checked" || bad "ssh yes" ""
	mkdir -p "$Q"; echo ssh.enabled=off > "$Q/setting"
	$sh "$RUN" request; [ "$(ul)" = "ssh.socket:-- ssh.service:-- " ] && grep -q ' ok ssh.enabled$' "$T/r/run/reduxos/setting.status" && ok "menu request switches SSH off" || bad "ssh request" "$(ul)"
	# samba.enabled: default off; on starts smbd and warns until the player has a Samba password
	sl() { printf '%s%s' "$([ -e "$U/smbd.service.en" ] && echo E || echo -)" "$([ -e "$U/smbd.service.act" ] && echo A || echo -)"; }
	printf '#!/bin/sh\n[ -e "%s/pdb" ] && echo "player:1001:"\nexit 0\n' "$T" > "$T/pdbedit"; chmod +x "$T/pdbedit"; export REDUXOS_PDBEDIT=$T/pdbedit
	mk; rm -rf "$U" "$T/pdb"; mkdir -p "$U"; touch "$U/smbd.service.en" "$U/smbd.service.act"
	$sh "$RUN" apply 2>/dev/null; [ "$(sl)" = -- ] && ok "samba not set: smbd kept off at boot" || bad "samba default" "$(sl)"
	$sh "$RUN" set samba.enabled on 2>"$T/err"; [ "$(sl)" = EA ] && grep -q 'no Samba password' "$T/err" && ok "samba on: smbd enabled + started, warns without a password" || bad "samba on" "$(sl) $(cat "$T/err")"
	touch "$T/pdb"; $sh "$RUN" apply 2>"$T/err"; [ "$(sl)" = EA ] && ! grep -q 'Samba password' "$T/err" && ok "samba on with a password: no warning" || bad "samba pw" "$(cat "$T/err")"
	mkdir -p "$Q"; echo samba.enabled=off > "$Q/setting"; $sh "$RUN" request; [ "$(sl)" = -- ] && ok "menu request switches sharing off" || bad "samba req" "$(sl)"
	$sh "$RUN" set samba.enabled guest 2>/dev/null; [ $? = 2 ] && ok "samba value checked" || bad "samba guest" ""
	unset REDUXOS_SYSTEMCTL REDUXOS_PDBEDIT
	[ "$($sh "$RUN" list | wc -l)" = 13 ] && ok "list shows 13 keys" || bad "list" ""
done
U=$HERE/image/rootfs/etc/systemd/system/reduxos-settings.service
grep -q '^ExecStart=/usr/local/sbin/reduxos-settings apply$' "$U" && grep -q 'reduxos-settings.service' "$HERE/image/build-image.sh" && ok "unit runs apply and is enabled" || bad "unit" ""
PU=$HERE/image/rootfs/etc/systemd/system/reduxos-settings-request.path
grep -q '^PathExists=/run/reduxos/request/setting$' "$PU" && grep -q 'reduxos-settings-request.path' "$HERE/image/build-image.sh" && grep -q '^ExecStart=/usr/local/sbin/reduxos-settings request$' "${PU%.path}.service" && ok "request .path unit enabled, runs request" || bad "request unit" ""
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
