# RTL8821CS Wi-Fi and Bluetooth: RG34XX-SP hardware reference

> Last checked 2026-12-13. Tags: [D] source, [V] device, [I] inference.

## Summary
- One Realtek RTL8821CS combo chip: Wi-Fi 5 (1T1R) on SDIO (mmc1), Bluetooth 4.2 on UART1 with H5 (3-wire) framing. Both
  halves share one 3.3 V supply (AXP717 CLDO4) and one crystal [D].
- Pins: BT enable PG19, BT device-wake PG17, BT host-wake PG16, Wi-Fi host-wake PG15 (mainline only), Wi-Fi reset PG18
  (mainline only), 32 kHz clock out PG10 [D]. Stock never drives PG18 or PG15 [D].
- Stock releases BT reset only after Wi-Fi is up, then attaches BT from userspace (`rtk_hciattach`). That order works on a
  cold boot [D][V].
- Mainline powers the Wi-Fi MAC on, then off again, at the end of the rtw88 probe, and `hci_uart` starts BT on its own
  schedule. On the owner's unit BT never answers after a cold power-up; a re-bind later always works [D][V].
- ReduxOS today: rtw88 + `hci_uart` modules, a softdep that orders the module loads, and a 15 s re-bind watchdog
  (`reduxos-bt-retry`). The boot-order fix (start BT only after Wi-Fi is up) waits on this page and the BT source study.
- Top unknown: which RTL8821CS module the board uses, and the chip's power-up timing. Realtek's chip datasheet is not public.

