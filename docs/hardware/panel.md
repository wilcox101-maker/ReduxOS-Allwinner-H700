# Display panel: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.

How ReduxOS builds the panel file without vendor data in the tree is in [`../panel.md`](../panel.md). This page is the
hardware entry: what the panel is, how the stock firmware drives it, and what ReduxOS should change.

## Summary
- A 720x480 parallel RGB panel on LCD TCON0, set up over a bit-banged 3-wire, 9-bit SPI bus on PI8/PI9/PI10, reset PI14,
  power switch PI15, backlight PWM0 on PD28 [D] [1][2].
- Stock u-boot reads strap PE6: low selects a NewVision NV3052C sequence, high another vendor's sequence [D] [2].
  The owner's unit (board label V2.0) reads PE6=0 [V] [13] and answers Display ID `30 52 01`, the NV3052C default ID
  [V, project note] [14] [D] [3] p30. So it has the original panel, not the PE6-high "v2 panel".
- Stock and ReduxOS drive the bus with opposite, but each self-consistent, settings: stock puts the panel in DE mode
  sampling on the falling DCLK edge; ReduxOS uses the datasheet default (sync+DE, rising-edge sampling) [D] [2][3][9][12].
- Refresh: stock 2025 DT gives 59.16 Hz, stock 2026 DT gives 60.003 Hz, ReduxOS 60.0 Hz. Backlight: stock 50 kHz, ReduxOS 25 kHz [D].
- Top unknowns: the PE6-high controller (no datasheet), the backlight LED driver chip, why stock offsets the DCLK phase.

## Datasheets and primary sources
- NV3052CGRB datasheet V0.1 (2020, NewVision; distributor copy by Electronic Assembly), the RGB-interface part:
  https://www.lcd-module.de/fileadmin/eng/pdf/zubehoer/NV3052CGRB-Datasheet-V01.pdf [3]. The NV3052C V0.2 (Focus LCDs host)
  is the MIPI-oriented edition of the same controller [4].
- GC9703C V1.2 (GalaxyCore, Focus LCDs host): MIPI-DSI only (p5); ID2 = 97h (p51) [5]. No RGB/SPI GC9703 datasheet found.
- Stock firmware, two versions: 202505 decompiled DT [1]; the 2026 package (U-Boot 2018.05 built 2026-05-26, `kernel.bin`,
  `sunxi.dts`) as redistributed unmodified-by-hash in muOS [2]. The u-boot and kernel panel code were disassembled for this page.
- Allwinner BSP 4.9 `disp2` and PWM source for sun50iw9 [8]. H616 user manual V1.0 [6]. The H616 manual documents only the TV
  TCON, so the LCD TCON IO_POL bit meanings come from the A64 user manual V1.0 (same TCON0 register block) [7] [I].
- Mainline Linux at the ReduxOS pin `97d73c8` [9]; the panel-mipi driver (series 937983 v2) [10]; H616 PWM driver [11].

## Wiring and pins
| Signal | SoC pin | Stock | ReduxOS DT | Evidence |
|---|---|---|---|---|
| RGB D0-D23, DCLK, DE, HSYNC, VSYNC | PD0-PD27 | `rgb24@0`, mux 2, drive 3; sleep `lcd0_suspend` mux 7 | `lcd0_rgb888_pins` | [D] [1] L1933-1950 |
| SPI SCK / SDI / CS | PI9 / PI10 / PI8 | `lcd_gpio_0/1/2`, output | `spi-gpio`, `spi-3wire`, 3.125 MHz | [D] [1] L3505-3507, [12] |
| Reset (RESX, active low) | PI14 | `lcd_gpio_3`; code writes PI_DAT bit 14 | `reset-gpios` active low | [D] [1] L3508, [2] |
| Panel power switch | PI15 | `lcd_gpio_4`; code sets PI_DAT bit 15 | `regulator-fixed` `vdd-lcd`, no start-up delay | [D] [1] L3509, [2], [12]. Rail voltage not in any source |
| Panel ID strap | PE6 | function 6 (PE_EINT6) + pull-up, read PE_DAT bit 6 | input + pull-up in our u-boot | [D] [2], [9] pinctrl L414-418, [12] |
| Backlight PWM | PD28 (PWM0, mux 2) | `pwm0@0`; no backlight enable GPIO (`lcd_bl_en` empty) | `pwm-backlight` | [D] [1] L1953, L3504, [9] pinctrl L378 |

The serial bus samples SDI on rising SCL; a read returns data on the same line when SDI/SDO are tied [D] [3] p115.

