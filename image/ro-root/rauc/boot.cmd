# SPDX-License-Identifier: GPL-2.0-only
# ReduxOS A/B slot boot script (/boot/boot.scr inside each erofs system slot; mkimage -T script).
# u-boot's RAUC bootmeth (uboot/config/ab.config) has already picked the slot, taken one of its tries and saved
# the environment, and set devtype, devnum, distro_rootpart and raucargs (doc/develop/bootstd/rauc.rst).
# The slot's own extlinux.conf (paths under /boot, root= and ${raucargs} filled in at boot) does the rest.
echo "ReduxOS: slot ${raucargs} on ${devtype} ${devnum}:${distro_rootpart}"
sysboot ${devtype} ${devnum}:${distro_rootpart} any ${scriptaddr} /boot/extlinux/extlinux.conf
# sysboot returns only if this slot could not be booted: reset, so the next try (or the other slot) runs.
echo "ReduxOS: slot ${raucargs} did not boot; resetting"
reset
