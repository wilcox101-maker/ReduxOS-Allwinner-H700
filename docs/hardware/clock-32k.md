# 32 kHz clocks: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- The H616-family RTC block makes three 32 kHz-class clocks: `osc32k` (internal 16 MHz RC divided, calibrated), `osc24M-32k` (24 MHz / 750 = 32000 Hz) and, from the main CCU, `pll-system-32k` (pll-periph0-2x / 36621, about 32768 Hz) [D] [5][6].
- The RTC fan-out mux sends one of these to **PG10** (`x32kfout`), which feeds the RTL8821CS `SUSCLK_IN` [D] [1][7]; see [rtl8821cs.md](rtl8821cs.md).
- Stock routes `losc_out` from `hosc32k`, the same mux input mainline calls `osc24M-32k` (32000 Hz) [D] [1][9], [I] for the equivalence.
- ReduxOS PR #72 re-parents the fan-out to `PLL_SYSTEM_32K`. Bench 8 read 32000 Hz, bench 9 read 32768 Hz; Bluetooth cold boot failed both ways [V] [11][12].
- A separate NXP PCF8563 RTC sits at 0x51 on `r_i2c` and has its own 32.768 kHz crystal oscillator by design [D] [1][4][13].
- Top unknown: whether the board has a 32.768 kHz crystal on the SoC's LOSC pins. Mainline does not model one for H616; stock asks for one with auto-switch fallback [D] [3][10].

## Datasheets and primary sources
- Allwinner H616 User Manual V1.0, RTC and CCU chapters (official). **Not read:** linux-sunxi.org answered HTTP 521 for the manual and the datasheet on 2026-12-13, and the Wayback copy reset the connection. Register facts below come from the mainline and BSP drivers instead.
- Mainline Linux at the ReduxOS pin `97d73c8`: RTC clock driver `ccu-sun6i-rtc.c`, RTC driver `rtc-sun6i.c`, `ccu-sun50i-h616.c`, the RTC binding, `sun50i-h616.dtsi` [2][3][5][6][8].
- Allwinner 4.9 BSP for sun50iw9 (H616), as published by Orange Pi (`orangepi-xunlong/linux-orangepi`, branch `orange-pi-4.9-sun50iw9`, read 2026-12-13): `clk-sun50iw9.c`, `rtc-sunxi.c` [9][10]. Third-party copy of vendor code; the stock RG34XX-SP kernel is a build of this family, not this exact tree [I].
- NXP PCF8563 data sheet Rev. 11.1 (official) [13]. LB-Link BL-M8821CS1 module specification (module vendor) [7].

## Wiring and pins
| Signal | Source / pin | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| SoC 24 MHz reference | DCXO (`hosc`) | `hosc` 24 MHz fixed | `osc24M` 24 MHz | [D] [1][8] |
| SoC internal RC | `iosc` | `iosc` 16 MHz fixed | `iosc`, 16 MHz, accuracy 30 % uncalibrated | [D] [1][5] |
| SoC LOSC (RTC clock) | internal RC or external crystal | `losc` fixed 32768 Hz; RTC node has `auto_switch` | `osc32k` = `iosc-32k` only (single parent on H616) | [D] [1][5] |
| 32 kHz fan-out | **PG10**, function `x32kfout` (mux 3), drive 2, pull up | `losc_out`, `assigned-clock-parents` = `hosc32k`; used by `wlan` and `bt` (`clocks = <0x1B>`) | `wifi_pwrseq` `clocks = <&rtc CLK_OSC32K_FANOUT>`, pin `x32clk_fanout_pin`; ReduxOS parent `CLK_PLL_SYSTEM_32K` | [D] [1][4b][8][14] |
| RTL8821CS LPO | module pin 24 `SUSCLK_IN`, "External 32K or RTC clock input" | via `losc_out` | via `wifi_pwrseq` `ext_clock` | [D] [7] |
| External RTC | PCF8563 at 0x51 on `r_i2c` (twi5, 0x7081400), with the AXP717 | `rtc@51` `nxp,pcf8563` | `rtc_ext: rtc@51` (upstream SP tree) | [D] [1][4] |
| RTC power | AXP717 `rtcldo` 1.8 V, always-on | `axp2202-rtcldo` | (not modelled) | [D] [1] |

