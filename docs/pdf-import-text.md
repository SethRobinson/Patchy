# PDF import: where text lands

Part of [pdf-import.md](pdf-import.md): how the editable import ("Editable shapes and text") decides what is one text layer, and how it keeps that text where the file puts it when the font that draws it is not the file's.

A PDF has no paragraphs and no words. It places glyphs: each show-text operator starts at a matrix and moves the pen by the widths of the file's own font. A PDF viewer follows those positions glyph by glyph, with whatever font it draws. An editable text layer is laid out by the font that draws it, so the import has to carry the file's positions over.

## Runs join across show-text operators (issue 778)

Illustrator 9 and Qt's PDF engine write every letter as its own `Tj` with a `Td` between. The interpreter keeps the run open after its operator (`Interpreter::open_run_`) and the next `Tj`, `TJ`, `'` or `"` continues it when `continues_open_run` holds: the same font resource (with widths: without them the pen position is unknown), size, `Tc`, `Tw`, `Tz`, render mode, fill and stroke paint, blend mode and clip, the same glyph matrix apart from its origin, and a start within `kRunJoinAlongEm` (0.15 em) of where the run's advance ended and `kRunJoinAcrossEm` (0.01 em) of its baseline, measured in the run's glyph space so `Td`, `Tm`, `cm` and a new `BT` all compare alike. The distance is kerning and folds into `intended_width`, so the layer keeps the first letter's position and the line's exact width. A wider gap on the same baseline (a word gap written as a move, a tab, a column), a step back, a line below or any style change starts a new run; anything painted in between ends the run first, so layer order is page order; invisible text (modes 3 and 7) stays one run per operator. The export post-pass `merge_glyph_runs_in_qt_pdf` still matters: it writes the exact kerning for gaps too wide to join.

## Letters at other heights are steps of one run

Letters of one line set at different heights are one run, not one layer per letter (issue 778's "RÉPUBLIQUE", ten point-text objects of one letter each, every one at its own height and letterspaced). `continues_open_run` returns a step when the next operator starts where the pen is but higher or lower:

- The text rise is part of the glyph matrix, so a `Ts` and a moved origin compare alike. The height is compared with the letter before: at most `kRunJoinStepEm` (0.75 em) from it and `kRunJoinRiseEm` (1 em) from the run's first baseline. A line below is a whole leading away and starts back at the margin, so it never qualifies.
- A step may not start behind the pen (`kRunJoinStepBackEm`, 0.05 em): a shadow or a faked bold drawn over a letter stays its own run.
- With a kerning-sized gap any operators join this way (a raised letter, a same-size superscript). With a wider gap, up to `kRunJoinSpacedAlongEm` (1 em), only two operators of one glyph each join, and only together with a change of height or in a run that already has one. Words placed apart at different heights are labels and stay separate layers; letters spaced out on one baseline are still a word gap, a tab or a column.

The run carries `TextRun::steps`: for each stretch the byte it starts at, its height above the first baseline and the space the file leaves before it, in the units of the font size. `stepped_style_runs` (pdf_document_io) writes one style run per stretch with the height as its baseline shift (runs column 15, Txt2 `/9`, TySh `/BaselineShift`) and the gap as tracking on the character before it, which is where Patchy and Photoshop add tracking: after a character. The layer is the first letter's: its matrix, its baseline.

## The baseline and the first letter

`MainWindow::render_pending_pdf_text_layers` draws each run through the reader's glyph matrix (`patchy.pdf.text_xfrm`: glyph space, em 1, baseline at the origin, y up). The bridge from the layout's local space moves the first letter's origin to zero. That origin is read from the layout the render draws (`measure_pdf_text_line`: `cursorToX` of the line's start, and the line's y plus its ascent), never from a `QFont` of the family name. For a missing family the renderer draws the substitute table's pick ([font-resolution-missing-fonts.md](font-resolution-missing-fonts.md#substitute-table)) where a bare `QFont` falls back to the system's default face, and the two differ in ascent: taking the ascent from the fallback moved every line up or down by the difference, which also pushed text out from under its clip.

## Words stay where the file starts them

The reader records where the file starts each character along the baseline (`TextRun::character_starts`, from the font's widths, `Tc`, `Tw`, `TJ` numbers and the moves between operators) and hands it to the render pass in document pixels, one number per UTF-16 unit (`patchy.pdf.text_character_starts`). A run whose text is not its glyphs one for one, or whose font declares no widths, has none and keeps the plain correction below.

`fit_pdf_text_to_character_starts` compares those starts with where the drawing font puts each character:

- **Anchors.** The first letter of each word after a run of spaces, and each letter at another height than the one before it.
- **The x scale** (the transform's, clamped to 0.7 to 1.4) makes the letters as wide as the file's on average: it is measured on the letters alone, without the spaces and without the tracking a run already carries (a step's gap, the file's character spacing). One scale over the whole line let a substitute's wide or narrow space stretch or squeeze every word (a menu line written with runs of spaces drifted further with each word).
- **Tracking** takes each anchor to its place: shared evenly over the spaces before a word, or on the letter before a step. It is added to the layer's style runs (thousandths of an em) and adds to what the reader wrote for a step, so the result is exact for the font that draws. Nothing is written when the font already puts a word within a hundredth of an em (the file's own font, or a metric-compatible one), and no character is moved back before its own start.

A run without character starts keeps the single correction: `patchy.pdf.text_intended_width` against the laid-out advance, as the transform's x scale. Later changing the font keeps the tracking the import wrote, as it keeps the x scale.

## Tests

- Core: `pdf_interpreter_joins_letter_by_letter_text_into_one_run`, `pdf_interpreter_splits_text_runs_at_gaps_and_style_changes`, `pdf_interpreter_joins_letters_at_other_heights_as_steps`, `pdf_local_stamp_text_keeps_the_files_baselines_if_available`.
- UI (`tests/ui/pdf_text_placement_tests.cpp`): `ui_pdf_import_puts_text_on_its_baseline_in_a_substitute_font`, `ui_pdf_import_keeps_each_word_where_the_file_starts_it`, `ui_pdf_local_stamp_text_sits_where_the_file_puts_it_if_available`.