## How the stock firmware drives it
**Timing, stock DT `lcd0`.** BSP `lcd_hbp`/`lcd_vbp` include the sync width; the BSP writes `ht-1`, `hbp-1`, `vt*2`, `hspw-1`
into TCON0_BASIC1..3 [D] [8] de_lcd.c L712-723, the same encoding mainline uses [D] [9] tcon.h L71-80.
| | 202505 DT [1] L3478-3489 | 2026 DT [2] L3843-3854 | ReduxOS panel file [12] |
|---|---|---|---|
| DCLK | 26 MHz | 54 MHz | 26 MHz |
| h total / front / sync / back | 820 / 54 / 2 / 44 | 1679 / 913 / 2 / 44 | 813 / 47 / 4 / 42 |
| v total / front / sync / back | 536 / 36 / 5 / 15 | 536 / 36 / 5 / 15 | 533 / 33 / 4 / 16 |
| Refresh | 59.16 Hz | 60.003 Hz | 60.00 Hz |
Front porches and refresh are arithmetic from the DT values [D]. Both stock DTs use one `lcd0` node for both panels [D].

**Polarity and clock edge.** Both stock DTs set `lcd_hv_sync_polarity = 3` and `lcd_hv_clk_phase = 1` [D] [1] L3494-3495, [2].
The BSP writes `sync_inv = 3` (IO_POL bits 24-25) and, for phase 1, `clk_inv = 0`, `dclk_sel = 2` (bits 28-30) [D] [8]
de_lcd.c L999-1018, de_lcd_type.h L234-243. So stock TCON0_IO_POL = `0x23000000` [D] (arithmetic). Meaning: bits 24/25 invert
IO0/IO1 (VSYNC/HSYNC per mainline names), so syncs are active high; bit 26 (DCLK invert) clear, so data is launched on the rising
edge; `dclk_sel` 010 = "DCLK2, 2/3 phase offset" [D] [7] p519, [9] tcon.h L114-119. The BSP comment calls phase 1 "90 degree" [8].

**Panel register 0x23 (page 1).** Stock sends `23h = A2h` in both u-boot and kernel [D] [2] (disassembly below). Per the datasheet
bits: sync_mode `10` = DE mode, VS/HS polarity bits 0, `dpl = 1` "data fetched at the falling time", DE active high [D] [3] p68.
D7 = 1 is a bit the datasheet marks 0 [D]. So stock: panel ignores HS/VS, samples on the falling edge, which is half a period
after the TCON launches data. Stock also ends page 0 with `3Ah = 55h` (16-bit pixel; pins D[20:16], D[13:8], D[4:0] [D] [3] p52,
p111) and `36h = 09h`, and dithers in the TCON (`lcd_frm 1` = RGB666 [D] [1] L3493, [8] include.h L678).

**Power-on order** (stock 2026 u-boot open flow at 0x4a027bb4 and kernel open flow at file offset 0x3a4978; identical) [D] [2]:
1. Power on: SPI and reset pins ORed to output in PI_CFG1 (u-boot `|= 0x11000111`, kernel `|= 0x111`; field codes [6] p719),
   PI15 high, LCD pins to their function. Wait 30 ms. The OR only works if the pins were already 0, not the reset value 7 [I].
2. Panel init: PI14 high 15 ms, low 50 ms, high, wait 100 ms. u-boot only: set PE6 to function 6 with pull-up, read PE_DAT bit 6
   at once (no settle delay); `lcd_type = !PE6`. Then about 148 commands (`FF 30 52 0x` page selects), `11h`,
   200 ms, `29h`, 100 ms (PE6 low); the PE6-high branch starts with `D7 61 74 97` and ends `11h`, 120 ms, `29h`. Wait 50 ms.
3. TCON on. Wait 100 ms. 4. Backlight on.
Power-off (kernel close flow 0x3a48e0): backlight off; `28h`, 10 ms, `10h`, 50 ms, then 200 ms; TCON off; pins released,
25 ms, then a 500 ms wait [D] [2]. Stock re-runs the whole init in the kernel, including the reset pulse [D].

**Backlight.** `lcd_pwm_freq 50000`, `lcd_pwm_pol 1`, max 255, default 50, in both DTs [D] [1] L3479-3483, [2]. The BSP passes
pol 1 as `PWM_POLARITY_INVERSED`, which its PWM driver turns into PCR active state 1 [D] [8] disp_lcd.c L2595,
pwm-sunxi-new.c L170-190; active state 1 = high while PCNTR >= entire-active [D] [6] p780-781. Mainline-style normal polarity
also drives the duty high [D] [11] L1345-1365. Same waveform.

