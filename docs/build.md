# Building ReduxOS — Allwinner H700

## Host requirements
`sudo tools/setup-build-host.sh` sets up an Ubuntu 24.04 x86_64 host (CI uses it): cross toolchain, image
tools, QEMU, the arm64 multiarch `-dev` packages and the aarch64 binfmt handler.

- An aarch64 build environment: native arm64, **or** x86_64 with `qemu-user-static` + `binfmt-support`.
- Tools: `debootstrap`/`mmdebstrap` or the project's apt-based rootfs builder, `genimage`/`mkfs`, `zstd`,
  `qemu-system-aarch64` (for the smoke test), build-essential + cross headers for source components.
- Disk: allow ~40 GB; each image build is several GB — delete finished `out/` dirs between builds.

## Steps
1. `image/packages.txt` — the Ubuntu 24.04 package manifest (the whole base; no stock rootfs).
   `image/rootfs/` is the ReduxOS configuration copied over it (services, firewall, SSH policy, RetroArch
   defaults, games-folder tools, OSK launchers).
2. `sudo [ENV...] ./image/build-image.sh [--ci] [--dram lpddr4|lpddr3]` — mmdebstrap rootfs, ReduxOS config,
   users, injected components, extlinux (u-boot-menu), genimage. Writes only under `$OUT` (default `./out`);
   it never touches a block device. `--help` lists every variable.
   - **QEMU / CI image:** `--ci` (= `KERNEL=ubuntu`, no bootloader). Ubuntu's generic arm64 kernel boots
     in QEMU only; it cannot boot an H700. Image name ends in `-ubuntu-qemu.img`.
   - **Device image:** `KERNEL_DEB=<ReduxOS H700 kernel .deb>` and `UBOOT_BIN=u-boot-<device>-<lpddr4|lpddr3>-<ver>.bin`
     (with its `-NOTICES.txt` and `.config` beside it); add `--dram lpddr4` or `--dram lpddr3` to assert the
     type. The DRAM type is part of the image name, a mismatch with the binary or its `.config` is an error
     (LPDDR3 settings put 1.2 V on 1.1 V LPDDR4), and `image/check-boot-layout.py` checks the result. Build
     one image per DRAM type. The kernel comes from `kernel/` (below); the u-boot binaries from `uboot/`.
3. Checks on the built tree (read-only, on the build host):
   `sudo ./image/check-hardening.sh ./out` (SECURITY.md baseline) and `sudo ./tools/check-licences.sh ./out`
   (every component maps to a PROVENANCE.md row; no stock, BIOS or ROM material).
4. Optional, read-only A/B system with updates (QEMU only): `./image/qemu/build-uboot-qemu.sh ./out`,
   `sudo ./image/ro-root/build-ro-image.sh ./out`, then `sudo ./image/qemu/ro-test.sh ./out/<image>-ab.img 1024` and
   `sudo ./image/qemu/ab-update-test.sh ./out/<image>-ab.img 1024` ([`ro-root.md`](ro-root.md)).
5. `sudo ./image/qemu/smoke-test.sh ./out/<image>.img` — boots a copy in QEMU (`virt`, `-cpu cortex-a53`, 512 MB)
   and checks first boot, per-unit identity, SSH off, firewall, no shipped credential, `retroarch --features`
   on the A53, every core loading, and no desktop stack in RetroArch's load closure. ~25 min under TCG.
   It also gives the guest a 720x480 screen (virtio-gpu) and virtual controls (`image/qemu/vpad.py`: uinput
   devices named like the device's inputs, with buttons and sticks fed through the image's own
   `mux -o reduxos-gamepad`), walks the menu with them and compares screenshots. udevmon never grabs a
   uinput-made device, so the grab of the real `gpio-keys` and `adc-joystick` devices is not covered here,
   and neither is anything below user space: this is not H700 hardware.
6. Writing to an SD card is manual and deliberate (see below) — the repo never writes a card for you.

## Kernel (`kernel/`)
`kernel/prepare-tree.sh` fetches torvalds/linux at the pinned commit, applies `kernel/patches/` and the base
layer (`kernel/upstream/base-layer.txt`: upstream patchwork series by reference, checked by `git patch-id`),
copies `kernel/dts/` in, and runs the desk checks (DTB schema check, W=1 build of touched files, checkpatch).
`kernel/build-kernel.sh --build` then configures (arm64 defconfig, other platforms off,
`kernel/config/rg34xxsp.config`, module allowlist), checks that every fragment line holds, that the boot path
(SD slot 1, serial console) is built in, and that every enabled DT node has its driver, then builds
`linux-image-<ver>-rg34xxsp_*.deb` into `$WORK/kernel-out/` (`KERNEL_DEB=`). Needs `bison flex bc libssl-dev
device-tree-compiler dpkg-dev fakeroot rsync kmod cpio debhelper libdw-dev libelf-dev` (+ `dtschema` for the
schema check). The panel needs an owner-generated panel file
(PROVENANCE.md, category C; [`panel.md`](panel.md)); without it the panel stays dark.

