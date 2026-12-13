# Allwinner H700 SoC: RG34XX-SP hardware reference

> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- The H700 is an H616-family SoC: 4x Cortex-A53, Mali-G31 MP2, 32-bit DRAM bus. Stock calls it `sun50iw9` / `sun50iw9p1`;
  mainline boards say `allwinner,sun50i-h700` and include `sun50i-h616.dtsi` [D] [1][2][9].
- CPU: one rail (AXP717 DCDC1), per-chip OPPs picked by a 16-bit speed fuse (SID + 0x200). On stock the owner's unit lists
  480/720/936/1008/1104/1200/1320/1416/1512 MHz, which is exactly stock bin **b1** [V][D] [12][5].
- GPU: Panfrost on DCDC2, a rail shared with the system logic. ReduxOS runs 420-600 MHz at a fixed 0.94 V; stock's 648 MHz is
  left out [D] [17].
- DRAM: owner's unit is 2 GiB LPDDR4 @ 672 MHz [V] [13][14]. Stock boot0 picks DRAM params from straps PH6/PH7/PH8/PH10 [D] [7].
- Thermal: four sensors (GPU, VE, CPU, DDR). Stock CPU critical trip is **115 C** and must never change; ReduxOS restores it [D] [3][18].
- Top unknown: the owner's exact fuse value. If it is 0x6C00 (mainline `speed5`), mainline's table runs **below stock
  voltage** at 1008/1104/1200/1416 MHz on this chip [I from [V] + [D]] (see CPU table).

