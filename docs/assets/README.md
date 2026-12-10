# Animated banner

The README hero banner with the crowned gear in motion. Same art as
`assets/brand/ReduxOS-highlights-banner.png` (bronze, the build-phase logo);
each SVG embeds its raster layers, so it works in a README `<img>`.
Motion stops for viewers who ask for reduced motion.

| File | Motion |
|---|---|
| `ReduxOS-banner-turn.svg` | gear and R turn clockwise (seen from above) on the N/S axis, as a solid slab with a visible rim, in perspective, one turn per 6 s at 30 fps; two-sided so the R never reads mirrored; crown stays still |

The README's top image points at it:

```html
<img src="docs/assets/ReduxOS-banner-turn.svg" alt="ReduxOS — Allwinner H700" width="100%">
```

Built from the PNG banner by the brand team's generator; re-run it when the
banner or the medal tier changes.

## Website (GitHub Pages)

`docs/index.html` + `docs/site.css` are the project site, served by GitHub Pages from `main` → `/docs`
(`docs/.nojekyll` makes Pages serve the folder as plain files). It reuses the banner above and the device photos
in `docs/img/device/`. Site-only files here:

| File | Use |
|---|---|
| `favicon-64.png`, `apple-touch-icon.png` | Tab and home-screen icon: the bronze crowned gear, cropped from `assets/brand/ReduxOS-logo-bronze.png` |
| `og-card.png` | 1200×630 link preview, resized from `assets/brand/ReduxOS-highlights-banner.png` |

Swap these with the logo when the medal tier changes (silver at beta, gold at release).