## How the stock firmware drives it
- **Clock nodes** (board.dts lines 20-58, 204-213, 1025-1040): `losc` 0x8000 (32768), `iosc` 0xF42400 (16 MHz), `hosc` 0x16E3600 (24 MHz), `hoscdiv32k` 0x8000 (a nominal 32768 label), `periph32k` = `pll_periph0` x2 / 0x8F0D (36621), `hosc32k` and `losc_out` as `periph-cpus-clock`, with `losc_out` parented to `hosc32k` [D] [1]. `pll_periph0` is assigned 600 MHz (0x23C34600) [D] [1].
- **BSP clock driver**: `losc_out` is a mux at RTC offset 0x60 (`LOSC_OUT_GATE`), parents `{"losc", "periph32k", "hosc32k"}`; `hosc32k` is a gate at bit 16 of the same register with parent `hoscdiv32k` [D] [9].
- **Same register in mainline**: `osc32k-fanout` is a mux at 0x60, enable bit 0, mux bits 1-2, H616 parents `{osc32k, pll-32k, osc24M-32k}`; `osc24M-32k` is a gate at bit 16 of 0x60 fed by `osc24M` / 750 [D] [5]. [I] The parent lists line up one for one, so stock's `hosc32k` is mainline's `osc24M-32k`: 24 MHz / 750 = **32000 Hz**, even though the stock DT labels `hoscdiv32k` as 32768.
- **Consumers**: the stock `wlan` and `bt` nodes both take `clocks = <0x1B>` (`losc_out`), board.dts lines 4340 and 4354; the `sunxi-bt` driver enables it at probe and never stops it (see [rtl8821cs.md](rtl8821cs.md)) [D] [1][14].
- **RTC source**: the stock RTC node has `auto_switch` and `wakeup-source` (board.dts 2225-2236) [D] [1]. With `auto_switch`, the BSP RTC driver sets `RTC_SOURCE_EXTERNAL` with `REG_CLK32K_AUTO_SWT_EN` (bit 14) and enables 32k calibration where the SoC has it [D] [10]. [I] From the register names, the hardware then uses an external crystal if one oscillates and falls back to the internal RC if not; the DT does not tell which case the SP is in. The same BSP comment notes that RTC register values survive a reboot "unless vcc-rtc disable" [D] [10].
- **Time keeping**: stock keeps wall time with `hwclock` on `rtc1`, the PCF8563 [D] [15].

## How other projects handle it
- **Mainline** (pin `97d73c8`): the H616 RTC binding lists only `bus`, `hosc` and `pll-32k` clocks, no external 32k input [D] [3]. The driver data for H616 sets `have_iosc_calibration` and leaves `have_ext_osc32k` unset, so `osc32k` has one parent, `iosc-32k` (16 MHz / 32 / (div+1), or a calibrated 32768) [D] [5]. The RG35XX-Plus tree (inherited by SP) hands `CLK_OSC32K_FANOUT` to `wifi_pwrseq` without choosing a parent [D] [4b]. `RTC_DRV_SUN6I=y` and `RTC_DRV_PCF8563=m` in arm64 defconfig [D] [16].
- **ROCKNIX, Batocera**: both use the upstream RG35XX-SP / Plus tree for the SP (same includes as ReduxOS) [D], see [input.md](input.md) sources 20-21. No 32k re-parent was found in their RG34XX-SP DTs [D]; their full patch sets were not searched for one.
- **Knulli, muOS**: stock BSP kernel and stock DT, so stock behaviour above [D] (Redux `docs/kernel-strategy.md`).

