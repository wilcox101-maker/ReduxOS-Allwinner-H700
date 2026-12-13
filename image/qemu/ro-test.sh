#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# ro-test.sh — boot a COPY of an A/B read-only test image (image/ro-root/build-ro-image.sh) twice under QEMU
# (virt, Cortex-A53, TCG), through u-boot with the A/B slot logic (image/qemu/build-uboot-qemu.sh) and the card
# as an SD card, and fail unless:
#   boot 1: u-boot booted slot A from the slot's own boot.scr, Linux marked it good; the root is erofs and read-only, /etc /opt are writable overlays, /roms read-only (no card), /var /home /root are
#           bound from the data partition, the data partition grew to the disk, per-unit identity was made,
#           firewall on, SSH off, the frontend is present;
#   boot 2: what boot 1 wrote is still there and the identity (machine-id, SSH host keys) did not change.
# ro-check and its unit go on the copy's DATA partition (debugfs), never into the system image. The original
# image is not changed; nothing touches a card or block device. QEMU is not the H700 (docs/ro-root.md).
#
# usage: sudo image/qemu/ro-test.sh IMAGE-ab.img [MB] [U-BOOT]   -> IMAGE-ab.ro-test.txt (+ .qemu-ro-{1,2}.log)
#   U-BOOT defaults to u-boot-qemu-ab.bin next to the image (image/qemu/build-uboot-qemu.sh)
set -euo pipefail
IMG=$(readlink -f "${1:?usage: ro-test.sh IMAGE-ab.img [MB] [U-BOOT]}"); MB=${2:-512}; HERE=$(cd "$(dirname "$0")" && pwd)
UBOOT=$(readlink -f "${3:-$(dirname "$IMG")/u-boot-qemu-ab.bin}")
[ -f "$UBOOT" ] || { echo "no u-boot for QEMU at $UBOOT (image/qemu/build-uboot-qemu.sh)" >&2; exit 2; }
for t in qemu-system-aarch64 sfdisk debugfs; do
	command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
# QEMU's SD card must be a power of two in size: the copy grows to the next one with at least 2 GiB to spare
cp --sparse=always "$IMG" "$W/disk.img"; SZ=$(( $(stat -c %s "$IMG") + (2 << 30) )); P2=1; while [ "$P2" -lt "$SZ" ]; do P2=$((P2 * 2)); done
truncate -s "$P2" "$W/disk.img"
part() { sfdisk -d "$W/disk.img" | awk -v p="disk.img$1 " -F'[=,]' 'index($0, p) > 0 {gsub(/ /,""); print $2, $4}'; }
read -r P4 P4SIZE < <(part 4)
[ -n "${P4:-}" ] || { echo "no partition 4 (data): not an A/B image?" >&2; exit 2; }
dd if="$W/disk.img" of="$W/p4" bs=512 skip="$P4" count="$P4SIZE" status=none
dbg() { debugfs -w -R "$1" "$W/p4" >/dev/null 2>&1; }
dbg "mkdir /qemu-test"; dbg "write $HERE/ro-check /qemu-test/ro-check"; dbg "sif /qemu-test/ro-check mode 0100755"
U=/overlay/etc/upper/systemd/system
for d in /overlay /overlay/etc /overlay/etc/upper /overlay/etc/upper/systemd $U $U/multi-user.target.wants; do dbg "mkdir $d"; done
printf '[Unit]\nAfter=multi-user.target\n[Service]\nType=simple\nExecStart=/data/qemu-test/ro-check\nStandardOutput=journal+console\n[Install]\nWantedBy=multi-user.target\n' > "$W/ro-check.service"
dbg "write $W/ro-check.service $U/ro-check.service"
dbg "symlink $U/multi-user.target.wants/ro-check.service /etc/systemd/system/ro-check.service"
debugfs -R "stat /qemu-test/ro-check" "$W/p4" 2>/dev/null | grep -q 'Mode: *0755' || { echo "could not put ro-check on the data partition" >&2; exit 1; }
dd if="$W/p4" of="$W/disk.img" bs=512 seek="$P4" conv=notrunc status=none; rm -f "$W/p4"
for n in 1 2; do
	timeout 2400 qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 4 -m "$MB" -nographic -no-reboot -rtc base=1970-02-10T11:00:51 \
	  -bios "$UBOOT" -device sdhci-pci -drive "file=$W/disk.img,format=raw,if=none,id=tf1" -device sd-card,drive=tf1 \
	  -netdev user,id=n0 -device virtio-net-device,netdev=n0 > "${IMG%.img}.qemu-ro-$n.log" 2>&1 || true
	echo "boot $n: ${IMG%.img}.qemu-ro-$n.log"
done

out() { sed -n 's/^.*ro-check\[[0-9]*\]: //p' "${IMG%.img}.qemu-ro-$1.log" | tr -d '\r'; }
O1=$(out 1); O2=$(out 2)
val() { printf '%s\n' "$1" | sed -n "s/^== $2: //p" | head -1; }
PASS=0; FAIL=0; RESULTS=
check() { if [ "$2" = 0 ]; then PASS=$((PASS + 1)); RESULTS+="| PASS | $1 | $3 |"$'\n'; else FAIL=$((FAIL + 1)); RESULTS+="| **FAIL** | $1 | $3 |"$'\n'; fi; }
set +e
for n in 1 2; do O=$O1; [ $n = 2 ] && O=$O2
	printf '%s\n' "$O" | grep -qx GCBEGIN && printf '%s\n' "$O" | grep -qx GCEND; check "boot $n reached multi-user, check ran" $? "boot=$(val "$O" boot)"
	s=$(val "$O" system); [ "$s" = running ]; check "boot $n: systemd state is running" $? "${s:-none} $(printf '%s\n' "$O" | sed -n '/^== system/{n;p}' | grep -v '^==' | head -3 | paste -sd';')"
