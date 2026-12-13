# Audio: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 2). Tags: [D] source, [V] device, [I] inference.

## Summary
- The H700's internal H616-family audio codec is a 2-channel DAC with one output, LINEOUT (no capture). Its registers sit at 0x05096000; the manual gives a 4 KB window, and the DTs use 0x31C bytes. [D] [3] §8.4, [1][5]
- LINEOUT feeds both the speaker and the headphone jack through a passive analog mux (74HC4052D). The speaker amp is enabled on PI5, and headphones are detected on PI3. [D] [1][6][18]
- Supplies: the codec's analog supply AVCC is PMIC ALDO4 at 1.8 V. The speaker amp runs from CLDO1 at 3.3 V. The stock driver switches CLDO1; mainline keeps it always on. [D] [1][2][6]
- ReduxOS uses mainline `sun4i-codec` (card id `Codec`) with our patches 0001/0002, so the amp delay is 100 ms. Playback goes through dmix and a softvol `PCM` control that the volume keys drive. Speaker and stereo headphones pass on the device. [V] [10][11]
- ReduxOS has no HDMI audio and no codec suspend handling. ROCKNIX carries both (0204, 0163), but has shipped its HDMI audio driver patch (0203) disabled since 2026-03. [D] [13][14][19]
- Top unknown: no text source names the speaker amplifier chip. [D]

## Datasheets and primary sources
- H616 User Manual V1.0, §8.4 Audio Codec, pages 539-567 (official Allwinner) [3]. linux-sunxi.org still returned HTTP 521 on 2026-12-13, so this was read from the Stanford mirror. Its memory map on page 31 lists "Audio Codec 0x0509 6000---0x0509 6FFF, 4K". [D]
- H616 User Manual §8.1 Audio HUB (pages 463 on): a crossbar joining I2S/PCM0-3, two digital audio mixers (DAM) and the APB DMA interface; I2S/PCM1 is wired to HDMI. [D] [3]
- Mainline driver `sound/soc/sunxi/sun4i-codec.c` and `sun50i-h616.dtsi` at the ReduxOS kernel pin [4][5] (upstream, GPL). On the mailing list: the H616 support series [18] and the commit that added the 700 ms wait [20].
- Stock vendor DT, firmware 202505 [1] (vendor, decompiled), plus the KR desk RE of the stock 4.9.170 kernel [2] and stock userspace [7] (third-party analysis).
- AXP717 datasheet V1.2 [12] for ALDO4/CLDO1 (official X-Powers). Rail details are in the PMIC entry.
- No speaker-amplifier datasheet: the chip is not identified (see Unknowns).

## Wiring and pins
| Signal | SoC pin / rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| Codec block | 0x05096000 (4 KB window; registers to 0x31C) | `codec@0x05096000`, `allwinner,sunxi-snd-codec`, size 0x31C | `codec@5096000`, `allwinner,sun50i-h616-codec`, DMA ch 6 TX only | [D] [3] p.31, [1] L2994, [5] L806 |
| Output | LINEOUTL/R (single-ended) or LINEOUTP/N (differential mono) | routing LINEOUT and SPK both from LINEOUTL/R_PIN | `"Speaker","LINEOUT","Headphone","LINEOUT"`; comment names a 74HC4052D analog mux | [D] [3] §8.4.3.1.1, [1], [6] L186 |
| Amp enable (PA) | PI5, active high | `pa-pin-0` PI5, level 1, `pa-pin-msleep-0 = 100` | `allwinner,pa-gpios` PI5; ReduxOS `allwinner,pa-delay-ms = <100>` | [D] [1] L3009-3011, [6], [9] |
| Headphone detect | PI3 | `hp-det-gpio` PI3, both edges, 200 ms debounce | `hp-det-gpios` PI3 active high, 150 ms debounce | [D] [1] L3012, [2], [4] L1597 |
| Codec analog supply | ALDO4, 1.8 V (AVCC pin) | `avcc-external`, `avcc-supply` = aldo4, `avcc-vol = 1800000` | `reg_aldo4` "avcc" 1.8 V. The H616 codec driver takes no supply; ALDO4 stays up as the pin controller's `vcc-pg-supply` | [D] [3] §8.4.3.1.3, [1], [6] L225, L291; [I] because [4] makes no `regulator` call |
| Speaker amp supply | CLDO1, 3.3 V | `allen_amp_power = "axp2202-cldo1"`, set to 3.3 V and enabled at codec probe | `reg_cldo1` "vcc-spkr-amp", `regulator-always-on` | [D] [1] L3000, [2], [6] L316 |
| HDMI audio | Audio HUB at 0x05097000, I2S/PCM1 to HDMI | `ahub_dam_plat@0x05097000`, `hdmi_codec`, card `ahubhdmi` okay | none in the pinned mainline H616 DT | [D] [3] §8.1, [1] L3047-3170, [5] |

