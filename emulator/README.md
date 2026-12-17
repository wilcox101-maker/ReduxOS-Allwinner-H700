# The virtual RG34XX-SP (`emulator/`)

A QEMU machine, `-M rg34xxsp`, that models the Anbernic RG34XX-SP's Allwinner H700 hardware closely enough
that a ReduxOS **device** image boots on it unchanged: its own kernel, its own device tree and the real
Allwinner drivers, which probe models of the real register blocks. It exists so that an image can be checked
at a desk and in CI before it goes near a card.

> **Desk only.** The model was written from the open Linux drivers, the board device tree and public
> datasheets. Nothing in it was measured on the device. A pass here shows that the image and the model agree;
> it is not a bench pass, and it never replaces one. No stock firmware, vendor code or panel table is used.

The older QEMU checks ([`image/qemu/`](../image/qemu/)) boot a CI image with Ubuntu's generic kernel on QEMU's
`virt` board; they cover user space only. This machine covers what they cannot: the H700 kernel, the board
device tree and the drivers under it.

## Use

```sh
emulator/build-qemu.sh                      # QEMU v11.1.4 (pinned) + emulator/qemu -> emulator/out/
python3 emulator/h700ctl.py selftest emulator/out/qemu-system-aarch64     # no image needed
emulator/h700-test.sh out/<device image>.img[.zst]                        # boot the image and check it
emulator/h700-test.sh --card-boot out/<device image>.img[.zst]            # boot it through its own SPL, TF-A, u-boot
```

Host packages (Ubuntu 24.04): `git build-essential ninja-build python3-venv pkg-config libglib2.0-dev
libpixman-1-dev libslirp-dev flex bison` to build; `mtools e2fsprogs fdisk zstd python3` to test. The build
takes about 8 CPU-minutes (3 minutes on 4 fast cores); the test 5 to 8 minutes, the card-boot run about 2. No
root is needed and nothing is written to a card or to the image: the test works on a copy.

In CI, `ci.yml` builds the emulator (cached per source state) and runs the self-test on every pull request, and
boots main's newest device image on it when anything under `emulator/` changed; `device-image.yml` boots every
image it builds and keeps the report, console log and screenshots as the `virtual-device-<run>` artifact. Both
run the normal test first and the card-boot run after it.

`h700-test.sh` writes, next to the image, `<image>.h700.txt` (the report, one row per check),
`<image>.h700.log` (the console), `<image>.h700.host.txt` (what the host side did),
`<image>.h700.screen-*.png` (panel pictures) and `<image>.h700.unimp.txt` (registers of blocks that are not
modelled which the image touched, most frequent first). Each check names its source basis in the script's
header.

### What the test checks

The normal run starts the image's kernel directly (`-kernel`) and makes 44 checks. `h700-guest-check`, put
into the copy, reports what the kernel and drivers see; `h700ctl.py watch` does the outside events it asks for
through QMP, and holds or repeats each one until the guest reports it, so a slow host does not change a result.

- The first 21: boot to multi-user, drivers bound, panel picture, all controls, battery and charger,
  temperature, clock, sound, kernel health, power-off by the power key.
- USB: PHY, gadget controller and both host controllers bound; when the host plugs USB power, a gadget the
  test sets up is enumerated by the model's host; when it unplugs, the gadget sees the bus go idle.
- Bluetooth: `hci0` up after the image's own firmware load; an inquiry ends and finds nobody (no radio).
- Wi-Fi: SDIO card found, firmware sent, `wlan0` up, an active scan lists the model's made-up access point.
  Nothing associates.
- Crypto engine: driver bound and algorithms registered. The image never uses the engine, and the report says so.
- TF2: the host puts a 64 MiB FAT card that the test made into the slot and takes it out again.
- LEDs, vibration motor, headphone jack: each read back from the model or the guest while the host holds it.
- Regulators: the PMIC model's read-out against the kernel's; the model's undervolt alarm must stay at zero
  over the whole run (the test steps through every CPU frequency for that).
- Suspend to idle, woken by the power key.
- No register access to USB or the crypto engine is left on the unmodelled list.

Where an image has no such tool, driver or service, the row reads `info ... not in this image` and does not
fail (Beta 1, for example, has no LED service).

