# Txt2: settings Patchy keeps and does not draw

Part of [txt2.md](txt2.md) (the block's format, key map and writer). These are Photoshop
paragraph and character settings Patchy reads, carries through its editor and writes back
without drawing anything from them.

## The settings

Hyphenation and the Middle Eastern settings change how Photoshop lays text out; Patchy has no
hyphenation, kashida insertion, digit substitution or diacritic positioning, so it only keeps
the values a file has through an edit and a save (GitHub issue 683; COM captures on This PC,
November 2026: one throwaway box layer per setting, set through Action Manager on the
`textLayer` `paragraphStyle` or `textStyle` property, then both blocks read). There is no UI.

- **Hyphenate** (`hyphenate`): Txt2 `/9`, TySh `/AutoHyphenate` on every paragraph run.
  Photoshop 2026 writes it off for a new layer (its "Basic Paragraph" sheet has `/9 false`;
  the normal sheets keep `true`), so a paragraph Patchy writes has it off unless the file had it
  on.
- **Hyphenation settings** (`hyphenateWordSize`, `hyphenatePreLength`, `hyphenatePostLength`,
  `hyphenateLimit`, `hyphenationZone`, `hyphenateCapitalized`): Txt2 `/10` to `/15`, TySh
  `/HyphenatedWordSize`, `/PreHyphen`, `/PostHyphen`, `/ConsecutiveHyphens`, `/Zone` (no TySh key
  for capitalized words). The TySh run always carries the effective values (`/ConsecutiveHyphens
  8`) while the default sheets say `/13 0`, so the reader takes the TySh run and only the Txt2
  run's OWN sheet over it, never the parent sheets.
- **Kashida width**: Txt2 paragraph `/40` only.
- **Line composer** (`textEveryLineComposer`; the Paragraph panel menu's Adobe Every-line
  Composer or Adobe Single-line Composer): Txt2 `/29`, TySh `/EveryLineComposer` on every
  paragraph run. Photoshop 2026 writes false (Single-line) for a new layer and in every default
  sheet. Patchy breaks lines one at a time. See [Line composer](#line-composer) for where
  Photoshop takes the value from.
- **Kerning** (`autoKern`: Metrics, Optical or manual with its number), see [Kerning](#kerning).
  Manual is drawn; Optical is kept and drawn as Metrics.
- **Digit set, diacritic offsets, mark distance, Justification Alternates**: Txt2 style `/70`,
  `/72`, `/73`, `/87`, `/75`. Photoshop 2026 writes no TySh key for any of them; older versions
  wrote `/HindiNumbers` (true for Hindi and Farsi digits), which Patchy writes back for a run
  with a digit set and reads only for a layer without a Txt2 object.

Model: `PsdTextParagraphRun` (`auto_hyphenate`, the five numbers, `hyphenate_capitalized`,
`kashida_width`, `every_line_composer`), paragraph runs v6 column 11 tokens `hyphenate`,
`hyphenation:<word>:<before>:<after>:<limit>:<zone>:<capitalized 0|1>`, `kashida:<n>`, `everyline`
(`serialize_paragraph_run_settings`), the editor's `kTextBlockPhotoshopSettingsProperty`; and
`PsdTextStyleRun` (`digit_set`, `diacritic_x_offset`, `diacritic_y_offset`, `mark_y_distance`,
`justification_alternates`), runs v9 column 16 tokens `digits:<n>`, `diacx:<v>`, `diacy:<v>`,
`marky:<v>`, `justalt`, and (`kerning_mode`, `kerning`) `kern:optical`, `kern:<number>`, the
editor's `kTextMiddleEasternFormatProperty`. Each token is written
only off its default, so other text keeps its metadata. Hyphenate, the Kashida width, the line
composer and the style keys resolve through the run's sheet, its parent sheet and the document's
default sheet, as the composer does.

Acceptance (Photoshop 2026 over COM, `photoshop-open-check.ps1` and a `textKey` readback): the
reporter's Hebrew and Arabic files re-rendered and saved by Patchy, a Patchy-born file with
Latin, Hebrew and Arabic boxes, and the two round-trip tests' files all open clean
(`textWarningLevel 0`, no `oldText`). Hyphenate reads off on every layer that had it off and on
new layers, and the
hyphenation numbers, `kashidaWidthNone`, `hindiDigits` / `farsiDigits` / `arabicDigits`,
`diacXOffset -100`, `diacYOffset 25.5`, `markYDistFromBaseline 0` and Justification Alternates
read back on the paragraphs and runs that carry them.

Tests: `text_engine_hyphenation_round_trips`, `text_engine_middle_eastern_settings_round_trip`,
`text_engine_issue_683_reporter_settings_survive_an_edit_if_available`
(`local-test-fixtures/psd/issue-683/`: the reporter's Hebrew and Arabic Photoshop files),
`ui_text_keeps_photoshop_paragraph_and_middle_eastern_settings_through_edits`.

## Line composer

Where Photoshop 2026 (27.11) takes a paragraph's line composer from, by render probes on
GitHub issue 672's file (four justified Arial paragraphs; the two composers break all four
differently, and a `textStyle` set that changes nothing makes Photoshop lay the text out again
without touching the paragraph style):

- The Txt2 paragraph run's own `/29`; a run that leaves it out takes its parent
  ParagraphSheetSet entry's (`/0/0/6`, "Basic Paragraph" in Photoshop's files). With only that
  sheet edited to true the layout is pixel-identical to an explicit Every-line one; the other
  set entry and `/1/3` change nothing while the parent names the key. The TySh run's value is
  not consulted when the layer has a Txt2 object. The reader (`object_paragraph_composers`)
  goes run, parent, `/1/3`; the TySh run (then its normal paragraph sheet) serves a layer
  without an object.
- Issue 672's file is Single-line: its runs name only `/0`, every sheet and TySh run says
  false, and Photoshop's fresh layout matches the stored pixels and an explicit Single-line one
  exactly. A Patchy save of it (false stated on each run) lays out the same in Photoshop.
- **An Action Manager `set` whose `paragraphStyle` leaves `textEveryLineComposer` out turns
  Every-line on** (and `burasagari` to `burasagariStandard`, `/24 1`). The `textKey` getter
  reports only what the run states, so writing a layer's own `textKey` back, or the DOM's
  `textItem.justification = textItem.justification`, changes the composer of such a layer and
  re-breaks its lines. Never use either to read a setting or to refresh a reference render.
  To re-lay text out, set the layer's own `textClickPoint` alone (Testy's `refreshText`:
  every paragraph and run reads back identical, mixed runs included), or, only on a layer
  whose runs all have tracking 0, a `textStyle` set of tracking to another value and back
  (`ps-relayout.ps1`; it levels every run's own tracking). A set of `textStyleRange` alone
  resets the layer's anti-aliasing.

Acceptance (Photoshop 2026 over COM on This PC, November 2026): the Every-line version of
issue 672's file, a layer with one Every-line and one Single-line paragraph, and issue 672's
file itself, each run through Type > Update All Text Layers and saved by Patchy, open clean
(`textWarningLevel 0`, no `oldText`), read `textEveryLineComposer` back as in the source on
every paragraph, and after Photoshop lays them out again match Photoshop's layout of the source
file pixel for pixel.

Tests: `text_engine_line_composer_round_trips`, `text_engine_line_composer_reads_photoshop_sheets`,
`text_engine_photoshop_line_composer_survives_an_edit_if_available` and
`ui_update_all_text_layers_keeps_the_line_composer_if_available`
(`local-test-fixtures/psd/every-line-composer/`, Photoshop 2026 captures),
`ui_update_all_text_layers_keeps_the_line_composer`.

## Kerning

Photoshop's kerning setting (the Character panel's V/A field; Action Manager `textStyle` key
`autoKern`: `metricsKern`, `opticalKern`, `manual`, with the numbers in the text key's
`kerningRange`). How it is drawn: [text-render-calibration-kerning.md](text-render-calibration-kerning.md).

Three records hold it, and they disagree by a letter (`src/psd/psd_text_kerning.hpp`):

- **The object's kern runs**, the Txt2 model's `/8` (between the style runs `/6` and `/10`): `<< /0
  [ << /0 << /0 200 >> /1 1 >> ... ] >>`, one entry per letter with a number (1/1000 em, the gap
  **after** it) and `<< /0 << >> /1 n >>` for a stretch without. Absent in text without numbers.
- **The style run's `/11`**: 0 manual, 1 Metrics, 2 Optical, of the gap **before** a letter. A number
  after "A" in "HAVH" makes "HA" manual.
- **The TySh run's `/AutoKerning false /Kerning <n>`**: also of the gap before a letter, so the number
  of the last letter is on the closing paragraph mark. Photoshop writes `/AutoKerning true /Kerning 0`
  there in most files and reads it only for a layer without a Txt2 object (older files).

A style run's `/10` is the **character rotation** in degrees (Action Manager `characterRotation`), never
kerning. Patchy 1.63 to 1.65 wrote the kerning number there: Photoshop shows such a run as manual 0 and
turns its letters by that many degrees once it lays the text out again. The reader takes the number from
it only in a file Patchy signed that has no `/8`.

Where Photoshop takes `/11` from: the style run's own; a run
that leaves it out takes the character style (`/32`) of its paragraph's parent ParagraphSheetSet
entry, ahead of the run's parent style sheet, like the type size ([txt2.md](txt2.md#key-map-pinned-by-single-setting-captures)). "Basic Paragraph" says
`/11 0` in files Photoshop CC wrote and `/11 1` in Photoshop 2026's, so a run that states
nothing is UNKERNED in such an older file (the psd-tools `effect-stroke-gradient.psd`: 85.8 px
wide, 82.3 px once a save stated Metrics). The reader (`object_style_kerning`) goes run, the
paragraph run's own `/32`, the parent paragraph sheet's `/32`, the parent StyleSheetSet entry,
`/1/2`.

Patchy keeps it as `PsdTextStyleRun::kerning_mode` and `kerning`, always the gap after each letter:
runs v9 column 16 tokens `kern:optical` and `kern:<number>` (manual), written only off Metrics; the
editor carries them with the Middle Eastern settings (`kTextMiddleEasternFormatProperty`).

- **Reading** (`text_gap_kerning`): the number of `/8`, else manual 0 before a manual letter (what
  Photoshop draws), else `/11`. In a file Patchy signed the TySh names every manual gap and decides,
  so a gap whose font kerning only Photoshop drops keeps it; without `/8` both records are an older
  Patchy's, on the letter itself.
- **Writing**: `text_object_kerning` gives `/8` and the style runs, `runs_with_tysh_kerning` the TySh
  runs. In Photoshop the gap before a kerned letter loses the font's kerning once the text is laid out
  again there, unless it has a number, so edited text [states one](text-render-calibration-kerning.md#how-patchy-draws-it).
  A 0 between a Metrics and a manual letter is left to the
  next letter's `/11`, or the loss would creep one gap along on every save.

Tests: `text_engine_kerning_round_trips`, `text_engine_kerning_reads_photoshop_sheets`,
`text_engine_kerning_matches_photoshop_files`, `text_kerning_records_speak_of_letters`,
`ui_update_all_text_layers_keeps_photoshop_anchor_kerning_and_anti_aliasing`.

## Paragraph settings not kept yet

`engine_paragraph_properties` and `paragraph_sheet` still write fixed values for the rest of
the paragraph sheet, so a paragraph Patchy rewrites loses a file's own:

- Top-to-top Leading (TySh `/LeadingType 1`, Txt2 `/8 1`) and Roman Hanging Punctuation (TySh
  `/Hanging true`, Txt2 `/21 true`): confirmed with a Photoshop 2026 capture
  (`local-test-fixtures/psd/every-line-composer/justify-modes-leading-above-hanging-photoshop.psd`).
  After a Patchy text update and save both read back off, and Photoshop's next layout pulls
  the hanging punctuation back inside the box. Patchy writes `/Hanging true` only for a
  hanging indent of its own.
- The Justification dialog's word, letter and glyph spacing (TySh `/WordSpacing`,
  `/LetterSpacing`, `/GlyphSpacing`; Txt2 `/17` to `/19`), `/Burasagari` (`/24`) and
  `/KinsokuOrder` (`/25`): written fixed too, not yet checked against a Photoshop file (an
  Action Manager `paragraphStyle` set of the `justificationWord...` doubles is refused; set
  them through a whole `textKey`).
