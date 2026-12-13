# Allwinner H700 SoC: RG34XX-SP hardware reference

> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.

## Summary
- H616-family SoC: 4x Cortex-A53, "ARM G31 MP2" GPU, 32-bit DDR4/DDR3/DDR3L/LPDDR3/LPDDR4, TFBGA-421 [D] [2]. TF-A and
  the kernel see chip ID 0x1823, revision 2 [V] [13].
- **CPU grade settled: speed fuse 0x6C00** [V]+[D]. ROCKNIX on this unit listed `480000 720000 1008000 1104000 1200000
  1320000 1416000` [V] [12]. With ROCKNIX's OPP patch on the upstream table, only grade `speed5` gives that list, and
  the upstream driver maps only fuse 0x6C00 to `speed5` [D] [8][9][11].
- **Stock runs this fuse as bin `b1`** (disassembly of the stock V1.0.6 kernel, [5]). Mainline `speed5` runs **1008,
  1104, 1200 and 1416 MHz below the b1 voltages** and has no 936 MHz. The fix is five DT overrides (Solutions, S1).
- GPU: stock boot0 sets DCDC2 to **940 mV** for this fuse; the stock kernel has no GPU supply, so DCDC2 stays there [D] [6][4]
  [I]. ReduxOS's fixed 0.94 V matches; 648 MHz can return at 940 mV (S2).
- Thermal: stock throttles CPU **and GPU** at 70 C with the power allocator; ReduxOS throttles only the CPU (S3).
- Clocks: the three H616 PLL fixes in ReduxOS follow manual 3.3.3; the ROCKNIX PLL lock warning came from a build without
  them (S4). Top open item: the H616 datasheet (voltage limits) is still unreachable.

## Datasheets and primary sources
- **Allwinner H616 User Manual V1.0** (official), mirror [1]: 3.3.3.1-3.3.3.6 (PLL programming, p51-52), 3.3.5.6 (PLL_GPU0,
  p62), 2.2.6.7 and 3.10 (THS, p193). **H616 Datasheet V1.0** (official): not read; every host tried in rounds 1-3 failed.
- **Allwinner H700 product brief** (official, 4 pages), downloaded 2026-12-13 [2].
- **AXP717 Datasheet V1.2** (official, X-Powers) [3]: 6.6 (DVM), 6.15.2.69-70 (REG 82, REG 83).
- **Stock firmware**: vendor DT of `rg34xxsp-fw-sd_202505` [4]; stock kernel `4.9.170 #9` (2026-05-26, V1.0.6), the copy
  muOS ships for this device, disassembled for this page [5]; stock boot0 V1.0.6, disassembled for this page [6].
- **Upstream** at the ReduxOS pin `97d73c8` [8]-[10]; Jernej Skrabec's cooling-map patch [17]; TF-A v2.14.0 [16].
- **Raw device logs**: ROCKNIX bench 8b UART log [12]; ReduxOS bench 1 UART log [13]; ReduxOS bench 9 SSH log [14].

## Wiring and pins

| Rail / signal | Stock | Mainline / ReduxOS | Evidence |
|---|---|---|---|
| vdd-cpu (DCDC1) | `cpu-supply` on cpu@0, 0.50-1.54 V, ramp-delay 250; boot0 sets 1100 mV | `cpu-supply`, 0.90-1.16 V; driver ramp_delay 640 uV/us | [D] [4] L2582, [6], [10] L196, [9] axp20x L790 |
| vdd-gpu-sys (DCDC2) | no consumer in DT; boot0 sets 940 mV (fuse 0x5000/0x6C00/0x7400/0x7C00) else 960 mV | `mali-supply`, fixed 0.94 V | [D] [4] L2593, [6], [10] L203-270 |
| Speed fuse | SID 0x03006200, 16 bit, cell `speed` | `cpu_speed_grade` | [D] [4] L5145, [6] |
| THS calibration | `calibration` nvmem cell | `ths_calibration` | [D] [4] L4069 |
| GPIO bank supplies | none named | PA, PC, PE, PF, PH, PI = CLDO3; PG = ALDO4 | [D] [10] L221-227 |

