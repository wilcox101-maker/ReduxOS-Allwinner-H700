# PortMaster on ReduxOS

**Status: desk only.** Nothing on this page has run on an RG34XX-SP yet. `[D]` = read in the source named,
`[I]` = inference, `[V]` = checked on hardware.

Approved by the maintainer 2026-12-11 (PortMaster and its runtime libraries, ports and card apps run by script;
ports and BIOS live on TF2, never TF1). This page is the integration contract: what PortMaster expects, how
other H700 systems meet it, and how ReduxOS does.

## The PortMaster side (pinned release `2026.11.17-0700`, see [`../PROVENANCE.md`](../PROVENANCE.md))
All paths are inside `PortMaster.zip`. [D]
- `PortMaster.sh` finds `controlfolder` (`/opt/tools/PortMaster` on ReduxOS) and sources `utils/pm_launch.txt`
  with its own arguments, so `PortMaster.sh reduxos` loads `reduxos/launch_hooks.txt`.
- `utils/pm_launch.txt` defines the default `pm_hook_*` steps (env, GUI env, autoinstall dirs, pre-launch, run
  pugwash, post-launch, frontend refresh); a CFW's `launch_hooks.txt` redefines only what differs.
- `control.txt`: `ESUDO=""` when `sudo` fails (the player has none); sources `device_info.txt` and `funcs.txt`;
  ports then source `mod_${CFW_NAME}.txt` if it exists.
