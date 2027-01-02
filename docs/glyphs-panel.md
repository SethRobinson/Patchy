# Glyphs panel

Window > Glyphs (GitHub issue 900) lists the characters of one font, finds them by name or code, and puts them into the text being edited. Its second view lists the other forms of the one character selected in the text. Read the binding limits first: [Glyphs panel](legal-constraints-interface.md#glyphs-panel). The patent record is [patent-research-glyphs.md](patent-research-glyphs.md).

Code: `src/ui/glyphs_panel.*` (the panel), `src/ui/glyph_grid.*` (the grid and the faces it draws), `src/ui/unicode_characters.*` (names, blocks, typed codes), `src/core/opentype_tables.*` (the font tables), `src/ui/letter_forms.*` (the forms of one letter), `src/ui/main_window_glyphs.cpp` (the window's side). Tests: `tests/ui/glyphs_panel_tests.cpp`, `tests/core/opentype_tables_tests.cpp`.

## Place and identifiers

- Panel id `glyphsDock`, title row prefix `glyphs`, action `windowPanelGlyphsAction`, command `window.panel_glyphs` without a default key, script name `glyphs`. All permanent.
- The last section of the column and closed on a first launch, like the Assets panel ([right-docks.md](right-docks.md)).
- Settings keys: `glyphs/cellSize` (the cell's side in pixels) and `glyphs/recent` (up to 24 entries, the last one first: the code in hexadecimal, the family and the style, with tabs between them).

## The font on show

- `sync_glyphs_panel` gives the panel the family and style the options bar shows, which is the font at the caret of an open text, the font of the selected text layer, or the font of the next text. `refresh_text_style_combo`, a style pick and `refresh_options_bar` ask for it through `queue_glyphs_panel_sync`, which runs once after the events at hand.
- A font or style picked in the panel turns **Text Font** off, and the panel keeps that font until the button is on again. A pick in the panel never changes the text's font.
- A closed panel reads no font: `show_font` marks the font stale and `showEvent` loads it.
- `glyph_face` opens the one face that text in this family and style is drawn with, asked for by a writing system the face has, so that Qt never answers with a stand-in. The last 32 faces stay open.

## Which characters

- `font_characters` reads the font's `cmap` table itself: Qt has no call that lists a face's characters, and asking for each of 1.1 million codes stalls. It takes the subtable the shaping engine takes (full Unicode, then the basic plane, then a symbol font's own codes from U+F000) and reads formats 0, 4, 6, 10, 12 and 13. A font file is anyone's data, so every offset is checked.
- Left out: control codes, the line and paragraph separators, noncharacters, U+FEFF and U+FFFC, which are no characters of a text. Glyphs without a character are not listed, since nothing could be inserted for them.
- **Show** narrows the list to a kind (from the character's general category) or to a block of the Unicode standard. Only kinds and blocks the font has something of are offered. Block names are the standard's and stay in English.

## Search

- Over the whole font, whatever Show says; Show is off while the search box has text.
- Words are looked up in Patchy's list of Unicode names, each word from the start of a word of the name ("arr left" finds LEFTWARDS ARROW), and never in the font.
- A code is exact: `U+2605`, `0x2605`, `\u2605`, or four to six hexadecimal digits. Digits that can also be a word ("face") find both.
- One character, or pasted text that is not plain ASCII, finds those characters.
- The list is `src/ui/unicode/characters.txt`, made by `scripts/dev/generate-unicode-characters.py` from three files of the Unicode Character Database ([license](legal-licensing.md#unicode-character-names)). It is read on first use.

## The grid

- `GlyphGrid` draws the cells on show and nothing else, keeps at most 2000 cell pictures, and drops them on a theme or screen change. Nothing on a repaint depends on the size of the font (`ui_glyphs_panel_draws_visible_cells_only`).
- A letter is its outline at one size on one baseline, scaled down only when it would leave the cell. An emoji face's glyphs are drawn in their own colors ([text-tool.md](text-tool.md)).
- A character without ink (a space, a joiner) shows its short name or its code in a dashed frame. A combining mark stands over a dotted ring.
- Ctrl and the wheel, or the slider, change the size of the cells.

## Inserting

- A double-click, Enter in the grid, or the Insert button. `insert_character_into_editor` puts the character in at the caret or over the selection as ordinary text with the cell's family and style and every other setting of the letter that was there. The letters typed next keep the format they had before, whatever font the character came from.
- One Undo step of its own, never joined with the letters typed before it.
- The text stays open: `is_text_option_widget` counts the panel and its lists as part of the text session. The panel takes the click on its buttons, labels and gaps itself (`Qt::ClickFocus`, and the scroll area around it passes the focus on) and gives the keyboard back to the text: without that the scroll area gets it, which closes the text. A double-click or Insert gives the keyboard back to the text; Enter leaves it in the grid for the next pick. While a text is open, letter keys pressed in the grid go to the text instead of switching tools. Escape goes back to the text, or empties the search box first.
- Enter in the search box only moves to the found characters. A search never inserts by itself.
- Without an open text nothing is inserted and no layer is made. The button is off, and the panel and the status bar say to edit a text first.
- The row under the grid keeps the characters inserted last, each in its own font.

## Other forms

- **Characters** and **Other Forms** at the top switch the view (`show_forms`). Every start begins with the characters. In the second view the font, search, Show and recent rows are away: the font is the letter's own.
- It lists the forms of the one character selected in the text (`selected_letter_in`, `set_selected_letter`): the ordinary one first, then the others by glyph number, each once. With All Caps the character is the capital that is drawn. Without a selected character, or with more than one, it says to select one.
- `letter_forms` reads the one-for-one substitutions of the font's `GSUB` table (`font_glyph_forms`) in the features a person chooses, and keeps a form only when shaping the letter by itself with that feature gives it. The cells name no feature.
- A double-click, Enter or **Use** gives the letter the form (`set_selected_letter_form`): that letter alone, one Undo step, the selection as it was, and the letter's stylistic sets off. The cell in use is marked, for a letter Photoshop gave a stylistic set too. The ordinary cell takes the form away, and a letter with a form always has that cell, whatever the font on this computer lists.
- The text keeps its characters, so a search or a copy still finds them. What is stored, written to a PSD and drawn: [txt2-glyphs.md](txt2-glyphs.md). Exports and Convert to Shape draw from the same plan.
- Glyphs that no character leads to are not listed. Photoshop files that have one keep it and draw it.
