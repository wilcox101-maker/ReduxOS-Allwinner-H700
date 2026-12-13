# TF card slots: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 2). Tags: [D] source, [V] device, [I] inference.

## Summary
- Two microSD slots. **TF1** is the boot card on SMHC0 (`mmc0`, PF0-PF5). **TF2** is the games card on SMHC2 (`mmc2`, PC pins). SMHC2 is the controller the H616 intends for 8-bit eMMC [D] [1][3][4].
- SMHC1 (`mmc1`, PG0-PG5) is the SDIO bus of the RTL8821CS Wi-Fi, not a card slot; see [rtl8821cs.md](rtl8821cs.md) [D] [1].
- Stock runs both slots at 50 MHz, 4-bit, SD high speed, no 1.8 V modes. 50 MHz is the manual's SDR limit at 3.3 V I/O [D] [1][3]. TF2 card detect is PE22, polled (`broken-cd`); slot power is PE4; `vqmmc` is ALDO1 [D] [1][2].
- ReduxOS adds `&mmc2` from the stock values, keeps `vcc-tf2` (PE4) always on, and carries patch 0013 (DATA0 mask, ROCKNIX 0158) against `update clk timeout` [D] [6][7]. TF2 works on the owner's unit [V] [11][12].
- Top unknown: the ALDO1 voltage. It is an AXP717 eFuse default that no source states.

## Datasheets and primary sources
- **H616 User Manual V1.0** (Allwinner, official) [3]. linux-sunxi.org returned HTTP 521 on 2026-12-13; read from the Stanford mirror. SMHC: §5.3 (overview p353, `SMHC_CLKDIV` §5.3.6.2 p364). Memory map p31. GIC IDs p160. Pin withstand-voltage control p758.
- Mainline `sun50i-h616.dtsi`, `sunxi-mmc.c`, `mmc/core/host.c`, `mmc/core/regulator.c` at the ReduxOS pin 97d73c8 [4][5][20].
- Allwinner sun50iw9 BSP as published by Orange Pi: u-boot 2018.05 (branch `v2018.05-sun50iw9`, 2730962) and Linux 4.9 (branch `orange-pi-4.9-sun50iw9`, 0cd0547) [18][19]. Same SoC family BSP; Anbernic's own sources are not public [I].
- Stock vendor DT, firmware 202505 [1]; the V1.0.6 kernel DT as compared in W3.3 tables 1, 3, 4, 5 [2].
- AXP717 datasheet V1.2 (X-Powers, official) for ALDO1 [22].
- Mailing list: Chris Morgan's 2024 RG35XX `mmc2` patch and its review [21].

## Wiring and pins
| Signal | SoC pin / rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| TF1 CLK, CMD, D0-D3 | PF0-PF5 | `sdc0@0` mux 2, drive 3, pull up; alt state `uart0_jtag` (mux 3) | `mmc0_pins`, 30 mA, pull-up | [D] [1] L1474-1497; [4] L338 |
| TF1 card detect | PF6 | 202505 DT: `cd-gpios` PF6 (mux 6 eint, pull up). V1.0.6 DT: `non-removable`, no cd | `cd-gpios` PF6 active low (upstream RG35XX-2024) | [D] [1] L3311; [2] table 5; [8] L211 |
| TF1 supply | CLDO3 (vcc-io, 3.3 V upstream) | no `vmmc` named | `vmmc-supply = <&reg_cldo3>` | [D] [8] L209; [2] table 4 |
| TF2 data/cmd/clk | PC0 (pull-down), PC1, PC5, PC6, PC8-PC11, PC13-PC16 | `sdc2@0` + `sdc2@2` mux 3, drive 2, pull up (PC0 pull down) | `mmc2_pins`, same pins, 30 mA, pull-up on all | [D] [1] L1523-1549; [4] L355 |
| TF2 card detect | PE22 | `cd-gpios` PE22 mux 6 (eint), pull up, plus `broken-cd` (polled) | ReduxOS: `broken-cd`, no cd GPIO; ROCKNIX: `cd-gpios` PE22 | [D] [1] L3339, L3358; [6] L138; [9] |
| TF2 slot power | PE4, high = on | `pwr-gpios` PE4 data 1 (read by no BSP code, below) | ReduxOS: fixed regulator `vcc-tf2` on PE4, `regulator-always-on` | [D] [1] L3356; [6] L103 |
| TF2 I/O supply | ALDO1 (stock) or CLDO3 (ROCKNIX, the upstream VCC-PC rail) | `vqmmc-supply` = ALDO1 (range 0.5-3.5 V, no fixed value) | ReduxOS: `vqmmc-supply = <&reg_aldo1>` | [D] [1] L2632-2638, L3364; [6] L138; [8] L222 |
| Wi-Fi SDIO | PG0-PG5 | `sdmmc@04021000`, 150 MHz, UHS | `mmc1` | [D] [1] L3368; see [rtl8821cs.md](rtl8821cs.md) |

