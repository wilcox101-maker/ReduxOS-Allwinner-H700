#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# build-ra-assets.sh — RetroArch shaders and overlays for ReduxOS, packaged as reduxos-ra-assets_<ver>_all.deb:
#   /usr/share/libretro/shaders/shaders_glsl/   GLSL presets from libretro/glsl-shaders (the GLES "gl" driver runs GLSL)
#   /usr/share/libretro/overlays/               borders/ and effects/ from libretro/common-overlays (CC-BY-4.0)
#
# Source basis: ROCKNIX packages/emulators/libretro/glsl-shaders/package.mk and
# retroarch/retroarch-overlays/package.mk (read at 0cecc51) pin the same two commits and ship them for RetroArch.
# Differences: glsl-shaders has no repository-wide licence (each shader states its own, or none), so only presets
# whose every file states a licence are taken (tools/ra-assets-select.py; the list ships as
# /usr/share/doc/reduxos-ra-assets/glsl-presets.txt). Of common-overlays only borders/ and effects/ are taken (ROCKNIX
# also takes ctr/, keyboards/, misc/: touch-screen and phone layouts; this device has no touch screen).
#
# The .deb is NOT committed (no binaries in the repo); inject it with
#   sudo RA_ASSETS_DEB=<OUTDIR>/reduxos-ra-assets_<ver>_all.deb image/build-image.sh ...
# usage: tools/build-ra-assets.sh [OUTDIR] [WORKDIR]      (defaults ./out-ra-assets, ./.work/ra-assets)
# Host: git, python3, dpkg-deb. Desk build: nothing here proves a shader runs well on the Mali-G31.
set -euo pipefail
SHADERS_PIN=cba01a48b0974a1232bea68d999a7c21bc4c233e    # libretro/glsl-shaders, the commit ROCKNIX pins
OVERLAYS_PIN=ea3f2bf187ae814fdd90431cf796dfe1438cf98c   # libretro/common-overlays, the commit ROCKNIX pins
VER=0.0.0+git.${SHADERS_PIN:0:7}.${OVERLAYS_PIN:0:7}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$PWD/out-ra-assets}; WORK=${2:-$PWD/.work/ra-assets}
mkdir -p "$OUT" "$WORK"; OUT=$(readlink -f "$OUT"); WORK=$(readlink -f "$WORK")
for t in git python3 dpkg-deb; do command -v "$t" >/dev/null || { echo "missing: $t" >&2; exit 2; }; done

fetch() {   # $1 repo, $2 pin, $3 dir
	if [ "$(git -C "$3" rev-parse HEAD 2>/dev/null)" != "$2" ]; then
		rm -rf "$3"; git init -q "$3"
		GIT_LFS_SKIP_SMUDGE=1 git -C "$3" fetch -q --depth 1 "https://github.com/libretro/$1" "$2"
		git -C "$3" checkout -q FETCH_HEAD
	fi
	[ "$(git -C "$3" rev-parse HEAD)" = "$2" ] || { echo "$1 is not at the pinned commit $2" >&2; exit 1; }
	git -C "$3" checkout -q -- . && git -C "$3" clean -qfdx
}
fetch glsl-shaders "$SHADERS_PIN" "$WORK/glsl-shaders"
fetch common-overlays "$OVERLAYS_PIN" "$WORK/common-overlays"

P=$WORK/pkg; rm -rf "$P"
D=$P/usr/share/doc/reduxos-ra-assets; SH=$P/usr/share/libretro/shaders/shaders_glsl; OV=$P/usr/share/libretro/overlays
mkdir -p "$P/DEBIAN" "$D" "$SH" "$OV"
python3 -I "$HERE/ra-assets-select.py" "$WORK/glsl-shaders" "$SH" "$D/glsl-presets.txt"
cp -a "$WORK/common-overlays/borders" "$WORK/common-overlays/effects" "$OV/"
cp "$WORK/common-overlays/COPYING" "$D/common-overlays.COPYING"
# no executables in an asset package
find "$P/usr" -type f -exec chmod 0644 {} + ; find "$P/usr" -type d -exec chmod 0755 {} +
printf '%s\n' "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/" \
  "Upstream-Name: libretro glsl-shaders, libretro common-overlays" "" \
  "Files: usr/share/libretro/shaders/shaders_glsl/*" \
  "Source: https://github.com/libretro/glsl-shaders ($SHADERS_PIN)" \
  "Copyright: each shader's authors, as stated in the file" \
  "License: per file (GPL, LGPL, MIT, BSD, public domain ...), stated in each shader file; textures with the LICENSE/README" \
  " beside them. Only presets whose every file states a licence are included: glsl-presets.txt." "" \
  "Files: usr/share/libretro/overlays/*" \
  "Source: https://github.com/libretro/common-overlays ($OVERLAYS_PIN)" \
  "Copyright: libretro common-overlays contributors" \
  "License: CC-BY-4.0" " Full text: /usr/share/doc/reduxos-ra-assets/common-overlays.COPYING" "" \
  "Comment: packaged for ReduxOS by tools/build-ra-assets.sh." > "$D/copyright"
cat > "$P/DEBIAN/control" <<CTL
Package: reduxos-ra-assets
Version: $VER-1reduxos1
Architecture: all
Maintainer: ReduxOS <noreply@example.invalid>
Section: games
Priority: optional
Homepage: https://github.com/libretro/glsl-shaders
Description: RetroArch GLSL shader presets and overlays for ReduxOS
 GLSL presets from libretro/glsl-shaders (only those whose files state a licence)
 and the borders/effects overlays from libretro/common-overlays (CC-BY-4.0).
CTL
DEB=$OUT/reduxos-ra-assets_${VER}-1reduxos1_all.deb
dpkg-deb --root-owner-group -Zxz --build "$P" "$DEB" >/dev/null
sha256sum "$DEB" | tee "$DEB.sha256"
