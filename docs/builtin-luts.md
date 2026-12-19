# Built-in Color Lookup looks

Patchy's own 3D LUTs for Color Lookup ([adjustment-kinds.md](adjustment-kinds.md#color-lookup)): 18 looks, each a formula in `src/core/builtin_color_lookups.cpp` sampled straight into a `.cube` table. The binding rules are in [legal-constraints-adjustments.md](legal-constraints-adjustments.md#adjustment-layers): generic names, nothing named after or made to imitate a film stock, camera profile, product or preset, never a third-party table, Photoshop's looks or the ag-psd sample, no node edited after sampling, nothing derived from an image. The set is first-party and MIT ([legal-licensing.md](legal-licensing.md)).

## Where they live

- **Formulas and list**: `builtin_color_lookups()` (id, `PATCHY_TRANSLATE_NOOP("QObject", ...)` display name) and `builtin_color_lookup_color` / `builtin_color_lookup_cube_text`. Only `+ - * /` and comparisons, compiled with `-ffp-contract=off` on GCC and clang, so the bytes are the same on every toolchain ([platform.md](platform.md#floating-point-determinism)).
- **Files**: `packaging/luts/<id>.cube`, committed. `scripts/dev/generate-builtin-luts.ps1` builds the `patchy_write_builtin_luts` tool (EXCLUDE_FROM_ALL, `scripts/dev/builtin-luts/`) in a configured tree and rewrites them. Committed files keep packaging a plain copy (no host tool in cross builds) and let anyone read the tables; the core test pins them to the formulas.
- **Shipping**: the copy-once target `patchy_builtin_luts` stages `luts/` beside the binaries (`patchy_copy_builtin_luts`: patchy, patchy-mcp, the UI tests); the macOS bundle copies it to `Contents/Resources/luts`, the Linux install (Flatpak, AppImage) to `share/patchy/luts`, and `build-release.bat` into the Windows zip and installer. The web build leaves the files out: its dialog builds each table from the formula, and a script there gets `path` "". `MainWindow::bundled_luts_directory()` finds the folder.
- **Ids are persisted**: the file stem is the id and the file name is the `LUT3DFileName` a document embeds. Never rename, reuse or remove one; a new look is appended to the table and to the pinned list in the test.

## File format and grid

`.cube`: two `#` comment lines, `TITLE "<English name>"`, `LUT_3D_SIZE 17`, default 0..1 domain, then one row per node, red fastest, each value with five decimals (rounded half up from the integer `value * 100000`, no printf or locale), `\n` line ends. Five decimals are finer than the 16-bit nodes the table is read into. 17 points: 118 KB a file, 2.1 MB for all 18.

Grid evidence (December 19, 2026): every look rendered through Patchy's tetrahedral interpolation on 16-bit nodes against its formula, 200,000 random colors and the gray ramp. At 17 points every look but Vivid stays within 1.02 levels (most under 0.4), at 25 within 0.62; Vivid, whose saturation clips at the gamut edge, reaches 4.1 levels at 17 and 2.7 at 25, only in a thin band near fully saturated colors. 25 points would triple the size for no visible change, so the set ships at 17. The test checks 1.25 levels, 4.5 for Vivid.

## The looks

Channels are sRGB-encoded 0..1. Helpers: `luma = 0.2126 r + 0.7152 g + 0.0722 b`; `bend(x, a) = x + 4a x (1 - x)` (midtone push, keeps 0 and 1); `scurve(x, k) = x + k (smoothstep(x) - x)`; `levels(x, lo, hi) = lo + (hi - lo) x`; `sat(c, s) = luma + s (c - luma)`, clipped; `gray(w)` = the clipped weighted sum `w_r r + w_g g + w_b b` in all three channels; `split(c, hi, lo)` adds `6.75 l^2 (1 - l) hi + 6.75 l (1 - l)^2 lo` (l = luma), a positive amount as that share of the channel's headroom and a negative one as that share of its value, so black and white stay neutral and nothing clips. Every output is clipped to 0..1.

| Id | Name | Formula |
|---|---|---|
| `patchy-warm` | Warm | bend r +0.045, g +0.012, b -0.05 |
| `patchy-cool` | Cool | bend r -0.045, g 0, b +0.05 |
| `patchy-warm-fade` | Warm Fade | bend r +0.04, g +0.012, b -0.04; scurve 0.15; levels 0.07..0.97; sat 0.9 |
| `patchy-cool-fade` | Cool Fade | bend r -0.035, g 0, b +0.04; scurve 0.15; levels from r 0.05, g 0.065, b 0.085 to 0.97; sat 0.88 |
| `patchy-matte` | Matte | scurve 0.3; levels 0.09..0.93; sat 0.92 |
| `patchy-split-tone-warm-cool` | Split Tone Warm/Cool | split hi (0.07, 0.03, -0.06), lo (-0.04, 0.005, 0.06) |
| `patchy-split-tone-gold-teal` | Split Tone Gold/Teal | scurve 0.2; split hi (0.08, 0.035, -0.07), lo (-0.06, 0.01, 0.045) |
| `patchy-soft-contrast` | Soft Contrast | scurve 0.35 |
| `patchy-strong-contrast` | Strong Contrast | scurve 0.8 |
| `patchy-muted` | Muted | sat 0.6; scurve 0.1 |
| `patchy-vivid` | Vivid | sat 1.25; scurve 0.15 |
| `patchy-bw-neutral` | Black & White Neutral | gray (0.30, 0.59, 0.11); scurve 0.15 |
| `patchy-bw-red-filter` | Black & White Red Filter | gray (0.68, 0.32, 0); scurve 0.25 |
| `patchy-bw-green-filter` | Black & White Green Filter | gray (0.22, 0.70, 0.08); scurve 0.15 |
| `patchy-sepia` | Sepia | gray (0.30, 0.59, 0.11); bend r +0.07, g +0.025, b -0.06 |
| `patchy-blue-tone` | Blue Tone | gray (0.30, 0.59, 0.11); bend r -0.06, g -0.005, b +0.06 |
| `patchy-cross-process` | Cross Process | r: scurve 0.5, levels 0.02..1; g: scurve 0.25; b: scurve -0.4, levels 0.10..0.88 |
| `patchy-day-for-night` | Day for Night | sat 0.4; d(x) = x (0.15 + 0.5 x); r 0.80 d, g 0.95 d, b 1.2 d + 0.02 |

Names are generic darkroom and grading terms; "Cross Process" and "Day for Night" name techniques, not products.

## In the app

- **Color Lookup dialog** (Layer > New Adjustment Layer > Color Lookup, editing one, and Image > Adjustments > Color Lookup): a "Built-in look" combo (`colorLookupBuiltinCombo`) above the 3D LUT row, each entry with a strip of the look over a hue sweep and a gray ramp. Picking one builds the table from the formula (the same bytes as the shipped file) and parses it as Load LUT parses a file, so the document embeds the `.cube` text with `LUT3DFileName` = the file name, and Photoshop opens and renders it like any loaded LUT. The 3D LUT row then shows the display name (tooltip: the file name). A lookup whose name is a built-in file name and whose table matches that look's selects it again when edited; a loaded file or no table shows the "Choose a look" placeholder.
- **Scripts**: `app.listBuiltinLuts()` returns `{id, name, path}` in dialog order ([scripting guide](../scripts/bundled/scripting-guide.md)). There is no scripted Color Lookup; a script can read the files or hand their paths to its own tools.

## Tests

- Core (`builtin_color_lookup_`): ids are the pinned append-only list and unique, names unique; `packaging/luts` holds exactly the 18 files, byte for byte what the formulas give (fails on a toolchain whose arithmetic differs); each table parses at 17 points, keeps its bytes and follows its formula within the tolerance above; a built-in look embeds as a loaded file does and round-trips through a PSD. That test writes `test-artifacts/builtin-color-lookups-two-looks.psd` (Warm Fade and Split Tone Gold/Teal over a chart) for the Photoshop check.
- UI: `ui_color_lookup_dialog_embeds_a_builtin_look` (pick, preview, embedded bytes equal the staged file, PSD round trip, Undo/Redo and edit show the look; writes `ui_color_lookup_builtin_picked.png` and `ui_color_lookup_builtin_list.png`), `ui_script_list_builtin_luts`.
- Photoshop 2027 (December 19, 2026; `scripts/dev/photoshop-flatten-check.ps1`, then `psd-merged-diff.py`): the two-look PSD opens without a dialog, and Photoshop's flatten matches the composite Patchy wrote within one level on every channel (mean under 0.01), so the embedded profiles render the same in both.