## Bootloader (`uboot/`)
`uboot/build-uboot.sh [--dram lpddr4|lpddr3|all] [--sources] [--config-only]` builds TF-A BL31 (`v2.14.0`) and
SPL + u-boot (`v2026.10`, `anbernic_rg35xx_h700_defconfig` + `uboot/config/` + `uboot/patches/`), both pinned and
verified after fetch, one binary per DRAM type. It checks that every fragment line holds, the DRAM type and the
DRAM size cap (no cap below 2 GiB), the eGON SPL header and checksum, the size against the 1 MiB card gap and the
PE6 DT-selection and boot-limit fallback code; it writes `u-boot-rg34xxsp-<dram>-<ver>.bin` + `.config` +
`SHA256SUMS` and `u-boot-rg34xxsp-<ver>-NOTICES.txt` (licence notices of every compiled file, which must ship
with the binary) to `$WORK/u-boot-out` (`UBOOT_BIN=`). `--sources` also writes the corresponding source.
Needs `bison flex bc swig python3-dev python3-pyelftools libssl-dev libgnutls28-dev device-tree-compiler`.
**A wrong DRAM type can leave a card unbootable and LPDDR3 settings put 1.2 V on 1.1 V LPDDR4**: build one image
per type and write the matching one; first boots on a spare card.

## Injected-at-build (never committed)
Large or source-built artifacts are produced by `tools/` scripts and injected via env vars (e.g.
`RETROARCH_DEB=`, `CORES_DIR=`), so no binaries live in the repo. See each script's header.

- `tools/build-retroarch.sh [OUTDIR]` — upstream RetroArch `v1.22.2` (pinned commit, verified after fetch),
  cross-built for KMS/EGL/GLES 3.1 + udev + ALSA + FFmpeg only: no Qt, X11, Wayland, PulseAudio, JACK, SDL or
  Vulkan, no buildbot core downloads. It fails if a desktop library is linked, then packages
  `reduxos-retroarch_1.22.2-1reduxos1_arm64.deb` (Depends derived from the binary). Inject with
  `RETROARCH_DEB=`. Host: Ubuntu 24.04 x86_64 with `gcc/g++-aarch64-linux-gnu` and the arm64 multiarch `-dev`
  packages listed in the script header (~10 min on 2 CPUs).
- `tools/build-libretro-cores.sh [-o OUTDIR] [--include-nc] [core ...]` — the cores in `tools/cores.tsv`, each
  pinned to a full upstream commit (verified after fetch), cross-built and checked (aarch64, libretro API, GL
  linkage); writes `BUILD-SUMMARY.tsv`, `SHA256SUMS` and each core's upstream licence files. Resumable; one
  failing core does not stop the rest. Cores with a **non-commercial** licence are skipped unless
  `--include-nc` (private builds only — such an image is not a publishable release). ~1.5 h on 2 CPUs. CI
  builds the list in `tools/image-cores.txt` through `.github/workflows/lr-cores.yml` (four cached groups in parallel).
- `tools/build-redux-exec-core.sh OUTDIR` — the ReduxOS launcher core (runs ports/apps from playlists); put it
  in the same OUTDIR and inject with `CORES_DIR=`.
- `tools/build-osk-pointer.sh OUTDIR` — the fly-out OSK's gamepad→pointer bridge; `OSK_POINTER=`.
- `tools/fetch-portmaster.sh OUTDIR` — PortMaster at a pinned release, SHA-256 checked; `PORTMASTER_ZIP=`.

## Reproducibility
Pin every upstream (tag + commit/sha256). Record versions in [`../PROVENANCE.md`](../PROVENANCE.md). CI builds
the image on every PR.

## First boot and admin access
No credential ships in the image: root, `player` and `redux` all have locked passwords, no SSH key is
installed, and SSH is **off**. On first boot each unit generates its own SSH host keys and `/etc/machine-id`
and grows the root partition to the card.

