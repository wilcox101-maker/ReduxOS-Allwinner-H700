# Audio: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- The H700's internal H616-family audio codec plays audio only (no capture), through its LINEOUT pins. The register block is at 0x05096000, size 0x31C. [D] [1][5]
- LINEOUT feeds both the speaker and the headphone jack through an analog mux. The speaker amp is enabled on PI5, and headphones are detected on PI3. [D] [1][5][6]
- Supplies: the codec's analog supply (avcc) is PMIC ALDO4 at 1.8 V. The speaker amp runs from CLDO1 at 3.3 V. The stock driver switches CLDO1; mainline keeps it always on. [D] [1][2][6]
- ReduxOS uses mainline `sun4i-codec` (card id `Codec`) with our patches 0001/0002, so the amp delay is 100 ms. On top of that it uses dmix and a softvol `PCM` control for the volume keys. Speaker and stereo headphones pass on the device. [V] [10][11]
- ReduxOS has no HDMI audio and no codec suspend handling. ROCKNIX carries both (0204, 0163). [D] [13][14]
- Top unknown: no source we have names the speaker amplifier chip. [D]

## Datasheets and primary sources
- H616 User Manual V1.0, Audio Codec chapter (official Allwinner, "cleaned" copy on linux-sunxi) [3]. **Not read for this entry.** linux-sunxi.org returned HTTP 521 on 2026-12-13, and the Wayback Machine copies (snapshot 20260121234013, and 2023) returned the same error page. Register facts below therefore come from the mainline driver and the stock decomp, not from the manual.
- Mainline driver `sound/soc/sunxi/sun4i-codec.c` and `sun50i-h616.dtsi` at the ReduxOS kernel pin [4][5] (upstream, GPL).
- Stock vendor DT, firmware 202505 [1] (vendor, decompiled), plus the KR desk RE of the stock 4.9.170 kernel [2] and stock userspace [7] (third-party analysis).
- AXP717 datasheet V1.2 [12] for ALDO4/CLDO1 (official X-Powers). Rail details are in the PMIC entry, not repeated here.
- No speaker-amplifier datasheet: the chip is not identified (see Unknowns).

## Wiring and pins
| Signal | SoC pin / rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| Codec block | 0x05096000, 0x31C bytes | `codec@0x05096000`, `allwinner,sunxi-snd-codec` | `codec@5096000`, `allwinner,sun50i-h616-codec`, DMA ch 6 TX only | [D] [1] L2994, [5] L806 |
| Output | LINEOUT L/R | routing LINEOUT and SPK both from LINEOUTL/R_PIN | `"Speaker","LINEOUT","Headphone","LINEOUT"`; comment: 74HC4052D analog mux | [D] [1], [6] L186 |
| Amp enable (PA) | PI5, active high | `pa-pin-0` PI5, level 1, `pa-pin-msleep-0 = 100` | `allwinner,pa-gpios` PI5; ReduxOS `allwinner,pa-delay-ms = <100>` | [D] [1] L3009-3011, [6], [9] |
| Headphone detect | PI3 | `hp-det-gpio` PI3, both edges, 200 ms debounce | `hp-det-gpios` PI3 active high, 150 ms debounce | [D] [1] L3012, [2], [4] L1597 |
| Codec analog supply | ALDO4, 1.8 V | `avcc-external`, `avcc-supply` = aldo4, `avcc-vol = 1800000` | `reg_aldo4` "avcc" 1.8 V. The H616 codec driver takes no supply; ALDO4 stays up as `vcc-pg-supply` of the pin controller | [D] [1], [6] L225, L291; [I] from no `regulator` call in [4] |
| Speaker amp supply | CLDO1, 3.3 V | `allen_amp_power = "axp2202-cldo1"`, set to 3.3 V and enabled at codec probe | `reg_cldo1` "vcc-spkr-amp", `regulator-always-on` | [D] [1] L3000, [2], [6] L316 |
| HDMI audio | audio hub (AHUB) at 0x05097000 + HDMI | `ahub_dam_plat@0x05097000`, `hdmi_codec`, card `ahubhdmi` okay | none in the pinned mainline H616 DT | [D] [1] L3047-3170, [5] |

