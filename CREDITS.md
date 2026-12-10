# Credits: work reused from other projects

ReduxOS reuses existing work where it is better, with credit (better-wheel rule, [`CONTRIBUTING.md`](CONTRIBUTING.md)).
Licences and pins of shipped components are in [`PROVENANCE.md`](PROVENANCE.md). This file lists the fixes and
patterns taken from other projects, who wrote them, and where they live here. Kernel patches keep their
original `From:` author line as well.

## Image

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| Re-bind a driver that failed to probe at boot (wait, re-bind, up to three tries), applied to RTL8821CS Bluetooth | [ROCKNIX](https://github.com/ROCKNIX/distribution) `projects/ROCKNIX/packages/hardware/quirks/platforms/H700/040-wifi_probe_retry` at `b7ef96e` (2026-12-10) | ROCKNIX contributors | GPL-2.0 | `image/rootfs/usr/local/sbin/reduxos-bt-retry`, `reduxos-bt-retry.service` |
