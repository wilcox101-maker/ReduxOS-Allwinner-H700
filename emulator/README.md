# The virtual RG34XX-SP (`emulator/`)

A QEMU machine, `-M rg34xxsp`, that models the Anbernic RG34XX-SP's Allwinner H700 hardware closely enough
that a ReduxOS **device** image boots on it unchanged: its own kernel, its own device tree and the real
Allwinner drivers, which probe models of the real register blocks. It exists so that an image can be checked
at a desk and in CI before it goes near a card.

> **Desk only.** The model was written from the open Linux drivers, the board device tree and public
> datasheets. Nothing in it was measured on the device. A pass here shows that the image and the model agree;
> it is not a bench pass, and it never replaces one. No stock firmware, vendor code or panel table is used.

The older QEMU checks ([`image/qemu/`](../image/qemu/)) boot a CI image with Ubuntu's generic kernel on QEMU's
`virt` board; they cover user space only. This machine covers what they cannot: the H700 kernel, the board
device tree and the drivers under it.

## Use

```sh
emulator/build-qemu.sh                      # QEMU v11.1.4 (pinned) + emulator/qemu -> emulator/out/
python3 emulator/h700ctl.py selftest emulator/out/qemu-system-aarch64     # no image needed
emulator/h700-test.sh out/<device image>.img[.zst]                        # boot the image and check it
emulator/h700-test.sh --card-boot out/<device image>.img[.zst]            # boot it through its own SPL, TF-A, u-boot
emulator/h700-test.sh --gpu out/<device image>.img[.zst]                  # boot it with the GPU model on (gpu=on)
```

Host packages (Ubuntu 24.04): `git build-essential ninja-build python3-venv pkg-config libglib2.0-dev
libpixman-1-dev libslirp-dev flex bison` to build; `mtools e2fsprogs fdisk zstd python3 ffmpeg` to test.
`ffmpeg` makes the video engine's test streams (one MPEG-2, seven H.264 and one MBAFF stream) and their
reference decodes on the host at each run (no binary is kept in the repository); the H.264 streams need its
`libx264` encoder, which Ubuntu's package has. Without `ffmpeg` the MPEG-2 decode rows become one `info` row
and the H.264 rows another (the H.264 rows also without `libx264`); everything else still runs. The build
takes about 8 CPU-minutes (3 minutes on 4 fast cores); the test 7 to 10 minutes, the card-boot run about 2,
the GPU run about 5. No root is needed and nothing is written to a card or to the
image: the test works on a copy.

In CI, `ci.yml` builds the emulator (cached per source state) and runs the self-test on every pull request, and
boots main's newest device image on it when anything under `emulator/` changed; `device-image.yml` boots every
image it builds and keeps the report, console log and screenshots as the `virtual-device-<run>` artifact. Both
run the normal test first, the card-boot run after it and the GPU run last.

`h700-test.sh` writes, next to the image, `<image>.h700.txt` (the report, one row per check),
`<image>.h700.log` (the console), `<image>.h700.host.txt` (what the host side did),
`<image>.h700.screen-*.png` (panel pictures) and `<image>.h700.unimp.txt` (registers of blocks that are not
modelled which the image touched, most frequent first). `--card-boot` and `--gpu` write the same set as
`<image>.h700-card.*` and `<image>.h700-gpu.*`. Each check names its source basis in the script's header.

### What the test checks

The normal run starts the image's kernel directly (`-kernel`) and makes 64 checks. `h700-guest-check`, put
into the copy, reports what the kernel and drivers see; `h700ctl.py watch` does the outside events it asks for
through QMP, and holds or repeats each one until the guest reports it, so a slow host does not change a result.

- The first 21: boot to multi-user, drivers bound, panel picture, all controls, battery and charger,
  temperature, clock, sound, kernel health, power-off by the power key.
- USB: PHY, gadget controller and both host controllers bound; when the host plugs USB power, a gadget the
  test sets up is enumerated by the model's host; when it unplugs, the gadget sees the bus go idle.
- Bluetooth: `hci0` up after the image's own firmware load; an inquiry ends and finds nobody (no radio).
- Wi-Fi: SDIO card found, firmware sent, `wlan0` up, an active scan lists the model's made-up access point.
  Nothing associates.
- Crypto engine: driver bound and algorithms registered. The image never uses the engine, and the report says so.
- TF2: the host puts a 64 MiB FAT card that the test made into the slot and takes it out again.
- LEDs, vibration motor, headphone jack: each read back from the model or the guest while the host holds it.
- Regulators: the PMIC model's read-out against the kernel's; the model's undervolt alarm must stay at zero
  over the whole run (the test steps through every CPU frequency for that).
- Suspend to idle, woken by the power key.
- Video engine: `cedrus` bound, its module loaded by the image itself, the H616 formats; all 7 pictures of a
  small MPEG-2 stream decode through the driver and the model and are compared in the guest with ffmpeg's
  decode of the same stream (I pictures within 1, P and B pictures within 1 + the depth of the prediction
  chain, here 3: two conforming IDCTs may differ by 1 per IEEE 1180, and prediction adds one IDCT per step);
  the 32x32 tiled output equals the untiled one; a damaged and a shortened picture, and dummy HEVC, VP8 and
  empty H.264 jobs, come back with the error flag and no driver watchdog; no IOMMU fault; the model's counters.
  The stream (176x144, coding order I P B B I B B) and the reference are made by the host's ffmpeg per run.
- Video engine, H.264: seven streams (138 pictures) decode through `cedrus` and the model, and **every picture
  must equal ffmpeg's decode byte for byte**. H.264 specifies its inverse transforms as integer operations
  (ITU-T H.264 8.5.12, 8.5.13) and requires a conforming decoder to output exactly the specified samples
  (C.4), so unlike MPEG-2 there is no tolerance. The subset covers CAVLC and CABAC; I, P and B pictures;
  intra 4x4, 8x8 and 16x16; the 8x8 transform; sub-8x8 partitions; several reference pictures (3 and 5);
  bi-prediction; spatial and temporal direct prediction; explicit and implicit weighted prediction; three
  slices per picture; a size that needs cropping; I_PCM. A second row checks from the
  model's counters that the streams really used those tools. Further rows: the four other capture layouts
  give the same pictures; a damaged and a half-sent picture in a CAVLC and a CABAC stream end with the error
  flag; an MBAFF stream is refused slice by slice. The streams are made per run by
  `tools/h264-gen-streams.sh` (libx264, fixed options, one thread, `-bitexact`), 30 to 45 s of guest time here.
  The reference is decoded with `-cpuflags 0`, ffmpeg's C code: it equals the SIMD code on every stream
  that keeps the standard's rules, differs from it on a stream that breaks the 16-bit rule of 8.5.12.2 (where
  the model equals the C code), and is the same on every host CPU. `H264_SET=full` decodes the generator's
  full set of 32 streams instead (adds streams made for one tool each: both direct modes, weighted P and B,
  scaling matrices, 4 slices, constrained intra, low and high quantisers, 1280x720, and six streams with
  rewritten headers for what libx264 never writes; 594 pictures, about 100 s of guest time here).