## How the stock firmware drives it
**Kernel (4.9.170 BSP, KR Ghidra) [2]**
- Card `audiocodec`, playback only, with pin switches `LINEOUT` and `SPK`. [D] [1]
- Mixer: `digital volume` 0-63 (reg 0x000 bit 12, inverted, -1.16 dB/step); `lineout volume` 0-31 (reg 0x310; 0 = mute, 31 = +1.5 dB, DT default 31); DAC-to-output mixer switches at reg 0x314. [D] [2] table 3
- Amp enable: wait 100 ms, then drive PI5 high. Disable drives it low at once. The `SPK` DAPM event does nothing. The amp is driven by the jack logic instead. [D] [2]
- Jack: an IRQ on PI3 runs work that sleeps 200 ms and re-reads the pin, then calls `allen_spk_ctrl`. That turns the amp off while headphones are in. PI3 high means headphones in. State is in `axp2202-battery/spk_state` (read-only). [D] [2] follow-up
- Ramp: `ramp-en`, up/down time 5; `tx-hub-en` routes the DAC through the audio hub. [D] [1]
- PM: `sunxi_internal_codec_suspend`/`resume` and jack suspend/resume exist. [D] [2] table 8

**Userspace [7]**
- `/etc/asound.conf`: default PCM is a `hooks` PCM on `hw:audiocodec`. It locks (`preserve`, `lock`) `LINEOUT Switch`=1, `SPK Switch`=1, `OutputL Mixer DACL Switch`=1, `OutputR Mixer DACR Switch`=1, `digital volume`=63. `playback_hdmi` goes to card `ahubhdmi`. [D] [7] L617, L872
- The launcher (dmenu) embeds tinyalsa (`tinymixer_{get,set}_value`). `tinymixer`/`tinyplay` ship in appfs/bin. Controls are addressed by numeric id: id1 `digital volume`, id2 `lineout volume`, id4 `SPK Switch`. [D] [7] L646, L945, L959
- Volume keys: VOL+/VOL- step a level 0-10. In the launcher this only scales dmenu's own PCM by a software gain table (Q14). In games, `portsCtrl.dge`/`ndsCtrl.dge` write ctl #2 (`lineout volume`) = `0,5,10,16,19,21,23,25,27,29,31`. Some emulators use a tinyalsa soft volume instead. The level persists in `axp2202-battery/openbor_volume`. MENU+VOL changes brightness. [D] [7] L243, L311, L323, L1026
- Speaker vs headphone: dmenu reads `/sys/module/snd_soc_sunxi_component_jack/parameters/jack_state` and sets ctl #4 to 0 when headphones or HDMI are active. With HDMI active, launches prepend `AUDIODEV=hw:2,0` (HDMI card). [D] [7] L403-404, L518

