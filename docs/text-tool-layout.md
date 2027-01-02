# Text layout plan and transforms

Split from [text-tool.md](text-tool.md): the line plan that draws a text layer and answers caret, selection and hit-testing, the layout metrics handed to the PSD writer, and how document geometry operations keep each text layer's transform in sync.

## One layout authority (src/ui/text_layout.hpp)

The renderer draws a text layer by walking a LINE PLAN (one `QTextLine` per visual line with the
origin it is drawn at) rather than letting QTextDocument place the lines, because Photoshop's
leading model moves baselines off Qt's natural spacing. `text_layout.hpp` owns that plan and is
the single geometric authority: `photoshop_text_layout_plan` / `boxed_text_render_plan` produce
it, and `TextLineGeometry` reads the same plan back for caret rects, selection rects and
hit-testing. Built with the render pass's `boxed` / `photoshop_layout` flags, its answers agree with the
drawn glyphs.

Caret and selection geometry MUST go through `TextLineGeometry`, never Qt's natural
`blockBoundingRect` origins: those drift roughly (leading - Qt line spacing) px per line on a
PS-model layer (pinned by `ui_psd_text_caret_follows_photoshop_leading`). `BoxTextLineRenderItem::block_position` exists only for this:
`QTextLine::lineNumber()` is block-local. Caret lookup resolves the owning block FIRST (as
`QTextDocument::findBlock` does): a document-wide line scan answers the previous block for a
position at the start of the next one.

**The caret layout must be built with the same SCALES as the render pass**:
`build_text_editor_document_space_layout` mirrors `update_text_editor_preview` argument for
argument (`metric_scale` AND the PSD-frame `layout_scale`, `text_editor_size_display_scale` when
`photoshop_layout && usesPsdTextFrame`). A frame session keeps its runs in raw engine units and
folds the frame's vertical scale in only at render time, so a default `layout_scale` of 1.0 lays
the caret out at the raw size while the glyphs draw scaled
(`ui_psd_frame_text_highlight_matches_scaled_glyphs`).

**A face's natural width is `QFont::AnyStretch`, never stretch 100.** Qt synthesizes
request / face width class, so a Condensed face (width class 75) asked for stretch 100
stretches 133 percent. Every advance-ratio reference in text_document.cpp and text_render.cpp
(`set_stretch_for_advance_ratio`, `scale_font_width`, `dominant_run_width_residual`, the
pixel-aligned glyph drawer) measures against AnyStretch; measuring against 100 stretches an
unstretched condensed line a third wider than the caret layout
(`ui_title02_tracked_legacy_text_caret_matches_glyphs_if_available`,
`ui_psd_text_tracking_click_lands_on_glyphs`). The stretch that is asked for counts the class too
(`font_width_class_stretch`): 50% of Impact is stretch 38, and 101 is a third wider than its own width.

**A stretch can also change the face**: asked for less than about 87, Arial goes over to the Arial Narrow
installed beside it and comes out a tenth too wide (Bahnschrift does the same). `set_stretch_for_advance_ratio`
names the face the letters had (`keep_font_face_when_stretched`), only on a font that would change it. In a
session a new size, family or face is merged over the letters' font, so it ends with
`restore_text_editor_glyph_scales`: the pixel size holds the vertical scale and the stretch belongs to the old
face (`ui_text_session_glyph_scales_follow_a_new_size_font_and_face`).

A paragraph separator (no fragment) is the NEXT block's `charFormat()`, a blank paragraph's
only format: copying, rescaling, substituting or serializing char formats must cover
separators, or committed blank lines lose their size and leading
(`ui_text_blank_lines_keep_fixed_leading`, `ui_duke_psd_text_runs_survive_reedit`).

Mouse hit-testing goes through the same plan, never `QTextEdit::cursorForPosition`.
`MainWindow::handle_text_editor_viewport_mouse_event` intercepts left press/drag/double-click for
the flat case and `TransformedTextEditOverlay::cursor_position_for_overlay_point` the transformed
one, both ending at `TextLineGeometry::position_at`. `ui_psd_text_click_returns_to_the_caret_it_drew` pins the round trip. Double-click
selects the word; a third click inside the double-click interval selects the visual line
(`TextLineGeometry::line_range_at`, trailing whitespace trimmed; tracked via the
`patchy.textTripleClick*` properties; GitHub issue 74, `ui_text_triple_click_selects_the_line`). The editor widget
is SIZED from that layout too, never `QTextDocument::size()`: its rect is its hit area, and a
line past a too-short bottom edge clicks through to the canvas (focus-loss auto-commit) (`ui_transformed_text_click_returns_to_the_caret_it_drew`).

