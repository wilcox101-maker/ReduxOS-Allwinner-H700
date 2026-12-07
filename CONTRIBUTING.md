# Contributing

- **Everything builds from source.** No binaries, blobs, BIOS, ROMs, or stock-derived files in the repo or
  the image.
- **No stock material.** Do not copy vendor firmware, vendor binaries, or the stock device-lock. Analysis of
  stock firmware stays out of this repo.
- **Provenance.** Pin every upstream (tag + hash) and add it to [`PROVENANCE.md`](PROVENANCE.md) with its
  licence.
- **Better wheel (maintainer, 2026-11-30): "if a better wheel has been invented, we will use it giving credit".**
  Before building something, look for proven open-source work that already does it: upstream first, then
  projects such as ROCKNIX, Knulli, muOS, cbepX's StockOS MOD and libretro. Where it is better, use it
  rather than rewrite it, provided that:
  - its licence allows it and fits: code merged into this repo must be GPL-2.0-compatible; a separate
    program keeps its own licence;
  - credit is kept and given: original copyright, licence and author lines stay intact (patches keep their
    `From:` and `Signed-off-by:`), the commit message names the source (project, URL, commit), and the
    component has a row in [`PROVENANCE.md`](PROVENANCE.md);
  - it is pinned (tag + hash) and built from source: the no-binaries, no-blobs rule still holds;
  - our changes to it are marked as ours, and a tool never adds its own `Signed-off-by`.

  Stock and vendor material is not a "wheel": the no-stock-material rule above is unchanged. If a licence
  or its terms are unclear, ask the maintainer before using the work.
- **Evidence tags.** Every claim states whether it was checked on hardware (`[V]`) or is desk-only.
- **Security defaults are not optional.** Per-unit credentials, firewall-on, least privilege — don't regress
  them (see [`SECURITY.md`](SECURITY.md) / [`docs/risks-eliminated.md`](docs/risks-eliminated.md)).
- **One topic per branch → PR into `main`.** CI (docs + build + smoke + hardening + licence) must pass.
  `main` is protected.
- Device safety: never drive an unidentified panel; never undervolt below stock; never change the thermal
  critical trip.
