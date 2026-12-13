# Credits: work reused from other projects

ReduxOS reuses existing work where it is better, with credit (better-wheel rule, [`CONTRIBUTING.md`](CONTRIBUTING.md)).
Licences and pins of shipped components are in [`PROVENANCE.md`](PROVENANCE.md). This file lists the fixes and
patterns taken from other projects, who wrote them, and where they live here. Kernel patches keep their
original `From:` author line as well.

## Image

| What | Taken from | Author | Licence | Here |
|---|---|---|---|---|
| Start the combo chip's Bluetooth only after its Wi-Fi is up (boot order only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/init/S75bluetooth.sh` (`shared_wifi`) at `f2665cd` | MustardOS contributors | order only | `image/rootfs/usr/local/sbin/reduxos-bt-start`, `reduxos-bt-start.service` |
| Menu-first session: the frontend writes a launch request and exits, a shell loop runs it and restarts the frontend, with a crash-loop guard (pattern only, no code taken) | [muOS](https://github.com/MustardOS/internal) `script/mux/frontend.sh` (main, read 2026-12-13) and [ROCKNIX](https://github.com/ROCKNIX/distribution) `emustation.service` (`Restart=always`; next, read 2026-12-13) | MustardOS contributors; ROCKNIX contributors | pattern only | `image/rootfs/etc/reduxos-skel-player/.bash_profile`, `docs/launch-contract.md` §3 |
| SDL2 KMSDRM backend for the menu on the console (no desktop) | [libsdl-org/SDL](https://github.com/libsdl-org/SDL) 2.30 `src/video/kmsdrm/` via Ubuntu `libsdl2-2.0-0` | SDL contributors | zlib | `tools/build-redux-menu.sh` |