- GPU, as the default machine has it: no GPU object, `panfrost` fails to probe with -110 as it always has
  here, and the frontend holds no render node (software rendering). At its end the run also starts the
  image's RetroArch with its `mupen64plus_next` core on the test's own N64 program (below) and keeps that
  software-rendered picture, `<image>.h700.screen-n64.png`, for the GPU run to compare with (an `info` row).
- No register access to USB or the crypto engine is left on the unmodelled list.

Where an image has no such tool, driver or service, the row reads `info ... not in this image` and does not
fail (Beta 1, for example, has no LED service and cannot suspend with its Wi-Fi driver bound: 61 checks. It
has `cedrus`, `panfrost` and `v4l2-ctl` like main, so its video engine and GPU rows are all checks).

`--card-boot` starts the same copy without `-kernel`: the model's boot ROM step loads the image's SPL from
the card, and TF-A and u-boot run as built. Its report (`<image>.h700-card.txt`, 12 checks) covers the stages
only: SPL banner and DRAM size, BL31, u-boot's device-tree choice and extlinux entry, PSCI from the firmware,
four cores, core off and on, power-off by the power key. The guest part reports just the boot facts in this
run, because the image's default entry is `quiet` and the kernel's own lines never reach the console.

`--gpu` starts the copy with `-M rg34xxsp,gpu=on` and reports the GPU only (`<image>.h700-gpu.txt`, 60
checks): `panfrost` binds and reads the model's ID and feature registers, render node, interrupts and
parameters are there (rows B). The frontend now draws through the GPU model (rows F): it holds the render
node and the model has rendered its frames; every draw call was executed and none dropped (no unknown
instruction, no draw outside the modelled set, no frame left to the clear path, no pre-frame shader the
model does not recognise, no depth/stencil target it cannot write); and the panel picture
passes the same rule as the normal run's panel row (720x480, at least 3 colours, at least half the panel
lit). How equal that picture is to the software-rendered one is an `info` row, with no threshold: when the
normal run of the same image has left `<image>.h700.screen-menu.png`, the report gives the pixels equal and
within 2 per channel (the two are different boots, so the clock in the picture can differ). The test's own
small panfrost client (`guest/gputest.py`) runs null, write-value and clear-colour fragment jobs, a queue of
chains and a heap-growth fault through the driver's ioctls while the frontend is held (rows C).
`guest/gltest.py` then draws through the image's own Mesa (EGL on GBM, GLES 2 and 3, a 64x64 framebuffer
object) and compares `glReadPixels` with values it computes itself from the OpenGL ES specification, never
from a renderer (rows E, 27 of them, 34 tests: coverage and fill rule, fans and strips, smooth and
perspective-correct interpolation, nearest and linear textures, repeat, packed texture formats, blending,
scissor, mediump, branches, discard; a shader with an instruction the model lacks (`bitCount`) must be dropped
whole and counted, not half-drawn; then depth on D16 and D24S8 targets and the depth write mask, stencil, clipping at
the near and far planes, behind the eye and at the sides, face culling, polygon offset, mipmaps (nearest,
trilinear, LOD clamp), flat varyings, `gl_FragCoord`, the shader arithmetic, integer attributes and
`texelFetch` that the 3D core's shaders need; E26 checks that the model's own depth, stencil, clipping,
culling and mip counters saw those draws; E27 draws `sin`, `cos`, `inversesqrt` and a mediump `max` within the
GLSL ES 3.00 precision of section 4.5.1). Then a job at an unmapped address, a job of an unknown type and a
chain the host makes hang must each end with the driver's error line and leave the GPU usable (rows D). The
kernel-log check of those allows exactly the ten lines the three cause and no other line of level warning or
worse. Last (rows G), the image's own RetroArch runs its `mupen64plus_next` core (GLideN64 on GLES 3) on an
N64 test program that `tools/n64scene.py` makes on the host for each run (a static scene of depth-buffered,
intersecting, Gouraud-shaded triangles; its own boot code, no vendor code, no commercial ROM or BIOS; nothing
binary is committed): RetroArch must hold the render node with Mesa naming the Mali-G31 and the model must
render its frames (G1); in those frames draw calls run with the depth test, and nothing is dropped, unknown
or left to the clear path (G2); the picture after 50 s passes the panel rule (G3). Its equality with the
normal run's llvmpipe picture of the same program is an `info` row with no threshold, as for the menu; a
second `info` row gives the frame times and any "gpu sched timeout" of the driver during the core's run. An
image without the core gets `info` rows saying so. On Beta 1 the frontend is RetroArch (its `rgui` menu
through `gl` on `kms`): the same rows apply; both images have the core.

Then (rows S) RetroArch draws the same program through nine of the image's shader presets (`reduxos-ra-assets`,
the folder `redux-game-settings` offers), launched as `redux-run` does (`video_shader_enable` in an
`--appendconfig` file, the preset with `--set-shader`): sharp-bilinear-simple, zfast-crt, zfast-lcd, crt-pi,
crt-easymode, crt-lottes-fast (Knulli's default shader sets), lcd3x, bevel and crt-geom (the Retro Game Corps
handheld guide). S1: each preset's programs link with no GLSL error and no fall-back to the stock shader; S2:
each preset's draws run in the model and none is dropped; S3 (`info`): each picture against the normal run's,
which runs the same nine on llvmpipe (its own S1 row). A file `/usr/local/lib/h700/shaders` in the copy (one
preset per line) replaces the list. The presets add about 8 minutes to each of the two runs.

### By hand

```sh
q=emulator/out/qemu-system-aarch64
$q -M rg34xxsp,audiodev=snd -m 2G -audiodev none,id=snd \
   -kernel vmlinuz -dtb sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb -append "<extlinux append line>" \
   -drive file=card.img,format=raw,if=sd,index=0 \
   -serial mon:stdio -display none -vnc 127.0.0.1:0 -qmp unix:/tmp/h700.qmp,server=on,wait=off
```

