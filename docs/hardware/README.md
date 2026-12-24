# RG34XX-SP hardware reference

One page per component of the Anbernic RG34XX-SP (Allwinner H700). Each page gives the datasheet, the wiring and device-tree
pins (stock against mainline and ReduxOS), how the stock firmware and Allwinner BSP drive the part (from the decomp), how
mainline, ROCKNIX, Knulli, muOS and Batocera handle it, and an Unknowns table.

Rule (the owner, 2026-12-13): research, plan, develop, test, in that order. Read the source before changing or testing
anything. No bench work is planned until every source avenue in an Unknowns table is exhausted and reported, so those
tables list source avenues only.

Tags: **[D]** read from source or a datasheet (desk only), **[V]** checked on the owner's device (the bench or hw-result is
cited), **[I]** inference, with what it is inferred from.

| Page | Component |
|---|---|
| [`h700-soc.md`](h700-soc.md) | H700 SoC: CPU and speed bins, GPU, DRAM, thermal, clocks, I/O bank supplies |
| [`axp717-pmic.md`](axp717-pmic.md) | AXP717 PMIC (stock name axp2202): every rail, power key, power-on/off, charger, fuel gauge, LEDs, rumble |
| [`rtl8821cs.md`](rtl8821cs.md) | RTL8821CS Wi-Fi (SDIO) and Bluetooth (UART1, H5): pins, rails, stock bring-up order |
| [`panel.md`](panel.md) | 720x480 RGB panel, controllers (NV3052C, GC9703), SPI init bus, backlight, HDMI |
| [`audio.md`](audio.md) | H616 internal codec, speaker amplifier enable, headphone detect, supplies, stock ALSA setup |
| [`uarts.md`](uarts.md) | UART0 debug console, UART1 Bluetooth link, the unused UARTs |
| [`tf-slots.md`](tf-slots.md) | TF1 (system card) and TF2 (games card): controllers, power, card detect, stock partitions |
| [`input.md`](input.md) | Buttons, D-pad, sticks (GPADC and mux), volume, power key, lid |
| [`sleep.md`](sleep.md) | System sleep: s2idle, deep sleep (TF-A `SYSTEM_SUSPEND` + suspend stub), bench rows |
| [`clock-32k.md`](clock-32k.md) | 32 kHz clocks: SoC RTC, the PG10 fan-out to the Wi-Fi/BT chip, the external PCF8563 |

Sources not reachable on 2026-12-13: linux-sunxi.org (HTTP 521), which hosts the H616 datasheet and user manual. Pages that
need a manual section list it as an open avenue.