## Codec registers that matter here (H616 manual §8.4.6) [D] [3]
| Register | Field | Meaning | Who sets it |
|---|---|---|---|
| 0x000 AC_DAC_DPC | bit 31 EN_DA | DAC digital part enable | mainline DAPM "DAC Enable"; stock playback event |
| 0x000 | bits 17:12 DVOL | attenuation = DVOL × -1.16 dB, 64 steps | mainline `DAC Playback Volume`; stock `digital volume` |
| 0x000 | bit 0 HUB_EN | "Audio Hub Enable" | stock only: `tx-hub-en` [I], control `tx hub mode` [17] |
| 0x310 DAC_REG | bits 15/14, 13/11, 12/10 | DAC L/R enable, LINEOUT L/R enable, mixer-to-LINEOUT unmute | both |
| 0x310 | bit 8 RAMPEN, bit 9 RSWITCH | ramp DAC enable; output = ramp DAC or VRA1 | stock `ramp-en`; mainline defines but never writes it [4] |
| 0x310 | bits 4:0 | LINEOUT volume: 0x1F = 0 dB down to 0x02 = -43.5 dB, 1.5 dB/step; 0 and 1 = mute | mainline TLV matches (2 → -43.5 dB) [4] L1087 |
| 0x31C RAMP_REG | bits 6:4 RS | ramp step: 3, 6, 12, 24, 48, 60, 96, 120 µs | stock `ramp-time-*` = 5 (60 µs if the value is RS) [I]; mainline leaves the reset value 0 (3 µs) |
| 0x31C | bit 0 RDEN | ramp digital enable | mainline DAPM "Line Out Ramp Controller" |
Correction to the KR decomp [2]: `lineout volume` 31 is 0 dB, not +1.5 dB. The manual and the mainline TLV agree on this.

## How the stock firmware drives it
**Kernel (4.9.170 BSP, KR Ghidra) [2]**
- Card `audiocodec`, playback only, with pin switches `LINEOUT` and `SPK`. [D] [1]
- Mixer: `digital volume` 0-63 (DVOL, inverted), `lineout volume` 0-31 (DT default 31 = 0 dB), and DAC-to-output mixer switches in reg 0x314. [D] [2][3]
- Amp enable: wait 100 ms, then drive PI5 high. Disable drives it low at once. The `SPK` DAPM event does nothing. The amp follows the jack logic instead. [D] [2]
- Jack: an IRQ on PI3 runs work that sleeps 200 ms and re-reads the pin, then calls `allen_spk_ctrl`. That turns the amp off while headphones are in. PI3 high means headphones in. State is in `axp2202-battery/spk_state`. [D] [2]
- Ramp: `ramp-en` with up/down time 5. `tx-hub-en` sets HUB_EN [I], which lets the Audio HUB/DAM feed the codec DAC. That is how stock mixes streams in hardware. [D] [1][3]
- PM: `sunxi_internal_codec_suspend`/`resume` and jack suspend/resume exist. [D] [2]

