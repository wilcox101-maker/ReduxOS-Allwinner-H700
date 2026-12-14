#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for redux-game-settings and its use in redux-run: fake shader/overlay folders, a fake RetroArch that
# prints its arguments. Checks scopes (game > system > global), value checks (no path escapes), the appendconfig
# file and --set-shader, and that redux-run is unchanged when nothing is set. No root, no device.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
GS=$HERE/image/rootfs/usr/local/bin/redux-game-settings
RUN=$HERE/image/rootfs/usr/local/bin/redux-run
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
export REDUX_GAME_SETTINGS=$T/home/.config/reduxos/game-settings.cfg REDUX_SHADERS=$T/sh REDUX_OVERLAYS=$T/ov
mkdir -p "$T/sh/crt" "$T/sh/handheld" "$T/ov/borders" "$T/home" "$T/cores" "$T/roms/GBA" "$T/run"
touch "$T/sh/crt/crt-pi.glslp" "$T/sh/handheld/lcd3x.glslp" "$T/sh/crt/notes.txt" "$T/ov/borders/gb.cfg" "$T/secret.glslp"
touch "$T/cores/mgba_libretro.so" "$T/roms/GBA/Game One.gba" "$T/roms/GBA/Other.gba"
printf '#!/bin/sh\nfor a; do printf "[%%s]" "$a"; done; echo\n' > "$T/ra"; chmod +x "$T/ra"
g() { "$GS" "$@"; }
g set global.shader crt/crt-pi.glslp && ok "set global shader" || bad "global" ""
g set GBA.shader handheld/lcd3x.glslp && g set 'GBA["Game One.gba"].shader' off && ok "set system + game shader" || bad "scopes" ""
g set GBA.shader ../secret.glslp 2>/dev/null; [ $? = 2 ] && ok "path outside the shader folder refused" || bad "escape" ""
g set GBA.shader crt/notes.txt 2>/dev/null; [ $? = 2 ] && ok "non-preset file refused" || bad "ext" ""
g set GBA.shader crt/missing.glslp 2>/dev/null; [ $? = 2 ] && ok "missing preset refused" || bad "missing" ""
g set 'GBA["a=b"].shader' off 2>/dev/null; [ $? = 2 ] && ok "bad game key refused" || bad "key" ""
g set GBA.ratio 4:3 && g set global.smooth on && g set GBA.overlay borders/gb.cfg && ok "ratio, smooth, overlay set" || bad "others" ""
g set GBA.ratio 5:4 2>/dev/null; [ $? = 2 ] && ok "unlisted ratio refused" || bad "ratio" ""
[ "$(g get GBA.ratio)" = 4:3 ] && ok "get" || bad "get" "$(g get GBA.ratio)"
[ "$(g choices shader | head -n 2 | tr '\n' ' ')" = "off crt/crt-pi.glslp " ] && ok "shader choices: off + presets" || bad "choices" "$(g choices shader)"
sh=$(g appendconfig GBA "$T/roms/GBA/Other.gba" "$T/o.cfg")
[ "$sh" = "$T/sh/handheld/lcd3x.glslp" ] && ok "system shader for an unlisted game" || bad "resolve system" "$sh"
grep -q '^aspect_ratio_index = "0"$' "$T/o.cfg" && grep -q '^video_smooth = "true"$' "$T/o.cfg" && grep -q "^input_overlay = \"$T/ov/borders/gb.cfg\"$" "$T/o.cfg" &&
  ok "appendconfig: ratio 4:3 = 0, global smooth, overlay path" || bad "cfg" "$(cat "$T/o.cfg")"
sh=$(g appendconfig GBA "$T/roms/GBA/Game One.gba" "$T/o.cfg")
[ -z "$sh" ] && grep -q '^video_shader_enable = "false"$' "$T/o.cfg" && ok "game scope off beats system and global" || bad "game off" "$sh"
echo 'GBA.ratio=9:9' >> "$REDUX_GAME_SETTINGS"; g appendconfig GBA "$T/roms/GBA/Other.gba" "$T/o.cfg" >/dev/null 2>&1
! grep -q aspect_ratio_index "$T/o.cfg" && ok "hand-edited bad value ignored" || bad "bad value" "$(cat "$T/o.cfg")"
g unset GBA.ratio; [ -z "$(g get GBA.ratio)" ] && ok "unset" || bad "unset" ""
r() { HOME=$T/home XDG_RUNTIME_DIR=$T/run REDUX_SYSTEMS=$HERE/image/rootfs/usr/share/reduxos/systems.tsv REDUX_CORES=$T/cores \
      REDUX_ROMS=$T/roms REDUX_RETROARCH=$T/ra REDUX_GAMESET=$GS "$RUN" "$@"; }
r GBA "$T/roms/GBA/Other.gba"; out=$(grep '^\[' "$T/home/redux-run.log" | tail -n 1)
[[ "$out" == *"[--appendconfig][$T/run/redux-run.append.cfg][--set-shader][$T/sh/handheld/lcd3x.glslp]"* ]] && ok "redux-run passes --appendconfig and --set-shader" || bad "redux-run" "$out"
rm -f "$REDUX_GAME_SETTINGS"; r GBA "$T/roms/GBA/Other.gba"; out=$(grep '^\[' "$T/home/redux-run.log" | tail -n 1)
[ "$out" = "[-L][$T/cores/mgba_libretro.so][$T/roms/GBA/Other.gba]" ] && ok "nothing set: command unchanged" || bad "unchanged" "$out"
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
