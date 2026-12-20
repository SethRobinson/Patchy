# Export for Web

File > Export for Web... (`file.export_for_web`, Ctrl+Alt+Shift+S; action
`fileExportForWebAction`) writes a copy of the document in a web format from a dialog with live,
real encoded previews and sizes. It sits in the File menu itself, under Save As and right above the Export submenu,
not inside it (Seth, October 26, 2026, and again for GitHub issue 619: it is the export most
people use). Export > Flat Image still covers every format and has no default key (a user's own
binding keeps working). "Save for Web" is another product's command name, and the layout (a
format list with live sizes, a split divider) is Patchy's own.

Code: `src/ui/web_export.{hpp,cpp}` (settings, preview engine, panes, dialog),
`MainWindow::export_for_web` in `src/ui/main_window_files.cpp` (file name and write), the writer
hooks in `src/ui/image_document_io.cpp`.

Related documents:

- [web-export-copy-css.md](web-export-copy-css.md): Layer > Export > Copy CSS, the selected layers as CSS classes on the clipboard.
- [web-export-engine.md](web-export-engine.md): the background preview engine, animation playback in the preview, and the save options dialogs' File size.

## Layers as Animated exports

File > Export > Layers as Animated GIF, WebP and PNG (`file.export_animated_gif`, `_webp`, `_png`;
the action names and ids are unchanged) open this dialog instead of a file dialog and an options
dialog (local card local-031): `MainWindow::export_animated_*` keep the "no visible
layers" message, then call `export_for_web` with a `WebExportOpening` that selects the format,
ticks its "Animation from visible layers" and picks Keep transparent when a frame has a pixel
that is not fully opaque (`animation_export_frames_have_transparency`, which renders the frames
until it finds one), Fill otherwise. The opening only seeds this run: like any other choice it is
saved when the user clicks Save, and Cancel saves nothing. A document with a single frame shows
no Animation group, so it exports a still image.

## Formats and options

The list is JPEG, JPEG XL, WebP, AVIF, PNG and GIF (`web_export_formats()`; JPEG XL sits under
JPEG since GitHub issue 571, display order only: `WebExportFormat` stays append-only and the
tokens do not change; AVIF only where `avif::is_available()`, so not in the browser build). Each
format keeps its own settings.

Layout (GitHub issue 571): the settings column is as wide as its widest section needs once
polished (fields with their - and + buttons), between `ui_text_length(328)` and
`ui_text_length(410)`, and
`ui_web_export_settings_column_fits_every_language` fails when any label, check box, radio or
button in it is cut off, for any format, in any shipped language (so long explanations go in
tooltips: Progressive, Optimize coding, Include thumbnail). Full-width combos (Type, Resample,
Metadata) stop at `ui_text_length(300)` and may shrink below their longest entry
(`fit_combo_popup_to_entries` keeps the open list whole); the column's forms, the animation
timing rows included, use `WrapLongRows`, so a translated label too long for its row puts the
field under it. Every section is a form on one label column (`align_form_label_columns`, the
Animation group excepted), check boxes and notes in the field column under the fields. The
number fields (Quality, Speed, Effort, Colors, dither Amount, Width, Height, Scale) have the
shared - and + buttons and step as before (`webExportStepSpin`: right padding 30 px, as
Preferences > Interface scale); the Animation timing fields keep none (`webExportNoSpinButtons`).
JPEG XL Effort (GitHub issue 854) and AVIF Speed (GitHub issue 856) are slider rows whose
fields line up with Quality's (`reserve_quality_presets_room`).
The dialog opens at its minimum size the first time, then at the size it last closed with
(`exportForWeb/dialogSize`, bounded by the screen).

- Presets (top of the column): `webExportPresetCombo` with Save... (asks a name; the same name
  replaces) and Delete (user presets only). A `WebExportPreset` holds the format, that format's
  options, and the shared ones: Fill and its color, the size as a percent of the document's width
  (Pixel art: the factor), Resample, Trim, Metadata, Convert to sRGB; never another format's
  options, the compare mode, Show when done or play counts. The combo shows the preset the
  settings match (`web_export_preset_matches`: applying it changes nothing; the last picked one
  wins a tie), else the placeholder Custom. Built-in presets (`web_export_builtin_presets`: JPEG
  Very High 85, JPEG Medium 50, WebP High 70, PNG 256 Colors) are not stored and cannot be
  deleted. On a one-layer document a preset applies without animation.
