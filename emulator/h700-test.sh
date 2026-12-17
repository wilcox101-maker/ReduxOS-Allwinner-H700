#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# h700-test.sh — boot a ReduxOS DEVICE image on the virtual Anbernic RG34XX-SP and check what its own kernel
# and drivers see. The virtual device is QEMU `-M rg34xxsp` (emulator/README.md): models of the H700's real
# register blocks, so the image runs with the kernel, device tree and drivers it ships. Desk only: it proves
# the image against the model, and the model was written from the open drivers and datasheets, not measured
# on the device. A pass here is not a bench pass.
# usage: emulator/h700-test.sh IMAGE.img[.zst]            -> IMAGE.h700.log, .h700.txt (report),
#                                                           .h700.host.txt, .h700.screen-*.png, .h700.unimp.txt
#        emulator/h700-test.sh --card-boot IMAGE.img[.zst] boot the copy WITHOUT -kernel: the image's own SPL, TF-A
#                                                          and u-boot run (the model's boot ROM step loads the SPL
#                                                          from the card); a short report of the boot stages only
#                                                          -> IMAGE.h700-card.log, .h700-card.txt, ...
#        emulator/h700-test.sh --gpu IMAGE.img[.zst]       boot the copy with -M rg34xxsp,gpu=on (the GPU model, off by
#                                                          default) and check panfrost's probe, what the frontend
#                                                          draws through the model, the job path, drawing through
#                                                          the image's own Mesa, the error paths and, last, the
#                                                          image's 3D core (RetroArch, mupen64plus_next) on a test
#                                                          program made here
#                                                          -> IMAGE.h700-gpu.log, .h700-gpu.txt, ...
#        emulator/h700-test.sh --check-log LOG            only check an existing run (LOG = IMAGE.h700.log,
#                                                          IMAGE.h700-card.log or IMAGE.h700-gpu.log)
#   QEMU=<path>   the emulator from emulator/build-qemu.sh (default: emulator/out/qemu-system-aarch64)
#   DTB=<name>    device tree to boot instead of the one u-boot picks for the original panel
#                 (sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb, uboot/patches/0001: PE6 low)
#   FFMPEG=<path> the ffmpeg that makes the video engine's test streams (default: ffmpeg; without one the MPEG-2
#                 decode rows are a single info row, and so are the H.264 decode rows, also when that ffmpeg has
#                 no libx264 encoder)
#   H264_SET=full decode all 32 H.264 streams of emulator/tools/h264-gen-streams.sh instead of its subset of 7
#                 (a longer run by hand: about three more minutes in the guest)
# The image is never changed: a COPY gets the test's panel file (emulator/mkpanel.py: one 720x480 timing,
# no stock data), h700-guest-check and a unit that runs it. Kernel and device tree come from the copy's BOOT
# partition and the kernel arguments from its extlinux.conf (default entry, without "quiet"); SPL, TF-A and
# u-boot are not run (the model starts the kernel directly and answers PSCI itself). With --card-boot they are:
# the same copy boots by itself, h700-guest-check reports the boot facts only (the default entry is "quiet", so
# the kernel's own PSCI and CPU lines never reach the console) and asks for the power key. u-boot saves its
# environment to the copy's BOOT partition, as it does on a card.
# The copy also gets the test's guest-side clients (emulator/guest/, into /usr/local/lib/h700) and, for the video
# engine, an MPEG-2 stream and its reference decode, both made here with the host's ffmpeg for this run (176x144,
# 7 pictures from ffmpeg's own testsrc2 pattern, fixed options, -bitexact) and H.264 streams with theirs
# (emulator/tools/h264-gen-streams.sh: libx264, fixed options, one thread, -bitexact; the reference is decoded
# with -cpuflags 0, ffmpeg's C code), and the 3D core's N64 test program (emulator/tools/n64scene.py, written for
# these tests: its own boot code, no vendor code, GPL-2.0-or-later): no binary is kept in the repository.
# With --gpu the machine gets gpu=on and h700-guest-check reports the GPU facts only (the word "gpu" in
# /usr/local/lib/h700/mode tells it); the error-path tests run last, and the kernel-log check of that run allows
# exactly the driver error lines they must cause. The frontend's picture is saved as .screen-gpumenu.png; when
# the normal run of the same image has left its .h700.screen-menu.png next to it, the report says how many pixels
# of the two are equal (information: no threshold). The same holds for the 3D core's picture (.screen-n64.png),
# which the normal run takes with software rendering at its end.
#
# Source basis of the checks (ReduxOS rule: no check without one):
#   drivers bound      the board device tree's enabled nodes (kernel/dts/) and their Linux drivers at 97d73c8
#   display, panel     sun4i-drm + sun8i_mixer (DE33) + sun4i_tcon + panel-mipi (kernel/patches-display)
#   buttons, lid       gpio-keys on the PIO pads of the board DT; udevmon merge (image/rootfs/etc/interception)
#   sticks             sun20i-gpadc-iio + the PI1/PI2 analog mux + adc-joystick (board DT, abs-range)
#   battery, charger   axp20x_battery / axp20x_usb_power (AXP717) over R_I2C; power key axp20x-pek via NMI
#   temperature        sun8i_thermal (H616 coefficients)
#   backlight          pwm-sun8i channel 0 + pwm-backlight
#   sound              sun4i-codec (H616) fed by sun6i-dma, image ALSA default (image/rootfs/etc/asound.conf)
#   power-off          logind's power-key default -> PSCI SYSTEM_OFF
#   USB drivers        board DT phy@5100400, usb@5100000 (dr_mode peripheral), usb@5101000, usb@5101400;
#                      phy-sun4i-usb.c, musb/sunxi.c, ehci-platform.c, ohci-platform.c; one root port each
#                      (sun50i-h616.dtsi: both host controllers on PHY 0)
#   USB cable          AXP717 USB power = the cable; musb_g_reset(), musb_g_ep0_irq(), composite.c up to
#                      SET_CONFIGURATION by the model's host; cable out: musb_g_suspend() (the board DT gives the PHY
#                      no VBUS source, phy-sun4i-usb.c sun4i_usb_phy0_get_vbus_det() fallback) or musb_g_disconnect()
#   Bluetooth          board DT serial@5000400/bluetooth; hci_h5.c (hci0 only after the three-wire link is active),
#                      btrtl.c ic_id_table 8821CS, rtl_download_firmware() (fragments = bytes / 252 + 1), hci_sync.c;
#                      inquiry: Core 4.2 Vol 2 Part E 7.1.1 (length 2 x 1.28 s, Inquiry Complete), no radio in the model
#   Wi-Fi              board DT mmc@4021000/wifi@1; mmc/core/sdio.c, sdio_ids.h (0x024c:0xc821), rtw88 main.c
#                      rtw_chip_info_setup() (wlan0 only after power-on, firmware download and e-fuse read), mac80211
#                      software scan; the address, access point and its channel 6 (2437 MHz) are the model's made-up ones
#   crypto engine      board DT crypto@1904000; sun8i-ce-core.c sun8i_ce_probe(), ce_algs[] (the image builds the
#                      cipher part only); include/crypto/if_alg.h AF_ALG_CRYPTOAPI_MASK: user space cannot reach it
#   TF2                board DT mmc@4022000 (cd-gpios PE22, broken-cd): mmc_of_parse() polls, mmc_rescan();
#                      image udev rule 80-reduxos-games-card.rules + redux-games-card (docs/games-card.md)
#   LEDs               board DT leds (PI12 green power, PI11 red status), leds-gpio.c; image reduxos-led (red at or
#                      below led.lowbattery, default 4 %, on battery power)
#   vibration          board DT vibrator (pwm-vibrator, PWM channel 2), pwm-vibra.c pwm_vibrator_start()/stop()
#   headphone jack     codec hp-det-gpios PI3, sun4i-codec.c snd_soc_jack_add_gpios() (SW_HEADPHONE_INSERT)
#   regulators         axp20x-regulator.c AXP717 tables; rail names of the board DT (vdd-cpu = dcdc1, ...)
#   undervolt alarm    board DT opp-table-cpu (kernel/dts/sun50i-h700-redux-cpu-opp.dtsi), speed bin by
#                      sun50i-cpufreq-nvmem.c sun50i_h616_efuse_xlate(); drivers/opp/core.c _set_opp() orders
#                      voltage and clock; project rule: never undervolt relative to stock
#   suspend            kernel/power/suspend.c s2idle_loop(); wake source axp20x-pek.c (the only state the kernel
#                      offers here: mem_sleep = [s2idle])
#   unmodelled list    QEMU -d unimp: one line per access to a region without a model
#   video engine       board DT video-codec@1c0e000 (sun50i-h616.dtsi, iommus); cedrus.c cedrus_probe(),
#                      sun50i_h6_cedrus_variant (formats), MODULE_DEVICE_TABLE (the module loads by itself);
#                      cedrus_hw.c cedrus_hw_probe() (interrupt), cedrus_watchdog() (2 s), cedrus_dst_format_set() and
#                      pixfmt-yuv-planar.rst NV12_32L32 (tiled); cedrus_mpeg2.c cedrus_mpeg2_irq_status() (SUCCESS ->
#                      done, ERROR or VLD_DATA_REQ -> error), cedrus_h264.c, cedrus_h265.c, cedrus_vp8.c irq_status
#                      (error status); dev-stateless-decoder.rst (one CAPTURE buffer per request);
#                      sun50i-iommu.c sun50i_iommu_irq() (fault line)
#   H.264 pictures     the host's ffmpeg decode of the same stream is the reference, and the condition is equality of
#                      every byte: ITU-T H.264 8.5.12 and 8.5.13 give the inverse transforms as integer operations
#                      with every intermediate defined, 8.3, 8.4.2 and 8.7 (intra prediction, inter prediction,
#                      deblocking) are integer formulas, and C.4 requires a conforming decoder to output exactly
#                      those sample values; unlike MPEG-2 there is no IDCT tolerance. Driver path: cedrus_h264.c
#                      cedrus_h264_setup(), cedrus_h264_trigger(), cedrus_h264_irq_status() (DECODE_ERR_INT or
#                      VLD_DATA_REQ_INT -> error); ext-ctrls-codec-stateless.rst (the controls the client fills).
#                      The reference is decoded with ffmpeg's C code (-cpuflags 0): it and the SIMD code agree on
#                      every stream that keeps the standard's rules and differ on one that breaks the 16-bit rule
#                      of 8.5.12.2 or the weight range of 7.4.3.2, where the model equals the C code; the C code
#                      also makes the reference the same on every host CPU. Coverage row: the model's own counters
#                      (rg34xxsp-ve-h264.c), so that a pass cannot come from streams that miss a tool (7.3.5
#                      macroblock types, 8.3.1 to 8.3.3, 8.4.2, 8.5.13; entropy coding 9.2 and 9.3). Layout row:
#                      cedrus_hw.c cedrus_dst_format_set(), pixfmt-yuv-planar.rst. MBAFF row: the model's stated
#                      limit; cedrus_h264.c cedrus_set_params() programs VE_H264_SPS_MB_ADAPTIVE_FRAME_FIELD
#   MPEG-2 pictures    the host's ffmpeg decode of the same stream is the reference. IEEE Std 1180-1990 (the accuracy
#                      rule ISO/IEC 13818-2 Annex A refers to): a conforming IDCT differs from the 64-bit floating
#                      point one by at most 1 at any output; the model's IDCT is that reference, ffmpeg's a conforming
#                      one, and an intra picture has no other source of difference: I pictures within 1. Prediction
#                      copies or averages earlier differences (13818-2 7.6.4, 7.6.7 never amplify) and each step adds
#                      one IDCT: a picture at depth k of the prediction chain within 1 + k (the test stream is
#                      I P B B I B B in coding order, depth 2, read back from the guest's own parse). The mean
#                      difference is reported only: no standard gives a bound for decoded pictures.
#   GPU, default       rg34xxsp-gpu.c rg34xxsp_gpu_create() makes nothing without gpu=on; panfrost_gpu.c
#                      panfrost_gpu_soft_reset() then times out twice on the unmodelled region (-ETIMEDOUT, -110);
#                      Mesa kmsro falls back to kms_swrast (llvmpipe) when there is no render node
#   GPU, gpu=on        panfrost_drv.c panfrost_probe(), panfrost_ioctl_get_param(); panfrost_gpu.c
#                      panfrost_gpu_init_features() and gpu_models[] (mali-g31 = 0x7003 under mask 0xf00f; the other
#                      ID and feature values are the model's `inferred:` constants, so those rows show that the
#                      registers were read, not what a real G31 holds); panfrost_job.c panfrost_job_hw_submit(),
#                      panfrost_enqueue_job(), panfrost_jm_handle_irq(), panfrost_job_handle_err() ("js fault"),
#                      panfrost_job_timedout() ("gpu sched timeout", JOB_TIMEOUT_MS 500), panfrost_reset();
#                      panfrost_mmu.c panfrost_mmu_map_fault_addr() (heap growth), panfrost_mmu_irq_handler_thread()
#                      ("Unhandled Page fault"); board DT gpu@1800000 interrupts 95/96/97; sun50i-h6-prcm-ppu.c;
#                      descriptor layouts read from Mesa 25.2.8 src/panfrost genxml/v7.xml, lib/pan_clear.c
#                      pan_pack_color(), lib/pan_desc.c, shared/pan_tiling.c (the test client and the model are one
#                      reading of them; the frontend's own frames are the independent part)
#                      rg34xxsp-gpu.c rg_gpu_run_job(): vertex, tiler and indexed-vertex jobs go to the renderer,
#                      compute, geometry and fused jobs are the ones counted as not executed
#   GPU, the frontend  the renderer's own counters on /machine/mali (rg34xxsp-gpu-decode.c): a draw call outside
#                      the modelled set is dropped whole and counted by reason, an unknown Bifrost instruction is
#                      counted and named; a pre-frame shader the renderer does not recognise (rg34xxsp-gpu-raster.c
#                      rg_frag_frame_shaders(), Mesa pan_fb_preload.c) and a depth/stencil target it cannot write
#                      (rg34xxsp-gpu-zs.c) are counted too; Mesa kmsro opens the panfrost render node for the display driver. The
#                      picture: the same rule as the normal run's panel row (720x480, >= 3 colours, >= half the
#                      panel lit: sun4i-drm scan-out as the display model shows it); how equal it is to the
#                      software-rendered picture of the normal run is reported only, no source gives a bound
#   GPU, drawing       emulator/guest/gltest.py through the image's own Mesa 25.2.8 (EGL on GBM, GLES 2): expected
#                      pixels computed in the test from the OpenGL ES 3.0.6 specification, never from a renderer:
#                      3.6.1 (coverage by pixel centre, shared edges drawn once, perspective-correct interpolation,
#                      equation 3.9), 2.9.1 (fans, strips), 3.8.7 (wrap modes), 3.8.10 (nearest, linear), 4.1.7
#                      (blending), 4.1.2 (scissor), 2.1.6.1 and the pixel transfer rules (packed texture types);
#                      Mesa bifrost_compile.c emit_if() (BRANCHZ, JUMP) and bifrost_preprocess_nir() (DISCARD);
#                      tolerances 0 to 2 as stated per test in gltest.py (16-bit float colours, sub-pixel snapping);
#                      3D state (E18 to E25, GLES 3): 2.13.1 (depth range), 4.1.5 (depth test), 4.1.4 (stencil),
#                      2.13 and ES 3.2 12.4 (primitive clipping, the clip volume), 3.6.1 (face from the sign of the
#                      area, culling), 3.6.2 (polygon offset), 3.8.10 and 3.8.11 (mipmap level selection, LOD clamp),
#                      2.18 (flat shading, provoking vertex), GLSL ES 3.00 7.1 (gl_FragCoord), 8 (precision of the
#                      built-ins), 8.8 (texelFetch); Mesa pan_desc.c translate_zs_format() (D24S8), pan_cmdstream.c
#                      panfrost_z_depth_offset(). E26: the counters rg34xxsp-gpu-zs.c, -clip.c and -raster.c keep
#                      for what those tests draw (gltest.py t_depth, t_stencil, t_clip*, t_cull, t_mipmap)
#   GPU, 3D core       the image's RetroArch (/etc/retroarch.cfg: video gl, context kms) with its mupen64plus_next core
#                      (GLideN64) on emulator/tools/n64scene.py's program, whose RDP command list enables the depth
#                      compare and update (Set Other Modes "z compare", "z update": n64brew "Reality Display Processor/Commands/
#                      Other modes"), so depth tests must pass in the model; the counters as for F2. The picture: the
#                      panel row's rule; its equality with the normal run's llvmpipe picture of the same program is
#                      reported only. RetroArch's log line "[GL] Vendor: Mesa, Renderer: ..." names the GL driver
#   GPU, shader presets the image's reduxos-ra-assets GLSL presets (the folder redux-game-settings offers; docs/settings.md)
#                      over the same program, launched as redux-run does (video_shader_enable in --appendconfig, the
#                      preset with --set-shader); the set: Knulli's default shader sets (knulli.org/configure/customization/
#                      shaders: sharp-bilinear-simple, zfast-crt, zfast-lcd, crt-pi, crt-easymode, crt-lottes-fast) and
#                      the Retro Game Corps handheld guide (lcd3x, bevel, crt-geom). RetroArch 1.22.2 gfx/drivers_shader/
#                      shader_glsl.c: "Linking GLSL program." per program, RARCH_ERR lines on failure, "Stock GLSL
#                      shaders will be used." when no preset loads. Draws: the counters as for F2. E27: GLSL ES 3.00
#                      4.5.1 (sin, cos: absolute error 2^-11 on [-pi, pi]) and Mesa bi_lower_fsincos_32()
#   card boot          u-boot tools/sunxi_egon.c + arch-sunxi/boot0.h (SPL header, AArch32 stub), dram_sun50i_h616.c
#                      (DRAM line), TF-A plat/allwinner/common/sunxi_bl31_setup.c + sunxi_common.c (BL31 lines, SoC
#                      id for SMCCC_ARCH_SOC_ID; QEMU's own PSCI has none), uboot/patches/0001 (PE6 -> device tree),
#                      u-boot boot/pxe_utils.c (extlinux), boot/fdt_support.c fdt_chosen(), TF-A sunxi_cpu_ops.c
#                      (CPU_ON/OFF), sun50i_h616/sunxi_power.c (SYSTEM_OFF through the AXP717)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BOARD_DTB=sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb

MODE=kernel; SFX=h700
if [ "${1:-}" = --card-boot ]; then MODE=card; SFX=h700-card; shift; fi
if [ "${1:-}" = --gpu ]; then MODE=gpu; SFX=h700-gpu; shift; fi
if [ "${1:-}" = --check-log ]; then
	LOG=$(readlink -f "${2:?--check-log LOG}"); P=${LOG%.log}; REPORT=/dev/null; RC=$(cat "$P.exit" 2>/dev/null || echo "?")
	case "$P" in *.h700-card) MODE=card ;; *.h700-gpu) MODE=gpu ;; esac
else
	[ -n "${1:-}" ] || { sed -n '2,45p' "$0"; exit 2; }
	IMG=$(readlink -f "$1"); [ -f "$IMG" ] || { echo "no image: $1" >&2; exit 2; }
	QEMU=${QEMU:-$HERE/out/qemu-system-aarch64}
	[ -x "$QEMU" ] || { echo "no emulator at $QEMU: run emulator/build-qemu.sh first" >&2; exit 2; }
	for t in sfdisk mcopy mtype mdir mmd mformat debugfs python3 truncate; do
		command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
	W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
	case "$IMG" in
	*.zst) command -v zstd >/dev/null || { echo "missing host tool: zstd" >&2; exit 2; }
	       zstd -q -d -o "$W/card.img" "$IMG"; P=${IMG%.img.zst}.$SFX ;;
	*)     cp --sparse=always "$IMG" "$W/card.img"; P=${IMG%.img}.$SFX ;;
	esac
	LOG=$P.log; REPORT=$P.txt; rm -f "$P".screen-*.png "$P.host.txt" "$P.exit" "$P.unimp.txt" "$P.append.txt"
	# QEMU's SD card model takes power-of-two sizes only; the extra room also exercises first-boot growth
	size=$(stat -c %s "$W/card.img"); card=$((4 << 30)); while [ "$card" -lt "$size" ]; do card=$((card * 2)); done
	truncate -s "$card" "$W/card.img"
	read -r P1 P2 < <(sfdisk -d "$W/card.img" | awk -F'start= *' '/start=/{split($2,a,",");printf "%s ", a[1]} END{print ""}')
	P2SIZE=$(sfdisk -d "$W/card.img" | awk -F'size= *' '/img2/{split($2,a,",");print a[1]}')
	FAT="$W/card.img@@$((P1 * 512))"
	conf=$(mtype -i "$FAT" ::/extlinux/extlinux.conf)
	K=$(printf '%s\n' "$conf" | awk '$1 == "linux" {print $2; exit}')
	FDTDIR=$(printf '%s\n' "$conf" | awk '$1 == "fdtdir" {print $2; exit}')
	APPEND=$(printf '%s\n' "$conf" | awk '/^[ \t]*append/{sub(/^[ \t]*append /,""); print; exit}' | sed 's/ quiet//')
	[ -n "$K" ] && [ -n "$FDTDIR" ] && [ -n "$APPEND" ] || { echo "no linux/fdtdir/append in the image's extlinux.conf" >&2; exit 1; }
	mcopy -n -i "$FAT" "::$K" "$W/vmlinuz"
	mcopy -n -i "$FAT" "::${FDTDIR%/}/allwinner/${DTB:-$BOARD_DTB}" "$W/board.dtb"
	# the test's panel file, where the owner's own file goes on a real card (docs/panel.md)
	python3 -I "$HERE/mkpanel.py" "$W/test.panel" > "$W/panel.txt"
	mmd -i "$FAT" ::/reduxos ::/reduxos/panels 2>/dev/null || mmd -i "$FAT" ::/reduxos/panels 2>/dev/null || true
	mcopy -o -i "$FAT" "$W/test.panel" "::/reduxos/panels/anbernic,rg34xx-sp-panel.panel"
	# the in-guest check, run once the system is up
	dd if="$W/card.img" of="$W/p2" bs=512 skip="$P2" count="$P2SIZE" status=none
	debugfs -w -R "write $HERE/h700-guest-check /usr/local/sbin/h700-guest-check" "$W/p2" >/dev/null 2>&1
	debugfs -w -R "sif /usr/local/sbin/h700-guest-check mode 0100755" "$W/p2" >/dev/null 2>&1
	printf '[Unit]\nDescription=virtual RG34XX-SP test\nAfter=multi-user.target\n[Service]\nType=simple\nExecStart=/usr/local/sbin/h700-guest-check\nStandardOutput=journal+console\nSyslogIdentifier=h700-guest-check\n[Install]\nWantedBy=multi-user.target\n' > "$W/h700.service"
	debugfs -w -R "write $W/h700.service /etc/systemd/system/h700-guest-check.service" "$W/p2" >/dev/null 2>&1
	debugfs -w -R "symlink /etc/systemd/system/multi-user.target.wants/h700-guest-check.service /etc/systemd/system/h700-guest-check.service" "$W/p2" >/dev/null 2>&1
	# the test's guest-side clients, and the mode word for the GPU run
	debugfs -w -R "mkdir /usr/local/lib/h700" "$W/p2" >/dev/null 2>&1
	for f in gputest.py gltest.py ve-mpeg2-client.py ve-other-codec-probe.py ve-h264-client.py h264parse.py; do
		debugfs -w -R "write $HERE/guest/$f /usr/local/lib/h700/$f" "$W/p2" >/dev/null 2>&1
	done
	if [ "$MODE" = gpu ]; then echo gpu > "$W/mode"; debugfs -w -R "write $W/mode /usr/local/lib/h700/mode" "$W/p2" >/dev/null 2>&1; fi
	# The video engine's test stream and its reference decode, made here (nothing binary is kept in the repo):
	# 7 pictures of ffmpeg's testsrc2 pattern at 176x144, one P picture per group and two B pictures between
	# references, so that no picture is deeper than 2 in the prediction chain; fixed options, one thread and
	# -bitexact, so that the same ffmpeg gives the same bytes. The reference is ffmpeg's own decode, as NV12.
	FF=${FFMPEG:-ffmpeg}; VESTREAM="ve-stream: ffmpeg=none"
	if [ "$MODE" = kernel ] && command -v "$FF" >/dev/null 2>&1; then
		VESTREAM="ve-stream: ffmpeg=$("$FF" -version 2>/dev/null | awk 'NR == 1 {print $3}') made=no"
		if "$FF" -nostdin -v error -f lavfi -i testsrc2=size=176x144:rate=25 -frames:v 7 -c:v mpeg2video -pix_fmt yuv420p \
				-g 6 -bf 2 -q:v 2 -threads 1 -flags +bitexact -fflags +bitexact -f mpeg2video "$W/ve-test.m2v" 2> "$W/ffmpeg.err" &&
		   "$FF" -nostdin -v error -flags +bitexact -threads 1 -i "$W/ve-test.m2v" -pix_fmt nv12 -f rawvideo "$W/ve-test.nv12" 2>> "$W/ffmpeg.err"; then
			debugfs -w -R "mkdir /usr/local/lib/h700/vetest" "$W/p2" >/dev/null 2>&1
			debugfs -w -R "write $W/ve-test.m2v /usr/local/lib/h700/vetest/ve-test.m2v" "$W/p2" >/dev/null 2>&1
			debugfs -w -R "write $W/ve-test.nv12 /usr/local/lib/h700/vetest/ve-test.nv12" "$W/p2" >/dev/null 2>&1
			VESTREAM="${VESTREAM% made=no} made=yes stream-bytes=$(stat -c %s "$W/ve-test.m2v") reference-pictures=$(( $(stat -c %s "$W/ve-test.nv12") / (176 * 144 * 3 / 2) )) stream-md5=$(md5sum < "$W/ve-test.m2v" | cut -c1-12)"
		else
			VESTREAM="$VESTREAM error=$(tr '\n' ' ' < "$W/ffmpeg.err" | tr -s ' ' '_' | cut -c1-120)"
		fi
	fi
	# The H.264 streams and their reference decodes, made here by emulator/tools/h264-gen-streams.sh (its header
	# lists the streams and what each covers). Exit status 3 of the generator: this ffmpeg has no libx264.
	H264STREAM="h264-streams: ffmpeg=none"
	if [ "$MODE" = kernel ] && command -v "$FF" >/dev/null 2>&1; then
		hrc=0; hout=$(FFMPEG=$FF bash "$HERE/tools/h264-gen-streams.sh" "$W/h264" "${H264_SET:-subset}" 2> "$W/h264.err") || hrc=$?
		if [ $hrc = 3 ]; then H264STREAM="h264-streams: libx264=none"
		elif [ $hrc != 0 ]; then H264STREAM="h264-streams: made=no error=$(tr '\n' ' ' < "$W/h264.err" | tr -s ' ' '_' | cut -c1-160)"
		else
			{ echo "mkdir /usr/local/lib/h700/h264test"; for f in "$W"/h264/*; do echo "write $f /usr/local/lib/h700/h264test/$(basename "$f")"; done; } > "$W/h264.cmd"
			debugfs -w -f "$W/h264.cmd" "$W/p2" > "$W/h264.dbg" 2>&1 || true
			H264STREAM="h264-streams: made=yes $(printf '%s\n' "$hout" | sed -n 's/^h264-streams: //p' | tail -1) written=$(grep -c '^Allocated inode' "$W/h264.dbg")"
		fi
	fi
	# The 3D core's test program (N64, 1 MiB), made here by emulator/tools/n64scene.py for the --gpu run and for the
	# normal run, whose software-rendered picture of it the --gpu run compares its own with
	N64PROG="n64-program: made=no"
	if [ "$MODE" != card ]; then
		if python3 -I "$HERE/tools/n64scene.py" "$W/n64test.z64" > /dev/null 2> "$W/n64.err" &&
		   [[ "$(debugfs -w -R "write $W/n64test.z64 /usr/local/lib/h700/n64test.z64" "$W/p2" 2>&1)" == *"Allocated inode"* ]]; then
			N64PROG="n64-program: made=yes bytes=$(stat -c %s "$W/n64test.z64") md5=$(md5sum < "$W/n64test.z64" | cut -c1-12)"
		else
			N64PROG="$N64PROG error=$(tr '\n' ' ' < "$W/n64.err" | tr -s ' ' '_' | cut -c1-120)"
		fi
	fi
	dd if="$W/p2" of="$W/card.img" bs=512 seek="$P2" conv=notrunc status=none; rm -f "$W/p2"
	# the card the tf2-insert step puts into the second slot: 64 MiB (the SD card model takes powers of two), one
	# FAT file system with a label and a marker file, made here; no partition table
	truncate -s 64M "$W/tf2.img"; mformat -i "$W/tf2.img" -T 131072 -v H700TF2 ::
	echo h700-tf2-test-card > "$W/tf2.txt"; mcopy -i "$W/tf2.img" "$W/tf2.txt" ::/h700-tf2.txt
	if [ "$MODE" = card ]; then
		# card boot: no -kernel, so the model's boot ROM step loads the image's SPL from the card and the image's
		# own TF-A and u-boot run; u-boot reads PE6 (low in the model), extlinux.conf and the BOOT partition itself
		BOOT=(); echo "card boot: SPL, TF-A, u-boot and extlinux entry from the image copy; default append: $(printf '%s\n' "$conf" | awk '/^[ \t]*append/{sub(/^[ \t]*append /,""); print; exit}')"
	else
		BOOT=(-kernel "$W/vmlinuz" -dtb "$W/board.dtb" -append "$APPEND")
		echo "kernel $K, dtb ${DTB:-$BOARD_DTB}; append: $APPEND"
	fi
	MACHINE=rg34xxsp,audiodev=snd; [ "$MODE" = gpu ] && MACHINE+=,gpu=on
	printf '%s\n' "$conf" | awk '/^[ \t]*append/{sub(/^[ \t]*append /,""); print; exit}' > "$P.append.txt"
	: > "$LOG"
	python3 -I "$HERE/h700ctl.py" watch "$LOG" "$W/qmp.sock" "$W/sound.wav" "$P" "$W/tf2.img" & WATCH=$!
	set +e
	timeout "${H700_TIMEOUT:-2400}" "$QEMU" -M "$MACHINE" -m 2G -display none -no-reboot \
		-audiodev "wav,id=snd,path=$W/sound.wav,out.frequency=48000" \
		"${BOOT[@]}" \
		-drive "file=$W/card.img,format=raw,if=sd,index=0" \
		-serial "file:$LOG" -qmp "unix:$W/qmp.sock,server=on,wait=off" \
		-d guest_errors,unimp -D "$W/qemu-d.log" > "$W/qemu.out" 2>&1
	RC=$?
	set -e
	echo "$RC" > "$P.exit"
	sleep 1; kill "$WATCH" 2>/dev/null || true; wait "$WATCH" 2>/dev/null || true
	cat "$W/qemu.out" >&2
	# which unmodelled registers the image touched, most frequent first (information for the model's next steps)
	sed 's/ (size.*//; s/, value.*//' "$W/qemu-d.log" 2>/dev/null | sort | uniq -c | sort -rn | head -40 > "$P.unimp.txt" || true
	# the same log, counted in full for the blocks that have a model now: none of their registers may show up
	echo "unimp usb-crypto: $(grep -cE '^(usb[0-9]*|crypto): unimplemented' "$W/qemu-d.log" 2>/dev/null)" >> "$P.host.txt"
	echo "unimp ve-gpu: video-engine=$(grep -cE '^video-engine: unimplemented' "$W/qemu-d.log" 2>/dev/null) gpu=$(grep -cE '^gpu: unimplemented' "$W/qemu-d.log" 2>/dev/null)" >> "$P.host.txt"
	[ "$MODE" != kernel ] || { echo "$VESTREAM"; echo "$H264STREAM"; } >> "$P.host.txt"
	[ "$MODE" = card ] || echo "$N64PROG" >> "$P.host.txt"
	# the GPU model's own "not modelled" lines (a dropped draw call, an unknown Bifrost instruction, a mipmap level)
	[ "$MODE" != gpu ] || echo "gpu-render-log: lines=$(grep -c '^rg34xxsp-gpu: ' "$W/qemu-d.log" 2>/dev/null) instructions=$(grep '^rg34xxsp-gpu: Bifrost instruction not modelled' "$W/qemu-d.log" 2>/dev/null | sed 's/^.*modelled: //; s/ (first.*//' | tr ' ' ':' | paste -sd, - | cut -c1-200)" >> "$P.host.txt"
	echo "log: $LOG"
fi
[ -f "$LOG" ] || { echo "no log: $LOG" >&2; exit 1; }

# h700-guest-check lines arrive on the console as "[ time] h700-guest-check[pid]: text"; keep the text only.
OUT=$(sed -n 's/^.*h700-guest-check\[[0-9]*\]: //p' "$LOG" | tr -d '\r')
HOST=$(cat "$P.host.txt" 2>/dev/null || true)
val() { printf '%s\n' "$OUT" | sed -n "s/^== $1: //p" | head -1; }
hval() { printf '%s\n' "$HOST" | sed -n "s/^$1: //p" | head -1; }
field() { printf '%s\n' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p" | head -1; }
num() { [[ "${1:-}" =~ ^-?[0-9]+$ ]]; }
set +e   # every check runs; the exit status is decided at the end
PASS=0; FAIL=0; RESULTS=
check() {   # check <name> <ok:0/1> <detail>
	if [ "$2" = 0 ]; then PASS=$((PASS + 1)); RESULTS+="| PASS | $1 | $3 |"$'\n'
	else FAIL=$((FAIL + 1)); RESULTS+="| **FAIL** | $1 | $3 |"$'\n'; fi
}
info() { RESULTS+="| info | $1 | $2 |"$'\n'; }
# The image's kernel has one start-up race that the model makes visible and cannot influence: hci_h5.c h5_open()
# arms its timer for the next jiffy, and hci_serdev.c hci_uart_register_device_priv() does
# INIT_WORK(&hu->write_work) only after open has returned. When the timer fires first, hci_uart_tx_wakeup()
# queues the work before it is set up: __queue_work() warns once and nothing is ever sent, so there is no hci0
# on that boot. A run that hit it gets "KNOWN" rows instead of FAIL rows for exactly the two checks it explains
# (the kernel-warning check, when that warning is the only flagged line, and the Bluetooth link check), and
# the heading counts them. H700_STRICT=1 makes them failures. Remove this once the kernel is fixed.
KNOWN=0
H5RACE=1; [ "$(printf '%s\n' "$OUT" | sed -n 's/^== bt-probe: .*hci0=\([a-z]*\).*/\1/p' | head -1)" = absent ] &&
	printf '%s\n' "$OUT" | grep -q '^== dmesg-line: .*WARNING: kernel/workqueue.c.*__queue_work' && H5RACE=0
known() {   # known <name> <ok:0/1> <detail>: like check, but a failure the race above explains is a KNOWN row
	if [ "$2" != 0 ] && [ "$H5RACE" = 0 ] && [ "${H700_STRICT:-0}" != 1 ]; then
		KNOWN=$((KNOWN + 1)); RESULTS+="| KNOWN | $1 | image kernel race in the Bluetooth UART probe (hci_h5.c timer before hci_serdev.c INIT_WORK); $3 |"$'\n'
	else check "$1" "$2" "$3"; fi
}
# check_if <part of the image this needs: 0 = there> <name> <ok> <detail>: a check, or an info row when the image
# has no such tool, driver or service (the two images differ, as their frontends do)
# shader_rows <gpu|llvmpipe>: the RetroArch shader presets drawn over the 3D core's program (h700-guest-check
# shader_runs; tags sh1, sh2, ...). S1: every preset loaded and linked with no GLSL error; with the GPU model, S2: every
# preset's draws ran whole (as F2), and S3 (information): each picture against the normal run's.
shader_rows() {
	local set n i pre sr ok=0 d= d2= d3= r2=0 k x tag
	set=$(val shader-set); n=$(field "$set" n)
	if ! num "$n" || [ "$n" = 0 ]; then info "S shader presets" "not run: ${set:-no shader-set line} ($(val sh1-setup))"; return; fi
	for i in $(seq 1 "$n"); do
		tag=sh$i; pre=$(field "$(val $tag-setup)" preset); sr=$(val $tag-shader)
		[ "$(field "$(val $tag-run)" running)" = yes ] && num "$(field "$sr" links)" && [ "$(field "$sr" links)" -gt 0 ] &&
			[ "$(field "$sr" errors)" = 0 ] && [ "$(field "$sr" stock-only)" = 0 ] || { ok=1; d+="${pre:-$tag} FAILED ($(val $tag-run | cut -c1-60); ${sr:-no shader line}; $(val $tag-shader-line | cut -c1-120)); "; }
		d+="${pre##*/} links=$(field "$sr" links); "
		[ "$1" = gpu ] || continue
		x=$(rose ${tag}a $tag draws-executed); d2+="${pre##*/}: draws +$x"
		num "$x" && [ "$x" -gt 0 ] || r2=1
		for k in draws-dropped-opcode draws-dropped-shader draws-dropped-mode draws-dropped-format draws-dropped-state draws-dropped-limit frames-geometry-dropped frames-render-fallback frame-shaders-unknown; do
			x=$(rose ${tag}a $tag "$k"); [ "$x" = 0 ] || { r2=1; d2+=" ${k#draws-}+$x"; }
		done
		d2+=" frames +$(field "$(hval "frames $tag")" rendered); "
		sm=$(hval "same $tag gpu-off"); px=$(field "$sm" pixels)
		if num "$px" && [ "$px" -gt 0 ]; then
			d3+="${pre##*/} $(awk -v a="$(field "$sm" equal)" -v w="$(field "$sm" within2)" -v b="$px" 'BEGIN{printf "%.2f%% equal, %.2f%% within 2", a * 100 / b, w * 100 / b}'); "
		else d3+="${pre##*/} not compared (${sm:-no note}); "; fi
	done
	check "S1 RetroArch's shader presets (reduxos-ra-assets) load over the 3D core with $1: each preset's programs linked, no GLSL error, no fall-back to the stock shader" $ok "${d% }"
	[ "$1" = gpu ] || return 0
	d2+="unknown-opcode-list over the run (E16's intended drop included): $(hp sh$n unknown-opcode-list); last-drop=$(hp sh$n last-drop)"
	check "S2 each preset's draw calls run whole in the GPU model: draws executed, none dropped (opcode, shader, mode, format, state, limit), no frame without its geometry, none left to the clear path or with an unknown pre-frame shader" $r2 "$d2"
	info "S3 each preset's picture against the normal run's software-rendered one (llvmpipe; reported only, as G3)" "${d3% }"
}
check_if() {
	if [ "$1" = 0 ]; then check "$2" "$3" "$4"
	else case "$4" in "not run:"*) info "$2" "$4" ;; *) info "$2" "not in this image: $4" ;; esac; fi
}
has() { [[ " $1 " == *" $2 "* ]]; }     # has <facts> <word>
lacks() { ! printf '%s\n' "$1" | tr ' ' '\n' | grep -qE '=(absent|nodriver|none)$'; }   # 0 = nothing is missing

