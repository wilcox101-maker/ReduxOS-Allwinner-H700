# 32 kHz clocks: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.

## Summary
- The H616 RTC has no external 32.768 kHz crystal pin. Its own 32k comes from the 16 MHz RC oscillator, divided down or calibrated against the 24 MHz DCXO [D] [17] 3.13.2.
- The **PG10** fan-out (`X32KFOUT`) selects RTC_32K, PLL_PERI(2X)/36621 or HOSC/750 (32000 Hz). It feeds the RTL8821CS `SUS_CLK` [D] [5][16][17].
- Stock selects HOSC/750 = 32000 Hz and enables PG10's internal pull-up. Mainline and ReduxOS set no bias on PG10, although the manual says the fan-out needs a pull-up [D] [1][8][17].
- Bench 8's "cold" boot read parent `osc24M-32k` (32000 Hz) [V] [11]. No ReduxOS stage selects that parent: u-boot, TF-A and Linux were all checked at their pins [D] [5][19]. [I] So the RTC domain kept its value through the power-off.
- ReduxOS #72 now assigns PLL_SYSTEM_32K (32768.08 Hz) at every boot, which makes the fan-out source independent of what survived [D] [14].
- The RTL8821CS datasheet gives no frequency or tolerance for `SUS_CLK`, only 3.3 V I/O levels for that pin's domain [D] [16].

## Datasheets and primary sources
- Allwinner H616 User Manual V1.0 (official), section 3.13 RTC, scs.stanford.edu mirror [17].
- Realtek RTL8821CS datasheet Rev 0.2 (official, datasheet4u copy): sections 2, 5, 6.2 [16].
- X-Powers AXP717 datasheet V1.2 (official): 6.5.4, 6.14.2, REG 10 [10b].
- Stock DT V1.02 [1]; Allwinner 4.9 BSP clock and RTC drivers (Orange Pi copy) [9][10].
- Mainline Linux `97d73c8` [2][5][6][8]; u-boot `v2026.10` (5508406) and TF-A `v2.14.0` (1d5aa93), sparse clones grepped in full [19].
- Raw bench logs: `bench8-C0-cold.txt`, `reduxos-bench8-ssh.log`, `bench8-bootrows.log`, `reduxos-bench8-uart.log` [11].

## Wiring and pins
| Signal | Source / pin | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| 24 MHz reference | DCXO (`hosc`) | `hosc` 24 MHz | `osc24M` | [D] [1][8] |
| Internal RC | `iosc` 16 MHz | `iosc` | `iosc`, 30 % uncalibrated | [D] [1][5] |
| RTC 32k | RC only | `losc` 32768 (label) | `osc32k` = `iosc-32k` | [D] [5][17] |
| Fan-out | PG10, function `x32kfout` (mux 3), drive 2 | pull **1 (up)**, parent `hosc32k` | `x32clk_fanout_pin`: no bias; ReduxOS parent `CLK_PLL_SYSTEM_32K` | [D] [1][8][14] |
| RTL8821CS LPO input | ball C2 `SUS_CLK`, shared with EECS | via `losc_out` | `wifi_pwrseq` `ext_clock` | [D] [16][4b] |
| RTC power | VCC_RTC, tied inside the package to VCC_PLL | | `reg_bldo2` named "vcc-pll" (DT name, no schematic) | [D] [17] 3.13.3.4.5, [21] |
| External RTC | PCF8563 at 0x51 on `r_i2c` | `rtc@51` | `rtc_ext` | [D] [1][4] |

