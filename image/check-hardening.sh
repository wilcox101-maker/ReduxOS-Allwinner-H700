#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# check-hardening.sh — assert a built ReduxOS rootfs meets the security baseline in SECURITY.md and
# docs/risks-eliminated.md. Read-only; runs on the build host against the staged tree (no chroot).
# usage: image/check-hardening.sh <rootfs-dir | out-dir containing rootfs/>
# Exit 0 = every check passed; 1 = at least one failed (each failure printed).
set -u
R=${1:?usage: check-hardening.sh <rootfs-or-out-dir>}
[ -d "$R/rootfs/etc" ] && R=$R/rootfs
[ -f "$R/etc/passwd" ] || { echo "not a rootfs: $R" >&2; exit 2; }
R=$(cd "$R" && pwd)
FAIL=0
ok()  { echo "  ok    $*"; }
bad() { echo "  FAIL  $*"; FAIL=1; }
t()   { local d=$1; shift; if "$@"; then ok "$d"; else bad "$d"; fi; }
wants() { [ -L "$R/etc/systemd/system/$1/$2" ] || [ -e "$R/etc/systemd/system/$1/$2" ]; }
pkg() { grep -qE "^$1\s" "$R/root/manifest.tsv"; }
export R

echo "== per-unit credentials (nothing shared across units)"
t "no SSH host keys in the image (made per unit on first boot)" bash -c '! ls "$R"/etc/ssh/ssh_host_* >/dev/null 2>&1'
t "machine-id not set in the image (made per unit on first boot)" bash -c '[ ! -s "$R/etc/machine-id" ] || grep -qx uninitialized "$R/etc/machine-id"'
t "no D-Bus machine-id copy" test ! -s "$R/var/lib/dbus/machine-id"
t "first-boot unit enabled (host keys, owner key, growth)" wants sysinit.target.wants h700-firstboot.service
t "first-boot stamp not shipped (first boot must run on every new card)" test ! -e "$R/var/lib/reduxos/firstboot-done"
t "no shipped Wi-Fi network/PSK (iwd)" bash -c '! ls "$R"/var/lib/iwd/*.psk "$R"/var/lib/iwd/*.8021x >/dev/null 2>&1'
t "no shipped NetworkManager/wpa_supplicant secrets" bash -c '! ls "$R"/etc/NetworkManager/system-connections/* "$R"/etc/wpa_supplicant/*.conf >/dev/null 2>&1'
t "no hotspot/DHCP server enabled at boot (hostapd, dnsmasq)" bash -c '! ls "$R"/etc/systemd/system/*.wants/{hostapd,dnsmasq}.service >/dev/null 2>&1'

echo "== no shipped password or key"
for u in root player redux; do
	t "$u: password locked" bash -c "awk -F: -v u=$u '\$1==u && \$2 ~ /^[!*]/ {f=1} END {exit !f}' \"\$R/etc/shadow\""
done
t "no account has a usable password hash" bash -c "! awk -F: '\$2 !~ /^[!*]/ && \$2 != \"\" {print \$1}' \"\$R/etc/shadow\" | grep -q ."
t "no empty password field" bash -c "! awk -F: '\$2 == \"\" {print \$1}' \"\$R/etc/shadow\" | grep -q ."
t "no authorized_keys shipped for any user" bash -c '! find "$R/root" "$R/home" "$R/etc/ssh" -name "authorized_keys*" 2>/dev/null | grep -q .'
t "no private keys outside /etc/ssh host-key slots" bash -c '! grep -rlsE -- "-----BEGIN ([A-Z]+ )?PRIVATE KEY-----" "$R/etc" "$R/root" "$R/home" "$R/opt" "$R/usr/local" 2>/dev/null | grep -q .'