if [ "$MODE" = card ]; then
# --- card boot: the stages, from the console log and the short guest report ---
CL=$(tr -d '\r' < "$LOG")
cl() { printf '%s\n' "$CL" | grep -aE -m1 "$1"; }
spl=$(cl '^U-Boot SPL '); [ -n "$spl" ]
check "boot ROM step: the SPL on the card was accepted (eGON header, checksum) and ran" $? "${spl:-no SPL banner}"
dr=$(cl '^DRAM: [0-9]+ MiB'); [ "$dr" = "DRAM: 2048 MiB" ]
check "SPL: DRAM set-up ended and found the machine's 2 GiB (the model's size probe answers, not a real chip)" $? "${dr:-no DRAM line}"
b1=$(cl 'BL31: v'); b2=$(cl 'BL31: Detected Allwinner H616 SoC \(1823\)'); [ -n "$b1" ] && [ -n "$b2" ]
check "TF-A BL31 started and found the H616" $? "${b1#NOTICE:  }; ${b2#NOTICE:  }"
ub=$(cl '^U-Boot [0-9]'); pe=$(cl '^RG34XX-SP: panel ID PE6=')
[ -n "$ub" ] && [ "$pe" = "RG34XX-SP: panel ID PE6=0, fdtfile=allwinner/$BOARD_DTB" ] && [ -n "$(cl "^Retrieving file: .*/allwinner/$BOARD_DTB")" ]
check "u-boot chose the device tree by the panel ID pad (PE6 low in the model) and loaded it" $? "${ub:-no u-boot banner}; ${pe:-no panel ID line}"
want=$(cat "$P.append.txt" 2>/dev/null); ap=$(cl '^append: '); ch=$(cl '^Enter choice: ')
[ -n "$(cl '^Retrieving file: /extlinux/extlinux.conf')" ] && [ -n "$want" ] && [ "$ap" = "append: $want" ] && [ -n "$(cl '^Starting kernel \.\.\.')" ]
check "u-boot took the default entry of the image's extlinux.conf and started the kernel" $? "${ch:-no menu choice}; ${ap:-no append line}"
printf '%s\n' "$OUT" | grep -qx '== GCBEGIN' && printf '%s\n' "$OUT" | grep -qx '== GCEND'; st=$(val state)
r=$?; [ "$r" = 0 ] && [[ "$st" == running* ]] && [ "$(field "$st" failed)" = "" ] && [ "$(val model)" = "Anbernic RG34XX-SP" ]
check "the kernel that u-boot started reached multi-user, no failed unit" $? "kernel $(val kernel), ${st:-no state}, model $(val model)"
ps=$(val bootchain-psci); sc=$(field "$ps" smccc)
[ "$(field "$ps" version)" = 1.1 ] && [ "$(field "$ps" method)" = smc ] && [ "$(field "$ps" soc-id)" = jep106:091e:1823 ] && [ -n "$sc" ] && [ "$sc" != 1.0 ]
check "PSCI is the firmware's: Linux got the Allwinner H616 SoC id from it (QEMU's own PSCI has no SoC id and SMCCC 1.0)" $? "${ps:-none}"
cp=$(val bootchain-cpus); [ "$(field "$cp" online)" = 0-3 ] && [ "$(field "$cp" secondaries-booted)" = 3 ]
check "all four cores online, three started by CPU_ON through BL31 and the CPU configuration model" $? "${cp:-none}"
bu=$(val bootchain-uboot); cm=$(val bootchain-cmdline)
[ -n "$(field "$bu" version)" ] && [ "$(field "$bu" version)" != none ] && [ "$(field "$bu" dt-panel)" = yes ] && [ "$(field "$bu" dt-memory-reg)" = 00000000400000000000000080000000 ] && [ -n "$want" ] && [ "$cm" = "$want" ]
check "what u-boot handed over: its version in /chosen, the panel tree, 2 GiB at 0x40000000, the entry's kernel arguments" $? "${bu:-none}; cmdline: ${cm:-none}"
hp=$(val bootchain-hotplug); [ "$hp" = "cpu3-after-off=0 cpu3-after-on=1 killed=1 online=0-3" ]
check "CPU_OFF and CPU_ON again through the firmware (core 3 off, killed, back on)" $? "${hp:-none}"
bad=$(val dmesg-bad); [ "$bad" = 0 ] && ! grep -aqE 'Kernel panic|Unable to handle kernel|Internal error: Oops' "$LOG"
check "no kernel warning, oops, BUG or panic" $? "${bad:-?} flagged lines"
grep -aq 'reboot: Power down' "$LOG" && ! printf '%s\n' "$OUT" | grep -q '^== power-key: no power-off' && [ "$RC" = 0 ]
check "power key powers the system off cleanly: PSCI SYSTEM_OFF in BL31, which switches the AXP717 model off" $? "emulator exit status $RC"
info "not repeated here" "the hardware checks of the normal run (emulator/h700-test.sh IMAGE); u-boot wrote uboot.env to the copy"
elif [ "$MODE" = gpu ]; then
# --- GPU run: -M rg34xxsp,gpu=on. Rows B (driver side), F (what the frontend draws), C (job path), E (drawing through the
# image's Mesa), D (error paths, last). The model's counters are read at four points: menu (the frontend is up and
# held), after (the job tests), gl (the drawing tests), end (the error paths).
hp() { field "$(hval "mali-$1")" "$2"; }                       # hp <menu|after|gl|end> <property>
rose() { local a b; a=$(hp "$1" "$3"); b=$(hp "$2" "$3"); num "$a" && num "$b" && echo $((b - a)) || echo "?"; }   # rose <from> <to> <property>
gl() { [[ "$(val "gpu-$2")" == $3 ]]; check "$1" $? "$(val "gpu-$2" | grep . || echo "no gpu-$2 line")"; }     # gl <name> <key> <pattern>
printf '%s\n' "$OUT" | grep -qx '== GCBEGIN' && printf '%s\n' "$OUT" | grep -qx '== GCEND'; st=$(val state)
r=$?; [ "$r" = 0 ] && [[ "$st" == running* ]] && [ "$(field "$st" failed)" = "" ] && [ "$(val model)" = "Anbernic RG34XX-SP" ]
check "the image's own kernel booted to multi-user with the GPU model on, no failed unit" $? "kernel $(val kernel), ${st:-no state}, model $(val model)"
gm=$(hval gpu-machine); [ "$(field "$gm" gpu)" = true ] && [ "$(field "$gm" mali)" = present ]
check "the machine has the GPU model (machine property gpu is true, /machine/mali is there)" $? "${gm:-none}"
gd=$(val gpu-driver); gh=$(field "$gd" have); { [ -z "$gd" ] || { [ "$gh" != nodriver ] && [ "$gh" != absent ]; }; }; there=$?
if [ $there != 0 ]; then
	info "GPU: driver side, frontend, job path, drawing, error paths" "not in this image: the panfrost driver ($gh)"
