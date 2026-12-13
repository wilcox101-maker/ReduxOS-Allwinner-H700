# AXP717 PMIC: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- X-Powers AXP717 PMIC (stock calls it `axp2202`) on the SoC's r_i2c bus (stock `twi5`, PL0/PL1) at 0x34; IRQ to the R-domain NMI controller, level low [D].
- It makes every board rail (4 DCDC, 14 LDO, RTC LDO, boost), charges the single-cell battery, runs the fuel gauge and reads the power key [D].
- ReduxOS uses the upstream RG35XX tree's rail map, adds ALDO3 always-on and ALDO1 for TF2, caps charge at 4.10 V and keeps 1024 mA charge current [D].
- Power-off works through PSCI: TF-A writes REG27[0]. Mainline Linux's own AXP power-off writes a register the AXP717 does not have [D]. Clean power-off is [V].
- Mainline Linux and mainline u-boot never write the power-key time registers (REG22, REG26), so those keep whatever the e-fuse or the last stock boot left [D].
- Top unknowns: the e-fuse power-up sequence and default voltages, and why ROCKNIX needs a longer key press than ReduxOS.

## Datasheets and primary sources
- AXP717 datasheet V1.2 (X-Powers, official; third-party mirror) [1]. Pages below are its printed page numbers.
- Stock vendor DT, firmware 202505 [2]. Stock kernel decomp: KR notes G4 (gauge), G5/G6 (rumble), W3.3 table 4 (rails) [3][4][5].
- Allwinner BSP sources, not the stock binaries: brandy-2.0 u-boot-2018 `power_manage.c` and `pmu_axp2202.c` [6][7]; BSP power-key driver with AXP2202 support [8]. Whether the stock binaries match these is [I].
- Mainline Linux at the ReduxOS pin `97d73c8` [9]-[14]; mainline u-boot v2026.10 [15][16]; TF-A v2.14.0 [17].
- ROCKNIX `19d2594` (2026-12-11) [18]; Knulli `ab3a680` (2026-06-16) [19].

## Wiring and pins
| Signal | Pin or rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| I2C | PL0 SCL, PL1 SDA, `s_twi0` mux 3 | `twi@0x07081400` (`twi5`), 200 kHz, `no_suspend` | `r_i2c` (`i2c@7081400`, PL0/PL1 `s_i2c`) | [D] [2] L1134-1143, L2434-2449; [12] L1026, L1051 |
| Address | 0x34 (datasheet: 0x68/0x69 8-bit) | `reg = <0x34>` | `pmic@34` | [D] [1] p.19 §6.3; [2] L2452; [10] L233 |
| IRQ | NMI controller 0x07010320 (GIC SPI 103) | `interrupts = <0 8>` (level low), `wakeup-source` | `nmi_intc`, `IRQ_TYPE_LEVEL_LOW` | [D] [2] L2454, L5524-5535; [10] L238-239 |
| Power key | PMIC PWRON pin | `powerkey@0`, `x-powers,axp2101-pek` | MFD cell `axp20x-pek`, no DT node | [D] [2] L2564; [11] L1066 |
| Lid (hall) | PE7, active low | `hall_key` in the power-key node | `gpio-keys-lid`, `SW_LID`, wakeup | [D] [2] L2575; [13] L14-27 |
| Power LED (green) | PI12 | `work_led` (battery node) | `gpio-leds` led-0, default on | [D] [2]; [10] L164-169; [V] Redux hw-result 2917a5c #5 |
| Status LED (red) | PI11 | `low_pwr_led` | led-1, upstream says green | [D] [10] L171-175; [V] 2917a5c #6 (red); ROCKNIX 0901 sets red |
| Rumble | PH2, PWM2 | `moto_pwm_gpio` (battery node) | ReduxOS `pwm-vibrator`, PWM2, 500 us | [D] [2]; [20]; [V] 2917a5c #7 (stock) |
| USB ID | PI4 | `allen_usb_id_det` | not in ReduxOS DT | [D] [2] L2474 |
| USB VBUS out enable | PI16 | `usbc0` `usb_drv_vbus_gpio` | not in ReduxOS DT | [D] [2] `usbc0@0` |
| VBUS detect, ACIN | PH13; PH12, PH14 | `pmu_vbus_det_gpio`; `gpio_power_supply` disabled | none | [D] [2] L2472-2482 |