**Userspace [7]**
- `/etc/asound.conf`: the default PCM is a `hooks` PCM on `hw:audiocodec`. It locks `LINEOUT Switch`=1, `SPK Switch`=1, `OutputL Mixer DACL Switch`=1, `OutputR Mixer DACR Switch`=1 and `digital volume`=63. `playback_hdmi` goes to card `ahubhdmi`. [D] [7] L617, L872
- The launcher (dmenu) embeds tinyalsa and addresses controls by numeric id. `tinymixer`/`tinyplay` ship in appfs/bin. [D] [7] L646, L945, L959
- Volume keys: VOL+/VOL- step a level 0-10. In the launcher this only scales dmenu's own PCM by a software gain table. In games, `portsCtrl.dge`/`ndsCtrl.dge` write the `lineout volume` control (0-31) with the curve `0,5,10,16,19,21,23,25,27,29,31`. Some emulators apply a tinyalsa soft volume instead. The level persists in `axp2202-battery/openbor_volume`. MENU+VOL changes brightness. [D] [7] L243, L311, L323, L1026
- Speaker vs headphone: dmenu reads `/sys/module/snd_soc_sunxi_component_jack/parameters/jack_state`. With HDMI active, launches prepend `AUDIODEV=hw:2,0`. [D] [7] L403-404, L518

## How other projects handle it
| Project | Audio on H700 | Evidence |
|---|---|---|
| Mainline (pin 97d73c8) | `sun4i-codec` H616 variant, added from the H616 datasheet in 2024 [18]. Controls: `DAC Playback Volume`, `Line Out Playback Volume`, `Line Out Playback Switch`, mixer switches, `Line Out Source Playback Route`, a `Speaker` pin switch. The 2025 follow-up added the `Speaker`/`Headphone` widgets for the Anbernic "passive external mux". The spk event sleeps a fixed 700 ms: commit 1f2675f6 (2019) added it for an older sunxi board whose first sound was chopped, calling it "the best compromise". The codec has `use_pmdown_time`, so the path stays up for the ASoC power-down delay after a stream closes, and the wait is paid only on a cold start [I]. No PM ops. CLDO1 always on. | [D] [4] L1662, L1887-1960, L1997; [6]; [18][20] |
| ROCKNIX (next, 19d2594, 2026-12-11) | 0163 (Kailash, added 2026-09-18 in fca6ac514 "H700: firmware deep sleep") adds codec suspend/resume. It saves config registers and drops the codec clocks and PLL_AUDIO0. It also makes CLDO1 the codec's `allwinner,pa-supply`, switched with the speaker path with a 100 ms settle on both edges (the 700 ms stays). Its message says CLDO1 "stayed powered through sleep" and gives register readings measured on an RG34XX-SP. 0204 adds AHUB DAM/AHUB1 and an `HDMI` card in the DT. The driver patch 0203 (vendor `sunxi_v2` AHUB port) was renamed `.disabled` in 1ef561038 "h700: bump linux to 6.19.5" (2026-03-05), with no reason given, so nothing binds the 0204 nodes [I]. On the owner's unit ROCKNIX 20261202 passed speaker, headphones and volume keys. | [D] [13][14][19]; [V] [11] bench8 Part B row 8 |
| Batocera (master, d40424c, 2026-12-11) | Same patches 0163 and 0204, and 0203 **enabled**: `SND_SOC_SUNXI_MACH`, `_AHUB_DAM`, `_AHUB` built as modules. `S20-audio-volume` sets `amixer -c 0 set 'DAC' 63` at boot. | [D] [15] |
| Knulli (knulli-main, ab3a680, 2026-06-16) | Runs the stock 4.9.170 BSP kernel. Uses PipeWire (`S06audio`) and a `volume-button` script (`batocera-audio setSystemVolume ±5`). `hdmi_audio_switch.sh` picks the `ahub1_mach` card2 sink when HDMI is in, else `codec_mach` card0. | [D] [16] |
| muOS (internal, f2665cd, 2026-12-13) | Runs the stock BSP. Its `rg34xx-sp` config sets the volume control to `digital volume` and outputs to `LINEOUT SPK`. `asound.state` has `tx hub mode` On, `lineout volume` 31, `digital volume` 24, and the LINEOUT/SPK switches on. Uses WirePlumber. | [D] [17] |

