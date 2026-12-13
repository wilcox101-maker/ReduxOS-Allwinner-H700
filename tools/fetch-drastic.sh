#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# fetch-drastic.sh — fetch DraStic (standalone Nintendo DS emulator, closed source, by Exophase) as ROCKNIX
# packages it: ROCKNIX/packages drastic.tar.gz, the same file and SHA-256 that ROCKNIX's
# projects/ROCKNIX/packages/emulators/standalone/drastic-sa/package.mk pins (PKG_SHA256). The archive's
# LICENSE.txt / LICENSE.pdf record the author's permission to redistribute the binary.
# Proprietary: PRIVATE device builds only (the maintainer, 2026-12-13), never committed, never in a public
# release. Injected with  sudo DRASTIC_TGZ=<OUTDIR>/drastic.tar.gz image/build-image.sh ...
# and accepted by tools/check-licences.sh only with ALLOW_PROPRIETARY=1.
# usage: tools/fetch-drastic.sh [OUTDIR]   (default ./out-drastic)
set -euo pipefail
SHA=b7bbeb7493bcc355619880c0929cf2709e264f0785ab709a9c305e73b1199b30
URL=https://raw.githubusercontent.com/ROCKNIX/packages/main/drastic.tar.gz
OUT=${1:-$PWD/out-drastic}; mkdir -p "$OUT"; OUT=$(readlink -f "$OUT")
curl -fsSL --retry 3 -o "$OUT/drastic.tar.gz.part" "$URL"
echo "$SHA  $OUT/drastic.tar.gz.part" | sha256sum -c --quiet || { echo "drastic.tar.gz: checksum mismatch" >&2; exit 1; }
mv "$OUT/drastic.tar.gz.part" "$OUT/drastic.tar.gz"
echo "DraStic (ROCKNIX drastic.tar.gz, sha256 $SHA): $OUT/drastic.tar.gz"
