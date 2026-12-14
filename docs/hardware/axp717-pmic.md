# AXP717 PMIC: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.

## Summary
- X-Powers AXP717 (stock name `axp2202`) on r_i2c (PL0/PL1) at 0x34, IRQ to the R-domain NMI, level low [D].
- It makes every rail (4 DCDC, 14 LDO, RTCLDO, boost), charges the cell, runs the gauge and reads the power key [D].
- Rail enables and voltages reset to e-fuse values at every PMIC power-off; key timing (REG22/REG26) survives until a POR [D].
- `poweroff` works through PSCI: TF-A sets REG27[0]. `reboot` only fires the SoC watchdog, so the PMIC keeps every rail as Linux left it [D] [V].
- No ReduxOS code (u-boot, TF-A, Linux) writes REG22/REG26, so key behaviour depends on what last wrote them [D].
- Top unknown: the e-fuse start order and default voltage of each rail (not published).

## Datasheets and primary sources
- AXP717 datasheet V1.2 (X-Powers, official; third-party mirror) [1]. Page numbers are the printed footers.
- Stock vendor DT, firmware 202505 [2]. Stock kernels, disassembled only: the 4.9.170 `#9` image that muOS ships for the RG34XX-SP [3] and a 4.9.170 `#19` image [4].
- Allwinner BSP sources: u-boot-2018 `power_manage.c`, `pmu_axp2202.c` [5][6]; kernel power-key and battery drivers [7][8].
- Mainline Linux at the ReduxOS pin `97d73c8` [9]-[14]; u-boot v2026.10 [15]; TF-A v2.14.0 [16]; ReduxOS build files [17]-[19].
- Raw device logs [20]. RTL8821CS datasheet Rev 0.2 [21].

## Wiring and pins
| Signal | Pin or rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| I2C | PL0 SCL, PL1 SDA | `twi@0x07081400` (`twi5`), 200 kHz, `no_suspend` | `r_i2c` | [D] [2] L2434-2449 |
| Address | 0x34 | `pmu` `reg = <0x34>` | `pmic@34` | [D] [2] L2452; [10] |
| IRQ | NMI controller | `interrupts = <0 8>`, `wakeup-source` | `nmi_intc`, level low | [D] [2] L2454-2460 |
| Power key | PMIC PWRON | `powerkey@0` | MFD cell `axp20x-pek` | [D] [2] L2564; [9] L1064-1074 |
| USB ID, VBUS out | PI4, PI16 | `allen_usb_id_det`, `usb_drv_vbus_gpio` | not in ReduxOS DT | [D] [2] L2474 |
| BT reset, wake, host-wake | PG19, PG17, PG16 | `bt_rst_n`, `bt_wake`, `bt_hostwake` | `enable-`, `device-wake-`, `host-wake-gpios` | [D] [2] L4357-4366; [12] |

