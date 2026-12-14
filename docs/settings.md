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
Settings > Device (Redux PR #336, `frontend/src/devset.c`; menu pin 6bc554d includes it, PR #337 tools and PR #338 Owner Access) does exactly this; new keys appear there without a menu change.

The menu's Settings terminal tools (Task Monitor, Input Test, Network Setup, Bluetooth, and Audio's Mixer and Speaker Test) are root-owned scripts in
`/usr/share/reduxos/tools/`, run as the player through `redux-run APPS` -> `redux-launch` -> `redux-kbapp` (OSK terminal).
`image/check-hardening.sh` fails the image if the player could write to them. Network Setup (`iwctl`) and Bluetooth
(`bluetoothctl`) work because the player is in groups `netdev` (iwd's D-Bus policy allows only root, sudo and netdev) and
`bluetooth` (maintainer, 2026-12-14). The image creates `netdev`, which Ubuntu does not ship.
Terminal and File Manager (`mc`) run the same way. Settings > Owner Access sets the owner's `sudo` password once
(see [build.md](build.md#first-boot-and-admin-access)).

1. Offer the values from `reduxos-settings choices KEY` (read-only; the player may run it) and show the current one
   from `reduxos-settings get KEY`.
2. Write one line `KEY=VALUE` (or `KEY=` to reset) to `/run/reduxos/request/setting`. Write a temp file in the same
   directory and rename it, so the request appears whole.
3. `reduxos-settings-request.path` runs `reduxos-settings request` as root. It moves the file into a root-only
   directory, reads at most 256 bytes, and accepts only a known key with a value that passes the same check as `set`.
4. The answer replaces `/run/reduxos/setting.status`: `<UTC time> ok KEY`, `<UTC time> refused KEY`, or
   `<UTC time> refused` for a malformed request. The request text is never echoed.

Desk-tested (`tests/test-settings.sh`); not run on a device.
