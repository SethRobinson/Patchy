# Vertical type and paragraph direction calibration

Split from [text-render-calibration.md](text-render-calibration.md): the Photoshop calibration of vertical type (tategaki) and right-to-left paragraph direction; the editing session for both is in [text-tool.md](text-tool.md).

## Vertical type (tategaki)

Photoshop 2026 captures: `local-test-fixtures/psd/ps2026_vtext/` (`capture_vtext.jsx`, PSD + PNG +
`manifest.jsonl` with DOM bounds). Four are committed as
`test-fixtures/psd/photoshop-text-vertical-{point,box,rotated-roman}.psd` and
`photoshop-text-rtl-hebrew.psd` (corpus digests pinned). Pinned by
`ui_vertical_text_matches_photoshop_capture` (ink within 1 px of PS's 67x92 point raster; skips
without MS Gothic) and `psd_vertical_*captures*` in tests/core.

- **Every glyph is upright, Latin included, by default**: "Hello" stacks H, e, l, l, o. Photoshop's
  "Standard Vertical Roman Alignment" lies Roman glyphs on their side instead: per run,
  `/BaselineDirection` 1 = upright (what PS writes by default), 2 = rotated; a run WITHOUT the
  key re-lays out rotated, so every vertical run Patchy writes carries it, and the Txt2 run's
  `/35` with the same values, which Photoshop 2027 goes by. Patchy: runs v7
  column 14 (`2` = rotated, written only then), `kTextRotatedRomanFormatProperty`, the
  Character panel's "Rotate Latin (vertical text)"; a rotated cell advances by the glyph's
  horizontal width and is drawn turned 90 degrees clockwise with its cap height ("H") centred on
  the axis, so the baseline runs half a capital left of it; CJK clusters stay upright either way
  (`vertical_text_letter_stands`). Cell pitch = FontSize x vertical scale (MS Gothic and Arial both
  advance 32 px per glyph at 32 px); whitespace advances by its horizontal width (a 32 px Arial
  space is 8.89 px of column, so "Hello World" spans 10 x 32 + 8.89). Tracking adds FontSize x
  tracking/1000 after every cell except a column's last (three cells at +200 = 96 + 2 x 6.4), whatever
  the scales.
- **Glyph placement in the cell**: centred on the column axis horizontally; the font's
  ascent + descent box centred vertically, baseline = cell top + (em - (asc + desc)) / 2 + asc.
  MS Gothic's box is exactly 1 em (ink 3 px inside the cell top), Arial's is 1.117 em (caps
  4-5 px below the cell top, ~0.84 em baseline).
- **Columns advance left by the max effective leading of the column before**, from the right side of
  its em box to the right side of the next one's: next axis = axis + em/2 - leading - next em/2
  (auto 1.2 x 32 = 38.4: second column left edge at -54.4; fixed 48: at -64). A column's em and
  leading are the largest FontSize and leading of its letters; the scales change neither.
- **Anchors** (`bounds` in the TySh, transform = the click): point text x in [-em/2, em/2]
  around the first column's axis; y in [0, h] for left (top), [-h/2, h/2] for center,
  [-h, 0] for right (bottom). The first column's axis is the anchor whatever the size of its first
  letter. Box text: transform at the frame's top-left, `/BoxBounds` [0 0 w h]; its columns are in
  "Boxes and areas" below.
- **Patchy raster = cell union + bleed** `vertical_text_bleed_for_size(size)` = ceil(0.25 x
  base size) on every side (psd/psd_text_runs.hpp, shared by the renderer and the Qt-free PSD
  writer), so for upright text `text_geometry_for_layer` recovers the anchor from the raster rect
  alone (`vertical_text_anchor_of_raster`): tx = right - bleed - em/2, ty = top + bleed + fraction x
  (height - 2 x bleed). That holds only while the layer's size is the largest in the first column
  and the raster is not cut to its ink ("Turned vertical text").
  Otherwise, and for letters wider than their column or off it, the renderer's own measure goes with
  the layer (`patchy.text.vertical_anchor`, "Letters off their column"); Photoshop moved the text 18
  to 36 px on its next layout without it.
- **TySh encoding**: descriptor `Ornt` enum `Vrtc`; engine data `/WritingDirection 2` in
  both the Shapes and Lines dictionaries and `/Procession 1` (horizontal: 0, 0). Nothing else
  in the engine data differs between a vertical and a horizontal save.
