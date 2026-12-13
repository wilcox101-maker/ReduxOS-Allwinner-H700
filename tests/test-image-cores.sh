#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test: tools/image-cores.txt and tools/cores.tsv agree (every source-built core goes into the images,
# in a CI build group a-d that lr-cores.yml builds), and every libretro core systems.tsv names is either
# source-built here or one of the packaged noble cores. The built image is checked again by
# tools/check-systems-cores.sh. Exit 0 = consistent.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd); fail=0
bad() { echo "  FAIL  $*"; fail=1; }
# .so basenames that image/packages.txt's libretro-* packages install (checked against the noble arm64 debs)
PACKAGED="mgba gambatte nestopia bsnes_mercury_performance mednafen_pce_fast mednafen_wswan mednafen_vb mednafen_psx desmume"
tsv=$(awk -F'\t' '$1 !~ /^#/ && NF {print $1}' "$HERE/tools/cores.tsv" | sort)
img=$(awk -F'\t' '$1 !~ /^#/ && NF {print $1}' "$HERE/tools/image-cores.txt" | sort)
[ "$tsv" = "$img" ] && echo "  ok    image-cores.txt lists every cores.tsv core" ||
  bad "cores.tsv vs image-cores.txt: $(diff <(echo "$tsv") <(echo "$img") | grep '^[<>]' | paste -sd' ')"
groups=$(awk -F'\t' '$1 !~ /^#/ && NF {print $2}' "$HERE/tools/image-cores.txt" | sort -u | paste -sd' ')
[ "$groups" = "a b c d" ] && echo "  ok    groups are exactly a b c d (lr-cores.yml matrix)" || bad "groups: '$groups' (want 'a b c d')"
while IFS=$'\t' read -r folder _ core _; do
  case "$folder" in ''|\#*) continue;; esac
  case "$core" in redux_exec|*:*|unsupported|-|'') continue;; esac
  IFS='|' read -ra alt <<< "$core"
  for c in "${alt[@]}"; do
    grep -qx "$c" <<< "$tsv" || [[ " $PACKAGED " == *" $c "* ]] || bad "systems.tsv $folder: core '$c' is neither in cores.tsv nor packaged"
  done
done < "$HERE/image/rootfs/usr/share/reduxos/systems.tsv"
[ $fail = 0 ] && echo "  ok    every systems.tsv core is built or packaged" && echo PASS
exit $fail