`--card-boot` starts the same copy without `-kernel`: the model's boot ROM step loads the image's SPL from
the card, and TF-A and u-boot run as built. Its report (`<image>.h700-card.txt`, 12 checks) covers the stages
only: SPL banner and DRAM size, BL31, u-boot's device-tree choice and extlinux entry, PSCI from the firmware,
four cores, core off and on, power-off by the power key. The guest part reports just the boot facts in this
run, because the image's default entry is `quiet` and the kernel's own lines never reach the console.

### By hand

```sh
q=emulator/out/qemu-system-aarch64
$q -M rg34xxsp,audiodev=snd -m 2G -audiodev none,id=snd \
   -kernel vmlinuz -dtb sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb -append "<extlinux append line>" \
   -drive file=card.img,format=raw,if=sd,index=0 \
   -serial mon:stdio -display none -vnc 127.0.0.1:0 -qmp unix:/tmp/h700.qmp,server=on,wait=off
```

Leave out `-kernel`, `-dtb` and `-append` and the card boots by itself (SPL, TF-A, u-boot, then the default
extlinux entry). `-m` must then be 512M, 1G, 2G or 4G.

- `card.img` is a copy of the image, grown to a power of two (`truncate -s 4G`; QEMU's SD card model takes no
  other size). Kernel, device tree and the `append` line come from its BOOT partition (`h700-test.sh` shows
  how). With `-kernel`, SPL, TF-A and u-boot are not run: the machine starts the kernel and answers PSCI itself.
  In a card boot u-boot saves its environment to the card, so use a copy there too.
- `index=0` is TF1 (the boot card), `index=1` is TF2 (the games card). A slot with no drive reads as empty.
  TF2 can be changed while the machine runs: QMP `blockdev-change-medium` and `eject` on device `sd10`.
- `-M rg34xxsp,bluetooth=off` and `wifi=off` take the two halves of the radio chip out.
- QEMU USB devices (`-device usb-kbd`) are not seen by the guest with the image's device tree, which routes
  the one port to the gadget side; `-global rg34xxsp-usb.host-port-always=on` is a test switch that ignores
  the route.
- The panel needs a panel file on BOOT, as on a real card ([`docs/panel.md`](../docs/panel.md)). For the
  model, `emulator/mkpanel.py` writes one with a plain 720x480 timing and no init commands.
- A VNC viewer on `127.0.0.1:5900` shows the 720x480 panel and sends the keyboard to the controls.
  `-audiodev pa,id=snd` (or `alsa`, `wav,path=...,out.frequency=48000`) plays the speaker output on the host
  if the build found that library.

### Controls

Keys reach the model's pads, so the kernel sees them through `gpio-keys`, the GPADC and the PMIC exactly as
on the device. The same names work from a script: `h700ctl.py key QMP A`.

| Control | Pad | Linux event | Host key | Property (`/machine/controls`) |
|---|---|---|---|---|
| A, B, Y, X | PA0 to PA3 | `BTN_EAST`, `BTN_SOUTH`, `BTN_WEST`, `BTN_NORTH` | `x`, `z`, `a`, `s` | `btn-a`, `btn-b`, `btn-y`, `btn-x` |
| START, SELECT | PA4, PA5 | `BTN_START`, `BTN_SELECT` | Enter, right Shift | `btn-start`, `btn-select` |
| D-pad | PA6, PE0, PA8, PA9 | `BTN_DPAD_UP/DOWN/LEFT/RIGHT` | arrow keys | `dpad-up`, `dpad-down`, `dpad-left`, `dpad-right` |
| L1, R1, L2, R2 | PA10, PA12, PA11, PA7 | `BTN_TL`, `BTN_TR`, `BTN_TL2`, `BTN_TR2` | `q`, `w`, `1`, `2` | `btn-l1`, `btn-r1`, `btn-l2`, `btn-r2` |
| L3, R3 | PE8, PE9 | `BTN_THUMBL`, `BTN_THUMBR` | `3`, `4` | `btn-l3`, `btn-r3` |
| MENU | PE3 | `BTN_MODE` | Esc | `btn-menu` |
| Volume up, down | PE1, PE2 | `KEY_VOLUMEUP`, `KEY_VOLUMEDOWN` | `=`, `-` | `vol-up`, `vol-down` |
| Power key | AXP717 PWRON | `KEY_POWER` | `p` | `power` |
| Lid | PE7 | `SW_LID` | none | `lid-closed` |
| Headphone jack | PI3 | `SW_HEADPHONE_INSERT` | none | `headphones` |
| Left stick | GPADC through the PI1/PI2 mux | `ABS_X`, `ABS_Y` | `f` `h` (left, right), `t` `g` (up, down) | `left-x`, `left-y` (0 to 4095, 2048 = centre) |
| Right stick | same | `ABS_RX`, `ABS_RY` | `j` `l`, `i` `k` | `right-x`, `right-y` |

