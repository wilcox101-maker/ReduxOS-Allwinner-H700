# Display panel: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

How ReduxOS lights the panel without vendor data (the owner-made panel file) is in [`../panel.md`](../panel.md).
This page is the hardware entry: what the panel is, how it is wired and how others drive it.

## Summary
- A 720x480 24-bit parallel RGB panel on LCD TCON0, set up over a bit-banged 3-wire SPI bus [D] [1][2].
- Two panel variants exist. The original uses a NewVision NV3052C controller; the newer one matches the GalaxyCore
  GC9703 family [D] [3][4]. Stock u-boot tells them apart by one strap, PE6 [D] [3].
- The owner's unit has the original panel: PE6=0 and the panel answers ID `30 52 01`, the NV3052C's ID [V] [10].
- ReduxOS drives it with the generic `panel-mipi-dpi-spi` driver plus an owner-made init file, PWM backlight at 25 kHz.
  Picture and backlight work on the owner's unit [V] [10]. No HDMI.
- Rule: never drive an unidentified panel, so u-boot never selects the newer panel's tree [D] [4][5]. Top unknown: which
  controller a PE6-high unit really carries (no RGB-mode GC9703 datasheet); its ID is readable on the 3-wire bus [D] [22].

## Datasheets and primary sources
- NV3052C datasheet V0.2 (2018), NewVision, hosted by Focus LCDs (third-party host of the vendor document, marked
  "Confidential"): https://focuslcds.com/wp-content/uploads/Drivers/NV3052C.pdf. 720xRGBx1280 RAMless driver,
  SPI/RGB system interface (p7), Read Display ID 04h returns 30h/52h/01h (p35), serial interface section 6.3 (p164).
- NV3052CGRB datasheet V0.1 (2020), the RGB-only variant, hosted by Electronic Assembly (distributor copy):
  https://www.lcd-module.de/fileadmin/eng/pdf/zubehoer/NV3052CGRB-Datasheet-V01.pdf. SPI write mode, CSX/SCL/SDI,
  sampled on rising SCL (section 6.2, p116).
- GC9703C datasheet V1.2 (2023-12-20), GalaxyCore, hosted by Focus LCDs (third-party host):
  https://focuslcds.com/wp-content/uploads/Drivers/GC9703C.pdf. This part is **MIPI-DSI only** (p5, p6). It shows the
  family command set: D7h "manufacture command enable", D0h page set (p50), ID 04h with ID2 = 97h (p51).
  No datasheet for an RGB/SPI GC9703 variant was found. So the GC9703 identification rests on the init sequence only.
- Stock vendor DT `lcd0@01c0c000` node and pin groups (decompiled, 202505) [1].
- H616 user manual (TCON LCD, PWM chapters): https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf.

## Wiring and pins
| Signal | SoC pin | Stock DT | ReduxOS DT | Evidence |
|---|---|---|---|---|
| RGB data D0-D23 + DCLK, DE, HSYNC, VSYNC | PD0-PD27 | `rgb24@0`, function `lcd0`, mux 2, drive 3, no pull; sleep state `lcd0_suspend` mux 7 | `lcd0_rgb888_pins` (from series 984067) | [D] [1] L1933, [6] |
| Panel SPI SCK | PI9 | `lcd_gpio_0`, output, 1 | `spi-gpio` `sck-gpios` | [D] [1] L3505, [6] |
| Panel SPI MOSI (SDI) | PI10 | `lcd_gpio_1` | `mosi-gpios` | [D] [1], [6] |
| Panel SPI CS | PI8 | `lcd_gpio_2` | `cs-gpios` | [D] [1], [6] |
| Panel reset (active low) | PI14 | `lcd_gpio_3` | `reset-gpios` | [D] [1], [6] |
| Panel power switch | PI15 | `lcd_gpio_4` | `regulator-fixed` `vdd-lcd`, 3.3 V, active high | [D] [1], [6]; the 3.3 V value is a DT label, not measured |
| Panel ID strap | PE6 | read by stock u-boot (pull-up on, after a PI14 reset pulse) | read by our u-boot, picks the DTB | [D] [3]; [V] PE6=0 [10] row 2 |
| Backlight PWM | PD28, PWM0 | `pwm0@0` mux 2; sleep `io_disabled` | `&pwm` `pwm0_pin`, `pwm-backlight` | [D] [1] L1954, [6] |
| SPI read-back (no MISO) | PI10 shared | none | `spi-3wire`: the panel answers on the same data line | [D] panel-mipi reads ID 04h after reset, before init [22]; [V] ID `305201` logged [10] row 3 |

