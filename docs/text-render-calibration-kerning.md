# Manual kerning: how it is drawn

GitHub issue 897. Split from [text-render-calibration.md](text-render-calibration.md). Where the files keep it: [txt2-kept-settings.md](txt2-kept-settings.md#kerning). What sets it: the [keys](text-edit-keys.md) and the Character panel's [Kerning field](text-tool-panels.md#kerning).

## What Photoshop draws

Photoshop 2027 captures, 60 single-setting files in `local-test-fixtures/psd/ps2027_text_kerning` and `ps2027_text_kerning2` (`scripts/dev/text-tracking/capture-kerning.jsx`); the committed `photoshop-text-kerning.psd` has 13 of the cases as layers.

- A manual number is the gap after its letter, in 1/1000 of **that letter's** size. It takes the place of the font's pair kerning (Metrics) and does not add to it: 0 is no kerning.
- The gap **before** a manual letter loses the font's pair kerning too, unless it has a number of its own.
- It adds to tracking. In horizontal text the horizontal scale multiplies it, in a column the vertical scale; superscript and subscript scale it with the letter.
- The number of a line's last letter counts when the line is centered, right-aligned or justified, and in a centered column. Tracking's last gap does not.
- Letters that stand upright in a column have no pair kerning; rotated ones behave as horizontal text.
- Optical is drawn by Photoshop from the letters' shapes. Patchy draws it as Metrics.

## How Patchy draws it

The model is the left-letter one: a run with `kern:<n>` sets the gap after each of its letters, and a Metrics letter keeps the font's kerning also right before a manual one. Photoshop takes it away there even when the file says Metrics, so applied text states that gap: `state_font_kerning_before_manual_letters` gives the letters before a manual one the number the font's kerning amounts to, back to the first pair the font does not kern. Only the gap at the caret moves, and Photoshop draws the same. Like every manual number, a stated one stays when the font changes; it goes when the kerned gap it was stated for is set back to Metrics (`unstate_font_kerning_before`).

- **Horizontal text**: `apply_manual_kerning_to_document` (`src/ui/text_document.cpp`), called by `build_text_render_document`, turns the font kerning of each manual run off and adds the number to its letter spacing. The raster, the caret, the outlines (Convert to Shape, Create Work Path), the PDF's text, path text and warped and rotated text all come from that document, so they agree. Text without manual kerning is not touched.
- Qt shapes each format on its own, so a pair across the start of a manual run would lose the font's kerning there; it is measured on the pair and put back as letter spacing (`text_pair_kerning`).
- **Columns** place each cell themselves: `VerticalTextCell::kerning` (`src/ui/text_layout.cpp`).
- Letter spacing breaks up ligatures in Qt: an "fi" with a number, 0 included, is drawn as two letters, where Photoshop keeps the ligature and puts the gap after it.
- The editor's own `QTextDocument` has none of this, nor capitals, superscripts and subscripts, so the frame of point text that has any is as wide as the render document's letters (`text_document_widths_need_render_layout`); a centered frame has to fit them exactly.
- Cursive scripts (Arabic and its relatives) keep their joins: no number is drawn inside them.

A Photoshop file that already carries manual kerning shows Photoshop's own pixels until its text is laid out again (an edit, a transform, Update All Text Layers); then the letters stand where Photoshop has them, where an older Patchy drew the font's kerning. Opening and saving changes nothing.

Tests: `ui_text_kerning_matches_photoshop`, `ui_text_kerning_is_the_same_in_every_kind_of_text`, `text_engine_kerning_matches_photoshop_files`, `text_kerning_records_speak_of_letters`.
