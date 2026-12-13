#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# ab-update-test.sh — A/B update and rollback, end to end, in QEMU (docs/ro-root.md, phase 1). On a COPY of an
# A/B image (image/ro-root/build-ro-image.sh), booted through u-boot with the RAUC bootmeth
# (image/qemu/build-uboot-qemu.sh) and the card as an SD card:
#   boot 1      u-boot boots slot A; Linux marks it good, installs good.raucb (a signed RAUC bundle) into B
#   boot 2      u-boot boots slot B; settings written on boot 1 are still there; Linux marks B good and
#               installs bad.raucb into A (a system that resets before it is marked good, like a hang + watchdog)
#   boots 3-5   u-boot boots slot A three times, each time one try fewer; A never comes up
#   boot 6      u-boot skips A (no tries left) and boots B: the rollback. RAUC reports A bad; settings intact;
#               a bundle for another device and one from another signer are refused
#   boot 7      the newer of the two u-boot environment copies is corrupted first (a power cut during a save):
#               u-boot loads the other copy and still boots B
# Everything happens to copies in a temp dir: nothing touches a card or block device. QEMU is not the H700.
#
# usage: sudo image/qemu/ab-update-test.sh IMAGE-ab.img [MB] [U-BOOT]  -> IMAGE-ab.ab-update.txt (+ .qemu-ab-N.log)
# AB_STOP_AFTER=N stops after boot N and prints its in-guest report (debugging).
# Needs OUT (the image's directory) to hold the slot image and signing key from build-ro-image.sh.
set -euo pipefail
IMG=$(readlink -f "${1:?usage: ab-update-test.sh IMAGE-ab.img [MB] [U-BOOT]}"); MB=${2:-1024}
HERE=$(cd "$(dirname "$0")" && pwd); OUT=$(dirname "$IMG"); AB=$(basename "$IMG" .img)
UBOOT=$(readlink -f "${3:-$OUT/u-boot-qemu-ab.bin}")
[ -f "$UBOOT" ] || { echo "no u-boot for QEMU at $UBOOT (image/qemu/build-uboot-qemu.sh)" >&2; exit 2; }
for t in qemu-system-aarch64 sfdisk debugfs mcopy fw_printenv fsck.erofs mkfs.erofs mke2fs rauc; do
	command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
LOG() { echo "${IMG%.img}.qemu-ab-$1.log"; }

echo "== bundles: good (this build's slot image), bad (ro-init resets at once), wrong device, other signer"
mkdir -p "$W/bundles" "$W/o"
"$HERE/../ro-root/build-bundle.sh" "$OUT" ab-test-good >/dev/null && mv "$OUT/$AB-ab-test-good.raucb" "$W/bundles/good.raucb"
fsck.erofs --extract="$W/bad" "$OUT/$AB.system.erofs" >/dev/null
rm -f "$W/bad/usr/lib/reduxos/ro-init"
cat > "$W/bad/usr/lib/reduxos/ro-init" <<'BAD'
#!/bin/sh
# ab-update-test.sh: a deliberately broken system that never reaches multi-user
mountpoint -q /proc || mount -t proc proc /proc
# sysrq b restarts at once without draining the serial port's transmit buffer (kernel
# Documentation/admin-guide/sysrq.rst), so the marker can be lost (CI run 49158371704, boot 3).
# Write it to the kernel log too, and give the UART time to send it before the reset.
echo "REDUXOS-AB-TEST: bad slot is resetting before it is marked good" > /dev/kmsg 2>/dev/null
echo "REDUXOS-AB-TEST: bad slot is resetting before it is marked good" > /dev/console
sleep 2
echo 1 > /proc/sys/kernel/sysrq; echo b > /proc/sysrq-trigger
BAD
chmod 0755 "$W/bad/usr/lib/reduxos/ro-init"
mkfs.erofs -zlz4 "$W/bad.erofs" "$W/bad" >/dev/null; rm -rf "$W/bad"
"$HERE/../ro-root/build-bundle.sh" "$OUT" ab-test-bad "$W/bad.erofs" >/dev/null && mv "$OUT/$AB-ab-test-bad.raucb" "$W/bundles/bad.raucb"
# a bundle for another device (compatible differs), signed with this build's key
cp "$OUT/$AB.system.erofs" "$OUT/$AB.rauc-compatible" "$W/o/"; cp -a "$OUT/rauc-dev" "$W/o/"
echo "reduxos-otherdevice-qemu" > "$W/o/$AB.rauc-compatible"
"$HERE/../ro-root/build-bundle.sh" "$W/o" ab-test-wrong >/dev/null && mv "$W/o/$AB-ab-test-wrong.raucb" "$W/bundles/wrongcompat.raucb"
# a correct bundle signed by a key the image does not trust
cp "$OUT/$AB.rauc-compatible" "$W/o/"; rm -rf "$W/o/rauc-dev"; "$HERE/../ro-root/rauc-dev-ca.sh" "$W/o/rauc-dev" >/dev/null
"$HERE/../ro-root/build-bundle.sh" "$W/o" ab-test-other >/dev/null && mv "$W/o/$AB-ab-test-other.raucb" "$W/bundles/othersigner.raucb"
rm -rf "$W/o" "$W/bad.erofs"
mke2fs -q -t ext4 -L bundles -d "$W/bundles" "$W/bundles.img" "$(( $(du -sm "$W/bundles" | cut -f1) * 110 / 100 + 128 ))M"
rm -rf "$W/bundles"

