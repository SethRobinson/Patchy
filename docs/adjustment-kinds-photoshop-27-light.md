# Photoshop 27 Light adjustment (GitHub issue 894)

Format and measurement record for Light, the adjustment Photoshop 27.10 (2026) put in place of Brightness/Contrast: Exposure, Contrast, Highlights, Shadows, Whites and Blacks in one layer. Patchy does not apply it: a Light layer opens as the `light` placeholder ([adjustment-kinds.md](adjustment-kinds.md#placeholders)). Measured on Photoshop 2027 (28.0) over COM on January 2, 2027 ([photoshop-com.md](photoshop-com.md)); every capture is a local fixture, never committed. Patents: [patent-research-adjustments-light.md](patent-research-adjustments-light.md), binding lines in [legal-constraints.md](legal-constraints.md#adjustment-layers).

## Storage

Light has no block of its own. It is the Brightness/Contrast layer (Action Manager class `BrgC`, `LayerKind.BRIGHTNESSCONTRAST`, default name "Light 1") with a version selector, `brightnessMode`:

| `brightnessMode` (enum `brightnessModeType`) | Photoshop's name | `brit` | `CgEd` |
|---|---|---|---|
| `brightnessModeLight` | Latest | 8 zero bytes | 13 items, 352 bytes |
| `brightnessModeModern` | Legacy (pre-2026) | 8 zero bytes | 8 items, 200 bytes |
| `brightnessModeLegacy` | Legacy (pre-2007) | the values, as always | 8 items, 200 bytes, `useLegacy` true |

- `CgEd` is u32 16, an empty Unicode name, class `null`, the item count and the items, padded to four bytes. Light writes all 13 items whatever their values, in this order: `Vrsn` long 1, `brightnessExposure` **double**, `Brgh` long 0, `Cntr` long, `brightnessWhites`, `brightnessBlacks`, `brightnessHighlights`, `brightnessShadows` longs, `means` long 127, `Lab ` bool false, `brightnessMode`, `useLegacy` bool false, `Auto` bool false. There is no second block and no marker outside the descriptor.
- `Cntr` is Light's own Contrast, and `Brgh` is always 0. A reader that looks only at `Brgh`, `Cntr` and `useLegacy` therefore takes a Light layer for a pre-2026 Brightness/Contrast layer with Brightness 0 and that Contrast, which is a different curve (Contrast 60 on a photograph: 6.7 levels off on average). Check `brightnessMode` first.
- Defaults are all 0, and the default layer leaves the picture unchanged. Exposure runs -5 to +5 stops and is rounded to float32 (0.35 is stored as 0.3499999940395355); the other five run -100 to 100. Photoshop clamps larger values when they are set.
- The older modes made without the selector keep their older bytes: 7 items without `brightnessMode`, or `brit` alone for pre-2007. Both forms are in files Photoshop 27 writes.
- Modes: 8 and 16-bit RGB only. In Grayscale, CMYK, Lab and 32-bit RGB a new layer is `brightnessModeModern`, and a Light request there silently becomes one that keeps only Contrast. A Light block put into a Grayscale, CMYK or Lab file (what Patchy's own mode conversion leaves) opens in Photoshop the same way.

## In Patchy

The reader sets the placeholder kind `light` when `photoshop_brightness_contrast_block_is_light` finds `brightnessMode` = `brightnessModeLight`, in either block order, before `CgEd`, `brit` or an old private `plAD` block can become settings. The Layers panel draws the kind's symbol and its tooltip lists the six stored values (`psd::adjustment_placeholder_values`, whose values are doubles for Exposure's sake), the import notice covers it, and `brit` and `CgEd` are written back byte for byte, also after a rename, an opacity change or a mask. Layers in the two older modes stay Brightness/Contrast layers, read, rendered and written as before the mode key existed; an edit of one writes the 7-item descriptor, which Photoshop 2027 reads as the same mode through `useLegacy`.

Photoshop 28.0 opens Patchy's resaves (untouched, and renamed at opacity 50; 8 and 16-bit RGB) without a prompt and reports the same mode and the same values for every layer. Its render of each of the ten layers in an untouched 8-bit resave is identical to its render of the original. The 16-bit renders were not compared.

Tests: `psd_light_opens_as_named_placeholder_and_round_trips`, `ui_adjustment_placeholders_name_their_kind_in_layers_panel`.

## What Photoshop renders

Probes as in [adjustment-kinds-photoshop-27.md](adjustment-kinds-photoshop-27.md#what-photoshop-renders) (4,352 colors with a shuffled second copy, 4,096 random colors, a 512 x 256 photograph, a 512 px picture with its 256 px crop), plus a gray field beside a black or white border, a 64 to 192 step, and 24 pictures that carry the same gray ramp over different fills. "Steps" are 8-bit levels.

| Slider | Depends on | How it treats color |
|---|---|---|
| Exposure | the pixel alone | one tone curve, hue kept |
| Contrast | the pixel and one average of the whole picture | one tone curve, hue kept |
| Whites, above 0 | the pixel and the picture's brightest values | one tone curve, hue kept |
| Whites, below 0 | the pixel alone | an exposure gain chosen by luminance |
| Blacks, above 0 | the pixel alone | an exposure gain chosen by luminance |
| Blacks, below 0 | the pixel and the picture's darkest values | one tone curve, hue kept |
| Highlights, Shadows | the neighborhood, the whole picture and the picture's size in pixels | an exposure gain chosen by local luminance |

- **"One tone curve, hue kept"** is the form of Temperature and Tint's `keep_hue`: in linear ProPhoto RGB, the curve on the largest and smallest channel, the middle one at the same fraction between them. With the curve read off each capture's own gray ramp, the 4,352 colors come out within mean 0.4 to 2.7 (Exposure at 12 settings 0.4 to 2.3); the same curve per channel in sRGB gives 2 to 23, per channel in ProPhoto 1 to 7.
- **"An exposure gain chosen by luminance"**: the color's exposure values (`keep_hue` through the tone curve) times one factor that depends on (R + 2G + B) / 4 of them. Free fits of the weights land at 0.23 to 0.26, 0.49 to 0.54 and 0.22 to 0.25. Mean error 0.6 to 1.1 on the color probe, where one tone curve gives 5 to 11.
- **Exposure** is a multiplication of exposure values by 2^stops between a tone curve undone and redone: settings compose (+1 then +2 is +3 within 2 levels on grays). White stays white down to -1 (250 becomes 236 there, 255 stays 255) and falls to 198 at -2, so the curve is very steep at white. It is a raw converter's exposure, not the Exposure adjustment: Patchy's Exposure at the same stops is 10 levels off on average on the photograph and 18 on random colors.
- **Contrast** turns about the picture's average of log exposure (the same tone curve, floor near 2^-14): on 24 pictures that all hold a full gray ramp, flat, two-tone and most colored fills with the same average give the same curve within 1 to 4 levels (one blue fill 7), and position does not matter. Gray 128 at Contrast +100 is 152 over a fill of 16, 114 over 128 and 96 over 240. The brightest pixels count too: in pictures without the ramp, gray 128 at +100 is 135 as a flat field and 160 beside a white border.
- **Whites above 0** rescale toward the brightest part of the picture, near its top 1 %: with at least 1 % of the pixels at 200 and the rest at 128, +100 sends 128 to 255; with 0.5 % it gives 168, and 151 with nothing there. The exact statistic was not found.
- **Blacks below 0** gave one curve for all 24 ramp pictures (gray 128 at -100 is 91) and others without the ramp: 29 as a flat field or beside a black border, 0 beside a white one. The exact statistic was not found.
- **Highlights and Shadows** follow edges: beside a black border, Highlights -100 takes gray 128 to 85 at the edge, 73 from 4 px on and 76 from about 260 px on. A flat picture does not change at all.
- **Their strength and reach follow the picture's size**: one photograph scaled to 1,024, 2,048 and 4,096 px gives the same result at the same relative places (mean change at 50 within 2 %), so the reach is a share of the picture, not a number of pixels. Small pictures differ: at 256 and 512 px the same photograph changes by 0.7 to 1.5 times as much, and a 512 px test picture doubled to 1,024 px changes about three times as much at 100. Fit Highlights and Shadows on pictures of 1,024 px and up.
- **Order**, from 40 two-slider captures on the gray ramp, 37 of them rebuilt from the single captures within 2 levels: Highlights and Shadows first, then Exposure above 0, Whites, Blacks, Exposure below 0, and Contrast last. Highlights with Shadows rebuilds in neither order (2.5 to 14 levels off), so the two are one step on the unadjusted picture. Exposure +1 with Whites +50 does not rebuild either (1.3 and 3.5), which fits a Whites statistic read after Exposure.
- Photoshop's 16-bit output was not measured.

## Trial fits

Made outside the product, to size the work. Errors are 8-bit steps on pictures not used for the fit (mean, 99th percentile, largest).

| Slider | Photograph | Random colors | Left to do |
|---|---|---|---|
| Exposure, 10 settings from -4 to +4 | 0.39, 3, 14 | 1.43, 16, 54 | nothing structural |
| Whites -25, -50, -100 | 0.2, 1, 4 | 0.5 to 0.7, 8, 51 | a curve family over the slider |
| Blacks +25, +50, +100 | 0.2, 1, 2 | 0.5 to 1.1, 8, 21 | a curve family over the slider |
| Contrast -100, -50, 50, 100, curve of another picture | 0.3 to 0.6, 2, 3 | 2.1 to 4.4, 47, 86 | the average, and a family over it |
| Blacks -50, -100, curve of another picture | 0.5, 3, 10 | 0.8 to 1.9, 31, 71 | the statistic |
| Whites +50, +100, curve of another picture | 2.1 and 8.3, 15, 16 | 2.5 and 8.3, 65, 98 | the statistic |
| Highlights, Shadows at 50, best pixel-only curve for that very picture | 0.7 to 0.8, 5, 23 | not tried | the spatial mask, the size rule |
| Highlights, Shadows at 100, same | 1.4 to 1.6, 10, 45 | not tried | the same |

Exposure was fitted on the 256 grays only, as two bell curves (one per direction, 16 values each) with a slope of 0.961 above 0 and 1.187 below. The Contrast, Whites above 0 and Blacks below 0 rows use the color probe's own curves, so their errors on random colors include that picture's different statistics.

**What a build needs.** No Patchy adjustment layer reads anything but its own pixel. Contrast, Whites above 0 and Blacks below 0 need a statistic of the composite below the layer, cached and recomputed when that composite changes, and identical for tiles, exports and the full picture. Highlights and Shadows also need neighboring pixels, so a dirty rectangle grows by their reach. A layer that uses a slider Patchy cannot draw has to stay a placeholder, since drawing the rest shows a wrong picture.

Probes, captures and scripts: `local-test-fixtures/light-probe/` (machine-local, README.txt there).
