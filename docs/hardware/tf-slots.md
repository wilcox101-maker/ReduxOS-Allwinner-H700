# TF card slots: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- Two microSD slots. **TF1** is the boot card on SMHC0 (`mmc0`, PF0-PF5). **TF2** is the games card on SMHC2 (`mmc2`, PC pins), the controller the H616 calls "eMMC" [D] [1][4].
- SMHC1 (`mmc1`, PG0-PG5) is the SDIO bus of the RTL8821CS Wi-Fi, not a card slot; see [rtl8821cs.md](rtl8821cs.md) [D] [1].
- Stock runs both slots at 50 MHz, 4-bit, SD high speed, no 1.8 V modes. TF2 card detect is PE22 but polled (`broken-cd`); slot power is PE4; `vqmmc` is ALDO1 [D] [1][2].
- ReduxOS adds `&mmc2` from the stock values, keeps `vcc-tf2` (PE4) always on, and carries patch 0013 (DATA0 mask, ROCKNIX 0158) against `update clk timeout` [D] [6][7]. TF2 works on the owner's unit [V] [11][12].
- Top unknowns: the ALDO1 voltage (TF2 I/O), and whether PF6 / PE22 really follow card insertion on the SP.

## Datasheets and primary sources
- H616 User Manual V1.0 (Allwinner, official), SMHC chapter [3]. **Not read**: linux-sunxi.org returned HTTP 521 on 2026-12-13. No section numbers are cited for that reason.
- Mainline `sun50i-h616.dtsi` and `drivers/mmc/host/sunxi-mmc.c` at the ReduxOS pin 97d73c8 [4][5].
- Stock vendor DT, firmware 202505 [1]; the V1.0.6 kernel DT as compared in W3.3 tables 1, 3, 5 [2].
- AXP717 for the rails: see the PMIC reference; this file only names the rails.

## Wiring and pins
| Signal | SoC pin / rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| TF1 CLK, CMD, D0-D3 | PF0-PF5 | `sdc0@0` mux 2, drive 3, pull up; alt state `uart0_jtag` (mux 3) | `mmc0_pins`, 30 mA, pull-up | [D] [1] L1474-1497; [4] L338 |
| TF1 card detect | PF6 | 202505 DT: `cd-gpios` PF6 (mux 6 eint, pull up). V1.0.6 DT: `non-removable`, no cd | `cd-gpios` PF6 active low (upstream RG35XX-2024) | [D] [1] L3298-3323; [2] table 5; [8] L211 |
| TF1 supply | CLDO3 (vcc-io, 3.3 V upstream) | no `vmmc` named | `vmmc-supply = <&reg_cldo3>` | [D] [8] L209; [2] table 4 |
| TF2 data/cmd/clk | PC0 (pull-down), PC1, PC5, PC6, PC8-PC11, PC13-PC16 | `sdc2@0` + `sdc2@2` mux 3, drive 2, pull up (PC0 pull down) | `mmc2_pins`, same pins, 30 mA, pull-up on all | [D] [1] L1523-1549; [4] L355 |
| TF2 card detect | PE22 | `cd-gpios` PE22 mux 6 (eint), pull up, plus `broken-cd` (polled) | ReduxOS: `broken-cd`, no cd GPIO | [D] [1] L3339, L3358; [6] L138 |
| TF2 slot power | PE4, high = on | `pwr-gpios` PE4 data 1 | ReduxOS: fixed regulator `vcc-tf2` on PE4, `regulator-always-on` | [D] [1] L3356; [6] L103 |
| TF2 I/O supply | ALDO1 | `vqmmc-supply` = ALDO1 (range 0.5-3.5 V, no fixed value) | ReduxOS: `vqmmc-supply = <&reg_aldo1>` | [D] [1] L2632-2638, L3364; [6] L138 |
| Wi-Fi SDIO | PG0-PG5 | `sdmmc@04021000`, 150 MHz, UHS | `mmc1` | [D] [1] L3368; see [rtl8821cs.md](rtl8821cs.md) |

