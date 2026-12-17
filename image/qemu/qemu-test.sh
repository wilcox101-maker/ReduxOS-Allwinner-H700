#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# usage: qemu-test.sh IMAGE.img [MB] -> IMAGE.qemu-<MB>.log
# Boots a COPY of the image in QEMU (virt, Cortex-A53, TCG), kernel/initrd taken from its FAT partition,
# root from its partition 2 by PARTUUID. The copy is enlarged to 3 GiB to exercise first-boot growth and
# gets guest-check + frontend-check.py injected (debugfs) so it reports and powers off. The original image
# is never changed and nothing touches a block device. QEMU is not the H700: this proves userspace, first
# boot and image layout, not the board's hardware.
# Virtual RG34XX-SP screen: a virtio-gpu output the size of the panel (720x480). When guest-check prints
# "== shot: NAME", screen.py grabs it over QMP into <image>.qemu-<MB>.screen.png/.txt. It proves what the
# software draws on KMS, not the H700 display engine, TCON or panel. virtio-mmio runs in virtio 1.0 (modern) mode:
# QEMU's mmio default is legacy, and the virtio_gpu driver refuses a device without VIRTIO_F_VERSION_1 (-ENODEV).
set -euo pipefail
IMG=$(readlink -f "$1"); MB=${2:-512}; HERE=$(cd "$(dirname "$0")" && pwd)
for t in qemu-system-aarch64 sfdisk mcopy mtype mdir debugfs; do
	command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
cp --reflink=auto "$IMG" "$W/disk.img"; truncate -s 3G "$W/disk.img"
read -r P1 P2 < <(sfdisk -d "$W/disk.img" | awk -F'start= *' '/start=/{split($2,a,",");printf "%s ", a[1]} END{print ""}')
FAT="$W/disk.img@@$((P1*512))"
# kernel and initrd: plain names if present, else the versioned files u-boot-menu installs
pick() { mdir -b -i "$FAT" :: | sed 's|.*/||' | grep -m1 "^$1" || true; }
K=vmlinuz; mcopy -n -i "$FAT" "::/$K" "$W/vmlinuz" 2>/dev/null || { K=$(pick vmlinuz-); mcopy -n -i "$FAT" "::/$K" "$W/vmlinuz"; }
INITRD=(); I=$(pick initrd.img)
if [ -n "$I" ] && mcopy -n -i "$FAT" "::/$I" "$W/initrd" 2>/dev/null; then INITRD=(-initrd "$W/initrd"); fi
P2SIZE=$(sfdisk -d "$W/disk.img" | awk -F'size= *' '/img2/{split($2,a,",");print a[1]}')
dd if="$W/disk.img" of="$W/p2" bs=512 skip="$P2" count="$P2SIZE" status=none
inject() { debugfs -w -R "write $1 $2" "$W/p2" >/dev/null 2>&1; debugfs -w -R "sif $2 mode 0100755" "$W/p2" >/dev/null 2>&1; }
inject "$HERE/guest-check" /usr/local/sbin/guest-check
inject "$HERE/frontend-check.py" /usr/local/sbin/frontend-check.py
inject "$HERE/r39-check" /usr/local/sbin/r39-check
# Virtual controls (vpad.py): the handheld's five input devices through uinput, created before the player's
# session starts so the menu finds them as it does on the device; guest-check drives them through /run/vpad.
# Buttons and sticks enter through the image's mux (udevmon does not grab uinput-made devices; vpad.py header).
inject "$HERE/vpad.py" /usr/local/sbin/vpad
printf '[Unit]\nDescription=QEMU test: virtual RG34XX-SP controls\nAfter=systemd-udevd.service udevmon.service\nBefore=getty@tty1.service\n[Service]\nType=notify\nTimeoutStartSec=90\nExecStart=/usr/local/sbin/vpad\nStandardOutput=journal+console\n[Install]\nWantedBy=multi-user.target\n' > "$W/vpad.service"
debugfs -w -R "write $W/vpad.service /etc/systemd/system/vpad.service" "$W/p2" >/dev/null 2>&1
debugfs -w -R "symlink /etc/systemd/system/multi-user.target.wants/vpad.service /etc/systemd/system/vpad.service" "$W/p2" >/dev/null 2>&1
# R41: the image's fstab, to prove first boot leaves it unchanged
debugfs -R "cat /etc/fstab" "$W/p2" 2>/dev/null | sha256sum | cut -c1-64 > "$W/fstab.sha"
debugfs -w -R "write $W/fstab.sha /usr/local/sbin/r41-fstab.sha" "$W/p2" >/dev/null 2>&1
# PANEL-A: a SYNTHETIC panel file (header only, no init data; not stock-derived) on the copy's BOOT
# partition, to show first boot installs it. QEMU has no SPI panel, so binding is a bench row.
{ printf 'PANEL-FIRMWARE\0\001'; head -c 96 /dev/zero; } > "$W/test.panel"
mmd -i "$FAT" ::/reduxos ::/reduxos/panels 2>/dev/null || mmd -i "$FAT" ::/reduxos/panels 2>/dev/null || true
mcopy -o -i "$FAT" "$W/test.panel" "::/reduxos/panels/anbernic,rg34xx-sp-panel.panel"
printf '[Unit]\nAfter=multi-user.target\n[Service]\nType=simple\nExecStart=/usr/local/sbin/guest-check\nStandardOutput=journal+console\n[Install]\nWantedBy=multi-user.target\n' > "$W/guest-check.service"
debugfs -w -R "write $W/guest-check.service /etc/systemd/system/guest-check.service" "$W/p2" >/dev/null 2>&1
debugfs -w -R "symlink /etc/systemd/system/multi-user.target.wants/guest-check.service /etc/systemd/system/guest-check.service" "$W/p2" >/dev/null 2>&1
dd if="$W/p2" of="$W/disk.img" bs=512 seek="$P2" conv=notrunc status=none
APPEND=$(mtype -i "$FAT" ::/extlinux/extlinux.conf | awk '/^[ \t]*append/{sub(/^[ \t]*append /,""); print; exit}' | sed 's/console=ttyS0,115200/console=ttyAMA0/; s/ quiet//')
# R39: two test "games cards" for r39-check (virtio disks; r39-check gives them the TF2 slot path).
#  tf2vfat : MBR, partition 1 FAT32 label TF2, stock layout (Roms/GBA/test.gba, saves_RA, states_RA), dirty bit set
#  tf2exfat: partitionless exFAT label TF2, empty, clean
for t in mkfs.vfat mkfs.exfat mmd; do command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
truncate -s 255M "$W/c1p"; mkfs.vfat -F 32 -n TF2 "$W/c1p" >/dev/null
mmd -i "$W/c1p" ::/Roms ::/Roms/GBA ::/saves_RA ::/states_RA; printf 'r39\n' > "$W/t.gba"; mcopy -i "$W/c1p" "$W/t.gba" ::/Roms/GBA/test.gba
printf '\x01' | dd of="$W/c1p" bs=1 seek=$((0x41)) count=1 conv=notrunc status=none   # FAT32 dirty bit (as after a power loss)
truncate -s 256M "$W/card-vfat.img"; echo 'start=2048, type=c' | sfdisk -q "$W/card-vfat.img"
dd if="$W/c1p" of="$W/card-vfat.img" bs=1M seek=1 conv=notrunc status=none; rm -f "$W/c1p"
truncate -s 256M "$W/card-exfat.img"; mkfs.exfat -L TF2 "$W/card-exfat.img" >/dev/null
CARDS=(-drive "file=$W/card-vfat.img,format=raw,if=none,id=c1" -device virtio-blk-device,drive=c1,serial=tf2vfat
       -drive "file=$W/card-exfat.img,format=raw,if=none,id=c2" -device virtio-blk-device,drive=c2,serial=tf2exfat)