DCDC1/2/3 step 10 mV from 0.5 to 1.2 V, then 20 mV to 1.54 V. DVM (on by default, REG 83 bit 7) moves one step per
15.625 us (REG 82 bit 0 = 0) or 31.25 us [D] [3] 6.6, 6.15.2.69-70. 10 mV per 15.625 us is 640 uV/us, the value the
mainline driver uses [D] [9]. A search of boot0's PMIC code for a REG 82 write found none [D] [6] (partial search).

## How the stock firmware drives it

**CPU bin decode** (stock V1.0.6 kernel, file offsets 0x5f4a90-0x5f4bb8 [5]). It reads cell `speed`, then:
0x2400/0x5000/0x5400/0x7400 give mask 0x1; 0x2C00 mask 0x2; 0x2000/0x2800 name `a1`; **0x6C00/0x7C00 name `b0` if the low 3
revision bits are 0, else `b1`**; 0x5C00 `c0`/`c1`/`c2`; anything else mask 0x8 [D]. The name is built with `"%s%d"` from
the strings `"b"` and 0 or 1 [D]. The owner's revision is 2 [V] [13], so `b1` [I].

**Stock b1 table** (`opp_l_table`, `-ab` nodes, [4] L5296-5393): 480, 720, 936 @ 900; 1008 @ 950; 1104 @ 1000; 1200 @ 1050;
1320 @ 1100; 1416 @ 1150; 1512 @ 1160 mV [D]. Among all stock bins only b1 has both 936 and 1512 MHz [D] [4]. The stock
unit listed exactly these nine steps (the owner's paste, Redux hw-result 2026-11-16 row 1; no raw log on disk) [V] [15].
Clock latency 244144 ns, same as upstream [D]. Default governor `performance` [D] [7] L572.

**DCDC1/DCDC2 in boot0** [6]: it reads 0x03006200 (literal at 0x222c4), sets DCDC1 to 0x44c = 1100 mV, then DCDC2 to
0x3ac = 940 mV for fuses 0x6C00, 0x5000, 0x7400, 0x7C00, else 0x3ac + 0x14 = 960 mV (code 0x22266-0x222ae). The DCDC2
setter at 0x2a580 names `"dcdc2"` (string at 0x2d69d) [D]. The stock DT gives DCDC2 a 0.5-3.4 V range, no fixed value and
no consumer except a `virtual-dcdc2` test node; `power_sply` has no `dcdc2_vol` [D] [4] L2593, L2765, L4407. No stock DT
regulator is named for the GPU, and the stock kernel image has no `gpu-supply`/`mali-supply`/`vdd-gpu` string [D] [4][5].
So DCDC2 most likely stays at 940 mV on this chip [I]. The Mali module itself is not on disk.

**GPU**: `arm,mali-midgard`, v1 `operating-points` 648 @ 960 mV, 600/552/504/456/420 @ 900 mV, `#cooling-cells`, IPA
`ipa_dvfs` simple power model [D] [4] L5602-5627. On the stock unit devfreq offered 420-648 MHz [V] [15].

**Thermal** [4] L4069-4139: sensors 0 GPU, 1 VE, 2 CPU, 3 DDR [D] [1] 3.10; accuracy +-3 C from 0 to 100 C [D] [1] 2.2.6.7.
CPU zone: passive 60 C and 70 C, **critical 115 C**, `sustainable-power` 1000, `k_po` 20, `k_pu` 40, `k_i` 0; cooling maps at
the 70 C trip on **cpu@0 and the GPU**, contribution 1024 each. GPU zone polls with `sustainable-power` 1100 and no trips;
VE and DDR have no trips [D]. Governor: power allocator [D] [7] L2163. cpu@0 has `dynamic-power-coefficient = <100>` [D] [4].

## How other projects handle it

| Project | CPU | GPU | Thermal / clocks |
|---|---|---|---|
| Mainline (pin) | `speed0`-`speed5`; 0x6C00 -> 5; 0x2400/0x7400/0x2C00/0x7C00 -> 1 if rev <= 1 else 2 [D] [8] L82-125 | Panfrost, DCDC2 fixed 0.94 V, no OPP table [D] [10] | trips 60/70/110 C; GPU/VE/DDR 110 C; no cooling maps [D] [9] h616.dtsi L1084-1150 |
| ROCKNIX `next` 19d2594 | `0200`: drop 1032, 1320 to speed5, 1512 `turbo-mode` [D] [11] | `0007`: 648 @ 960, others @ 900, DCDC2 0.90-0.96 V [D] [11] | `0164`-`0166` = our 0010-0012 [D] [11] |
| ROCKNIX on this unit | as above, `vdd-cpu` 1.1 V idle [V] [12] | `vdd-gpu-sys` **0.90 V**, below stock's 0.94 V [V] [12] | trips 110/110/60/70/110/110; GPU PLL lock WARN [V] [12] |

Knulli and muOS run the stock 4.9 kernel, so stock bins (round 2; not re-read this round).

## ReduxOS today
- CPU: [`sun50i-h700-redux-cpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-cpu-opp.dtsi): delete 1032, 1320 for speed5,
  1512 turbo, 480 suspend [D]. Voltages are upstream's, so below stock b1 (table in S1).
- GPU: [`sun50i-h700-redux-gpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-gpu-opp.dtsi): 420-648 MHz at 940 mV (648 added per S2, 2026-12-13), DCDC2
  fixed 0.94 V [D].
- Thermal: [`sun50i-h700-redux-thermal.dtsi`](../../kernel/dts/sun50i-h700-redux-thermal.dtsi): CPU critical 115 C; GPU/VE/DDR
  trips deleted [D]; on the device "No trip points found" for sensors 0, 1, 3 [V] [13] L258-260. Base layer adds the CPU
  cooling map at 70 C [D] [17]. Default thermal governor is `step_wise` (Kconfig default, not set by defconfig or our
  fragment) [D] [9] thermal/Kconfig L97.
- Clocks: patches [0010](../../kernel/patches/0010-clk-sunxi-ng-h616-register-CPU-PLL-notifier-before-m.patch),
  [0011](../../kernel/patches/0011-clk-sunxi-ng-h616-Gate-the-PLLs-with-their-output-en.patch),
  [0012](../../kernel/patches/0012-clk-sunxi-ng-h616-Register-GPU-PLL-notifier-before-m.patch), each with the sunxi
  maintainer's sign-off and `Link:` [D]. Bench 9: `ccu_helper_wait_for_lock` count 0 on every boot [V] [14].

## Solutions
Designs only. No code is changed by this page.

**S1. CPU voltages for fuse 0x6C00 (speed5) = stock b1.** Override in our cpu-opp dtsi:

| MHz | Stock b1 [4] | Upstream speed5 [8] | Design | Change |
|---|---|---|---|---|
| 480, 720 | 900 | 900 | 900 | none |
| 936 | 900 | not offered (`0x0d`) | 900 | `opp-supported-hw = <0x2d>` |
| 1008 | 950 | **900** | 950 | `opp-microvolt-speed5 = <950000>` |
| 1032 | none | 900 | none | already deleted |
| 1104 | 1000 | **950** | 1000 | `opp-microvolt-speed5 = <1000000>` |
| 1200 | 1050 | **1020** | 1050 | `opp-microvolt-speed5 = <1050000>` |
| 1320 | 1100 | (0x3d) 1100 | 1100 | none |
| 1416 | 1150 | **1100** | 1150 | add `opp-microvolt-speed5 = <1150000>` |
| 1512 | 1160 | 1160, turbo | 1160 | none |

Why this works: the driver sets `prop_name = "speed5"` and `supported_hw = BIT(5)` [D] [8] L261-268; the OPP core reads
`opp-microvolt-speed5` before `opp-microvolt` [D] [9] opp/of.c L564-577. So speed0/2/3 keep their values. All values are
exact DCDC1 steps and within the 0.90-1.16 V constraint [D] [3][10]. Ramps: the driver waits at 640 uV/us, which equals DVM's
default slope [D] [3][9]. Verify on the desk: `dtc` of the built DTB shows the five properties; the kernel's own check:
`/sys/kernel/debug/opp` lists 9 OPPs with these voltages. Other fuses need the same exercise: stock and mainline map most
fuses to different tables (decode above), so this design is for 0x6C00 only.

**S2. GPU 648 MHz and DCDC2.** Keep DCDC2 fixed at 940 mV (stock boot0's value for this fuse, [6]) and add `opp-648000000` at
940000 uV to our GPU table. This reproduces what stock does on this chip: 648 MHz with DCDC2 at 940 mV, because stock's
960 mV entry has no regulator to act on [I from [4][5][6]]. Do not use ROCKNIX's range: it drops the shared system rail
to 0.90 V [V] [12]. Per-fuse DCDC2 (960 mV on other fuses) belongs in our SPL, as stock does it in boot0; Panfrost's
`speed-bin` cell takes the raw fuse as a bitmask [D] [9] panfrost_devfreq L99-116, which cannot express stock's fuse list.
Missing to close fully: the stock Mali module (to rule out a name-based regulator lookup).

**S3. Thermal and cooling.** Keep CPU critical 115 C and the 60/70 C passive trips (stock) [D] [4]. Add the GPU to the 70 C
trip like stock: `#cooling-cells = <2>` on `&gpu` and a second map in `cpu-thermal` with `&gpu THERMAL_NO_LIMIT
THERMAL_NO_LIMIT`. Panfrost registers its devfreq cooling device on the GPU's DT node [D] [9] panfrost_devfreq L217,
devfreq_cooling.c L540, so `step_wise` can throttle it. Stock's power allocator needs an energy model: the CPU side can use
stock's `dynamic-power-coefficient = <100>` [D] [4]; the GPU side needs a mainline `dynamic-power-coefficient` for the GPU
node [D] [9] opp/of.c L1491, and stock's `ipa_dvfs` model uses other parameters with no stated units. So `step_wise` is the
source-backed choice; IPA stays open. GPU/VE/DDR without trips matches stock; mainline's 110 C critical trips on those zones
are extra protection that stock never had, and keeping or deleting them is the owner's decision.

**S4. H616 PLLs.** Manual: CPU PLL change = switch CPU to PERI0, change N/P, write Lock Enable (bit 29) 0 then 1, wait Lock
(bit 28), switch back [D] [1] 3.3.3.1. General PLL: not used while changing, toggle bit 29, wait bit 28 [D] [1] 3.3.3.4. Gate
with PLL_OUTPUT_EN (bit 27), not the enable bit (bit 31) [D] [1] 3.3.3.6. Mainline does the toggle in `ccu_pll_notifier_cb`
and the bypass in the mux notifier, but registers the mux notifier first, so the CPU/GPU return to the PLL before it relocks
[D] [9] ccu-sun50i-h616.c L1238-1250, ccu_common.c L82-101. ReduxOS 0010/0012 reorder them and 0011 gates with bit 27 and
powers the PLLs once at probe [D]. The device warning (`ccu_helper_wait_for_lock` from `panfrost_devfreq_target`, 70 ms
timeout) was on ROCKNIX `VERSION="20261201"` [V] [12]; tag 20261202 has no `0164`-`0166` (HTTP 404), tag 20261208 has them
[D] [11]. So that build lacked the fixes [I]. Why the lock timed out: with bit 31 gating, a runtime-suspended GPU has its PLL
powered down, and the notifier then waits for a lock that cannot come [I from [1] 3.3.5.6 and [9]]. ReduxOS: keep all three.
Gap: PLLs without a notifier (video, VE, DE, audio) wait for bit 28 in `set_rate` but never toggle bit 29 [D] [9] ccu_nm.c
L226, ccu_nkmp.c L220, which manual 3.3.3.4 asks for; whether that matters is open.

## Assumptions removed
- The KR decoder doc as the source for the bin map: replaced by our own disassembly of the stock V1.0.6 kernel [5]. Its
  2025-kernel claim (0x7C00 -> mask 0x2) is unverified (project note only; that kernel is not on disk); it does not affect 0x6C00.
- "ROCKNIX carries the clock fixes, yet the warning appears": the device build predates them (S4).
- "1416 MHz stays at 1.10 V unless a stress test passes" (DT comment): replaced by the stock b1 value 1150 mV (S1).
- DCDC2 940 mV as a fact: now an inference with its sources and one missing binary (S2).
- Removed DRAM straps, `pll8`, bank power-mode and muOS/Knulli details: project notes or not needed for these problems;
  see round 2 in git history.

## Unknowns

| Unknown | Why it matters | How to settle it (sources only) |
|---|---|---|
| H616/H700 electrical limits for VDD-CPUX and VDD-SYS | Upper bound for S1/S2 | H616 Datasheet V1.0: linux-sunxi.org, dl.linux-sunxi.org, Wayback, other mirrors exhausted (rounds 1-3). Next: an Allwinner BSP tree that vendors the PDF |
| Does stock Mali change DCDC2 by name | Would change S2 | Stock `mali_kbase.ko` r20p0 from the stock rootfs (not on disk); DT and kernel strings exhausted [4][5] |
| GPU energy model for IPA | Needed only for stock-like IPA (S3) | Exhausted: stock DT [4]. Next: lore.kernel.org Panfrost H616 threads for a measured coefficient |
| Bit 29 toggle for PLLs without notifier | Manual 3.3.3.4 vs mainline | Next: lore.kernel.org sunxi-ng threads on H616 PLL locking |
| GPU cores: brief "MP2" vs `shader_present=0x1` [2][13] | Performance only | Exhausted: manual (says "G31"), brief. Next: Panfrost/Mesa H616 notes |
| Other fuses (not this unit) | Images for other RG34XX-SP units | Decode table above [5] vs [8]; same method as S1, per fuse |

## Sources
1. Allwinner H616 User Manual V1.0, https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (2.2.6.7; 3.3.3.1-3.3.3.6 p51-52; 3.3.5.6 p62; 3.10 p193)
2. Allwinner H700 product brief, https://www.allwinnertech.com/uploads/pdf/2021070513595227.pdf (p1-2: G31 MP2, TFBGA 421)
3. AXP717 Datasheet V1.2, https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf (6.6 p23-24; 6.15.2.69-70 p56-57)
4. `/home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/board.dts` (dcdc L2582-2604, virtual-dcdc2 L2765, thermal L4069-4139, power_sply L4407, cpus L5084-5130, opp_l_table L5145-5393, gpu L5602-5627)
5. Stock kernel `4.9.170 #9` (2026-05-26), https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp/package (`kernel.bin`); capstone 5.0.7 arm64, offsets 0x5f4a90-0x5f4bb8; strings at 0xb7f974, 0xbf6d92, 0xc15b0e, 0xb900e0, 0xc1f2cb
6. Stock boot0 V1.0.6 (8 KiB copy), `redux-work/Claude Files/h700-ubuntu-research/r3-raw/boot0-v106-8k.bin`; Thumb, base 0x20000: 0x22266-0x222ae, literal 0x222c4, dispatcher 0x2a118, `dcdc2` setter 0x2a580
7. `/home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/kernel.config` (L572, L2156-2174)
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616-cpu-opp.dtsi and https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/cpufreq/sun50i-cpufreq-nvmem.c#L82
9. Same pin: `drivers/opp/of.c` L555-577 and L1491; `drivers/clk/sunxi-ng/ccu-sun50i-h616.c` L1141-1250; `ccu_common.c` L25-38, L82-101; `ccu_nm.c` L226; `ccu_nkmp.c` L220; `drivers/regulator/axp20x-regulator.c` L789-801; `drivers/gpu/drm/panfrost/panfrost_devfreq.c` L99-116, L217; `drivers/thermal/devfreq_cooling.c` L523-540; `drivers/thermal/Kconfig` L97; `arch/arm64/configs/defconfig`; `sun50i-h616.dtsi` L153, L1084-1150
10. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts (L196, L203-205, L221-227, L258-270)
11. https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700/patches/linux (`0007`, `0164`-`0166`, `0200`); tags 20261202 (`1f45841`) and 20261208 (`7dfbc53`) checked by raw URL
12. ROCKNIX bench 8b UART log (staged `rocknix-bench8b-uart.log`, UTF-16): L93 version, L145-176 PLL warning, L840 frequencies, L841-862 regulators and trips
13. ReduxOS bench 1 UART log, `redux-work/Claude Files/bench1-uart-r33.log` (L4-16, L228 SOC_ID, L258-260, L476-481)
14. ReduxOS bench 9 SSH log (staged `reduxos-bench9-ssh.log`, `PLL=` counts) and `bench9-bootrows.log`
15. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-16-owner-hw-result-f5-steps-1-2.md (row 1; step 3 GPU reads)
16. https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/common/sunxi_common.c#L182
17. https://patchwork.kernel.org/project/linux-arm-kernel/patch/20261104185421.883883-1-jernej.skrabec@gmail.com/ (in ReduxOS `kernel/upstream/base-layer.txt`)
