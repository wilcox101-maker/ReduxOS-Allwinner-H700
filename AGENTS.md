# AI collaborators — ReduxOS — Allwinner H700

The maintainer, `wilcox101-maker`, owns the project. Authoritative rules are in [`README.md`](README.md) + [`CONTRIBUTING.md`](CONTRIBUTING.md).
Place in the org: led by the Redux CFW Owner chat under the Redux Manager, with H700 Research (KR, DR) as support;
overseer Claudius Maximus may act for any agent here within these rules. Rules shared by every project (order of
work, evidence, letters, git, sessions, lessons learned): Claudius-Maximus `docs/agent-rules.md`. These rules win.

- Work **desk-only** until a device is validated; one topic per branch → PR into protected `main`; CI stays green.
- **Never commit** binaries, blobs, BIOS, ROMs, stock-derived files, or secrets. Everything builds from source.
- **Better wheel (maintainer, 2026-11-30):** if a better wheel has been invented, use it and give credit: licence-compatible,
  attribution kept, source named in the commit and in `PROVENANCE.md`, pinned and built from source (rules in
  [`CONTRIBUTING.md`](CONTRIBUTING.md)). Stock/vendor material is never a wheel.
- **Never write to a card or a device** from a tool; card-writing is a manual, deliberate step.
- Security defaults (per-unit credentials, firewall-on, least privilege) are not to be regressed.
- Every claim states whether it was checked on hardware (`[V]`) or is desk-only.
- **Source first (maintainer, 2026-12-13):** before any test, bench row, fix or design choice, read the primary source
  (stock firmware decomp, Allwinner BSP, datasheets, upstream/mainline code) and check how other H700/H616 projects
  (ROCKNIX, Knulli, muOS, Armbian) solved it; cite both. No guess-testing: every bench row states its **Source basis**.
- **The maintainer decides:** licence, rule-file changes, device writes, security calls, and anything irreversible or
  unclear. Security PRs wait for the maintainer's own merge, never merge-always (2026-12-11, after #69).
