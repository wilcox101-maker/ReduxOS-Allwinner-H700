#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for image/rootfs/usr/share/reduxos/runners/drastic (the NDS runner): with a fake DraStic folder it builds
# the player's copy (program files linked, config copied once, BIOS linked from the games card, saves/states on the
# card, an existing local save folder never removed) and runs DraStic from that folder; without DraStic it falls back
# to RetroArch + desmume. No root, no real DraStic. Exit 0 = pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd); RUN=$HERE/image/rootfs/usr/share/reduxos/runners/drastic
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
S=$T/opt/drastic; mkdir -p "$S/system" "$S/config" "$T/roms/NDS" "$T/roms/bios" "$T/home" "$T/bin"
printf '#!/bin/sh\necho "drastic cwd=$PWD args=$*"\n' > "$S/drastic"; chmod +x "$S/drastic"
echo db > "$S/game_database.xml"; echo bios > "$S/system/drastic_bios_arm7.bin"; echo cfg > "$S/config/drastic.cfg"
echo b7 > "$T/roms/bios/bios7.bin"; touch "$T/roms/NDS/g.nds"
printf '#!/bin/sh\necho "retroarch $*"\n' > "$T/bin/retroarch"; chmod +x "$T/bin/retroarch"
run() { HOME=$T/home XDG_DATA_HOME= REDUX_DRASTIC=$1 REDUX_ROMS=$T/roms REDUX_RETROARCH=$T/bin/retroarch REDUX_CORES=/c "$RUN" "$T/roms/NDS/g.nds"; }
D=$T/home/.local/share/drastic
o=$(run "$S"); [ "$o" = "drastic cwd=$D args=$T/roms/NDS/g.nds" ] && ok "runs DraStic from the player's copy" || bad run "$o"
[ "$(readlink "$D/drastic")" = "$S/drastic" ] && [ "$(readlink "$D/game_database.xml")" = "$S/game_database.xml" ] &&
  ok "program files linked" || bad links "$(ls -l "$D")"
[ -f "$D/config/drastic.cfg" ] && [ ! -L "$D/config/drastic.cfg" ] && ok "config copied" || bad cfg "-"
echo mine > "$D/config/drastic.cfg"; run "$S" >/dev/null
[ "$(cat "$D/config/drastic.cfg")" = mine ] && ok "player's config kept on the next run" || bad cfg-keep "-"
[ "$(readlink "$D/system/nds_bios_arm7.bin")" = "$T/roms/bios/bios7.bin" ] && [ ! -e "$D/system/nds_bios_arm9.bin" ] &&
  ok "card BIOS linked under DraStic's name, missing ones skipped" || bad bios "$(ls -l "$D/system")"
[ "$(readlink "$D/backup")" = "$T/roms/saves/drastic" ] && [ "$(readlink "$D/savestates")" = "$T/roms/states/drastic" ] &&
  ok "saves and states on the games card" || bad saves "$(ls -l "$D")"
rm "$D/backup"; mkdir "$D/backup"; echo save > "$D/backup/g.dsv"; run "$S" >/dev/null
[ -f "$D/backup/g.dsv" ] && ok "a local save folder is never removed" || bad keep-saves "-"
o=$(run "$T/none"); [ "$o" = "retroarch -L /c/desmume_libretro.so $T/roms/NDS/g.nds" ] && ok "no DraStic -> RetroArch desmume" || bad fallback "$o"
[ $fail = 0 ] && echo "PASS" || echo "FAILED"
exit $fail
