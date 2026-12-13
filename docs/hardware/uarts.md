# UARTs: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 3, primary sources only). Tags: [D] source, [V] device (raw log), [I] inference.

## Summary
- Two of the six UARTs are used: **UART0** on PH0/PH1 is the debug console, **UART1** on PG6-PG9 (TX, RX, RTS, CTS) is the RTL8821CS Bluetooth link [D] [1][4]. UART2-5 are `disabled` in the stock DT [D] [1].
- The IP is a 16550-compatible block: 256-byte FIFOs, hardware flow control (MCR AFCE), 1.5 Mbit/s at a 24 MHz APB2 clock [D] [2] §9.2.1, p612. The ReduxOS u-boot sets APB2 to OSC24M/1 and Linux keeps it [D] [21][22].
- UART1 runs on the PG bank, which both stock and mainline put in 1.8 V mode; the RTL8821CS UART follows its VIO_HOST level (1.8-3.3 V) [D] [3] §7.5.1, [12][13][14].
- PH1 already had a pull-up before ReduxOS PR #66: u-boot SPL sets it and Linux leaves bias alone when the DT gives none [D] [20][15]. So the "floating RX" story for the bench 6 freeze is not supported by source.
- The only source path by which RX garbage runs kernel code is serial **SysRq** on the console port (ttyS0), which is on in the ReduxOS kernel [D] [6][7][8].
- Top open item: the bench 6 stall text exists only in a project letter; no raw log of it is staged.

## Datasheets and primary sources
- **H616 User Manual V1.0** (Allwinner, official) [2], read from the Stanford mirror. UART §9.2 (p594-616), GPIO pull and power-mode registers §9.6 (p694-758).
- **RTL8821CS datasheet Rev 0.2** (Realtek, official, "confidential" marking) [3]: §5.4 pins, §5.10 BT_DIS#, §7.4.7 BT on/off timing, §7.5 UART.
- Mainline Linux at the ReduxOS pin 97d73c8 [4]-[11]; u-boot v2026.10, the tag ReduxOS builds [20]-[22].
- Allwinner sun50iw9 BSP (Linux 4.9, Orange Pi branch): `sunxi-uart.c`, `pinctrl-sunxi.c` [12][13]. Same SoC family; Anbernic's own BSP source is not public.
- Stock vendor DT, firmware 202505 [1]. Raw bench logs [16]-[19].