### Rails
`power_sply` is decoded below. AO = always-on, BO = boot-on.
| Rail | Stock DT flags | Stock consumer | Stock u-boot `power_sply` | Mainline / ReduxOS | Evidence |
|---|---|---|---|---|---|
| DCDC1 | AO, BO | `cpu-supply` | `dcdc1_mode = 1` (forced PWM) | vdd-cpu 0.90-1.16 V, AO | [D] [2] L2580-2588, L5097 |
| DCDC2 | AO, BO | none named | `dcdc2_mode = 1` | vdd-gpu-sys 0.94 V; SPL sets 940 mV | [D] [11]; [15] |
| DCDC3 | AO | none named | none | vdd-dram 1.10 V; SPL sets it (LPDDR3 build 1.20 V) | [D] [11]; [18] |
| DCDC4 | none | none | none | not described | [D] [2] |
| RTCLDO | 1.8 V, AO, BO | none named | none | not described | [D] [2] L2622-2628 |
| ALDO1 | none | `mmc2` `vqmmc` (TF2) | none | ReduxOS: `mmc2` `vqmmc` | [D] [2] L3364; [17] L138-151 |
| ALDO3 | AO, BO | none named | none | upstream unused; ReduxOS AO | [D] [2] L2647-2654; [17] L157-159 |
| ALDO4 | AO, BO | codec `avcc` 1.8 V | none | avcc 1.8 V, `vcc-pg`, `mmc1` `vqmmc`; not AO | [D] [2] L3002-3003; [11]; [12] |
| BLDO1 | none | none | 1.8 V, **off** | unused | [D] [2] L4410 |
| BLDO2 | AO, BO | none named | 1.8 V, **on** | vcc-pll 1.8 V, AO | [D] [2] L4411; [11] |
| CLDO1 | none | amp (`allen_amp_power`) | none | vcc-spkr-amp 3.3 V, AO | [D] [2] L3000; [11] |
| CLDO3 | AO, BO, ramp 2500 | none named | none | vcc-io 3.3 V, AO; `mmc0` `vmmc`; PA/PC/PE/PF/PH/PI banks | [D] [2] L2717-2724; [11] |
| CLDO4 | none | `wlan_power` | 3.3 V, **on** | vcc-wifi 3.3 V; `mmc1` `vmmc` | [D] [2] L4344, L4412; [12] |
| CPUSLDO | AO, BO | none named | none | 0.9 V, AO, BO | [D] [2]; [11] |
| ALDO2, BLDO3, BLDO4, CLDO2 | none | none | none | unused | [D] [2] |

- **`power_sply` encoding** [D] [5] `axp_set_power_supply_output`: a value above 10000 means "on", voltage = value mod 10000; 10000 or less sets the voltage and switches the rail off. So BLDO1 1800 = off, BLDO2 1001800 = 1.8 V on, CLDO4 1103300 = 3.3 V on.
- **`dcdcN_mode = 1`** [D] [6]: sets REG81 bit 2 (DCDC1) or bit 3 (DCDC2), "Always PWM" ([1] p.57). The same function then calls `set_bc12_mode` with a name that matches nothing, so it sets REG0B bit 0 ("Watchdog enable", p.37) [D code; I effect: REG19[0] "Watchdog Module enable" stays 0, so no watchdog runs].
- The datasheet's rail "application suggestions" (Table 6-2, p.23-24: e.g. CLDO4 "LCD", BLDO1 "WIFI") are generic and do not match this board [D].

## How the stock firmware drives it
- **Power key** [D]: stock DT `pmu_powkey_on_time` 512, `long_time` 1500, `off_time` 6000, `off_en` 1, `off_func` 0 ([2] L2564-2573). The BSP `axp2202_config_set` [7] L633-707 maps on_time below 128 to ONLEVEL 00b, below 512 to 01b, below 1000 to 10b, else 11b. So 512 lands on **10b = 1 s** (REG26, p.43). It writes IRQLEVEL (long_time-1000)/500, OFFLEVEL (off_time-4000)/2000, REG22[1] = off_en, REG22[0] = off_func. Both stock kernels carry this code: `cmp w1,#0x7f` then `#0x1ff`, `#0x3e7`, writes to 0x26 and 0x22 in `axp20x_pek_probe` [D disassembly of [3] and [4]].
- **Charger** [D]: CV 4100 mV ([2] `pmu_init_chgvol`; REG64 001b = 4.1 V, p.54). Charge current 1500 mA in DT; the stock `axp2202_set_ichg` writes REG62 = mA/64 (disassembly of [4]: `lsr w3,w3,#6`, reg 0x62, mask 0x3f), so 23 x 64 = **1472 mA**. Capacity 3000 mAh, Rdc 170 mOhm, low warning 15 %, shutdown 0 %.
- **No battery thermistor in use** [D]: `pmu_bat_temp_enable = 0` ([2]). The BSP then sets the TS-disable bit in REG50 and reports a fixed 300 (30.0 C) as temperature ([8] L244-245, L1435-1437). REG50[4] = 1 means "TS pin is an external fixed input and doesn't affect the charger" (p.52).
- **Gauge** [D]: stock DT carries `axp2202-parameter` (L5649). The BSP loads it into the gauge's SRAM through REGA1/REGA2 when the update mark is clear ([8] L872-1013, L1351-1356); the stock kernel holds the matching strings ("axp2202 model update ok"). Mainline reads only REGA4 [13] L543-552.
- **u-boot** [D]: forces BLDO1 off, BLDO2 and CLDO4 on, DCDC1/DCDC2 forced PWM (above). `charger0/pmu_safe_vol` 3450 mV.

