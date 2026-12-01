# Patchy branding

`patchy-logo-folded.svg` is the application logo: the charcoal folded P on a
yellow tile, which fills the canvas edge to edge so taskbar and launcher icons
are as large as their neighbors. Desktop window icons, the welcome
panel, Help > About, Linux launchers, and the web loading screen
use this source. The macOS app icon does not (see "macOS app icon" below). It keeps its authored colors in both interface themes. The
flat and outline SVGs remain design source material.

`patchy-icon-ios-folded.svg` has an opaque square background for browser and
home-screen icons whose platform supplies the outer shape, and is the source of
the macOS app icon. Its web export is an ordinary icon, not a maskable icon with
a guaranteed circular safe zone.

`rtsoft-mark.png` (71 x 119 px) is the RTsoft mark that Help > About shows above
the rtsoft.com address. It is first-party artwork: the logo of Robinson
Technologies (RTsoft), the company of Patchy's author Seth A. Robinson, included
by its owner. Source: `media/interface/ipad/logo_rtsoft.png` (131 x 196 px) in
<https://github.com/SethRobinson/RTDink>, cropped to the mark at (30, 30) to
(101, 149), which leaves out the "RT soft" lettering and the glow around it.
Nothing else was changed, and no third-party content is involved. The same mark
appears at <https://www.rtsoft.com/graphics/logo.gif>. `src/ui/icons.qrc` embeds
it as `:/patchy/branding/rtsoft-mark.png`; `generate-branding.py` does not touch
it. It is a logo, not an interface icon: use it only to credit and link RTsoft.

Regenerate checked-in platform assets from the repository root:

```powershell
python -m pip install PySide6-Essentials==6.8.3
python scripts/dev/generate-branding.py
```

The script renders through Qt SVG, supersamples the small sizes, and writes the
Windows ICO, macOS ICNS with Retina sizes, Linux hicolor PNGs, and web PNGs.
Only the ICNS is inset, and the script adds that margin while rendering. Do not
add a margin to the SVGs; anything that wants breathing room (`SplashArtwork`,
the web loader) adds its own.
Builds consume the checked-in files and do not require Python Qt bindings.
The Windows installer reads its packaged ICO instead of redrawing a second logo.
Linux additionally installs the original SVG under hicolor/scalable/apps.

## macOS app icon

The script cuts `patchy-icon-ios-folded.svg` to a rounded square that fills the
middle 824 of a 1024 canvas, with 185.4 px circular corners and transparency
outside. It enlarges the artwork 1.13 times about the tile's center (`MAC_ART`),
so the P is about 70% of the tile's width. The P is 62% in the SVG, which the web
icons use unchanged, and 77% in the logo. Unlike the logo, the tile has no cut,
folded corner. Keep the tile a full rounded square, and do not add non-Retina 16
or 32 px entries to the ICNS.

The size comes from a comparison with Apple's own icons on macOS 27.0.1. In 15
Apple apps the longer side of the artwork was 59% to 80% of the tile, with a
median of 74% (approximate: a color-difference threshold found the artwork).
Clock, Notes and Stocks were left out because their artwork fills the tile. At
62% the P was smaller than most. At 78% (1.25 times) it looked crowded, because
it is a solid, nearly square shape.

Seen on macOS 27.0.1, by drawing the icon `NSWorkspace.icon(forFile:)` returns
for otherwise identical scratch bundles:

- The logo tile with its cut corner (the icon up to Patchy 1.45) was shrunk onto
  a gray rounded square in every check drawn at 96 px or more (48 points at 2x),
  but not at 64 px or less. An 824 px square tile was too (checked at 512 px).
- At 512 px, rounded 824, 860 and 1024 px tiles, an 824 px tile with continuous
  corners and a full 1024 px square all got no gray. macOS gave them its own
  corner shape, a thin bright edge and a shadow, which the ICNS does not contain.
- 824, 900 and 1024 px tiles were all drawn as the same 412 px tile in a 512 px
  picture, with the same size P. The tiles of 18 Apple apps were 412 px too. A
  larger tile in the ICNS gains nothing there.
- The shipped icon measured 412 x 412 px for the tile and 288 x 278 px for the P
  (69.9% x 67.5%), with equal gaps left and right, and above and below.
- PNG data in `icp4` and `icp5` (16 and 32 px) drew as colored noise at 16 and 32
  points at 1x. ARGB (`ic04`/`ic05`, which `iconutil` writes) and
  `is32`/`il32` entries drew correctly but on gray at those two sizes. With no
  such entries, 16 and 32 points at 1x were clean. `iconutil` reads `icp6` as
  48 px, so the 64 px picture is stored only as `ic12`.
- The shipped icon had no gray or noise at 16, 32, 48, 128, 256 and 512 points,
  at 1x and 2x.
  Drawing under a light or a dark `NSAppearance` gave the same picture. That
  does not cover the separate Dark, Clear and Tinted icon styles.

Not tested: the Dock, those icon styles, and macOS 12 to 26. The 824 px size and
the margin are unchanged from the icon up to 1.45; that older versions draw this
tile as it is stored is an assumption.

To check a new version, give each try a new path and bundle identifier (macOS
caches icons), pass absolute paths (a path macOS cannot find gets a blank
document icon), and include the previous icon as a control. An app rebuilt in
place kept its old icon, although the new ICNS was inside, until `touch` updated
the bundle folder's modification time.

The web build stages branding through `scripts/wasm/stage-branding.ps1`.
The shell declares an SVG favicon with an ICO fallback, a 180 px Apple touch
icon, and a manifest with 192/512 px icons. Every URL, including the manifest's
icon URLs, uses the deployment cache tag. The manifest launches in the browser;
it makes no offline support promise. Both production and beta upload lists
include every branding asset before publishing HTML.

Welcome and About share `SplashArtwork`, which renders the embedded SVG at the
display's pixel density. Their intro uses the SVG's existing element IDs for the
tile, letter, folds and paper patch. The patch turns around its left edge, then
a diagonal highlight crosses the finished icon inside its alpha mask. At rest
both widgets paint the ordinary application icon. The welcome header pairs it with the existing title
and tagline; About aligns it with the information column. The browser loader
uses a larger centered logo and the brand yellow for download progress.