## How other projects handle it
| Project | What it does (from its source, leads only) | Read |
|---|---|---|
| Mainline `97d73c8` | `sun50i-h616.dtsi` has no LCD TCON or PWM nodes; `panel-newvision-nv3052c.c` has no RG34XX-SP entry [D] [9] | 2026-12-13 |
| ROCKNIX | panel-mipi (`0110`), H616 PWM (`0008`), backlight period 40000 ns; separate v1 and v2 trees and `.panel` files [D] [16] | `19d2594` |
| Batocera | Same patch stack and trees as ROCKNIX [D] [16] | `d40424c` |
| Knulli | Vendor 4.9 BSP kernel, so the stock path applies [I] (kernel config) [16] | `ab3a680` |
| muOS | Stock kernel and the stock 2026 package [2]; `refresh 60.004` for rg34xx-sp, matching the 2026 DT's 60.003 Hz [D] [15] | `f2665cd` |

## ReduxOS today
- DT [`sun50i-h700-redux-display.dtsi`](../../kernel/dts/sun50i-h700-redux-display.dtsi): spi-gpio panel node, `vdd-lcd`
  (PI15, no `startup-delay-us`), reset PI14 active low, `pwms = <&pwm 0 40000 0>` (25 kHz), levels 0-255, default 50 [D].
- Panel file from [`gen_panel_firmware.py`](../../tools/panel/gen_panel_firmware.py): mode flags `NHSYNC|NVSYNC`, bus flags
  `DE_HIGH|PIXDATA_DRIVE_NEGEDGE`, delays reset/init/sleep/backlight 1/10/120/120 ms (v1) and 10/50/120/120 (v2), register
  0x23 rewritten to 00h on v1 only; v2 keeps stock's panel commands but gets the same SoC flags [D] [12].
- Mainline then writes IO_POL = `0x04000000` (only bit 26) and never touches bits 28-30 [D] [9] tcon.c L568-586. Panel at
  0x23 = 00h: sync+DE mode, HS/VS active low, rising-edge sampling, DE high, the datasheet defaults [D] [3] p68, p111.
- panel-mipi prepare: regulator on, reset asserted `reset_delay`, released, `init_delay`, read 04h, init, `11h`, `sleep_delay`;
  enable: `29h`, `backlight_delay`; unprepare: `10h`, `sleep_delay`, reset asserted, regulator off [D] [10] L777-897.
  DRM enables the CRTC (TCON) before the encoder, so DCLK runs during panel init [D] [9] drm_atomic_helper.c L1765-1774.
- u-boot ([`0001` patch](../../uboot/patches/0001-sunxi-rg34xxsp-dt-selection.patch)): PI14 pulse 15/50/100 ms, PE6 input,
  pull-up, 100 us, read, pull-up off. PI15 is not switched on first [D] [12].
- Device: PE6=0 and the `-redux-panel` tree [V] [13]; panel file installed (562 bytes) and `spi0.0` bound [V] [13]; two kernel
  warnings 3 ms apart just before the bind [V] [13] (bench6 L44-45). Their trace (`panel_mipi_get_modes` ->
  `drm_connector_set_panel_orientation`, drm_mode_object.c) is only in a bench note [14].

