# TF card slots: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3, primary sources only). Tags: [D] source, [V] device (raw log), [I] inference.

## Summary
- **TF1** (boot card) is on SMHC0 (`mmc0`, PF0-PF5, card detect PF6). **TF2** (games card) is on SMHC2 (`mmc2`, PC pins), card detect PE22, slot power PE4, I/O supply ALDO1 in the stock DT [D] [1]. SMHC1 (PG0-PG5) is the Wi-Fi SDIO bus.
- Stock runs both slots 4-bit, 50 MHz, SD high speed, with signal-voltage switching off [D] [1].
- TF2 `update clk timeout`: mainline gives SMHC2 a config without `MASK_DATA0`; the manual's bit 31 of `SMHC_CLKDIV` exists for this case and the BSP sets it on every clock update [D] [2][5][9]. ReduxOS patch 0013 sets it.
- Power: stock never switches PE4 (its driver reads only `card-pwr-gpios`) and toggles ALDO1 with card power; ReduxOS does the same (PE4 always on) [D] [1][9][6]. The kernel's fixed regulator still gives PE4 a microsecond low pulse at probe [D] [12].
- Card detect: stock polls PE22; ReduxOS has no TF2 cd GPIO, so with the slot empty the MMC core sends commands and toggles ALDO1 every second [D] [11].
- Top unknowns: ALDO1's voltage and what it feeds; the PE4 load circuit.

