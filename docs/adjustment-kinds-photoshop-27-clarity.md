# The Clarity adjustment (GitHub issue 895)

Clarity brings out or softens local contrast: each tone moves away from, or toward, the average of its surroundings. Photoshop 27 keeps it in one layer with Dehaze ("Clarity and dehaze"). Patchy applies Clarity with its own form and does not apply Dehaze. This page holds the layer's format, the model, how it renders and how it compares with Photoshop, measured on Photoshop 2027 (28.0) over COM on January 2, 2027 ([photoshop-com.md](photoshop-com.md)); every capture is a local fixture, never committed. Binding limits: [legal-constraints-adjustments.md](legal-constraints-adjustments.md#adjustment-layers); claims read: [patent-research-adjustments-photoshop-27.md](patent-research-adjustments-photoshop-27.md). Read both before changing the model.

## Storage

- Block `clrd`, Action Manager class `clarity`: a version 16 descriptor with the longs `clarity` and `dehaze`, in that order, each left out at 0. A new layer's block is the empty descriptor, 24 bytes ([the layout](adjustment-kinds-photoshop-27.md#storage)).
- Both sliders run -100 to 100 in Photoshop's Properties panel. Values set over Action Manager are stored unclamped.
- Photoshop makes the layer in 8 and 16-bit RGB only. In 32-bit RGB, Grayscale, CMYK and Lab it refuses ("that content type is not supported for this color mode").

## In Patchy