Leave out `-kernel`, `-dtb` and `-append` and the card boots by itself (SPL, TF-A, u-boot, then the default
extlinux entry). `-m` must then be 512M, 1G, 2G or 4G.

- `card.img` is a copy of the image, grown to a power of two (`truncate -s 4G`; QEMU's SD card model takes no
  other size). Kernel, device tree and the `append` line come from its BOOT partition (`h700-test.sh` shows
  how). With `-kernel`, SPL, TF-A and u-boot are not run: the machine starts the kernel and answers PSCI itself.
  In a card boot u-boot saves its environment to the card, so use a copy there too.
- `index=0` is TF1 (the boot card), `index=1` is TF2 (the games card). A slot with no drive reads as empty.
  TF2 can be changed while the machine runs: QMP `blockdev-change-medium` and `eject` on device `sd10`.
- `-M rg34xxsp,bluetooth=off` and `wifi=off` take the two halves of the radio chip out.
- `-M rg34xxsp,gpu=on` adds a model of the Mali-G31: registers, MMU, job manager and a software renderer
  that executes the draw calls `panfrost` submits (Bifrost vertex and fragment shaders interpreted, triangles
  rasterised, with depth and stencil, clipping, culling, polygon offset and mipmaps). The frontends then switch
  from llvmpipe to the GPU: the Redux menu and RetroArch's menu draw, and so does a 3D core
  (`mupen64plus_next`) on the test's N64 program. **Off by default**, and then nothing changes: `panfrost`
  fails to probe and frontends draw by software. Why it stays off: see "What is not modelled" (frame times
  of 10 to 80 ms under TCG with peaks near 0.85 s for a full 640x480 3D frame, an occasional driver job
  timeout, the approximations listed there, and nothing compared with a real G31).
  A draw the model cannot do is dropped whole and counted on `/machine/mali` (`draws-dropped-*`,
  `unknown-opcode-list`, `last-drop`). `-global rg34xxsp-gpu.render=off` gives the earlier behaviour (jobs
  complete, a frame gets its clear colour only).
- QEMU USB devices (`-device usb-kbd`) are not seen by the guest with the image's device tree, which routes
  the one port to the gadget side; `-global rg34xxsp-usb.host-port-always=on` is a test switch that ignores
  the route.
- The panel needs a panel file on BOOT, as on a real card ([`docs/panel.md`](../docs/panel.md)). For the
  model, `emulator/mkpanel.py` writes one with a plain 720x480 timing and no init commands.
- A VNC viewer on `127.0.0.1:5900` shows the 720x480 panel and sends the keyboard to the controls.
  `-audiodev pa,id=snd` (or `alsa`, `wav,path=...,out.frequency=48000`) plays the speaker output on the host
  if the build found that library.

### Controls

Keys reach the model's pads, so the kernel sees them through `gpio-keys`, the GPADC and the PMIC exactly as
on the device. The same names work from a script: `h700ctl.py key QMP A`.

| Control | Pad | Linux event | Host key | Property (`/machine/controls`) |
|---|---|---|---|---|
| A, B, Y, X | PA0 to PA3 | `BTN_EAST`, `BTN_SOUTH`, `BTN_WEST`, `BTN_NORTH` | `x`, `z`, `a`, `s` | `btn-a`, `btn-b`, `btn-y`, `btn-x` |
| START, SELECT | PA4, PA5 | `BTN_START`, `BTN_SELECT` | Enter, right Shift | `btn-start`, `btn-select` |
| D-pad | PA6, PE0, PA8, PA9 | `BTN_DPAD_UP/DOWN/LEFT/RIGHT` | arrow keys | `dpad-up`, `dpad-down`, `dpad-left`, `dpad-right` |
| L1, R1, L2, R2 | PA10, PA12, PA11, PA7 | `BTN_TL`, `BTN_TR`, `BTN_TL2`, `BTN_TR2` | `q`, `w`, `1`, `2` | `btn-l1`, `btn-r1`, `btn-l2`, `btn-r2` |
| L3, R3 | PE8, PE9 | `BTN_THUMBL`, `BTN_THUMBR` | `3`, `4` | `btn-l3`, `btn-r3` |
| MENU | PE3 | `BTN_MODE` | Esc | `btn-menu` |
| Volume up, down | PE1, PE2 | `KEY_VOLUMEUP`, `KEY_VOLUMEDOWN` | `=`, `-` | `vol-up`, `vol-down` |
| Power key | AXP717 PWRON | `KEY_POWER` | `p` | `power` |
| Lid | PE7 | `SW_LID` | none | `lid-closed` |
| Headphone jack | PI3 | `SW_HEADPHONE_INSERT` | none | `headphones` |
| Left stick | GPADC through the PI1/PI2 mux | `ABS_X`, `ABS_Y` | `f` `h` (left, right), `t` `g` (up, down) | `left-x`, `left-y` (0 to 4095, 2048 = centre) |
| Right stick | same | `ABS_RX`, `ABS_RY` | `j` `l`, `i` `k` | `right-x`, `right-y` |

Other things a test can read or change while the machine runs (`h700ctl.py set QMP OBJECT PROPERTY VALUE`, or
QMP `qom-set` and `qom-get` on `/machine/OBJECT`). "Read only" rows are read-outs and counters for a test, not
hardware:

| Object | Property | Meaning |
|---|---|---|
| `pmic` | `battery-percent`, `battery-mv`, `vbus` | AXP717 fuel gauge, battery voltage, USB power present (`vbus` is also the USB cable) |
| `pmic` | `battery-ma`, `battery-mah` | a current that moves the gauge over time (below 0 discharges on battery power, above 0 charges), and the capacity it counts against |
| `pmic` | `<rail>-uv`, `<rail>-on` (read only) | each of the 18 rails as the regulator driver programmed it: `dcdc1` to `dcdc4`, `aldo1` to `aldo4`, `bldo1` to `bldo4`, `cldo1` to `cldo4`, `cpusldo`, `boost` |
| `thermal` | `temperature` | SoC temperature in millidegrees, as `sun8i_thermal` will report it |
| `controls` | `lid-closed`, `headphones` | `true` shuts the lid; `true` puts a plug in the jack |
| `codec` | `starts`, `frames` (read only), `late-max-us` | streams started, frames taken from the DMA, and the longest a sample pull ran after it was due (write 0 to start a new measurement) |
| `pio` | `led-power`, `led-status` (read only) | the green and the red LED pad |
| `pwm` | `vibration`, `vibration-starts` (read only) | the motor's duty (0 to 255) and how often it was started |
| `tf2` | `inserted`, `insertions`, `removals` (read only) | the second card slot; change the card with QMP on drive `sd10` |
| `opp-guard` | `state`, `undervolt-count`, `above-table-count`, `cpu-khz`, `rail-uv`, `required-uv`, `opp-table` (read only) | the undervolt alarm: the CPU clock and rail against the CPU table of the booted device tree |
| `usb-otg` | `host` | what a plugged cable leads to: a USB host (default) or a charger with no bus activity |
| `usb-otg` | `gadget`, `bus-resets`, `fifo-written` (read only) | how far the model's host got with the guest's gadget, for example `configured 1d6b:0104 config 1` |
| `bt` | `enable-stuck-low` | `true` cuts the chip's enable line (the driver then never gets `hci0`) |
| `bt` | `link-state`, `firmware-loaded`, `firmware-bytes`, `firmware-fragments`, `baud`, `uart-baud`, `commands`, `unknown-commands`, `lost-rx-bytes`, `lost-tx-bytes`, `bad-frames` and more (read only) | the Bluetooth chip model's view of the link, the firmware download and the HCI traffic |
| `wlan` | `powered`, `firmware-bytes`, `tx-count`, `rx-count`, `probe-responses` and more (read only) | the Wi-Fi chip model's power state and traffic counters |
| `crypto` | `tasks`, `errors`, `cipher-tasks`, `hash-tasks`, `trng-tasks`, `unavailable` (read only) | tasks the engine served, and the algorithms this QEMU build cannot compute |
| `video-engine` | `mpeg2-started`, `mpeg2-finished`, `mpeg2-errors`, `mpeg2-bitstream-bytes`, `mpeg2-macroblocks`, `last-width`, `last-height`, `last-picture-type`, `last-bitstream-bytes`, `last-error`, `h264-started`, `h264-finished`, `h264-errors`, `h264-unsupported`, `h264-bitstream-bytes`, `h264-slices-cavlc`, `h264-slices-cabac`, `h264-mb-intra`, `-p`, `-b`, `-skip`, `-pcm`, `h264-tools`, `h264-max-decode-us`, `h264-last-slice`, `h264-last-error`, `h264-last-unsupported`, `hevc-started`, `hevc-errors`, `vp8-started`, `vp8-errors`, `other-triggers`, `dma-faults` (read only) | decode jobs of the video engine by codec, the last picture and why the last failed one failed; for H.264 the slices by entropy coder, macroblocks by kind, how often each coding tool was used (`h264-tools`, with `transform-beyond-16-bit`), the longest decode in host time, the parameter registers of the last slice, the last error and the last refusal; triggers the model has nothing for, IOMMU faults of its memory accesses |
| `mali` (only with `gpu=on`) | `resets`, `js<n>-started`, `-done`, `-faulted`, `-stopped` (n = 0 to 2), `jobs-<type>`, `jobs-not-executed`, `jobs-hung`, `mmu-faults`, `pages-walked`, `as-updates`, `frames`, `frames-cleared`, `frames-rendered`, `frames-render-fallback`, `frames-geometry-dropped`, `frames-preload-dropped`, `rt-unsupported`, `clear-pixels`, `draws-executed`, `draws-kept-lost`, `draws-dropped-opcode`, `-shader`, `-mode`, `-format`, `-state`, `-limit`, `unknown-opcodes`, `unknown-opcode-list`, `last-drop`, `vertices-shaded`, `triangles-in`, `-drawn`, `-culled`, `instructions-executed`, `texels-fetched`, `pixels-shaded`, `pixels-written`, `frame-ms-last`, `frame-ms-max`, `frame-ms-max-what`, `approx-lod`, `tie-break-other`, `lane-ops-approx`, `depth-tests-passed`, `-failed`, `stencil-tests-passed`, `-failed`, `zs-early-killed`, `zs-frames-written`, `zs-frames-preloaded`, `zs-unsupported`, `zs-cleared-without-draws`, `primitives-clipped`, `primitives-clipped-away`, `clip-vertices`, `mip-samples-level0` to `-level2`, `mip-samples-level3-up`, `mip-level-max`, `frame-shaders-recognised`, `frame-shaders-unknown`, `last-position`, `id-reads`, `last-rt-base`, `last-rt-word1`, `last-clear-pixel`, `census` (read only); `hang-jobs` | job and fault counters of the GPU model; what its renderer did: draw calls executed, kept without a frame, or dropped whole by reason (with the unknown instructions named), vertices, triangles, pixels, texels and instructions, frames rendered and the host time of the last and the slowest one (and what the slowest was); depth and stencil tests, clipped primitives, samples per mip level, pre-frame shaders recognised or not, lane operations approximated; `jobs-not-executed` counts compute, geometry and fused jobs; `census` says what draw calls asked for; `hang-jobs` = n makes the next n job chains never finish (for the driver's timeout path) |

## What is modelled

| Block | Model | Written from |
|---|---|---|
| 4 x Cortex-A53, GIC-400, generic timer, PSCI | QEMU's own; with `-kernel`, PSCI is QEMU's too (over SMC, as TF-A provides on the device) | `sun50i-h616.dtsi` |
| Boot chain (without `-kernel`) | a boot ROM step (no ROM code: checks the SPL header on the card, loads it, hands over in AArch32), the AArch32 to AArch64 warm reset, CPU configuration blocks for core on and off, DRAM controller status bits and size probe; the image's SPL, TF-A and u-boot then run unchanged and TF-A serves PSCI | u-boot `tools/sunxi_egon.c`, `arch-sunxi/boot0.h`, `dram_sun50i_h616.c`; TF-A `sunxi_cpu_ops.c`, `sunxi_cpucfg_ncat.h` |
| CCU, R_CCU | register files; PLL lock bits follow the enable bits | `drivers/clk/sunxi-ng/ccu-sun50i-h616.c`, `ccu-sun50i-h6-r.c` |
| Timer, watchdog | QEMU's `allwinner-A10-timer` and `allwinner-wdt-sun6i` | `timer-sun4i.c`, `sunxi_wdt.c` |
| UART0 (console), UART1 | 16550 cores; UART1 also has the DesignWare registers its driver touches | `8250_dw.c`, `8250_dwlib.c` |
| SMHC0 (TF1), SMHC1 (SDIO: the Wi-Fi chip), SMHC2 (TF2, hot-pluggable) | QEMU's `allwinner-sdhost` plus two H616 classes and the SDIO card interrupt (patch `0001`); a slot model moves TF2's card-detect pad | `sunxi-mmc.c` (`sun50i_h616_cfg`, descriptor shift), board DT `cd-gpios` |
| Wi-Fi half of the RTL8821CS | an SDIO card with the chip's register map as far as `rtw88` uses it: power sequence, firmware download (counted, dropped), a made-up e-fuse, TX reports, and one made-up open access point that answers probe requests on channel 6 | `drivers/mmc/core/sdio*.c`, rtw88 `sdio.c`, `mac.c`, `fw.c`, `efuse.c`, `rtw8821c.c` |
| Bluetooth half of the RTL8821CS (UART1) | three-wire link, Realtek vendor commands with firmware download (counted, dropped) and rate change, 74 standard HCI commands with made-up address and feature masks; no radio | `hci_h5.c`, `btrtl.c`, `hci_sync.c`, Bluetooth Core 4.2 |
| USB: PHY, MUSB, EHCI0, OHCI0 | PHY control and route bit; MUSB as a peripheral with a real endpoint 0, and a small host in the model that resets and enumerates the guest's gadget when USB power is in; QEMU's EHCI and OHCI with one root port | `phy-sun4i-usb.c`, `musb/sunxi.c`, `musb_gadget_ep0.c`, USB 2.0 |
| Crypto engine | task descriptors, four flows, interrupt, clock gate and reset; AES (ECB, CBC), MD5, SHA-1/256/384/512 and the TRNG compute real results; 3DES and SHA-224 only when QEMU was built with a crypto library | `drivers/crypto/allwinner/sun8i-ce/` |
| R_I2C + AXP717 PMIC, NMI | QEMU's `allwinner-i2c`; new AXP717 with regulators (each rail's voltage and state readable), battery and a coulomb counter, USB power, power key, interrupts | `drivers/mfd/axp20x.c`, `axp20x-regulator.c`, `axp20x_battery.c`, `axp20x_usb_power.c`, `axp20x-pek.c`, AXP717 datasheet |
| Undervolt alarm (a test aid, not hardware) | reads the CPU table of the booted device tree and counts every moment the CPU rail is below the table's voltage for the CPU clock | board DT `opp-table-cpu`, `sun50i-cpufreq-nvmem.c`, `drivers/opp/of.c` |
| PIO, R_PIO | pin function, pull, data and all interrupt banks; the handheld's keys, lid, jack switch, LED and card-detect pads | `pinctrl-sunxi.c`, `pinctrl-sun50i-h616.c`, board DT |
| GPADC and stick mux | 4 axes selected by PI1/PI2 | `sun20i-gpadc-iio.c`, board DT `adc-joystick` |
| Thermal sensor, SID, RTC, PPU, system control, PWM | register models; PWM channel 2 is the vibration motor | `sun8i_thermal.c`, `sunxi_sid.c`, `rtc-sun6i.c`, `sun50i-h6-prcm-ppu.c`, `pwm-sun8i.c` (the ReduxOS kernel's driver), `pwm-vibra.c` |
| Display: DE33 mixer, TCON TOP, TCON0, IOMMU | composes the UI layers the mixer is given, through the IOMMU page tables, onto a 720x480 console; the PWM backlight darkens it | `sun8i_mixer.c`, `sun8i_ui_layer.c`, `sun4i_tcon.c`, `sun50i-iommu.c`, the display patches under `kernel/` |
| Video engine (`video-codec@1c0e000`) | register file behind its clock gate and reset; the MPEG-2 engine decodes frame pictures for real (I, P, B; frame and field prediction, frame and field DCT; 4:2:0, Main profile); the H.264 engine decodes frame pictures of progressive 4:2:0 streams for real, one slice per trigger as `cedrus` sends them: CAVLC and CABAC, I, P and B slices, all intra modes and I_PCM, all partition sizes, the 4x4 and 8x8 transforms with scaling lists, spatial and temporal direct prediction, default, explicit and implicit weighted prediction, up to 16 references, several slices per picture, the deblocking filter (modes 0, 1 and 2); both write NV12, NV21, planar or 32x32 tiled NV12 buffers through the IOMMU, with status bits and interrupt; the VP8 and HEVC engines keep their registers and end every decode with the error status | `drivers/staging/media/sunxi/cedrus/` (`cedrus_hw.c`, `cedrus_mpeg2.c`, `cedrus_h264.c`, `cedrus_h265.c`, `cedrus_vp8.c`, `cedrus_regs.h`), `pixfmt-yuv-planar.rst`, `ext-ctrls-codec-stateless.rst`; the decoding processes from ISO/IEC 13818-2 (clauses 6.2, 7.2 to 7.6, Annex A, Tables B-1 to B-4, B-9, B-10, B-12 to B-15) and ITU-T H.264 (clauses 6.4, 7.3, 8.3 to 8.5, 8.7, 9.2, 9.3 and their tables) |
| Mali-G31 GPU (`gpu@1800000`), only with `gpu=on` | ID and feature registers, power, three interrupt groups, eight address spaces with a page-table walker and page faults, three job slots with a queue of two, soft and hard stop, reset; null, write-value and cache-flush jobs run. Draw calls are executed in software: vertex, tiler and indexed-vertex jobs are decoded, a Bifrost interpreter runs the position, varying and fragment shaders (the instructions and messages the two menus, the guest tests and the 3D core were seen to use: f32 and v2f16 arithmetic, compares, selects, shifts, integer arithmetic, conversions, rounding, FRCP/FRSQ, FLOGD/FEXP, the sin and cos tables (FSIN_TABLE, FCOS_TABLE), branches, discard; attribute, varying (also flat and gl_FragCoord), texture (TEXS, VAR_TEX, TEXC fetch), ATEST, BLEND), and at fragment-job time a rasteriser draws the kept triangles: top-left fill rule with 8 sub-pixel bits, clipping, culling, scissor, perspective-correct varyings, depth and stencil tests with polygon offset on D16/D24/D32 and S8 targets, 2D textures with mipmaps (nearest and linear; repeat, clamp to edge, mirrored repeat; 8-bit, 16-bit, float and packed formats), fixed-function blending with colour mask, one 8-bit RGBA target (linear or u-interleaved); pre-frame reloads of colour and Z/S by Mesa's pattern. Without geometry a fragment job writes its clear colour | `drivers/gpu/drm/panfrost/` (`panfrost_gpu.c`, `panfrost_mmu.c`, `panfrost_job.c`), `io-pgtable-arm.c`; formats read from Mesa 25.2.8 `src/panfrost` (`genxml/v7.xml`, `lib/pan_*.c`, `shared/pan_tiling.c`, `compiler/bifrost/disassemble.c`, `compiler/bifrost.h`, `compiler/bifrost/ISA.xml`, `bifrost_compile.c`, `bi_pack.c`); behaviour from the OpenGL ES 3.0.6 specification (2.1.6.1, 2.13, 2.13.1, 3.6.1, 3.6.2, 3.8.7, 3.8.10, 3.8.11, 4.1.4, 4.1.5, 4.1.7); for the 3D part also `lib/pan_earlyzs.c`, gallium `pan_fb_preload.c`, `nir_lower_viewport_transform.c` |
| Sound: DMA + internal codec | the DMA engine moves samples from guest memory to the codec's FIFO; the codec plays them on a QEMU audio backend at the rate the driver set | `sun6i-dma.c`, `sun4i-codec.c` (H616 path) |

The kernel sources are read at the ReduxOS pin (`torvalds/linux` 97d73c8) with the patches under `kernel/`;
the boot chain from u-boot v2026.10 and TF-A v2.14.0.
Every other H616 block is an "unimplemented device": reads give 0, and `-d unimp` logs each access.

## What is not modelled, and known differences

- **No GPU by default; with `gpu=on` a software renderer that draws menus and a 3D core, not a G31.** Without
  `gpu=on` there is no GPU model: `panfrost` fails to probe (two reset timeouts, about 10 seconds in the log)
  and frontends run on software rendering. With `gpu=on` draw calls are executed: depth and stencil tests
  (D16, D24X8, D24S8, D32, D32 with separate S8; linear and u-interleaved), polygon offset, early and late
  Z/S, clipping against the near and far planes, w > 0 and the sides, face culling, mipmaps (level
  selection, nearest and linear mip filter, LOD clamp, base level), flat varyings, integer attributes,
  `gl_FragCoord`, `texelFetch` and the further Bifrost instructions the 3D core's shaders and RetroArch's
  shader presets use. Checked against values computed from the GLES specification (34 tests of `gltest.py`) and, for one N64 scene drawn by
  `mupen64plus_next`, against llvmpipe's picture of the same frame (the GPU worker's own run: 99.988 % of
  pixels equal, all within 2; this test reports the number and sets no bound). **What still does not draw,
  or draws approximately:**
  - **Quad derivatives are approximated**: threads run one pixel at a time, not in 2x2 quads, so the lane
    exchange (CLPER) returns the thread's own value (`lane-ops-approx` counts it) and `dFdx`/`dFdy` are zero.
  - **The LOD for computed derivatives is approximated**: texture instructions with derivatives the shader
    computes use an analytic rho from the triangle's attribute gradients, where llvmpipe uses per-quad
    differences (GLES 3.8.10 allows both; up to 16 levels of a channel apart on a far mipmapped ground);
    implicit-LOD TEXS falls back to level 0 where the LOD matters and counts `approx-lod`.
  - **Not modelled**, a counted drop of the whole draw where a draw needs it: POPCOUNT (`bitCount`, E16's
    intended drop), FSINCOS_OFFSET and the tables' "offset" form (Mesa 25.2.8 emits neither), TEXC beyond `texelFetch` (gather, explicit gradients, shadow compare), integer textures,
    shader-written depth (ZS_EMIT), multisampling and alpha to coverage, AFBC (the model reports it absent;
    a real G31 may have it), blend shaders, sRGB targets, more than one render target, 16-bit and float
    targets, post-frame shaders, occlusion queries; also no anisotropy, border colour, cube, 3D or array
    textures.
  - **Pre-frame shaders are recognised by pattern, not run**: the model knows Mesa 25.2.8's two preload
    draws (colour reload, Z/S reload; `pan_fb_preload.c`) by their renderer state and copies the targets
    itself; anything else in a pre-frame slot is counted in `frame-shaders-unknown` and the frame is drawn
    without it. Another Mesa may write them differently. `frames-preload-dropped` still counts every frame
    that has a pre-frame shader, recognised or not.
  - **Guest time and slow frames.** The renderer draws a chain synchronously, and a full 640x480 frame
    (about 600 000 shaded pixels) takes up to about 0.9 s of host time under TCG, while `panfrost` gives a
    job 500 ms (`JOB_TIMEOUT_MS`). When guest time ran on meanwhile, the driver timed out 0 to 3 times per
    3D-core run ("gpu sched timeout", `JS_STATUS` DONE: the interrupt was not yet taken). The model now
    stops the guest clock while it draws (`cpu_disable_ticks()`, as `vm_stop()` does) and ends the chain
    after the host time it took, capped at `job-time-max-ms` (default 100) of guest time;
    `freeze-clock=off` gives the old behaviour. Two runs with 852 and 918 ms frames: no timeout. The
    test property `host-delay-us` adds host time to every chain.
  - **The tiler's polygon list is not produced**: the model keeps each draw's triangles itself and
    rasterises them at fragment-job time, and the tiler heap is never written. Arithmetic is the host's IEEE
    single precision, and FRCP and FRSQ are exact where hardware uses tables.

  The frame times, the job timeouts, these approximations and the fact that nothing was compared with a
  real G31 are **why `gpu` stays off by default**. The GPU's ID and feature register values are
  `inferred:` (remembered from public G31 logs, not cited and not measured on this device), except the
  product id 0x7003, which `panfrost`'s own model table gives; a boot log from the device would settle
  them. Also not there: CRC write-back, performance counter dumps, the AArch64 page-table format, GPU
  faults; the block does not follow its clock gate, reset line or power domain, and a job takes a made-up
  50 µs. The job-level test client and the model are one reading of Mesa's descriptor layouts; the
  frontends' real frames, the 3D core's frames and `gltest.py`, which goes through Mesa and knows nothing of
  descriptors, check that reading independently.