Other things a test can read or change while the machine runs (`h700ctl.py set QMP OBJECT PROPERTY VALUE`, or
QMP `qom-set` and `qom-get` on `/machine/OBJECT`). "Read only" rows are read-outs and counters for a test, not
hardware:

| Object | Property | Meaning |
|---|---|---|
| `pmic` | `battery-percent`, `battery-mv`, `vbus` | AXP717 fuel gauge, battery voltage, USB power present (`vbus` is also the USB cable) |
| `pmic` | `battery-ma`, `battery-mah` | a current that moves the gauge over time (below 0 discharges on battery power, above 0 charges), and the capacity it counts against |
| `pmic` | `<rail>-uv`, `<rail>-on` (read only) | each of the 18 rails as the regulator driver programmed it: `dcdc1` to `dcdc4`, `aldo1` to `aldo4`, `bldo1` to `bldo4`, `cldo1` to `cldo4`, `cpusldo`, `boost` |
| `thermal` | `temperature` | SoC temperature in millidegrees, as `sun8i_thermal` will report it |
| `controls` | `lid-closed`, `headphones` | `true` shuts the lid; `true` puts a plug in the jack |
| `codec` | `starts`, `frames` (read only), `late-max-us` | streams started, frames taken from the DMA, and the longest a sample pull ran after it was due (write 0 to start a new measurement) |
| `pio` | `led-power`, `led-status` (read only) | the green and the red LED pad |
| `pwm` | `vibration`, `vibration-starts` (read only) | the motor's duty (0 to 255) and how often it was started |
| `tf2` | `inserted`, `insertions`, `removals` (read only) | the second card slot; change the card with QMP on drive `sd10` |
| `opp-guard` | `state`, `undervolt-count`, `above-table-count`, `cpu-khz`, `rail-uv`, `required-uv`, `opp-table` (read only) | the undervolt alarm: the CPU clock and rail against the CPU table of the booted device tree |
| `usb-otg` | `host` | what a plugged cable leads to: a USB host (default) or a charger with no bus activity |
| `usb-otg` | `gadget`, `bus-resets`, `fifo-written` (read only) | how far the model's host got with the guest's gadget, for example `configured 1d6b:0104 config 1` |
| `bt` | `enable-stuck-low` | `true` cuts the chip's enable line (the driver then never gets `hci0`) |
| `bt` | `link-state`, `firmware-loaded`, `firmware-bytes`, `firmware-fragments`, `baud`, `uart-baud`, `commands`, `unknown-commands`, `lost-rx-bytes`, `lost-tx-bytes`, `bad-frames` and more (read only) | the Bluetooth chip model's view of the link, the firmware download and the HCI traffic |
| `wlan` | `powered`, `firmware-bytes`, `tx-count`, `rx-count`, `probe-responses` and more (read only) | the Wi-Fi chip model's power state and traffic counters |
| `crypto` | `tasks`, `errors`, `cipher-tasks`, `hash-tasks`, `trng-tasks`, `unavailable` (read only) | tasks the engine served, and the algorithms this QEMU build cannot compute |

## What is modelled

