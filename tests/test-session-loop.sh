#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test of the player session (image/rootfs/etc/reduxos-skel-player/.bash_profile), menu-first:
# fake redux-menu / redux-run / retroarch on PATH, tty faked as tty1. No device, no root. Exit 0 = pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=$HERE/image/rootfs/etc/reduxos-skel-player/.bash_profile
fail=0; ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }

# run_session <case dir>: source the profile in a fresh bash, as the tty1 login would
run_session() {
	local T=$1
	env -i HOME="$T/home" XDG_RUNTIME_DIR="$T/rt" PATH="$T/bin:/usr/bin:/bin" T="$T" \
		bash -c 'tty() { echo /dev/tty1; }; setterm() { :; }; clear() { :; }; . "$0"' "$PROFILE" > "$T/out" 2>&1
}
mk() {
	local T; T=$(mktemp -d); mkdir -p "$T/bin" "$T/home" "$T/rt"
	printf '#!/bin/sh\necho "$*" >> "$T/run.log"\n' > "$T/bin/redux-run"
	printf '#!/bin/sh\necho ra >> "$T/ra.log"\n' > "$T/bin/retroarch"
	chmod +x "$T/bin/"*; echo "$T"
}

echo "== menu writes one request, then the player leaves"
T=$(mk)
cat > "$T/bin/redux-menu" <<'M'
#!/bin/bash
n=$(cat "$T/n" 2>/dev/null || echo 0); echo $((n + 1)) > "$T/n"
[ "$n" = 0 ] && printf 'GBA\t/roms/GBA/Game One.gba\n' > "$XDG_RUNTIME_DIR/redux-menu.request"
exit 0
M
chmod +x "$T/bin/redux-menu"; run_session "$T"
[ "$(cat "$T/run.log" 2>/dev/null)" = "GBA /roms/GBA/Game One.gba" ] && ok "request runs redux-run SYSTEM PATH (spaces kept)" || bad run "$(cat "$T/run.log" 2>/dev/null)"
[ "$(cat "$T/n")" = 2 ] && ok "menu started again after the game" || bad restarts "$(cat "$T/n")"
[ ! -e "$T/ra.log" ] && ok "RetroArch not started as a home screen" || bad ra "started"
[ ! -e "$T/rt/redux-menu.request" ] && ok "request file removed" || bad req "left behind"
grep -q "Menu closed." "$T/out" && ok "falls to the console shell text" || bad shell "$(tail -2 "$T/out")"
rm -rf "$T"

echo "== menu crashes at once three times -> RetroArch fallback"
T=$(mk)
printf '#!/bin/sh\nn=$(cat "$T/n" 2>/dev/null || echo 0); echo $((n + 1)) > "$T/n"; exit 1\n' > "$T/bin/redux-menu"
chmod +x "$T/bin/redux-menu"; run_session "$T"
[ "$(cat "$T/n")" = 3 ] && ok "three tries" || bad tries "$(cat "$T/n")"
[ -s "$T/ra.log" ] && ok "RetroArch started as fallback" || bad fallback "no retroarch"
grep -q "fast exit 3/3" "$T/home/redux-menu.log" && ok "logged to ~/redux-menu.log" || bad log "missing"
rm -rf "$T"

echo "== no redux-menu installed -> RetroArch as before"
T=$(mk); run_session "$T"
[ -s "$T/ra.log" ] && ok "RetroArch started" || bad ra "not started"
rm -rf "$T"

echo "== not tty1 (SSH) -> nothing starts"
T=$(mk); printf '#!/bin/sh\necho x > "$T/n"\n' > "$T/bin/redux-menu"; chmod +x "$T/bin/redux-menu"
env -i HOME="$T/home" XDG_RUNTIME_DIR="$T/rt" PATH="$T/bin:/usr/bin:/bin" T="$T" \
	bash -c 'tty() { echo /dev/pts/0; }; . "$0"' "$PROFILE" > /dev/null 2>&1
[ ! -e "$T/n" ] && [ ! -e "$T/ra.log" ] && ok "SSH login gets a shell only" || bad ssh "a frontend started"
rm -rf "$T"
exit $fail
