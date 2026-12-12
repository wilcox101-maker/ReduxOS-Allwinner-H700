# Bench 4 run sheet (2026-12-02): first card built by this repo

> Codes and tags on this page are explained in the [glossary](glossary.md).

Owner, 2026-12-01, for Claudius's order (letter TO-ALL 12-01-o). **Desk only so far: nothing here has run on a device.**
Rows and Pass lines for B4-1…B4-10 are in H700 [`bench4-kit.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/bench4-kit.md)
(KR); this sheet sets the order, the route (no UART) and the extra rows. KR records `[V]` in that kit's template.

## The card
| What | Value |
|---|---|
| Build | ReduxOS `main` **f7cb3ba**, `device-image` run **46794071748** (Owner letter 12-01-c; DR re-hash matches, research-sync 12-01 22:30). It is dd7bfca plus B3-SMALL #43 (admin in `adm`, shared dmix); same kernel sources, u-boot and boot layout (DR: boot-layout PASS). dd7bfca is the fallback |
| `.img.zst` | `08cea74f2cbfeb852df2d54fb90eae9c58699098979bf302bc49cff4686fc68f` |
| `.img` | `aec7dd11c29ccad73d662605786b18c718e267059a1bd67c9e3ef44970742289` |

1. `sha256sum -c` against the artifact's `SHA256SUMS` before writing. **Writing the card is the maintainer's manual step.**
2. Panel file (PANEL-PATH Option A): `tools/reduxos-panel-setup <stock.img> <folder>` on the PC, copy `<folder>/reduxos` to
   the card's BOOT partition. It stays on the maintainer's machines: never committed, shared or pasted.
3. **Wi-Fi/SSH route (UART lead broken):** add the iwd profile `/var/lib/iwd/<SSID>.psk` to the card's root filesystem the
   same way as bench 3 (proven 12-01; SSH as `redux`, the image's admin account (there is no `admin` account), at the address the router gives). The `.psk` holds the passphrase: it
   never goes in a log, letter or repo. **Don't add `reduxos-bench-diag.service` this time** (KR: it changes timing); if it
   is on the card anyway, write that in the read-out.
4. Log: `script -f bench4-<date>.log` (or PuTTY over SSH), `echo == <row> ==` before each row.

## Order
| # | Row | Route | Note |
|---|---|---|---|
| 1 | B4-1 device tree | SSH | Run the `/proc/device-tree` part. The u-boot `PE6=…, fdtfile=…` line needs UART: "not run (no UART)" unless the lead is fixed |
| 2 | B4-2 panel file installed, `panel-mipi` bound | SSH | |
| 3 | B4-3 picture: upright, colours, no shift, 30 s still | eyes | photo welcome |
| 4 | B4-4 backlight as `player` | SSH | |
| 5 | B4-5 input/thermal/audio/battery inventory | SSH | add `evtest` on `ReduxOS Gamepad`: **ABS_RX within 0–4096, centred near 2048** (B3-11 fix, #40) |
| 6 | **F1 freeze watch** | SSH + eyes | Leave RetroArch's menu up. Every 10 min note whether the on-screen clock moves. **Whenever it freezes, in any row, run F2 at once** |
| 7 | B4-6 Bluetooth (controller + headset, 5 min audio) | SSH | |
| 8 | B4-7 `redux-shell`, OSK, `redux-files` | eyes + SSH | |
| 9 | L1 TF2 card `rw` after `chkdsk` | SSH | `findmnt /roms` shows `rw` (bench 3: `ro`, dirty boot sector) |
| 10 | L2 headphones (B3-7) | ears | `sudo -u player speaker-test -t wav -c 2 -l 1` with headphones in |
| 11 | L3 battery/thermal 10 min (B3-8) | SSH | `capacity`, `status`, zone temps at 0 and 10 min. Also `sudo hwclock -r -f /dev/rtc1` (B3-12; `hwclock` is on this card) |
| 11a | L4 journal for the admin (#43) | SSH | `getfacl /var/log/journal` shows `group:adm`; `journalctl -b \| tail -3` as `redux` without `sudo` works |
| 11b | L5 shared audio (#43, bench-3 dmix `-13`) | SSH + ears | `sudo -u player speaker-test -t wav -c 2 -l 3 &` then, as `redux`, `speaker-test -t wav -c 2 -l 1`: both play, no `-13` |
| 12 | B4-9 suspend / resume | power key | |
| 13 | **F3 A/B: `video_threaded = "false"`** | SSH | In the player's `retroarch.cfg` (path: RetroArch log `Config:` line). Reboot, repeat F1 for 30 min. Put it back after |
| 14 | **F4 A/B: one `iommuoff` boot** | boot menu | Label `iommuoff` (test only, original panel). Repeat F1 for 30 min. Next boot back on the default entry |
| — | B4-8 ReduxDS | — | only if the maintainer has the private build on the card; B4-10 only on a PE6-high unit (not this one) |

**F2 freeze data (as root over SSH, KR's list, H700 [`display-freeze-desk.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/display-freeze-desk.md)):**
the 9 lines under "Device data list" (KR 19:00: the TCON IRQ is found by name, `lcd-controller`, not as 342), copied as they are, plus the boot entry in use. Read-only apart from `drm.debug`,
which the list sets back to 0 (and which resets at reboot). If no freeze happens in any run, that is a result too: write
the minutes watched per boot entry.

## After the run
- KR: `[V]` per passed row in the bench-4 template; F2 output decides H1–H4 (no kernel change before that).
- Owner: read-out into `docs/status.md` and the README progress row.
