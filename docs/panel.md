# Panel: the owner's panel file (PANEL-PATH Option A)

**Status: desk/QEMU only.** Nothing here has run on an RG34XX-SP yet.

The maintainer's decision (2026-12-01, H700 `docs/decisions/2026-12-01-owner-decision-panel-path.md`): ReduxOS ships **no panel
init table**. The init sequences of both RG34XX-SP panels exist only in Anbernic's firmware (category C in
[`../PROVENANCE.md`](../PROVENANCE.md)), so each owner makes the panel file from their own stock image.

## How it works
- **Kernel:** the generic MIPI DPI+SPI panel driver (`panel-mipi`, patchwork series 937983 v2 by Hironori KIKUCHI,
  carried by reference in `kernel/upstream/display-layer.txt`; `kernel/patches-display/0001` ports it to
  `devm_drm_panel_alloc()` as ROCKNIX does). The panel node is `"anbernic,rg34xx-sp-panel", "panel-mipi-dpi-spi"`
  (PE6 low) or `"anbernic,rg34xx-sp-v2-panel", "panel-mipi-dpi-spi"` (PE6 high); the driver loads
  `/lib/firmware/panels/<first compatible>.panel`. No file → the driver does not bind, the panel stays dark,
  the system boots normally.
- **The file:** `tools/reduxos-panel-setup STOCK_IMAGE OUT_DIR` (Python 3 + `capstone`) reads the stock image
  (read-only), extracts the panel routine from the stock u-boot (`tools/panel/extract_rg34xxsp_panels.py`) and
  writes `OUT_DIR/reduxos/panels/<compatible>.panel` (`tools/panel/gen_panel_firmware.py`): timing and delays are
  hardware facts set in the tool; only the init commands come from your image. A file is written only if it is
  byte-identical to the known-good file for that panel (the one ROCKNIX runs on mainline).
- **Install:** copy the `reduxos` folder onto the ReduxOS card's BOOT partition. On boot,
  `reduxos-panel-install.service` checks each file (name, `PANEL-FIRMWARE` header, size), copies it to
  `/lib/firmware/panels/` and re-probes the panel if it was still unbound.

## Steps for an owner
1. On a PC: `pip install capstone`, then `tools/reduxos-panel-setup <your-stock.img> <folder>`.
   v1 (original panel) works from the 2025 or V1.0.6 image; v2 (newer panel) only from V1.0.6.
2. Copy `<folder>/reduxos` onto the BOOT partition of the ReduxOS card.
3. Boot. `journalctl -u reduxos-panel-install` shows what was installed.
Keep the files for your own devices; do not share or publish them.

## Checks
- `kernel/prepare-tree.sh --bindings`: series applies, W=1 clean, checkpatch clean, `panel-mipi.yaml` and all
  DTBs schema-clean; `kernel/build-kernel.sh`: every enabled DT node has its driver (desk, 2026-12-01).
- `image/check-hardening.sh`: installer present and enabled, no `*.panel` in the image;
  `tools/check-licences.sh` also fails on any `*.panel`.
- QEMU smoke: a synthetic header-only file on BOOT is installed on first boot (QEMU has no SPI panel).

## Device rows (bench)
1. v1 unit (PE6 low): with the file, `panel-mipi` binds and the picture is upright with correct colours;
   without it, the panel stays dark and the console/SSH still work.
2. v2 unit (PE6 high): same, with the v2 file (opt-in tree).
3. Suspend/resume restores the picture.
4. Not yet: on-device extraction from a stock card in TF2 (needs `capstone` on the device).
