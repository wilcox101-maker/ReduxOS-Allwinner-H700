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
```

Host packages (Ubuntu 24.04): `git build-essential ninja-build python3-venv pkg-config libglib2.0-dev
libpixman-1-dev libslirp-dev flex bison` to build; `mtools e2fsprogs fdisk zstd python3` to test. The build
takes about 8 CPU-minutes (3 minutes on 4 fast cores); the test about 4 minutes. No root is needed and nothing is written to a
card or to the image: the test works on a copy.

In CI, `ci.yml` builds the emulator (cached per source state) and runs the self-test on every pull request, and
boots main's newest device image on it when anything under `emulator/` changed; `device-image.yml` boots every
image it builds and keeps the report, console log and screenshots as the `virtual-device-<run>` artifact.

`h700-test.sh` writes, next to the image, `<image>.h700.txt` (the report, one row per check),
`<image>.h700.log` (the console), `<image>.h700.host.txt` (what the host side did),
`<image>.h700.screen-*.png` (panel pictures) and `<image>.h700.unimp.txt` (registers of blocks that are not
modelled which the image touched, most frequent first). Each check names its source basis in the script's
header.

### By hand

```sh
q=emulator/out/qemu-system-aarch64
$q -M rg34xxsp,audiodev=snd -m 2G -audiodev none,id=snd \
   -kernel vmlinuz -dtb sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb -append "<extlinux append line>" \
   -drive file=card.img,format=raw,if=sd,index=0 \
   -serial mon:stdio -display none -vnc 127.0.0.1:0 -qmp unix:/tmp/h700.qmp,server=on,wait=off
