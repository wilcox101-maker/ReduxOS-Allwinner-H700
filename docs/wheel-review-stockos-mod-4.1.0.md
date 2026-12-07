# Better-wheel review: cbepX StockOS MOD v4.1.0 (R1, desk half)

Desk only, 2026-11-30, by the Redux Owner (Manager letter 11-30-a, item 4). Question: does StockOS MOD
v4.1.0 bring anything for **Bluetooth audio reconnect** or **boot time** that ReduxOS should reuse under
the better-wheel rule ([`CONTRIBUTING.md`](../CONTRIBUTING.md): licence-compatible, credited, pinned,
built from source; stock and vendor material is never a wheel)?

## What was read
| Source | What it shows |
|---|---|
| Release `20261129`, "StockOS 64-bit MOD v4.1.0 Online Upgrade" (GitHub release notes) | v4.1.0 adds RAOfflineProxy (offline RetroArch achievements, with a settings app) and **fixes Bluetooth headphone audio on the stock system** (not in the arcade emulator), fixes stock Bluetooth, and **reconnects at boot**. Nothing about boot time. |
| Repository `cbepx-me/Anbernic-H700-RG-xx-StockOS-Modification`, `main` at `9511ace` (2026-11-13) | 271 files: the MOD's own tools (Python/shell: settings, system tools, theme and bezel managers, scraper, flashing scripts). **No Bluetooth code** and nothing on boot time. The tree predates v4.1.0 (11-29); the v4.1.0 changes ship only inside the release packages. **No licence file** in the repository. |
| Issue #287 (2026-08) | The author wrote then that stock does not support Bluetooth audio devices, and neither did the MOD; v4.1.0 is the first release that does. |

## Verdict
**Nothing to reuse as code.** Three reasons, any one enough:
1. **No licence.** Without one, the code is all rights reserved; it can't be merged into a GPL-3.0 repo.
   (Per CONTRIBUTING, an unclear licence goes to the maintainer; here we don't use the code, so there is nothing to ask.)
2. **Not a wheel by our rule.** The v4.1.0 Bluetooth fix works on Anbernic's stock OS: vendor kernel 4.9
   and the vendor Bluetooth stack. That is stock material, and ReduxOS runs neither.
3. **No source for the change.** The fix is only in the release packages; we build from source only.

**What carries over is the requirement**, which matches what users ask for (issue #287):
- Bluetooth headphones play the game's sound, and a paired headset **reconnects by itself at boot**.
- Audio moves back to the speaker or jack when the headset goes away.

## How ReduxOS can meet it with upstream wheels (desk proposal, not yet built)
| Need | Upstream wheel (Ubuntu 24.04 packages, licences to record in PROVENANCE when used) | Device check |
|---|---|---|
| A2DP audio sink | BlueZ + PipeWire with WirePlumber (moves the default sink to the headset and back) | pair, play in RetroArch, unplug or switch off the headset |
| Reconnect at boot | BlueZ `main.conf` (`AutoEnable=true`, `ReconnectAttempts`/`ReconnectIntervals`) with the headset marked **trusted** | power-cycle with the headset on: does it come back on its own? |
| RetroArch audio | RetroArch's PipeWire (or PulseAudio-compat) output instead of raw ALSA `hw:CARD=Codec` | latency and crackle on the A53 |
| Boot time | Nothing to take from v4.1.0. Measure our own: `systemd-analyze` and `systemd-analyze blame` on the next bench | the slowest units, then trim |

Open for the Manager: whether ReduxOS moves from ALSA-only (`/etc/asound.conf`, softvol) to PipeWire for
this. It changes the audio layer the R32 frontend set up, so it is a roadmap call, not a desk default.
RAOfflineProxy is outside this question (achievements); its own upstream and licence would need checking
before any use.

## Not verified
- Everything above is desk only: no Bluetooth headset has been tried on ReduxOS, and no boot has been timed.
