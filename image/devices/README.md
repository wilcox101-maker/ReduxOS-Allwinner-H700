# Per-device files

One folder per device. A device image is built from the shared base (`image/packages.txt`, `image/rootfs/`)
plus the few files that differ per device. Today that is the A/B layout; the u-boot slot script (phase 2)
and the DTB choice will sit here too. One image per device, never one image that probes the device at boot.

| Device | Folder | State |
|---|---|---|
| Anbernic RG34XX-SP | [`rg34xxsp/`](rg34xxsp/ab-layout.env) | A/B layout: QEMU only (phase 0) |

A new H700 device adds a folder with its `ab-layout.env`; the build takes it with `DEVICE=<name>`.
See [`../../docs/ro-root.md`](../../docs/ro-root.md).
