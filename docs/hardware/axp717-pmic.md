# AXP717 PMIC: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- X-Powers AXP717 PMIC (stock calls it `axp2202`) on the SoC's r_i2c bus (stock `twi5`, PL0/PL1) at 0x34; IRQ to the R-domain NMI controller, level low [D].
- It makes every board rail (4 DCDC, 14 LDO, RTC LDO, boost), charges the single-cell battery, runs the fuel gauge and reads the power key [D].
- ReduxOS uses the upstream RG35XX tree's rail map, adds ALDO3 always-on and ALDO1 for TF2, caps charge at 4.10 V and keeps 1024 mA charge current [D].
- Power-off works through PSCI: TF-A writes REG27[0]. Mainline Linux's own AXP power-off writes a register the AXP717 does not have [D]. Clean power-off is [V].
- Mainline Linux and mainline u-boot never write the power-key time registers (REG22, REG26). Those keep whatever the e-fuse or the last vendor-kernel OS left (stock: 1 s power-on press; muOS: 128 ms) until a POR [D].
- Top unknowns: the e-fuse power-up sequence and default voltages (not published), and the actual REG26 value behind the short-press (ReduxOS) vs long-press (ROCKNIX) observation.

## Datasheets and primary sources
- AXP717 datasheet V1.2 (X-Powers, official; third-party mirror) [1]. Pages below are its printed page numbers.
- Stock vendor DT, firmware 202505 [2]. Stock kernel decomp: KR notes G4 (gauge), G5/G6 (rumble), W3.3 table 4 (rails) [3][4][5].
- Allwinner BSP sources: brandy-2.0 u-boot-2018 `power_manage.c` and `pmu_axp2202.c` [6][7][26]; BSP power-key and charger drivers with AXP2202 support [8][27].
- Stock binaries, read statically: muOS ships the vendor RG34XX-SP boot package [24]. Its `kernel.bin` has the same version string as stock `boot.img` (`4.9.170 #9 SMP PREEMPT Tue May 26 15:49:58 CST 2026`, Redux `stock-kernel-ghidra.md`). Its `u-boot.fex` is `U-Boot 2018.05 (May 26 2026 - 15:48:53 +0800)`. These binaries were only searched for strings and disassembled, never run. KR's `tools/kallsyms_49.py` gives the symbols.
- Mainline Linux at the ReduxOS pin `97d73c8` [9]-[14]; its commits and review threads [28][29]; mainline u-boot v2026.10 [15][16]; TF-A v2.14.0 [17].
- ROCKNIX `19d2594` (2026-12-11) [18]; Knulli `ab3a680` (2026-06-16) [19]; muOS `f2665cd` (2026-12-13) [24]; Batocera `d40424c` (2026-12-11) [25]. Vendor product page [30].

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
| ALDO3 | 200 mA | AO, BO | none named | none | upstream "1.8v - unused"; ReduxOS AO | [D] [20] L152-159; [29] |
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

Upstream's "1.8v / 2.8v / 1.2v / 3.3v - unused" comments on the unused rails are "voltages set for currently unused regulators from vendor BSP", in the v4 changelog of the RG35XX DT series. The same series found the boost default to be 5.126 V [D] [29]. These are RG35XX-family values, not RG34XX-SP measurements.

**`power_sply` encoding** [D] from the BSP u-boot [6] (`axp_set_power_supply_output`): a `*_vol` value above 10000 means "switch on", and the voltage is the value modulo 10000. A value of 10000 or less sets the voltage and switches the rail **off** ([7] `pmu_axp2202_set_voltage`). So BLDO1 = 1.8 V off, BLDO2 = 1.8 V on, CLDO4 = 3.3 V on. The stock u-boot uses this code [D]: its binary [24] holds the same strings (`/soc/%s_power_sply`, `%s = %d, onoff=%d`, `[axp][err]: unable to onoff %s`, `dcdc1_mode`, `bc12_mode`).

**`dcdcN_mode = 1`** [D] [26]: `pmu_axp2202_set_dcdc_mode` sets REG81 bit 2 (DCDC1) or bit 3 (DCDC2). The datasheet reads that as "Always PWM" instead of auto PWM/PFM (REG81, p.57). So stock runs the CPU and GPU/sys bucks in forced PWM, and mainline leaves the reset default (auto). The same BSP function then calls `pmu_axp2202_set_bc12_mode` with the DCDC name; that name matches no case, so bit 0 of REG0B is written with the mode value. REG0B bit 0 is "Watchdog enable" (p.37) [D code reading, I effect].

