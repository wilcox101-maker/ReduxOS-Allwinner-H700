#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# check-systems-cores.sh — every libretro core that systems.tsv names must exist in the built image, so the
# menu never offers a system whose core is absent (2026-12-13: PCE, PCECD, VB, WS and SFC named
# beetle-*/bsnes-mercury-* while Ubuntu's packages install mednafen_*/bsnes_mercury_* .so files, so those
# five systems were "no-core" on every image). Read-only; runs on the build host against the staged tree.
# usage: tools/check-systems-cores.sh <rootfs-dir | out-dir containing rootfs/>
#   A row passes when at least one of its "a|b" cores is installed. A row whose every core is
#   non-commercial in tools/cores.tsv is reported, not failed: public builds leave those out by design.
# Exit 0 = every row resolves; 1 = at least one row has no installed core.
set -euo pipefail
R=${1:?usage: $0 <rootfs-or-out-dir>}
[ -d "$R/rootfs/etc" ] && R=$R/rootfs
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SYS=$R/usr/share/reduxos/systems.tsv
LR=$R/usr/lib/aarch64-linux-gnu/libretro
[ -f "$SYS" ] || { echo "no $SYS" >&2; exit 2; }
declare -A NC
while IFS=$'\t' read -r core _ _ _ _ _ _ _ lic _; do
	case "$core" in ''|\#*) continue;; esac
	case "$lic" in nc*) NC[$core]=1;; esac
done < "$REPO/tools/cores.tsv"
fail=0; ok=0; skipped=0
while IFS=$'\t' read -r folder _label core _bios _exts; do
	case "$folder" in ''|\#*) continue;; esac
	case "$core" in redux_exec|*:*|unsupported|-|'') continue;; esac
	IFS='|' read -ra alt <<< "$core"; got=; allnc=1
	for c in "${alt[@]}"; do
		[ -f "$LR/${c}_libretro.so" ] && { got=$c; break; }
		[ -n "${NC[$c]:-}" ] || allnc=0
	done
	if [ -n "$got" ]; then ok=$((ok + 1))
	elif [ $allnc = 1 ]; then echo "  -     $folder: $core (non-commercial only; not in a public build)"; skipped=$((skipped + 1))
	else echo "  FAIL  $folder: none of '$core' is in $LR"; fail=1; fi
done < "$SYS"
echo "systems.tsv cores: $ok systems resolve, $skipped non-commercial-only rows skipped"
exit $fail
