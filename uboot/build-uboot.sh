#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# build-uboot.sh — build TF-A BL31 + SPL + u-boot for the RG34XX-SP: one binary per DRAM type (LPDDR4,
# LPDDR3), written raw at 8 KiB of the card image by image/build-image.sh (UBOOT_BIN=...). Nothing here
# touches a device, card or disk image.
#
#   1. fetches TF-A, u-boot and the H700 suspend stub at pinned commits into $WORK (shallow); applies
#      uboot/patches/ (u-boot), uboot/tfa-patches/ (TF-A) and uboot/stub-patches/ (stub)
#   2. builds the SRAM suspend stub for LPDDR4 and LPDDR3 against this u-boot's DRAM driver, then TF-A BL31 for
#      sun50i_h616 once, with PSCI SYSTEM_SUSPEND and both stubs (it picks the one matching the DRAM at boot)
#   3. per DRAM type: anbernic_rg35xx_h700_defconfig + uboot/config/rg34xxsp.config (+ lpddr3.config),
#      uboot/patches/*.patch, then make with BL31; checks every fragment line holds
#   4. checks the binary: eGON SPL header and checksum, size within the card gap (8 KiB .. 1 MiB), the PE6
#      DT-selection, boot-limit fallback and charge-only power-on code present; writes
#      u-boot-rg34xxsp-<dram>-<uboot ver>.bin, its .config and SHA256SUMS to $OUT
#   5. writes u-boot-rg34xxsp-<ver>-NOTICES.txt: the licence notices of every file compiled into the
#      binaries (tools/bootloader_notices.py); it must ship with any image that carries them
#
# Usage:  uboot/build-uboot.sh [--dram lpddr4|lpddr3|all] [--layout classic|ab] [--sources] [--config-only] [--jobs N]
#   --layout ab  the A/B read-only layout (docs/ro-root.md): adds config/ab.config (u-boot's RAUC bootmeth, erofs,
#              redundant environment); binaries are named ...-ab-<ver>.bin. DESK ONLY: no A/B card exists yet.
#   --config-only  steps 1 and 3 up to the .config checks (fragments, DRAM type, DRAM size cap), then stop:
#              no TF-A, no compile; needs only host gcc, make, flex, bison (CI)
#   --sources  also write the corresponding source (GPL/BSD): pristine u-boot, TF-A and the suspend stub
#              tarballs at the pinned commits, plus this repo's u-boot patches, fragments and script
#   WORK=<dir>  work directory (default ./.work);  OUT=<dir> results (default $WORK/u-boot-out)
# Needs (Ubuntu 24.04): gcc-aarch64-linux-gnu make bison flex bc swig python3-dev libssl-dev
#                       libgnutls28-dev device-tree-compiler, python3 pyelftools (binman)
# NOT BOOTED: a wrong SPL for the board's DRAM can leave the card unbootable (recover by rewriting
# the card); LPDDR3 SPL on an LPDDR4 board gives 1.2 V to 1.1 V memory.

set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); REPO=$(dirname "$HERE")
WORK=${WORK:-$REPO/.work}
OUT=${OUT:-$WORK/u-boot-out}
DRAMS=(lpddr4 lpddr3)
JOBS=$(nproc)
SOURCES=0
CONFIG_ONLY=0
LAYOUT=classic

UBOOT_URL=https://github.com/u-boot/u-boot.git
UBOOT_TAG=v2026.10
UBOOT_SHA=5508406582f6f7120dce0c4b3059819a41788db2
TFA_URL=https://github.com/ARM-software/arm-trusted-firmware.git
TFA_TAG=v2.14.0
TFA_SHA=1d5aa939bc8d3d892e2ed9945fa50e36a1a924cc
# PSCI SYSTEM_SUSPEND (deep sleep): the SRAM suspend stub BL31 runs (kailashrs, ROCKNIX packaging, GPL-2.0-or-later),
# built from source against this u-boot's own DRAM driver, one per DRAM type; uboot/tfa-patches/ adds the BL31 side.
STUB_URL=https://github.com/MagnominusGit/h700-suspend-stub.git
STUB_SHA=712653d11230b2450061ddb8e25f31e072da7a48
STUB_DRAMS=(lpddr4 lpddr3)   # always both: one BL31 serves both bootloaders and picks the stub matching the DRAM
DEFCONFIG=anbernic_rg35xx_h700_defconfig
MAX_BYTES=$((1016 * 1024))   # 8 KiB .. 1 MiB: the gap image/genimage.cfg.in leaves before /boot

