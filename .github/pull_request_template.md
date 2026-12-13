<!-- Thanks for contributing to ReduxOS — Allwinner H700. Keep PRs to one topic. -->

## What this changes
<!-- A short description. Link any related issue. -->

## Source basis
<!-- Source first (maintainer, 2026-12-13): the stock decomp / BSP / datasheet / mainline code this rests on (file:line
     or section), and how another H700/H616 project handles it. "none (docs/CI only)" where it doesn't apply. -->

## Evidence
- [ ] Desk / QEMU only — **nothing run on a physical device** (default), OR
- [ ] Validated on hardware (`[V]`) — model + DRAM: `____`

## Checklist
- [ ] No binaries, blobs, BIOS/ROMs, stock/vendor-derived files, or secrets committed
- [ ] New upstream components pinned (tag + hash) and recorded in `PROVENANCE.md` with their licence
- [ ] Security defaults not regressed (per-unit credentials, firewall-on, least privilege — see `SECURITY.md`)
- [ ] Docs updated where relevant; `tools/check-docs.sh` passes
- [ ] CI is green
