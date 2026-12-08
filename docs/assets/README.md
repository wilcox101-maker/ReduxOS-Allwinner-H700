# Animated banner

The README hero banner with the crowned gear in motion. Same art as
`assets/brand/ReduxOS-highlights-banner.png` (bronze, the build-phase logo);
each SVG embeds its raster layers, so it works in a README `<img>`.
Motion stops for viewers who ask for reduced motion.

| File | Motion |
|---|---|
| `ReduxOS-banner-spin.svg` | gear and R turn together, one turn per 16 s; crown stays still |
| `ReduxOS-banner-gear.svg` | only the gear ring turns, one turn per 12 s; R and crown stay upright |
| `ReduxOS-banner-turn.svg` | gear and R turn clockwise (seen from above) on the N/S axis, in perspective, one turn per 6 s; two-sided so the R never reads mirrored; crown stays still |
| `ReduxOS-banner-coin.svg` | gear and R turn edge-on like a coin every 8 s; crown stays still |

To use one, point the README's top image at it:

```html
<img src="docs/assets/ReduxOS-banner-spin.svg" alt="ReduxOS — Allwinner H700" width="100%">
```

Built from the PNG banner by the brand team's generator; re-run it when the
banner or the medal tier changes.
