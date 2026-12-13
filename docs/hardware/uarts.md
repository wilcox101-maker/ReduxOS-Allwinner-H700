# UARTs: RG34XX-SP hardware reference
> Last checked 2026-12-13 (round 2). Tags: [D] source, [V] device, [I] inference.

## Summary
- Two of the H700's six UARTs are used: **UART0** (PH0/PH1) is the debug console at 115200, and **UART1** (PG6-PG9 with RTS/CTS) is the RTL8821CS Bluetooth H5 link [D] [1][4]. The console runs at 115200 8N1, 3.3 V, on the owner's unit [V] [19].
- UART2 to UART5 exist in the stock DT but are `disabled`; their pins serve other jobs (TWI3, DRAM straps, rumble PWM) [D] [1].
- The IP is a 16550-compatible DesignWare block with **256-byte** TX and RX FIFOs, at 0x05000000 + n × 0x400 [D] [2] §9.2.1, §9.2.5.
- After the Bluetooth firmware loads, UART1 runs at **1,500,000 baud with hardware flow control**, set by the chip's config file [D] [9][20][21].
- ReduxOS adds the stock **pull-ups** on PH0/PH1 and PG6-PG9 [D] [6]. A floating UART0 RX was linked to a bench 6 freeze; with the pull-up, bench 8 U1/U2 and bench 9 U1 passed [V] [10][11][12].
- Top unknown: where the debug pads are on the SP board and in which order; no public source has it.

## Datasheets and primary sources
- **H616 User Manual V1.0** (Allwinner, official) [2]. linux-sunxi.org still returned HTTP 521 on 2026-12-13; the same document was read from the Stanford mirror (831 pages, "H616 User Manual (Revision 1.0)"). UART: §9.2 (p594-604). CCU: §3.3.5.49 APB2 (p84), §3.3.5.81 UART bus gating (0x090C). Memory map: p31.
- Mainline `sun50i-h616.dtsi` at the ReduxOS pin [4]; `8250_dw.c`, `8250_port.c` [5]; `hci_h5.c` [9]; `btrtl.c` [20].
- Patch series 1199446 v6 (third party, not merged): *serial: 8250_dw: describe the Allwinner H616 and A523 UART configurations* [3].
- Stock vendor DT, firmware 202505 [1]; stock `env.txt` and `kernel.config` [7].

## Wiring and pins
| Signal | SoC pin | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| UART0 TX | PH0 | `uart0@0` mux 2, pull 1 (up); sleep state mux 7 (pins off), pull off | `uart0_ph_pins`; ReduxOS adds `bias-pull-up` | [D] [1] L2082-2091, L1195-1202; [4] L429; [6] L213 |
| UART0 RX | PH1 | same group | same | as above |
| UART1 TX / RX | PG6 / PG7 | `uart1@0` mux 2, drive 1, pull 1; sleep `io_disabled` | `uart1_pins`; ReduxOS adds `bias-pull-up` | [D] [1] L1203-1221; [4] L435; [6] L217 |
| UART1 RTS / CTS | PG8 / PG9 | same group (pnames `uart1_rts`, `uart1_cts`) | `uart1_rts_cts_pins` + `uart-has-rtscts`; ReduxOS adds `bias-pull-up` | [D] [1]; [4] L441; [8] L41-44; [6] L221 |
| UART2 TX/RX/RTS/CTS | PH5-PH8 | `uart2@0` group defined, node `disabled` | `uart2` `disabled`, no pins | [D] [1] L1222-1240, L2294 |
| UART5 TX/RX | PH2/PH3 | `uart5@0` group (pnames say `uart3_*`), node `disabled` | `uart5` `disabled` | [D] [1] L1280-1288, L2339 |
| UART3, UART4 | none | nodes `disabled`, empty `pinctrl-0` | `disabled` | [D] [1] L2309, L2324 |

Pin conflicts if a spare UART were ever enabled [D] [1][13]: PH5 is TWI3 (enabled on stock, no children), PH6/PH7/PH8 are boot0 DRAM-select straps, PH2 is the rumble PWM2, PH0/PH1 are also the bootloader's `uart_para` debug pins.

