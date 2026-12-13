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

## Open items (ordered)
1. **One gamepad device.** The pad is two kernel devices: `gpio-keys-gamepad` (buttons) and `adc-joystick`
   (sticks) [V] bench 4. SDL (and so gptokeyb and most ports) maps a game controller per device; the stick-only
   device has no buttons, so ports would get buttons and d-pad but no sticks [I]. ROCKNIX solves this in the
   kernel (its own joypad driver); muOS with a remapped `muOS-Keys` device (see
   [hardware/input.md](hardware/input.md)). Design needed: a uinput combiner (`ReduxOS Gamepad`, one device with
   both) or a kernel driver, plus RetroArch autoconfig for it. Not built here.
2. **DraStic standalone.** Closed source (ROCKNIX packages it as `PKG_LICENSE="proprietary"`, a prebuilt tarball
   from `ROCKNIX/packages`). ReduxOS's rules say everything builds from source; shipping it needs the
   maintainer's call. `desmume` (libretro) stays the NDS row until then.
3. **Device rows** (once the gate allows a bench): PortMaster GUI opens on the panel; a LÖVE port and a Godot
   port run (runtime mounted by `squashfuse`); a gl4es port runs; `LIBGL_DRMCARD` matches the panel's card;
   gptokeyb keys reach a port.

## Desk tests
- `tests/test-portmaster-mount.sh`: the `mount`/`umount` wrappers.
- `tests/test-portmaster-env.sh`: `LIBGL_DRMCARD` picks the card with a connector (GPU first, display first,
  panel + HDMI, no DRM) and `mod_Ubuntu.txt` sets the Godot options.
- `image/check-hardening.sh`: PortMaster owned by `player`, hooks and mod file present, os-release is Ubuntu's.