## Wiring and pins
| Signal | SoC pin | Stock DT (default / sleep) | Mainline + ReduxOS DT | Evidence |
|---|---|---|---|---|
| UART0 TX / RX | PH0 / PH1 | `uart0@0` mux 2, pull 1 (up) / `uart0@1` mux 7, no pull | `uart0_ph_pins`, no bias upstream; ReduxOS adds `bias-pull-up` | [D] [1] L2089-2097, L1195, L2264-2277; [4] L429; [5] L213 |
| UART1 TX / RX | PG6 / PG7 | `uart1@0` mux 2, drive 1, pull 1 / `uart1@1` mux 7, no pull | `uart1_pins` + ReduxOS `bias-pull-up` | [D] [1] L1204-1221, L2279-2292; [4] L435; [5] L217 |
| UART1 RTS / CTS | PG8 / PG9 | same group, pnames `uart1_rts`, `uart1_cts` | `uart1_rts_cts_pins`, `uart-has-rtscts` + ReduxOS `bias-pull-up` | [D] [1] L1206; [9] L41-53; [5] L221 |
| BT enable (BT_DIS#) | PG19 | `bt_rst_n` output | `enable-gpios` | [D] [1] L4357; [9] L50 |
| BT wake / host wake | PG17 / PG16 | `btlpm` `bt_wake`, `bt_hostwake` (eint) | `device-wake-gpios`, `host-wake-gpios` | [D] [1] L4362-4366; [9] L49-51 |

Reset state [D] [2]: PG_CFG0 defaults to 0x7777_7777 (all pins I/O-disabled, p706); PG_PULL0 defaults to 0x0554 (pull-up on PG1-PG5 only, so PG6-PG9 have none, p711); PH_PULL0 defaults to 0x0050 (PH2, PH3 only, p717). The manual names 4.7 k, 15 k and 100 k as pull values without saying which a pin gets (p694).

Bank voltage [D]: the power-mode register PIO_POW_MOD_SEL (0x0340) has bits only for PC (2), PG (6), PI (8) and the VCC-IO group with PH and PF (12); 1 = 1.8 V mode [2] p757. Stock sets PG to 1.8 V: the SDIO node has `sdio-used-1v8` [1] L3392, which makes the BSP call `sunxi_sel_pio_mode(..., 1.8 V)` and set bit 6 [12] `sunxi-mmc.c` L2366-2369, [13] L1718-1770 (enabled for sun50iw9 in `pinctrl-sunxi.h` L36-39). Mainline does the same from `vcc-pg-supply = <&reg_aldo4>` (1.8 V) [10] L225, L291-295, via `sunxi_pinctrl_set_io_bias_cfg()` [15] L725-800. PH (UART0) sits in the VCC-IO group, which neither driver switches, so it stays in its reset 3.3 V mode [I from [2] p757 default 0 and [15]].

Debug pads: retail units have bare pads; position and order are not in any primary source read.

### Register map
UART n is at 0x05000000 + n × 0x400, GIC SPI n (ID 32+n), 32-bit registers [D] [2] p31, §9.2.5; [4] L552-628. UART0 and UART5 are 2-wire, UART1-4 4-wire [D] [2] §9.2.1. The manual's register list has no CPR (0xF4) register [D] [2] p604-605.

## How the stock firmware drives it
- Driver `sunxi-uart` (BSP). Console `console=ttyS0`, `earlyprintk=sunxi-uart,0x05000000` in the DT bootargs [D] [1] L5066.
- With `CRTSCTS` the BSP sets MCR AFE, so flow control is done by the UART hardware; RX trigger is half FIFO above 9600 baud; baud and LCR are changed through UART_HALT `FORCECFG` and `LCRUP`, which the manual provides for "configure at busy" [D] [12] `sunxi-uart.c` L1155-1200, L373-388; [2] §9.2.3.5.4 p599. The BSP FIFO size for this SoC family is 256 [D] [12] `sunxi-uart.h` L264.
- The stock DT has a `bt` node (`bt_rst_n` = PG19 output) and a `btlpm` node bound to `uart_index = 1` [D] [1] L4352-4366. How stock user space attaches H5 (earlier pages: `rtk_hciattach` at 115200) is unverified (project note only).

## How other projects handle it
- **Mainline** (pin 97d73c8): `snps,dw-apb-uart` with 8250_dw; no bias on the UART groups; BT child `realtek,rtl8821cs-bt`, `realtek,rtl8723bs-bt` [D] [4][9]. `hci_h5` matches the second string, so the chip gets the 8723BS data with `H5_INFO_WAKEUP_DISABLE` [D] [11] L1119-1150.
- **ROCKNIX**, **Knulli**, **muOS**, **Batocera**: not re-read this round (leads only). The raw ROCKNIX bench 8b log shows ttyS1 with `brk:1` to `brk:5` and once `pe:1` [V] [19] L110-321.

## ReduxOS today
- DT adds `bias-pull-up` to `uart0_ph_pins`, `uart1_pins`, `uart1_rts_cts_pins` [D] [5] L200-223. Kernel: 8250_dw; config fragment sets nothing for SysRq, so arm64 defconfig `MAGIC_SYSRQ=y` and the Kconfig defaults `MAGIC_SYSRQ_SERIAL=y`, `MAGIC_SYSRQ_DEFAULT_ENABLE=0x1` apply [D] [7] L684-711, [23].
- Rootfs: Ubuntu noble procps ships `/etc/sysctl.d/10-magic-sysrq.conf` with `kernel.sysrq = 176` and `10-console-messages.conf` with `kernel.printk = 4 4 1 7` [D] [24]. noble systemd ships no SysRq setting [D] [24].
- Linux sees the DW port as a 16-byte 16550A because CPR reads 0, and so enables neither the 256-byte FIFO nor AFE [D] [6] `8250_dwlib.c` L229-256, `8250_port.c` L66-73, L2722-2734. Raw logs show `uart:16550A MMIO32:0x0000000005000400 ... RTS|CTS|DTR` for ttyS1 [V] [17] L60.
- Raw counters [V]: bench 8 ttyS0 `tx:525 rx:0` with no fe/brk through the wire-wiggle window 15:44:32-15:45:28 and `rcu=0` [17] L1416-1427; ttyS1 `brk:2` on ReduxOS with the pull-ups [17] L60, [18] L2260.
- UART1 bring-up in `hci_h5` [D] [11]: probe takes the enable GPIO low (L893); `h5_btrtl_open()` sets no flow control, even parity, 115200 (L999-1002), holds enable low 100 ms, then high and waits 500 ms (L1013-1020); `h5_btrtl_setup()` sends vendor command 0xfc17, waits 10-20 ms, then switches host baud and flow control (L956-977). ReduxOS patch 0014 makes the 100/500 ms values module parameters, defaults unchanged.

### Bench 6 freeze: what the primary sources say
- The staged raw bench 6 serial log starts at 15:22 (row 4) and has **no** stall line; its one reboot (log L80) shows no kernel message before U-Boot, and the 60-minute soak boot logged 0 stall/oops lines [V] [16] L7-17, L80, L385-416. The stall text ("rcu_preempt detected stalls ... ->cpu=0" at 78 s) is quoted only in a project letter: unverified (project note only).
- Noise cannot make a fast IRQ storm. The UART receives at most one character per frame, a held-low line yields "one and only one" zero character, and each IRQ drains at most 256 characters [D] [2] p614; [6] `8250_port.c` L1692-1705. At 115200 8N1 that is at most about 11,500 characters per second [I, arithmetic].
- RX noise can run kernel code only through SysRq: a break arms `port->sysrq` for 5 s on the console port, and the next non-zero character is handled by `handle_sysrq()` from the IRQ path on the CPU that takes ttyS0's IRQ [D] [8] `serial_core.h` L1200-1260, L1314-1333; [6] `8250_port.c` L1647-1683, L3242. With mask 176 only sync, remount-read-only and reboot/power-off keys act; others print a line [D] [7] `sysrq.c` L583-638; [24].

## Solutions
| # | Problem | Design (what ReduxOS does to the hardware) | Primary source | How verified |
|---|---|---|---|---|
| U1 | RX idle level owned by the bootloader | Keep `bias-pull-up` on PH1 (and PH0) in our DT, so Linux sets the pull itself; matches stock pull 1 and the SPL value | [1] L2096; [20] L136-139; [15] L278-306 | Decompile the built DTB (`dtc -I dtb`) and check the property; register PH_PULL0 bits 2-3 = 01 needs a device check (only after the source avenues are reported exhausted) **Implemented 2026-12-13, desk only.** |
| U2 | RX garbage can trigger SysRq on ttyS0 | Set `CONFIG_MAGIC_SYSRQ_SERIAL=n` in `kernel/config/rg34xxsp.config` (keyboard and `/proc/sysrq-trigger` SysRq stay). Kconfig names this case: "a disconnected TTL level serial ... spurious false sysrq detects" | [7] L693-701; [8] L1314-1333 | Built `.config` shows `# CONFIG_MAGIC_SYSRQ_SERIAL is not set`; `uart_handle_break()` then compiles without the SysRq branch [8] L1321 |
| U3 | UART1 lines float while BT_DIS# is low | Keep `bias-pull-up` on PG6-PG9: reset default has no pull there, and BT_DIS# low "also disables" the chip UART. With CTS pulled high the host reads "not clear" when the chip is off | [2] p706, p711; [3] §5.10; [1] L1204-1212 | DTB check as U1. Breaks still seen on ttyS1 with pull-ups ([17] L60), so the chip drives its TX low at some point; harmless, ttyS1 is not a console [D] [8] L1322 **Implemented 2026-12-13, desk only.** |
| U4 | Chip timing (§7.4.7, §7.5) | BT_DIS# low ≥ 100 ms (TOFF_BT), high ≥ 100 ms (TON_BT); first command at 115200 even parity; after the chip's Tnon_rdy (1-10 ms) its RTS (our CTS, PG9) can be read as "ready". Design: after enable goes high, poll CTS until asserted, bounded by today's 500 ms, before H5 SYNC | [3] §7.4.7 Table 20, §7.5 Table 24, §7.5.2; [11] L999-1020 | Source: hci_h5 timing meets TOFF_BT (100 ms). The CTS-ready step needs a device check (only after the source avenues are reported exhausted). Cold-boot BT detail: [rtl8821cs.md](rtl8821cs.md) |
| U5 | 1.5 Mbaud with software flow control | Describe the H616 UART to 8250_dw with our own platform data for an H616 compatible: FIFO 256, AFCE present. Linux then sets MCR AFE for `CRTSCTS` and uses the full FIFO, as the hardware offers | [2] §9.2.1, p612; [6] `8250_dwlib.c` L238-246, `8250_port.c` L2722-2734 | Source review; `/proc/tty/driver/serial_8250` shows the port type, needs a device check for `oe:` counts **Implemented 2026-12-13 as kernel/patches/0015-0017 (binding, 8250_dw cpr_value, H616 dtsi), compile-tested.** |
| U6 | Baud accuracy | APB2 = 24 MHz: 1.5 Mbaud divides exactly (divisor 1); 115200 uses divisor 13 = 115,385 baud (+0.16 %). Chip side 1.5 Mbaud error -0.31 % | [22] L77-85; [3] Table 22 | Arithmetic [I]; both within normal UART tolerance |

Not determined by sources: why bench 6 stalled. Missing: the raw console capture of the stall (stack of the stalled CPU). Without it the source cannot tie the stall to the UART at all.

## Assumptions removed
- "A floating UART0 RX froze bench 6" and "the pull-up fixed it": PH1 was already pulled up by u-boot SPL, and no raw log of the stall is staged.
- "Bench 6 stalled with an RCU stall on CPU 0" as a [V] fact: now unverified (project note only).
- "The internal pull is about 100 kOhm": the manual gives three values and no per-pin value.
- "The console is 3.3 V on the owner's unit" as [V]: no raw log measures it; now [I] from the VCC-IO group default.
- Bench 8 U2 "proves" the pull-up: the electrical state of PH1 was the same before PR #66, so it cannot discriminate.
- Other distros' UART handling: not re-read; leads only.

## Unknowns
| Unknown | Why it matters | How to settle it (source avenues) |
|---|---|---|
| Cause of the bench 6 stall | Whether any UART change is needed beyond U1/U2 | Raw console capture of that boot (owner's PC, if kept). **Exhausted:** staged raw logs [16]-[19], 8250/serial core/SysRq source |
| Debug pad position and order | Safe wiring | **Exhausted:** stock DT, board-photo searches (round 2). Needs a device check (only after the source avenues above are reported exhausted) |
| What the chip drives on its TX while BT_DIS# is low | Source of ttyS1 breaks | Datasheet says only "UART interface will be also disabled" [3] §5.10. **Exhausted** for Rev 0.2 |
| Which pull value (4.7 k/15 k/100 k) PH1 and PG7 get | Noise margin with a dangling wire | Not in the H616 manual [2] p694; next: H616 datasheet electrical tables (linux-sunxi copy unreachable) |

## Sources
1. Stock DT rg34xxsp 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts
2. H616 User Manual V1.0: https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (§9.2 p594-616; §9.6.3.3 p694; p696-717; p757-758)
3. RTL8821CS datasheet Rev 0.2: https://datasheet4u.com/pdf/1546701/RTL8821CS.pdf
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L429
5. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` (this repo)
6. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/tty/serial/8250/8250_port.c#L1624, `8250_dw.c#L397`, `8250_dwlib.c#L229`
7. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/lib/Kconfig.debug#L684 and `drivers/tty/sysrq.c#L583`
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/include/linux/serial_core.h#L1200
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts#L41
10. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L220
11. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/bluetooth/hci_h5.c#L936
12. Allwinner BSP Linux 4.9 (Orange Pi branch `orange-pi-4.9-sun50iw9`): https://github.com/orangepi-xunlong/linux-orangepi/blob/orange-pi-4.9-sun50iw9/drivers/tty/serial/sunxi-uart.c and `drivers/mmc/host/sunxi-mmc.c`
13. Same BSP, `drivers/pinctrl/sunxi/pinctrl-sunxi.c#L1718` and `pinctrl-sunxi.h#L36`
14. Mainline `drivers/pinctrl/sunxi/pinctrl-sunxi.h#L106` (POW_MOD offsets) at the pin
15. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/pinctrl/sunxi/pinctrl-sunxi.c#L278
16. Raw bench 6 serial log `reduxos-bench6-serial.log` (owner's bench uploads)
17. Raw bench 8 SSH log `reduxos-bench8-ssh.log` (UTF-16 original, owner's bench uploads)
18. Raw bench 8 UART log `reduxos-bench8-uart.log`
19. Raw ROCKNIX bench 8b UART log `rocknix-bench8b-uart.log`
20. u-boot v2026.10 `arch/arm/mach-sunxi/board.c#L136`: https://github.com/u-boot/u-boot/blob/v2026.10/arch/arm/mach-sunxi/board.c#L136 (tag from ReduxOS `uboot/build-uboot.sh` L39)
21. Mainline `drivers/clk/sunxi-ng/ccu-sun50i-h616.c#L281` and `#L462` at the pin (APB2 mux, UART gates; no `assigned-clocks` in the dtsi)
22. u-boot v2026.10 `arch/arm/mach-sunxi/clock_sun50i_h6.c#L77`
23. ReduxOS `kernel/build-kernel.sh` L8, L79-87 and `kernel/config/rg34xxsp.config`
24. Ubuntu noble arm64 packages `procps_4.0.4-4ubuntu3` and `systemd_255.4-1ubuntu8` (http://ports.ubuntu.com/ubuntu-ports/pool/main/), file lists and sysctl.d contents
