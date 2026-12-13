# Credits: work reused from other projects

ReduxOS reuses existing work where it is better, with credit (better-wheel rule, [`CONTRIBUTING.md`](CONTRIBUTING.md)).
Licences and pins of shipped components are in [`PROVENANCE.md`](PROVENANCE.md). This file lists the fixes and
patterns taken from other projects, who wrote them, and where they live here. Kernel patches keep their
original `From:` author line as well.

## Image

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| Start the combo chip's Bluetooth only after its Wi-Fi is up (boot order only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/init/S75bluetooth.sh` (`shared_wifi`) at `f2665cd` | MustardOS contributors | order only | `image/rootfs/usr/local/sbin/reduxos-bt-start`, `reduxos-bt-start.service` |
| Menu + Vol = brightness hotkey; brightness steps with a floor, saved then applied | [ROCKNIX](https://github.com/ROCKNIX/distribution) at `0cecc51`: `projects/ROCKNIX/packages/hardware/quirks/platforms/H700/050-modifiers` (BTN_MODE as function key), `packages/sysutils/system-utils/sources/scripts/input_sense` (function key + volume = brightness), `packages/rocknix/sources/scripts/brightness` | JELOS and ROCKNIX contributors | GPL-2.0 (pattern reimplemented, no code copied) | `image/rootfs/usr/local/bin/redux-brightness`, `image/rootfs/etc/triggerhappy/triggers.d/reduxos-brightness.conf` |