## Solutions
Designs only (no code changed). Our own mainline code; nothing ported from vendor code.
| # | Problem | Design (what ReduxOS should do to the hardware) | Primary source per step | How verified |
|---|---|---|---|---|
| S1 | Sync polarity and DCLK edge opposite to stock | Use one coherent set, stock's: mode flags `PHSYNC|PVSYNC`, bus flags `DE_HIGH|PIXDATA_DRIVE_POSEDGE`, keep stock `23h = A2h` (drop the 00h rewrite). Mainline then writes IO_POL `0x03000000`. Do this at least for the v2 file, whose panel side is stock-configured but whose SoC side is not. | Stock IO_POL [8] L999-1018 + [1][2]; 23h bits [3] p68; mainline mapping [9] tcon.c L568-586 | Desk: recompute IO_POL from flags; regmap dump in a later bench, not proposed here |
| S1b | DCLK phase (`dclk_sel = 2`) | Optional. Mainline has `SUN4I_TCON0_IO_POL_DCLK_PHASE()` but never writes it; a TCON change driven by a new DT property would set bits 28-30 to 010, giving exactly `0x23000000`. Missing: no source says what the offset buys on this panel; with rising-edge launch and falling-edge sampling, half a period of setup already exists [I]. | [7] p519; [9] tcon.h L115 | Needs the reason, see Unknowns |
| S2 | 60.0 Hz (ours) vs 59.16 Hz (2025 stock) | Not a defect: stock moved to 60.003 Hz in 2026. Design: adopt the 2026 stock mode with S1: clock 54000 kHz; h 720/1633/1635/1679; v 480/516/521/536. Mainline then writes BASIC1 `1678<<16 | 45`, BASIC2 `1072<<16 | 19`, BASIC3 `1<<16 | 4`, equal to what the BSP writes from that DT. 54 MHz is exact from PLL_VIDEO0 = 324 MHz (6 x N, N = 54) / 6 [I] (arithmetic). | [2] L3843-3854; [8] L712-723; [9] tcon.c L536-563, ccu L136-150, L650-658, dclk L70-112 | Desk register comparison above |
| S3 | Backlight 25 kHz vs 50 kHz | `pwms = <&pwm 0 20000 0>`: 50 kHz, normal polarity (same waveform as stock pol 1). At 24 MHz that is 480 counts, inside the 16-bit PPR field, so 255 levels stay distinct. Keep 0-255, default 50. | [1] L3481-3483; [8]; [6] p779-781, p797; [11] | Desk: period/duty arithmetic |
| S4 | Orientation WARN | In `sun4i_rgb_init`, after `drm_connector_init()`, call `drm_connector_set_orientation_from_panel(&rgb->connector, rgb->panel)`. That runs before `drm_dev_register()`, so the later call in `panel_mipi_get_modes` returns at "Already set?" and no property is created after registration. | [9] rgb.c L240-248, drm_connector.c L3335-3337, L3399-3418, drm_mode_object.c L46, L246; [10] L925-937 | Desk: read the call order; the two warnings should vanish from the boot log **Implemented 2026-12-13 as kernel/patches/0014, compile-tested.** |
| S5 | Panel identification | Keep PE6 as the first gate (stock does), but read it as stock does: PI15 on, 30 ms, PI14 pulse, then PE6 with pull-up. Then in the kernel, refuse to send the v1 sequence unless 04h reads `30 52 01`; on any other ID leave the panel dark. | [2] u-boot 0x4a0262e4, 0x4a027c58; [3] p30; [10] L777-785 | Desk only; the ID check needs our own driver change |
| S6 | Power, reset, init timing | (a) `startup-delay-us = <30000>` on `vdd-lcd` (stock waits 30 ms after PI15). (b) Reset low >= 10 us is enough (tRESW); keep 1 ms. (c) `init_delay` 120 ms: tREST is 120 ms when reset hits a panel in Sleep Out, 5 ms from Sleep In; stock waits 100 ms. (d) `sleep_delay` 120 ms covers the 5 ms after `11h` and the 120 ms between `10h` and a new `11h`. (e) Power-off order already meets "sleep in, then power off". (f) DCLK running during init is allowed: the datasheet only says PCLK runs all the time. | [2]; [3] p39, p111, p118-120, p124; [10] L818-897 | Desk timing table |

## Assumptions removed
- "Refresh is 59.16 Hz on stock": true only for the 2025 DT; the 2026 stock DT gives 60.003 Hz [2].
- "Stock pol 1 gives a different PWM": removed; same waveform [6][8][11].
- "The board has a mini HDMI port" and the HDMI wiring notes: project-note only, out of scope here, dropped.
- "The panel stays lit in s2idle": project note only, not re-checked, dropped.
- "ReduxOS settings are wrong": not shown. They match the NV3052C datasheet defaults and give a picture [3] [14].
- 71 x 48 mm panel size: no primary source; stock's 150 x 94 mm is a 7-inch value, cosmetic [1] L3476-3477 [I].
- Display ID `305201` and the WARN trace: kept, but tagged project note; the raw logs on disk do not contain them.

## Unknowns
| Unknown | Why it matters | Source avenues |
|---|---|---|
| PE6-high controller and its 04h ID | S5 for v2 units | Exhausted: GC9703C (DSI only), GC9503NP (other unlock), stock 2026 sequence (no decodable polarity register). Open: ROCKNIX history of the v2 tree; flex photos. Else needs a device check (only after the source avenues above are reported exhausted) |
| Why stock offsets DCLK (`dclk_sel 2`) and sets 23h D7 | S1b | Exhausted: BSP, A64/H616 manuals, NV3052CGRB p68. Open: T507 manual (H616 sibling with LCD TCON) |
| Backlight LED driver chip and its PWM limit | S3 | Exhausted: stock DT (no enable GPIO, no chip). Open: board photos |
| Real DCLK and PLL rate on our kernel | S2 | Open: the display-layer series' TCON `dclk_min_div` for H616. Else needs a device check (only after the source avenues above are reported exhausted) |
| 2025 u-boot/kernel code | Only the 2026 code was disassembled | Open: a 2025 boot package (not on disk) |
| Panel data-line mapping for 16-bit mode (`3Ah 55h`) | Dithering choice (bpc 6 turns on TCON FRM) | Open: flex pinout photos; mainline dithers only at bpc 6 [9] tcon.c L322 |