## How the stock firmware drives it
- **Power key** [D] [2] L2564-2578: `pmu_powkey_on_time` 512 ms, `long_time` 1500 ms, `off_time` 6000 ms, `off_en` 1, `off_func` 0 (power off), wake on both edges. The stock kernel's `axp20x_pek_probe` (kallsyms 0xffffff80085c9950; the AXP2202 branch is at +0x35c to +0x4f4 and +0x8b0) writes these registers [D, disassembly of [24]]:
  - It sets IRQ enable 0x41 bits 3:0.
  - It writes REG26[1:0] from `on_time`: 127 ms or less gives 00, 511 or less gives 01, 999 or less gives 10, anything else gives 11. Stock 512 ms therefore lands on field 10b, which the datasheet reads as **1 s** (p.43).
  - It writes REG26[5:4] = (long_time - 1000) / 500, clamped to 1000-2500 ms, so 1.5 s.
  - It writes REG22[1] = `off_en`, REG22[0] = `off_func`, and REG26[3:2] = (off_time - 4000) / 2000, clamped to 4000-10000 ms, so 6 s.
  - This matches the BSP source [8].
- **Datasheet key registers** [D] [1]: REG26 ONLEVEL [1:0] 128 ms/512 ms/1 s/2 s, e-fuse default 10b (1 s); OFFLEVEL [3:2] 4/6/8/10 s, default 6 s; IRQLEVEL [5:4] 1/1.5/2/2.5 s, default 1.5 s (p.43). REG22[1] "PWRON > OFFLEVEL as POWEROFF source", e-fuse default 0 (p.41-42). All reset only at POR (§6.5.4.6, p.23: power below UVLO, or holding the key 16 s with REG27[2] = 1, default on).
- **Charger** [D] [2] L2486-2560, [3]: `pmu_init_chgvol` 4100 mV (REG64 = 001b, 4.1 V); `pmu_runtime/suspend/shutdown_chgcur` 1500 mA, which the stock kernel writes as 1472 mA (REG62 is 64 mA steps, p.54) ([3], stock kernel decomp); capacity `pmu_battery_cap` 0xBB8 = 3000 mAh in the 202505 DT, while G4 (V1.0.6), muOS's RG34XX-SP DT (0xCE4, [24] L2766) and the vendor product page (3300 mAh, charging "5V/1.5A" [30]) all say 3300; `pmu_battery_rdc` 170 mOhm; low-battery warning 15 %, shutdown 0 % (REG1B). `charger0/pmu_safe_vol` 3450 mV is read by the BSP u-boot to hold the backlight off on a low battery [6].
- **USB input** [D] [2] L2466-2470: PC port 4600 mV / 500 mA, adapter 4200 mV / 2500 mA, `pmu_usb_typec_used = 1`. The datasheet IINDPM (REG17) range is 100-3250 mA; §6.5.3.3 says 100 mA steps, the register table says 50 mA (p.20 vs p.38).
- **Fuel gauge** [3]: % comes from the PMIC gauge (REGA4). At probe the stock kernel loads a 128-byte battery model (`axp2202-parameter/battery-model`, [2] L5649) into REGA1/REGA2. The 32 `pmu_bat_para*` OCV points are not read by the kernel.
- **Battery temperature off** [D] `pmu_bat_temp_enable = 0`, JEITA off. [V] stock `temp` reads a fixed 300 under load and charging (Redux hardware-map). Upstream added `x-powers,no-thermistor` for the RG35XX series because the TS pin "is not connected to anything" and some units' e-fuse is misprogrammed ([28] c2eedcafb0e2 and its driver patch). So there is no battery NTC on the family [D upstream statement, I for the SP].
- **Charge LED** [D] [27] L1485-1492: the BSP charger writes REG70 only when `pmu_chgled_func` is non-zero. Stock sets 0, so REG70 keeps its e-fuse default (000b, "type A", p.56). Upstream says the RG35XX has three LEDs: "an orange one that is controlled directly by the PMIC" (CHGLED), plus green and red on GPIOs ([28] 3fbbd1254d5d).
- **Rumble** [3][4]: the battery driver owns PWM2 (PH2), 500,000 ns period (2 kHz), duty = level %; sysfs `axp2202-battery/moto` and `EV_FF` on the joypad. [V] it rumbles (2917a5c #7).
- **LEDs and lid** [V]: `work_led` 0 turns the green LED off, `lowpwr_led` 1 lights red (2917a5c #5, #6); `hallkey` reads 1 open, 0 closed (Redux hardware-map, 2026-11-10).

## Power-up sequencing (datasheet)
- From battery only, BATFET is off until the key is pressed or VBUS arrives (§6.5.2, p.19). Power-on sources: key held longer than ONLEVEL, VBUS rising, battery rising, IRQ low 16 ms, charged above 3.3 V (§6.5.4.2, p.20). REG20 reports which one (p.40-41).
- Figure 6-1 (p.21): VRTC rises within 1 ms of VSYS; the first DCDC/LDO starts about 10 ms after the internal power enable; outputs then start one sequence step apart (Tstartup-interval); PWROK goes high TPWROK-dly after the last. No numbers are given for those two times.
- The default voltage and start step (0-7; 7 = not started) of every rail are **"Customization"** (e-fuse, Table 6-2, p.23-24 and §6.6). The normal sequence is not readable from any documented register. Fast power-on (REG2B-REG2F, 0.4 ms steps) is off by default (REG2F[5] = 0, p.46). The stock u-boot identifies the part as `AXP2202 VER_A` (string in [24]). No public X-Powers or Allwinner table maps a variant to its sequence, and none of the BSP trees read [6][7][8][26][27] contains one. The mainline u-boot SPL patch says only that "the DRAM rail is often not setup correctly at reset time" [D]. Its Kconfig default of 1000 mV for DCDC2 is u-boot's choice, not an e-fuse value.
- Consequence for Wi-Fi/BT [I]: whether CLDO4 (chip power) and ALDO4 (its 1.8 V SDIO/PG I/O) come up at power-on, and in which order, is set by e-fuse. Stock u-boot then forces CLDO4 on at 3.3 V; mainline u-boot touches only DCDC1-3 [15][16]; Linux enables CLDO4 through `mmc1` `vmmc` and ALDO4 through `avcc`/`vqmmc`/`vcc-pg`. Order between the two in Linux is not defined by the DT. See [rtl8821cs.md](rtl8821cs.md).
- Power-off: REG24[0] chooses "all at once" (default) or reverse order (p.42).

### What `systemctl poweroff` and a later key press do to the rails
- **Path** [D]: Linux's own AXP power-off writes 0x32, which is not writable on the AXP717, so the PSCI `SYSTEM_OFF` handler does the work. TF-A v2.14.0 `sunxi_system_off` calls `sunxi_power_down`, which sets REG27 bit 0 ("Soft PWROFF") for an AXP717 ([17] L243-265; `plat/allwinner/common/sunxi_native_pm.c` L41-51). That ReduxOS, with no SCP firmware, takes the native PSCI path is [I].
- **Rails in the off state** [D] [1]: "When at off state, all voltage outputs are turned off except RTCLDO" (§6.5.4, p.20). So **BLDO2 (VCC-PLL), CLDO4 (Wi-Fi/BT power), ALDO4 (Wi-Fi I/O, PG bank), CLDO3 (vcc-io) and all DCDCs drop**. Only VRTC stays. Internal off-discharge for DCDC/LDO is on by default (REG10[2] = 1, p.37). The datasheet gives no discharge time; the bench protocol's 30 s wait before the key press is far longer than any plausible discharge [I].
- **Registers** [D] [1]: the rail enable bits (REG80, REG90/REG91) and rail voltages (REG83-REG9F) are "System Reset" fields with e-fuse defaults (p.56-64). So every power-off returns them to the e-fuse state, and the next power-on raises rails in the e-fuse order before any software runs. REG26/REG22 and other "POR" fields keep their values (§6.5.4.5-6, p.22-23).
- **Conclusion for the bench "cold" boots** [D datasheet, I applied]: a `systemctl poweroff` followed by a key press is a real power cycle for the Wi-Fi/BT chip (CLDO4/ALDO4) and for VCC-PLL (BLDO2). It is not a battery-level POR, since RTCLDO and the POR registers stay. Anything that survives such a cycle must live on VRTC (RTCLDO). The datasheet lists VRTC's application as "RTC" (Table 6-2, p.24). Which H616 domain VRTC feeds, and whether the RTC block's 32 kHz fan-out register sits on it, is a SoC question for the clock-32k note, not answered here.
- **Warm reboot is different** [D]: TF-A's `sunxi_system_reset` only arms the SoC watchdog (`sunxi_native_pm.c` L53-60), so `reboot` never touches the PMIC rails. muOS reboots through REG27 = 0x02 because "a warm SoC reset can leave the H700 DRAM in a state which the bootloader cannot retrain" [24].
- **ReduxOS u-boot and `AXP_DISABLE_BOOT_ON_POWERON`** [D]: ReduxOS does not set it. It is absent from `uboot/config/rg34xxsp.config`, `lpddr3.config` and `build-uboot.sh` [22]. At u-boot v2026.10 the option `depends on AXP209_POWER || AXP221_POWER || AXP809_POWER || AXP818_POWER` (`arch/arm/mach-sunxi/Kconfig` L968-975), so `olddefconfig` would drop it under `AXP717_POWER` anyway. The generic path in `board/sunxi/board.c` L592-600 (read `AXP_POWER_STATUS`, write 0x32 bit 7) is therefore not built for ReduxOS. If it were, the 0x32 write would hit no AXP717 register. Only ROCKNIX and Batocera, with their AXP717 patch, use this option [18][25].

## How other projects handle it
- **Mainline history** [28][29]: the AXP717 MFD and regulator support (2024-03) "covers the regulator, interrupts and power key devices"; no AXP717 start-up table was added to `axp20x-pek`. The charger series (Chris Morgan, v4 2024-08-21) set 1024 mA and 4.2 V with no reason given in the patch or its review. The RG35XX DT moved from RSB to r_i2c because the RG35XX-SP has an RTC on r_i2c. CPUSLDO is always-on because "GPIO detection logic in the bootloader was inconsistent" without it (no schematic). As of patchwork on 2026-12-07, no posted series loads the AXP717 gauge model.
- **Mainline Linux** [9]-[11]: `axp20x` MFD with regulator, PEK, ADC, USB-power and battery cells. Its regmap lets Linux write only 0x08-0x0B, 0x15-0x1E, 0x24, IRQ, TS, charger, rail, ADC and Type-C registers ([11] L221-234). So REG22/REG26/REG27 are never written. `axp20x-pek` uses the AXP20x `startup` table on register 0x36, which is not the AXP717 key register [D] [9] L53-58, [I] the sysfs attribute is wrong on this PMIC. `axp20x_power_off` writes 0x32 bit 7 ([11] L1241-1262); on the AXP717 that write is outside the writable map, so PSCI does the power-off [I]. Battery: CV 4.0/4.1/4.2 V only, CCC from `simple-battery`, `x-powers,no-thermistor` sets REG50[4] ([10] L649-673, L981-1024). No gauge-model loading.
- **Upstream RG35XX DT** [10]: rails as in the table; battery 4.2 V, 1024 mA; USB input limit 1500 mA; `usbotg` peripheral only ("role switch not yet described by the binding").
- **Mainline u-boot v2026.10** [15][16]: SPL sets DCDC2 940 mV and DCDC3 1100 mV (DCDC1 in the table too) and nothing else; SPL lights PI12 (`SPL_SUNXI_LED_STATUS_GPIO=268`).
- **TF-A v2.14.0** [17]: finds the AXP717, sets no rails ("U-Boot takes care of this"), and powers off with REG27 bit 0.
- **ROCKNIX** [18]: upstream rail map and battery (4.2 V, 1024 mA). u-boot adds `0002-sunxi-axp717-charge-only-boot`: with `AXP_DISABLE_BOOT_ON_POWERON=y`, if REG20 says VBUS was the only power-on cause, it powers off again. ROCKNIX uses u-boot v2026.01, and its defconfig has no `SPL_SUNXI_LED_STATUS`. Its only boot LED is PI11 in u-boot proper (`LED_STATUS_BIT=267`, state on). Under ReduxOS, SPL lights PI12 (green) [D]. Unpatched TF-A 2.15. The `h700-suspend-stub` package source could not be fetched (codeload refused). Rumble at PWM2, 1,000,000 ns period (0150). OTG host with PI16 VBUS and PI4 ID (0152). Same PEK wake patch as ReduxOS (0157). Its docs say to shut down with a "10s long press on power" [31].
- **Batocera** [25]: carries the same H700 kernel patches as ROCKNIX (same numbers). Its u-boot has the same charge-only patch and the PI11 u-boot LED. It adds a TF-A PSCI system-suspend SRAM stub (0003), which touches no PMIC register [D].
- **Knulli** [19]: runs the stock 4.9.170 kernel, so stock PMIC behaviour; its `power-led` script toggles `axp2202-battery/work_led`.
- **muOS** [24]: runs the vendor kernel and u-boot with its own DT. For the RG34XX-SP (and the RG35XX-SP, RG35XX-2024, RG34XX-H) it sets `pmu_powkey_on_time = 0x7f` (so ONLEVEL 128 ms), `pmu_powkey_off_en = 0` (no forced-off at OFFLEVEL) and `off_time = 0x6000` (clamped to 10 s) (L2843-2847). It reboots by writing REG27 = 0x02 over i2c-5 (`config/board/pmic_restart`, `script/system/halt.sh`), "a one-shot hardware restart" that keeps VRTC. Rumble, LEDs and battery go through the stock `axp2202-battery` sysfs files.

## ReduxOS today
- DT [20]: includes upstream RG35XX-SP; `&battery` 4100 mV, 3000 mAh, 170 mOhm, CCC stays 1024 mA "until a charging-temperature check" (L118-131); `&reg_aldo3` always-on (L152-159); TF2 `vqmmc` ALDO1 (L133-150). Rumble `pwm-vibrator` on PWM2, 500 us, in `sun50i-h700-redux-display.dtsi` L35-44. USB stays peripheral (no `usbotg` override) [D].
- Kernel config [21]: `AXP20X_ADC`, `AXP20X_POWER`, `BATTERY_AXP20X`, `INPUT_AXP20X_PEK`, `PWM_SUN8I`, `INPUT_PWM_VIBRA` as modules.
- Patch `kernel/patches/0008`: the PEK drops the key press that woke the system (from ROCKNIX 0157).
- u-boot [22]: upstream `anbernic_rg35xx_h700_defconfig` plus `uboot/config/`; no AXP717 change beyond DCDC2/DCDC3 (LPDDR3 build: DCDC3 1.2 V).
- [V] Bench: `axp20x-pek`, `gpio-keys-lid` and `pwm-vibrator` inputs present (bench4 row 6); battery 43 % discharging (bench4 row 12); power-key wake from s2idle and clean `reboot: Power down` (bench5 rows 4, 5, 7); powers on with a **short** key press, ROCKNIX needs a long press (bench9 notes).

## Unknowns
| Unknown | Why it matters | Status and next source |
|---|---|---|
| E-fuse start sequence and default voltage per rail | Wi-Fi/BT cold-boot failures (bench 8/9) may depend on CLDO4/ALDO4 order and timing | Exhausted: datasheet ("Customization"), BSP u-boot/kernel trees [6][7][8][26][27], stock u-boot strings (`VER_A` only), upstream threads [28][29], u-boot SPL patch, web search for X-Powers variant tables (none public). One source left: the stock boot0 AXP2202 driver (KR noted it, not decoded). Then: needs a device check (only after the source avenues above are reported exhausted) |
| REG26 value behind the short press (ReduxOS) vs long press (ROCKNIX) | Explains bench 9; nothing in either OS writes REG26 | Closed in part: no mainline Linux, u-boot, TF-A, ROCKNIX or Batocera code writes REG26 or REG22 [D]. REG26 survives soft power-off until POR, so it holds the last vendor-kernel value: stock 1 s, muOS 128 ms [D]. [I] The two observations can come from different REG26 contents (another OS in between, or a POR) or from feedback timing (ReduxOS lights PI12 in SPL; ROCKNIX lights PI11 only in u-boot proper). ROCKNIX's charge-only check cannot need a long press: a key start sets REG20 bit 0 [D] p.41. Exhausted at source. Needs a device check (only after the source avenues above are reported exhausted) |
| REG22/REG26 under ReduxOS | 6 s forced-off works only if REG22[1] = 1 | Closed at source: stock kernel writes REG22[1] = 1, OFFLEVEL 6 s, ONLEVEL 1 s; muOS writes REG22[1] = 0, 10 s, 128 ms; mainline writes neither [D]. Which value a unit holds depends on its history (above) |
| Stock `dcdcN_mode = 1` | Ripple and idle power | Closed: REG81 forced PWM on DCDC1/DCDC2 [D] [26], applied by the stock u-boot (strings [24]) |
| ALDO3 consumer | ReduxOS keeps it on blindly | Upstream: "1.8v" from the vendor BSP, consumer unknown, no schematic [29]. Stock DT has no consumer and no `gpio_bias` [2]. [I] The datasheet suggests ALDO3 for "VCC-USB/VCC-PL" (Table 6-2, p.24), and A133 boards in muOS set `pl_supply = "aldo3_vol"`, but those are another SoC. Next source: RG34XX-SP or RG35XX board photos (iFixit RG35XXSP guide shows none; none found by search) |
| Gauge accuracy without the stock model | % may drift on mainline | Closed at source: no upstream series loads the model (patchwork, 2026-12-07) [28]; stock loads it [3]. Remaining: needs a device check (only after the source avenues above are reported exhausted) |
| CHGLED wiring on the RG34XX-SP | REG70 vs the PI11/PI12 LEDs | RG35XX family: orange LED on CHGLED [D] [28]; stock leaves REG70 at its e-fuse default [27]. Hardware-map and hw-results list only green and red on the SP. Next source: SP board photos (none found) |
| Safe charge current (1500 vs 1024 mA) | Charge time vs cell heating, with no NTC | Vendor: 3300 mAh cell, "5V/1.5A" input [30]; stock 1500 mA (about 0.45 C, [I]); upstream gave no reason for 1024 mA [28]. Exhausted: product page, handhelds.wiki, iFixit, upstream review. Next source: cell label photo (none found) |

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
17. https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/sun50i_h616/sunxi_power.c#L220 (also `plat/allwinner/common/sunxi_native_pm.c` at the same tag; u-boot `arch/arm/mach-sunxi/Kconfig` and `board/sunxi/board.c` at v2026.10)
18. ROCKNIX `projects/ROCKNIX/devices/H700/` at 19d2594: https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700
19. Knulli `board/batocera/allwinner/h700/` at ab3a680: https://github.com/knulli-cfw/distribution/tree/ab3a6809286b3cff1648fb8c96a0200bc869beb6/board/batocera/allwinner/h700
20. [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts), [`kernel/dts/sun50i-h700-redux-display.dtsi`](../../kernel/dts/sun50i-h700-redux-display.dtsi)
21. [`kernel/config/rg34xxsp.config`](../../kernel/config/rg34xxsp.config), [`kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch`](../../kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch)
22. [`uboot/config/rg34xxsp.config`](../../uboot/config/rg34xxsp.config), [`docs/build.md`](../build.md)
23. Bench [V]: `reduxos-bench/bench4-2026-12-08.md` rows 6, 12; `bench5-2026-12-09.md` rows 4, 5, 7; `bench9-results.md` "Bench notes". Redux hw-result: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-17-owner-hw-result-2917a5c.md and https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/hardware-map.md
24. muOS `MustardOS/internal` at f2665cd (2026-12-13): `device/rg34xx-sp/package/` (`sunxi.dts`, `u-boot.fex`, `kernel.bin` sha256 4f9b9c49...), `device/rg34xx-sp/config/board/pmic_restart`, `script/system/halt.sh`: https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp
25. Batocera at d40424c: https://github.com/batocera-linux/batocera.linux/tree/d40424cb744e618d03e890284c3802feeca4823f/package/batocera/boot/uboot-anbernic-h700 and `board/batocera/allwinner/h700/`
26. BSP u-boot-2018 `pmu_axp2202.c` L410-433 and `pmu_axp2202.h` L85-90 (`AXP2202_DCDC_MODESET` 0x81): https://github.com/aloncpp/r128_sdk/blob/1c28d7544004d37858df5906cfdeb5489199d6ca/lichee/brandy-2.0/u-boot-2018/drivers/sunxi_power/pmu_axp2202.c
27. BSP `axp2202_battery.c` L1485-1492, L1691: https://github.com/radxa/allwinner-bsp/blob/2045a3ca2a01f088c0314dc924bda59d154e363e/drivers/power/supply/axp2202_battery.c
28. Mainline commits (kernel.org): 0923a6c604fc (RG35XX 2024 DTS), c712e5d09856 (r_i2c), 52b14fb18c86 (cpusldo), 3fbbd1254d5d (LED1, CHGLED), c2eedcafb0e2 (no-thermistor), b5bfc8ab2484 and d2ac3df75c3a (AXP717 MFD/regulator): https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/log/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts ; patchwork series 930493 and patches 13772193, 13772192 (charger v4) and reviews: https://patchwork.kernel.org/project/linux-pm/list/
29. RG35XX DT series v6 thread (changelog v3..v4 "voltages set for currently unused regulators from vendor BSP"), message-id 20240427110225.727472-6-ryan@testtoast.com, read via the yhbt.net lore mirror (lore.kernel.org refused): https://yhbt.net/lore/all/20240427110225.727472-6-ryan@testtoast.com/T/
30. Vendor product page (3300 mAh, 5V/1.5A, vibration motor): https://anbernic.com/products/rg34xxsp
31. ROCKNIX H700 install guide: https://rocknix.org/configure/h700-installation/
