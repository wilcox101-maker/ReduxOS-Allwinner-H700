#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# smoke-test.sh — boot a COPY of a built ReduxOS image under QEMU (aarch64 virt, -cpu cortex-a53, TCG) and
# fail unless the boot reached a healthy multi-user system that meets the ReduxOS baseline: frontend present,
# `retroarch --features` runs on the emulated A53 with KMS/EGL/GLES/udev/ALSA, every libretro core loads,
# no desktop stacks, per-unit identity, SSH off, firewall on, no shipped credential, persistent journal.
# The original image is not changed; nothing touches a card or block device.
#
# usage: sudo image/qemu/smoke-test.sh IMAGE.img [MB]      boot and check (MB default 512, the smallest tier)
#        image/qemu/smoke-test.sh --check-log LOG [KMODE]   only check an existing qemu-test.sh log
#   KMODE  deb (ReduxOS kernel) or ubuntu (QEMU-only kernel); taken from the image name.
# Writes <image>.smoke-<MB>.txt (and appends to $GITHUB_STEP_SUMMARY when set). Exit 0 = all checks passed.
# Virtual RG34XX-SP screen: a 720x480 virtio-gpu output; the Redux menu must draw on it (screenshot kept).
# Virtual controls: the handheld's input devices (vpad.py); a short menu walk compared screen by screen.
# QEMU is not the H700: GPU rendering, panel, audio, input and speed need the device.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)

if [ "${1:-}" = --check-log ]; then
	LOG=${2:?--check-log LOG}; KMODE=${3:-deb}; REPORT=/dev/null
else
	[ -n "${1:-}" ] || { sed -n '2,12p' "$0"; exit 2; }
	IMG=$(readlink -f "$1"); MB=${2:-512}
	[ -f "$IMG" ] || { echo "no image: $1" >&2; exit 2; }
	case "$(basename "$IMG")" in *-ubuntu*.img) KMODE=ubuntu ;; *) KMODE=deb ;; esac
	"$HERE/qemu-test.sh" "$IMG" "$MB"
	LOG="${IMG%.img}.qemu-$MB.log"; REPORT="${IMG%.img}.smoke-$MB.txt"
fi
[ -f "$LOG" ] || { echo "no log: $LOG" >&2; exit 1; }

# guest-check lines arrive on the console as "[ time] guest-check[pid]: text"; keep the text only.
OUT=$(sed -n 's/^.*guest-check\[[0-9]*\]: //p' "$LOG" | tr -d '\r')
section() { printf '%s\n' "$OUT" | awk -v s="== $1" 'index($0, s) == 1 {on = 1; print; next} /^== |^GCEND/ {on = 0} on'; }
val() { printf '%s\n' "$OUT" | sed -n "s/^== $1: //p" | head -1; }

set +e   # every check runs; the exit status is decided at the end
PASS=0; FAIL=0; RESULTS=
check() {   # check <name> <ok:0/1> <detail>
	if [ "$2" = 0 ]; then PASS=$((PASS + 1)); RESULTS+="| PASS | $1 | $3 |"$'\n'
	else FAIL=$((FAIL + 1)); RESULTS+="| **FAIL** | $1 | $3 |"$'\n'; fi
}
has() { printf '%s\n' "$OUT" | grep -qE "$1"; }

# --- boot + first boot ---
has '^GCBEGIN$' && has '^GCEND$'; check "boot reached multi-user, check ran" $? "GCBEGIN/GCEND in the console log"
sys=$(val system); [ "$sys" = running ]; check "systemd state is running" $? "${sys:-none}"
# h700-firstboot prints to the console as well as the journal; the journal query can come back empty
# (CI 2026-12-01: root grown on the console, nothing from journalctl -u), so accept either (as H700 R38).
fb=$( { section firstboot; grep -a 'h700-firstboot: root grown' "$LOG"; } | grep -o -m1 'root grown: [0-9]* -> [0-9]* bytes' || true)
[ -n "$fb" ]; check "first boot grew the root filesystem" $? "${fb:-no 'root grown' line}"
# df's line for / (the root disk is not always vda once the R39 test cards are attached)
root_gib=$(section disk | awk '$1 ~ /^\/dev\// && $NF == "/" {print $2}' | head -1)
[[ "$root_gib" =~ ^[2-9]\.?[0-9]*G$ ]]; check "root filesystem is ≥ 2 GiB after growth" $? "${root_gib:-?}"
has '^== apt: apt [0-9]'; check "apt installed" $? "$(val apt)"
fst=$(val fstab)
printf '%s' "$fst" | grep -q 'unchanged=yes newer-than-unit-load=no clock-epoch=2'
check "fstab unchanged by first boot, not newer than systemd's unit load: no daemon-reload hint (R41)" $? "${fst:-none}"
svc=$(section services | sed -n 2p)
[ "$svc" = "active active active active active active" ]
check "networkd, iwd, earlyoom, resolved, zram, nftables active" $? "${svc:-none}"
section network | grep -qE '^ *[0-9]+ (eth0|en[a-z0-9]+) +ether +routable +configured'
check "wired network configured (routable)" $? "$(section network | grep -E 'eth0|en[a-z0-9]' | head -1 | tr -s ' ')"

