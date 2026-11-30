# Status

**Stage:** first light on a device (2026-11-30). The device images so far are **built in the H700 research repo**
(R33 / R33.1 LPDDR4), not yet by this repo's pipeline. Unit: Dale's **RG34XX_SP V2.0**, 2 GiB LPDDR4, original panel.
Every claim is tagged by evidence: `[D]` config/file, `[G]` static/disassembly, `[S]` source, `[V]` seen on the device
(how: UART log or photo). Anything the bench-2 UART log still has to show is marked **not verified**.

## Milestones
- [x] Build pipeline populated (`image/build-image.sh`, `tools/build-retroarch.sh`, cores, QEMU smoke) — desk
- [x] First QEMU boot of a generated image (`--ci` profile, Ubuntu QEMU kernel), green CI — desk/QEMU
- [x] **First boot on a real unit (LPDDR4, 2 GiB)** — `[V]` UART, bench 1 (R33, H700 `b4367a4`): SPL `DRAM: 2 GiB`,
      panel strap `PE6=0` → original-panel tree, root ext4 mounted, systemd to `graphical.target`, clean power-key poweroff
- [x] **Panel bring-up (RG34XX-SP original panel)** — `[V]` photo, bench 2 (R33.1): panel lit with a picture
      (bench 1 stayed black: display-engine IOMMU faults, fixed in R33.1). **Open:** the picture is rotated 90°
      (panel rotation not applied); other RG34XX-SP panels and other models not checked
- [ ] GPU (Panfrost GLES) confirmed on Mali-G31 — **partly:** RetroArch's RGUI main menu is drawn on the panel
      (`[V]` photo, bench 2), but which renderer drew it (GLES on Panfrost or a fallback) is **not verified** until the log
- [ ] First-boot per-unit key/PSK/machine-id regeneration confirmed — **not verified** (bench 1: `h700-firstboot` never
      ran; the R33.1 fix needs its lines in the bench-2 log)
- [ ] Firewall-enabled baseline confirmed — **not verified**
- [ ] Release image built by this repo (roadmap S1) — kernel and u-boot builds ported (#13, #14); device image not yet

## Bench 2 (2026-11-30, R33.1) — open until the UART log lands
- `[V]` photo: panel lit, RetroArch RGUI main menu drawn; RetroArch, not the Redux menu (expected before roadmap S4).
- Seen, to fix: **rotation 90°**; **clock** shows 15-10 15:58 (no RTC/NTP set).
- **Not verified:** no `sun50i-iommu … Page fault` lines; `h700-firstboot` lines (host keys, root grown, machine-id);
  renderer; which image was flashed (H700 tracker `.zst` `20ca49d6…ac347` built at `c2232fe`, or DR's later
  `08bd541f…`). Each result is recorded as `[V] <value> @ <image sha>` once the log confirms it.

## Notes
The build tooling was ported from a prior research line. Not yet here: the display layer and panel path, and the cores hatarib, yabasanshiro, easyrpg and
onscripter. The kernel builds from `kernel/` (no display), the bootloader from `uboot/`. CI runs the `--ci` profile (Ubuntu's generic kernel, QEMU only).

Known, desk-only findings:
- RetroArch links no desktop stack itself, but Ubuntu's FFmpeg brings X11/xcb **client** libraries into its
  load closure (no X server). Reported by the smoke test as info.
- noble's `cage` (fly-out OSK compositor) hard-depends on `xwayland`; it only starts if an X client connects.