The bus is 3-wire, 9-bit (a D/C bit before each byte), as the NV3052C serial interface defines it [D] (NV3052CGRB p116).
ReduxOS sets `spi-3wire` and 3.125 MHz, the same as the upstream RG35XX panel nodes [D] [6][8].

## How the stock firmware drives it
**Timing (stock DT `lcd0`)** [D] [1] L3465-3510:
| Property | Value | Meaning |
|---|---|---|
| `lcd_if`, `lcd_hv_if` | 0, 0 | parallel HV (RGB) |
| `lcd_x` x `lcd_y` | 720 x 480 | active area |
| `lcd_dclk_freq` | 26 (MHz) | pixel clock |
| `lcd_ht` / `lcd_hbp` / `lcd_hspw` | 820 / 46 / 2 | h total, back porch, sync |
| `lcd_vt` / `lcd_vbp` / `lcd_vspw` | 536 / 20 / 5 | v total, back porch, sync |
| `lcd_hv_clk_phase` | 1 | clock phase (BSP enum; exact meaning not checked) |
| `lcd_hv_sync_polarity` | 3 | both syncs active high [I] (bit per sync; `gen_panel_firmware.py` states stock syncs are active high [7]) |
| `lcd_frm` | 1 | dithering on |
| `lcd_width` / `lcd_height` | 150 / 94 | physical size field; does not match a 3.4 inch panel (71 x 48 mm), see Unknowns |
| `lcd_driver_name` | `fog_fj035fhd05_v1` | BSP panel driver; its table entry is named `rg34xxsp_v1` [D] [12] |

Refresh: 26 MHz / (820 x 536) = 59.16 Hz [D] (arithmetic; also Redux hardware map [13]).
If the BSP counts sync inside the back porch (its usual convention), the front porches are h 54 and v 36 [I].

**Init and identify.** Stock u-boot (2018.05) sets PI8/9/10/14/15 as outputs, pulses reset on PI14 (1, 15 ms; 0, 50 ms;
1, 100 ms), reads PE6 with its pull-up on, and sends one of two sequences: PE6 low gives 148 NV3052C commands
(`FF 30 / FF 52 / FF 01` page selects) and env `lcd_type=boe`; PE6 high gives the other sequence. On 2025 firmware
PE6 high meant an older third panel (`old`); V1.0.6 reuses it for the v2 (GC9703-like) sequence. `lcd_type` goes on
the kernel command line, and the stock kernel driver branches on it the same way [D] [3][4].

**Backlight.** PWM0 at `lcd_pwm_freq` 50000 Hz, `lcd_pwm_pol` 1, max 255, default `lcd_backlight` 50 [D] [1] L3481.
Userspace sets it with `/dev/disp` ioctl 0x102 (`DISP_LCD_SET_BRIGHTNESS`, screen 0, 0-255; get 0x103). The launcher
has 8 levels (5, 10, 20, 50, 70, 140, 200, 255) on MENU+VOL [D] [14]. There is no `/sys/class/backlight` on stock [V] [13].

**HDMI.** Stock enables `hdmi@06000000` (`hdmi_used 1`, HDCP, CEC) as screen1 with hot-plug (`dev1_do_hpd 1`)
[D] [1] L3437, L3533. The board has a mini HDMI port [D] [2] finding 12. Stock blocks brightness changes while HDMI is
active [D] [14].