## Power-up, power-off and reboot (datasheet and code)
- **Power-on sources** (§6.5.4.2, p.20): key held longer than ONLEVEL, VBUS rising, VBAT rising, IRQ low 16 ms, battery charged above 3.3 V (all but the key are "customization"). REG20 says which one (p.40-41).
- **Start order**: rails "soft boot in preset timing sequence" (p.21). Each rail's default voltage and start step (0-7, 7 = not started) are "Customization" (Table 6-2 and §6.6, p.23-24). No register reports them. Fast power-on (REG2B-REG2F, p.45-46) applies only "if IRQ low level is the power on source" (p.21) and is off by default [D].
- **Off state**: "all voltage outputs are turned off except RTCLDO" (§6.5.4, p.20). Internal off-discharge is on by default (REG10[2], p.37); no discharge time is given. REG24[0] = 0: all rails stop at once (p.42) [D].
- **Registers**: REG80/REG81/REG90/REG91 and the rail voltages are "System Reset" fields with e-fuse defaults (p.56-60). "System reset means the related registers will be reset when PMU is power off" (§6.5.4.5, p.22). REG22, REG26, REG27 and REG50 are POR fields: only a POR (power below UVLO, or the key held 16 s while REG27[2] = 1, its default) resets them (§6.5.4.6, p.23) [D].
- **`poweroff` under ReduxOS** [D]: the AXP MFD registers its own power-off handler ([9] L1461-1462), which writes 0x32 bit 7 (L1241-1262). 0x32 is outside the AXP717 writable map (L221-234), so regmap refuses it with -EIO ([14] L1945) and the handler waits 500 ms. PSCI's legacy handler runs next at the same priority ([14b] L687-690), and TF-A's `sunxi_system_off` sets REG27[0] ([16] `sunxi_power.c` L243-269, `sunxi_native_pm.c` L41-51). ReduxOS builds TF-A with `SCP=/dev/null`, so the native PSCI path is used ([19] L136). [V] raw UART: `reboot: Power down`, then the next key press boots ([20] bench9 UART, 9 cycles).
- **`reboot` under ReduxOS** [D]: `sunxi_system_reset` only arms the SoC watchdog ([16] `sunxi_native_pm.c` L53-65). The PMIC is not touched, so every rail stays at the state and voltage Linux left, including the Wi-Fi rails and DCDC1 at the last CPU OPP voltage. [V] raw logs: warm reboots boot ([20] bench8 bootrows K1).
- **Mainline u-boot SPL** [D] [15]: `axp_init`, then DCDC2/DCDC3 only (`board/sunxi/board.c` L585-616), then raises PLL_CPUX (L663-668; `SYS_CLK_FREQ` default 1008 MHz, `arch/arm/mach-sunxi/Kconfig` L864-870). `AXP_DCDC1_VOLT` cannot be set for the AXP717 (its Kconfig `depends on` list omits it, `drivers/power/Kconfig`). `AXP_DISABLE_BOOT_ON_POWERON` would write 0x32 (L592-600) and is not set by ReduxOS [17].
- **Linux rail order for Wi-Fi** [D code, I applied]: sunxi pinctrl enables a bank's `vcc-pX` supply on the first pin request ([12b] L909-935), so ALDO4 (`vcc-pg`) is on before `mmc1` probes. The MMC host then enables `vmmc` (CLDO4) and `vqmmc` (ALDO4) at power-up ([12c] L906-926), and `mmc-pwrseq-simple` releases PG18 after 200 ms ([12]).

