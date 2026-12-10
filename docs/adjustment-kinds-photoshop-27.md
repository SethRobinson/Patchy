# Photoshop 27 adjustment layers (GitHub issue 802)

Format and measurement record for the adjustment layers Photoshop 27.x (2026) added: Color and Vibrance (Vibrance with Temperature, Tint and a newer algorithm), Clarity and Dehaze, and Grain. Patchy applies Temperature and Tint, on a legacy Vibrance block and on a newer-algorithm one that leaves Vibrance and Saturation at 0; the newer Vibrance algorithm itself, Clarity and Dehaze, and Grain open as placeholders ([adjustment-kinds.md](adjustment-kinds.md#placeholders)). Measured on Photoshop 2027 (28.0) over COM on December 10, 2026 ([photoshop-com.md](photoshop-com.md)); every capture is a local fixture, never committed. Patents: [patent-research-adjustments-photoshop-27.md](patent-research-adjustments-photoshop-27.md), binding lines in [legal-constraints.md](legal-constraints.md#adjustment-layers).

## Storage

Each is one layer additional-info block holding a version 16 descriptor (u32 16, an empty Unicode name, class `null`, the item count, the items), padded to four bytes. A key at its default is left out. There is no second block and no fallback block; the layer record is the usual adjustment record (empty rect, `lnsr` = `cont`).

| Photoshop's layer name | Block | Action Manager class | Keys (all `long`) | New-layer block |
|---|---|---|---|---|
| Color and vibrance | `vibA` | `vibrance` | `vibrance`, `Strt` (charID, Saturation), `temperature`, `tint`, plus `useLegacy` (`bool`) | `useLegacy false`, 40 bytes |
| Clarity and dehaze | `clrd` | `clarity` | `clarity`, `dehaze` | empty descriptor, 24 bytes |
| Grain | `grnA` | `grainAdjustment` | `grainAmount` (default 0), `grainSize` (25), `grainRoughness` (50), `grainSeed` (0) | empty descriptor, 24 bytes |

- `vibA`: `useLegacy true` is never written (a missing key means legacy); `useLegacy false` selects the newer Vibrance and Saturation. `temperature` and `tint` are independent of it: a block with them and no `useLegacy` renders legacy Vibrance with Temperature and Tint, and Temperature 50 renders the same bytes with and without `useLegacy false` on the color probe (on a photograph, Temperature -40 and Tint 50 each differ in 5 of 393,216 values, by one level). A new layer with nothing set (`useLegacy false` alone) leaves the picture unchanged. Key order as written: `temperature`, `tint`, `useLegacy`, `vibrance`, `Strt`. `tint` is a four-character key stored in the long form (length 4), not as a charID.
- `grnA`: when Amount is not 0 and no seed is given, Photoshop assigns one (a 32-bit signed value; consecutive new layers got consecutive numbers). A seed of 0 with a non-zero Amount is replaced the same way. Key order: `grainAmount`, `grainSize`, `grainRoughness`, `grainSeed`.
- Values set over Action Manager are stored as given, with no clamp. Rendering clamps Temperature, Grain Amount and Grain Size at 100; Vibrance, Clarity and Dehaze at 200 render differently from 100. The dialog ranges were not read.
- Photoshop's DOM has no `LayerKind` for the two new kinds: `layer.kind` throws "Internal error" on them, which stops `scripts\dev\photoshop-open-check.ps1 -InventoryDir` (the check without the inventory works).
- 32 bits per channel: Photoshop refuses to make a Color and Vibrance layer in a 32-bit document ("that content type is not supported for this color mode"), and converting a document to 32 bits without merging drops the layer and leaves the pixels unadjusted.

## In Patchy

A `vibA` block whose keys are `vibrance`, `Strt`, `temperature`, `tint` and at most `useLegacy true` is a real Vibrance layer applying all four sliders (`parse_photoshop_vibrance_adjustment`); an unedited block is written back byte for byte, and an edit writes the bytes Photoshop writes for the same values (`photoshop_vibrance_payload`: the non-zero keys in Photoshop's order, so a layer without Temperature and Tint writes what it always wrote).

**The newer-algorithm mark.** Photoshop 27 gives every new Color and Vibrance layer `useLegacy false`. Patchy does not have that Vibrance and Saturation algorithm, but with both at 0 it changes nothing, so a block with `useLegacy false` and no `vibrance` or `Strt` (or both 0) is a real Vibrance layer too: Temperature and Tint apply as on a legacy block, and `VibranceAdjustment::newer_algorithm_mark` remembers the key (a fifth metadata value). The file keeps the mark: untouched, the block is written back byte for byte; an edit of Temperature or Tint alone writes `temperature`, `tint`, `useLegacy false`, the bytes Photoshop writes for those values. Setting Vibrance or Saturation in Patchy (the dialog) drops the mark in `clamp_vibrance`, so the layer is saved as a legacy block and Photoshop renders it with the algorithm Patchy draws; nothing changes on screen at that moment because both were 0, and the mark does not come back when they return to 0. A block with `useLegacy false` that sets Vibrance or Saturation, or any block with an unknown key, is the `color_vibrance` placeholder. Image > Adjustments > Vibrance starts from empty settings and never carries the mark. `photoshop_placeholder_adjustment_kind` maps `clrd` to `clarity_dehaze` and `grnA` to `grain` whatever the block holds. `psd::adjustment_placeholder_values` reads the sliders of those three blocks (defaults filled in) for the Layers panel tooltip, which names the kind and its stored values. Both new keys count as understood layer blocks in the open report. A resave keeps placeholder blocks byte for byte; Photoshop 2027 opens such a resave without a prompt, reads the same settings and renders it as it renders the original (maximum difference 0 on the test files). The same holds for a resave of legacy layers with Temperature and Tint, and Photoshop opens a layer Patchy made (Temperature 35, Tint -15, Vibrance 20, Saturation -10) without a prompt, reads the four values and renders it within mean 1.0, 99th percentile 5, maximum 9 levels of Patchy on a hue sweep. Tests: `psd_clarity_dehaze_and_grain_open_as_named_placeholders`, `psd_vibrance_reads_and_writes_viba`, `psd_vibrance_reads_and_writes_temperature_and_tint`, `psd_vibrance_newer_algorithm_mark_applies_temperature_and_tint`, `ui_vibrance_dialog_keeps_newer_algorithm_mark_until_vibrance_is_set`, `ui_adjustment_placeholders_name_their_kind_in_layers_panel`.

## What Photoshop renders

Probes: a 4,352-color picture (256 grays and the 16-level RGB cube, with a shuffled second copy), 24 lines through the color cube (256 steps each), and a 512 px picture of a photograph, flat patches, edges and a hazy copy of the photograph.

- **Newer Vibrance and Saturation** (`useLegacy false`): per-pixel maps, both different from legacy (+50 differs by up to 101 and 145 levels). Saturation -100 gives a gray that keeps CIELAB L* within 0.9 on average. Vibrance is nearly hue-keeping and weaker within 30 degrees of red (chroma gain 1.14 against 1.29 to 1.42 at +50).
- **Clarity and Dehaze**: spatial with long reach. A 256 px crop rendered alone differs from the same region inside the 512 px picture, 48 px inside the crop, by up to 43 levels (Clarity 100) and 107 (Dehaze 100). No Patchy adjustment layer reads neighboring pixels.
- **Grain**: seeded and repeatable (identical bytes for the same seed, also after save and reopen), anchored to document pixel coordinates, one value for R, G and B on grays, none at pure black or white, linear in Amount (standard deviation 0.47 levels per unit at mid gray). Size grows with the picture: at 512 px it barely changes the texture, at 4096 px Size 100 gives a 1 px autocorrelation of 0.91.

## Temperature and Tint

`VibranceAdjustment::temperature` and `tint` (-100..100 each), applied by `temperature_tint_transfer` (src/core/adjustment_temperature_tint.cpp) before Vibrance and Saturation. Sliders: the Vibrance dialog of the layer and of Image > Adjustments > Vibrance (`vibranceTemperature`, `vibranceTint`). It is Patchy's own fit to Photoshop 2027's output: a fixed map of each pixel's own color and the two slider values, with nothing read from the image ([limits](legal-constraints.md#adjustment-layers)).

What Photoshop does is a raw converter's white balance applied to the finished picture. The two sliders set one white point, which is why they do not compose as two steps (Temperature -100 with Tint +100 is 122 levels from either order of the single-slider maps). Black and white stay; midtones move most (gray 128 at Temperature +50 becomes 202, 170, 120; at -50, 102, 146, 211).

**The model.** Published data: the linear sRGB to ProPhoto RGB (D50, Bradford) matrix, ProPhoto to XYZ, the Bradford cone matrix, D50, and Robertson's 31 isotemperature lines (1968). Fitted: 13 tone-curve values and 5 slider constants, all in the source file.

1. White point. D50 sits at 199.93 reciprocal megakelvin and +0.003199 from the blackbody locus in CIE 1960 (u, v) by Robertson's method. `mired = 199.93 - 2.42903 T + 0.00597503 T^2` (about 2000 K at -100, 60000 K at +100); `distance = 0.003199 + 2.42003e-4 t + b t^2`, b = 2.31900e-6 for t >= 0 and -2.80747e-6 below. The white is the locus point at that mired plus the distance along the isotherm (direction interpolated between Robertson's lines). Both at zero give D50, where the map is skipped.
2. Factors. With the white's XYZ at Y = 1: D50's Bradford cone signals over the white's, all three times the white's largest ProPhoto component (a raw converter's convention: the first channel to saturate is white). The white's ProPhoto components over the largest are the levels the channels clip at. Temperature +50 gives (2.094, 1.788, 0.983); -50 gives (0.995, 1.291, 2.929).
3. Pixel. Linear ProPhoto, clipped to 0..1; `keep_hue` with the tone curve h (display value to exposure, white = 1); clip each channel at the white's level; scale the cone signals by the factors (a negative factor counts as zero) and clip below at zero; `keep_hue` with the inverse curve; back to linear sRGB, clipped.
4. `keep_hue(x, f)`: f on the largest and the smallest channel, the middle one placed at the same fraction between them as before.
5. The tone curve is given through its "bell" `B(s) = h / (dh/ds)` on `s = value^(1/3)`: `B(s) = s exp(spline(s))`, the spline piecewise linear through 13 values at s = 0, 1/12 .. 1; `ln h` is the integral of `1/B` back from h(1) = 1 (trapezoid rule on 6,000 samples, built once). It is very steep at white.

Strong cooling with strong positive Tint puts the white outside the cone space: Photoshop's blue channel drops to 0 over the whole picture (gray 128 at -60, +60 is 121, 143, 0), and the model does the same (123.0, 143.1, 0).

**Order.** Temperature and Tint, then Vibrance, then Saturation: 1.1 to 3.9 levels off on average over 16 captures that set both kinds, against 3 to 24 with Vibrance and Saturation first.

**Tolerance**, in 8-bit levels against Photoshop, on data never used for the fit:

- Two photographs, 20 settings (10 with both sliders): mean 0.4 to 1.9 and 99th percentile 1.2 to 7.0 at 17 settings; mean over all 1.08; largest single error 24.
- 4,096 random colors, 17 settings: mean 0.8 to 4.0 at 16 settings; mean over all 2.4; 99th percentile 6 to 44 (pooled 25); largest 163.
- Weak spots: Temperature -40 with Tint +60 (photographs mean 3.3 and 4.2, 99th percentile 10; random colors mean 7.0), Temperature -100 (mean 1.7, 99th percentile 14.5), Temperature -80 with Tint -30 (mean 1.4 and 2.2, 99th percentile 6 and 11), and one channel of a bright saturated color near clipping (140, 251, 253 at Tint -65 is 131, 255, 235 in Photoshop and 10, 255, 235 here: a blown, colored sky shows it, ordinary highlights do not).
- A photograph under three legacy layers made in Photoshop (Temperature 35 with Tint -15, Vibrance 40 and Saturation 10; Temperature -40; Tint 50), opened in Patchy: mean 1.52, 0.77 and 0.56; 99th percentile 4, 4 and 2; largest 8, 6 and 4.
- `temperature_tint_matches_photoshop_2027_calibration` pins 16 random colors at 14 held-out settings (548 of 672 values within 2 levels, mean 1.80, one value 51 off); `temperature_tint_transfer_matches_reference_model` pins the fitted model's own values. `vibrance_legacy_output_is_unchanged_without_temperature_and_tint` holds a digest of legacy output taken before the two sliders existed.

**Bit depth.** Photoshop's 16-bit result is the 8-bit function unrounded (largest difference 0.51 of a level on 4,096 colors at 8 settings), and so is Patchy's. Photoshop has no Color and Vibrance at 32 bits (see Storage), so there is nothing to follow there: Patchy applies Temperature and Tint to the linear values as they are (clamped to 0..1 like the rest of Vibrance), which gives a 32-bit copy of a picture the look of the 8-bit one; Vibrance and Saturation then run as they did.

Established on the captures (each alternative was fitted and compared; mean error over the 4,352 colors, where the final form gives 2.4):

- The tone step keeps hue both ways and is linear in the middle channel: per-channel curves on the way in, out or both give 5.1, 8.0, 6.9; a ratio-keeping scale 14.3; the middle channel placed in gamma 1.8 or 2.2 terms 4.5 and 5.0. On gray ramps the middle ProPhoto channel sits at a constant 0.67 to 0.68 of the way between the other two.
- The tone space fitted freely comes out near ProPhoto and the white balance space near Bradford cone space. Three factors in ProPhoto instead: twice as far off. Freeing either matrix helps the cube colors by a fifth and the photographs not at all.
- Factors scaled so the smallest is 1 fit warm settings only. The sliders separate in (reciprocal temperature, distance from the locus) and nowhere else.

Refuted earlier, do not re-derive: one gain per channel in linear or encoded values (9 to 37), a 3x3 matrix in linear light (5 to 28), per-channel curves from the gray ramp or of any shape in any mixed space (4 to 12), `1 - (1 - x)^g` per channel in six RGB spaces (5 to 32), a translation in CIELAB or Oklab (6 to 18 at +-50), per-lightness-band affine maps in six spaces, and a sampled table per slider (single-slider tables cannot give a combined setting).

Not tried: the curve family at the very top, exact slider curves (Tint is two quadratics), a fit on 16-bit captures.

Captures, probes, the reference implementation and scripts: `local-test-fixtures/color-vibrance-probe/` (machine-local, README.txt there).