| Block | Model | Written from |
|---|---|---|
| 4 x Cortex-A53, GIC-400, generic timer, PSCI | QEMU's own; with `-kernel`, PSCI is QEMU's too (over SMC, as TF-A provides on the device) | `sun50i-h616.dtsi` |
| Boot chain (without `-kernel`) | a boot ROM step (no ROM code: checks the SPL header on the card, loads it, hands over in AArch32), the AArch32 to AArch64 warm reset, CPU configuration blocks for core on and off, DRAM controller status bits and size probe; the image's SPL, TF-A and u-boot then run unchanged and TF-A serves PSCI | u-boot `tools/sunxi_egon.c`, `arch-sunxi/boot0.h`, `dram_sun50i_h616.c`; TF-A `sunxi_cpu_ops.c`, `sunxi_cpucfg_ncat.h` |
| CCU, R_CCU | register files; PLL lock bits follow the enable bits | `drivers/clk/sunxi-ng/ccu-sun50i-h616.c`, `ccu-sun50i-h6-r.c` |
| Timer, watchdog | QEMU's `allwinner-A10-timer` and `allwinner-wdt-sun6i` | `timer-sun4i.c`, `sunxi_wdt.c` |
| UART0 (console), UART1 | 16550 cores; UART1 also has the DesignWare registers its driver touches | `8250_dw.c`, `8250_dwlib.c` |
| SMHC0 (TF1), SMHC1 (SDIO: the Wi-Fi chip), SMHC2 (TF2, hot-pluggable) | QEMU's `allwinner-sdhost` plus two H616 classes and the SDIO card interrupt (patch `0001`); a slot model moves TF2's card-detect pad | `sunxi-mmc.c` (`sun50i_h616_cfg`, descriptor shift), board DT `cd-gpios` |
| Wi-Fi half of the RTL8821CS | an SDIO card with the chip's register map as far as `rtw88` uses it: power sequence, firmware download (counted, dropped), a made-up e-fuse, TX reports, and one made-up open access point that answers probe requests on channel 6 | `drivers/mmc/core/sdio*.c`, rtw88 `sdio.c`, `mac.c`, `fw.c`, `efuse.c`, `rtw8821c.c` |
| Bluetooth half of the RTL8821CS (UART1) | three-wire link, Realtek vendor commands with firmware download (counted, dropped) and rate change, 74 standard HCI commands with made-up address and feature masks; no radio | `hci_h5.c`, `btrtl.c`, `hci_sync.c`, Bluetooth Core 4.2 |
| USB: PHY, MUSB, EHCI0, OHCI0 | PHY control and route bit; MUSB as a peripheral with a real endpoint 0, and a small host in the model that resets and enumerates the guest's gadget when USB power is in; QEMU's EHCI and OHCI with one root port | `phy-sun4i-usb.c`, `musb/sunxi.c`, `musb_gadget_ep0.c`, USB 2.0 |
| Crypto engine | task descriptors, four flows, interrupt, clock gate and reset; AES (ECB, CBC), MD5, SHA-1/256/384/512 and the TRNG compute real results; 3DES and SHA-224 only when QEMU was built with a crypto library | `drivers/crypto/allwinner/sun8i-ce/` |
| R_I2C + AXP717 PMIC, NMI | QEMU's `allwinner-i2c`; new AXP717 with regulators (each rail's voltage and state readable), battery and a coulomb counter, USB power, power key, interrupts | `drivers/mfd/axp20x.c`, `axp20x-regulator.c`, `axp20x_battery.c`, `axp20x_usb_power.c`, `axp20x-pek.c`, AXP717 datasheet |
| Undervolt alarm (a test aid, not hardware) | reads the CPU table of the booted device tree and counts every moment the CPU rail is below the table's voltage for the CPU clock | board DT `opp-table-cpu`, `sun50i-cpufreq-nvmem.c`, `drivers/opp/of.c` |
| PIO, R_PIO | pin function, pull, data and all interrupt banks; the handheld's keys, lid, jack switch, LED and card-detect pads | `pinctrl-sunxi.c`, `pinctrl-sun50i-h616.c`, board DT |
| GPADC and stick mux | 4 axes selected by PI1/PI2 | `sun20i-gpadc-iio.c`, board DT `adc-joystick` |
| Thermal sensor, SID, RTC, PPU, system control, PWM | register models; PWM channel 2 is the vibration motor | `sun8i_thermal.c`, `sunxi_sid.c`, `rtc-sun6i.c`, `sun50i-h6-prcm-ppu.c`, `pwm-sun8i.c` (the ReduxOS kernel's driver), `pwm-vibra.c` |
| Display: DE33 mixer, TCON TOP, TCON0, IOMMU | composes the UI layers the mixer is given, through the IOMMU page tables, onto a 720x480 console; the PWM backlight darkens it | `sun8i_mixer.c`, `sun8i_ui_layer.c`, `sun4i_tcon.c`, `sun50i-iommu.c`, the display patches under `kernel/` |
| Sound: DMA + internal codec | the DMA engine moves samples from guest memory to the codec's FIFO; the codec plays them on a QEMU audio backend at the rate the driver set | `sun6i-dma.c`, `sun4i-codec.c` (H616 path) |

The kernel sources are read at the ReduxOS pin (`torvalds/linux` 97d73c8) with the patches under `kernel/`;
the boot chain from u-boot v2026.10 and TF-A v2.14.0.
Every other H616 block is an "unimplemented device": reads give 0, and `-d unimp` logs each access.

## What is not modelled, and known differences

- **No Mali GPU.** `panfrost` fails to probe (about 10 seconds of timeouts in the log); frontends run on
  software rendering. No video engine or HDMI either: their drivers fail to probe or find nothing.
- **No radio.** Wi-Fi: only an active scan sees the made-up access point (there are no beacons, so iwd's
  passive scans do not); nothing answers authentication, so nothing associates and no data flows. Bluetooth:
  inquiry and discovery end empty, connections time out. Both firmware files are accepted and dropped, not
  run; addresses, e-fuse contents, feature masks, ROM version and start-up times are made up or inferred
  from the drivers. Radio work stays on the bench.
- **USB is a sketch of one cable.** The model's host stops after SET_CONFIGURATION: no data on other
  endpoints, no class requests, high speed only. MUSB host mode is not modelled. With the image's device
  tree the PHY has no way to see VBUS, so pulling the cable shows as a bus suspend, not a disconnect, and the
  port is never routed to EHCI/OHCI: the host controllers bind and stay empty. No VBUS regulator.
- **Crypto engine:** the image builds the cipher part of `sun8i-ce` only and has no user for it, so an image
  boot shows binding and registration and nothing more. 3DES and SHA-224 end in the engine's "not supported"
  error in a QEMU built without a crypto library, which is what `build-qemu.sh` gives on a host without one.
  The die ID is made up, tasks finish at once, the PRNG and the secure-world side are not there.
- **Boot chain:** there is no boot ROM code, no FEL and no eMMC, NAND or SPI boot; a card without a valid SPL
  leaves the CPU stopped. The ROM's AArch32 hand-over runs at Secure EL1 instead of EL3 (QEMU keeps EL3 in
  AArch64). The DRAM controller answers status bits and the size probe; the chip geometry is made up from
  `-m`, there is no training and no failure case. The charge-only start of the SPL (powered on by USB alone)
  cannot be produced. Bootcount and A/B slot logic are not exercised (the A/B logic has its own QEMU test,
  [`docs/ro-root.md`](../docs/ro-root.md)).
