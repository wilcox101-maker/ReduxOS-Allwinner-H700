# UARTs: RG34XX-SP hardware reference
> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- Two of the H700's six UARTs are used: **UART0** (PH0/PH1) is the debug console at 115200, and **UART1** (PG6-PG9 with RTS/CTS) is the RTL8821CS Bluetooth H5 link [D] [1][4].
- UART2 to UART5 exist in the stock DT but are `disabled`; their pins serve other jobs (TWI3, DRAM straps, rumble PWM) [D] [1].
- The IP is a Synopsys DesignWare 8250 block (`snps,dw-apb-uart`) at 0x05000000 + n × 0x400 [D] [4].
- ReduxOS keeps the upstream nodes and adds the stock **pull-ups** on PH0/PH1 and PG6-PG9 [D] [6]. A floating UART0 RX was linked to a bench 6 freeze; with the pull-up, bench 8 U1/U2 and bench 9 U1 passed [V] [10][11][12].
- Top unknown: the H616 user manual's UART chapter could not be fetched (linux-sunxi.org returned HTTP 521 on 2026-12-13), so the FIFO depth rests on a third-party patch series [3].

## Datasheets and primary sources
- H616 User Manual V1.0 (Allwinner, official, linux-sunxi cleaned copy) [2]: UART chapter. **Not read**: HTTP 521 from linux-sunxi.org and a reset from web.archive.org on 2026-12-13. No section numbers are cited here for that reason.
- Mainline `sun50i-h616.dtsi` at the ReduxOS pin (register map, IRQs, DMA, pin groups) [4]; `8250_dw.c` (driver) [5]; `hci_h5.c` (H5 line setup) [9].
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

The debug pads: retail units have bare pads, no connector [D] [6] (comment at L200). On the bench the owner reaches them with wires through a case opening (bench 6 photo) [V] [10]. The pad positions and pin order on the SP board are not in any source read here. On the RG35XX SP, a public lead says 4 pinholes, pin 1 GND, 3.3 V level, 115200 [D] [14] (third party, other model).

### Register map and IP [D] [4]
| UART | Base | GIC SPI | DMA DRQ | Clock / reset |
|---|---|---|---|---|
| UART0 | 0x05000000 | 0 | 14 | `CLK_BUS_UART0` / `RST_BUS_UART0` |
| UART1 | 0x05000400 | 1 | 15 | `CLK_BUS_UART1` |
| UART2 | 0x05000800 | 2 | 16 | `CLK_BUS_UART2` |
| UART3 | 0x05000c00 | 3 | 17 | `CLK_BUS_UART3` |
| UART4 | 0x05001000 | 4 | 18 | `CLK_BUS_UART4` |
| UART5 | 0x05001400 | 5 | 19 | `CLK_BUS_UART5` |
Each window is 0x400, `reg-shift = <2>`, `reg-io-width = <4>` (32-bit registers) [D] [4] L552-628. The stock DT has the same bases and IRQs [D] [1] L2264-2350.

FIFO: series 1199446 states the H616 UART has **256-byte** TX and RX FIFOs, that its DesignWare CPR register reads as zero, and that generic probing therefore treats it as a 16-byte 16550A; RX trigger levels 1/64/128/254 [D, third party] [3]. Bench 8 shows the 7.4 kernel reporting `uart:16550A MMIO32:0x0000000005000400` for ttyS1, which fits that description [V] [11]. The manual was not available to confirm the depth.

