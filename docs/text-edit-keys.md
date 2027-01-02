# Keys that format text while it is edited

GitHub issues 897 and 898. Child of [text-tool.md](text-tool.md). `text_edit_key` (`src/ui/text_edit_keys.cpp`) names what a key event does to the text being edited; `MainWindow::run_text_edit_key` does it. Kerning itself: [text-render-calibration-kerning.md](text-render-calibration-kerning.md).

## The keys

| Key | Mac | Does |
| --- | --- | --- |
| Alt+Left, Alt+Right, with or without Shift | Cmd+Option+Left, Cmd+Option+Right | nothing selected: the kerning at the caret, -20 / +20 (1/1000 em) |
| the same | the same, or Option+Left, Option+Right | letters selected: their tracking, -20 / +20 |
| Ctrl+Alt+Left, Ctrl+Alt+Right | Cmd+Option+Shift+Left, Cmd+Option+Shift+Right | the same kerning or tracking, -100 / +100 |
| Ctrl+Shift+Q | Control+Shift+Q or Cmd+Control+Shift+Q | tracking 0 |
| Ctrl+Shift+<, Ctrl+Shift+> | Cmd | text size, -2 / +2 pt |
| Alt+Up, Alt+Down | Option+Up, Option+Down, only with letters selected | leading, -1 / +1 pt (the lines go the way the arrow points) |
| Ctrl+Up, Ctrl+Down | none | leading, -2 / +2 pt |
| Ctrl+Alt+Up, Ctrl+Alt+Down | Cmd+Option+Up, Cmd+Option+Down | leading, -5 / +5 pt |
| Alt+Shift+Up, Alt+Shift+Down | Cmd+Option+Shift+Up, Cmd+Option+Shift+Down | baseline shift, +1 / -1 pt |
| Ctrl+Alt+Shift+Up, Ctrl+Alt+Shift+Down | none | baseline shift, +5 / -5 pt |
| Ctrl+Alt+Shift+A | Cmd+Option+Shift+A | automatic leading |
| Ctrl+Shift+L, C, R | Cmd | align left, center, right |
| Ctrl+Shift+J | Cmd | justify; the last line keeps the side the paragraph was aligned to |
| Ctrl+Shift+F | Cmd | justify every line |
| Ctrl+Shift+B, I, U, H, K | Cmd | bold, italic (both as Ctrl+B and Ctrl+I: faux without such a face), underline, small caps, all caps; again turns it off |
| Ctrl+Enter, no edit open | Cmd+Return | opens the active text layer with its text selected |