```

- `card.img` is a copy of the image, grown to a power of two (`truncate -s 4G`; QEMU's SD card model takes no
  other size). Kernel, device tree and the `append` line come from its BOOT partition (`h700-test.sh` shows
  how). SPL, TF-A and u-boot are not run: the machine starts the kernel and answers PSCI itself.
- `index=0` is TF1 (the boot card), `index=1` is TF2 (the games card). A slot with no drive reads as empty.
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
| Left stick | GPADC through the PI1/PI2 mux | `ABS_X`, `ABS_Y` | `f` `h` (left, right), `t` `g` (up, down) | `left-x`, `left-y` (0 to 4095, 2048 = centre) |
| Right stick | same | `ABS_RX`, `ABS_RY` | `j` `l`, `i` `k` | `right-x`, `right-y` |

Other things a test can change while the machine runs (`h700ctl.py set QMP OBJECT PROPERTY VALUE`, or QMP
`qom-set` on `/machine/OBJECT`):

| Object | Property | Meaning |
|---|---|---|
| `pmic` | `battery-percent`, `battery-mv`, `vbus` | AXP717 fuel gauge, battery voltage, USB power present |
| `thermal` | `temperature` | SoC temperature in millidegrees, as `sun8i_thermal` will report it |
| `controls` | `lid-closed` | `true` shuts the lid |
| `codec` | `starts`, `frames` (read only), `late-max-us` | counters for a test, not hardware: streams started, frames taken from the DMA, and the longest a sample pull ran after it was due (write 0 to start a new measurement) |

## What is modelled

| Block | Model | Written from |
|---|---|---|
| 4 x Cortex-A53, GIC-400, generic timer, PSCI | QEMU's own (PSCI over SMC, as TF-A provides on the device) | `sun50i-h616.dtsi` |
| CCU, R_CCU | register files; PLL lock bits follow the enable bits | `drivers/clk/sunxi-ng/ccu-sun50i-h616.c`, `ccu-sun50i-h6-r.c` |
| Timer, watchdog | QEMU's `allwinner-A10-timer` and `allwinner-wdt-sun6i` | `timer-sun4i.c`, `sunxi_wdt.c` |
| UART0 (console), UART1 | 16550 cores | `8250_dw.c` |
| SMHC0 (TF1), SMHC1 (SDIO, nothing on it), SMHC2 (TF2) | QEMU's `allwinner-sdhost` plus two H616 classes (patch `0001`) | `sunxi-mmc.c` (`sun50i_h616_cfg`, descriptor shift) |
| R_I2C + AXP717 PMIC, NMI | QEMU's `allwinner-i2c`; new AXP717 with regulators, battery, USB power, power key, interrupts | `drivers/mfd/axp20x.c`, `axp20x_battery.c`, `axp20x_usb_power.c`, `axp20x-pek.c`, AXP717 datasheet |
| PIO, R_PIO | pin function, pull, data and all interrupt banks; the handheld's keys, lid and card-detect pads | `pinctrl-sunxi.c`, `pinctrl-sun50i-h616.c`, board DT |
| GPADC and stick mux | 4 axes selected by PI1/PI2 | `sun20i-gpadc-iio.c`, board DT `adc-joystick` |
| Thermal sensor, SID, RTC, PPU, system control, PWM | register models | `sun8i_thermal.c`, `sunxi_sid.c`, `rtc-sun6i.c`, `sun50i-h6-prcm-ppu.c`, `pwm-sun8i.c` (the ReduxOS kernel's driver) |
| Display: DE33 mixer, TCON TOP, TCON0, IOMMU | composes the UI layers the mixer is given, through the IOMMU page tables, onto a 720x480 console; the PWM backlight darkens it | `sun8i_mixer.c`, `sun8i_ui_layer.c`, `sun4i_tcon.c`, `sun50i-iommu.c`, the display patches under `kernel/` |
| Sound: DMA + internal codec | the DMA engine moves samples from guest memory to the codec's FIFO; the codec plays them on a QEMU audio backend at the rate the driver set | `sun6i-dma.c`, `sun4i-codec.c` (H616 path) |

The kernel sources are read at the ReduxOS pin (`torvalds/linux` 97d73c8) with the patches under `kernel/`.
Every other H616 block is an "unimplemented device": reads give 0, and `-d unimp` logs each access.

## What is not modelled, and known differences

- **No Mali GPU.** `panfrost` fails to probe (about 10 seconds of timeouts in the log); frontends run on
  software rendering. No video engine, crypto engine, HDMI or USB either: their drivers fail to probe or
  find nothing.
- **No Wi-Fi/Bluetooth chip.** SMHC1 and UART1 exist with nothing behind them, so `rtw88` and `hci_uart`
  never start. Radio work stays on the bench.
- **No boot ROM, SPL, TF-A or u-boot.** The kernel is started directly. DRAM training, the bootloader's
  device-tree choice, bootcount and A/B slot logic are not exercised (the A/B logic has its own QEMU test,
  [`docs/ro-root.md`](../docs/ro-root.md)).
- **Timing is not the device's.** QEMU's generic timer runs on whole nanoseconds, so the machine declares a
  25 MHz counter instead of 24 MHz to keep guest time and host time in step (with 24 MHz the guest clock ran
  1.6 % fast and the sound drifted). Code runs at emulation speed, not Cortex-A53 speed: do not read
  performance, boot time or races from this model.
- **Power is not modelled.** Regulators hold whatever the driver writes but gate nothing, the battery does
  not drain, and suspend-to-RAM has not been tried. CPU frequency changes are accepted and have no effect.
- **Display:** only the UI (RGB) layers are drawn; YUV video planes are not. The panel's SPI init commands
  are accepted and ignored. IOMMU faults are reported only while a frame is being composed.
- **Cards:** the SD host inherits two QEMU quirks (an SDIO interrupt after each DMA transfer; a DMA read with
  no data raises nothing). The image's drivers cope with both.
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
| `qemu/patches/0001-*.patch` | the only changes to files QEMU already has: H616 SD host classes, build entries |
| `build-qemu.sh` | fetches QEMU at the pinned commit, adds the above, builds |
| `mkpanel.py` | the test's panel file (generic timing, no vendor data) |
| `h700-test.sh`, `h700-guest-check`, `h700ctl.py` | the test: runner and report, in-guest part, host part |

QEMU is GPL-2.0-or-later; the new machine files carry the same licence so they could be offered upstream.
The scripts are GPL-2.0-only like the rest of ReduxOS. No QEMU binary is committed; pin and licence are in
[`PROVENANCE.md`](../PROVENANCE.md).
