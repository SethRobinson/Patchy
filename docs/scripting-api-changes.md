# Scripting API compatibility

`app.apiVersion` is 1. Bump it only for breaking API changes. Every addition and
behavioral change is recorded here, newest first, in the same change that makes it.

Related documents:

- [scripting-api-changes-earlier.md](scripting-api-changes-earlier.md): behavioral changes before the entries below, one line each.

Rollover: once this file passes 27,000 bytes, take its oldest entries out until about 12,000
bytes remain, so the next rollover is weeks away. An additive entry is dropped: `patchy.d.ts` and
the scripting guide describe the current API, and the tests pin its identifiers. An entry that
changed what an existing call does becomes one line at the top of
[scripting-api-changes-earlier.md](scripting-api-changes-earlier.md): the date, the call, what it
does now and what it did before. Code and docs that point at an entry cite its pinning test or the
feature's doc, never "the change log, <date>", so a rollover breaks nothing.

Every entry below is API 1.

2026-12-20 (addition): `patchy.ui.flipVertical`, View > Rotate View > Flip Vertical for the active document (a view
mirror, never the pixels; [view-navigation-rotation.md](view-navigation-rotation.md)). Permanent identifier.
Pinned by `ui_script_ui_view_flip_horizontal`.
2026-12-20 (addition): `patchy.ui.flipHorizontal`, View > Flip Horizontal for the active document (a view
mirror, never the pixels; [view-navigation-rotation.md](view-navigation-rotation.md)). Permanent identifier.
Pinned by `ui_script_ui_view_flip_horizontal`.
2026-12-19 (addition): `patchy.scriptFolder`, the folder of the script file the run started from ("" without a
file); `homepage` and `version` on `patchy.scripts.list()` entries; the header lines `// @homepage` (http or https
only, anything else ignored with a warning), `// @version` and `// @minPatchyVersion`; the `.patchyscript` package
format and its `script.json` keys (`name`, `version`, `author`, `homepage`, `description`, `minPatchyVersion`),
which File > Scripts > Install Script from URL / File reads ([scripting-packages.md](scripting-packages.md)).
Permanent identifiers. Pinned by `ui_script_install_script_folder_finds_package_files` and
`ui_script_install_author_homepage_links`.
2026-12-19 (addition): `patchy.ui.unattended` (read-only) is true in an unattended run (`--run-script`,
forwarded or not, and other command-line automation), so a script that needs its own window can finish at
once. Permanent identifier. Pinned by `ui_script_ui_unattended_and_suite_core_finishes`.
2026-12-19 (addition): `app.listBuiltinLuts()` lists Patchy's built-in Color Lookup tables as `{id, name, path}`:
the permanent id, the translated display name and the absolute path of the shipped `.cube` file
([builtin-luts.md](builtin-luts.md)). Permanent identifiers. Pinned by `ui_script_list_builtin_luts`.
2026-12-19 (addition): `app.discardChanges()` rolls back every edit the run made, with no "Script: name"
History state and the modified mark as before the run (a Cancel after a live preview); false when an edit
cannot be rolled back. Script windows get `onClose`, run after the title-bar X or `close()` while the
documents can still be edited. Permanent identifiers. Pinned by
`ui_script_discard_changes_leaves_no_history_state` and `ui_script_canvas_window_on_close_cleans_up`.

2026-12-19 (behavior): keys and clicks that reach a script window while script code is running (a busy
callback that pumps events, a pause, a processing wait) reach `onKeyDown`, `onKeyUp` and the mouse callbacks
once that code returns, in arrival order, queued moves coalesced to the latest; they used to be dropped.
Pinned by `ui_script_canvas_window_input_waits_for_busy_script`.

2026-12-19 (behavior): keys typed in a script window without Ctrl, Alt or Command reach `onKeyDown` and
never run a Patchy hotkey; Delete used to run Edit > Clear on the active document, Tab hid the panels and
tool letters picked tools. Pinned by `ui_script_canvas_window_keys_never_run_hotkeys`.

