# SPDX-License-Identifier: GPL-2.0-only
# ReduxOS player session. Runs only on the physical console (tty1); an SSH or other login just
# gets a shell. The Redux menu (redux-menu, roadmap S4) is the home screen; RetroArch runs games
# through redux-run. Both drive KMS/GBM directly (no desktop). On exit, drop to a shell so the
# device is recoverable rather than looping.
if [ "$(tty)" = "/dev/tty1" ] && [ -z "$RETROARCH_RUNNING" ]; then
    export RETROARCH_RUNNING=1
    # Quiet the console cursor/blanking while the frontend owns the screen.
    setterm -cursor off 2>/dev/null || true
    RT="${XDG_RUNTIME_DIR:-}"

    # Menu-first (launch contract docs/launch-contract.md section 3): the menu writes
    # $XDG_RUNTIME_DIR/redux-menu.request (SYSTEM<TAB>PATH) and exits; we run it with redux-run and
    # start the menu again. No request = the player left the menu. A menu that keeps dying within
    # seconds (3 times in a row) falls back to RetroArch, so a broken menu never leaves a dead screen
    # (crash-loop guard as in muOS script/mux/frontend.sh).
    redux_menu_loop() {
        local MREQ fast=0 t0 rc sys path
        if [ -n "$RT" ]; then MREQ="$RT/redux-menu.request"; else MREQ="/tmp/redux-menu-$(id -u).request"; fi
        while :; do
            rm -f "$MREQ"
            t0=$(date +%s)
            redux-menu 2>> "$HOME/redux-menu.log"; rc=$?
            if [ -s "$MREQ" ]; then
                IFS=$'\t' read -r sys path < "$MREQ"; rm -f "$MREQ"
                redux-run "$sys" "$path" || true
                fast=0; continue
            fi
            [ "$rc" = 0 ] && return 0
            if [ $(( $(date +%s) - t0 )) -lt 10 ]; then fast=$((fast + 1)); else fast=0; fi
            echo "redux-menu exited ($rc) at $(date -Is), fast exit $fast/3" >> "$HOME/redux-menu.log"
            [ "$fast" -ge 3 ] && return 1
            sleep 1
        done
    }

    # RetroArch loop (also the fallback): picking a port/app in RetroArch loads the redux_exec core,
    # which writes the script path to a request file and closes RetroArch; we run it, then bring
    # RetroArch back.
    retroarch_loop() {
        local REQ
        if [ -n "$RT" ]; then REQ="$RT/redux-exec.request"; else REQ="/tmp/redux-exec-$(id -u).request"; fi
        while :; do
            rm -f "$REQ"
            retroarch --verbose 2>> "$HOME/retroarch-boot.log"
            [ -s "$REQ" ] || break
            target=$(head -n1 "$REQ"); rm -f "$REQ"
            redux-launch "$target" || true
        done
    }

    if command -v redux-menu >/dev/null 2>&1; then
        if ! redux_menu_loop; then
            echo "Redux menu failed to start (log: ~/redux-menu.log); starting RetroArch." >> "$HOME/redux-menu.log"
            retroarch_loop
        fi
    else
        retroarch_loop
    fi
    setterm -cursor on 2>/dev/null || true
    # The frontend exited. On a keyboardless handheld a bare console prompt is unusable, so bring up
    # the fly-out OSK terminal (gamepad-driven) if the graphics stack is there; fall back to a plain shell.
    clear 2>/dev/null || true
    echo "Menu closed."
    if command -v redux-shell >/dev/null 2>&1 && [ -e /dev/dri/card0 ]; then
        echo "Opening the on-screen-keyboard shell (left stick = pointer, A = click)..."
        redux-shell || true
    fi
    echo "ReduxOS console shell (player)."
    type redux-help >/dev/null 2>&1 && redux-help
    echo
    echo "Commands: 'redux-menu' (home) · 'retroarch' (game UI) · 'redux-shell' (OSK terminal) · 'redux-files' (OSK file mgr)"
    echo "(No keyboard? the OSK is gamepad-driven; or pair Bluetooth/USB, or SSH in as redux with your provisioned key.)"
fi
