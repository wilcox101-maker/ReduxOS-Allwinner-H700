#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# build-bundle.sh — a signed RAUC update bundle (verity format) from the slot image build-ro-image.sh left in OUT.
# RAUC writes it into the spare slot (type raw: the erofs image as is) and u-boot then boots that slot with 3
# tries; the system marks it good once it is up (docs/ro-root.md). References: rauc.readthedocs.io,
# "Reference > Manifest" and "Advanced > Bundle formats" (verity).
#
# usage: image/ro-root/build-bundle.sh OUT [VERSION] [SYSTEM_IMAGE]
#   VERSION       manifest version (default: VERSION_ID from the image's reduxos-release, else 0)
#   SYSTEM_IMAGE  erofs slot image (default: OUT/*-ab.system.erofs); tests pass a modified copy
#   RAUC_CERT / RAUC_KEY  signing certificate and key (default: OUT/rauc-dev/, the development CA the
#                 image was built with). Never commit a key; the release key is the maintainer's.
# Writes OUT/<image>-<VERSION>.raucb and checks it against the image's keyring with `rauc info`.
# Host: rauc, squashfs-tools. Nothing here touches a card or block device.
set -euo pipefail
OUT=$(readlink -f "${1:?usage: build-bundle.sh OUT [VERSION] [SYSTEM_IMAGE]}")
for t in rauc mksquashfs; do command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
SYS=${3:-$(ls "$OUT"/*-ab.system.erofs 2>/dev/null | head -1 || true)}
[ -f "$SYS" ] || { echo "no slot image (*-ab.system.erofs) in $OUT: run build-ro-image.sh first" >&2; exit 2; }
AB=$(basename "$(ls "$OUT"/*-ab.system.erofs | head -1)" .system.erofs)
COMPAT=$(cat "$OUT/$AB.rauc-compatible")
VERSION=${2:-$(sed -n 's/^VERSION_ID=//p' "$OUT/rootfs/etc/reduxos-release" 2>/dev/null | tr -d '"' || true)}; VERSION=${VERSION:-0}
case $VERSION in *[!A-Za-z0-9._+-]*) echo "VERSION must be [A-Za-z0-9._+-]" >&2; exit 2 ;; esac
CERT=${RAUC_CERT:-$OUT/rauc-dev/cert.pem}; KEY=${RAUC_KEY:-$OUT/rauc-dev/key.pem}
[ -s "$CERT" ] && [ -s "$KEY" ] || { echo "no signing cert/key ($CERT, $KEY)" >&2; exit 2; }
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
mkdir "$W/b"
cp --sparse=always "$SYS" "$W/b/system.img"   # RAUC's raw handler takes *.img (img_to_raw)
BUILD=${SOURCE_DATE_EPOCH:-$(stat -c %Y "$SYS")}
cat > "$W/b/manifest.raucm" <<MAN
[update]
compatible=$COMPAT
version=$VERSION
description=ReduxOS system ($AB)
build=$BUILD

[bundle]
format=verity

[image.rootfs]
filename=system.img
MAN
B="$OUT/$AB-$VERSION.raucb"; rm -f "$B"
rauc bundle --cert="$CERT" --key="$KEY" "$W/b" "$B" >"$W/bundle.log" 2>&1 || { cat "$W/bundle.log"; exit 1; }
rauc info --keyring="$CERT" "$B" > "$W/info" 2>/dev/null || { echo "rauc info rejected $B" >&2; exit 1; }
grep -qE "^Compatible:[[:space:]]+'$COMPAT'$" "$W/info" && grep -qE '^Bundle Format:[[:space:]]+verity' "$W/info" ||
	{ echo "bundle manifest not as expected:" >&2; cat "$W/info" >&2; exit 1; }
echo "bundle $B ($(du -h "$B" | cut -f1)): compatible=$COMPAT version=$VERSION, verity, signature verified"
