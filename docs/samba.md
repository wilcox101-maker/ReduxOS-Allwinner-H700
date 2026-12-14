# File sharing (Samba)

Copy ROMs, BIOS files, saves and states between a PC and the handheld over Wi-Fi, without taking the games card
out. **Off by default.** Desk-tested only; not yet run on a device.

## What it shares, and to whom
- One folder: the games root `/roms`, which is the games card's `Roms` folder, with `saves`, `states` and `bios`
  inside it ([redux-games-card](../image/rootfs/usr/local/sbin/redux-games-card)). Nothing else on the handheld is
  shared. With no games card in, the share is empty and read-only.
- One account: `player`, with its own **Samba password**, separate from the owner (sudo) password. Guest and
  anonymous access are off. `root` and `redux` can never log in over Samba.
- Local network only: Samba answers only loopback, private (10/8, 172.16/12, 192.168/16), link-local and IPv6 ULA
  addresses (`hosts allow`), and the firewall only lets those addresses reach port 445.
- SMB3 only, signing required, encryption when the PC offers it. No NetBIOS (nmbd is off) and no printers.

## Turning it on
1. Set the password once, in Terminal: `sudo reduxos-samba-password`. This needs your owner password, so set that
   first (Settings > Owner Access, `reduxos-owner-password`). Pick a password you use nowhere else, and not
   your owner password: a PC sends Samba a hash that can be guessed offline.
2. Switch sharing on: `sudo reduxos-settings set samba.enabled on`, or from the menu once it has a row for this key
   (it writes `samba.enabled=on` to the usual request path; [settings](settings.md)).
3. On the PC, open `\\<handheld address>\roms` (Windows Explorer), `smb://<handheld address>/roms` (macOS Finder,
   Linux file managers), and log in as `player`. The address: `ip -4 addr show wlan0` in Terminal.
   The handheld doesn't advertise itself on the network (no NetBIOS or WS-Discovery), so type the address.
4. Switch it off when you're done (same setting, `off`). It stays as you left it across reboots.

`sudo reduxos-samba-password --remove` deletes the Samba account, so nobody can log in even with sharing on.

## How it is built
| Part | File |
|---|---|
| Config: one share, safe globals | [`etc/samba/smb.conf`](../image/rootfs/etc/samba/smb.conf) |
| Firewall: 445 from local addresses only | [`etc/nftables.conf`](../image/rootfs/etc/nftables.conf) |
| On/off (`samba.enabled`, default off; `smbd.service`) | [`reduxos-settings`](../image/rootfs/usr/local/sbin/reduxos-settings), [settings](settings.md) |
| Password | [`reduxos-samba-password`](../image/rootfs/usr/local/sbin/reduxos-samba-password) |
| Image: smbd/nmbd off, no Samba identity or password ships | [`build-image.sh`](../image/build-image.sh), [`check-hardening.sh`](../image/check-hardening.sh) |
| Tests | [`tests/test-samba.sh`](../tests/test-samba.sh), [`tests/test-settings.sh`](../tests/test-settings.sh), QEMU smoke check (`== samba`) |

**Source basis.** ROCKNIX (`0cecc51`) ships Samba off by default too (`samba.enabled=0`, `packages/network/samba/
daemons/002-samba`), but with every share public and writable, guest mapped to root and encryption off
(`config/smb.conf`). ReduxOS keeps its on/off key and two tuning lines, and replaces the open defaults (see
[CREDITS](../CREDITS.md)). Samba 4.19 from Ubuntu 24.04; every value here was checked with that version's
`testparm`.
