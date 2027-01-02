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

2027-01-02 (addition): the panel name `"glyphs"` of `patchy.ui.panels` and its calls: Window > Glyphs
([glyphs-panel.md](glyphs-panel.md)). Permanent identifier. Pinned by `ui_glyphs_panel_opens_from_the_window_menu`.
2027-01-02 (behavior): calls that write a layer's pixels (`fill`, `fillRect`, `setPixels`, `drawStrokes`,
`fillPath`, `strokePath`, `applyFilter`, `applyCameraRawFilter`, `applyPlugin`, `applyGmic`, `replaceColor`,
`eraseBackground`, `magicErase`, `redEye`, `removeObject`, `addInvisibleWatermark`, `patchy.perspective`) throw on
a Photoshop adjustment layer Patchy only keeps; before, they painted onto it, and Photoshop did not show the paint
([adjustment-kinds-placeholders.md](adjustment-kinds-placeholders.md)). Pinned by
`ui_script_kept_adjustment_pixel_calls_throw`.
2027-01-02 (addition): `listStart` in `layer.textParagraph` and the `paragraph` option of `addTextLayer`: the number
the first numbered paragraph has, 1 to 9999, or 0 for automatic ([text-lists.md](text-lists.md#start-numbers)).
Permanent identifier. Pinned by `ui_script_text_paragraph_list_start`.
2027-01-02 (addition): `layer.textFitLines` and the `fitLines` option of `addTextLayer`: `true`, or any of `width`,
`wordGap` and `lineGap` ([text-fit-lines.md](text-fit-lines.md)). Permanent identifiers. Pinned by
`ui_script_text_fit_lines` and `ui_text_fit_lines_refusals`.
2027-01-02 (addition): `list` and `listLevel` in `layer.textParagraph` and the `paragraph` option of `addTextLayer`:
bullets and numbering ([text-lists.md](text-lists.md)). Permanent identifiers: the field names and the style names
`"none"`, `"number"`, `"number01"`, `"number001"`, `"upperAlpha"`, `"lowerAlpha"`, `"upperRoman"`, `"lowerRoman"`,
`"bullet"`, `"dash"`, `"circle"`, `"square"`. Pinned by `ui_script_text_paragraph_lists`.
2026-12-28 (behavior): `document.crop`, `perspectiveCrop` and `trim` also crop a folder's own raster and vector
masks, and `resizeImage` and `resizeCanvas` its vector mask; before, those stayed where they were
([crop-tool.md](crop-tool.md)). Pinned by `folder_masks_follow_whole_image_changes` and
`folder_vector_masks_follow_whole_image_changes`.
2026-12-20 (addition): the `palette` save option of `.gif` and palette `.png` (`exportAs`, `saveAs`,
`encodeForWeb`): `"optimized"` (the default), a built-in palette id, or an array of 1 to 256 `"#rrggbb"` colors
written as they are ([web-export.md](web-export.md), "GIF Options"). Permanent identifier. Pinned by
`ui_script_export_as_palette_keys`.
2026-12-20 (addition): `patchy.ui.toolPalette.position`, Window > Tool Palette Position: `"left"`, `"rightEdge"` or
2026-12-20 (addition): `patchy.ui.toolPalette.position`, Window > Tool Palette Layout: `"left"`, `"rightEdge"` or
`"besidePanels"` ([tool-palette-position.md](tool-palette-position.md)). Permanent identifiers. Pinned by
`ui_tool_palette_moves_to_each_position`.
2026-12-20 (behavior): `patchy.ui.zoom` and `patchy.ui.zoomTo` no longer go below the zoom at which the active
document's longer side is 8 screen pixels (never above 100%; 0.01% stays the floor for documents 80000 px or
longer), like every other zoom path ([view-navigation.md](view-navigation.md)). Before, every document reached
0.01%. Pinned by `ui_script_ui_view_zoom`.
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
