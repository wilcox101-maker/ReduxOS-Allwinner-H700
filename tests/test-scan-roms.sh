#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for redux-scan-roms: on a fake /roms tree with awkward names (quotes, backslash, tab, unicode, a subfolder,
# a dot file, a PortMaster dir, an uninstalled core, an "a|b" core), checks the playlists are valid JSON with the right
# entries, that an unchanged tree is skipped, and that adding, removing or renaming a game, a new core, a systems.tsv
# edit, a games-card state change or --force each rescan. No root, no device.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
SCAN=$HERE/image/rootfs/usr/local/bin/redux-scan-roms
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
mkdir -p "$T/cores" "$T/roms/GBA/sub" "$T/roms/SFC" "$T/roms/PORTS/PortMaster" "$T/roms/NDS" "$T/pl"
: > "$T/cores/mgba_libretro.so"; : > "$T/cores/snes9x_libretro.so"; : > "$T/cores/redux_exec_libretro.so"
printf 'GBA\tGame Boy Advance\tmgba\t-\tgba;zip\nSFC\tSuper Nintendo: SFC/SNES\tbsnes|snes9x\t-\tsfc;smc\nNDS\tNintendo DS\tmelonds\t-\tnds\nPORTS\tPorts\tredux_exec\t-\tsh\n# comment\n' > "$T/sys.tsv"
touch "$T/roms/GBA/a.gba" "$T/roms/GBA/Q\"uote.GBA" "$T/roms/GBA/back\\slash.zip" "$T/roms/GBA/tab$(printf '\t')x.gba" \
  "$T/roms/GBA/Pokémon.gba" "$T/roms/GBA/sub/deep.gba" "$T/roms/GBA/.hidden.gba" "$T/roms/GBA/notes.txt" \
  "$T/roms/SFC/b.sfc" "$T/roms/NDS/c.nds" "$T/roms/PORTS/Game.sh" "$T/roms/PORTS/PortMaster/x.sh"
echo "state=ok" > "$T/card"
export REDUX_SYSTEMS=$T/sys.tsv REDUX_CORES=$T/cores REDUX_CARD_STATUS=$T/card
run() { bash "$SCAN" "$@" "$T/roms" "$T/pl"; }
o=$(run); case "$o" in *"8 games in 3 playlists"*) ok "first scan: $o";; *) bad "first scan" "$o";; esac
python3 - "$T/pl" <<'P' && ok "playlists are valid JSON with the expected entries" || fail=1
import json, sys, os
pl = sys.argv[1]
g = json.load(open(os.path.join(pl, "Game Boy Advance.lpl")))
labels = sorted(i["label"] for i in g["items"])
want = sorted(["a", 'Q"uote', "back\\slash", "tab\tx", "Pokémon", "deep"])
assert labels == want, labels
assert all(i["core_name"] == "mgba" and i["db_name"] == "Game Boy Advance.lpl" for i in g["items"])
s = json.load(open(os.path.join(pl, "Super Nintendo- SFC-SNES.lpl")))
assert s["default_core_name"] == "snes9x" and len(s["items"]) == 1
p = json.load(open(os.path.join(pl, "Ports.lpl")))
assert [i["label"] for i in p["items"]] == ["Game"], p
assert not os.path.exists(os.path.join(pl, "Nintendo DS.lpl"))
P
o=$(run); case "$o" in *unchanged*) ok "unchanged tree skipped";; *) bad "unchanged skip" "$o";; esac
chk() { local what=$1; shift; "$@"; local o; o=$(run); case "$o" in *unchanged*) bad "$what" "$o";; *games*) ok "$what rescans";; *) bad "$what" "$o";; esac; }
sleep 1.1
chk "new game"        touch "$T/roms/SFC/new.smc"
chk "removed game"    rm "$T/roms/SFC/new.smc"
chk "game in subdir"  touch "$T/roms/GBA/sub/two.gba"
chk "renamed game"    mv "$T/roms/GBA/a.gba" "$T/roms/GBA/a2.gba"
chk "new core"        touch "$T/cores/melonds_libretro.so"
chk "systems.tsv"     touch -d '+1 min' "$T/sys.tsv"
chk "card state"      sh -c "echo state=nocard > '$T/card'"
o=$(run --force); case "$o" in *games*) ok "--force rescans";; *) bad "--force" "$o";; esac
[ -f "$T/pl/Nintendo DS.lpl" ] && ok "new core gets its playlist" || bad "new core" "no NDS playlist"
[ -f "$T/pl/ReduxOS - Games card.lpl" ] && python3 -c "import json,sys; json.load(open(sys.argv[1]))" "$T/pl/ReduxOS - Games card.lpl" \
  && ok "no-card list written and valid" || bad "no-card list" "missing or invalid"
# speed: 20k games must not take a fork per game (old script: minutes on the device)
mkdir -p "$T/roms/SFC/big"; (cd "$T/roms/SFC/big" && seq -f 'g%05g.sfc' 1 20000 | xargs touch)
s=$(date +%s%N); run --force >/dev/null; ms=$(( ($(date +%s%N)-s)/1000000 ))
[ $ms -lt 20000 ] && ok "20k games scanned in ${ms} ms" || bad "speed" "${ms} ms"
[ $fail -eq 0 ] && echo "test-scan-roms: all ok" || { echo "test-scan-roms: FAILED"; exit 1; }