# --- security baseline (SECURITY.md) ---
keys=$(val 'ssh host keys'); [ "${keys:-0}" -ge 3 ]; check "per-unit SSH host keys generated on first boot" $? "${keys:-0} keys"
mid=$(val machine-id); [[ "$mid" =~ ^[0-9a-f]{32}$ ]]; check "per-unit machine-id generated on first boot" $? "${mid:-none}"
fw=$(val firewall); [ "$fw" = "active 1" ]; check "firewall active, inbound policy drop" $? "${fw:-none}"
sshd=$(val sshd)
printf '%s' "$sshd" | grep -q 'listening=inactive,inactive' && printf '%s' "$sshd" | grep -q 'enabled=disabled'
check "SSH off by default (no owner key provisioned)" $? "$(printf '%s' "$sshd" | cut -d' ' -f1-2)"
printf '%s' "$sshd" | grep -q 'permitrootlogin without-password' && printf '%s' "$sshd" | grep -q 'passwordauthentication no'
check "sshd: no password login (root key-only)" $? "$(printf '%s' "$sshd" | cut -d' ' -f3-)"
smb=$(val samba); [ "$smb" = "active=inactive,inactive enabled=disabled testparm=ok users=0" ]
check "file sharing off by default, smb.conf valid, no Samba user ships" $? "${smb:-none}"
cr=$(val creds); [ "$cr" = "root=L player=L redux=L keys=0" ]
check "no shipped credential (all passwords locked, no keys)" $? "${cr:-none}"
pn=$(val panel); [[ "$pn" == "installed=anbernic,rg34xx-sp-panel.panel "*"result=success" ]]
check "owner's panel file installed from BOOT on first boot (PANEL-A; synthetic file, no SPI panel in QEMU)" $? "${pn:-none}"
op=$(val optional); printf '%s' "$op" | grep -q '^done=yes screens=0 source=dt listed=0'
check "optional-apps hook ran once; QEMU has no built-in screen, nothing listed (REDUXDS-PKG)" $? "${op:-none}"
pm=$(val perms); printf '%s' "$pm" | grep -q '^state=player:player:750 player-writes=yes'
check "frontend state dir /var/lib/redux: player-owned and writable by player (S1-PERMS)" $? "${pm:-none}"
jn=$(val journal); [ "$jn" = persistent ]; check "persistent journal" $? "${jn:-none}"

# --- frontend ---
fe=$(val frontend)
printf '%s' "$fe" | grep -q 'player=yes' && printf '%s' "$fe" | grep -q 'ra=yes' && printf '%s' "$fe" | grep -qE 'cores=[1-9]'
check "frontend present (player, retroarch, cores)" $? "${fe:-none}"
printf '%s' "$fe" | grep -q 'autologin=autologin player'
check "tty1 autologins the unprivileged player" $? "$(printf '%s' "$fe" | grep -o 'autologin=[a-z ]*' || echo missing)"
raf=$(val ra-features)
ok=0; for f in KMS EGL OpenGLES UDEV ALSA; do printf '%s' "$raf" | grep -qiE "(^| )${f}[^ :]*:yes" || ok=1; done
check "retroarch --features on the A53: KMS/EGL/GLES/udev/ALSA" $ok "$(printf '%s' "$raf" | cut -c1-160)"
# (RetroArch's own NEEDED list is checked on the build host by image/check-hardening.sh)
clo=$(val ra-closure)
! printf '%s' "$clo" | grep -qE 'Qt[56]|wayland|pulse|jack|SDL|vulkan'
check "no Qt/Wayland/Pulse/JACK/SDL/Vulkan in RetroArch's load closure" $? "$(printf '%s' "$clo" | tr ' ' '\n' | grep -E 'Qt[56]|wayland|pulse|jack|SDL|vulkan' | paste -sd, || true)"
x11=$(printf '%s' "$clo" | tr ' ' '\n' | grep -cE 'libX|libxcb' || true)
RESULTS+="| info | X11 client libs in RetroArch's closure (via Ubuntu FFmpeg: libavutil -> libva-x11/libvdpau) | ${x11:-0}; no X server |"$'\n'
fec=$(val fe)
if printf '%s' "$fec" | grep -q 'cores='; then
	printf '%s' "$fec" | grep -q 'load_fail=0 ' && ! has '^== fe-fail:'
	check "every libretro core loads on the emulated A53" $? "${fec%% exec=*} $(printf '%s\n' "$OUT" | sed -n 's/^== fe-fail: //p' | head -3 | paste -sd';')"
	printf '%s' "$fec" | grep -qE 'exec=ok .*scan=[1-9]lists/[1-9]'
	check "launcher core + playlist scanner work" $? "$(printf '%s' "$fec" | grep -oE 'exec=[^ ]+ scan=[^ ]+')"
	printf '%s' "$fec" | grep -qE 'svc=active,active ports=link saves=player:player'
	check "games tree owned by player, ports link, ReduxOS services" $? "$(printf '%s' "$fec" | grep -oE 'svc=.*')"
