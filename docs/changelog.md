# Changelog

> Codes and tags on this page are explained in the [glossary](glossary.md).

Device images for benches 1–3 were built in the H700 research repo
([Allwinner-H700-Custom-Kernel-Research](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research));
the bench 4 card (2026-12-08) was the first built by this repo's pipeline (a bench build, not a release image). `[V]` = checked on hardware; everything else is desk only.
Task ids (R37…) are rows in that repo's `docs/master-task-list.md`.

## Wi-Fi register reads on bench builds, 2026-12-18
- Bench builds (`device-image` with `bench=true`) now build the kernel with `kernel/config/bench.config`:
  rtw88 debug messages and its debugfs files (`/sys/kernel/debug/ieee80211/phy*/rtw88/`), so bench rows that read
  RTL8821CS registers (D3) need no trial kernel. Shipping images are unchanged and `check-hardening.sh` now fails
  one whose kernel has these options ([rtl8821cs.md](hardware/rtl8821cs.md), ReduxOS today). Desk only, not booted.

## Wi-Fi LED sleep hang, 2026-12-17
- Kernel patch 0021: the RTL8821CS Wi-Fi LED could be written from the (not freezable) LED work queue after the
  SDIO host had suspended. That write never completed and resume then waited for ever (s2idle never woke). The
  LED now takes part in suspend (`LED_CORE_SUSPENDRESUME`): it is switched off and its work flushed while the bus
  still works. Found and checked on the virtual RG34XX-SP only (with a test delay: unpatched hangs, patched wakes);
  not run on a device. May explain the bench row B3 hang; unproven.

## Bluetooth start-up race, 2026-12-17
- Kernel patch 0020: the serdev UART layer let the H5 timer queue its transmit work before that work was set up
  (`WARNING ... __queue_work`, no hci0 in that boot). The ready flag is now set last
  ([rtl8821cs.md](hardware/rtl8821cs.md) S5). Found and checked on the virtual RG34XX-SP only; W=1 clean; not run
  on a device.

## CPU frequency scaling runs at boot, 2026-12-15
- Bench 10 [V] (PR 110 image): `sun50i-cpufreq-nvmem` was a module (arm64 defconfig `=m`) that nothing loaded: its
  OF table matches the root node's machine compatible, which raises no uevent, so udev never autoloads it. The CPU
  stayed at 1008 MHz on 0.90 V and the PR 86 speed5 OPP table was never used. Now built in
  (`CONFIG_ARM_ALLWINNER_SUN50I_CPUFREQ_NVMEM=y`), as ROCKNIX H700 and Armbian sunxi64 do. Desk only.

## Menu no longer waits for the playlist scan, 2026-12-15
- Bench 10 [V] (PR 110 image, full ~55k-file TF2): the screen stayed black about 2 min 25 s after power-on on every
  boot, because `reduxos-playlists.service` (RetroArch playlists) was ordered `Before=getty@tty1` and took 1 min 45 s,
  rescanning the whole card each time. The Redux menu scans `/roms` itself and never reads those playlists.
- The unit is no longer ordered before tty1 and runs at low CPU and idle I/O priority. `redux-scan-roms` skips the
  scan when nothing it reads has changed (stamp of systems.tsv, installed cores, card state, folder mtimes;
  `--force` rescans), and builds entries without a subshell per game. Output is byte-identical to the old script.
  Desk-tested (`tests/test-scan-roms.sh`: 20,000 games in about 1.5 s on the CI host); not yet run on a device.

## File sharing (Samba), 2026-12-14
- The games folder (`/roms`: ROMs, saves, states, BIOS) can be opened from a PC as `\\<handheld>\roms`. Off by
  default; switch it with the new `samba.enabled` setting. Player only, with its own password
  (`sudo reduxos-samba-password`), local network only (smb.conf + firewall), SMB3, no guest, no NetBIOS.
  [samba.md](samba.md). Desk-tested (`tests/test-samba.sh`, `tests/test-settings.sh`, QEMU smoke check); not run
  on a device.

## SSH on/off setting, 2026-12-14
- New `reduxos-settings` key `ssh.enabled` (`on`/`off`, ROCKNIX's `ssh.enabled`): the menu can switch the SSH server
  on or off through the usual request path. Login stays key-only; switching it on with no key installed says so.
  Not set, SSH stays as first boot left it. Desk-tested (`tests/test-settings.sh`); not run on a device.

## Charge while off, 2026-12-14
- Plugging the charger into a switched-off unit no longer boots ReduxOS (when the PMIC's e-fuse powers on for
  VBUS): the u-boot SPL sees VBUS as the only power-on cause and switches the AXP717 straight back off, so it charges
  while off. A power-key start is unchanged. Kailash's u-boot patch from ROCKNIX (`uboot/patches/0003`, credited in
  `CREDITS.md`), register bits checked against the AXP717 datasheet ([axp717-pmic.md](hardware/axp717-pmic.md)
  Solution 8). Built for LPDDR4, LPDDR3 and the A/B layout; not run on a device.

