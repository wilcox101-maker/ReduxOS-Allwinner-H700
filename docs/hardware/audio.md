# Audio: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.
> "Project note only" marks a claim that rests on a project note or bench summary and was not re-checked here.

## Summary
- The audio output is the H616-family internal codec: a stereo DAC with one LINEOUT (L/R single-ended or P/N differential). Registers at 0x05096000. [D] [1] §8.4
- LINEOUT goes to both the speaker amplifier and the headphone jack. The amp enable is PI5 (active high), headphone detect is PI3 (high = headphones in). No other GPIO touches audio. [D] [2][3]
- Supplies: codec AVCC = AXP717 ALDO4 at 1.8 V (always-on in stock). Speaker amp = CLDO1 at 3.3 V, enabled once at codec probe and never switched in normal use. [D] [2][3]
- Stock keeps the amp on whenever no headphones are in, and hides pops with the codec's ramp DAC (60 µs steps, about 126 ms waits). Mainline toggles the amp per stream, waits after enabling it, and never uses the ramp DAC. [D] [3][4]
- ReduxOS: mainline `sun4i-codec` plus our patch 0002 (100 ms post-enable wait), dmix and a softvol `PCM` control. No codec PM, no HDMI audio. [D] [6][7]
- Top unknown: the speaker amplifier chip (turn-on time, enable-pin input type, standby current). [D]

## Datasheets and primary sources
- H616 User Manual V1.0 (Allwinner, official) [1]: §8.4 Audio Codec pp. 539-567, §8.1 Audio HUB pp. 463-, §9.6 GPIO (PI_CFG0 p. 718).
- AXP717 datasheet V1.2 (X-Powers, official) [5]: REG 91 (LDO on/off), REG 9B (CLDO1 voltage).
- Stock firmware: vendor DT 202505 [2], and the stock boot partition kernel (Linux 4.9.170, built 2025-04-12), disassembled here with `vmlinux-to-elf` and `llvm-objdump` using its kallsyms [3]. Its audio driver is the BSP `sunxi_v2`-style internal codec (`CONFIG_SND_SOC_SUNXI_SUN50IW9_CODEC=y`, built in) [2b].
- Upstream Linux at the ReduxOS pin 97d73c8 [4]: `sun4i-codec.c`, `soc-dapm.c`, `soc-jack.c`, `sun50i-h616.dtsi`, `sun50i-h700-anbernic-rg35xx-2024.dts`.
- No amplifier datasheet: the part is not named in any source.

## Wiring and pins
| Signal | SoC pin / rail | Stock (DT + kernel) | Mainline / ReduxOS | Evidence |
|---|---|---|---|---|
| Codec | 0x05096000, 4 KB window | `codec@0x05096000`, reg size 0x31C | `codec@5096000`, size 0x31C, DMA ch 6 TX | [D] [1] p.31, [2] L2994, [4a] L806 |
| Output | LINEOUTL/R | routes LINEOUT and SPK from LINEOUTL/R | `"Speaker","LINEOUT","Headphone","LINEOUT"` | [D] [2], [4b] L186 |
| Amp enable | PI5 out, high = on | `pa-pin-0` PI5, level 1, `pa-pin-msleep-0 = 100` | `allwinner,pa-gpios` PI5 high | [D] [2] L3009-3011, [4b] L190 |
| Headphone detect | PI3 (PI_EINT3) | `hp-det-gpio` PI3, IRQ both edges, 200 ms | `hp-det-gpios` PI3 high, 150 ms | [D] [1] p.718, [3], [4] L1597 |
| Codec AVCC | ALDO4 1.8 V | `avcc-supply` = aldo4 (always-on, boot-on), 1.8 V | `reg_aldo4` "avcc"; held as `vcc-pg-supply` | [D] [2] L2658-2666, L3002, [4b] L225, L291 |
| Amp supply | CLDO1 3.3 V | `allen_amp_power = "axp2202-cldo1"`, set 3.3 V and enabled at probe | `reg_cldo1` "vcc-spkr-amp", always-on | [D] [2] L2702, L3000, [3], [4b] L316 |
| Speaker/jack mux | none in software | no mux GPIO in DT or driver | upstream DT comment names a 74HC4052D | [D] [2][3]; [4b] L187 (comment only) |
| HDMI audio | AHUB 0x05097000, I2S1 TXDIF = HDMI | `ahub1_mach` card `ahubhdmi`, `hdmi_codec` | no AHUB driver, no H616 HDMI node at the pin | [D] [1] p.31, §8.1.7; [2] L3047-3170; [4a] |

