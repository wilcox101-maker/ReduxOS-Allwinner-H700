#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# check-fragments.sh CONFIG FRAGMENT... — fail unless every line of the fragments holds in the merged .config.
# Fragments apply in order (merge_config.sh), so a later fragment's line for a symbol is the one checked.
set -euo pipefail
CFG=${1:?usage: check-fragments.sh .config FRAGMENT...}; shift
declare -A want=(); order=()
while IFS= read -r line; do
	case "$line" in
	CONFIG_*=*) sym=${line%%=*} ;;
	'# CONFIG_'*' is not set') sym=${line#\# }; sym=${sym%% *} ;;
	*) continue ;;
	esac
	[ -n "${want[$sym]+x}" ] || order+=("$sym")
	want[$sym]=$line
done < <(cat "$@")
bad=0
for sym in "${order[@]}"; do
	w=${want[$sym]}
	have=$(grep -E "^($sym=|# $sym is not set)" "$CFG" || true)
	if [ "$have" != "$w" ] && ! { [ -z "$have" ] && [ "${w#\# }" != "$w" ]; }; then
		printf '  wanted %s\n     got %s\n' "$w" "${have:-(absent)}"; bad=1
	fi
done
[ "$bad" = 0 ] || { echo "FAIL: config fragment did not apply cleanly" >&2; exit 1; }
echo "  all ${#order[@]} fragment symbols hold"