Debug pads: retail units have bare pads, no connector [D] [6] (comment at L200). The owner reaches them with wires through a case opening (bench 6 photo) [V] [10]; the console works at 115200 8N1 3.3 V [V] [19] (K3). Pad positions are not recorded anywhere. Closest public lead, another model (RG35XX SP, Chris Morgan, 2024-05-20): "4 pinholes on the bottom right corner" under the back cover; pins 1 and 4 read 0 V and 0 ohm to ground, pins 2 and 3 read 3.2 V (TX/RX, order not stated) [D, third party] [14].

### Register map and IP
| UART | Base | GIC SPI (ID) | DMA DRQ | Wires |
|---|---|---|---|---|
| UART0 | 0x05000000 | 0 (32) | 14 | 2 |
| UART1 | 0x05000400 | 1 (33) | 15 | 4 |
| UART2 | 0x05000800 | 2 (34) | 16 | 4 |
| UART3 | 0x05000c00 | 3 (35) | 17 | 4 |
| UART4 | 0x05001000 | 4 (36) | 18 | 4 |
| UART5 | 0x05001400 | 5 (37) | 19 | 2 |
Sources: bases [D] [2] p31 and §9.2.5 p604, and [4] L552-628; IDs [D] [2] p159; wire count [D] [2] §9.2.1 ("UART0, UART5: 2-wire; UART1, UART2, UART3, UART4: 4-wire"); DMA [D] [4]. Each window is 0x400 with 32-bit registers (`reg-shift = <2>`, `reg-io-width = <4>`). The stock DT has the same bases and IRQs [D] [1] L2264-2350.

Manual feature list [D] [2] §9.2.1 p594: compatible with 16550; **256-byte TX and RX FIFOs**; up to 4 Mbit/s with a 64 MHz APB clock and **1.5 Mbit/s with a 24 MHz APB clock**; even/odd/no parity; DMA; hardware flow control; IrDA; RS-485. Registers beyond 16550 include `UART_USR` 0x7C, `UART_TFL` 0x80, `UART_RFL` 0x84, `UART_HSK` 0x88, `UART_HALT` 0xA4, `UART_DBG_DLL/DLH` 0xB0/0xB4 [D] [2] §9.2.5.

Clock: the UART bus clocks hang off APB2 [D] [22] L462-467. APB2 resets to OSC24M/1 [D] [2] §3.3.5.49, and mainline u-boot's `clock_init_uart()` sets it to OSC24M, N=1, M=1 [D] [23] L77-85. So the UART input clock is 24 MHz [I, the ReduxOS u-boot build's clock code was not read at its own pin]. 1.5 Mbaud is then the manual's limit and divides exactly (24 MHz / 16 / 1) [I].

FIFO in Linux: the DW CPR register reads zero on H616, so the 7.4 kernel treats the port as a 16-byte 16550A [D, third party] [3]. Bench 8 shows `uart:16550A MMIO32:0x0000000005000400` for ttyS1 [V] [11]. Series 1199446 would use the full 256 bytes.

## How the stock firmware drives it
- Driver: Allwinner BSP `CONFIG_SERIAL_SUNXI=y` with console, DMA off, no sunxi earlycon [D] [7] (kernel.config L1803-1806). Compatible `allwinner,sun50i-uart`; `uart0_type = 2`, `uart1_type = 4` [D] [1] L2264-2292.
- Console: DT `bootargs` = `earlyprintk=sunxi-uart,0x05000000 loglevel=8 initcall_debug=1 console=ttyS0 init=/init` (u-boot replaces it) [D] [1] L5066. u-boot env: `console=ttyS0,115200`, `loglevel=4` [D] [7]. Aliases `serial0..5` map to the six nodes [D] [1] L5029.
- A `serial-getty@ttyS0` is created by systemd from `console=ttyS0` [I, systemd-getty-generator behaviour] [13].
- Bluetooth: `dmenu` calls `setBluetooth.sh`, which runs `rtk_hciattach -n -s 115200 ttyS1 rtk_h5` [D] [13]. Chip side: [rtl8821cs.md](rtl8821cs.md).

