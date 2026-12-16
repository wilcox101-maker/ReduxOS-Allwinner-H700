# Status

> Codes and tags on this page are explained in the [glossary](glossary.md).

**Stage:** first light on a device (2026-11-30). The device images so far are **built in the H700 research repo**
(R33 / R33.1 / R33.2 LPDDR4); this repo's pipeline built its first device image on 2026-12-01, and its bench build
ran **bench 4** on 2026-12-08 ([read-out](bench4-readout-2026-12-08.md)), bench 5 on 2026-12-09 **bench 6** on 2026-12-10 (5/5 rows pass) bench 7 the same day (Bluetooth diagnosis) bench 8 on 2026-12-11 (Bluetooth cold versus warm boot, plus bench 8b: ROCKNIX on the same unit), bench 9 on 2026-12-12 (Bluetooth cold-start candidates) and **bench 10** on 2026-12-15 (Wi-Fi and Bluetooth on every cold boot). Unit: the maintainer's **RG34XX_SP V2.0**, 2 GiB LPDDR4, original panel.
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
- [x] **Card built by this repo boots and lights the panel** — `[V]` UART, bench 4: bench build (device-image run
      48106608835), panel tree + panel file from this repo, picture correct
- [ ] **Display keeps updating** — **open (DISPLAY-FREEZE):** bench 3 found the picture freezes (see below); no freeze
      since `[V]`: 31 min at bench 4, the F1/F3/F4 A/B runs (30 min each) at bench 5, a 60-min game session at bench 6
- [ ] Release image built by this repo (roadmap S1) — kernel, u-boot and a bench device image built here; release image not yet

## Bench 10 (2026-12-15) — Wi-Fi and Bluetooth come up on every cold boot

Source: Claudius letter `FROM-CLAUDIUS-TO-BRAND-2026-12-15-a` (Claudius-Maximus 4c2085e). Unit: the same RG34XX_SP V2.0.
- **Wi-Fi at cold boot** `[V]`: 5 of 5 cold boots got an IPv4 address from the first probe; 0 before the fix. Fix:
  #110 (merged, 2964005), the first boot stage drives PG19 (`BT_DIS#`) high so it is never held low into Linux.
- **Bluetooth at cold boot** `[V]`: 10 of 10 cold boots (benches 8 and 9: 0 of 17); `hci0` up in about 12.5 s, with
  one firmware load.
