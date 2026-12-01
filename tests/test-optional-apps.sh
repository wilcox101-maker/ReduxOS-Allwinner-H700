#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# REDUXDS-PKG desk test: reduxos-count-screens + reduxos-optional-apps against fake display trees and fake
# packages (no app code, no root, no device). Fixtures: one built-in screen, two, one + HDMI, none (DT only:
# two panels / one panel + one disabled). Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
CS=$HERE/image/rootfs/usr/local/sbin/reduxos-count-screens
OA=$HERE/image/rootfs/usr/local/sbin/reduxos-optional-apps
T=$(mktemp -d); fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
drm() { local r=$T/$1; shift; mkdir -p "$r/sys/class/drm" "$r/dt"; for c in "$@"; do mkdir -p "$r/sys/class/drm/$c"; done; echo "$r"; }
panel() { mkdir -p "$1/dt/$2"; printf '%s\0panel-mipi-dpi-spi\0' "anbernic,x-panel" > "$1/dt/$2/compatible"; [ -n "${3:-}" ] && printf '%s\0' "$3" > "$1/dt/$2/status"; true; }
count() { REDUX_SYSFS=$1/sys REDUX_DT=$1/dt "$CS"; }
# fake packages: one marked for dual-screen auto-install, one plain
mkpkg() { local d=$T/pkg-$1; mkdir -p "$d/DEBIAN"; { echo "Package: $1"; echo "Version: 0.0-test"; echo "Architecture: all";
	echo "Maintainer: test <test@invalid>"; echo "Description: test fixture"; [ -n "$2" ] && echo "X-ReduxOS-Auto-Install: $2"; } > "$d/DEBIAN/control"
	dpkg-deb --build "$d" "$T/opt/$1_0.0-test_all.deb" >/dev/null; }
mkdir -p "$T/opt"; mkpkg fakeds dual-screen; mkpkg fakeapp ""
printf '#!/bin/sh\necho "$*" >> "%s/dpkg.calls"\n' "$T" > "$T/dpkg"; chmod +x "$T/dpkg"
cswrap() { printf '#!/bin/sh\nREDUX_SYSFS=%s/sys REDUX_DT=%s/dt exec %s\n' "$1" "$1" "$CS" > "$1/count"; chmod +x "$1/count"; }
run() { local r=$1; : > "$T/dpkg.calls"; mkdir -p "$r/state"; cswrap "$r"
	REDUX_OPT_DIR=$T/opt REDUX_STATE_DIR=$r/state REDUX_DPKG=$T/dpkg REDUX_COUNT_SCREENS=$r/count "$OA" >/dev/null; }
st() { awk -F'\t' -v p="$2" '$1==p{print $2}' "$1/state/optional-apps.tsv"; }

echo "== reduxos-count-screens"
r=$(drm one card0-DPI-1);                 [ "$(count "$r")" = "screens=1 source=drm" ] && ok "one DPI panel -> 1" || bad one "$(count "$r")"
r=$(drm two card0-DPI-1 card1-DSI-1);     [ "$(count "$r")" = "screens=2 source=drm" ] && ok "DPI + DSI -> 2" || bad two "$(count "$r")"
r=$(drm hdmi card0-DPI-1 card0-HDMI-A-1); [ "$(count "$r")" = "screens=1 source=drm" ] && ok "panel + HDMI -> 1 (HDMI is external)" || bad hdmi "$(count "$r")"
r=$(drm dt2); panel "$r" p0; panel "$r" p1;           [ "$(count "$r")" = "screens=2 source=dt" ] && ok "no DRM, two DT panels -> 2" || bad dt2 "$(count "$r")"
r=$(drm dt1); panel "$r" p0; panel "$r" p1 disabled;  [ "$(count "$r")" = "screens=1 source=dt" ] && ok "no DRM, one panel + one disabled -> 1" || bad dt1 "$(count "$r")"

echo "== reduxos-optional-apps"
r=$T/one; run "$r"
[ "$(st "$r" fakeds)" = available ] && [ "$(st "$r" fakeapp)" = available ] && [ ! -s "$T/dpkg.calls" ] &&
	ok "one screen: nothing installed, both listed available" || bad "one screen" "$(cat "$r/state/optional-apps.tsv")"
r=$T/two; run "$r"
[ "$(st "$r" fakeds)" = installed ] && [ "$(st "$r" fakeapp)" = available ] && grep -q 'fakeds_0.0-test_all.deb' "$T/dpkg.calls" &&
	[ "$(wc -l < "$T/dpkg.calls")" = 1 ] && ok "two screens: dual-screen package installed, the plain one only available" ||
	bad "two screens" "$(cat "$r/state/optional-apps.tsv" "$T/dpkg.calls" 2>/dev/null)"
[ -e "$r/state/optional-apps-done" ] && ok "stamp written (runs once per card)" || bad stamp "missing"
r=$T/hdmi; run "$r"
[ "$(st "$r" fakeds)" = available ] && ok "panel + HDMI: not installed (external screens don't count)" || bad hdmi-install "$(cat "$r/state/optional-apps.tsv")"
e=$T/empty; mkdir -p "$e/opt"; : > "$T/dpkg.calls"
REDUX_OPT_DIR=$e/opt REDUX_STATE_DIR=$e/state REDUX_DPKG=$T/dpkg REDUX_COUNT_SCREENS=$T/two/count "$OA" >/dev/null
[ ! -s "$e/state/optional-apps.tsv" ] && [ ! -s "$T/dpkg.calls" ] && ok "public image (empty folder): no-op" || bad empty "$(cat "$e/state/optional-apps.tsv")"

echo "optional-apps test: $([ $fail = 0 ] && echo PASS || echo FAIL)"
exit $fail
