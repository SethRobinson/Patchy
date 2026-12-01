# Krita (.kra)

Read-only import of Krita's native documents (and `.krz`, the same container):
`src/formats/kra_document_io.{hpp,cpp}` (container, tree, pixels, build), `kra_tiles.cpp`
(LZF and the tile format), `kra_layers.cpp` (filters, fills, vector layers), `kra_odg.cpp`
(Krita 2 and 3 OpenDocument vector layers), `kra_internal.hpp`. Qt-free. Registry row
`patchy.formats.kra`, filter row "Krita Document"; the open path calls `kra::DocumentIo::read`
itself with the file's folder so file layers load ([file-formats.md](file-formats.md)).

## Clean-room rule

Krita has no published specification, and Krita and libkra are GPL. Everything here comes
from files Krita 5.3 writes (made by `scripts/dev/kra/make_kra_fixtures.py`, which drives
Krita through `kritarunner` and its Python scripting) and from openly licensed files found
online, unzipped and inspected as data. Never read, search or copy Krita's or libkra's
source, and never link or ship anything of Krita. Blend mode and filter behavior is measured
on Krita's own renders. Legal record: [patent-research-formats.md](patent-research-formats.md)
("Krita .kra read"); binding rule in [legal-licensing.md](legal-licensing.md).

## Container

- A zip. `mimetype` (stored, first, `application/x-krita`, so the text sits at byte 38),
  `maindoc.xml`, `documentinfo.xml`, `preview.png`, `mergedimage.png` (Krita's own render,
  8-bit; files from about 2013 and older have none), and a folder named after the image
  (`<IMAGE name>`; found by its `layers/` entries when the name does not match) holding
  `layers/`, `annotations/` (`icc`, `layerstyles.asl`, PSD resource blocks Krita keeps from
  an imported PSD, named `PSD Resource Block: <id>`) and `animation/`.
