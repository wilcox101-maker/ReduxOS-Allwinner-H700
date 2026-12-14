#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Redux menu > Settings > Speaker Test (ReduxOS): a test sound left then right (speaker-test), window kept open in the fly-out OSK terminal (redux-kbapp: cage + foot + wvkbd).
# Run as the player through redux-run APPS -> redux-launch (allowed: /usr/share/reduxos/tools/, root-owned).
exec redux-kbapp foot --hold -- speaker-test -t wav -c 2 -l 1