## How the stock firmware drives it
- **Fan-out.** `losc_out` is parented to `hosc32k`, and the `wlan` and `bt` nodes take it as their clock [D] [1]. The BSP models `losc_out` as a mux at RTC 0x60 with parents `{losc, periph32k, hosc32k}`, and `hosc32k` as the bit-16 gate [D] [9]. In the manual's register, source 10 is "HOSC divided 32K" and bit 16 enables the 24M-to-32k divider [D] [17] 3.13.6.11. Mainline names that source `osc24M-32k` = 24 MHz / 750 [D] [5]. So stock outputs **32000 Hz** (-2.3 %), [I] for the arithmetic.
- **Pin.** PG10 `allwinner,pull = <0x1>` (pull-up), drive 2 [D] [1]. The manual: "Set the bit0 of 32K_FANOUT_GATING_REG to 1, and ensure that external pull-up resistor and voltage are normal". Its typical-application figure shows 10k to VCC-POWER on X32KFOUT [D] [17] 3.13.3.3, 3.13.3.5.3.
- **`auto_switch`.** The BSP writes LOSC_CTRL bits 0 and 14 [D] [10]; both are reserved on H616 [D] [17] 3.13.6.1. No effect.

## How other projects handle it
- **Mainline**: `rtc-sun6i` calls `sun6i_rtc_ccu_probe`. The fan-out is a plain `ccu_mux` on 0x60 with parents `{osc32k, pll-32k, osc24M-32k}`. The probe sets parents and registers clocks; nothing in it writes 0x60 [D] [2][5]. `pwrseq_simple` only calls `clk_prepare_enable` [D] [25]. The RG35XX-Plus tree enables the fan-out without choosing a parent [D] [4b].
- **ROCKNIX, Batocera**: upstream SP tree, no re-parenting (input.md sources 20, 21). **Knulli, muOS**: stock kernel and DT.

