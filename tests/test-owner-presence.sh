#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test: reduxos-presence (owner access) only trusts physical volume keys. A fake sysfs holds a uinput
# device with both volume keys (must be refused, as /dev/uinput is open to the player), a physical pad without
# them, and the physical gpio-keys-volume (accepted). Plus reduxos-owner-password's refusals. Desk only.
set -u
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0; ok() { echo "ok   $1"; }; bad() { echo "FAIL $1"; fails=$((fails+1)); }
mk() {  # mk DEVDIR EVENT KEYCAPS [BUSTYPE]
  mkdir -p "$T/sys/$1/$2" "$T/sys/$1/capabilities" "$T/sys/$1/id" "$T/sys/class/input"
  echo "$3" > "$T/sys/$1/capabilities/key"; echo "${4:-0019}" > "$T/sys/$1/id/bustype"
  ln -s .. "$T/sys/$1/$2/device"
  ln -s "../../$1/$2" "$T/sys/class/input/$2"
}
VOL="c000000000000 0"                                     # bits 114 (KEY_VOLUMEDOWN) and 115 (KEY_VOLUMEUP)
mk devices/virtual/input/input9 event9 "$VOL"             # uinput / udevmon pad: must not count
mk devices/platform/gpio-keys-gamepad/input/input0 event0 "7fff000000000000 0 0 0 0"   # buttons, no volume
mk devices/platform/soc/usb1/1-1/1-1:1.0/input/input5 event5 "$VOL" 0003   # USB keyboard: not built in
mk devices/platform/gpio-keys-volume/input/input2 event2 "$VOL"
got=$(PYTHONDONTWRITEBYTECODE=1 python3 -I -B - "$T" <<'PY'
import importlib.machinery, sys
m = importlib.machinery.SourceFileLoader("p", "image/rootfs/usr/local/libexec/reduxos-presence").load_module()
print(",".join(m.physical_devices(sys.argv[1])))
PY
)
[ "$got" = event2 ] && ok "only the built-in volume keys count (uinput event9 and USB event5 refused)" || bad "devices: '$got'"
rm "$T/sys/class/input/event2"
got=$(PYTHONDONTWRITEBYTECODE=1 python3 -I -B - "$T" <<'PY'
import importlib.machinery, sys
m = importlib.machinery.SourceFileLoader("p", "image/rootfs/usr/local/libexec/reduxos-presence").load_module()
print(",".join(m.physical_devices(sys.argv[1])) or "none")
PY
)
[ "$got" = none ] && ok "a virtual device alone gives nothing to confirm with" || bad "virtual only: '$got'"
H=image/rootfs/usr/local/sbin/reduxos-owner-password
grep -q '^/usr/local/libexec/reduxos-presence ||' "$H" && ok "the helper requires presence before passwd" || bad "no presence gate"
[ "$(grep -n 'reduxos-presence ||' "$H" | cut -d: -f1)" -lt "$(grep -n '^passwd player' "$H" | cut -d: -f1)" ] \
  && ok "presence comes before passwd" || bad "order"
out=$(echo x | SUDO_USER=player bash "$H" 2>&1); [ $? -ne 0 ] && echo "$out" | grep -q "Run it as\|needs a terminal" \
  && ok "refuses without root/terminal" || bad "refusal: $out"
echo "$fails failed"; [ $fails = 0 ]