- **Video engine: MPEG-2 and H.264 frame pictures; no HEVC, no VP8.** MPEG-2 field pictures end with the
  error status (ffmpeg cannot make a test stream of them, and `cedrus` cannot send the two fields of a frame
  to one buffer for MPEG-2). **H.264: what ends with the error status** is field pictures, MBAFF, any
  picture of a stream with `frame_mbs_only_flag` = 0, 4:0:0, 4:2:2 and 4:4:4, and SP and SI slices; the
  model names the reason (`h264-last-unsupported`). **Long-term references cannot be told apart**: `cedrus`
  passes no flag for them in the frame list, so the model treats every reference as short-term, and a stream
  that uses long-term references in temporal direct prediction or implicit weighting would decode without
  an error and with wrong samples in those blocks (not tested: the one known way to a wrong picture without
  an error status). **A transform intermediate beyond 16 bits**, which 8.5.12.2 forbids in a stream, is
  computed in 32 bits and counted (`transform-beyond-16-bit` in `h264-tools`); the model then equals
  ffmpeg's C code, not its SIMD code, and what the hardware does is not known. **The co-located motion
  buffer is in the model's own format**: the hardware's layout is not known and not imitated, so the model
  could not read a buffer the real engine wrote, nor the reverse. The neighbour-data buffers are not used;
  the picture in progress stays in host memory between its slices. `inferred:` choices, each marked in the
  code: the header skip counts bits after emulation prevention bytes are removed; the driver's
  "default scaling matrix" bit means flat 16; nothing is read past the programmed end of the data; an error
  writes nothing; data that ends early is an error. Decoded but never tested: long-term references,
  `P_8x8ref0`, parameter sets that change inside a stream, pictures above 1280x720. HEVC and VP8 have no
  decoder: every such job ends with the engine's error status and interrupt, so only the driver's failure
  path is shown. `VE_VERSION` reads 0 because no open source gives the H616 value (`cedrus` never reads
  it). MPEG-2 dual-prime prediction and concealment vectors are written from the standard and untested
  (ffmpeg's encoder makes neither). MPEG-1, MPEG-2 4:2:2 and 4:4:4, JPEG and MPEG-4 on the MPEG engine,
  10-bit HEVC and the rotate/scale output are not modelled. Where no source shows the MPEG-2 hardware's
  behaviour the model chooses and says so in the code: a missing reference picture or a slice outside the
  programmed size is an error, data that ends early asks for more data (which `cedrus` treats as an error),
  a failed picture writes nothing, and the interrupt comes a made-up 200 µs after the trigger. The decoders
  are plain C: a 1280x720 H.264 slice took about 24 ms of host time. The decoded pictures are compared with
  ffmpeg, never with the device. No HDMI: its driver finds nothing.
- **No radio.** Wi-Fi: only an active scan sees the made-up access point (there are no beacons, so iwd's
  passive scans do not); nothing answers authentication, so nothing associates and no data flows. Bluetooth:
  inquiry and discovery end empty, connections time out. Both firmware files are accepted and dropped, not
  run; addresses, e-fuse contents, feature masks, ROM version and start-up times are made up or inferred
  from the drivers. Radio work stays on the bench.
- **USB is a sketch of one cable.** The model's host stops after SET_CONFIGURATION: no data on other
  endpoints, no class requests, high speed only. MUSB host mode is not modelled. With the image's device
  tree the PHY has no way to see VBUS, so pulling the cable shows as a bus suspend, not a disconnect, and the
  port is never routed to EHCI/OHCI: the host controllers bind and stay empty. No VBUS regulator.
- **Crypto engine:** the image builds the cipher part of `sun8i-ce` only and has no user for it, so an image
  boot shows binding and registration and nothing more. 3DES and SHA-224 end in the engine's "not supported"
  error in a QEMU built without a crypto library, which is what `build-qemu.sh` gives on a host without one.
  The die ID is made up, tasks finish at once, the PRNG and the secure-world side are not there.
- **Boot chain:** there is no boot ROM code, no FEL and no eMMC, NAND or SPI boot; a card without a valid SPL
  leaves the CPU stopped. The ROM's AArch32 hand-over runs at Secure EL1 instead of EL3 (QEMU keeps EL3 in
  AArch64). The DRAM controller answers status bits and the size probe; the chip geometry is made up from
  `-m`, there is no training and no failure case. The charge-only start of the SPL (powered on by USB alone)
  cannot be produced. Bootcount and A/B slot logic are not exercised (the A/B logic has its own QEMU test,
  [`docs/ro-root.md`](../docs/ro-root.md)).
