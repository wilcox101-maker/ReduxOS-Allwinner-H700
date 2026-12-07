# Optional packages: install at setup, or on request

Board row **REDUXDS-PKG** (Owner + DR). The maintainer, 2026-12-01 08:06: "automatically install ReduxDS when ReduxOS is installed if dual
screen hardware is detected otherwise make it available to be installed if user chooses." This page is the **generic** contract
between the image (root side, DR) and the frontend (user side, Owner). It names no package's code: an optional package is a local
`.deb` the image may carry. **No public ReduxOS image or release carries ReduxDS** until the maintainer decides to publish it.

Status: **desk design, partly superseded.** The first-boot half is built as DR's hook (#32): see
[`optional-apps.md`](optional-apps.md). **Where the two differ, `optional-apps.md` wins:** the auto-install marker is the
`.deb` control field `X-ReduxOS-Auto-Install: dual-screen` (not a `.rule` file), and the state is one file,
`/var/lib/reduxos/optional-apps.tsv` (`package<TAB>installed|available<TAB>reason`), not per-package `.state` files.
Still open from this page: the **install-on-request** path below (`/run/reduxos/request/install-<package>`, answered by a
root unit that writes `installing` / `installed` / `failed <reason>` into the same `.tsv`). The frontend reads the `.tsv`
(Redux #322).

## Where things are
| Path | Who writes it | What it is |
|---|---|---|
| `/usr/share/reduxos/optional/<name>_<version>_arm64.deb` | image build | the local package, if this image carries it (none do today) |
| `/usr/share/reduxos/optional/<name>.rule` | image build | when to auto-install: `dual-display` or `never` (one word) |
| `/run/reduxos/optional/<name>.state` | root side | one line: `installed`, `available`, `installing`, `failed <reason>` |
| `/run/reduxos/request/install-<name>` | frontend (player) | empty file: "install it now" |

`<name>` is lower-case letters, digits and `-` only. A missing `.deb` means the package is not offered at all (no state file).

## Root side (image, DR)
1. **At install / first boot** (the installer, or `h700-firstboot` when the image is written directly): count the **built-in**
   screens: DRM connectors of panel types (DPI, DSI, LVDS, SPI; `/sys/class/drm/card*-<type>-*`), or, failing that, device-tree
   `panel` nodes with `status = "okay"`. HDMI/DP outputs never count (a TV plugged in at first boot is not a second screen).
   **Never by model name.** Two or more and the rule is `dual-display`: install the `.deb` with
   `apt-get install --no-download ./<file>.deb` (offline; no network at first boot). Otherwise leave it.
2. **At every boot** write the state file for each local `.deb`: `installed` if `dpkg-query` says so, else `available`.
3. **On request:** a `.path` unit watches `/run/reduxos/request/`; for `install-<name>` it checks the name, writes `installing`,
   installs the local `.deb` (same command), writes `installed` or `failed <reason>`, then removes the request file. Same pattern as
   the games-card repair request (R39).
4. Nothing is downloaded; nothing outside `/usr/share/reduxos/optional/` is installed this way.
5. QEMU fixtures: one and two fake connectors (and a fake `.deb` named `optional-test`) prove both paths.

## Frontend (Redux, Owner)
- Reads `/run/reduxos/optional/*.state`. `installed` → the app is listed like any other; `available` → an entry "Install <Title>"
  that creates the request file and shows `installing` until the state changes; `failed` → shows the reason and offers a retry.
- The player's account needs only write access to `/run/reduxos/request/` (`tmpfiles.d`, group `input` or a `reduxos` group: DR's
  S1-PERMS choice). It never runs `apt` itself.

## Not verified
- Desk design only. Screen counting on the RG34XX-SP (one panel) and on a dual-screen H700 unit is not checked.