else
[ "$(field "$gd" bound)" = panfrost ] && [ -z "$(field "$gd" probe-error)" ]
check "B1 panfrost is bound, no probe error" $? "${gd:-none}"
gl "B2 the driver names the GPU from the model's ID register (mali-g31: product 0x7003 under the driver's mask; the other ID bits are the model's inferred constant)" id "mali-g31 id 0x7093 major 0x0 minor 0x0 status 0x0"
gl "B3 the feature registers were read (the model's inferred constants: this shows the read path, not what a real G31 holds)" features "L2:0x07110206 Shader:0x00000000 Tiler:0x00000209 Mem:0x1 MMU:0x00002821 AS:0xff JS:0x7 shader_present=0x3 l2_present=0x1"
gn=$(val gpu-node); rt=$(field "$gn" runtime); dm=$(field "$gn" domain)
[[ "$(field "$gn" render)" == renderD* ]] && [[ "$gn" == *"debugfs=panfrost dev=1800000.gpu"* ]] && { [ "$rt" = active ] || [ "$rt" = suspended ]; } && { [ "$dm" = on ] || [ "$dm" = off-0 ]; }
check "B4 render node, debugfs entry, runtime power state and the GPU power domain" $? "${gn:-none}"
gi=$(val gpu-irqs); ga=$(val gpu-irqs-after); gj=$(field "$ga" panfrost-job)
[[ "$gi" == *panfrost-job=* ]] && [[ "$gi" == *panfrost-mmu=* ]] && [[ "$gi" == *panfrost-gpu=* ]] && num "$gj" && [ "$gj" -gt 0 ]
check "B5 the job, MMU and GPU interrupts are requested, and the job interrupt has fired after the job tests" $? "at start: ${gi:-none}; after the jobs: ${ga:-none}"
gp=$(val gpu-params)
has "$gp" prod_id=0x7093 && has "$gp" shader_present=0x3 && has "$gp" as_present=0xff && has "$gp" js_present=0x7 && has "$gp" mmu_features=0x2821 && has "$gp" afbc_features=0x1
check "B6 user space gets the same values through the driver's parameter ioctl (afbc_features=1: the model declares AFBC absent, it has no AFBC coder)" $? "$(printf '%s' "${gp:-none}" | cut -c1-420)"
gc=$(val gpu-client); fd=$(field "$gc" render-node-fds); fr=$(hp menu frames-rendered); fm=$(hp menu frames); sh=$(hval 'shot gpumenu')
{ [ -z "$gc" ] || [ "$(field "$gc" name)" != none ]; }; fe=$?
num "$fd" && [ "$fd" -gt 0 ] && num "$fr" && [ "$fr" -gt 0 ]
r=$?; d="${gc:-none}; model: frames=${fm:-?} frames-rendered=${fr:-?}"; [ $fe = 0 ] || d="a running frontend"
check_if $fe "F1 with a GPU the frontend renders through it: it holds the render node, and the model has rendered frames for it" $r "$d"
dr=0; dl=; for k in opcode shader mode format state limit; do x=$(hp menu "draws-dropped-$k"); dl+="$k=${x:-?} "; [ "$x" = 0 ] || dr=1; done
de=$(hp menu draws-executed); td=$(hp menu triangles-drawn)
[ $dr = 0 ] && [ "$(hp menu unknown-opcodes)" = 0 ] && [ "$(hp menu frames-preload-dropped)" = 0 ] && [ "$(hp menu frames-render-fallback)" = 0 ] && [ "$(hp menu frame-shaders-unknown)" = 0 ] && [ "$(hp menu zs-unsupported)" = 0 ] && num "$td" && [ "$td" -gt 0 ] && num "$de" && [ "$de" -gt 0 ]
r=$?; d="draws-executed=${de:-?} triangles-drawn=${td:-?}; dropped: ${dl}unknown-opcodes=$(hp menu unknown-opcodes) frames-preload-dropped=$(hp menu frames-preload-dropped) frames-render-fallback=$(hp menu frames-render-fallback) frame-shaders-unknown=$(hp menu frame-shaders-unknown) zs-unsupported=$(hp menu zs-unsupported); also: draws-kept-lost=$(hp menu draws-kept-lost) frames-geometry-dropped=$(hp menu frames-geometry-dropped) triangles-culled=$(hp menu triangles-culled) lane-ops-approx=$(hp menu lane-ops-approx) approx-lod=$(hp menu approx-lod) last-drop=$(hp menu last-drop)"; [ $fe = 0 ] || d="a running frontend"
check_if $fe "F2 the frontend's draw calls are executed and none is dropped: no unknown instruction, no draw outside the modelled set, no frame left to the clear path, no pre-frame shader the model does not recognise, no depth/stencil target it cannot write, triangles drawn" $r "$d"
ncol=$(field "$sh" colours); lit=$(field "$sh" lit); lit=${lit%\%}
[[ "$sh" == screen=720x480* ]] && num "$ncol" && [ "$ncol" -ge 3 ] && num "$lit" && [ "$lit" -ge 50 ]
r=$?; d="${sh:-no screenshot}; frontend $(field "$gc" name)"; [ $fe = 0 ] || d="a running frontend"
check_if $fe "F3 frontend picture with gpu=on, by the rule of the normal run's panel row (720x480, ≥3 colours, ≥50% lit); here the model's renderer drew it" $r "$d"
sm=$(hval 'same gpumenu gpu-off-menu'); px=$(field "$sm" pixels); eq=$(field "$sm" equal); w2=$(field "$sm" within2)
if [ $fe != 0 ]; then :
elif num "$px" && num "$eq" && num "$w2" && [ "$px" -gt 0 ]; then
	info "F3 the same picture against the normal run's software-rendered one (gpu=off, $(basename "${P%-gpu}").screen-menu.png)" "$eq of $px pixels equal ($(awk -v a="$eq" -v b="$px" 'BEGIN{printf "%.2f", a * 100 / b}') %), $w2 within 2 per channel ($(awk -v a="$w2" -v b="$px" 'BEGIN{printf "%.2f", a * 100 / b}') %). Reported only: the two runs are different boots (the clock in the picture, what the frontend had selected) and no source gives a bound; look at both pictures when the number is low"
else
	info "F3 the same picture against the normal run's software-rendered one (gpu=off)" "not compared: ${sm:-no note} (run emulator/h700-test.sh on the same image first; its $(basename "${P%-gpu}").screen-menu.png is the other picture)"
