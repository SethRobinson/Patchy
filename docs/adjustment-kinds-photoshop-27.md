# Photoshop 27 adjustment layers (GitHub issue 802)

Format and measurement record for the adjustment layers Photoshop 27.x (2026) added: Color and Vibrance (Vibrance with Temperature, Tint and a newer algorithm), Clarity and Dehaze, and Grain. Patchy applies none of them: each opens as a placeholder ([adjustment-kinds.md](adjustment-kinds.md#placeholders)). Measured on Photoshop 2027 (28.0) over COM on December 10, 2026 ([photoshop-com.md](photoshop-com.md)); every capture is a local fixture, never committed. Patents: [patent-research-adjustments-photoshop-27.md](patent-research-adjustments-photoshop-27.md), binding lines in [legal-constraints.md](legal-constraints.md#adjustment-layers).

## Storage

Each is one layer additional-info block holding a version 16 descriptor (u32 16, an empty Unicode name, class `null`, the item count, the items), padded to four bytes. A key at its default is left out. There is no second block and no fallback block; the layer record is the usual adjustment record (empty rect, `lnsr` = `cont`).

| Photoshop's layer name | Block | Action Manager class | Keys (all `long`) | New-layer block |
|---|---|---|---|---|
| Color and vibrance | `vibA` | `vibrance` | `vibrance`, `Strt` (charID, Saturation), `temperature`, `tint`, plus `useLegacy` (`bool`) | `useLegacy false`, 40 bytes |
| Clarity and dehaze | `clrd` | `clarity` | `clarity`, `dehaze` | empty descriptor, 24 bytes |
| Grain | `grnA` | `grainAdjustment` | `grainAmount` (default 0), `grainSize` (25), `grainRoughness` (50), `grainSeed` (0) | empty descriptor, 24 bytes |

- `vibA`: `useLegacy true` is never written (a missing key means legacy); `useLegacy false` selects the newer Vibrance and Saturation. `temperature` and `tint` are independent of it: a block with them and no `useLegacy` renders legacy Vibrance with Temperature and Tint, and Temperature 50 renders the same bytes with and without `useLegacy false`. Key order as written: `temperature`, `tint`, `useLegacy`, `vibrance`, `Strt`. `tint` is a four-character key stored in the long form (length 4), not as a charID.
- `grnA`: when Amount is not 0 and no seed is given, Photoshop assigns one (a 32-bit signed value; consecutive new layers got consecutive numbers). A seed of 0 with a non-zero Amount is replaced the same way. Key order: `grainAmount`, `grainSize`, `grainRoughness`, `grainSeed`.
- Values set over Action Manager are stored as given, with no clamp. Rendering clamps Temperature, Grain Amount and Grain Size at 100; Vibrance, Clarity and Dehaze at 200 render differently from 100. The dialog ranges were not read.
- Photoshop's DOM has no `LayerKind` for the two new kinds: `layer.kind` throws "Internal error" on them, which stops `scripts\dev\photoshop-open-check.ps1 -InventoryDir` (the check without the inventory works).

## In Patchy

`photoshop_placeholder_adjustment_kind` maps `clrd` to `clarity_dehaze` and `grnA` to `grain` whatever the block holds; a `vibA` block with `useLegacy false`, `temperature` or `tint` is `color_vibrance`. `psd::adjustment_placeholder_values` reads the sliders of those three blocks (defaults filled in) for the Layers panel tooltip, which names the kind and its stored values. Both new keys count as understood layer blocks in the open report. A resave keeps all three blocks byte for byte; Photoshop 2027 opens such a resave without a prompt, reads the same settings and renders it as it renders the original (maximum difference 0 on the test files). Tests: `psd_clarity_dehaze_and_grain_open_as_named_placeholders`, `psd_vibrance_reads_and_writes_viba`, `ui_adjustment_placeholders_name_their_kind_in_layers_panel`.

## What Photoshop renders

Probes: a 4,352-color picture (256 grays and the 16-level RGB cube, with a shuffled second copy), 24 lines through the color cube (256 steps each), and a 512 px picture of a photograph, flat patches, edges and a hazy copy of the photograph.

- **Newer Vibrance and Saturation** (`useLegacy false`): per-pixel maps, both different from legacy (+50 differs by up to 101 and 145 levels). Saturation -100 gives a gray that keeps CIELAB L* within 0.9 on average. Vibrance is nearly hue-keeping and weaker within 30 degrees of red (chroma gain 1.14 against 1.29 to 1.42 at +50).
- **Clarity and Dehaze**: spatial with long reach. A 256 px crop rendered alone differs from the same region inside the 512 px picture, 48 px inside the crop, by up to 43 levels (Clarity 100) and 107 (Dehaze 100). No Patchy adjustment layer reads neighboring pixels.
- **Grain**: seeded and repeatable (identical bytes for the same seed, also after save and reopen), anchored to document pixel coordinates, one value for R, G and B on grays, none at pure black or white, linear in Amount (standard deviation 0.47 levels per unit at mid gray). Size grows with the picture: at 512 px it barely changes the texture, at 4096 px Size 100 gives a 1 px autocorrelation of 0.91.

## Temperature and Tint: measured, not built

Temperature and Tint (-100..100 each, rendered the same on a legacy block) are a per-pixel map: the same color at two positions gives the same result in every capture. Black and white stay; midtones move most (gray 128 at Temperature +50 becomes 202, 170, 120; at -50, 102, 146, 211). A first calibration pass (December 10, 2026; 64 settings on the color probe, 12 on the lines, 21 held out on 4,096 random colors) found no form that reproduces it, so no math is in the tree and a block with either key stays a placeholder.

What the captures establish:

- **Grays.** In CIELAB (D50) the gray ramp moves in one direction per setting, scaled by a bell over lightness close to `4 l (1 - l)`, `l = L*/100`: at Temperature +30 the shift at L* 50 is (+12.2, +4.4, +20.6) and the ratios dL : da : db stay at 0.59 : 0.215 : 1 from L* 5 to 94. Per channel in linear light the same ramp is close to `1 - (1 - x)^g` with one exponent per channel in the midtones (3.6, 2.3, 0.8 at +50), drifting lower toward white and in the deepest shadows.
- **The smallest exponent stays near 1**: Tint -50 leaves red unchanged on grays (exponent 1.000), Temperature +50 leaves blue near 0.8, and every setting brightens the picture.
- **Colors do not follow the gray rule.** A saturated color takes another Lab shift than a gray of the same lightness (pure blue at Temperature +30 moves a* by -6 where gray moves it +2.5). A channel that overflows spills into the other two (pure red at +30 gains green once red passes about 0.7 linear; 51, 204, 255 at Temperature -15 gets red 100). Output tables show creases where two input channels cross.
- **The two sliders do not compose.** Temperature -100 with Tint +100 is far from either order of the two single-slider maps (mean difference 122 levels), and gray-ramp exponents of a combined setting are not the products of the single ones. The sliders appear to set one white point from which the channel factors come.
- **Vibrance and Saturation with Temperature**: combined captures exist; their order was not worked out.

Refuted, do not re-derive (mean error in 8-bit levels over the 4,352 colors unless noted):

- One gain per channel in linear light or on encoded values (9 to 37 at +-25 to +-100), a 3x3 matrix in linear light (5 to 28), per-channel curves taken from the gray ramp (9 to 12).
- `1 - (1 - x)^g` per channel in linear sRGB, XYZ, ProPhoto, Adobe RGB or Rec. 2020 (5 to 32 at +-50 and +-100), and in a freely fitted working space with a shape parameter and either sRGB or gamma 2.2 decoding (2.0 to 7.5 at +-10 to +-30, where the adjustment itself moves colors by 10 to 30).
- A translation in CIELAB (D65 or D50) or Oklab by the gray ramp's own shift at the pixel's lightness (2 at +5, 6 to 18 at +-50; 8 to 11 on the lines at +-30).
- Within ten lightness bands, any single 3x3 or affine map of the color in linear sRGB, encoded sRGB, cube-root sRGB or ProPhoto, cube-root LMS or CIELAB (0.8 to 3.7 at +-15 on unclipped colors).
- A sampled table per slider: the 16-level cube interpolates colors well (mean 0.2 to 0.6) and neighbouring settings interpolate (0.4 to 2.3), but single-slider tables cannot give a combined setting.

On a photograph the three simplest forms, with their numbers fitted per setting, miss Photoshop by 2 to 9 levels on average at Temperature +-50 (99th percentile 5 to 24), where the adjustment moves the photograph by 33 to 36: too far for a layer that round-trips as a native block.

Open leads: the white point the two sliders set (fit the three gray exponents over the whole Temperature by Tint plane); a tone curve applied in a hue-keeping way (largest and smallest channel through the curve, the middle one interpolated), which would explain the creases and the spill; working in exposure terms (`-ln(1 - x)`) so that white stays white.

Captures, probes and scripts: `local-test-fixtures/color-vibrance-probe/` (machine-local, README.txt there).