- **Timing is not the device's.** QEMU's generic timer runs on whole nanoseconds, so the machine declares a
  25 MHz counter instead of 24 MHz to keep guest time and host time in step (with 24 MHz the guest clock ran
  1.6 % fast and the sound drifted). Code runs at emulation speed, not Cortex-A53 speed: do not read
  performance, boot time or races from this model.
- **Power is shown, not modelled.** Regulators hold and report what the driver writes but gate nothing (TF2
  answers with its supply off; the Wi-Fi chip is the one consumer that follows its rail and reset pad). The
  battery moves only when a test sets `battery-ma`; its voltage does not follow. CPU frequency changes are
  checked by the undervolt alarm and have no other effect; the alarm covers the CPU rail only and knows no
  ramp delay. Suspend is s2idle only (the kernel is offered nothing deeper), and the model switches nothing
  off in it: entering and waking work here whatever the device does, so this says nothing about a hang on
  hardware. LEDs are on or off.
- **TF2:** the slot model samples the drive every 100 ms of guest time; only this slot is hot-pluggable.
- **Three things the model shows about the images, not about itself** (desk only, for the kernel's owner):
  the kernel's Bluetooth UART probe has a race (`hci_h5.c` `h5_open()` arms its timer one jiffy ahead,
  `hci_serdev.c` initialises `write_work` only after `open` returns: an ordering in the source, which a
  slow moment of the emulator merely brings out). When the timer wins, the kernel prints
  a `WARNING` in `__queue_work`, never sends again and there is no `hci0` in that boot; the test then reports
  its kernel-warning and Bluetooth rows as `KNOWN` (named in the table and counted in the heading, not
  failures; `H700_STRICT=1` makes them failures). It was seen in two boots of eight here. And Beta 1
  cannot suspend while its Wi-Fi driver is bound (its device tree lacks `keep-power-in-suspend` on the SDIO
  host); the test reports that as an info row and does not ask it to sleep.
  Third, one s2idle run of main (40ef131) in many never woke: the power key was handled, devices resumed,
  then resume waited for ever. Stacks read from guest memory: the `leds` workqueue (`led-class.c`
  `alloc_ordered_workqueue("leds", 0)`, not freezable) ran the rtw88 LED's `brightness_set_blocking`
  (`rtw88/led.c`, mac80211 throughput trigger) during the suspend; its `sdio_writeb` went to an SDIO host
  already stopped by `pm_runtime_force_suspend` (`sunxi-mmc.c`), the request never completed, and
  `mmc_sdio_resume` then waited for the host claim it held. Upstream met the same class of bug in 2020
  ("leds: core: Flush scheduled work for system suspend"). Kernel patch 0021 fixes it (the LED now takes
  part in suspend); images built before it can still show it, as a failed suspend row. Not seen on the device.