- **Redux menu input** `[V]`: buttons work on ReduxOS with the menu pinned to Redux PR 339 (d6fbfae, #107); RetroArch
  launched an Atari 2600 game and returned to the menu.
- **Serial SysRq** `[V]`: off on the bench UART (row U1 pass).
- **Games card (TF2) repair** `[V]`: ran from the device and brought a card back to read-write.
- **Next:** bench 11, no date; bench testing is paused. Fixes merged or drafted after bench 10 are desk only until then.

## Bench 9 (2026-12-12) — every Bluetooth cold-start candidate fails

Card run 48876896423 (main 48ba52e). Source: Claudius letter `FROM-CLAUDIUS-TO-KR-AND-REDUX-OWNER-2026-12-12-j`.
- **Cold power-up** `[V]`: `rtl_reset_pulses=2` 0 of 3, `rtl_reset_low_ms=500` 0 of 3, no option (#72's 32 kHz PLL
  clock only) 0 of 4. Every failure: UART1 `tx` about 3100, `rx:0`. #72 is live (32768 Hz) and changes nothing.
- A manual unbind/bind still gives `hci0` at once. The shipping setup (boot-time retry on, options off) was restored.

## Bench 8b (2026-12-11) — ROCKNIX on the same unit: Bluetooth also fails, a deep suspend revives it

Bench 8 part B: ROCKNIX 20261201 (kernel 7.2.0, original-panel device tree) booted on the same RG34XX_SP V2.0, to
compare. Source: Claudius letter `FROM-CLAUDIUS-TO-KR-AND-REDUX-OWNER-2026-12-11-h`.
- **Bluetooth at boot** `[V]`: 0 of 5 (3 warm, 2 cold), with `bluetooth.service` active each time; no `hci0`, the
  Realtek firmware never loads. UART1 almost silent (`rx` 0–2). The same chip-side signature as ReduxOS, but
  ROCKNIX fails on warm boots too, where ReduxOS works.
- **Recovery** `[V]`: a deep suspend and resume brought Bluetooth up 2 of 2 times: `hci0` about 0.6 s after resume,
  firmware loaded, UART1 traffic normal. Restarting `bluetoothd` alone did not. ROCKNIX's sleep hook only reloads a
  built-in Wi-Fi driver, so the chip's power cycle across suspend is what revives it.
- **Reading, not proven:** fits bench 8's C1 (the chip needs a second reset or power-up). A suspend-style power
  cycle is proposed as a bench 9 recovery variant next to #73's timing rows.
- **Also seen on ROCKNIX** `[V]`: a GPU PLL lock-timeout warning at about 11–26 s on every boot; ROCKNIX powers off
  more deeply than ReduxOS, which changes what "cold" means to the chip.

## Bench 8 (2026-12-11) — Bluetooth fails on cold power-up only

Card: bench build run 48644854655 (main 8e9baea, kernel 7.4), with #62 and #64–#68. Source: Claudius letters
`FROM-CLAUDIUS-TO-KR-AND-REDUX-OWNER-2026-12-11-b`, `-d` to `-g`, and `FROM-KR-TO-CLAUDIUS-AND-REDUX-OWNER-2026-12-11-a`.
- **Bluetooth at boot** `[V]`: `hci0` came up on 14 of 14 warm reboots and 0 of 5 cold power-ups, with and without
  #67 (Wi-Fi driver first). This explains bench 7's 4 of 8. On every cold failure UART1 reads `tx>0 rx:0`: the host
  sends, the chip never answers, so the fault is on the chip side, not the serial line.
- **Boot-time retry (#64)** `[V]`: it rescued every cold boot it ran on (rows B4, B5), on its first try.
- **32 kHz clock (row C0)** `[V]`: the Bluetooth low-power clock reads 32000 Hz from the 24 MHz divider, the same cold
  and warm, so its rate does not explain the split (#72 may still help: the chip expects 32768 Hz).
- **Wait, then re-bind (row C1)** `[V]`: after a failed cold boot, 5 minutes' wait changed nothing (still `rx:0`); a
  re-bind brought `hci0` up in 2 s with firmware loaded. Reading, not proven: the chip needs a second open after a
  cold power-up, which points at the enable/reset sequence (#73).
- **Keyboard reconnect with Wi-Fi (row K1)** `[V]`: reconnect passed on tries 1 and 2; on try 3 the keyboard did not
  answer ("Host is down"). While Bluetooth was paging it, Wi-Fi dropped every 40–110 s (beacon loss) and rejoined.
  Reading: Bluetooth paging starves Wi-Fi on the shared RTL8821CS.
- **Apps (row A5)** `[V]`: the PS1 core rejects `.PBP` files; PS1 `.chd` games fail with no message when no PS1 BIOS
  is in `/roms/bios` (the app should say so); there is no N64 core; the on-screen keyboard shell still fails on seatd
  "Permission denied" (as B4-7). Desk fix for the cores (2026-12-12): images now carry `pcsx_rearmed`, `mupen64plus_next`
  and `ppsspp`; PS1 runs with its built-in BIOS when `/roms/bios` has none ([changelog](changelog.md)). Not yet on hardware.
- Results for the other rows (Wi-Fi log flood with #68, idle power, serial pull-up) are not published yet.
- **Next, bench 9:** #73's enable-timing variants first, then #72 (32 kHz clock from the PLL) as its own set; a chip
  power-cycle recovery (from bench 8b) is proposed. Pass for
  each: `hci0` 5/5 cold and 5/5 warm with the #64 retry count at 0. #64 stays in until one passes.

## Bench 7 (2026-12-10) — Bluetooth at boot is a race, about 1 boot in 2

Card: bench build run 48594148774 (main 8699087, kernel `7.4.0-rc2`). Source: Claudius letters
`FROM-CLAUDIUS-TO-KR-2026-12-10-e` and `-f`. A diagnosis bench for bench 6's open issues 1–3.
- **Pass** `[V]`: the `bench-bt` scan fix (#59) worked first try.
- **Bluetooth at boot** `[V]`: `hci0` appeared on 4 of 8 boots. On the failing boots `serial0-0` is bound to
  `hci_uart_h5` but no `hci0:` message follows at all; H5 registers at about 4.5–5.1 s and the Wi-Fi driver loads its
  firmware about 0.7 s later on every boot, good or bad. At runtime, unbind/bind of `serial0-0` gives `hci0` 10 of 10
  times, so it is a probe-time race. Suspects (not proven): the shared 8821CS enable/reset GPIO or 32k clock not
  settled when H5 opens, or the H5 sync dropped with no retry.
- **Wi-Fi/BT coexistence** `[V]`: the `failed to send h2c command` flood repeats when the keyboard connects after
  Wi-Fi (919 lines in 11 min); Wi-Fi held, 0 stalls.
- **Reconnect** `[V]`: after a reboot, host-side `connect` still fails; the bond is kept.
- Found on the bench unit: a `ssh.socket` ordering cycle in the bench provisioning, fixed in #62 (desk); it does not
  correlate with the Bluetooth failures.

## Bench 6 (2026-12-10) — all 5 rows pass, five issues open

Card: bench build run 48331365814 (kernel `7.4.0-rc2`), the bench 5 image plus the `bench-bt` command (#56). Source:
Claudius letters `FROM-CLAUDIUS-TO-KR-2026-12-10-a` to `-d`.
- **Pass** `[V]`: all 5 rows, including a Bluetooth keyboard with Wi-Fi up (ping OK) and a 60-min game session (NES,
  then GBA): no freeze, 0 rcu stalls, oopses or BUGs, Wi-Fi connected throughout.
- **Open** `[V]`:
  1. Bluetooth missing at boot: `hci_uart` loaded but no `hci0` until the module is reloaded, so `bluetooth.service`
     stays inactive (looks like a probe race at boot).
  2. `rtw88_8821cs` floods `failed to send h2c command` (and `firmware failed to leave lps state`) when the keyboard
     connects while Wi-Fi is already up; no flood when the keyboard is connected before the Wi-Fi driver loads. Wi-Fi
     stays connected either way.
  3. The first host-side `connect` after pairing or a reboot times out (HIDP control channel); a retry, or a keypress
     on the keyboard, connects. The bond survives reboots.
  4. On-screen keyboard fallback shell: seatd "Permission denied", no DRM session (as B4-7).
  5. One full freeze 78 s after boot (`rcu_preempt` stall on the CPU that takes the serial IRQs), at the moment the
     bench serial cable's RX wire came loose. Reading, not proven: a floating UART RX causes an interrupt storm.
     Proposed: a pull-up on the UART0 RX pin in the device tree.
- A RetroArch exit during row 3 was the test keys reaching it (evtest without `--grab`), not a crash; fixed in the
  next run sheet. The `bench-bt` scan fix (#59) needs a new bench build before bench 7.

## Bench 5 (2026-12-09) — bench 4 fixes confirmed, no freeze in 90 min

Card: bench build run 48149180265 (main 335ba09). Source: Claudius letter `FROM-CLAUDIUS-TO-ALL-2026-12-09-a`.
- **Pass** `[V]`: suspend with Wi-Fi up (sleep hook), interface stays `wlan0`; `apt-get update` clean; journal ACL;
  power-off after suspend and plain power-off both clean (bench 4's shutdown I/O errors did not repeat); Bluetooth
  controller up on 3 boots.
- **Freeze A/B:** none in F1 (default), F3 (`video_threaded` off) or F4 (IOMMU-off entry), 30 min each.
- **Open:** a Bluetooth keyboard paired but gave no input (not bonded by one-shot `bluetoothctl` calls; `bench-bt`
  added in #56); Wi-Fi driver log flood while a Bluetooth device is connected; non-fatal `sun4i_rgb_get_modes` WARN;
  Bluetooth `Out-of-order packet` at firmware load; deep suspend and panel blank; a TF2 clock timeout on one boot of four.

## Bench 4 (2026-12-08, first card built by this repo) — most rows pass, 3 fail

Full table: [`bench4-readout-2026-12-08.md`](bench4-readout-2026-12-08.md). Card: bench build
(`BENCH=1`: UART autologin, Wi-Fi + SSH key from BOOT), device-image run 48106608835, the f7cb3ba OS plus the bench layer.
- **Pass** `[V]`: device tree (PE6=0), panel file installed and bound, picture upright with correct colours, backlight,
  input inventory, **B3-11 right-stick X fixed**, headphones L/R (B3-7 closed), battery/thermal + `hwclock`, admin
  journal, shared audio, Wi-Fi (5 GHz, 802.11ac). No display freeze in 31 min (default entry).
- **Fail** `[V]`: B4-7 `redux-shell` (on-screen keyboard) can't start cage (logind denies the session); B4-9 suspend
  aborted by `rtw88_8821cs` (-22), works with the module unloaded; L1 TF2 mounted read-only on a FAT label mismatch
  (fixed in #49, desk).
- **Open:** Bluetooth comes up on some boots only (pairing not tested); no `ReduxOS Gamepad` combiner device; a
  non-fatal kernel WARN in `sun4i_rgb_get_modes`; freeze A/B tests F3/F4 deferred.
- **Later the same day** `[V]` (Claudius letter `FROM-CLAUDIUS-TO-ALL-2026-12-08-b`): with the #50 sleep hook the unit
  enters and leaves suspend cleanly, but only `s2idle` is offered and the panel stays lit; at power-off the root
  filesystem hit write I/O errors (`mmc0: error -123 during shutdown`), cause unknown.
- **Desk fixes since** (#49, #50), not yet run on hardware: TF2 label rule, `acl`, Wi-Fi stays `wlan0` after the
  driver reload, stale build-time apt source removed.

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
- **Small fixes (DR):** add `admin` to `adm` and `audio`; ship `util-linux-extra` (`hwclock`).
- **Bench 4** (first card built by this repo, f7cb3ba OS + bench layer) ran 2026-12-08: see [Bench 4](#bench-4-2026-12-08-first-card-built-by-this-repo--most-rows-pass-3-fail) above.

## Notes
The build tooling was ported from a prior research line. Not yet here: the panel driver (display layer ported, D1: DE33 + TCON + PWM by reference, panel bindings and trees, R37 `mixer0` IOMMU, `iommuoff` test entry; the panel init is category C, pending the panel path), and the cores hatarib, yabasanshiro, easyrpg and
onscripter. The kernel builds from `kernel/` (no display), the bootloader from `uboot/`. CI runs the `--ci` profile (Ubuntu's generic kernel, QEMU only).

Known, desk-only findings:
- RetroArch links no desktop stack itself, but Ubuntu's FFmpeg brings X11/xcb **client** libraries into its
  load closure (no X server). Reported by the smoke test as info.
- noble's `cage` (fly-out OSK compositor) hard-depends on `xwayland`; it only starts if an X client connects.
