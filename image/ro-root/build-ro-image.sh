#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# build-ro-image.sh — the read-only A/B system image (docs/ro-root.md, phases 0-1): from a finished
# build-image.sh output, make a QEMU-only card image with the A/B layout:
#   BOOT (FAT32: u-boot environment pair, owner files) | system-a (erofs, read-only, holds its own /boot:
#   kernel, DTBs, extlinux.conf, boot.scr) | system-b (empty spare slot) | data (ext4, grown on first boot)
# The system image is the same rootfs build-image.sh made, plus ro-init (init=), an fstab for the layout, the
# RAUC configuration and keyring (image/ro-root/rauc/), and an empty /data mount point. u-boot's RAUC bootmeth
# (uboot/config/ab.config) picks the slot and runs its /boot/boot.scr. Sizes: image/devices/$DEVICE/ab-layout.env.
#
# usage: sudo [RAUC_KEYRING=<ca.pem>] image/ro-root/build-ro-image.sh OUT   (OUT = build-image.sh's output dir)
# Writes in OUT: <name>-ab.img (+ .sha256, .erofs-size.txt), <name>-ab.system.erofs (the slot image, input of
# image/ro-root/build-bundle.sh) and <name>-ab.rauc-compatible. Without RAUC_KEYRING it makes a throwaway
# development CA in OUT/rauc-dev/ (the key never enters the image; never a release key) and trusts only that.
# QEMU images only: it refuses an image that has a bootloader (name without -qemu), and it never touches a card
# or block device.
# Host: erofs-utils (mkfs.erofs), genimage, dosfstools, mtools, e2fsprogs, u-boot-tools (mkimage), openssl;
# aarch64 binfmt on non-arm64 hosts.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); IMGDIR=$(dirname "$HERE")
OUT=$(readlink -f "${1:?usage: build-ro-image.sh OUT}")
[ "$(id -u)" = 0 ] || { echo "run as root (the rootfs is root-owned)" >&2; exit 1; }
for t in mkfs.erofs genimage mkfs.vfat mke2fs mkimage openssl; do command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
[ -f "$OUT/rootfs/etc/reduxos-release" ] || { echo "no finished build in $OUT (rootfs/etc/reduxos-release)" >&2; exit 2; }
SRC=$(ls "$OUT"/reduxos-*.img 2>/dev/null | grep -v -- '-ab\.img$' | head -1 || true)
[ -n "$SRC" ] || { echo "no build-image.sh image in $OUT" >&2; exit 2; }
NAME=$(basename "$SRC" .img)
case $NAME in *-qemu*) ;; *) echo "$NAME has a bootloader: A/B images are QEMU only until the maintainer's yes (docs/ro-root.md)" >&2; exit 2 ;; esac
DEVICE=$(sed -n 's/^DEVICE=//p' "$OUT/rootfs/etc/reduxos-release")
LAYOUT="$IMGDIR/devices/$DEVICE/ab-layout.env"
[ -f "$LAYOUT" ] || { echo "no A/B layout for device '$DEVICE': $LAYOUT" >&2; exit 2; }
# shellcheck source=/dev/null
. "$LAYOUT"
: "${BOOT_MB:?}" "${SLOT_MB:?}" "${DATA_MB:?}"
DISK_SIG=${DISK_SIG:-0x48373030}
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(date -r "$OUT/rootfs/etc/reduxos-release" +%s)}
AB="$NAME-ab"; W="$OUT/ab"; log() { printf '== %s\n' "$*"; }

