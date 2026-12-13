# Input (buttons, sticks, power key, lid): RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- 17 front and shoulder keys are plain active-low GPIOs on banks PA and PE (pull-up on); volume is PE1/PE2, not an ADC [D] [1].
- Two analog sticks share one GPADC input (channel 0) through a 4-way analog mux: enable PI0, select A0/A1 = PI1/PI2 [D] [1][5].
- The power key is the AXP717 PWRON pin (PEK). The lid is a hall sensor on PE7 [D] [1][4].
- Stock polls everything at 20 ms through a modified `gpio-keys-polled`. Mainline uses interrupt `gpio-keys` and a polled `adc-joystick` (ReduxOS: 16 ms) [D] [1][3][6].
- ReduxOS: upstream RG35XX-SP tree + RG35XX-H stick block + L3/R3, with patches 0006 (stick invert fix) and 0008 (power-key wake press) [D] [6][7][8].
- Top unknown: the left-stick signs on ReduxOS were never recorded on the device (only ABS_RX/ABS_RY were) [V] [11].

## Datasheets and primary sources
- Allwinner H616 User Manual V1.0, GPADC chapter (official; the H700 is an H616-family part). Not read for this file: linux-sunxi.org returned HTTP 521 for both the manual and the datasheet on 2026-12-13, and the Wayback copy reset the connection. GPADC facts below come from the mainline driver instead [D] [9].
- X-Powers AXP717 datasheet V1.2 (official), section 6.5.4 (power on-off key) and REG 26 (ONLEVEL/OFFLEVEL/IRQLEVEL) [D] [10].
- Stock vendor DT, firmware rg34xxsp 202505 (decompiled) [1]; Ghidra notes on the stock kernel [2][3].
- Mainline Linux at the ReduxOS pin `97d73c8` [4][5][9][12][13].

## Wiring and pins
| Signal | SoC pin | Stock DT code (`gpio_keys`) | Mainline / ReduxOS code | Device-checked code under stock | Evidence |
|---|---|---|---|---|---|
| D-pad Up / Down | PA6 / PE0 | `ABS_HAT0Y` -1 / +1 (EV_ABS) | `BTN_DPAD_UP` / `BTN_DPAD_DOWN` | `ABS_HAT0Y` (17) | [D] [1][4], [V] [14] |
| D-pad Left / Right | PA8 / PA9 | `ABS_HAT0X` -1 / +1 | `BTN_DPAD_LEFT` / `BTN_DPAD_RIGHT` | `ABS_HAT0X` (16) | [D] [1][4], [V] [14] |
| A | PA0 | 0x130 `BTN_SOUTH` | `BTN_EAST` | 304 | [D] [1][4], [V] [14] |
| B | PA1 | 0x131 `BTN_EAST` | `BTN_SOUTH` | 305 | same |
| X | PA3 | 0x132 `BTN_C` (306) | `BTN_NORTH` | **307** | [V] [14]: device and DT label disagree |
| Y | PA2 | 0x133 `BTN_NORTH` (307) | `BTN_WEST` | **306** | [V] [14] |
| L1 / R1 | PA10 / PA12 | 0x134 / 0x135 | `BTN_TL` / `BTN_TR` | 308 / 309 | [D], [V] [14] |
| L2 / R2 | PA11 / PA7 | 0x13A / 0x13B | `BTN_TL2` / `BTN_TR2` | 314 / 315 | [D], [V] [14] |
| Select / Start | PA5 / PA4 | 0x136 / 0x137 | `BTN_SELECT` / `BTN_START` | 310 / 311 | [D], [V] [14] |
| Menu | PE3 | 0x138 `BTN_TL2` | `BTN_MODE` | 312, then `KEY_GOTO` (354) | [D], [V] [14] |
| L3 / R3 | PE8 / PE9 | 0x139 / 0x13C | `BTN_THUMBL` / `BTN_THUMBR` (ReduxOS, from RG35XX-H) | 313 / 316 | [D] [1][5][6], [V] [14] |
| Volume + / - | PE1 / PE2 | 0x73 `KEY_VOLUMEUP` / 0x72 `KEY_VOLUMEDOWN` | same, separate `gpio-keys-volume`, `autorepeat` | 115 / 114 on event1 | [D] [1][4], [V] [14] |
| Power key | AXP717 PWRON | `axp2202-pek` (`x-powers,axp2101-pek`) | `axp20x-pek` MFD cell, `KEY_POWER` | event0 | [D] [1][12], [V] [14] |
| Lid hall sensor | PE7 (in, pull-up) | `hall_key` inside the PMIC `powerkey@0` node | `gpio-keys-lid`, `SW_LID`, active low, wake on open | sysfs `hallkey` 1 open, 0 closed | [D] [1][4], [V] [14] |
| Stick ADC input | GPADC ch 0 | `gpadc` node, `channel_select = 1` | `&gpadc` `channel@0` | | [D] [1][5] |
| Mux enable | PI0 (out, pull-down, data 1) | `amux-en-gpios` | `joy-mux-pin` PI0 `gpio_out` (no level set) | | [D] [1][5][15] |
| Mux select A0 / A1 | PI1 / PI2 (out, data 0) | `A0_gpio` / `A1_gpio` | `gpio-mux` PI1, PI2 `GPIO_ACTIVE_LOW` | | [D] [1][5] |
| `adc-en` | PE11 (pull-down, data 0) | `adc-en-gpios` | not driven | | [D] [1][15] |

