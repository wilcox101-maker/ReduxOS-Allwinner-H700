#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for reduxos-bt-start (RTL8821CS Bluetooth started once, after Wi-Fi is up): a fake sysfs tree, fake
# modprobe/ip/sleep. Checks the order (hci_uart only after wlan0 has IFF_UP, has associated or timed out, and has
# settled), that it starts exactly once, and the fallbacks. No root, no device. Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
RUN=$HERE/image/rootfs/usr/local/sbin/reduxos-bt-start
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }

# Fresh fake system: BT serdev node, wlan0 bound to rtw88_8821cs with the given flags (absent = no Wi-Fi).
mk() {
	rm -rf "$T/sys" "$T/log"; mkdir -p "$T/sys/bus/serial/devices/serial0-0/of_node" "$T/sys/bus/drivers/rtw88_8821cs"
	printf 'realtek,rtl8821cs-bt\0realtek,rtl8723bs-bt\0' > "$T/sys/bus/serial/devices/serial0-0/of_node/compatible"
	if [ -n "$1" ]; then
		mkdir -p "$T/sys/class/net/wlan0/wireless" "$T/sys/class/net/wlan0/device"
		ln -s ../../../../bus/drivers/rtw88_8821cs "$T/sys/class/net/wlan0/device/driver"
		echo "$1" > "$T/sys/class/net/wlan0/flags"
	fi
	: > "$T/log"
}
# Fakes log every call in order. sleep N: after FLIP_AFTER sleeps, wlan0 goes up (iwd bringing it up); after
# ASSOC_AFTER sleeps, it associates (carrier 1).
cat > "$T/modprobe" <<'X'
#!/bin/sh
echo "modprobe $* flags=$(cat "$FAKE_SYS/class/net/wlan0/flags" 2>/dev/null) carrier=$(cat "$FAKE_SYS/class/net/wlan0/carrier" 2>/dev/null)" >> "$FAKE_LOG"
X
cat > "$T/sleep" <<'X'
#!/bin/sh
echo "sleep $*" >> "$FAKE_LOG"
n=$(($(cat "$FAKE_LOG.sleeps" 2>/dev/null || echo 0) + 1)); echo $n > "$FAKE_LOG.sleeps"
[ "${FLIP_AFTER:-0}" -gt 0 ] && [ "$n" -ge "$FLIP_AFTER" ] && [ -d "$FAKE_SYS/class/net/wlan0" ] && echo 0x1003 > "$FAKE_SYS/class/net/wlan0/flags"
[ "${ASSOC_AFTER:-0}" -gt 0 ] && [ "$n" -ge "$ASSOC_AFTER" ] && [ -d "$FAKE_SYS/class/net/wlan0" ] && echo 1 > "$FAKE_SYS/class/net/wlan0/carrier"
exit 0
X
cat > "$T/ip" <<'X'
#!/bin/sh
echo "ip $*" >> "$FAKE_LOG"
[ "${IP_OK:-1}" = 1 ] || exit 2
echo 0x1003 > "$FAKE_SYS/class/net/wlan0/flags"
X
chmod +x "$T/modprobe" "$T/sleep" "$T/ip"
r() { rm -f "$T/log.sleeps"; FAKE_SYS=$T/sys FAKE_LOG=$T/log REDUXOS_SYS=$T/sys REDUXOS_MODPROBE=$T/modprobe REDUXOS_IP=$T/ip \
      REDUXOS_SLEEP=$T/sleep REDUXOS_WAIT_S=${WAIT:-5} REDUXOS_CARRIER_S=${CARRIER:-4} REDUXOS_SETTLE_S=3 sh "$RUN" "$@"; }
starts() { grep -c '^modprobe hci_uart' "$T/log"; }

echo "== order"
mk 0x1002; out=$(FLIP_AFTER=3 r); rc=$?
[ $rc = 0 ] && [ "$(starts)" = 1 ] && grep -q '^modprobe hci_uart flags=0x1003 ' "$T/log" &&
  ok "waits while wlan0 is down, loads hci_uart once after IFF_UP" || bad "order" "rc=$rc $(cat "$T/log") $out"
