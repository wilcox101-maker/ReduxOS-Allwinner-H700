#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# setup-build-host.sh — install what the ReduxOS build needs on an Ubuntu 24.04 x86_64 host (CI runner or a
# desk machine): cross toolchain, image tools, QEMU, the arm64 multiarch -dev packages that
# tools/build-retroarch.sh, tools/build-redux-menu.sh, tools/build-openbor.sh and the GLES cores link against, and the aarch64 binfmt handler mmdebstrap uses.
# Changes the HOST's apt configuration (adds arm64 from ports.ubuntu.com, pins the default sources to the
# host architecture; on mirror skew also adds Ubuntu's primary amd64 archive). Touches no block device. usage: sudo tools/setup-build-host.sh
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "run as root (apt)" >&2; exit 1; }
[ "$(dpkg --print-architecture)" = amd64 ] || { echo "expects an amd64 Ubuntu 24.04 host" >&2; exit 2; }
. /etc/os-release; [ "${VERSION_CODENAME:-}" = noble ] || { echo "expects Ubuntu 24.04 (noble)" >&2; exit 2; }
export DEBIAN_FRONTEND=noninteractive

# arm64 multiarch: the default (amd64) mirrors don't carry arm64, so restrict them and add ports.ubuntu.com
dpkg --add-architecture arm64
for f in /etc/apt/sources.list.d/*.sources; do
	[ -f "$f" ] || continue
	case $f in */reduxos-arm64-ports.sources) continue ;; esac
	grep -q '^Architectures:' "$f" || sed -i '/^Types:/a Architectures: amd64' "$f"
done
# one-line .list sources (the main list and third-party repos on CI runners): amd64 only, unless they say
for f in /etc/apt/sources.list /etc/apt/sources.list.d/*.list; do
	[ -f "$f" ] || continue
	sed -i -E -e '/^deb(-src)? \[[^]]*arch=/b' -e 's/^(deb(-src)?) \[/\1 [arch=amd64 /' \
		-e 's/^(deb(-src)?) ([a-z]+:)/\1 [arch=amd64] \3/' "$f"
done
cat > /etc/apt/sources.list.d/reduxos-arm64-ports.sources <<'EOF'
Types: deb
URIs: http://ports.ubuntu.com/ubuntu-ports
Suites: noble noble-updates noble-security
Components: main universe
Architectures: arm64
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOF
# Redundant amd64 source (S1-CI, 2026-12-01): on CI runners some pool files come from security.ubuntu.com, which
# answered 503/502 for hours on 2026-12-01, so every run failed before building anything. archive.ubuntu.com serves
# the same files under the same key, so apt can fetch from either; Acquire::Retries covers short blips.
# Only suites the host does not already fetch from archive.ubuntu.com are added: a stock Ubuntu install or the
# ubuntu:24.04 container already lists archive.ubuntu.com for noble + noble-updates, and listing them again makes
# every apt run warn "Target Packages ... is configured multiple times" (apt's sourcelist duplicate check).
have_archive_suites() {	# suites already served by archive.ubuntu.com/ubuntu in the host's own sources
	local f
	for f in /etc/apt/sources.list.d/*.sources; do
		[ -f "$f" ] || continue
		case $f in */reduxos-*.sources) continue ;; esac
		# line by line: skip comments (the stock file's header has "## URIs:" and "## Suites:" lines), a blank
		# line ends a stanza (deb822, sources.list(5))
		awk 'function flush(  n, a, i) { if (u ~ /:\/\/archive\.ubuntu\.com\/ubuntu/) { n = split(s, a, " ")
				for (i = 2; i <= n; i++) print a[i] } u = ""; s = "" }
			/^[[:space:]]*#/ { next }  /^[[:space:]]*$/ { flush(); next }
			/^URIs:/ { u = $0 }  /^Suites:/ { s = $0 }  END { flush() }' "$f"
	done
	for f in /etc/apt/sources.list /etc/apt/sources.list.d/*.list; do
		[ -f "$f" ] || continue
		awk '$1=="deb" { for (i=2;i<=NF;i++) if ($i ~ /:\/\/archive\.ubuntu\.com\/ubuntu\/?$/) { print $(i+1); break } }' "$f"
	done
}
mapfile -t HAVE < <(have_archive_suites | sort -u)
ADD=()
for s in noble noble-updates noble-security; do
	printf '%s\n' "${HAVE[@]}" | grep -qxF "$s" || ADD+=("$s")
done
if [ ${#ADD[@]} -gt 0 ]; then
	cat > /etc/apt/sources.list.d/reduxos-amd64-primary.sources <<SRC
Types: deb
URIs: http://archive.ubuntu.com/ubuntu
Suites: ${ADD[*]}
Components: main universe
Architectures: amd64
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
SRC
else
	rm -f /etc/apt/sources.list.d/reduxos-amd64-primary.sources
fi
printf 'Acquire::Retries "5";\nAcquire::http::Timeout "30";\n' > /etc/apt/apt.conf.d/80-reduxos-retries
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
	build-essential gcc-aarch64-linux-gnu g++-aarch64-linux-gnu binutils-aarch64-linux-gnu cmake make git \
	pkgconf file curl ca-certificates unzip zstd python3 dpkg-dev \
	mmdebstrap arch-test genimage erofs-utils dosfstools exfatprogs mtools e2fsprogs fdisk ant openjdk-17-jdk-headless \
	qemu-user-static binfmt-support qemu-system-arm \
	rauc squashfs-tools u-boot-tools libubootenv-tool openssl bison flex bc libssl-dev libgnutls28-dev device-tree-compiler
ARM64_DEV=(libdrm-dev:arm64 libgbm-dev:arm64 libegl-dev:arm64 libgles-dev:arm64 libudev-dev:arm64 libasound2-dev:arm64
	libfreetype-dev:arm64 zlib1g-dev:arm64 liblzma-dev:arm64 libavcodec-dev:arm64 libavformat-dev:arm64
	libavutil-dev:arm64 libswscale-dev:arm64 libswresample-dev:arm64
	libinih-dev:arm64 libicu-dev:arm64 libexpat1-dev:arm64 libpng-dev:arm64 libfmt-dev:arm64 libpixman-1-dev:arm64
	libmpg123-dev:arm64 libvorbis-dev:arm64 libspeexdsp-dev:arm64 libsdl2-dev:arm64 libvpx-dev:arm64)
# Multi-Arch: same libraries must have one version for amd64 and arm64. ports.ubuntu.com can be ahead of the
# host's amd64 mirror (CI runners use a cloud mirror that lags; 2026-12-01: libicu74 3.2 on ports, 3.1 on the
# runner's mirror -> "held broken packages"). The archive.ubuntu.com source added above (noble-updates and
# noble-security for amd64) lets apt lift the amd64 half to the ports version.
apt-get install -y -qq --no-install-recommends "${ARM64_DEV[@]}"

# mmdebstrap runs arm64 binaries through binfmt; register it if the package didn't (containers, CI)
if [ ! -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ]; then
	mountpoint -q /proc/sys/fs/binfmt_misc || mount -t binfmt_misc binfmt_misc /proc/sys/fs/binfmt_misc
	cat /usr/lib/binfmt.d/qemu-aarch64.conf > /proc/sys/fs/binfmt_misc/register
fi
arch-test arm64
echo "build host ready"
