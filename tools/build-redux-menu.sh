#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# build-redux-menu.sh — cross-build the Redux menu (the "RG34XXSP Redux Setup Utility" frontend, roadmap S4)
# for ReduxOS and package it as reduxos-menu_<ver>_arm64.deb.
#
# Source: wilcox101-maker/Anbernic_RG34XXSP_Redux frontend/ (GPL-2.0), built with REDUX_PLATFORM=mainline:
# reads `redux-run --list`, writes $XDG_RUNTIME_DIR/redux-menu.request (docs/launch-contract.md), state in
# /var/lib/redux. It links noble's libsdl2 (2.30, KMSDRM video backend built in; checked in the .so's
# strings: "KMSDRM", SDL_KMSDRM_DEVICE_INDEX), so on the console it drives the panel through KMS/GBM as
# RetroArch does. No desktop is needed.
#
# The .deb is NOT committed (no binaries in the repo); inject it with
#   sudo REDUX_MENU_DEB=<OUTDIR>/reduxos-menu_<ver>_arm64.deb image/build-image.sh ...
# Installs /usr/bin/redux-menu. The session that starts it is the player's .bash_profile (menu-first switch).
#
# usage: tools/build-redux-menu.sh [OUTDIR] [WORKDIR]      (defaults ./out-menu, ./.work/redux-menu)
# Host (Ubuntu 24.04 x86_64): gcc-aarch64-linux-gnu, cmake, git, python3, dpkg-dev, libsdl2-dev:arm64
# (tools/setup-build-host.sh). Pin below; record changes in PROVENANCE.md. Desk build: nothing here proves it
# renders on the device.
set -euo pipefail
REPO=https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux
PIN=${REDUX_MENU_PIN:-eeeb21948005dcd8b08bbe62ba00f05838a4a3db}   # Redux main, merge of PR #337 (Settings tools; includes #336 Settings > Device, #335)
OUT=${1:-$PWD/out-menu}; WORK=${2:-$PWD/.work/redux-menu}
mkdir -p "$OUT" "$WORK"; OUT=$(readlink -f "$OUT"); WORK=$(readlink -f "$WORK")
T=aarch64-linux-gnu
for t in $T-gcc $T-strip $T-readelf git cmake make python3 file dpkg-deb dpkg-query; do
  command -v "$t" >/dev/null || { echo "missing: $t" >&2; exit 2; }; done
[ -f /usr/lib/$T/cmake/SDL2/sdl2-config.cmake ] || [ -f /usr/lib/$T/cmake/SDL2/SDL2Config.cmake ] ||
  { echo "missing: libsdl2-dev:arm64 (tools/setup-build-host.sh)" >&2; exit 2; }

S=$WORK/src
if [ "$(git -C "$S" rev-parse HEAD 2>/dev/null)" != "$PIN" ]; then
  rm -rf "$S"; git init -q "$S"
  git -C "$S" fetch -q --depth 1 "$REPO" "$PIN"
  git -C "$S" checkout -q FETCH_HEAD
fi
[ "$(git -C "$S" rev-parse HEAD)" = "$PIN" ] || { echo "source is not at the pinned commit $PIN" >&2; exit 1; }

TC=$WORK/aarch64.cmake
cat > "$TC" <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER $T-gcc)
set(CMAKE_LIBRARY_ARCHITECTURE $T)
set(CMAKE_FIND_ROOT_PATH /usr/lib/$T /usr)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF
B=$WORK/build; rm -rf "$B"
cmake -S "$S/frontend" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$TC" -DREDUX_PLATFORM=mainline \
  -DCMAKE_BUILD_TYPE=Release -DREDUX_BUILD="${PIN:0:7}" > "$WORK/configure.log" 2>&1 ||
  { tail -30 "$WORK/configure.log"; exit 1; }
cmake --build "$B" -j"$(nproc)" --target rg34xxsp-redux > "$WORK/make.log" 2>&1 || { tail -30 "$WORK/make.log"; exit 1; }
E=$B/rg34xxsp-redux
[ "$(file -b "$E" | grep -c 'ARM aarch64')" -ge 1 ] || { echo "not an aarch64 binary" >&2; exit 1; }

# ---- package ----
VER=0.$(git -C "$S" show -s --format=%cd --date=format:%Y%m%d HEAD)+g${PIN:0:7}
P=$WORK/pkg; rm -rf "$P"; mkdir -p "$P/DEBIAN" "$P/usr/bin" "$P/usr/share/doc/reduxos-menu"
$T-strip --strip-unneeded -o "$P/usr/bin/redux-menu" "$E"
chmod 0755 "$P/usr/bin/redux-menu"
cat > "$P/usr/share/doc/reduxos-menu/copyright" <<EOF
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: Redux menu (Anbernic_RG34XXSP_Redux frontend/)
Source: $REPO/tree/$PIN/frontend
Comment: built by tools/build-redux-menu.sh (ReduxOS), REDUX_PLATFORM=mainline

Files: *
Copyright: wilcox101-maker and the Anbernic_RG34XXSP_Redux contributors
License: GPL-2.0-only
 On Debian systems, the full text is in /usr/share/common-licenses/GPL-2.
EOF
# Depends from the binary's NEEDED sonames (same approach as build-retroarch.sh)
deps=""
for so in $($T-readelf -d "$E" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'); do
  case $so in libc.so.*|libm.so.*|ld-linux*) continue ;; esac
  f=$(ls /usr/lib/$T/"$so" 2>/dev/null | head -1) || true
  [ -n "$f" ] || { echo "cannot resolve $so" >&2; exit 1; }
  pkg=$(dpkg-query -S "$(readlink -f "$f")" 2>/dev/null | head -1 | cut -d: -f1) ||
    pkg=$(dpkg-query -S "$f" | head -1 | cut -d: -f1)
  deps="$deps${deps:+, }$pkg"
done
cat > "$P/DEBIAN/control" <<EOF
Package: reduxos-menu
Version: $VER
Architecture: arm64
Maintainer: ReduxOS <noreply@example.invalid>
Depends: libc6, $deps
Section: games
Priority: optional
Description: Redux menu (RG34XXSP Redux Setup Utility) for ReduxOS
 The Redux frontend built for the mainline kernel: two-column Setup Utility main menu,
 colour schemes, App Center, launches games through redux-run (launch contract).
EOF
D="$OUT/reduxos-menu_${VER}_arm64.deb"
dpkg-deb --root-owner-group -Zxz --build "$P" "$D" >/dev/null
echo "built $D"; dpkg-deb -f "$D" Depends
sha256sum "$D" | tee "$D.sha256"