## How other projects handle it
| Project | Audio on H700 | Evidence |
|---|---|---|
| Mainline (pin 97d73c8) | `sun4i-codec` H616 variant. Controls: `DAC Playback Volume` (0-63), `Line Out Playback Volume` (0-31), `Line Out Playback Switch`, mixer switches, `Line Out Source Playback Route` (Stereo/Mono Differential), and a `Speaker` pin switch. The card is named "H616 Audio Codec". The spk event drives PA and then sleeps a fixed 700 ms. There are no PM ops. CLDO1 is always on. | [D] [4] L1662, L1887, L1997; [6] |
| ROCKNIX (next, 19d2594, 2026-12-11) | 0163 (Kailash) adds codec suspend/resume: it saves config registers and drops the module/APB clocks and PLL_AUDIO0. It also makes CLDO1 the codec's `allwinner,pa-supply`, switched with the speaker path with 100 ms settle on both edges. The 700 ms wait is kept. 0204 (tiopex) adds AHUB DAM/AHUB1 and an `HDMI` card DT. The driver patch 0203 (sunxi_v2 AHUB port) is shipped `.disabled`. Config has `SND_SUN4I_CODEC=y`. On the owner's unit ROCKNIX 20261202 passed speaker, headphones and volume keys. | [D] [13][14]; [V] [11] bench8 Part B row 8 |
| Batocera (master, d40424c, 2026-12-11) | Same ROCKNIX patches 0163, 0204, and 0203 **enabled**. `S20-audio-volume` sets `amixer -c 0 set 'DAC' 63` at boot. | [D] [15] |
| Knulli (knulli-main, ab3a680, 2026-06-16) | Runs the stock 4.9.170 BSP kernel (modules in fsoverlay). Uses PipeWire (`S06audio`) and a `volume-button` script that calls `batocera-audio setSystemVolume ±5`. `hdmi_audio_switch.sh` picks the `ahub1_mach` card2 sink when HDMI is in and the `codec_mach` card0 sink otherwise. | [D] [16] |
| muOS (internal, f2665cd, 2026-12-13) | Runs the stock BSP. `device/rg34xx-sp/config/audio/control` = `digital volume`, outputs `LINEOUT SPK`. Internal sink `codec_mach` card0, external `ahub1_mach` card2. `asound.state` stores `lineout volume` 31, `digital volume` 24, and the LINEOUT/SPK switches on. Uses WirePlumber. | [D] [17] |

