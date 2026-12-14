#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Redux menu > Apps > NeoFetch (ReduxOS): system summary without the logo (--off: fits the 720x480 terminal,
# as on the stock build), window kept open in the fly-out OSK terminal (redux-kbapp: cage + foot + wvkbd).
# Run as the player through redux-run APPS -> redux-launch (allowed: /usr/share/reduxos/tools/, root-owned).
exec redux-kbapp foot --hold -- neofetch --off
