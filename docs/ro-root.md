# Read-only system and A/B slots

Plan: the system becomes a read-only image in one of two slots, with settings, saves and logs on a separate
data partition, so an update writes the spare slot and a unit that does not come up healthy goes back to the
other one. The engineering follows appliance designs such as Osmium Sound (erofs/squashfs A/B slots, signed
whole-image updates, add-ons as system extensions); no code is taken from them. The updater planned for
phase 2 is RAUC (LGPL-2.1, a separate program, packaged in Ubuntu 24.04), so this repo's own code stays
GPL-2.0-only.

## Phases
| Phase | What | State |
|---|---|---|
| 0 | erofs system image built in CI next to the ext4 image; A/B layout; `ro-init`; two QEMU boots | desk / QEMU |
| 1 | the A/B layout on a bench card, redundant u-boot environment, forced switch to slot B and back | needs the maintainer's yes (card layout) |
| 2 | RAUC: signed bundles, u-boot slot script (`BOOT_ORDER`), `mark-good` from `h700-boot-ok` | not started |
| 3 | release channels (stable, beta, bench), streamed installs, add-ons as `systemd-sysext` images | not started |

## Layout (per device: `image/devices/<device>/ab-layout.env`)
MBR, four primary partitions (a GPT would overlap the SPL at 8 KiB):

| Part | Contents | Filesystem |
|---|---|---|
| raw @ 8 KiB | SPL + u-boot (device images only) | none |
| p1 `BOOT` | u-boot env, extlinux, kernel + DTBs | FAT32 |
| p2 system-a | the system (boots as `root=PARTUUID=…-02`, as today) | erofs (lz4hc), read-only |
| p3 system-b | spare slot, empty until an update writes it | erofs, read-only |
| p4 `data` | upper layers of `/etc`, `/opt`; `/var`, `/home`, `/root` | ext4, grown to the card on first boot |

`ro-init` (`image/ro-root/ro-init`, run as `init=` before systemd, since the H700 kernel has no initramfs)
mounts `data`, sets up the overlays and binds, then execs systemd. The image's own files stay the lower layer,
so an update brings new defaults while local changes stay on `data`. `/roms` is not a layer: with no games
card it stays read-only, as on the classic image. `etc/systemd/system-preset/00-reduxos.preset` stops systemd's
first-boot presets from enabling units (such as SSH) once `/etc` is writable that early. Without a usable `data` partition it
still boots, on a tmpfs, and says so on the console.

## Two cards: TF1 system, TF2 user (phase 1 direction)
Maintainer, 2026-12-09: "It could be directed that TF1 is OS/System only and TF2 is USER side."

| Card | Holds | Written by |
|---|---|---|
| TF1 (system) | BOOT, system-a, system-b, a small `data` with the system's own state: `/etc` layer, `/var` (logs, Wi-Fi, identity), `/home` dot-files | updates and the OS |
| TF2 (user) | games, saves, states, BIOS, ports (as the games card today: `Roms`, `saves_RA`, `states_RA`) | the player, only while a card is in |

The unit must boot and keep its settings with no TF2, so nothing the system needs lives there. With one card
only, the games tree falls back to TF1's `data`, as it does today. Reflashing or updating TF1 never touches TF2.

## Phase 0: build and test
After `image/build-image.sh --ci` (see [`build.md`](build.md)):

    sudo ./image/ro-root/build-ro-image.sh ./out          # -> out/<name>-ab.img (QEMU only, no bootloader)
    sudo ./image/qemu/ro-test.sh ./out/<name>-ab.img      # two boots, report in out/<name>-ab.ro-test.txt

CI runs both on every PR. `build-ro-image.sh` refuses an image with a bootloader: phase 0 never makes a card.

## Not verified
Nothing here has run on an H700. The kernel fragment builds erofs and overlayfs in (`kernel/config/`), but no
device kernel with them has booted. QEMU uses Ubuntu's kernel with an initramfs, which mounts the root before
`ro-init`; on the device the kernel mounts it directly.
