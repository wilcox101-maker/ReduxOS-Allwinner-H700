#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Redux menu > Settings > Bluetooth (ReduxOS): bluez's own shell (bluetoothctl) in the fly-out OSK terminal (redux-kbapp: cage + foot + wvkbd).
# The player is in group bluetooth (bluez bluetooth.conf). Try: power on / scan on / pair ADDR / trust ADDR / connect ADDR.
# Run as the player through redux-run APPS -> redux-launch (allowed: /usr/share/reduxos/tools/, root-owned).
exec redux-kbapp foot -- bluetoothctl
