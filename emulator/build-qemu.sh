#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# build-qemu.sh — build the QEMU that has the virtual Anbernic RG34XX-SP (`-M rg34xxsp`).
# usage: emulator/build-qemu.sh [OUT_DIR]      (default: emulator/out)
#   -> OUT_DIR/qemu-system-aarch64 and OUT_DIR/BUILD-INFO.txt
# Takes QEMU at the pinned release (git tag checked against the pinned commit, so the source is exactly
# the one in PROVENANCE.md), applies emulator/qemu/patches/*.patch, copies in the new source files under
# emulator/qemu/hw and emulator/qemu/include, and builds only the aarch64 system emulator. No window toolkit:
# the panel is reached over VNC (-vnc) or as screenshots (QMP screendump).
# Nothing is downloaded but QEMU's source and the subprojects its own build pins; no binary is committed.
#   WORK=<dir>  where the source and build trees go (default: a temporary directory, removed afterwards)
#   JOBS=<n>    parallel jobs (default: all cores)
# Host packages (Ubuntu 24.04): git build-essential ninja-build meson python3-venv pkg-config
#   libglib2.0-dev libpixman-1-dev libslirp-dev flex bison
set -euo pipefail
QEMU_REPO=https://gitlab.com/qemu-project/qemu.git
QEMU_TAG=v11.1.4
QEMU_COMMIT=d82d183997549b1c62836a19621dad1cb48fbaf5
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/out}; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
JOBS=${JOBS:-$(nproc)}
for t in git ninja python3 cc pkg-config; do
	command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
if [ -n "${WORK:-}" ]; then mkdir -p "$WORK"; else WORK=$(mktemp -d); trap 'rm -rf "$WORK"' EXIT; fi
SRC=$WORK/qemu-src; BLD=$WORK/qemu-build

if [ ! -d "$SRC/.git" ]; then
	git -c advice.detachedHead=false clone -q --depth 1 --branch "$QEMU_TAG" "$QEMU_REPO" "$SRC"
fi
got=$(git -C "$SRC" rev-parse HEAD)
[ "$got" = "$QEMU_COMMIT" ] || { echo "QEMU $QEMU_TAG is $got, expected $QEMU_COMMIT" >&2; exit 1; }
# start from the pristine tree every time, so a cached WORK cannot keep an older copy of our files
git -C "$SRC" checkout -q -- .
git -C "$SRC" clean -q -fd -- hw/arm include/hw/arm
for p in "$HERE"/qemu/patches/*.patch; do
	git -C "$SRC" apply --whitespace=error "$p" || { echo "patch does not apply: $p" >&2; exit 1; }
done
cp -a "$HERE/qemu/hw/." "$SRC/hw/"
cp -a "$HERE/qemu/include/." "$SRC/include/"

mkdir -p "$BLD"; cd "$BLD"
[ -f build.ninja ] || "$SRC/configure" --target-list=aarch64-softmmu --disable-docs --enable-slirp \
	--disable-gtk --disable-sdl --enable-vnc --disable-vnc-sasl --disable-vnc-jpeg --disable-opengl --disable-xen --disable-kvm \
	--disable-werror > "$OUT/configure.log" 2>&1 || { tail -30 "$OUT/configure.log" >&2; exit 1; }
ninja -j "$JOBS" qemu-system-aarch64
install -m 0755 qemu-system-aarch64 "$OUT/qemu-system-aarch64"
"$OUT/qemu-system-aarch64" -M help | grep -q '^rg34xxsp ' || { echo "the build has no rg34xxsp machine" >&2; exit 1; }
{ echo "QEMU $QEMU_TAG ($QEMU_COMMIT) + ReduxOS emulator/qemu"
  echo "machine: $("$OUT/qemu-system-aarch64" -M help | grep '^rg34xxsp ')"
  echo "sources:"; (cd "$HERE/qemu" && find . -type f | sort | xargs sha256sum); } > "$OUT/BUILD-INFO.txt"
echo "built $OUT/qemu-system-aarch64"
