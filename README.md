<p align="center">
  <img src="assets/brand/ReduxOS-highlights-banner.png" alt="ReduxOS — Allwinner H700" width="100%">
</p>

<h1 align="center">ReduxOS — Allwinner H700</h1>

<p align="center"><em>Handheld Freedom. Hardware Unlocked.</em></p>

**A clean, ground-up Ubuntu 24.04 LTS (Noble Numbat) build for Allwinner H700 handhelds (Anbernic RG-series).**

ReduxOS is built entirely from open Ubuntu 24.04 and upstream source. It carries **nothing** from the
Anbernic stock firmware — no vendor binaries, no stock BIOS, no device-lock, no shared factory credentials.
A completely wide-open base, on hardware you own, that you can read, rebuild, and change.

> **Status: early.** First light on a real device was 2026-11-30, on an RG34XX_SP V2.0, with the R33.1 image built in
> the H700 research repo; this repo's own build pipeline is not yet device-validated.
> There is no download yet: today you build the image yourself (see [Quick start](#quick-start-build)).
> Desk-only findings are marked as such throughout. Details: [`docs/status.md`](docs/status.md),
> [`docs/roadmap.md`](docs/roadmap.md), [`docs/changelog.md`](docs/changelog.md).

**Jump to:** [What it is](#what-it-is) · [Why 24.04](#what-moving-to-2404-means-for-you) ·
[Hardware](#supported-hardware-h700-family--validate-per-unit) · [Progress](#progress) ·
[Quick start](#quick-start-build) · [Docs](#documentation) · [Licence and credits](#licence-and-credits)

## What it is
- **Base:** Ubuntu 24.04 LTS (Noble), `arm64`/aarch64, built from a package manifest — no stock rootfs.
- **Kernel:** mainline-track Linux for the H700 (own config/device tree), not a vendor kernel.
- **Graphics:** KMS/GLES via **Mesa Panfrost** (Mali-G31 Bifrost). No proprietary GPU blob.
- **Frontend:** source-built RetroArch (KMS/EGL/GLES, ALSA) and open libretro cores. No bundled commercial BIOS.
- **Everything reproducible:** every byte traces to an upstream source or a script in this repo.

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
- **Open and rebuildable.** Everything builds from source and is documented (GPL-3.0) — you can read it, change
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

The in-house NDS work, "ReduxDS", is a **separate** project and is not bundled in this image. ReduxOS carries a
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

| Date | Milestone | Evidence |
|---|---|---|
| 2026-11-30 | **Bench 1:** first boot on a real unit (R33): 2 GiB DRAM, systemd to `graphical.target`, clean poweroff; panel stayed black (display-engine IOMMU faults) | `[V]` UART |
| 2026-11-30 | **Bench 2, first light** (R33.1): picture on the panel, no IOMMU faults in the captured log, per-unit first boot (host keys, root grown) | `[V]` photo + UART |
| 2026-12-01 | Merged into this repo: R40 debug boot entry (#20), D1 display layer + R37 `mixer0` IOMMU (#22), R39 TF2 games card + R41 boot-clock floor (#24), PANEL-A panel path (#25) | desk / QEMU |
| 2026-12-01 | **Bench 3** (R33.2, mostly over Wi-Fi/SSH): pass on full-boot IOMMU (0 faults), GPU renderer `Mali-G31 (Panfrost)`, firewall, TF2 games card, NTP time + `mount -a`, Wi-Fi (iwd), speaker, boot entries, TF2 clock floor, PCF8563 clock; battery/thermal provisional. **Fail:** right-stick X reads negative (B3-11). **Known issue: the menu display freezes** (page flips stop landing), under desk investigation | `[V]` device (SSH, UART, heard) |
| next | **Bench 4** on the first card built by this repo (`main` f7cb3ba, approved: adds the right-stick fix, `hwclock` and the B3-SMALL groups): panel tree from this repo, backlight, input, Bluetooth, suspend; runs 2026-12-02 with the display-freeze checks | planned |

| Area | State |
|---|---|
| Boots on the RG34XX-SP, panel lit, RetroArch menu | **works** `[V]` (images built in the H700 research repo) |
| Per-unit first boot (SSH host keys, machine-id, root grow) | **works** `[V]` |
| GPU renderer (Panfrost GLES), firewall | **works** `[V]` (bench 3) |
| TF2 games card, PCF8563 clock, Wi-Fi (iwd), speaker, debug boot entry | **works** `[V]` (bench 3) |
| Menu display keeps updating; right-stick X | in progress: display freeze and stick X fail found at bench 3 |
| Device image built by this repo's own pipeline (S1), Redux frontend (S4) | in progress |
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
| [`docs/status.md`](docs/status.md) · [`docs/changelog.md`](docs/changelog.md) | What works today, with evidence |
| [`docs/roadmap.md`](docs/roadmap.md) | The road to 1.0 |
| [`docs/risks-eliminated.md`](docs/risks-eliminated.md) | What a clean build removes compared with stock |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) · [`SECURITY.md`](SECURITY.md) | How to contribute; how to report a security issue |

## Licence and credits
Open source. The repository licence is in [`LICENSE`](LICENSE) (GPL-3.0), and each source file states its own
licence in an SPDX header. Every third-party component keeps its own licence and is credited, with the exact
version it was built from, in [`PROVENANCE.md`](PROVENANCE.md).

The ReduxOS name and crowned-gear mark are the project's own artwork ([`docs/brand.md`](docs/brand.md)).
ReduxOS is not affiliated with Anbernic, Allwinner or Canonical; their names are used only to say what hardware and
base it is for.
