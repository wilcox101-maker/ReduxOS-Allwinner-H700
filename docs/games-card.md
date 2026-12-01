# ReduxOS games card — TF2 mount (R39)

**Status: desk/QEMU only.** Ported from the H700 research repo (PR #93, R39).
 Nothing here has run on an RG34XX-SP. Bench 2 showed the TF2 slot works (`mmc2`,
`sunxi-mmc 4022000.mmc`, a 116 GiB stock card as `mmcblk2p1`, vfat label `TF2`) but that nothing mounted it.

## What it does
The card in the second slot (TF2) is the games card. It is matched by **slot**, not by device number:
udev rule `80-reduxos-games-card.rules` takes the first partition (or a partitionless card) on
`ID_PATH=platform-4022000.mmc` holding FAT32 or exFAT. The boot card (TF1, `mmc@4020000`) can never match.
`reduxos-games-card@<dev>.service` mounts it and is bound to the device, so pulling the card stops it.

The stock Anbernic layout is used as it is, so a stock games card works unchanged and stays usable by stock:

| On the card | Appears as | Used for |
|---|---|---|
| whole card | `/mnt/tf2` | |
| `Roms/` | `/roms` | one folder per system (names in `systems.tsv`) |
| `saves_RA/` | `/roms/saves` | RetroArch `savefile_directory` |
| `states_RA/` | `/roms/states` | RetroArch `savestate_directory` |
| `anbernic/bios/` if present, else `Roms/bios/` | `/roms/bios` | RetroArch `system_directory` |

A new or empty card gets `Roms/<SYSTEM>/`, `saves_RA/`, `states_RA/` created (READMEs only where none exist).
Mount options: `uid/gid=player`, `nosuid,nodev,noatime`; FAT32 also `flush,errors=remount-ro`.

## Acceptance (master-task-list R39)
- **(a) No card** — `reduxos-games-card-guard.service` binds the root filesystem's empty `/roms` tree
  **read-only**, so saves, states and installs fail rather than landing on the boot card. The frontend gets a
  **"ReduxOS - Games card"** playlist with one entry, *No games card*.
- **(b) Dirty card** — before mounting, a read-only check: `fsck.vfat -n` (catches the FAT dirty bit) or, for
  exFAT, the boot sector's VolumeDirty/MediaFailure flags **and** `fsck.exfat -n`. (`fsck.exfat -n` from
  exfatprogs 1.2.2 reports a VolumeDirty volume as *clean*, so the flag is read directly.) A card that fails is
  mounted **read-only**; games still load, nothing is written. The playlist shows *Games card status* and
  *Repair games card*. Repair runs only when the player picks it: the entry creates `/run/reduxos/request/repair`
  (dir `root:player 0770`), `reduxos-games-card-repair.path` starts the root service, which runs
  `fsck.vfat -a -w` / `fsck.exfat -y` and remounts. Only the request crosses the privilege boundary.
- **(c) Hot-remove** — the service stops with its device; every mount under `/roms` and `/mnt/tf2` is
  unmounted (lazily if busy), and `/roms` returns to (a).

State is in `/run/reduxos/games-card` (`redux-games-card status`).

## Tests
- QEMU (CI `build-and-smoke`, `image/qemu/r39-check`): two virtio "cards" — MBR + FAT32 with the stock layout and
  the dirty bit set, and a partitionless empty exFAT card. A test-only rule in `/run` gives them the TF2
  `ID_PATH`, so the shipped rule is what fires; hot-remove is a virtio unbind (the block device goes away, as on
  card-detect). Checks a, b (vfat), repair, c (vfat), exFAT read-write + layout, exFAT pulled dirty → read-only →
  repair, c (exFAT).
- `image/check-hardening.sh`: tool and fsck tools present, slot-only match, units enabled, request dir mode.

## Device rows (bench 3)
1. `udevadm info /dev/mmcblk2p1 | grep ID_PATH` is `platform-4022000.mmc`; the stock card mounts at boot.
2. Hot-remove and re-insert (polled card detect); no stale mounts; a game loads from the card.
3. A card pulled mid-save comes back read-only; *Repair games card* from the frontend.
4. Stock BIOS location: is it `anbernic/bios/` on the card? Unverified; the mapping falls back to `Roms/bios/`.
5. Stock `saves_RA/` structure (flat, or per core?) against RetroArch 1.22's defaults; unverified.

## Credit (better-wheel rule)
Behaviour reference only: cbepX's Anbernic H700 StockOS MOD (v4.0.5 card check/repair, and its "no writes to
SD1 when SD2 is missing" fix). That repository has **no licence** (GitHub API `license: null`, checked
2026-11-30), so no code was taken; ReduxOS's implementation is written from scratch.

## Boot clock (R41)
The device boots with its clock at 1970 (sun6i RTC); systemd advances it only to its own build date, older than
the image's `/etc/fstab`, so util-linux `mount` printed "fstab has been modified" though nothing edited it. The
image ships `/usr/lib/clock-epoch` (systemd ≥ 247 uses its mtime as the earliest boot time) and clamps both it
and `/etc/fstab` to `SOURCE_DATE_EPOCH`. QEMU starts the guest clock at 1970-02-10 and checks that first boot
leaves fstab unchanged and not newer than systemd's unit-load stamp. Ported from H700 PR #95.