Every key uses pull 1 (up), function 0 (input) in stock and `GPIO_ACTIVE_LOW` in mainline [D] [1][15]. The X/Y swap between the DT labels and the device was measured with evtest on 2026-11-12 [V] [14]; [I] the stock DT labels are simply wrong for PA2/PA3, since mainline also puts X on PA3 and Y on PA2 [4].

## How the stock firmware drives it
- **Keys and D-pad.** One node `gpio_keys`, `compatible = "gpio-keys-polled"`, label `ANBERNIC-keys`, `poll-interval = <0x14>` (20 ms), board.dts lines 4179-4293 [D] [1]. The D-pad is two hat axes (`linux,input-type = 3`, values -1/+1), not keys. Polled keys cannot wake the system ("does not support wakeup" string) [D] [2].
- **Sticks.** The stick code lives inside the stock `gpio-keys-polled` driver: `adc_joystick_read`, mux switching, and a sysfs `adc_cal` file (write non-zero to recentre) plus `amux_debug` [D] [2]. Axes reach userspace as `ABS_Z`, `ABS_RX` (left X/Y) and `ABS_RY`, `ABS_RZ` (right X/Y), range -4096..+4096, fuzz/flat 32 [V] [14][16]. The DT carries no axis codes; the driver assigns them [D] [1].
- **PE11 is never read.** The string `adc-en` is in no stock kernel image, module or u-boot code; the stick driver uses its own `allen_gpadc_enable_flg` [D] [17].
- **GPADC.** `allwinner,sunxi-gpadc` at 0x5070000, IRQ 18, one channel, `gpadc_sample_rate = 100000`, compare thresholds set (board.dts 4146-4162) [D] [1]. The LRADC `keyboard` node (`allwinner,keyboard_1350mv`, KEY_VOLUMEUP/DOWN etc.) is `status = "disable"` [D] [1]: volume does not go through an ADC.
- **Power key.** `powerkey@0`: `pmu_powkey_on_time` 512 ms, `pmu_powkey_long_time` 1500 ms, `pmu_powkey_off_time` 6000 ms with `off_en = 1`, `wakeup_rising` and `wakeup_falling` (board.dts 2565-2578) [D] [1]. These values match the AXP717 REG 26 fields ONLEVEL 512 ms, IRQLEVEL 1.5 s, OFFLEVEL 6 s; the chip default ONLEVEL is 1 s (efuse) [D] [10].
- **Lid.** `hall_switch_isr` debounces 2 jiffies (20 ms), then reports **keys**, not a switch: closed gives `KEY_DELETE` (111), opened gives `KEY_INSERT` (110), both released 1 s later [D] [3]. The kernel takes no other action; `dmenu.bin` and other apps read `/sys/class/power_supply/axp2202-battery/hallkey` [D] [3][18]. `axp2101_powerkey_suspend` arms the lid IRQ as a wake source [D] [3].
- **Input devices on stock:** event0 `axp2202-pek`, event1 `ANBERNIC-keys` (js0), event2 `dierct-keys-polled` (sic) [V] [14].