log "1. system tree (hard-linked copy of the rootfs; changed files are replaced, never edited in place)"
rm -rf "$W"; mkdir -p "$W/gen/boot/reduxos" "$W/gen/data" "$W/genimage"
cp -al "$OUT/rootfs" "$W/sys"
SIG=$(printf '%08x' "$DISK_SIG")
COMPAT="reduxos-$DEVICE-qemu"   # a QEMU bundle must never install on a device
put() { rm -f "$2"; install -D -m "${3:-0644}" "$1" "$2"; touch -d "@$SOURCE_DATE_EPOCH" "$2"; }   # never write through a hard link
install -D -m 0755 "$HERE/ro-init" "$W/sys/usr/lib/reduxos/ro-init"
install -d -m 0755 "$W/sys/data"
# The slot keeps its own /boot (kernel, DTBs, boot menu: they must match the slot's modules). The BOOT FAT holds
# the u-boot environment pair and the owner's files (reduxos/: SSH key, panel file); it is mounted at
# /boot/firmware, and /boot/reduxos points there, so the image's scripts read the owner's files as before.
install -d -m 0755 "$W/sys/boot/firmware"
[ -d "$W/sys/boot/reduxos" ] && cp -a "$W/sys/boot/reduxos/." "$W/gen/boot/reduxos/"
rm -rf "$W/sys/boot/reduxos"; ln -s firmware/reduxos "$W/sys/boot/reduxos"
# Both environment files exist from the start, zero-filled (a bad CRC, so u-boot starts from its built-in
# environment): libubootenv refuses a redundant pair with a file missing, and u-boot's first save writes only one.
head -c 65536 /dev/zero > "$W/gen/boot/uboot.env"; cp "$W/gen/boot/uboot.env" "$W/gen/boot/uboot-redund.env"
printf 'ReduxOS A/B card. BOOT holds the u-boot environment (uboot.env, uboot-redund.env: do not edit) and your\nown files in reduxos/ (authorized_keys, panels/). The system is in the two read-only slots.\n' > "$W/gen/boot/README.txt"
printf '# ReduxOS A/B layout: / is the read-only erofs slot (root= on the kernel line); /data is mounted by ro-init.\nLABEL=BOOT\t/boot/firmware\tvfat\tdefaults,noatime,umask=0077\t0\t2\nLABEL=data\t/data\text4\tdefaults,noatime\t0\t0\n' > "$W/fstab"
put "$W/fstab" "$W/sys/etc/fstab"
# u-boot keeps a redundant environment pair on BOOT (uboot/config/ab.config); libubootenv reads both copies
printf '# SPDX-License-Identifier: GPL-2.0-only\n# A/B layout: redundant u-boot environment on the BOOT FAT (uboot/config/ab.config). Size = CONFIG_ENV_SIZE.\n/boot/firmware/uboot.env 0x0000 0x10000\n/boot/firmware/uboot-redund.env 0x0000 0x10000\n' > "$W/fw_env.config"
put "$W/fw_env.config" "$W/sys/etc/fw_env.config"
# RAUC: system.conf + keyring. Release images take the maintainer's CA (RAUC_KEYRING); otherwise a throwaway
# development CA is made per build in OUT/rauc-dev (its key stays there; builds do not trust each other).
if [ -n "${RAUC_KEYRING:-}" ]; then
	KEYRING=$(readlink -f "$RAUC_KEYRING"); KR_KIND=release
else
	KEYRING="$OUT/rauc-dev/cert.pem"; KR_KIND=development
	"$HERE/rauc-dev-ca.sh" "$OUT/rauc-dev"
fi
openssl x509 -noout -in "$KEYRING" >/dev/null 2>&1 || { echo "RAUC keyring $KEYRING is not a PEM certificate" >&2; exit 2; }
sed -e "s|@COMPATIBLE@|$COMPAT|" -e "s|@SIG@|$SIG|g" "$HERE/rauc/system.conf.in" > "$W/system.conf"
put "$W/system.conf" "$W/sys/etc/rauc/system.conf"; put "$KEYRING" "$W/sys/etc/rauc/keyring.pem"
echo "$COMPAT" > "$OUT/$AB.rauc-compatible"
echo "RAUC: compatible=$COMPAT, keyring: $KR_KIND ($(openssl x509 -noout -subject -in "$KEYRING" | sed 's/^subject=//'))"
# mark-good (h700-boot-ok) writes the environment on BOOT
install -d "$W/sys/etc/systemd/system/h700-boot-ok.service.d"
printf '# A/B layout: the u-boot environment is on BOOT, at /boot/firmware\n[Unit]\nRequiresMountsFor=/boot/firmware\n' \
	> "$W/sys/etc/systemd/system/h700-boot-ok.service.d/60-ab.conf"
ARGS="rootfstype=erofs init=/usr/lib/reduxos/ro-init"
# The slot's boot menu: every path under /boot (u-boot reads the erofs slot itself), root= is the slot u-boot
# picked (MBR PARTUUID <disk signature>-0<partition>) and ${raucargs} tells RAUC which slot booted; u-boot fills
# both in at boot (boot/pxe_utils.c expands ${...} in append). QEMU images use QEMU virt's PL011 console.
for f in "$W"/sys/boot/extlinux/extlinux*.conf; do
	[ -f "$f" ] || continue
	sed -E -e 's@^([ \t]*(linux|kernel|initrd|fdt|fdtdir|devicetree|devicetreedir) )/@\1/boot/@' \
	    -e '/^[ \t]*append /{s@(^|[ \t])root=[^ \t]+@\1root=PARTUUID='"$SIG"'-0${distro_rootpart} ${raucargs}@; s@^([ \t]*append )@\1'"$ARGS"' @; s@console=ttyS0,115200@console=ttyAMA0@}' \
	    "$f" > "$W/x.conf"
	put "$W/x.conf" "$f"
done
X="$W/sys/boot/extlinux/extlinux.conf"
grep -q "init=/usr/lib/reduxos/ro-init" "$X" && grep -qF "root=PARTUUID=$SIG-0\${distro_rootpart} \${raucargs}" "$X" &&
	grep -qE '^[[:space:]]*linux /boot/' "$X" || { echo "extlinux.conf: not rewritten for the slot" >&2; sed -n '1,20p' "$X" >&2; exit 1; }
