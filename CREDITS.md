# Credits: work reused from other projects

ReduxOS reuses existing work where it is better, with credit (better-wheel rule, [`CONTRIBUTING.md`](CONTRIBUTING.md)).
Licences and pins of shipped components are in [`PROVENANCE.md`](PROVENANCE.md). This file lists the fixes and
patterns taken from other projects, who wrote them, and where they live here. Kernel patches keep their
original `From:` author line as well.

## Image

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| Start the combo chip's Bluetooth only after its Wi-Fi is up (boot order only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/init/S75bluetooth.sh` (`shared_wifi`) at `f2665cd` | MustardOS contributors | order only | `image/rootfs/usr/local/sbin/reduxos-bt-start`, `reduxos-bt-start.service` |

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
