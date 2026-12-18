#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# get-emulator.sh — fetch the virtual RG34XX-SP (QEMU -M rg34xxsp) at the commit emulator.pin names, into emulator/.
# usage: tools/get-emulator.sh      then: emulator/build-qemu.sh && emulator/h700-test.sh <device image>
# The emulator lives in its own repository since 2026-12-18 (it was this repo's emulator/ folder); CI checks out
# the same commit. An existing emulator/ checkout is moved to that commit; local changes there stop the script.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
repo=$(sed -n 's/^repo=//p' "$ROOT/emulator.pin"); commit=$(sed -n 's/^commit=//p' "$ROOT/emulator.pin")
[[ "$commit" =~ ^[0-9a-f]{40}$ ]] || { echo "emulator.pin: no full commit" >&2; exit 2; }
D=$ROOT/emulator
if [ ! -d "$D/.git" ]; then
	[ ! -e "$D" ] || [ -z "$(ls -A "$D" | grep -v '^out$')" ] || { echo "$D exists and is not a checkout" >&2; exit 2; }
	git init -q "$D"; git -C "$D" remote add origin "https://github.com/$repo"
fi
git -C "$D" diff --quiet && git -C "$D" diff --cached --quiet 2>/dev/null || { echo "$D has local changes" >&2; exit 2; }
git -C "$D" fetch -q --depth 1 origin "$commit"
git -C "$D" -c advice.detachedHead=false checkout -q "$commit"
echo "emulator/ at $repo $commit"