else
	check "frontend core check ran" 1 "no '== fe:' line (python3 or frontend-check.py missing?)"
fi

# --- virtual RG34XX-SP screen: virtio-gpu at the panel's 720x480 (not the H700 display engine or panel) ---
dsp=$(val display)
vio=$(val virtio)
printf '%s' "$vio" | grep -q '=virtio_gpu' && printf '%s' "$dsp" | grep -q 'connector=card[0-9]*-Virtual-' &&
	printf '%s' "$dsp" | grep -q 'status=connected' && printf '%s' "$dsp" | grep -q 'mode=720x480'
check "virtual screen: virtio_gpu bound, KMS output connected at the panel's 720x480" $? "$(printf '%s' "$dsp" | grep -o 'connector=.*mode=[0-9x]*') $(printf '%s' "$vio" | grep -o '[a-z0-9]*=virtio_gpu' || echo 'virtio_gpu not bound')"
printf '%s' "$dsp" | grep -q 'menu=running'
check "Redux menu running on tty1 as the player" $? "$(printf '%s' "$dsp" | grep -o 'menu=.*' || echo 'no == display line') $(printf '%s\n' "$OUT" | sed -n 's/^== menu-log: //p' | tail -2 | paste -sd';')"
# The menu fills the screen with its own palette (4 colours, all lit); console text is a mostly black screen.
scr=$(cat "${LOG%.log}.screen.txt" 2>/dev/null); ncol=$(printf '%s' "$scr" | sed -n 's/.*colours=\([0-9]*\).*/\1/p')
lit=$(printf '%s' "$scr" | sed -n 's/.*lit=\([0-9]*\)%.*/\1/p')
[[ "$scr" == screen=720x480* ]] && [ "${ncol:-0}" -ge 3 ] && [ "${lit:-0}" -ge 50 ]
check "menu drew its screen (QMP grab 720x480, ≥3 colours, ≥50% lit, not console text; PNG in the CI artifact)" $? "${scr:-no screenshot}"
# --- virtual controls (vpad.py): the handheld's input devices through uinput; buttons and sticks go through the
# image's own mux into udevmon's "ReduxOS Gamepad" (udevmon never grabs uinput-made sources: vpad.py header) ---
inp=$(val inputs)
ok=0; for d in gpio-keys-gamepad adc-joystick gpio-keys-volume gpio-keys-lid axp20x-pek; do printf '%s' "$inp" | grep -q "$d" || ok=1; done
check "virtual controls: the handheld's 5 input devices exist (gamepad, sticks, volume, lid, power key)" $ok "${inp%% vpad=*}"
printf '%s' "$inp" | grep -q 'ReduxOS Gamepad' && grep -aq 'vpad: 5 devices created; pad=mux' "$LOG"
check "udevmon made 'ReduxOS Gamepad' and its mux takes the virtual buttons + sticks (R34; source grab not covered)" $? "$(printf '%s' "$inp" | grep -o 'vpad=.*') $(grep -ao 'pad=[a-z]*;' "$LOG" | head -1)"
! printf '%s\n' "$OUT" | grep -q '^== menu-log: input: no device for role'
check "Redux menu found an input device for every role" $? "$(printf '%s\n' "$OUT" | sed -n 's/^== menu-log: input: //p' | paste -sd';' || true)"
SB="${LOG%.log}.screen"
sdiff() { [ -f "$SB.png" ] && [ -f "$SB-$1.png" ] && python3 -I "$HERE/screen.py" diff "$SB.png" "$SB-$1.png" || echo missing; }
dn=$(sdiff down); up=$(sdiff up); da=$(sdiff a); db=$(sdiff b); st=$(sdiff stick)
dst=$( [ -f "$SB-down.png" ] && [ -f "$SB-stick.png" ] && python3 -I "$HERE/screen.py" diff "$SB-down.png" "$SB-stick.png" || echo missing)
[[ "$dn" =~ ^[0-9]+$ ]] && [ "$dn" -ge 1 ] && [[ "$up" =~ ^[0-9]+$ ]] && [ "$up" -eq 0 ]
check "D-pad Down moves the menu cursor, Up moves it back (screens differ, then match)" $? "down ${dn}‰, up ${up}‰ of the screen below the title bar"
# A page change shows in the title bar: the menu writes "RG34XXSP Redux Setup Utility  -  <page>" there (Redux
# frontend/src/grid.c, the Setup Utility frame). A cursor move leaves it alone, so the title tells the two apart.
tdiff() { [ -f "$SB.png" ] && [ -f "$SB-$1.png" ] && python3 -I "$HERE/screen.py" title "$SB.png" "$SB-$1.png" || echo missing; }
ta=$(tdiff a); tb=$(tdiff b); tdn=$(tdiff down)
[[ "$da" =~ ^[0-9]+$ ]] && [ "$da" -ge 1 ] && [[ "$ta" =~ ^[0-9]+$ ]] && [ "$ta" -ge 1 ] && [ "$tdn" = 0 ] &&
	[[ "$db" =~ ^[0-9]+$ ]] && [ "$db" -eq 0 ] && [ "$tb" = 0 ]