## Datasheets and primary sources
- **Chip:** Realtek does not publish the RTL8821CS datasheet. No official copy is linked here.
- **Module (third party, same chip):** LB-Link BL-M8821CS1 module specification V1.0, 2023-03-21
  ([armdesigner copy](https://www.armdesigner.com/download/BL-M8821CS1_User_manual.pdf),
  [elecfans copy](https://file1.elecfans.com/web3/M00/29/B6/wKgZO2idmYKALE6xABBfs0fdxdM851.pdf)). Pin table p3-4, supplies
  p6. It names the chip's control pins (WL_DIS#, BT_DIS#, HOST_WAKE_BT, BT_HOST_WAKE, WL_HOST_WAKE, SUSCLK_IN). Which module
  the RG34XX-SP carries is not known, so treat its pin numbers as an example and its signal names as the chip's.
- **Linux binding:** [`realtek,bluetooth.yaml`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/Documentation/devicetree/bindings/net/bluetooth/realtek,bluetooth.yaml)
  (`enable-gpios`, `device-wake-gpios`, `host-wake-gpios`).
- **Allwinner BSP:** `drivers/misc/sunxi-rf/sunxi-bluetooth.c`, `sunxi-wlan.c` (the 4.9 sun50iw9 rfkill drivers the stock
  kernel is built from) and the Allwinner Tina Bluetooth module porting guide (power shared on combo modules; reset low,
  regulators on, 10 ms, reset high).
- **Realtek userspace:** `rtk_hciattach` (stock `/usr/bin`; source family: radxa/rkwifibt `hciattach.c`).

## Wiring and pins
| Signal (chip) | SoC pin / rail | Stock DT | Mainline / ReduxOS DT | Evidence |
|---|---|---|---|---|
| VDD33 (main 3.3 V) | AXP717 **CLDO4** | `wlan_power = "axp2202-cldo4"`; u-boot `power_sply` `cldo4_vol` | `mmc1` `vmmc-supply = <&reg_cldo4>` | [D] [1][2] |
| VDIO (SDIO + UART I/O) | AXP717 **ALDO4** 1.8 V (also the PG bank supply) | `sdio-used-1v8` on mmc1; ALDO4 always-on | `mmc1` `vqmmc-supply = <&reg_aldo4>` | [D] [1][3]; module allows 1.8 or 3.3 V [4] |
| SDIO CLK/CMD/D0-D3 | PG0-PG5, mmc1 | `sdc1` mux 2, drive 3, pull-up, up to 150 MHz, SDR104 | `mmc1_pins`, `bus-width = <4>`, `non-removable` | [D] [1][3] |
| BT_DIS# (BT enable / reset) | **PG19** | `bt_rst_n` PG19, out, data 0 | `enable-gpios` PG19 active high | [D] [1][2] |
| HOST_WAKE_BT (device wake) | **PG17** | `btlpm` `bt_wake` PG17 | `device-wake-gpios` PG17 | [D] [1][2] |
| BT_HOST_WAKE | **PG16** | `btlpm` `bt_hostwake` PG16, EINT | `host-wake-gpios` PG16 | [D] [1][2] |
| WL_HOST_WAKE | PG15 | none | `interrupts = <6 15 IRQ_TYPE_LEVEL_LOW>` | [D] [2]; SP wiring unverified |
| WL_DIS# (Wi-Fi reset) | PG18 | none (stock `vind` camera node lists PG18 as CCI) | `mmc-pwrseq-simple` `reset-gpios` PG18 active low, 200 ms post-power-on delay | [D] [2][3]; SP wiring unverified |
| SUSCLK_IN (32 kHz LPO) | **PG10** fan-out | `losc_out` (parent `hosc32k`) on both `wlan` and `bt` | `wifi_pwrseq` `CLK_OSC32K_FANOUT`; ReduxOS re-parents it to `PLL_SYSTEM_32K` | [D] [1][5]; see [clock-32k.md](clock-32k.md) |
| UART TX/RX/RTS/CTS | **PG6-PG9**, UART1 | `uart1` mux 2, pull-up | `uart1_pins` + `uart1_rts_cts_pins`, `uart-has-rtscts`; ReduxOS adds `bias-pull-up` | [D] [1][5]; see [uarts.md](uarts.md) |

PG18 and PG15 come from the upstream RG35XX Plus tree, which the RG34XX-SP tree includes. Nothing in the stock firmware
drives them [D] [3].

## How the stock firmware drives it
Stock order, read from the stock DT, the BSP drivers and the stock boot scripts [D] [1][6][7]:
1. Kernel probe: `sunxi-bt` drives PG19 low (BT held in reset) and enables the 32 kHz `losc_out`. `sunxi-wlan` enables
   the clock too and never stops it; its `chip_en` is shared and reference-counted between Wi-Fi and BT.
2. `/etc/rc.local` runs `insmod .../8821cs.ko` (Realtek vendor driver v5.5.1_32758.20190403, BT-coex
   COEX20180712-3232, firmware built in). The vendor driver does **not** run the card-disable sequence at probe; it powers
   the MAC off only at deinit (interface down, IPS, remove) [D] [6][7].
3. `loadapp.sh`, every normal boot: unmask and restart NetworkManager, `rfkill unblock wifi`; then unmask and restart
   bluetooth, `rfkill unblock bluetooth`. The rfkill unblock is what raises PG19 (regulators on, 10 ms, reset high) [D] [6].
4. Later, `dmenu` calls `setBluetooth.sh init`: `rtk_hciattach -n -s 115200 ttyS1 rtk_h5` (115200, even parity, no flow
   control, H5 SYNC), then `hciconfig hci0 up`, `lm master`, `auth` [D] [6].
5. Charger boot (`boot_mode` = 1): `rfkill block` both, mask both services [D] [6].
6. `rtl_btlpm.ko` (Bluetooth sleep driver, `bt_wake`/`bt_hostwake`) is listed in `/etc/modules` [D] [6].

## How other projects handle it
| Project | Kernel | BT start | Fix for the cold-boot race |
|---|---|---|---|
| Stock, Knulli | BSP 4.9 | `rfkill unblock`, then `rtk_hciattach` from an init script | none needed: BT starts after Wi-Fi |
| muOS | BSP 4.9 | `S75bluetooth.sh` with `shared_wifi=1`: loads Wi-Fi and brings `wlan0` up first, then `rtk_hciattach` up to 3 times | Wi-Fi first, then BT, with retry |
| Batocera | mainline | `hci_uart` serdev | kernel patch `0001-h700-random-bt-loading.patch` (commit 4ee7082784): `msleep(500)` at the top of `h5_btrtl_open()` |
| ROCKNIX | mainline, rtw88 built in | `hci_uart` serdev | none for BT; `040-wifi_probe_retry` re-binds Wi-Fi. On the owner's unit, ROCKNIX 20261201 also had no hci0 at boot (0/5) [V] [8] |
| Mainline upstream | `rtw88_8821cs` + `hci_uart` (`realtek,rtl8821cs-bt`) | serdev probe | none |
These rows are from the BT source study (project notes, 2026-12-13) and are refreshed by the BT swarm's findings when
they land [D].

## ReduxOS today
- Kernel config: `RTW88_8821CS=m`, `BT_HCIUART=m` with SERDEV, 3WIRE (H5) and RTL (`kernel/config/rg34xxsp.config`).
- DT: upstream RG35XX Plus nodes (above), plus UART1 pull-ups and the 32 kHz re-parent
  (`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`).
- Patch `kernel/patches/0014`: bench-only module parameters for the `h5_btrtl_open()` reset timing. Defaults are upstream.
- Rootfs: `etc/modprobe.d/reduxos-bt-after-wifi.conf` (`softdep hci_uart pre: rtw88_8821cs`, orders the module probe, not
  Wi-Fi up), `reduxos-rtw88-lps.conf` (`disable_lps_deep=y`), `reduxos-bt-enable-timing.conf` (all commented),
  `usr/local/sbin/reduxos-bt-retry` + its service (re-bind `hci_uart_h5` if no hci0 after 15 s), and
  `usr/lib/systemd/system-sleep/reduxos-rtw88` (unload rtw88 before suspend).

## Mainline sequence vs stock (why the order matters)
At the kernel pin (torvalds/linux 97d73c8):
- rtw88 probe reads the efuse with the MAC powered on, then calls `rtw_chip_efuse_disable()` →
  `rtw_mac_power_off()` before it returns ([main.c#L2003](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/net/wireless/realtek/rtw88/main.c#L2003),
  [#L2070](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/net/wireless/realtek/rtw88/main.c#L2070)) [D].
- The MAC is powered on again only by `rtw_core_start()` when the interface comes up, and powered off by IPS
  (`rtw_enter_ips()` → `rtw_core_stop()`) ([main.c#L1515](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/net/wireless/realtek/rtw88/main.c#L1515),
  [ps.c#L27](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/net/wireless/realtek/rtw88/ps.c#L27)) [D].
- `h5_btrtl_open()` sets 115200 8E1 without flow control, drives enable low 100 ms, high, waits 500 ms, then H5 SYNC starts
  ([hci_h5.c#L989](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/bluetooth/hci_h5.c#L989)) [D].
- So with the softdep alone, BT's first enable edge lands after rtw88 has powered the MAC off and before `wlan0` is up.
  Stock releases BT only after NetworkManager has the interface up [I, from the two sequences above].
- Bench evidence: cold boots 0/5 (bench 8), 0/3 for each timing variant (bench 9); warm reboots 14/14; one re-bind always
  recovers; ttyS1 `rx:0` on every failure [V] [8].

## Unknowns
Per the owner (2026-12-13), no bench work is planned until every source avenue below is exhausted and reported.
| Unknown | Why it matters | Source avenues (status) |
|---|---|---|
| Which RTL8821CS module (vendor, pinout) is fitted | Confirms PG15/PG18 wiring and any module-level reset parts | Public teardown photos and FCC filings for the RG34XX-SP (open); Anbernic RG35XX Plus/H/SP board photos, same family (open); stock DT has no module name (done: none) |
| Chip power-up timing (VDD33 to BT_DIS#, 32 kHz to BT_DIS#, BT ROM start) | The cold-boot failure only happens on the first power-up | Realtek chip datasheet (not public); Realtek vendor BT/Wi-Fi drivers and `rtk_hciattach` (BT thread's swarm, in progress); Allwinner Tina BT porting guide (read: 10 ms after regulators) |
| Is PG18 wired to WL_DIS# | If it also gates the chip, mmc power-off resets BT and stops the clock | Stock DT gives PG18 only to the camera CCI node (done); RG35XX Plus mainline submission thread on lore.kernel.org for where PG18 came from (open); board photos (open) |
| Is PG15 wired to WL_HOST_WAKE | Wi-Fi wake from suspend | Same upstream thread and photos as PG18 (open) |
| Does starting BT after `wlan0` is up fix cold boot | Decides the ReduxOS fix and the upstream patch | Stock and muOS both do it this way (done, [D]); the vendor 8821cs and rtw88 power-off paths compared (done, above); BT thread's swarm (in progress). Needs a device check only after these are reported exhausted |

## Sources
1. Stock vendor DT, firmware rg34xxsp 202505: [`reference/stock-202505/board.dts`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts) (`wlan`, `bt`, `btlpm`, `sdmmc@04021000`, `uart1@0`, `losc_out`, `pmu` regulators).
2. Upstream [`sun50i-h700-anbernic-rg35xx-plus.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts) at the pin.
3. H700 research, stock DT vs mainline: [`ghidra-w3-3-dt-diff.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-3-dt-diff.md) tables 3, 4, 5, 9 and finding 13.
4. LB-Link BL-M8821CS1 module specification V1.0 (links above), pin table and section 3.1.
5. ReduxOS [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts).
6. H700 research, stock userspace decomp: [`stock-re-boot-and-userspace.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/stock-re-boot-and-userspace.md) (`loadapp.sh`, `setBluetooth.sh`, `rc.local`, `/etc/modules`).
7. H700 research, stock modules: [`ghidra-w3-2-stock-modules.md`](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research/blob/main/docs/ghidra-w3-2-stock-modules.md).
8. ReduxOS bench 8 and 8b on the owner's RG34XX_SP V2.0 (2026-12-11): [`status.md`](../status.md). Bench 9 (2026-12-12, timing variants C2b-1, C2b-2, C2: 0/3 each): bench results file in the project's bench notes, not yet in this repo.