fi
[ $fe != 0 ] || info "F host time per frame in the model's renderer" "last $(hp menu frame-ms-last) ms, longest $(hp menu frame-ms-max) ms over $(hp menu frames-rendered) frames of $(field "$gc" name) (one interpreted fragment thread per pixel; depends on the host)"
if [ -n "$(val gpu-jobs)" ]; then check "C, D the job tests ran" 1 "$(val gpu-jobs)"; else
gl "C1 a chain of three null jobs is walked to its end, each job marked done" null "ok status=\[1, 1, 1\]*"
gl "C2 write-value jobs: a 32-bit and a 64-bit immediate land, the cycle counter is not zero" write-value "ok imm32=0x55555555abcd9988 imm64=0x123456789abcdef cycles=[1-9]*"
gl "C3 fragment job, linear target: 80x48 pixels of the clear colour in the target's byte order, nothing past the last row" frag-linear "ok first=c0402080 last=c0402080 after=11111111 pixels=3840"
gl "C4 fragment job, RGBA swizzle" frag-rgba "ok first=2040c080"
gl "C5 fragment job, tiled (u-interleaved) target: 15 blocks of 256 pixels" frag-tiled "ok pixels=3840 *"
gl "C6 fragment job with tile bounds: only the tiles inside are written" frag-partial "ok pixels=512 *"
gl "C7 fragment job without clean-pixel write: the target stays untouched" frag-noclean "ok target untouched=True"
ru=$(rose menu after rt-unsupported); [[ "$(val gpu-frag-unsupported)" == "ok target untouched=True" ]] && [ "$ru" = 1 ]
check "C8 a target format the model does not write is left untouched and counted" $? "$(val gpu-frag-unsupported); rt-unsupported rose by $ru"
gl "C9 two chains per slot: 12 queued chains all finish" queue "ok chains=12 done=12"
mf=$(rose menu after mmu-faults); [[ "$(val gpu-heap)" == "ok status=1" ]] && [ "$mf" = 1 ]
check "C10 heap growth: a page fault in a growable buffer is mapped by the driver and the chain goes on" $? "$(val gpu-heap); mmu-faults rose by $mf"
ge=$(val gpu-errors-after-jobs); [ "$ge" = 0 ]
check "C11 none of that left a driver error line" $? "${ge:-?} fault, timeout or error lines of the GPU in the kernel log after the job tests"
dn=$(( $(rose menu after js0-done) + $(rose menu after js1-done) )) 2>/dev/null; fl=$(( $(rose menu after js0-faulted) + $(rose menu after js1-faulted) + $(rose menu after js2-faulted) )) 2>/dev/null
ne=$(hp after jobs-not-executed); sm=0; for t in compute geometry fused; do x=$(hp after "jobs-$t"); num "$x" && sm=$((sm + x)); done
num "$dn" && [ "$dn" -ge 20 ] && [ "$fl" = 0 ] && num "$ne" && [ "$ne" = "$sm" ]
check "C12 the model's counters agree: at least 20 chains done on slots 0 and 1 during the job tests, none faulted, and the only jobs it did not execute are of the kinds the renderer does not run (compute, geometry, fused; vertex, tiler and indexed-vertex jobs go to the renderer)" $? "chains done +$dn, faulted +$fl; jobs-not-executed=$ne, compute+geometry+fused=$sm; vertex=$(hp after jobs-vertex) tiler=$(hp after jobs-tiler) indexed-vertex=$(hp after jobs-indexed-vertex)"
# E: drawing through the image's own Mesa (gltest.py; expected pixels computed in the test from the specification)
if [ -z "$(val gl-info)" ]; then check "E the drawing tests ran" 1 "$(val gl-draws | grep . || echo "no gl-info line")"; else
ge() { local k r=0 d=; for k in $2; do [[ "$(val "gl-$k")" == $3 ]] || r=1; d+="${d:+; }$k: $(val "gl-$k" | grep . || echo none)"; done; check "$1" $r "$d"; }   # ge <name> <keys> <pattern>
ge "E1 the test draws through the image's Mesa on the model (EGL on GBM, GLES 2 and 3, panfrost)" info '*renderer="Mali-G31 (Panfrost)"*'
ge "E2 a flat triangle covers exactly the pixels whose centres are inside (ES 3.0.6 section 3.6.1)" flat "ok * wrong=0 *"
ge "E3 a triangle fan and a triangle strip form the triangles of section 2.9.1" "fan strip" "ok * wrong=0"
ge "E4 fill rule: a shared edge through pixel centres is drawn exactly once (section 3.6.1)" edges "ok * wrong=0 * covered=64 (want 64) other-values=0"
ge "E5 smooth colour: linear interpolation with all w equal (equation 3.9; tolerance 1)" smooth "ok * wrong=0 *"
ge "E6 perspective-correct interpolation (equation 3.9; tolerance 2; the centre is the perspective value, not the linear one)" persp "ok * wrong=0 *"
ge "E7 nearest texture filtering (section 3.8.10)" texnearest "ok * wrong=0"
ge "E8 linear texture filtering (section 3.8.10; tolerance 2)" texlinear "ok * wrong=0 *"
ge "E9 repeat wrap mode (section 3.8.7)" texrepeat "ok * wrong=0"
ge "E10 blending with SRC_ALPHA, ONE_MINUS_SRC_ALPHA (section 4.1.7; tolerance 1)" blend "ok * wrong=0 *"
ge "E11 scissor test (section 4.1.2)" scissor "ok * wrong=0"
ge "E12 a mediump shader (16-bit float registers) gives the same picture as E2" mediump "ok * wrong=0 *"
ge "E13 packed texture formats: RGBA4444, RGB565 (tolerance 1), luminance-alpha" "tex4444 tex565 texla" "ok * wrong=0*"
ge "E14 control flow in a fragment shader (BRANCHZ, JUMP; tolerance 1)" branch "ok * wrong=0 *"
ge "E15 discard in a fragment shader" discard "ok * wrong=0"
wh=$(val gl-whole); od=$(rose after gl draws-dropped-opcode); ul=$(hp gl unknown-opcode-list)
case "$wh" in
"ok drawn "*) r=0 ;;
"ok dropped-whole "*"untouched=4096") [ "$od" = 1 ] && [ -n "$ul" ] && [ "$ul" != - ]; r=$? ;;
*) r=1 ;;
esac
check "E16 nothing is half-drawn: a shader with an instruction the model lacks (floor, bitCount) is drawn completely or dropped whole, and a drop is counted and names the instruction" $r "${wh:-none}; model: draws-dropped-opcode rose by $od, unknown-opcode-list=${ul:-?}; other drops during the drawing tests: shader +$(rose after gl draws-dropped-shader) mode +$(rose after gl draws-dropped-mode) format +$(rose after gl draws-dropped-format) state +$(rose after gl draws-dropped-state) limit +$(rose after gl draws-dropped-limit); emulator log: $(hval gpu-render-log)"
ed=$(val gpu-errors-after-draws); [ "$ed" = 0 ]
check "E17 the drawing tests left no driver error line" $? "${ed:-?} fault, timeout or error lines of the GPU in the kernel log after the drawing tests"
ge "E18 depth test on D16 and D24S8 targets, and a draw with the depth write mask off leaves the depth buffer alone (sections 4.1.5, 2.13.1)" "depth depth24s8 depthmask" "ok * wrong=0*"
ge "E19 stencil test and operations: REPLACE, then an EQUAL test masks the second draw (section 4.1.4)" stencil "ok * wrong=0*"
ge "E20 clipping: triangles crossing the near and far planes, behind the eye (w < 0) and the sides are cut, not dropped or wrapped (section 2.13, tolerance 2)" "clip-nearfar clip-w clip-side" "ok * wrong=0 *"
ge "E21 face culling: front and back faces, clockwise and counter-clockwise (section 3.6.1)" cull "ok * wrong=0 *"
ge "E22 polygon offset: factor and units decide which of two coplanar draws wins (section 3.6.2)" polyoffset "ok * wrong=0 *"
ge "E23 mipmaps: nearest-mipmap, trilinear and the maximum-LOD clamp (sections 3.8.10, 3.8.11)" mipmap "ok * wrong=0 *"
ge "E24 flat varyings take the provoking (last) vertex, gl_FragCoord is the pixel centre and depth (tolerance 1)" "flatvary fragcoord" "ok * wrong=0*"
ge "E27 sin and cos (FSIN_TABLE, FCOS_TABLE and Mesa's Taylor step), inversesqrt (FRSQ) and a mediump max (tolerance 1)" trig "ok * wrong=0*"
ge "E25 the instructions the 3D core's shaders need: f16/f32 arithmetic, exp2/log2, rounding and integer operations (tolerance 2), integer vertex attributes, texelFetch" "alu intattr texfetch" "ok * wrong=0*"
r=0; d=; for k in depth-tests-passed depth-tests-failed stencil-tests-passed stencil-tests-failed primitives-clipped triangles-culled mip-samples-level1; do x=$(rose after gl "$k"); d+="$k +$x, "; num "$x" && [ "$x" -gt 0 ] || r=1; done
for k in zs-unsupported frame-shaders-unknown; do x=$(rose after gl "$k"); d+="$k +$x, "; [ "$x" = 0 ] || r=1; done
check "E26 the model's own counters saw what E18 to E23 drew: depth and stencil tests that passed and failed, clipped primitives, culled triangles, samples from mip level 1, and no depth/stencil target or pre-frame shader it could not handle" $r "${d}lane-ops-approx +$(rose after gl lane-ops-approx), approx-lod +$(rose after gl approx-lod), mip-level-max=$(hp gl mip-level-max)"
fi
# D: the error paths, and the kernel lines they must leave (h700-guest-check reports every line of level warning
# or worse from the start of D). Each expected line is taken off the list; nothing may be left.
KM=$(printf '%s\n' "$OUT" | sed -n 's/^== gpu-kmsg: //p')
km() { printf '%s\n' "$KM" | grep -cE "$1"; }
PF='^panfrost 1800000\.gpu: Unhandled Page fault in AS0 at VA 0x000000007F000000$'
JF1='^panfrost 1800000\.gpu: js fault, js=1, status=DATA_INVALID_FAULT, head=0x7f000000, tail=0x7f000000$'
JF2='^panfrost 1800000\.gpu: js fault, js=1, status=JOB_CONFIG_FAULT, head=0x[0-9a-f]+, tail=0x[0-9a-f]+$'
TO='^panfrost 1800000\.gpu: gpu sched timeout, js=1, config=0x[0-9a-f]+, status=0x8, head=0x[0-9a-f]+, tail=0x[0-9a-f]+, sched_job=[0-9a-f(){}x]+$'
PFC='^(Reason: TODO|raw fault status: 0x[0-9A-F]+|decoded fault status: SLAVE FAULT|exception type 0xC1: TRANSLATION_FAULT_1|access type 0x2: READ|source id 0x[0-9A-F]+)$'
[[ "$(val gpu-d1-fault)" == "ok first-job-status=1 "* ]] && [[ "$(val gpu-d1-null)" == ok* ]] && [ "$(km "$PF")" = 1 ] && [ "$(km '^exception type 0xC1: TRANSLATION_FAULT_1$')" = 1 ] && [ "$(km '^access type 0x2: READ$')" = 1 ] && [ "$(km "$JF1")" = 1 ] && [ "$(rose gl end mmu-faults)" = 1 ]
check "D1 a job at an address nothing is mapped at: the driver reports the page fault and the failed job, and a null job runs afterwards" $? "$(val gpu-d1-fault | cut -c1-60); then null: $(val gpu-d1-null | cut -c1-30); kernel: $(printf '%s\n' "$KM" | grep -E 'Unhandled Page fault|DATA_INVALID_FAULT' | paste -sd';' - | cut -c1-240)"
[[ "$(val gpu-d2-badtype)" == ok* ]] && [[ "$(val gpu-d2-null)" == ok* ]] && [ "$(km "$JF2")" = 1 ]
check "D2 a job of an unknown type: the driver reports the job fault, and a null job runs afterwards" $? "$(val gpu-d2-badtype | cut -c1-30); then null: $(val gpu-d2-null | cut -c1-30); kernel: $(printf '%s\n' "$KM" | grep -E 'JOB_CONFIG_FAULT' | cut -c1-160)"
hs=$(val gpu-d3-hang); [[ "$hs" == "ok seconds="* ]] && [[ "$(val gpu-d3-null)" == ok* ]] && [ "$(km "$TO")" = 1 ] && [ "$(rose gl end jobs-hung)" = 1 ] && [ "$(rose gl end js1-stopped)" -ge 1 ] 2>/dev/null && [ "$(rose gl end resets)" -ge 1 ] 2>/dev/null
check "D3 a chain the model never finishes (host test property): the driver's 500 ms timeout stops it and resets the GPU, and a null job runs afterwards" $? "$(printf '%s' "$hs" | cut -c1-40); then null: $(val gpu-d3-null | cut -c1-30); model: jobs-hung +$(rose gl end jobs-hung), js1-stopped +$(rose gl end js1-stopped), resets +$(rose gl end resets); kernel: $(printf '%s\n' "$KM" | grep -E 'gpu sched timeout' | cut -c1-150)"
left=$(printf '%s\n' "$KM" | grep -vE "$PF|$JF1|$JF2|$TO|$PFC" | grep -c .); nk=$(val gpu-kmsg-lines)
[ "$left" = 0 ] && [ "$nk" = 10 ] && [ "$(printf '%s\n' "$KM" | grep -c .)" = 10 ] && [ "$(km "$PFC")" = 6 ]
check "D the error paths left exactly their own kernel lines of level warning or worse (the page fault report of 7 lines, two job faults, one timeout) and no other" $? "$nk lines, $left not expected$([ "$left" = 0 ] || echo ": $(printf '%s\n' "$KM" | grep -vE "$PF|$JF1|$JF2|$TO|$PFC" | head -3 | paste -sd';' - | cut -c1-300)")"
# G: the 3D core (h700-guest-check n64_run): the image's RetroArch with mupen64plus_next on the test's N64 program
ns=$(val n64-setup); nr=$(val n64-run); nf=$(field "$(hval 'frames n64')" rendered)
[ -n "$ns" ] && lacks "$ns"; there=$?; [ -n "$ns" ] || there=0
rn=$(field "$nr" render-node-fds); [ "$(field "$nr" running)" = yes ] && num "$rn" && [ "$rn" -gt 0 ] && [ "$(field "$nr" renderer)" = "Mali-G31_(Panfrost)" ] && num "$nf" && [ "$nf" -gt 0 ]
r=$?; d="${nr:-no n64-run line (${ns:-no n64-setup line})}; frames rendered by the model while it ran: ${nf:-?}; $(hval n64-program)"; [ $there = 0 ] || d="$ns"
check_if $there "G1 the image's RetroArch runs the 3D core (mupen64plus_next, GLideN64 on GLES 3) on the test's N64 program through the GPU: it holds the render node, Mesa names the Mali-G31, the model renders its frames" $r "$d"
r=0; d=; for k in draws-executed triangles-drawn depth-tests-passed; do x=$(rose n64a n64 "$k"); d+="$k +$x "; num "$x" && [ "$x" -gt 0 ] || r=1; done
d+="; must stay: "; for k in draws-dropped-opcode draws-dropped-shader draws-dropped-mode draws-dropped-format draws-dropped-state draws-dropped-limit unknown-opcodes frames-render-fallback frame-shaders-unknown zs-unsupported; do x=$(rose n64a n64 "$k"); d+="${k#draws-} +$x "; [ "$x" = 0 ] || r=1; done
d+="; also: frame-shaders-recognised +$(rose n64a n64 frame-shaders-recognised) frames-preload-dropped +$(rose n64a n64 frames-preload-dropped) lane-ops-approx +$(rose n64a n64 lane-ops-approx) approx-lod +$(rose n64a n64 approx-lod) primitives-clipped +$(rose n64a n64 primitives-clipped); over the whole run (E16's intended drop included): unknown-opcode-list=$(hp n64 unknown-opcode-list) last-drop=$(hp n64 last-drop)"
check_if $there "G2 the 3D core's frames are drawn whole: draw calls executed, triangles drawn with the depth test (the program's scene is depth-buffered), no draw dropped, no unknown instruction, no frame left to the clear path, no unrecognised pre-frame shader, no depth/stencil target the model cannot write" $r "$d"
sh=$(hval 'shot n64'); ncol=$(field "$sh" colours); lit=$(field "$sh" lit); lit=${lit%\%}
[[ "$sh" == screen=720x480* ]] && num "$ncol" && [ "$ncol" -ge 3 ] && num "$lit" && [ "$lit" -ge 50 ]
check_if $there "G3 the 3D core's picture with gpu=on, by the rule of the normal run's panel row (720x480, ≥3 colours, ≥50% lit)" $? "${sh:-no screenshot}"
sm=$(hval 'same n64 gpu-off'); px=$(field "$sm" pixels); eq=$(field "$sm" equal); w2=$(field "$sm" within2)
if [ $there != 0 ]; then :
elif num "$px" && num "$eq" && num "$w2" && [ "$px" -gt 0 ]; then
	info "G3 the same picture against the normal run's software-rendered one (gpu=off, llvmpipe; $(basename "${P%-gpu}").screen-n64.png)" "$eq of $px pixels equal ($(awk -v a="$eq" -v b="$px" 'BEGIN{printf "%.3f", a * 100 / b}') %), $w2 within 2 per channel ($(awk -v a="$w2" -v b="$px" 'BEGIN{printf "%.3f", a * 100 / b}') %). Reported only: no source gives a bound for two renderers (ES 3.0.6 allows differences in rasterisation and LOD); look at both pictures when the number is low"
else
	info "G3 the same picture against the normal run's software-rendered one (gpu=off)" "not compared: ${sm:-no note} (run emulator/h700-test.sh on the same image first; its $(basename "${P%-gpu}").screen-n64.png is the other picture)"
fi
[ $there != 0 ] || info "G host time per frame in the model's renderer, and the driver's job timeout during the 3D core" "frames rendered in the 50 s: ${nf:-?}; last $(hp n64 frame-ms-last) ms, longest of the whole run $(hp n64 frame-ms-max) ms ($(hp n64 frame-ms-max-what | tr '_' ' ')); $(val n64-kmsg) (panfrost's JOB_TIMEOUT_MS is 500; a frame the model takes longer for can end in \"gpu sched timeout\": seen 0 to 2 times per run before, cause not found)"
fi
shader_rows gpu
fi
bad=$(val dmesg-bad); [ "$bad" = 0 ] && ! grep -aqE 'Kernel panic|Unable to handle kernel|Internal error: Oops' "$LOG"
r=$?; kc=check; nl=$(printf '%s\n' "$OUT" | grep -c '^== dmesg-line: ')
[ "$nl" = 1 ] && [ "$bad" = 2 ] && ! grep -aqE 'Kernel panic|Unable to handle kernel|Internal error: Oops' "$LOG" && kc=known
$kc "no kernel warning, oops, BUG or panic" $r "${bad:-?} flagged lines $(printf '%s\n' "$OUT" | sed -n 's/^== dmesg-line: //p' | head -2 | paste -sd';' - | cut -c1-200)"
na=$(printf '%s\n' "$OUT" | sed -n 's/^== no-answer: //p' | paste -sd';' -); hf=$(printf '%s\n' "$HOST" | grep -E '^(FAILED|no .* from the guest)' | paste -sd';' - | cut -c1-300)
[ -z "$na" ] && [ -z "$hf" ]
check "every step the guest asked for was done and answered by the host" $? "${na:+no answer: $na; }${hf:-nothing failed}"
grep -aq 'reboot: Power down' "$LOG" && ! printf '%s\n' "$OUT" | grep -q '^== power-key: no power-off' && [ "$RC" = 0 ]
check "power key powers the system off cleanly" $? "emulator exit status $RC"
ug=$(hval 'unimp ve-gpu'); [ "$(field "$ug" gpu)" = 0 ]
check "with the model on, no access to the GPU's register range is left on the unmodelled list" $? "${ug:-none}"
info "not repeated here" "the hardware checks of the normal run (emulator/h700-test.sh IMAGE), which also has the rows for the default machine: no GPU model, panfrost's probe fails, software rendering"
else

# --- boot ---
printf '%s\n' "$OUT" | grep -qx '== GCBEGIN' && printf '%s\n' "$OUT" | grep -qx '== GCEND'
check "the image's own kernel booted to multi-user on the model and the check ran" $? "kernel $(val kernel)"
m=$(val model); [ "$m" = "Anbernic RG34XX-SP" ]; check "device tree model (the board DT the image ships)" $? "${m:-none}"
st=$(val state); [ "$(field "$st" 'failed')" = "" ] && [[ "$st" == running* ]]
check "systemd state is running, no failed unit" $? "${st:-none}"
cp=$(val cpus); [ "$(field "$cp" online)" = 0-3 ]; check "all four Cortex-A53 cores online (PSCI CPU_ON)" $? "${cp:-none}"