### Controllers
| Slot | Controller | Base | GIC SPI (ID) | Manual capability | Mainline compatible | Stock compatible | Stock max |
|---|---|---|---|---|---|---|---|
| TF1 | SMHC0 `mmc0` | 0x04020000 | 35 (67) | SD 3.0, 4-bit; SDR/DDR 50 MHz at 3.3 V, SDR 150 MHz at 1.8 V | `allwinner,sun50i-h616-mmc` | `sunxi-mmc-v4p1x` | 50 MHz |
| Wi-Fi | SMHC1 `mmc1` | 0x04021000 | 36 (68) | SDIO 3.0, 4-bit | `allwinner,sun50i-h616-mmc` | `sunxi-mmc-v4p1x` | 150 MHz |
| TF2 | SMHC2 `mmc2` | 0x04022000 | 37 (69) | MMC 5.0, 8-bit; adds DDR 100 MHz at 1.8 V | `allwinner,sun50i-h616-emmc`, `-a100-emmc` | `sunxi-mmc-v4p6x` | 50 MHz |
Sources: [D] [3] §5.3.1 p353, p31, p160; [4] L489-550; [1]. All three have a 1 KB FIFO and an internal DMA. Only SMHC0 converts 3.3 V to 1.8 V itself ("no independent LDO power is required") [D] [3] §5.3.1. The mainline dtsi sets `max-frequency = <150000000>`, `cap-sd-highspeed`, `cap-mmc-highspeed`, `mmc-ddr-3_3v` on all three [D] [4].

`SMHC_CLKDIV` bit 31 is `MASK_DATA0` ("Mask data0 when update clock") [D] [3] §5.3.6.2 p364. That is the bit patch 0013 now sets for SMHC2.

