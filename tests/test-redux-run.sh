#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Launch-contract desk test (docs/launch-contract.md): redux-run against the real systems.tsv and a fake
# cores dir, games card and runners (no RetroArch, no root, no device). Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
RUN=$HERE/image/rootfs/usr/local/bin/redux-run
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
mkdir -p "$T/cores" "$T/runners" "$T/roms/GBA" "$T/roms/PS" "$T/roms/PORTS" "$T/roms/NDS" "$T/home"
touch "$T/cores/mgba_libretro.so" "$T/roms/GBA/Game One.gba" "$T/roms/GBA/notes.txt" "$T/roms/PS/disc.chd" "$T/roms/PORTS/Port.sh"
touch "$T/outside.gba"
printf '#!/bin/sh\necho "fake-ra $*"\n' > "$T/ra"; printf '#!/bin/sh\necho "fake-launch $*"\nexit 7\n' > "$T/launch"
chmod +x "$T/ra" "$T/launch"
r() { REDUX_SYSTEMS=${REDUX_SYSTEMS:-$HERE/image/rootfs/usr/share/reduxos/systems.tsv} HOME=$T/home REDUX_CORES=$T/cores REDUX_RUNNERS=$T/runners REDUX_ROMS=$T/roms REDUX_RETROARCH=$T/ra \
      REDUX_LAUNCH=$T/launch "$RUN" "$@"; }
st() { r --list | awk -F'\t' -v s="$1" '$1==s{print $3}'; }

echo "== --list"
[ "$(st GBA)" = ready ] && ok "installed core -> ready" || bad GBA "$(st GBA)"
[ "$(st PS)" = no-core ] && ok "core not installed -> no-core" || bad PS "$(st PS)"
[ "$(st PORTS)" = ready ] && ok "redux_exec -> ready" || bad PORTS "$(st PORTS)"
[ "$(st OPENBOR)" = portmaster ] && ok "via:portmaster -> portmaster" || bad OPENBOR "$(st OPENBOR)"
[ "$(st PGM2)" = unsupported ] && ok "unsupported -> unsupported" || bad PGM2 "$(st PGM2)"
n=$(r --list | wc -l); m=$(grep -cv '^\(#\|$\)' "$HERE/image/rootfs/usr/share/reduxos/systems.tsv")
[ "$n" = "$m" ] && ok "one line per systems.tsv row ($n)" || bad count "$n != $m"
e=$(r --list | awk -F'\t' '$1=="GBA"{print $5}'); [ "$e" = "gba;zip" ] && ok "5th column = the row's extensions" || bad exts "$e"

echo "== run"
out=$(r GBA "$T/roms/GBA/Game One.gba"); rc=$?
[ $rc = 0 ] && grep -q "fake-ra -L $T/cores/mgba_libretro.so $T/roms/GBA/Game One.gba" "$T/home/redux-run.log" &&
  ok "GBA game -> retroarch -L core rom, logged" || bad "GBA run" "rc=$rc $(cat "$T/home/redux-run.log")"
r PORTS "$T/roms/PORTS/Port.sh" >/dev/null; [ $? = 7 ] && grep -q "fake-launch $T/roms/PORTS/Port.sh" "$T/home/redux-run.log" &&
  ok "port -> redux-launch, its exit code passed back" || bad "port" "$(tail -3 "$T/home/redux-run.log")"
c=$(r --check GBA "$T/roms/GBA/Game One.gba"); [ $? = 0 ] && [[ "$c" == *mgba_libretro.so* ]] &&
  ok "--check prints the command" || bad check "$c"

