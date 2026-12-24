# Kernel credits: patches and DT fixes taken from ROCKNIX

ReduxOS carries these fixes from [ROCKNIX](https://github.com/ROCKNIX/distribution)'s H700 kernel patches
(`projects/ROCKNIX/devices/H700/patches/linux/`, read at `b7ef96e`, 2026-12-10) under the better-wheel rule
([`CONTRIBUTING.md`](../CONTRIBUTING.md)). Each patch keeps its author's `From:` line. All are GPL-2.0 (kernel).
Desk only: built with W=1 and checkpatch-clean on our tree (torvalds `97d73c8` + our layers); none has run on an
RG34XX-SP under ReduxOS yet.

| Here | ROCKNIX | Author | What it fixes |
|---|---|---|---|
| `patches/0007-phy-fix-OTG-host-mode.patch` | 0151 | Philippe Simons | phy0 VBUS and routing for USB OTG host mode. Changed only for checkpatch/W=1 (comment style, whitespace, `regulator_enable()` return checked). Inert until the DT sets `dr_mode = "otg"`; see the note below |
| `patches/0008-Input-axp20x-pek-...` | 0157 | Jacob Cook | The power-key press that wakes the system is no longer reported, so a wake doesn't suspend again |
| `patches/0009-phy-sun4i-usb-disable-the-clock-...` | 0160 | Jacob Cook (also posted by Xu Rao, linux-arm-kernel, 2026-07) | `sun4i_usb_phy_init()` disabled the wrong clock; the USB PHY stayed clocked across suspend |
| `patches/0010-clk-sunxi-ng-h616-register-CPU-PLL-...` | 0164 | Ilya Titov | H616 CPU PLL notifier order |
| `patches/0011-clk-sunxi-ng-h616-Gate-the-PLLs-...` | 0165 | Arun Iyengar | H616 PLLs gated with their output-enable bit |
| `patches/0012-clk-sunxi-ng-h616-Register-GPU-PLL-...` | 0166 | Arun Iyengar | H616 GPU PLL notifier order |
| `patches/0013-mmc-sunxi-mmc-Mask-DATA0-...` | 0158 | Jacob Cook (ROCKNIX's patch notes Claude assisted) | The H616 "eMMC" controller drives TF2 here; it left DATA0 unmasked during clock updates, so a busy card made the update time out (`update clk timeout`, seen on mmc2 at bench 5) and the card dropped |
| `patches/0019-ASoC-sun4i-codec-gate-the-H616-codec-clocks-...` | 0163 (read at `0cecc51`) | Kailash (kailashrs/H700_rocknix_enhancement `c2dcab6bb`; ROCKNIX's patch notes Claude assisted) | The codec had no PM ops: its bus and module clocks and PLL_AUDIO0 ran through sleep. Suspend part only: 0163's switched `cldo1` amplifier supply is left out, because stock enables that rail once and never switches it ([audio.md](../docs/hardware/audio.md)) |
| `dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`: `regulator-always-on` on `vcc-tf2` | 0159 | Jacob Cook | TF2 card back-powered through its I/O pins in suspend. With 0158 it keeps TF2 alive across suspend (devusb/nixos-handheld dropped its TF2 rebind-on-resume workaround on the strength of the pair). Ported to our own `vcc-tf2` node (ROCKNIX's patch targets the RG35XX-2024 tree) |
| `patches-display/0003-drm-sun4i-gate-the-display-pipeline-...` | 0161 (fca6ac51) | Kailash (kailashrs/H700_rocknix_enhancement 77df6bbdc; notes Claude assisted) | DE, mixer, TCON and tcon-top clocks released across system suspend. Rebased onto our display layer by hand (two hunks); TCON and tcon-top gating keyed on the `allwinner,sun50i-h616-display-engine` DRM master, because our tree binds the R40/H6 TCON compatibles |
| `patches-display/0004-pinctrl-sunxi-release-the-LCD0-pads-...` | 0162 (fca6ac51) | Kailash (af90bc4cd) | PD0-PD27 get mux 7 (`io_disabled`) as panel-mipi's `sleep` pinctrl state, as stock's `lcd0_suspend`. ROCKNIX's rg35xx-2024.dts hunk dropped; the sleep state is in our `sun50i-h700-redux-display.dtsi` |

**USB OTG DT, not taken yet.** ROCKNIX's 0152 turns on OTG for the RG35XX-2024 family with VBUS on PI16 and ID
detect on PI4. The RG34XX-SP vendor DT (`usbc0`) matches PI16 for VBUS but has **no ID pin**
(`usb_id_gpio` empty, `usb_detect_type = 2`): it detects the role through the AXP717's Type-C logic. So 0152 can't
be copied as is. The OTG DT needs that check first.

**Not ported yet:** 0204 (HDMI audio, which depends on ROCKNIX's display/HDMI series 0002). 0161 and 0162 are carried
above. 0163's amplifier-supply half is left out on purpose (row above).