- **Timing is not the device's.** QEMU's generic timer runs on whole nanoseconds, so the machine declares a
  25 MHz counter instead of 24 MHz to keep guest time and host time in step (with 24 MHz the guest clock ran
  1.6 % fast and the sound drifted). Code runs at emulation speed, not Cortex-A53 speed: do not read
  performance, boot time or races from this model.
- **Power is shown, not modelled.** Regulators hold and report what the driver writes but gate nothing (TF2
  answers with its supply off; the Wi-Fi chip is the one consumer that follows its rail and reset pad). The
  battery moves only when a test sets `battery-ma`; its voltage does not follow. CPU frequency changes are
  checked by the undervolt alarm and have no other effect; the alarm covers the CPU rail only and knows no
  ramp delay. Suspend is s2idle only (the kernel is offered nothing deeper), and the model switches nothing
  off in it: entering and waking work here whatever the device does, so this says nothing about a hang on
  hardware. LEDs are on or off.
- **TF2:** the slot model samples the drive every 100 ms of guest time; only this slot is hot-pluggable.
- **Two things the model shows about the images, not about itself** (desk only, for the kernel's owner):
  the kernel's Bluetooth UART probe has a race (`hci_h5.c` `h5_open()` arms its timer one jiffy ahead,
  `hci_serdev.c` initialises `write_work` only after `open` returns: an ordering in the source, which a
  slow moment of the emulator merely brings out). When the timer wins, the kernel prints
  a `WARNING` in `__queue_work`, never sends again and there is no `hci0` in that boot; the test then reports
  its kernel-warning and Bluetooth rows as `KNOWN` (named in the table and counted in the heading, not
  failures; `H700_STRICT=1` makes them failures). It was seen in two boots of eight here. And Beta 1
  cannot suspend while its Wi-Fi driver is bound (its device tree lacks `keep-power-in-suspend` on the SDIO
  host); the test reports that as an info row and does not ask it to sleep.