mk 0x1003; echo 1 > "$T/sys/class/net/wlan0/carrier"; out=$(r)
[ "$(starts)" = 1 ] && ! grep -q '^ip ' "$T/log" && [ "$(grep -c '^sleep' "$T/log")" = 1 ] && grep -q '^sleep 3$' "$T/log" &&
  [[ "$out" == *"associated, settled 3 s"* ]] &&
  ok "Wi-Fi already up and associated: settles 3 s, starts once, touches nothing else" || bad "already up" "$(cat "$T/log") $out"
mk 0x1003; out=$(ASSOC_AFTER=2 r)
[ "$(starts)" = 1 ] && grep -q '^modprobe hci_uart flags=0x1003 carrier=1$' "$T/log" && [ "$(tail -2 "$T/log" | head -1)" = "sleep 3" ] &&
  ok "up but not associated: waits for carrier, then settles, then starts" || bad "carrier" "$(cat "$T/log")"
mk 0x1003; out=$(CARRIER=3 r)
[ "$(starts)" = 1 ] && [ "$(grep -c '^sleep 1$' "$T/log")" = 3 ] && [[ "$out" == *"not associated after 3 s"* ]] &&
  ok "no network in range: starts after the carrier wait, logs it" || bad "no carrier" "$(cat "$T/log") $out"

echo "== fallbacks (each still starts Bluetooth exactly once)"
mk 0x1002; out=$(WAIT=3 r); [ "$(starts)" = 1 ] && grep -q '^ip link set dev wlan0 up' "$T/log" &&
  [ "$(grep -n . "$T/log" | grep -m1 '^.*ip link' | cut -d: -f1)" -lt "$(grep -n 'modprobe' "$T/log" | cut -d: -f1)" ] &&
  [[ "$out" == *"brought up for the chip"* ]] && ok "wlan0 never up by itself: brings it up once, then starts BT" || bad "bring-up" "$(cat "$T/log") $out"
mk 0x1002; out=$(WAIT=2 IP_OK=0 r); [ "$(starts)" = 1 ] && [[ "$out" == *"could not be brought up"* ]] &&
  ok "Wi-Fi refused (rfkill): starts BT once, logs why" || bad "rfkill" "$(cat "$T/log") $out"
mk ""; out=$(WAIT=2 r); [ "$(starts)" = 1 ] && ! grep -q '^ip ' "$T/log" && [[ "$out" == *"no RTL8821CS Wi-Fi interface"* ]] &&
  ok "no Wi-Fi interface: starts BT once after the wait" || bad "no wifi" "$(cat "$T/log") $out"

echo "== other machines"
mk 0x1003; rm -rf "$T/sys/bus/serial/devices/serial0-0"; out=$(r); rc=$?
[ $rc = 0 ] && [ "$(starts)" = 0 ] && ok "no RTL8821CS BT node: does nothing" || bad "no node" "rc=$rc $(cat "$T/log")"

echo "== shipped config"
grep -qx 'blacklist hci_uart' "$HERE/image/rootfs/etc/modprobe.d/reduxos-bt-start.conf" && ok "hci_uart not auto-loaded" || bad conf missing
! grep -rqs 'reduxos-bt-retry\|softdep hci_uart' "$HERE/image/rootfs" && ok "no re-bind watchdog or softdep in the image" || bad leftovers found
grep -qx 'CONFIG_ANBERNIC_RG34XXSP_SPL_POWER=y' "$HERE/uboot/config/rg34xxsp.config" &&
	grep -q 'gpio_direction_output(SUNXI_GPG(19), 1)' "$HERE"/uboot/patches/0002-*.patch &&
	ok "u-boot SPL drives PG19 (BT_DIS#) high, never low into Linux" || bad uboot missing
exit $fail