### Controllers [D] [1][4]
| Slot | Controller | Base | GIC SPI | Mainline compatible | Stock compatible | Stock max |
|---|---|---|---|---|---|---|
| TF1 | SMHC0 `mmc0` | 0x04020000 | 35 | `allwinner,sun50i-h616-mmc` | `sunxi-mmc-v4p1x` | 50 MHz |
| Wi-Fi | SMHC1 `mmc1` | 0x04021000 | 36 | `allwinner,sun50i-h616-mmc` | `sunxi-mmc-v4p1x` | 150 MHz |
| TF2 | SMHC2 `mmc2` | 0x04022000 | 37 | `allwinner,sun50i-h616-emmc`, `-a100-emmc` | `sunxi-mmc-v4p6x` | 50 MHz |
The mainline dtsi sets `max-frequency = <150000000>`, `cap-sd-highspeed`, `cap-mmc-highspeed`, `mmc-ddr-3_3v` on all three [D] [4] L489-550.

## How the stock firmware drives it
- **DT** [D] [1]: both slots `bus-width = <4>`, `max-frequency` 50 MHz, `cap-sd-highspeed`, `no-sdio`, `no-mmc`, `cd-used-24M`, `sunxi-dis-signal-vol-sw` (no 1.8 V switch), `ctl-spec-caps = <0x608>`, `max-busy-timeout = <0x1388>`. TF2 adds `cap-erase`, `cap-cmd23`, `mmc-cache-ctrl` and timing tables `sdc_tm4_*`. The 202505 DT has `mmc0` `status = "disabled"`; it still boots from TF1, so the bootloader must enable it [I, from the boot working]. The V1.0.6 DT marks TF1 `non-removable` [D] [2].
- **PE4**: named `pwr-gpios`, which the vendor driver never reads, so stock never switches TF2 power off [D, ROCKNIX 0159 commit text] [9].
- **Driver**: `CONFIG_MMC_SUNXI=y` (BSP 4.9.170) [D] [1] `kernel.config` L3136.
- **TF1 partitions** (stock image): p1 `Roms` (~44 GiB, FAT), p2 `boot-resource`, p3 `env`, p4 `boot`, p5 `rootfs` (ext4, `root=/dev/mmcblk0p5`), p6 `appfs` (ext4, `/mnt/vendor`), p7 `UDISK` (ext4, `/mnt/data`) [D] [10]. `loadapp.sh` mounts **p8** at `/mnt/mmc` if it exists, else p1 [D] [10] L769. The owner's stock TF1 has 8 partitions with p8 `ROMS` FAT32 [V] [13].
- **BIOS**: stock keeps them on TF1, mainly p6 appfs `deep/retro/system/` (RetroArch system dir) and p5 `emuelec/{flycast,saturn}/bios/`; the owner's TF2 games card has only a README in `Roms/bios/` [V] [13].
- **TF2**: `mmc_new.sh add` mounts the first of `mmcblk1p1`/`mmcblk1`/`mmcblk2p1`/`mmcblk2` at `/mnt/sdcard` (vfat, exfat or ntfs-3g, uid 1000); remove is `umount -l`. `dmenu` checks `/dev/mmcblk1` for TF2 presence. Hot-plug runs through `cexpert` on any block uevent [D] [10] L627, L780-781, L985-986.
- **Auto-format**: `loadapp.sh` runs `mkfs.ext4` on p7 and `mkfs.vfat` on p1/p8 if blkid finds no filesystem **or a mount fails** [D] [10] L768-769.

## How other projects handle it
| Project | TF1 | TF2 | Source |
|---|---|---|---|
| Mainline (97d73c8) | `mmc0` okay, cd PF6, vmmc CLDO3, `disable-wp` | `mmc2` stays `disabled` on every H700 board | [D] [8] L208-214; [4] L531 |
| ROCKNIX (19d2594) | as mainline plus `no-1-8-v` | patch 0126 (Chris Morgan, 2024-10-18): `&mmc2` with **cd-gpios PE22** (not polled), vmmc `vcc3v3-mmc2` on PE4, **vqmmc CLDO3**, `no-1-8-v`; 0158 DATA0 mask; 0159 `vcc3v3-mmc2` always on. The SP DT inherits it via the RG35XX-2024 chain | [D] [9] |
| Batocera (d40424c) | ROCKNIX patch set | carries 0126, 0158 and 0159 unchanged | [D] [15] `linux_patches/` |
| Knulli (ab3a680) | stock 4.9 kernel and stock DT | stock behaviour | [D] [16] |
| muOS (main, 2026-12-13) | stock kernel; `storage/rom/dev` = `mmcblk0` | `storage/sdcard/dev` = `mmcblk1` | [D] [17] |