## How other projects handle it
| Project | How the panel is driven | Source, date read |
|---|---|---|
| Mainline (pin `97d73c8`) | No H616 TCON, LCD pins, PWM or HDMI nodes in `sun50i-h616.dtsi`, so no RG35XX/34XX panel runs on plain mainline [D]. `panel-newvision-nv3052c.c` has `anbernic,rg35xx-plus-panel` (640x480) but no RG34XX-SP entry [D] [8] L666. `panel-mipi-dbi` (drivers/gpu/drm/tiny) is a different driver for command-mode SPI displays with RAM; it does not apply to an RGB panel [D] [9]. | [8][9], 2026-12-13 |
| ROCKNIX | Carries kikuchan's generic driver (series 937983, `0110`), the H616 display patches (`0002`), H616 PWM (`0008`) and `pwm-backlight` at 40000 ns = 25 kHz (`0010`). `rg34xx-sp.dts` overrides the panel to `anbernic,rg34xx-sp-panel`, a separate `-v2-panel.dts` uses `anbernic,rg34xx-sp-v2-panel`; it ships both `.panel` files. Enables HDMI from the shared RG35XX tree. Extra fixes: RGB connector typed as DSI (`0155`), display gated across suspend (`0161`), LCD0 pads released while the panel is off (`0162`) [D]. On the owner's unit the original-panel tree worked first time and brightness worked [V] [15]. | ROCKNIX/distribution `19d2594`, 2026-12-11 |
| Batocera | Same patch stack as ROCKNIX (`linux_patches/0002`, `0010`, `0110`, `0111`), the same two RG34XX-SP DTs, `.panel` files in `fsoverlay/lib/firmware/panels/`, `CONFIG_DRM_PANEL_MIPI=y` [D]. | batocera.linux `d40424c`, 2026-12-11 |
| Knulli | Uses the vendor 4.9.170 BSP kernel (`linux-sunxi64-legacy.config`, modules under `4.9.170`), so the stock `disp`/`lcd0` path and stock u-boot panel detection apply [I] (from the kernel config and module tree). | knulli-cfw/distribution `ab3a680`, 2026-06-16 |
| muOS | Runs on the stock kernel. Device config `rg34xx-sp`: 720x480, `refresh 60.004`, `/dev/fb0`, HDMI state from `/sys/class/extcon/hdmi/cable.0/state`. Brightness: `setbl` through `/sys/kernel/debug/dispdbg` (or a sysfs backlight if present) [D]. The 60.004 Hz figure differs from the stock DT's 59.16 Hz; source not checked. | MustardOS/internal `f2665cd`, 2026-12-13 |

## ReduxOS today
- DT: [`sun50i-h700-redux-display.dtsi`](../../kernel/dts/sun50i-h700-redux-display.dtsi) wires mixer0, TCON TOP, TCON0,
  `spi-gpio` on PI8/9/10, reset PI14, `vdd-lcd` on PI15, `pwm-backlight` (`pwms = <&pwm 0 40000 0>` = 25 kHz, normal
  polarity, 0-255, default 50) and `iommus = <&iommu 0>` on mixer0 (fix for the bench-1 black panel) [D].
