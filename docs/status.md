# Status

> Codes and tags on this page are explained in the [glossary](glossary.md).

**Stage:** first light on a device (2026-11-30). The device images so far are **built in the H700 research repo**
(R33 / R33.1 / R33.2 LPDDR4); this repo's pipeline built its first device image on 2026-12-01 (bench 4 card). Unit: the maintainer's **RG34XX_SP V2.0**, 2 GiB LPDDR4, original panel.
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
- [x] **GPU (Panfrost GLES) confirmed on Mali-G31** — `[V]` SSH, bench 3 (R33.2): RetroArch log
      `Renderer: Mali-G31 (Panfrost)`, KMS 720x480@60, Mesa `libgallium` mapped
- [x] **First-boot per-unit regeneration** — `[V]` UART, bench 2: `h700-firstboot` generated RSA, ECDSA and ED25519
      host keys, grew root 1,093,664,768 → 63,579,357,184 bytes and wrote its stamp; `first-boot-complete.target`
      reached; machine-id committed by systemd (`systemd-machine-id-commit`). No PSK on this image (no hotspot)
- [x] **Firewall-enabled baseline** — `[V]` SSH, bench 3: `inet reduxos` table, input policy drop; allows lo,
      established, ICMP, DHCP, SSH
- [ ] **Display keeps updating** — **FAIL, open (DISPLAY-FREEZE):** bench 3 found the picture freezes (see below)
- [ ] Release image built by this repo (roadmap S1) — kernel and u-boot builds ported (#13, #14); device image not yet

## Bench 2 (2026-11-30, R33.1 debug card) — **PASS** on all three bench-2 criteria

<p>
  <img src="img/device/bench2-retroarch-menu.jpg" alt="RetroArch RGUI main menu on the panel (bench 2)" width="45%">
  <img src="img/device/bench2-uart-boot.jpg" alt="UART: graphical.target, h700-boot-ok, Ubuntu 24.04.5 LTS login (bench 2)" width="45%">
</p>

Image: R33.1 at `c2232fe` (`[D]` `R33.1-c2232fe-SHA256SUMS`): `08bd541f…0e4d` = decompressed `.img`,
`20ca49d6…ac347` = `.img.zst`, same build; this is the card the maintainer flashed.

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

## Bench 3 (2026-12-01, R33.2) — 9 pass, 1 fail, **display freeze found**

Card: R33.2 (H700 `cb68e38`; `.img` `c110a944…22de3`, `.zst` `a5a70f5a…c232f`, Owner-approved). The UART lead broke at
13:58, so most rows ran over **Wi-Fi + SSH** on a copy of that image with an iwd profile and a debug-only diagnostics
service added on the PC (not the approved card file byte for byte). Results: Claudius letters 12-01-i/l/m
(Claudius-Maximus `letters/2026-12-01/`); `[V]` lines: H700 [`bench3-vrec-template.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/bench3-vrec-template.md).

| Row | Result | Evidence |
|---|---|---|
| B3-1 IOMMU, full boot | **pass**: 0 IOMMU faults, 0 page faults (the one pattern hit was `Default domain`) | `[V]` UART + SSH |
| B3-2 renderer | **pass**: `Mali-G31 (Panfrost)` | `[V]` SSH (RetroArch log) |
| B3-3 firewall | **pass** (above) | `[V]` SSH |
| B3-4 TF2 (R39) | **pass**: 116 GiB card → `mmcblk2p1`, mounted in ≈15 s; mounted **read-only** because `fsck.vfat -n` found a dirty boot sector (correct guard; card fault); 5780 games scanned; removal falls back to TF1 | `[V]` SSH |
| B3-5 time, `mount -a` | **pass**: NTP date, `mount -a` silent | `[V]` SSH |
| B3-6 Wi-Fi | **pass**: iwd joined in 19 s, 2.4 GHz, RSSI −65 dBm | `[V]` SSH |
| B3-7 audio | **pass** (speaker, as `player`, L then R); headphones not tested | `[V]` heard |
| B3-8 battery/thermal | **pass (provisional)**: discharging 53→52 %, zones 39.9–41.4 °C | `[V]` SSH |
| B3-9 boot entries (R40) | **pass**: default `quiet`, no earlycon; `debug` with earlycon + `loglevel=8` | `[V]` UART |
| B3-10 TF2 clock (R41) | **pass**: 0 `clk timeout` at 12 min, slot empty | `[V]` SSH |
| B3-11 pad (R34) | **FAIL**: `ReduxOS Gamepad` ABS_RX negative (rest ≈ −2120, range −3035…−8), outside 0–4096; buttons, X/Y/RY fine | `[V]` evtest |
| B3-12 RTC | **pass (record)**: pcf8563 = `rtc1`, no voltage-low; `hwclock` not in the image | `[V]` SSH |

- **DISPLAY-FREEZE (major, open):** the RetroArch menu stays on screen but stops updating (stale clock; buttons look
  dead). The input chain is fine end to end (evtest as `player`, RetroArch holds the combined pad). vblank IRQs arrive at
  ~60/s, but debugfs `dri/1/state` shows plane 1 on the same `fb` across reads: page flips stop landing. No DRM errors.
  Intermittent: display and buttons worked on the earlier UART boots. KR is reading the flip-done / vblank-event path
  (incl. R37's `&mixer0` IOMMU change). Next bench data: retroarch per-thread `wchan`, `dri/1/state` twice, `modetest -v`.
- **Small fixes (DR):** add `dale` to `adm` and `audio`; ship `util-linux-extra` (`hwclock`).
- **Bench 4** (first card built by this repo, `main` f7cb3ba; fallback dd7bfca) is approved and runs next; DISPLAY-FREEZE rows join it.

## Notes
The build tooling was ported from a prior research line. Not yet here: the panel driver (display layer ported, D1: DE33 + TCON + PWM by reference, panel bindings and trees, R37 `mixer0` IOMMU, `iommuoff` test entry; the panel init is category C, pending the panel path), and the cores hatarib, yabasanshiro, easyrpg and
onscripter. The kernel builds from `kernel/` (no display), the bootloader from `uboot/`. CI runs the `--ci` profile (Ubuntu's generic kernel, QEMU only).

Known, desk-only findings:
- RetroArch links no desktop stack itself, but Ubuntu's FFmpeg brings X11/xcb **client** libraries into its
  load closure (no X server). Reported by the smoke test as info.
- noble's `cage` (fly-out OSK compositor) hard-depends on `xwayland`; it only starts if an X client connects.