## ReduxOS today
- `&wifi_pwrseq`: `assigned-clocks = <&rtc CLK_OSC32K_FANOUT>; assigned-clock-parents = <&ccu CLK_PLL_SYSTEM_32K>;` (#72) [D] [14]. u-boot programs PLL6 to 0xa8003100, which is 2x = 1200 MHz, so 1200 MHz / 36621 = 32768.08 Hz [D] [19], [I] for the arithmetic.
- **Bench 8 raw** (before #72). "cold" boot, uptime 46.76 s: `osc24M-32k-div` 32000, `osc24M-32k` enabled, `osc32k-fanout` 32000 with consumer `pwrseq ext_clock`, `pll-system-32k` 0 users [V] [11]. The warm boot read the same values [V] [11] ssh log 10:05:43.
- **Bench 8 boot path, raw UART.** Each cold row follows `reboot: Power down` and then a fresh `U-Boot SPL 2026.10-rg34xxsp` [V] [11]. TF-A powers off through `sunxi_power_down()`, which sets AXP717 REG 27 bit 0 [D] [19b].

**Who selected HOSC/750 on that cold boot.**
1. u-boot `v2026.10`: no code under `arch/arm/mach-sunxi`, `board/sunxi`, `drivers/clk/sunxi`, `drivers/rtc` or `drivers/power` uses `SUNXI_RTC_BASE`. The sun6i RTC clock driver is an empty stub [D] [19].
2. TF-A `v2.14.0`: `plat/allwinner` and `drivers/allwinner` define an RTC base only for A64 [D] [19].
3. Linux: `rtc-sun6i` writes only alarm and time registers. The fan-out mux has no `assigned-clocks` in the pre-#72 tree [D] [2][4b][8].
4. The RTC module resets only when VCC_RTC powers up ("Watchdog Reset cannot reset RTC") [D] [17] 3.13.3.2. Its reset value is 0 (RTC_32K, gate off) [D] [17] 3.13.6.11.

[I] So on bench 8, VCC_RTC (= VCC_PLL) did not drop to a reset level across "Power down", and the HOSC setting is left over from an earlier stock-kernel session. This conflicts with VCC_PLL being BLDO2. In the AXP717 off state "all voltage outputs are turned off except RTCLDO", and off-discharge (REG 10 bit 2) defaults to on [D] [10b]. The likely explanations are that the board feeds VCC_PLL from RTCLDO (1.8 V, kept on in the off state), or that stock cleared REG 10 bit 2 and the rail decayed too slowly. Both are [I]; no schematic or REG 10 readout exists.

**What the RTL8821CS needs.** Section 2 lists an "Integrated 32K oscillator for power management". Ball C2 `SUS_CLK` is "Shared with EECS. External 32K or RTC clock input." [D] [16] 2, 5. No frequency, tolerance, duty cycle or fallback rule is given. EECS is in the VD33_IO_1 domain ("VDD3.3V for Digital IO (GPIO8,LED0,LED1,EECS)"). The only digital I/O table is "3.3V GPIO DC Characteristics", with VIH min 2.0 V [D] [16] 5, 6.2.2. [I] If PG10 swings only to its bank voltage (`vcc-pg` = ALDO4 1.8 V in the mainline DT, not checked against a schematic), the chip may never see a valid high level unless the board level-shifts or pulls up to 3.3 V.

## Solutions
| Problem | Design (our mainline code) | Primary source | How verified |
|---|---|---|---|
| Fan-out source depends on leftover RTC state | Keep #72: assign the parent at every boot. Prefer PLL_SYSTEM_32K (DCXO-derived, +2.5 ppm) over HOSC/750 (-2.3 %) and over uncalibrated RC (30 %). | [5][17][19] | `clk_summary`: `osc32k-fanout` parent `pll-system-32k`, cold and warm **Implemented (#72).** |
| PG10 has no pull-up in ReduxOS | Add `bias-pull-up` to `x32clk_fanout_pin` in the ReduxOS DT, as stock does, because the manual requires a pull-up for fan-out. | [1][17] 3.13.3.5.3 | Desk: DT diff. Device: a scope on PG10 shows a square wave **Implemented 2026-12-13, desk only.** |
| `osc24M-32k` divider left enabled | Not a fault: [I] the clock core turns off unused gates at late init, so with #72 the HOSC divider loses its only user. Nothing to change. | [5] | `clk_summary` enable count 0 after #72 |
| Cold boot does not reset the RTC domain | No software fix is needed once the parent is assigned. Record the hardware fact, and do not use "cold" to mean "RTC reset". | [17][10b] | Raw log: fan-out parent equals the assigned one on every row |

## Assumptions removed
- "A true PMIC power-off resets the RTC domain because VCC_PLL is BLDO2." The BLDO2 name is a mainline DT label, and bench 8 contradicts it [V] [11]. Now an Unknown.
- "u-boot/TF-A searched by GitHub code search." Replaced by full greps of pinned sparse clones [19].
- "Bench values are measurements." They are clock-framework rates read from registers, not frequency counts [I].
- "The RTL8821CS input is out of spec at 32000 Hz." The datasheet sets no rate. Removed.

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Rail feeding VCC_PLL/VCC_RTC (BLDO2 or RTCLDO) | Whether power-off resets the RTC | Round 4 (2026-12-13): H616 manual 3.13.3.4.5 ties VCC_RTC to VCC_PLL in the package; AXP717 §6.5.4 keeps only RTCLDO (VRTC) up in the off state; REG10[2] (off-discharge) is a POR field that stock boot0, BSP u-boot and BSP kernel drivers never write. With bench 8 (RTC state kept through power-off) the sources favour RTCLDO [I]; mainline's BLDO2 "vcc-pll" is a label only. No coin cell is shown in any source; the BACKUP pin charger (REG19[3]) is never enabled. Left: schematic (confidential at the FCC) or a read-only device check (internal RTC `since_epoch` before and after 10 min powered off) |
| PG10 high level at the RTL8821CS | Whether `SUS_CLK` ever sees a valid clock | Open: module or board schematic (pull-up rail, level shifter), BL-M8821CS1 module spec pin 24 note [7]. Then: needs a device check (only after the source avenues above are reported exhausted). |
| PCF8563 CLKOUT routing | A spare 32.768 kHz crystal clock | Exhausted: stock and mainline DTs (no consumer), ROCKNIX; mainline clears `CLKO_FE` at probe [20]. |

## Sources
1. Stock DT V1.02: [`board.dts`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts) lines 13-58, 1025-1040, 1168-1175 (`clk_losc` PG10), 2225-2236, 2618-2684, 4338-4365, 5629-5636.
2. [`rtc-sun6i.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/rtc/rtc-sun6i.c#L758-L840).
4b. [`sun50i-h700-anbernic-rg35xx-plus.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts#L12-L20). 4. [`-sp.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-sp.dts#L29-L34).
5. [`ccu-sun6i-rtc.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/clk/sunxi-ng/ccu-sun6i-rtc.c): L120-133 (IOSC calibration on prepare), L232-264 (osc24M/750, bit-16 gate), L288-302 (fan-out mux), L352-369, L414-446 (probe).
6. [`ccu-sun50i-h616.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/clk/sunxi-ng/ccu-sun50i-h616.c#L737-L746).
7. LB-Link BL-M8821CS1 module spec, https://www.armdesigner.com/download/BL-M8821CS1_User_manual.pdf (module vendor).
8. [`sun50i-h616.dtsi`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L447-L450) (PG10, no bias) and [L980-L989](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L980-L989).
9. BSP [`clk-sun50iw9.c`](https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/clk/sunxi/clk-sun50iw9.c) L479-482, L599-604, L970-972.
10. BSP [`rtc-sunxi.c`](https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/rtc/rtc-sunxi.c) L819-856. 10b. AXP717 datasheet V1.2, https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf: 6.5.4, 6.5.4.6, 6.14.2, 6.15.2.7.
11. Raw bench 8 logs: `bench8-C0-cold.txt`, `reduxos-bench8-ssh.log` (10:05:43 warm, 10:39:59 cold), `bench8-bootrows.log`, `reduxos-bench8-uart.log` (`reboot: Power down` then SPL).
14. ReduxOS [`sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts) (`&wifi_pwrseq`); [rtl8821cs.md](rtl8821cs.md).
16. Realtek RTL8821CS datasheet Rev 0.2, https://datasheet4u.com/pdf/1546701/RTL8821CS.pdf: section 2, section 5 (ball C2, VD33_IO_1), 6.2.2 Table 15.
17. Allwinner H616 User Manual V1.0, https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf: 3.13.2, 3.13.3.2, 3.13.3.3, 3.13.3.4.5, 3.13.3.5.3, 3.13.6.1, 3.13.6.11.
19. u-boot `v2026.10` (5508406): [`clock_sun50i_h6.c`](https://github.com/u-boot/u-boot/blob/5508406582f6f7120dce0c4b3059819a41788db2/arch/arm/mach-sunxi/clock_sun50i_h6.c#L235-L260), [`clk_sun6i_rtc.c`](https://github.com/u-boot/u-boot/blob/5508406582f6f7120dce0c4b3059819a41788db2/drivers/clk/sunxi/clk_sun6i_rtc.c); grep of the listed folders for `SUNXI_RTC_BASE` (only its `#define`). TF-A `v2.14.0` (1d5aa93): grep of `plat/allwinner`, `drivers/allwinner` for RTC. 19b. [`sunxi_power.c`](https://github.com/ARM-software/arm-trusted-firmware/blob/1d5aa939bc8d3d892e2ed9945fa50e36a1a924cc/plat/allwinner/sun50i_h616/sunxi_power.c#L243-L270).
20. [`rtc-pcf8563.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/rtc/rtc-pcf8563.c#L425-L456).
21. [`sun50i-h700-anbernic-rg35xx-2024.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L300-L305); [axp717-pmic.md](axp717-pmic.md).
25. [`drivers/mmc/core/pwrseq_simple.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc/core/pwrseq_simple.c#L60-L110).
