# System sleep: s2idle and deep sleep

How the RG34XX-SP sleeps under ReduxOS, what deep sleep adds, and the bench rows that must pass before deep sleep
becomes the default. Tags as in [README.md](README.md): **[D]** source or datasheet (desk only), **[V]** checked on the
owner's device, **[I]** inference.

## Facts
- Until now ReduxOS could only sleep in s2idle: mainline TF-A's H616 port has no PSCI `SYSTEM_SUSPEND`, so the kernel
  offers no `deep` in `/sys/power/mem_sleep` [D] [1]. The bench log shows `PM: suspend entry (s2idle)` [V] [6].
- In s2idle the CPUs idle in WFI with DRAM, the PLLs and every AXP717 rail running [D].
- Stock firmware sleeps with the BSP's "universal standby": CPU, APB1 and APB2 on the 32 kHz clock, PLL_CPUX off,
  PLL_PERI0 and the 24 MHz oscillator on, DRAM in self-refresh, wake from any enabled interrupt [D] [2].
- Stock switches the LCD pads to `lcd0_suspend` (PD0-PD27, mux 7, no pull) when the panel goes down [D] [3] L1944-1952,
  L3467.

## What this change carries (desk only)
| Piece | What it does | From |
|---|---|---|
| TF-A patch 0001 (`uboot/tfa-patches/`) | PSCI `SYSTEM_SUSPEND` for `sun50i_h616`: copies a stub to SRAM A1, which runs with the MMU off | Kailash R S, BSD-3-Clause [4] |
| TF-A patch 0002 | Moves the hook to TF-A v2.14's `pwr_domain_pwr_down()` (v2.14 removed `pwr_domain_pwr_down_wfi`) | ReduxOS, TF-A porting guide [1] |
| Suspend stub (fetched at `712653d`, built twice) | DRAM self-refresh, the stock clock gating above, WFI, DRAM re-init without touching contents. One BL31 holds an LPDDR4 and an LPDDR3 stub and picks by DRAM type | kailashrs / MagnominusGit, GPL-2.0-or-later [5] |
| Kernel `patches-display/0003` | DE, mixer, TCON and tcon-top clocks off across sleep | ROCKNIX 0161 [4] |
| Kernel `patches-display/0004` + display dtsi | LCD pads to mux 7 while the panel is off, as stock | ROCKNIX 0162 [4], stock [3] |
| `reduxos-settings` `system.suspendmode=deep` | Writes `deep` to `/sys/power/mem_sleep` when the kernel offers it | ROCKNIX `030-suspend_mode` (default `mem`) [4] |

Codec clocks across sleep are kernel patch 0019 (ROCKNIX 0163, suspend half). Not here: any rail switching. The stub leaves the AXP717
alone, so every rail stays up in deep sleep too [D] [5] `src/clock.c`; `&mmc1 keep-power-in-suspend` still holds.

**Default stays s2idle.** Once TF-A offers `SYSTEM_SUSPEND`, the kernel picks `deep` by itself
(`kernel/power/suspend.c` L236-237) unless `mem_sleep_default=` says otherwise (`kernel-parameters.txt`) [D]. The boot
line carries `mem_sleep_default=s2idle` (`image/rootfs/etc/default/u-boot`), so a firmware update alone changes
nothing; `system.suspendmode=deep` switches to deep after boot. ROCKNIX's own figures: s2idle about 3.5 %/h, deep sleep
about 3 %/h, dozens of cycles on RG35XX-H and RG34XX with LPDDR4; the LPDDR3 stub has not run on hardware [D] [4].

## Bench rows (deep sleep)
Source basis for every row: the stub's status/wake reporting ([5] `src/main.c`, `STUB_RTC_WAKE_REG`), TF-A patch 0001's
status codes, and ROCKNIX's test method in [4]. UART0 open for every row (the stub has a debug-UART flag).

| Row | Step | Pass |
|---|---|---|
| D0 | Panel up at boot, before any sleep row: cold boot, warm reboot, and blank/unblank (`echo 4 > /sys/class/graphics/fb0/blank`, then `0`). This change rewrites the H616 port D pinctrl and panel-mipi prepare/unprepare, which run on every boot | Image on every boot and after unblank; `cat /sys/kernel/debug/pinctrl/*/pinmux-pins` shows PD0-PD27 as lcd0 while the panel is on |
| D1 | `cat /sys/power/mem_sleep` after boot | `[s2idle] deep`; boot log has `PSCI: System suspend available` from BL31 |
| D2 | `reduxos-settings set system.suspendmode deep`, `rtcwake -m mem -s 30` | Resumes by itself; `dmesg` shows `suspend entry (deep)`; Wi-Fi reassociates; audio plays; panel image intact |
| D3 | Same, wake by power key, then by opening the lid | Each wakes; no second suspend from the key (kernel patch 0008) |
| D4 | 20 cycles of D2 | No hang, no DRAM corruption (a running `memtester 64M` survives) |
| D5 | 1 h sleep each in s2idle and deep, battery % before and after | Deep drains less; record both (compare ROCKNIX 3.5 vs 3 %/h) |
| D6 | During deep sleep, the clock registers ROCKNIX measured (DE_CLK, TCON_LCD0_CLK, PD_CFG0-3) via `devmem` right after resume | Logged values; ROCKNIX's figures in the kernel patch messages |

D0 must pass before this change is merged (release captain, 2026-12-14). Only after D1-D5 pass does the default move to deep (owner's yes).

## Sources
1. TF-A v2.14.0 `plat/allwinner/common/sunxi_native_pm.c` (no `.system_suspend`), `docs/porting-guide.rst`
   `pwr_domain_pwr_down()`; Linux 97d73c8 `kernel/power/suspend.c`.
2. Stub README and `src/clock.c` header, which follow the BSP standby code.
3. Stock vendor DT 202505 (`Anbernic_RG34XXSP_Redux` `reference/stock-202505/board.dts`).
4. ROCKNIX [`fca6ac51`](https://github.com/ROCKNIX/distribution/commit/fca6ac51401f38fda29651ee00ac01523736b587)
   "H700: firmware deep sleep": `packages/tools/atf/patches/H700/001-...`, `devices/H700/packages/h700-suspend-stub/`,
   `devices/H700/patches/linux/0161-0163`, `packages/hardware/quirks/platforms/H700/030-suspend_mode`.
5. [MagnominusGit/h700-suspend-stub](https://github.com/MagnominusGit/h700-suspend-stub) `712653d11230`.
6. Bench 8 UART log (`docs/hardware/input.md` source 11).
