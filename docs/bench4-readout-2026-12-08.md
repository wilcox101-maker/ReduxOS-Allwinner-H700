# Bench 4 read-out (2026-12-08): first ReduxOS-built card, bench build

> Codes and tags on this page are explained in the [glossary](glossary.md).

Card: device-image run **48106608835** (branch `claude/project-thread-uyfzqk`, PR #49), `reduxos-rg34xxsp-noble-20261208-deb-lpddr4-bench.img.zst`
sha256 `7b2103f6156002d6f87419ccddd87e7402f87f57fbf995e8f37d6b3864798807`: the f7cb3ba OS plus the bench layer.
Unit: the maintainer's RG34XX_SP V2.0, 2 GiB LPDDR4, original panel; panel file made by `tools/reduxos-panel-setup` from the
maintainer's stock card dump. Route: UART (bench autologin) + Wi-Fi. Rows from [`bench4-runsheet.md`](bench4-runsheet.md).
Every result below is `[V]` on hardware unless marked otherwise.

| Row | Verdict | What the device showed |
|---|---|---|
| Bench layer | PASS | UART autologin as `redux`; `wifi.txt` imported ("Wi-Fi profile written"), iwd connected at 5 GHz, RSSI about −50 dBm, 802.11ac |
| B4-1 device tree | PASS | u-boot: `RG34XX-SP: panel ID PE6=0, fdtfile=allwinner/sun50i-h700-anbernic-rg34xx-sp-redux-panel.dtb`; one `spi/panel@0` node |
| B4-2 panel file | PASS (note) | `reduxos-panel-install`: installed `anbernic,rg34xx-sp-panel.panel` (562 B), "probed spi0.0: bound"; Modeline 720x480@60, MIPI Display ID 305201; sun4i-drm bound, fb0. **Note:** a non-fatal kernel WARN backtrace at 19.06 s in `sun4i_rgb_get_modes` / `sun4i_tcon_probe` |
| B4-3 picture | PASS | upright, correct colours, no shift (maintainer: "Correct") |
| B4-4 backlight | PASS | max 255, default 50, `root:video 664`; `player` sweep works, 0 = off, restored at 50. Lowest visible level not pinned |
| B4-5 inventory | PASS (finding) | inputs gpio-keys-gamepad/-volume/-lid, adc-joystick, axp20x-pek, pwm-vibrator, headphone jack; zone0 `gpu-thermal`; card `Codec`. **B3-11 fixed:** ABS_RX rest 1974, swept 949–4085 in 0–4096; ABS_RY rest 2049. **Finding:** no `ReduxOS Gamepad` combiner device |
| F1 freeze watch | PASS so far | no freeze 13:06–13:37 ET (31 min, default entry) |
| B4-6 Bluetooth | intermittent; pairing deferred | First boot: `bluetooth.service` inactive, `/sys/class/bluetooth` empty, later `hci0: command 0xfc6d tx timeout`, `RTL: Read ROM version failed (-110)`. Next boot: `hci0` at 5.6 s, RTL rom_version 1, `rtl8821cs_fw.bin` + `_config.bin` loaded, `Out-of-order packet` ×5 (as bench 3), a WARN at 6.46 s; service active, `bluetoothctl list` shows the controller, scan sees many devices. Pairing skipped (busy office). The first boot's empty `find /proc/device-tree -name 'bluetooth*'` needs a re-check |
| B4-7 shell/OSK | **FAIL** | quitting RetroArch runs `redux-shell`; libseat: logind "Could not activate session: Permission denied", builtin seatd cannot open tty0/VT 0, "Failed to start a DRM session", cage "Unable to create the wlroots backend". `loginctl`: player session 3 on seat0/tty1, Active=yes |
| L1 TF2 `rw` | FAIL → fixed (desk) | `redux-games-card`: state=dirty, mode=ro, because `fsck.vfat -n` exits 1 for a **label mismatch only** ('TF2' root dir vs 'System' boot sector). After `fatlabel … TF2`: `rw`. Fix in PR #49 (desk only) |
| L2 headphones | PASS | stereo, left and right correct (B3-7 closed) |
| L3 battery/thermal | PASS (0 min) | 43 %, Discharging; gpu 35.5 / ve 35.3 / cpu 36.1 / ddr 35.8 °C; `hwclock -r -f /dev/rtc1` correct. 10-min reading not taken |
| L4 journal | PASS (note) | `journalctl -b` as `redux` without sudo works; `getfacl` not on the image (no `acl` package) |
| L5 shared audio | PASS | `player` + `redux` speaker-test together, both heard (mono speaker), no `-13` |
| B4-9 suspend | **FAIL** (PASS without Wi-Fi; fix: system-sleep hook, desk) | `rtw88_8821cs mmc1:0001:1: Failed to host PM flag MMC_PM_KEEP_POWER`, suspend −22, "Some devices failed to suspend" (twice). With `modprobe -r rtw88_8821cs` first: suspends and resumes |
| F3, F4 A/B | deferred | maintainer: "wait on freezes" |

## For the agents
- **KR:** B4-6 (BT comes up on some boots only: chip silent, ROM read -110 on the bad boot), B4-9 (host keep-power; a
  system-sleep unload/reload hook ships meanwhile), the `sun4i_rgb_get_modes` WARN and the 6.46 s WARN.
- **Owner/DR:** B4-7 (logind Activate denied for cage from the tty1 login shell), missing `ReduxOS Gamepad`. `acl` is now in the image.