## How the stock firmware drives it
- Driver: Allwinner BSP `CONFIG_SERIAL_SUNXI=y` with console, DMA off, no sunxi earlycon [D] [7] (kernel.config L1803-1806). Compatible `allwinner,sun50i-uart`; `uart0_type = 2` (2-wire), `uart1_type = 4` (4-wire) [D] [1] L2264-2292.
- Console: DT `bootargs` = `earlyprintk=sunxi-uart,0x05000000 loglevel=8 initcall_debug=1 console=ttyS0 init=/init` (u-boot replaces it) [D] [1] L5066. u-boot env: `console=ttyS0,115200`, `loglevel=4`, `earlyprintk=sunxi-uart,0x05000000` [D] [7]. Aliases `serial0..5` map to the six nodes [D] [1] L5029.
- A `serial-getty@ttyS0` is created by systemd from `console=ttyS0` [I, from systemd-getty-generator behaviour] [13].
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
- DT: `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` adds `bias-pull-up` to `uart0_ph_pins`, `uart1_pins` and `uart1_rts_cts_pins` (PR #66) [D] [6] L200-223. Its comment records that bench 6 froze with an RCU stall on CPU 0 when the UART0 RX wire came loose; the IRQ-storm link is not reproduced [V for the stall, I for the cause] [6]. bench7-next confirms "a loose RX froze the device in bench 6" [V] [10].
- Bench evidence for the pull-up: bench 8 U1 PASS (no cable, `tx:525 rx:0`, no fe/brk over 60 s), U2 PASS (RX wire wiggled 60 s, 0 RCU stalls, no freeze) [V] [11]; bench 9 U1 PASS (`tx:1716 rx:44`, unchanged over 69 s) [V] [12]. Bench 9 U2 not run yet [12].
- Command line: default `ro rootwait console=ttyS0,115200 panic=10 quiet` (`image/rootfs/etc/default/u-boot` L11); the debug entry adds `earlycon=uart8250,mmio32,0x05000000 loglevel=8 ignore_loglevel` (`image/rootfs/usr/local/sbin/h700-kernel-fallback` L14) [D].
- On 7.4 the port stats file is `/proc/tty/driver/serial_8250`, not `serial` [V] [11].
- UART1 H5: `h5_btrtl_open()` starts at 115200, even parity, no flow control; after firmware load, rate and flow control come from the chip config [D] [9] L969-1002. Config: `BT_HCIUART_SERDEV`, `_3WIRE`, `_RTL` [D] (`kernel/config/rg34xxsp.config` L55-58). Cold-boot BT failures show UART1 `rx:0` (chip silent) [V] [11][12]; see [rtl8821cs.md](rtl8821cs.md).

## Unknowns
| Unknown | Why it matters | How to settle it |
|---|---|---|
| H616 UART FIFO depth and register details | DMA burst and RX trigger set-up; series 1199446 says 256 bytes | H616 User Manual UART chapter (not fetched: HTTP 521, 2026-12-13; retry, or another mirror); stock BSP `sunxi-uart` source if one is public. Patch series [3] read |
| Debug pad positions and pin order on the SP board | Safe wiring for anyone else | Board photos and teardowns of the RG34XX-SP; Redux `hardware-map.md` (read, silent); RG35XX SP note [14] is another model. If no source has it: needs a device check (only after the source avenues above are reported exhausted) |
| Root cause of the bench 6 RCU stall | Whether the pull-up is a full fix or a mask | 8250 core and `8250_dw.c` RX/break handling with a floating line (read the IRQ path in [5]); upstream reports of DW UART IRQ storms on a floating RX |
| Operating UART1 rate after BT firmware load | Throughput and the H5 link | `btrtl.c` `btrtl_get_uart_settings()` against the `rtl8821cs_config.bin` contents; see [rtl8821cs.md](rtl8821cs.md) |
| Whether UART2-5 pads reach any test point | Spare console options | Board photos; stock DT shows all `disabled` (exhausted) |

## Sources
1. Stock vendor DT, rg34xxsp 202505: https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts
2. H616 User Manual V1.0: https://linux-sunxi.org/images/2/24/H616_User_Manual_V1.0_cleaned.pdf (not reachable 2026-12-13)
3. Patch series 1199446 v6, James Hilliard, 2026-11-02: https://patchwork.kernel.org/series/1199446/
4. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h616.dtsi#L429
5. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/tty/serial/8250/8250_dw.c#L905
6. ReduxOS `kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts` (this repo)
7. https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/env.txt and `kernel.config` in the same folder
8. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts#L21 and `sun50i-h700-anbernic-rg35xx-plus.dts#L41`
9. https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/bluetooth/hci_h5.c#L1001
10. Bench 6: `reduxos-bench/bench6-results.md`, `bench6-uart-wiring.jpg`, `bench7-next.md` L8 (owner's project files)
11. Bench 8: `reduxos-bench/bench8-results.md` rows U1, U2 and L38 (owner's project files)
12. Bench 9: `reduxos-bench/bench9-results.md` row U1 (owner's project files)
13. H700 research: https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md (tables 1-3, 12) and `docs/stock-re-boot-and-userspace.md` (L543, L633, L721)
14. H700 research `docs/research-sync.md` L80 (RG35XX SP UART lead): https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/research-sync.md
15. ROCKNIX `projects/ROCKNIX/devices/H700/options`, commit 19d2594: https://github.com/ROCKNIX/distribution
16. Knulli `board/batocera/allwinner/h700/fsoverlay/etc/init.d/S32bluetooth`, commit ab3a680: https://github.com/knulli-cfw/distribution
17. muOS `device/rg34xx-sp/config/bluetooth/attach`: https://github.com/MustardOS/internal
18. Batocera `board/batocera/allwinner/h700/`, commit d40424c: https://github.com/batocera-linux/batocera.linux