## How the stock firmware drives it
- **DT** [D] [1]: both slots `bus-width = <4>`, `max-frequency` 50 MHz, `cap-sd-highspeed`, `no-sdio`, `no-mmc`, `cd-used-24M`, `sunxi-dis-signal-vol-sw`, `ctl-spec-caps = <0x608>`, `max-busy-timeout = <0x1388>`. TF2 adds `cap-erase`, `cap-cmd23`, `mmc-cache-ctrl` and timing tables `sdc_tm4_*`.
- **Why `mmc0` is disabled in the 202505 DT**: the BSP u-boot enables it at boot. `sunxi_update_fdt_para_for_kernel()` calls `fdt_enable_node("mmc0", 1)` when the boot medium is an SD card (`STORAGE_SD`), and `mmc2` for eMMC [D] [18] `board_helper.c` L560-612. The stock alias `mmc0` points at `sdmmc@04020000` [D] [1] L5049. Anbernic's u-boot is assumed to carry the same code [I, same BSP family]. The V1.0.6 DT marks TF1 `non-removable` instead [D] [2]; the two firmware releases differ.
- **Signal voltage**: with `sunxi-dis-signal-vol-sw` the BSP driver returns before any `regulator_set_voltage()` on `vqmmc` [D] [19] `sunxi-mmc.c` L1274-1287. Stock only switches ALDO1 on and off, never sets its voltage [D] [19] L1042-1046, L1165-1169.
- **PE4**: the BSP kernel driver reads only `card-pwr-gpios` [D] [19] L2107-2117, and so does the BSP u-boot [D] [18] `drivers/mmc/sunxi_mmc.c` L156-158. Neither reads `pwr-gpios`, which matches ROCKNIX 0159's statement [9]. What holds PE4 high under stock is not in any source read [I].
- **Card detect**: in both the 4.9 and mainline MMC cores, `broken-cd` only adds `MMC_CAP_NEEDS_POLL`; a `cd-gpios` line is still requested and read on each poll [D] [20]. So stock TF2 polls PE22, and stock TF1 (202505 DT) uses PF6 as an interrupt card detect. `cd-used-24M` sets GPIO debounce on the cd line [D] [19] L2364, L2475-2483.
- **Driver**: `CONFIG_MMC_SUNXI=y` (BSP 4.9.170) [D] [1] `kernel.config` L3136.
- **TF1 partitions** (stock image): p1 `Roms` (~44 GiB, FAT), p2 `boot-resource`, p3 `env`, p4 `boot`, p5 `rootfs` (ext4, `root=/dev/mmcblk0p5`), p6 `appfs` (ext4, `/mnt/vendor`), p7 `UDISK` (ext4, `/mnt/data`) [D] [10]. `loadapp.sh` mounts **p8** at `/mnt/mmc` if it exists, else p1 [D] [10] L769. The owner's stock TF1 has 8 partitions with p8 `ROMS` FAT32 [V] [13].
- **BIOS**: stock keeps them on TF1, mainly p6 appfs `deep/retro/system/` and p5 `emuelec/{flycast,saturn}/bios/`; the owner's TF2 games card has only a README in `Roms/bios/` [V] [13].
- **TF2 mount**: `mmc_new.sh add` mounts the first of `mmcblk1p1`/`mmcblk1`/`mmcblk2p1`/`mmcblk2` at `/mnt/sdcard` (vfat, exfat or ntfs-3g, uid 1000); remove is `umount -l`. `dmenu` checks `/dev/mmcblk1` for TF2 presence. Hot-plug runs through `cexpert` on any block uevent [D] [10] L627, L780-781, L985-986.
- **Auto-format**: `loadapp.sh` runs `mkfs.ext4` on p7 and `mkfs.vfat` on p1/p8 if blkid finds no filesystem **or a mount fails** [D] [10] L768-769.

## How other projects handle it
| Project | TF1 | TF2 | Source |
|---|---|---|---|
| Mainline (97d73c8) | `mmc0` okay, cd PF6, vmmc CLDO3, `disable-wp` | `mmc2` stays `disabled` on every H700 board. Chris Morgan's 2024 patch 1/4 adding it was not applied; only 4/4 went into dt-for-6.15. Review: Jernej Skrabec noted SMHC2 is usually eMMC; Andre Przywara that MMC2 is "typically the only one with 8 data lines" | [D] [8] L208-214; [21] |
| ROCKNIX (19d2594) | as mainline plus `no-1-8-v` | patch 0126 (that same Chris Morgan patch): `&mmc2` with **cd-gpios PE22** (not polled), vmmc `vcc3v3-mmc2` on PE4, **vqmmc CLDO3**, `no-1-8-v`. Its text: "The MMC logic is powered by cldo3 via the power domain to which it is connected". Plus 0158 DATA0 mask and 0159 `vcc3v3-mmc2` always on. The SP DT inherits it via the RG35XX-2024 chain | [D] [9][21] |
| Batocera (d40424c) | ROCKNIX patch set | carries 0126, 0158 and 0159 unchanged | [D] [15] `linux_patches/` |
| Knulli (ab3a680) | stock 4.9 kernel and stock DT | stock behaviour | [D] [16] |
| muOS (main, 2026-12-13) | stock kernel; `storage/rom/dev` = `mmcblk0` | `storage/sdcard/dev` = `mmcblk1` | [D] [17] |

