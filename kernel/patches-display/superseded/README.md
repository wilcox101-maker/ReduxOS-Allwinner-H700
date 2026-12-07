# Superseded panel bindings (kept for history, not applied)

`kernel/prepare-tree.sh` applies only `kernel/patches-display/*.patch`, so nothing here is used.
These two patches added stand-alone bindings for the RG34XX-SP panels, written for the NV3052C and
GC9703 drivers. Under the maintainer's PANEL-PATH decision (Option A, 2026-12-01) the panels use the generic
MIPI DPI+SPI driver instead, and their compatibles live in `panel-mipi.yaml`
(`../0002-dt-bindings-display-panel-panel-mipi-add-Anbernic-RG.patch`).