- **OpenType `vert`** rides on the render document's default font (`QFont::setFeature`; Qt 6.8
  char formats cannot carry features), so fonts with the table get their vertical brackets and
  long-vowel marks.
- **Acceptance (COM, September 2026)**: Photoshop 2026 opened the Patchy-authored
  `test-artifacts/vertical_text_check.psd` (written by
  `ui_vertical_text_recommit_keeps_origin_and_round_trips_psd`, dialogs suppressed), read the
  layer back as `orientation:vertical` with bounds [-54.4, -32, 16, 32] (its own convention for
  centred two-column text), and a forced type re-render landed the two columns within 4 px of
  Patchy's ink.

### Scales

Photoshop 2027 captures (COM, December 2026: upright, rotated and mixed runs, 25% to 200%, Arial and MS
Gothic, point, box and area text):

- **The Character panel's horizontal scale stretches a letter across the column, the vertical one along
  it**, whether it stands or lies on its side. An upright cell is FontSize x vertical scale long, a
  rotated one its glyph width x vertical scale. A space is its width x horizontal scale long, on its
  side x vertical scale.
- **The TySh holds the two exchanged for every letter drawn upright**: `/HorizontalScale` is the panel's
  vertical scale and `/VerticalScale` its horizontal one, also for the CJK letters of a run on its side,
  where Photoshop cuts the TySh run. Letters on their side have them as the panel shows them. The Txt2
  style keys `/6` and `/7` are always the panel's, and Photoshop goes by those.
- **Patchy** keeps the panel's values in its runs. The reader takes them from the Txt2 object, or
  exchanges the TySh's back (`vertical_text_runs_with_panel_scales`); the writer exchanges and cuts like
  Photoshop (`vertical_text_run_pieces`). A letter on its side gets its font's size from the horizontal
  scale (`turn_scales_of_letters_on_their_side`) and is drawn scaled along the column
  (`VerticalTextCell::scale_along`): a font stretch is not exact, a word came out 8% too long.
- **Files from before Patchy did this** are known by Patchy's TySh signature with `/HorizontalScale`
  written first, or alone; the writer now puts both keys in every such run, `/VerticalScale` first
  (`engine_scales_are_photoshops`), so never reorder them. The old look stays: upright letters were
  drawn right, and the pair of letters on their side is exchanged on reading.

### Boxes and areas

Photoshop 2027 captures (COM, December 2026, 18 fonts, 12 to 96 px). `VerticalColumnMeasure`,
`VerticalColumnFlow` and `VerticalTextParagraph` (ui/text_layout.hpp) hold the rules; boxes and areas
share them:

- **The first column's axis is d - H/2 from the right side**: d and H are the heights of the letters
  "d" and "H" (`photoshop_ascender_fraction`, `photoshop_cap_height_fraction`), each the largest in the
  column. So the baseline of letters on their side is one "d" from the side, the rule of a horizontal
  box's first line. In ems: Arial 0.358, Calibri 0.3605, Segoe UI 0.390, Georgia 0.4095, Times New Roman
  0.3635, Verdana 0.3965, Impact 0.3955, Cambria 0.365, Consolas 0.371, MS Gothic 0.3848, MS Mincho
  0.3731, Yu Gothic 0.3885, Meiryo 0.4006, Microsoft YaHei 0.4211, Comic Sans 0.4065, Courier New 0.3275.
  Leading, tracking and the scales change nothing; an empty first paragraph counts with its own size.
- **A column shows only when its em box is whole inside the frame**: axis - em/2 at or right of the
  frame's left side, the em without its scales. The first one that does not fit is hidden with every
  column after it. Patchy always shows the first column of a box, as it does a box's first line.
- **Words**: a column starts after a space, or between two letters of which one is CJK. A hyphen, a
  slash, a dash, "!" and a soft hyphen are no place to break, and there is no kinsoku. The spaces at the
  end of a wrapped column take no room, in the alignment either.
- **A word that does not fit** goes on whole to the next column, or the next part of a column cut in two
  by the area, that holds it, passing by the ones that do not. One that none of the rest holds is split:
  from the first that takes a letter on, each takes what fits, and what is left is a word again.
- An area's column needs room for 90% of the cap height about its axis (`VerticalAreaColumns::spans`).
- Unmeasured: spacing before and after paragraphs between columns (no effect in the captures made).