## How other projects handle it
| Project | Keys | Sticks | Lid / power |
|---|---|---|---|
| Mainline (pin `97d73c8`) | `gpio-keys-gamepad` (interrupt), D-pad as four `BTN_DPAD_*` keys, Menu `BTN_MODE` [D] [13] | Not in the SP tree. RG35XX-H has `adc-joystick` over `io-channel-mux` on `gpadc 0`, `poll-interval = <60>`, X `<4096 0>`, Y `<0 4096>`, RX `<0 4096>`, RY `<4096 0>` [D] [5] | SP tree: `gpio-keys-lid` PE7 `SW_LID`, `linux,can-disable`, wake on `EV_ACT_DEASSERTED` (open) [D] [4]. PEK is an MFD cell with IRQs `PEK_DBR`/`PEK_DBF`, no DT node [D] [12] |
| ROCKNIX (`next`, read 2026-12-13) | Patch 0140 replaces `gpio-keys-gamepad` with its out-of-tree `rocknix-singleadc-joypad` (keys and sticks in one device, "H700 Gamepad") [D] [19] | Same driver: `amux-channel-mapping = <0 2 1 3>`, `poll-interval = <10>`, deadzone 128, fuzz/flat 32, `invert-absx`/`invert-absy`; the RG34XX-SP DT adds `invert-absrx; invert-absry; amux-count = <4>` [D] [19][20] | Upstream SP lid. Bench 8 part B on ROCKNIX: buttons, sticks, lid PASS [V] [11b] |
| Batocera (`master`, read 2026-12-13) | Carries ROCKNIX patch 0140 and the rocknix-joypad package [D] [21] | Same RG34XX-SP DT as ROCKNIX (`invert-absrx; invert-absry; amux-count = <4>`) [D] [21] | as ROCKNIX |
| Knulli, muOS | Reuse the stock BSP 4.9 kernel, so input is the stock driver above [D] [22] | stock | muOS: a field report says it cannot wake from lid open after moving to real suspend (unverified report) [22b] |