- Quality presets: a chevron drop-down against each Quality field of JPEG, JPEG XL, WebP and AVIF
  (`webExport<Format>QualityPresetsButton`/`...Menu`; `web_export_quality_presets`: Low 30,
  Medium 50, High 70, Very High 85, Maximum 100, Patchy's own list), the shared
  `make_spin_presets_button` that Preferences > Interface scale uses too. Picking one sets the
  quality; the preset the field holds is ticked when the list opens. Disabled, the chevron takes
  `spinbox_disabled_text` and `spinbox_disabled_bg`, so it dims with its field.

- JPEG: Quality 1-100 (default 80), Progressive (default on), Optimize coding (optimized Huffman
  tables, default on). JPEG has no alpha: the Transparency group (below) always fills.
- WebP: Quality 0-100 (75), Lossless; animated through the Animation group (below).
- AVIF: Quality 0-100 (80), Speed 0-10 (6, lower is smaller and slower), Lossless: Flat Image's
  `avif_*` options through the vendored libaom writer ([avif.md](avif.md); its codec rules apply).
- JPEG XL: Compression Lossy or Lossless (`webExportJxlCompressionCombo`, the patch and dot note behind
  its label's info mark), Quality 1-100 (90), Effort 1-9 (7) ([jxl.md](jxl.md); animated frames are 8-bit).
- PNG: Colors Full color (lossless, transparency kept) or Palette: the GIF quantizer's Colors,
  Dither and Amount below, written as an indexed PNG with one fully transparent entry (tRNS) for
  pixels under 50% alpha (`ImageSaveOptions::png_palette`, `quantized_png8_image`). Animated, PNG
  is an APNG (`apng_animate`, the File > Export > Layers as Animated PNG writer,
  [animation.md](animation.md)) that keeps the .png extension and is always full color (8-bit
  RGBA): while it is ticked, Type and the palette controls are disabled with a note and
  `png_palette` is ignored. A still PNG is unchanged.
- GIF: Colors 2-256 (default 256), Dither None or Diffusion with Amount 0-100% (default None,
  100%), pixels under 50% alpha transparent (`gif::kQuantizeAlphaThreshold`). GIF and palette PNG
  show the colors the file uses as swatches (`WebExportResult::palette`, the decoded result's
  distinct colors; `PaletteSwatches` in `src/ui/palette_swatches.hpp`, shared with GIF Options).
- Animation (Seth, October 27, 2026: like the Layers as Animated dialogs): one group, shown for GIF,
  WebP, JPEG XL and PNG when the document has two or more layers and a visible one, or two
  or more frames (an "all" group's children). It holds the
  format's own "Animation from visible layers" check and those dialogs' timing rows from the
  shared helper `create_animation_timing_controls` (image_save_options_dialog): "Default frame
  delay:" (GIF in centiseconds, 2 decimals; the others 3 decimals up to `kMaxFrameDelayMs`; a layer
  name's `0.25s` token wins; a presets chevron of 0.05 to 1 s), Play count with Forever beside
  it for WebP, JPEG XL and APNG (GIF loops forever,
  its explanation says so) and the dialogs' explanation (which names the "all" layer rules, as the
  check's tooltip does; [animation.md](animation.md#frames-and-layers-named-all)). The delay is one value
  (`animation_frame_delay_ms`): editing it in one format's row updates the others, and so is
  "Keep earlier frames" (`animation_keep_earlier_frames`, [animation.md](animation.md#keep-earlier-frames)). Play counts
  (`webp_loop_count`, `jxl_loop_count`, `apng_loop_count`) start from the document's metadata
  (`webp.loop_count`, `jxl.loop_count`, `apng.loop_count`) and are written back after an animated
  export, as the Layers as Animated exports do; they are never persisted in settings.
- Transparency (formats with alpha): Keep transparent or Fill with a color on one row (two rows
  when the language's labels do not fit the column), the Export section's group through the
  shared helper `add_transparency_choice` with `one_row`
  (`webExportKeepTransparencyRadio`, `webExportFillTransparencyRadio`,
  `webExportBackgroundColorSwatch`). The color is one value (`jpeg_background`, kept under its old
  key). JPEG keeps Keep transparent in sight, disabled, with Fill with selected
  (`keep_shown_when_forced`; the user's choice for the formats with alpha is held aside,
  `transparency_choice_fills`), then an info mark (`webExportJpegBackgroundInfo`, a themed glyph)
  whose tooltip says JPEG has no transparency. The Export section's forced fill is unchanged.
  GIF and palette PNG show "Pixels under 50% opacity become transparent."
  (`webExportTransparencyCutNote`) here, disabled while Fill is on. Fill
  (`export_fill_transparent`) applies to the still result, every animated frame
  (`for_each_animation_export_frame`) and so the preview; the Original pane stays unfilled.
- Image size: a form: "Size:" (width, the proportion link, height and one "px"; the fields have
  no unit suffix, typed units still convert; tooltips name them), "Scale:" with "of W x H",
  "Resample:": Smooth (the export resize,
  `export_width`/`export_height`) or Pixel art (whole-pixel `export_scale` 1x-16x, the size fields
  then follow the scale); Trim transparent edges. The size is per document, never persisted.
- Metadata (Seth, October 27, 2026): None (default), Basic, Copyright and Contact Info, All, each
  with a tooltip (`add_export_metadata_choices`, shared with the Export section). Basic is the
  Preferences "Saved metadata: Basic" save stamp alone, for the exported file ([file-info.md](file-info.md),
  "Writing"). "Include thumbnail" (JPEG only, off) works with every choice: with None the JPEG
  gets one APP1 holding only IFD0's resolution and the IFD1 thumbnail
  (`jpeg_exif_thumbnail_without_metadata`). Save and Save As are unchanged.
- The settings column is a `QScrollArea` (`webExportControlsScroll`) under
  `install_wheel_scroll_guard`: a wheel over an unfocused combo box, spin box or slider scrolls
  the column; a focused one takes the wheel. The preview keeps its wheel zoom.
- Color: an sRGB document (every RGB document after open, [rgb-profiles.md](rgb-profiles.md))
  writes no profile and the row says so. A document that still carries another RGB profile gets
  "Convert to sRGB (from <profile>)", on by default; unchecked, the file keeps that profile.
- 16 and 32-bit documents export 8-bit here (`document_for_8bit_writer` once per dialog).
- Not offered: CMYK and the non-web formats (Export > Flat Image).

`jpeg_progressive` and `jpeg_optimize` default to false in `ImageSaveOptions`, so Save, Save As,
Export Flat Image and the byte canaries keep their bytes; `configure_image_writer` sets the Qt
writer options only when asked for. The JPEG Options dialog (Save As and Export, GitHub issue
845) offers both with this dialog's wording and tooltips, remembered as
`saveOptions/jpegProgressive` and `saveOptions/jpegOptimize` (default off, apart from
`exportForWeb/*`); `ui_jpeg_save_options_progressive_and_optimize_persist` pins that the
remembered defaults write the plain bytes. The Quality presets chevron is
`add_quality_presets_button` (image_save_options_dialog.hpp), shared with the JPEG, JPEG XL and
JPEG 2000 options dialogs. In the JPEG, WebP, JPEG XL, JPEG 2000, AVIF and JPEG XR options
dialogs each checkbox is a form row with an empty label, so it starts at the field column, and
Lossless dims the whole Quality row, label and chevron included (`dim_quality_row_while_lossless`).

### Quantizer

`palette_colors`, `palette_dither`, `palette_dither_amount` map to `QuantizeOptions`
(`formats/document_flatten.hpp`): `indexed_rgba8_quantized` picks the colors (the exact
colors when they fit, else the deterministic median cut; the transparent slot counts toward the
total) and, with diffusion, first runs the palette mode's integer Floyd-Steinberg
(`apply_palette_to_pixels`, serpentine, error in 1/16 units) on a copy with the error scaled by
`amount / 100` (truncating). The defaults (256 colors, no diffusion) are exactly
`indexed_rgba8_quantized(rgba, 256, threshold)`, so
`gif_encoder_bytes_are_stable` and the GIF writer's bytes do not change; `gif::write(document,
options)` and the animated GIF frames take the same options. Palette-mode documents keep their own
palette and ignore them. Pinned by `gif_quantize_*` (core); `gif_quantize_large_image_is_pinned`
pins a 1.2 megapixel buffer through the fast paths below.

Speed (GitHub issue 571): `quantize_to_palette` counts the colors once for both the exact and
the median cut path; `collect_color_counts` uses a dense 2^24 counter table (64 MB, temporary)
from 2^20 pixels instead of a hash map; the per-pixel exact lookup is `PaletteLut::exact_index`
(a chain per 5-5-5 bucket, lowest index first, as the hash map it replaced). Results are
unchanged: the counts come out in color key order either way.

## Settings (permanent identifiers)

`exportForWeb/format` (`jpeg`, `webp`, `png`, `gif`, `avif`, `jxl`), `exportForWeb/jpegQuality`, `jpegProgressive`,
`jpegOptimize`, `jpegBackground` (`#rrggbb`), `webpQuality`, `webpLossless`, `webpAnimate`,
`metadata` (`none`, `basic`, `copyright`, `all`), `thumbnail`, `resample` (`smooth`, `pixelArt`), `trim`,
`convertToSrgb`, `compare` (`split`, `sideBySide`, `result`, `quad` for 4-up), `revealWhenDone`, `pngColors`
(`full`, `palette`), `pngPaletteColors`, `pngDither` and `gifDither` (`none`, `diffusion`),
`pngDitherAmount`, `pngAnimate`, `pngFrameDelayMs`, `gifColors`, `gifDitherAmount`, `gifAnimate`, `gifFrameDelayMs`, `avifQuality`, `avifSpeed`, `avifLossless`,
`jxlQuality`, `jxlEffort`, `jxlLossless`, `jxlAnimate`, `jxlFrameDelayMs`, `fillTransparent`, all
under `exportForWeb/`. The default frame delay is the animated exports' `saveOptions/animationFrameDelayMs`
(GIF's `saveOptions/gifFrameDelayCs` written beside it); the three `*FrameDelayMs` keys are still
written with it and read only when the shared key was never set. "Keep earlier frames" is the
animated exports' `saveOptions/animationKeepEarlierFrames`. Fill has its own key, not
`saveOptions/exportFillTransparent`, so Export for Web's choice never changes Save As exports.
Saved when the dialog is accepted, except `compare` and `dialogSize` (the window size, a QSize),
which are saved however it closes. `presets` is a compact JSON array of user presets, each an
object keyed like the settings above (`name`, `format`, that format's keys, `frameDelayMs` and
`keepEarlierFrames` for the animating formats, `fillTransparent`, `jpegBackground`, `metadata`, `resample`, `scale` as a
percent, `trim`, `convertToSrgb`); the keys are persisted identifiers. Reset returns every option
to its first-use default and keeps the compare mode and reveal choice.

## PNG Options

Export As PNG (File > Export > Flat Image, Export Layer As, sprite sheets and image sequences) opens
PNG Options: Type (Full color or Palette) and, for Palette, the Palette row, Colors and Dither, above the shared Export
section (GitHub issue 855, `prompt_png_export_options` in `src/ui/image_save_options_dialog.cpp`). The
rows are Export for Web's (`make_png_type_combo`, `add_palette_color_rows`) with the same ranges, and
the [File size](web-export-engine.md#preview-engine) follows them. Save As PNG has no dialog and
writes full color (Seth, December 17, 2026).

The last choice is kept as `saveOptions/pngColors` (`full`, `palette`; default `full`),
`saveOptions/pngPaletteColors` (256), `saveOptions/pngDither` (`none`, `diffusion`) and
`saveOptions/pngDitherAmount` (100) and the `saveOptions/pngPalette*` keys of the Palette row (see
GIF Options), apart from the `exportForWeb/` ones. Only the dialog reads them,
never `load_image_save_option_defaults`: Save, `--export` and scripts stay full color. A Palette mode
document is always written with its own palette, so Type shows Palette, disabled, with a note giving
its color count, and nothing is remembered. A 16-bit document saved as Palette becomes 8-bit.
Test: `ui_png_options_type_palette_and_memory`.

## GIF Options

GIF Options (GitHub issue 863, `prompt_gif_options` in `src/ui/image_save_options_dialog.cpp`) starts
with the Palette row and Export for Web's GIF rows: Colors and Dither (`add_palette_color_rows`, prefix `gif`, - and +
buttons) and the Palette swatches (`gifPaletteSwatches`), then the "Animation from visible layers"
check in the same field column (`gifAnimationCheck`). The options feed `palette_quantize_options`, so a still and every animation frame
take them. The swatches come from the File size encode, which for a size-only GIF job also reads the
file back for `WebExportResult::palette` (the first frame's colors), so there is no second encode.
They keep room for the Colors value (`PaletteSwatches::set_reserved_colors`), so a landing result
never grows the dialog; a Colors change that changes the rows refits it. Without a document there is
no estimate and no swatch row.

### Palette row

The Palette row above Colors (a #863 follow-up; `PaletteSourceChoice`, passed to
`add_palette_color_rows` as a `PaletteSourceSetup`, combo `<prefix>PaletteSourceCombo`) is shared by
GIF Options and PNG Options' Palette type; Export for Web passes none and keeps its rows. Choices:
Optimized (the default, exactly the earlier output), Current palette (the document's Palette panel
palette, `Document::indexed_palette`; disabled without one), the built-in presets of Convert to
Indexed (`builtin_palette_presets`) and From file... (`prompt_load_palette_file`, the Palette
panel's chooser, which Convert to Indexed shares; files hold at most 256 colors, the reader refuses
more). Colors and its label are disabled for every choice but Optimized; Dither applies to all. A
fixed palette reaches the writers as `ImageSaveOptions::palette_fixed_colors` and
`QuantizeOptions::fixed_colors`: written whole, in its order, every pixel mapped to its nearest
entry (or diffused). When the image needs the transparent entry and the palette has 256 colors, its
last color gives way to it. The swatches show the written palette, labeled Preview in GIF Options beside the Palette row; the
size job's signature holds its colors (`fixed_palette_signature`).

The choice is kept as `saveOptions/gifPaletteSource` (`optimized`, `current`, `preset`, `file`),
`saveOptions/gifPalettePreset` (a preset id) and `saveOptions/gifPaletteFile` (the path), and the
same `png` keys. A remembered file that is gone or unreadable, Current palette on a document without
one, and an unknown preset id open as Optimized without a message. Canceling the file chooser with no
file loaded returns to the earlier choice. Tests: `ui_gif_options_palette_source_writes_fixed_palette`,
`ui_png_options_palette_source_writes_fixed_palette`, and in core `gif_quantize_fixed_palette_*`.

It opens from Save As and Export As with frames, Export Layers as Animated GIF, and, in its still form
(no animation check, no Animation group), from Export As GIF of a document without frames, which used to get
the section-only Export Options. Save As of a one-layer document still has no dialog.

The choice is kept as `saveOptions/gifPaletteColors` (256), `saveOptions/gifDither` (`none`,
`diffusion`) and `saveOptions/gifDitherAmount` (100), apart from the `exportForWeb/` ones and read
only by this dialog: a save without it, `--export` and scripts keep 256 colors without dither, and
`gif_encoder_bytes_are_stable` is untouched. A Palette mode document is written with its own palette,
so the rows hide behind the note `gifPaletteNote` with its color count and nothing is remembered.
Test: `ui_gif_options_palette_rows_and_memory`.

## Scripting

`doc.exportAs(path, options)` and `doc.saveAs` take `progressive`, `optimizeCoding` and
`thumbnail` for `.jpg`/`.jpeg`, and `colors` (2..256), `dither` (`"none"`, `"diffusion"`) and
`ditherAmount` (0..100) and `palette` (`"optimized"`, a built-in palette id, or an array of 1 to
256 `"#rrggbb"` colors; the Palette row's fixed palette) for `.gif` and for `.png` with
`pngColors: "palette"` (`"full"` is the default; the palette keys without it throw). `.png` also takes `animate`, `frameDelayMs`,
`loopCount` and `keepEarlierFrames`, the animation keys `.jxl` takes (an APNG; `animate` with `pngColors: "palette"`
throws). Strict, like every save option
([scripting-api-changes.md](scripting-api-changes.md)). `metadata` is the shared save option
([file-info.md](file-info.md), "Writing").

`doc.encodeForWeb(format, options)` encodes without a file and returns `{bytes, width, height}`
(`bytes` an ArrayBuffer). `format` is a persisted token (`"jpeg"`, `"webp"`, `"png"`, `"gif"`,
`"avif"`, `"jxl"`; `"avif"` throws where AVIF is not built); `options` are exactly the `exportAs`
keys of that format, parsed by the same strict reader, starting from the same defaults, and the
bytes are what `exportAs` would write for an RGB document (a CMYK Proof document still needs
`colorMode: "cmyk"` for CMYK). `width`/`height` come from decoding the result.

## Tests

Core: `gif_quantize_*` (`gif_quantize_large_image_is_pinned` included), `gif_encoder_bytes_are_stable`. UI: `ui_web_export_defaults_and_options`,
`ui_web_export_layers_as_animated_open_export_for_web` (captures `web_export_layers_as_animated_gif`),
`ui_web_export_palette_png_and_gif_read_back`, `ui_gif_options_palette_rows_and_memory`, `ui_script_export_as_palette_keys`,
`ui_web_export_avif_and_jxl_read_back`, `ui_web_export_slow_encode_never_blocks_the_selected_format`,
`ui_web_export_large_image_defers_gif_and_png` (captures `web_export_large_image_deferred`),
`ui_script_encode_for_web`, `ui_script_export_as_png_animation`,
`ui_web_export_still_png_is_unchanged_by_animation`,
`ui_web_export_jpeg_progressive_and_optimize_read_back`,
`ui_web_export_engine_drops_stale_requests`, `ui_web_export_animation_frames_read_back`,
`ui_web_export_play_count_and_fill_read_back`,
`ui_web_export_wheel_over_unfocused_control_scrolls_the_settings`,
`ui_web_export_metadata_choices_and_thumbnail_with_none` (captures `web_export_metadata_choices`),
`ui_web_export_animation_stale_frames_are_discarded`,
`ui_web_export_format_order_quality_steps_and_presets`,
`ui_web_export_dialog_keeps_size_and_compare_mode_through_cancel`,
`ui_web_export_quad_compare_and_presets_in_the_dialog` (captures `web_export_presets`,
`web_export_png_transparency` and `web_export_quad`),
`ui_web_export_settings_column_fits_every_language`, `ui_web_export_preview_buttons_fit_at_minimum_size`,
`ui_web_export_view_row_order_and_zoom_controls`, `ui_web_export_view_modes_keep_the_dialog_size`,
`ui_web_export_jpeg_keeps_the_transparency_choice` (captures `web_export_jpeg_settings`),
`ui_web_export_spinner_stops_when_the_shown_results_arrive`
(captures `web_export_minimum_size` and `web_export_minimum_size_animated`),
`ui_web_export_animation_plays_in_the_preview`
(captures `web_export_gif_animation`, `web_export_png_animation` and `web_export_transparency_fill` from `test-fixtures/psd/web-export-animation.psd`, the #198
Animation Preview document made by Patchy), `ui_web_export_dialog_previews_and_saves` (captures
`web_export_jpeg_split`, `web_export_png_palette`, `web_export_gif_side_by_side`,
`web_export_avif` and `web_export_jxl`), `ui_web_export_metadata_and_thumbnail_choices`,
`ui_unicode_export_for_web_writes_encoded_bytes`, `ui_script_export_as_jpeg_coding_options`, the
dialog sweep, `ui_file_export_menu_actions_registered` and `ui_photoshop_shortcuts_are_registered`.