## How other projects handle it
- **Mainline Linux** [9]-[13]: regulators, PEK, ADC, USB power and battery. `axp20x-pek` binds the AXP20x table on register 0x36 ([10] L53-58, L86-93), not REG26, so its `startup`/`shutdown` sysfs files do not describe the AXP717 [D]. Battery: CV 4.0/4.1/4.2 V only, CCC in 64 mA steps, `x-powers,no-thermistor` sets REG50[4] ([13] L649-676, L981-1024). Upstream RG35XX DT: 4.2 V, 1024 mA, `no-thermistor`, USB input limit 1500 mA ([11]).
- **ROCKNIX** [22]: upstream rail map and battery; u-boot charge-only patch (powers off again if REG20 shows VBUS as the only cause). [V] its raw log shows `aldo3: disabling` at 32 s, and afterwards Wi-Fi, BT, battery readings over r_i2c and power-key events all work ([20] ROCKNIX bench8b UART L199, L568, L812-821).
- **muOS** [3]: vendor kernel and u-boot. Its RG34XX-SP DT sets `pmu_powkey_on_time = 0x7f` (ONLEVEL 128 ms) and `off_en = 0`. It reboots by writing REG27 = 0x02 (PMIC restart: rails off and on, VRTC kept, p.22).
- **Knulli** runs the stock kernel; **Batocera** carries ROCKNIX's kernel and u-boot patches [22].

## ReduxOS today
- DT [17]: upstream RG35XX-SP tree; `&battery` 4100 mV, 3000 mAh, 170 mOhm, CCC left at 1024 mA (L126-130); ALDO3 always-on (L157-159); TF2 `vqmmc` ALDO1 (L138-151).
- Kernel config [18]: `AXP20X_ADC`, `AXP20X_POWER`, `BATTERY_AXP20X`, `INPUT_AXP20X_PEK` as modules; patch 0008 drops the PEK wake press.
- u-boot [19]: mainline v2026.10 defconfig plus `uboot/config/`; no AXP717 writes beyond DCDC2/DCDC3. TF-A v2.14.0, no SCP.
- [V] raw logs: battery `Discharging 38 3594000` read through the AXP717 ([20] bench6 serial); clean power-down on every bench9 cycle.

## Solutions
Designs only, our own mainline code, nothing changed yet. Each would be verified by reading the registers back (`i2cget -f` on r_i2c, address 0x34) and by the listed log line; device runs are the owner's call.

