# Picked glyphs in Photoshop's text records

Parent: [txt2.md](txt2.md). How Photoshop 2027 (28.0) stores a glyph picked by hand for a letter in its
Glyphs panel, and what Patchy reads and writes (GitHub issue 900). Captures: `local-test-fixtures/psd/glyph-alternates/`
(gitignored, `README.txt` inside). The TySh says nothing about a picked glyph.

## The records

A pick is stored in one of four ways:

| What was picked | Where it is |
|---|---|
| A glyph with a Unicode character of its own | nowhere: the letter in the text is replaced (a 1 becomes U+00B9) |
| A glyph of a stylistic set | the letter's style run: `/85`, one bit for each set (ss01 is 1, ss04 is 8), with `/18 false` |
| Another glyph that a feature gives for the letter | the object's `/9`, with the feature |
| A glyph that no character leads to | the text has U+FFFD, and `/9` the glyph number with an empty feature |

`/9` stands in the object's model between `/6` (or the kern runs `/8`) and `/10`, built like the kern runs:

```
/9 << /0 [ << /0 << /0 << /0 11041 /1 (nalt) /2 [ 8 ] >> >> /1 1 >> << /0 << >> /1 5 >> ] >>
```

- An entry's `/1` is its length in UTF-16 units; the entries cover the text with its closing mark. An entry without a pick is `<< >>`.
- `/0` is the glyph number, `/1` the feature as four plain letters (the block's other strings are UTF-16), `/2` which of the feature's choices, counted from 1 and left out for the first.

What Photoshop draws from it, by records written by hand and laid out again:

- For a letter, the feature and the choice decide. The glyph number is not looked at: a wrong one draws the feature's glyph, and a feature the font does not have, or an empty one, draws the ordinary letter.
- For U+FFFD with an empty feature, the glyph number decides.
- Records of this form open without a message and are still there after Photoshop saves the file again.

## In Patchy

- `PsdTextStyleRun::picked_glyph` (glyph, feature, choice) and `stylistic_sets` (the mask of `/85`), runs v9 column 16 tokens `glyph:<number>:<feature>:<choice>` and `sets:<mask>`. Permanent, written only when set, and left out by a reader that does not know them. Text without them keeps its bytes.
- **Reading**: `object_picked_glyphs`, laid over the runs by `runs_with_picked_glyphs`; `/85` resolves through the run's sheet, its parent and the document's with the other Txt2 settings (`object_style_features`). A pick without a feature on a letter is dropped, since Photoshop draws the letter.
- **Writing**: `picked_glyph_runs`, one entry for each picked letter (two units for a character above U+FFFF), none on a line break, and no `/9` at all for text without a pick. `/85` is the run's mask.
- **Drawing** (`apply_text_character_styles_to_document`): a picked letter is shaped with its own feature and choice and none of the run's others, in a column too. U+FFFD is drawn by number from the font itself (`kTextRenderGlyphFormatProperty`), and only when that font is installed. The layout keeps the picked glyph's own width. What is measured for a layer's bounds is the picked glyph too, for a letter with a baseline shift as well, so a swash is never cut off. The sets are features like the rest ([text-character-styles.md](text-character-styles.md)).
- A pick belongs to one letter in one font. Text typed or pasted beside it or over it does not take it over (`clear_text_settings_of_one_letter`), and another family or face removes it (`clear_text_picked_glyph`).
- An untouched Photoshop layer keeps its own records as before.
- Checked in Photoshop 2027: a file Patchy saved with a picked Gabriola R (`ss06`) and Calibri e (`smcp`) opens without a message, and Photoshop draws the same glyphs in the same places when it lays the text out again. A stylistic set works in `/9` as well as in `/85`.

Tests: `text_picked_glyph_tokens_round_trip`, `text_engine_picked_glyphs_round_trip`, `text_engine_photoshop_picked_glyphs_survive_an_edit_if_available`, `ui_glyphs_panel_form_is_drawn_and_kept` (layer, saved PSD, drawn again, Convert to Shape), `ui_glyphs_panel_form_in_columns_and_raised_letters`.
