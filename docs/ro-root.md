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
| 0 | erofs system image built in CI next to the ext4 image; A/B layout; `ro-init`; two QEMU boots | done (desk / QEMU) |
| 1 | u-boot picks the slot (its RAUC bootmeth), redundant environment, kernel inside each slot; RAUC signed bundles, `mark-good` from `h700-boot-ok`; update + rollback tested end to end in QEMU | desk / QEMU (this page) |
| 2 | the A/B layout on a bench card: device u-boot `--layout ab`, the same update and rollback on the H700 | needs the maintainer's yes (card layout, release signing key) |
| 3 | release channels (stable, beta, bench), streamed installs, add-ons as `systemd-sysext` images | not started |

## Layout (per device: `image/devices/<device>/ab-layout.env`)
MBR, four primary partitions (a GPT would overlap the SPL at 8 KiB):

| Part | Contents | Filesystem |
|---|---|---|
| raw @ 8 KiB | SPL + u-boot (device images only) | none |
| p1 `BOOT` | u-boot environment pair, the owner's files (`reduxos/`: SSH key, panel file); `/boot/firmware` | FAT32 |
| p2 system-a | the system, with its own `/boot` (kernel, DTBs, `extlinux.conf`, `boot.scr`) | erofs (lz4hc), read-only |
| p3 system-b | spare slot, empty until an update writes it | erofs, read-only |
| p4 `data` | upper layers of `/etc`, `/opt`; `/var`, `/home`, `/root` | ext4, grown to the card on first boot |

`ro-init` (`image/ro-root/ro-init`, run as `init=` before systemd, since the H700 kernel has no initramfs)
mounts `data`, sets up the overlays and binds, then execs systemd. The image's own files stay the lower layer,
so an update brings new defaults while local changes stay on `data`. `/roms` is not a layer: with no games
card it stays read-only, as on the classic image. `etc/systemd/system-preset/00-reduxos.preset` stops systemd's
first-boot presets from enabling units (such as SSH) once `/etc` is writable that early. Without a usable `data` partition it
still boots, on a tmpfs, and says so on the console.

## Updates and rollback (phase 1)
How other projects do it, and what ReduxOS takes:

| Project | Update | If the new system does not come up |
|---|---|---|
| ROCKNIX, Knulli (Batocera) | the new `SYSTEM`/`KERNEL` (or `boot.tar.xz`) files are copied over the old ones on the boot partition, applied at the next boot ([ROCKNIX](https://rocknix.org/play/update/), [Knulli](https://knulli.org/play/update), [Batocera](https://wiki.batocera.org/upgrade_manually)) | no second copy: reflash the card |
| RAUC + u-boot ([RAUC docs](https://rauc.readthedocs.io/en/stable/integration.html), [u-boot RAUC bootmeth](https://docs.u-boot.org/en/latest/develop/bootstd/rauc.html)) | a signed bundle is written into the slot that is not running | u-boot counts boot tries per slot and falls back to the other slot |

ReduxOS uses the second, with no code of its own in the bootloader: u-boot v2026.10's RAUC bootmeth
(`boot/bootmeth_rauc.c`) and Ubuntu's `rauc` 1.11 package.

1. **u-boot** (`uboot/config/ab.config`): `BOOT_ORDER` (default `A B`) and `BOOT_A_LEFT` / `BOOT_B_LEFT` (3 each)
   live in the environment. Each power-on takes the first slot with tries left, takes one try, saves the
   environment and runs that slot's `/boot/boot.scr` (`image/ro-root/rauc/boot.cmd`), which boots the slot's own
   `extlinux.conf` with `root=` that slot and `rauc.slot=A|B`. Only TF1 (`mmc0`) is scanned, only by this
   bootmeth. If every slot is out of tries, u-boot resets them all to 3 and starts again.
2. **Linux**: `h700-boot-ok` runs at `multi-user.target` and calls `rauc status mark-good`, which gives the
   running slot its 3 tries back. A slot that resets, panics (`panic=10`) or hangs and is power-cycled 3 times
   without getting there is skipped: that is the rollback. On the classic one-root card the older kernel
   fallback (`bootcount`/`altbootcmd`, `h700-kernel-fallback`) stays as it was; the A/B fragment turns it off.
3. **RAUC** (`/etc/rauc/system.conf`, from `image/ro-root/rauc/system.conf.in`): two raw slots (p2 = `A`,
   p3 = `B`), u-boot backend through libubootenv (`/etc/fw_env.config`, both environment files), verity bundles
   only, status on `data`. `rauc install` writes the slot that is not running and puts it first in `BOOT_ORDER`.
4. **Redundant environment**: `uboot.env` and `uboot-redund.env` on BOOT, written alternately with a counter
   (u-boot `env/fat.c`, libubootenv), so a power cut during a save leaves the older copy readable.
5. **Bundles** (`image/ro-root/build-bundle.sh`): the slot image as `system.img`, `compatible` per device
   (`reduxos-rg34xxsp-qemu` for QEMU builds, so they can never install on a unit), signed. Without a key the
   build makes a throwaway development certificate (`image/ro-root/rauc-dev-ca.sh`); the release key is the
   maintainer's decision and is not in this repo.

### Test (CI, every PR)
`image/qemu/build-uboot-qemu.sh` builds the same u-boot release for QEMU virt with `ab.config`; QEMU gets the
card as an SD card (`sdhci-pci`), since the RAUC bootmeth only boots MMC. `ro-test.sh` boots it twice
(phase 0 checks plus: u-boot booted A, Linux marked it good). `ab-update-test.sh` then runs seven power-ons on a
fresh copy: install a good bundle into B and boot it; install a broken one into A (it resets before it is marked
good) and watch u-boot try it 3 times and go back to B; refuse a bundle for another device and one from another
signer; corrupt the newer environment copy and boot again. Report: `<image>-ab.ab-update.txt` and the run summary.

## Two cards: TF1 system, TF2 user (phase 1 direction)
Maintainer, 2026-12-09: "It could be directed that TF1 is OS/System only and TF2 is USER side."

| Card | Holds | Written by |
|---|---|---|
| TF1 (system) | BOOT, system-a, system-b, a small `data` with the system's own state: `/etc` layer, `/var` (logs, Wi-Fi, identity), `/home` dot-files | updates and the OS |
| TF2 (user) | games, saves, states, BIOS, ports (as the games card today: `Roms`, `saves_RA`, `states_RA`) | the player, only while a card is in |

The unit must boot and keep its settings with no TF2, so nothing the system needs lives there. With one card
only, the games tree falls back to TF1's `data`, as it does today. Reflashing or updating TF1 never touches TF2.

## Build and test
After `image/build-image.sh --ci` (see [`build.md`](build.md)):

    ./image/qemu/build-uboot-qemu.sh ./out                 # -> out/u-boot-qemu-ab.bin
    sudo ./image/ro-root/build-ro-image.sh ./out           # -> out/<name>-ab.img, <name>-ab.system.erofs, rauc-dev/
    ./image/ro-root/build-bundle.sh ./out 1.0              # -> out/<name>-ab-1.0.raucb (signed, verity)
    sudo ./image/qemu/ro-test.sh ./out/<name>-ab.img 1024          # two boots
    sudo ./image/qemu/ab-update-test.sh ./out/<name>-ab.img 1024   # update + rollback, seven boots

CI runs all of it on every PR. `build-ro-image.sh` refuses an image with a bootloader: nothing here makes a card.
The device u-boot for this layout builds with `uboot/build-uboot.sh --layout ab` (CI checks its config).

## Not verified
Nothing here has run on an H700. The kernel fragment builds erofs and overlayfs in (`kernel/config/`), but no
device kernel with them has booted, and RAUC's verity bundles also need loop, squashfs and dm-verity in the device
kernel (checked in QEMU with Ubuntu's kernel only). QEMU uses Ubuntu's kernel with an initramfs, which mounts the
root before `ro-init`; on the device the kernel mounts it directly. QEMU's SD card is `sdhci-pci`, not the H700's
SMHC0, and its reset is not the AXP717 power-off. A hang without a panic needs a power cycle (or a watchdog,
not yet set up) to count as a failed try.