echo "== remote access off by default"
t "ssh.service not enabled" bash -c '! ls "$R"/etc/systemd/system/*.wants/ssh.service >/dev/null 2>&1'
t "ssh.socket not enabled" bash -c '! ls "$R"/etc/systemd/system/*.wants/ssh.socket >/dev/null 2>&1'
t "smbd not enabled (file sharing off until the owner switches it on)" bash -c '! ls "$R"/etc/systemd/system/*.wants/smbd.service >/dev/null 2>&1'
t "nmbd / samba-ad-dc not enabled" bash -c '! ls "$R"/etc/systemd/system/*.wants/nmbd.service "$R"/etc/systemd/system/*.wants/samba-ad-dc.service >/dev/null 2>&1'
t "smb.conf: no guest, SMB3 only, LAN only, one share for the player" bash -c 'c="$R/etc/samba/smb.conf"; grep -qx "  map to guest = Never" "$c" && grep -qx "  restrict anonymous = 2" "$c" && grep -qx "  server min protocol = SMB3_00" "$c" && grep -qx "  hosts deny = ALL" "$c" && [ "$(grep -c "^\[" "$c")" = 2 ] && grep -qx "  valid users = player" "$c" && ! grep -qiE "^ *(guest ok|public) *= *yes" "$c"'
t "firewall: SMB (445) only from local-network addresses" bash -c '! grep -E "tcp dport 445" "$R/etc/nftables.conf" | grep -v "saddr" | grep -q .'
t "no Samba password or identity ships (passdb/secrets made per unit)" bash -c '! ls "$R"/var/lib/samba/private/*.tdb "$R"/var/lib/samba/private/*.ldb >/dev/null 2>&1'
t "sshd: no password login" grep -qx 'PasswordAuthentication no' "$R/etc/ssh/sshd_config.d/60-reduxos.conf"
t "sshd: root never by password (prohibit-password)" grep -qx 'PermitRootLogin prohibit-password' "$R/etc/ssh/sshd_config.d/60-reduxos.conf"
t "bench-only files (UART autologin, BOOT Wi-Fi/key import) only in a BENCH=1 image" bash -c '[ -e "$R/etc/reduxos-bench" ] || ! ls "$R/etc/systemd/system/serial-getty@ttyS0.service.d/60-bench-autologin.conf" "$R/usr/local/sbin/reduxos-bench-provision" >/dev/null 2>&1'
[ -e "$R/etc/reduxos-bench" ] && echo "  NOTE: BENCH build (UART autologin as redux): for the maintainer's test units only, never a release"
# rtw88 debug/debugfs (kernel/config/bench.config) only in a BENCH kernel. Only our board kernel is checked:
# the CI-profile image boots Ubuntu's QEMU kernel, which has no -rg34xxsp config.
t "rtw88 debug/debugfs kernel options only in a BENCH=1 image" bash -c 'for c in "$R"/boot/config-*-rg34xxsp; do [ -e "$c" ] || continue; [ -e "$R/etc/reduxos-bench" ] || ! grep -qE "^CONFIG_RTW88_DEBUG(FS)?=y" "$c" || exit 1; done'

echo "== firewall on"
t "nftables enabled at boot" wants sysinit.target.wants nftables.service
t "inbound policy drop" grep -q 'type filter hook input priority filter; policy drop;' "$R/etc/nftables.conf"
t "forward policy drop" grep -q 'type filter hook forward priority filter; policy drop;' "$R/etc/nftables.conf"

