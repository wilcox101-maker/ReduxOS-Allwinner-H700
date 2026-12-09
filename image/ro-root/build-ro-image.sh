#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# build-ro-image.sh — PHASE 0 of the read-only system plan (docs/ro-root.md): from a finished
# build-image.sh output, make a QEMU-only card image with the A/B layout:
#   BOOT (FAT32) | system-a (erofs, read-only) | system-b (empty spare slot) | data (ext4, grown on first boot)
# The system image is the same rootfs build-image.sh made, plus ro-init (init=), an fstab for the layout,
# and an empty /data mount point. Sizes come from image/devices/$DEVICE/ab-layout.env.
#
# usage: sudo image/ro-root/build-ro-image.sh OUT     (OUT = build-image.sh's output dir, rootfs/ still in it)
# Writes <name>-ab.img (+ .sha256, .erofs-size.txt) in OUT. QEMU images only: it refuses an image that has a
# bootloader (name without -qemu), and it never touches a card or block device.
# Host: erofs-utils (mkfs.erofs), genimage, dosfstools, mtools, e2fsprogs; aarch64 binfmt on non-arm64 hosts.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); IMGDIR=$(dirname "$HERE")
OUT=$(readlink -f "${1:?usage: build-ro-image.sh OUT}")
[ "$(id -u)" = 0 ] || { echo "run as root (the rootfs is root-owned)" >&2; exit 1; }
for t in mkfs.erofs genimage mkfs.vfat mke2fs; do command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
[ -f "$OUT/rootfs/etc/reduxos-release" ] || { echo "no finished build in $OUT (rootfs/etc/reduxos-release)" >&2; exit 2; }
SRC=$(ls "$OUT"/reduxos-*.img 2>/dev/null | grep -v -- '-ab\.img$' | head -1 || true)
[ -n "$SRC" ] || { echo "no build-image.sh image in $OUT" >&2; exit 2; }
NAME=$(basename "$SRC" .img)
case $NAME in *-qemu*) ;; *) echo "$NAME has a bootloader: phase 0 makes QEMU images only (docs/ro-root.md)" >&2; exit 2 ;; esac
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
rm -rf "$W"; mkdir -p "$W/gen/boot" "$W/gen/data" "$W/genimage"
cp -al "$OUT/rootfs" "$W/sys"
cp -a "$OUT/rootfs/boot/." "$W/gen/boot/"; find "$W/sys/boot" -mindepth 1 -delete
install -D -m 0755 "$HERE/ro-init" "$W/sys/usr/lib/reduxos/ro-init"
install -d -m 0755 "$W/sys/data"
rm -f "$W/sys/etc/fstab"
printf '# ReduxOS A/B layout: / is the read-only erofs slot (root= on the kernel line); /data is mounted by ro-init.\nLABEL=BOOT\t/boot\tvfat\tdefaults,noatime,umask=0077\t0\t2\nLABEL=data\t/data\text4\tdefaults,noatime\t0\t0\n' > "$W/sys/etc/fstab"
touch -d "@$SOURCE_DATE_EPOCH" "$W/sys/etc/fstab"
ARGS="rootfstype=erofs init=/usr/lib/reduxos/ro-init"
# the boot menu (on BOOT) and u-boot-menu's defaults (for later kernel installs) both get the new kernel args
sed -i "s|^U_BOOT_PARAMETERS=\"|U_BOOT_PARAMETERS=\"$ARGS |" "$W/sys/etc/default/u-boot"
for f in "$W"/gen/boot/extlinux/extlinux*.conf; do sed -i -E "s|^([ \t]*append )|\1$ARGS |" "$f"; done
grep -q "init=/usr/lib/reduxos/ro-init" "$W/gen/boot/extlinux/extlinux.conf" || { echo "extlinux.conf: append not rewritten" >&2; exit 1; }
sed -i "/^IMAGE_ID=/c IMAGE_ID=$AB" "$W/sys/etc/reduxos-release"; echo 'LAYOUT=ab-erofs' >> "$W/sys/etc/reduxos-release"
# The games folder tree (/roms with no games card) is part of the read-only system: made here at build time,
# and reduxos-roms-setup is skipped at boot when /roms can't be written (on the classic image it still runs).
REDUX_SETUP_KEEP=1 chroot "$W/sys" /usr/local/bin/redux-setup-roms /roms > "$W/setup-roms.log" 2>&1 || { cat "$W/setup-roms.log"; exit 1; }
install -d "$W/sys/etc/systemd/system/reduxos-roms-setup.service.d"
printf '# A/B read-only image: the tree is made at build time (build-ro-image.sh)\n[Unit]\nConditionPathIsReadWrite=/roms\n' \
	> "$W/sys/etc/systemd/system/reduxos-roms-setup.service.d/60-ro-root.conf"
# the data partition starts seeded (ro-init's own seeding is the fallback for an emptied one)
for d in var home root; do cp -a "$W/sys/$d" "$W/gen/data/" && : > "$W/gen/data/.seeded-$d"; done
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
rm -rf "$W"
(cd "$OUT" && sha256sum "$AB.img" > "$AB.img.sha256")
log "done: $OUT/$AB.img ($(du -h --apparent-size "$OUT/$AB.img" | cut -f1), $(du -h "$OUT/$AB.img" | cut -f1) on disk)"