while [ $# -gt 0 ]; do
	case "$1" in
	--dram) case "${2:-}" in lpddr4|lpddr3) DRAMS=("$2") ;; all) ;; *) echo "--dram lpddr4|lpddr3|all" >&2; exit 2 ;; esac; shift ;;
	--sources) SOURCES=1 ;;
	--config-only) CONFIG_ONLY=1 ;;
	--layout) case "${2:-}" in classic|ab) LAYOUT=$2 ;; *) echo "--layout classic|ab" >&2; exit 2 ;; esac; shift ;;
	--jobs) JOBS=$2; shift ;;
	-h|--help) sed -n '2,25p' "$0"; exit 0 ;;
	*) echo "unknown option: $1" >&2; exit 2 ;;
	esac
	shift
done

log() { printf '\n== %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

fetch() {	# dir url tag sha
	local d=$1
	if [ ! -d "$d/.git" ]; then
		git init -q "$d"
		git -C "$d" remote add origin "$2"
	fi
	if [ -z "$3" ]; then	# no tag: fetch the pinned commit itself
		git -C "$d" cat-file -e "$4^{commit}" 2>/dev/null || git -C "$d" fetch -q --depth 1 origin "$4"
	else
		git -C "$d" cat-file -e "$4^{commit}" 2>/dev/null ||
			git -C "$d" fetch -q --depth 1 origin "refs/tags/$3:refs/tags/$3"
		[ "$(git -C "$d" rev-parse "$3^{commit}")" = "$4" ] || fail "$3 of $2 is not $4"
	fi
	git -C "$d" checkout -q -f "$4"
	git -C "$d" clean -q -fdx
}

mkdir -p "$WORK" "$OUT"
log "1. Sources: u-boot $UBOOT_TAG (${UBOOT_SHA:0:12}), TF-A $TFA_TAG (${TFA_SHA:0:12})"
fetch "$WORK/u-boot" "$UBOOT_URL" "$UBOOT_TAG" "$UBOOT_SHA"
if [ "$CONFIG_ONLY" = 0 ]; then
	fetch "$WORK/tf-a" "$TFA_URL" "$TFA_TAG" "$TFA_SHA"
	fetch "$WORK/suspend-stub" "$STUB_URL" "" "$STUB_SHA"
	echo "  suspend stub ${STUB_SHA:0:12}"
fi
for p in "$HERE"/patches/*.patch; do
	git -C "$WORK/u-boot" apply --index "$p" || fail "patch does not apply: $(basename "$p")"
	echo "  applied $(basename "$p")"
done
if [ "$CONFIG_ONLY" = 0 ]; then
	for p in "$HERE"/stub-patches/*.patch; do
		git -C "$WORK/suspend-stub" apply --index "$p" || fail "stub patch does not apply: $(basename "$p")"
		echo "  applied stub $(basename "$p")"
	done
	for p in "$HERE"/tfa-patches/*.patch; do
		git -C "$WORK/tf-a" apply --index "$p" || fail "TF-A patch does not apply: $(basename "$p")"
		echo "  applied TF-A $(basename "$p")"
	done
fi

uboot_config() {	# dram build-dir: defconfig + our fragments, merged into build-dir/.config
	local dram=$1 b=$2 frags=("$HERE/config/rg34xxsp.config")
	[ "$dram" = lpddr3 ] && frags+=("$HERE/config/lpddr3.config")
	[ "$LAYOUT" = ab ] && frags+=("$HERE/config/ab.config")
	local mk=(make -s -C "$WORK/u-boot" O="$b" CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION= -j"$JOBS")
	"${mk[@]}" "$DEFCONFIG" >/dev/null
	(cd "$WORK/u-boot" && KCONFIG_CONFIG="$b/.config" scripts/kconfig/merge_config.sh -m -O "$b" \
		"$b/.config" "${frags[@]}" >/dev/null)
	"${mk[@]}" olddefconfig >/dev/null
	"$HERE/check-fragments.sh" "$b/.config" "${frags[@]}" || fail "$dram: config fragment did not apply cleanly"
	grep -q "^CONFIG_SUNXI_DRAM_H616_${dram^^}=y" "$b/.config" || fail "$dram: wrong DRAM type in .config"
}

# Reproducible: date from the u-boot commit; no host/user in the version string.
SOURCE_DATE_EPOCH=$(git -C "$WORK/u-boot" log -1 --format=%ct)
export SOURCE_DATE_EPOCH

if [ "$CONFIG_ONLY" = 0 ]; then
log "2a. Suspend stubs (${STUB_DRAMS[*]}), built against this u-boot's DRAM driver and .config"
STUBS=(); KEYS=()
for dram in "${STUB_DRAMS[@]}"; do
	S=$WORK/suspend-stub-build-$dram
	rm -rf "$S"; mkdir -p "$S/cfg"
	uboot_config "$dram" "$S/cfg"
	# The stub's Makefile takes the first CONFIG_SUNXI_DRAM_H616_* name in DEFCONFIG as the DRAM type, so give it
	# the set symbols only (a full .config lists "# ..._LPDDR3 is not set" first).
	grep '^CONFIG_' "$S/cfg/.config" >"$S/defconfig"
	make -s -C "$S" -f "$WORK/suspend-stub/Makefile" SRC_DIR="$WORK/suspend-stub" UBOOT_DIR="$WORK/u-boot" \
		ATF_DIR="$WORK/tf-a" DEFCONFIG="$S/defconfig" OUT="suspend_stub_$dram.bin" \
		CROSS_COMPILE=aarch64-linux-gnu- >"$S/build.log" 2>&1 || { tail -20 "$S/build.log"; fail "$dram: suspend stub"; }
	STUBS+=("$WORK/suspend-stub/suspend_stub_$dram.bin")
	want=8; [ "$dram" = lpddr3 ] && want=7	# JEDEC type codes TF-A's dram_type_to_mstr() expects
	type=$(awk '$2=="STUB_DRAM_TYPE"{print $3}' "$S/boards/board.h")
	clk=$(awk '$2=="CONFIG_DRAM_CLK"{print $3}' "$S/boards/board.h")
	[ "$type" = "$want" ] || fail "$dram: suspend stub built for DRAM type ${type:-?}, not $want"
	KEYS+=("$type/$clk")
	echo "  suspend_stub_$dram.bin $(stat -c %s "${STUBS[-1]}") bytes (DRAM type $type, $clk MHz)"
done
[ "${KEYS[0]}" != "${KEYS[1]}" ] || fail "both suspend stubs are DRAM ${KEYS[0]}: TF-A could not tell them apart"

log "2b. TF-A BL31 (PLAT=sun50i_h616, SYSTEM_SUSPEND with both stubs)"
make -s -C "$WORK/tf-a" CROSS_COMPILE=aarch64-linux-gnu- PLAT=sun50i_h616 DEBUG=0 \
	SUNXI_SYSTEM_SUSPEND=1 SUNXI_SUSPEND_STUB="${STUBS[0]}" SUNXI_SUSPEND_STUB2="${STUBS[1]}" \
	BUILD_STRING="$TFA_TAG" -j"$JOBS" bl31 >"$WORK/tf-a-build.log" 2>&1 ||
	{ tail -20 "$WORK/tf-a-build.log"; fail "TF-A build"; }
BL31=$WORK/tf-a/build/sun50i_h616/release/bl31.bin
[ -s "$BL31" ] || fail "no $BL31"
echo "  bl31.bin $(stat -c %s "$BL31") bytes"
fi

: >"$OUT/SHA256SUMS"
for dram in "${DRAMS[@]}"; do
	log "3. u-boot for $dram"
	B=$WORK/u-boot-build-$dram
	rm -rf "$B"; mkdir -p "$B"
	uboot_config "$dram" "$B"
	MAKE=(make -s -C "$WORK/u-boot" O="$B" CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION= -j"$JOBS")
	# No cap below 2 GiB (2 GB units exist). The SPL measures the size
	# (rank/width, then rows/cols: arch/arm/mach-sunxi/dram_dw_helpers.c) and passes it in the SPL header;
	# u-boot proper's dram_init() (board/sunxi/board.c) clamps it to CONFIG_SUNXI_DRAM_MAX_SIZE. If upstream
	# moves that clamp, stop here so this check gets reviewed instead of passing on nothing.
	grep -qF 'gd->ram_size = CONFIG_SUNXI_DRAM_MAX_SIZE;' "$WORK/u-boot/board/sunxi/board.c" ||
		fail "board/sunxi/board.c no longer clamps gd->ram_size to SUNXI_DRAM_MAX_SIZE: review the DRAM cap check"
	max=$(sed -n 's/^CONFIG_SUNXI_DRAM_MAX_SIZE=//p' "$B/.config")
	[ -n "$max" ] && [ $((max)) -ge $((0x80000000)) ] ||
		fail "$dram: CONFIG_SUNXI_DRAM_MAX_SIZE=${max:-(absent)} caps DRAM below 2 GiB"
	echo "  DRAM cap CONFIG_SUNXI_DRAM_MAX_SIZE=$max (>= 2 GiB)"
	[ "$CONFIG_ONLY" = 1 ] && continue
	"${MAKE[@]}" BL31="$BL31" SCP=/dev/null >"$B/build.log" 2>&1 ||
		{ tail -30 "$B/build.log"; fail "$dram: u-boot build"; }

	log "4. Checks ($dram)"
	BIN=$B/u-boot-sunxi-with-spl.bin
	[ -s "$BIN" ] || fail "$dram: no u-boot-sunxi-with-spl.bin"
	size=$(stat -c %s "$BIN")
	[ "$size" -le "$MAX_BYTES" ] || fail "$dram: $size bytes, more than the $MAX_BYTES-byte card gap"
	[ "$(dd if="$BIN" bs=1 skip=4 count=8 status=none)" = "eGON.BT0" ] || fail "$dram: no eGON.BT0 SPL header"
	# The boot ROM loads the SPL only if the eGON checksum matches (sum of the SPL's 32-bit words
	# with the checksum field taken as 0x5F0A6C39).
	python3 -I - "$BIN" <<'PY' || fail "$dram: eGON SPL checksum or length wrong"
import struct, sys
b = open(sys.argv[1], 'rb').read()
chk, length = struct.unpack_from('<II', b, 0xc)
if length % 512 or length > len(b):
    sys.exit(1)
d = bytearray(b[:length])
struct.pack_into('<I', d, 0xc, 0x5F0A6C39)
sys.exit(0 if sum(struct.unpack_from('<%dI' % (length // 4), d)) & 0xffffffff == chk else 1)
PY
	low=$(sed -n 's/^CONFIG_ANBERNIC_RG34XXSP_DT_PE6_LOW="\(.*\)"$/\1/p' "$B/.config")
	MARK="boot limit reached, booting fallback"; [ "$LAYOUT" = ab ] && MARK="RAUC distro boot from MMC"
	for s in "RG34XX-SP: panel ID PE6=" "${low:?no PE6-low DT name}" "$MARK" "U-Boot SPL ${UBOOT_TAG#v}" \
		"PSCI: System suspend available" \
		"Power on by plug-in, shutting down."; do
		grep -qaF "$s" "$BIN" || fail "$dram: binary lacks \"$s\""
	done
	name=u-boot-rg34xxsp-$dram-${UBOOT_TAG#v}; [ "$LAYOUT" = ab ] && name=u-boot-rg34xxsp-$dram-ab-${UBOOT_TAG#v}
	cp "$BIN" "$OUT/$name.bin"
	cp "$B/.config" "$OUT/$name.config"
	(cd "$OUT" && sha256sum "$name.bin" >>SHA256SUMS)
	printf '  %s.bin  %s bytes (card gap %s), SPL header + checksum ok, PE6 + boot-fallback (or RAUC) code present\n' \
		"$name" "$size" "$MAX_BYTES"
done

if [ "$CONFIG_ONLY" = 1 ]; then
	log "Done (--config-only): fragments, DRAM type and DRAM size cap checked; nothing built."
	exit 0
fi

log "4b. Licence notices for the binaries (BSD/ISC/… notices must travel with the binary)"
UBUILDS=(); for d in "${DRAMS[@]}"; do UBUILDS+=(--uboot-build "$WORK/u-boot-build-$d"); done
python3 -I "$REPO/tools/bootloader_notices.py" --uboot-src "$WORK/u-boot" "${UBUILDS[@]}" \
	--tfa-src "$WORK/tf-a" --tfa-build "$WORK/tf-a/build/sun50i_h616/release" \
	>"$OUT/u-boot-rg34xxsp-${UBOOT_TAG#v}-NOTICES.txt" || fail "licence notices"
{	# BL31 embeds the suspend stubs (GPL-2.0-or-later): name them, their source and their licence text
	printf '\n==== Suspend stubs in TF-A BL31: %s at %s (kailashrs; ROCKNIX packaging), GPL-2.0-or-later.\n' \
		"$STUB_URL" "$STUB_SHA"
	printf 'Built from source; corresponding source: build-uboot.sh --sources (h700-suspend-stub-%s.tar.xz).\n\n' \
		"${STUB_SHA:0:12}"
	cat "$WORK/suspend-stub/COPYING"
} >>"$OUT/u-boot-rg34xxsp-${UBOOT_TAG#v}-NOTICES.txt"
(cd "$OUT" && sha256sum "u-boot-rg34xxsp-${UBOOT_TAG#v}-NOTICES.txt" >>SHA256SUMS)
echo "  u-boot-rg34xxsp-${UBOOT_TAG#v}-NOTICES.txt ($(wc -l <"$OUT/u-boot-rg34xxsp-${UBOOT_TAG#v}-NOTICES.txt") lines)"

if [ "$SOURCES" = 1 ]; then
	log "5. Corresponding source"
	V=${UBOOT_TAG#v}
	git -C "$WORK/u-boot" archive --format=tar --prefix="u-boot-$V/" "$UBOOT_SHA" |
		xz -T0 -9 >"$OUT/u-boot-$V.tar.xz"
	git -C "$WORK/tf-a" archive --format=tar --prefix="trusted-firmware-a-${TFA_TAG#v}/" "$TFA_SHA" |
		xz -T0 -9 >"$OUT/trusted-firmware-a-${TFA_TAG#v}.tar.xz"
	git -C "$WORK/suspend-stub" archive --format=tar --prefix="h700-suspend-stub-${STUB_SHA:0:12}/" "$STUB_SHA" |
		xz -T0 -9 >"$OUT/h700-suspend-stub-${STUB_SHA:0:12}.tar.xz"
	git -C "$REPO" archive --format=tar --prefix="rg34xxsp-u-boot-inputs-$V/" HEAD \
		uboot tools/bootloader_notices.py tools/licences | xz -9 >"$OUT/rg34xxsp-u-boot-inputs-$V.tar.xz"
	(cd "$OUT" && sha256sum ./*.tar.xz | sed 's| \./| |' >>SHA256SUMS)
	ls -la "$OUT"/*.tar.xz | awk '{print "  " $5 "  " $9}'
fi

log "Done. Binaries in $OUT. NOT BOOTED: first use on a spare card (or over FEL), never the only card."
