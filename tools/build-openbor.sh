#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# build-openbor.sh — cross-build the OpenBOR engine (DCurrent/openbor, BSD-3-Clause) for ReduxOS and package it
# as reduxos-openbor_<ver>_arm64.deb (/usr/bin/OpenBOR). OpenBOR is not a PortMaster port (absent from
# PortMaster's ports.json), so ReduxOS ships the engine and runs .pak games with runners/openbor.
#
# Source basis: ROCKNIX packages/emulators/standalone/openbor/package.mk pins the same commit and builds
# `make -C engine` with -Werror removed after engine/version.sh. ROCKNIX adds a BUILD_LINUX_aarch64 platform by
# patch; upstream already has BUILD_LINUX_LE_arm (SDL2, no desktop GL, Vorbis, WebM), which needs no patch,
# so this build uses it with the cross compiler named on the command line.
#
# The .deb is NOT committed (no binaries in the repo); inject it with
#   sudo OPENBOR_DEB=<OUTDIR>/reduxos-openbor_<ver>_arm64.deb image/build-image.sh ...
# usage: tools/build-openbor.sh [OUTDIR] [WORKDIR]      (defaults ./out-openbor, ./.work/openbor)
# Host (Ubuntu 24.04 x86_64): gcc-aarch64-linux-gnu, make, git, pkgconf, dpkg-dev, and multiarch
#   libsdl2-dev libvorbis-dev libogg-dev libvpx-dev libpng-dev zlib1g-dev   (all :arm64; tools/setup-build-host.sh)
# Desk build: nothing here proves it runs on the H700 — that needs the device.
set -euo pipefail
PIN=b8303cce992a0db93c3a465df3c943942fe322f8      # DCurrent/openbor, the commit ROCKNIX pins
VER=0.0.0+git20231101.b8303cc                      # upstream has no release tag at this commit
OUT=${1:-$PWD/out-openbor}; WORK=${2:-$PWD/.work/openbor}
mkdir -p "$OUT" "$WORK"; OUT=$(readlink -f "$OUT"); WORK=$(readlink -f "$WORK")
T=aarch64-linux-gnu
for t in $T-gcc $T-strip $T-readelf git make pkgconf file dpkg-deb dpkg-query; do
  command -v "$t" >/dev/null || { echo "missing: $t" >&2; exit 2; }; done
export PKG_CONFIG_LIBDIR=/usr/lib/$T/pkgconfig:/usr/share/pkgconfig
pkgconf --exists sdl2 vorbisfile vpx libpng || { echo "missing arm64 -dev packages (tools/setup-build-host.sh)" >&2; exit 2; }

S=$WORK/src
if [ "$(git -C "$S" rev-parse HEAD 2>/dev/null)" != "$PIN" ]; then
  rm -rf "$S"; git init -q "$S"
  git -C "$S" fetch -q --depth 1 https://github.com/DCurrent/openbor "$PIN"
  git -C "$S" checkout -q FETCH_HEAD
fi
[ "$(git -C "$S" rev-parse HEAD)" = "$PIN" ] || { echo "source is not at the pinned commit $PIN" >&2; exit 1; }
git -C "$S" checkout -q -- . && git -C "$S" clean -qfdx

cd "$S/engine"
sed -i 's|-Werror||g' Makefile          # as ROCKNIX: newer GCC warns where the 2023 tree did not
./version.sh > "$WORK/version.log" 2>&1
make -j"$(nproc)" BUILD_LINUX_LE_arm=1 SDKPATH= LNXDEV=/usr/bin PREFIX=$T- CC=$T-gcc \
  > "$WORK/make.log" 2>&1 || { tail -30 "$WORK/make.log"; exit 1; }

B=$S/engine/OpenBOR
[ "$(file -b "$B" | grep -c 'ARM aarch64')" -ge 1 ] || { echo "not an aarch64 binary" >&2; exit 1; }
# KMS console only: no X11/Wayland/desktop GL may be linked (SDL2 picks KMSDRM at run time)
if $T-readelf -d "$B" | grep NEEDED | grep -E 'libX11|libxcb|libwayland|libGL\.so|libpulse'; then
  echo "unexpected desktop library linked (above)" >&2; exit 1; fi

P=$WORK/pkg; rm -rf "$P"; mkdir -p "$P/DEBIAN" "$P/usr/bin" "$P/usr/share/doc/reduxos-openbor"
install -m 0755 "$B" "$P/usr/bin/OpenBOR"
cp "$S/LICENSE" "$P/usr/share/doc/reduxos-openbor/LICENSE"
printf '%s\n' "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/" \
  "Upstream-Name: OpenBOR" "Source: https://github.com/DCurrent/openbor ($PIN)" "" \
  "Files: *" "Copyright: OpenBOR Team" "License: BSD-3-Clause" \
  " Full text: /usr/share/doc/reduxos-openbor/LICENSE" "" \
  "Comment: built for ReduxOS by tools/build-openbor.sh (BUILD_LINUX_LE_arm, -Werror removed as ROCKNIX does)." \
  > "$P/usr/share/doc/reduxos-openbor/copyright"
deps=$($T-readelf -d "$B" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p' | while read -r so; do
  f=$(readlink -f "/usr/lib/$T/$so" 2>/dev/null || true)
  [ -n "$f" ] && [ -e "$f" ] || f=/lib/$T/$so
  dpkg-query -S "$f" 2>/dev/null | head -1 | cut -d: -f1; done | sort -u | paste -sd, | sed 's/,/, /g')
[ -n "$deps" ] || { echo "could not resolve library packages" >&2; exit 1; }
cat > "$P/DEBIAN/control" <<CTL
Package: reduxos-openbor
Version: $VER-1reduxos1
Architecture: arm64
Maintainer: ReduxOS <noreply@example.invalid>
Depends: $deps
Section: games
Priority: optional
Homepage: https://github.com/DCurrent/openbor
Description: OpenBOR engine for ReduxOS (SDL2, KMS console)
 Cross-built from upstream commit $PIN by tools/build-openbor.sh (ReduxOS).
 Runs .pak games through /usr/share/reduxos/runners/openbor.
CTL
DEB=$OUT/reduxos-openbor_${VER}-1reduxos1_arm64.deb
dpkg-deb --root-owner-group -Zxz --build "$P" "$DEB" >/dev/null
sha256sum "$DEB" | tee "$DEB.sha256"
echo "Depends: $deps"
