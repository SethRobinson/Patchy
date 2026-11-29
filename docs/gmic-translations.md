# G'MIC filter text translations

Split from [gmic.md](gmic.md). The G'MIC Filter Library dialog shows G'MIC's own filter text
(filter and folder names, parameter labels, choice entries, notes and link labels) in the UI
language. The text is translated for display only; everything a script or a saved setting
names stays G'MIC's English.

## Files and license

- `translations/gmic/gmic_<code>.ts`: one Qt catalog per non-English language, separate from
  `patchy_<code>.ts` (lupdate never sees them). Compiled to `gmic_<code>.qm` beside Patchy's
  catalogs, only when `PATCHY_ENABLE_GMIC` is on (the web build ships none).
- License: CeCILL-C, the license of the G'MIC text they translate (decided November 2026);
  `translations/gmic/README.md` and the G'MIC entry of `NOTICE-THIRD-PARTY.md` say so.
  Patchy's code stays MIT. Never take text from G'MIC-Qt's translation files or filter CSVs
  (GPL-3, [legal-constraints-filters.md](legal-constraints-filters.md)).
- `translations/gmic/gmic_contexts.txt`: `<filter id><TAB><English text>` pairs that need a
  translation of their own in that filter (empty so far).
- `scripts/dev/gmic/gmic_translations.py`: extraction, update, the build check, and JSON
  export/import for translators. Standard library only.

## What is extracted

The extractor reads `gmic_stdlib.gmic` with a Python port of `parse_catalog`
(`gmic_catalog.cpp`), limited by `patchy_filters_allowlist.txt`, so it sees exactly the
offered filters. Per filter: folder names, the filter name, each parameter's name (not for
note, link, separator or value), every choice entry, note text, and a link label that differs
from its URL. Keys are the English text exactly as declared, trailing spaces included.

- Contexts: `gmic` (shared), `gmic-folder` (folder names: the folder "Frames" holds picture
  frames, the label "Frames" counts animation frames), `gmic:<filter id>` (listed in
  `gmic_contexts.txt`). Lookup tries the filter's context, then the shared one.
- Not translated: text with no run of two letters, or whose letter runs are all units
  (`px`, `deg`, `dB` and the others in `UNITS`): "1x1", "50%", "R", "45 deg.".
- Credit notes ("Author: <i>NAME</i>. Latest Update: <i>DATE</i>.", with two or three names)
  collapse to three templates with `%1`... placeholders; names and dates stay as written.
  The rest (about 650 notes, the bulk of the text) are translated whole. Embedded
  `data:image` pictures are part of the key and must survive unchanged.
- The rules are mirrored in `src/ui/gmic_display_text.cpp` (`gmic_text_needs_translation`,
  the credit patterns). Change both together; `ui_gmic_text_follows_the_ui_language_and_falls_back_to_english`
  fails when the C++ side shows a string the catalogs lack.

## Runtime

`src/ui/gmic_display_text.{hpp,cpp}`: `gmic_display_text(filter_id, text)`,
`gmic_display_folder`, `gmic_display_note`. The current language's `gmic_<code>.qm` is
loaded on first use after a language change into a private `QTranslator` that is never
installed, so it cannot shadow Patchy's own strings. A miss shows the English text.

- Callers: the parameter panel (labels, choices, notes, links), the dialog (tree, title,
  folder line) and `main_window_gmic.cpp`'s filter name for status, undo and Last Filter.
- The dialog keeps each tree item's English name (`kEnglishNameRole`); search matches every
  word against the shown or the English name of the filter and its folders.
- Stays English: `Filter::id`, `patchy.gmic.list()` (names, folders, parameter names, choice
  labels), `layer.applyGmic` keys and choice labels, the values a choice passes (its index),
  layers a filter names after itself (`GmicRunInput::filter_name`), and engine messages.
- The dialog shows the language it opened in; it does not relabel on a language switch.

## Markup rules for translators

A translation keeps its source's tags with the same attributes (`<span color=...>`, `<a
href=...>`, `<img src=...>`), its entities, the count of literal `\n` (two characters), and
its `%N` placeholders and its non-breaking spaces (U+00A0, spacing in the LUT credit lines),
and has no real line break. `check` and `import` enforce this.

Kept English on purpose, in every language: LUT, film-stock and preset names (the Color
Presets and Simulate Film choices, so they match the names used online), operator and person
names (Kuwahara, Retinex), and credit lines. Category entries and colour schemes in other
filters are translated.

## Build gate and packaging

`patchy_check_gmic_translation_catalogs` (CMakeLists.txt, before `patchy_gmic_lrelease` and
`patchy_translations`, which compiles the same `.qm` files for the app) runs
`gmic_translations.py check`: every catalog holds exactly the extracted keys, every entry is
finished, and markup matches. It reruns when a catalog, the library, the allowlist, the
contexts file or the script changes. Windows `build-release.bat` refuses a missing
`gmic_<code>.qm` and stages them; macOS copies the translations folder; Linux installs
`PATCHY_GMIC_QM_FILES`; `package-selftest.js` checks one per language when the engine is in.

## Updating (G'MIC upgrade or allowlist change)

1. Replace the library and update the allowlist as [gmic.md](gmic.md) describes.
2. `python scripts/dev/gmic/gmic_translations.py update`: adds new strings unfinished,
   drops ones no longer offered, keeps existing translations, and prints per language how
   many are new and how many remain.
3. Fill them: `export <code> <file.json>` writes the unfinished entries (with their kinds and
   filters), a translator fills `translation`, `import <code> <file.json>` writes them back
   and rejects broken markup. Or edit the `.ts` in Qt Linguist.
4. `python scripts/dev/gmic/gmic_translations.py check`, then build.

## Tests

`tests/ui/gmic_tests.cpp`: `ui_gmic_text_follows_the_ui_language_and_falls_back_to_english`
(English with no catalog, the rules for untranslated text, zh_TW in the dialog, the English
fallback, credit templates, search by either name, every offered string translated in every
language) and `ui_gmic_script_api_stays_english_in_a_translated_ui` (the script API's names
and choice labels under zh_TW, a choice applied by its English label). Both skip their
catalog parts without the engine.