Before any driver runs, PI5 is "IO Disable" with no pull (PI_CFG0 reset 0x7777_7777, PI_PULL0 reset 0). So the amp enable floats from power-on until a driver claims it. [D] [1] §9.6.5.26, §9.6.5.32

## Codec registers used (H616 manual §8.4.6) [D] [1]
| Register | Field | Meaning |
|---|---|---|
| 0x000 AC_DAC_DPC | bit 31 EN_DA; bits 17:12 DVOL; bit 0 HUB_EN | DAC digital enable; attenuation DVOL × 1.16 dB (0 = 0 dB); Audio HUB enable |
| 0x0F0 AC_DAC_DAP_CTRL | all | DAP/DRC control |
| 0x310 DAC_REG (reset 0x0015_0000) | 15/14 DACL/R EN; 13/11 LINEOUTL/R EN; 12/10 LMUTE/RMUTE (1 = not muted); 9 RSWITCH (0 = ramp DAC output, 1 = VRA1); 8 RAMPEN; 4:0 LINEOUT vol (0x1F = 0 dB, -1.5 dB/step to 0x02 = -43.5 dB; 0, 1 = mute) | p. 564-565 |
| 0x314 MIXER_REG | 21/20, 17/16 DAC to mixer; 11/10 LMIXEN/RMIXEN | p. 566 |
| 0x31C RAMP_REG | 6:4 RS step 3/6/12/24/48/60/96/120 µs; 3/2/1 manual ramp bits; 0 RDEN | p. 566-567 |
If AVCC power-cycles, AVCC_POR resets the codec's analog part. [D] [1] §8.4.3.3.2

## How the stock firmware drives it (disassembly [3])
- **Probe:** gets AVCC (`avcc`, 1.8 V) and enables it; reads `allen_amp_power`, sets it to 3,300,000 µV and enables it. Reads `lineout-vol`, `ramp-en`, `ramp-time-up/down` (clamped to 7), `tx-hub-en`. `tx-hub-en` only adds a `tx hub mode` mixer control; probe does not set HUB_EN.
- **Init (probe and resume):** 0x0F0 = 0; DVOL = 0 (0 dB); LINEOUT vol = `lineout-vol` (31 = 0 dB); LMUTE = RMUTE = 1 (mixer to LINEOUT not muted).
- **DAPM widgets:** DACL/DACR (0x310 bits 15/14) with a playback event: EN_DA set after power-up, cleared after power-down once both DACs are off. Mixers on 0x314 bits 11/10. A `LINEOUT` line widget with an event, and an `SPK` widget whose event does nothing.
- **LINEOUT power-up (POST_PMU), with `ramp-en`:** RSWITCH = 0, RAMPEN = 1; RS = 5 (60 µs); RDEN = 1; sleep 126 ms (PLL 49.152 MHz) or 138 ms (45.1584 MHz); then LINEOUTL/R EN = 1. **Power-down (PRE_PMD):** RS = 5, RDEN = 0, same sleep, then LINEOUT EN = 0. Without `ramp-en` it sets RSWITCH = 1, RAMPEN = 0. Full sleep table: 8, 15, 28, 56, 110, 138, 218, 273 ms (44.1 kHz family) and 8, 14, 26, 51, 101, 126, 202, 252 ms (48 kHz family) for RS 0-7.
- **Amp (PI5):** driven only by `allen_spk_ctrl`, called only from the jack work. Enable = sleep 100 ms, then drive PI5 high. Disable = drive low at once. Probe drives it low first.
- **Jack (PI3):** IRQ on both edges queues work that sleeps a fixed 200 ms, reads PI3, stores the state, then amp off if PI3 is high (headphones), on if low. A scan also runs at probe and after resume. The DT polarity cell is 0, so there is no inversion.
- **Suspend:** save registers, amp off, `regulator_disable(avcc)` (no effect, since ALDO4 is always-on), gate codec clocks. CLDO1 is not touched. Jack IRQ is disabled. **Resume:** clocks on, AVCC enable, init, restore registers, jack IRQ on and a rescan.
- **Stock userspace** (volume curve, `digital volume` 63 lock, HDMI `AUDIODEV`): project note only [8]. The stock rootfs binaries are not on disk here.

