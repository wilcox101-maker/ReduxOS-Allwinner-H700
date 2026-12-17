# Input (buttons, sticks, power key, lid): RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.

## Summary
- 17 keys are active-low GPIOs on PA/PE with pull-up; volume is PE1/PE2; the lid hall sensor is PE7; the power key is the AXP717 PWRON pin [D] [1][4].
- Both sticks share GPADC channel 0 through a 4-way analog mux: select A0 = PI1, A1 = PI2, enable PI0 [D] [1].
- Stock kernel V1.0.6 disassembled: mux channel c is selected by driving the raw levels (A1, A0) = binary c; every stick axis is reported **inverted**; PI0 is driven **low** [D] [2].
- ReduxOS's axis-to-channel order matches stock and ROCKNIX. ReduxOS's Y and RY signs are the reverse of stock's [D] [2][6], [I].
- Lid wake rides on PE7's EINT under s2idle; the device log shows `PM: suspend entry (s2idle)`, and a suspend aborted by rtw88 (`-22`) [V] [11].
- Top open point: which of PA2/PA3 is the physical X button. Primary sources disagree with a project note; no schematic.

## Datasheets and primary sources
- Stock kernel image, RG34XX-SP V1.0.6, `Linux version 4.9.170 ... #9 SMP PREEMPT Tue May 26 15:49:58 CST 2026`, SHA-256 `4f9b9c49...6229`, as carried in the muOS device package. Symbolised with `vmlinux-to-elf`, disassembled with `llvm-objdump` [2]. A second stock kernel, RG34XX-H `#19` (2025-04-12), is used only for comparison [2b].
- Stock DT, firmware 202505 (V1.02) [1]. No V1.02 kernel binary was available, so stock behaviour below is V1.0.6.
- X-Powers AXP717 datasheet V1.2 (official): 6.5.4, REG 10, REG 26 [10].
- Allwinner H616 User Manual V1.0 (official, scs.stanford.edu mirror): PI_DAT reset value, no GPADC chapter [24].
- Mainline Linux at the ReduxOS pin `97d73c8` [4][5][9][12][30][31]; TF-A `v2.14.0` [28].
- Raw bench logs (UART/SSH captures) [11]. Bench "results" summaries and Redux notes are leads only.

## Wiring and pins
| Signal | SoC pin | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| D-pad Up / Down / Left / Right | PA6 / PE0 / PA8 / PA9 | `ABS_HAT0Y` -1/+1, `ABS_HAT0X` -1/+1 | `BTN_DPAD_*` | [D] [1][4] |
| A / B | PA0 / PA1 | 0x130 / 0x131 | `BTN_EAST` / `BTN_SOUTH` | [D] [1][4] |
| PA3 / PA2 | PA3 / PA2 | label "x" 0x132 / label "y" 0x133 | "X" `BTN_NORTH` / "Y" `BTN_WEST` | [D] [1][4] |
| L1 / R1 / L2 / R2 | PA10 / PA12 / PA11 / PA7 | 0x134 / 0x135 / 0x13A / 0x13B | `BTN_TL` / `BTN_TR` / `BTN_TL2` / `BTN_TR2` | [D] [1][4] |
| Select / Start / Menu | PA5 / PA4 / PE3 | 0x136 / 0x137 / 0x138 | `BTN_SELECT` / `BTN_START` / `BTN_MODE` | [D] [1][4] |
| L3 / R3 | PE8 / PE9 | 0x139 / 0x13C | `BTN_THUMBL` / `BTN_THUMBR` (ReduxOS) | [D] [1][6] |
| Vol + / - | PE1 / PE2 | 0x73 / 0x72 | `KEY_VOLUMEUP` / `KEY_VOLUMEDOWN` | [D] [1][4] |
| Power key | AXP717 PWRON | `powerkey@0` | `axp20x-pek` MFD cell (AXP717 resources) | [D] [1][12] |
| Lid | PE7, EINT-capable | `hall_key` in the PMIC node | `gpio-keys-lid`, `SW_LID`, wake on open | [D] [1][4][30] |
| Stick ADC | GPADC ch 0 | `gpadc` node | `&gpadc channel@0` | [D] [1][6] |
| Mux enable | PI0 | `amux-en-gpios`, data cell 1 | pinmux `gpio_out`, no level | [D] [1][6] |
| Mux A0 / A1 | PI1 / PI2 | `A0_gpio` / `A1_gpio` | `gpio-mux` PI1, PI2 `GPIO_ACTIVE_LOW` | [D] [1][6] |
| `adc-en` | PE11 | `adc-en-gpios` | not driven | [D] [1] |