## ReduxOS today
- Kernel: `CONFIG_SND_SUN4I_CODEC=m` ([kernel/config/rg34xxsp.config](../../kernel/config/rg34xxsp.config)). [D]
- Patches: [0001](../../kernel/patches/0001-ASoC-dt-bindings-allwinner-sun4i-a10-codec-add-allwi.patch) documents `allwinner,pa-delay-ms` (default 700, max 2000). [0002](../../kernel/patches/0002-ASoC-sun4i-codec-make-the-speaker-amplifier-delay-co.patch) reads it in the spk event; its message says it is compile-tested only. [D] [9]
- DT: [sun50i-h700-anbernic-rg34xx-sp-redux.dts](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts) sets `&codec { allwinner,pa-delay-ms = <100>; }`. Everything else is inherited from `rg35xx-2024.dts`. [D]
- Rootfs: [asound.conf](../../image/rootfs/etc/asound.conf) chains the default PCM as plug, then softvol `PCM` (-51..0 dB), then dmix on `hw:Codec,0` at 48 kHz for group `audio`. [reduxos-audio-init.sh](../../image/rootfs/usr/local/sbin/reduxos-audio-init.sh) sets a one-time baseline: `Line Out` 80%, `DAC` 80%, `Speaker` unmute, `Line Out Source` Stereo, `PCM` 100%. Volume keys go through triggerhappy ([reduxos-volume.conf](../../image/rootfs/etc/triggerhappy/triggers.d/reduxos-volume.conf)) to [reduxos-vol.sh](../../image/rootfs/usr/local/sbin/reduxos-vol.sh) (`PCM` ±5%). RetroArch uses ALSA `default`. [D]
- Volume keys while RetroArch runs (source check): the pinned RetroArch v1.22.2 (69a4f0e) never calls `EVIOCGRAB` in its udev input or joypad drivers, so it does not take the key device away from triggerhappy. Its volume-up/down hotkeys are unbound by default, and our `retroarch.cfg` binds none. Only the triggerhappy/`PCM` path acts. [D] [21]
- Device results: card `Codec` and the headphone jack input are present (bench 4 row 6). Speaker L/R passed (B3-7). Stereo headphones passed (bench 4 row 11). Shared dmix as two users passed (L5). A sine played on headphones passed (bench 8 A5). [V] [10][11]
- Not on ReduxOS: HDMI audio, codec suspend handling, CLDO1 switching, and the ramp DAC (RAMPEN). [D] [8]

## Unknowns
| Unknown | Why it matters | Status and next source |
|---|---|---|
| Speaker amplifier chip (part, gain, standby current) | Pop behaviour, the right PA delay, and CLDO1 idle draw | **Open.** Exhausted: stock DT and decomp [1][2], the mainline DT and mailing list (they name only the passive 74HC4052D mux) [6][18], web searches for teardowns, chip IDs and FCC filings, and the iFixit RG35XXSP Motherboard and Speaker guide text and photos [22] (sibling board; markings not legible at web resolution). Next: a high-resolution RG34XX-SP board photo (Anbernic product images, reviewer teardowns). If none exists, it needs a device check, but only once the source avenues above are reported exhausted. |
| Is 100 ms enough without pops on mainline? | Patch 0002 is compile-tested only | **Partly closed.** 700 ms is a 2019 compromise for another board [20]. The stock vendor value is 100 ms [1], and ROCKNIX also uses 100 ms of settle [13]. Mainline never sets RAMPEN or the ramp step, which stock does [3][4]. No source measures pops at 100 ms on mainline. That needs a device check, but only once the source avenues above are reported exhausted. |
| CLDO1 always on vs switched | Idle and sleep current | **Exhausted from sources:** stock switches it [2]. ROCKNIX 0163 switches it for deep sleep [13]. The AXP717 datasheet gives no per-LDO quiescent figure [12] §5. The amp's own standby current depends on the unknown chip. |
| What `tx-hub-en` does | Whether ReduxOS loses anything without it | **Closed [I]:** it sets AC_DAC_DPC bit 0 HUB_EN ("Audio Hub Enable") [3] §8.4.6.1, exposed as `tx hub mode` [17]. That lets the Audio HUB/DAM feed the DAC. ReduxOS mixes in software (dmix), so it needs no HUB. The property-to-bit link is inferred from the name and the stock control, not traced in the decomp. |
| Why ROCKNIX disabled 0203 | Decides whether HDMI audio can be ported | **Exhausted:** the commit that disabled it (1ef561038) states no reason [19]. Batocera still builds it as modules [15]. Next: ask ROCKNIX by letter only if HDMI is ever in scope. |
| Stock ALSA numeric ids | KR [7] maps id1 to `digital volume`, but the muOS `asound.state` lists `tx hub mode` as control 1 | **Open, low priority:** reconcile [7] L945 with [17]. This only matters for stock tools. |

