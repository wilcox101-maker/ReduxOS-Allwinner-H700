# Device settings

ReduxOS keeps the device settings that need root in one key=value file, `/var/lib/reduxos/settings.cfg`, and applies
them at every boot (`reduxos-settings.service`). The shape is ROCKNIX's `system.cfg` with its autostart scripts
([`CREDITS.md`](../CREDITS.md)). Brightness and volume are not here: the Redux menu and the hotkeys keep those as
the player (`redux-brightness`, ALSA state).

| Key | Values | Default | Applies to |
|---|---|---|---|
| `system.cpugovernor` | any of `scaling_available_governors` | kernel default (schedutil) | every cpufreq policy |
| `system.turbo` | `on`, `off` | `off` | `cpufreq/boost` (the 1512 MHz OPP) |
| `system.gpumaxfreq` | any of the GPU's devfreq `available_frequencies` (Hz) | highest (648 MHz) | GPU `max_freq` |
| `system.suspendmode` | `s2idle`, `off` | `s2idle` | `/run/systemd/sleep.conf.d/60-reduxos.conf` |
| `system.timezone` | a zone under `/usr/share/zoneinfo` | left as it is (UTC) | `/etc/localtime`, `/etc/timezone` |

No key changes a voltage: governors, turbo and the GPU cap pick among the device tree's operating points.

## From a shell (admin)
`sudo reduxos-settings set system.turbo on`, `get KEY`, `unset KEY` (back to the default), `list`, `choices KEY`.

## From the Redux menu (player)
1. Offer the values from `reduxos-settings choices KEY` (read-only; the player may run it) and show the current one
   from `reduxos-settings get KEY`.
2. Write one line `KEY=VALUE` (or `KEY=` to reset) to `/run/reduxos/request/setting`. Write a temp file in the same
   directory and rename it, so the request appears whole.
3. `reduxos-settings-request.path` runs `reduxos-settings request` as root. It moves the file into a root-only
   directory, reads at most 256 bytes, and accepts only a known key with a value that passes the same check as `set`.
4. The answer replaces `/run/reduxos/setting.status`: `<UTC time> ok KEY`, `<UTC time> refused KEY`, or
   `<UTC time> refused` for a malformed request. The request text is never echoed.

Desk-tested (`tests/test-settings.sh`); not run on a device.

## Game settings: shaders, overlays, aspect ratio (player)
These need no root, so they live in the player's own file, `~/.config/reduxos/game-settings.cfg`, and the menu writes
them with `redux-game-settings set KEY VALUE` (`get`, `unset`, `list`, `choices NAME`). A key is `SCOPE.NAME`, where
SCOPE is `global`, a system folder from `systems.tsv` (`GBA`), or one game, `GBA["Game One.gba"]` (the file name on
the card). The narrowest scope that is set wins, as in ROCKNIX's `setsettings.sh` (`global.*`, `<system>.*`,
`<system>["<rom>"].*`).

| NAME | Values | Becomes |
|---|---|---|
| `shader` | `off`, or a `.glslp` preset under `/usr/share/libretro/shaders/shaders_glsl` | `--set-shader`, `video_shader_enable` |
| `overlay` | `off`, or a `.cfg` under `/usr/share/libretro/overlays` | `input_overlay_enable`, `input_overlay` |
| `ratio` | `core`, `4:3`, `16:9`, `3:2`, `8:7`, `square`, `full` | `aspect_ratio_index` (RetroArch 1.22 numbering) |
| `smooth` | `on`, `off` | `video_smooth` |

`redux-run` asks `redux-game-settings appendconfig` for each RetroArch launch and passes the result with
`--appendconfig` (and `--set-shader`); with nothing set the command is unchanged and RetroArch's own settings and its
Quick Menu overrides stand. Values are checked on `set` and again at launch; a preset or overlay path must stay inside
its folder. The presets and overlays come from the `reduxos-ra-assets` package (`tools/build-ra-assets.sh`): libretro
`glsl-shaders` presets whose every file states a licence (the list is
`/usr/share/doc/reduxos-ra-assets/glsl-presets.txt`), and `common-overlays` borders and effects (CC-BY-4.0).

Desk-tested (`tests/test-game-settings.sh`); no shader has run on the Mali-G31 yet.