mkimage -A arm64 -O linux -T script -C none -n "ReduxOS A/B slot boot" -d "$HERE/rauc/boot.cmd" "$W/boot.scr" >/dev/null
put "$W/boot.scr" "$W/sys/boot/boot.scr"
# u-boot-menu's defaults get the args too (it does not run on a read-only root; kept consistent)
sed -i "s|^U_BOOT_PARAMETERS=\"|U_BOOT_PARAMETERS=\"$ARGS |" "$W/sys/etc/default/u-boot"
sed -i "/^IMAGE_ID=/c IMAGE_ID=$AB" "$W/sys/etc/reduxos-release"
printf 'LAYOUT=ab-erofs\nRAUC_COMPATIBLE=%s\nRAUC_KEYRING=%s\n' "$COMPAT" "$KR_KIND" >> "$W/sys/etc/reduxos-release"
# The games folder tree (/roms with no games card) is part of the read-only system: made here at build time,
# and reduxos-roms-setup is skipped at boot when /roms can't be written (on the classic image it still runs).
REDUX_SETUP_KEEP=1 chroot "$W/sys" /usr/local/bin/redux-setup-roms /roms > "$W/setup-roms.log" 2>&1 || { cat "$W/setup-roms.log"; exit 1; }
install -d "$W/sys/etc/systemd/system/reduxos-roms-setup.service.d"
printf '# A/B read-only image: the tree is made at build time (build-ro-image.sh)\n[Unit]\nConditionPathIsReadWrite=/roms\n' \
	> "$W/sys/etc/systemd/system/reduxos-roms-setup.service.d/60-ro-root.conf"
# the data partition starts seeded (ro-init's own seeding is the fallback for an emptied one)
for d in var home root; do cp -a "$W/sys/$d" "$W/gen/data/" && : > "$W/gen/data/.seeded-$d"; done
install -d -m 0700 "$W/gen/data/rauc"
SEED_MB=$(du -sm "$W/gen/data" | cut -f1); NEED_MB=$(( SEED_MB * 120 / 100 + 64 ))
[ "$NEED_MB" -le "$DATA_MB" ] || DATA_MB=$NEED_MB
echo "data partition ${DATA_MB} MiB (seed ${SEED_MB} MiB), grown to the card on first boot"

log "2. erofs system image (lz4hc, reproducible: fixed UUID and timestamps)"
mkfs.erofs -zlz4hc -L system -U 48373030-0000-4000-8000-000000000002 -T "$SOURCE_DATE_EPOCH" \
	"$W/genimage/system.erofs" "$W/sys" > "$W/mkfs.erofs.log" 2>&1 || { tail -20 "$W/mkfs.erofs.log"; exit 1; }
SYS_MB=$(( ($(stat -c %s "$W/genimage/system.erofs") + 1048575) / 1048576 ))
EXT_MB=$(du -sxm --exclude="$OUT/rootfs/boot" "$OUT/rootfs" | cut -f1)
echo "system.erofs ${SYS_MB} MiB (lz4hc) from ${EXT_MB} MiB of files; slot ${SLOT_MB} MiB" | tee "$OUT/$AB.erofs-size.txt"
[ "$SYS_MB" -le "$SLOT_MB" ] || { echo "system image (${SYS_MB} MiB) does not fit the ${SLOT_MB} MiB slot ($LAYOUT)" >&2; exit 1; }
truncate -s "${SLOT_MB}M" "$W/genimage/slot-empty.img"

log "3. genimage (A/B layout from $LAYOUT)"
sed -e "s|@BOOT_MB@|$BOOT_MB|" -e "s|@SLOT_MB@|$SLOT_MB|" -e "s|@DATA_MB@|$DATA_MB|" -e "s|@IMAGE@|$AB.img|" \
    -e "s|@DISK_SIG@|$DISK_SIG|" "$HERE/genimage-ab.cfg.in" > "$W/genimage.cfg"
genimage --config "$W/genimage.cfg" --rootpath "$W/gen" --tmppath "$W/genimage/tmp" \
	--inputpath "$W/genimage" --outputpath "$W/genimage" > "$OUT/$AB.genimage.log" 2>&1 ||
	{ tail -20 "$OUT/$AB.genimage.log"; exit 1; }
mv "$W/genimage/$AB.img" "$OUT/"
mv "$W/genimage/system.erofs" "$OUT/$AB.system.erofs"
rm -rf "$W"
(cd "$OUT" && sha256sum "$AB.img" "$AB.system.erofs" > "$AB.img.sha256")
log "done: $OUT/$AB.img ($(du -h --apparent-size "$OUT/$AB.img" | cut -f1), $(du -h "$OUT/$AB.img" | cut -f1) on disk)"