## How other projects handle it
| Project | UART0 console | UART1 Bluetooth | Source |
|---|---|---|---|
| Mainline (pin 97d73c8) | `serial0 = &uart0`, `stdout-path = "serial0:115200n8"`, `uart0_ph_pins`, no bias | `uart1` + RTS/CTS, `realtek,rtl8821cs-bt` child, enable PG19, wake PG17, host-wake PG16 | [D] [8] |
| ROCKNIX (19d2594, 2026-12-11) | `console=ttyS0,115200 console=tty0 systemd.debug_shell=ttyS0` (a passwordless root shell on UART); no UART bias patch found | upstream node | [D] [15] `options` L31 |
| Knulli (ab3a680) | stock 4.9 kernel and stock DT | `rtk_hciattach -n -s 115200 ttyS1 rtk_h5` | [D] [16] `S32bluetooth` L49 |
| muOS (internal, main, read 2026-12-13) | stock kernel | `rtk_hciattach -n -s 115200 /dev/ttyS1 rtk_h5` | [D] [17] |
| Batocera (d40424c) | mainline + ROCKNIX patch set; no UART patch | upstream node | [D] [18] |

## ReduxOS today
- DT: `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` adds `bias-pull-up` to `uart0_ph_pins`, `uart1_pins` and `uart1_rts_cts_pins` (PR #66) [D] [6] L200-223. Its comment records that bench 6 froze with an RCU stall on CPU 0 when the UART0 RX wire came loose [V] [6]; bench7-next: "a loose RX froze the device in bench 6" [V] [10].
- Bench evidence for the pull-up: bench 8 U1 PASS (no cable, `tx:525 rx:0`, no fe/brk over 60 s), U2 PASS (RX wire wiggled 60 s, 0 RCU stalls, no freeze) [V] [11]; bench 9 U1 PASS (`tx:1716 rx:44`, unchanged over 69 s) [V] [12]. Bench 9 U2 not run [12].
- Command line: default `ro rootwait console=ttyS0,115200 panic=10 quiet` (`image/rootfs/etc/default/u-boot` L11); the debug entry adds `earlycon=uart8250,mmio32,0x05000000 loglevel=8 ignore_loglevel` (`image/rootfs/usr/local/sbin/h700-kernel-fallback` L14) [D]. On 7.4 the port stats file is `/proc/tty/driver/serial_8250` [V] [11].
- UART1 H5 [D]: `h5_btrtl_open()` starts at 115200, even parity, no flow control [9] L999-1002. After firmware load, `btrtl_get_uart_settings()` reads config entry offset 0x000C: the first 4 bytes are the chip's baud code, bit 2 of byte 12 is flow control [20] L1474-1487; the host then switches [9] L969-970. ReduxOS ships `linux-firmware-realtek` (`image/packages.txt` L30); Ubuntu noble-updates 20240318.git3b128b60-0ubuntu3.1 links `rtl8821cs_config.bin` to `rtl8761b_config.bin` [21], as upstream linux-firmware does (WHENCE). That 25-byte file has one entry, 0x000C, with code `0x04928002` (1,500,000 baud, [20] L1418-1420) and byte 12 = 0x5F (flow control on). Bench 8 shows ttyS1 with `RTS|CTS` [V] [11], which fits.
- Config: `BT_HCIUART_SERDEV`, `_3WIRE`, `_RTL` (`kernel/config/rg34xxsp.config` L55-58); `MAGIC_SYSRQ=y` from arm64 defconfig, so `MAGIC_SYSRQ_SERIAL` defaults to y [D] [24].

### Bench 6 stall: what the source says [I]
Not settled, but the source narrows it. Under the DW driver, each UART IRQ runs with the port lock held and local IRQs off (`uart_port_lock_check_sysrq_irqsave`), and one IRQ reads up to 256 characters or breaks [D] [5] `8250_dw.c` L397-470, `8250_port.c` L1692-1702. A floating RX line produces breaks and junk. On ttyS0 a break arms the serial SysRq check (`uart_handle_break`, `8250_port.c` L1647-1656), and Kconfig itself warns that "a disconnected TTL level serial ... can generate some garbage that can lead to spurious false sysrq detects" [D] [24]. Candidates, none proven: an IRQ storm pinning CPU 0, or a spurious SysRq whose console output at 115200 holds CPU 0. The pull-up removes the trigger in both cases. Whether a SysRq was logged in bench 6 is not in the bench file.

## Unknowns
| Unknown | Why it matters | How to settle it |
|---|---|---|
| Debug pad positions and pin order on the SP board | Safe wiring for others | **Exhausted:** web search for RG34XX-SP teardowns, board photos and UART notes (none found); Redux `hardware-map.md`, H700 research notes (only the RG35XX SP lead [14] and RG35XX H header, other boards); the bench 6 photo shows only wires entering the case. Needs a device check (only after the source avenues above are reported exhausted) |
| Root cause of the bench 6 RCU stall | Whether the pull-up fixes or masks it | Source read (above). Open: the bench 6 kernel log, if kept on the owner's PC (`reduxos-bench6-serial.log`), for `sysrq:` or `rcu_sched` stack lines; lore search for DW 8250 floating-RX IRQ storms (not yet found) |
| UART clock rate in the ReduxOS u-boot build | Confirms 24 MHz and the 1.5 Mbaud limit | Read `clock_init_uart()` at the ReduxOS u-boot pin (master read [23]) |
| Whether UART2-5 pads reach any test point | Spare console options | **Exhausted:** stock DT (all `disabled`), web search (nothing) |

## Sources
1. Stock vendor DT, rg34xxsp 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts
2. H616 User Manual V1.0 (Allwinner, 2019): read from https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf (linux-sunxi copy https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf returned HTTP 521 on 2026-12-13)
3. Patch series 1199446 v6, James Hilliard, 2026-11-02: https://patchwork.kernel.org/series/1199446/
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L429
5. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/tty/serial/8250/8250_dw.c#L397 and https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/tty/serial/8250/8250_port.c#L1692
6. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` (this repo)
7. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/env.txt and `kernel.config` in the same folder
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L21 and `sun50i-h700-anbernic-rg35xx-plus.dts#L41`
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/bluetooth/hci_h5.c#L969
10. Bench 6: `reduxos-bench/bench6-results.md`, `bench6-uart-wiring.jpg`, `bench7-next.md` L8 (owner's project files)
11. Bench 8: `reduxos-bench/bench8-results.md` rows U1, U2 and L38 (owner's project files)
12. Bench 9: `reduxos-bench/bench9-results.md` row U1 (owner's project files)
13. H700 research: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md (tables 1-3, 12) and `docs/stock-re-boot-and-userspace.md` (L543, L633, L721)
14. Chris Morgan, "Development Information for Anbernic RG35XXSP", 2024-05: https://macromorgan.blogspot.com/2024/05/anbernic35xxspinfoextract.html (summarised in H700 research `docs/rg35xxh-codeasm-lessons.md` L17)
15. ROCKNIX `projects/ROCKNIX/devices/H700/options`, commit 19d2594: https://github.com/ROCKNIX/distribution
16. Knulli `board/batocera/allwinner/h700/fsoverlay/etc/init.d/S32bluetooth`, commit ab3a680: https://github.com/knulli-cfw/distribution
17. muOS `device/rg34xx-sp/config/bluetooth/attach`: https://github.com/MustardOS/internal
18. Batocera `board/batocera/allwinner/h700/`, commit d40424c: https://github.com/batocera-linux/batocera.linux
19. H700 research `docs/master-task-list.md` row K3 (bench 1, 2026-11-30): https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/master-task-list.md
20. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/bluetooth/btrtl.c#L1406
21. Ubuntu noble-updates `linux-firmware-realtek_20240318.git3b128b60-0ubuntu3.1_all.deb` (http://ports.ubuntu.com/ubuntu-ports/pool/main/l/linux-firmware-realtek/), file `lib/firmware/rtl_bt/rtl8761b_config.bin.zst`; upstream https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/WHENCE
22. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/clk/sunxi-ng/ccu-sun50i-h616.c#L462
23. https://github.com/u-boot/u-boot/blob/master/arch/arm/mach-sunxi/clock_sun50i_h6.c#L77 (read 2026-12-13)
24. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/lib/Kconfig.debug#L693 and `arch/arm64/configs/defconfig` L1862
