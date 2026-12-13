#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for image/rootfs/usr/share/reduxos/runners/openbor (the OpenBOR runner): with a fake OpenBOR it links the
# chosen pak alone into the player's Paks/ (old links dropped, real files never removed), keeps saves on the games
# card (an existing local save folder is never removed) and runs OpenBOR from that folder with no arguments.
# No root, no real OpenBOR. Exit 0 = pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd); RUN=$HERE/image/rootfs/usr/share/reduxos/runners/openbor
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
mkdir -p "$T/roms/OPENBOR" "$T/home" "$T/bin"
printf '#!/bin/sh\necho "openbor cwd=$PWD args=$# paks=$(ls Paks)"\n' > "$T/bin/OpenBOR"; chmod +x "$T/bin/OpenBOR"
touch "$T/roms/OPENBOR/Game A.pak" "$T/roms/OPENBOR/Game B.pak"
run() { HOME=$T/home XDG_DATA_HOME= REDUX_OPENBOR=${BIN:-$T/bin/OpenBOR} REDUX_ROMS=$T/roms "$RUN" "$@"; }
D=$T/home/.local/share/openbor
o=$(run "$T/roms/OPENBOR/Game A.pak"); [ "$o" = "openbor cwd=$D args=0 paks=Game A.pak" ] &&
  ok "runs OpenBOR in the player's folder, no argv, the pak alone in Paks/" || bad run "$o"
[ "$(readlink "$D/Paks/Game A.pak")" = "$T/roms/OPENBOR/Game A.pak" ] && ok "pak linked, not copied" || bad link "$(ls -l "$D/Paks")"
o=$(run "$T/roms/OPENBOR/Game B.pak"); [ "$o" = "openbor cwd=$D args=0 paks=Game B.pak" ] &&
  ok "next game: the old link is dropped" || bad relink "$o"
[ "$(readlink "$D/Saves")" = "$T/roms/saves/openbor" ] && ok "saves on the games card" || bad saves "$(ls -l "$D")"
rm "$D/Saves"; mkdir "$D/Saves"; echo s > "$D/Saves/Game B.cfg"; run "$T/roms/OPENBOR/Game B.pak" >/dev/null
[ -f "$D/Saves/Game B.cfg" ] && ok "a local save folder is never removed" || bad keep-saves "-"
echo mine > "$D/Paks/real.pak"; run "$T/roms/OPENBOR/Game A.pak" >/dev/null 2>&1; rc=$?
[ $rc = 5 ] && [ -f "$D/Paks/real.pak" ] && ok "a real file in Paks/ is kept and the run refused (exit 5)" || bad real "rc=$rc"
rm "$D/Paks/real.pak"
BIN=$T/none run "$T/roms/OPENBOR/Game A.pak" 2>/dev/null; [ $? = 3 ] && ok "no OpenBOR -> exit 3" || bad nobin "$?"
run "$T/roms/OPENBOR/nope.pak" 2>/dev/null; [ $? = 4 ] && ok "missing pak -> exit 4" || bad nopak "$?"
[ $fail = 0 ] && echo PASS || { echo FAIL; exit 1; }