## ReduxOS today
- Kernel: `CONFIG_SND_SUN4I_CODEC=m` ([kernel/config/rg34xxsp.config](../../kernel/config/rg34xxsp.config)). [D]
- Patches: [0001](../../kernel/patches/0001-ASoC-dt-bindings-allwinner-sun4i-a10-codec-add-allwi.patch) documents `allwinner,pa-delay-ms` (default 700, max 2000). [0002](../../kernel/patches/0002-ASoC-sun4i-codec-make-the-speaker-amplifier-delay-co.patch) reads it in the spk event (compile-tested only per its message). [D] [9]
- DT: [sun50i-h700-anbernic-rg34xx-sp-redux.dts](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts) `&codec { allwinner,pa-delay-ms = <100>; }`. The same override is in patch 0004's upstream-style board file. Everything else is inherited from `rg35xx-2024.dts` (PI5, PI3, LINEOUT routing, CLDO1 always on). [D]
- Rootfs: [asound.conf](../../image/rootfs/etc/asound.conf) default = plug -> softvol `PCM` (-51..0 dB) -> dmix on `hw:Codec,0`, 48 kHz, group `audio`. [reduxos-audio-init.sh](../../image/rootfs/usr/local/sbin/reduxos-audio-init.sh) sets a one-time baseline: `Line Out` 80% unmute, `DAC` 80%, `Speaker` unmute, `Line Out Source` Stereo, `PCM` 100%. The levels are desk values, not tuned. Volume keys go through triggerhappy ([reduxos-volume.conf](../../image/rootfs/etc/triggerhappy/triggers.d/reduxos-volume.conf)) to [reduxos-vol.sh](../../image/rootfs/usr/local/sbin/reduxos-vol.sh) (`PCM` ±5%). RetroArch uses ALSA `default`. No PipeWire or WirePlumber. [D]
- Device results: card `Codec` present, and the headphone jack input exists (bench 4 row 6). Speaker L/R passed (B3-7). Stereo headphones passed (bench 4 row 11). Shared dmix as two users passed (L5). Sine on headphones passed (bench 8 A5). [V] [10][11]
- Not on ReduxOS: HDMI audio (no AHUB/HDMI nodes or driver), codec suspend handling, and the CLDO1 switching. The volume keys on ReduxOS have no bench result in the files read. [D] [8]

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Speaker amplifier chip (part, gain, mono or stereo) | Sets pop behaviour, the right PA delay, and whether CLDO1 switching is safe | Stock DT and decomp name no part [1][2]. The mainline comment names only the 74HC4052D mux [6]. A web search (iFixit RG35XX/RG35XXSP speaker guides) gave no chip ID. Still open: board photos in iFixit or teardown posts for the RG34XX-SP, and Anbernic schematics if ever published. If none, needs a device check (only after the source avenues above are reported exhausted) |
| H616 manual Audio Codec chapter (section numbers, register reset values, ramp timing) | Required citation for registers. It would also confirm the 0x31C block size and the RAMP register | Manual unreachable (linux-sunxi 521, Wayback also 521) [3]. Retry linux-sunxi, or use the H616 datasheet audio section, or the BSP `sunxi-codec` register header in an Allwinner H616 SDK mirror |
| Whether 100 ms is enough without pops on mainline, which has no ramp-en/ramp-time handling like stock | Patch 0002 is compile-tested only | Compare stock ramp handling [2] with mainline's `Line Out Ramp Controller` (RDEN, reg 0x31C) [4]. ROCKNIX 0163 keeps 700 ms plus 100 ms settle [13], so read its commit history for why |
| CLDO1 always on vs switched | Idle and sleep current; stock switches it; ROCKNIX 0163 switches it with the speaker path | Read the full 0163 and Kailash's `H700_rocknix_enhancement` c2dcab6bb notes [13]. AXP717 datasheet CLDO1 quiescent current [12] |
| What the stock `ahub`/`tx-hub-en` path adds for the internal codec | Explains why stock routes the DAC through the hub | Decomp of `snd_sunxi_ahub`/`tx-hub-en` users in [2] (not traced yet) |
| HDMI audio on mainline (ROCKNIX 0203 disabled, Batocera enabled) | Needed if ReduxOS ever drives HDMI | Read ROCKNIX's git log for why 0203 was disabled. Check Batocera's H700 kernel config and its HDMI sink use [15] |
| Volume keys on ReduxOS while RetroArch has focus | Two volume paths (triggerhappy `PCM` vs RetroArch's own) may conflict | Read RetroArch's evdev grab behaviour and the frontend doc. No ReduxOS bench result in [10][11] |

## Sources
1. Stock DT 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts (L2994-3170)
2. KR G5/G6 stock audio RE: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g5-g6-audio-rumble.md ; DT diff table 6: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md
3. H616 User Manual V1.0: https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf (unreachable 2026-12-13)
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/sound/soc/sunxi/sun4i-codec.c#L1662 (also L1597, L1887, L1997)
5. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L806
6. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L186 (also L225, L291, L316)
7. Stock userspace RE: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md
8. [kernel/CREDITS.md](../../kernel/CREDITS.md) (ROCKNIX 0163, 0204 not ported)
9. ReduxOS patches 0001, 0002, 0004 and DT, linked above
10. [docs/status.md](../status.md) (B3-7) and [docs/bench4-readout-2026-12-08.md](../bench4-readout-2026-12-08.md)
11. Bench files (owner's device): `reduxos-bench/bench4-2026-12-08.md` rows 6, 11, 14; `bench8-results.md` Part A A5, Part B row 8
12. AXP717 datasheet V1.2: https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf
13. ROCKNIX 0163: https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/patches/linux/0163-asoc-sun4i-codec-suspend-the-codec-and-switch-the-amplifier-supply.patch (read at 19d2594)
14. ROCKNIX 0204: https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/patches/linux/0204-dts-Enable-hdmi-sound.patch ; 0203 `.disabled` in the same folder
15. Batocera: https://github.com/batocera-linux/batocera.linux/tree/master/board/batocera/allwinner/h700 (`fsoverlay/etc/init.d/S20-audio-volume`, `linux_patches/`; read at d40424c)
16. Knulli: https://github.com/knulli-cfw/distribution/tree/knulli-main/board/batocera/allwinner/h700/fsoverlay (`etc/init.d/S06audio`, `usr/bin/volume-button`, `usr/bin/hdmi_audio_switch.sh`; read at ab3a680)
17. muOS: https://github.com/MustardOS/internal/tree/main/device/rg34xx-sp (`config/audio/*`, `control/asound.state`, `control/wireplumber.conf`; read at f2665cd)