echo "== card copy (SD card: a power of two in size), ab-check on its data partition"
cp --sparse=always "$IMG" "$W/disk.img"; SZ=$(( $(stat -c %s "$IMG") + (2 << 30) )); P2=1; while [ "$P2" -lt "$SZ" ]; do P2=$((P2 * 2)); done
truncate -s "$P2" "$W/disk.img"
part() { sfdisk -d "$W/disk.img" | awk -v p="disk.img$1 " -F'[=,]' 'index($0, p) > 0 {gsub(/ /,""); print $2, $4}'; }
read -r P1 _ < <(part 1); read -r P4 P4SIZE < <(part 4)
dd if="$W/disk.img" of="$W/p4" bs=512 skip="$P4" count="$P4SIZE" status=none
dbg() { debugfs -w -R "$1" "$W/p4" >/dev/null 2>&1; }
dbg "mkdir /qemu-test"; dbg "write $HERE/ab-check /qemu-test/ab-check"; dbg "sif /qemu-test/ab-check mode 0100755"
U=/overlay/etc/upper/systemd/system
for d in /overlay /overlay/etc /overlay/etc/upper /overlay/etc/upper/systemd $U $U/multi-user.target.wants; do dbg "mkdir $d"; done
printf '[Unit]\nAfter=multi-user.target h700-boot-ok.service\n[Service]\nType=simple\nExecStart=/data/qemu-test/ab-check\nStandardOutput=journal+console\n[Install]\nWantedBy=multi-user.target\n' > "$W/ab-check.service"
dbg "write $W/ab-check.service $U/ab-check.service"
dbg "symlink $U/multi-user.target.wants/ab-check.service /etc/systemd/system/ab-check.service"
debugfs -R "stat /qemu-test/ab-check" "$W/p4" 2>/dev/null | grep -q 'Mode: *0755' || { echo "could not put ab-check on the data partition" >&2; exit 1; }
dd if="$W/p4" of="$W/disk.img" bs=512 seek="$P4" conv=notrunc status=none; rm -f "$W/p4"
FAT="$W/disk.img@@$((P1*512))"

