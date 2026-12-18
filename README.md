<p align="center">
  <img src="docs/assets/ReduxOS-banner-turn.svg" alt="ReduxOS — Allwinner H700" width="100%">
</p>

<h1 align="center">ReduxOS — Allwinner H700</h1>

<p align="center"><em>Handheld Freedom. Hardware Unlocked.</em></p>

**A clean, ground-up Ubuntu 24.04 LTS (Noble Numbat) build for Allwinner H700 handhelds (Anbernic RG-series).**

ReduxOS is built entirely from open Ubuntu 24.04 and upstream source. It carries **nothing** from the
Anbernic stock firmware — no vendor binaries, no stock BIOS, no device-lock, no shared factory credentials.
A completely wide-open base, on hardware you own, that you can read, rebuild, and change.

> **Status: early.** First light on a real device was 2026-11-30, on an RG34XX_SP V2.0, with the R33.1 image built in
> the H700 research repo. On 2026-12-08 the first card built by this repo's own pipeline (a bench build, not a
> release image) ran bench 4 on the same unit: most rows pass, three fail, see [the read-out](docs/bench4-readout-2026-12-08.md).
> Bench 6 (2026-12-10) passed all 5 rows, including a 60-minute game session with no freeze; five issues stay open.
> Bench 7 (same day) narrowed the top one: Bluetooth comes up at boot on about half of boots (4 of 8).
> Bench 8 (2026-12-11) split it by boot type: Bluetooth comes up on every warm reboot (14 of 14) but on no cold
> power-up (0 of 5) unless the boot-time retry re-opens it, which worked on its first try every time.
> Bench 8b (same day) booted ROCKNIX on the same unit for comparison: its Bluetooth failed on all 5 boots, warm and
> cold, and came back after a deep suspend, which points at a chip power cycle as the recovery to test next.
> There is no download yet: today you build the image yourself (see [Quick start](#quick-start-build)).
> Desk-only findings are marked as such throughout. Details: [`docs/status.md`](docs/status.md),
> [`docs/roadmap.md`](docs/roadmap.md), [`docs/changelog.md`](docs/changelog.md).

**Website:** <https://wilcox101-maker.github.io/ReduxOS-Allwinner-H700/>

**Jump to:** [What it is](#what-it-is) · [Why 24.04](#what-moving-to-2404-means-for-you) ·
[Hardware](#supported-hardware-h700-family--validate-per-unit) · [Progress](#progress) ·
[Quick start](#quick-start-build) · [Docs](#documentation) · [Licence and credits](#licence-and-credits)

## What it is
- **Base:** Ubuntu 24.04 LTS (Noble), `arm64`/aarch64, built from a package manifest — no stock rootfs.
- **Kernel:** mainline-track Linux for the H700 (own config/device tree), not a vendor kernel.
- **Graphics:** KMS/GLES via **Mesa Panfrost** (Mali-G31 Bifrost). No proprietary GPU blob.
- **Frontend:** source-built RetroArch (KMS/EGL/GLES, ALSA) and open libretro cores. No bundled commercial BIOS.
- **Built from pinned, open sources:** every byte traces to an upstream source (pinned to an exact version) or a
  script in this repo.

## What moving to 24.04 means for you
If you own one of these handhelds, here's what a ground-up **Ubuntu 24.04 (Noble)** base gives you over the
stock firmware:

- **A modern, supported base.** Ubuntu 24.04 LTS — years of security updates, current libraries and toolchain,
  not a frozen vendor build.
- **Better graphics.** Mesa 24.x **Panfrost** for the Mali-G31 (KMS/GLES) — more mature than the stock stack,
  with no proprietary GPU blob.
- **Your device is yours.** No vendor device-lock (the stock "deeplayer" anti-tamper), no reboot-on-tamper,
  nothing tying apps to a vendor kernel. You decide what runs.
- **Secure by default — and per-unit.** SSH is **off** until you add your own key (no password login, ever);
  SSH host keys and `machine-id` are generated **per unit on first boot**; the firewall is **on** with inbound
  default-deny. None of the stock firmware's shared factory credentials.
- **Open and rebuildable.** Everything builds from source and is documented (GPL-2.0-only) — you can read it, change
  it, and build your own image.
- **Year-2038 safe** (64-bit `time_t` on arm64), and **no telemetry** — nothing phones home.

Honest trade-offs: it's a clean build, so you **bring your own games/BIOS** (legally); a few sandboxed ports
may need an AppArmor tweak (24.04 restricts unprivileged user namespaces); and the newer stack is a little
larger on disk. Full technical detail: [`docs/ubuntu-2404-notes.md`](docs/ubuntu-2404-notes.md).

## Supported hardware (H700 family — validate per unit)
Allwinner **H700** SoC (4× Cortex-A53, Mali-G31).

- **Tested on a real device:** Anbernic **RG34XX-SP** (board V2.0, 2 GiB LPDDR4, original panel) — one unit so far.
- **Targets, not yet tested:** other RG34XX-SP panels and other H700 models (RG35XX-H/Plus/SP/2024, RG28XX,
  RG40XX, etc.).

Panel, DRAM size, and WiFi module vary per unit — see [`docs/hardware.md`](docs/hardware.md).
**Do not drive an unidentified panel.**

## What this project deliberately does NOT contain
This is the point of a ground-up build — see the full table in
[`docs/risks-eliminated.md`](docs/risks-eliminated.md). In short, ReduxOS ships **none** of:
- Anbernic stock firmware, rootfs, or `appfs`; any vendor binary or blob.
- Any commercial / console BIOS or ROM.
- The stock device-lock ("deeplayer") or any dependency on it.
- Shared factory credentials (SSH host keys, root password, Wi-Fi PSK) — ReduxOS generates these per unit.

The in-house NDS work, "ReduxDS", is a **separate** project, private until it is published, and is not bundled in
this image. ReduxOS carries a
generic hook that installs it as an optional app on dual-screen hardware, or offers it on other hardware, once it is
published ([`docs/optional-apps.md`](docs/optional-apps.md)).

## Progress
Codes such as R33.1, B3-11 or S1 are explained in the [glossary](docs/glossary.md). `[V]` means checked on a
real device; everything else is desk or QEMU work.

<p align="center">
  <img src="docs/img/device/bench2-retroarch-menu.jpg" alt="RetroArch's RGUI main menu on the RG34XX-SP panel, ReduxOS bench 2" width="48%">
  <img src="docs/img/device/bench2-uart-boot.jpg" alt="UART console: graphical.target reached, h700-boot-ok, Ubuntu 24.04.5 LTS login" width="48%">
</p>
<p align="center"><sub>Bench 2, 2026-11-30, on the test RG34XX_SP V2.0: RetroArch on the panel (left); UART boot to the
Ubuntu 24.04.5 LTS login (right).</sub></p>

<p align="center">
  <img src="docs/img/device/rg34xxsp-console-tty1.jpg" alt="RG34XX-SP panel showing the ReduxOS console: Ubuntu 24.04.5 LTS, kernel 7.4.0-rc2-rg34xxsp aarch64, tty1 automatic login as player" width="48%">
  <img src="docs/img/device/rg34xxsp-v2-board.jpg" alt="The opened test unit: RG34XX_SP V2.0 board with the Allwinner H700" width="48%">
</p>
<p align="center"><sub>The same test unit: the console on its own panel, Ubuntu 24.04.5 LTS on kernel <code>7.4.0-rc2-rg34xxsp</code>
(aarch64), tty1 logged in automatically as the unprivileged <code>player</code> user (left); the unit opened, an
Allwinner H700 on the RG34XX_SP V2.0 board (right).</sub></p>

<p align="center">
  <img src="docs/img/device/bench6-bt-keyboard.jpg" alt="Bench 6: the RG34XX-SP running a game on its panel, a folding Bluetooth keyboard in front of it" width="60%">
  <img src="docs/img/device/bench6-uart-cable.jpg" alt="Bench 6: the bench serial cable entering the side of the RG34XX-SP" width="32%">
</p>
<p align="center"><sub>Bench 6, 2026-12-10, the same unit: a game on the panel with the Bluetooth keyboard used for the bench rows
(left); the bench serial (UART) cable at the unit's side, whose RX wire coming loose matched bench 6's one freeze (right).</sub></p>

| Date | Milestone | Evidence |
|---|---|---|
| 2026-11-30 | **Bench 1:** first boot on a real unit (R33): 2 GiB DRAM, systemd to `graphical.target`, clean poweroff; panel stayed black (display-engine IOMMU faults) | `[V]` UART |
| 2026-11-30 | **Bench 2, first light** (R33.1): picture on the panel, no IOMMU faults in the captured log, per-unit first boot (host keys, root grown) | `[V]` photo + UART |
| 2026-12-01 | Merged into this repo: R40 debug boot entry (#20), D1 display layer + R37 `mixer0` IOMMU (#22), R39 TF2 games card + R41 boot-clock floor (#24), PANEL-A panel path (#25) | desk / QEMU |
| 2026-12-01 | **Bench 3** (R33.2, mostly over Wi-Fi/SSH): pass on full-boot IOMMU (0 faults), GPU renderer `Mali-G31 (Panfrost)`, firewall, TF2 games card, NTP time + `mount -a`, Wi-Fi (iwd), speaker, boot entries, TF2 clock floor, PCF8563 clock; battery/thermal provisional. **Fail:** right-stick X reads negative (B3-11). **Known issue: the menu display freezes** (page flips stop landing), under desk investigation | `[V]` device (SSH, UART, heard) |
| 2026-12-08 | **Bench 4**, first card built by this repo (bench build, device-image run 48106608835): pass on the panel path from this repo (tree, panel file, picture correct), backlight, right-stick X (B3-11 fixed), headphones (L/R), shared audio, admin journal, battery/thermal + RTC, Wi-Fi at 5 GHz; no display freeze in 31 min. **Fail:** on-screen keyboard shell can't start (B4-7), suspend with Wi-Fi loaded (B4-9), TF2 read-only on a label mismatch (fixed, desk). Bluetooth intermittent; freeze A/B tests deferred. [Read-out](docs/bench4-readout-2026-12-08.md) | `[V]` UART + Wi-Fi |
| 2026-12-08 | Merged: bench build option + TF2 label fix (#49); suspend sleep hook for Wi-Fi, `acl`, `wlan0` kept across driver reload, stale apt source removed (#50); rotating crowned-gear README banner (#51) | desk |
| 2026-12-09 | **Bench 5** (bench build run 48149180265): pass on the bench 4 desk fixes (suspend with Wi-Fi up via the sleep hook, stays `wlan0`; `apt-get update` clean; journal ACL), clean power-off after suspend and plain power-off, Bluetooth controller up on 3 boots. **No display freeze** in the three 30-min A/B runs (default, `video_threaded` off, IOMMU-off entry). A Bluetooth keyboard paired but gave no input (not bonded) | `[V]` UART + Wi-Fi |
| 2026-12-09 | Merged: `bench-bt` pairs and bonds a Bluetooth device in one command (#56); read-only A/B system image, phase 0, QEMU only (#57, #58) | desk / QEMU |
| 2026-12-10 | **Bench 6** (bench build run 48331365814, kernel 7.4.0-rc2): **all 5 rows pass**. Bluetooth keyboard and Wi-Fi work together; 60-min game session (NES, then GBA) with no freeze, no kernel errors, Wi-Fi connected throughout. **Open:** Bluetooth missing at boot until its driver is reloaded; Wi-Fi driver log flood when the keyboard connects after Wi-Fi (Wi-Fi stays up); first host-side keyboard connect times out (retry works); on-screen keyboard shell can't start; one full freeze when the serial cable's RX wire came loose (UART hardening proposed) | `[V]` UART + Wi-Fi |
| 2026-12-10 | Merged: `bench-bt` counts only a real discovery event (#59), for the next bench build | desk |
| 2026-12-10 | Merged: GitHub Pages project site in `docs/` (#61); bench build `ssh.socket` ordering cycle fixed (#62) | desk |
| 2026-12-10 | **Bench 7** (bench build run 48594148774, main 8699087, kernel 7.4.0-rc2), Bluetooth diagnosis: `bench-bt` fix (#59) worked first try. **Bluetooth at boot: up on 4 of 8 boots**; on the others the serial device is bound but the controller never appears. Rebinding it at runtime brings it up 10 of 10 times, so it is a probe-time race. Wi-Fi driver log flood repeats when the keyboard connects after Wi-Fi (Wi-Fi held, 0 stalls); the first host-side reconnect after a reboot still fails (bond kept) | `[V]` UART + Wi-Fi |
| 2026-12-10 | Merged: Bluetooth re-bind at boot when `hci0` is missing (#64), ROCKNIX's H700 kernel fixes that apply here (#65), UART0/UART1 pin pull-ups (#66), Wi-Fi driver probed before Bluetooth (#67), Wi-Fi deep power-save off (#68) | desk |
| 2026-12-11 | **Bench 8** (bench build run 48644854655, main 8e9baea, kernel 7.4), Bluetooth at boot: **up on 14 of 14 warm reboots, 0 of 5 cold power-ups**, with or without #67. On a cold power-up the chip never answers the host (serial `rx:0`); waiting 5 minutes does not help, a re-bind brings it up in 2 s. The boot-time retry (#64) rescued every cold boot it ran on, on its first try. The 32 kHz Bluetooth clock reads the same cold and warm, so it is not the split. A keyboard reconnect passed twice, then failed on the third try while Wi-Fi dropped and rejoined every 40–110 s. App side: PS1 `.PBP` files are rejected, PS1 `.chd` games fail with no message when no BIOS is present, no N64 core, on-screen keyboard shell still can't start. Results for the other rows are not published yet | `[V]` UART + Wi-Fi |
| 2026-12-11 | **Bench 8b**, comparison on the same unit: ROCKNIX 20261201 (kernel 7.2.0, original-panel device tree). **Bluetooth at boot 0 of 5** (3 warm, 2 cold): the same chip-side silence as ReduxOS (serial `rx` near 0, no firmware load), but ROCKNIX fails warm too. **A deep suspend and resume brought Bluetooth up 2 of 2 times** (`hci0` about 0.6 s after resume, firmware loaded); restarting the Bluetooth service alone did not. Reading: the chip needs a power cycle or second reset after start-up. Also seen on ROCKNIX: a GPU clock lock warning at about 11–26 s on every boot | `[V]` UART + SSH |
| 2026-12-11 | Merged for bench 9: Bluetooth 32 kHz clock taken from the PLL (#72); Bluetooth enable timing as module options, defaults unchanged (#73) | desk |
| 2026-12-12 | **Bench 9** (card run 48876896423, main 48ba52e), Bluetooth on a cold power-up: **every candidate failed**: two enable-timing options from #73 (0 of 3 each) and the 32 kHz clock from the PLL (#72, 0 of 4). The chip still never answers on a cold start; a manual re-bind still brings it up at once | `[V]` UART |
| 2026-12-14 | Merged for bench 10: Wi-Fi chip power left to the SDIO power sequence and the Redux menu pinned to the build that reads the ReduxOS gamepad (#107); Bluetooth disable line held high from the first boot stage, so it is never held low into Linux (#110) | desk |
| 2026-12-15 | **Bench 10**: **Wi-Fi at cold boot 5 of 5** (got an address on the first probe; 0 before #110). **Bluetooth at cold boot 10 of 10** (benches 8–9: 0 of 17), up in about 12.5 s with one firmware load. **Redux menu takes button input**, and RetroArch launched an Atari 2600 game and returned to the menu (Redux PR 339). Serial SysRq is off on the bench serial port. The games card (TF2) repair ran from the device and brought a card back to read-write | `[V]` device |
| next | Bench 11: the next round of image fixes, not on a device yet. Bench testing is paused | planned, no date |

| Area | State |
|---|---|
| Boots on the RG34XX-SP, panel lit, RetroArch menu | **works** `[V]` (images built in the H700 research repo) |
| Per-unit first boot (SSH host keys, machine-id, root grow) | **works** `[V]` |
| GPU renderer (Panfrost GLES), firewall | **works** `[V]` (bench 3) |
| TF2 games card, PCF8563 clock, Wi-Fi (iwd), speaker, debug boot entry | **works** `[V]` (bench 3) |
| Panel set up from this repo's tree + panel file, backlight, right-stick X, headphones, shared audio | **works** `[V]` (bench 4) |
| Menu display keeps updating | **no freeze seen since bench 3** `[V]`: 31 min at bench 4, three 30-min A/B runs at bench 5, a 60-min game session at bench 6 |
| Wi-Fi and Bluetooth at cold boot | **works** `[V]` (bench 10): Wi-Fi 5 of 5 on the first probe, Bluetooth 10 of 10 |
| Bluetooth keyboard with Wi-Fi | in progress: works together `[V]` (bench 6); keyboard reconnect can fail while Wi-Fi drops (bench 8) |
| Redux menu: buttons, launch a game and return | **works** `[V]` (bench 10, Redux PR 339) |
| Games card (TF2) repair from the device | **works** `[V]` (bench 10) |
| Suspend; on-screen keyboard shell | in progress: suspend with Wi-Fi up works `[V]` (bench 5), but light sleep only (`s2idle`) and the panel stays lit; shell fails to start (benches 4 and 6) |
| Device image built by this repo's own pipeline | bench builds ran benches 4–10 `[V]`; release image (S1) in progress |
| Other H700 models, other RG34XX-SP panels; ReduxDS (planned, separate) | not yet |

Detail: [`docs/status.md`](docs/status.md) · [`docs/changelog.md`](docs/changelog.md) · [`docs/roadmap.md`](docs/roadmap.md)

## Quick start (build)
```sh
# On an aarch64-capable build host (native arm64, or x86_64 + qemu-user-static + binfmt):
sudo ./image/build-image.sh            # builds the rootfs + image under ./out
./image/qemu/smoke-test.sh ./out/...   # boots the image in QEMU and runs checks
# Writing to an SD card is a separate, deliberate step — see docs/build.md. This repo never writes a card.
```

## Documentation
Start with the [glossary](docs/glossary.md) if a code or tag is unfamiliar. The full list is in
[`docs/README.md`](docs/README.md).

| Read this | For |
|---|---|
| [`docs/build.md`](docs/build.md) | Building an image and writing a card |
| [`docs/hardware.md`](docs/hardware.md) | Which units and parts are known, and device safety rules |
| [ReduxOS-vHardware-Testing-Environment](https://github.com/wilcox101-maker/ReduxOS-vHardware-Testing-Environment-) | The virtual RG34XX-SP: booting a device image on a model of the H700 hardware at a desk (own repository; `tools/get-emulator.sh` puts it in `emulator/`) |
| [`docs/status.md`](docs/status.md) · [`docs/changelog.md`](docs/changelog.md) | What works today, with evidence |
| [`docs/roadmap.md`](docs/roadmap.md) | The road to 1.0 |
| [`docs/risks-eliminated.md`](docs/risks-eliminated.md) | What a clean build removes compared with stock |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) · [`SECURITY.md`](SECURITY.md) | How to contribute; how to report a security issue |

## Licence and credits
Open source. The repository licence is in [`LICENSE`](LICENSE) (GPL-2.0-only, owner's decision 2026-12-08), and each source file states its own
licence in an SPDX header. Every third-party component keeps its own licence and is credited, with the exact
version it was built from, in [`PROVENANCE.md`](PROVENANCE.md).

The ReduxOS name and crowned-gear mark are the project's own artwork ([`docs/brand.md`](docs/brand.md)).
ReduxOS is not affiliated with Anbernic, Allwinner or Canonical; their names are used only to say what hardware and
base it is for.