## ReduxOS today
- **DT** (`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`): TF1 is upstream `mmc0` unchanged. `&mmc2` (L138): `vmmc` = `vcc-tf2`, `vqmmc` = ALDO1, 4-bit, `broken-cd`, `disable-wp`, `cap-sd-highspeed`, `no-1-8-v`, `no-sdio`, `no-mmc`, 50 MHz. `vcc-tf2` (L103) is PE4, `regulator-always-on` (ROCKNIX 0159 ported) [D] [6][7].
- **Signal voltage on mainline**: at power-up the MMC core asks `vqmmc` for 3.3 V signalling (2.7-3.6 V) [D] [23] `regulator.c` L183-223. ALDO1 has no voltage constraints, so the regulator core cannot change it; it only checks the present voltage against that range [D] [23] `core.c` L3734-3740. ReduxOS therefore runs TF2 with whatever ALDO1 the bootloader left, as stock does [I].
- **Patch** `kernel/patches/0013-mmc-sunxi-mmc-Mask-DATA0-...` (ROCKNIX 0158, Jacob Cook): gives `allwinner,sun50i-h616-emmc` its own config with `mask_data0`. Without it the compatible falls to `sun50i_a100_emmc_cfg`, which has no `mask_data0` [D] [5] L1193-1220; then a card holding DATA0 busy makes `sunxi_mmc_oclk_onoff()` fail with `fatal err update clk timeout` [D] [5] L660-698. Credits: `kernel/CREDITS.md` L17-18.
- **Games card**: matched by slot (`ID_PATH=platform-4022000.mmc`), never by mmcblk number; first partition FAT32/exFAT; mounted at `/mnt/tf2` with `Roms/` as `/roms`. It never formats a card; a dirty card mounts read-only and is repaired only on request; with no card, `/roms` is bound read-only so nothing lands on TF1. Detail: [games-card.md](../games-card.md) [D].
- **Bench evidence** [V]: bench 1, `mmc@4022000` clk timeouts [12]; bench 2, `mmc2: new high speed SDXC card`, 116 GiB, polled CD and 50 MHz work, no timeouts [12]; bench 4 row 10, `/roms` read-only from a FAT label mismatch, rw after `fatlabel` [11]; bench 5 row 6, `fatal err update clk timeout` x5 at 1-4 s on boot 2, not on boot 4 (before 0013) [11]; bench 9 P1 and T1, `/roms` = `mmcblk2p1` rw, BIOS files found, game launch not tried [11]. TF1 with cd PF6: ReduxOS has booted and run its root from TF1 on every bench, so PF6 reads "card present" with a card in [V, from benches 1-9]. Under 7.4 TF2 is `mmcblk2`; stock and muOS call it `mmcblk1` [V] [12], [D] [10][17].

### Hard rules that apply here
From the Redux CFW rules [14]: never write to the stock Roms partition (p1, `/mnt/mmc`) except under the listed exceptions, and never write code that formats a partition automatically. ReduxOS: desk tools never write to a card or device (`CLAUDE.md`). The games-card code follows both: it writes only to the TF2 games card the player inserted, and only repairs on request.

