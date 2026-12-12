#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for the PortMaster runtime-mount wrappers (image/rootfs/usr/local/libexec/reduxos-pm-bin):
# fake squashfuse/fusermount3/findmnt/mountpoint and a fake "real" mount, no root, no FUSE. Exit 0 = pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd); W=$HERE/image/rootfs/usr/local/libexec/reduxos-pm-bin
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
mkdir -p "$T/bin"; L=$T/log
for c in squashfuse fusermount3 real-mount real-umount; do printf '#!/bin/sh\necho "%s $*" >> "%s"\n' "$c" "$L" > "$T/bin/$c"; done
printf '#!/bin/sh\nexit 1\n' > "$T/bin/mountpoint"
printf '#!/bin/sh\n[ "$3" = "%s/mnt" ] && echo fuse.squashfuse\n' "$T" > "$T/bin/findmnt"
chmod +x "$T/bin/"*; touch "$T/godot.squashfs" "$T/plain.img"
m() { : > "$L"; PATH=$T/bin:$PATH REDUX_REAL_MOUNT=$T/bin/real-mount REDUX_REAL_UMOUNT=$T/bin/real-umount "$W/$1" "${@:2}"; cat "$L"; }
if [ "$(id -u)" = 0 ]; then   # the wrappers pass root straight through; run the player cases as nobody
  chmod -R a+rwX "$T"; m() { : > "$L"; chmod 666 "$L"; su nobody -s /bin/bash -c "PATH=$T/bin:\$PATH REDUX_REAL_MOUNT=$T/bin/real-mount REDUX_REAL_UMOUNT=$T/bin/real-umount $(printf '%q ' "$W/$1" "${@:2}")"; cat "$L"; }
fi
echo "== mount"
o=$(m mount "$T/godot.squashfs" "$T/mnt"); [ "$o" = "squashfuse $T/godot.squashfs $T/mnt" ] && [ -d "$T/mnt" ] &&
  ok "FILE.squashfs DIR -> squashfuse, dir created" || bad squashfs "$o"
o=$(m mount -t squashfs -o loop,ro "$T/godot.squashfs" "$T/mnt"); [ "$o" = "squashfuse $T/godot.squashfs $T/mnt" ] &&
  ok "-t/-o options accepted" || bad opts "$o"
o=$(m mount --bind "$T/a" "$T/b"); [ "$o" = "real-mount --bind $T/a $T/b" ] && ok "--bind -> real mount" || bad bind "$o"
o=$(m mount "$T/plain.img" "$T/mnt"); [ "$o" = "real-mount $T/plain.img $T/mnt" ] && ok "non-squashfs -> real mount" || bad plain "$o"
o=$(m mount "$T/missing.squashfs" "$T/mnt"); [ "$o" = "real-mount $T/missing.squashfs $T/mnt" ] && ok "missing file -> real mount (its error)" || bad missing "$o"
echo "== umount"
o=$(m umount "$T/mnt"); [ "$o" = "fusermount3 -u $T/mnt" ] && ok "squashfuse mount -> fusermount3 -u" || bad fuse-u "$o"
o=$(m umount "$T/other"); [ "$o" = "real-umount $T/other" ] && ok "anything else -> real umount" || bad real-u "$o"
[ $fail = 0 ] && echo "PASS" || echo "FAILED"
exit $fail