# --- drivers ---
bd=$(val bound); miss=$(printf '%s\n' "$bd" | tr ' ' '\n' | grep -E '=(none|absent)$' | paste -sd' ' -); nb=$(printf '%s\n' "$bd" | wc -w)
[ -n "$bd" ] && [ -z "$miss" ]
check "every modelled device of the board DT has its real driver bound ($nb devices)" $? "${miss:+NOT bound: $miss; }$(printf '%s' "$bd" | cut -c1-900)"
cd=$(val cards); [ "$(field "$cd" 4020000)" = SD ] && [ "$(field "$cd" root-on)" = 4020000.mmc ]
check "TF1: SD card on SMHC0 (H616 IDMA), root filesystem on it" $? "${cd:-none}"

# --- display ---
dsp=$(val display); [[ "$dsp" == *"status=connected"* ]] && [[ "$dsp" == *"mode=720x480"* ]] && [[ "$dsp" == *"panel=720x480"* ]]
check "panel-mipi bound from the panel file; sun4i-drm connector connected at 720x480" $? "${dsp:-none}"
fe=$(val frontend); scr=$(hval 'shot menu'); ncol=$(field "$scr" colours); lit=$(field "$scr" lit); lit=${lit%\%}
[[ "$scr" == screen=720x480* ]] && num "$ncol" && [ "$ncol" -ge 3 ] && num "$lit" && [ "$lit" -ge 50 ]
check "frontend picture on the modelled DE33 mixer + TCON + IOMMU (720x480, ≥3 colours, ≥50% lit)" $? "${scr:-no screenshot}; ${fe:-no frontend}"
dn=$(hval 'diff menu down'); num "$dn" && [ "$dn" -ge 1 ]
check "D-pad Down changes the frontend's picture (pad -> gpio-keys -> udevmon -> frontend)" $? "${dn:-?}‰ of the pixels changed"
dk=$(field "$(hval 'shot dark')" lit); rl=$(field "$(hval 'shot relit')" lit); dk=${dk%\%}; rl=${rl%\%}
num "$dk" && [ "$dk" -eq 0 ] && num "$rl" && [ "$rl" -ge 50 ]
check "backlight: brightness 0 blanks the panel, restoring it lights it again (PWM channel 0)" $? "dark lit=${dk:-?}%, relit lit=${rl:-?}%; $(val backlight)"

# --- controls ---
exp() { python3 -I "$HERE/h700ctl.py" expect "$1"; }
k=$(val keys); [ -n "$k" ] && [ "$k" = "$(exp keys)" ]
check "all 19 buttons: each press and release arrives once, with its key code, on the merged pad / volume device" $? "$(printf '%s' "${k:-none}" | cut -c1-400)"
s=$(val sticks); [ -n "$s" ] && [ "$s" = "$(exp sticks)" ]
check "both sticks, four axes, through the GPADC and the PI1/PI2 analog mux (X axes inverted by the board DT)" $? "${s:-none}"
l=$(val lid); [ -n "$l" ] && [ "$l" = "$(exp lid)" ]
check "lid switch: SW_LID closed, then open (PE7)" $? "${l:-none}"

# --- PMIC, sensors, clock ---
s0=$(val supply0); s1=$(val supply1)
[ "$(field "$s0" cap)" = 80 ] && [ "$(field "$s0" uv)" = 3900000 ] && [ "$(field "$s0" status)" = Discharging ] && [ "$(field "$s0" usb)" = 0 ]
check "AXP717 at start: battery 80 %, 3.9 V, discharging, no USB power" $? "${s0:-none}"
[ "$(field "$s1" cap)" = 42 ] && [ "$(field "$s1" uv)" = 3650000 ] && [ "$(field "$s1" status)" = Charging ] && [ "$(field "$s1" usb)" = 1 ]
check "AXP717 after the host set 42 %, 3.65 V and plugged USB: the battery and USB drivers report it" $? "${s1:-none}"
t0=$(field "$s0" temp); t1=$(field "$s1" temp)
num "$t0" && [ "$t0" -ge 44800 ] && [ "$t0" -le 45200 ] && num "$t1" && [ "$t1" -ge 70800 ] && [ "$t1" -le 71200 ]
check "thermal sensor: 45 °C at start, 71 °C after the host set it (sun8i_thermal H616 formula)" $? "start ${t0:-?} m°C, then ${t1:-?} m°C"
ck=$(val clock); r=$(field "$ck" ratio); awk -v r="${r:-0}" 'BEGIN{ exit !(r >= 0.997 && r <= 1.003) }'
check "guest clock keeps step with the modelled RTC over the run (±0.3 %; each end read within the bracket shown)" $? "${ck:-none}"

# --- sound ---
tn=$(printf '%s\n' "$HOST" | grep -m1 '^tone: ')
okf() { local f=${1%%/*} p=${1##*/}; awk -v f="${f:-0}" -v p="${p:-0}" 'BEGIN{ exit !(f >= 997 && f <= 1003 && p >= 100) }'; }
okf "$(field "$tn" L)" && okf "$(field "$tn" R)"
check "1 kHz test tone played through the image's ALSA default reaches the modelled codec on both channels" $? "${tn:-no capture} (Hz/peak of 32767)"
# Playback pace: frames ALSA counted (hw_ptr, from the DMA position at each period interrupt) per second of
# guest time, in six 2 s windows. The emulator's clock follows the host's, so when the host holds the emulator
# up, guest time jumps. The codec model then catches up (no stream time is lost), but ALSA's own count does not
# survive a jump of a whole buffer: with period interrupts, snd_pcm_update_hw_ptr0() (sound/core/pcm_lib.c) sees
# only the position inside the buffer and makes up for one missed lap at most. So a window is left out when the
# model's worst pull in it ran later than (buffer - period) / rate, the longest hold-up after which the position
# has surely not lapped since the last period interrupt (64 ms for the image's dmix: 4096 and 1024 frames).
pc=$(val pcm); prate=$(field "$pc" rate); pper=$(field "$pc" period); pbuf=$(field "$pc" buffer)
mapfile -t LATE < <(printf '%s\n' "$HOST" | sed -n 's/^pcm-late: //p')
good=0; bad=0; void=0; wins=; lim=0
if num "$prate" && num "$pper" && num "$pbuf" && [ "$prate" -gt 0 ] && [ "$pbuf" -gt "$pper" ]; then
	lim=$(( (pbuf - pper) * 1000000 / prate ))
	for n in 1 2 3 4 5 6; do
		w=$(val "pcm-w$n"); [ -n "$w" ] || continue
		r=$(field "$w" rate); late=${LATE[$n]:-}
		if ! num "$late"; then void=$((void + 1)); wins+="$r(no host note) "
		elif [ "$late" -ge "$lim" ]; then void=$((void + 1)); wins+="left-out:$r(host ${late}us late) "
		elif [ "$(field "$w" state)" = RUNNING/RUNNING ] && num "$r" && [ "$r" -ge $((prate * 995 / 1000)) ] && [ "$r" -le $((prate * 1005 / 1000)) ]; then
			good=$((good + 1)); wins+="$r "
		else bad=$((bad + 1)); wins+="WRONG:$r($(field "$w" state)) "; fi
	done
fi
[ "$prate" = 48000 ] && [ "$good" -ge 1 ] && [ "$bad" -eq 0 ]
check "playback runs at 48 kHz against the guest clock (DMA period interrupts, ±0.5 %) in every 2 s window the host did not hold the emulator up in" $? "$good in step, $bad wrong, $void left out (limit ${lim} us): ${wins:-no windows}; ${pc:-none}"

# --- kernel health, power-off ---
bad=$(val dmesg-bad); [ "$bad" = 0 ] && ! grep -aqE 'Kernel panic|Unable to handle kernel|Internal error: Oops' "$LOG"
r=$?; kc=check; nl=$(printf '%s\n' "$OUT" | grep -c '^== dmesg-line: ')   # the warning and its "Call trace" line
[ "$nl" = 1 ] && [ "$bad" = 2 ] && ! grep -aqE 'Kernel panic|Unable to handle kernel|Internal error: Oops' "$LOG" && kc=known
$kc "no kernel warning, oops, BUG or panic" $r "${bad:-?} flagged lines $(printf '%s\n' "$OUT" | sed -n 's/^== dmesg-line: //p' | head -2 | paste -sd';' - | cut -c1-200)"
grep -aq 'reboot: Power down' "$LOG" && ! printf '%s\n' "$OUT" | grep -q '^== power-key: no power-off' && [ "$RC" = 0 ]
check "power key (AXP717 PWRON -> NMI -> axp20x-pek) powers the system off cleanly through PSCI" $? "emulator exit status $RC"

# --- USB ---
ud=$(val usb-drivers); lacks "$ud"; there=$?
has "$ud" phy=sun4i-usb-phy && has "$ud" musb=musb-sunxi && has "$ud" ehci=ehci-platform && has "$ud" ohci=ohci-platform && [[ "$(field "$ud" udc)" == musb-hdrc.* ]]
check_if $there "USB: PHY, MUSB (as a gadget controller) and the EHCI and OHCI host controllers have their drivers bound" $? "${ud:-none}; $(val usb-phy)"
rh=$(val usb-roothubs); has "$rh" 5101000.usb=480/1 && has "$rh" 5101400.usb=12/1
check_if $there "USB: both host controllers came up with a root hub of one port (no device behind them: the board DT routes the port to the gadget side)" $? "${rh:-none} (controller=speed/ports)"
gb=$(val usb-gadget-bound); gi=$(val usb-gadget-in); go=$(val usb-gadget-out); hg=$(hval usb-gadget)
[ -n "$gb" ] && [ "$gb" != skipped ]; there=$?
[ "$(field "$gi" state)" = configured ] && [ "$(field "$gi" speed)" = high-speed ] && [ "$(field "$gi" mode)" = b_peripheral ] && [ "$(field "$gi" usb-supply)" = 1 ] && [[ "$hg" == "configured 1d6b:0104 config 1 "* ]]
check_if $there "USB cable in (host plugs USB power): the test's ACM gadget is reset and enumerated by the model's host up to SET_CONFIGURATION (endpoint 0 only, no data endpoints)" $? "in: ${gi:-none}; model: ${hg:-none}; before: ${gb:-none}"
[ "$(field "$go" usb-supply)" = 0 ] && { [ "$(field "$go" suspended)" = 1 ] || [ "$(field "$go" state)" != configured ]; } && [ "$(val usb-gadget-removed)" = yes ]
check_if $there "USB cable out: the gadget sees the bus go idle (suspend; a disconnect needs a VBUS source for the PHY in the DT), and the test's gadget is removed again" $? "out: ${go:-none}; removed: $(val usb-gadget-removed)"

# --- Bluetooth ---
bp=$(val bt-probe); br=$(val bt-rtl); bh=$(val bt-hci); hb=$(hval bt)
[ "$(field "$bp" serdev)" != absent ] && [ "$(field "$bp" serdev)" != nodriver ] && [ -n "$hb" ]; there=$?
tsz=$(field "$br" total_sz); csz=$(field "$br" cfg_sz); fwv=$(field "$br" fw_version); fb=$(field "$hb" firmware-bytes)
[ "$(field "$bp" serdev)" = hci_uart_h5 ] && [ "$(field "$bp" hci0)" = present ] && [ "$(field "$hb" link-state)" = active ] \
	&& num "$tsz" && num "$csz" && [ "$csz" -gt 0 ] && [ "$tsz" -gt "$csz" ] && [ "$fb" = "$tsz" ] && [ "$(field "$hb" firmware-loaded)" = true ] \
	&& [ "$(field "$hb" firmware-fragments)" = $((tsz / 252 + 1)) ] && [ "$(field "$hb" firmware-sequence-errors)" = 0 ] \
	&& [ -n "$fwv" ] && [ "$(field "$hb" firmware-version)" = "$((fwv))" ] && [ "$(field "$hb" power-ups)" = 1 ]
r=$?; race=
# hci_h5.c h5_open() arms its timer (jiffies + 1) before hci_serdev.c hci_uart_register_device_priv() has done
# INIT_WORK(&hu->write_work): when the timer wins, __queue_work() warns and nothing is ever sent
[ "$(field "$bp" hci0)" = absent ] && printf '%s\n' "$OUT" | grep -q '^== dmesg-line: .*__queue_work' \
	&& race="the image's kernel lost a race in its own Bluetooth UART probe (WARNING in __queue_work, see the kernel check and emulator/README.md); the model answered SYNC and was never sent CONFIG; "
if [ "$there" = 0 ]; then known "Bluetooth: three-wire link up, the image's own firmware file downloaded whole and in order to the chip model (counted, not run), hci0 registered" $r "$race${bp:-none}; ${br:-none}; model: $(printf '%s' "$hb" | cut -c1-260)"; else check_if $there "Bluetooth: three-wire link up, the image's own firmware file downloaded whole and in order to the chip model (counted, not run), hci0 registered" $r "$race${bp:-none}; ${br:-none}; model: $(printf '%s' "$hb" | cut -c1-260)"; fi
[ "$(field "$bp" tools)" = yes ] && [ "$(field "$bp" hci0)" = present ]; tools=$?
nob=; [ "$(field "$bp" tools)" = yes ] && [ "$(field "$bp" hci0)" = absent ] && [ $there = 0 ] && nob="not run: there is no hci0 (row above); "
[[ "$(field "$bh" flags)" == UP,RUNNING* ]] && [ "$(field "$bh" bus)" = UART ] && [ "$(field "$bh" addr)" = 02:52:47:33:34:53 ] && [ "$(field "$bh" rx_errors)" = 0 ] && [ "$(field "$bh" tx_errors)" = 0 ] \
	&& [ "$(field "$(val bt-errors)" count)" = 0 ] && [ "$(field "$hb" unknown-commands)" = 0 ] && [ "$(field "$hb" lost-tx-bytes)" = 0 ] \
	&& [ "$(field "$hb" baud)" = "$(field "$hb" uart-baud)" ]
# Not a pass condition: the model's bad-frames and lost-rx-bytes. Both also count what the three-wire protocol
# allows when the emulator is held up: a packet the driver sends again after its 250 ms acknowledge timeout
# (hci_h5.c H5_ACK_TIMEOUT) arrives out of sequence and is dropped, and an acknowledgement can cross the rate change.
check_if $((there + tools)) "Bluetooth: hci0 is UP RUNNING with the model's made-up address, no HCI error or timeout, no command the model lacks, both ends at the same rate" $? "$nob${bh:-none}; $(val bt-errors); bluetoothd $(field "$bp" bluetoothd); frames the model dropped, repeats after the driver's acknowledge timeout included: $(field "$hb" bad-frames); bytes it missed around the rate change: $(field "$hb" lost-rx-bytes)"
bi=$(val bt-inquiry); s=$(field "$bi" secs); [ "$(field "$bi" rc)" = 0 ] && [ "$(field "$bi" found)" = 0 ] && num "$s" && [ "$s" -ge 2 ]
check_if $((there + tools)) "Bluetooth: an inquiry of 2 x 1.28 s ends by itself and finds nobody (the model has no radio)" $? "$nob${bi:-none}"

