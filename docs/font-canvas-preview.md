# Font and style preview on the canvas

GitHub #887. While the options bar's font list or style list is open, the text on the canvas shows the entry the user points at with the mouse or steps to with a key. *(legal)*: [limits](legal-constraints-interface.md#font-and-style-preview-on-the-canvas), [record](patent-research-font-preview.md).

Code: `src/ui/main_window_text_list_preview.cpp` (what to show and when), `src/ui/canvas_widget_document_preview.cpp` (compositing and drawing), the reports of `FontPickerCombo` ([font-picker.md](font-picker.md)), and the layout functions beside the text session in `main_window.cpp`. Tests: `tests/ui/font_canvas_preview_tests.cpp`.

## What the user sees

- The text shown is the text a pick would change: in an open text session the selected letters, or all of it with nothing selected; without a session every selected text layer.
- Opening a list shows nothing new. A row counts once the mouse itself moves over it or a key steps to it; a row that comes under a still pointer (the list opening, the wheel, a filter) does not. Header rows change nothing, and a row's star and remove buttons count as the row.
- The last entry pointed at stays on the canvas when the mouse leaves the list. Typing in the search box or changing a filter goes back to the text as it is: the current row moves by itself then.
- The entry the text already has shows the text as it is.
- A click takes the row. Enter takes the font on show, else the current row. Both are one undo step. Esc, a click outside or anything else that closes the list drops the preview.
- A selected layer that is hidden shows nothing; a locked one is left out, as it is for the pick.
- Preferences > Tools, "Preview fonts and styles on the canvas" (`preferencesPreviewFontsOnCanvasCheck`, `view/previewFontsOnCanvas`, a persisted identifier, on by default) turns it off for both lists ([below](#turned-off)).
- With a text session open the canvas shows what the session shows after the pick: a warped layer's letters unwarped, as during any edit. The highlight and the caret are not drawn while an entry is on show, and neither is the box of point text, which follows the letters and would not fit those on show (`text_editor_box_hidden`).
- A Type Mask session's letters change in the red overlay ([type-mask.md](type-mask.md)).

## Turned off

`MainWindow::set_previews_fonts_on_canvas` applies the preference, at startup and when Preferences is accepted. The font list then reports nothing (`set_entry_previews_enabled(false)`, so Enter takes its current row), and `preview_text_list_entry` drops what the style list reports before the timer starts: no text is copied, laid out or composited for an entry nobody picked. Picks are the same as with it on. The user's own text in the font list's sample area ([font-picker-preview-pane.md](font-picker-preview-pane.md)) does not depend on it. Tests: `ui_font_list_canvas_preview_off_changes_only_on_a_pick`, `ui_preferences_canvas_font_preview_checkbox`.

## Nothing is stored before the pick

No layer, stored text run, history entry, changed mark, recovery file, Recent fonts entry or remembered font changes, and the open session and the options bar stay as they are. Save, export, thumbnails and scripts read the document and so never meet a hovered font.

- `copy_text_editor_for_preview` and `copy_text_layer_session` make a copy of the session's editor. The copy carries `patchy.textPreviewCopy`; code that updates the layer, the options bar or the canvas from an editor checks it. `copy_text_layer_session` runs the ordinary hidden session on a copy of the document that stands in for it during the call.
- The entry is applied to that copy with the functions a pick uses (`apply_text_family_to_editor`, `apply_text_style_to_editor`) and rendered by the functions a commit or a session uses (`render_text_editor_commit`, `render_text_editor_preview`). Do not write a second renderer: the tests compare the preview with the pick byte for byte.
- An open session draws its text on a stand-in for the edited layer. `copy_layer_compositing` gives the stand-in all that decides how the layer is composited (opacity, blending, Blend If, clipping, masks, knockout, effects and the point their textures start from), so a hovered entry, the session after the pick and the applied layer have the same pixels. A new layer property the compositor reads belongs in that function.
- The copied editor has the session's selection, which can hold letters of several sizes and shifts: [text-tool-layout.md](text-tool-layout.md#the-typing-format) says which call flattens them.
- The pixels go on a copy of the `Document` (layers share their pixels until written), which goes to `CanvasWidget::show_document_preview`. It composites the area where the two documents differ on a worker and draws the result over the frame. The canvas's render cache keeps the real document, so ending the preview is one repaint with nothing to restore.
- Readers that draw from the document outside the render cache during a paint (the pasteboard, the Type Mask overlay) take `previewed_document()`.

A pick reports itself after the list has closed. `end_text_list_preview` therefore holds the drawing until the pick is in the document or the event loop comes round without one, so the old text does not flash between the two.

## Missing fonts

A hover opens no question and writes no status text. A layer that misses its font shows the pointed-at family in the places a pick would replace; the layer keeps the name of its missing font and its pixels when the list closes without a pick.

## Speed

- Pointing restarts a 40 ms timer: a sweep down the list lays out only the entry it stops on.
- Text layout needs the GUI thread. Each selected layer is laid out in its own turn of the event loop, so the list keeps drawing and taking input in between. The copies of the sessions are kept while the document, the selection and the zoom stay the same.
- Compositing runs on a worker. A newer entry replaces one that waits, and a result that is no longer wanted is dropped.
- An area up to 2 million pixels is composited in one piece, as the document is after the pick. A larger one is composited in bands on several threads; soft effects can differ by a level or two where bands meet.
- Zoomed out, the result is reduced to the display mip the frame uses, and the changed area is grown to that mip's grid, so nothing beside the text moves.

Measured on 2026-12-27 (16-thread Windows desktop, opt-dev build, 4000 x 3000 canvas, letters 600 px high with stroke, bevel, glow and shadow), from the pointer resting on an entry to the text on the canvas, the 40 ms included:

| Case | On the canvas after | Longest pause of the interface |
| --- | --- | --- |
| One layer with effects, 25% and 100% zoom | 170 to 255 ms | 23 to 122 ms |
| One layer without effects, 25% | 125 to 190 ms | 31 to 75 ms |
| Five layers with effects (420 px), 25% | 380 to 490 ms | 16 to 57 ms |

The first use of a font, large Asian ones included, was no slower than a later one. Moving down a page of the list (16 rows, 8 ms apart) kept every move under 15 ms. Esc shows the original after 20 to 40 ms.

## Other users of the picker

Resolve Missing Fonts and Recognize Text use `FontPickerCombo` without the reports: `set_entry_previews_enabled` is off by default and only the options bar turns it on, while the preference is on. With it off nothing is reported and Enter takes the current row.

## Platforms

The font list is Patchy's own popup everywhere. The style list is a `QComboBox` popup: where the platform draws it as a native menu that reports no highlight, it works as it did before the preview.