- Trees: [`-redux-panel.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux-panel.dts) (PE6 low, `anbernic,rg34xx-sp-panel`),
  [`-redux-v2-panel.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux-v2-panel.dts) (opt-in, never picked by u-boot),
  [`-redux-panel-iommu-off.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux-panel-iommu-off.dts) (A/B test) [D].
- Mode (in the panel file, set by [`gen_panel_firmware.py`](../../tools/panel/gen_panel_firmware.py)): 720x480, 26 MHz,
  h 47/4/42, v 33/4/16, syncs active low, DE high, data on the falling edge, 71 x 48 mm [D]. That is
  26 MHz / (813 x 533) = 60.0 Hz, not stock's 59.16 Hz [D] (arithmetic). Register 0x23 on page 1 is set to 0x00
  (stock 0xA2) to match the active-low syncs [D] [3]; mainline's NV3052C driver calls 0x23 "RGB interface control" [8] L266.
- Kernel: series 984067 (display engine, TCON), 1202273 (H616 PWM), 937983 (panel-mipi) by reference in
  [`display-layer.txt`](../../kernel/upstream/display-layer.txt); [`patches-display/`](../../kernel/patches-display/) adds
  the bindings. Config: `PWM_SUN8I`, `BACKLIGHT_PWM`, `SPI_GPIO`, `DRM_PANEL_MIPI` as modules; no HDMI driver [D].
- Init file: made by the owner with [`reduxos-panel-setup`](../../tools/reduxos-panel-setup) and
  [`extract_rg34xxsp_panels.py`](../../tools/panel/extract_rg34xxsp_panels.py); installed by
  [`reduxos-panel-install`](../../image/rootfs/usr/local/sbin/reduxos-panel-install). Details: [`../panel.md`](../panel.md).
- On the owner's V2.0 unit [V] [10][11]: PE6=0, `-redux-panel.dtb`; 562-byte panel file installed, `panel-mipi` bound,
  mode 720x480@60, Display ID `305201`; backlight writes 0-255 work (0 = off), `root:video 664`.
- Known issues [V]: a non-fatal WARN at boot from `panel_mipi_get_modes` calling `drm_connector_set_panel_orientation`
  after the connector is registered (drm_mode_object.c:46, :246) [11][16]. The panel stays lit in s2idle suspend
  because nothing blanks it [10]. HDMI is out of scope for 1.0 ([`../roadmap.md`](../roadmap.md)).

## Unknowns
Source avenues only (owner, 2026-12-13). "Exhausted" lists what this page already read.
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Controller on PE6-high units (GC9703 family, a sibling, or the 2025 `old` panel) | Sending the wrong sequence breaks "never drive an unidentified panel" | Exhausted: GC9703C datasheet (DSI-only, p5), public GC9703 init code (via K9), ROCKNIX/Batocera DTs (name only, no ID). Open: search for an RGB-interface GC97xx datasheet; ROCKNIX/Knulli/muOS issue trackers and forum logs for a `MIPI Display ID` line from a v2-panel unit (panel-mipi prints it [22]); board/flex photos in teardown posts |
| Which ID a GC9703 RGB part returns on 04h | Would let detection rest on an ID, not only PE6 | Exhausted: GC9703C p51 (ID2 = 97h, DSI part). Open: same community logs as above |
| Meaning of stock `lcd_hv_clk_phase 1` and `lcd_hv_sync_polarity 3` | Confirms stock edge and polarity vs our DE-high, falling-edge, active-low mode | Open: BSP `disp2` TCON code in the stock kernel decomp (Ghidra, `tcon` HV set-up); Allwinner BSP sources for sun50iw9 on GitHub; H616 manual TCON LCD chapter (HV_CTL, IO_POL registers) |
| Meaning of stock `lcd_pwm_pol 1` vs our "normal" polarity | Inverted brightness if wrong | Open: BSP `sunxi-pwm` and `disp_lcd` code in the decomp; H616 manual PWM chapter (PCR active-state bit). Our setting works on the owner's unit [V] [10] |
| Why 25 kHz on mainline vs 50 kHz stock | Whine, low-level linearity | Exhausted: ROCKNIX `0010` (25 kHz, no reason given). Open: ROCKNIX commit history and PR discussion for `0010`; H616 PWM clock limits in the manual |
| `lcd_width/height` 150/94 in stock DT | Physical size reported to userspace | Open: other Anbernic H700 stock DTs (RG35XX-SP, RG34XX) to see if the value is copied; panel module markings in teardown photos |
| 59.16 Hz (stock) vs 60.0 Hz (ours) vs muOS 60.004 Hz | Audio/video sync in emulators | Exhausted: stock DT, our panel file, muOS device config. Open: muOS history for `screen/refresh` (where 60.004 came from); stock kernel decomp, whether the panel driver changes timing at run time |
| Orientation WARN root cause | Log noise; a later kernel may make it an error | Exhausted: bench trace [11]. Open: compare series 937983 `get_modes` with mainline panel drivers that call `drm_connector_set_panel_orientation` in `get_modes`; check whether ROCKNIX `0155` (connector type) changes it |
| Mini HDMI wiring (HPD, DDC, 5 V, power rails `vcc-hdmi`/`vdd-hdmi`) | Needed before any HDMI work | Open: stock DT pin groups and regulator map; ROCKNIX `0002` patch 20 (HDMI connector); H616 manual HDMI chapter |

## Sources
1. Stock DT (202505, decompiled): /home/user/Anbernic_RG34XXSP_Redux/reference/stock-202505/board.dts, lines cited as L<n>.
2. H700 `ghidra-w3-3-dt-diff.md` table 7 and finding 12: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md
   (its table 7 gives `lcd_driver_name = "rg34xxsp_v1"`; the 202505 DT says `fog_fj035fhd05_v1`, see [12]).
3. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/rg34xxsp-panel-detect-and-uboot-patch.md
4. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/k9-newer-panel-gc9703.md
5. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r29-gc9703-panel-driver.md and
   https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/r19-display-layer.md
6. [`kernel/dts/sun50i-h700-redux-display.dtsi`](../../kernel/dts/sun50i-h700-redux-display.dtsi)
7. [`tools/panel/gen_panel_firmware.py`](../../tools/panel/gen_panel_firmware.py) (header notes)
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/gpu/drm/panel/panel-newvision-nv3052c.c#L666
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/gpu/drm/tiny/panel-mipi-dbi.c#L539 and
   https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi
10. Bench 4, 2026-12-08 (owner's RG34XX_SP V2.0, original panel): /mnt/project-files/reduxos-bench/bench4-2026-12-08.md rows 2, 3, 5 and suspend notes.
11. Bench 5, 2026-12-09: /mnt/project-files/reduxos-bench/bench5-2026-12-09.md, KR note (orientation WARN trace).
12. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-plan.md (G0) and
    https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/anbernic-kernel-build-methodology.md
13. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/docs/hardware-map.md (Display)
14. https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md (brightness, ioctl table)
15. Bench 8 (ROCKNIX 20261202 on the owner's unit): /mnt/project-files/reduxos-bench/bench8-results.md row 2.
16. /mnt/project-files/reduxos-bench/bench8-results.md (WARN on each boot); [`../status.md`](../status.md).
17. ROCKNIX: https://github.com/ROCKNIX/distribution/tree/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700
18. Batocera: https://github.com/batocera-linux/batocera.linux/tree/d40424cb744e618d03e890284c3802feeca4823f/board/batocera/allwinner/h700
19. Knulli: https://github.com/knulli-cfw/distribution/tree/ab3a6809286b3cff1648fb8c96a0200bc869beb6/board/batocera/allwinner/h700
20. muOS: https://github.com/MustardOS/internal/tree/f2665cd6a17afcdf50ebae39b600eeb8cb9b4b24/device/rg34xx-sp/config/screen and `script/var/display.sh`
21. Datasheets: NV3052C https://focuslcds.com/wp-content/uploads/Drivers/NV3052C.pdf; NV3052CGRB
    https://www.lcd-module.de/fileadmin/eng/pdf/zubehoer/NV3052CGRB-Datasheet-V01.pdf; GC9703C
    https://focuslcds.com/wp-content/uploads/Drivers/GC9703C.pdf
22. ROCKNIX `0110` (kikuchan panel-mipi, series 937983 v2): `panel_mipi_read_display_id()` reads DCS 04h after reset and before the init sequence, https://github.com/ROCKNIX/distribution/blob/19d2594377f2a5bc529918278f33d40edf2c2c62/projects/ROCKNIX/devices/H700/patches/linux/0110-v2_20250226_kikuchan98_drm_panel_add_generic_mipi_panel_driver.patch