echo "== least privilege, no world-writable code"
t "player is not in adm (journal stays admin-only)" bash -c "! awk -F: '/^adm:/{print \$4}' \"\$R/etc/group\" | grep -qw player"
t "player (the owner) is in sudo, password required (maintainer 2026-12-14)" bash -c "awk -F: '/^sudo:/{print \$4}' \"\$R/etc/group\" | grep -qw player && grep -qx '%sudo[[:space:]]*ALL=(ALL:ALL) ALL' \"\$R/etc/sudoers\""
t "player password ships locked (owner sets it on the device)" bash -c "awk -F: '\$1==\"player\"{print \$2}' \"\$R/etc/shadow\" | grep -q '^!'"
t "player's only NOPASSWD rule is the first-password helper, no arguments" bash -c '[ "$(grep -hv "^#" "$R"/etc/sudoers.d/61-reduxos-owner)" = "player ALL=(root) NOPASSWD: /usr/local/sbin/reduxos-owner-password \"\"" ] && [ "$(stat -c %a "$R/etc/sudoers.d/61-reduxos-owner")" = 440 ]'
t "owner-password helper is root-owned, not player-writable" bash -c '[ "$(stat -c %u%a "$R/usr/local/sbin/reduxos-owner-password")" = 0755 ]'
t "owner password needs physical presence (built-in volume keys, reduxos-presence; root-owned)" bash -c '[ "$(stat -c %u%a "$R/usr/local/libexec/reduxos-presence")" = 0755 ] && grep -q "^/usr/local/libexec/reduxos-presence ||" "$R/usr/local/sbin/reduxos-owner-password"'
t "no stray Python bytecode under /usr/local (desk-test byproduct)" bash -c '[ -z "$(find "$R/usr/local" -name "*.pyc" -print -quit)" ]'
t "player is in netdev (iwd D-Bus policy: menu Network Setup)" bash -c "awk -F: '/^netdev:/{print \$4}' \"\$R/etc/group\" | grep -qw player"
t "no sudoers rules besides the admin and the owner helper" bash -c '! grep -rlsE "^[^#]*ALL" "$R"/etc/sudoers.d/ | grep -v -e 60-reduxos-admin -e 61-reduxos-owner | grep -q .'
ww=$(find "$R/usr" "$R/etc" "$R/opt" "$R/boot" -xdev \( -type f -o -type d \) -perm -0002 ! -perm -1000 2>/dev/null | sed "s|^$R||" | head -5)
t "no world-writable file or dir under /usr /etc /opt /boot" test -z "$ww"; [ -z "$ww" ] || echo "        $ww"
t "uinput only for the input group (0660)" grep -q 'GROUP="input", MODE="0660"' "$R/etc/udev/rules.d/70-reduxos-uinput.rules"
t "backlight: only brightness, only for group video (S1-PERMS)" bash -c "grep -q 'chgrp video /sys%p/brightness' '$R/etc/udev/rules.d/70-reduxos-backlight.rules' && grep -q 'chmod 0664 /sys%p/brightness' '$R/etc/udev/rules.d/70-reduxos-backlight.rules' && ! grep -qE 'chmod [0-7]*[2367] ' '$R/etc/udev/rules.d/70-reduxos-backlight.rules'"
t "frontend state dir /var/lib/redux owned by player, not world-accessible (S1-PERMS)" grep -qx 'd /var/lib/redux 0750 player player -' "$R/etc/tmpfiles.d/reduxos-state.conf"
t "mixer baseline set once, not on every boot (S1-PERMS)" grep -q 'mixer-baseline-done' "$R/usr/local/sbin/reduxos-audio-init.sh"
# No root service may execute anything from a card (/roms is the games card; /boot is FAT, owner-writable)
rc=$(grep -rhsE '^\s*Exec[A-Za-z]*=' "$R/etc/systemd/system" "$R/usr/lib/systemd/system" 2>/dev/null | grep -E '(/roms|/boot|/media|/mnt)/' | head -3)
t "no systemd unit executes code from /roms, /boot, /media or /mnt" test -z "$rc"; [ -z "$rc" ] || echo "        $rc"
t "launcher only accepts card scripts as the unprivileged player" grep -q '/roms/PORTS/\*|/roms/APPS/\*|/opt/tools/PortMaster/\*) ;;' "$R/usr/local/bin/redux-launch"
t "launcher also allows ReduxOS's own games-card entries (R39)" grep -q '^  /usr/share/reduxos/card-apps/\*) ;;' "$R/usr/local/bin/redux-launch"
t "menu tools are root-owned and not writable by the player" bash -c '[ ! -d "$R/usr/share/reduxos/tools" ] || [ -z "$(find "$R/usr/share/reduxos/tools" \( ! -uid 0 -o -perm /022 \) -print)" ]'
echo "== games card (TF2, R39)"
t "games card tool + fsck tools present" bash -c "test -x '$R/usr/local/sbin/redux-games-card' && test -x '$R/usr/sbin/fsck.vfat' && test -x '$R/usr/sbin/fsck.exfat'"
t "games card matched by the TF2 slot path only (never TF1)" bash -c "grep -q 'ENV{ID_PATH}!=\"platform-4022000.mmc\"' '$R/etc/udev/rules.d/80-reduxos-games-card.rules' && ! grep -v '^#' '$R/etc/udev/rules.d/80-reduxos-games-card.rules' | grep -q '4020000'"
t "no-card guard + repair path enabled" bash -c "test -L '$R/etc/systemd/system/multi-user.target.wants/reduxos-games-card-guard.service' && test -L '$R/etc/systemd/system/multi-user.target.wants/reduxos-games-card-repair.path'"
t "repair request dir is root:player 0770 (no arguments cross)" grep -q '^d /run/reduxos/request 0770 root player' "$R/etc/tmpfiles.d/reduxos-games-card.conf"
t "Redux menu (if installed) is root-owned 0755, not setuid" bash -c '[ ! -e "$R/usr/bin/redux-menu" ] || [ "$(stat -c %u:%a "$R/usr/bin/redux-menu")" = 0:755 ]'
t "boot clock floor shipped, fstab not newer than it (R41)" bash -c "test -e '$R/usr/lib/clock-epoch' && ! test '$R/etc/fstab' -nt '$R/usr/lib/clock-epoch'"
echo "== panel (PANEL-PATH Option A)"
t "panel-file installer present and enabled" bash -c "test -x '$R/usr/local/sbin/reduxos-panel-install' && test -L '$R/etc/systemd/system/multi-user.target.wants/reduxos-panel-install.service'"
t "no panel file shipped (made by the owner from their own stock card)" bash -c "! find '$R' -xdev -name '*.panel' | grep -q ."
echo "== optional apps hook (REDUXDS-PKG)"
t "optional-apps hook present and enabled" bash -c "test -x '$R/usr/local/sbin/reduxos-optional-apps' && test -x '$R/usr/local/sbin/reduxos-count-screens' && test -L '$R/etc/systemd/system/multi-user.target.wants/reduxos-optional-apps.service'"
t "public image ships no optional package (ReduxDS only in builds allowed to carry it)" bash -c "! ls '$R'/usr/share/reduxos/optional/*.deb >/dev/null 2>&1"
# uids are compared numerically: the host's user names are not the image's
t "PortMaster (if injected) owned by player, not root" bash -c '[ ! -d "$R/opt/tools/PortMaster" ] || [ "$(stat -c %u "$R/opt/tools/PortMaster")" = "$(awk -F: '"'"'$1=="player"{print $3}'"'"' "$R/etc/passwd")" ]'
t "PortMaster (if injected) has the ReduxOS mod file" bash -c '[ ! -d "$R/opt/tools/PortMaster" ] || [ -f "$R/opt/tools/PortMaster/mod_Ubuntu.txt" ]'
t "/etc/os-release is Ubuntu's (PortMaster CFW_NAME = Ubuntu -> mod_Ubuntu.txt)" grep -qx 'NAME="Ubuntu"' "$R/etc/os-release"
t "python3 is 3.9 or newer (ports such as Morrowind mount PortMaster's python_3.11 runtime only below 3.9)" bash -c 'v=$(readlink "$R/usr/bin/python3"); v=${v#python3.}; [ -n "$v" ] && [ "$v" -ge 9 ] 2>/dev/null'
echo "== one pad for ports and RetroArch (R34)"
t "udevmon (interception-tools) present and enabled" bash -c "test -x '$R/usr/bin/udevmon' && test -x '$R/usr/bin/interception' && test -L '$R/etc/systemd/system/multi-user.target.wants/udevmon.service'"
t "udevmon merges exactly gpio-keys-gamepad + adc-joystick into the ReduxOS Gamepad" bash -c "grep -qx '    NAME: gpio-keys-gamepad' '$R/etc/interception/udevmon.yaml' && grep -qx '    NAME: adc-joystick' '$R/etc/interception/udevmon.yaml' && [ \$(grep -c '^    NAME:' '$R/etc/interception/udevmon.yaml') = 2 ] && grep -qx 'NAME: ReduxOS Gamepad' '$R/etc/interception/reduxos-gamepad.yaml'"
t "RetroArch autoconfig for the combined pad" grep -qx 'input_device = "ReduxOS Gamepad"' "$R/etc/retroarch/autoconfig/ReduxOS_Gamepad.cfg"
t "NDS runner present (DraStic in private builds, else desmume)" test -x "$R/usr/share/reduxos/runners/drastic"
t "DraStic (if injected) is root-owned and not player-writable" bash -c '[ ! -d "$R/opt/drastic" ] || { [ "$(stat -c %u "$R/opt/drastic")" = 0 ] && [ -z "$(find "$R/opt/drastic" -perm /022 ! -type l)" ]; }'
t "OpenBOR runner present (engine from tools/build-openbor.sh)" test -x "$R/usr/share/reduxos/runners/openbor"
echo "== OSK shell seat (cage as the player, bench 4 B4-7 / bench 6 / bench 8)"
t "seatd installed and enabled" bash -c "grep -qE '^seatd\s' '$R/root/manifest.tsv' && test -L '$R/etc/systemd/system/multi-user.target.wants/seatd.service'"
t "seatd seat limited to the video group" grep -qx 'ExecStart=/usr/sbin/seatd -g video' "$R/etc/systemd/system/seatd.service.d/60-reduxos.conf"
t "redux-kbapp takes the seat from seatd" grep -qx 'export LIBSEAT_BACKEND=seatd' "$R/usr/local/bin/redux-kbapp"