## Shaders, overlays and per-game settings, 2026-12-14
- New `reduxos-ra-assets` package (`tools/build-ra-assets.sh`, CI and device builds): 273 GLSL presets from libretro
  `glsl-shaders` (only those whose every file states a licence; 350 left out, listed in the package) and the
  `common-overlays` borders and effects (CC-BY-4.0), at the commits ROCKNIX pins. `retroarch.cfg` points at them.
- New `redux-game-settings` (player): shader, overlay, aspect ratio and smoothing per game, per system or global, as
  ROCKNIX's game settings; `redux-run` applies them with `--appendconfig`/`--set-shader` ([settings.md](settings.md)).
- Desk-tested (`tests/test-game-settings.sh`); not run on a device.

## Morrowind's Python, 2026-12-13
- The Morrowind (openmw) port needs no `python_3.11` runtime on ReduxOS: its script mounts PortMaster's
  `python_3.11.squashfs` only when the system `python3` is older than 3.9, and ReduxOS has Ubuntu's 3.12. Checked by
  running the port's own check on the desk; `check-hardening.sh` now fails an image whose `python3` is older than 3.9.
  Details: [portmaster.md](portmaster.md). Not run on a device.

## OpenBOR, 2026-12-13
- OpenBOR `.pak` games: the `OPENBOR` row was `via:portmaster`, but OpenBOR is not a PortMaster port. New
  `tools/build-openbor.sh` cross-builds DCurrent/openbor at the commit ROCKNIX pins (BSD-3-Clause) into the
  `reduxos-openbor` package (`OPENBOR_DEB=`, CI and device builds); `runners/openbor` runs a pak the way ROCKNIX's
  `start_OpenBOR.sh` does, saves in `Roms/saves/openbor`. Desk test `tests/test-openbor-runner.sh`. Details:
  [portmaster.md](portmaster.md#openbor). Not run on a device.

## Codec clocks off in sleep, 2026-12-14
- Kernel patch 0019 (ROCKNIX 0163, suspend half): the internal codec now suspends with the system, so its clocks and
  PLL_AUDIO0 stop in sleep and come back on resume ([audio.md](hardware/audio.md) S5). The amplifier rail stays
  always-on, as stock. W=1 and checkpatch clean; not run on a device.

## Power LED and low-battery warning, 2026-12-14
- The LED's red half (PI11) is named `red:status` in the device tree (upstream calls it green; ROCKNIX 0901 fix).
- New `reduxos-led` service: green, and red when on battery at 4 % or less (or 0 % at or below 3469 mV), as the stock
  kernel does (read from its disassembly: [axp717-pmic.md](hardware/axp717-pmic.md) Solutions 8). Settings
  `led.mode` (auto, green, red, off), `led.lowbattery` (4 to 25 % or off) and `led.sleep` (dark while asleep).
- Desk-tested (`tests/test-led.sh`); not run on a device.

## Device settings from ROCKNIX: cores, radios, quit hotkey, 2026-12-14
- New `reduxos-settings` keys: `system.threads` (how many CPU cores stay online; cpu0 always), `wifi.enabled` and
  `bluetooth.enabled` (rfkill soft block, applied again whenever a radio switch appears, so the late `hci0` follows
  the setting too). Menu rows use the same request path as the other settings ([settings.md](settings.md)).
- Quit hotkey **L1 + Select + Start** (ROCKNIX's default): `redux-stop` ends what `redux-run` started (SIGTERM, then
  SIGKILL after 5 s) and the player is back in the menu. `redux-run` now leaves its pid in `$XDG_RUNTIME_DIR`.
- Desk-tested (`tests/test-settings.sh`, `tests/test-redux-stop.sh` with real processes); not run on a device.

## Device settings from ROCKNIX: menu requests and turbo, 2026-12-13
- The Redux menu can now change the root-side device settings: it writes one line `KEY=VALUE` to
  `/run/reduxos/request/setting` and `reduxos-settings-request.path` applies it as root after the same checks as
  `set` (moved out of the player's reach first, 256 bytes at most, known keys only, never echoed back). The answer is
  `/run/reduxos/setting.status`. `reduxos-settings choices KEY` lists the values a menu row may offer.
  Protocol: [settings.md](settings.md).
- New key `system.turbo` (`on`/`off`) switches the 1512 MHz turbo OPP through `cpufreq/boost`, like ROCKNIX's
  `turbomode`; off by default, as the device tree leaves it.
- Desk-tested (`tests/test-settings.sh`); not run on a device.

## Device settings from ROCKNIX: settings store, 2026-12-13
- `reduxos-settings` (root) keeps device settings in `/var/lib/reduxos/settings.cfg` and `reduxos-settings.service`
  applies them at every boot, the way ROCKNIX's `system.cfg` and autostart scripts do. Keys: `system.cpugovernor`
  (any governor the kernel lists; it only picks among the device tree's operating points and never changes a voltage),
  `system.suspendmode` (`s2idle` or `off`; ReduxOS can only sleep in s2idle, so ROCKNIX's `mem`/`standby` are not
  offered), `system.gpumaxfreq` (cap the GPU, like ROCKNIX's GPU overclock toggle) and `system.timezone`.
- GPU: 648 MHz added at the same fixed 0.94 V rail as the other GPU clocks (`docs/hardware/h700-soc.md` S2: stock runs
  648 MHz with DCDC2 at 0.94 V on this chip). ROCKNIX's 0.90 V GPU table is not taken.
- Every value is checked before it is stored or applied. Admin use for now:
  `sudo reduxos-settings set system.timezone Europe/London`; menu rows come with a later request-path PR.
  Desk-tested (`tests/test-settings.sh`); not run on a device.

## Device settings from ROCKNIX: hotkeys, 2026-12-13
- **Menu + Vol** now sets the panel brightness everywhere (menu, games, shell), as on ROCKNIX's H700 builds and stock.
  `redux-brightness` uses the Redux menu's own scale (levels 1-20, default 5) and its file `/var/lib/redux/brightness`,
  so the menu and the hotkey show the same level. Plain Vol stays volume.
- Hotkey commands now run as `player` instead of `nobody`: Ubuntu's triggerhappy unit drops to `nobody`, which can't
  open the sound devices or the backlight, so the volume keys could not act outside RetroArch (found from source, not
  seen on a bench). Desk-tested (`tests/test-brightness.sh`); not run on a device. Plan for the rest of ROCKNIX's
  settings: project gap table (rocknix-settings).

## Hardware bring-up from the hardware reference, 2026-12-13
Each change follows a design in [`hardware/`](hardware/README.md) and cites its source there. Built and desk-checked
locally (DTBs schema-checked, u-boot built, kernel config checked); not run on a device.
- CPU voltages: the owner's chip (fuse 0x6C00, upstream grade `speed5`) now runs the stock b1 table: 1008/1104/1200/1416
  MHz at 950/1000/1050/1150 mV instead of upstream's 900/950/1020/1100 mV, and 936 MHz is offered as stock does
  (`sun50i-h700-redux-cpu-opp.dtsi`; [h700-soc.md](hardware/h700-soc.md) S1). Other grades are unchanged.
- RTL8821CS power-up in the u-boot SPL, every boot (`uboot/patches/0002`): BT_DIS# (PG19) and device-wake (PG17) held
  low, ALDO4 1.8 V, then Realtek's UART power-on sequence on CLDO4 (on, off 500 ms, on 3.3 V; datasheet 7.5.2). Replaces
  the PREBOOT `gpio clear PG19`, which ran after the rail had already ramped ([rtl8821cs.md](hardware/rtl8821cs.md) S1).
- Power key: the SPL writes AXP717 REG26 = 0x16 and REG22 long press = power off, the values stock writes (1 s on, 1.5 s
  long, 6 s forced off). Before, these kept whatever the last OS left ([axp717-pmic.md](hardware/axp717-pmic.md)).
- Wi-Fi in suspend: `keep-power-in-suspend` on `mmc1`, as the stock DT has, so rtw88 no longer aborts suspend with -22.
  The `system-sleep` hook that unloaded rtw88 is removed ([rtl8821cs.md](hardware/rtl8821cs.md) S2).
- Serial SysRq off (`# CONFIG_MAGIC_SYSRQ_SERIAL is not set`): noise on the debug RX wire can no longer run SysRq
  commands ([uarts.md](hardware/uarts.md) U2).

## PortMaster platform settings and the OSK shell seat, 2026-12-13
- PortMaster: `mod_Ubuntu.txt` added to `/opt/tools/PortMaster` (PortMaster's `device_info.txt` reads
  `CFW_NAME=Ubuntu` from os-release; every port sources `mod_${CFW_NAME}.txt`): Godot ports run full screen at the
  panel mode, `PM_CAN_MOUNT=N`. `/etc/default/reduxos-portmaster` sets `LIBGL_DRMCARD` to the DRM card with a
  connector, because gl4es otherwise opens `card0`, which can be the render-only Panfrost GPU. Contract and open
  items: [portmaster.md](portmaster.md). Desk test `tests/test-portmaster-env.sh`; not run on a device.
- OSK shell (`redux-shell`, cage): failed on every bench with libseat "Could not activate session: Permission
  denied". Cause, from source: libseat's logind backend calls `Session.Activate`; logind checks it with polkit
  (`org.freedesktop.login1.chvt`), and systemd's `bus-polkit.c` treats "polkit not on the bus" as access denied.
  ReduxOS ships no polkitd. Fix: Ubuntu's `seatd` daemon (`seatd -g video`, as Debian's own unit) and
  `LIBSEAT_BACKEND=seatd` in `redux-kbapp`. No polkit added. Not run on a device.

## One gamepad, DraStic, 2026-12-13
- One **ReduxOS Gamepad** (buttons + both sticks) via `interception-tools`, carried over from the H700 research
  image's R34 (bench 3 [V]); RetroArch player 1 prefers it. Ports and gptokeyb now see the sticks.
- NDS: `app:drastic`. DraStic (closed source, as ROCKNIX packages it; in every build for now, the maintainer 2026-12-13) when injected,
  else RetroArch desmume. See [portmaster.md](portmaster.md). Desk and VM tests only; not run on a device.

## Cores for every system, 2026-12-13
- Every core in [`tools/cores.tsv`](../tools/cores.tsv) now goes into the CI and device images, not just PS1/N64/PSP:
  [`lr-cores.yml`](../.github/workflows/lr-cores.yml) builds them in four parallel groups
  ([`tools/image-cores.txt`](../tools/image-cores.txt)), each cached on its own pins, so a pin bump rebuilds one
  group. Public images gain Atari 2600/5200/7800/800, Amiga, Atari ST, C64, VIC-20, DOS, Dreamcast, NAOMI,
  Atomiswave, Saturn, Neo Geo CD, Lynx, NGP, Game & Watch, Pokemon Mini, Vectrex, PICO-8, EasyRPG, ONScripter
  and Java ME.
- **Fix:** PC Engine, PC Engine CD, Virtual Boy, WonderSwan and Super Nintendo were "no-core" on every image:
  `systems.tsv` named `beetle-*`/`bsnes-mercury-performance`, but Ubuntu's packages install
  `mednafen_pce_fast`, `mednafen_vb`, `mednafen_wswan` and `bsnes_mercury_performance` `.so` files (checked in
  the noble arm64 `.deb`s). Two new guards: `tests/test-image-cores.sh` (desk, every PR) and
  `tools/check-systems-cores.sh` (every built image: each system's core must be in the image).
- Core fallbacks in `systems.tsv`: `a|b` = the first installed core wins (`redux-run`, `redux-scan-roms`).
  SFC = `snes9x|bsnes_mercury_performance`, SMS/GG = `picodrive|gearsystem`.
- New cores: `gearsystem` (SMS/GG/SG-1000, GPL-3.0; public images had no SMS/GG core, since `picodrive` is
  non-commercial) and `snes9x` (non-commercial, private builds). Both pinned to ROCKNIX's H700 package commits;
  Knulli's H700 defaults use snes9x for SNES. New system row: `ATOMISWAVE` (flycast, `awbios.zip`).
- Card layout fixes from the owner's TF2 card and stock `CORES.txt`: `VARCADE` holds arcade sets (stock runs them
  with fbneo), so it is now `fbneo|mame2003_plus` and Vectrex moves to a new `VECTREX` folder. New rows `COLECO`
  (`gearcoleco`, GPL-3.0, BIOS `colecovision.rom`) and `HBMAME` (partial: sets FinalBurn Neo or MAME 2003+ know).
  More extensions: Atari ST `stx;dim;ipf;m3u` (hatariB's list), Dreamcast `m3u` (flycast's list).
- Port engines for the card's ports: `tyrquake` (Quake, GPL-2.0), `nxengine` (Cave Story, GPL-3.0), and, private
  only, `ecwolf` (id licence), `xrick` (bundles Rick Dangerous data) and `dinothawr` (non-commercial).
- `device-image` has a new `include_nc` input for the owner's **private** builds: it adds the non-commercial cores
  (snes9x, picodrive, fbneo, mame2003_plus, bluemsx, ecwolf, xrick, dinothawr: Mega Drive, Sega CD, 32X, arcade, MSX, Wolf3D, Rick Dangerous, Dinothawr), names the artifact
  `-PRIVATE-nc`, and lets the licence check accept them. Such an image is never a release.
- Desk only: every core cross-builds and the QEMU smoke test loads it; none of the new cores has run on the H700.
## Open bench bugs: pin bias, TF slots, panel orientation, 2026-12-13
- Panel orientation WARN (every boot since bench 4): new `kernel/patches/0014` makes `sun4i_rgb` set the connector's
  orientation from the panel right after `drm_connector_init()`, before `drm_dev_register()`, as `drm_panel_bridge`
  and `drm_bridge_connector` already do. `panel_mipi_get_modes()` then finds it set and creates nothing late
  ([hardware/panel.md](hardware/panel.md) S4). Compile-tested (W=1), checkpatch clean.
- Pin bias as the vendor DT sets it: UART0/UART1 pull-ups kept with their real reason (vendor pull 1; not a bench 6
  fix, see [hardware/uarts.md](hardware/uarts.md) U1, U3), PG10 32 kHz fan-out gets the pull-up the H616 manual and
  the vendor DT ask for, TF1 card detect PF6 gets `GPIO_PULL_UP`.
- TF2: card detect on PE22 with pull-up next to `broken-cd` (an empty slot is polled by pin, with no bus commands),
  and `regulator-boot-on` on `vcc-tf2` so PE4 is requested high with no power dip at probe
  ([hardware/tf-slots.md](hardware/tf-slots.md) T2, T4, T5).
- H616 UART described to Linux (`kernel/patches/0015`-`0017`): the CPR register reads 0, so 8250_dw treated every
  port as a 16-byte 16550A with no auto flow control. New `allwinner,sun50i-h616-uart` compatible with
  `cpr_value` = 256-byte FIFO + AFCE (H616 manual 9.2.1), so Bluetooth's 1.5 Mbaud H5 link gets hardware RTS/CTS
  ([hardware/uarts.md](hardware/uarts.md) U5). The BT `Out-of-order packet` lines are the chip resending
  startup events at 115200 after a ~400 ms stall (duplicates, no data lost); the bench 10 trace row decides between
  the host UART path (fixed by this) and the H5 CRC flag (project file reduxos-fixes/bt-h5-out-of-order.md).
- Kept, with sources: patch 0013 (TF2 `update clk timeout`, 0 on bench 8), patches 0010-0012 (H616 PLL notifier
  order and gating, 0 PLL warnings on every bench 9 boot), and the 32 kHz fan-out parent (#72), which makes the rate
  ours on every boot but is not the Bluetooth cold-boot cause. DTB built and schema-checked (`CHECK_DTBS=y`).
  Not run on a device.

## PortMaster runtimes, 2026-12-12
- Ports that need a runtime (Godot, Mono and others ship as `.squashfs` in PortMaster's `libs/`) call `mount`, which
  the unprivileged player can't do. `redux-launch` now puts `/usr/local/libexec/reduxos-pm-bin` first in `PATH`
  (`/etc/default/reduxos-portmaster`): its `mount`/`umount` mount such a file read-only with `squashfuse` (FUSE, no
  root) and pass every other call to the real tools. `PM_CAN_MOUNT=N` makes PortMaster link save folders instead of
  bind-mounting them. New packages `squashfuse`, `fuse3` (`fusermount3` is setuid root, Ubuntu's default).
  Desk-tested with stub tools (`tests/test-portmaster-mount.sh`) and a real `squashfuse` mount on the build host;
  not run on a device.

## Cores, 2026-12-12 (after bench 8)
- CI now builds `pcsx_rearmed` (PS1), `mupen64plus_next` (N64) and `ppsspp` (PSP) into the QEMU and device images
  ([`tools/image-cores.txt`](../tools/image-cores.txt), cached). Bench 8's device image had only Debian's
  `mednafen_psx` for PS1 (`.PBP` rejected, `.chd` silent exit) and no N64 core. RetroArch playlists already map PS,
  N64 and PSP to these cores (`systems.tsv`).
- PS1 BIOS is optional: `pcsx_rearmed` looks in `/roms/bios` for `scph5501.bin`, `scph5500.bin`, `scph5502.bin`,
  `scph1001.bin`, `scph7001.bin`, `scph101.bin` or `psxonpsp660.bin` and uses its built-in (HLE) BIOS when none is
  there. `systems.tsv` marks this `opt:`; `redux-bios-check` reports it as optional, not missing. No BIOS ships.
- PSP: the core's assets (`compat.ini`, fonts, UI atlas) ship in `/usr/share/reduxos/system/PPSSPP/`, and
  `redux-setup-roms` copies them to `/roms/bios/PPSSPP/`.
- Desk only: none of these cores has run on the H700 yet (bench 10).

## Docs, 2026-12-11 (bench 8b)
- Bench 8b results in the README, [`status.md`](status.md), the Pages site and [`bench.json`](bench.json): ROCKNIX on
  the same unit fails Bluetooth at boot 0 of 5 (warm and cold); a deep suspend and resume brings it back 2 of 2.

## Docs, 2026-12-11 (bench 8)
- Bench 8 results in the README, [`status.md`](status.md) and the Pages site: Bluetooth up on 14 of 14 warm reboots
  and 0 of 5 cold power-ups; the #64 retry rescues cold boots on its first try; keyboard reconnect fails while Wi-Fi
  drops (coexistence); app-side gaps (PS1 `.PBP`, no BIOS message, no N64 core).
- [`bench.json`](bench.json): machine-readable bench status, read by benchtested.dev and benchtestlab.dev so their
  project cards follow this repo without hand edits. Update it with each bench.

## Bench build, 2026-12-11
- Bluetooth 32 kHz clock taken from PLL_SYSTEM_32K (#72); Realtek enable timing as `hci_uart` module options, defaults
  unchanged, variants commented out (#73). Desk only; bench 9.

## Bench build, 2026-12-10 (after bench 7)
- Bluetooth re-bind at boot when `hci0` is missing (#64); ROCKNIX's H700 kernel fixes that apply (#65); UART0/UART1
  pull-ups (#66); `rtw88_8821cs` probed before `hci_uart` (#67); rtw88 deep LPS off (#68). Bench 8 ran these.

## Docs, 2026-12-10 (bench 7)
- Bench 7 results in the README, [`status.md`](status.md) and the Pages site (`docs/index.html`): Bluetooth comes up
  at boot on 4 of 8 boots (probe-time race), coexistence flood and reconnect issue repeat; `bench-bt` fix `[V]`.

## Docs, 2026-12-10
- Bench 5 (2026-12-09) and bench 6 (2026-12-10) results in the README progress tables and [`status.md`](status.md).
  Bench 6 `[V]`: all 5 rows pass, a 60-min game session with no freeze; five issues open (Bluetooth at boot, Wi-Fi/BT
  coexistence log flood, first keyboard connect, on-screen keyboard shell, a freeze on a loose serial RX wire).
- README progress: two bench 6 photos (`docs/img/device/bench6-bt-keyboard.jpg`, `bench6-uart-cable.jpg`).
  Metadata stripped; papers and a screen in the background cropped or blurred.
- README banner: the turning gear's frames no longer cover the last letter of "YOU ALREADY OWN THE HARDWARE"
  (`docs/assets/ReduxOS-banner-turn.svg`, clip only).

## A/B updates, phase 1, 2026-12-13
- Updates with rollback for the read-only A/B image ([ro-root.md](ro-root.md)), desk / QEMU only: u-boot's own
  RAUC bootmeth picks the slot from `BOOT_ORDER` / `BOOT_<slot>_LEFT` (3 tries) and boots the kernel from inside
  the erofs slot; redundant environment (`uboot.env` + `uboot-redund.env`); `rauc` + `rauc-service` in the image,
  `/etc/rauc/system.conf` only on A/B; `h700-boot-ok` marks the slot good; signed verity bundles
  (`image/ro-root/build-bundle.sh`, throwaway development key unless a release key is given). `uboot/build-uboot.sh
  --layout ab` for the device (config checked in CI, not booted). CI boots the A/B image through u-boot from an
  emulated SD card and runs `image/qemu/ab-update-test.sh`: update into B, broken update into A, automatic
  rollback to B after 3 tries, wrong-device and wrong-signer bundles refused, a corrupted environment copy.

## Bench build, 2026-12-10
- `bench-bt` counts only a real discovery event as seen (#59). Desk only; needs a new bench build.

## Read-only system, phase 0, 2026-12-09
- A/B read-only image for QEMU ([ro-root.md](ro-root.md)): the CI rootfs also becomes an erofs system slot in a
  four-partition layout (BOOT, system-a, system-b, data) from `image/devices/<device>/ab-layout.env`; `ro-init`
  mounts the data partition and overlays `/etc` and `/opt`; CI boots it twice in QEMU. `h700-firstboot`
  grows the data partition on that layout. A `disable *` preset keeps systemd's first-boot presets from
  enabling SSH and other units (seen on the first QEMU run, where `/etc` is writable at first boot). Kernel fragment builds erofs and overlayfs in. Desk / QEMU only.

## Bench build, 2026-12-09
- `bench-bt <MAC>` (bench builds only): pairs, bonds, trusts and connects one Bluetooth device in one bluetoothctl
  session and lists input devices. Bench 5: a keyboard paired by one-shot `bluetoothctl` calls was not bonded, so
  bluetoothd refused its HID channel (`Rejected connection from !bonded device`). Desk only (simulated bluetoothctl).
- Bench 5 `[V]`: sleep hook (suspend with Wi-Fi up, stays `wlan0`), apt source and journal ACL fixes from 335ba09.

## Docs, 2026-12-09
- README progress: two bench photos of the test RG34XX_SP V2.0, the tty1 console on the panel
  (`docs/img/device/rg34xxsp-console-tty1.jpg`) and the opened board (`rg34xxsp-v2-board.jpg`, re-cropped).
  Metadata stripped; screen reflections blurred.

## Licence, 2026-12-08
- Repository licence is now **GPL-2.0-only** (owner's decision, 2026-12-08: "Yes" to GPL-2.0-only), matching the SPDX
  headers of every ReduxOS source file, the Linux kernel and Redux CFW. `LICENSE` and README updated. Third-party
  components keep their own licences (PROVENANCE). ReduxDS is a separate project and keeps its own licence.

## Docs, 2026-12-08
- Bench 4 read-out ([`bench4-readout-2026-12-08.md`](bench4-readout-2026-12-08.md)); README progress and
  [`status.md`](status.md) updated with its results.
- README banner: the crowned-gear logo now turns on its vertical axis (`docs/assets/ReduxOS-banner-turn.svg`, #51;
  still for readers who ask for reduced motion).

## Unreleased: bench 4 follow-ups (desk)
- Suspend with Wi-Fi: a `system-sleep` hook unloads `rtw88_8821cs` before sleep and reloads it on resume (bench 4: the
  SDIO host lacks keep-power, so the driver aborted every suspend with -22). Later on 2026-12-08 `[V]`: suspend
  enters and leaves cleanly with the hook, but only `s2idle` is offered and the panel stays lit (Claudius letter
  `FROM-CLAUDIUS-TO-ALL-2026-12-08-b`).
- Image adds `acl` (`getfacl`; bench 4 L4 could not read the journal ACL).
- iwd keeps the kernel's Wi-Fi interface (`[DriverQuirks] DefaultInterface=rtw88_8821cs`), so it stays `wlan0` after the
  sleep hook reloads the driver (bench 4 follow-up: it came back as `wlan1`).
- The image no longer keeps the build-time `copy://` RetroArch apt source; `apt-get update` failed on it on the device.

## Unreleased: bench build option (desk)
- `BENCH=1` / device-image input `bench`: a test-unit image (`-bench` in its name) with UART autologin as `redux`, and
  `BOOT/reduxos/wifi.txt` (name, password) + `authorized_keys` imported on every boot; `bench-f2` collects the
  DISPLAY-FREEZE data in one command. Never a release image: `check-hardening.sh` fails these files without the bench
  marker. Maintainer's yes, 2026-12-08. Not run on hardware.
- Games card: a FAT volume-label mismatch (root dir vs boot sector) alone no longer marks TF2 dirty and read-only
  (bench 4: `fsck.vfat -n` exit 1 for labels 'TF2' vs 'System'). Desk only.

## Unreleased: right stick X fix (desk)
- Kernel patch `0006`: `adc-joystick` inverted an axis against the limits of the wrong `ABS_*` code (its index, not its
  code), so the right stick X (axis 2, `ABS_RX`, inverted range) read as minus the raw value (bench 3, B3-11: rest about
  -2120, outside 0-4096). Upstream bug since the inverted-axis support; the fix is compile-tested only, not yet run on a device.

## Unreleased: hwclock (desk)
- `util-linux-extra` added so `hwclock` can read and set the board RTC (bench 3 found it missing). Not yet run on a device.
- The admin account `redux` joins `adm` (full journal without sudo), and the shared ALSA dmix is opened `0660` for
  group `audio`, so the admin can play sound while `player` holds the device (bench 3: `-13 Permission denied`; maintainer
  2026-12-01: yes). `player` is not in `adm`. Not yet run on a device.

## Unreleased: R36 ONScripter (desk)
- ONScripter visual novels (`onsyuri`, ONScripter-Yuri libretro core, GPL-2.0-or-later; maintainer 2026-12-01 chose this
  repo). Everything it needs (SDL2 + image/mixer/ttf, FreeType, bzip2, Lua) is a pinned git submodule, so the core
  links only libc/libm/libstdc++. Loads under qemu-aarch64. Games are folders under `ONS/` (0.txt / nscript.dat).
  Not yet run on a device.

## Unreleased: R36 cores hatarib + yabasanshiro (desk)
- Atari ST (`hatarib`, Hatari with EmuTOS built in, so no TOS file is needed) and Sega Saturn (`yabasanshiro`, the
  libretro yabause `yabasanshiro` branch, `arm64_cortex_a53_gles3` build) are now source-built cores; both cross-build
  and load (`retro_get_system_info`) under qemu-aarch64. A Saturn BIOS is optional (HLE).
- Java ME (`freej2me`, GPL-3.0): the libretro core plus its Java half `freej2me-lr.jar`, built from source with ant;
  the jar ships in `/usr/share/reduxos/system/` and `redux-setup-roms` copies it into the games card's `bios` folder
  (RetroArch's system dir). The image now carries Ubuntu's `openjdk-17-jre-headless` (~190 MB; maintainer 2026-12-01). The
  jar starts on a headless JVM (`+READY`, desk).
- RPG Maker 2000/2003 (`easyrpg`, EasyRPG Player libretro, GPL-3.0) with liblcf (MIT) built static; Shift-JIS games
  need ICU, so it links Ubuntu's ICU, plus MIDI (built-in FmMidi), MP3 and Ogg. Loads under qemu-aarch64.
  Not yet run on a device.

## Unreleased (this repo's pipeline)
- **R39** TF2 games card: mounted by slot, stock layout mapped onto `/roms`, read-only when absent or dirty,
  repair on the player's request, no stale mounts after hot-remove ([`games-card.md`](games-card.md)). QEMU only.
- **R41** boot clock floor (`/usr/lib/clock-epoch`) so `mount` no longer claims fstab was modified. QEMU only.

## Unreleased: S1-CI follow-up (desk)
- u-boot picks the panel tree for v1 units: PE6 low now boots `sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb`, so
  `panel-mipi` binds to the owner's panel file (PANEL-A); PE6 high (v2) stays on the panel-less tree. The CI image job
  now fails if the kernel's `SHA256SUMS` is missing. From KR's review of #30. Not yet run on a device.

## Unreleased: REDUXDS-PKG hook (desk/QEMU)
- Install-time optional apps by display hardware ([`optional-apps.md`](optional-apps.md)): a local package marked
  `dual-screen` is installed when the device has 2+ built-in screens, otherwise listed as available. The public image
  ships no optional package. Not yet run on a device.

## Unreleased: S1-PERMS (desk/QEMU)
- The frontend user (`player`) may write the panel brightness (`/sys/class/backlight/*/brightness`, group video,
  nothing else) and owns its state directory `/var/lib/redux` (0750). The codec mixer baseline is set once, so the
  player's own volume survives reboots. For the S4 frontend (Redux #319). Not yet run on a device.

## Unreleased: PANEL-A (desk/QEMU)
- **Panel (PANEL-PATH Option A):** generic MIPI DPI+SPI panel driver by reference; the owner makes the panel file from
  their own stock image (`tools/reduxos-panel-setup`) and `reduxos-panel-install.service` installs it from BOOT
  ([`panel.md`](panel.md)). No panel table in the repository or the image. Not yet run on a device.

## R33.1 — 2026-11-30 (bench 2, debug card) — first light
- **Image:** `reduxos-r33.1-c2232fe-lpddr4.img`, built from H700 `c2232fe` (PR #80, merged `47b768b`).
  sha256 `.img` `08bd541fcd9f81a244fa70ac7c338270d0f21a87d6ac2659fb48cb3830f00e4d`;
  `.img.zst` `20ca49d600cac714afdbeab14078091a00ee0402f30c9a094ea432a0a24ac347`.
- **Fixed:**
  - Black panel: the DE33 `mixer0` now has `iommus = <&iommu 0>`, so the display engine is mapped through the IOMMU
    (R37) `[V]`.
  - First boot: `h700-firstboot` runs on a stamp file (`/var/lib/reduxos/firstboot-done`) instead of
    `ConditionFirstBoot` (R38; this repo #15, H700 #80) `[V]`.
  - Boot menu gains an `l1 iommu-off (test only)` entry as a fallback; not needed on bench 2.
- **Verified on hardware (the maintainer's RG34XX_SP V2.0, 2 GiB LPDDR4, original panel, 2026-11-30):** picture on the panel
  (RetroArch RGUI, upright, landscape); no IOMMU page faults from 8.8 s on; boot to `graphical.target` and a serial
  login (Ubuntu 24.04.5 LTS); first boot generated SSH host keys, grew root to the card and wrote its stamp; the TF2
  slot (`mmc@4022000`) detects a 116 GiB SDXC card.
- **Known issues:**
  - R39 — the TF2 games card is not mounted at `/roms`.
  - R40 — **release blocker:** the debug boot line (`earlycon`, `loglevel=8`, no `quiet`) is the image default.
  - R41 — something edits `/etc/fstab` after boot without a systemd reload.
  - R42 — minor kernel notes (DRM plane blend mode, Bluetooth out-of-order packets).
  - Not yet verified: the RetroArch renderer (Panfrost or fallback), the firewall, Wi-Fi, audio, battery,
    and IOMMU faults before 8.8 s (the UART capture missed 0–8.8 s).

## R33 — 2026-11-20 (bench 1 on 2026-11-30)
- **Image:** `reduxos-r33-lpddr4.img` (slim frontend), decompressed sha256 `73d6ca00…`.
- **Bench 1:** boots to `graphical.target` with DRAM 2 GiB and PE6 = 0 (original panel) `[V]`; the panel stayed black
  (display-engine IOMMU page faults every frame from 11 s) and `h700-firstboot` never ran. Superseded by R33.1.
