# Provenance & clean-room statement

ReduxOS — Allwinner H700 is assembled entirely from:
1. **Ubuntu 24.04 LTS (Noble) packages** pulled from the official Ubuntu archive at build time, and
2. **Upstream open-source** built from source by the scripts in this repo (`tools/`, `image/`),

plus original configuration and scripts authored here.

**Not present in this repository or its output image:**
- Vendor (Anbernic) stock firmware, rootfs, `appfs`, kernel, device trees, or any vendor binary/blob.
- Any commercial or console BIOS, ROM, or copyrighted game asset.
- The stock "deeplayer" device-lock or any code derived from it.

Original in-house emulator work (e.g. the NDS project "ReduxDS") lives in its own separate repository and is not
bundled here. Third-party work used under the better-wheel rule ([`CONTRIBUTING.md`](CONTRIBUTING.md)) is credited in
the table below.

Each third-party component keeps its own upstream licence; this file tracks them for the aggregate image.
If you believe anything here is mis-attributed, open an issue.

`tools/check-licences.sh` enforces this file against every built image: each source-built or injected
component must have a row below (first column = its name), with the pin it was built at.

## Board facts and the clean-room line

Decision (maintainer, via the Manager, 2026-11-21) for the kernel and bootloader inputs:
- **A — upstream and original work:** build scripts, checker tools, config fragments, pinned upstream
  sources, upstream patches carried by reference. Public.
- **B — hardware facts, written as our own code/DT:** which pins and rails the board uses, regulator and
  battery values, thermal trips, the amplifier delay, the PE6 panel-ID strap and the LPDDR3 electrical
  parameters. These were read from the vendor firmware's device tree and boot loader; no vendor file or
  code is copied. Public, with the origin stated in each file.
- **C — data copied from the vendor firmware:** the panel init register tables and the vendor's CPU OPP
  table + speed-bin decoder. **Not in this repository or the image.** The panel is initialised from a file
  the owner generates from their own vendor card (`tools/reduxos-panel-setup`; the maintainer's PANEL-PATH decision,
  Option A, 2026-12-01; [`docs/panel.md`](docs/panel.md)); `tools/check-licences.sh` fails any image that
  contains a `*.panel` file. The CPU uses upstream/ROCKNIX OPPs.
  The display layer (D1) is here without a panel driver: the panel nodes in `kernel/dts/` are category B
  (pins, rails), and nothing binds them until that proposal lands, so the panel is never driven.

## Components

