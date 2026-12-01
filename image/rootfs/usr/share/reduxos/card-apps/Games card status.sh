#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# R39: what the games card is doing (shown when it is not mounted normally).
clear 2>/dev/null
/usr/local/sbin/redux-games-card status | sed -n 's/^state=/State: /p; s/^dev=/Card: /p; s/^fs=/Format: /p; s/^mode=/Mounted: /p; s/^reason=/Why: /p'
echo
echo "A card that was not unmounted cleanly (power loss, pulled out) is mounted READ-ONLY until it is"
echo "checked: choose \"Repair games card\". Your games stay readable meanwhile; saves are not written."
sleep 8