echo "== Bluetooth started once, after Wi-Fi is up (BT cold boot, bench 8/9)"
t "hci_uart not auto-loaded" grep -qx 'blacklist hci_uart' "$R/etc/modprobe.d/reduxos-bt-start.conf"
t "BT start gate present and enabled" bash -c "test -x '$R/usr/local/sbin/reduxos-bt-start' && test -L '$R/etc/systemd/system/multi-user.target.wants/reduxos-bt-start.service'"
t "no BT re-bind watchdog or softdep left" bash -c "! test -e '$R/usr/local/sbin/reduxos-bt-retry' && ! test -e '$R/etc/modprobe.d/reduxos-bt-after-wifi.conf'"

echo "== rtw88 deep LPS off (h2c flood with BT, bench 6/7)"
t "rtw88_core disable_lps_deep=y" grep -qx 'options rtw88_core disable_lps_deep=y' "$R/etc/modprobe.d/reduxos-rtw88-lps.conf"

echo "== system files owned by root (bench 8 card: the CI runner's uid 1001 is redux on the device)"
t "nothing in /etc or /usr owned by a non-root uid" bash -c "! find '$R/etc' '$R/usr' -xdev ! -uid 0 -print -quit | grep -q ."

echo "== no telemetry / unprompted network"
t "motd-news timer off" test ! -e "$R/etc/systemd/system/timers.target.wants/motd-news.timer"
t "no snapd, popularity-contest, ubuntu-report, whoopsie, apport" bash -c '! grep -qE "^(snapd|popularity-contest|ubuntu-report|whoopsie|apport)\s" "$R/root/manifest.tsv"'