## Unknowns
| Unknown | Why it matters | How to settle it |
|---|---|---|
| ALDO1 voltage at boot (TF2 `vqmmc`) | Sets what the TF2 path sees; ROCKNIX uses CLDO3 instead | **Exhausted:** AXP717 datasheet REG 93 gives the default as "System Reset / EFUSE" with no value [22] §6.15.2.76; stock `power_sply` sets no ALDO1 [1] L4408-4416; BSP driver never sets it [19]; ROCKNIX 0126 and its review say CLDO3 feeds the PC pin domain but give no ALDO1 value [21]. Needs a device check (only after the source avenues above are reported exhausted) |
| What ALDO1 actually feeds on this board | Stock names it `vqmmc`; upstream says VCC-PC is CLDO3 | **Exhausted:** stock DT (no `vcc-pc` supply named), upstream `&pio` supplies [8] L220-228, lore thread [21], board photos (none public). Needs a device check (only after the source avenues above are reported exhausted) |
| What drives PE4 high under stock | Whether TF2 power is board-default or set by firmware | BSP u-boot and kernel read only `card-pwr-gpios` (read [18][19]). Open: stock boot0/u-boot pin init in the Ghidra decomp of the stock bootloader |
| Does PE22 follow TF2 insertion; does PF6 change on TF1 removal | ReduxOS polls TF2; ROCKNIX uses PE22 | Source shows stock polls PE22 via the cd GPIO [20], so it reads the card [I]. Open: ROCKNIX issue tracker for SP or RG35XX TF2 hot-plug reports. TF1 removal behaviour: needs a device check (only after the source avenues above are reported exhausted) |
| `update clk timeout` gone with 0013 on cold boot | bench 5 fault | ROCKNIX and devusb/nixos-handheld reports after 0158/0159 (CREDITS notes nixos-handheld dropped its workaround) |

## Sources
1. Stock vendor DT, rg34xxsp 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts (and `kernel.config` in the same folder)
2. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md (findings 1-2, tables 3, 4, 5) and `docs/dr-unknowns-and-rebuild-2026-11-20.md` section 2
3. H616 User Manual V1.0 (Allwinner, 2019): read from https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (linux-sunxi copy https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf returned HTTP 521 on 2026-12-13)
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L489
5. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc/host/sunxi-mmc.c#L660
6. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` (this repo)
7. ReduxOS `kernel/patches/0013-mmc-sunxi-mmc-Mask-DATA0-when-updating-the-clock-on-.patch` and `kernel/CREDITS.md`
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L208
9. ROCKNIX `projects/ROCKNIX/devices/H700/patches/linux/0126-...`, `0158-...`, `0159-...`, commit 19d2594: https://github.com/ROCKNIX/distribution
10. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md and https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/stock-boot-chain.md
11. Bench files (owner's project files): `reduxos-bench/bench4-2026-12-08.md` row 10, `bench5-2026-12-09.md` row 6, `bench9-results.md` P1, T1
12. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/research-sync.md (bench 1 and bench 2 entries, 2026-11-30)
13. `reduxos-bench/bios-inventory.md` (owner's project files, 2026-12-11)
14. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/AGENTS.md (Hard rules)
15. Batocera `board/batocera/allwinner/h700/linux_patches/`, commit d40424c: https://github.com/batocera-linux/batocera.linux
16. Knulli `board/batocera/allwinner/h700/`, commit ab3a680: https://github.com/knulli-cfw/distribution
17. muOS `device/rg34xx-sp/config/storage/`: https://github.com/MustardOS/internal
18. Orange Pi BSP u-boot, branch `v2018.05-sun50iw9` (2730962): https://github.com/orangepi-xunlong/u-boot-orangepi/blob/v2018.05-sun50iw9/board/sunxi/board_helper.c#L560 and `drivers/mmc/sunxi_mmc.c`
19. Orange Pi BSP Linux 4.9, branch `orange-pi-4.9-sun50iw9` (0cd0547): https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/mmc/host/sunxi-mmc.c
20. `mmc_of_parse()`: https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc/core/host.c#L315 and the BSP copy `drivers/mmc/core/host.c` L227-237 in [19]
21. Chris Morgan, "[PATCH 1/4] arm64: dts: allwinner: h700: Add MMC2 for Anbernic RG35XX", 2024-10-18, and replies to 2025-02-25: https://lore.kernel.org/all/20241018160617.157083-2-macroalpha82@gmail.com/
22. AXP717 Datasheet V1.2 (X-Powers): https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf, §6.15.2.76 REG 93
23. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc/core/regulator.c#L183 and https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/regulator/core.c#L3734