# --- Wi-Fi ---
wc=$(val wifi-card); wi=$(val wifi-if); ws=$(val wifi-scan); hw=$(hval wlan)
[ "$(field "$wc" driver)" != nodriver ] && [ -n "$hw" ]; there=$?
[ "$wc" = "type=SDIO vendor=0x024c device=0xc821 class=0x07 driver=rtw88_8821cs" ]
check_if $there "Wi-Fi: the SDIO card on SMHC1 is found (Realtek 0x024c:0xc821, WLAN class) and rtw88_8821cs is bound" $? "${wc:-none}"
wb=$(field "$hw" firmware-bytes)
[[ "$(val wifi-fw)" == "Firmware version "* ]] && [ "$(field "$wi" name)" = wlan0 ] && [ "$(field "$wi" addr)" = 02:52:47:34:58:01 ] && [ "$(field "$wi" up-rc)" = 0 ] \
	&& [ "$(field "$hw" powered)" = true ] && num "$wb" && [ "$wb" -gt 0 ]
check_if $there "Wi-Fi: the image's firmware file was sent to the chip model (counted, not run), wlan0 is there with the address of the model's made-up e-fuse and comes up" $? "$(val wifi-fw); ${wi:-none}; model: ${hw:-none}; $(val wifi-log)"
[ "$ws" != no-iw ]; tools=$?; ap=$(field "$ws" model-ap); pr=$(field "$hw" probe-responses)
[ "$(field "$ws" rc)" = 0 ] && { [ "$ap" = 02:51:45:4d:55:06/2437.0 ] || [ "$ap" = 02:51:45:4d:55:06/2437 ]; } && num "$pr" && [ "$pr" -ge 1 ]
check_if $((there + tools)) "Wi-Fi: an active scan lists the model's made-up access point on channel 6 (probe request out, probe response in; no association: nothing in the model answers authentication)" $? "${ws:-none}; probe responses sent by the model: ${pr:-?}"

# --- crypto engine ---
cd=$(val ce-driver); ca=$(val ce-algs); hc=$(hval crypto); lacks "bound=$(field "$cd" bound)"; there=$?
[ "$(field "$cd" bound)" = sun8i-ce ] && [ "$(field "$cd" irq)" = 1 ] && [[ "$ca" == *cbc-aes-sun8i-ce=* ]] && [[ "$ca" == *ecb-aes-sun8i-ce=* ]] \
	&& [[ "$ca" == *cbc-des3-sun8i-ce=* ]] && [[ "$ca" == *ecb-des3-sun8i-ce=* ]] && [ "$(field "$(val ce-log)" timeouts)" = 0 ] && [ -n "$hc" ]
check_if $there "crypto engine: sun8i-ce bound with its interrupt and its four cipher algorithms registered (registration only: no result is computed here)" $? "${cd:-none}; ${ca:-none} (driver=priority); $(val ce-log)"
ct=$(field "$hc" tasks)
if [ "$ct" = 0 ]; then info "crypto engine use" "the image never used the engine in this run (model: ${hc}): its kernel has no user of an asynchronous cipher, so the model's arithmetic is not checked by this test"
else info "crypto engine use" "the image ran tasks on the engine (model: ${hc:-none}); this test has no known-answer check for them"; fi

# --- TF2 ---
t0=$(val tf2); ti=$(val tf2-insert); te=$(val tf2-eject); hi=$(hval tf2-insert); he=$(hval tf2-eject); cdp=$(field "$t0" cd-poll)
[ "$(field "$t0" host)" = sunxi-mmc ] && num "$cdp" && [ "$cdp" -ge 1 ] && [[ "$(field "$ti" dev)" == mmcblk* ]] && [ "$(field "$ti" size-mib)" = 64 ] && [ "$(field "$ti" fs)" = vfat ] \
	&& [ "$(field "$ti" label)" = H700TF2 ] && [ "$(field "$hi" inserted)" = true ]