## How other projects handle it
| Project | What it does | Evidence |
|---|---|---|
| Mainline (pin) | `Speaker` widget event: PI5 high, then `msleep(700)`; PI5 low on PRE_PMD. DAPM order puts out_drv before spk on power-up and spk before out_drv on power-down. `Line Out Ramp Controller` toggles RDEN only. LINEOUT EN is the user switch `Line Out Playback Switch`. Jack pins: `Headphone` only, 150 ms. `REGCACHE_NONE`, no `.pm` on the platform driver. | [D] [4] L1590-1680, L1887-1960, L2125-2131, L2417; [4c] L77-157 |
| ROCKNIX `next` | Patch 0163 adds codec PM and makes CLDO1 the codec's `allwinner,pa-supply`, switched with the speaker path with 100 ms settle; the 700 ms wait stays. HDMI audio driver 0203 shipped `.disabled`. | [D] [9] |
| Batocera / Knulli / muOS | Batocera builds the vendor AHUB port as modules. Knulli and muOS run the stock BSP kernel. | project note only [8] |

## ReduxOS today
- Kernel: `CONFIG_SND_SUN4I_CODEC=m` ([rg34xxsp.config](../../kernel/config/rg34xxsp.config)). [D]
- [Patch 0002](../../kernel/patches/0002-ASoC-sun4i-codec-make-the-speaker-amplifier-delay-co.patch) makes the post-enable wait a DT value; [our DT](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts) L161-162 sets 100 ms. The wait still comes after PI5 goes high. [D]
- [asound.conf](../../image/rootfs/etc/asound.conf): plug, softvol `PCM` (-51..0 dB), dmix `hw:Codec,0` 48 kHz. [reduxos-audio-init.sh](../../image/rootfs/usr/local/sbin/reduxos-audio-init.sh) sets `Line Out` 80% (raw 25 = -9.0 dB) and `DAC` 80% (raw 50 = -15.1 dB), so the hardware sits about 24 dB below stock's 0 dB/0 dB. Volume keys step `PCM` by 5% ([reduxos-vol.sh](../../image/rootfs/usr/local/sbin/reduxos-vol.sh)). [D] [4] L1083-1090, [1] p. 548, 565
- Device logs show `sun4i_codec` loaded on ReduxOS (bench 6 serial log, bench 9 C2 diag). [V] [10]. Speaker and headphone listening passes are project note only ([status.md](../status.md) B3-7).