Tests for both parts: `tests/ui/text_vertical_photoshop_tests.cpp`, `psd_vertical_*scales*`,
`ui_text_area_concave_flow_alignment_and_vertical`; fixture `photoshop-text-vertical-scales.psd`.

### Letters off their column

Photoshop 2027 captures (COM, December 2026: point, box and area text, upright and rotated Roman,
CJK, sizes 40 to 80 px, both scales, tracking, a scaled and a turned layer):

- **A baseline shift moves a letter across its column**, raised to the right, lowered to the left,
  one pixel for one pixel whatever the letter's size and scales, along the turned axis on a turned
  layer. Columns, their pitch, the cells, the other letters, wrapping, the anchor and the frame stay
  where they are. Later letters paint over earlier ones.
- **A shifted letter is drawn whole** past the side of its box or area; a column hidden as overflow
  stays hidden, also when a shift would bring its letters into the frame.
- **A superscript or subscript** is drawn at 58.3% in a cell of that size (0.583 x FontSize x
  VerticalScale, tracking scaled alike), while the column keeps the full em and leading. It moves
  0.333 x FontSize x HorizontalScale to the right or left, and one that stands upright then 0.1665
  of the same further left: +0.1665 and -0.4995 net. A rotated Roman one has no such offset. The
  letter's own baseline shift adds to it.
- **The scales above are the Character panel's** ("Scales" above).
- **`bounds` of point text** in the TySh is the union of the full em boxes, the shifted ones at
  their shifted place; box text unites that with the frame.
- **Patchy**: `VerticalTextCell::shift` and `em` (ui/text_layout.hpp). The raster grows at its sides
  to hold such letters (`VerticalRenderPlan::local_rect`; `layout_rect` is the raster without them),
  so its size no longer tells the anchor. The render measures it
  (`TextLayoutMetrics::vertical_anchor`), the layer keeps it as `patchy.text.vertical_anchor` ("x y"
  from the raster's corner) and `vertical_text_raster_place` (psd_text_write.cpp) reads it. Only
  layers whose raster does not tell the anchor have the key (`vertical_anchor_needed`); the others
  write the same bytes as before.
- Tests: `tests/ui/text_vertical_baseline_shift_tests.cpp`.

### Turned vertical text

Point text that is turned, slanted, flipped or scaled (Photoshop 2027 captures,
`photoshop-reset-transform.psd` and COM, December 2026):

- **The TySh transform is the layer's whole matrix with the anchor as its translation.** `bounds` and
  `boundingBox` stay those of the upright text around that anchor, whatever the matrix. The tail is
  the raster's rectangle on the page, Patchy's convention for all text.
- **The raster of such a layer is cut to its ink and turned, so it cannot tell the anchor.** Every
  render of vertical point text records the anchor and the letters' cells in the text-local space that
  `patchy.text.transform` maps (`patchy.text.vertical_place`, `TextLayoutMetrics::vertical_place`,
  measured back through the transform with the whole-pixel rounding of the drawing). A Free Transform, a
  layer or image flip and a quarter turn compose onto that transform and leave the record true, whether
  or not they draw the text again. `place_turned_vertical_text` (psd_text_write.cpp) maps it.
- **Without the record** a layer with the file's keys (`patchy.psd.text.transform`) has its anchor at
  the origin of that space, so a render through another transform than the layer's own must reset the
  record (`rerender_text_layer_through_stored_transform`, `stand_text_layer_upright`). A layer with
  neither gets it from the letters it shows, good to a few pixels.
- **Upright text keeps the raster rule** and its bytes. The record is used only where the raster is
  smaller than the letters' cells or says another anchor by more than a pixel: text scaled evenly, whose
  scale went into its size, was drawn again and cut to its ink.
- **The session's frame** is that of the whole layout, not of the ink: the band that resizes it would lie
  on the letters at its edge.
- **Opened again**, turned text is placed by the file's anchor, not by its ink
  (`vertical_text_transform_by_anchor`), and a session holds the first column there while columns are
  added. Photoshop's own raster still pins the first render, as for upright text.
- Files Patchy saved before December 2026 have an upright matrix for such text. The turn is not in the
  file: they open as before, looking turned until the text is drawn again.
- Tests: `tests/ui/text_vertical_turned_tests.cpp`, `psd_vertical_text_turned_keeps_its_transform`.

## Paragraph direction (right-to-left)

`patchy.text.paragraph_runs` v4 appends column 9 (`auto`/`ltr`/`rtl`), written only when a
paragraph carries an explicit direction. Photoshop keeps its `directionType` OUTSIDE the TySh
(captures `rtl_hebrew_dir_rtl.psd` and `_ltr.psd` differ only in bounds): the Txt2 paragraph
sheet's `/33` (0 left to right, 1 right to left; [txt2.md](txt2.md)). Photoshop's default engine
already reorders Hebrew and shapes Arabic (captures `rtl_mixed.png`, `rtl_arabic_left.png`), as
Qt does.

**Photoshop has no auto direction, and its alignment follows the direction** (GitHub issue 683,
PS 2026 COM grid on This PC, November 2026: Hebrew and Arabic, point and 300 px box text, each
direction with left, center and right). A paragraph is left to right unless `/33` says 1, even
when it is all Arabic, and `/Justification` is relative to that direction: in a right-to-left
paragraph 0 ("left") sets the text against the box's RIGHT edge and 1 ("right") against the left,
and point text extends left of its anchor. That is Patchy's own model (alignment is logical, Qt
mirrors it in a right-to-left block) EXCEPT for auto, which resolves by the first strong
character: an Arabic paragraph Photoshop lays out left to right and right aligned came out right
to left, so its right alignment landed on the left and its runs reordered. So:

