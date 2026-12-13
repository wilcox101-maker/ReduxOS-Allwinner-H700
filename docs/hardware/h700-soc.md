# Allwinner H700 SoC: RG34XX-SP hardware reference

> Last checked 2026-12-13 (round 2). Tags: [D] source, [V] device, [I] inference.

## Summary
- The H700 is an H616-family SoC: 4x Cortex-A53, Mali-G31, 32-bit DRAM bus. It reports the same chip ID as the H616
  (0x1823) [V] [14]. Stock calls it `sun50iw9` / `sun50iw9p1`; mainline boards say `allwinner,sun50i-h700` and include
  `sun50i-h616.dtsi` [D] [1][2][3].
- CPU: one rail (AXP717 DCDC1), per-chip OPPs picked by a 16-bit speed fuse (SID + 0x200). The owner's unit runs stock bin
  **b1** (9 steps, 480-1512 MHz) [V] [12], so its fuse is 0x6C00 or 0x7C00; SoC revision is 2 [V] [14].
- GPU: Panfrost on DCDC2, a rail shared with the system logic. Stock boot0 sets DCDC2 to **940 mV** on fuses 0x5000, 0x6C00,
  0x7400, 0x7C00 (the owner's chip is one of them) and 960 mV on all others; the stock kernel never changes it [D] [28][5].
  ReduxOS runs 420-600 MHz at a fixed 0.94 V [D] [17].
- DRAM: owner's unit is 2 GiB LPDDR4 @ 672 MHz [V] [14]. V1.0.6 boot0 picks DRAM params from straps PH6/PH7/PH8/PH10 [D] [7].
- Thermal: four sensors (GPU, VE, CPU, DDR) [D] [19] 3.10. Stock CPU critical trip is **115 C** and must never change;
  ReduxOS restores it [D] [3][17], and the GPU/VE/DDR zones run without trips on the device [V] [14].
- **Settled: the owner's chip is grade `speed5` (fuse 0x6C00)** [V]. ROCKNIX on this unit (bench 8b) listed
  `480000 720000 1008000 1104000 1200000 1320000 1416000`: no 936 MHz, which every other grade that has 1008 MHz offers
  (`opp-supported-hw = <0x0d>`, speed0/2/3). So mainline and ReduxOS run this chip **below stock voltage at 1008, 1104,
  1200 and 1416 MHz** (table below), against the rule "never undervolt relative to stock". No code is changed by this page.

## Datasheets and primary sources
- **Allwinner H616 User Manual V1.0** (official, 831 pages), read from the mirror at scs.stanford.edu [19]. Sections cited:
  2.2.1-2.2.3 (features), 3.3.3.6 (PLL gating), 3.4 (BROM, FEL), 3.5.4.1 (VER_REG), 3.10 (THS), 9.6 (Port Controller),
  9.6.5.61-63 (PIO power mode).
- Allwinner H616 Datasheet V1.0 (official, pinout, power pins): **not read.** linux-sunxi.org (both image paths),
  dl.linux-sunxi.org and the Wayback Machine all failed on 2026-12-13 (HTTP 521 / connection reset).
- Allwinner H700 product brief (official, no version), as summarised in [8].
- Stock firmware: vendor DT and kernel config of firmware `rg34xxsp-fw-sd_202505` [3][4]; stock boot0 binaries (2025 and
  V1.0.6), disassembled for this page [28]; desk RE by the H700 research repo [5][6][7][10][11].
- Mainline Linux at the ReduxOS pin `97d73c8` [1][2][9][15][16]; TF-A v2.14.0 [20]; AXP717 datasheet V1.2 (official) [21].

## Wiring and pins

| Signal / rail | SoC side | Stock | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| vdd-cpu | CPU cluster | DCDC1, `cpu-supply` on cpu@0, 0.50-1.54 V; boot0 sets **1100 mV** | DCDC1 "vdd-cpu" 0.90-1.16 V, `cpu-supply` on cpu0 | [D] [3][11][28][2] |
| vdd-gpu-sys | GPU + system logic | DCDC2, no consumer in the kernel DT; boot0 sets **940 or 960 mV** by fuse | DCDC2 "vdd-gpu-sys" fixed 0.94 V, `mali-supply` | [D] [5][28][2] |
| vdd-dram | DRAM | DCDC3, ramped by boot0 in 50 mV steps (`DRAM_VCC set to %d mv`) | DCDC3 "vdd-dram" fixed 1.10 V | [D] [28][2] |
| vcc-pll | PLLs | BLDO2 1.8 V (`power_sply`) | BLDO2 "vcc-pll" 1.8 V | [D] [11][2] |
| vdd-cpus | R-domain | CPUSLDO always-on | CPUSLDO 0.90 V always-on | [D] [11][2] |
| vcc-pa/pc/pe/pf/ph/pi | GPIO banks A, C, E, F, H, I | no `vcc-pX-supply` in stock pinctrl | CLDO3 "vcc-io" 3.3 V | [D] [3][2] |
| vcc-pg | GPIO bank G (Wi-Fi SDIO, BT UART) | none | ALDO4 "avcc" 1.8 V | [D] [2] |
| vcc-pd | GPIO bank D (LCD) | none | **not set**: "supply vcc-pd not found, using dummy regulator" | [V] [14] |
| vcc-pl | R_PIO bank L (R_I2C to the PMIC) | named only on the disabled `s_cir` node (3.3 V) | **not set**: "supply vcc-pl not found, using dummy regulator" | [D] [3] [V] [14] |
| Speed fuse | SID 0x03006000 + 0x200, 16 bit | `speed@00` cell; also read by boot0 | `cpu_speed_grade` cell | [D] [3][1][28] |
| THS calibration | SID + 0x214, 8 bytes | `calib@14` | `ths_calibration` | [D] [3][1] |
| DRAM straps | PH6, PH7, PH8, PH10 (pull-up inputs) | read by V1.0.6 boot0 | not used (one SPL per DRAM type) | [D] [7] |

**Bank power modes.** The H616 manual lists only four power-mode bits in `PIO_POW_MOD_SEL` (0x0340): bit 2 PC, bit 6 PG,
bit 8 PI, and bit 12 for "VCC-IO & PH & PF" together (0 = 3.3 V, 1 = 1.8 V) [D] [19] 9.6.5.61. Mainline sets `BIT(bank)`
per regulator, so for PF (bit 5) and PH (bit 7) it writes reserved bits and never touches bit 12 [D] [15]. With all of
those banks at 3.3 V the value is 0 either way, so this is harmless on this board [I]. PG at 1.8 V sets bit 6, as the manual
wants [D].

**Bank set.** The H616 manual names six ports (PC, PF, PG, PH, PI, PL) [D] [19] 9.6.1. Mainline notes PA is "internally
connected to the AC200 part in the H616" [D] [15]. The RG34XX-SP uses PA (face buttons), PD (LCD) and PE (keys, lid, TF2)
[D] [11]. So the H700 package brings out more banks than the H616 package [I]. The H700 brief gives TFBGA-421 [D] [8].

**PC bank and ALDO1.** Upstream review (Andre Przywara, 2024-04-14) suggested ALDO1 feeds `vcc-pc-supply`, since TF2 sits on
PC pins with `vqmmc` = ALDO1; the series kept CLDO3 for PC [D] [29]. Stock also gives TF2 `vqmmc` = ALDO1 [D] [11]. So which
rail powers bank PC is still open.

## How the stock firmware drives it

**Identity.** Root `model = "sun50iw9"`, `compatible = "allwinner,h616", "arm,sun50iw9p1"` [D] [3] (lines 11-12). TF-A
prints "Detected Allwinner H616 SoC (1823)"; mainline logs `SMCCC: SOC_ID: ID = jep106:091e:1823 Revision = 0x00000002`
[V] [14]. The manual documents VER_REG (syscon + 0x24) bits 7:0 as reserved [D] [19] 3.5.4.1; TF-A returns those 8 bits as
the revision [D] [20], and stock's decoder reads the low 3 bits of the same register [D] [5].

**CPU.** Four `arm,cortex-a53` nodes share `opp_l_table` (`allwinner,sun50i-operating-points`, nvmem cell `speed`) [D] [3]
(line 5145), 38 entries for every bin [D] [11]. The BSP decoder turns the fuse into a mask (0x1, 0x2, 0x8) or a voltage
suffix (a1, b0/b1, c0/c1/c2) [D] [5][6]. Default governor `performance` [D] [4]; stock userspace switches to
`interactive` before each game [D] [10]. One PSCI idle state [D] [11]. Thermal default governor: power allocator [D] [4].

| Bin | Steps (MHz @ mV) [D] [5] |
|---|---|
| b1 (fuse 0x6C00 or 0x7C00, rev != 0) | 480, 720, 936 @ 900; 1008 @ 950; 1104 @ 1000; 1200 @ 1050; 1320 @ 1100; 1416 @ 1150; 1512 @ 1160 |
| mask 0x8 (fallback) | 480, 600 @ 900; 792 @ 940; 1008 @ 1020; 1200 @ 1100; 1296 @ 1120 |
| a1 / 0x1 / 0x2 / c0-c2 | see [5] section 2 |

On stock the owner's unit lists exactly the b1 steps [V] [12] (Redux `hardware-map.md` says the same). Revision 2 [V] [14]
fits b1 (rev != 0) [I].

**boot0 voltages** (desk disassembly of both stock boot0s for this page) [D] [28]:
- boot0 probes PMICs on R_I2C; AXP2202 (= AXP717) is found at address 0x34 when register 0x0E reads 2, and prints
  `PMU: AXP2202`.
- It then reads the speed fuse at 0x03006200 and calls two setters: **DCDC1 = 1100 mV**, and **DCDC2 = 940 mV** if the fuse is
  0x5000, 0x6C00, 0x7400 or 0x7C00, else 960 mV. The 2025 boot0 has the same code without 0x7C00 (so 960 mV there), matching
  the 2025 kernel's different 0x7C00 decode [D] [5].
- DCDC3 is ramped in 50 mV steps to the DRAM voltage.
- u-boot's `power_sply` sets no DCDC2 voltage, and the kernel DT gives DCDC2 no consumer [D] [5]. The AXP717 resets DCDC2 to
  a factory (eFuse) value [D] [21] 6.15.2.71. So on stock DCDC2 most likely stays at boot0's value [I]: **940 mV on the owner's
  chip**, whichever of the two fuses it has. Stock's 648 MHz GPU OPP says 960 mV, but on this chip it then runs at 940 mV [I].

**GPU.** `gpu@0x01800000`, `arm,mali-midgard`, blob `mali_kbase` r20p0; v1 `operating-points` 648 @ 960 mV, 600/552/504/456/420
@ 900 mV; `dvfs_status = 1`; no supply [D] [3][5]. The manual says only "G31" (GLES 3.2, Vulkan 1.1, OpenCL 2.0) [D] [19]
2.2.2. Panfrost on the device: `mali-g31 id 0x7093`, `shader_present=0x1`, probe clock 432 MHz [V] [14]. So it reports one
shader core, while the H700 brief says MP2 [D] [8] (the mismatch is not explained by any source read).

**DRAM.** The H616 supports 32-bit DDR4/DDR3/DDR3L/LPDDR3/LPDDR4, up to 4 GB [D] [19] 2.2.3.2. The reference DT is from
firmware 202505 [D] [3]. Its `/dram` says `dram_type = 8` (LPDDR4), 672 MHz, `tpr11/12 = 0` (line 5455). Its
`dram_select_para` has `select_mode = 0` and only `select_gpio2` = PH9 (line 4502). That matches the 2025 boot0, which has
selection off [D] [7]. V1.0.6 changes it to mode 1 with PH6, PH7, PH8, PH10 [D] [30]. In V1.0.6 boot0, PH6 is bit 0, PH7 bit 1,
PH8 bit 2 and PH10 bit 3. Index 15 = LPDDR4 @ 672, 14 = LPDDR3 @ 672, 0 = built-in LPDDR3 block, 1-13 = DDR3 placeholders
[D] [7]. The 2025 values (PH9, mode 0) are left over from Allwinner's SDK [I]. Orange Pi's H616 SDK `sys_config` has the same
section, with mode 0 [D] [31].

**Thermal.** `thermal_sensor` at 0x05070400 [D] [3] (line 4069); sensor 0 GPU, 1 VE, 2 CPU, 3 DDR; accuracy +-3 C from
0 to 100 C [D] [19] 3.10.1. CPU zone: passive 60 and 70 C, **critical 115 C**, IPA `sustainable-power 1000`, cooling maps on
CPU and GPU at 70 C. GPU zone: no trips. VE and DDR: no trips, no polling [D] [3][11]. Stock heat run on the owner's unit:
CPU zone 53.5 -> 64.9 C in 10 min under 4 busy loops [V] [12].

**Clocks.** The bootloader-only `clock` node sets pll4 300, pll6 600, pll8 360, pll9 297 and pll10 264 MHz [D] [3]. These are
byte-for-byte the Orange Pi Zero 2 H616 SDK values [D] [31], so they are SDK defaults. Allwinner's BSP u-boot names
pll4 = VE (0x058), pll6 = PERIPH0 (0x020), pll9 = "hsic" (0x070) and pll10 = DE (0x060) [D] [32]. It has no `pll8`.

## How other projects handle it

| Project | CPU | GPU | Thermal / clocks |
|---|---|---|---|
| Mainline (pin `97d73c8`) | `sun50i-h616-cpu-opp.dtsi`, grades `speed0`-`speed5`; H616 xlate: 0x2000/0x5D00/unknown -> 0; 0x2400/0x7400/0x2C00/0x7C00 -> 1 if rev <= 1, else 2; 0x5000/0x5400/0x6000 -> 3; 0x5C00 -> 4; 0x6C00 -> 5 [D] [9][16] | Panfrost, no OPP table; DCDC2 fixed 0.94 V, chosen in v3 of the RG35XX series when DCDC2 was "identified as the GPU supply" [D] [1][2][29] | trips 60/70/**110** CPU, 110 on GPU/VE/DDR; no cooling maps [D] [1] |
| ROCKNIX (`next` 19d2594, 2026-12-11) | `0200`: drop 1032, 1320 also for speed5, 1512 `turbo-mode`; `0210`: 480 is the suspend OPP [D] [22] | `0007`: stock table 420-600 @ 900, 648 @ 960 mV; DCDC2 range 0.90-0.96 V [D] [22] | carries the same three H616 clock fixes as ReduxOS (`0164`-`0166`) [D] [22] |
| ROCKNIX on the owner's unit | CPU steps 480-1416 listed; `vdd-cpu` 1.1 V idle [V] [13] | `vdd-gpu-sys` 0.9 V; GPU PLL lock warning each boot from `panfrost_devfreq_target` [V] [13] | trips 110/110/60/70/110/110 C [V] [13] |
| Batocera (`master` d40424c, 2026-12-11) | same `0200`/`0210`; default governor `performance` [D] [23] | same `0007` (identical diff) [D] [23] | same `0164`-`0166` [D] [23] |
| Knulli (`knulli-main` ab3a680, 2026-06-16) | vendor 4.9.170 kernel, so stock bins; `S02overclock` only caps `scaling_max_freq` (default 1512000) [D] [24] | Mali blob [D] [24] | stock BSP |
| muOS (`internal` f2665cd, 2026-12-13) | ships Anbernic's V1.0.6 kernel for the RG34XX-SP (`package/kernel.bin`: 4.9.170 #9, 2026-05-26), so stock bins; default governor `schedutil`; `max_freq_default` 1800000, `min_freq_default` 288000 [D] [33] | blob Mali; `gpu/max_default` 648000000 (stock top step), `max_freq_default` 816000000 [D] [33] | stock BSP |

muOS's 1.8 GHz, 288 MHz and 816 MHz values are not in any stock table; cpufreq and the Mali DVFS clamp requests to the table,
so they are presumably generic defaults [I].

## ReduxOS today
- DT chain: `sun50i-h700-anbernic-rg34xx-sp-redux.dts` includes upstream `rg35xx-sp` (-> `plus` -> `2024` -> `sun50i-h616.dtsi`
  + `sun50i-h616-cpu-opp.dtsi`), then the three Redux dtsi files [D] [17].
- CPU: [`sun50i-h700-redux-cpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-cpu-opp.dtsi) applies ROCKNIX's changes as
  overrides: delete 1032, `opp-supported-hw 0x3d` on 1320, `turbo-mode` on 1512 (boost stays off until userspace enables
  `/sys/devices/system/cpu/cpufreq/boost`), `opp-suspend` on 480 [D]. Patch
  [0005](../../kernel/patches/0005-dt-bindings-opp-sun50i-allow-turbo-mode-and-opp-susp.patch) lets the binding accept both.
- GPU: [`sun50i-h700-redux-gpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-gpu-opp.dtsi): 420/456/504/552/600 MHz at 940 mV,
  DCDC2 fixed 0.94 V, 648 MHz left out [D]. Panfrost GLES confirmed on device [V] [18]. Its condition for 648 MHz ("measure
  DCDC2 under the vendor firmware") is answered from source by the boot0 finding above: stock runs this chip's DCDC2 at 940 mV
  [I from [28]].
- Thermal: [`sun50i-h700-redux-thermal.dtsi`](../../kernel/dts/sun50i-h700-redux-thermal.dtsi) sets `cpu_critical` to 115000
  and deletes the GPU/VE/DDR trips [D]. On the device: "No trip points found" for sensors 0, 1 and 3 [V] [14]. The base layer
  adds Jernej Skrabec's CPU cooling map (patchwork 1202209), so the 60/70 C trips throttle [D] [25].
- Clocks: patches [0010](../../kernel/patches/0010-clk-sunxi-ng-h616-register-CPU-PLL-notifier-before-m.patch) (CPU PLL
  notifier before mux notifier; fixes hangs on frequent cpufreq changes),
  [0011](../../kernel/patches/0011-clk-sunxi-ng-h616-Gate-the-PLLs-with-their-output-en.patch) (gate PLLs with output-enable
  bit 27, not enable bit 31) and
  [0012](../../kernel/patches/0012-clk-sunxi-ng-h616-Register-GPU-PLL-notifier-before-m.patch) (same order fix for the GPU PLL).
  All three were accepted upstream by the sunxi maintainer [D]. 0011 follows the manual: "it is recommended to turn off PLL by
  configuring the PLL_OUTPUT_EN bit ... instead of writing 0 to the enable bit" [D] [19] 3.3.3.6. Bench 8 row A5: no PLL/clk
  errors [V] [13].
- Boot chain: TF-A v2.14.0 BL31 (`PLAT=sun50i_h616`) plus u-boot v2026.10 SPL, one binary per DRAM type, from
  `anbernic_rg35xx_h700_defconfig` (LPDDR4 @ 672 MHz, DCDC3 1.10 V) and
  [`uboot/config/rg34xxsp.config`](../../uboot/config/rg34xxsp.config), plus
  [`lpddr3.config`](../../uboot/config/lpddr3.config) for LPDDR3 [D]. Build: [build.md](../build.md). The BROM boots from SD/eMMC,
  NAND or SPI by GPIO or eFuse select, and enters USB FEL when the FEL pin is low or no media boots [D] [19] 3.4, 3.5.4.1.
  ReduxOS loads its SPL from card slot 1 at 8 KiB; first runs were by FEL, in RAM only [D] [26][27]. On the owner's unit:
  SPL `DRAM: 2048 MiB`, BL31 v2.14.0 [V] [14].

### CPU voltages on the owner's chip: stock b1 vs mainline (mV)
| MHz | Stock b1 [V]+[D] | Mainline speed5 (fuse 0x6C00): **this unit** [V] | Mainline speed2 (fuse 0x7C00, rev 2): ruled out |
|---|---|---|---|
| 936 | 900 | not offered | 900 |
| 1008 | 950 | **900** | 950 |
| 1104 | 1000 | **950** | 1000 |
| 1200 | 1050 | **1020** | 1050 |
| 1320 | 1100 | 1100 | 1100 |
| 1416 | 1150 | **1100** | **1100** |
| 1512 | 1160 | 1160 (boost) | not offered |

Bold = below stock [D] [5][9]. Revision 2 sends 0x7C00 to `speed2`, not `speed1` [D] [16] + [V] [14]. ROCKNIX listing 1416 as
a non-boost step on this unit agrees with both remaining grades [I from [V] [13]]. The H700 research rule is "never undervolt
relative to stock"; the cpu-opp dtsi already says 1416 must be raised to the vendor voltage unless a stress test passes [D] [17].

## Unknowns

| Unknown | Why it matters | How to settle it (sources only) |
|---|---|---|
| Owner's fuse | Decides if 1008-1200 MHz also run below stock under mainline | **Closed** [V]: ROCKNIX `scaling_available_frequencies` on this unit (owner's saved bench 8b UART log, 2026-12-11) has no 936 MHz, so grade `speed5`, fuse 0x6C00 (upstream `sun50i-h616-cpu-opp.dtsi` at the pin: 936 is `0x0d`, speed0/2/3 only) |
| DCDC2 value under stock | Basis for the 648 MHz decision and our fixed rail | **Closed from source** (boot0 disassembly, [28]): 940 mV for the owner's fuse range. Left: stock u-boot binary (not on disk) for any later DCDC2 write; [5] already found no `dcdc2_vol` key |
| Rail feeding bank PC (CLDO3 or ALDO1) and bank PL | Wrong I/O bias mode if a bank is really at 1.8 V | Exhausted: H616 manual (no board info), upstream review thread [29], stock DT [3]. Open: H616 datasheet pin/power tables (all hosts down), a teardown or schematic of any RG35XX-family board (none found in a web search) |
| H700 vs H616 package | Mainline treats H700 as H616 | **Mostly closed**: same chip ID [V] [14], H700 brings out PA/PD/PE [D]. Open: an official H700 datasheet (none found; only the brief [8]) |
| GPU core count (`shader_present=0x1` vs "MP2") | Performance expectations | Exhausted: H616 manual (says only "G31") [19]. Open: Panfrost/Mesa notes on H616 (lore.kernel.org panfrost H616 enablement thread) |
| `pll8` (360 MHz) | Completes the stock clock map | Exhausted: BSP u-boot CCM header [32], Orange Pi sys_config [31]. Open: the BSP kernel clk driver (`orangepi-xunlong` `orange-pi-4.9-sun50iw9` kernel, `drivers/clk/sunxi`) |
| `dram_select_para` difference | Which copy the firmware trusts | **Closed**: two firmware versions; 202505 = mode 0 (PH9 is an SDK leftover), V1.0.6 = mode 1 (PH6/7/8/10) [3][30][7] |
| muOS CPU/GPU handling | Completeness | **Closed** (row above, [33]) |

## Sources
1. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi (gpu L153, sid L254, ths L768, thermal-zones L1084, cpu_critical L1102)
2. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts (cpu0 L195, gpu L203, pio L220, dcdc1-3 L258-276)
3. `/home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/board.dts` (stock DT of firmware `rg34xxsp-fw-sd_202505`, decompiled)
4. `/home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/kernel.config` (L572, L594, L2163)
5. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-cpu-bin-decoder-and-dcdc2.md
6. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g2-cpu-grades.md
7. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r3-v106-boot0-dram-sets.md
8. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/h700-brief-and-mainline-boot-2024.md (H700 brief: https://www.allwinnertech.com/uploads/pdf/2021070513595227.pdf)
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616-cpu-opp.dtsi
10. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md (`cpu_setting.sh`)
11. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md (tables 1-4, 10-12)
12. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-16-owner-hw-result-f5-steps-1-2.md (row 1, heat run); also `docs/hardware-map.md` L13-15
13. Bench 8 results, parts A and B (ROCKNIX on the owner's unit), `reduxos-bench/bench8-results.md`, 2026-12-11; summary in [status.md](../status.md)
14. Bench 1 UART log of ReduxOS R33 on the owner's unit, 2026-11-30 (`redux-work/Claude Files/bench1-uart-r33.log`: SPL/BL31 lines 3-16, SOC_ID line 228, `vcc-pl` line 245, thermal lines 258-260, `vcc-pd` line 458, Panfrost lines 476-481); bench 2 in [status.md](../status.md); 2 GB LPDDR4 per the owner (H700 research Q10/Q11, [26])
15. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L928 (supply name), L774 (POW_MODE_CTL); `pinctrl-sun50i-h616.c` L18 (PA/AC200), L879
16. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/cpufreq/sun50i-cpufreq-nvmem.c#L82 (rev test L95)
17. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` and the `sun50i-h700-redux-{cpu-opp,gpu-opp,thermal}.dtsi` files
18. [status.md](../status.md), Milestones (Panfrost GLES confirmed, bench 3)
19. Allwinner H616 User Manual V1.0, mirror https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (original https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf, unreachable 2026-12-13): 2.2.1-2.2.3 p12-13, 3.3.3.6 p52, 3.4 p125, 3.5.4.1 p134, 3.10 p193, 9.6 p689, 9.6.5.61-63 p757-758
20. https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/common/sunxi_common.c#L182 and `include/sunxi_def.h` L23
21. AXP717 Datasheet V1.2, https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf, Table 6-2 and section 6.15.2.71 (REG 84)
22. https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700/patches/linux (`0007-rg35xx-add-GPU-opp.patch`, `0200-h700-update-opps.patch`, `0210-...`, `0164`-`0166`)
23. https://github.com/batocera-linux/batocera.linux/tree/d40424cb744e618d03e890284c3802feeca4823f/board/batocera/allwinner/h700 (`linux_patches/`, `linux-sun50i-h700.config`)
24. https://github.com/knulli-cfw/distribution/tree/ab3a6809286b3cff1648fb8c96a0200bc869beb6/board/batocera/allwinner/h700 (`linux-sunxi64-legacy.config`, `fsoverlay/etc/init.d/S02overclock`)
25. ReduxOS `kernel/upstream/base-layer.txt` (series 1202209)
26. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r1-boot-chain.md
27. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r2-fel-test-kit.md
28. Stock boot0 binaries (V1.0.6 at 8 KiB and 2025 at 8 KiB, extracted read-only for R3), `redux-work/Claude Files/h700-ubuntu-research/r3-raw/`; Thumb disassembly (capstone 5.0.7, load address 0x20000) for this page. V1.0.6: fuse/voltage code 0x22266-0x222ae (`movw r0, #0x44c` then `0x3ac + 0x14`); dispatchers 0x2a118 and 0x2a144; AXP2202 setters 0x2a570 (`dcdc1`) and 0x2a580 (`dcdc2`); probe 0x2a5b4; DCDC3 ramp 0x2a804. 2025: same code at 0x2224e-0x22288
29. Upstream RG35XX series review, https://lore.kernel.org/all/20240414083347.131724-2-ryan@testtoast.com/T/ (v1, 2024-04-14) and https://lore.kernel.org/all/2190536.Icojqenx9y@jernej-laptop/T/ (v5 changelog)
30. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-12-claude-message-stock-v106-diff.md (V1.0.6 DTB diff)
31. https://github.com/orangepi-xunlong/orangepi-build/blob/7f24222b928eab94780f2af03289ce527e07241e/external/packages/pack-uboot/sun50iw9/bin/sys_config/sys_config_orangepizero2.fex (`[clock]` L189, `[dram_select_para]` L209)
32. https://github.com/orangepi-xunlong/u-boot-orangepi/blob/273096252caa7682773f9be91930c84dc91bf5ed/arch/arm/include/asm/arch-sunxi/clock_sun50iw9.h (L13-33, branch v2018.05-sun50iw9)
33. https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp (`config/cpu/*`, `config/gpu/*`, `package/kernel.bin`); `device/common/config/cpu/default`
