# Bullets and numbering

GitHub issue 899. Lists in the Paragraph panel, in text sessions, in scripts and in PSD files. *(Legal: [binding entry](legal-constraints-interface.md#bullets-and-numbering), [record](patent-research-text-lists.md); read the entry before changing how items count or end.)* What Photoshop stores and draws: [txt2-lists.md](txt2-lists.md).

## Model

- **A list is a setting of a paragraph**: a style and a level (`TextList`, `src/core/text_lists.hpp`), one token `list:<style>:<level>` in column 11 of `patchy.text.paragraph_runs` v6. In an editor or a render document it is part of the block property `kTextBlockPhotoshopSettingsProperty`, so Return, Undo, copies inside the edit and every re-render carry it. `text_list_of_block` and `set_text_list_of_block` (`src/ui/text_list_markers.hpp`) read and change the list alone.
- **A marker is never text.** The layer's text, Find and Replace, the clipboard and `layer.text` have the words only.
- The style names are permanent (files, scripts). Levels are 0 to 8 in files and scripts, 1 to 9 in the panel.
- **A line break inside an item (Shift+Return) is U+2028 in the layer's text** (`kTextListLineBreak`), `\x03` in a PSD; the item stays one paragraph. Only list items have it: in any other paragraph a session's line break is stored as `\n`, a new paragraph, as ever. `text_of_document` is `toPlainText` with that rule; every path that stores or lays out a session's text goes through it.
- **Empty items at the end of a text stay** when a PSD is read, because Photoshop draws their markers. The last one has a run of length 0 at the text's end. Plain text still ends with its last letter.
- Text without a list stores and draws what it did before: no token, no block property.

## Counting

`TextListCounter` (core) numbers the paragraphs from the top of the layer, each time the text is laid out:

- an item counts on from the last one of its own style and level, and starts the deeper levels of its style again;
- a plain paragraph ends every count; a bullet ends the counts at its own level and deeper.

**Photoshop counts on past plain paragraphs and bullets.** The difference is on purpose, until 2029-07-10. A Photoshop file shows Photoshop's pixels until its text is edited or drawn again; then the numbers after a plain paragraph start at 1. The file's settings are kept, so Photoshop shows its own count when it lays the text out again. There is no "continue" or "start at" setting.

## Drawing

`apply_list_markers_to_document`, a pass of `build_text_render_document`, does all of it once per layout:

- it measures the markers, moves each item through its block margins (centered or right-aligned point text moves whole: every paragraph gets room on the far side, and each item takes its own share back, since Qt knows no margins below zero), and leaves the marker and its distance from the text in block properties (`kTextBlockListMarkerProperty` and the three after it);
- the margins the user set stay in `kTextBlockListOwnMarginsProperty`. **Read indents from a render document through `own_paragraph_format`**, never from `leftMargin`.
- Vertical text has no margins for it: the column plan puts `marker_cells` above the first column and starts the next ones at the offset.

A text without letters is drawn in a session when it has a list, so the marker of its only item shows while nothing else is typed yet (`update_text_editor_preview`). No run says how that marker looks, so it takes the format waiting at the caret (`style_lone_list_marker`).

`list_marker_on_line(block, line)` gives the marker's glyph runs in front of a line. Everything that draws or measures a line asks it: the glyph draw, ink rectangles, the raster's extent, the warp box, text on a path. A new consumer of line items has to ask too, or markers go missing there. The marker's look is `list_marker_format`.

The editor's own document has no markers and wraps later than the drawn text. Carets, selections and clicks come from the render layout anyway ([text-tool-layout.md](text-tool-layout.md)); `text_document_widths_need_render_layout` is true for a text with a list, and Up, Down, Home and End follow the drawn lines, as in [all horizontal text](text-tool-layout.md#where-a-line-wraps).

## Keys in an edit

- **Return** in an item makes the next one, with the same style and level. In an empty item it goes up one level, and at the first level ends the list.
- **Backspace** at an item's start does the same: up one level, then out of the list, then it joins the line above as in any text.
- **Shift+Return** breaks the line inside the item, without a marker.
- **Return in an empty paragraph without a list** adds one with the same formats, in every text: Qt's own handling takes the formats off the empty paragraph instead of adding one, so the editor inserts the block itself.
- A mark typed at the start of a paragraph and a space start a list: next section.

## Lists from typed marks

On unless Preferences > Tools "Start bulleted and numbered lists while typing" is off (`input/startListsWhileTyping`). A space typed straight after a mark that begins its paragraph takes the mark and the space out and gives the paragraph the mark's list, through the function the panel uses (`MainWindow::start_typed_text_list`, `apply_text_paragraph_metrics_to_editor`).

| Typed | List |
| --- | --- |
| `-` | dash |
| `*` or a typed bullet | bullet |
| `1.` `1)` | number (drawn `1.`: no style begins with `1)`) |
| `01.` `01)`, `001.` `001)` | number01, number001 |
| `a.` `a)`, `A)` | lowerAlpha, upperAlpha |
| `i.` `i)`, `I)` | lowerRoman, upperRoman |

- **The table is fixed and has first values only** (`text_list_style_for_typed_mark`, core). `4.` stays text: a list cannot start at 4. `A.` and `I.` stay text because names begin with them (A. Smith), `+` and `>` because Patchy has no such marker. Full-width marks and the ideographic space stay text too.
- **Only what was just typed counts.** `InlineTextEdit` keeps one run, the letters typed each straight after the one before (`typed_run_`); the mark and the space must be in it, from the paragraph's first letter on. Keys add to it, and so does what an input method commits, but never while a composition goes on. A paste, a drop, Return, Undo and Redo empty it. So nothing starts from pasted or inserted text, scripts, opened files, Find and Replace or Lorem Ipsum.
- **Only a space starts it**, not Tab (it lines lists up by hand) or Return. Words may follow the caret. Never inside a paragraph, behind a line break, or in an item, whose text may begin with a dash.
- **One Undo brings the mark and the space back** without the list. That is the edit's ordinary undo step. Typing on starts nothing, and neither does the space typed again; the mark typed anew does. Nothing notes or counts what was undone *(legal)*.
- Nothing is shown for it: no button, highlight or message *(legal)*.
- The next letters keep the mark's format, and an item without letters draws its marker in it (the block's character format).
- Every kind of text has it, the Type Mask tool too, except [Fit Lines to Width](text-fit-lines.md), which has no lists: there the characters stay, without the panel's message.

Photoshop 2027, measured on 2027-01-02 (`autoListDetection`, on by default): a space or a Tab; `-` `*` `+` `>` `1.` `1)` `01.` `001.` `a.` `a)` `A.` `A)` `i.` `i)` `I.` `I)`; the marker keeps the typed character; one Undo takes the whole typing away, the mark included. It needs about 45 ms between keys: scripted typing that is faster starts no list.

## Paragraph panel

Row **List**: a bullets button, a numbers button and a field with every style; row **List level**: 1 to 9, off without a list. It follows the [panel's rules](text-tool-panels.md#paragraph-panel): in a session the paragraphs the selection touches, otherwise every paragraph of the selected text layers, one undo step, and only the setting that was changed. A style keeps each paragraph's level, a level each one's style. A button takes the list off when all the paragraphs under edit have its kind, else gives them all a bullet or a number. The icons (`text_list_icon`) are Patchy's own.

## Scripts

`layer.textParagraph` and the `paragraph` option of `addTextLayer` take `list` (a style's name or `"none"`) and `listLevel` (0 to 8), for every paragraph like the other fields.

## Files and conversions

| Where | Markers |
| --- | --- |
| PSD, PSB | live lists, `/36` and `/37` of the Txt2 block; a layer whose text was not touched keeps its object |
| PDF with editable layers | real text in the PDF, in front of the line |
| Convert to Shape, Create Work Path | outlines, like the letters |
| Warp Text, text on a path, Rasterize | drawn with the text |
| SVG, PNG and other pictures | drawn: SVG writes a text layer as pixels |
| Copy CSS | `list-style-type` from the first paragraph's list ([web-export-copy-css.md](web-export-copy-css.md)) |
| Type Mask | part of the selection |
| copied text | no markers, the words only |

Tests: `text_list_*` and `css_text_layer_names_its_list_markers` (core), `ui_text_list_*` and `ui_script_text_paragraph_lists` (`tests/ui/text_list_tests.cpp`).
