# Credits: work reused from other projects

ReduxOS reuses existing work where it is better, with credit (better-wheel rule, [`CONTRIBUTING.md`](CONTRIBUTING.md)).
Licences and pins of shipped components are in [`PROVENANCE.md`](PROVENANCE.md). This file lists the fixes and
patterns taken from other projects, who wrote them, and where they live here. Kernel patches keep their
original `From:` author line as well.

## Image

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| PortMaster (ports manager, its launcher, `control.txt`/`funcs.txt` contract, gptokeyb and helpers) and the `mod_<CFW>.txt` pattern our `mod_Ubuntu.txt` follows | [PortsMaster/PortMaster-GUI](https://github.com/PortsMaster/PortMaster-GUI) release `2026.11.17-0700` (pin in [`PROVENANCE.md`](PROVENANCE.md)) | PortMaster contributors | MIT (bundled helpers under their own licences, in its `licenses/` folder) | `/opt/tools/PortMaster` (fetched at build), `image/portmaster/` |
| DraStic, the Nintendo DS emulator itself | DraStic, as distributed in ROCKNIX's `drastic.tar.gz` | Exophase | Proprietary freeware; redistribution permitted by the author (the archive's `LICENSE.txt`/`LICENSE.pdf`). In the private beta only for now (the maintainer, 2026-12-13) | `/opt/drastic` (fetched at build) |
| `interception-tools` (`udevmon`, `mux`, `uinput`) for the merged pad | [interception-tools](https://gitlab.com/interception/linux/tools), Ubuntu `interception-tools` package | Francisco Lopes and contributors | GPL-3.0 | Ubuntu package, config in `image/rootfs/etc/interception/` |
| `seatd` (seat for the OSK compositor) | [seatd](https://git.sr.ht/~kennylevinsen/seatd), Ubuntu `seatd` package; `-g video` as in Debian's own unit | Kenny Levinsen and contributors | MIT | Ubuntu package, drop-in in `image/rootfs/etc/systemd/system/seatd.service.d/` |
| gl4es card selection (`LIBGL_DRMCARD`), read only, no code taken | [ptitSeb/gl4es](https://github.com/ptitSeb/gl4es) `src/gl/init.c` at `c32ca4a` | ptitSeb and contributors | MIT | `/etc/default/reduxos-portmaster` |
| DraStic packaging: the archive, its pin, the run layout (per-user copy, BIOS links, saves) and the H700 `drastic.cfg` (controls) | [ROCKNIX](https://github.com/ROCKNIX/distribution) `projects/ROCKNIX/packages/emulators/standalone/drastic-sa/` (`package.mk`, `scripts/start_drastic.sh`, `config/H700/drastic.cfg`), branch `next`, read 2026-12-13 | ROCKNIX / JELOS contributors | GPL-2.0-or-later (config copied; script rewritten) | `image/drastic/drastic.cfg`, `image/rootfs/usr/share/reduxos/runners/drastic`, `tools/fetch-drastic.sh` |
| OpenBOR engine | [DCurrent/openbor](https://github.com/DCurrent/openbor) commit `b8303cce992a0db93c3a465df3c943942fe322f8` | OpenBOR Team | BSD-3-Clause (built from source) | `tools/build-openbor.sh` → `reduxos-openbor` (`/usr/bin/OpenBOR`) |
| OpenBOR packaging: the pinned commit, the `-Werror` removal and the run layout (one pak linked into `Paks/`, run in the config folder) | [ROCKNIX](https://github.com/ROCKNIX/distribution) `projects/ROCKNIX/packages/emulators/standalone/openbor/` (`package.mk`, `scripts/start_OpenBOR.sh`), branch `next`, read 2026-12-13 | ROCKNIX / JELOS / 351ELEC contributors | GPL-2.0-or-later (method only; script rewritten, no config copied) | `tools/build-openbor.sh`, `image/rootfs/usr/share/reduxos/runners/openbor` |
| One merged pad (buttons + sticks) with `interception-tools` | ReduxOS's own H700 research image, task R34 ([Allwinner-H700-Custom-Kernel-Research](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research) `config/rootfs/etc/interception/`, `8c31b53`) | ReduxOS (DR) | GPL-2.0-only | `image/rootfs/etc/interception/`, `tests/r34-*` |
| Start the combo chip's Bluetooth only after its Wi-Fi is up (boot order only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/init/S75bluetooth.sh` (`shared_wifi`) at `f2665cd` | MustardOS contributors | order only | `image/rootfs/usr/local/sbin/reduxos-bt-start`, `reduxos-bt-start.service` |
| Device settings in one key=value store, applied at boot; governor, turbo, GPU top clock, sleep mode and timezone keys | [ROCKNIX](https://github.com/ROCKNIX/distribution) at `0cecc51`: `projects/ROCKNIX/packages/rocknix/profile.d/001-functions` (get/set_setting), `autostart/008-perfmode`, `autostart/009-sleepmode`, `sources/scripts/suspendmode`, `sources/scripts/timeinfo`; `packages/hardware/quirks/platforms/H700/010-governors`, `030-suspend_mode`, `bin/gpu_overclock` (GPU 600/648 MHz), `002-turbo-mode_config` and `sysutils/system-utils/sources/scripts/turbomode` (boost) | JELOS and ROCKNIX contributors | GPL-2.0 (pattern reimplemented, no code copied) | `image/rootfs/usr/local/sbin/reduxos-settings`, `reduxos-settings.service` |
| Menu + Vol = brightness hotkey; brightness steps with a floor, saved then applied | [ROCKNIX](https://github.com/ROCKNIX/distribution) at `0cecc51`: `projects/ROCKNIX/packages/hardware/quirks/platforms/H700/050-modifiers` (BTN_MODE as function key), `packages/sysutils/system-utils/sources/scripts/input_sense` (function key + volume = brightness), `packages/rocknix/sources/scripts/brightness` | JELOS and ROCKNIX contributors | GPL-2.0 (pattern reimplemented, no code copied) | `image/rootfs/usr/local/bin/redux-brightness`, `image/rootfs/etc/triggerhappy/triggers.d/reduxos-brightness.conf` |
| Menu-first session: the frontend writes a launch request and exits, a shell loop runs it and restarts the frontend, with a crash-loop guard (pattern only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/mux/frontend.sh` (main, read 2026-12-13) and [ROCKNIX](https://github.com/ROCKNIX/distribution) `emustation.service` (`Restart=always`; next, read 2026-12-13) | MustardOS contributors; ROCKNIX contributors | pattern only | `image/rootfs/etc/reduxos-skel-player/.bash_profile`, `docs/launch-contract.md` §3 |
| SDL2 KMSDRM backend for the menu on the console (no desktop) | [libsdl-org/SDL](https://github.com/libsdl-org/SDL) 2.30 `src/video/kmsdrm/` via Ubuntu `libsdl2-2.0-0` | SDL contributors | zlib | `tools/build-redux-menu.sh` |

## Bootloader

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| Charge-only power-on: if the AXP717 woke only for VBUS (charger plugged in while off), SPL powers it straight back off so it charges off; a power-key start still boots | [ROCKNIX](https://github.com/ROCKNIX/distribution) commit [`abdf50bc`](https://github.com/ROCKNIX/distribution/commit/abdf50bc24a6ad4f8e6ce819f00f279116420c0a), `projects/ROCKNIX/devices/H700/packages/u-boot-DDR4/patches/0002-sunxi-axp717-charge-only-boot.patch` | Kailash | GPL-2.0+ (u-boot); patch copied with its `From:` line, Kconfig context rebased onto `v2026.10` | `uboot/patches/0003-sunxi-add-AXP717-charge-only-boot-support.patch`, `CONFIG_AXP_DISABLE_BOOT_ON_POWERON=y` in `uboot/config/rg34xxsp.config` |

## Emulator cores (2026-12-13)
Each core's own authors and licence are in [`PROVENANCE.md`](PROVENANCE.md) and ship in `/usr/share/doc/reduxos-cores/<core>/`.
These rows credit the build recipes and choices taken from other distributions.

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| `gearsystem` pin and build (`make -C platforms/libretro`) | [ROCKNIX](https://github.com/ROCKNIX/distribution) `packages/emulators/libretro/gearsystem-lr/package.mk` | ROCKNIX contributors | GPL-2.0 (recipe; pin and flags only) | `tools/cores.tsv` |
| `snes9x` pin and build (`make -C libretro`) | ROCKNIX `packages/emulators/libretro/snes9x-lr/package.mk` | ROCKNIX contributors | GPL-2.0 (recipe; pin and flags only) | `tools/cores.tsv` |
| Default cores on H700: snes9x for SNES, picodrive/Genesis Plus GX family for Sega 8-bit, flycast for Atomiswave | [Knulli](https://github.com/knulli-cfw/distribution) `package/batocera/core/batocera-configgen/configs/configgen-defaults.yml` and `configgen-defaults-h700.yml` | Knulli and Batocera contributors | choice only, no code | `image/rootfs/usr/share/reduxos/systems.tsv` |
| `gearcoleco`, `tyrquake`, `ecwolf` pins and build dirs | ROCKNIX `packages/emulators/libretro/{gearcoleco,tyrquake,ecwolf}-lr/package.mk` | ROCKNIX contributors | GPL-2.0 (recipe; pin and flags only) | `tools/cores.tsv` |
| `nxengine`, `xrick`, `dinothawr` pins and makefiles | Knulli `package/batocera/emulators/retroarch/libretro/libretro-{nxengine,xrick,dinothawr}/*.mk` | Knulli and Batocera contributors | GPL-2.0 (recipe; pin and flags only) | `tools/cores.tsv` |
