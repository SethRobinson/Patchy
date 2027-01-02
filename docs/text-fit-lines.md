# Fit Lines to Width

GitHub issue 896. A switch on a text layer that sizes every line so that its letters are as wide as the text box, for poster-style text. *(Legal: [binding entry](legal-constraints-interface.md#lines-sized-to-one-width), [record](patent-research-dynamic-text.md); read the entry before changing how a line gets its size, what a box resize does, or where lines break.)* Photoshop's own Dynamic Text layers are another matter: [txt2-dynamic-text.md](txt2-dynamic-text.md).

## Model

- **A setting of an ordinary box text layer.** `patchy.text.fit_lines` holds `v1 <on|off> <word gap> <line gap>` (`TextFitLines`, `src/core/text_fit_lines.hpp`). What the setting works out is stored as plain text settings: every run has its real size, fixed leading, the spaces a horizontal scale, the paragraphs their side indents. So rendering, hit-testing, Warp Text, Convert to Shape, PDF and PSD know nothing of it. The layer always has the Photoshop layout.
- **The width is the box's width, the height is whatever the lines need.** There is no second number.
- **A line is a paragraph: the user breaks the lines.** Nothing wraps while the setting is on. Turning it on for a box that wrapped makes one line of each paragraph, and a forced break (Shift+Return) becomes the end of one. A long line gets small, down to a run size of 1.
- `text_fit_lines_for_layer` gives the setting only where it can apply: horizontal text in a rectangular box.
- **Off** keeps the record with its two gaps for the next time, and the sizes, leading and indents the lines have. Text that never had the setting has no record.

## Sizing a line

`fit_text_document_lines` (`src/ui/text_fit_lines.cpp`) works on any document whose root frame carries the setting (`set_text_document_fit_lines`): a session's, or one built from a layer's runs (`fit_text_runs`).

- For each line: measure the outlines of its letters as the layer will be drawn (`text_line_outline_rect` of the real layout plan, so kerning, tracking, glyph scales, faux bold and ligatures count), then multiply all its sizes by box width over that. The ink fits, not the advances: the margins move each line by its first letter's side bearing, so left edges line up.
- The layout is measured magnified (`text_layout_magnification`), because Qt places glyphs at whole pixels; the drawing uses the same factor. Strokes that do not grow with the letters are why there are up to six passes. A line counts as fitted within 0.05 px; drawn edges come out within a pixel. The thin edge that Strong smoothing draws around letters is not counted, so the smoothing changes no size.
- **Sizes inside a line keep their proportions.** `kTextFitShareFormatProperty` holds a letter's size relative to its line, so a word made twice as large stays so after every edit, and letters moved to another line take that line's scale.
- **Limits:** no letter is larger than the box is wide, and a line of punctuation only no larger than a quarter of that. So `I` or `-` alone does not fill the picture, and does not reach the width either.
- **Lines without letters** (empty, or only spaces) have nothing to measure. They stand as high as the smaller of the two lines around them.
- **Word gap**, 0 to 3 (the panel's 0% to 300%), multiplies the width of the spaces through their horizontal scale. The letters' own scale is kept beside it (`kTextFitLetterScaleFormatProperty`), for letters typed next to a space and for the gap's next value. The line is fitted with the changed spaces, so it still meets the width.
- **Line gap**, 0 to 2, is the same distance between all lines: this share of the average capital height of the lines. It runs from the lowest ink of one line to the top of the next, so nothing touches at 0.
- Alignment only shows on lines that stay short of the width. The justify modes mean nothing for one line and become plain sides.
- Warp Text bends the fitted lines, so their ends follow the warp.
- **Emoji** are pictures, which the magnified layout cannot draw or measure: no font engine gives one thousands of pixels large, and filling its outline gives a silhouette. `src/ui/text_picture_glyphs.cpp` takes them at a size the engines do draw (up to 400 px, enlarged past that), measures the ink of that picture, and makes up for the advance that Qt's FreeType engine cuts off past 512 px. Bold and Strong smoothing leave them as they are.
- Missing fonts: the lines are fitted to the font that is drawn. When the real font is there again the next edit fits them to it.

## In a session

The switch changes only the record, as one edit of the session's document. `relayout_text_editor` and the commit call `refit_text_editor`, which does the rest as programmatic steps, so Undo and Redo go by the user's own edits.

- **Typing, Return, Backspace, paste**: the lines are fitted before the caret and the preview are laid out, so the caret, the selection and clicks are at the drawn letters. A small line under a very large one stands almost whole in the band of its letters; there a click goes to the line whose middle is nearer, in letter heights (`TextLineGeometry::unshifted_line_under`; ordinary text keeps its first line). Undo in the session goes letter by letter there, since a fit follows each one.
- **Point text** becomes a box as wide as its widest line's ink, at least 16 px, with that ink in the same place. Undo makes it point text again (`kTextEditorFitReplacedProperty`).
- **Box**: the side handles and the corners set the width. The top and bottom handles and edge bands are hidden, since the lines set the height.
- **Refused with a message**: vertical text, text in a shape or on a path; a list (a marker would stand outside the width), both ways round; making fitted text vertical. Lists that come in by paste lose their markers. Text put in a shape or on a path by a script turns the setting off and keeps its sizes.

Free Transform and Image Size scale the block. Scaled evenly the lines are fitted again for the new width rounded to a pixel (`refit_layer_text_lines`); stretched or turned text keeps its transform over fitted lines.

## Controls

- **Character panel**: "Fit lines to width" under Auto leading, then Word gap and Line gap, which are on only with it. Leading and Auto leading are off meanwhile, and the Paragraph panel's three indents.
- **Type > Fit Lines to Width**, hotkey id `type.fit_lines_to_width`, no default key.
- Both work on the open session, else on every selected text layer, one "Type" undo step a change, through `apply_text_fit_lines`.
- **Scripts**: `layer.textFitLines` and `addTextLayer(text, {fitLines})`.

## Files

- **PSD and PSB** hold ordinary text: each line's own size, leading and break, nothing Photoshop calls Dynamic. The setting goes into plug-in image resource 4217 (`psd_fit_lines.cpp`, layout in psd_io_internal.hpp), keyed by the layer's `lyid`, with the text's digest, the box width and the largest size of each line. **It comes back only while those still match the layer.** After an edit in another program the file's text is what opens, as ordinary text. Crash recovery files are PSDs and keep the setting too.
- The box written is as wide as the lines, and the indents of a line are negative on the far side, so a program that lays the text out again has room and does not break a line over a fraction of a pixel.
- **A Photoshop Block** opens with the setting off. Turning it on starts from the lines as they were read, the widest of them and the Block's own two gaps (`psd::dynamic_text_gaps`). The layer is then ordinary text, no longer Photoshop's Dynamic Text.
- No other format Patchy writes stores live text. PDF with editable layers gets the letters at their sizes.

## Tests

`tests/core/text_fit_lines_tests.cpp` (`text_fit_lines_`, `psd_fit_lines_`) and `tests/ui/text_fit_lines_ui_tests.cpp` (`ui_text_fit_lines_`, `ui_script_text_fit_lines`), which measure the drawn pixels.