| Component | Upstream source (pin) | Licence | How it enters the image |
|---|---|---|---|
| Ubuntu base userspace | Ubuntu 24.04 archive (`noble`, `-updates`, `-security`; main + universe) | (per package; `/usr/share/doc/<pkg>/copyright`) | `image/packages.txt` via mmdebstrap/apt |
| Mesa (Panfrost) | mesa3d.org via Ubuntu `libgl1-mesa-dri` / `libgles2` | MIT | Ubuntu package |
| Ubuntu QEMU kernel | Ubuntu `linux-image-<ver>-generic` (QEMU/CI images only; cannot boot an H700) | GPL-2.0 | `KERNEL=ubuntu` / `--ci` |
| Linux kernel (H700) | [torvalds/linux](https://github.com/torvalds/linux) `97d73c8251226cf27cc6656b4c542869bb8c69fa` (after v7.4-rc2; untagged) + `kernel/patches/` (fixes from ROCKNIX credited in [`kernel/CREDITS.md`](kernel/CREDITS.md)) + `kernel/upstream/base-layer.txt` and `kernel/upstream/display-layer.txt` (patchwork series by reference, `git patch-id` checked) + `kernel/patches-display/` (generic MIPI DPI+SPI panel driver, series 937983 by Hironori KIKUCHI, by reference + our port to `devm_drm_panel_alloc()` as ROCKNIX carries it, and the RG34XX-SP panel compatibles; no panel table, see C) + `kernel/dts/` + `kernel/config/` | GPL-2.0 (DTs GPL-2.0-only OR BSD-2-Clause) | `kernel/build-kernel.sh` → `linux-image-<ver>-rg34xxsp` .deb, injected `KERNEL_DEB=` |
| U-Boot (H700 SPL + u-boot) | [u-boot/u-boot](https://github.com/u-boot/u-boot) tag `v2026.10` = `5508406582f6f7120dce0c4b3059819a41788db2` + `uboot/patches/` + `uboot/config/`; one binary per DRAM type (LPDDR4 / LPDDR3) | GPL-2.0+ (notices of every compiled file shipped as `/usr/share/doc/reduxos-bootloader/NOTICES.txt`) | `uboot/build-uboot.sh` → injected `UBOOT_BIN=` |
| TF-A BL31 (in the u-boot binary) | [ARM-software/arm-trusted-firmware](https://github.com/ARM-software/arm-trusted-firmware) tag `v2.14.0` = `1d5aa939bc8d3d892e2ed9945fa50e36a1a924cc`, `PLAT=sun50i_h616` | BSD-3-Clause (notices in the same NOTICES file) | `uboot/build-uboot.sh` |
| ReduxOS scripts + config | this repository (`image/rootfs/`, `image/portmaster/`, `tools/*.c`) | GPL-2.0-only (per-file SPDX) | `image/build-image.sh` |
| RetroArch | [libretro/RetroArch](https://github.com/libretro/RetroArch) tag `v1.22.2` = `69a4f0ea1e8aaf442ae4858f2e7f2b31a1776576` | GPL-3.0-or-later | `tools/build-retroarch.sh` → injected `RETROARCH_DEB=` (`reduxos-retroarch`) |
| `redux_exec` | ReduxOS launcher core, `tools/redux-exec-core.c`; header `libretro.h` from [libretro/libretro-common](https://github.com/libretro/libretro-common) `52781c4a8b5aae19d858f4a2326c8f8308c70f54` (untagged; MIT) | GPL-2.0-only | `tools/build-redux-exec-core.sh` → `CORES_DIR=` |
| `redux-osk-pointer` | ReduxOS, `tools/redux-osk-pointer.c` | GPL-2.0-only | `tools/build-osk-pointer.sh` → `OSK_POINTER=` |
| Redux menu (`redux-menu`) | [wilcox101-maker/Anbernic_RG34XXSP_Redux](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux) `frontend/` at `d6fbfae1ca05ea0415a34763eb673e91d0800778` (untagged; `REDUX_PLATFORM=mainline`); links Ubuntu `libsdl2-2.0-0` (zlib) | GPL-2.0-only | `tools/build-redux-menu.sh` → injected `REDUX_MENU_DEB=` (`reduxos-menu`) |
| PortMaster | [PortsMaster/PortMaster-GUI](https://github.com/PortsMaster/PortMaster-GUI) release `2026.11.17-0700` (tag commit `872aadd8ecf1bc08c07968f5a173527a3ec18036`), `PortMaster.zip` SHA-256 `d96a921ed3110f3c1b56b1f5b88d34539241723bd2fb003f29edbce5402a4fef` | MIT (bundles third-party helpers under their own licences) | `tools/fetch-portmaster.sh` → `PORTMASTER_ZIP=` |
| DraStic | DraStic by Exophase, closed source, as ROCKNIX packages it: `ROCKNIX/packages` `drastic.tar.gz` SHA-256 `b7bbeb7493bcc355619880c0929cf2709e264f0785ab709a9c305e73b1199b30` (ROCKNIX `drastic-sa/package.mk` pins the same); controls/config `image/drastic/drastic.cfg` = ROCKNIX `drastic-sa/config/H700/drastic.cfg` (branch `next`, read 2026-12-13) | Proprietary freeware; the archive's `LICENSE.txt` records the author's permission to redistribute. In every build for now (maintainer, 2026-12-13); `tools/check-licences.sh` warns, and refuses with `ALLOW_PROPRIETARY=0` | `tools/fetch-drastic.sh` → `DRASTIC_TGZ=` → `/opt/drastic` |
| OpenBOR | [DCurrent/openbor](https://github.com/DCurrent/openbor) commit `b8303cce992a0db93c3a465df3c943942fe322f8` (the commit ROCKNIX `openbor/package.mk` pins); upstream `BUILD_LINUX_LE_arm` target, `-Werror` removed as ROCKNIX does | BSD-3-Clause | `tools/build-openbor.sh` → injected `OPENBOR_DEB=` (`reduxos-openbor`) |
| RetroArch GLSL shader presets | [libretro/glsl-shaders](https://github.com/libretro/glsl-shaders) commit `cba01a48b0974a1232bea68d999a7c21bc4c233e` (the commit ROCKNIX `glsl-shaders/package.mk` pins); only presets whose every shader file states a licence (`tools/ra-assets-select.py`) | per file, as stated in each shader (GPL, MIT, public domain ...) | `tools/build-ra-assets.sh` → injected `RA_ASSETS_DEB=` (`reduxos-ra-assets`) |
| RetroArch overlays (borders, effects) | [libretro/common-overlays](https://github.com/libretro/common-overlays) commit `ea3f2bf187ae814fdd90431cf796dfe1438cf98c` (the commit ROCKNIX `retroarch-overlays/package.mk` pins) | CC-BY-4.0 | same package |
| libretro cores (packaged) | Ubuntu `libretro-*` packages listed in `image/packages.txt` | (per package) | Ubuntu package |

## Development tools (never in an image)

| Tool | Upstream source (pin) | Licence | How it is used |
|---|---|---|---|
| QEMU, with the virtual RG34XX-SP machine | [qemu-project/qemu](https://gitlab.com/qemu-project/qemu) tag `v11.1.4` = `d82d183997549b1c62836a19621dad1cb48fbaf5` + `emulator/qemu/patches/` (H616 SD host classes, SDIO card interrupt, build entries) + the new machine files under `emulator/qemu/hw/arm/` (ours, written from the open Linux drivers, u-boot and TF-A sources and public datasheets and specifications; no vendor code or data) | GPL-2.0-or-later (QEMU and our files; QEMU's bundled parts keep theirs) | `emulator/build-qemu.sh` builds it from source on the build host or in CI; `emulator/h700-test.sh` boots a device image on it. No binary is committed and none enters an image ([`emulator/README.md`](emulator/README.md)) |
| Mesa, read for the virtual GPU (reference only) | [mesa3d.org](https://archive.mesa3d.org/) release tarball `mesa-25.2.8.tar.xz`, SHA-256 `097842f3e49d996868b38688db87b006f7d4541e93ce86d2f341d8b3e7be7c93` (the release the image's Ubuntu packages carry): `src/panfrost/genxml/v7.xml`, `lib/pan_desc.c`, `lib/pan_clear.c`, `lib/pan_props.c`, `lib/kmod/panfrost_kmod.c`, `shared/pan_tiling.c`, `drm-shim/panfrost_noop.c`, gallium `pan_jm.c`, `pan_cmdstream.c`, `pan_resource.c`; for the renderer also `lib/pan_format.c` and `src/panfrost/compiler/bifrost/disassemble.c`, `compiler/bifrost.h`, `compiler/bifrost/ISA.xml`, `bifrost_compile.c`, `bi_pack.c`, `bi_layout.c`, `bi_opt_message_preload.c`; for the 3D part also `lib/pan_shader.h`, `lib/pan_format.h`, `lib/pan_texture.c`, `lib/pan_blend.c`, `genxml/gen_pack.py`, `compiler/bi_packer.c.py`, `lib/pan_earlyzs.c`, gallium `pan_fb_preload.c`, `src/compiler/nir/nir_lower_viewport_transform.c` and `src/mesa/state_tracker/st_atom_rasterizer.c` | MIT | Read for the job descriptor layouts that `emulator/qemu/hw/arm/rg34xxsp-gpu.c` and `emulator/guest/gputest.py` use, and for the draw-call records and the Bifrost shader format that the renderer (`rg34xxsp-gpu-decode.c`, `rg34xxsp-gpu-bifrost.c`, `rg34xxsp-gpu-raster.c`) executes. No Mesa text is copied: offsets, enum numbers and instruction encodings are restated as constants with the file named beside them. Three tables of `rg34xxsp-gpu-bifrost.c` restate Mesa data, because the data is the format, each cited in a comment: the register-control table (`bifrost_reg_ctrl_lut`, `compiler/bifrost.h`), the constant-position table of the clause format (`const_pos`, from `dump_clause()` in `disassemble.c`) and the constant-modifier mapping (`decode_M()` with `M1_table`, `disassemble.c`); the clause unpacking follows `dump_clause()` step by step. Nothing of Mesa is built or shipped by the emulator; `emulator/guest/gltest.py` calls the image's own Mesa libraries |
| ISO/IEC 13818-2 (ITU-T H.262), the MPEG-2 video standard | the published standard: decoding process of clauses 6.2, 7.2 to 7.6 and Annex A; Tables B-1 to B-4, B-9, B-10, B-12 to B-15, the scans of Figures 7-2 and 7-3, the quantiser scale of Table 7-6 | a standard (facts: code-word lists and a process, no code) | `emulator/qemu/hw/arm/rg34xxsp-ve-mpeg2.c` is written from it, each table under its number. The tables were then compared entry by entry with FFmpeg n6.1.1 `libavcodec/mpeg12data.c` and `mpegvideodata.c` (read only, nothing copied) |
| ITU-T H.264 (ISO/IEC 14496-10), the H.264 video standard | the published Recommendation: syntax of 7.3, neighbours of 6.4, the decoding process of 8.3 to 8.5 and 8.7, CAVLC of 9.2 (Tables 9-4, 9-5, 9-7 to 9-10) and CABAC of 9.3 (Tables 9-12 to 9-23 and 9-43 to 9-45), Tables 8-16 and 8-17, the scans and default scaling lists | a standard (facts: code-word lists, constants and a process, no code) | `emulator/qemu/hw/arm/rg34xxsp-ve-h264.c` and `rg34xxsp-ve-h264-recon.c` are written from it, the clause beside each function. Their tables were then compared mechanically with FFmpeg n6.1.1 `libavcodec/h264data.c`, `h264_cavlc.c`, `h264_cabac.c`, `cabac.c`, `h264_loopfilter.c`, `h264_ps.c`, `mathtables.c` (read only, nothing copied; the comparison script stayed with the block's author and is not in the repository) |
| Linux kernel, one table file used as the source of a generated file | [torvalds/linux](https://github.com/torvalds/linux) at `97d73c8251226cf27cc6656b4c542869bb8c69fa` (the kernel pin): `drivers/media/platform/rockchip/rkvdec/rkvdec-cabac.c`, array `rkvdec_h264_cabac_table` | GPL-2.0 ("Copyright (C) 2019, 2023 Collabora, Ltd.", kept in the generated file) | `emulator/qemu/hw/arm/rg34xxsp-ve-h264-cabac.c` (GPL-2.0-only) is generated from it by `emulator/tools/gen-cabac-table.py`: the (m, n) pairs of H.264 Tables 9-12 to 9-23 for ctxIdx 0 to 459, transcribed mechanically, not typed. To regenerate: `python3 emulator/tools/gen-cabac-table.py <linux>/drivers/media/platform/rockchip/rkvdec/rkvdec-cabac.c > emulator/qemu/hw/arm/rg34xxsp-ve-h264-cabac.c` (run at the pin, the output is byte-identical to the committed file). The numbers are the standard's; the file is the only GPL-2.0-only one among the machine files, which are otherwise GPL-2.0-or-later |
| The N64 test program of the emulator test | made at each run by `emulator/tools/n64scene.py` (written for ReduxOS: its own boot code and RDP command lists, no vendor code, no commercial ROM or BIOS; register and command formats from the public n64brew wiki pages named in its header) | GPL-2.0-or-later | `emulator/h700-test.sh` puts it into the image copy; the image's own RetroArch and `mupen64plus_next` core run it with `gpu=on` and without; never in an image, never committed as a binary |
| FFmpeg, as a host tool of the emulator test | the build host's or runner's own `ffmpeg` (Ubuntu 24.04: 6.1.1, with libx264) | LGPL-2.1-or-later / GPL-2.0-or-later (per build; GPL with libx264) | `emulator/h700-test.sh` runs it to make the video engine's MPEG-2 test stream from ffmpeg's `testsrc2` pattern and, through `emulator/tools/h264-gen-streams.sh`, the H.264 test streams (libx264, from ffmpeg's `testsrc2`, `testsrc`, `mandelbrot` and noise sources), and to decode each stream as the reference, at each run. No stream or picture is committed; no FFmpeg or x264 code is in the repository, in the emulator or in an image |

## Source-built libretro cores

Pinned in [`tools/cores.tsv`](tools/cores.tsv) to full upstream commit SHAs (none of these upstreams tags the
pinned commit). Built by `tools/build-libretro-cores.sh` and injected with `CORES_DIR=`; each core's upstream
licence files ship in `/usr/share/doc/reduxos-cores/<core>/`. Cores marked **private only** carry a
non-commercial licence: they are skipped unless `--include-nc` is given, and an image that contains one may
not be published as a ReduxOS release (`check-licences.sh` fails unless `ALLOW_NC=1`).

| Core | Upstream | Commit | Licence | Distribution | Systems |
|---|---|---|---|---|---|
| `stella2014` | [libretro/stella2014-libretro](https://github.com/libretro/stella2014-libretro) | `7d1361e407e63f29e52892655069e5fb4096e691` | GPL-2.0 | public | A2600 |
| `a5200` | [libretro/a5200](https://github.com/libretro/a5200) | `40c6f2f1ad4a3145b328d5baaf010fae6c7e752b` | GPL-2.0 | public | A5200 |
| `prosystem` | [libretro/prosystem-libretro](https://github.com/libretro/prosystem-libretro) | `8a88014287c7a01cd568067e5a557d0a2b2a051f` | GPL-2.0 | public | A7800 |
| `atari800` | [libretro/libretro-atari800](https://github.com/libretro/libretro-atari800) | `4e7fbc73765c1a9670c7506616046ad1d4ccda51` | GPL-2.0 | public | A800 |
| `puae` | [libretro/libretro-uae](https://github.com/libretro/libretro-uae) | `d366f77c60e5a5f059f129cc3773d3048306083b` | GPL-2.0 | public | AMIGA |
| `vice_x64` | [libretro/vice-libretro](https://github.com/libretro/vice-libretro) | `76cde0b2cc4e52106618f2cc5d9d1112d9205c89` | GPL-2.0 | public | C64 |
| `vice_xvic` | [libretro/vice-libretro](https://github.com/libretro/vice-libretro) | `76cde0b2cc4e52106618f2cc5d9d1112d9205c89` | GPL-2.0 | public | VIC20 |
| `picodrive` | [libretro/picodrive](https://github.com/libretro/picodrive) | `1890c2932234c9d30f4cd3851d02228baae8f09e` | nc (MAME-style) | **private only** (`--include-nc`) | MD;MDCD;SMS;GG;SEGA32X |
| `gw` | [libretro/gw-libretro](https://github.com/libretro/gw-libretro) | `91d599b951e7bfe7e040347f58667cba20074adc` | Zlib | public | GW |
| `handy` | [libretro/libretro-handy](https://github.com/libretro/libretro-handy) | `bc55d462f0b2d6b073ea93dc552ebd73cec60fd1` | Zlib | public | LYNX |
| `race` | [libretro/RACE](https://github.com/libretro/RACE) | `c660d9ab5aafb47aefff90182ca90d319ad9b077` | GPL-2.0 | public | NGP |
| `pokemini` | [libretro/PokeMini](https://github.com/libretro/PokeMini) | `132111b76343559860532a1ccc094f93f1ed5650` | GPL-3.0 | public | POKE |
| `vecx` | [libretro/libretro-vecx](https://github.com/libretro/libretro-vecx) | `dccff5402a16d1ea7c112095a8e42632bf149506` | GPL-3.0 | public | VECTREX |
| `bluemsx` | [libretro/blueMSX-libretro](https://github.com/libretro/blueMSX-libretro) | `e3086eb5d36d77fa11704cf53dc176686e70127d` | nc (blueMSX) | **private only** (`--include-nc`) | MSX |
| `neocd` | [libretro/neocd_libretro](https://github.com/libretro/neocd_libretro) | `b1e04c738cb48a1dae0574b8877f6a116d270ca1` | LGPL-3.0 | public | NEOCD |
| `fake08` | [jtothebell/fake-08](https://github.com/jtothebell/fake-08) | `814991a2571ad3970e386cef48f3b148aa1c27b9` | MIT | public | PICO |
| `dosbox_pure` | [libretro/dosbox-pure](https://github.com/libretro/dosbox-pure) | `e39497e7c2a32c67c26e6598dd14f6d58c384bfd` | GPL-2.0 | public | DOS |
| `mupen64plus_next` | [libretro/mupen64plus-libretro-nx](https://github.com/libretro/mupen64plus-libretro-nx) | `15bada85906593376e8fd697f1b0b3af3a20f512` | GPL-2.0 | public | N64 |
| `mame2003_plus` | [libretro/mame2003-plus-libretro](https://github.com/libretro/mame2003-plus-libretro) | `2a60eda71ae0fea543a76a43b5d58086a5485256` | nc (MAME) | **private only** (`--include-nc`) | MAME |
| `fbneo` | [libretro/FBNeo](https://github.com/libretro/FBNeo) | `84b9ef052091b8c0885a479f444ae08bd840bc4c` | nc (FBNeo) | **private only** (`--include-nc`) | FBNEO;CPS1;CPS2;CPS3;NEOGEO |
| `flycast` | [flyinghead/flycast](https://github.com/flyinghead/flycast) | `6ab783f3be291894b9962523f381dd22b82f52d0` | GPL-2.0 | public | DREAMCAST;NAOMI;ATOMISWAVE |
| `ppsspp` | [hrydgard/ppsspp](https://github.com/hrydgard/ppsspp) | `77106069bf68fd80d4a7a5a519ae9d06b5677c4b` | GPL-2.0 | public | PSP |
| `pcsx_rearmed` | [libretro/pcsx_rearmed](https://github.com/libretro/pcsx_rearmed) | `7b0e8f8fadfbce3d170d195b9d9eecaabfa08c8e` | GPL-2.0 | public | PS |
| `hatarib` | [bbbradsmith/hatariB](https://github.com/bbbradsmith/hatariB) (Hatari + EmuTOS + SDL2 + zlib, built in) | `793b4e009125c2549a27b6c63ef43d0d929b6494` | GPL-2.0 | public | ATARIST |
| `yabasanshiro` | [libretro/yabause](https://github.com/libretro/yabause) branch `yabasanshiro` | `10f50efbbfed745757ce20d34ced7c80f06c68dd` | GPL-2.0 | public | SATURN |
| `freej2me` | [hex007/freej2me](https://github.com/hex007/freej2me) (libretro core + `freej2me-lr.jar`, which bundles ObjectWeb ASM, BSD-3-Clause) | `eb4ac87e9a0b212ba701691eb67ee4892b2b1173` | GPL-3.0 | public | JAVA |
| `easyrpg` | [EasyRPG/Player](https://github.com/EasyRPG/Player) (libretro core) with [EasyRPG/liblcf](https://github.com/EasyRPG/liblcf) `6854310c3432e553fd4ae672ce861899c80c3bd0` (MIT, static); links Ubuntu ICU, expat, inih, libpng, fmt, pixman, mpg123, vorbisfile, speexdsp | `f7dc476f919752f01b6e80424e09d012e8ea844b` | GPL-3.0 | public | EASYRPG |
| `onsyuri` | [YuriSizuku/OnscripterYuri](https://github.com/YuriSizuku/OnscripterYuri) (ONScripter-Yuri libretro core; bundles SDL2, SDL_image, SDL_mixer, SDL_ttf + FreeType, bzip2 and Lua as pinned git submodules, licences shipped beside the core) | `c8d053c1af1e80900974ee184d645b1bdf03bc74` | GPL-2.0-or-later | public | ONS |
| `gearsystem` | [drhelius/Gearsystem](https://github.com/drhelius/Gearsystem) (libretro core, `platforms/libretro`) | `47358b152319dcf26c2f9c43c75d5d78d64e130b` (ROCKNIX `gearsystem-lr` pin) | GPL-3.0 | public | SMS;GG (public fallback after `picodrive`) |
| `snes9x` | [libretro/snes9x](https://github.com/libretro/snes9x) (`libretro/`) | `fae2fea08f74180759ef540ee94259213f503480` (ROCKNIX `snes9x-lr` pin) | nc (Snes9x) | **private only** (`--include-nc`) | SFC (first choice; public builds fall back to `bsnes_mercury_performance`) |
| `gearcoleco` | [drhelius/Gearcoleco](https://github.com/drhelius/Gearcoleco) (`platforms/libretro`) | `c1ad731ee2211a5477a1a05cd84684de430169b3` (ROCKNIX `gearcoleco-lr` pin) | GPL-3.0 | public | COLECO |
| `tyrquake` | [libretro/tyrquake](https://github.com/libretro/tyrquake) (bundles libvorbis/tremor, BSD-3-Clause) | `67db338ff4d27fdbcead61d4e54938d758ae62cb` (ROCKNIX `tyrquake-lr` pin) | GPL-2.0 | public | Quake (ports; game data user-supplied) |
| `nxengine` | [libretro/nxengine-libretro](https://github.com/libretro/nxengine-libretro) | `1f371e51c7a19049e00f4364cbe9c68ca08b303a` (Knulli pin) | GPL-3.0 | public | Cave Story (ports) |
| `ecwolf` | [libretro/ecwolf](https://github.com/libretro/ecwolf) (`src/libretro`) | `0cccd9a85d7ffa33fb695691a8a5db246606518c` (ROCKNIX `ecwolf-lr` pin) | nc (ECWolf: id Software source licence + MAME + GPL parts) | **private only** (`--include-nc`) | Wolf3D, Spear of Destiny, Noah's Ark (ports; data user-supplied) |
| `xrick` | [libretro/xrick-libretro](https://github.com/libretro/xrick-libretro) (`Makefile.libretro`) | `58e544ee8de08ca8421e97c064d52ef6cdd73bd2` (Knulli pin) | nc (released "in the spirit of" the GPL only; embeds Rick Dangerous game data owned by its rights holders) | **private only** (`--include-nc`) | Rick Dangerous (ports) |
| `dinothawr` | [libretro/Dinothawr](https://github.com/libretro/Dinothawr) | `33fb82a8df4e440f96d19bba38668beaa1b414fc` (Knulli pin) | nc (Dinothawr: no sale or commercial use; assets CC BY-NC-SA 3.0) | **private only** (`--include-nc`) | Dinothawr (ports) |

ReduxOS is an independent project and is **not** affiliated with or endorsed by Allwinner, Anbernic, or
Canonical/Ubuntu. "Ubuntu" is a trademark of Canonical Ltd.; used here descriptively to identify the base.