done
r=$(val "$O1" root); [ "$r" = "erofs ro" ]; check "root is the erofs system slot, mounted read-only" $? "${r:-none}"
w=$(val "$O1" root-write); [ "$w" = refused ]; check "writing to the system image is refused" $? "${w:-none}"
for d in etc opt; do v=$(val "$O1" "layer-$d"); [ "$v" = "overlay writable" ]; check "/$d is a writable overlay over the image" $? "${v:-none}"; done
for d in var home root; do v=$(val "$O1" "bind-$d"); [ "$v" = "data writable" ]; check "/$d is bound from the data partition, writable" $? "${v:-none}"; done
ub=$(grep -a -o 'Booting slot [AB], [0-9] of [0-9] tries left' "${IMG%.img}.qemu-ro-1.log" | head -1)
[ "$ub" = "Booting slot A, 3 of 3 tries left" ]; check "u-boot (RAUC bootmeth) booted slot A on the first boot" $? "${ub:-none}"
mg=$(val "$O1" slot); [ "$mg" = "A good BOOT_A_LEFT=3" ]; check "Linux booted slot A (rauc.slot=A) and marked it good (tries back to 3)" $? "${mg:-none}"
ri=$(val "$O1" ro-init); printf '%s' "$ri" | grep -q 'persist=1'; check "ro-init mounted the data partition (persistent)" $? "${ri:-none}"
dt=$(val "$O1" data); [[ "$dt" =~ ^([0-9]+)M\ ext4$ ]] && [ "${BASH_REMATCH[1]}" -ge 2048 ]; check "first boot grew the data partition to the disk (≥ 2 GiB)" $? "${dt:-none}; $(printf '%s\n' "$O1" | grep -o 'data grown: [0-9]* -> [0-9]* bytes' | head -1)"
mid=$(val "$O1" machine-id); [[ "$mid" =~ ^[0-9a-f]{32}$ ]]; check "per-unit machine-id made on first boot" $? "${mid:-none}"
k=$(val "$O1" 'ssh host keys'); [ "${k%% *}" -ge 3 ] 2>/dev/null; check "per-unit SSH host keys made on first boot" $? "${k:-none}"
fw=$(val "$O1" firewall); [ "$fw" = "active 1" ]; check "firewall active, inbound policy drop" $? "${fw:-none}"
sd=$(val "$O1" ssh); [ "$sd" = "enabled=disabled,disabled active=inactive,inactive" ]; check "SSH off and not enabled (no owner key; first-boot presets did not turn it on)" $? "${sd:-none}"
rm=$(val "$O1" roms); [ "$rm" = refused ]; check "/roms read-only with no games card (R39: nothing written to the system)" $? "${rm:-none}"
fe=$(val "$O1" frontend); [ "$fe" = "player=yes ra=yes" ]; check "frontend present (player, retroarch)" $? "${fe:-none}"
c=$(val "$O1" cmdline); printf '%s' "$c" | grep -q 'rootfstype=erofs init=/usr/lib/reduxos/ro-init'; check "boot menu passes rootfstype=erofs init=ro-init" $? "$(printf '%s' "$c" | cut -c1-120)"
p=$(val "$O2" persisted); [ "$p" = "etc=probe var=probe home=probe" ]; check "boot 2: files written to /etc, /var and /home on boot 1 survived" $? "${p:-none}"
id=$(val "$O2" identity); [ "$id" = "machine-id=same hostkeys=same" ]; check "boot 2: machine-id and SSH host keys unchanged" $? "${id:-none}"
j=$(val "$O2" journal); [ "${j%% *}" = persistent ] && [ "${j##* }" -ge 2 ] 2>/dev/null; check "boot 2: journal persistent across boots (on data)" $? "${j:-none}"
bad=$(grep -hE 'Kernel panic|Oops|BUG:|Call trace:|segfault' "${IMG%.img}".qemu-ro-[12].log | head -3)
[ -z "$bad" ]; check "no panic/oops/BUG/segfault in either log" $? "${bad:-none}"
RESULTS+="| info | system image | $(cat "${IMG%.img}.erofs-size.txt" 2>/dev/null || echo '?') |"$'\n'
RESULTS+="| info | memory (boot 1) | $(printf '%s\n' "$O1" | awk '/^Mem:/ {print $NF " MB available of " $2}') |"$'\n'
REPORT="${IMG%.img}.ro-test.txt"
{
	echo "### ReduxOS A/B read-only image (phase 0), QEMU: $PASS passed, $FAIL failed"
	echo
	echo "Two boots of \`$(basename "$IMG")\`. QEMU virt + Cortex-A53, TCG: desk only, not H700 hardware."
	echo
	echo "| Result | Check | Detail |"; echo "|---|---|---|"
	printf '%s' "$RESULTS"
} | tee "$REPORT" | { if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then tee -a "$GITHUB_STEP_SUMMARY"; else cat; fi; }
[ "$FAIL" -eq 0 ]