- **Display:** only the UI (RGB) layers are drawn; YUV video planes are not. The panel's SPI init commands
  are accepted and ignored. IOMMU faults are reported only while a frame is being composed.
- **Cards:** the SD host inherits one QEMU quirk (a DMA read with no data raises nothing). The image's
  drivers cope with it.
- **UART1** receives without DMA (the DMA model stalls receive transfers, the driver falls back to the FIFO),
  CTS is always asserted, and the "busy" refusal of the DesignWare core is not modelled.
- **Card transfers hold the whole emulator up.** QEMU's SD host and card models (`hw/sd/allwinner-sdhost.c`,
  `hw/sd/sd.c`, used unchanged) do a whole transfer inside the register write that starts it, with QEMU's
  one big lock held: the card reads at about 4 MB/s on the desk, and while the guest reads or writes it the
  other models' timers run late, up to about a second measured, while guest time goes on. The codec model
  then catches up, so no stream time is lost, but a guest that was held up longer than its ALSA buffer still
  miscounts (as it would after any such stall). `h700-test.sh` therefore holds each control until the guest
  reports it, and leaves out a playback-rate window in which the codec's `late-max-us` shows a hold-up the
  guest's count cannot survive. A GitHub runner's own pauses have the same effect.

## Files

| File | What it is |
|---|---|
| `qemu/hw/arm/anbernic-rg34xxsp.c` | the machine: memory map, interrupts, wiring |
| `qemu/hw/arm/rg34xxsp-pio.c` | pin controllers, NMI, the controls |
| `qemu/hw/arm/rg34xxsp-axp717.c` | AXP717 PMIC |
| `qemu/hw/arm/rg34xxsp-misc.c` | clocks, system control, SID, GPADC, thermal sensor, RTC, PPU, PWM |
| `qemu/hw/arm/rg34xxsp-display.c` | DE33 mixer, TCON TOP, TCON0, IOMMU, panel console |
| `qemu/hw/arm/rg34xxsp-audio.c` | DMA controller, audio codec |
| `qemu/hw/arm/rg34xxsp-boot.c` | boot ROM step, CPU configuration, DRAM controller (card boot) |
| `qemu/hw/arm/rg34xxsp-usb.c` | USB PHY, MUSB with the model's host, EHCI and OHCI wiring |
| `qemu/hw/arm/rg34xxsp-crypto.c` | crypto engine |
| `qemu/hw/arm/rg34xxsp-bt.c` | Bluetooth half of the RTL8821CS, UART1's DesignWare registers |
| `qemu/hw/arm/rg34xxsp-wifi.c` | Wi-Fi half of the RTL8821CS as an SDIO card |
| `qemu/hw/arm/rg34xxsp-power.c` | TF2 slot, undervolt alarm |
| `qemu/hw/arm/rg34xxsp-ve.c`, `rg34xxsp-ve-mpeg2.c`, `rg34xxsp-ve-mpeg2.h` | video engine: registers, interrupt and output formats; the MPEG-2 picture decoder |
| `qemu/hw/arm/rg34xxsp-ve-h264.c`, `-recon.c`, `.h`, `-int.h` | the H.264 decoder of the video engine: unpacking of registers and table memory, CAVLC, CABAC, macroblock layer, motion vectors; transforms, prediction, deblocking |
| `qemu/hw/arm/rg34xxsp-ve-h264-cabac.c` | CABAC context initialisation values (ITU-T H.264 Tables 9-12 to 9-23). **Generated** by `tools/gen-cabac-table.py` from the Linux kernel's copy of the same tables, `drivers/media/platform/rockchip/rkvdec/rkvdec-cabac.c` at the pinned commit; GPL-2.0-only, the kernel file's copyright line kept. To regenerate: `python3 emulator/tools/gen-cabac-table.py <linux>/drivers/media/platform/rockchip/rkvdec/rkvdec-cabac.c > emulator/qemu/hw/arm/rg34xxsp-ve-h264-cabac.c` |
| `qemu/hw/arm/rg34xxsp-gpu.c` | Mali-G31 registers, MMU and job manager (machine property `gpu`, off by default) |
| `qemu/hw/arm/rg34xxsp-gpu-decode.c`, `-bifrost.c`, `-raster.c`, `-zs.c`, `-clip.c`, `rg34xxsp-gpu-render.h` | the GPU model's renderer: job decode and vertex stage, Bifrost interpreter, rasteriser with textures, mipmaps, culling and blending; depth/stencil targets and tests, polygon offset; primitive clipping |
| `qemu/patches/0001-*.patch` | the only changes to files QEMU already has: H616 SD host classes, SDIO card interrupt, build entries |
| `build-qemu.sh` | fetches QEMU at the pinned commit, adds the above, builds |
| `mkpanel.py` | the test's panel file (generic timing, no vendor data) |
| `h700-test.sh`, `h700-guest-check`, `h700ctl.py` | the test: runner and report (normal, `--card-boot` and `--gpu`), in-guest part, host part and self-test |
| `guest/gputest.py`, `guest/gltest.py`, `guest/ve-mpeg2-client.py`, `guest/ve-h264-client.py`, `guest/h264parse.py`, `guest/ve-other-codec-probe.py` | the test's clients inside the guest (Python standard library; put into the copy, never shipped): a small `panfrost` client that builds job descriptors by hand, a drawing test through the image's EGL and GLES libraries with its expected pixels computed from the specification, V4L2 stateless MPEG-2 and H.264 clients (the latter with its stream parser), and a probe that queues one dummy job per other codec |
| `tools/h264-gen-streams.sh`, `tools/h264-rewrite.py` | host: make the H.264 test streams and their reference decodes with ffmpeg/libx264 (`subset`, what the test uses, or `full`, 32 streams); the second rewrites headers for six streams of the full set |
| `tools/gen-cabac-table.py` | host: regenerates `rg34xxsp-ve-h264-cabac.c` from the kernel file (see above) |
| `tools/n64scene.py` | host: writes the 3D core's N64 test program at each run (its own boot code and RDP command lists, formats from the public n64brew wiki; no vendor code, nothing binary committed) |

QEMU is GPL-2.0-or-later; the new machine files carry the same licence so they could be offered upstream.
The scripts are GPL-2.0-only like the rest of ReduxOS, except the H.264 test tools (`guest/ve-h264-client.py`,
`guest/h264parse.py`, `tools/h264-gen-streams.sh`, `tools/h264-rewrite.py`) and `tools/n64scene.py` with the
program it writes, which are GPL-2.0-or-later. No QEMU binary is committed; pin and licence are in
[`PROVENANCE.md`](../PROVENANCE.md).
