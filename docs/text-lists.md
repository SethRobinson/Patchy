# Bullets and numbering

GitHub issue 899. Lists in the Paragraph panel, in text sessions, in scripts and in PSD files. *(Legal: [binding entry](legal-constraints-interface.md#bullets-and-numbering), [record](patent-research-text-lists.md); read the entry before changing how items count or end.)* What Photoshop stores and draws: [txt2-lists.md](txt2-lists.md).

## Model

- **A list is a setting of a paragraph**: a style and a level (`TextList`, `src/core/text_lists.hpp`), one token `list:<style>:<level>` in column 11 of `patchy.text.paragraph_runs` v6. An item can have a [start number](#start-numbers) as well, a token of its own. In an editor or a render document it is part of the block property `kTextBlockPhotoshopSettingsProperty`, so Return, Undo, copies inside the edit and every re-render carry it. `text_list_of_block` and `set_text_list_of_block` (`src/ui/text_list_markers.hpp`) read and change the list alone.
- **A marker is never text.** The layer's text, Find and Replace, the clipboard and `layer.text` have the words only.
- The style names are permanent (files, scripts). Levels are 0 to 8 in files and scripts, 1 to 9 in the panel.
- **A line break inside an item (Shift+Return) is U+2028 in the layer's text** (`kTextListLineBreak`), `\x03` in a PSD; the item stays one paragraph. Only list items have it: in any other paragraph a session's line break is stored as `\n`, a new paragraph, as ever. `text_of_document` is `toPlainText` with that rule; every path that stores or lays out a session's text goes through it.
- **Empty items at the end of a text stay** when a PSD is read, because Photoshop draws their markers. The last one has a run of length 0 at the text's end. Plain text still ends with its last letter.
- Text without a list stores and draws what it did before: no token, no block property.

## Counting

`TextListCounter` (core) numbers the paragraphs from the top of the layer, each time the text is laid out:

- an item counts on from the last one of its own style and level, and starts the deeper levels of its style again;
- an item with a [start number](#start-numbers) has that one instead, and the next ones count on from it;
- a plain paragraph ends every count; a bullet ends the counts at its own level and deeper.

**Photoshop counts on past plain paragraphs and bullets.** The difference is on purpose, until 2029-07-10. A Photoshop file shows Photoshop's pixels until its text is edited or drawn again; then the numbers after a plain paragraph start at 1. The file's settings are kept, so Photoshop shows its own count when it lays the text out again. There is no "continue the list above" setting *(legal)*.

## Start numbers

GitHub issue 899, the request after the first release. A numbered item can have a number the user typed (`TextList::start`, 1 to 9999; 0 is automatic). After "1, 2, plain paragraph" an item set to 3 shows 3, and the next ones 4 and 5.

**It is a fixed value and nothing else** *(legal: [entry](legal-constraints-interface.md#bullets-and-numbering), [record](patent-research-text-lists.md#a-start-number-the-user-types); Adobe US 7945595, to about 2029-07)*. Items added, removed or turned into plain paragraphs above it leave it as it is, also when the count reaches it: 1, 2, 3, [3]. Nothing suggests a number, says what the list above ended at, or takes one from a file's own count. So there is no "continue" and no "restart" command.

- **It belongs to one item.** Return, a pasted or composed line break, and one put in by Find and Replace or `layer.text` make paragraphs without it: Qt copies the block format, so each of those paths clears it (`keep_list_start_with_first_paragraph`, and `take_key` for Return). **A new path that puts line breaks into an edit has to do that too.** The number stays with the paragraph above the break, also when that one is empty now. An item that is joined onto the one above, or deleted, takes its number along.
- **Another numbered style and another level keep it**; a bullet, or no list, takes it off for good. Backspace that lifts an item one level keeps it.
- **Several paragraphs, or whole layers: a typed number goes to the first numbered item** of the selection, in each selected layer. Every item with the same number is never what is meant. "Automatic" takes the numbers off all of them.
- **The smallest is 1**, as letters and Roman numerals have no zero. Roman numerals end at 3999 and go on in digits; letters stop getting longer at 64 (item 1639), as in any long list.
- The token is `liststart:<n>`, after `list:...`, and only where there is a number: a version that does not know it keeps the list. In a PSD see [Files](#files-and-conversions).

## Drawing

`apply_list_markers_to_document`, a pass of `build_text_render_document`, does all of it once per layout:

- it measures the markers, moves each item through its block margins (centered or right-aligned point text moves whole: every paragraph gets room on the far side, and each item takes its own share back, since Qt knows no margins below zero), and leaves the marker and its distance from the text in block properties (`kTextBlockListMarkerProperty` and the three after it);
- the margins the user set stay in `kTextBlockListOwnMarginsProperty`. **Read indents from a render document through `own_paragraph_format`**, never from `leftMargin`.
- Vertical text has no margins for it: the column plan puts `marker_cells` above the first column and starts the next ones at the offset.

A text without letters is drawn in a session when it has a list, so the marker of its only item shows while nothing else is typed yet (`update_text_editor_preview`). No run says how that marker looks, so it takes the format waiting at the caret (`style_lone_list_marker`).

`list_marker_on_line(block, line)` gives the marker's glyph runs in front of a line. Everything that draws or measures a line asks it: the glyph draw, ink rectangles, the raster's extent, the warp box, text on a path. A new consumer of line items has to ask too, or markers go missing there. The marker's look is `list_marker_format`.

The editor's own document has no markers and wraps later than the drawn text. Carets, selections and clicks come from the render layout anyway ([text-tool-layout.md](text-tool-layout.md)); `text_document_widths_need_render_layout` is true for a text with a list, and Up, Down, Home and End follow the drawn lines, as in [all horizontal text](text-tool-layout.md#where-a-line-wraps).

## Keys in an edit

- **Return** in an item makes the next one, with the same style and level. In an empty item it goes up one level, and at the first level ends the list. A start number stays behind.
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

- **The table is fixed and has first values only** (`text_list_style_for_typed_mark`, core). `4.` stays text: a typed mark never sets a start number *(legal)*. `A.` and `I.` stay text because names begin with them (A. Smith), `+` and `>` because Patchy has no such marker. Full-width marks and the ideographic space stay text too.
- **Only what was just typed counts.** `InlineTextEdit` keeps one run, the letters typed each straight after the one before (`typed_run_`); the mark and the space must be in it, from the paragraph's first letter on. Keys add to it, and so does what an input method commits, but never while a composition goes on. A paste, a drop, Return, Undo and Redo empty it. So nothing starts from pasted or inserted text, scripts, opened files, Find and Replace or Lorem Ipsum.
- **Only a space starts it**, not Tab (it lines lists up by hand) or Return. Words may follow the caret. Never inside a paragraph, behind a line break, or in an item, whose text may begin with a dash.
- **One Undo brings the mark and the space back** without the list. That is the edit's ordinary undo step. Typing on starts nothing, and neither does the space typed again; the mark typed anew does. Nothing notes or counts what was undone *(legal)*.
- Nothing is shown for it: no button, highlight or message *(legal)*.
- The next letters keep the mark's format, and an item without letters draws its marker in it (the block's character format).
- Every kind of text has it, the Type Mask tool too, except [Fit Lines to Width](text-fit-lines.md), which has no lists: there the characters stay, without the panel's message.

Photoshop 2027, measured on 2027-01-02 (`autoListDetection`, on by default): a space or a Tab; `-` `*` `+` `>` `1.` `1)` `01.` `001.` `a.` `a)` `A.` `A)` `i.` `i)` `I.` `I)`; the marker keeps the typed character; one Undo takes the whole typing away, the mark included. It needs about 45 ms between keys: scripted typing that is faster starts no list.

## Paragraph panel

Row **List**: a bullets button, a numbers button and a field with every style; row **List level**: 1 to 9, off without a list. It follows the [panel's rules](text-tool-panels.md#paragraph-panel): in a session the paragraphs the selection touches, otherwise every paragraph of the selected text layers, one undo step, and only the setting that was changed. A style keeps each paragraph's level, a level each one's style. A button takes the list off when all the paragraphs under edit have its kind, else gives them all a bullet or a number. The icons (`text_list_icon`) are Patchy's own.

Row **Start number**: a field that says "Automatic" (its value 0) or the number, and an "Automatic" button. **It shows the item it would change**, the first numbered one under edit, which need not be the caret's paragraph or the layer's first; without a numbered item it is off (`list_start_reading`). The button is on when any item under edit has a number. The same number typed again counts when another selected layer has a different one.

## Scripts

`layer.textParagraph` and the `paragraph` option of `addTextLayer` take `list` (a style's name or `"none"`) and `listLevel` (0 to 8), for every paragraph like the other fields, and `listStart` (1 to 9999, 0 for automatic) for the first numbered paragraph alone. Reading gives the first paragraph's.

## Files and conversions

| Where | Markers |
| --- | --- |
| PSD, PSB | live lists, `/36` and `/37` of the Txt2 block; a layer whose text was not touched keeps its object. Start numbers: below |
| PDF with editable layers | real text in the PDF, in front of the line |
| Convert to Shape, Create Work Path | outlines, like the letters |
| Warp Text, text on a path, Rasterize | drawn with the text |
| SVG, PNG and other pictures | drawn: SVG writes a text layer as pixels |
| Copy CSS | `list-style-type` from the first paragraph's list ([web-export-copy-css.md](web-export-copy-css.md)); no start number, which is the `start` attribute of an HTML list and no CSS property |
| Type Mask | part of the selection |
| copied text | no markers, the words only |

**Start numbers in a PSD.** Photoshop's records have none ([txt2-lists.md](txt2-lists.md#counting)) and get none from Patchy. They stand in plug-in image resource 4218 (`src/psd/psd_list_starts.cpp`, layout in psd_io_internal.hpp), by the layer's `lyid`, beside the style and level of every paragraph. **They come back only while the layer's paragraphs are still in those lists and levels**, for a program that keeps the resource and changes the text. Photoshop 2027 drops it on Save and on Save As a copy (measured 2027-01-02), so after a save there the items count from 1 once Patchy draws the text again. A file without a start number is written byte for byte as before. Photoshop shows the picture Patchy saved until it lays the text out again, then its own count. Patchy versions without the feature show that picture too and count from 1 once the text is edited.

Tests: `text_list_*`, `psd_list_start_numbers_return_with_their_paragraphs` and `css_text_layer_names_its_list_markers` (core), `ui_text_list_*` and `ui_script_text_paragraph_list*` (`tests/ui/text_list_tests.cpp`).