### Rails
Range = datasheet p.1 (LDOs 0.1 V steps). Flags: AO always-on, BO boot-on. `power_sply` decode: below.
| Rail | Datasheet range, max | Stock flags | Stock consumer | u-boot `power_sply` | Mainline / ReduxOS | Evidence |
|---|---|---|---|---|---|---|
| DCDC1 | 0.5-1.54 V, 4 A | AO, BO, ramp 250 | `cpu-supply` | `dcdc1_mode = 1` | vdd-cpu 0.90-1.16 V, AO | [D] [1] p.1; [2] L2582-2590, L5097; [10] L258 |
| DCDC2 | 0.5-3.4 V, 3 A | AO, BO | none (GPU, sys) | `dcdc2_mode = 1` | vdd-gpu-sys 0.94 V, AO; u-boot SPL sets 940 mV | [D] [10] L265; [15] |
| DCDC3 | 0.5-1.84 V, 1.5 A | AO | DRAM | none | vdd-dram 1.10 V, AO; SPL sets 1100 mV | [D] [5]; [15] |
| DCDC4 | 1.0-3.7 V, 3 A | none | none | none | not described | [D] [2] L2614 |
| RTCLDO | 1.8/2.5/3.0/3.3 V, 30 mA | 1.8 V fixed, AO, BO | RTC | none | not described | [D] [1] p.1, p.24 |
| ALDO1 | 400 mA | none | `mmc2` `vqmmc` (TF2) | none | ReduxOS: `mmc2` `vqmmc` | [D] [2] L3364; [20] L133-150 |
| ALDO2 | 500 mA | none | none | none | unused | [D] |
| ALDO3 | 200 mA | AO, BO | none named | none | upstream unused; ReduxOS AO | [D] [20] L152-159 |
| ALDO4 | 400 mA | AO, BO | codec `avcc` | none | avcc 1.8 V; `mmc1` `vqmmc`; `vcc-pg` | [D] [2] L3002; [10] L225, L291; [14] L26 |
| BLDO1 | 500 mA | none | none | `1800` (off) | unused | [D] [2] L4410; [6] |
| BLDO2 | 200 mA | AO, BO | none | `1001800` (on, 1.8 V) | vcc-pll 1.8 V, AO | [D] [10] L301 |
| BLDO3, BLDO4 | 500 / 400 mA | none | none | none | unused | [D] |
| CLDO1 | 500 mA | none | speaker amp (`allen_amp_power`) | none | vcc-spkr-amp 3.3 V, AO | [D] [2] L3000; [10] L316 |
| CLDO2 | 400 mA | none | none | none | unused | [D] |
| CLDO3 | 500 mA | AO, BO, ramp 2500 | I/O | none | vcc-io 3.3 V, AO; `mmc0` `vmmc` | [D] [10] L209, L327 |
| CLDO4 | 500 mA | none | Wi-Fi/BT (`wlan_power`), camera iovdd | `1103300` (on, 3.3 V) | vcc-wifi 3.3 V; `mmc1` `vmmc` | [D] [2] L4344, L4411; [14] L25 |
| CPUSLDO | 0.5-1.4 V, 30 mA (from DCDC3) | AO, BO | none | none | 0.9 V, AO, BO | [D] [1] p.1; [10] L352 |
| Boost / VBUS | 4.55-5.51 V (REG1E) | `drivevbus`, `x-powers,drive-vbus-en` | `ehci0`/`ohci0` `drvvbus` | none | `boost` 5.0-5.2 V, no consumer in ReduxOS | [D] [1] p.40; [2] L2889, L2900 |

**`power_sply` encoding** [D] from the BSP u-boot [6] (`axp_set_power_supply_output`): a `*_vol` value above 10000 means "switch on", and the voltage is the value modulo 10000; a value of 10000 or less sets the voltage and switches the rail **off** ([7] `pmu_axp2202_set_voltage`). So BLDO1 = 1.8 V off, BLDO2 = 1.8 V on, CLDO4 = 3.3 V on. That the stock u-boot uses this same code is [I]. What `dcdcN_mode = 1` writes is not in [7]; datasheet REG81 selects fixed PWM or auto mode (p.24) [I].