OUTLOG="${IMG%.img}.qemu-$MB.log"; : > "$OUTLOG"
echo "kernel $K${INITRD:+, initrd $I}; append: $APPEND"
QMP="$W/qmp.sock"; SHOT="${IMG%.img}.qemu-$MB.screen"; rm -f "$SHOT".ppm "$SHOT".png "$SHOT".txt "$SHOT"-*.png "$SHOT"-*.txt
# guest-check prints "== shot: NAME" and waits; each new NAME is grabbed once ("menu" -> .screen.png, others
# -> .screen-NAME.png). Shots: menu, then the controls walk (down, up, a, b, stick).
( done_=" "; for _ in $(seq 1 1800); do
	for n in $(grep -ao '== shot: [a-z0-9-]*' "$OUTLOG" | awk '{print $3}'); do
		case "$done_" in *" $n "*) continue ;; esac; done_="$done_$n "
		f="$SHOT"; [ "$n" = menu ] || f="$SHOT-$n"
		python3 -I "$HERE/screen.py" grab "$QMP" "$f.ppm" && python3 -I "$HERE/screen.py" check "$f.ppm" "$f.png" "$f.txt" >/dev/null
		rm -f "$f.ppm"
	done
	case "$done_" in *" stick "*) break ;; esac; sleep 1
  done ) & WATCH=$!
# R41: start the guest clock where the device's sun6i RTC starts (bench 1: 1970-02-10), not at the host's time.
timeout 3600 qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 4 -m "$MB" -nographic -no-reboot -rtc base=1970-02-10T11:00:51 \
  -kernel "$W/vmlinuz" "${INITRD[@]}" -append "$APPEND" \
  -drive "file=$W/disk.img,format=raw,if=none,id=hd0" -device virtio-blk-device,drive=hd0,serial=root "${CARDS[@]}" \
  -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
  -global virtio-mmio.force-legacy=false -device virtio-gpu-device,xres=720,yres=480 -qmp "unix:$QMP,server=on,wait=off" > "$OUTLOG" 2>&1 || true
kill "$WATCH" 2>/dev/null || true; wait "$WATCH" 2>/dev/null || true
echo "log: $OUTLOG"
