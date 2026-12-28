# Own text in the font list's preview pane

Split from [font-picker.md](font-picker.md) (`src/ui/font_picker.*`).

GitHub #887 follow-up. *(legal)*:
[limits](legal-constraints-interface.md#font-and-style-preview-on-the-canvas). The pane shows the
family's name, then the start of the text a pick would change in place of the stock sentence, for
the one family it is on. There is no option for it. `FontPickerCombo::set_sample_text_source` is set
by the options bar only: Resolve Missing Fonts and Recognize Text keep the stock samples.

- **Which text** (`MainWindow::font_list_sample_text`): in an open text session the selected letters,
  or all of it with nothing selected. Without a session, the active layer when it is a text layer a
  pick would change, else the topmost such layer of the selection. An untouched "Type" of a new
  session is not the user's text. It is read each time the popup opens and goes with the popup.
- **One line** (`font_sample_line`): line breaks and runs of blanks become one space, blanks in front
  are skipped, and it is cut to at most 120 UTF-16 units at a grapheme boundary before any font sees
  it. The pane elides it at its width.
- **Every letter or none** (`draws_whole_text`): the line is laid out in the family without font
  merging, and each glyph must come from the family's own face and not be the missing-glyph box. A
  check letter by letter is not enough: Qt draws a letter of a writing system the family does not
  claim in another family, also without merging. If any letter fails, the pane keeps all its stock
  lines; letters are never dropped.
- Any script works. A writing system whose stock sample shares a script with the text moves to the
  "Also supports" line. The Latin sentence goes whenever the user's text shows.
- Symbol faces keep their glyph sample: they draw signs for letters and digits. One that claims no
  Latin shows text beyond U+00FF that it covers (emoji, a script Qt files under Symbol).
- Tests (`tests/ui/font_canvas_preview_tests.cpp`): `ui_font_list_sample_*`,
  `ui_font_sample_line_keeps_whole_characters`, `ui_font_picker_in_dialogs_keeps_the_stock_sample`.
