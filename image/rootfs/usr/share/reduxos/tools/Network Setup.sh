#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Redux menu > Settings > Network Setup (ReduxOS): iwd's own shell (iwctl) in the fly-out OSK terminal (redux-kbapp: cage + foot + wvkbd).
# The player is in group netdev, which iwd's D-Bus policy (iwd-dbus.conf) allows. Try: station wlan0 scan / get-networks / connect NAME.
# Run as the player through redux-run APPS -> redux-launch (allowed: /usr/share/reduxos/tools/, root-owned).
exec redux-kbapp foot -- iwctl
