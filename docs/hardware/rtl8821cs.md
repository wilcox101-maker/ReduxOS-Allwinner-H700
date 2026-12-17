# RTL8821CS Wi-Fi and Bluetooth: RG34XX-SP hardware reference

> Last checked 2026-12-13 (round 3: primary sources only). Tags: [D] source, [V] device, [I] inference.

## Summary
- One Realtek RTL8821CS: Wi-Fi 5 1T1R on SDIO (mmc1) and Bluetooth 4.2 on UART1 with H5 framing. Both halves share
  the 3.3 V supply (AXP717 CLDO4), the crystal and the on-chip regulator [D] [1][2][6].
- Pins: BT_DIS# PG19, BT device-wake PG17, BT host-wake PG16, 32 kHz LPO PG10 (stock and mainline agree). PG18 (Wi-Fi
  reset) and PG15 (Wi-Fi wake) exist only in the upstream DT; stock never drives them [D] [1][2].
- Four known problems, each with a source-backed design in [Solutions](#solutions): BT silent after a cold power-up,
  Wi-Fi suspend refused, the h2c flood, and the BT firmware/config files (the files are correct; no change needed).
- New from the raw logs: the cold path is the only path where the chip's 3.3 V rises while BT_DIS# is undriven. On
  resume from s2idle the chip is also power-cycled, but with BT_DIS# held low, and BT comes back [V][D][I].
- Top unknown: whether BT needs BT_DIS# low through the power ramp, or the Wi-Fi side's first power-on, or both.
  Realtek does not publish the BT power-on note that would say. The design covers both.

## Datasheets and primary sources
- **Chip:** RTL8821CS Datasheet Rev 0.2, Realtek, marked confidential, 39 pages; third-party copy at
  [datasheet4u](https://datasheet4u.com/pdf/1546701/RTL8821CS.pdf) [6]. Used: §5.10 Table 10 (p.12), §5.12 Table 12
  (p.13), §7.3 (p.16), §7.4.1 Table 17 (p.17-18), §7.4.7 Table 20 (p.23), §7.4.8 Table 21 (p.24), §7.5 (p.25),
  §7.5.2 Tables 23-24 (p.26-28).
- **SoC:** H616 User Manual V1.0 (Allwinner; [mirror](https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf)),
  §9.6.5.15 PG_CFG2 and §9.6.5.20 PG_PULL1 (p.708-710) [7].
- **PMIC:** AXP717 Datasheet V1.2 (X-Powers) §6.5.4 (p.20-23), REG91 and REG9E (p.60-63) [8].
- **Stock firmware:** vendor DT [1]. BSP `sunxi-rf` drivers and the vendor Wi-Fi driver of the same version string as
  stock (`v5.5.1_32758.20190403_COEX20180712-3232`), both read from the orangepi-xunlong 4.9 sun50iw9 tree [9][10].
- **Mainline at the pin** (torvalds/linux 97d73c8): `hci_h5.c`, `btrtl.c`, `hci_serdev.c`, `hci_ldisc.c`, rtw88
  `main.c`/`sdio.c`/`ps.c`/`fw.c`/`coex.c`/`rtw8821c.c`/`pci.c`, mmc `core.c`/`sdio.c`/`sdio_io.c`/`host.c`/
  `pwrseq_simple.c`, `sunxi-mmc.c` [3]. TF-A v2.14.0 `sunxi_native_pm.c` [11].
- **Realtek userspace:** radxa/rkwifibt `rtk_hciattach` (`hciattach.c`, `hciattach_rtk.c`) [12]. Realtek halmac 8821c
  register and bit headers (brektrou/rtl8821CU) [13]: field names only, no reset values or behaviour.
- **Firmware:** linux-firmware (GitLab) WHENCE and history [14]; Ubuntu noble-updates
  `linux-firmware-realtek 20240318.git3b128b60-0ubuntu3.1` (ports.ubuntu.com) [15].
- **Raw device logs** [V]: bench 8/9 bootrows, SSH and UART logs, `bench9-C2-cold2-diag`, `rocknix-bench8b-bt` [5].

## Wiring and pins
| Signal (chip, datasheet name) | SoC pin / rail | Stock DT [1] | Mainline / ReduxOS DT [2][4] | Evidence |
|---|---|---|---|---|
| 3.3 V main (VD33 pins) | AXP717 **CLDO4** | `wlan_power = "axp2202-cldo4"` (L4344); `cldo4_vol` in `power_sply` (L4412) | `mmc1` `vmmc-supply = <&reg_cldo4>`, not always-on | [D] |
| VIO_HOST (SDIO and UART I/O level, §7.5.1) | AXP717 **ALDO4** 1.8 V | `sdio-used-1v8` (L3392) | `vqmmc-supply = <&reg_aldo4>`; also `vcc-pg-supply` | [D]; board net not seen |
| SDIO CLK/CMD/D0-D3 | PG0-PG5, mmc1 | `sdmmc@04021000`: `keep-power-in-suspend`, `cap-sdio-irq` (L3380, L3393) | `mmc1`, `non-removable`, no `keep-power-in-suspend` | [D] |
| BT_DIS# (GPIO11; BT and its UART off when low, §5.10) | **PG19** | `bt_rst_n` PG19 output, data 0 (L4357) | `enable-gpios` PG19 active high | [D] |
| Device wake | **PG17** | `btlpm` `bt_wake` (L4365) | `device-wake-gpios` PG17 | [D] |
| Host wake | **PG16** | `btlpm` `bt_hostwake`, EINT (L4366) | `host-wake-gpios` PG16 | [D] |
| SD_RESET (GPIO9, Wi-Fi only, §5.10) | PG18 | none | `mmc-pwrseq-simple` `reset-gpios` PG18, 200 ms post-power-on delay | [D]; wiring unverified |
| Wi-Fi host wake | PG15 | none | `interrupts = <6 15 IRQ_TYPE_LEVEL_LOW>` | [D]; wiring unverified |
| SUS_CLK (32 kHz) | PG10 fan-out | `clk_losc` PG10 mux 3, pull-up (L1168-1175) | `wifi_pwrseq` `CLK_OSC32K_FANOUT` | [D]; rate [V] 32000 Hz at bench 8 [5]; see [clock-32k.md](clock-32k.md) |
| UART TX/RX/RTS/CTS | PG6-PG9, UART1 | `uart1` mux 2, pull-up | `uart-has-rtscts`; ReduxOS adds `bias-pull-up` | [D]; see [uarts.md](uarts.md) |

At SoC reset PG16-PG19 are "IO Disable" with no pull (H616 §9.6.5.15, default 0x7; §9.6.5.20, default 0) [D] [7]. So
BT_DIS# is undriven until the first driver claims PG19. The datasheet also has CHIP_EN (ball H9, "external pull high is
required" when unused); no source shows how this board ties it [D] [6].

## What the chip needs (datasheet Rev 0.2)
- Rails: 3.3 V and 1.8 V ramp 0.1-2.5 ms (Table 17). Off at least 10 ms before a new power-on (Table 21) [D].
- BT_DIS#: low at least 100 ms (TOFF_BT), high at least 100 ms (TON_BT) (Table 20). Low disables BT and its UART [D].
- UART power-on (§7.5.2, Tables 23-24): Realtek recommends a 3.3 V **pre-charge**: power on (any ramp), off for Toff
  250-1000 ms (typ 500), then the formal power-up (ramp 0.1-2.5 ms). Its stated reason: it eliminates detection issues
  "when power ramp up duration is too long, or when a system warm reboot fails". Then TPOR 2-8 ms and Tnon_rdy
  1-10 ms; the BT firmware "initializes all circuits, included the UART"; with flow control the host can watch RTS [D].
- UART default 115.2 kbaud (§7.5) [D]. No register map, and no statement on BT depending on the Wi-Fi side [D].

## How the stock firmware drives it
Primary sources only; stock boot scripts are not on disk, so their order is a lead, not a fact.
- **DT** [1]: PG19 output low; the `wlan` node has empty `chip_en`/`power_en`, so CLDO4 is the only chip power control;
  mmc1 keeps the card powered in suspend (`keep-power-in-suspend`) [D].
- **BSP `sunxi-bluetooth.c`** [9]: probe drives PG19 low (L204-211) and registers rfkill blocked (L245-253). Unblock:
  enable `bt_power` if named (stock: empty), wait 10 ms, PG19 high (L43-123) [D].
- **BSP `sunxi-wlan.c`** [9]: `chip_en` and `power_en` are reference-counted, "only wifi and bt both close, chip_en goes
  down" (L28-64); unused on this board [D].
- **Vendor 8821cs driver** [10]: module init enables CLDO4 through `sunxi_wlan_set_power(1)`, waits 100 ms, rescans
  mmc1 (`platform_ARM_SUNxI_sdio.c` L48-62). Probe powers the MAC on to read efuse and off again for SDIO
  (`hal_intf.c` L59-68), the same as rtw88 [D].
- Lead, unverified (project decomp note only): rc.local loads the module; `loadapp.sh` starts Wi-Fi, then unblocks BT;
  the menu later runs `rtk_hciattach` with H5 at 115200.

## How other projects handle it
| Project | What it does | Status |
|---|---|---|
| Mainline, RG35XX Plus DT | CLDO4 as mmc1 vmmc (cycled by mmc), pwrseq PG18, `realtek,rtl8821cs-bt` | [D] [2] |
| Mainline, Anbernic RGxx3 (same chip, same drivers) | `vcc_wifi` `regulator-always-on` + `regulator-boot-on`; SDIO `keep-power-in-suspend`, `cap-sdio-irq` (`rk3566-anbernic-rgxx3.dtsi` L186-197, L622-637) | [D] [3] |
| Batocera | `msleep(500)` at the top of `h5_btrtl_open()` (`0001-h700-random-bt-loading.patch`, master, read 2026-12-13) | [D] [16] |
| ROCKNIX 20261201 | no hci0 at boot 0/5 (warm and cold); suspend/resume brought it back 2/2 | [V] [5]; source not read (GitHub refused) |
| muOS, Knulli | Wi-Fi first, then `rtk_hciattach` | unverified (project note only) |

## ReduxOS today
- Config: `RTW88_8821CS=m`, `BT_HCIUART=m` (serdev, H5, RTL), `FW_LOADER_COMPRESS_ZSTD=y` (`kernel/config/rg34xxsp.config`).
- DT: upstream RG35XX Plus nodes, UART1 pull-ups, 32 kHz re-parent
  ([`sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts)).
- Rootfs: softdep `hci_uart pre: rtw88_8821cs`, commented timing options (patch 0014),
  `reduxos-bt-retry` (re-bind after 15 s), sleep hook that unloads rtw88 before suspend; firmware from
  `linux-firmware-realtek` (`image/packages.txt`).

## Device facts from the raw logs [V]
- Cold (poweroff, then key): no hci0 at 45 s, UART1 `rx:0`, 0/3 with softdep (B1) and 0/3 without (B2); warm 7/7 in
  both. So the softdep is not the variable (bench8-bootrows) [5].
- Pulse variants in one open (2 pulses; 500 ms low) at 4.5-4.7 s: 0/3 each (bench9-bootrows) [5].
- A re-bind (new pulse, new UART open) at 64 s and at 300 s gives hci0 at once (C2 cold2 diag; bench 8 C1) [5].
- On failed cold boots the host reads CTS asserted (`RTS|CTS|DTR`) with a pull-up on PG9, so the chip drives its RTS
  low [V][I from 16550 MSR semantics].
- Resume (A7, s2idle 121 s, sleep hook unloaded rtw88): hci0 present afterwards [V] [5]. From source: with no driver
  bound, `mmc_sdio_suspend()` calls `mmc_power_off()` (`sdio.c` L1059-1060), which drops CLDO4 (its only consumer)
  and asserts PG18; `h5_btrtl_suspend()` drives PG19 low (`hci_h5.c` L1040-1048); resume re-powers mmc1 and
  re-probes BT (L1071-1083) before the hook reloads rtw88 [D][I]. So BT started soon after a real power cycle, with
  BT_DIS# held low through the ramp and Wi-Fi not yet up.
- wlan0 associates about 4 s after H5 starts on a cold boot (14:13:06 vs 14:13:10, bench8 SSH log) [5].
- Suspend without the hook: `pm_generic_suspend returns -22` from rtw88 (bench8 SSH log L1285) [5].
- h2c flood: 7,948 "failed to send h2c" and 1,563 "failed to leave lps" in 66 min (bench 6); with `disable_lps_deep=Y`,
  0 in 30 min with Wi-Fi up, then a keyboard (bench 8 W1); idle current 432 vs 431 mA (W2) [5].

## Solutions
Designs only, our own mainline implementation. Nothing here is changed yet.

### S1. Bluetooth after a cold power-up
| Step | What ReduxOS does to the hardware | Primary source |
|---|---|---|
| 1 | Earliest boot stage (U-Boot SPL, our board code): PG19 output HIGH and PG17 low, so BT_DIS# is defined before any chip power ramp. NOT low: bench 10 [V] (same image, same 2 s U-Boot pause) PG19 low into Linux → first rtw88 firmware download fails (SDIO -110); released → pass; high → pass with IPv4. Bench 9 left it undriven and Wi-Fi worked | H616 §9.6.5.15/20 (undriven at reset); datasheet §5.10; bench 10 G-pg19-*.txt |
| 2 | Same stage, ALDO4 (1.8 V I/O) on, then CLDO4 off (AXP717 REG91 bit 3 = 0) for 500 ms and left off, REG9E = 0x1C (3.3 V) preset; Linux powers it in step 3. The ramp then happens with BT_DIS# low and under mmc-pwrseq, even if the PMIC e-fuse raised CLDO4 at power-on | Datasheet §7.5.2 Tables 23-24, Table 21; AXP717 REG91/REG9E (0.5 V + 0.1 V steps) |
| 3 | Kernel DT: CLDO4 stays mmc1's `vmmc-supply`, NOT always-on: SPL leaves it off and mmc-pwrseq powers it in order (reset held, 32 kHz on, 3.3 V on, 200 ms, release). Bench 10 [V]: always-on CLDO4 made the first rtw88 probe fail 3/3 boots (SDIO -110); a later slot restart worked with PG19 high, released or held low. PG19 stays low until hci_h5 claims it (`GPIOD_OUT_LOW`, `hci_h5.c` L893) | Stock `wlan_power = "axp2202-cldo4"` (supplies table); `pwrseq_simple.c`; RG353V lkml 2023-09-25 (always-on vcc_wifi, same log) |
| 4 | First BT release only after the Wi-Fi function finished its first `rtw_power_on()` (wlan0 up once, even if the user keeps Wi-Fi off: up, then down) | `main.c` L1374-1442: crystal cap from efuse (`rtw8821c.c` L188-190) and coex power-on, antenna path to BT (`coex.c` L2763-2787) happen only there |
| 5 | Enable: PG19 low 100 ms, high, 500 ms, UART 115200 8E1 without flow control, then H5 SYNC (mainline values) | Datasheet Table 20, §7.5; `hci_h5.c` L989-1021 |
| 6 | No retry, re-pulse or watchdog. The owner rejected those as a fix (2026-12-13). If SYNC gets no answer, log it as a defect and find the missing start condition. For reference only: mainline H5 resends SYNC every 100 ms (L35, L150-170), and Realtek `hciattach_rtk.c` resends it every 500 ms, 10 tries | Owner decision; `hci_h5.c`; [V] re-bind recovers |

- Upstream form for steps 3-6: a power-sequencing provider for the combo chip (mainline `drivers/power/sequencing`, the
  model `pwrseq-qcom-wcn` uses for shared Wi-Fi/BT power) that owns CLDO4, PG18 and PG19. Userspace form for step 4: start `hci_uart` from a unit that waits for wlan0 IFF_UP.
- Verified when: every power-up type (poweroff + key, reboot, s2idle resume) logs `hci0: RTL: fw version 0x75b8f098`
  with no recovery pulse; the journal shows wlan0 up before the Realtek enable. Then `reduxos-bt-retry`, patch 0014
  and the softdep can go.
- What the sources cannot decide: whether steps 1-2 alone are enough (the resume evidence points that way) or step 4
  is also needed (it fits the 15 s re-bind). That needs Realtek's BT power-on note or register map, which is not public.

### S2. Wi-Fi suspend
- Cause [D]: `rtw_sdio_suspend()` asks for `MMC_PM_KEEP_POWER` (`sdio.c` L1495-1507); `sdio_set_host_pm_flags()`
  returns -EINVAL when the host's `pm_caps` lack it (`sdio_io.c` L720-735); `pm_caps` gets it only from the DT property
  `keep-power-in-suspend` (`host.c` L374-375); the ReduxOS mmc1 node has none.
- Design: add `keep-power-in-suspend;` to `&mmc1`, as the stock DT (L3380) and upstream RGxx3 do. `sunxi-mmc` already
  sets `MMC_CAP_SDIO_IRQ` (L1432-1433). Then `mmc_sdio_suspend()` keeps CLDO4, PG18 and the clock (L1059-1064) and
  resume skips re-enumeration (L1083). No `wakeup-source`: PG15 wiring is unverified and WoWLAN is not used.
- Why it is safe here: TF-A has no `SYSTEM_SUSPEND` hook (`sunxi_native_pm.c` L68-75), so suspend is s2idle and the
  AXP717 rails stay on [D]; the bench log shows `suspend entry (s2idle)` [V]. Without WoWLAN, mac80211 stops the
  device (`net/mac80211/pm.c` L82-117, L176), so rtw88 powers the MAC off and on around sleep [D]. BT keeps its own path: PG19 low at suspend, re-probe at
  resume (`hci_h5.c` L1040-1090).
- Verified when: `systemctl suspend` with rtw88 loaded gives no -22, no new "SDIO card" line on resume, wlan0
  reassociates, hci0 returns. Then the rtw88 sleep hook can go.

### S3. h2c flood with Bluetooth connected
Root cause (source-proven path; hardware confirmation is bench 10 row X1):
- [D] 8821C deep LPS is the 32 kHz low-clock mode (`rtw8821c.c` L2009); firmware 24.11.0 has LCLK and LPS_C2H, no
  TX_WAKE. Every mac80211 callback calls `rtw_leave_lps_deep()` before touching the chip (`mac80211.c` L84, L185,
  L240, ...), and Realtek's own commit c2c0de23f91b ("wifi: rtw88: coex: Prevent doing I/O during Wi-Fi power
  saving") states the rule: leave power save first.
- [D] Four paths break it: the C2H handler runs coex for BT_INFO/HID_INFO/WLAN_INFO (`fw.c` L310-327), the coex
  delayed works (`coex.c` L3468-3540), the watchdog's busy-traffic coex notify before `rtw_leave_lps()` (`main.c`
  L249 vs L275), and the forced-LPS-off TDMA H2C before `rtw_leave_lps()` (`coex.c` L1151-1156).
- [D] An H2C waits 3 ms for its mailbox, then logs "failed to send h2c" and does not move to another box (`fw.c`
  L486-499); the vendor driver waits about 100 ms and wakes the chip out of 32K before any command (vendor
  `hal_halmac.c`, `rtw_cmd.c` CMD_ALIVE) and skips coex while in 32K LPS (`halbtc8821c1ant.c`).
- [I] A BT connect sends a burst of BT-info C2Hs; coex then writes mailboxes while the chip is on the 32K clock, a
  box is left unconsumed, and every later H2C fails. The raw bench 6 bursts match one watchdog round with a HID link:
  SET_PWR_MODE fails, 100 ms leave-check gap, then the coex H2Cs (bench6 serial log L229-306). It fits all four
  observations: starts at BT connect, none if BT connected before rtw88 loaded, none with `disable_lps_deep=y`,
  paused while a game kept Wi-Fi out of LPS.
- Fix: kernel patch 0018 leaves deep PS on those four paths and refuses deep PS while an H2C box is still busy
  (REG_HMETFR). `disable_lps_deep=y` is removed. Other projects only mask it: Batocera and Knulli set
  `disable_lps_deep=y` for every board, ROCKNIX for RK3566; upstream adds per-laptop quirks (ab468ac0156f, Dell,
  the same flood).
- Co-factor to rule out (bench 10 X0): bench 6 ran SUS_CLK at 32000 Hz (now 32768, #72) and PG10 has no pull-up
  (see [clock-32k.md](clock-32k.md)). Neither driver selects the external 32K (0x08 bit 8, 0x40 bit 18 unused).

### S5. Wi-Fi drops while Bluetooth pages an absent device
- [D] iwd's "reason 4, from_ap false" is mac80211's own beacon-loss disconnect: missed beacons, then two
  unacknowledged nullfunc probes (`net/mac80211/mlme.c`).
- [D] `rtw_coex_run_coex()` picks the native-LPS policy (shared antenna: table 28, TDMA off) before it looks at BT
  inquiry/page (`coex.c` L2619 vs L2639); the vendor 8821C 1-ant code has the same order but adds `!acl_busy`.
- [I] While Wi-Fi idles in LPS, a page train (about 5 s every 7 s) on the shared antenna gets no Wi-Fi TDMA slots,
  so beacons and probe ACKs are lost. Unproven: the antenna mode (`coex_info` "Mech/ RFE") and who issued the 7 s
  connects (not BlueZ's default 30 s input reconnect, `profiles/input/device.c`). Bench 10 Y1/Y2 decide; no driver
  change until then.

### S6. First host-initiated HID connect fails
- [D] The error is 110 (`control_connect_cb`, Connection timed out), not 112 (page timeout = HCI 0x04). 110 comes from
  HCI 0x08/0x10 or the kernel's 20 s Connection Complete wait (`net/bluetooth/lib.c`, `hci_sync.c`).
- [I] A link-level timeout during coex-limited link setup; not a BlueZ bug. Bench 10 Z1/Z2 (btmon, with and without
  Wi-Fi) decide.

### S4. Bluetooth firmware and config files
- `btrtl.c` L200-207: lmp_subver 0x8821, hci_rev 0xc, UART loads `rtl_bt/rtl8821cs_fw.bin` and the mandatory
  `rtl_bt/rtl8821cs_config.bin` [D].
- Upstream: Realtek's own commit 3653d692 (2023-02-27) added both files, fw version 0x75b8_f098. Commit 5a017996
  (2024-08-22, "de-dupe identical config.bin files") turned the config into a link to `rtl8761b_config.bin`; the
  original bytes and `rtl8761b_config.bin` have the same SHA-256 (6ddeb15f...) [D] [14].
- Noble: `linux-firmware-realtek` 0ubuntu3.1 ships `rtl8821cs_config.bin.zst -> rtl8761b_config.bin.zst`; the
  decompressed bytes match upstream, and `rtl8821cs_fw.bin` (56,648 bytes) carries version 0x75b8f098 [D] [15].
- Decoded (25 bytes): magic 0x8723ab55, one entry at offset 0x000c: baud word 0x04928002 = 1,500,000 baud
  (`btrtl.c` L1418-1420), byte 12 = 0x5f, bit 2 set, so hardware flow control on (L1484-1485) [D].
- Device: `cfg_sz 25`, fw 0x75b8f098 on every good bring-up [V] [5]. Solution: none needed. The config only applies
  after H5 SYNC succeeds, so it cannot cause S1.

### S5. Start-up race in the serdev UART layer (kernel patch 0020)
- Fault (desk only, found on the virtual RG34XX-SP, `emulator/`): `hci_serdev.c` `hci_uart_register_device_priv()`
  sets `HCI_UART_PROTO_READY` right after `p->open()`, then allocates the HCI device and runs
  `INIT_WORK(&hu->write_work)`. `h5_open()` arms its timer one jiffy ahead (`hci_h5.c` L247-251), and the timer ends in
  `hci_uart_tx_wakeup()`, which queues `write_work` once the flag is set. If it fires first: `WARNING:
  kernel/workqueue.c:2516 at __queue_work`, the link never syncs, no hci0 in that boot. 2 of about 8 model boots.
- Other projects: `hci_ldisc.c` `hci_uart_tty_open()` initialises both work items before any protocol is opened; no
  upstream patch for the serdev order was found (searched 2026-12-17; the 2020 `hci_serdev` fixes and the 2026
  `hci_uart` UAF series change other paths). Batocera's `msleep(500)` in `h5_btrtl_open()` (table above) widens the
  gap the timer has to win, so it may hide this race; that is a reading, not tested.
- Fix: patch 0020 sets the flag only after `hu->hdev` and both work items exist. A timer that fires earlier finds the
  flag clear; its SYNC goes out with the next one 100 ms later. Model evidence: with a test-only `mdelay(20)` in the
  window, the unpatched module warned and had no hci0 3/3, the patched one had no warning and hci0 3/3; the patch
  without the delay 4/4 clean. Not yet seen or checked on the device; it can only show as a rare boot with no hci0.

## Assumptions removed
- "The vendor driver never powers the MAC off at probe": false, it does for SDIO (`hal_intf.c` L59-68).
- "Stock order: rc.local, NetworkManager, rfkill unblock, rtk_hciattach -n -s 115200": no stock script on disk;
  now unverified (project decomp note only).
- "Warm boots fail 2/5 when rtw88 probes during the BT start" (swarm note): the raw B2 rows show warm 7/7 without the
  softdep. Removed.
- "Stock cycles CLDO4 at late init" and the stock `power_sply` encoding: not shown by any primary source. Removed.
- muOS and Knulli rows: unverified (project note only). PG18 = SD_RESET and PG15 = Wi-Fi wake: upstream DT only.
- "Cold boot gives the chip one ramp and nothing else differs": the resume path is also a power cycle and works.

## Unknowns
| Unknown | Why it matters | Source avenues |
|---|---|---|
| Which BT precondition is real: BT_DIS# low during the ramp, or Wi-Fi first power-on | Decides whether S1 step 4 is needed | Exhausted: datasheet Rev 0.2, halmac 8821c headers, vendor 5.5.1 driver, rtw88, Realtek hciattach. Realtek's BT power-on note is not public. Needs a device check (only after the source avenues above are reported exhausted) |
| What stalls each H5 startup command ~400 ms (the `Out-of-order packet` lines) | The 5 lines per boot are chip resends of events the host already took (seq `n != n+1`, printed after a good header checksum, hci_h5.c L480-494), all at 115200 before the speed switch, none in the 147 firmware chunks; each costs ~400 ms (raw bench 1 log; a mainline RTL8822CS reference shows ~30 ms) | Two source-backed candidates: (A) host UART path, 8250_dw without FIFO/AFE knowledge (fixed by patches 0015-0017, [uarts.md](uarts.md) U5); (B) mainline clears its TX `H5_CRC` flag in `h5_reset_rx()` after every received packet (L581) while Realtek's own host keeps the negotiated CRC (hciattach_rtk.c L463, L749). Exhausted at source; one trace boot decides (project file reduxos-fixes/bt-h5-out-of-order.md) |
| Whether the AXP717 e-fuse turns CLDO4 on at power-on | Sets whether the first ramp is before any software | See [axp717-pmic.md](axp717-pmic.md): stock boot0 decode left |
| How the board ties CHIP_EN, PG18, PG15 and BT_DIS# (pulls, module) | Pad defaults at power-up | Open: board photos, FCC filings; halmac has `BIT_BT_PDN_PULL_EN` (0x68 bit 15) with no default |
| Whether patch 0018 alone ends the flood at 32768 Hz | S3 fix | Sources read (rtw88, vendor 5.5.1 btcoex, Realtek commits, distros); bench 10 X0/X1 |
| Antenna mode and page-time starvation; who sends the 7 s connects | S5 | Sources read; bench 10 Y1/Y2 (coex_info, btmon) |
| HCI status of the failed first connect | S6 | Bench 10 Z1/Z2 (btmon) |

## Sources
1. Stock DT, rg34xxsp 202505: [`reference/stock-202505/board.dts`](https://github.com/wilcox101-maker/Anbernic_RG34XXSP_Redux/blob/main/reference/stock-202505/board.dts) (L1168-1175, L3368-3397, L4338-4369, L4412).
2. [`sun50i-h700-anbernic-rg35xx-plus.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-plus.dts) and [`-rg35xx-2024.dts`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts).
3. Linux at 97d73c8: [`drivers/bluetooth/`](https://github.com/torvalds/linux/tree/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/bluetooth), [`drivers/net/wireless/realtek/rtw88/`](https://github.com/torvalds/linux/tree/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/net/wireless/realtek/rtw88), [`drivers/mmc/`](https://github.com/torvalds/linux/tree/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/mmc), [`drivers/power/sequencing/`](https://github.com/torvalds/linux/tree/97d73c8251226cf27cc6656b4c542869bb8c69fa/drivers/power/sequencing), [`rk3566-anbernic-rgxx3.dtsi`](https://github.com/torvalds/linux/blob/97d73c8251226cf27cc6656b4c542869bb8c69fa/arch/arm64/boot/dts/rockchip/rk3566-anbernic-rgxx3.dtsi).
4. ReduxOS [`kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts`](../../kernel/dts/sun50i-h700-anbernic-rg34xx-sp-redux.dts), `kernel/config/rg34xxsp.config`, `image/rootfs/`.
5. Raw bench logs on the owner's RG34XX_SP: `bench8-bootrows.log`, `reduxos-bench8-ssh.log`, `bench9-bootrows.log`, `bench9-C2-cold2-diag.txt`, `rocknix-bench8b-bt.txt`, `bench8-C0-cold.txt` (project bench uploads); bench 6/8 result tables for the h2c counts. See also [`status.md`](../status.md).
6. RTL8821CS Datasheet Rev 0.2, Realtek ([datasheet4u copy](https://datasheet4u.com/pdf/1546701/RTL8821CS.pdf)).
7. H616 User Manual V1.0 ([mirror](https://www.scs.stanford.edu/~zyedidia/docs/allwinner/h616.pdf)).
8. AXP717 Datasheet V1.2 ([whycan copy](https://server7.whycan.com/files/members/3946/AXP717_Datasheet_V1.2_en.pdf)).
9. Allwinner BSP [`drivers/misc/sunxi-rf/`](https://github.com/orangepi-xunlong/linux-orangepi/tree/orange-pi-4.9-sun50iw9/drivers/misc/sunxi-rf) (`sunxi-bluetooth.c`, `sunxi-wlan.c`).
10. Realtek vendor driver in the same tree: [`drivers/net/wireless/rtl8821cs/`](https://github.com/orangepi-xunlong/linux-orangepi/tree/orange-pi-4.9-sun50iw9/drivers/net/wireless/rtl8821cs) (`platform/platform_ARM_SUNxI_sdio.c`, `hal/hal_intf.c`, `include/rtw_version.h`).
11. TF-A v2.14.0 [`plat/allwinner/common/sunxi_native_pm.c`](https://github.com/ARM-software/arm-trusted-firmware/blob/v2.14.0/plat/allwinner/common/sunxi_native_pm.c).
12. [radxa/rkwifibt `realtek/rtk_hciattach/`](https://github.com/radxa/rkwifibt/tree/master/realtek/rtk_hciattach).
13. [brektrou/rtl8821CU `hal/halmac/`](https://github.com/brektrou/rtl8821CU/tree/master/hal/halmac) (`halmac_reg_8821c.h`, `halmac_bit_8821c.h`).
14. [linux-firmware WHENCE](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/main/WHENCE), commits [3653d692](https://gitlab.com/kernel-firmware/linux-firmware/-/commit/3653d692bd0da291af02e9e4a613049315e241b9) and [5a017996](https://gitlab.com/kernel-firmware/linux-firmware/-/commit/5a017996c6de64ebd7f7c60e1233a45ba04086ca).
15. Ubuntu [`linux-firmware-realtek_20240318.git3b128b60-0ubuntu3.1_all.deb`](http://ports.ubuntu.com/ubuntu-ports/pool/main/l/linux-firmware-realtek/).
16. Batocera [`0001-h700-random-bt-loading.patch`](https://github.com/batocera-linux/batocera.linux/blob/master/board/batocera/allwinner/h700/patches/linux/0001-h700-random-bt-loading.patch).