- **The reader** (`apply_paragraph_composers`, psd_layer_records.cpp) takes the direction of the
  Txt2 paragraph run (own sheet, parent sheet, `/1/3`); `/33 1` reads `rtl`. A TySh key is used
  only when the layer has no Txt2 object: Patchy's `/ParagraphDirection`, or Photon Studio's
  `/Direction` (Photoshop ignores both; a Photon Studio 1.70 file with `/Direction 1` beside
  `/33 0` opens left to right in Photoshop, so it does in Patchy). A paragraph left without a
  direction stays `auto` when its first strong character is left to right (auto lays it out the
  same, and Latin files keep their metadata) and becomes `ltr` when it is right to left.
- **The writer** (`text_engine_inputs_for_layer`) resolves an auto paragraph whose first strong
  character is right to left to `rtl`, in the TySh key and `/33` alike, so Photoshop draws it the
  way Patchy did and a reopen keeps it. `first_strong_text_direction` (psd_text_runs.hpp) is the
  shared bidi default: a table of strong letters, not the full Unicode database.
- **Justified right-to-left lines fill the frame to both edges** (Photoshop 2026 render of the
  reporter's Hebrew file: lines span columns 16 to 383 of a box at 16 to 384; Qt's stopped at
  378 to 380). Patchy spreads them over their word spaces itself, Arabic included
  ([text-tool-alignment.md](text-tool-alignment.md#justify-modes)). Kashida insertion, digit sets, Justification
  Alternates and diacritic positions are kept in the PSD and not drawn
  ([txt2-kept-settings.md](txt2-kept-settings.md)).
- **Indents are on the paragraph's sides** (GitHub issue 683, the reporter's "Indent left 40pt,
  Indent First Line 20pt" layer: `/EndIndent 40`, `/33 1`, Photoshop's raster has the 40 pt on the
  left and the first-line indent on the right). Photoshop's `/StartIndent` and `/EndIndent` (Txt2
  `/2`, `/3`) are start and end indents; Patchy's paragraph runs (columns 4 and 5), the Paragraph
  panel and `textParagraph` hold left and right ones, which Qt lays out by side, and Qt puts the
  first-line indent on the start side as Photoshop does. `swap_right_to_left_paragraph_indents`
  (psd_text_runs.hpp) swaps the two for every right-to-left run, in the reader after the direction
  is settled and in the writer after auto is resolved, so both blocks get them back.
  Tests: `psd_issue_683_rtl_indents_are_photoshop_start_and_end_sides`,
  `text_engine_issue_683_reporter_settings_survive_an_edit_if_available`,
  `ui_issue_683_rtl_left_indent_stays_left_after_a_box_resize_if_available`.
- Tests: `psd_issue_683_direction_reads_txt2_and_photoshop_default`,
  `psd_issue_683_reporter_files_read_direction_if_available` (`local-test-fixtures/psd/issue-683/`:
  the reporter's Photoshop file, his Patchy 1.29 resave with right to left set, his Photon Studio
  1.70 file), `ui_issue_683_arabic_psd_rerenders_right_aligned_if_available`.