boot() {	# n -> one power-on until the guest powers off or resets
	timeout "${2:-2400}" qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 4 -m "$MB" -nographic -no-reboot -rtc base=1970-02-10T11:00:51 \
	  -bios "$UBOOT" -device sdhci-pci -drive "file=$W/disk.img,format=raw,if=none,id=tf1" -device sd-card,drive=tf1 \
	  -drive "file=$W/bundles.img,format=raw,if=none,id=bun,readonly=on" -device virtio-blk-device,drive=bun \
	  -netdev user,id=n0 -device virtio-net-device,netdev=n0 > "$(LOG "$1")" 2>&1 || true
	echo "boot $1: $(ubslot "$1") $(grep -aq 'REDUXOS-AB-TEST: bad slot' "$(LOG "$1")" && echo '(bad slot reset)')"
	# debugging: AB_STOP_AFTER=N prints boot N's report and stops there
	[ "${AB_STOP_AFTER:-0}" = "$1" ] && { rep "$1"; exit 3; }; return 0
}
ubslot() { grep -a -o 'Booting slot [AB], [0-9] of [0-9] tries left' "$(LOG "$1")" | head -1; }
rep() { sed -n 's/^.*ab-check\[[0-9]*\]: //p' "$(LOG "$1")" | tr -d '\r'; }
val() { printf '%s\n' "$1" | sed -n "s/^== $2: //p" | head -1; }
envpair() {	# host view of the environment pair on BOOT: "<newer file> <older file>" by the redundancy counter
	mcopy -o -n -i "$FAT" ::/uboot.env "$W/e1" && mcopy -o -n -i "$FAT" ::/uboot-redund.env "$W/e2" || return 1
	f1=$(od -An -tu1 -j4 -N1 "$W/e1" | tr -d ' '); f2=$(od -An -tu1 -j4 -N1 "$W/e2" | tr -d ' ')
	# counters wrap at 255 (u-boot env/common.c env_import_redund)
	if [ "$f1" = 255 ] && [ "$f2" = 0 ]; then echo "uboot-redund.env uboot.env"
	elif [ "$f2" = 255 ] && [ "$f1" = 0 ]; then echo "uboot.env uboot-redund.env"
	elif [ "$f1" -gt "$f2" ]; then echo "uboot.env uboot-redund.env"; else echo "uboot-redund.env uboot.env"; fi
}
hostenv() { printf '%s 0x0 0x10000\n%s 0x0 0x10000\n' "$W/e1" "$W/e2" > "$W/fw.cfg"; fw_printenv -c "$W/fw.cfg" -n "$1" 2>/dev/null || echo none; }

boot 1; boot 2
for n in 3 4 5; do boot "$n" 600; done
boot 6
read -r NEWER _ < <(envpair)
# corrupt the newer copy (bytes 0-15: CRC + counter + start of data), as a save cut off by power loss would
head -c 16 /dev/urandom > "$W/junk"
[ "$NEWER" = uboot.env ] && dd if="$W/junk" of="$W/e1" conv=notrunc status=none || dd if="$W/junk" of="$W/e2" conv=notrunc status=none
mcopy -o -i "$FAT" "$W/e1" ::/uboot.env; mcopy -o -i "$FAT" "$W/e2" ::/uboot-redund.env
HOSTAFTER=$(hostenv BOOT_ORDER)
boot 7

R1=$(rep 1); R2=$(rep 2); R6=$(rep 6); R7=$(rep 7)
PASS=0; FAIL=0; RESULTS=
check() { if [ "$2" = 0 ]; then PASS=$((PASS + 1)); RESULTS+="| PASS | $1 | $3 |"$'\n'; else FAIL=$((FAIL + 1)); RESULTS+="| **FAIL** | $1 | $3 |"$'\n'; fi; }
set +e
for n in 1 2 6 7; do R=$(rep "$n"); printf '%s\n' "$R" | grep -qx ABBEGIN && printf '%s\n' "$R" | grep -qx ABEND; check "boot $n reached multi-user and ran the check" $? "stage $(val "$R" stage)"; done
u=$(ubslot 1); [ "$u" = "Booting slot A, 3 of 3 tries left" ]; check "boot 1: u-boot booted slot A" $? "$u"
v="$(val "$R1" cmdline-slot) $(val "$R1" booted) $(val "$R1" root)"; [[ "$v" =~ ^A\ A\ .*p2\ erofs$ ]]; check "boot 1: Linux runs slot A (rauc.slot=A, RAUC agrees, root is partition 2)" $? "$v"
v=$(val "$R1" status); [[ "$v" == A=good* ]]; check "boot 1: slot A marked good" $? "$v; env $(val "$R1" env)"
v=$(val "$R1" install-good); [[ "$v" == rc=0* ]]; check "boot 1: signed bundle installed into slot B" $? "$v"
v=$(val "$R1" env-after); [ "$v" = "order=B,A A=3 B=3" ]; check "boot 1: RAUC made B first, with 3 tries" $? "$v; primary $(val "$R1" primary)"
u=$(ubslot 2); [ "$u" = "Booting slot B, 3 of 3 tries left" ]; check "boot 2: u-boot booted the updated slot B" $? "$u"
v="$(val "$R2" cmdline-slot) $(val "$R2" booted) $(val "$R2" root)"; [[ "$v" =~ ^B\ B\ .*p3\ erofs$ ]]; check "boot 2: Linux runs slot B (root is partition 3)" $? "$v"
v=$(val "$R2" probe); [ "$v" = stage1 ]; check "boot 2: settings written on slot A survived the update" $? "$v"
v=$(val "$R2" status); [[ "$v" == *B=good* ]]; check "boot 2: slot B marked good" $? "$v; env $(val "$R2" env)"
v=$(val "$R2" install-bad); [[ "$v" == rc=0* ]] && [ "$(val "$R2" env-after)" = "order=A,B A=3 B=3" ]; check "boot 2: broken bundle installed into slot A, A made first" $? "$v; $(val "$R2" env-after)"
for n in 3 4 5; do t=$((6 - n)); u=$(ubslot "$n"); [ "$u" = "Booting slot A, $t of 3 tries left" ] && grep -aq 'REDUXOS-AB-TEST: bad slot' "$(LOG "$n")"
	check "boot $n: u-boot tried the broken slot A ($t of 3 left); it reset without being marked good" $? "${u:-none}"; done