## Datasheets and primary sources
- **H616 User Manual V1.0** (Allwinner, official) [2]: SMHC §5.3 (p353-370), GPIO §9.6 (p694-758). The manual has no PA, PD or PE port registers; PE is an H700 addition, so PE4/PE22 reset states are not documented [D] [2] §9.6.5.
- **SD Physical Layer Simplified Specification 9.10** (SD Association, official) [3]: §6.4.1 power-up and power cycle (p274-275), Table 3-1 notes (p12), §3.9.4 (p22).
- **AXP717 datasheet V1.2** (X-Powers, official) [4]: REG 93 ALDO1 (p60).
- Mainline Linux at the ReduxOS pin 97d73c8 [5][7][8][11][12]; u-boot v2026.10 (the ReduxOS tag) [13].
- Allwinner sun50iw9 BSP (Orange Pi branches; Anbernic's source is not public): Linux 4.9 `sunxi-mmc.c`, u-boot 2018.05 `board_helper.c` [9][10].
- Stock DT, firmware 202505 [1]; raw bench logs [14][15].

## Wiring and pins
| Signal | SoC pin / rail | Stock DT | Mainline + ReduxOS DT | Evidence |
|---|---|---|---|---|
| TF1 CLK, CMD, D0-D3 | PF0-PF5 | `sdc0@0` mux 2, drive 3, pull up | `mmc0_pins`, 30 mA, pull-up | [D] [1] L1472-1477; [7] L338-344 |
| TF1 card detect | PF6 | `cd-gpios` PF6 mux 6 (eint), pull up, active low | `cd-gpios` PF6 `GPIO_ACTIVE_LOW`, no bias flag | [D] [1] L3311; [8] L211 |
| TF1 supply | vmmc CLDO3 (3.3 V) upstream | none named | `vmmc-supply = <&reg_cldo3>` | [D] [8] L209, L327-332 |
| TF2 CLK, CMD, D0-D3 | PC5, PC6, PC10, PC13, PC15, PC8 | `sdc2@0` mux 3, drive 2, pull up | `mmc2_pins`, 30 mA, pull-up | [D] [1] L1517-1523; [7] L355-362; [5b] |
| TF2 other muxed pins | PC0 (DS), PC1 (RST), PC9, PC11, PC14, PC16 (D4-D7) | muxed too; PC0 pull down (`sdc2@2`) | in `mmc2_pins`, pull-up | [D] [1] L1517-1541; [5b] |
| TF2 card detect | PE22 | `cd-gpios` PE22 mux 6 (eint), pull up, plus `broken-cd` | ReduxOS: `broken-cd`, no cd GPIO | [D] [1] L3339, L3358; [6] L138 |
| TF2 slot power | PE4, high = on | `pwr-gpios` PE4 data 1 (not read by the BSP) | fixed regulator `vcc-tf2`, `regulator-always-on` | [D] [1] L3356; [9] L2107-2117; [6] L103 |
| TF2 I/O supply | ALDO1 | `vqmmc-supply` ALDO1: 0.5-3.5 V range, no fixed value, not always-on, enable ramp 1000 µs | `vqmmc-supply = <&reg_aldo1>` | [D] [1] L2632-2638, L3364; [6] L140 |

The pin functions (PC5 CLK, PC6 CMD, PC10/PC13/PC15/PC8 D0-D3) are from the mainline H616 pin table [D] [5b]. A GPIO cannot supply a card, so PE4 must drive a switch or regulator enable [I].

### Controllers and bank voltages
| Slot | Controller | Base, GIC ID | Mainline compatible / cfg | Bank and voltage mode |
|---|---|---|---|---|
| TF1 | SMHC0 | 0x04020000, 67 | `sun50i-h616-mmc` / `sun50i_h616_cfg` (mask_data0 on) | PF, in the VCC-IO group (POW_MOD_SEL bit 12, reset 0 = 3.3 V); PIO_PV_SEL_CTL bit 0 reset 1 = 3.3 V |
| TF2 | SMHC2 | 0x04022000, 69 | `sun50i-h616-emmc`, `sun50i-a100-emmc` / no h616-emmc entry, falls to `sun50i_a100_emmc_cfg` (mask_data0 off) | PC (POW_MOD_SEL bit 2); mainline writes 0 = 3.3 V from `vcc-pc-supply = <&reg_cldo3>` |
Sources: [D] [2] p31, p160, p757-758; [5] L1193-1221; [7] L489-550; [8] L220-228; [16] L725-800.

Mainline's bias code writes bit number = bank index, so for PF (bank 5) and PH (bank 7) it writes reserved bits and never bit 12 [D] [16] L774-797 vs [2] p757. Harmless while VCC-IO is 3.3 V [I].

Every SD card starts in 3.3 V signalling after a power cycle [D] [3] §3.9.4 p22. With `no-1-8-v` TF2 never leaves it, and TF2 enumerates and mounts on ReduxOS (`/roms` = `mmcblk2p1`) [V] [14] L930, [15] L14. So the PC pads work at the card's 3.3 V levels [I].

## How the stock firmware drives it
- DT [D] [1] L3298-3366: both slots `bus-width = <4>`, `max-frequency` 50 MHz, `cap-sd-highspeed`, `no-sdio`, `no-mmc`, `cd-used-24M`, `sunxi-dis-signal-vol-sw`, `sunxi-power-save-mode`; TF2 adds `broken-cd`, `cap-cmd23`, `cap-erase`. TF1 is `disabled` in the DT; the BSP u-boot enables `mmc0` when it booted from SD [D] [10] `board_helper.c` L560-612.
- `sunxi-dis-signal-vol-sw` makes the BSP return before any signal-voltage change [D] [9] L1270-1287.
- Power on: enable vmmc, enable vqmmc, drive `card-pwr-gpios` if present, select default pins, enable clocks. Power off reverses this, selecting the sleep pin state (`sdc2@1`: I/O disabled, pull up kept) [D] [9] L1031-1170; [1] L1526-1532.
- Clock update: `sunxi_mmc_update_clk()` sets `MASK_DATA0` before the update command and clears it after [D] [9] L933-966.
- With `broken-cd` plus `cd-gpios`, the core polls but reads the GPIO; `cd-used-24M` sets GPIO debounce [D] [9] L2364, [11] `host.c` L315-330.
- Stock user space (partitions, `mmc_new.sh`, mount points, auto-format of p1/p7/p8): unverified (project note only); see the Redux repo hard rules [17].

## How other projects handle it
- **Mainline** (97d73c8): TF1 `mmc0` with cd PF6 and vmmc CLDO3; `mmc2` stays `disabled` on every H700 board [D] [8].
- **u-boot v2026.10**: requests `cd-gpios` with `GPIOD_PULL_UP` [D] [13] `drivers/mmc/sunxi_mmc.c` L725-726; ReduxOS u-boot uses the RG35XX-2024 DT, which has no `mmc2`, so it never touches PE4 or PE22 [V] [18] L86, L96 ("MMC: mmc@4020000: 0" only).
- **ROCKNIX/Batocera** patches 0126/0158/0159 (PE22 cd, CLDO3 vqmmc, DATA0 mask, PE4 always-on): leads only, not re-read this round.

## ReduxOS today
- `&mmc2` [D] [6] L138-150: vmmc `vcc-tf2` (PE4, always-on), vqmmc ALDO1, 4-bit, `broken-cd`, `disable-wp`, `cap-sd-highspeed`, `no-1-8-v`, `no-sdio`, `no-mmc`, 50 MHz. TF1 is upstream `mmc0`.
- Patch 0013 (Jacob Cook) adds `allwinner,sun50i-h616-emmc` with `mask_data0` [D] [6b]. Without it the clock update waits on DAT0 (`WAIT_PRE_OVER`) for up to 750 ms and fails with `fatal err update clk timeout` [D] [5] L660-699; [2] p366.
- Raw evidence [V]: bench 8 boot, `journalctl -k | grep -c "update clk timeout"` = 0 [14] L925-928; s2idle suspend 15:31-15:33 then `/roms` still mounted and 0 `mmc2`/clk-timeout lines [15b] L2433-2463, [14] L1290-1292; bench 9 `/roms` = `mmcblk2p1` rw [15] L14. Only s2idle is offered (`[s2idle]`, `PM: suspend entry (s2idle)`) [V] [15b] L2433.
- Games-card policy (mount by slot, never format, read-only on a dirty card): [games-card.md](../games-card.md).

## Solutions
| # | Problem | Design | Primary source | How verified |
|---|---|---|---|---|
| T1 | `update clk timeout` on TF2 | Keep patch 0013: set `SMHC_CLKDIV` bit 31 during each `PRG_CLK` update, clear it after, for the `sun50i-h616-emmc` compatible. Same order as the BSP. Offer it upstream as our own patch | [2] p364, p366; [5] L660-699; [9] L933-966 | Source; raw bench 8 shows 0 timeouts for one boot [14]. More boots need a device check (only after the source avenues are reported exhausted) **Implemented 2026-12-13, desk only.** |
| T2 | Microsecond PE4 dip at probe | `vcc-tf2` has `regulator-always-on` but not `regulator-boot-on`, so `reg-fixed-voltage` requests PE4 low and the core enables it at once; `off-on-delay-us` is not applied at registration. Add `regulator-boot-on` so PE4 is requested high: no dip, card state kept, as stock (which never drives PE4) | [12] `fixed.c` L191-192, L296-300; `core.c` L1689-1702, L3003-3013; [3] §6.4.1.3 p275 | DTB check; source shows `GPIOD_OUT_HIGH` path **Implemented 2026-12-13, desk only.** |
| T3 | No hard reset path for a wedged card | A spec reset needs VDD < 0.5 V for ≥ 1 ms, with DAT/CMD/CLK low or disconnected while off. Design: drop always-on, let the MMC core switch `vcc-tf2` with `off-on-delay-us` ≥ the slot's discharge time, and release the pins (I/O disabled, no pull) while off | [3] §6.4.1.3, §6.4.1.5 p275 | **Undetermined**: the discharge time needs the PE4 switch circuit and slot capacitance; no source gives them |
| T4 | TF2 detect sends commands every second when empty | Add `cd-gpios = <&pio 4 22 (GPIO_ACTIVE_LOW \| GPIO_PULL_UP)>` and keep `broken-cd`, as stock does. Empty slot then means `get_cd() == 0` and a plain power-off, no bus traffic and no ALDO1 toggling | [1] L3339, L3358; [11] `core.c` L2283-2289, `slot-gpio.c` L90-102; [16] L1734 (pull via `gpiochip_generic_config`) | Source; runtime check of PE22 level needs a device check (only after the source avenues are reported exhausted) **Implemented 2026-12-13, desk only.** |
| T5 | TF1 detect pull owned by firmware | Add `GPIO_PULL_UP` to the PF6 cd flags. Today PF6 is pulled up by reset default and by u-boot; Linux never sets it | [2] p705 (PF_PULL0 0x1040, PF6 = 01); [13] L725-726 | DTB check **Implemented 2026-12-13, desk only.** |
| T6 | Card VDD on while ALDO1 is off (suspend, card power-off) | Keep stock behaviour (both drivers disable vqmmc at power-off). The risk exists only if ALDO1 feeds the PC pads: the card's 50 kΩ DAT3 pull-up would then back-feed them. Mainline names CLDO3 as VCC-PC | [9] L1116-1160; [5] L929-938; [3] p12 note 3; [8] L222 | Settled by PIO_POW_VAL (0x0348) bit 2 with ALDO1 on and off: needs a device check (only after the source avenues are reported exhausted) |

## Assumptions removed
- "TF2 works since bench 2" and "bench 5 had five timeouts at 1-4 s": no raw log staged for benches 1-5; unverified (project note only). Raw bench 8/9 evidence replaces them.
- Stock user-space facts (partitions, mount script, BIOS locations, auto-format): unverified (project note only).
- "The mainline dtsi sets `mmc-ddr-3_3v` on all three controllers", "1 KB FIFO": not re-read; removed.
- ROCKNIX/Batocera patch details: leads only.
- "ReduxOS runs TF2 with whatever ALDO1 the bootloader left": still true by source [5] L918-925 (enable only, no set_voltage with `no-1-8-v`), but the value itself is unknown.

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| ALDO1 voltage | TF2 vqmmc | AXP717 REG 93 default is "System Reset / EFUSE" with no value [4] p60; stock DT sets a range only [1]; BSP never sets it [9]. **Exhausted.** Needs a device check (only after the source avenues above are reported exhausted) |
| What ALDO1 feeds | Back-feed risk (T6) | No schematic; stock names it only as `vqmmc`. **Exhausted:** stock DT, BSP, mainline DT |
| PE4 circuit and discharge time | T3 power cycle | Not in any primary source. **Exhausted:** stock DT, BSP |
| PE bank reset state and supply | PE4/PE22 before Linux | H616 manual has no PE registers [2]. Next: an H700 manual or datasheet (none found) |
| What drives PE4 high under stock | Stock power sequence | BSP kernel and u-boot read only `card-pwr-gpios` [9][10]. Next: disassemble the stock boot0/u-boot for writes to the PE data register |

## Sources
1. Stock DT rg34xxsp 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts
2. H616 User Manual V1.0: https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (SMHC p353-370; GPIO p694-758)
3. SD Physical Layer Simplified Specification Ver 9.10 (2023-12-01): https://www.sdcard.org/downloads/pls/
4. AXP717 Datasheet V1.2: https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf
5. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc/host/sunxi-mmc.c#L660 (5b: `drivers/pinctrl/sunxi/pinctrl-sun50i-h616.c`, PC and PE/PF pin tables, same pin)
6. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` (6b: `kernel/patches/0013-mmc-sunxi-mmc-Mask-DATA0-when-updating-the-clock-on-.patch`)
7. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L338
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L208
9. Allwinner BSP Linux 4.9 `drivers/mmc/host/sunxi-mmc.c`, branch `orange-pi-4.9-sun50iw9`: https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/mmc/host/sunxi-mmc.c
10. Allwinner BSP u-boot 2018.05 `board/sunxi/board_helper.c`, branch `v2018.05-sun50iw9`: https://github.com/orangepi-xunlong/u-boot-orangepi/blob/v2018.05-sun50iw9/board/sunxi/board_helper.c#L560
11. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc/core/core.c#L2283, `drivers/mmc/core/slot-gpio.c#L90`, `drivers/mmc/core/host.c#L315`
12. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/regulator/fixed.c#L191 and `drivers/regulator/core.c#L1689`
13. u-boot v2026.10 `drivers/mmc/sunxi_mmc.c#L725`: https://github.com/u-boot/u-boot/blob/v2026.10/drivers/mmc/sunxi_mmc.c#L725
14. Raw bench 8 SSH log `reduxos-bench8-ssh.log` (owner's bench uploads)
15. Raw bench 9 SSH log `reduxos-bench9-ssh.log` (15b: raw bench 8 UART log `reduxos-bench8-uart.log`)
16. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L725
17. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/AGENTS.md (Hard rules)
18. Raw bench 6 serial log `reduxos-bench6-serial.log` (u-boot banner)