echo "== refusals"
r PS "$T/roms/PS/disc.chd" 2>/dev/null; [ $? = 3 ] && ok "missing core -> exit 3" || bad "no core" "$?"
r OPENBOR "$T/roms/GBA/Game One.gba" 2>/dev/null; [ $? = 3 ] && ok "portmaster system -> exit 3" || bad portmaster "$?"
r GBA "$T/outside.gba" 2>/dev/null; [ $? = 4 ] && ok "ROM outside the system folder -> exit 4" || bad outside "$?"
r GBA "$T/roms/GBA/notes.txt" 2>/dev/null; [ $? = 4 ] && ok "wrong extension -> exit 4" || bad ext "$?"
r GBA "$T/roms/GBA/../GBA/nope.gba" 2>/dev/null; [ $? = 4 ] && ok "missing file -> exit 4" || bad missing "$?"
r NOPE "$T/roms/GBA/Game One.gba" 2>/dev/null; [ $? = 2 ] && ok "unknown system -> exit 2" || bad unknown "$?"
r ../GBA "$T/roms/GBA/Game One.gba" 2>/dev/null; [ $? = 2 ] && ok "system name with a slash -> exit 2" || bad slash "$?"

echo "== core fallbacks (a|b: first installed wins)"
[ "$(st SFC)" = no-core ] && ok "no fallback installed -> no-core" || bad "SFC none" "$(st SFC)"
[ "$(r --list | awk -F'\t' '$1=="SFC"{print $4}')" = snes9x ] && ok "no-core names the first choice" || bad "SFC runner" "$(r --list | grep '^SFC')"
mkdir -p "$T/roms/SFC"; touch "$T/roms/SFC/g.sfc" "$T/cores/bsnes_mercury_performance_libretro.so"
c=$(r --check SFC "$T/roms/SFC/g.sfc"); [[ "$c" == *bsnes_mercury_performance_libretro.so* ]] &&
  ok "public build -> second core" || bad "SFC fallback" "$c"
touch "$T/cores/snes9x_libretro.so"
c=$(r --check SFC "$T/roms/SFC/g.sfc"); [[ "$c" == *snes9x_libretro.so* ]] &&
  ok "both installed -> first core" || bad "SFC first" "$c"

echo "== app: runner"
sed 's/^NDS\t\([^\t]*\)\t[^\t]*/NDS\t\1\tapp:drastic/' "$HERE/image/rootfs/usr/share/reduxos/systems.tsv" > "$T/sys.tsv"
touch "$T/roms/NDS/g.nds"
s=$(REDUX_SYSTEMS=$T/sys.tsv r --list | awk -F'\t' '$1=="NDS"{print $3}')
[ "$s" = no-runner ] && ok "app: runner not installed -> no-runner" || bad "no-runner" "$s"
printf '#!/bin/sh\necho "fake-drastic $*"\n' > "$T/runners/drastic"; chmod +x "$T/runners/drastic"
REDUX_SYSTEMS=$T/sys.tsv r NDS "$T/roms/NDS/g.nds" >/dev/null && grep -q "fake-drastic $T/roms/NDS/g.nds" "$T/home/redux-run.log" &&
  ok "app:drastic -> runners/drastic ROM" || bad "app run" "$(tail -2 "$T/home/redux-run.log")"

echo "== BIOS (redux-bios-check)"
BC=$HERE/image/rootfs/usr/local/bin/redux-bios-check; mkdir -p "$T/bios"
b() { REDUX_SYSTEMS=$HERE/image/rootfs/usr/share/reduxos/systems.tsv "$BC" "$T/bios"; }
o=$(b); echo "$o" | grep -q '^  opt   PS ' && ! echo "$o" | grep -q '^  need  PS ' &&
  ok "PS without a BIOS -> optional, not missing" || bad "PS opt" "$(echo "$o" | grep ' PS ')"
touch "$T/bios/scph1001.bin"; o=$(b)
echo "$o" | grep -q '^  ok    PS (Sony PlayStation): scph1001.bin' && ok "PS with any listed BIOS -> ok" || bad "PS ok" "$(echo "$o" | grep ' PS ')"
echo "$o" | grep -q '^  need  GBA ' && ok "plain bios column still required (GBA)" || bad "GBA need" "$(echo "$o" | grep ' GBA ')"

[ $fail = 0 ] && echo "PASS" || echo "FAILED"
exit $fail