- Zip reading is the shared `formats::ZipEntryReader` (`zip_entry_reader.{hpp,cpp}`, also
  used by OpenRaster) with the OpenRaster limits ([ora.md](ora.md) "Limits"); every name
  read from the XML goes through `safe_zip_entry_path`. A pixel budget of 2^31 is taken from
  the tile counts in file order before anything decodes; past it the file is refused. A
  layer's decoded buffer (its tile bounds, or the canvas for a non-transparent default
  pixel, `grow_to_canvas`) is sized through `checked_buffer_bytes`
  ([psd-reader-hardening.md](psd-reader-hardening.md#decode-budget)): past it the layer opens
  empty, named "(too large)" in the unreadable-layers notice.
- `sniff` and `sniff_openable_image_format` look for `mimetypeapplication/x-krita` at byte 30.

## maindoc.xml

`<DOC><IMAGE width height x-res y-res colorspacename profile name>` with `<layers>`. The
first child is the uppermost, so every list reverses. Each `<layer>`: `name`, `uuid`,
`filename` (its entries under `layers/`), `nodetype`, `x`/`y` (offset added to the tile
positions), `opacity` (0..255), `visible`, `locked`, `compositeop`, `colorlabel`,
`colorspacename`, `channelflags`, `channellockflags`, `collapsed`, `selected`, `layerstyle`,
plus per-type ones below. `<masks>` holds a layer's masks; a group lists its masks among its
`<layers>`. Resolution is pixels per inch.

- Guides: `<guides><horizontalGuides|verticalGuides><item_N value>` in points: pixels =
  value x ppi / 72.
- Animation: `<animation><currentTime value>`; an animated layer has
  `keyframes="layerN.keyframes.xml"` (`<channel name="content"><keyframe time frame>` with an
  `<offset x y>`). The keyframe showing at the current time opens, with a notice.
- Channel flags: one character per channel in the color space's order, alpha last.
  `channelflags` with alpha `0` is Inherit Alpha; color `0`s are Patchy's channel
  restrictions (integer RGB is stored blue, green, red; float RGB red, green, blue).
  `channellockflags` with alpha `0` is the alpha lock (Lock Transparency); `locked="1"` is
  Lock All.
- Color labels in Krita's menu order: 1 blue, 2 green, 3 yellow, 4 orange, 5 brown (opens
  orange), 6 red, 7 purple, 8 gray. Krita has no match for Photoshop 2024's Seafoam, Indigo,
  Magenta or Fuchsia, so none maps to them.

## Tiles

A paint device file: text header lines `VERSION 2`, `TILEWIDTH 64`, `TILEHEIGHT 64`,
`PIXELSIZE n`, `DATA count`, then per tile a line `x,y,LZF,size` and `size` bytes: a flag
byte (1 LZF, 0 stored) and the tile's samples, planar by byte (every pixel's first byte,
then every second byte, ...). LZF is liblzf's stream format, decoded by
`detail::lzf_decompress`. The `.defaultpixel` entry fills everything no tile covers; a
non-transparent one (Krita's white "Background") makes the layer cover the canvas. A
layer's bounds are the union of its tiles.

Color spaces (`colorspacename`): `RGBA` (8-bit, stored blue, green, red, alpha), `RGBA16`,
`RGBAF16`, `RGBAF32` (red, green, blue, alpha), `GRAYA`, `GRAYAU16`, `GRAYAF16`,
`GRAYAF32`, `CMYK`/`CMYKA16` (ink amounts, 0 = no ink, then alpha), `LABA` (16-bit ICC Lab).
Masks and selections are one byte per pixel.

## Depth and color

- Integer samples whose profile has a linear tone curve (Krita's `-g10` profiles, the default
  for its 16-bit scripting documents) and float samples are linear light: they open in a
  32-bit document, where Patchy composites in linear light as Krita does. Otherwise 16-bit
  samples open at 16 bits, 8-bit at 8. With deep editing off everything opens at 8 bits.
  A profile is linear when it maps mid gray to more than 160 in sRGB.
- An RGB image profile that is not sRGB becomes the document's embedded profile; the open
  path converts it ([rgb-profiles.md](rgb-profiles.md)).
- Grayscale opens as RGB; CMYK converts through the layer's own profile
  (`CmykToRgbTransform`, the working profile when it has none); Lab through Little CMS.

## Mapping

- Paint layers: pixel layers. Groups: groups; `passthrough="1"` is Pass Through.
- Transparency masks: the layer mask (several multiply into one, with a notice). Selection,
  transform and colorize masks are left out with a notice.
- Inherit Alpha keeps a layer inside the alpha of everything below it in its stack. When the
  stack below is one clipping run it opens as a clipping mask; otherwise the layers below are
  grouped as "Inherit Alpha base" first, so the clip takes them all. Above an opaque
  full-canvas layer (white Background, or a painted layer opaque over the whole canvas) it
  changes nothing and opens unclipped; inside a pass-through group the stack below the group
  counts too. Patchy never clips a group, so an Inherit Alpha group is composited into one
  clipped pixel layer. A pass-through group at full opacity without masks whose bottom layer
  inherits alpha (Krita clips it to the layers below the group) opens as its layers in place.
- Filter layers (`adjustmentlayer`, compositeop `copy`) and filter masks: adjustment layers
  where one maps, with the selection as their mask; a filter mask becomes a clipped
  adjustment right above its layer (on a group: the group's top child). Sharpen, unsharp and
  gaussian blur, which have no adjustment, are drawn: a filter mask filters its layer's
  pixels within its selection, and a filter layer opens as a Normal pixel layer holding the
  layers below it, composited and filtered, with the filter layer's opacity and selection.
  See "Filters".
- Fill layers (`generatorlayer`): `color` becomes a fill layer with the selection as its
  mask. Both `#RRGGBB` strings and KoColor RGB/Gray XML keep their editable colors.
  A version-1 gradient generator with no parameters opens as an editable horizontal gradient
  from black to white across the document, with its selection as a mask. Configured
  gradients, pattern, screentone, multigrid, simplex noise and SeExpr open as empty
  layers with a notice (Krita stores no pixels for them).
- Vector layers: `layerN.shapelayer/content.svg` (Krita 4 and later), in points with a matching
  viewBox. The root is resized to the canvas in pixels and the SVG importer makes shape and text
  layers ([svg.md](svg.md)); one shape opens as that layer, several as a group, and so
  does one line whose markers (arrowheads) make it a folder. Text renders after
  the open like SVG text. Krita 2 and 3 wrote `layerN.shapelayer/content.xml` instead, an
  OpenDocument drawing (`kra_odg.cpp`, read only when there is no `content.svg`): its shapes become
  an SVG document in points for the same importer, its text boxes Patchy box text rendered after
  the open.
- Clone layers: a copy of the source layer's pixels at the clone's offset (`clonefromuuid`,
  else `clonefrom`). File layers: see [File layers](#file-layers).
- Layer styles: `annotations/layerstyles.asl` is Photoshop's ASL; each style's id is the
  `layerstyle` uuid. Read with `psd::read_asl`, patterns adopted into the document; the
  style's blending options give the layer's Fill and Blend If. Linked shadows and bevels keep
  their Global Light link. When the enabled linked effects on assigned styles agree, their
  saved angle sets the document light. Unused presets and unlinked effects have no vote.
  With no common angle, Patchy takes the retained PSD global angle (resource 1037) or 120
  degrees. The retained altitude (1049) defaults to 30 degrees. These resources are stored
  under `annotations/PSD Resource Block: <id>`. Krita's own render can differ from the
  Photoshop-style rendering of the same effects.

## File layers

A file layer opens as the PNG/JPEG at `source` (relative to the .kra, or absolute) as pixels;
without the file, or without the folder (registry reads), an empty layer and a notice.
A `source` on a network server loads only when the .kra was opened from that server or the
host is allowed ([smart-object-editing.md](smart-object-editing.md#network-links)): the
path is checked as written and after `lexically_normal`, and a refused one is never read.
`DocumentIo::read` takes the allowed list as a callback and returns the refused hosts; the
interactive open then asks once (`networkFileLayersPrompt`): Allow Server stores the hosts
and reloads, Not Now keeps the empty layers. Without the list the reader names the layers in a
notice. Device paths never load. Test: `kra_file_layer_on_a_network_server_needs_permission`.

## Blend modes

Krita's ids (`compositeop`) map to Patchy's: `normal`, `multiply`, `screen`, `overlay`,
`darken`, `lighten`, `dodge` (Color Dodge), `burn` (Color Burn), `hard_light`, `diff`,
`color`, `hue`, `saturation`, `luminize` (Luminosity), `add` and `linear_dodge` (Linear
Dodge), `xor` and `negation` (Paint.NET's formulas exactly), `grain_merge` and
`grain_extract` (GIMP's, within 0.5), and every id OpenRaster's table knows as
`krita:<id>` ([ora.md](ora.md)). Krita 5.3 accepts 125 ids; they were found by rendering
each candidate against the Normal fallback it uses for unknown ids.

Krita's own modes that Patchy has as modes of its own ([blend-modes.md](blend-modes.md#krita-modes),
`core/krita_blend_modes.cpp`), with s the layer and d the backdrop in 0..1, each checked on
Krita's render of all 65536 8-bit pairs:

| Krita id | Patchy mode | Formula | 8-bit match |
|---|---|---|---|
| `soft_light_svg` (menu "Soft Light") | Soft Light (SVG) | W3C: Photoshop's below s = 0.5; above, d + (2s - 1)(D - d), D = ((16d - 12)d + 4)d for d <= 0.25, else sqrt(d) | 1 pair off by 1 |
| `additive_subtractive` | Additive-Subtractive | abs(sqrt(d) - sqrt(s)) | 2 pairs off by 1 |
| `arc_tangent` | Arc Tangent | 2 atan(s/d)/pi; d = 0 gives 1, or 0 when s = 0 | exact |
| `geometric_mean` | Geometric Mean | sqrt(s d) | exact |
| `allanon` | Allanon | (s + d)/2; on bytes (s + d) x 127/255, floored | exact |
| `parallel` | Parallel | 2/(1/s + 1/d), 0 when either is 0; on bytes the reciprocals 65025/x rounded, the quotient floored | exact |
| `hard overlay` | Hard Overlay | 2sd below s = 0.5, else d/(2 - 2s); s = 1 gives 1 (0 over a black backdrop); floored | exact |
| `interpolation` | Interpolation | 0.5 - cos(pi s)/4 - cos(pi d)/4, 0 for two blacks | 86 pairs off by 1 |
| `easy dodge` | Easy Dodge | d^((1 - s) x 1.04), 1 at s = 1 | exact |

Like Paint.NET's and GIMP's modes they are 8 and 16-bit only: in a 32-bit document a layer
using one takes the nearest Photoshop mode (Soft Light for `soft_light_svg`) or Normal, with a
notice, and so do `xor`, `negation`, `reflect`, `glow` and the grain modes. Near modes, with a
notice: `reflect` and `glow` (Paint.NET's, within 11 levels), `luminosity_sai` (SAI's
Luminosity/Shine adds the layer times its alpha: Linear Dodge wherever the sum stays below
white). Unknown ids open as Normal with a notice. Krita's HSV, HSL, HSI and HSY hue,
saturation and color modes are not Python's colorsys formulas (measured), so GIMP's HSV
modes do not stand in for them.

## Filters

Settings are `.filterconfig` XML: `<params version><param name>value</param>`.

| Krita filter | Patchy |
|---|---|
| `invert` | Invert |
| `levels` | Editable Levels from `lightness` ("black;white;gamma;outblack;outwhite", 0..1) or the 0..255 keys of version 1. The imported lightness adjustment carries Luminosity for PSD interchange. Patchy's adjustment renderer applies RGB Levels. |
| `perchannel` | Curves. Krita 5 stores 8 curves for RGB: composite, red, green, blue, alpha, hue, saturation, lightness (measured); the last four have no Curves twin. Older files' first curve goes to the composite |
| `hsvadjustment` | Hue/Saturation (approximate) |
| `desaturate` | type 0 (lightness) Hue/Saturation -100; types 1 to 3 (BT.709, BT.601, average) a monochrome Channel Mixer; 4 and 5 (min, max) approximate |
| `colorbalance` | Color Balance (approximate). The second slider (`magenta_blue`, Krita 4 `magenta_green`) moves green; the third (`yellow_green`, Krita 4 `yellow_blue`) moves blue the other way round |
| `threshold` | Threshold (approximate) |
| `posterize` | Posterize with steps + 1 levels (approximate) |

Drawn by Patchy (premultiplied, edges clamped, at the document depth in its own domain),
measured on impulse renders: `sharpen` is the 3 x 3 kernel 1/3 [0 -2 0; -2 11 -2; 0 -2 0];
`gaussian blur` uses sigma = 0.3 x radius + 0.3, truncated at the radius; `unsharp` adds
`amount` x (pixel - that gaussian of `halfSize`) where the difference passes `threshold`, on
lightness only when `lightnessOnly` (the default).

`pixelize` averages rectangular cells anchored at the document origin. The saved
`pixelWidth` and `pixelHeight` set the cell dimensions. Each color contributes in
proportion to its alpha. A filter mask applies to its layer's pixels and a filter layer
opens as a filtered copy of the layers below. Both keep the saved selection. The
10 by 10 cells in Krita's filter-layer and filter-mask fixtures match its exported
pixels. Box blur, noise, emboss and gradient map remain unsupported.
[Krita Pixelize](https://docs.krita.org/en/reference_manual/filters/artistic.html#pixelize).

## Fixtures and corpus

`scripts/dev/kra/make_kra_fixtures.py [out_dir] [names]` writes `local-test-fixtures/kra/`:
structure at 8/16/half/float bits, grayscale, CMYK, one tile per blend mode, masks, filter
layers and masks, filter settings, curves, channel flags, fill layers, clone and file layers,
vector shapes and text, guides and resolution, a ClayRGB profile, a 3000 x 2000 canvas, and
Krita's saves of Patchy's own layer-style PSDs (`psd-*`). `<name>.png` is Krita's
`mergedimage.png`: its command-line export renders fill and text layers blank and waits on a
question for file layers. Mode tables (`table-*`, a mode's whole function over gray levels)
go elsewhere and are analysis data.

The corpus (`local-test-fixtures/kra-corpus/`, sources and licences in its README.txt, not
committed): 65 files under CC0, CC-BY, CC-BY-SA, MIT and Apache licences from
Pepper&Carrot, GDQuest, OpenGameArt and GitHub, Krita 2.x to 6.1.

## Measured differences

8-bit units on premultiplied RGBA, mean and worst pixel, October 25, 2026 (Krita 5.3.2.1).
Against Krita's merged image unless noted.

- Structure at 8, 16, half and float bits, grayscale, masks, channel flags, clone and file
  layers, guides, the ClayRGB profile, the 3000 x 2000 canvas: mean 0.06 or less, worst 1.
  The web build opens the linear-light 16-bit and float fixtures at 16 bits, where overlaps
  blend in gamma space (`gray-u16` mean 2.2, worst 22); the test reports those, unbounded.
- CMYK: mean 4.1, worst 91. Krita blends in CMYK, Patchy in RGB after converting each layer.
- Layer styles (`psd-*`, against Patchy's render of the source PSD): 0.00 for drop and inner
  shadows, glows, bevels, satin, pattern overlay and strokes; gradient overlay
  0.79, inner glow range 0.46, interior/exterior blending 0.90 (worst 155); Krita's own
  linked-shadow fixture uses its saved 30-degree direction while its retained PSD resource
  still says 90. Against Krita, mean 0.46 and worst 13. Separately, its
  re-save loses gradient midpoints (`4a-roundtrip`, 18.9) and changes a shape-burst stroke
  (5.0). Against Krita's render they differ by up to 16: Krita draws effects its own way.
- Blend modes (`modes.kra`, one 24 x 24 tile per id): every mapped mode within 0.3 per tile
  (Hard Mix 1.9 and Vivid Light 0.55 from pixels on a threshold); Krita's own modes and the
  grain modes 0.02 to 0.64; 38 of the 126 tiles within 0.5, whole-sheet mean 40.8 (44.5 before
  the Krita modes). About 90 other Krita ids still open as Normal.
- Filters: invert, the four RGB curves and the BT.709, BT.601 and average desaturations
  exact or within 0.6; Hue/Saturation in HSL 1.7; Krita's other HSV models 16 to 67;
  color balance 16 to 18; posterize 13 (Krita rounds to `steps` intervals, Photoshop floors
  to levels); lightness Levels 11 to 15 (Krita adjusts CIE `L*` while preserving `a*` and `b*`).
- Vector layers: shapes match; in the app (text rendered) the vector fixture's mean is 5.6:
  glyphs rasterize differently and the SVG importer blends a linear gradient lighter than
  Krita.
- Corpus (65 files, all open; 60 carry a merged image): 31 identical, 23 more within a mean of
  0.25 (the old OpenDocument vector pages 0.18 and 0.19 among them); GDQuest's kraken 1.04 (older curves and color balance); Pepper&Carrot's
  2025 painting 0.63 (Luminosity/Shine, color balance); three files whose text
  renders only in the app (core sweep: 1.1 to 6.9); the OpenGameArt ovenbird nest 9.4.
  In the nest, the visible Levels mask on a group sets input white to 164/255. Patchy
  differs perceptually on 21.90% of pixels. Applying the saved Levels settings to CIE L*
  alone in D50 Lab, using Patchy's export with that mask disabled as input, reproduces
  Krita's merged image with no pixels beyond Testy's 6/255 tolerance. The paint layers
  and clipping already supply the colors the source adjustment needs.

## Tests

Core (`tests/core/kra_tests.cpp`, filter `kra_`): LZF, a synthetic file built in the test
(tree, offsets, BGRA order, stored and LZF tiles, masks, guides, Inherit Alpha, locks,
labels), sniffing and the registry, the Unicode path with a file layer beside the file,
hostile and damaged input, the Krita fixtures against Krita's merged image (and `psd-*`
against Patchy's render of the source PSD) with the limits above, and the corpus sweep,
which runs only with `PATCHY_KRA_CORPUS=1` and `PATCHY_TEST_TIMEOUT_SECONDS=0` (about seven
minutes). UI (`tests/ui/kra_ui_tests.cpp`, filter `ui_kra_`): a .kra under a Unicode name
opens with vector shapes, rendered text and a file layer, and by content under another
name; the vector fixture in the app against Krita. Both write Patchy's renders to
`test-artifacts/kra*/`.
