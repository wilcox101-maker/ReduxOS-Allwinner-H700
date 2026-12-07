# Optional apps by display hardware (REDUXDS-PKG hook)

**Status: desk/QEMU only.** This is the generic, public half of REDUXDS-PKG; it carries no app code.

The maintainer (2026-12-01, 08:06): "automatically install ReduxDS when ReduxOS is installed if dual screen hardware is detected
otherwise make it available to be installed if user chooses." ReduxDS itself is private until the maintainer's publish decision,
so the public image ships the hook and an **empty** `/usr/share/reduxos/optional/`.

## How it works
- `reduxos-count-screens` counts **built-in** screens from the hardware only, never from a model name: DRM connectors
  of type DPI, DSI, eDP, LVDS or SPI under `/sys/class/drm/`; if none (panel driver not bound yet), enabled device-tree
  nodes whose `compatible` names a panel. HDMI/DP/VGA and virtual connectors don't count.
- `reduxos-optional-apps` runs once per card (first boot, after `h700-firstboot` and the panel install). For each `.deb`
  in `/usr/share/reduxos/optional/`: control field `X-ReduxOS-Auto-Install: dual-screen` **and** 2+ built-in screens →
  `dpkg -i`; otherwise listed as available. Result: `/var/lib/reduxos/optional-apps.tsv`
  (`package`, `installed|available`, reason); stamp `/var/lib/reduxos/optional-apps-done`.
- A build that may carry ReduxDS drops its `.deb` into that folder; the frontend reads the `.tsv` to offer "available"
  apps (Owner's side of REDUXDS-PKG).

## Tests
- `tests/test-optional-apps.sh` (CI `docs` job): fake display trees (1 panel; DPI + DSI; panel + HDMI; DT-only with
  two panels; one panel + one disabled) and two fake packages; checks the count, the install/available split, the
  stamp and the empty public folder.
- `image/check-hardening.sh`: hook present and enabled, no `.deb` in the public image. QEMU smoke: the hook ran,
  0 screens, nothing listed.

## Device rows (bench)
1. RG34XX-SP: `reduxos-count-screens` → `screens=1` (DRM once the panel is bound; DT before).
2. A dual-screen H700 device (none in hand yet): `screens=2` and the marked package installed on first boot.
