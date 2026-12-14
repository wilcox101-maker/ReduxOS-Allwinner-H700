#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Redux menu > Settings > Owner Access (ReduxOS): warning first, then sets the owner's sudo password once
# (reduxos-owner-password), in the fly-out OSK terminal (redux-kbapp: cage + foot + wvkbd).
# Run as the player through redux-run APPS -> redux-launch (allowed: /usr/share/reduxos/tools/, root-owned).
exec redux-kbapp foot --hold -- sudo /usr/local/sbin/reduxos-owner-password