2026-12-18 (behavior): `findMatchingFonts` no longer ranks families that draw no letters (placeholder, barcode
and symbol fonts such as Redacted Script, Flow Block, Libre Barcode 39 and Wingdings), installed or from the
Google Fonts list, also when `families` names one; they used to be compared like any font
([font-matching.md](font-matching.md#fonts-left-out)). Pinned by
`font_match_leaves_out_families_that_draw_no_letters`.

2026-12-17 (behavior): a script that edits imported text whose font is missing (`layer.text`, `setTextRuns`,
`rerenderText`, `doc.replaceText`) works in the substitute font without a question in every run; in a visible
window it used to open the missing-font question or fail. Pinned by
`ui_script_edits_text_in_a_missing_font_unasked`.

2026-12-17 (addition): `findMatchingFonts` takes `openFonts` (default false) and every match has `installed`:
the Google Fonts families that are not installed, from the list the user downloaded in Find Matching Font
([open-fonts.md](open-fonts.md#the-google-fonts-list), GitHub issue 844). Permanent identifiers. Pinned by
`ui_script_find_matching_fonts_reads_the_google_fonts_list`.

2026-12-15 (addition): `doc.saveAs` and `doc.exportAs` to a JPEG 2000 file (.jp2, .j2k, .j2c, .jpc, .jpx,
.jpf) take `lossless` (default true, the file every save wrote before) and `quality` (1..100, default 80,
for `lossless: false`): a lossy 9/7 file ([hdr-formats.md](hdr-formats.md), GitHub issue 845). Permanent
identifiers. Pinned by `ui_jp2_save_options_persist_and_dialog`.

2026-12-15 (behavior): a JPEG `saveAs` or `exportAs` without `progressive` or `optimizeCoding` follows the
JPEG Options dialog's remembered choice (`saveOptions/jpegProgressive`, `saveOptions/jpegOptimize`), as
`quality` follows its remembered quality (was always off). Both stay off until the user turns them on there,
so existing scripts write the same bytes. Pinned by `ui_jpeg_save_options_progressive_and_optimize_persist`.

2026-12-14 (addition): `doc.findMatchingFonts(text, options?)` and `layer.findMatchingFonts(text, options?)`,
Find Matching Font from a script ([font-matching.md](font-matching.md)): `{matches: [{family, style, difference,
size, pixelSize, tracking}], fontsTried, fontsSkipped}` with the options `rect`, `count` and `families`. Pinned
by `ui_script_find_matching_fonts_ranks_the_drawn_font_first`.

2026-12-12 (behavior): the `polygon` geometry's `leftCurve` / `rightCurve` take -200..200 (was -100..100; a
value past the range is still refused), and `innerRadius` stops at the whole indent on straight sides (was
three quarters of it), with a curved side keeping part of its length: three quarters of the way at a 100
percent curve, as before, more below that (GitHub issue 824,
[vector-tools-polygons.md](vector-tools-polygons.md#limits-of-the-inner-radius-and-the-curves)). A star in a
stretched box no longer lets a bowed side cross another. Pinned by
`ui_script_vector_star_inner_radius_and_curves` and
`live_star_inner_radius_ceiling_and_curve_range_keep_the_outline_clean`.

2026-12-12 (addition): the `polygon` shape geometry takes `innerRadius` (px, 0..30000, default 0), one radius
for every inner corner of a star, and `leftCurve` / `rightCurve` (-100..100 percent of half a side's length,
default 0), which bow the side on the left and on the right of every point (GitHub issue 820,
[vector-tools-polygons.md](vector-tools-polygons.md#a-stars-inner-radius-and-curved-sides)). Permanent
identifiers. They shape stars only (`starInset` above 0); a star that uses one keeps its live parameters, so the
Properties panel edits it and a PSD carries the values, while `getShape().liveShapes` leaves it out like every
live polygon. With all three absent or 0 a polygon is the plain path it was. Pinned by
`ui_script_vector_star_inner_radius_and_curves`.

2026-12-12 (behavior): the `polygon` geometry's `cornerRadius` now stops where each side still has a quarter of
its length straight (three quarters of the radius at which neighbouring arcs meet; a star's outer arcs take at
most three eighths of a side), as every other place that sets the radius does (GitHub issue 798,
[vector-tools.md](vector-tools.md)). Before, a large value rounded a plain polygon into its inscribed circle.
Values under the limit are unchanged. Pinned by `ui_script_vector_polygon_corner_radius`.

2026-12-12 (behavior): a `line` geometry that leaves out `arrowWidth` or `arrowLength` gets a head 4 times the
weight wide and 5 times long, the Line tool's new default (GitHub issue 813,
[vector-tools-lines.md](vector-tools-lines.md#weight-and-arrowheads)); it was 5 and 10 times. Named sizes are
unchanged, and `updateShape` on a line still keeps that line's own head proportions. Pinned by
`ui_script_vector_line_arrowheads_keep_proportions`.
2026-12-10 (addition and behavior): the `polygon` shape geometry takes `cornerRadius` (px, 0..30000, default
0), one radius that rounds every outer corner, at most what the sides leave room for (GitHub issues 797, 798,
[vector-tools.md](vector-tools.md)). A permanent identifier. Behavior: a polygon a PSD carries as Photoshop's own
polygon record now opens as a live polygon, which `getShape().liveShapes` leaves out like every live polygon
(before it was listed as a `custom` entry). Pinned by `ui_script_vector_polygon_corner_radius`.
2026-12-10 (addition): `doc.findText(find, options?)` and `doc.replaceText(find, replacement, options?)`, the
script side of Edit > Find and Replace Text (GitHub issue 804, [text-find-replace.md](text-find-replace.md)).
Options `matchCase`, `wholeWords` and `layers`; an unknown option or an empty `find` throws. `findText` returns
`{matches, layers, lockedMatches, lockedLayers}` and changes nothing; `replaceText` replaces every match in the
unlocked text layers, each replacement in the format of the first character it replaces, and returns
`{replaced, layers, lockedLayers}`. The function, option and result names are permanent identifiers. Pinned by
`ui_script_replace_text_keeps_runs_and_skips_locked_layers`.

2026-12-08 (addition and behavior): script windows (GitHub issues 790, 791, 792). `onWheel(x, y, deltaX,
deltaY)` delivers the mouse wheel in wheel steps (1 per notch, summed per pass) and the wheel no longer reaches
anything behind the window. `patchy.ui.createCanvas` takes `resizable` (the surface follows the window and
`onResize(width, height)` runs; old pixels stay at the top left), `x`, `y` and `rememberPosition`; the window has
`x`, `y`, `screen`, `resizable`, `moveTo(x, y)` and `onMove(x, y)`. The option, property and callback names are
permanent identifiers, as is the settings key `scriptWindowPositions/<script>|<title>`
(`script_window_position_key`). Behavior: a window created without `resizable` now has a fixed size (before it
could be dragged larger, showing a blank band), and `onMouseMove` reports the held buttons as the documented
bit mask (before it always passed 0). Pinned by the `ui_script_canvas_window_` tests in
`tests/ui/scripting_tests_canvas_window.cpp`.

2026-12-07 (addition): the animated saves take `keepEarlierFrames` (boolean): each frame is drawn together
with the frames before it, layers in their stack order, so the last frame shows them all (GitHub issue 780,
[animation.md](animation.md#keep-earlier-frames)). `doc.exportAnimatedWebp` and `doc.exportAnimatedPng`
default to false; `saveAs`, `exportAs` and `encodeForWeb` take it for `.gif`, `.jxl` and `.png` (it applies with
`animate`) and, like their other keys, follow the user's saved default when it is left out. A permanent
identifier. Pinned by `ui_script_animated_exports_keep_earlier_frames`.

2026-12-07 (addition): `app.openPdfImages(path, numbers?, options?)` takes `options.transparencyAsLayerMask`
(boolean, default false): an image with transparency opens as an opaque layer with its full colors plus a
layer mask holding the transparency, as Import PDF's "Open image transparency as a layer mask" does
([pdf-import.md](pdf-import.md#images)). `numbers` may be `null` for every image. A permanent identifier.
Pinned by `ui_script_pdf_images_list_and_open`.

2026-12-06 (addition): `app.pdfImages(path)` lists the images embedded in a PDF (`number`, `page`, `width`,
`height`, `type` `"jpeg"` or `"png"`, `hasMask`) and `app.openPdfImages(path, numbers?)` opens them as untitled
documents named `<file>-<n>` (GitHub issue 777, [pdf-import.md](pdf-import.md#images)). The property names and
the `type` values are permanent identifiers. Pinned by `ui_script_pdf_images_list_and_open`.

2026-12-05 (behavior): `app.open` of a Photoshop template (`.psdt`) returns a new untitled document:
`doc.name` is the template's name without the extension and `doc.path` is empty, so the template is
never saved over ([file-formats-psd.md](file-formats-psd.md#templates-psdt)). Before, the file opened by
its content with `doc.path` set to the template. `doc.saveAs("name.psdt")` writes a template (the PSD
writer's bytes) and the document then points at it. Pinned by `ui_photoshop_template_opens_untitled_and_saves`.

2026-12-04 (behavior): `layer.applyFilter("patchy.filters.auto_color")` and `app.runCommand("image.auto_all")`
follow the Auto Color calibrated against Photoshop ([adjustments-calibration.md](adjustments-calibration.md#auto-color)):
black and white points from the image's darkest and lightest colors and a gamma per channel from its neutral
midtones. It no longer moves each channel's mean to 128, so a dark image stays dark. Same identifier and
`amount` parameter. Pinned by `auto_color_matches_photoshop_probe_captures`.

2026-12-01 (addition): `patchy.ui.paintedPixelOutline` (boolean, saved, off by default) reads and sets
View > Show > Painted Pixel Outline (GitHub discussion 745, [painted-pixel-outline.md](painted-pixel-outline.md)).
A permanent identifier. Pinned by `ui_painted_pixel_outline_settings_options_and_script`.

2026-11-26 (additive): the Assets panel (Window > Assets, GitHub issue 751). `patchy.ui.expandPanel`,
`collapsePanel`, `closePanel` and `panelState` take the panel name `assets` (d.ts
`PatchyPanelName`), a permanent identifier mapped to the panel id `assetsDock`. Not in the browser
build, which has no Assets panel ([assets-panel.md](assets-panel.md)). Pinned by
`ui_assets_panel_is_closed_by_default_and_opens_from_window_menu`.

2026-11-22 (addition): a gradient's `interpolation` accepts `"smooth"` and `"stripes"` beside
`"classic"`, `"perceptual"` and `"linear"`, wherever a gradient object is taken or returned
([gradients-methods.md](gradients-methods.md#smooth-and-stripes)). Existing values keep their meaning.

2026-11-18 (additions): `doc.createTemporaryCopy()` opens a disposable working tab that
the host closes at run end, including on interruption. `patchy.io.pathKey(path)` returns
Patchy's file name comparison key for preflighting output paths.

2026-11-17 (behavioral change): `recognizeText` with `layers: "replace"` and the sampled color
(`matchStyle` on, no `color`) gives a line whose sampled text color has under 3 to 1 contrast
with the Paper the line's own background color instead, or black or white when that does not
read either ([ocr.md](ocr.md#text-layers), Color). `"visible"` and `"hidden"` are unchanged.

2026-11-17 (behavioral change): with the `ppocr` engine, `recognizeText` reports each line and
word about where its ink is, not as the padded rectangle the recognizer reads: short words
were a third too wide and every line about half again too tall
([ocr-engines.md](ocr-engines.md#pp-ocr), "Line boxes"). Text layers made from them are sized
and grouped from those boxes, and two lines now join a block when their centres are at most
2.2 times their mean thickness apart (it was the thicker line's)
([ocr-blocks.md](ocr-blocks.md#measurements)).

2026-11-17 (addition): `layer.eraseBackground` option `protectColor` (a color string): the
Background Eraser's Protect Foreground Color for scripts
([eraser-tools.md](eraser-tools.md#protect-foreground-color)). A pixel at least as close to
that color as to the sampled color is not erased, and one only slightly closer to the sampled
color is erased in part. Without the option nothing is protected, as before. The key is permanent, as is the settings key
`tools/backgroundEraserProtectForeground`.

2026-11-17 (behavioral change): `recognizeText` with `grouping: "blocks"` never puts two lines of
one row into one text layer. Lines that sit side by side (a title and a label beside it, a row of
buttons, two columns under a line that spans them) used to become separate lines of one layer
when each was close to the same line above or below; now each such line is its own layer on its
own place ([ocr-blocks.md](ocr-blocks.md#one-line-per-row)). With `layers: "replace"` the Paper layer is white as before,
except over a dark image, where it takes that image's background color so the light text sampled
from it shows.

2026-12-02 (behavioral change): `app.buildBookPdf` with `pageSize: "median"` (also the default of a
book that saved that policy) writes pages large enough for every clearly larger page of the book.
The size is still the median of the measured pages, but a page more than 2% (and at least 0.04
inch) larger on an axis grows that axis, so one tall or wide page in a book is no longer cut to
the median; the smaller pages keep their size with white around them
([book-scan-page-sizes.md](book-scan-page-sizes.md)). A book whose pages are one size exports the size
it did. With every `pageSize`, a page smaller than the page size is white beside its own box where
it showed the scanner's background. The token `"median"` is unchanged.

2026-11-17 (addition): `app.buildBookPdf` options `searchable` (boolean; default: the choice
saved in the book project), `ocrEngine` and `ocrLanguage` (strings; default: the stored picks,
then the first available engine and its default language). A searchable book PDF recognizes
the text of every page at export and writes it invisibly over the page image
([book-scan.md](book-scan.md#searchable-pdf)). The call throws when `searchable` is on and no
engine can run, or the named engine or language does not exist.

2026-11-17 (addition): `searchableText` (boolean, default true) on `app.exportPdf` and on
`doc.saveAs`/`doc.exportAs` for `.pdf`. Text in the document's Recognized Text groups (made by
`recognizeText` with `layers` other than `"none"`, the Type menu command or Import PDF), shown or
hidden, is written invisibly over each page that is an image, one run per line, so PDF readers
find, select and copy it ([pdf-searchable-text.md](pdf-searchable-text.md#from-a-document)).
False leaves it out. A document without recognized text writes the same bytes as before. With
`editableLayers` a page of several layers holds only the text it shows.

2026-11-17 (addition): text recognition (OCR, [ocr.md](ocr.md#scripting)). `patchy.ocr.available`
is true when an engine can run, and `patchy.ocr.engines()` lists them:
`{id, name, available, unavailableReason, defaultLanguage, languages: [{tag, name}]}` (`"windows"`
is the engine built into Windows 10 and 11). `layer.recognizeText(options?)` reads one layer
rendered on its own and `doc.recognizeText(options?)` the whole image as composited; both return
`{engine, language, text, angle, lines, group}`, each line
`{text, x, y, width, height, angle, vertical, words: [{text, x, y, width, height}]}` in document
pixels. Options: `engine`, `language` (default: the stored choices, else the first available
engine and its default language), `rect` (`{x, y, width, height}`), `layers` (`"none"` the default,
`"visible"`, `"hidden"`, `"replace"`), `grouping` (`"blocks"` the default, `"lines"`), `font`
(default: the Type tool's), `matchStyle` (default true) and `color` (`"sample"` or `"#rrggbb"`).
With `layers` other than `"none"` the recognized text becomes editable text layers in a group named
Recognized Text, one undo step: over the image, hidden, or shown on a white Paper layer with the
original hidden (`"replace"`; the original is never erased). The calls throw on an unknown option,
engine or language, when no engine is available, and when the layer or rectangle holds nothing to
read; a call never downloads anything and never picks an engine or language from the image. The
option values and the engine ids are permanent.

2026-11-16 (addition): `layer.eraseBackground(options)` and `layer.magicErase(options)` are the
Background Eraser and the Magic Eraser (GitHub issue 727,
[eraser-tools.md](eraser-tools.md#scripting)). `eraseBackground` erases one stroke with a round tip
through `points` (`{x, y}` in document pixels, 1 to 100000 of them): the pixels matching a sampled
color lose their alpha, the rest under the tip stay. Options: `size` (1 to 1024, default 40),
`hardness` (0 to 100, default 100), `sampling` (`"continuous"` the default, `"once"`,
`"background"`, which needs `backgroundColor`), `limits` (`"discontiguous"`, `"contiguous"` the
default, `"findEdges"`) and `tolerance` (0 to 100, default 30). `magicErase` is one click at `x`,
`y` (document pixels) that erases the area the Fill tool would flood from there. Options:
`tolerance` (0 to 255, default 32), `antiAlias` (default true), `contiguous` (default true),
`sampleAllLayers` (default false) and `opacity` (0 to 100, default 100). For both, the layer must
be the document's active layer, a selection limits the erase, and a layer whose transparency is
locked is painted with `backgroundColor` (default white) and keeps its alpha, as the Eraser does;
an unlocked layer without alpha gains one. Both return the changed bounds `{x, y, width, height}`,
all zero when nothing changed, throw before erasing on an unknown option, a wrong type or a value
out of range, and never change the artist's tool or options. Permanent identifiers: the two
methods, their keys and tokens, the hotkey command ids `tools.background_eraser`,
`tools.magic_eraser` and `tools.cycle.eraser`, and the settings keys
`tools/backgroundEraserSampling`, `tools/backgroundEraserLimits`, `tools/backgroundEraserTolerance`,
`tools/magicEraserTolerance`, `tools/magicEraserAntiAlias`, `tools/magicEraserContiguous`,
`tools/magicEraserSampleAllLayers`, `tools/magicEraserOpacity`. Works at 8, 16 and 32 bits. Pinned
by `ui_script_erase_background_and_magic_erase`.

2026-11-13 (addition): `layer.replaceColor(options)` is the Color Replacement tool (GitHub issue 720,
[color-replacement.md](color-replacement.md#scripting)): one stroke with a round tip through
`points` (`{x, y}` in document pixels, 1 to 100000 of them) that repaints the pixels matching a
sampled color with `color`. Options: `size` (1 to 1024, default 40), `hardness` (0 to 100, default
100), `mode` (`"hue"`, `"saturation"`, `"color"` the default, `"luminosity"`), `sampling`
(`"continuous"` the default, `"once"`, `"background"`, which needs `backgroundColor`), `limits`
(`"discontiguous"`, `"contiguous"` the default, `"findEdges"`), `tolerance` (0 to 100, default 30)
and `antiAlias` (default true). The layer must be the document's active layer; a selection limits
the change and alpha never changes. Returns the changed bounds `{x, y, width, height}`, all zero
when no pixel matched. It throws before painting on an unknown option, a wrong type or a value out
of range, and never changes the artist's tool or options. Permanent identifiers: the method, its
keys and tokens, the hotkey command ids `tools.color_replacement` and `tools.cycle.brush`, and the
settings keys `tools/colorReplaceMode`, `tools/colorReplaceSampling`, `tools/colorReplaceLimits`,
`tools/colorReplaceTolerance`, `tools/colorReplaceAntiAlias`. Works at 8, 16 and 32 bits. Pinned by
`ui_script_replace_color_strokes_and_validation`.

2026-11-13 (addition): text on a path (GitHub issue 717, [path-text.md](path-text.md#scripting)).
`doc.addTextLayer(text, {path, pathRange})` sets the text along a copy of one open or closed
`PatchyVectorPath` contour in document pixels; `pathRange` is `{start, end}` in segment units
(the whole part names a segment of the contour, the fraction the place inside it) and defaults
to the whole contour. `path` excludes `area` and `box`. `layer.textPath` reads a detached
snapshot of the contour or `null` and is assignable (`null` leaves a rectangular text box);
`layer.textPathRange` reads and sets `{start, end}` (`null` on other layers);
`layer.flipTextPath()` reverses the contour. Each throws before any change on a contour that is
not one subpath of at least two anchors, on a range outside the contour, and on a layer that is
not editable text. Pinned by `ui_text_path_script_creation_range_flip_and_undo`.

2026-11-12 (addition): `doc.selection.selectColorRange(options)` is Select > Color Range (GitHub
issue 709, [color-range.md](color-range.md)): a soft selection from each pixel's own color.
Options: `range` (`"sampled"`, the default, or `"reds"`, `"yellows"`, `"greens"`, `"cyans"`,
`"blues"`, `"magentas"`, `"highlights"`, `"midtones"`, `"shadows"`; permanent tokens), `colors` and
`subtractColors` (arrays of `"#rrggbb"` strings, at most 32 in all; `"sampled"` needs at least one
color), `fuzziness` (whole number 0 to 200, default 40), `invert`, `operation` (`"replace"`, `"add"`,
`"subtract"`, `"intersect"`) and `sampleAllLayers` (default true). It throws on an unknown option,
range or color and on a value out of range, before the selection changes. Works at 8, 16 and 32
bits. Pinned by `ui_script_select_color_range_selects_by_color`.

2026-11-11 (behavioral): `doc.resizeCanvas` no longer leaves the Background's name and locks on a
layer that stopped being the Background (GitHub issue 701,
[background-layer.md](background-layer.md#canvas-changes)). With options, a resize that leaves the
Background pixels beyond the canvas makes it an ordinary unlocked layer named "Layer 0" (the
name in the user's language) that keeps every pixel, as Image > Canvas Size does; a resize that
only grows the canvas keeps the Background and fills as before, now whatever the Background is
named. Without options, any new size releases it the same way. Documents made by
`app.newDocument` have no Background and are unchanged. Pinned by
`ui_script_resize_canvas_keeping_pixels_turns_background_into_layer_0`.

2026-11-10 (behavioral): `addShape` with a `line` geometry centers the line's stroke unless the
appearance names an `alignment`; it was inside, where the stroke never showed past the line's
weight (local-051, [vector-tools-lines.md](vector-tools-lines.md#a-lines-stroke)). The other shapes keep
inside. A line's `arrowWidth` and `arrowLength` keep their 0 to 30000 px range; `updateShape`'s
weight scaling now stops a head at 30000 px, and a head longer than its line is drawn at its size
([vector-tools-lines.md](vector-tools-lines.md#a-head-longer-than-its-line)). Pinned by
`ui_script_vector_line_stroke_centers_and_heads_grow`.