- `player` is the owner, logged in on the console; it runs the Redux menu, games and ports. It is in `sudo`
  with a password, and that password ships locked. **Settings > Owner Access** (`reduxos-owner-password`) shows a
  warning, asks you to type `I UNDERSTAND`, and sets it once. After that, `sudo` in Terminal gives full control,
  including the power to break the system (maintainer, 2026-12-14: "no kid gloves"). Ports and card scripts
  run as `player` too, but they can't use `sudo` unless you type the password for them. Change it with `passwd`.
  The only rule that needs no password is the helper's own first-set run. It refuses once a password
  exists, without a terminal, and until both volume keys are held for 2 s on the handheld itself
  (`reduxos-presence` reads the key state of the built-in `gpio-keys-volume`, never a uinput, USB or Bluetooth
  device), so a port can't set the password and take root. Lost password: `sudo passwd player` as `redux`, or reflash the card.
- `redux` is the admin account (sudo, key-only). To use it, put your SSH **public** key(s) in
  `reduxos/authorized_keys` on the card's FAT `BOOT` partition before the first boot. First boot installs them
  for `redux`, turns SSH on (key-only; no password login for anyone, root included) and deletes the file
  from `BOOT`. The file is read as data only; nothing on the card is executed.
- Without that file there is no remote login at all; the console shell (as `player`) still works.

## CI-built device images (S1-CI)
`.github/workflows/device-image.yml` builds a full device image in GitHub Actions: kernel `.deb`
(`kernel/build-kernel.sh --build`), SPL + u-boot + TF-A (`uboot/build-uboot.sh --dram all`), then
`image/build-image.sh --dram <type>` with RetroArch, the launcher core, the OSK pointer and PortMaster, followed by
the hardening and licence checks. Run it from Actions → device-image → Run workflow (LPDDR4, LPDDR3 or both); it also
runs on pushes to `main` that touch `kernel/`, `uboot/`, `image/` or `tools/` (LPDDR4). The artifact
`reduxos-device-<dram>-<run>` holds `.img.zst`, `SHA256SUMS` (image + kernel + u-boot) and the manifest, kept 14 days.
It has no panel file (the owner adds theirs, [`panel.md`](panel.md)) and only public cores. Not a release, and not
run on hardware until a bench says so.

## The virtual RG34XX-SP (`emulator/`)
The emulator has its own repository, [ReduxOS-vHardware-Testing-Environment](https://github.com/wilcox101-maker/ReduxOS-vHardware-Testing-Environment-); `tools/get-emulator.sh`
checks it out into `emulator/` at the commit `emulator.pin` names (CI does the same).
`emulator/build-qemu.sh` builds QEMU at a pinned release with a model of the H700 hardware (`-M rg34xxsp`), and
`emulator/h700-test.sh <device image>` boots a device image on it, unchanged, with its own kernel, device tree and
drivers, then checks the drivers, the panel picture, every button, the sticks, lid, battery, temperature, backlight,
sound, USB (drivers and a gadget seeing the cable), Bluetooth (`hci0` up, no radio), Wi-Fi (a scan that lists the
model's made-up access point, no association), the crypto engine's driver, a card going in and out of TF2, LEDs,
vibration, the headphone jack, regulators, the video engine (an MPEG-2 and seven H.264 test streams, made on the host with `ffmpeg`,
decoded through `cedrus` and compared with ffmpeg's decode; the H.264 pictures must be byte-identical), suspend to idle and a clean power-off.
`emulator/h700-test.sh --card-boot <device image>` boots the same image through its own SPL, TF-A and u-boot and
checks those stages; `emulator/h700-test.sh --gpu <device image>` boots it with the GPU model on and checks
`panfrost`'s probe, what the frontend draws through the model's software renderer, drawing tests through the image's
own Mesa, and the job and error paths (the renderer covers 2D menus only, so the GPU model is off by default). CI runs all three on
every image `device-image.yml` builds and keeps the reports and screenshots next to the image artifact. Desk only: the model was written from the open drivers and datasheets and was never
compared with the device, so a pass is not a bench pass. What is and is not modelled: [its README](https://github.com/wilcox101-maker/ReduxOS-vHardware-Testing-Environment-#readme).

## Writing to a card (manual)
> **Destructive — double-check the device node.** `zstdcat out/<image>.img.zst | sudo dd of=/dev/sdX bs=4M
> status=progress conv=fsync` (replace `/dev/sdX` with your card). Nothing in this repo writes a card
> automatically.

## Status
CI builds a `--ci` image on every PR (source-built RetroArch, every public source-built core, launcher core, OSK pointer, PortMaster injected),
runs the hardening and licence checks and the QEMU smoke test. Desk/QEMU only — see [`status.md`](status.md).
