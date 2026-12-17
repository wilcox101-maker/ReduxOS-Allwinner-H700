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
#        emulator/h700-test.sh --check-log LOG            only check an existing run (LOG = IMAGE.h700.log or
#                                                          IMAGE.h700-card.log)
#   QEMU=<path>   the emulator from emulator/build-qemu.sh (default: emulator/out/qemu-system-aarch64)
#   DTB=<name>    device tree to boot instead of the one u-boot picks for the original panel
#                 (sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb, uboot/patches/0001: PE6 low)
# The image is never changed: a COPY gets the test's panel file (emulator/mkpanel.py: one 720x480 timing,
# no stock data), h700-guest-check and a unit that runs it. Kernel and device tree come from the copy's BOOT
# partition and the kernel arguments from its extlinux.conf (default entry, without "quiet"); SPL, TF-A and
# u-boot are not run (the model starts the kernel directly and answers PSCI itself). With --card-boot they are:
# the same copy boots by itself, h700-guest-check reports the boot facts only (the default entry is "quiet", so
# the kernel's own PSCI and CPU lines never reach the console) and asks for the power key. u-boot saves its
# environment to the copy's BOOT partition, as it does on a card.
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
if [ "${1:-}" = --check-log ]; then
	LOG=$(readlink -f "${2:?--check-log LOG}"); P=${LOG%.log}; REPORT=/dev/null; RC=$(cat "$P.exit" 2>/dev/null || echo "?")
	case "$P" in *.h700-card) MODE=card ;; esac
else
	[ -n "${1:-}" ] || { sed -n '2,25p' "$0"; exit 2; }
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
	printf '%s\n' "$conf" | awk '/^[ \t]*append/{sub(/^[ \t]*append /,""); print; exit}' > "$P.append.txt"
	: > "$LOG"
	python3 -I "$HERE/h700ctl.py" watch "$LOG" "$W/qmp.sock" "$W/sound.wav" "$P" "$W/tf2.img" & WATCH=$!
	set +e
	timeout "${H700_TIMEOUT:-2400}" "$QEMU" -M rg34xxsp,audiodev=snd -m 2G -display none -no-reboot \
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
	else echo "### ReduxOS on the virtual RG34XX-SP: $PASS passed, $FAIL failed$([ "$KNOWN" -gt 0 ] && echo ", $KNOWN known image issue")"; fi
	echo
	echo "Log: \`$(basename "$LOG")\`. QEMU \`-M rg34xxsp\` (models of the H700 blocks, TCG): desk only, not the device."
	echo
	echo "| Result | Check | Detail |"; echo "|---|---|---|"
	printf '%s' "$RESULTS"
} | tee "$REPORT" | { if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then tee -a "$GITHUB_STEP_SUMMARY"; else cat; fi; }
[ "$FAIL" -eq 0 ]