## ReduxOS today
- **DT** (`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`): TF1 is upstream `mmc0` unchanged. `&mmc2` (L138): `vmmc` = `vcc-tf2`, `vqmmc` = ALDO1, 4-bit, `broken-cd`, `disable-wp`, `cap-sd-highspeed`, `no-1-8-v`, `no-sdio`, `no-mmc`, 50 MHz. `vcc-tf2` (L103) is PE4, `regulator-always-on` (ROCKNIX 0159 ported) [D] [6][7].
- **Patch** `kernel/patches/0013-mmc-sunxi-mmc-Mask-DATA0-...` (ROCKNIX 0158, Jacob Cook): gives `allwinner,sun50i-h616-emmc` its own config with `mask_data0`. Without it the compatible falls to `sun50i_a100_emmc_cfg`, which has no `mask_data0` [D] [5] L1193-1220; then a card holding DATA0 busy makes `sunxi_mmc_oclk_onoff()` fail with `fatal err update clk timeout` [D] [5] L660-698. Credits: `kernel/CREDITS.md` L17-18.
- **Games card**: matched by slot (`ID_PATH=platform-4022000.mmc`), never by mmcblk number; first partition FAT32/exFAT; mounted at `/mnt/tf2` with `Roms/` as `/roms`. It never formats a card; a dirty card mounts read-only and is repaired only on request; with no card, `/roms` is bound read-only so nothing lands on TF1. Detail: [games-card.md](../games-card.md) [D].
- **Bench evidence** [V]: bench 1, `mmc@4022000` clk timeouts [12]; bench 2, `mmc2: new high speed SDXC card`, 116 GiB, polled CD and 50 MHz work, no timeouts [12]; bench 4 row 10, `/roms` read-only from a FAT label mismatch, rw after `fatlabel` [11]; bench 5 row 6, `fatal err update clk timeout` x5 at 1-4 s on boot 2, not on boot 4 (before 0013) [11]; bench 9 P1 and T1, `/roms` = `mmcblk2p1` rw, BIOS files found, game launch not tried [11]. Under 7.4 TF2 is `mmcblk2`; stock and muOS call it `mmcblk1` [V] [12], [D] [10][17].

### Hard rules that apply here
From the Redux CFW rules [14]: never write to the stock Roms partition (p1, `/mnt/mmc`) except under the listed exceptions, and never write code that formats a partition automatically. ReduxOS: desk tools never write to a card or device (`CLAUDE.md`). The games-card code follows both: it writes only to the TF2 games card the player inserted, and only repairs on request.

## Unknowns
| Unknown | Why it matters | How to settle it |
|---|---|---|
| ALDO1 voltage at boot (TF2 I/O level) | `vqmmc` with no constraints keeps whatever boot0/u-boot set; ROCKNIX uses CLDO3 instead | Stock u-boot `power_sply` node and BSP u-boot board config (W3.3 table 4: no ALDO1 entry, read); ROCKNIX 0126 rationale (read: none given); AXP717 datasheet default for ALDO1. Then: needs a device check (only after the source avenues above are reported exhausted) |
| Does PF6 follow TF1 insertion on the SP | V1.0.6 says `non-removable`; mainline relies on PF6 | Stock 202505 vs V1.0.6 DT (read: they disagree); Anbernic per-revision DT notes (Redux `kernel-research`); ROCKNIX and fotlim LineageOS SP trees (both inherit PF6, no SP note) |
| Does PE22 interrupt work, or must TF2 stay polled | ROCKNIX uses PE22 as a real cd; stock and ReduxOS poll | ROCKNIX issue tracker and 0126 discussion on lore for SP/RG35XX reports; BSP `sunxi-mmc` `broken-cd` reason |
| Why the 202505 DT has `mmc0` disabled | How a revised board boots from TF1 | BSP u-boot fdt fix-up code (`sunxi_sdmmc` / sys_config merge) in the stock boot chain decomp |
| SMHC register details, DATA0 mask, max SD clocks | Patch 0013 and any future UHS work | H616 User Manual SMHC chapter (not fetched, HTTP 521); BSP `sunxi-mmc-v4p6x` source if public |
| `update clk timeout` gone with 0013 on cold boot | bench 5 fault | ROCKNIX and devusb/nixos-handheld reports after 0158/0159 (CREDITS notes nixos-handheld dropped its workaround) |

## Sources
1. Stock vendor DT, rg34xxsp 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts (and `kernel.config` in the same folder)
2. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md (finding 1-2, tables 3, 4, 5) and `docs/dr-unknowns-and-rebuild-2026-11-20.md` section 2
3. H616 User Manual V1.0: https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf (not reachable 2026-12-13)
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