- **Settings.** `AdjustmentKind::Clarity`, `ClarityAdjustment{clarity}`, -100 to 100, metadata `patchy.adjustment.clarity`. The picture is unchanged at 0.
- **Where.** Layer > New Adjustment Layer > Clarity, the Layers panel's adjustment button, Image > Adjustments > Clarity, Search Commands. The dialog (`request_clarity_settings`) has one slider and starts at 50, so that the preview shows something at once.
- **PSD.** `parse_photoshop_clarity_adjustment` takes a `clrd` block with Dehaze 0 or left out and no key Patchy does not know; values outside the slider's range are held to it. An unedited block is written back byte for byte, also after a rename, an opacity change, a mask, or OK without a change. An edited or new layer writes the one key, or the empty descriptor at 0 (`photoshop_clarity_payload`). **A block with Dehaze set stays the `clarity_dehaze` placeholder**, Clarity included, because half the layer would be a third look that is neither Photoshop's nor the plain picture ([placeholders](adjustment-kinds.md#placeholders)).
- **Every document.** Clarity works at 8, 16 and 32 bits. In a 32-bit document the linear value is encoded, changed and decoded; white and brighter stay as they are. Photoshop refuses the block in a 32-bit file, so Patchy keeps it in an image resource there ([how](high-bit-depth-formats.md#adjustment-layers-in-32-bit-files)).
- **Image > Adjustments** reads the layer's own pixels, all of them, whatever is selected, and sizes the blur by the document, as the adjustment layer does.
- **Not offered by**: scripting, MCP and Smart Filters, like the other adjustments Photoshop 27 added.

## How Patchy draws it

`src/core/clarity.hpp` (`clarity_surround`, `ClarityTransfer`). One term, once:

1. **Tone**: the luma of the display-encoded color (.299/.587/.114), 0 to 1.
2. **Surround**: one Gaussian blur of the picture's linear light, standard deviation 1.4 % of the picture's longer side, encoded again. Transparent pixels do not count, so nothing glows along a transparent edge.
3. **Change** = (tone - surround) x strength x weight(tone), the same amount added to red, green and blue in encoded values. Strength is `v` above 0 and `1.36 v - 0.36 v^2` below it (`v` = the slider over 100). The weight runs from 0 at black over 0.76 at the light midtones back to 0 at white, seventeen numbers read along straight lines, so black and white stay.

The blur is worked out on the grid of [Light's picture](adjustment-kinds-photoshop-27-light.md#how-patchy-draws-it) (at most 256 cells along the longer side, each the average of at most 49 evenly spaced pixels, summed in integers) and read bilinearly. With a cell at a quarter of the blur's deviation the grid is not visible: the kernel leaves out the softness the cells and the bilinear read add. Kernel shares are whole numbers and the source is in the no-contraction list, so every toolchain gives the same bytes (`clarity_values_are_pinned`).

## Rendering

Clarity is a second reader of the picture a Light layer reads, `src/render/light_render.*` (`ClarityRows`): how pictures are made, kept, held during a stroke and refreshed after it is in [Light's Rendering section](adjustment-kinds-photoshop-27-light.md#rendering) and applies word for word, with these differences:

- `LightPicture` carries the surround next to Light's statistics, so a Light and a Clarity layer over the same layers share one picture. A Clarity slider step needs no new picture.
- A 32-bit document has pictures too (`LightCapture::linear` encodes what it samples). Light itself still changes nothing there.
- A change below reaches `clarity_reach(width, height)` pixels, about 4 % of the longer side, and not further (`clarity_reaches_as_far_as_its_blur`). The canvas still renders the whole frame again when a stroke ends, as it does for Light.
- **Timings** (`patchy_perf_tests light`, 6000 x 4000, i7-1360P laptop, 8 / 16-bit). A full render takes 186 / 325 ms with the layer, 129 / 506 ms with Brightness/Contrast and 48 / 258 ms with no adjustment. The median brush move below the layer takes 1.8 / 3.1 ms at 40 px and 9.5 / 17.3 ms at 300 px, against 0.7 / 2.3 and 2.3 / 13.3 ms with no adjustment; the longest was 15 / 26 ms. The frame has settled 0.55 / 0.90 s after the stroke ends, without blocking. A slider step shows within 0.24 / 0.39 s.

## How close to Photoshop

Photoshop's Clarity was captured at 16 bits on 74 pictures (27 photographs, gratings, edges, discs, ramps and flat fields; 194 captures).

- **Below 0 Photoshop does the same thing.** One blur with a deviation of 1.31 to 1.56 % of the longer side, scaled by a tone weight and mixed in, explains it with a correlation of 0.99. Slider curve, weight and blur above are fitted there.
- **Above 0 Photoshop adds something Patchy leaves out**: a change of the whole tone range that depends on the picture (beside an edge, a grating moved a flat tone of 96 by 84 levels). Patchy gives the same fine detail (the best single strength for Photoshop's local part is 0.94 of Patchy's) with less overall contrast. Large areas keep their brightness, and a hard edge between two even areas shows a wider glow than in Photoshop (up to about three times its 13 to 18 levels on a step from 64 to 192). This is a limit, not an oversight: the blurred picture is never compressed or remapped before 2034-11-06 ([limits](legal-constraints-adjustments.md#adjustment-layers)).
- **Measured apart** on 13 photographs, the real build against Photoshop's 16-bit result, in 8-bit levels (mean over the photographs):

| Clarity | Mean difference | Worst photograph | 99th percentile | Photoshop changes | Patchy changes | Correlation of the local part |
|---|---|---|---|---|---|---|
| -100 | 0.9 | 1.8 | 8 | 5.1 | 5.2 | 0.99 |
| -50 (7 photographs) | 0.5 | 1.1 | 6 | 2.2 | 2.2 | 0.98 |
| +50 | 5.0 | 7.5 | 18 | 6.0 | 2.6 | 0.74 |
| +100 | 9.5 | 15.2 | 33 | 11.5 | 5.2 | 0.74 |

- **Refuted, do not re-derive**: a blur of encoded values (glows brighter than Photoshop's around dark shapes), a fixed radius in pixels (Photoshop's follows the picture's size from 400 to 1,024 px), and a per-channel change (Photoshop moves the three channels together within 0.5 to 1.5 levels).
- **Files checked in Photoshop 2027**: its own files saved untouched, edited and with a layer made here, at 8 and 16 bits, and files holding Dehaze placeholders (20 files) open without a prompt and read the same values (`clarity_photoshop_files_resave_if_available` writes them from `local-test-fixtures/clarity-psd`).

Tests: `clarity_*` and `psd_clarity_*` (core), `ui_clarity_*`, `psd_clarity_dehaze_and_unknown_grain_open_as_named_placeholders`.