## How the stock firmware drives it
All from the V1.0.6 kernel binary [2] unless marked.
- **Keys.** `gpio_keys_polled_poll` (`ffffff80085c156c`) reads each key with `gpiod_get_value_cansleep`. Keys 0-3 become `ABS_HAT0X`/`ABS_HAT0Y`; the rest are `EV_KEY` with the DT code. Poll period 20 ms (`poll-interval = <0x14>`) [D] [1][2].
- **Menu tap.** When key code 0x138 is released after at most 29 polls (about 0.58 s) and no other key was pressed meanwhile, the driver also sends `KEY_GOTO` (354) press, then release 9 polls later [D] [2].
- **Mux select.** `adc_joystick_read` (`ffffff80085c1280`) uses a 4-entry jump table. For channel c it calls `gpiod_set_raw_value` on `A1_gpio` with bit 1 of c and on `A0_gpio` with bit 0. It then waits 1-2 us and reads the GPADC [D] [2]. Raw levels ignore DT polarity.
- **Mux enable.** The probe drives `amux-en` with `gpiod_direction_output_raw(gpio, flags & 1)` and never touches it again. In this BSP, `of_xlate` writes a `gpio_config` (GPIO number, mux, pull, drive, data) into that flags pointer [D] [32]. The probe reads the first word, which [I] is the global GPIO number (layout not seen in a header). So the "flag" is 256 & 1 = 0: PI0 is driven **low**. The DT's data cell 1 is never used.
- **GPADC read.** `allen_read_gpadc` enables the GPADC, sleeps 8-10 us, reads the register at +0x80, and returns `(raw & 0xfff) * 1800 >> 12` (mV) [D] [2].
- **Axis table (probe loop at `ffffff80085c19e8`).** Every entry has min -4096, max +4096, gain 8, scale 90/100 each way, an invert flag of 1, fuzz 1 and flat 1. The ABS code per channel is c0 `ABS_RZ`, c1 `ABS_RY`, c2 `ABS_Z`, c3 `ABS_Y` [D] [2]. RG34XX-H `#19` uses c0 `ABS_RZ`, c1 `ABS_RY`, c2 `ABS_RX`, c3 `ABS_Z`, gain 2, all inverted [D] [2b].
- **Report.** value = -(clamp(scale(gain x mV - cal))), where cal is read at `open` and on any non-zero write to sysfs `adc_cal` [D] [2].
- **Lid.** `hall_switch_isr` queues work after 2 jiffies (`CONFIG_HZ=100`, so 20 ms). That work reports `KEY_INSERT` (110) or `KEY_DELETE` (111) by PE7's level and releases both 100 jiffies (1 s) later [D] [2][1b]. No `SW_LID`.
- **Power key.** The DT asks for on 512 ms, IRQ (long) 1.5 s, off 6 s [D] [1]. REG 26 has a 512 ms code (ONLEVEL 01) [D] [10], but the stock driver compares on_time against 511 before choosing 01b, so 512 falls through to 10b = 1 s (see [axp717-pmic.md](axp717-pmic.md), stock kernel disassembly). Stock therefore runs ONLEVEL 1 s, IRQLEVEL 1.5 s, OFFLEVEL 6 s.

## How other projects handle it
- **Mainline** (`97d73c8`): interrupt `gpio-keys`; SP lid `SW_LID`, `wakeup-event-action = <EV_ACT_DEASSERTED>` [D] [4]. RG35XX-H sticks use `adc-joystick` + `io-channel-mux` [D] [5]. `axp20x-pek` binds AXP717 under the `axp20x-pek` id, so its `startup`/`shutdown` sysfs files target `AXP20X_PEK_KEY` 0x36. 0x26 is not in the AXP717 writable regmap ranges [D] [12][12b].
- **ROCKNIX** (`next`, read 2026-12-13): own joypad driver. `amux-a`/`amux-b` = PI1/PI2 `GPIO_ACTIVE_LOW`, `amux-channel-mapping = <0 2 1 3>`; the SP DT inverts all four axes [D] [19][20][23].
- **Knulli, muOS**: they run the stock kernel, so stock behaviour applies. muOS remaps keys through its own `muOS-Keys` device [D] [22].

