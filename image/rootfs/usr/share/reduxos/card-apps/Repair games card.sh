#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# R39 (b): ask root (reduxos-games-card-repair.path) to check and repair the games card, then show the result.
clear 2>/dev/null
echo "Checking and repairing the games card. Do not remove it..."
touch /run/reduxos/request/repair || { echo "Cannot request a repair."; sleep 5; exit 1; }
for _ in $(seq 1 1800); do [ -e /run/reduxos/request/repair ] || break; sleep 1; done
sleep 2
for _ in $(seq 1 1800); do systemctl -q is-active reduxos-games-card-repair.service || break; sleep 1; done
s=$(/usr/local/sbin/redux-games-card status | sed -n 's/^state=//p')
if [ "$s" = mounted ]; then echo "Done: the games card is OK and writable again."
else echo "The card still has problems (state: $s). Check it on a PC, or format it as FAT32/exFAT."; fi
sleep 6
