# Find and Replace Text

Edit > Find and Replace Text... (GitHub issue 804; hotkey id `edit.find_replace_text`, no default
key) searches the text of the document's type layers, steps through the matches in Type sessions
and replaces them. Split from [text-tool.md](text-tool.md).

Code: `src/ui/text_find_replace.{hpp,cpp}` (matching, the replace inside a `QTextDocument`, the
layer list and counts), `src/ui/find_replace_text_dialog.{hpp,cpp}` (the window, which only reports
button presses), `src/ui/main_window_find_replace_text.cpp` (sessions, stepping, Replace All).
Tests: `tests/ui/text_find_replace_tests.cpp`.

## Matching

`find_text_matches(text, needle, options)` returns non-overlapping matches in UTF-16 units, the
unit of `QTextCursor` positions.

- Case is ignored unless **Match case** (`QString` case folding, so one character never matches
  two: "ß" does not match "SS").
- **Whole words**: an end of the match that is a letter, digit, mark or underscore must not
  touch another such character. An end that is punctuation or a space is a boundary already,
  so "(c)" is found inside "x(c)y".
- Paragraph and line breaks compare equal however they are spelled (`\n`, `\r`, `\r\n` in the
  needle, U+2028, U+2029). The window's fields are single lines; a script can pass a break.
- Ignore Accents is not offered.

Counting and "which layers have a match" read the layer's stored text (`patchy.text`). Positions
for selecting and replacing always come from the session's `QTextDocument`
(`text_document_search_text`: `toRawText`, one character per cursor position), never from the
stored text.

## Scope and locked layers

`text_layers_for_search` lists text layers in Layers panel order, top first, groups walked in
place. "All text layers" is every one in the document, hidden layers included (a hidden layer's
text still ships in the file, and a replace that skipped it would leave the old wording there).
"Selected layers" is the panel selection plus the text layers inside selected groups.

A layer whose text cannot be edited (`text_layer_refuses_text_edits`: a lock that covers its
pixels, its own or a group's, or a preserved text boundary) is never opened or changed. Its
matches are counted apart and the result line says how many such layers were skipped.

## Find Next and Find Previous

`MainWindow::find_text_step` selects one match in a Type session, so the highlight is the
session's own selection:

- With a session open on a layer in scope, the search continues from its selection (after the
  selection end going forward, before its start going back).
- With no more matches there, the next layer that has one is opened (`open_text_session_for_find`:
  the session before it is committed through `finish_active_text_editor`, the layer becomes
  active and its row is revealed, `add_text_at` opens the session as a T thumbnail double-click
  does). The search wraps past the last layer to the first, and back into the starting layer.
- With no session, it starts at the active layer when that has a match, else at the first.
- `select_found_text` sets the selection and, when the match's end lies outside the view area
  (`CanvasWidget::view_content_rect`, less a 24 px margin), centers the view on it. The point
  comes from the editor's `ImCursorRectangle` answer, which already follows a turned or warped
  session's overlay.
- Stepping changes nothing. A session the search opened and nothing changed is dropped, not
  applied, when the search moves on (`end_text_session_for_find`, `find_opened_text_editor_`):
  an applied point-text session commits its live render even when unchanged, which would
  re-render every layer a search only passed through. A session the user opened, or one a
  Replace changed, is committed as usual. The last session stays open when the window closes
  and is then an ordinary Type session.

The window is the Character panel's kind: `run_non_modal_dialog`, one instance
(`find_replace_text_dialog_`), and its object name `findReplaceTextDialog` is matched by
`is_text_option_widget`, so focus moving into it never commits the session it just opened. The
keyboard stays in the window (Enter is Find Next); closing it hands the keyboard to the session.
The fields and options are kept for the run in `find_replace_text_state_`, and a word selected
in an open session seeds Find.

## Replace and Replace All

- **A replacement takes the character format of the first character it replaces**
  (`replace_text_range`: `QTextCursor::insertText(text, format)` over the selected range). Runs
  outside the match and every paragraph (block) format are untouched; nothing goes through
  `setTextRuns`, which restarts from the first run. An empty replacement deletes the match.
- **Replace** (`replace_found_text`) changes the session's selection when it is a match under the
  current options, puts the caret after the new text (so the search never finds a match inside
  what it just wrote) and finds the next. Without a selected match it only finds. The change is
  part of the open session: it becomes a "Type" step when the session commits, with any other
  replacements made in that layer.
- **Replace All** (`replace_text_in_layers`) ends an open session the same way, then runs one hidden session
  per unlocked layer with a match through `commit_text_layers_in_hidden_sessions` with an edit
  callback (`replace_text_matches`, last match first, one edit block), all under one
  "Replace Text" undo step. The result line counts matches, changed layers (when more than one)
  and skipped locked layers.
- **Replace All refreshes the Layers panel once at most** (GitHub issue 804 follow-up). The pass
  puts the active layer back and then refreshes: the rows of the layers it opened, in place,
  when they are few, else one rebuild
  ([font-resolution-missing-fonts.md](font-resolution-missing-fonts.md#missing-fonts), the pass's
  refresh rule). The active layer, the selected rows, the scroll position and the filter come
  out as they went in. Before, the panel was rebuilt twice: 0.87 s of a 1.0 s Replace All on the
  375 rows of issue 778's imported Illustrator page. Measured on one host in one build with
  both orders (December 2026, two matches in one layer): 1.6 s with the two rebuilds, 0.08 s
  with the one row in place; with the Text filter on (27 rows) 0.13 s and 0.08 s. Test:
  `ui_find_replace_text_replace_all_refreshes_only_the_changed_rows`.
- A changed layer is laid out and rendered by Patchy, as retyping does: a layer still showing the
  pixels a PSD saved gets Patchy's render, a missing font is replaced by the face the session
  draws it in, and the next PSD save writes the layer's TySh and Txt2 from the new text
  ([txt2.md](txt2.md)).

## Scripting

`doc.findText(find, options?)` and `doc.replaceText(find, replacement, options?)`
([scripting.md](scripting.md)); options `{matchCase, wholeWords, layers}`, unknown keys throw.
`findText` counts (`{matches, layers, lockedMatches, lockedLayers}`) and changes nothing.
`replaceText` is Replace All (`{replaced, layers, lockedLayers}`) through the same
`replace_text_in_layers`, inside the run's own undo entry; with nothing to replace it takes no
undo entry and leaves the document unmodified.
