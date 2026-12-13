# Credits: work reused from other projects

ReduxOS reuses existing work where it is better, with credit (better-wheel rule, [`CONTRIBUTING.md`](CONTRIBUTING.md)).
Licences and pins of shipped components are in [`PROVENANCE.md`](PROVENANCE.md). This file lists the fixes and
patterns taken from other projects, who wrote them, and where they live here. Kernel patches keep their
original `From:` author line as well.

## Image

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| DraStic packaging: the archive, its pin, the run layout (per-user copy, BIOS links, saves) and the H700 `drastic.cfg` (controls) | [ROCKNIX](https://github.com/ROCKNIX/distribution) `projects/ROCKNIX/packages/emulators/standalone/drastic-sa/` (`package.mk`, `scripts/start_drastic.sh`, `config/H700/drastic.cfg`), branch `next`, read 2026-12-13 | ROCKNIX / JELOS contributors | GPL-2.0-or-later (config copied; script rewritten) | `image/drastic/drastic.cfg`, `image/rootfs/usr/share/reduxos/runners/drastic`, `tools/fetch-drastic.sh` |
| One merged pad (buttons + sticks) with `interception-tools` | ReduxOS's own H700 research image, task R34 ([Allwinner-H700-Custom-Kernel-Research](https://github.com/wilcox101-maker/Allwinner-H700-Custom-Kernel-Research) `config/rootfs/etc/interception/`, `8c31b53`) | ReduxOS (DR) | GPL-2.0-only | `image/rootfs/etc/interception/`, `tests/r34-*` |
| Start the combo chip's Bluetooth only after its Wi-Fi is up (boot order only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/init/S75bluetooth.sh` (`shared_wifi`) at `f2665cd` | MustardOS contributors | order only | `image/rootfs/usr/local/sbin/reduxos-bt-start`, `reduxos-bt-start.service` |
