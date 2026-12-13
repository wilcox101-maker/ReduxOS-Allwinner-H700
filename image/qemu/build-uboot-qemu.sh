#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# build-uboot-qemu.sh — u-boot for QEMU virt (arm64) with the A/B slot logic of uboot/config/ab.config, for
# image/qemu/ab-update-test.sh. Same u-boot release as the device (pins read from uboot/build-uboot.sh), on
# qemu_arm64_defconfig + uboot/config/ab.config + image/qemu/uboot-qemu.config. QEMU testing only: this binary
# is never part of a card image.
#
# usage: image/qemu/build-uboot-qemu.sh OUTDIR     -> OUTDIR/u-boot-qemu-ab.bin (+ .config)
# Needs: gcc-aarch64-linux-gnu make bison flex bc libssl-dev libgnutls28-dev device-tree-compiler
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); REPO=$(cd "$HERE/../.." && pwd)
OUT=$(mkdir -p "${1:?usage: build-uboot-qemu.sh OUTDIR}" && cd "$1" && pwd)
WORK=${WORK:-$OUT/.u-boot-qemu}
pin() { sed -n "s/^$1=//p" "$REPO/uboot/build-uboot.sh" | head -1; }
URL=$(pin UBOOT_URL); TAG=$(pin UBOOT_TAG); SHA=$(pin UBOOT_SHA)
[ -n "$URL" ] && [ -n "$TAG" ] && [ -n "$SHA" ] || { echo "u-boot pins not found in uboot/build-uboot.sh" >&2; exit 2; }
if [ ! -d "$WORK/src/.git" ]; then git init -q "$WORK/src"; git -C "$WORK/src" remote add origin "$URL"; fi
git -C "$WORK/src" cat-file -e "$SHA^{commit}" 2>/dev/null || git -C "$WORK/src" fetch -q --depth 1 origin "refs/tags/$TAG:refs/tags/$TAG"
[ "$(git -C "$WORK/src" rev-parse "$TAG^{commit}")" = "$SHA" ] || { echo "$TAG is not $SHA" >&2; exit 1; }
git -C "$WORK/src" checkout -q -f "$SHA"; git -C "$WORK/src" clean -q -fdx
SOURCE_DATE_EPOCH=$(git -C "$WORK/src" log -1 --format=%ct); export SOURCE_DATE_EPOCH
B=$WORK/build; rm -rf "$B"; mkdir -p "$B"
FRAGS=("$REPO/uboot/config/ab.config" "$HERE/uboot-qemu.config")
MAKE=(make -s -C "$WORK/src" O="$B" CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION=-reduxos-qemu-ab -j"$(nproc)")
"${MAKE[@]}" qemu_arm64_defconfig >/dev/null
(cd "$WORK/src" && KCONFIG_CONFIG="$B/.config" scripts/kconfig/merge_config.sh -m -O "$B" "$B/.config" "${FRAGS[@]}" >/dev/null)
"${MAKE[@]}" olddefconfig >/dev/null
"$REPO/uboot/check-fragments.sh" "$B/.config" "${FRAGS[@]}"
"${MAKE[@]}" > "$B/build.log" 2>&1 || { tail -30 "$B/build.log"; exit 1; }
cp "$B/u-boot.bin" "$OUT/u-boot-qemu-ab.bin"; cp "$B/.config" "$OUT/u-boot-qemu-ab.config"
grep -qaF 'RAUC distro boot from MMC' "$OUT/u-boot-qemu-ab.bin" || { echo "binary lacks the RAUC bootmeth" >&2; exit 1; }
echo "u-boot $TAG (${SHA:0:12}) for QEMU, A/B: $OUT/u-boot-qemu-ab.bin ($(stat -c %s "$OUT/u-boot-qemu-ab.bin") bytes)"