## ReduxOS today
- DT [`sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts): `adc-joystick` with X `<4096 0>`, Y `<0 4096>`, RX `<4096 0>`, RY `<0 4096>`, poll 16 ms, mux settle 100 us. PI0 is pinmuxed `gpio_out`; its comment says "output high", which is wrong (below) [D] [6].
- Patch [0006](../../kernel/patches/0006-Input-adc-joystick-invert-using-the-axis-code-not-it.patch) fixes the invert lookup. Mainline at the pin passes the index `i` [D] [9b].
- Patch [0008](../../kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch) drops the wake press during resume [D].

**Mux order, from primary sources.** Mainline `gpio-mux` with `GPIO_ACTIVE_LOW` turns state s into raw levels A0 = NOT bit 0 of s and A1 = NOT bit 1, so the stock channel is c = 3 - s [D] [6][31b], [I] for the arithmetic. ReduxOS therefore reads ABS_X from c3, ABS_Y from c2, ABS_RX from c1 and ABS_RY from c0. ROCKNIX's mapping gives the same [D] [23]. In both stock kernels the vendor gives the c3/c2 pair and the c1/c0 pair the lower code first (H: Z<RX and RY<RZ; SP: Y<Z and RY<RZ) [D] [2][2b]. [I] If the lower code is X, the stock order is left X = c3, left Y = c2, right X = c1, right Y = c0, which matches ReduxOS.

**PI0 level.** The PI data register resets to 0 [D] [24] 9.6.5.29. Mainline `sunxi_pmx_set` changes only the mux field and keeps the latch [D] [31]. So ReduxOS holds PI0 low, like stock. Sticks worked in ReduxOS this way [V] (bench 4; project note only).

## Solutions
| Problem | Design (our mainline code) | Primary source | How verified |
|---|---|---|---|
| Y and RY signs | Use `abs-range = <4096 0>` on all four axes. That is stock's invert flag on every channel, in both kernels. Keep patch 0006. | [2][2b]; ROCKNIX SP DT agrees [20] | evtest: stick up gives negative Y/RY, right gives positive X/RX |
| Mux order | No change: ReduxOS's c3, c2, c1, c0 order equals stock's code order and ROCKNIX's mapping. | [2][23][6] | Same evtest: each stick moves only its own pair |
| PI0 level and comment | State the level: a `gpio-hog` on PI0 with `output-low`, and fix the comment. | [2][24][31] | `/sys/kernel/debug/gpio` shows PI0 out low |
| Mux settle | Keep 100 us. Stock waits 1-2 us plus 8-10 us GPADC enable, so 100 us is safe. | [2] | None needed |
| Lid wake | Keep upstream `SW_LID` with `wakeup-source`. Optionally add `debounce-interval = <20>` to match stock's 20 ms. PE7 is `PE_EINT7`; `sunxi_pinctrl_irq_set_wake` forwards the wake to the bank IRQ [D] [30][31c]. TF-A H616 builds native PSCI only (`SUNXI_PSCI_USE_SCPI := 0`), so Linux uses s2idle [D] [28b]; deep sleep is opt-in ([sleep.md](sleep.md)) and wakes from any enabled interrupt, PE7's bank IRQ included (bench row D3). | [4][28b][30] | Close and open the lid in s2idle; the log shows resume |
| Suspend aborted by Wi-Fi | The raw log shows `rtw88_8821cs ... pm_generic_suspend returns -22` and `Some devices failed to suspend` [V] [11]. Lid suspend needs rtw88 unbound or unloaded before suspend. That belongs to [rtl8821cs.md](rtl8821cs.md). | [11] | Same log line gone |
| Power-key timing | Write AXP717 REG 26 ourselves: IRQLEVEL 01 (1.5 s), OFFLEVEL 01 (6 s) and ONLEVEL as the owner chooses: 01 (512 ms, what the stock DT asks for) or 10 (1 s, what stock actually writes). Either in the u-boot SPL AXP717 code, or as an `axp717` info table in `axp20x-pek` with 0x26 added to the writable range. | [1][10][12][12b] | Read REG 26 back with `i2cget` |
| Menu "home" tap | Do it in userspace (a short `BTN_MODE` tap), not in the kernel; stock's timing is 0.58 s / 9 polls. | [2] | Frontend test |

## Assumptions removed
- "Stock reports Z, RX, RY, RZ with fuzz/flat 32" (Redux note). The V1.0.6 binary reports RZ, RY, Z, Y with fuzz/flat 1. The note's codes match the RG34XX-H kernel instead [D] [2][2b]. Unverified (project note only).
- "PI0 is driven high." Stock and ReduxOS both hold it low [D] [2][24][31].
- "X/Y DT labels are simply wrong in stock." Not settled; see Unknowns.
- Bench summary numbers (stick ranges, ROCKNIX "Sticks PASS") are kept only as leads.

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Physical X button: PA3 or PA2 | `BTN_NORTH` vs `BTN_WEST` | Stock DT labels PA3 "x"; mainline puts `BTN_NORTH` on PA3 [D] [1][4]. A Redux note says physical X gives 307 (PA2's stock code); project note only. Open: muOS frontend input map (MustardOS sources), Knulli key maps, a board schematic. Then: needs a device check (only after the source avenues above are reported exhausted). |
| Which channel is X within each pair | Swapped X/Y in one stick | Inferred from the code order in two stock kernels [I]. Open: the V1.02 kernel binary (not on disk), Anbernic userspace stick maps in the stock rootfs. |
| PE11 `adc-en` wiring | Could gate stick power | Exhausted: no reader in the V1.0.6 binary (no string), mainline and ROCKNIX do not drive it; no schematic. |
| T507/H616 GPADC timing limits | Stick latency | Exhausted: the H616 manual has no GPADC chapter [24]. Open: T507 user manual. |

## Sources
1. Stock DT V1.02: [`reference/stock-202505/board.dts`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts) lines 2565-2578, 4146-4293. 1b. Same folder, `kernel.config` line 415 (`CONFIG_HZ=100`).
2. Stock kernel V1.0.6 for RG34XX-SP, in muOS `device/rg34xx-sp/package/kernel.bin` (MustardOS/internal, commit `f2665cd6`, read 2026-12-13). Functions: `adc_joystick_read` `ffffff80085c1280`, `gpio_keys_polled_probe` `ffffff80085c1930`, `gpio_keys_polled_poll` `ffffff80085c156c`, `allen_read_gpadc` `ffffff80085c0bb4`, `hall_switch_isr` `ffffff80085c988c`, `hall_press_work_func` `ffffff80085ca86c`. 2b. Same package for `rg34xx-h` (`#19`), `gpio_keys_polled_probe` `ffffff80085c1060`.
4. [`sun50i-h700-anbernic-rg35xx-2024.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L34-L160) and [`-sp.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-sp.dts#L14-L26).
5. [`sun50i-h700-anbernic-rg35xx-h.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-h.dts#L13-L134).
6. ReduxOS [`sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts).
9b. [`drivers/input/joystick/adc-joystick.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/input/joystick/adc-joystick.c#L29-L48).
10. AXP717 datasheet V1.2, https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf: 6.5.4, 6.15.2.7 (REG 10), 6.15.2.25 (REG 26).
11. Raw bench logs: `reduxos-bench8-uart.log` (rtcwake, `PM: suspend entry (s2idle)`, rtw88 `-22`). Bench 4 stick numbers: `/mnt/project-files/reduxos-bench/bench4-2026-12-08.md` (lead only).
12. [`drivers/mfd/axp20x.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mfd/axp20x.c#L221-L232) (AXP717 writable ranges) and [L1064-L1074](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mfd/axp20x.c#L1064-L1074). 12b. [`drivers/input/misc/axp20x-pek.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/input/misc/axp20x-pek.c#L385-L404).
19. ROCKNIX `next`, [`0140-rg35xx-2024-use-rocknix-joypad-driver.patch`](https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/patches/linux/0140-rg35xx-2024-use-rocknix-joypad-driver.patch).
20. ROCKNIX `next`, [`sun50i-h700-anbernic-rg34xx-sp.dts`](https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/linux/dts/allwinner/sun50i-h700-anbernic-rg34xx-sp.dts).
22. muOS `device/rg34xx-sp/config/board/sdl_map` and `control/muOS-Keys.cfg` (same commit as 2).
23. ROCKNIX [`rocknix-singleadc-joypad.c`](https://github.com/ROCKNIX/rocknix-joypad/blob/master/rocknix-singleadc-joypad.c) L285-312, L636-727.
24. Allwinner H616 User Manual V1.0, https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf: memory map, 9.6.5.29 PI_DAT.
28b. TF-A `v2.14.0` (1d5aa93) [`plat/allwinner/sun50i_h616/platform.mk`](https://github.com/ARM-software/arm-trusted-firmware/blob/1d5aa939bc8d3d892e2ed9945fa50e36a1a924cc/plat/allwinner/sun50i_h616/platform.mk#L10-L11).
30. [`pinctrl-sun50i-h616.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sun50i-h616.c#L423) (`PE_EINT7`).
31. [`pinctrl-sunxi.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L831-L863) (`sunxi_pmx_set`); 31b. [`drivers/mux/gpio.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mux/gpio.c#L23-L31) (bit i of the state drives GPIO i, logically); 31c. `sunxi_pinctrl_irq_set_wake`, [L1267-L1273](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L1267-L1273).
32. Allwinner 4.9 BSP (Orange Pi copy), [`pinctrl-sunxi.c`](https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L1044-L1067) `sunxi_pinctrl_gpio_of_xlate`.