- `device_info.txt` 0.2.8: `CFW_NAME` comes from known marker files, else `/etc/os-release` keys `OS_NAME`, `NAME`,
  `ID` in that order. On ReduxOS that is `Ubuntu` (`image/build-image.sh` keeps Ubuntu's os-release unmodified).
  `GPU_DRIVER` is `panfrost` when `panfrost_dri.so` is installed.
- `funcs.txt`: `PM_CAN_MOUNT` (default `Y`) chooses bind mounts or symlinks for `bind_directories`/`bind_files`.
- `libgl_default.txt`: gl4es for ports that need desktop GL 2.1: `LIBGL_ES=2 LIBGL_GL=21 LIBGL_FB=4` (GBM) when
  `/dev/dri/card0` exists. gl4es opens `/dev/dri/card0` unless `LIBGL_DRMCARD` is set
  ([gl4es `src/gl/init.c`](https://github.com/ptitSeb/gl4es/blob/c32ca4a966f8d9bb846d02c6c59f2b5689b94825/src/gl/init.c#L223-L232)).
- `pylibs/harbourmaster/platform/__init__.py`: an unknown CFW gets `PlatformBase` (generic). `hm_install.py`
  (`_install_portmaster`) extracts a new `PortMaster.zip` over the folder and removes no other files, so files
  ReduxOS adds there survive PortMaster's self-update.
- Runtimes (LÖVE 11.5, Godot, Mono, ...) are `.squashfs` files PortMaster downloads per port and mounts.

## How other H700 systems do it
Files named are in the pinned `PortMaster.zip` [D]; the "runs as" column is each system's design [I] (all start
their frontend as root).

| System | User PortMaster runs as | GPU stack | What it adds |
|---|---|---|---|
| ROCKNIX | root | Mesa Panfrost | `mod_ROCKNIX.txt` (Godot options, sway full screen helper), `libgl_ROCKNIX.txt` (gl4es only when `glxinfo` finds no desktop GL), own `control.txt` |
| Knulli | root | stock Mali (stock kernel) | `knulli/control.txt`, `knulli/gamecontrollerdb.txt`, `mod_knulli.txt` |
| muOS | root | stock Mali (stock kernel) | `muos/launch_hooks.txt` (sets `ESUDO=""`, `directory=mnt/mmc` or `mnt/sdcard`, own Python) |

All three run ports as root. ReduxOS runs them as the unprivileged `player`, so it has to solve mounting and
device access without root. ROCKNIX is the closest match for graphics (Panfrost on mainline).

## How ReduxOS meets it
| Need | ReduxOS | Where |
|---|---|---|
| PortMaster itself | Pinned zip, SHA-256 checked, unpacked to `/opt/tools/PortMaster`, owned by `player` | `tools/fetch-portmaster.sh`, `image/build-image.sh` |
| Launch hooks | `reduxos/launch_hooks.txt`: `HM_PORTS_DIR=/roms/ports`, pySDL2 from the multiarch dir, `kmsdrm`, refresh RetroArch's Ports playlist | `image/portmaster/` |
| Per-CFW port settings | `mod_Ubuntu.txt` (matches `CFW_NAME=Ubuntu`): Godot full screen at the panel mode, `PM_CAN_MOUNT=N` | `image/portmaster/mod_Ubuntu.txt` |
| Runtime mounts without root | `mount`/`umount` wrappers use `squashfuse` for `.squashfs`, `PM_CAN_MOUNT=N` | `/usr/local/libexec/reduxos-pm-bin`, [changelog](changelog.md) 2026-12-12 |
| gl4es on Panfrost | `LIBGL_DRMCARD` = the first DRM card with a connector. The H700 display (sun4i-drm) and GPU (panfrost, render-only) are separate DRM devices, so `card0` can be the GPU [I] | `/etc/default/reduxos-portmaster` |
| Virtual keys (gptokeyb) | `/dev/uinput` group `input`, `player` is in it | `etc/udev/rules.d/70-reduxos-uinput.rules` |
| Ports folder | TF2 `Roms/PORTS`; `/roms/ports` resolves to it (FAT/exFAT names are case-insensitive; ext4 gets a symlink) | `redux-setup-roms` |
| Start from the frontend | `PORTS` row `redux_exec` → `redux-launch` (only `/roms/PORTS`, `/roms/APPS`, PortMaster) | [launch-contract.md](launch-contract.md) |

## One gamepad device (R34, carried over)
The pad is two kernel devices: `gpio-keys-gamepad` (buttons) and `adc-joystick` (sticks) [V] bench 4. SDL (so
gptokeyb and most ports) and RetroArch map one controller per device, so the sticks would be lost. ROCKNIX solves
this in the kernel (its own joypad driver), muOS with a remapped `muOS-Keys` device (see
[hardware/input.md](hardware/input.md)). ReduxOS uses the H700 research image's R34 merge, which ran on hardware at
bench 3 [V] (buttons, X, Y, RY; RX's sign was fixed later by kernel patch 0006) but never reached this repo:
Ubuntu's `interception-tools` (`udevmon` grabs both sources and `uinput` makes one **ReduxOS Gamepad**,
`/etc/interception/`), RetroArch autoconfig `ReduxOS_Gamepad.cfg` with player 1 preferring it, and
`redux-osk-pointer` reading it first. SDL maps it without a database line: it has the standard `BTN_*` and
`ABS_X/Y/RX/RY` codes [I]. VM test `tests/r34-input-merge/run.sh` passes here (caps exact, key and axes arrive,
sources grabbed).

## DraStic (NDS), private builds only
The maintainer, 2026-12-13: "For now use everything I have to get it done!" DraStic is closed source; the
archive's `LICENSE.txt` records its author's permission to redistribute. ReduxOS takes it exactly as ROCKNIX
packages it (`drastic-sa`: same `drastic.tar.gz`, same SHA-256, ROCKNIX's H700 `drastic.cfg`, whose joystick
button numbers are the ReduxOS Gamepad's) [D]. `tools/fetch-drastic.sh` → `DRASTIC_TGZ=` → `/opt/drastic`
(root-owned). The maintainer, 2026-12-13: "Change that stoppage for now": every CI and device build includes it and
`tools/check-licences.sh` only warns; `ALLOW_PROPRIETARY=0` restores the refusal before any public release. The NDS row is `app:drastic`; its runner falls back to
RetroArch's desmume core when DraStic is absent.

## Ports on the maintainer's games card (TF2 inventory, 2026-12-13)
Requirements from PortMaster's `ports.json` (release of the pinned zip) [D]; stick logic from `device_info.txt` [D].
| Port | PortMaster needs | ReduxOS |
|---|---|---|
| Doom 3 | `power` (any CPU but RK3326/PX30) | met: H700 |
| Morrowind (openmw) | `!lowres`, `!crossmix`, `analog_2` | 720x480 is not lowres; `analog_2` from the merged pad (`mod_Ubuntu.txt`: `device_info.txt` treats ADC readings >= 1020 as an idle channel, a 10-bit rail, so it may count one stick on the 12-bit H700 GPADC [I]) |
| Morrowind: `python_3.11` runtime | `Morrowind.sh` (PortMaster-New `ports/openmw`, commit `e3b97a6`, 2026-03-10) mounts `python_3.11.squashfs` only when `PM_CAN_MOUNT=Y` **and** the system `python3` is older than 3.9; its mod-manager scripts (`esmm/utils`) and `settings_cfg.py` import only the standard library | not needed: ReduxOS ships Ubuntu's `python3` 3.12, so the port prints "No custom environment needed" and uses it (desk run of the port's own check with a 3.12 `python3`, with `PM_CAN_MOUNT` N and Y; a 3.8 control asks for the runtime). `check-hardening.sh` fails an image whose `python3` is older than 3.9 |
| Half-Life, DevilutionX, Doom Engines, Space Cadet Pinball | no runtime, no reqs; bundled libs, gl4es, gptokeyb | gl4es card (`LIBGL_DRMCARD`), gptokeyb via `/dev/uinput` |
| Ports with a `.squashfs` runtime (Godot, LÖVE, Mono, Python 3.11, ...) | PortMaster downloads and mounts it | `squashfuse` wrappers (no root) |
| GTA III, GTA Vice City | not in PortMaster's current list; already on the card | run as native `.sh` ports like the rest |
| OpenBOR (4 `.pak`) | **not a PortMaster port** (absent from `ports.json`) | standalone engine: `tools/build-openbor.sh` builds DCurrent/openbor at the commit ROCKNIX pins (BSD-3); the `OPENBOR` row is `app:openbor` |

## OpenBOR
OpenBOR is a game engine, not a PortMaster port (`ports.json` of the pinned release has no OpenBOR entry) [D].
ROCKNIX builds it from DCurrent/openbor `b8303cc` with `-Werror` removed and runs it with `start_OpenBOR.sh`:
one pak linked into `Paks/`, `cd` to the config folder, run `OpenBOR` [D]. ReduxOS builds the same commit with
upstream's `BUILD_LINUX_LE_arm` target (no patch needed) into `reduxos-openbor` (`/usr/bin/OpenBOR`, SDL2 on
KMS/DRM; desk build checked: aarch64, links only SDL2, Vorbis, libvpx, libpng, zlib) and `runners/openbor`
does what ROCKNIX's script does, per user, with saves in `Roms/saves/openbor`. Not taken from ROCKNIX: its binary
`master.cfg` (OpenBOR writes a default one) and gptokeyb (OpenBOR opens SDL game controllers itself,
`engine/sdl/control.c`). The pak is not passed on the command line: `engine/sdl/sdlport.c` copies `argv[1]`
into a fixed buffer without a length check. Not run on a device.

## Device rows (once the gate allows a bench)
PortMaster GUI opens on the panel; a LÖVE port and a Godot port run (runtime mounted by `squashfuse`); a gl4es
port runs and `LIBGL_DRMCARD` names the panel's card; gptokeyb keys reach a port; `evtest` shows one
`ReduxOS Gamepad` with both sticks; an NDS game runs in DraStic with saves in `Roms/saves/drastic`; an OpenBOR `.pak` starts without the pak menu,
the pad drives it and its saves land in `Roms/saves/openbor`.

## Desk tests
- `tests/test-portmaster-mount.sh`: the `mount`/`umount` wrappers.
- `tests/test-portmaster-env.sh`: `LIBGL_DRMCARD` picks the card with a connector (GPU first, display first,
  panel + HDMI, no DRM) and `mod_Ubuntu.txt` sets the Godot options.
- `tests/test-drastic-runner.sh`: the NDS runner (player copy, BIOS links, saves on the card, desmume fallback).
- `tests/test-openbor-runner.sh`: the OpenBOR runner (one pak linked into `Paks/`, old links dropped, real files
  kept, saves on the card).
- `tests/r34-input-merge/run.sh` (VM, root): the merged pad.
- `image/check-hardening.sh`: PortMaster owned by `player`, hooks and mod file present, os-release is Ubuntu's;
  udevmon enabled; DraStic root-owned.