## ReduxOS today
- **DT** [`sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts) [6]: includes the upstream SP tree (keys, volume, lid), adds `adc-joystick` (ABS_X/Y/RX/RY, `poll-interval = <16>`, fuzz/flat 32), `io-channel-mux` (settle 100 us), `gpio-mux` PI1/PI2, PI0 `gpio_out`, `&gpadc channel@0`, and `button-thumbl`/`button-thumbr` on PE8/PE9. Right-stick ranges are reversed compared with RG35XX-H: RX `<4096 0>`, RY `<0 4096>` [D] [5][6]. PE11 is not driven.
- **Patch 0006** ([`0006-Input-adc-joystick-invert-using-the-axis-code-not-it.patch`](../../kernel/patches/0006-Input-adc-joystick-invert-using-the-axis-code-not-it.patch)): `adc_joystick_invert()` looked up min/max by axis index, not code, so the inverted right X axis (index 2, `ABS_RX`) rested near -2120 instead of about +1976 [V for the symptom, 2026-12-01] [7]. Mainline code at the pin still passes `i` [D] [9b].
- **Patch 0008** ([`0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch`](../../kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch), Jacob Cook): drops the wake press while `pm_suspend_in_progress()`, so logind does not suspend again at once [D] [8]. Bench 8 row A8: a short power press woke the unit and it stayed awake 67 s [V] [11].
- **Config** [`rg34xxsp.config`](../../kernel/config/rg34xxsp.config): `JOYSTICK_ADC`, `IIO_MUX`, `SUN20I_GPADC`, `INPUT_AXP20X_PEK` as modules, `INPUT_EVDEV=y`, `INPUT_JOYDEV=m` [D].
- **Rootfs:** RetroArch autoconfig matches `gpio-keys-gamepad` by name ([`ReduxOS_RG34XXSP.cfg`](../../image/rootfs/etc/retroarch/autoconfig/ReduxOS_RG34XXSP.cfg)); volume keys go to `reduxos-vol.sh` via triggerhappy ([`reduxos-volume.conf`](../../image/rootfs/etc/triggerhappy/triggers.d/reduxos-volume.conf)). No logind drop-in for lid or power key exists in `image/rootfs`, so logind defaults apply [D].
- **Device results** [V] [11]: bench 4 listed `gpio-keys-gamepad`, `gpio-keys-volume`, `gpio-keys-lid`, `adc-joystick`, `axp20x-pek`, `pwm-vibrator`; `ABS_RX` rest 1974, range 0-4096, swept 949..4085; `ABS_RY` rest 2049, swept 5..4077. So the sticks read correctly without PE11 driven. Bench 9: ReduxOS powers on with a short press, ROCKNIX needs a long press.
- **Rumble:** PWM2 on PH2; see [axp717-pmic.md](axp717-pmic.md).

**GPADC (from the mainline driver, H616 manual unavailable):** 12-bit result, scale 1800 mV / 4096 per count; single-conversion mode; per-channel data register at 0x80 + 4*ch; acquire plus conversion time at most 2.73 ms, so the driver waits 10 ms for the IRQ [D] [9]. [I] One stick poll reads four mux channels in sequence, each with a 100 us settle, so a poll costs about 4 conversions plus 0.4 ms.

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Left-stick signs and right-stick sign on ReduxOS DT (comments say "to verify") | Wrong sign inverts games and the shell pointer | Done: RG35XX-H mainline, ROCKNIX and Batocera DTs (different driver and mapping, so not transferable). Remaining: Ghidra of stock `adc_joystick_read` for the per-axis sign the stock driver applies. Then: needs a device check (only after the source avenues above are reported exhausted). |
| Mux channel order (which of the 4 inputs is left X, left Y, right X, right Y) | Swapped axes | Done: RG35XX-H order used by ReduxOS; ROCKNIX `amux-channel-mapping = <0 2 1 3>` with its own driver's index order. Remaining: read ROCKNIX `rocknix-singleadc-joypad` source to translate its mapping into plain mux indices; Ghidra of the stock mux loop. |
| What PE11 is wired to | Could gate stick power or nothing | Done: stock strings (no reader), mainline (not driven), bench 4 shows sticks work without it. Remaining: board photos or a schematic, none found public. |
| Stock -4096..+4096 scaling | Matching stock feel and deadzone | Ghidra of `adc_joystick_read` / `adc_cal` record layout (not yet traced). |
| AXP717 ONLEVEL on ReduxOS vs ROCKNIX (short vs long press) | Power-on feel; may relate to rail timing | Datasheet REG 26 read (done). Remaining: check whether u-boot, TF-A or a ROCKNIX patch writes REG 26; mainline `axp20x-pek` writes timing only from sysfs store handlers [D] [12b]. |
| Lid wake from s2idle/deep on ReduxOS | Clamshell resume | Done: upstream DT has `wakeup-source`. Remaining: ROCKNIX suspend patches (0157 and the SRAM stub) for GPIO-bank wake on PE; H616 manual PIO interrupt chapter (blocked, HTTP 521). |
| H616 GPADC sample rate and clock limits | Stick latency budget | H616 User Manual GPADC chapter (download blocked 2026-12-13; retry later). |

## Sources
1. Stock DT, firmware rg34xxsp 202505: [`reference/stock-202505/board.dts`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts) lines 2565-2578 (`powerkey@0`), 4146-4178 (`gpadc`, `keyboard`), 4179-4293 (`gpio_keys`).
2. Redux stock-kernel Ghidra notes: [`docs/kernel-research/stock-kernel-ghidra.md`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/kernel-research/stock-kernel-ghidra.md) (Sticks, Buttons rows; Stick calibration).
3. Same file, "Lid: how stock reports it" and wake sources.
4. [`sun50i-h700-anbernic-rg35xx-sp.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-sp.dts#L14-L26) (lid) and `-rg35xx-2024.dts` [L34-L160](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L34-L160).
5. [`sun50i-h700-anbernic-rg35xx-h.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-h.dts#L13-L134).
6. ReduxOS [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts).
7. ReduxOS [`kernel/patches/0006`](../../kernel/patches/0006-Input-adc-joystick-invert-using-the-axis-code-not-it.patch).
8. ReduxOS [`kernel/patches/0008`](../../kernel/patches/0008-Input-axp20x-pek-do-not-report-the-key-press-that-wo.patch).
9. [`drivers/iio/adc/sun20i-gpadc-iio.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/iio/adc/sun20i-gpadc-iio.c#L89-L124); 9b. [`drivers/input/joystick/adc-joystick.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/input/joystick/adc-joystick.c#L29-L48).
10. AXP717 datasheet V1.2, https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf, section 6.5.4 and 6.15.2.25 (REG 26).
11. Bench results [V]: `/mnt/project-files/reduxos-bench/bench4-2026-12-08.md` (row 6), `bench8-results.md` (A8), `bench9-results.md` (power-on note). 11b. `bench8-results.md` part B (ROCKNIX) rows 3-5, 8.
12. [`drivers/mfd/axp20x.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mfd/axp20x.c#L371-L374) and [L1064-L1074](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mfd/axp20x.c#L1064-L1074); 12b. [`drivers/input/misc/axp20x-pek.c`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/input/misc/axp20x-pek.c#L158).
13. As 4, `gpio_keys_gamepad` node.
14. Redux [`docs/hardware-map.md`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/hardware-map.md) "Buttons and sticks" and "Lid" (evtest 2026-11-10 and 2026-11-12) [V].
15. H700 research [`ghidra-w3-3-dt-diff.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md), data tables 2 and 8.
16. Redux hw-result [`notes/2026-11-10-owner-hw-result-analog-codes.md`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/notes/2026-11-10-owner-hw-result-analog-codes.md) [V].
17. H700 research [`dr-unknowns-and-rebuild-2026-11-20.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/dr-unknowns-and-rebuild-2026-11-20.md) (PE11 row).
18. H700 research [`ghidra-w3-1-kernel-inventory.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-1-kernel-inventory.md) (`hallkey` readers).
19. ROCKNIX `next`, [`patches/linux/0140-rg35xx-2024-use-rocknix-joypad-driver.patch`](https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/patches/linux/0140-rg35xx-2024-use-rocknix-joypad-driver.patch) (Philippe Simons, 2024-12-17).
20. ROCKNIX `next`, [`linux/dts/allwinner/sun50i-h700-anbernic-rg34xx-sp.dts`](https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/linux/dts/allwinner/sun50i-h700-anbernic-rg34xx-sp.dts).
21. Batocera `master`, [`board/batocera/allwinner/h700/dts/allwinner/sun50i-h700-anbernic-rg34xx-sp.dts`](https://github.com/batocera-linux/batocera.linux/blob/master/board/batocera/allwinner/h700/dts/allwinner/sun50i-h700-anbernic-rg34xx-sp.dts) and `linux_patches/0140-...patch`.
22. Redux [`docs/kernel-strategy.md`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/kernel-strategy.md) (muOS and Knulli reuse the stock BSP kernel); 22b. [`docs/field-reports.md`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/field-reports.md).