## Sources
1. Stock DT 202505 (decompiled): /home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/board.dts, cited as L<n>.
2. Stock 2026 package as shipped by muOS `f2665cd`: https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp/package
   (`u-boot.fex` sha256 b9b39ab2..., `kernel.bin` 4f9b9c49..., `sunxi.dts` lcd0 L3830-3878). Disassembled with capstone: u-boot
   (load 0x4A000000) detect/init 0x4a0262e4, open flow 0x4a027bb4, power-on 0x4a027c58; kernel.bin file offsets: open flow
   0x3a4978, power-on 0x3a4a0c, init 0x3a29b0, close 0x3a48e0, exit 0x3a244c, panel name `rg34xxsp_v1` 0xfac580.
3. NV3052CGRB datasheet V0.1: https://www.lcd-module.de/fileadmin/eng/pdf/zubehoer/NV3052CGRB-Datasheet-V01.pdf
4. NV3052C datasheet V0.2: https://focuslcds.com/wp-content/uploads/Drivers/NV3052C.pdf
5. GC9703C V1.2: https://focuslcds.com/wp-content/uploads/Drivers/GC9703C.pdf; GC9503NP V1.7: https://dl.espressif.com/dl/schematics/GC9503NP_DataSheet_V1.7.pdf
6. H616 user manual V1.0 (mirror): https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (TV_IO_POL p426, PI_CFG1 p719, PWM p779-781, PPR p797).
7. A64 user manual V1.0: https://files.pine64.org/doc/datasheet/pine64/Allwinner_A64_User_Manual_V1.0.pdf (TCON0_IO_POL_REG p519).
8. Allwinner BSP 4.9 sun50iw9 (Orange Pi mirror): https://github.com/orangepi-xunlong/linux-orangepi/tree/orange-pi-4.9-sun50iw9/drivers/video/fbdev/sunxi/disp2
   (`disp/de/lowlevel_v2x/de_lcd.c`, `de_lcd_type.h`, `disp/de/disp_lcd.c`, `include.h`) and `drivers/pwm/pwm-sunxi-new.c`.
9. Mainline at https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/ : `drivers/gpu/drm/sun4i/sun4i_tcon.c`,
   `sun4i_tcon.h`, `sun4i_rgb.c`, `sun4i_tcon_dclk.c`, `drivers/gpu/drm/drm_connector.c`, `drm_mode_object.c`, `drm_atomic_helper.c`,
   `drivers/clk/sunxi-ng/ccu-sun50i-h616.c`, `drivers/pinctrl/sunxi/pinctrl-sun50i-h616.c`, `include/drm/drm_connector.h`.
10. panel-mipi (series 937983 v2) as carried by ROCKNIX: https://github.com/ROCKNIX/distribution/blob/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700/patches/linux/0110-v2_20250226_kikuchan98_drm_panel_add_generic_mipi_panel_driver.patch (patch line numbers).
11. H616 PWM driver as carried by ROCKNIX, same tree, `patches/linux/0008-v8_20260804_james_hilliard1_introduce_allwinner_h616_pwm_controller.patch`.
12. ReduxOS: [`sun50i-h700-redux-display.dtsi`](../../kernel/dts/sun50i-h700-redux-display.dtsi), [`gen_panel_firmware.py`](../../tools/panel/gen_panel_firmware.py),
    [`extract_rg34xxsp_panels.py`](../../tools/panel/extract_rg34xxsp_panels.py), [`uboot/patches/0001`](../../uboot/patches/0001-sunxi-rg34xxsp-dt-selection.patch).
13. Raw device logs (owner's unit): /mnt/user-data/uploads/.reduxos-bench/reduxos-bench6-serial.log (L44-45, L101, L128-129) and reduxos-bench9-uart.log.
14. Bench notes (leads only): /mnt/project-files/reduxos-bench/bench4-2026-12-08.md rows 2-3; bench5-2026-12-09.md KR note; bench8-results.md L48.
15. muOS screen config: https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp/config/screen
16. ROCKNIX https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700 ;
    Batocera https://github.com/batocera-linux/batocera.linux/tree/d40424cb744e618d03e890284c3802feeca4823f/board/batocera/allwinner/h700 ;
    Knulli https://github.com/knulli-cfw/distribution/tree/ab3a6809286b3cff1648fb8c96a0200bc869beb6/board/batocera/allwinner/h700
