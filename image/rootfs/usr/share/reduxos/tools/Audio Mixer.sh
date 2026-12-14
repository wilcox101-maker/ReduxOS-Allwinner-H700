#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Redux menu > Settings > Audio Mixer (ReduxOS): audio levels (alsamixer) in the fly-out OSK terminal (redux-kbapp: cage + foot + wvkbd).
# Run as the player through redux-run APPS -> redux-launch (allowed: /usr/share/reduxos/tools/, root-owned).
exec redux-kbapp foot -- alsamixer