- **Why a Mac differs.** Option+arrow moves the caret by a word or a paragraph, Option+Shift+arrow selects that far, Cmd+Up and Cmd+Down go to the start and end of the text, and Cmd+Shift+Q logs the user out. Those keep their system meaning: Option alone works on selected letters only, every other arrow key has Cmd and Option, and the one chord left for the baseline has the step of 1, which reaches every height.
- **Vertical text** turns the arrows with it: Alt+Up and Alt+Down go along the column, and since the next column is on the left, Ctrl+Right brings columns closer and Ctrl+Left moves them apart. Raised letters go to the right there, so Alt+Shift+Right raises. Photoshop does not turn them.
- **Fixed keys**, like Ctrl+B in an edit: no registry commands, so a hotkey set cannot move or break them. Preferences > Hotkeys lists them in "Built-in canvas keys".
- **They win only inside the edit.** The editor accepts them in `ShortcutOverride` ([text-tool.md](text-tool.md)), so Copy Merged, Inverse, Layer via Cut, Auto Tone, Auto Color, Desaturate and Show Target Path keep their keys everywhere else.
- **Layouts.** `<` and `>` count as typed (German has both on one key) and as the US comma and period keys, by native key code; on a layout without Latin letters Windows names the letter keys by their Latin one. A printable character that AltGr typed (Ctrl+Alt on Windows) is text and never a command: AltGr+Shift+A on a Polish keyboard. Where AltGr types nothing, Windows gives Ctrl+Alt the key's own letter, so that letter (`VkKeyScanW` without Ctrl+Alt) still is the command.
- **Linux.** Ctrl+Shift+U starts Unicode entry in some input methods (IBus without a desktop that turns it off). The input method sees the key first, so there it never reaches Patchy; the Character panel's underline button is the other way.
- Text without a box has no edges to justify to: Ctrl+Shift+J and Ctrl+Shift+F say so and change nothing.
- **Ctrl+Alt+arrows.** Some Linux desktops switch workspaces with them, so there they may never reach Patchy; the other steps and the Character panel do the same. On a layout with AltGr the right Alt key is Ctrl+Alt and takes the large steps; arrows type nothing, so the rule above never holds them back.
- A held key repeats the steps and leaves the on and off settings alone. `text_edit_key_step` is the one table of the steps; the Hotkeys page shows its numbers.
- Return and Backspace at the edge of a list item, and the arrows in a text with a list: [text-lists.md](text-lists.md#keys-in-an-edit).

## Steps move each run from its own value

`mutate_text_editor_paragraph_formats` changes every fragment of the selection, or of the whole text when nothing is selected (as the Character panel does; only Alt+arrow acts on the caret's gap instead). Two sizes stay two sizes. One press is one Undo step.

- **Size**: from the size in points as the Size field shows it. Sizes are whole document pixels, so the whole point that names the same pixels is the one that moves.
- **Leading**: from a fixed leading; else from the distance the lines have now (the paragraph's auto-leading fraction in Photoshop's layout, the font's line height in Patchy's own), so the first press never jumps the other way. A fixed leading turns the layer to Photoshop's layout, as the Leading field does. Automatic leading is a no-op for a layer that never had a fixed one.
- **Baseline shift**: in points from the run's own, through `set_text_format_baseline_shift` as the [panel's field](text-tool-panels.md) does, which follows the keys. Rounded to a thousandth of a point, so as many steps back leave exactly 0 and no shift in the file.
- **Photoshop 2027 on Windows, real key presses** (2027-01-02), everything selected: Alt+arrows, with or without Shift, tracking 20 and Ctrl+Alt 100 (the caret's kerning too); Alt+Up and Down leading 1 and Ctrl+Alt **5**, not the 10 some lists give; Alt+Shift+Up and Down baseline shift 1 and Ctrl+Alt+Shift 5, up raises. Ctrl+Up and Down did nothing; Patchy keeps them at 2, the step Adobe documents for size and leading. Its steps count in the type unit of its preferences (pixels in the test), Patchy's always in points, and with a bare caret its leading and baseline keys do nothing. A Mac was not measured.

## Kerning at the caret

`MainWindow::step_text_kerning` sets a manual number on the letter before the caret: that is the gap after it. A letter is a grapheme cluster, so an emoji or an accented letter of several characters is one. The status bar shows the number, and so does the Character panel's [Kerning field](text-tool-panels.md#kerning), which sets the same gap.

- **The first press starts from the font's own kerning of the pair** (`text_gap_kerning_number`), so the letters move the way the arrow points. Photoshop starts from 0, which first pushes a pair like "AV" apart on Alt+Left.
- **The gaps before it keep the font's kerning**, which Photoshop drops there: applying the edit states it as numbers ([why](text-render-calibration-kerning.md#how-patchy-draws-it)).
- At the start or end of a paragraph, beside a line break and in an empty layer there is no gap: nothing changes, and the status bar says where the caret has to be. The key is still taken, so Alt+arrow opens no menu and moves no focus.
- **A typed letter never inherits the number** (`clear_text_kerning_number`, for keys, composed text, pastes and text typed over a selection): it belongs to one gap. A manual 0 is a setting of the text and is inherited.

## Ctrl+Enter on a text layer

`CanvasWidget::keyPressEvent` asks `set_edit_text_layer_callback` after everything else that takes Enter: a pending transform, warp, crop, pen path, lasso or text rectangle, then a path chosen in the Paths panel, which loads as a selection. `MainWindow::edit_active_text_layer` opens the layer as a double-click on its thumbnail does (a hidden layer included); one with locked pixels says so and the tool stays. The Ctrl+Enter that applies an edit goes to the editor, and its repeats are ignored on the canvas, so one press never does both. The Layers panel hands the key to the canvas (`LayerListWidget::set_ctrl_enter_callback`).

Tests: `tests/ui/text_edit_shortcut_tests.cpp`.