## Solutions (designs only, our own mainline code; nothing changed)
**S1. Amp timing and pops.** Problem: mainline raises PI5 before any settle and never ramps the output reference. RSWITCH = 0 with RAMPEN = 0 (the reset state) is a mode stock never uses, and the manual does not describe it. [D] [1][3][4]
1. At H616 codec init, write DAC_REG RSWITCH = 0, RAMPEN = 1, and RAMP_REG RS = 5 (60 µs). Make RS a DT value with default 5. Source: [3] ramp event, [2] `ramp-time-*`, [1] p. 565-567.
2. Replace the static LINEOUT EN user switch with a DAPM event on the line-out widget. POST_PMU: RDEN = 1, wait, then LINEOUTL/R EN = 1. PRE_PMD: RDEN = 0, wait, then LINEOUT EN = 0. Keep a user mute on LMUTE/RMUTE (bits 12/10). Source: [3] lineout event.
3. Waits: use stock's table (126 ms in the 48 kHz family, 138 ms in the 44.1 kHz family, for RS = 5). Source: [3] table.
4. Keep PI5 in the `Speaker` event. DAPM order then raises PI5 only after the ramp finishes and drops it before the ramp-down ([4c] L77-157). Drop the post-enable sleep to 0, because stock never waits after PI5 high ([3]).
5. Put PI5 into a pinctrl default state (output low, or pull-down) so it does not float from reset until probe. Source: [1] PI_CFG0/PI_PULL0 reset values.
- Verify: register dump of 0x310/0x31C after open/close (devmem, read only), then a listening test of first-sound clipping and pops.
- Not determined: the amp's turn-on time after EN rises; which clock times the ramp (stock keys the wait on a 49.152/45.1584 MHz PLL rate, mainline runs the codec module clock at 24.576/22.5792 MHz [4] L507-517). Needs the amp datasheet, else a device check (only after the source avenues above are reported exhausted).

**S2. CLDO1.** Stock enables CLDO1 at probe and never switches it, even in suspend; it only drives PI5 low ([3]). Mainline `regulator-always-on` gives the same runtime behaviour, so no change is needed for parity. If sleep current is ever a goal: give the codec a CLDO1 supply and switch it only in system suspend. Order: PI5 low, then CLDO1 off (AXP717 REG 91 bit 0). On resume: CLDO1 on at REG 9B = 0x1C (3.3 V), wait the 1 ms enable ramp ([2] L2706), then set PI5 from the jack state. Source: [5] REG 91, REG 9B. Not determined: amp standby current and whether its EN pin tolerates high while unpowered (amp datasheet).

**S3. Headphone detect and the speaker/jack mux.** Stock turns the amp off while headphones are in; mainline leaves `Speaker` powered, so PI5 stays high during headphone playback ([3], [4] L1590). Design: add a second jack pin `{ .pin = "Speaker", .mask = SND_JACK_HEADPHONE, .invert = 1 }` (supported by `soc-jack.c` [4d] L55), selected by a DT flag for this board. Debounce 200 ms to match stock. Jack rescan after resume is already done by the core's PM notifier ([4d] L257-264). The mux has no software control in stock or mainline; it is switched in hardware [I] from the absence of any mux GPIO in [2][3]. Verify: PI5 level read from `/sys/kernel/debug/gpio` with and without a plug.

**S4. Volume path.** Stock fixes DVOL at 0 dB and LINEOUT at 0 dB in the kernel ([3]). Design: keep DVOL at 0 dB (both DVOL and softvol are digital, so DVOL cuts only add a second digital loss). Use softvol `PCM` for user steps, and set `Line Out` as a fixed analog ceiling. Not determined: the ceiling value. It depends on the amp gain, which no source gives.

**S5. Codec suspend.** Mainline has no `.pm` on the codec, so `snd_soc_suspend` never runs and clocks stay on ([4] L2417). Design: add `.pm` that calls `snd_soc_suspend`/`snd_soc_resume` (DAPM powers down: PI5 low, ramp down), then saves 0x000, 0x010, 0x310, 0x314, 0x31C (or a register cache with FIFO/status registers volatile), gates `codec` and `apb` clocks and asserts reset. Resume reverses it. Keep ALDO4 on: an AVCC cycle resets the analog part ([1] §8.4.3.3.2). Source: [3] suspend/resume. Verify: register dump before and after s2idle. **Built (desk):** `kernel/patches/0018`, ROCKNIX 0163's suspend half [9]: `.pm` with `snd_soc_suspend`/`resume`, saves DAC_DPC, DAC_FIFOC (without flush/DRQ bits), DAC_DG, 0x310, 0x314, 0x31C, gates the module clock per open stream and the APB clock. It does not assert reset (0163 doesn't, and its measured RG34XX-SP sleep state is clocks off with registers kept). 0163's switched CLDO1 supply is not taken: stock never switches CLDO1 (Assumptions removed, below). W=1 and checkpatch clean; not run on a device.

