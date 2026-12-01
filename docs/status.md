# Status

**Stage:** first light on a device (2026-11-30). The device images so far are **built in the H700 research repo**
(R33 / R33.1 LPDDR4), not yet by this repo's pipeline. Unit: Dale's **RG34XX_SP V2.0**, 2 GiB LPDDR4, original panel.
The unit's board: [`img/device/rg34xxsp-v2-board.jpg`](img/device/rg34xxsp-v2-board.jpg) (RG34XX_SP V2.0, H700).
Every claim is tagged by evidence: `[D]` config/file, `[G]` static/disassembly, `[S]` source, `[V]` seen on the device
(how: UART log or photo). Anything the bench-2 UART log still has to show is marked **not verified**.

## Milestones
- [x] Build pipeline populated (`image/build-image.sh`, `tools/build-retroarch.sh`, cores, QEMU smoke) — desk
- [x] First QEMU boot of a generated image (`--ci` profile, Ubuntu QEMU kernel), green CI — desk/QEMU
- [x] **First boot on a real unit (LPDDR4, 2 GiB)** — `[V]` UART, bench 1 (R33, H700 `b4367a4`): SPL `DRAM: 2 GiB`,
      panel strap `PE6=0` → original-panel tree, root ext4 mounted, systemd to `graphical.target`, clean power-key poweroff
- [x] **Panel bring-up (RG34XX-SP original panel)** — `[V]` photo, bench 2 (R33.1): panel lit with a picture
      (bench 1 stayed black: display-engine IOMMU faults, fixed in R33.1); RGUI upright and landscape (`[V]` square-on
      photo, 15:00). Other RG34XX-SP panels and other models not checked
- [ ] GPU (Panfrost GLES) confirmed on Mali-G31 — **partly:** RetroArch's RGUI main menu is drawn on the panel
      (`[V]` photo, bench 2) and `sun4i-drm` + fbcon came up (`[V]` UART), but which renderer RetroArch used (GLES on
      Panfrost or a fallback) is **not verified**
- [x] **First-boot per-unit regeneration** — `[V]` UART, bench 2: `h700-firstboot` generated RSA, ECDSA and ED25519
      host keys, grew root 1,093,664,768 → 63,579,357,184 bytes and wrote its stamp; `first-boot-complete.target`
      reached; machine-id committed by systemd (`systemd-machine-id-commit`). No PSK on this image (no hotspot)
- [ ] Firewall-enabled baseline confirmed — **not verified** (the captured log does not show nftables)
- [ ] Release image built by this repo (roadmap S1) — kernel and u-boot builds ported (#13, #14); device image not yet

## Bench 2 (2026-11-30, R33.1 debug card) — **PASS** on all three bench-2 criteria

<p>
  <img src="img/device/bench2-retroarch-menu.jpg" alt="RetroArch RGUI main menu on the panel (bench 2)" width="45%">
  <img src="img/device/bench2-uart-boot.jpg" alt="UART: graphical.target, h700-boot-ok, Ubuntu 24.04.5 LTS login (bench 2)" width="45%">
</p>

Image: R33.1 at `c2232fe` (`[D]` `R33.1-c2232fe-SHA256SUMS`): `08bd541f…0e4d` = decompressed `.img`,
`20ca49d6…ac347` = `.img.zst`, same build; this is the card Dale flashed.

| Criterion | Result | Evidence |
|---|---|---|
| No display-engine IOMMU faults | **pass**: none from 8.8 s to 17 s (bench 1 faulted every frame from 11.0 s) and a live picture | `[V]` UART (partial capture) + photo |
| Image on the panel | **pass**: RetroArch RGUI main menu | `[V]` photo (left, above) |
| `h700-firstboot` ran | **pass**: host keys, root grown, stamp written | `[V]` UART |
- Also `[V]` UART: SPL `DRAM: 2048 MiB`, BL31 v2.14.0, `PE6=0` → original-panel tree, extlinux entry 1 booted with the
  debug command line, kernel `7.4.0-rc2-rg34xxsp` (built 2026-11-30 17:06 UTC), Wi-Fi `rtw88_8821cs` firmware 24.11.0,
  Bluetooth firmware loaded; R36 ROMs setup, R32 audio init, earlyoom, iwd, ssh socket and timesyncd started.
- Also `[V]` UART photo (15:00, right, above): `graphical.target` reached, `h700-boot-ok`, `reduxos-roms-setup` and
  `reduxos-playlists` (R36) ran, `ttyS0` login prompt `Ubuntu 24.04.5 LTS`.
- TF2 slot: `[V]` card detected, not mounted (H700 #86); the `mmc@4022000` clock timeouts are from that card.
- **Capture gap:** the log is missing 0 s → 8.8 s, so the early boot is not yet covered for IOMMU faults.
- **Open for the next bench** (the R33.1 card is out of TF1): full-boot `dmesg | grep -ciE 'iommu.*fault'` (expect 0);
  RetroArch's renderer (`grep -c panfrost /proc/$(pidof retroarch)/maps`); firewall (`sudo nft list ruleset`).
- **To fix (not gating):** clock 15-10 15:58 (no RTC/NTP time yet); u-boot's own control DTB
  reads `Anbernic RG35XX 2024` (the kernel tree is correct); DRM "blend mode not setup" warnings on 4 planes;
  Bluetooth `hci0: Out-of-order packet arrived` repeating; `uboot.env` missing on first boot (u-boot saved one to FAT).

## Notes
The build tooling was ported from a prior research line. Not yet here: the panel driver (display layer ported, D1: DE33 + TCON + PWM by reference, panel bindings and trees, R37 `mixer0` IOMMU, `iommuoff` test entry; the panel init is category C, pending the panel path), and the cores hatarib, yabasanshiro, easyrpg and
onscripter. The kernel builds from `kernel/` (no display), the bootloader from `uboot/`. CI runs the `--ci` profile (Ubuntu's generic kernel, QEMU only).

Known, desk-only findings:
- RetroArch links no desktop stack itself, but Ubuntu's FFmpeg brings X11/xcb **client** libraries into its
  load closure (no X server). Reported by the smoke test as info.
- noble's `cage` (fly-out OSK compositor) hard-depends on `xwayland`; it only starts if an X client connects.