check "A opens Game Room (the title bar names a new page), B returns to the main menu" $? "A: title ${ta}‰, screen ${da}‰ changed; B: title ${tb}‰, screen ${db}‰ from the start; D-pad Down: title ${tdn}‰; $(val walk)"
[[ "$dst" =~ ^[0-9]+$ ]] && [ "$dst" -eq 0 ] && [[ "$st" =~ ^[0-9]+$ ]] && [ "$st" -ge 1 ]
check "left stick down moves the cursor like D-pad Down (sticks reach the menu through the pad)" $? "stick vs D-pad Down ${dst}‰, vs start ${st}‰"
ms=$(printf '%s' "$dsp" | sed -n 's/.*menu-start=\([0-9]*s\).*/\1/p')
RESULTS+="| info | Redux menu started after kernel start (TCG; not device speed) | ${ms:-?} |"$'\n'

# --- TF2 games card (R39): virtio test cards given the TF2 slot path; hot-remove = virtio unbind ---
r39() { printf '%s\n' "$OUT" | sed -n "s/^== r39-$1: //p" | head -1; }
for k in "a-boot|no card at boot: /roms read-only, nothing written to root, 'No games card' shown" \
	 "b-vfat-dirty|dirty FAT32 card mounted read-only, games readable, writes refused" \
	 "b-vfat-repair|repair only on the player's request, then read-write; saves go to saves_RA" \
	 "c-vfat-remove|hot-remove (FAT32): no stale mounts, back to the read-only no-card tree" \
	 "d-exfat|exFAT card read-write, stock layout created (Roms/<SYSTEM>, saves_RA, states_RA)" \
	 "e-exfat-dirty|exFAT pulled while dirty: reinsert read-only, repair on request, data kept" \
	 "f-exfat-remove|hot-remove (exFAT): no stale mounts"; do
	v=$(r39 "${k%%|*}"); [ "${v%% *}" = ok ]; check "games card (R39): ${k#*|}" $? "${v:-no r39-${k%%|*} line}"
done

# --- kernel + boot menu ---
kver=$(val kernel)
if [ "$KMODE" = deb ]; then [[ "$kver" != *-generic ]]; else [[ "$kver" == *-generic ]]; fi
check "kernel matches the image ($KMODE)" $? "${kver:-none}"
section extlinux | grep -qE '^\s*linux '; check "extlinux.conf written by u-boot-menu" $? \
	"$(section extlinux | grep -m1 -E '^\s*linux ' | tr -d '\t')"
bad=$(grep -E 'Kernel panic|Oops|BUG:|Call trace:|segfault' "$LOG" | head -3 || true)
[ -z "$bad" ]; check "no panic/oops/BUG/segfault in the log" $? "${bad:-none}"
# DNS through QEMU user networking depends on the host network: reported, not failed.
dns=$(section network | grep -c 'ports.ubuntu.com: [0-9]' || true)
RESULTS+="| info | DNS lookup of ports.ubuntu.com | $([ "$dns" -gt 0 ] && echo resolved || echo 'not resolved (host network)') |"$'\n'
avail=$(section mem | awk '/^Mem:/ {print $NF " MB available of " $2}')
RESULTS+="| info | memory | ${avail:-?} |"$'\n'

{
	echo "### ReduxOS QEMU smoke test: $PASS passed, $FAIL failed"
	echo
	echo "Log: \`$(basename "$LOG")\`. QEMU virt + Cortex-A53, TCG — desk only, not H700 hardware."
	echo
	echo "| Result | Check | Detail |"; echo "|---|---|---|"
	printf '%s' "$RESULTS"
} | tee "$REPORT" | { if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then tee -a "$GITHUB_STEP_SUMMARY"; else cat; fi; }
[ "$FAIL" -eq 0 ]
