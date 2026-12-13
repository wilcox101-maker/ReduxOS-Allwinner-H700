#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# R34 desk test: does the udevmon config merge two input devices into one "ReduxOS Gamepad", with the
# sources grabbed? Boots a small x86-64 Ubuntu 24.04 VM (mmdebstrap + Ubuntu's own kernel, TCG; no image,
# no card) with this repo's /etc/interception files. udevmon skips uinput-made (virtual) devices, so the
# two sources are QEMU's virtio keyboard and tablet, named in a test copy of the config in place of
# gpio-keys-gamepad and adc-joystick; the host sends a key and two axis values over QMP.
# Not tested here: the real device names on the RG34XX-SP (bench row), RetroArch's binds (bench row).
# usage: sudo tests/r34-input-merge/run.sh [WORKDIR]    needs mmdebstrap qemu-system-x86 e2fsprogs python3
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd); W=${1:-$REPO/.work/r34-vm}
mkdir -p "$W"
rm -rf "$W/root"; mmdebstrap --variant=minbase \
	--include=systemd,systemd-sysv,udev,kmod,interception-tools,python3,linux-image-virtual,procps \
	--customize-hook='printf "/dev/vda / ext4 defaults 0 1\n" > "$1/etc/fstab"' \
	noble "$W/root" "deb http://archive.ubuntu.com/ubuntu noble main universe"
R=$W/root; C=$REPO/image/rootfs
cp -a "$C/etc/interception/." "$R/etc/interception/"
install -D -m 0644 "$C/etc/systemd/system/udevmon.service.d/60-reduxos.conf" "$R/etc/systemd/system/udevmon.service.d/60-reduxos.conf"
# test-only substitutions: the QEMU devices stand in for the two RG34XX-SP sources; KEY_A is added so the
# virtio keyboard's key can pass (guest-check also checks the rest is exactly the RG34XX-SP pad's key set)
sed -i 's/NAME: gpio-keys-gamepad/NAME: QEMU Virtio Keyboard/; s/NAME: adc-joystick/NAME: QEMU Virtio Tablet/' "$R/etc/interception/udevmon.yaml"
grep -q 'NAME: QEMU Virtio Keyboard' "$R/etc/interception/udevmon.yaml" && grep -q 'NAME: QEMU Virtio Tablet' "$R/etc/interception/udevmon.yaml"
sed -i 's/EV_KEY: \[BTN_SOUTH,/EV_KEY: [KEY_A, BTN_SOUTH,/' "$R/etc/interception/reduxos-gamepad.yaml"
install -m 0755 "$HERE/guest-check" "$R/usr/local/sbin/r34-check"
printf '[Unit]\nAfter=multi-user.target\n[Service]\nType=oneshot\nExecStart=/bin/sh -c "sleep 5; /usr/local/sbin/r34-check; systemctl poweroff"\nStandardOutput=journal+console\n[Install]\nWantedBy=multi-user.target\n' > "$R/etc/systemd/system/r34-check.service"
chroot "$R" systemctl enable udevmon.service r34-check.service >/dev/null 2>&1
rm -f "$W/disk.img" "$W/qmp.sock"; truncate -s 2G "$W/disk.img"; mkfs.ext4 -q -F -d "$R" "$W/disk.img"
K=$(ls "$R"/boot/vmlinuz-* | head -1)
timeout 900 qemu-system-x86_64 -M q35 -m 1024 -smp 2 -nographic -no-reboot -kernel "$K" \
	-append "root=/dev/vda rw console=ttyS0 quiet systemd.show_status=0" -drive "file=$W/disk.img,format=raw,if=virtio" \
	-device virtio-keyboard-pci -device virtio-tablet-pci -qmp "unix:$W/qmp.sock,server,nowait" > "$W/r34.log" 2>&1 &
Q=$!
sleep 5; timeout 900 python3 "$HERE/qmp-send.py" "$W/r34.log" "$W/qmp.sock" >/dev/null
wait $Q || true
grep -a '== r34' "$W/r34.log" | sed 's/^.*sh\[[0-9]*\]: //'
! grep -a '== r34-' "$W/r34.log" | grep -q FAIL && [ "$(grep -ac '== r34-[a-z]*: ok' "$W/r34.log")" = 4 ]