## How the stock firmware drives it
- **Power key** [D] [2] L2564-2578: `pmu_powkey_on_time` 512 ms, `long_time` 1500 ms, `off_time` 6000 ms, `off_en` 1, `off_func` 0 (power off), wake on both edges. The BSP driver [8] (`axp2202_config_set`) writes REG26 and REG22. Its mapping turns 512 ms into ONLEVEL field 10b, which the datasheet reads as **1 s** (p.43); 1500 ms gives IRQLEVEL 1.5 s; 6000 ms gives OFFLEVEL 6 s; REG22[1] = 1 enables power-off at OFFLEVEL [D] [8] [I that stock does the same].
- **Datasheet key registers** [D] [1]: REG26 ONLEVEL [1:0] 128 ms/512 ms/1 s/2 s, e-fuse default 10b (1 s); OFFLEVEL [3:2] 4/6/8/10 s, default 6 s; IRQLEVEL [5:4] 1/1.5/2/2.5 s, default 1.5 s (p.43). REG22[1] "PWRON > OFFLEVEL as POWEROFF source", e-fuse default 0 (p.41-42). All reset only at POR (§6.5.4.6, p.23: power below UVLO, or holding the key 16 s with REG27[2] = 1, default on).
- **Charger** [D] [2] L2486-2560, [3]: `pmu_init_chgvol` 4100 mV (REG64 = 001b, 4.1 V); `pmu_runtime/suspend/shutdown_chgcur` 1500 mA, which the stock kernel writes as 1472 mA (REG62 is 64 mA steps, p.54) ([3], stock kernel decomp); capacity `pmu_battery_cap` 0xBB8 = 3000 mAh in the 202505 DT (G4 lists 3300 for V1.0.6); `pmu_battery_rdc` 170 mOhm; low-battery warning 15 %, shutdown 0 % (REG1B). `charger0/pmu_safe_vol` 3450 mV is read by the BSP u-boot to hold the backlight off on a low battery [6].
- **USB input** [D] [2] L2466-2470: PC port 4600 mV / 500 mA, adapter 4200 mV / 2500 mA, `pmu_usb_typec_used = 1`. The datasheet IINDPM (REG17) range is 100-3250 mA; §6.5.3.3 says 100 mA steps, the register table says 50 mA (p.20 vs p.38).
- **Fuel gauge** [3]: % comes from the PMIC gauge (REGA4). At probe the stock kernel loads a 128-byte battery model (`axp2202-parameter/battery-model`, [2] L5649) into REGA1/REGA2. The 32 `pmu_bat_para*` OCV points are not read by the kernel.
- **Battery temperature off** [D] `pmu_bat_temp_enable = 0`, JEITA off; [V] stock `temp` reads a fixed 300 under load and charging (Redux hardware-map).
- **Rumble** [3][4]: the battery driver owns PWM2 (PH2), 500,000 ns period (2 kHz), duty = level %; sysfs `axp2202-battery/moto` and `EV_FF` on the joypad. [V] it rumbles (2917a5c #7).
- **LEDs and lid** [V]: `work_led` 0 turns the green LED off, `lowpwr_led` 1 lights red (2917a5c #5, #6); `hallkey` reads 1 open, 0 closed (Redux hardware-map, 2026-11-10).

## Power-up sequencing (datasheet)
- From battery only, BATFET is off until the key is pressed or VBUS arrives (§6.5.2, p.19). Power-on sources: key held longer than ONLEVEL, VBUS rising, battery rising, IRQ low 16 ms, charged above 3.3 V (§6.5.4.2, p.20). REG20 reports which one (p.40-41).
- Figure 6-1 (p.21): VRTC rises within 1 ms of VSYS; the first DCDC/LDO starts about 10 ms after the internal power enable; outputs then start one sequence step apart (Tstartup-interval); PWROK goes high TPWROK-dly after the last. No numbers are given for those two times.
- The default voltage and start step (0-7; 7 = not started) of every rail are **"Customization"** (e-fuse, Table 6-2, p.23-24 and §6.6). The normal sequence is not readable from any documented register. Fast power-on (REG2B-REG2F, 0.4 ms steps) is off by default (REG2F[5] = 0, p.46).
- Consequence for Wi-Fi/BT [I]: whether CLDO4 (chip power) and ALDO4 (its 1.8 V SDIO/PG I/O) come up at power-on, and in which order, is set by e-fuse. Stock u-boot then forces CLDO4 on at 3.3 V; mainline u-boot touches only DCDC1-3 [15][16]; Linux enables CLDO4 through `mmc1` `vmmc` and ALDO4 through `avcc`/`vqmmc`/`vcc-pg`. Order between the two in Linux is not defined by the DT. See [rtl8821cs.md](rtl8821cs.md).
- Power-off: REG24[0] chooses "all at once" (default) or reverse order (p.42).

## How other projects handle it
- **Mainline Linux** [9]-[11]: `axp20x` MFD with regulator, PEK, ADC, USB-power and battery cells. Its regmap lets Linux write only 0x08-0x0B, 0x15-0x1E, 0x24, IRQ, TS, charger, rail, ADC and Type-C registers ([11] L221-234). So REG22/REG26/REG27 are never written. `axp20x-pek` uses the AXP20x `startup` table on register 0x36, which is not the AXP717 key register [D] [9] L53-58, [I] the sysfs attribute is wrong on this PMIC. `axp20x_power_off` writes 0x32 bit 7 ([11] L1241-1262); on the AXP717 that write is outside the writable map, so PSCI does the power-off [I]. Battery: CV 4.0/4.1/4.2 V only, CCC from `simple-battery`, `x-powers,no-thermistor` sets REG50[4] ([10] L649-673, L981-1024). No gauge-model loading.
- **Upstream RG35XX DT** [10]: rails as in the table; battery 4.2 V, 1024 mA; USB input limit 1500 mA; `usbotg` peripheral only ("role switch not yet described by the binding").
- **Mainline u-boot v2026.10** [15][16]: SPL sets DCDC2 940 mV and DCDC3 1100 mV (DCDC1 in the table too) and nothing else; SPL lights PI12 (`SPL_SUNXI_LED_STATUS_GPIO=268`).
- **TF-A v2.14.0** [17]: finds the AXP717, sets no rails ("U-Boot takes care of this"), and powers off with REG27 bit 0.
- **ROCKNIX** [18]: upstream rail map and battery (4.2 V, 1024 mA). u-boot adds `0002-sunxi-axp717-charge-only-boot`: with `AXP_DISABLE_BOOT_ON_POWERON=y`, if REG20 says VBUS was the only power-on cause, it powers off again. Its u-boot status LED is PI11 (`LED_STATUS_BIT=267`), not PI12 in SPL. Rumble at PWM2, 1,000,000 ns period (0150). OTG host with PI16 VBUS and PI4 ID (0152). Same PEK wake patch as ReduxOS (0157).
- **Knulli** [19]: runs the stock 4.9.170 kernel, so stock PMIC behaviour; its `power-led` script toggles `axp2202-battery/work_led`.
- **muOS, Batocera**: not read in this pass.

## ReduxOS today
- DT [20]: includes upstream RG35XX-SP; `&battery` 4100 mV, 3000 mAh, 170 mOhm, CCC stays 1024 mA "until a charging-temperature check" (L118-131); `&reg_aldo3` always-on (L152-159); TF2 `vqmmc` ALDO1 (L133-150). Rumble `pwm-vibrator` on PWM2, 500 us, in `sun50i-h700-redux-display.dtsi` L35-44. USB stays peripheral (no `usbotg` override) [D].
- Kernel config [21]: `AXP20X_ADC`, `AXP20X_POWER`, `BATTERY_AXP20X`, `INPUT_AXP20X_PEK`, `PWM_SUN8I`, `INPUT_PWM_VIBRA` as modules.
- Patch `kernel/patches/0008`: the PEK drops the key press that woke the system (from ROCKNIX 0157).
- u-boot [22]: upstream `anbernic_rg35xx_h700_defconfig` plus `uboot/config/`; no AXP717 change beyond DCDC2/DCDC3 (LPDDR3 build: DCDC3 1.2 V).
- [V] Bench: `axp20x-pek`, `gpio-keys-lid` and `pwm-vibrator` inputs present (bench4 row 6); battery 43 % discharging (bench4 row 12); power-key wake from s2idle and clean `reboot: Power down` (bench5 rows 4, 5, 7); powers on with a **short** key press, ROCKNIX needs a long press (bench9 notes).

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues; status) |
|---|---|---|
| E-fuse start sequence and default voltage per rail on this board | Wi-Fi/BT cold-boot failures (bench 8/9) may depend on CLDO4/ALDO4 order and timing | Datasheet: exhausted (says "Customization"). Next: Anbernic/X-Powers ordering code on the chip (board photos), BSP boot0 PMU table (KR `stock-cpu-bin-decoder-and-dcdc2.md` notes boot0 has an AXP2202 driver, not decoded), upstream DT comments ("1.8v - unused") and their mailing-list threads |
| Why ROCKNIX needs a longer press than ReduxOS | Same PMIC and no software write to REG26 in either | Read so far: mainline Linux, u-boot, TF-A, ROCKNIX u-boot patch: none writes REG26 [D]. [I] candidates: ROCKNIX's charge-only check in SPL, or later visible feedback (PI11 in u-boot proper vs PI12 in SPL). Next: ROCKNIX u-boot full config and `bootloader/update.sh`, ROCKNIX issue tracker. Then: needs a device check (only after the source avenues above are reported exhausted) |
| ONLEVEL/OFFLEVEL/REG22 values under ReduxOS | 6 s forced-off works only if REG22[1] = 1, which mainline never sets | BSP [8] says stock leaves REG22[1] = 1 and REG26 = 1 s/1.5 s/6 s, kept until POR; confirm in the stock 4.9 kernel decomp (`axp2101-pek` config function). Then: needs a device check (only after the source avenues above are reported exhausted) |
| Stock `dcdc1_mode`/`dcdc2_mode = 1` effect | PWM vs auto mode changes ripple and idle power | A BSP u-boot with `pmu_set_dcdc_mode` for AXP2202 (not in [7]); stock u-boot decomp |
| ALDO3 consumer and voltage | ReduxOS keeps it on blindly | Stock DT exhausted (no consumer); board photos/schematic of the RG35XX family; ROCKNIX/upstream threads |
| Gauge accuracy without the stock battery model | % may drift on mainline | G4 [3]; DR note on REGA1/REGA2; any upstream series adding model load |
| CHGLED pin wiring and charge indication | REG70 behaviour vs the PI11/PI12 LEDs | Board photos; stock `pmu_chgled_*` = 0 [D] |
| Safe charge current (1500 vs 1024 mA) | Charge time vs cell temperature, with no battery NTC | Battery cell label/datasheet (board photos); stock chooses 1500 mA [D] |

## Sources
1. AXP717 Datasheet V1.2, X-Powers: https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf
2. Stock DT 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts
3. G4 battery gauge: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g4-battery-gauge.md
4. G5/G6 audio and rumble: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g5-g6-audio-rumble.md
5. W3.3 DT diff, table 4: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md
6. BSP u-boot-2018 `board/sunxi/power_manage.c` L66-140: https://github.com/launchfur/u-boot/blob/5cfb401f5f4dbcebe4a0f0a3e047b4da57925198/board/sunxi/power_manage.c
7. BSP u-boot-2018 `drivers/sunxi_power/pmu_axp2202.c` L44-82, L156-237: https://github.com/launchfur/u-boot/blob/5cfb401f5f4dbcebe4a0f0a3e047b4da57925198/drivers/sunxi_power/pmu_axp2202.c
8. BSP power-key driver, `axp2202_config_set` L634-707: https://github.com/radxa/allwinner-bsp/blob/2045a3ca2a01f088c0314dc924bda59d154e363e/drivers/power/power_key/axp2101-pek.c
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/input/misc/axp20x-pek.c#L53
10. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L230 (and `drivers/power/supply/axp20x_battery.c#L649`, `drivers/regulator/axp20x-regulator.c#L789`)
11. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mfd/axp20x.c#L221
12. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L1051
13. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-sp.dts#L14
14. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts#L24
15. https://github.com/u-boot/u-boot/blob/v2026.10/configs/anbernic_rg35xx_h700_defconfig
16. https://github.com/u-boot/u-boot/blob/v2026.10/drivers/power/axp_spl.c#L25
17. https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/sun50i_h616/sunxi_power.c#L220
18. ROCKNIX `projects/ROCKNIX/devices/H700/` at 19d2594: https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700
19. Knulli `board/batocera/allwinner/h700/` at ab3a680: https://github.com/knulli-cfw/distribution/tree/ab3a6809286b3cff1648fb8c96a0200bc869beb6/board/batocera/allwinner/h700
20. [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts), [`kernel/dts/sun50i-h700-redux-display.dtsi`](../../kernel/dts/sun50i-h700-redux-display.dtsi)
21. [`kernel/config/rg34xxsp.config`](../../kernel/config/rg34xxsp.config), [`kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch`](../../kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch)
22. [`uboot/config/rg34xxsp.config`](../../uboot/config/rg34xxsp.config), [`docs/build.md`](../build.md)
23. Bench [V]: `reduxos-bench/bench4-2026-12-08.md` rows 6, 12; `bench5-2026-12-09.md` rows 4, 5, 7; `bench9-results.md` "Bench notes". Redux hw-result: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-17-owner-hw-result-2917a5c.md and https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/hardware-map.md
