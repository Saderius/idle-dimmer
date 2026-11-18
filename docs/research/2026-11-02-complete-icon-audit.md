# Complete application icon audit

Audited 2026-11-02 at source commit `8a6ce9d`. Read-only audit of application behavior:
no icon artwork, app code, settings, or running process was changed. Results concern
asset weight, rendering, and delivery; they do not certify a match to Windows artwork.

## Findings

**The previous thinning did not cover every icon.** Tiles and the slider clock were
changed, while the footer moon, exit arrow, tray artwork, and executable icon were not.
The footer monitor was changed indirectly because it shares the tile's `display.svg`.

Source settings inspected 2026-11-02; nominal widths below are calculated from SVG
stroke width multiplied by target size divided by the source viewBox width. They are
not measurements of the Windows reference or of a new desktop screenshot.

| Visible icon | SVG stroke setting | Target logical box | Calculated nominal stroke | Previous thinning applied? |
|---|---:|---:|---:|---|
| Dimming, both states; Media; Sound; Full screen; Off at idle; Start at login | 1.0 | 20 | 1.0 | Yes |
| Slider clock | 1.0 | 18 | 0.9 | Yes |
| Footer monitor | 1.0 | 15 | 0.75 | Yes, shared mask |
| Footer moon (`dimnow.svg`) | 1.5 | 15 | 1.125 | **No** |
| Footer exit (`exit.svg`) | 1.5 | 15 | 1.125 | **No** |
| Tray designs and states | Mostly 1.51; sunset horizon 1.6 | Tray metric, with additional fitting | Cannot compare raw SVG numbers directly | **No** |
| Executable/Explorer icon | Plain design-4 tray artwork, 1.51 before fitting | Embedded ICO frames | Same fitting caveat | **No** |

The moon and exit therefore specify a stroke half again as wide as the footer
monitor at the same target size. This proves an internal weight difference; it does
not prove which weight best matches each Windows glyph. The tray builder also crops
and refits the older artwork, so changing its raw stroke setting to the panel's value
would not establish equivalent apparent weight. Filled bulbs and sunset discs also
have intentional filled regions that must not be treated as thick outlines.

### Release packaging omits the tray assets

`LoadStateIcon` in `IdleDimmer.cpp` reads theme/state ICO files from the `icons`
directory beside the EXE. `LoadIcons` falls back to `MakeIcon` if those files are
missing; the picker preview has a similar fallback. Only the application/Explorer
icon is embedded, and that embedded icon is not the tray fallback.

The newly introduced `tools/prepare-release.ps1` packages only the EXE and licence.
Consequently a clean download of either the standalone EXE or the new draft's ZIP
does not include the tray artwork expected by that loader. The development folder
does contain the files, so local use can hide this discrepancy. This omission was
introduced in the release setup and should be corrected before publishing the draft.

The fallback creates a fixed-size solid sun or crescent with a binary alpha mask,
without supersampling. Source setting: the mask is authored directly at 32 pixels.
Windows may resample the HICON afterward, but the app does not supply the same smooth,
size-specific tray artwork in this path. The missing-file path is determined from
source and package contents; a clean downloaded app was not launched for this audit.

Given the single-EXE requirement, embedding the existing tray variants is the preferred
repair. Including an external icon folder in only the ZIP would leave the standalone
EXE with different behavior. No repair was applied during this audit.

### Remaining assets that are not currently displayed

The `apps`, `folder`, `gear`, and `sun` panel masks retain their older stroke setting
of 1.5. They remain in the mask table, but the current `BuildRows` and footer drawing
do not select them. They should not be counted as live UI defects or presented as
already-thinned artwork. Existing legacy picker/folder command handlers do not make
those icons visible in the current panel.

## Asset and binary checks

MEASURED 2026-11-02, local assets and current built EXE:

- All 14 panel PNG masks match the alpha arrays embedded in `PanelIconsData.h`.
- All 14 panel masks contain fractional-alpha pixels: the normal panel path remains
  antialiased, including the unchanged moon and exit icons.
- All 42 ICO files were decoded, including 40 tray files and the two application-icon
  theme variants. All 336 constituent frames contain fractional-alpha pixels.
- The ICO frames cover sizes 16, 20, 24, 28, 32, 36, 40, and 48 pixels.
- All eight RT_ICON images in the EXE match `tray4-app-ondark.ico` byte for byte.
  There are no embedded equivalents of the other tray state/theme ICO files.
- Straight-stroke alpha integrals in the source panel masks were 4.0 pixels for
  Media, approximately 4.004 pixels for Display, and 6.0 pixels for Exit. These
  source masks are 80 pixels wide. Measurements were taken away from intersections
  and endpoints; the moon has no equivalent isolated straight section.
- The sunset horizon integrates to approximately 2.208 pixels in its existing
  28-pixel frame at a column away from the sun. This is an asset measurement, not
  a native Windows comparison or a reason by itself to change the branded icon.

The panel contact sheet uses the same area-weighted alpha downsampling as the
runtime painter, shown at nominal DPI scales and enlarged for inspection. Tray
coverage is normalized to white so tint differences do not obscure shape. The
fallback examples reproduce the source predicate; they are not desktop captures.
The sheets were opened and visually inspected. They make differences reviewable;
they do not replace user review of a running build against matching Windows icons.

![Panel masks, footer weight differences, unused assets and procedural fallback](assets/icon-audit-2026-11-02/panel.png)

![All tray and executable ICO variants at the audited frame size](assets/icon-audit-2026-11-02/tray.png)

[Per-asset measurements](assets/icon-audit-2026-11-02/measurements.json) contain
alpha levels, fractional-alpha counts, bounds, and per-frame ink coverage. Temporary
extraction and contact-sheet scripts are retained locally in the ignored
`build-tools/audit-icons-2026-11-02/` directory.

## Recommended work

1. Complete the footer-weight adjustment for the moon and exit, retaining the existing
   antialiased pipeline and checking the result at actual display scale.
2. Embed tray variants so a standalone release uses the same artwork as the development
   folder, rather than the old procedural fallback.
3. Review tray and executable artwork separately against neighboring native tray icons
   before changing their weight. Their fitting and branding differ from panel glyphs.
4. Decide whether to remove unused legacy masks in a separate cleanup. They do not
   justify changing current visible icons blindly.

The reference screenshots from the earlier measurement cover only selected native
glyphs. Exact native parity for all icons, particularly the tray and moon, remains
UNVERIFIED. No performance, hardware, or app self-test run was needed for this asset audit.