## ReduxOS today
- [`sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts), node `&wifi_pwrseq` (PR #72): `assigned-clocks = <&rtc CLK_OSC32K_FANOUT>; assigned-clock-parents = <&ccu CLK_PLL_SYSTEM_32K>;` [D] [14]. `pll-system-32k` = `pll-periph0-2x` / 36621 (`ccu-sun50i-h616.c` L737-746) [D] [6]; [I] with pll-periph0 at 600 MHz that is 1.2 GHz / 36621 = 32768.08 Hz, about +2.5 ppm from 32768. The DT comment states that the board has no external 32 kHz crystal; that is not proven by any source cited here (see Unknowns).
- **Bench 8 row C0** (2026-12-11, before #72): `osc32k-fanout` = 32000 Hz from `osc24M-32k-div`, cold and warm alike; `osc32k`/`rtc-32k` = 32768 from `iosc-32k` [V] [11]. Cold-boot Bluetooth failed 0/5, warm 14/14 [V] [11].
- **Bench 9** (2026-12-12, #72 live): `osc32k-fanout` = 32768 Hz; cold-boot BT still 0/3 (0/4 with the first power-on); #72 "neither fixes nor breaks BT" [V] [12].
- [I] Both bench values are clock-framework rates (debugfs `clk_summary` style, computed from the parent chain), not frequency-counter measurements on PG10.
- The PCF8563 is not the system clock in ReduxOS: the H700 research change R43 (aliases `rtc0 = &rtc_ext`, `RTC_DRV_PCF8563=y`) has not been ported, and [`rg34xxsp.config`](../../kernel/config/rg34xxsp.config) adds no RTC option [D] [15]. On bench 3 (H700 research image) the PCF8563 probed as `rtc1` with no voltage-low flag [V] ([status.md](../status.md) B3-12).

**What the RTL8821CS needs.** The module spec names pin 24 `SUSCLK_IN` as "External 32K or RTC clock input" and gives no 32 kHz tolerance; its "±20 ppm" entries are RF carrier tolerance [D] [7]. [I] Realtek parts conventionally expect 32.768 kHz here; stock ran it on 32000 Hz (about -2.3 %) for its whole life. Bluetooth itself is out of scope; see [rtl8821cs.md](rtl8821cs.md).

**PCF8563 clock.** The chip "provides year, month, day ... based on a 32.768 kHz quartz crystal" connected to OSCI/OSCO, has an integrated oscillator capacitor, and a CLKOUT pin that outputs 32.768 kHz by default (open drain, enabled at power-on) (sections 1, 2, 8.1) [D] [13]. The VL bit is set if the oscillator stops or VDD falls below Vlow (section 8.4.1.1) [D] [13]. [I] Bench 3's "no voltage-low" means the PCF8563 oscillator has run continuously since VL was last cleared, which implies its crystal is fitted.

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Is a 32.768 kHz crystal fitted on the SoC's X32KIN/X32KOUT pins (if the H700 package has them)? | Decides whether `osc32k` could be crystal-accurate and whether the ReduxOS DT comment is true | Done: stock DT (`auto_switch`, no answer), BSP RTC driver, mainline binding and driver (no external input for H616). Remaining: H616/H700 datasheet pin list and RTC chapter (download blocked by HTTP 521 on 2026-12-13; retry, or find a mirror); board photos of the SP near the SoC; linux-sunxi H616 wiki page (same host, blocked). |
| Where PCF8563 CLKOUT goes | A free 32.768 kHz crystal clock could be a better LPO source, or could already feed something | No source found: stock DT and mainline do not mention it. Remaining: board photos, any published schematic for the RG35XX/RG34XX family. |
| Exact rate of `pll-periph0` at runtime under ReduxOS | Confirms the 32768.08 Hz arithmetic | Mainline `ccu-sun50i-h616.c` default and any `assigned-clock-rates` in the tree; u-boot H616 clock setup source. Bench 9 already reports 32768 via the clock framework [V]. |
| Whether the fan-out register survives a cold power-up in practice | ReduxOS DT comment claims the RTC domain keeps the last value on warm reboot | Done: BSP comment (values persist unless vcc-rtc is removed), stock `rtcldo` always-on. Remaining: H616 manual RTC reset values (blocked); AXP717 datasheet on RTCLDO behaviour with the main battery present. |
| Does the RTL8821CS specify a 32k tolerance or a required rate? | Whether 32000 Hz was ever out of spec | Realtek RTL8821CS chip datasheet (only the module spec is on hand); other module vendors' specs (AzureWave, Fn-Link) for the same chip. |

## Sources
1. Stock DT, firmware rg34xxsp 202505: [`reference/stock-202505/board.dts`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts) lines 13-58, 92-100, 204-213, 1025-1040, 1168-1175 (`clk_losc` PG10), 2225-2236 (RTC), 2618-2629 (`rtcldo`), 2846-2849 (`rtc@51`), 4329-4360 (`wlan`, `bt`).
2. [`drivers/rtc/rtc-sun6i.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/rtc/rtc-sun6i.c#L791-L792) (calls the RTC CCU probe) and [L880](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/rtc/rtc-sun6i.c#L880).
3. [`Documentation/devicetree/bindings/rtc/allwinner,sun6i-a31-rtc.yaml`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/Documentation/devicetree/bindings/rtc/allwinner,sun6i-a31-rtc.yaml#L111-L132).
4. [`sun50i-h700-anbernic-rg35xx-sp.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-sp.dts#L29-L34); 4b. [`sun50i-h700-anbernic-rg35xx-plus.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts#L12-L20).
5. [`drivers/clk/sunxi-ng/ccu-sun6i-rtc.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/clk/sunxi-ng/ccu-sun6i-rtc.c): L24-42 (IOSC 16 MHz, 30 %, registers), L149-183 (calibrated rate), L213-300 (osc32k, osc24M/750, fan-out mux at 0x60), L352-369 (H616 parents and data), L417-440 (probe).
6. [`drivers/clk/sunxi-ng/ccu-sun50i-h616.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/clk/sunxi-ng/ccu-sun50i-h616.c#L737-L746).
7. LB-Link BL-M8821CS1 module specification, https://www.armdesigner.com/download/BL-M8821CS1_User_manual.pdf, pin table (pin 24).
8. [`sun50i-h616.dtsi`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L980-L989) (RTC) and [L447-L450](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L447-L450) (PG10).
9. BSP [`drivers/clk/sunxi/clk-sun50iw9.c`](https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/clk/sunxi/clk-sun50iw9.c) L479-482, L599-604, L970-972; `clk-sun50iw9.h` L173 (`LOSC_OUT_GATE 0x0060`).
10. BSP [`drivers/rtc/rtc-sunxi.c`](https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/rtc/rtc-sunxi.c) L819-856; `rtc-sunxi.h` L20-24.
11. Bench 8 results [V]: `/mnt/project-files/reduxos-bench/bench8-results.md`, summary and row C0; ReduxOS [`docs/status.md`](../status.md).
12. Bench 9 results [V]: `/mnt/project-files/reduxos-bench/bench9-results.md`, summary and row P1.
13. NXP PCF8563 data sheet Rev. 11.1 (19 January 2026), https://www.nxp.com/docs/en/data-sheet/PCF8563.pdf, sections 1, 2, 8.1, 8.4.1.1.
14. ReduxOS [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts) (`&wifi_pwrseq`); [rtl8821cs.md](rtl8821cs.md).
15. H700 research [`master-task-list.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/master-task-list.md) (R43) and [`research-sync.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/research-sync.md) (R43 not in ReduxOS).
16. [`arch/arm64/configs/defconfig`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/configs/defconfig#L1366) (L1366, L1383).
