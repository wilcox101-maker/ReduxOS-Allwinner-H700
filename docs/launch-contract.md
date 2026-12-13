# Launch contract: menu ↔ ReduxOS

> Status: **desk only** (2026-12-11; session wired 2026-12-13). Tested by `tests/test-redux-run.sh` in CI; nothing here has run on a device.

The Redux menu (roadmap S4, the frontend in
[Anbernic_RG34XXSP_Redux `frontend/`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/tree/main/frontend))
and any other front end talk to ReduxOS through **one data file and one command**. Neither names a core, an
emulator path or a stock folder, so changing the core set, adding DraStic/PPSSPP standalone or PortMaster changes
ReduxOS data only, never the menu.

## 1. Data: `/usr/share/reduxos/systems.tsv`
Already shipped ([`image/rootfs/usr/share/reduxos/systems.tsv`](../image/rootfs/usr/share/reduxos/systems.tsv)),
also read by `redux-scan-roms` and `redux-bios-check`. One row per system, tab-separated:

| Column | Meaning |
|---|---|
| `folder` | Folder under `/roms` (common H700 card layout). Also the **system id** the menu passes to `redux-run`. |
| `label` | Name shown to the player |
| `core` | Runner, one of: libretro core basename (`mgba` → `mgba_libretro.so`), or fallbacks `a|b` (first installed wins; `--list` names `a` when none is) · `redux_exec` (ports/apps via `redux-launch`) · `app:<name>` (standalone emulator, run as `/usr/share/reduxos/runners/<name> ROM`) · `via:portmaster` · `todo:<core>` · `unsupported` |
| `bios` | Required BIOS filenames in `/roms/bios`, `;`-separated, `-` none. `opt:a;b` = any one of them helps but the core runs without (PS1: `pcsx_rearmed`'s built-in BIOS) |
| `exts` | Accepted extensions, `;`-separated |

`app:<name>` is new with this contract; no row uses it yet. The standalone DraStic and PPSSPP rows switch to it
when their packages and runner scripts land (distro work, not menu work).

## 2. Command: `redux-run`
[`image/rootfs/usr/local/bin/redux-run`](../image/rootfs/usr/local/bin/redux-run), runs as the player.

| Call | Does |
|---|---|
| `redux-run --list` | One line per row: `folder⇥label⇥state⇥runner⇥exts`. `state` = `ready`, `no-core`, `no-runner`, `planned`, `portmaster`, `unsupported`. The menu offers only `ready` systems, and lists only files with that row's extensions. |
| `redux-run --check SYSTEM PATH` | Prints the command it would run; runs nothing. |
| `redux-run SYSTEM PATH` | Starts it; exit code = the runner's. Log: `~/redux-run.log`. |

Exit codes: `2` bad request (unknown system, bad name) · `3` system not runnable (state above) · `4` path refused
(outside `/roms/<folder>`, wrong extension, missing). Ports and apps keep `redux-launch`'s own path rules.

## 3. Session hand-off
On stock the menu writes a launch line and exits, and stock `dmenu_ln` runs it. ReduxOS does the same in the
player's `.bash_profile` ([`image/rootfs/etc/reduxos-skel-player/.bash_profile`](../image/rootfs/etc/reduxos-skel-player/.bash_profile)),
when `redux-menu` is installed (`reduxos-menu`, [`tools/build-redux-menu.sh`](../tools/build-redux-menu.sh)):

1. The menu writes `$XDG_RUNTIME_DIR/redux-menu.request`: one line, `SYSTEM⇥PATH`, and exits 0.
2. The session loop runs `redux-run SYSTEM PATH`, deletes the request, and starts the menu again.
3. No request file and exit 0 = the player left the menu: the console/OSK shell, as before.
4. The menu exiting non-zero within 10 s, 3 times in a row, falls back to the RetroArch loop (crash-loop
   guard, as muOS `script/mux/frontend.sh` does), so a broken menu never leaves a dead screen.

Restart and Power Off: the menu creates `/run/reduxos/request/reboot` or `poweroff` (root:player 0770); the
`reduxos-reboot-request.path` / `reduxos-poweroff-request.path` units act on it as root. No arguments cross.
Desk test: [`tests/test-session-loop.sh`](../tests/test-session-loop.sh). **Desk only**: not run on a device.

## What waits on distro decisions
Final core set (rows change, the contract doesn't) · standalone DraStic/PPSSPP packages and runners · PortMaster
device rows in [portmaster.md](portmaster.md) · panel/display layer.