echo "== no desktop stacks"
t "retroarch is the source-built reduxos-retroarch" pkg reduxos-retroarch
if pkg reduxos-retroarch; then
	need=$(readelf -d "$R/usr/bin/retroarch" 2>/dev/null | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p')
	t "retroarch itself links no Qt/X11/xcb/Wayland/Pulse/JACK/SDL/Vulkan (direct NEEDED)" bash -c "[ -n '$need' ] && ! printf '%s\n' '$need' | grep -qE 'Qt[56]|libX11|libxcb|libwayland|libpulse|libjack|libSDL|libvulkan'"
	# the full load closure is checked in QEMU (image/qemu/smoke-test.sh): Ubuntu's FFmpeg pulls X11 client libs
fi
# xwayland is present: noble's cage (fly-out OSK compositor) hard-depends on it; it only starts if an X client
# connects to an OSK session. It is not linked into the frontend.
t "no Qt, X.Org server, desktop, sound-server or JACK daemon packages" bash -c '! grep -qE "^(libqt5[a-z0-9-]*|libqt6[a-z0-9-]*|xserver-xorg[a-z-]*|ubuntu-desktop[a-z-]*|gnome-shell|plasma-[a-z-]*|pulseaudio|pipewire|wireplumber|jackd2?)\s" "$R/root/manifest.tsv"'
t "no Vulkan drivers (mesa-vulkan-drivers)" bash -c '! grep -qE "^mesa-vulkan-drivers\s" "$R/root/manifest.tsv"'

echo "== logging"
t "journal kept across reboots" grep -qx 'Storage=persistent' "$R/etc/systemd/journald.conf.d/60-h700.conf"

echo "== no stock / vendor material"
t "no stock device-lock strings (deeplayer) in /usr /opt /etc" bash -c '! grep -rlqa -e deeplayer -e debug2_reg2 "$R/usr" "$R/opt" "$R/etc" 2>/dev/null'
t "no stock vendor apps (*.dge, dmenu.bin)" bash -c '! find "$R" -xdev \( -iname "*.dge" -o -iname "dmenu.bin" \) -print -quit | grep -q .'

echo "== boot line (R40, release blocker)"
X="$R/boot/extlinux/extlinux.conf"
dl=$(sed -n 's/^default //p' "$X" 2>/dev/null | head -1)
da=$(awk -v l="${dl:-l0}" '$1=="label"{f=($2==l)} f&&$1=="append"{sub(/^[ \t]*append /,""); print; exit}' "$X" 2>/dev/null)
t "default entry is quiet: no earlycon, no loglevel=8/ignore_loglevel ($dl)" bash -c "printf '%s' '$da' | grep -qw quiet && ! printf '%s' '$da' | grep -qE 'earlycon|ignore_loglevel|loglevel=8'"
dbg=$(awk '$1=="label"{f=($2=="debug")} f' "$X" 2>/dev/null)
dfl=$(awk -v l="${dl:-l0}" '$1=="label"{f=($2==l)} f' "$X" 2>/dev/null)
t "separate debug entry keeps the bench line (earlycon, loglevel=8), fdtdir as the default entry" bash -c "printf '%s' '$dbg' | grep -q 'earlycon=uart8250,mmio32,0x05000000 loglevel=8 ignore_loglevel' && [ \"\$(printf '%s' '$dfl' | grep -c fdtdir)\" = \"\$(printf '%s' '$dbg' | grep -c fdtdir)\" ]"

[ "$FAIL" = 0 ] && echo "hardening check: PASS" || { echo "hardening check: FAIL"; exit 1; }