## Where a line wraps

Where a line wraps by itself, its end and the start of the next line are one position in the text and two
places on the page. `TextPlace` is a position plus `line_end`, which names the end of the earlier line;
without it the start of the later one is meant. Anywhere else, after a line break too, a position is one
place and `line_end` changes nothing.

- **The cursor stands at the start of the later line**, where the next letter goes: after an arrow key,
  after typing, in composed text.
- **It stands at the end of the earlier line where something said so**: a click past that line's end, End,
  Up and Down that come out there. The session keeps the position in `kTextEditorCaretLineEndProperty`.
  `set_text_editor_cursor` writes it, and every click or key that names a place on the page goes through
  that; the cursor's next move clears it. What is typed there still goes where the text flows, most often
  to the next line.
- **A selection's cursor stands at the selected letters**: at its end on the earlier line, at its start on
  the later one.
- **A line that wraps after a space ends in front of that space**, for clicks and End, as in Qt. So only a
  wrap without one needs the mark: after a hyphen, in Chinese and Japanese, inside a long word in vertical
  text (horizontal boxes never break a word; it runs over the edge).

Read the place with `text_editor_caret_place`, and hand both halves to `caret_rect`, `line_range_at` and
`column_axis_at`. `place_at` answers a click with the place on the line that was clicked; `xToCursor` alone
does not, since it steps back a letter past the right end of every line but a paragraph's last. In
right-to-left text its rounding is off on every line: a click a few pixels inside a letter already names the
letter's far side. Columns of a vertical area that share an axis are told apart by y.

**Home, End, Up and Down go by the drawn lines** in all horizontal text but text on a path
(`text_editor_drawn_line_target`), with Shift too: the widget's own document can wrap elsewhere (a list, a
shape, another zoom) and knows one place at a wrap. Up and Down pass over the other spans of a row of area
text. In vertical text clicks and the cursor follow the same rules by columns, but Home and End are still
Qt's own and go to the ends of the paragraph. Tests: `tests/ui/text_wrap_caret_tests.cpp`.

## Letters off their line

A baseline shift, a superscript or a subscript draws letters off the line that holds them
(`kTextBaselineShiftFormatProperty` in the render document, where
`apply_text_character_styles_to_document` folds the two scripts in), and `TextLineGeometry` follows
them. `from_lines` keeps each line's shifted runs (`ShiftedLetters`; neighbours with one shift are
one run); a line without any takes the plain code, so text without a shift gets the same rects,
caret and hits (`ui_text_box_without_baseline_shift_edits_as_before` compares them with a copy of the
plain rules).

- **Highlight**: a line's rect splits where the shift changes. A shifted run's rect is its own font's
  height about the baseline it is drawn on, not the line's height moved, so a small superscript or a
  small raised word gets no band of the largest letter's size. The rects can overlap, so both editors
  fill them as one shape. A shifted space takes the band of the letters beside it, and so does an
  unshifted one on a line without unshifted letters (`highlight_runs`), or it would mark an empty
  place; its caret keeps its own shift, and both places can be clicked.
- **Caret**: at the letter before it, whose format typing continues, or the paragraph's first letter;
  a blank paragraph with a shift has a shifted caret.
- **Hit test** (`line_under`): raised letters can stand in another line's band. On shifted letters, the
  letters whose middle is nearest in height win, the earlier line on a tie; a caret's middle is its
  letters' middle, so a click on it returns. On other letters the lines' own bands answer as they do
  without a shift. The room a raised run left still belongs to its line. Past a line's end its last
  letters' height counts.
- `bounding_rect` and the box do not move: a shift never resizes the editor widget.

So shifted letters can lie outside the box, where the flat editor widget can neither paint nor be
clicked. `update_text_editor_flat_letters` then lends the session a `TransformedTextEditOverlay`
that covers only those letters (`configure_shifted_letters`; `patchy.transformedPreviewOverlayActive`
stays false): highlight, caret, presses and drags there; everything else stays with the flat editor.
It lies over the corner rotate zones and under the handles and bands. A transformed, area or path
session adds the letters to its own mask (`shifted_letter_polygons`) and hits them after its handles
and before its rotate zones. Tests:
`ui_text_box_baseline_shift_highlight_follows_letters`, `_caret_stands_at_the_letters`,
`_clicks_hit_the_letters`, `_flat_session_follows_the_letters`, `_slanted_session_follows_the_letters`,
`_highlight_fits_superscript`.

