#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# R34 follow-up desk test (bench 3: "gpio-keys-gamepad configured in port 1" -> dead pad): with the raw pad and the
# combined "ReduxOS Gamepad" both present, does RetroArch give player 1 the combined pad whatever the order they appear
# in? Boots a small x86-64 Ubuntu 24.04 VM (mmdebstrap + Ubuntu's kernel, TCG; no image, no card) running RetroArch
# built from the SAME pinned source as the image (tools/build-retroarch.sh PIN, v1.22.2) for x86-64 with null video
# and audio, so the port logic (tasks/task_autodetect.c) is the shipped code. Configs: "base" = image/rootfs
# retroarch.cfg from BASE_REF (default origin/main), "fix" = the working tree's.
# Not tested here: the real gpio-keys/udevmon devices on the RG34XX-SP (bench row), RetroArch on arm64.
# usage: sudo tests/r34-port-order/run.sh RETROARCH_X86_64 [WORKDIR]
#   RETROARCH_X86_64: built from libretro/RetroArch at the PIN in tools/build-retroarch.sh with
#   ./configure --enable-udev --disable-{x11,wayland,qt,pulse,jack,kms,egl,opengl,vulkan,ffmpeg,freetype,sdl2,\
#   networking,discord,ssl,cheevos,online_updater,update_cores,update_assets,7zip,alsa,oss,materialui,xmb,ozone}
# needs mmdebstrap qemu-system-x86 e2fsprogs python3
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd)
RA=${1:?usage: run.sh RETROARCH_X86_64 [WORKDIR]}; W=${2:-$REPO/.work/r34-port-order}; BASE_REF=${BASE_REF:-origin/main}
mkdir -p "$W"
[ -f "$W/rootfs.tar" ] || mmdebstrap --variant=minbase \
	--include=systemd,systemd-sysv,udev,kmod,python3,linux-image-virtual,libudev1,liblzma5,libstdc++6,libcap2 \
	--customize-hook='printf "/dev/vda / ext4 defaults 0 1\n" > "$1/etc/fstab"' \
	noble "$W/rootfs.tar" "deb http://archive.ubuntu.com/ubuntu noble main universe"
rm -rf "$W/root"; mkdir "$W/root"; tar -xf "$W/rootfs.tar" -C "$W/root"
R=$W/root; C=$REPO/image/rootfs
install -D -m 0755 "$RA" "$R/usr/local/bin/retroarch"
mkdir -p "$R/etc/r34po" "$R/etc/retroarch"; cp -a "$C/etc/retroarch/autoconfig" "$R/etc/retroarch/"
git -C "$REPO" show "$BASE_REF:image/rootfs/etc/retroarch.cfg" > "$R/etc/r34po/base.cfg"
cp "$C/etc/retroarch.cfg" "$R/etc/r34po/fix.cfg"
install -m 0755 "$HERE/guest-check" "$R/usr/local/sbin/r34po-check"
printf '[Unit]\nAfter=multi-user.target\n[Service]\nType=oneshot\nExecStart=/bin/sh -c "sleep 5; /usr/local/sbin/r34po-check; systemctl poweroff"\nStandardOutput=journal+console\n[Install]\nWantedBy=multi-user.target\n' > "$R/etc/systemd/system/r34po-check.service"
chroot "$R" systemctl enable r34po-check.service >/dev/null 2>&1
rm -f "$W/disk.img"; truncate -s 2G "$W/disk.img"; mkfs.ext4 -q -F -d "$R" "$W/disk.img"
K=$(ls "$R"/boot/vmlinuz-* | head -1)
timeout 2400 qemu-system-x86_64 -M q35 -m 1024 -smp 2 -nographic -no-reboot -kernel "$K" \
	-append "root=/dev/vda rw console=ttyS0 quiet systemd.show_status=0" \
	-drive "file=$W/disk.img,format=raw,if=virtio" > "$W/r34po.log" 2>&1 || true
grep -a '== r34po' "$W/r34po.log" | sed 's/^.*sh\[[0-9]*\]: //'
grep -aq '== r34po-fix: ok' "$W/r34po.log"