u=$(ubslot 6); [[ "$u" == "Booting slot B, "* ]]; check "boot 6: rollback, u-boot skipped A (no tries left) and booted B" $? "$u"
v="$(val "$R6" cmdline-slot) $(val "$R6" booted) $(val "$R6" root)"; [[ "$v" =~ ^B\ B\ .*p3\ erofs$ ]]; check "boot 6: Linux runs slot B after the rollback" $? "$v"
v=$(val "$R6" status); [[ "$v" == "A=bad B=good" ]]; check "boot 6: RAUC reports A bad, B good" $? "$v; env $(val "$R6" env)"
v=$(val "$R6" probe); [ "$v" = stage1 ]; check "boot 6: settings intact after the failed update" $? "$v"
v=$(val "$R6" wrong-compat); [ -n "$v" ] && [ "$v" != rc=0 ]; check "boot 6: a bundle for another device is refused" $? "${v:-none}"
v=$(val "$R6" unsigned); [ -n "$v" ] && [ "$v" != rc=0 ]; check "boot 6: a bundle from another signer is refused" $? "${v:-none}"
[ "$HOSTAFTER" != none ]; check "env pair: with the newer copy ($NEWER) corrupted, libubootenv reads the other" $? "BOOT_ORDER=$HOSTAFTER"
u=$(ubslot 7); [[ "$u" == "Booting slot B, "* ]] && [ "$(val "$R7" cmdline-slot)" = B ]; check "boot 7: u-boot loaded the surviving copy and booted B" $? "${u:-none}"
bad=$(grep -hE 'Kernel panic|Oops|BUG:|Call trace:|segfault' "$(LOG 1)" "$(LOG 2)" "$(LOG 6)" "$(LOG 7)" | head -3)
[ -z "$bad" ]; check "no panic/oops/BUG/segfault on the good boots" $? "${bad:-none}"
REPORT="${IMG%.img}.ab-update.txt"
{
	echo "### ReduxOS A/B update + rollback (RAUC + u-boot), QEMU: $PASS passed, $FAIL failed"
	echo
	echo "Seven power-ons of a copy of \`$(basename "$IMG")\` through u-boot $(strings "$UBOOT" | grep -m1 -o 'U-Boot 20[0-9.]*[^ ]*'), card on an emulated SD slot. QEMU virt + Cortex-A53, TCG: desk only, not H700 hardware."
	echo
	echo "| Result | Check | Detail |"; echo "|---|---|---|"
	printf '%s' "$RESULTS"
} | tee "$REPORT" | { if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then tee -a "$GITHUB_STEP_SUMMARY"; else cat; fi; }
[ "$FAIL" -eq 0 ]
