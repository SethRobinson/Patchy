# Brightness/Contrast's Light version (GitHub issue 894)

Light is the adjustment Photoshop 27.10 (2026) put in place of Brightness/Contrast: Exposure, Contrast, Highlights, Shadows, Whites and Blacks in one layer. In Patchy it is the third version of Brightness/Contrast. This page holds its format, the model Patchy draws it with, how the canvas keeps up with it, and the measurements behind the model, made on Photoshop 2027 (28.0) over COM on January 2, 2027 ([photoshop-com.md](photoshop-com.md)); every capture is a local fixture, never committed. Binding limits: [legal-constraints-adjustments.md](legal-constraints-adjustments.md#adjustment-layers); claims read: [patent-research-adjustments-light.md](patent-research-adjustments-light.md). Read both before changing the model.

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
- Modes: 8 and 16-bit RGB only. In Grayscale, CMYK, Lab and 32-bit RGB a new layer is `brightnessModeModern`, and a Light request there silently becomes one that keeps only Contrast. A Light block put into a Grayscale, CMYK or Lab file (what Patchy's own mode conversion leaves) opens in Photoshop the same way, without a prompt. So does a Light layer Patchy keeps in a 32-bit file: Photoshop shows it as pre-2026 with its Contrast.

## In Patchy

- **Settings.** `BrightnessContrastAdjustment::light` is an optional `LightAdjustment` (exposure in hundredths of a stop, five sliders of -100 to 100); with it set, the layer is Light and `brightness`, `contrast` and `use_legacy` mean nothing. Layer metadata keeps it in an entry of its own, `patchy.adjustment.brightness_contrast.light` (six integers), so files and layers of the two older versions are byte for byte what they were.
- **Dialog** (`request_brightness_contrast_settings`, used by the layer, by its editing and by Image > Adjustments > Brightness/Contrast). A Version list, `brightnessContrastVersionCombo`, offers Light (Photoshop 2027), Pre-2026 and Pre-2007 and shows the sliders of the one chosen. New layers start at Pre-2026. Light's values and the older versions' values are kept apart while the dialog is open: leaving a version and coming back finds its sliders as they were. Pre-2026 and Pre-2007 share Brightness and Contrast, clamped into the range of the one that comes in. OK stores the chosen version only. Vibrance keeps its own Use Legacy box.
- **Depth and mode.** Light exists in 8 and 16-bit RGB only (`document_draws_light`). A 32-bit document does not offer it. A Light layer in one (converting the document leaves it in place, with a status message) keeps its settings, changes nothing, says so in its dialog, and works again once the document is back at 8 or 16 bits.
- **PSD.** `parse_photoshop_light_adjustment` reads the block, in either block order, before `CgEd`, `brit` or an old private `plAD` block can become settings. An unedited block is written back byte for byte, also after a rename, an opacity change, a mask, or OK without a change; an edited or new layer writes Photoshop's 13 items beside the zero `brit`. Exposure typed in Photoshop with more than two decimals shows as the nearest hundredth until the layer is edited. A block with a key Patchy does not know, and any Light block in a Grayscale, CMYK or Lab file (where Photoshop itself has no Light), opens as the kept `light` placeholder ([adjustment-kinds.md](adjustment-kinds.md#placeholders)). A Smart Filter that names Light still fails closed.
- **Not offered by**: scripting, MCP and the catalog filter `patchy.filters.brightness_contrast`, which none of the older versions' dialogs change.

## How Patchy draws it

`src/core/light_adjustment.hpp` (`LightPicture`, `LightTransfer`), numbers in `light_adjustment_tables.hpp`, all of them Patchy's own fits to Photoshop's output.

1. A pixel goes to linear ProPhoto RGB and, by a tone curve, to the log of scene exposure. Only its largest and smallest channel move; the middle one keeps its fraction between them in linear light. A gain is the same number added to both.
2. Stages in Photoshop's order: Highlights and Shadows (one step), Exposure above 0, Whites, Blacks, Exposure below 0, Contrast. Neighboring curve stages are folded into one table.
3. **Exposure**: log exposure plus stops times ln 2, between a tone curve undone and redone. One curve serves lifts and cuts to one stop, a second one cuts from two stops, blended between.
4. **Whites above 0, Blacks below 0**: families of curves aligned at their clip point. The clip point follows two percentiles of the picture's sRGB luma (1 and 99 % for Whites, 0.1 and 99 % for Blacks) read as the ends of an even ramp. Whites work 29 % weaker in a picture whose lightest tones are already clipped.
5. **Whites below 0, Blacks above 0**: a gain chosen by the pixel's luminance, channels weighed 1:2:1. They read no picture.
6. **Contrast**: a shift by the distance from a pivot. The pivot follows the picture's key, where its mean sits between its darkest and lightest tones (after Reinhard et al., 2002). Near white (from gray 200, fully from 235) Photoshop's curve hardly depends on the picture: there the room left below white grows or shrinks by a measured share, and white stays white.
7. **Highlights and Shadows**: one gain chosen by the mask at that pixel, both sliders on the unadjusted picture. The mask is the log luminance (.30/.59/.11) through a guided filter with itself as the guide (He, Sun and Tang, ECCV 2010), at one scale: radius 3 % of the picture's longer side, epsilon 0.5. The knees and strengths of the two gain curves follow the picture's tones, counted once by area and once by edge (the step of tone to the neighboring cells), because shuffling the blocks of a picture changes what Photoshop does to it. Both sliders together weaken each other when they pull apart and strengthen each other when they pull the same way.

**The picture** is at most 256 cells along the longer side, each the average of at most 49 evenly spaced pixels, summed in integers: order, strips and threads cannot change it. It holds the percentiles, the key, the edge counts and the mask's line coefficients, none of which depend on a slider, so one picture serves a whole slider drag. Each pixel reads the coefficients bilinearly and applies them to its own luminance. That is why the mask follows edges finer than a cell.

**How close to Photoshop.** Mean difference in 8-bit levels over eight photographs not used for the fit (the worst photograph, the average 99th percentile, and how much Photoshop changes them):

| Setting | Mean | Worst | 99 % | Change |
|---|---|---|---|---|
| Exposure -1.5 | 0.5 | 0.8 | 4 | 45 |
| Exposure +1.5 | 1.2 | 2.8 | 10 | 52 |
| Contrast -50 | 1.7 | 3.2 | 6 | 8 |
| Contrast +50 | 1.5 | 2.6 | 7 | 8 |
| Contrast +100 | 2.2 | 4.9 | 12 | 16 |
| Whites -50 | 0.2 | 0.5 | 2 | 5 |
| Whites +50 | 0.7 | 1.6 | 5 | 12 |
| Whites +100 | 2.8 | 6.4 | 24 | 58 |
| Blacks -100 | 0.9 | 2.4 | 10 | 29 |
| Blacks -50 | 0.5 | 1.0 | 5 | 8 |
| Blacks +50 | 0.2 | 0.6 | 2 | 7 |
| Highlights -100 | 3.2 | 5.9 | 21 | 11 |
| Highlights -50 | 1.7 | 2.9 | 11 | 6 |
| Highlights +50 | 1.8 | 3.1 | 11 | 6 |
| Shadows -50 | 0.9 | 1.2 | 4 | 4 |
| Shadows +50 | 1.1 | 1.4 | 5 | 5 |
| Shadows +100 | 2.4 | 3.4 | 10 | 11 |
| Highlights -100 with Shadows +100 | 4.0 | 5.0 | 20 | 12 |
| -0.5, -30, 30, -30, -40, 40 | 1.4 | 2.4 | 7 | 13 |
| 0.7, 20, -60, 40, 15, -10 | 2.9 | 3.4 | 14 | 23 |

The last two rows set all six: exposure, contrast, highlights, shadows, whites, blacks. Highlights and Shadows are right in kind and place but not equal: their strength is predicted from the picture, and a hard edge against a bright area can be far off (largest 164 levels at Highlights -100). A chart of random colors is further off at Whites +100 (mean 10) and Contrast +100 (4). Flat drawings of two or three tones react more strongly in Photoshop: at Whites +100 it lifts even a dark half to near white, Patchy does not. Photoshop 2027 opens the files Patchy writes (8 and 16 bits; untouched, edited and new layers) without a prompt and shows the same six values. On those files, four pictures with two to three settings each, its render is 2.1 to 3.6 levels from Patchy's on average, and 5.1 (99 % within 48) at the strongest one (-0.5, 30, -80, 60, 25, 15). `tools/` beside the captures in `local-test-fixtures/light-probe/` reruns the comparison.

## Rendering

`src/render/light_render.*`. Most adjustment layers read their own pixel; this one and [Clarity](adjustment-kinds-photoshop-27-clarity.md#rendering) read the composite below them, through the same pictures.

- `light_pictures(document)` makes the pictures, `light_picture_state(document)` names the state they come from without making them. A picture is kept by the ids and render revisions of everything below its layer (24 kept), so a change above it or of its own sliders never asks for a new one. Settings that read nothing (`light_reads_picture`) ask for none.
- `make_picture` runs the compositor in up to 16 strips cut by the picture's size, never by the thread count, and stops at the layer: `capture_light_picture` reads the samples from the target. In a group it reads what that layer would have drawn on (an isolated group's own content); inside a clipping group, the clipped content. `LightCapturePause` keeps passes that are not the picture (a styled group's silhouette) out of it. Two stacked layers work from the bottom up: the upper picture contains the lower layer's result.
- `ScopedRenderDocument` tells the compositor which document it renders; every entry point that flattens one sets it. Code that renders layers through a scratch document holds the source's pictures first (`hold_light_pictures`): merging, Copy Merged, reduced previews, the sharp vector view.
- The canvas: a change below a Light layer can alter every pixel above. While a stroke or a drag runs, the frame on screen keeps the pictures it was made with (`frame_light_pictures_`), so patches fit the frame around them and cost what they cost under any adjustment. When it ends, `settle_frame_light` renders the frame again if `light_picture_state` changed, in the background on a large canvas; `render_settled()` is false until then. Nothing of this runs for a document without a Light layer beyond one walk over the layer list per change.
- The transfer has its own per-pixel path (no LUT), which in 8 bits costs about three times as much as an adjustment that runs from one.
- Timings (`patchy_perf_tests light`, 6000 x 4000, i7-12700KF, 8 / 16-bit): a full render takes 224 / 354 ms with the layer, 98 / 348 ms with Pre-2026 and 37 / 192 ms with no adjustment. A brush move below it costs what it does without it (median 0.9 ms at 40 px, 5 ms at 300 px in 8-bit); the longest was 24 ms against 6. The frame has settled 0.53 / 0.85 s after the stroke ends, without blocking. A slider step shows after 0.24 / 0.38 s. Strokes in a document without a Light layer (`brushstroke`, three alternating runs beside the build before it) take the same time.
- Exports, thumbnails and animation frames flatten a document and need nothing of their own. Style-mask caches of a group name the pictures inside it (`StyleMaskCacheKey::light_pictures`).

Tests: `light_` (core) and `ui_light_`, `psd_light_opens_as_editable_layer_and_round_trips`, `ui_vector_preview_light_matches_the_document`. `light_sliders_match_photoshop` pins Photoshop's 16-bit values at 24 points of a picture the test draws itself; a change of the model that moves it further away fails. `light_photoshop_files_resave_if_available` writes the files for a check in Photoshop from `local-test-fixtures/light-psd`. `patchy_perf_tests light` times strokes below the layer and its sliders.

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
- **Whites above 0** rescale toward the brightest part of the picture, near its top 1 %: with at least 1 % of the pixels at 200 and the rest at 128, +100 sends 128 to 255; with 0.5 % it gives 168, and 151 with nothing there. Percentiles of plain sRGB luma fit the captures best of the measures tried.
- **Blacks below 0** gave one curve for all 24 ramp pictures (gray 128 at -100 is 91) and others without the ramp: 29 as a flat field or beside a black border, 0 beside a white one.
- **Highlights and Shadows** follow edges: beside a black border, Highlights -100 takes gray 128 to 85 at the edge, 73 from 4 px on and 76 from about 260 px on. A flat picture does not change at all.
- **Their strength and reach follow the picture's size**: one photograph scaled to 1,024, 2,048 and 4,096 px gives the same result at the same relative places (mean change at 50 within 2 %), so the reach is a share of the picture, not a number of pixels. What a smaller copy changes comes with the detail it lost: the strength follows the edges in the picture, not its size. Fit Highlights and Shadows on pictures of 1,024 px and up.
- **Order**, from 40 two-slider captures on the gray ramp, 37 of them rebuilt from the single captures within 2 levels: Highlights and Shadows first, then Exposure above 0, Whites, Blacks, Exposure below 0, and Contrast last. Highlights with Shadows rebuilds in neither order (2.5 to 14 levels off), so the two are one step on the unadjusted picture. Exposure +1 with Whites +50 does not rebuild either (1.3 and 3.5), which fits a Whites statistic read after Exposure.
- The fits use 16-bit captures.
- A free fit of the mask's channel weights lands at .296/.593/.108, the exposure luminance; the weights of the two gain stages above are different ones.

Probes, captures and scripts: `local-test-fixtures/light-probe/` (machine-local, README.txt there).