## Datasheets and primary sources
- Allwinner H616 Datasheet V1.0 and User Manual V1.0 (official, hosted by linux-sunxi, listed in the kernel's `sunxi.rst`) [19].
  **Not read for this page:** linux-sunxi.org returned HTTP 521 and the Wayback copy reset (2026-12-13). Section numbers below
  come only from upstream patches that cite the manual (patch 0011 cites "3.3.3.6").
- Allwinner H700 product brief (official, no version) as summarised in [8].
- Stock vendor DT, decompiled (`reference/stock-202505/board.dts`) [3]; stock kernel config [4].
- Desk RE of stock firmware by the H700 research repo: [5][6][7][10][11].
- Mainline Linux at the ReduxOS pin `97d73c8` [1][2][9][15][16]; TF-A v2.14.0 [20]; AXP717 datasheet V1.2 (official) [21].

## Wiring and pins

| Signal / rail | SoC side | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| vdd-cpu | CPU cluster | DCDC1, `cpu-supply` on cpu@0, 0.50-1.54 V | DCDC1 "vdd-cpu" 0.90-1.16 V, `cpu-supply` on cpu0 | [D] [3][11][2] |
| vdd-gpu-sys | GPU + system logic | DCDC2 always-on, **no consumer** (Mali has no supply); standby calls it `vdd-sys` | DCDC2 "vdd-gpu-sys" fixed 0.94 V, `mali-supply` | [D] [5][2] |
| vdd-dram | DRAM | DCDC3 0.50-1.84 V | DCDC3 "vdd-dram" fixed 1.10 V | [D] [11][2] |
| vcc-pll | PLLs | BLDO2 1.8 V (bootloader `power_sply`) | BLDO2 "vcc-pll" 1.8 V | [D] [11][2] |
| vdd-cpus (CPUS domain) | R-domain | CPUSLDO always-on | CPUSLDO 0.90 V always-on | [D] [11][2] |
| vcc-pa/pc/pe/pf/ph/pi | GPIO banks A, C, E, F, H, I | no `vcc-pX-supply` (stock pinctrl takes none) | CLDO3 "vcc-io" 3.3 V | [D] [3][2] |
| vcc-pg | GPIO bank G (Wi-Fi SDIO, BT UART) | none | ALDO4 "avcc" 1.8 V | [D] [2] |
| vcc-pl | R_PIO bank L (R_I2C to PMIC) | named only on disabled `s_cir` (3.3 V) | **not set** on `r_pio` | [D] [3][2] |
| Speed fuse | SID 0x03006000 + 0x200, 16 bit | `speed@00` cell | `cpu_speed_grade` cell | [D] [3][1] |
| THS calibration | SID + 0x214, 8 bytes | `calib@14` | `ths_calibration` | [D] [3][1] |
| DRAM straps | PH6, PH7, PH8, PH10 (pull-up inputs) | read by boot0 only | not used (one SPL per DRAM type) | [D] [7] |

How mainline uses `vcc-pX-supply`: the H616 pinctrl uses `BIAS_VOLTAGE_PIO_POW_MODE_CTL`. For each bank it reads the regulator
voltage and sets the bank's power-mode bit to 1.8 V mode when the rail is at or below 1.8 V [D] [15]. So bank G runs in 1.8 V mode
and the others in 3.3 V mode.

## How the stock firmware drives it

**Identity.** Root `model = "sun50iw9"`, `compatible = "allwinner,h616", "arm,sun50iw9p1"`; pinctrl, SID and THS are all
`sun50iw9p1-*` [D] [3] (lines 11-12, 1155, 5544, 4070). Stock kernel is 4.9.170 [D] [6].

**CPU.** Four `arm,cortex-a53` nodes share `opp_l_table` (`allwinner,sun50i-operating-points`, nvmem cell `speed`) [D] [3]
(line 5145). The table has 38 entries covering every bin [D] [11]. The BSP decoder turns the fuse into a mask (0x1, 0x2, 0x8)
or a voltage-name suffix (a1, b0/b1, c0/c1/c2); b and c suffixes also use the chip revision [D] [5][6]. Default governor is
`performance` [D] [4]; stock userspace switches to `interactive` before each game [D] [10]. CPU idle: one PSCI state, param
0x10000 [D] [11]. Thermal governor default is the power allocator (IPA) [D] [4].

Stock bins relevant here (MHz @ mV) [D] [5]:

| Bin | Steps |
|---|---|
| b1 (fuse 0x6C00 or 0x7C00, rev != 0) | 480, 720, 936 @ 900; 1008 @ 950; 1104 @ 1000; 1200 @ 1050; 1320 @ 1100; 1416 @ 1150; 1512 @ 1160 |
| mask 0x8 (fallback) | 480, 600 @ 900; 792 @ 940; 1008 @ 1020; 1200 @ 1100; 1296 @ 1120 |
| a1 / mask 0x1 / mask 0x2 / c0-c2 | see [5] section 2 |

The owner's unit on stock: `scaling_available_frequencies` = 480 720 936 1008 1104 1200 1320 1416 1512 [V] [12]. Only b1 has
that step list [I from [5]]. So the fuse is 0x6C00 or 0x7C00 with revision != 0.

**GPU.** `gpu@0x01800000`, `arm,mali-midgard`, blob `mali_kbase` r20p0; v1 `operating-points` 648 @ 960 mV, 600/552/504/456/420
@ 900 mV; `dvfs_status = 1`; no supply [D] [3][5]. With no supply, stock GPU DVFS most likely changes the clock only and DCDC2
stays at its boot value [I] [5]. The DCDC2 power-on default is factory-set ("EFUSE" reset value, REG 0x84) [D] [21] section 6.15.2.71;
u-boot sets only `dcdc2_mode = 1`, no voltage [D] [5].

**DRAM.** Kernel DT `/dram`: `dram_type = 8` (LPDDR4), `dram_clk = 672`, `tpr6 0x40808080`, `tpr10 0x402F6633`,
`tpr11/12 = 0` [D] [3] (line 5455). That matches V1.0.6 boot0 set 15 [D] [7]. V1.0.6 boot0 runs Allwinner's `DRAM.ext` in
strap mode: PH6 = bit 0, PH7 = bit 1, PH8 = bit 2, PH10 = bit 3, pull-ups. Index 15 = LPDDR4 @ 672, 14 = LPDDR3 @ 672,
0 = built-in LPDDR3 block, 1-13 = unedited DDR3 placeholders [D] [7]. The 2025 boot0 has the mechanism off and always uses
LPDDR4 [D] [7]. Note: the kernel DT copy on disk shows `dram_select_para` with `select_mode = 0` and only `select_gpio2` set
(PH9) [D] [3] (line 4502); boot0's own table is what counts. The stock DT also has `dramfreq` (DRAM DVFS) enabled [D] [3].

**Thermal.** `thermal_sensor` at 0x05070400, sensor 0 = GPU, 1 = VE, 2 = CPU, 3 = DDR [D] [3] (line 4069). CPU zone: passive
60 and 70 C, **critical 115 C**, polling 500/1000 ms, IPA `sustainable-power 1000`, cooling maps on CPU and GPU at 70 C.
GPU zone: no trips (`sustainable-power 1100`). VE and DDR: no trips, no polling [D] [3][11]. On the owner's unit under
4 busy loops the CPU zone climbed 53.5 -> 64.9 C in 10 min [V] [12].

**Clocks.** Bootloader `clock` node: pll4 300, pll6 600, pll8 360, pll9 297, pll10 264 (MHz) [D] [3]. Which PLL each number
names is not decoded.

## How other projects handle it

| Project | CPU | GPU | Thermal / clocks |
|---|---|---|---|
| Mainline (pin `97d73c8`) | `sun50i-h616-cpu-opp.dtsi`, six grades `speed0`-`speed5`; H616 xlate maps fuse 0x2000/0x5D00/unknown -> 0, 0x2400/0x7400/0x2C00/0x7C00 -> 1 (rev <= 1) or 2, 0x5000/0x5400/0x6000 -> 3, 0x5C00 -> 4, 0x6C00 -> 5 [D] [9][16] | Panfrost, `sun50i-h616-mali`, no OPP table, DCDC2 fixed 0.94 V [D] [1][2] | trips 60/70/**110** CPU, 110 on GPU/VE/DDR, no cooling maps [D] [1] |
| ROCKNIX (`next` 19d2594, 2026-12-11) | `0200`: drop 1032, 1320 also for speed5, 1512 `turbo-mode`; `0210`: 480 is the suspend OPP [D] [22] | `0007`: stock table 420-600 @ 900 mV, 648 @ 960 mV; DCDC2 range 0.90-0.96 V [D] [22] | carries the same H616 clock fixes as ReduxOS (`0164`-`0166`) [D] [22] |
| ROCKNIX on the owner's unit | CPU steps 480-1416 listed; `vdd-cpu` 1.1 V idle [V] [13] | `vdd-gpu-sys` 0.9 V; GPU PLL lock warning each boot from `panfrost_devfreq_target` [V] [13] | trips 110/110/60/70/110/110 C [V] [13] |
| Batocera (`master` d40424c, 2026-12-11) | same `0200`/`0210` as ROCKNIX; default governor `performance` [D] [23] | same `0007` (byte-identical diff) [D] [23] | same `0164`-`0166` [D] [23] |
| Knulli (`knulli-main` ab3a680, 2026-06-16) | vendor BSP kernel 4.9.170 (`linux-sunxi64-legacy.config`), so the stock decoder and bins; `S02overclock` only caps `scaling_max_freq` (default 1512000) [D] [24] | Mali blob (SDL `malifb` patches) [D] [24] | stock BSP |
| muOS | not checked this pass | | |

## ReduxOS today
- DT chain: `sun50i-h700-anbernic-rg34xx-sp-redux.dts` includes upstream `rg35xx-sp` (-> `plus` -> `2024` -> `sun50i-h616.dtsi`
  + `sun50i-h616-cpu-opp.dtsi`), then the three Redux dtsi files [D] [17].
- CPU: [`sun50i-h700-redux-cpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-cpu-opp.dtsi) applies ROCKNIX's changes as
  overrides: delete 1032, `opp-supported-hw 0x3d` on 1320, `turbo-mode` on 1512 (boost off until userspace enables
  `/sys/devices/system/cpu/cpufreq/boost`), `opp-suspend` on 480 [D]. Patch
  [0005](../../kernel/patches/0005-dt-bindings-opp-sun50i-allow-turbo-mode-and-opp-susp.patch) lets the binding accept both.
- GPU: [`sun50i-h700-redux-gpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-gpu-opp.dtsi): 420/456/504/552/600 MHz at 940 mV;
  DCDC2 stays fixed at 0.94 V; 648 MHz left out [D]. Panfrost GLES on Mali-G31 confirmed on device [V] [18].
- Thermal: [`sun50i-h700-redux-thermal.dtsi`](../../kernel/dts/sun50i-h700-redux-thermal.dtsi) sets `cpu_critical` to 115000
  and deletes the GPU/VE/DDR trips [D]. The base layer adds Jernej Skrabec's CPU cooling map (patchwork series 1202209), so the
  60/70 C trips throttle [D] [25].
- Clocks: patches [0010](../../kernel/patches/0010-clk-sunxi-ng-h616-register-CPU-PLL-notifier-before-m.patch) (CPU PLL
  notifier before mux notifier; fixes hangs on frequent cpufreq changes),
  [0011](../../kernel/patches/0011-clk-sunxi-ng-h616-Gate-the-PLLs-with-their-output-en.patch) (gate PLLs with output-enable
  bit 27, not enable bit 31, per manual 3.3.3.6) and
  [0012](../../kernel/patches/0012-clk-sunxi-ng-h616-Register-GPU-PLL-notifier-before-m.patch) (same order fix for the GPU PLL).
  All three are upstream-accepted by the sunxi maintainer [D]. Bench 8 row A5: no PLL/clk errors in dmesg [V] [13].
- DRAM / boot chain: TF-A v2.14.0 BL31 (`PLAT=sun50i_h616`) + u-boot v2026.10 SPL, one binary per DRAM type from
  `anbernic_rg35xx_h700_defconfig` (LPDDR4 @ 672 MHz, DCDC3 1.10 V) plus
  [`uboot/config/rg34xxsp.config`](../../uboot/config/rg34xxsp.config) and, for LPDDR3,
  [`lpddr3.config`](../../uboot/config/lpddr3.config) [D]; build steps in [build.md](../build.md). The BROM loads the SPL from
  card slot 1 at 8 KiB and falls back to USB FEL; first runs were by FEL, in RAM only [D] [26][27]. On the owner's unit:
  SPL `DRAM: 2048 MiB`, BL31 v2.14.0 [V] [14].
- Chip revision: mainline's grade uses SMCCC SOC_ID revision, which TF-A reads as the low 8 bits of SRAM-controller
  register syscon + 0x24 [D] [20]; stock reads the same controller's revision, low 3 bits [D] [5]. Same register [I].

### CPU voltages on the owner's chip: stock b1 vs mainline (mV)
| MHz | Stock b1 [V]+[D] | Mainline speed5 (if fuse 0x6C00) | Mainline speed2 (if 0x7C00, rev C+) |
|---|---|---|---|
| 1008 | 950 | **900** | 950 |
| 1104 | 1000 | **950** | 1000 |
| 1200 | 1050 | **1020** | 1050 |
| 1320 | 1100 | 1100 | 1100 |
| 1416 | 1150 | **1100** | **1100** |
| 1512 | 1160 | 1160 (boost) | not offered |

Bold = below stock. [D] [5][9]; which column applies is [I]. ROCKNIX listing 1416 as a non-boost step on this unit rules out
`speed1` and `speed4` [I from [V] [13]]. The H700 research rule is "never undervolt relative to stock"; the cpu-opp dtsi
already says 1416 must be raised to the vendor voltage unless a stress test passes [D] [17].

## Unknowns

| Unknown | Why it matters | How to settle it (sources only) |
|---|---|---|
| Owner's fuse: 0x6C00 or 0x7C00 | Picks the mainline grade, so whether 1008-1200 also run below stock | Exhausted: stock DT, decoder RE [5][6], Redux hw-results [12], ROCKNIX bench log [13]. Left: other Redux hw-result notes or UART logs that quote `vf versions` (grep the owner's saved stock logs). Otherwise needs a device check (only after the source avenues above are reported exhausted) |
| DCDC2 boot voltage on stock | Decides if 648 MHz (960 mV) is safe and what our fixed rail should be | Exhausted: kernel DT, u-boot `power_sply` [5], AXP717 datasheet (EFUSE default) [21]. Left: decode the AXP2202 setup in stock boot0 / u-boot binaries (Ghidra) |
| Supply of R_PIO bank L (`vcc-pl`) | Mainline leaves it unset; bias mode for R_I2C pins unknown | Left: H616 datasheet power pin table (site down), board photos/schematic of the RG35XX family, ROCKNIX/Batocera DTs (none set it) |
| H616 manual sections (THS, CCU 3.3.3.6, PIO power mode, DRAM) | This page cites them second-hand | Retry linux-sunxi.org or another mirror of [19] |
| H700 vs H616 die / package differences | Mainline treats H700 as H616; H700 brief lists TFBGA-421 [8] | Left: linux-sunxi H700 wiki page, chip-ID value in SPL logs of other H700 users [8] |
| Which PLL each stock `clock` pllN value sets | Explains stock bootloader clocks | Left: stock u-boot RE |
| Stock DT `dram_select_para` (mode 0, PH9) vs boot0 (mode 1, PH6/7/8/10) | Which copy the firmware trusts | Left: compare V1.0.6 DTB vs this copy; boot0 RE already says boot0 decides [7] |
| muOS CPU/GPU handling | Completeness | Left: muOS init scripts on GitHub |

## Sources
1. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi (gpu L153, sid L254, ths L768, thermal-zones L1084, cpu_critical L1102)
2. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts (cpu0 L195, gpu L203, pio L220, dcdc1-3 L258-276)
3. `/home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/board.dts` (stock vendor DT, decompiled)
4. `/home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/kernel.config` (L572, L594, L2163)
5. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-cpu-bin-decoder-and-dcdc2.md
6. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g2-cpu-grades.md
7. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r3-v106-boot0-dram-sets.md
8. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/h700-brief-and-mainline-boot-2024.md
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616-cpu-opp.dtsi
10. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md (`cpu_setting.sh`)
11. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md (tables 1, 4, 10-12)
12. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-16-owner-hw-result-f5-steps-1-2.md (row 1, heat run)
13. Bench 8 results, parts A and B (ROCKNIX on the owner's unit), `reduxos-bench/bench8-results.md`, 2026-12-11; summary in [status.md](../status.md)
14. [status.md](../status.md), Bench 2 (SPL `DRAM: 2048 MiB`, BL31 v2.14.0); 2 GB LPDDR4 per the owner (H700 research Q10/Q11, [26])
15. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L928 (supply name), L774 (POW_MODE_CTL); `pinctrl-sun50i-h616.c` L879
16. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/cpufreq/sun50i-cpufreq-nvmem.c#L82
17. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` and the `sun50i-h700-redux-{cpu-opp,gpu-opp,thermal}.dtsi` files
18. [status.md](../status.md), Milestones (Panfrost GLES confirmed, bench 3)
19. https://linux-sunxi.org/images/b/b9/H616_Datasheet_V1.0_cleaned.pdf and https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf (unreachable 2026-12-13)
20. https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/common/sunxi_common.c#L182 and `include/sunxi_def.h` L23
21. AXP717 Datasheet V1.2, https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf, Table 6-2 and section 6.15.2.71 (REG 84)
22. https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700/patches/linux (`0007-rg35xx-add-GPU-opp.patch`, `0200-h700-update-opps.patch`, `0210-...`, `0164`-`0166`)
23. https://github.com/batocera-linux/batocera.linux/tree/d40424cb744e618d03e890284c3802feeca4823f/board/batocera/allwinner/h700 (`linux_patches/`, `linux-sun50i-h700.config`)
24. https://github.com/knulli-cfw/distribution/tree/ab3a6809286b3cff1648fb8c96a0200bc869beb6/board/batocera/allwinner/h700 (`linux-sunxi64-legacy.config`, `fsoverlay/etc/init.d/S02overclock`)
25. ReduxOS `kernel/upstream/base-layer.txt` (series 1202209)
26. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r1-boot-chain.md
27. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r2-fel-test-kit.md
