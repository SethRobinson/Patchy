# Keys that format text while it is edited

GitHub issues 897 and 898. Child of [text-tool.md](text-tool.md). `text_edit_key` (`src/ui/text_edit_keys.cpp`) names what a key event does to the text being edited; `MainWindow::run_text_edit_key` does it. Kerning itself: [text-render-calibration-kerning.md](text-render-calibration-kerning.md).

## The keys

| Key | Mac | Does |
| --- | --- | --- |
| Alt+Left, Alt+Right | Cmd+Option+Left, Cmd+Option+Right | nothing selected: the kerning at the caret, -20 / +20 (1/1000 em) |
| Alt+Left, Alt+Right | the same, or Option+Left, Option+Right | letters selected: their tracking, -20 / +20 |
| Ctrl+Shift+Q | Control+Shift+Q | tracking 0 |
| Ctrl+Shift+<, Ctrl+Shift+> | Cmd | text size, -2 / +2 pt |
| Ctrl+Up, Ctrl+Down | Cmd+Option+Up, Cmd+Option+Down | leading, -2 / +2 pt (the lines go the way the arrow points) |
| Ctrl+Alt+Shift+A | Cmd+Option+Shift+A | automatic leading |
| Ctrl+Shift+L, C, R | Cmd | align left, center, right |
| Ctrl+Shift+J | Cmd | justify; the last line keeps the side the paragraph was aligned to |
| Ctrl+Shift+F | Cmd | justify every line |
| Ctrl+Shift+B, I, U, H, K | Cmd | bold, italic (both as Ctrl+B and Ctrl+I: faux without such a face), underline, small caps, all caps; again turns it off |
| Ctrl+Enter, no edit open | Cmd+Return | opens the active text layer with its text selected |

- **Why a Mac differs.** Option+arrow moves the caret by a word, Cmd+Up and Cmd+Down go to the start and end of the text, and Cmd+Shift+Q logs the user out. Those keep their system meaning.
- **Vertical text** turns the arrows with it: Alt+Up and Alt+Down go along the column, and since the next column is on the left, Ctrl+Right brings columns closer and Ctrl+Left moves them apart.
- **Fixed keys**, like Ctrl+B in an edit: no registry commands, so a hotkey set cannot move or break them. Preferences > Hotkeys lists them in "Built-in canvas keys".
- **They win only inside the edit.** The editor accepts them in `ShortcutOverride` ([text-tool.md](text-tool.md)), so Copy Merged, Inverse, Layer via Cut, Auto Tone, Auto Color, Desaturate and Show Target Path keep their keys everywhere else.
- **Layouts.** `<` and `>` count as typed (German has both on one key) and as the US comma and period keys, by native key code; on a layout without Latin letters Windows names the letter keys by their Latin one. A printable character that AltGr typed (Ctrl+Alt on Windows) is text and never a command: AltGr+Shift+A on a Polish keyboard. Where AltGr types nothing, Windows gives Ctrl+Alt the key's own letter, so that letter (`VkKeyScanW` without Ctrl+Alt) still is the command.
- **Linux.** Ctrl+Shift+U starts Unicode entry in some input methods (IBus without a desktop that turns it off). The input method sees the key first, so there it never reaches Patchy; the Character panel's underline button is the other way.
- Text without a box has no edges to justify to: Ctrl+Shift+J and Ctrl+Shift+F say so and change nothing.
- A held key repeats the steps and leaves the on and off settings alone.
- Return and Backspace at the edge of a list item, and the arrows in a text with a list: [text-lists.md](text-lists.md#keys-in-an-edit).

## Steps move each run from its own value

`mutate_text_editor_paragraph_formats` changes every fragment of the selection, or of the whole text when nothing is selected (as the Character panel does; only Alt+arrow acts on the caret's gap instead). Two sizes stay two sizes. One press is one Undo step.

- **Size**: from the size in points as the Size field shows it. Sizes are whole document pixels, so the whole point that names the same pixels is the one that moves.
- **Leading**: from a fixed leading; else from the distance the lines have now (the paragraph's auto-leading fraction in Photoshop's layout, the font's line height in Patchy's own), so the first press never jumps the other way. A fixed leading turns the layer to Photoshop's layout, as the Leading field does. Automatic leading is a no-op for a layer that never had a fixed one.
- Adobe documents 2 pt for Photoshop's size and leading keys; its kerning and tracking step is 20 (Photoshop 2027, real key presses).

## Kerning at the caret

`MainWindow::step_text_kerning` sets a manual number on the letter before the caret: that is the gap after it. A letter is a grapheme cluster, so an emoji or an accented letter of several characters is one. The status bar shows the number, and so does the Character panel's [Kerning field](text-tool-panels.md#kerning), which sets the same gap.

- **The first press starts from the font's own kerning of the pair** (`text_gap_kerning_number`), so the letters move the way the arrow points. Photoshop starts from 0, which first pushes a pair like "AV" apart on Alt+Left.
- **The gaps before it keep the font's kerning**, which Photoshop drops there: applying the edit states it as numbers ([why](text-render-calibration-kerning.md#how-patchy-draws-it)).
- At the start or end of a paragraph, beside a line break and in an empty layer there is no gap: nothing changes, and the status bar says where the caret has to be. The key is still taken, so Alt+arrow opens no menu and moves no focus.
- **A typed letter never inherits the number** (`clear_text_kerning_number`, for keys, composed text, pastes and text typed over a selection): it belongs to one gap. A manual 0 is a setting of the text and is inherited.

## Ctrl+Enter on a text layer

`CanvasWidget::keyPressEvent` asks `set_edit_text_layer_callback` after everything else that takes Enter: a pending transform, warp, crop, pen path, lasso or text rectangle, then a path chosen in the Paths panel, which loads as a selection. `MainWindow::edit_active_text_layer` opens the layer as a double-click on its thumbnail does (a hidden layer included); one with locked pixels says so and the tool stays. The Ctrl+Enter that applies an edit goes to the editor, and its repeats are ignored on the canvas, so one press never does both. The Layers panel hands the key to the canvas (`LayerListWidget::set_ctrl_enter_callback`).

Tests: `tests/ui/text_edit_shortcut_tests.cpp`.