1. **Make power-key timing ours (short vs long press, long press not shutting down).** Cause [D]: REG26/REG22 are POR fields that no ReduxOS code writes, so a unit keeps the last vendor kernel's values (stock: 1 s, forced-off on; muOS: 128 ms, forced-off off) or the e-fuse ones (p.41-43). Design: in the ReduxOS u-boot SPL, right after `axp_init`, write REG26 = IRQLEVEL 01b (1.5 s) + OFFLEVEL 01b (6 s) + ONLEVEL 01b (512 ms) = **0x15**, and REG22 bits [1:0] = 10b (forced power-off at OFFLEVEL, no restart), read-modify-write. SPL already writes the PMIC through `pmic_bus_write` ([15] L592-616). ONLEVEL is the owner's choice; 0x16 gives the stock 1 s. Verify: REG26 reads 0x15 and REG22[1:0] = 10b after each boot type.
2. **Deterministic Wi-Fi/BT power at every boot.** Facts [D]: cold boot raises CLDO4/ALDO4 in an unknown e-fuse order (p.23-24); warm reboot keeps the chip powered from the last run (above). The RTL8821CS wants 3.3 V and 1.8 V ramped (0.1-2.5 ms) before CHIP_EN rises ([21] §7.4.1, Table 17). Design: in SPL clear REG91[3] (CLDO4 off) on every boot, cold or warm, so Linux's `mmc1` power-up is the chip's only start: ALDO4 (pinctrl) first, CLDO4 (`vmmc`), then PG18 after 200 ms. The SPL-to-`mmc1` gap is about 0.5 s of kernel time plus u-boot ([20] `mmc1: new high speed SDIO card` at 0.48 s), far longer than an LDO discharge [I]. Missing: the sources do not show that rail order causes the cold-boot BT failure ([20] bench9 C2: `hci0` only after a rebind); this design removes one variable. Verify: REG91[3] = 0 in u-boot, and identical `mmc1`/`hci0` logs on cold and warm boots.
3. **CPU rail across warm reboot.** Fact [D]: SPL does not set DCDC1 on the AXP717 but clocks the CPU to `SYS_CLK_FREQ` (default 1008 MHz) [15]; after a warm reboot DCDC1 holds Linux's last voltage, which can be the 480 MHz OPP's 0.90 V (ReduxOS marks 480 MHz `opp-suspend`), below upstream's 0.94-1.02 V for 1008 MHz ([10b]). Design: in SPL set DCDC1 (REG83, 10 mV steps from 0.5 V, [15] `axp_spl.c` L28) to the 1008 MHz OPP voltage of the highest bin, 1.02 V, before the PLL write; this is inside the stock and upstream OPP range. Verify: REG83 read in u-boot.
4. **Charge current without an NTC.** Facts [D]: no TS sensing (REG50[4] = 1 in stock and mainline); die-temperature detection stays on (REG14[0], p.37) and the PMIC powers off at 145 C (p.21). Stock charges at 1472 mA, ReduxOS at 1024 mA. Design: keep 1024 mA (CCC is `simple-battery` `constant-charge-current-max-microamp`); 1472 mA would be stock-equivalent. Missing: the cell's datasheet (rated charge C-rate); no primary source gives it. CV stays 4.1 V (stock value).
5. **Gauge.** Mainline reads REGA4 from the PMIC's ROM model; stock loads a vendor model into SRAM (REGA2[4], POR field). Loading a model needs model bytes, and the only source is stock-derived data, which ReduxOS does not commit. Design: use the ROM model; optionally re-zero the gauge with REG18 after a POR. Missing: whether the SRAM model survives soft power-off (REGA2 is POR, the SRAM content is not described).
6. **Power-off path cleanup (optional, upstream).** Works today via PSCI. Our own mainline patch: give the AXP717 its own case in `axp20x_power_off` (REG27 bit 0) and add 0x27 to the writable map, or skip registering the AXP handler on the AXP717. Same in u-boot `axp_sysreset` (writes 0x32). Verify: no 500 ms stall before `reboot: Power down`.
7. **ALDO3.** [V] ROCKNIX runs with ALDO3 off (above); so it does not feed r_i2c/PL, Wi-Fi, BT, codec or the key. Design: keep always-on until its consumer is named, or drop the override; either is safe for the functions ROCKNIX showed. Missing: the consumer (no schematic).
8. **Power LED and low-battery warning.** Facts [D][G]: the LED is one two-colour part, green on PI12, red on PI11; the vendor DT lists them as `work_led` and `low_pwr_led` in the battery node ([2]), and on the owner's stock unit `lowpwr_led` 1 lit it red ([V], Redux note `2026-11-17-owner-hw-result-2917a5c.md` #6). Stock has no gpio-leds node: its battery driver drives both pins from `allen_my_led_poll` ([4], every 50 jiffies = 0.5 s at HZ=100), read from the disassembly: no battery (REG00 bit 3 clear) leaves the LED alone; USB power (REG00 bit 5) or charging (REG01[2:0] = 1-3) gives green; on battery, 1-4 % (REGA4, or REG0C bits 6:0 when REG0C bit 7 is set) or 0 % at or below 3469 mV (REGC4/C5; a reading outside 2000-8000 mV counts as 0) gives red, else green; it writes only on a state change; suspend turns both off when the sleep-LED option (`workled_sleep`) is set. The DT's `pmu_battery_warning_level1` (15 %) is a separate PMIC warning, not this LED. Upstream names PI11 `green:status` ([11]); ROCKNIX 0901 fixes it to red and drives fixed colours green/red/off, off in sleep, with no battery colour on H700 ([22] `quirks/platforms/H700/bin/ledcontrol`, `010-led_control`). Design (built): the DT override makes PI11 `red:status`; `reduxos-led` (root service) applies the stock rules from the mainline power_supply files every 0.5 s, plus settings `led.mode` (auto = stock, green, red, off), `led.lowbattery` (stock 4 %, up to ROCKNIX's 25 %, or off) and `led.sleep` (systemd-sleep hook). Desk only: `tests/test-led.sh`. Verify on device: LED red under 5 % on battery, green when USB is plugged in.

8. **Charge while off (done in `uboot/patches/0003`, desk only).** Fact [D]: VBUS rising is a power-on source (§6.5.4.2, p.20), and REG20 records the cause (bit 2 = VBUS, p.40-41). Kailash's u-boot patch (via ROCKNIX, [22]) checks in SPL, right after `axp_init`: REG20 = bit 2 alone, REG00[5] VBUS good and REG00[3] battery present (p.35), REG19[1] charger on and REG19[4] boost off (p.39); then it sets REG27[0] (soft power-off, p.43), so the unit charges switched off. A power-key start sets another REG20 bit and boots as before; FEL boots are skipped. Missing: whether this unit's e-fuse enables VBUS power-on at all (p.20 lists it as "customization"); if not, the check never fires. Verify (bench): plug the charger into a switched-off unit; the screen stays dark, the UART shows `Power on by plug-in, shutting down.`, the charge LED lights; a power-key press then boots normally.

## Assumptions removed
- "Stock power-on press 512 ms": the code maps 512 to 1 s (above).
- "ALDO3 might be VCC-PL": ROCKNIX's log shows r_i2c (PL0/PL1) working with ALDO3 off.
- Rumble, LED colours, lid and USB-input details from project notes: moved out (owned by other pages or unverified, project note only).
- "muOS restart exists because of DRAM retraining": muOS comment only; ReduxOS warm reboots boot [V].
- "TF-A is the only power-off writer": Linux's AXP handler runs first and fails harmlessly.

## Unknowns
| Unknown | Why it matters | Status |
|---|---|---|
| E-fuse start order and default voltage per rail | Cold-boot rail state for Wi-Fi/BT and DCDC1 | Round 4 (2026-12-13), stock boot0 (2025 and V1.06) disassembled: it writes only REG17 (2 A input limit), REG15 (VSYS min 3.6 V), REGC0, REG23 bit 0, REG19 bit 4 and DCDC1-3 (1100 mV; DCDC2 940 mV for fuse 0x6C00/0x7400/0x5000, else 960; DCDC3 by DRAM type). No LDO register and no REG10 is written, so every LDO is in its e-fuse state when u-boot starts: the default voltages can be read in software (u-boot `i2c md 0x34 0x80 0x20` after a cold power-on). The start order itself is not published (datasheet Table 6-2 "Customization") and needs a scope; Solution 2 makes it moot for Wi-Fi/BT. Detail: project file reduxos-fixes/hw-unknowns-amp-pmic-rtc.md |
| Current REG26/REG22 value on the owner's unit | Explains the short press and the long press that does not power off | Exhausted at source (history-dependent, above). Solution 1 makes it irrelevant |
| Cause of the cold-boot BT failure | Solution 2 may or may not fix it | PMIC sources exhausted; see [rtl8821cs.md](rtl8821cs.md) and [clock-32k.md](clock-32k.md) |
| ALDO3 consumer; CHGLED wiring | Rail can be freed; REG70 use | No schematic or board photo found; stock names no consumer [2] |
| Cell rating for charge current | Solution 4 | Vendor page says 3300 mAh, 5 V/1.5 A input [23]; no cell datasheet found |
| SRAM gauge model retention | Solution 5 | Datasheet silent (p.64) |

## Sources
1. AXP717 Datasheet V1.2: https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf
2. Stock DT 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts
3. muOS `MustardOS/internal` f2665cd, `device/rg34xx-sp/package/kernel.bin` (4.9.170 #9, May 26), `sunxi.dts`, `config/board/pmic_restart`: https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp
4. Vendor 4.9.170 `#19` (2025-04-12) kernel image, sha256 1b45764d863c959a..., read with its kallsyms (desk only)
5. BSP u-boot `board/sunxi/power_manage.c` L66-120: https://github.com/launchfur/u-boot/blob/5cfb401f5f4dbcebe4a0f0a3e047b4da57925198/board/sunxi/power_manage.c
6. BSP u-boot `pmu_axp2202.c` L389-433 and header L32, L85-90: https://github.com/aloncpp/r128_sdk/blob/1c28d7544004d37858df5906cfdeb5489199d6ca/lichee/brandy-2.0/u-boot-2018/drivers/sunxi_power/pmu_axp2202.c
7. BSP `axp2101-pek.c` L633-707: https://github.com/radxa/allwinner-bsp/blob/2045a3ca2a01f088c0314dc924bda59d154e363e/drivers/power/power_key/axp2101-pek.c
8. BSP `axp2202_battery.c`: https://github.com/radxa/allwinner-bsp/blob/2045a3ca2a01f088c0314dc924bda59d154e363e/drivers/power/supply/axp2202_battery.c
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mfd/axp20x.c#L221
10. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/input/misc/axp20x-pek.c#L53 ; 10b. `arch/arm64/boot/dts/allwinner/sun50i-h616-cpu-opp.dtsi` at the same commit
11. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts
12. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts ; 12b. `drivers/pinctrl/sunxi/pinctrl-sunxi.c#L909` ; 12c. `drivers/mmc/host/sunxi-mmc.c#L906` (same commit)
13. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/power/supply/axp20x_battery.c#L981
14. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/base/regmap/regmap.c#L1945 ; 14b. `kernel/reboot.c#L687` (same commit)
15. u-boot v2026.10: `configs/anbernic_rg35xx_h700_defconfig`, `drivers/power/axp_spl.c`, `drivers/power/Kconfig`, `drivers/power/pmic/axp.c`, `board/sunxi/board.c`: https://github.com/u-boot/u-boot/blob/v2026.10/board/sunxi/board.c#L585
16. TF-A v2.14.0: https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/sun50i_h616/sunxi_power.c#L243 and `plat/allwinner/common/sunxi_native_pm.c`
17. [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts), [`kernel/dts/sun50i-h700-redux-cpu-opp.dtsi`](../../kernel/dts/sun50i-h700-redux-cpu-opp.dtsi), [`uboot/config/rg34xxsp.config`](../../uboot/config/rg34xxsp.config)
18. [`kernel/config/rg34xxsp.config`](../../kernel/config/rg34xxsp.config), [`uboot/config/lpddr3.config`](../../uboot/config/lpddr3.config)
19. [`uboot/build-uboot.sh`](../../uboot/build-uboot.sh)
20. Raw bench logs (owner's device): `reduxos-bench9-uart.log`, `bench8-bootrows.log`, `bench9-C2-cold2-diag.txt`, `reduxos-bench6-serial.log`, `rocknix-bench8b-uart.log`
21. RTL8821CS datasheet Rev 0.2, §7.4: https://datasheet4u.com/pdf/1546701/RTL8821CS.pdf
22. ROCKNIX `projects/ROCKNIX/devices/H700/` at 19d2594: https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700 ; Batocera d40424c: https://github.com/batocera-linux/batocera.linux/tree/d40424cb744e618d03e890284c3802feeca4823f/board/batocera/allwinner/h700
23. Vendor product page: https://anbernic.com/products/rg34xxsp