**Vertical text** follows the same rules turned by 90 degrees: shifted letters stand right or left of
their column ([calibration](text-render-calibration-vertical-rtl.md#letters-off-their-column)), a
rect is as wide as its letters, and where columns overlap the shifted letters whose middle is
nearest across the columns win, the earlier column on a tie (`column_under`). A column without
shifted letters takes the plain code. A format that waits at the caret moves the caret to where the
next letter will stand. Such letters move the ink's edges without the column, so the ink cannot
place the text: a session on Patchy's own layer is placed by its document point alone, a scaled layer's
too (`text_editor_placed_by_vertical_anchor`), one on an imported layer keeps the anchor from the first
such letter on (`held_vertical_text_transform`), or from the start where its ink is a pixel off the
file's own column (`photoshop_vertical_column_transform`), and a PSD Patchy saved with such letters is
placed by the file's anchor (`vertical_text_transform_by_anchor`), as turned or scaled text always is. A picture from before Patchy drew the
shift shows the letters in their column: it is matched to a render that has them there too
(`source_ink_shows_level_letters`, for boxes `pin_vertical_box_to_level_letters`). Tests: `ui_vertical_baseline_shift_*`,
`ui_vertical_text_without_baseline_shift_edits_as_before`.

## The typing format

Letters of one text can differ in size, baseline shift, font and every other setting, so each edit has to say which
format its letters get:

- **Text in place of a selection takes the first selected letter's format** (`text_editor_reference_format`, the one
  the options bar shows), whichever way the selection was dragged, and what is typed after it goes on in that format.
  This covers typed letters, Return, a paste, Lorem Ipsum and an input method. After Delete, Backspace or a cut the
  format waits at the caret until the caret moves (`text_editor_waiting_format`); a zoom rescales it. Qt's own insertion
  takes the format before the cursor: the last selected letter's after a drag forward, the letter's in front of the
  selection after a drag backward. So `InlineTextEdit` sends every key that replaces a selection through
  `replace_text_editor_selection`, and `insert_composition` does the same for composed text.
- **At a caret** a letter goes on with the one before it, the first of a line with the letter after it, and the first of
  an empty line with the line break before it.
- **A setting changes one thing about each selected letter.** Never call `QTextEdit::setCurrentCharFormat` where letters
  may be selected: it gives all of them one format, sizes and shifts included. `set_text_editor_typing_format` leaves a
  selection alone.
- **The caret stands where the next letter will.** With a format waiting there, `text_editor_caret_document_rect` lays
  the text out with one letter typed and takes the height and the place from it.

One replacement is one Undo step, composed text included. Letters nobody touched keep their formats. Tests:
`tests/ui/text_session_typing_tests.cpp`.

## Where point text stays

Point text keeps its first baseline, and its line starts (left), middles (centred) or ends (right), where the
session's first render had them, whatever is typed or restyled. `record_text_editor_first_render` keeps that render's
baseline, ink width and justification point (`TextLayoutMetrics::anchor_x`; the ink's own middle is off it where a line
starts with spaces). Never place a later render by its ink: a taller or a raised letter, or another font, then moves the
whole text.

- **Upright text at scale 1** goes through `anchored_text_transform_for_pixels` (whole pixels).
- **Scaled, turned or slanted text** goes through `hold_transformed_point_text_in_place`: the first render's transform
  plus that shift, for a layer from a file and for one Patchy drew alike. It also gives the overlay the letters' own
  rect for the box; the editor widget's rect is far taller where letters are shifted.
- **The first render of a layer from a file** takes the file's place for it
  (`psd_point_text_local_bounds_transform_for_pixels`). A slanted or turned layer's declared ink box is the upright box
  around slanted letters, whose corner can be several pixels from the letters' own. Text Patchy saved goes by the
  file's `bounds` instead, whose top left is the layout's own corner (`patchy_saved_point_text_origin`): the anchor
  alone is a few pixels off the letters where an imported layer kept Photoshop's (`kLayerMetadataTextFileAnchor`).
  Photoshop's own text goes by its anchor (first baseline, justification point) where that agrees with the ink box
  within 1.5 text-local pixels. A warped layer's stored box is measured from that anchor as well (`warped_text_session_transform`).
  A file with no boxes (Photoshop CS era) goes by its raster (`psd_point_text_document_bounds_transform_for_pixels`),
  where a slanted or turned layer takes the anchor too: the mapped box of slanted letters is wider than their ink, so
  matching the two put a slanted title 2 px beside Photoshop's.

The render can move the origin, so `update_text_editor_preview` moves the editor widget after it, and
`text_editor_caret_document_rect` allows for the move a waiting letter will cause. Tests:
`ui_text_session_transformed_point_text_stays_in_place`,
`ui_text_point_psd_turned_text_moves_with_free_transform_after_reopening`, `ui_text_session_caret_shows_where_the_next_letter_goes`, and
the `ui_font_list_preview_stages_agree_on_*` tests, which compare a hovered font, the pick, the applied layer and the
saved file opened and edited again.

## Entry drags and the render plan

The Type-tool press that OPENS a session on an existing layer goes to the canvas, so Qt delivers
that gesture's drag there, not to the new editor. The canvas forwards it
(`dragging_text_entry_selection_` to `MainWindow::extend_text_entry_selection`), so one
press-drag enters and selects (`ui_text_press_drag_from_outside_session_selects_range`).

`render_text_pixels_with_local_rect` = `build_text_render_plan` (layout, line plan, local rect,
post-fold residual transform) + `draw_text_render_plan(plan, QPainter&)`. The raster path draws
the plan into a QImage; `draw_text_layer_to_painter` (`ui/text_layer_painter.hpp`, editable PDF
export) draws the same plan through the layer's canonical text transform, so PDF text lands on
the raster. Keep the two consumers on one plan. `local_rect` is text-local (origin = line start and
first line top = the transform origin) and starts left of or above (0, 0) when glyph ink
overhangs, so placements add `local_rect.topLeft()` to the transform translation; the buffer
corner is not the pen ([text-render-calibration-pixel-grid.md](text-render-calibration-pixel-grid.md), "Glyph ink").
The render also returns the plan's layout
metrics (first baseline, box baseline inset, auto-leading fraction); every caller storing the
pixels on a layer hands them to `store_text_layout_metrics` for the PSD writer
([text-render-calibration-patchy-authored.md](text-render-calibration-patchy-authored.md), "re-renders where Patchy drew it").

`TextRenderPlan` declares its owning `TextRenderDocument` before its line handles, so the handles die first. Handles are valid only while that document lives without relayout. `build_text_render_document` must finish `setTextWidth` before building any plan.

## Auto leading handed to Photoshop

The PSD writer sends one paragraph `/AutoLeading` fraction per layer
(`kLayerMetadataTextAutoLeading`, from `text_layout_metrics_for_plan` at render time):
Qt's baseline pitch between the first paragraph's first two lines (else the first line's height)
over the largest run size on those same lines, never the layer's largest run (a large spacer
paragraph elsewhere would shrink the fraction and Photoshop would stack the other lines too
tightly). Test: `ui_script_text_auto_leading_ignores_spacer_paragraphs`.

## Document geometry operations follow the text transform

Every operation that remaps document space (Image Size, Canvas Size, Crop to Selection, Rotate
Left/Right/Arbitrary, layer Flip Horizontal/Vertical, Shift Seams) composes its matrix
onto each text layer's `patchy.text.transform` (`compose_text_layer_transform`,
document_geometry.cpp) BEFORE mutating the layer, so the implicit case can materialize
translate(bounds) from pre-operation bounds. A layer with no stored transform gets one only under
a matrix with a linear part; a pure translation already rides in the bounds. Without it the next
metadata re-render (an edit commit, `--append-text`, a PSD save) used the stale transform.
`ui_*_keeps_text_transform_in_sync` and `ui_layer_flip_keeps_text_mirrored_across_reedit` pin
each operation with a no-change re-edit. `patchy.psd.text.*` stays untouched on purpose: it is
the import snapshot, and diverging from it routes the PSD writer off the templated TySh (and
turns off the PSD-frame edit session via `layer_patchy_text_transform_overrides_psd_source`).

Image Size RESAMPLES, so composing the matrix is not enough: after the resized document is
swapped in, `resize_document_image` (dialog, `doc.resizeImage` and MCP) runs
`rerender_text_layers_through_transforms`, which re-renders every text layer whose transform
carries scale with the free-transform commit's rules (`rerender_text_layer_through_stored_transform`):
Patchy-authored point AND box text fold the vertical scale into the size, per-run sizes,
baseline shifts, paragraph metrics and frame dims (`fold_text_transform_scale_into_font_size`) and re-rasterize
through the residual; installed-font PSD point text re-renders crisp through the glyph-aligned
transform; everything else keeps the resampled raster and its raster status. The options bar
derives its displayed size from the transform's vertical scale for ANY layer, so documents saved
in that split state edit at the effective size (`ui_image_size_dialog_*`,
`ui_split_state_text_size_spin_shows_effective_size`).

Negative-determinant (flipped) transforms are ordinary transforms everywhere: the free-transform
commit composes the signed delta, the crisp re-render draws THROUGH the mirrored matrix, and the
drag preview's source blit applies the scale signs like the proxy path
(`ui_point_text_flip_transform_mirrors_and_survives_reedit`: flip, re-edit, flip back).