- **Display:** only the UI (RGB) layers are drawn; YUV video planes are not. The panel's SPI init commands
  are accepted and ignored. IOMMU faults are reported only while a frame is being composed.
- **Cards:** the SD host inherits one QEMU quirk (a DMA read with no data raises nothing). The image's
  drivers cope with it.
- **UART1** receives without DMA (the DMA model stalls receive transfers, the driver falls back to the FIFO),
  CTS is always asserted, and the "busy" refusal of the DesignWare core is not modelled.
- **Card transfers hold the whole emulator up.** QEMU's SD host and card models (`hw/sd/allwinner-sdhost.c`,
  `hw/sd/sd.c`, used unchanged) do a whole transfer inside the register write that starts it, with QEMU's
  one big lock held: the card reads at about 4 MB/s on the desk, and while the guest reads or writes it the
  other models' timers run late, up to about a second measured, while guest time goes on. The codec model
  then catches up, so no stream time is lost, but a guest that was held up longer than its ALSA buffer still
  miscounts (as it would after any such stall). `h700-test.sh` therefore holds each control until the guest
  reports it, and leaves out a playback-rate window in which the codec's `late-max-us` shows a hold-up the
  guest's count cannot survive. A GitHub runner's own pauses have the same effect.

## Files

| File | What it is |
|---|---|
| `qemu/hw/arm/anbernic-rg34xxsp.c` | the machine: memory map, interrupts, wiring |
| `qemu/hw/arm/rg34xxsp-pio.c` | pin controllers, NMI, the controls |
| `qemu/hw/arm/rg34xxsp-axp717.c` | AXP717 PMIC |
| `qemu/hw/arm/rg34xxsp-misc.c` | clocks, system control, SID, GPADC, thermal sensor, RTC, PPU, PWM |
| `qemu/hw/arm/rg34xxsp-display.c` | DE33 mixer, TCON TOP, TCON0, IOMMU, panel console |
| `qemu/hw/arm/rg34xxsp-audio.c` | DMA controller, audio codec |
| `qemu/hw/arm/rg34xxsp-boot.c` | boot ROM step, CPU configuration, DRAM controller (card boot) |
| `qemu/hw/arm/rg34xxsp-usb.c` | USB PHY, MUSB with the model's host, EHCI and OHCI wiring |
| `qemu/hw/arm/rg34xxsp-crypto.c` | crypto engine |
| `qemu/hw/arm/rg34xxsp-bt.c` | Bluetooth half of the RTL8821CS, UART1's DesignWare registers |
| `qemu/hw/arm/rg34xxsp-wifi.c` | Wi-Fi half of the RTL8821CS as an SDIO card |
| `qemu/hw/arm/rg34xxsp-power.c` | TF2 slot, undervolt alarm |
| `qemu/patches/0001-*.patch` | the only changes to files QEMU already has: H616 SD host classes, SDIO card interrupt, build entries |
| `build-qemu.sh` | fetches QEMU at the pinned commit, adds the above, builds |
| `mkpanel.py` | the test's panel file (generic timing, no vendor data) |
| `h700-test.sh`, `h700-guest-check`, `h700ctl.py` | the test: runner and report (normal and `--card-boot`), in-guest part, host part and self-test |

QEMU is GPL-2.0-or-later; the new machine files carry the same licence so they could be offered upstream.
The scripts are GPL-2.0-only like the rest of ReduxOS. No QEMU binary is committed; pin and licence are in
[`PROVENANCE.md`](../PROVENANCE.md).