**S6. HDMI audio.** Blocked before audio: the pinned mainline has no H616 HDMI node and no AHUB driver ([4a]). After HDMI video exists, the design is a new mainline AHUB driver: PLL_AUDIO at 24.576/22.5792 MHz, AHUB clock and bus gates, APBIF TX DMA, I2S1 TXDIF to HDMI, following [1] §8.1.4 steps 1-5. Not determined: the HDMI controller's audio input side, which is outside this page.

## Assumptions removed
- "Stock switches CLDO1 with the jack/speaker path." False: only probe enables it; nothing disables it except driver remove. [3]
- "Stock and mainline use the same 100 ms amp delay." False: stock waits before PI5 goes high, mainline/ReduxOS wait after. [3][4]
- "`tx-hub-en` sets HUB_EN." False: it only adds a mixer control; HUB_EN is set when userspace writes it. [3]
- "Stock `ramp-time` 5 means a 5-unit ramp." Corrected: RS = 5 is 60 µs per step plus a 126/138 ms wait. [1][3]
- "Speaker and stereo headphones pass on the device", stock userspace volume details, other distros' settings: now project note only.

## Unknowns
| Unknown | Why it matters | Source avenues |
|---|---|---|
| Amplifier part, turn-on time, EN input, standby current | S1 step 4, S2, S4 | Exhausted (round 4, 2026-12-13): stock DT and kernel disassembly, mainline DTs for all H700 siblings (no part named), and the FCC internal photos 2AJU8-RG34XXSP exhibit 9400823 (whole-board shots only, no legible marking). Schematic and parts list are confidential at the FCC. Left: a look at the board near the speaker connector (owner, non-destructive) |
| What RDEN does with RAMPEN = 0, RSWITCH = 0 | Whether mainline today ramps at all | Exhausted: manual §8.4.6.54/56 gives names only [1]; stock never uses that mode [3]. Next: Allwinner BSP `sun50iw9` codec source on GitHub. |
| Ramp clock source | S1 step 3 wait length | Manual Fig. 8-20 [1] and stock [3] read. Next: BSP CCU source for the stock codec clock id. |
| Mux select wiring | S3 completeness | Exhausted: [2][3][4]. Next: board photo or schematic. |

## Sources
1. H616 User Manual V1.0 (Allwinner): https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (canonical https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf).
2. Stock DT 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts ; 2b: `kernel.config` in the same folder.
3. Stock kernel, `boot-2025-p4.img` (local copy, not in any repo): `snd_sunxi_pa_pin_enable/disable`, `sunxi_ramp_event`, `sunxi_lineout_event`, `sunxi_codec_playback_event`, `sunxi_internal_codec_init/dev_probe/suspend/resume`, `sunxi_set_tx_hub_mode`, `allen_spk_ctrl`, `sunxi_jack_det_work/irq_work`, `snd_sunxi_jack_gpio_init`, widget table at 0xffffff8008a73bf8.
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/sound/soc/sunxi/sun4i-codec.c ; 4a: `arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi`; 4b: `arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts`; 4c: `sound/soc/soc-dapm.c`; 4d: `sound/soc/soc-jack.c` (same commit).
5. AXP717 datasheet V1.2: https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf §6.15.2.75, §6.15.2.84 (p. 62-64).
6. ReduxOS kernel patches and DT, linked above; [kernel/CREDITS.md](../../kernel/CREDITS.md).
7. ReduxOS rootfs audio files, linked above.
8. Project notes (leads only): https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-g5-g6-audio-rumble.md , https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md
9. ROCKNIX 0163: https://github.com/ROCKNIX/distribution/blob/next/projects/ROCKNIX/devices/H700/patches/linux/0163-asoc-sun4i-codec-suspend-the-codec-and-switch-the-amplifier-supply.patch (read 2026-12-13).
10. Raw bench logs (owner's device): `reduxos-bench6-serial.log` L44, `bench9-C2-cold2-diag.txt` L20.