## Sources
1. Stock DT 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts (L2994-3170)
2. KR G5/G6 stock audio RE: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g5-g6-audio-rumble.md ; DT diff table 6: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md
3. H616 User Manual V1.0 (Allwinner, 2019): read at https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (831 pages); canonical https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf (HTTP 521 on 2026-12-13). §8.4 pp. 539-567 (DAC_REG p. 564-565, RAMP_REG p. 566-567), §8.1 p. 463, memory map p. 31
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/sound/soc/sunxi/sun4i-codec.c#L1662 (also L1087, L1597, L1887, L1997)
5. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L806
6. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L186 (also L225, L291, L316)
7. Stock userspace RE: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md
8. [kernel/CREDITS.md](../../kernel/CREDITS.md) (ROCKNIX 0163, 0204 not ported)
9. ReduxOS patches 0001, 0002, 0004 and DT, linked above
10. [docs/status.md](../status.md) (B3-7) and [docs/bench4-readout-2026-12-08.md](../bench4-readout-2026-12-08.md)
11. Bench files (owner's device): `reduxos-bench/bench4-2026-12-08.md` rows 6, 11, 14; `bench8-results.md` Part A A5, Part B row 8
12. AXP717 datasheet V1.2: https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf (§5 electrical characteristics)
13. ROCKNIX 0163: https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/patches/linux/0163-asoc-sun4i-codec-suspend-the-codec-and-switch-the-amplifier-supply.patch (read at 19d2594)
14. ROCKNIX 0204 and 0203: https://github.com/ROCKNIX/distribution/tree/next/projects/ROCKNIX/devices/H700/patches/linux
15. Batocera: https://github.com/batocera-linux/batocera.linux/tree/master/board/batocera/allwinner/h700 (`fsoverlay/etc/init.d/S20-audio-volume`, `linux_patches/`, `linux-sun50i-h700.config` L4863-4879; read at d40424c)
16. Knulli: https://github.com/knulli-cfw/distribution/tree/knulli-main/board/batocera/allwinner/h700/fsoverlay (read at ab3a680)
17. muOS: https://github.com/MustardOS/internal/tree/main/device/rg34xx-sp (`config/audio/*`, `control/asound.state`; read at f2665cd)
18. H616 codec on the mailing list: https://lists.infradead.org/pipermail/linux-arm-kernel/2024-October/972364.html and https://lists.infradead.org/pipermail/linux-arm-kernel/2025-February/1001220.html
19. ROCKNIX history (blobless clone of `next`): fad6d7d27 (2026-03-27), 1ef561038 (2026-03-05, 0203 renamed `.disabled`), fca6ac514 (2026-09-18, 0163 added)
20. Commit 1f2675f6 "ASoC: sun4i-codec: fix first delay on Speaker": https://lkml.indiana.edu/hypermail/linux/kernel/1906.3/03111.html
21. RetroArch v1.22.2 (69a4f0e): https://github.com/libretro/RetroArch/blob/69a4f0ea1e8aaf442ae4858f2e7f2b31a1776576/input/drivers/udev_input.c , `input/drivers_joypad/udev_joypad.c`, `config.def.keybinds.h` L373; ReduxOS pin in `tools/build-retroarch.sh` L24
22. iFixit RG35XXSP guides: https://www.ifixit.com/Guide/Anbernic+RG35XXSP+Motherboard+Replacement/184865 and https://www.ifixit.com/Guide/Anbernic+RG35XXSP+Speaker+Replacement/184448