check "TF2 insert (host step): the card-detect pad moves, the kernel's poll finds the test's 64 MiB FAT card" $? "before: ${t0:-none}; ${ti:-none}; model: ${hi:-none}"
gcf=$(field "$ti" games-card); [ -n "$gcf" ] && [ "$gcf" != none ]; there=$?
[ "$gcf" = mounted/rw ] && [ "$(field "$ti" marker)" = h700-tf2-test-card ]
check_if $there "TF2: the image's games-card service took the card (mounted read-write) and the test's marker file reads back" $? "games-card=${gcf:-none} marker=$(field "$ti" marker)"
ge=$(field "$te" games-card)
[ "$(field "$te" dev)" = none ] && [ "$(field "$te" removed)" = 1 ] && [ "$(field "$te" stale-mounts)" = 0 ] && [ "$(field "$he" inserted)" = false ] && [ "$(field "$te" state)" = running ] \
	&& { [ "$ge" = none ] || [[ "$ge" == nocard/* ]]; }
check "TF2 removal (host step): the card goes, no mount of it is left, the system stays running" $? "${te:-none}; model: ${he:-none}"

# --- LEDs, vibration, jack ---
l0=$(val leds); h0=$(hval leds); onoff() { [ "$1" = 1 ] && echo true || echo false; }
[ "$(field "$l0" driver)" != none ] && [ -n "$(field "$l0" green)" ]; there=$?
[ "$(field "$h0" led-power)" = "$(onoff "$(field "$l0" green)")" ] && [ "$(field "$h0" led-status)" = "$(onoff "$(field "$l0" red)")" ]
check_if $there "LEDs: the model's two LED pads show what gpio-leds set (green power, red status)" $? "${l0:-none}; model: ${h0:-none}"
ll=$(val leds-low); ln=$(val leds-normal); [ -n "$ll" ]; there=$?
[ "$(field "$ll" green)" = 0 ] && [ "$(field "$ll" red)" = 1 ] && [ "$(hval leds-low)" = "led-power=false led-status=true" ] \
	&& [ "$(field "$ln" green)" = 1 ] && [ "$(field "$ln" red)" = 0 ] && [ "$(hval leds-normal)" = "led-power=true led-status=false" ]
ld="low: $ll; model: $(hval leds-low); normal: ${ln:-none}; model: $(hval leds-normal)"; [ $there = 0 ] || ld="the LED service (reduxos-led.service is $(field "$l0" service))"
check_if $there "LEDs: at 3 % battery the image's LED service turns the power LED red, at 42 % green again, and the pads follow" $? "$ld"
vb=$(val vibration); v0=$(hval vibration-before); v1=$(hval vibration-during); v2=$(hval vibration-after)
[ -n "$vb" ] && [ "$(field "$vb" dev)" != none ]; there=$?
d=$(field "$v1" vibration); n0=$(field "$v0" vibration-starts); n2=$(field "$v2" vibration-starts)
[ "$(field "$vb" played)" = 1 ] && [ "$(field "$v0" vibration)" = 0 ] && num "$d" && [ "$d" -gt 0 ] && [ "$(field "$v2" vibration)" = 0 ] && num "$n0" && num "$n2" && [ $((n2 - n0)) = 1 ]
check_if $there "vibration motor: a full-strength rumble drives the PWM channel while it plays (read while held) and stops it after" $? "${vb:-none}; model before: ${v0:-none}; during: ${v1:-none}; after: ${v2:-none}"
jk=$(val jack); [ -n "$jk" ] && [ "$(field "$jk" dev)" != none ]; there=$?
[ "$(field "$jk" start)" = 0 ] && [ "$(field "$jk" in)" = 1 ] && [ "$(field "$jk" out)" = 0 ]
check_if $there "headphone jack: SW_HEADPHONE_INSERT follows the host's plug in and out (held until the guest reports each)" $? "${jk:-none}"

# --- regulators, undervolt alarm ---
rg=$(val regulators); hr=$(hval rails); rbad=; rn=0
for pair in vdd-cpu:dcdc1 vdd-gpu-sys:dcdc2 vdd-dram:dcdc3 avcc:aldo4 vcc-pll:bldo2 vcc-spkr-amp:cldo1 vcc-io:cldo3 vcc-wifi:cldo4; do
	g=$(field "$rg" "${pair%%:*}"); h=$(field "$hr" "${pair##*:}-uv")
	# a cpufreq governor that the image runs by itself may move vdd-cpu between the two readings
	[ "${pair%%:*}" = vdd-cpu ] && [ "$(field "$rg" cpufreq-active)" = 1 ] && continue
	rn=$((rn + 1)); { num "$g" && [ "$((g * 1000))" = "$h" ]; } || rbad+="${pair%%:*}=${g:-?}mV/model:${h:-?}uV "
done
[ -n "$rg" ] && [ "$rg" != "nonecpufreq-active=0" ] && [ -z "$rbad" ]
check "regulators: the PMIC model's read-out of $rn named rails equals the voltage the kernel has for each" $? "${rbad:+DIFFERENT: $rbad; }kernel (mV): ${rg:-none}; model: $(printf '%s' "$hr" | tr ' ' '\n' | grep -E '^(dcdc[123]|aldo4|bldo2|cldo[134])-' | paste -sd' ' -)"
hgd=$(hval guard); cf=$(val cpufreq); oc=$(field "$hgd" opp-count)
[ "$(field "$hgd" undervolt-count)" = 0 ] && [ "$(field "$hgd" above-table-count)" = 0 ] && num "$oc" && [ "$oc" -gt 0 ]
check "undervolt alarm of the model stayed at zero over the whole run: the CPU rail was never below the device tree's voltage for the CPU clock, the clock never above the table" $? "${hgd:-none}; guest: ${cf:-none}"
[ "$(field "$cf" by-itself)" = 1 ] || info "CPU frequency scaling" "this image does not load the cpufreq driver by itself; the test loaded sun50i-cpufreq-nvmem for its frequency steps (${cf:-none})"

# --- suspend ---
sl=$(val s2idle); hs=$(hval s2idle); ss=$(val sleep-states); [ -n "$ss" ] && has "$(printf '%s' "$ss" | tr ',=' '  ')" freeze && [ "$(field "$ss" wifi-keep-power)" != no ]; there=$?
kp=$(field "$hs" presses); why=
[ "$(field "$ss" wifi-keep-power)" = no ] && why="this image cannot sleep while its Wi-Fi driver is bound: its device tree has no keep-power-in-suspend on the Wi-Fi SDIO host, and rtw88 then refuses to suspend (rtw_sdio_suspend(), -22), so the test does not ask it to; "
[ "$(field "$sl" rc)" = 0 ] && [ "$(field "$sl" success)" = 1 ] && num "$kp" && [ "$kp" -ge 1 ] && [ "$(field "$hs" ended-without-key)" = 0 ]
check_if $there "suspend to idle: the kernel sleeps and the power key wakes it (the model switches nothing off: this shows the sleep and wake path, not power states)" $? "$why${sl:-no attempt}; host: ${hs:-none}; ${ss:-none}"

# --- video engine ---
vd=$(val ve-driver); vb=$(field "$vd" bound); hv=$(hval ve); hvd=$(hval ve-decode); vs=$(hval ve-stream)
{ [ -z "$vd" ] || { [ "$vb" != nodriver ] && [ "$vb" != absent ]; }; }; there=$?
nove="the cedrus driver (bound=$vb)"
[ "$vb" = cedrus ] && [ "$(field "$vd" video)" != none ] && [ "$(field "$vd" media)" != none ] && [ "$(field "$vd" irq)" = 1 ] && [ -n "$(field "$vd" iommu-group)" ] && [ "$(field "$vd" iommu-group)" != none ]
r=$?; d=${vd:-none}; [ $there = 0 ] || d=$nove
check_if $there "video engine: cedrus is bound, its video and media device are registered, the interrupt is requested and the device is in an IOMMU group" $r "$d"
[ "$(field "$vd" module-loaded)" = 1 ]
r=$?; d="module-loaded=$(field "$vd" module-loaded)"; [ $there = 0 ] || d=$nove
check_if $there "video engine: the image loads the sunxi_cedrus module by itself (the test loads nothing)" $r "$d"
vf=$(val ve-formats); [ "$(field "$vd" v4l2-ctl)" = yes ]; tools=$?
[ "$(field "$vf" coded)" = MG2S,S264,S265,VP8F ] && has "$(field "$vf" raw | tr ',' ' ')" NV12 && has "$(field "$vf" raw | tr ',' ' ')" ST12
r=$?; d=${vf:-none}; [ $there = 0 ] || d=$nove; [ $there = 0 ] && [ $tools != 0 ] && d="v4l2-ctl"
check_if $((there + tools)) "video engine: the formats of the H616 variant (coded MPEG-2, H.264, HEVC, VP8 slices; raw NV12 and its 32x32 tiled form among them)" $r "$d"
dec=$(val ve-mpeg2-decode); cmp=$(val ve-mpeg2-compare); chn=$(val ve-mpeg2-chain); til=$(val ve-mpeg2-tiled); ver=$(val ve-mpeg2-errors)
if [ $there != 0 ]; then
	info "video engine: MPEG-2 decode, comparison with the reference, tiled output, damaged data" "not in this image: $nove"
elif [ "$(field "$vs" ffmpeg)" = none ] || [ -z "$vs" ]; then
	info "video engine: MPEG-2 decode, comparison with the reference, tiled output, damaged data" "not run: the host has no ffmpeg to make the test stream and its reference decode (nothing binary is kept in the repository); the other video engine rows do not need it"
else
	np=$(field "$vs" reference-pictures)
	[ "$(field "$vs" made)" = yes ] && [ "$np" = 7 ] && [ "$(field "$dec" pictures)" = 7 ] && [ "$(field "$dec" ok)" = 7 ] && [ "$(field "$dec" errors)" = 0 ] && [ "$(field "$dec" size)" = 176x144 ] \
		&& num "$(field "$hvd" mpeg2-finished)" && [ "$(field "$hvd" mpeg2-finished)" -ge 7 ] && [ "$(field "$hvd" dma-faults)" = 0 ]
	check "video engine: all 7 pictures of the host-made MPEG-2 stream decode through cedrus and the model (every request ends with a done buffer, no IOMMU fault in the model)" $? "${dec:-none}; host: ${vs#ve-stream: }; model: mpeg2-finished=$(field "$hvd" mpeg2-finished) dma-faults=$(field "$hvd" dma-faults)"
	mi=$(field "$cmp" max-i); [ "$(field "$cmp" pictures)" = 7 ] && [[ "$(field "$chn" types)" == *I* ]] && num "$mi" && [ "$mi" -le 1 ]
	check "video engine: I pictures equal ffmpeg's decode within 1 (IEEE 1180: two conforming IDCTs)" $? "max-i=${mi:-?}; ${chn:-no chain}"
	mp=$(field "$cmp" max-pb); dp=$(field "$chn" depth); ty=$(field "$chn" types)
	[[ "$ty" == *P* ]] && [[ "$ty" == *B* ]] && num "$mp" && num "$dp" && [ "$dp" -ge 1 ] && [ "$mp" -le $((1 + dp)) ]
	check "video engine: P and B pictures equal ffmpeg's decode within 1 + the depth of the stream's prediction chain (one IDCT per step, prediction never amplifies)" $? "max-pb=${mp:-?}, bound $((1 + ${dp:-0})) for ${chn:-no chain}"
	info "video engine: mean difference to the reference" "$(field "$cmp" mean) of 255 over all samples, PSNR $(field "$cmp" psnr) dB (reported only: no standard bounds it for decoded pictures)"
	[ "$(field "$til" pictures)" = 7 ] && [ "$(field "$til" ok)" = 7 ] && [ "$(field "$til" errors)" = 0 ] && [ "$(field "$til" capture)" = ST12 ] && [ "$(field "$til" same-as-nv12)" = yes ]
	check "video engine: the 32x32 tiled capture format gives the same pictures as NV12" $? "${til:-none}"
	[ "$(field "$ver" corrupt-picture-1)" = ERROR ] && [ "$(field "$ver" truncated-picture-0)" = ERROR ] && [ "$(field "$ver" watchdog)" = 0 ] && num "$(field "$hv" mpeg2-errors)" && [ "$(field "$hv" mpeg2-errors)" -ge 2 ]
	check "video engine: a damaged picture and a picture cut in half each come back with the error flag, not a hang (no driver watchdog)" $? "${ver:-none}; model: mpeg2-errors=$(field "$hv" mpeg2-errors) last-error=$(field "$hv" last-error | cut -c1-80)"
fi
# H.264: the pictures against the host's decode (equality), what the streams covered, layouts, damage, MBAFF
hs=$(hval h264-streams); h4=$(val ve-h264-decode); hvh=$(hval ve-h264); H4="video engine, H.264: decode, coverage of the streams, capture layouts, damaged data, MBAFF"
if [ $there != 0 ]; then info "$H4" "not in this image: $nove"
elif [ -z "$hs" ] || [ "$(field "$hs" ffmpeg)" = none ]; then info "$H4" "not run: the host has no ffmpeg to make the test streams and their reference decodes (nothing binary is kept in the repository)"
elif [ "$(field "$hs" libx264)" = none ]; then info "$H4" "not run: the host's ffmpeg has no H.264 encoder (libx264) to make the test streams with (nothing binary is kept in the repository)"
else
	ns=$(field "$hs" streams); np=$(field "$hs" pictures); hset=$(field "$hs" set)
	sl=$(printf '%s\n' "$OUT" | sed -n 's/^== ve-h264-stream: //p' | awk '{n = $1; for (i = 2; i <= NF; i++) { split($i, a, "="); v[a[1]] = a[2] } printf "%s%s %s/%s", (NR > 1 ? ", " : ""), n, v["identical"], v["pictures"]; if (v["slices"] != v["pictures"]) printf " (%s slices)", v["slices"]; if (v["errors"] != 0) printf " ERRORS=%s", v["errors"] }')
	[ "$(field "$hs" made)" = yes ] && num "$ns" && [ "$ns" -gt 0 ] && num "$np" && [ "$np" -gt 0 ] && [ "$(field "$h4" streams)" = "$ns" ] && [ "$(field "$h4" bit-exact)" = "$ns" ] \
		&& [ "$(field "$h4" pictures)" = "$np" ] && [ "$(field "$h4" identical)" = "$np" ] && [ "$(field "$h4" not-exact)" = ,none ] && [ "$(field "$h4" watchdog)" = 0 ]
	check "video engine, H.264: every picture of the $ns host-made streams, decoded through cedrus and the model, equals ffmpeg's decode byte for byte ($np pictures; H.264 has no IDCT tolerance: 8.5.12, C.4)" $? "${h4:-none}; identical/pictures: ${sl:-no stream lines}; host: ${hs}"
	# what the streams made the decoder do, from the model's counters after them: every tool count of the model
	# except the one for rule-breaking streams must have moved
	tl=" $(field "$hvh" h264-tools | tr '_' ' ') "; tool() { local x=${tl#* $1=}; [ "$x" != "$tl" ] && echo "${x%% *}"; }
	r=0; need="intra4x4 intra8x8 intra16x16 inter-transform8x8 sub8x8-partitions ref-idx-above-0 bi-pred direct-spatial direct-temporal weighted-explicit weighted-implicit"
	for k in $need; do x=$(tool "$k"); num "$x" && [ "$x" -gt 0 ] || r=1; done
	for k in slices-cavlc slices-cabac mb-intra mb-p mb-b mb-skip mb-pcm; do x=$(field "$hvh" "h264-$k"); num "$x" && [ "$x" -gt 0 ] || r=1; done
	ms=$(printf '%s\n' "$OUT" | sed -n 's/^== ve-h264-stream: //p' | awk '{for (i = 2; i <= NF; i++) { split($i, a, "="); v[a[1]] = a[2] } if (v["slices"] + 0 > v["pictures"] + 0) n++} END {print n + 0}')
	[ "$ms" -ge 1 ] || r=1
	check "video engine, H.264: the streams cover what they are chosen for: CAVLC and CABAC slices; intra, P, B, skipped and I_PCM macroblocks; intra 4x4, 8x8 and 16x16; the 8x8 transform in inter blocks; sub-8x8 partitions; references beyond the first; bi-prediction; spatial and temporal direct prediction; explicit and implicit weighted prediction; more than one slice per picture" $r "model: slices-cavlc=$(field "$hvh" h264-slices-cavlc) slices-cabac=$(field "$hvh" h264-slices-cabac) mb-intra=$(field "$hvh" h264-mb-intra) mb-p=$(field "$hvh" h264-mb-p) mb-b=$(field "$hvh" h264-mb-b) mb-skip=$(field "$hvh" h264-mb-skip) mb-pcm=$(field "$hvh" h264-mb-pcm);${tl}; streams with several slices per picture: $ms; set: ${hset:-?}"
	hl=$(val ve-h264-layouts); r=0; nl=0
	for fc in NV21 YU12 YV12 ST12; do x=$(field "$hl" $fc); a=${x%of*}; b=${x#*of}; nl=$((nl + 1)); num "$a" && num "$b" && [ "$a" = "$b" ] && [ "$a" -gt 0 ] || r=1; done
	check "video engine, H.264: the four other capture layouts (NV21, YU12, YV12, 32x32 tiled) give the same pictures as NV12 (a cropped stream; the planar chroma placement is the model's inferred item and the client reads it the same way: consistency, not the hardware's layout)" $r "${hl:-none}"
	he=$(val ve-h264-errors); r=0; ne=0
	for k in base-ip:corrupt-picture-2 base-ip:truncated-picture-1 main-cabac-ip:corrupt-picture-2 main-cabac-ip:truncated-picture-1; do [ "$(field "$he" "$k")" = ERROR ] || r=1; done
	x=$(field "$hvh" h264-errors); [ "$(field "$he" watchdog)" = 0 ] && num "$x" && [ "$x" -ge 4 ] || r=1
	check "video engine, H.264: a damaged picture and a picture with half of each slice, in a CAVLC and in a CABAC stream, come back with the error flag, not a hang (no driver watchdog)" $r "${he:-none}; model: h264-errors=${x:-?} (the MBAFF slices of the next row included)"
	hu=$(val ve-h264-unsupported); x=$(field "$hvh" h264-unsupported)
	[ "$hu" = "mbaff pictures=4 ok=0 errors=4 watchdog=0" ] && num "$x" && [ "$x" -ge 4 ] && [[ "$(field "$hvh" h264-last-unsupported)" == *MBAFF* ]]
	check "video engine, H.264: interlaced coding (an MBAFF stream) is outside the model: every slice ends with the error status and the model names the reason" $? "${hu:-none}; model: h264-unsupported=${x:-?} h264-last-unsupported=$(field "$hvh" h264-last-unsupported)"
	info "video engine, H.264: decode time" "slowest slice $(field "$h4" slowest-slice-ms) ms as the guest client sees it, the model's longest decode $(field "$hvh" h264-max-decode-us) us of host time (the driver's watchdog is 2 s); the H.264 part took $(field "$(val ve-h264-time)" seconds) s in the guest; blocks with a transform intermediate beyond 16 bits: $(tool transform-beyond-16-bit) (reported only: they depend on the host)"
fi
oc=$(val ve-other-codecs); r=0
for c in S264 S265 VP8F; do
	x=$(field "$oc" $c); [[ "$x" == error/*s ]] && awk -v t="${x#error/}" 'BEGIN{ exit !(t + 0 < 2) }' || r=1
done
[ "$(field "$oc" watchdog)" = 0 ] || r=1
for c in h264 hevc vp8; do num "$(field "$hv" $c-errors)" && [ "$(field "$hv" $c-errors)" -ge 1 ] || r=1; done
d="${oc:-none}; model: h264-errors=$(field "$hv" h264-errors) hevc-errors=$(field "$hv" hevc-errors) vp8-errors=$(field "$hv" vp8-errors) h264-last-unsupported=$(field "$hv" h264-last-unsupported | cut -c1-80)"; [ $there = 0 ] || d=$nove
check_if $there "video engine: HEVC and VP8 jobs end with the engine's error status inside the driver's 2 s watchdog (the model has no decoder for them: this is the failure path only), and so does an H.264 job of zeros (no macroblocks, chroma format 0), which the H.264 decoder refuses" $r "$d"
vl=$(val ve-log); [ "$vl" = "timeouts=0 iommu-faults=0 cedrus-errors=0" ]
r=$?; d=${vl:-none}; [ $there = 0 ] || d=$nove
check_if $there "video engine: no driver watchdog, no IOMMU fault and no cedrus set-up error in the kernel log" $r "$d"
[ "$(printf '%s\n' "$hv" | wc -w)" = 32 ] && [ "$(field "$hv" dma-faults)" = 0 ] && [ "$(field "$hv" other-triggers)" = 0 ] && { [ -z "$hvd" ] || { [ "$(field "$hvd" last-width)" = 176 ] && [ "$(field "$hvd" last-height)" = 144 ]; }; }
r=$?; d="at the end: ${hv:-none}${hvd:+; after the decode: last-width=$(field "$hvd" last-width) last-height=$(field "$hvd" last-height) last-picture-type=$(field "$hvd" last-picture-type)}"; [ $there = 0 ] || d=$nove
check_if $there "video engine: the model's counters read over QMP (32 properties; no DMA fault, no trigger the model lacks; the last picture's size after the MPEG-2 decode)" $r "$d"

# --- GPU: the default machine has none ---
gm=$(hval gpu-machine); [ "$(field "$gm" gpu)" = false ] && [ "$(field "$gm" mali)" = absent ]
check "GPU: the default machine has no GPU model (machine property gpu is false, no /machine/mali)" $? "${gm:-none}"
gd=$(val gpu-driver); gh=$(field "$gd" have); { [ -z "$gd" ] || { [ "$gh" != nodriver ] && [ "$gh" != absent ]; }; }; there=$?
[ "$(field "$gd" bound)" = none ] && [ "$(field "$gd" probe-error)" = -110 ]
r=$?; d=${gd:-none}; [ $there = 0 ] || d="the panfrost driver ($gh)"
check_if $there "GPU: without a model panfrost fails to probe as before (its two reset polls time out, error -110)" $r "$d"
gc=$(val gpu-client); gn=$(field "$gc" name); { [ -z "$gc" ] || [ "$gn" != none ]; }; there=$?
[ "$(field "$gc" render-node-fds)" = 0 ]
r=$?; d=${gc:-none}; [ $there = 0 ] || d="a running frontend"
check_if $there "GPU: the frontend holds no render node, so it draws by software (the picture rows above are llvmpipe's work)" $r "$d"
info "GPU: the 3D core on the test's N64 program with software rendering (llvmpipe), the picture the --gpu run compares with" "$(val n64-setup); $(val n64-run | grep . || echo "not run"); $(hval 'shot n64' | grep . || echo "no picture"); $(hval n64-program)"
shader_rows llvmpipe

# --- the test itself, the unmodelled list ---
na=$(printf '%s\n' "$OUT" | sed -n 's/^== no-answer: //p' | paste -sd';' -); hf=$(printf '%s\n' "$HOST" | grep -E '^(FAILED|no .* from the guest)' | paste -sd';' - | cut -c1-300)
[ -z "$na" ] && [ -z "$hf" ]
check "every step the guest asked for was done and answered by the host" $? "${na:+no answer: $na; }${hf:-nothing failed}"
un=$(hval 'unimp usb-crypto'); [ "$un" = 0 ]
check "the list of unmodelled register accesses names neither USB nor the crypto engine any more" $? "${un:-?} accesses to usb or crypto regions without a model"
info "interrupts that fired" "$(val irqs)"
info "sound card, inputs" "$(val sound); $(val inputs)"
[ -f "$P.unimp.txt" ] && info "unmodelled blocks the image touched (top, count)" "$(awk '{c=$1; $1=""; sub(/^ /,""); sub(/:.*/,""); n[$0]+=c} END{for (k in n) printf "%s %d; ", k, n[k]}' "$P.unimp.txt" | cut -c1-300)"
fi

{
	if [ "$MODE" = card ]; then echo "### ReduxOS card boot (own SPL, TF-A, u-boot) on the virtual RG34XX-SP: $PASS passed, $FAIL failed$([ "$KNOWN" -gt 0 ] && echo ", $KNOWN known image issue")"
	elif [ "$MODE" = gpu ]; then echo "### ReduxOS on the virtual RG34XX-SP with the GPU model on (gpu=on; draw calls run in the model's software renderer): $PASS passed, $FAIL failed$([ "$KNOWN" -gt 0 ] && echo ", $KNOWN known image issue")"
	else echo "### ReduxOS on the virtual RG34XX-SP: $PASS passed, $FAIL failed$([ "$KNOWN" -gt 0 ] && echo ", $KNOWN known image issue")"; fi
	echo
	echo "Log: \`$(basename "$LOG")\`. QEMU \`-M rg34xxsp$([ "$MODE" = gpu ] && echo ,gpu=on)\` (models of the H700 blocks, TCG): desk only, not the device."
	echo
	echo "| Result | Check | Detail |"; echo "|---|---|---|"
	printf '%s' "$RESULTS"
} | tee "$REPORT" | { if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then tee -a "$GITHUB_STEP_SUMMARY"; else cat; fi; }
[ "$FAIL" -eq 0 ]
