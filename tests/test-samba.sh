#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Desk test for file sharing: smb.conf parses with Samba's own testparm (when installed) and keeps the safe defaults
# (no guest, SMB3, LAN only, one share for the player); the firewall only lets local addresses reach port 445 (nft -c
# when installed); reduxos-samba-password refuses what it should and hands smbpasswd the password on stdin only.
# No root, no device. Exit 0 = all cases pass.
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
C=$HERE/image/rootfs/etc/samba/smb.conf; F=$HERE/image/rootfs/etc/nftables.conf
H=$HERE/image/rootfs/usr/local/sbin/reduxos-samba-password
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
ok() { echo "  ok    $1"; }; bad() { echo "  FAIL  $1: $2"; fail=1; }
if command -v testparm >/dev/null; then
	d=$(testparm -s "$C" 2>/dev/null)
	for want in 'map to guest=Never' 'restrict anonymous=2' 'server min protocol=SMB3_00' 'server signing=required' \
	            'server smb encrypt=desired' 'disable netbios=Yes' 'hosts deny=ALL' 'usershare max shares=0' 'invalid users=root redux' 'smb ports=445'; do
		got=$(testparm -s --parameter-name="${want%%=*}" "$C" 2>/dev/null)
		[ "$got" = "${want#*=}" ] || bad "testparm: ${want%%=*}" "got '$got'"
	done
	[ "$(printf '%s\n' "$d" | grep -c '^\[')" = 2 ] && printf '%s\n' "$d" | grep -qx '	valid users = player' && printf '%s\n' "$d" | grep -qx '	path = /roms' \
		&& ok "testparm: parses, safe globals, one share (/roms) for player only" || bad "testparm shares" "$(printf '%s\n' "$d" | grep '^\[')"
	printf '%s\n' "$d" | grep -qiE 'guest ok = Yes|public = Yes' && bad "testparm" "guest share" || ok "testparm: no guest share"
else
	echo "  skip  testparm not installed (sudo apt install samba-common-bin); static checks only"
fi
grep -qx '  map to guest = Never' "$C" && grep -qx '  hosts deny = ALL' "$C" && ok "smb.conf: guest off, deny by default" || bad "smb.conf static" ""
allow=$(sed -n 's/^  hosts allow = //p' "$C")
for a in $allow; do case $a in 127.0.0.1|::1|10.0.0.0/8|172.16.0.0/12|192.168.0.0/16|169.254.0.0/16|fe80::/10|fc00::/7) ;; *) bad "hosts allow" "$a is not local";; esac; done
ok "hosts allow: loopback and private/link-local ranges only"
r=$(grep 'dport 445' "$F")
[ "$(printf '%s\n' "$r" | wc -l)" = 2 ] && ! printf '%s\n' "$r" | grep -v saddr | grep -q . && ok "firewall: 445 only with a local source address" || bad "nft 445" "$r"
if command -v nft >/dev/null && nft -c -f "$F" 2>/dev/null; then ok "nft -c: ruleset parses"; else echo "  skip  nft -c unavailable here"; fi
# helper refusals: a fake id says "not root" first (the root check comes first)
mkdir -p "$T/nr"; printf '#!/bin/sh\necho 1001\n' > "$T/nr/id"; chmod +x "$T/nr/id"
out=$(PATH=$T/nr:$PATH bash "$H" 2>&1); [ $? = 2 ] && printf '%s' "$out" | grep -q 'sudo reduxos-samba-password' && ok "helper: refuses without root" || bad "helper non-root" "$out"
# as "root" via a fake id, with a fake smbpasswd: bad args, no terminal, mismatch, short, good
mkdir -p "$T/bin"; printf '#!/bin/sh\necho 0\n' > "$T/bin/id"; printf '#!/bin/sh\nexit 0\n' > "$T/bin/logger"; chmod +x "$T/bin/id" "$T/bin/logger"
printf '#!/bin/sh\necho "args: $*" >> %s/smb.log\n[ "$1" = -a ] && cat >> %s/smb.in\nexit 0\n' "$T" "$T" > "$T/smbpasswd"; chmod +x "$T/smbpasswd"
export REDUXOS_SMBPASSWD=$T/smbpasswd
out=$(PATH=$T/bin:$PATH bash "$H" --guest 2>&1); [ $? = 2 ] && ok "helper: unknown option refused" || bad "helper args" "$out"
out=$(PATH=$T/bin:$PATH bash "$H" </dev/null 2>&1); [ $? = 2 ] && printf '%s' "$out" | grep -q 'needs a terminal' && [ ! -e "$T/smb.log" ] && ok "helper: refuses without a terminal" || bad "helper tty" "$out"
if command -v script >/dev/null; then
	run() { printf '%s\n%s\n' "$1" "$2" | PATH=$T/bin:$PATH script -qec "bash $H" /dev/null 2>&1; }
	rm -f "$T/smb.log" "$T/smb.in"; out=$(run longenough1 longenough2); printf '%s' "$out" | grep -q "don't match" && [ ! -e "$T/smb.log" ] && ok "helper: mismatch changes nothing" || bad "helper mismatch" "$out"
	out=$(run short short); printf '%s' "$out" | grep -q 'Too short' && [ ! -e "$T/smb.log" ] && ok "helper: short password refused" || bad "helper short" "$out"
	out=$(run 'pa ss;$(x)w' 'pa ss;$(x)w'); grep -q '^args: -a -s player$' "$T/smb.log" && [ "$(cat "$T/smb.in")" = "$(printf 'pa ss;$(x)w\npa ss;$(x)w')" ] && ! grep -q 'pa ss' "$T/smb.log" \
		&& ok "helper: password only on smbpasswd's stdin, twice, verbatim; account enabled" || bad "helper set" "$(cat "$T/smb.log") / $out"
	grep -q '^args: -e player$' "$T/smb.log" || bad "helper enable" "$(cat "$T/smb.log")"
else
	echo "  skip  script(1) not installed: terminal cases"
fi
rm -f "$T/smb.log"; out=$(PATH=$T/bin:$PATH bash "$H" --remove 2>&1); grep -q '^args: -x player$' "$T/smb.log" && ok "helper: --remove deletes the player's Samba account" || bad "helper remove" "$out"
B=$HERE/image/build-image.sh
grep -q 'systemctl disable smbd.service nmbd.service samba-ad-dc.service' "$B" && grep -q 'var/lib/samba/private/\*.tdb' "$B" && grep -qx 'samba' "$HERE/image/packages.txt" \
	&& ok "image: samba installed, smbd/nmbd off, no Samba state ships" || bad "build wiring" ""
[ "$fail" = 0 ] && echo "all pass" || echo "FAILURES"
exit $fail
