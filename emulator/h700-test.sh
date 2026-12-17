#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# h700-test.sh — boot a ReduxOS DEVICE image on the virtual Anbernic RG34XX-SP and check what its own kernel
# and drivers see. The virtual device is QEMU `-M rg34xxsp` (emulator/README.md): models of the H700's real
# register blocks, so the image runs with the kernel, device tree and drivers it ships. Desk only: it proves
# the image against the model, and the model was written from the open drivers and datasheets, not measured
# on the device. A pass here is not a bench pass.
# usage: emulator/h700-test.sh IMAGE.img[.zst]            -> IMAGE.h700.log, .h700.txt (report),
#                                                           .h700.host.txt, .h700.screen-*.png, .h700.unimp.txt
#        emulator/h700-test.sh --check-log LOG            only check an existing run (LOG = IMAGE.h700.log)
#   QEMU=<path>   the emulator from emulator/build-qemu.sh (default: emulator/out/qemu-system-aarch64)
#   DTB=<name>    device tree to boot instead of the one u-boot picks for the original panel
#                 (sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb, uboot/patches/0001: PE6 low)
# The image is never changed: a COPY gets the test's panel file (emulator/mkpanel.py: one 720x480 timing,
# no stock data), h700-guest-check and a unit that runs it. Kernel and device tree come from the copy's BOOT
# partition and the kernel arguments from its extlinux.conf (default entry, without "quiet"); SPL, TF-A and
# u-boot are not run (the model starts the kernel directly and answers PSCI itself).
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
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BOARD_DTB=sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb

if [ "${1:-}" = --check-log ]; then
	LOG=$(readlink -f "${2:?--check-log LOG}"); P=${LOG%.log}; REPORT=/dev/null; RC=$(cat "$P.exit" 2>/dev/null || echo "?")
else
	[ -n "${1:-}" ] || { sed -n '2,15p' "$0"; exit 2; }
	IMG=$(readlink -f "$1"); [ -f "$IMG" ] || { echo "no image: $1" >&2; exit 2; }
	QEMU=${QEMU:-$HERE/out/qemu-system-aarch64}
	[ -x "$QEMU" ] || { echo "no emulator at $QEMU: run emulator/build-qemu.sh first" >&2; exit 2; }
	for t in sfdisk mcopy mtype mdir mmd debugfs python3 truncate; do
		command -v "$t" >/dev/null || { echo "missing host tool: $t" >&2; exit 2; }; done
	W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
	case "$IMG" in
	*.zst) command -v zstd >/dev/null || { echo "missing host tool: zstd" >&2; exit 2; }
	       zstd -q -d -o "$W/card.img" "$IMG"; P=${IMG%.img.zst}.h700 ;;
	*)     cp --sparse=always "$IMG" "$W/card.img"; P=${IMG%.img}.h700 ;;
	esac
	LOG=$P.log; REPORT=$P.txt; rm -f "$P".screen-*.png "$P.host.txt" "$P.exit" "$P.unimp.txt"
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
	echo "kernel $K, dtb ${DTB:-$BOARD_DTB}; append: $APPEND"
	: > "$LOG"
	python3 -I "$HERE/h700ctl.py" watch "$LOG" "$W/qmp.sock" "$W/sound.wav" "$P" & WATCH=$!
	set +e
	timeout "${H700_TIMEOUT:-2400}" "$QEMU" -M rg34xxsp,audiodev=snd -m 2G -display none -no-reboot \
		-audiodev "wav,id=snd,path=$W/sound.wav,out.frequency=48000" \
		-kernel "$W/vmlinuz" -dtb "$W/board.dtb" -append "$APPEND" \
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
check "TF1: SD card on SMHC0 (H616 IDMA), root filesystem on it; nothing on the Wi-Fi SDIO bus and in TF2" $? "${cd:-none}"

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
check "no kernel warning, oops, BUG or panic" $? "${bad:-?} flagged lines $(printf '%s\n' "$OUT" | sed -n 's/^== dmesg-line: //p' | head -2 | paste -sd';' - | cut -c1-200)"
grep -aq 'reboot: Power down' "$LOG" && ! printf '%s\n' "$OUT" | grep -q '^== power-key: no power-off' && [ "$RC" = 0 ]
check "power key (AXP717 PWRON -> NMI -> axp20x-pek) powers the system off cleanly through PSCI" $? "emulator exit status $RC"
info "interrupts that fired" "$(val irqs)"
info "sound card, inputs" "$(val sound); $(val inputs)"
[ -f "$P.unimp.txt" ] && info "unmodelled blocks the image touched (top, count)" "$(awk '{c=$1; $1=""; sub(/^ /,""); sub(/:.*/,""); n[$0]+=c} END{for (k in n) printf "%s %d; ", k, n[k]}' "$P.unimp.txt" | cut -c1-300)"

{
	echo "### ReduxOS on the virtual RG34XX-SP: $PASS passed, $FAIL failed"
	echo
	echo "Log: \`$(basename "$LOG")\`. QEMU \`-M rg34xxsp\` (models of the H700 blocks, TCG): desk only, not the device."
	echo
	echo "| Result | Check | Detail |"; echo "|---|---|---|"
	printf '%s' "$RESULTS"
} | tee "$REPORT" | { if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then tee -a "$GITHUB_STEP_SUMMARY"; else cat; fi; }
[ "$FAIL" -eq 0 ]
