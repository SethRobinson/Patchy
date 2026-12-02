# Right-to-left languages (Hebrew and Arabic)

How Patchy shows Hebrew and Arabic in a window that stays left to right. Read this before
touching `isolate_rtl_text`, the translators in `src/ui/localization.cpp`, a store that saves a
translated default name, or the interface fonts of these two languages. The catalog workflow
is in [localization.md](localization.md).

Hebrew and Arabic are translated, but the window stays left to right: menus, panels and
dialogs sit where they do in English. Patchy does not mirror its layout, and should not be
made to without a project of its own (see "Why not mirror" below).

- **The layout is pinned.** Qt's own `qtbase_he.qm` and `qtbase_ar.qm` translate
  `QT_LAYOUT_DIRECTION` to RTL, which makes Qt mirror every layout the moment the catalog
  loads. `LocalizationManager` sets `QGuiApplication::setLayoutDirection(Qt::LeftToRight)`
  explicitly (at construction and after each catalog load); Qt leaves an explicit direction
  alone on a language change. `ui_language_rtl_catalogs_keep_the_window_left_to_right`.
- **Translated text is isolated at load time.** Qt draws a button, menu item, tab, combo
  entry or list row as a left-to-right paragraph (a plain `QLabel` is the one widget that
  looks at its text). In such a paragraph a Hebrew string that ends in `:` or `...`, starts
  with a number, or holds a Latin word or a file name comes out in the wrong order. So
  Patchy's translator (`IsolatingTranslator` in `src/ui/localization.cpp`) wraps every
  string that has a right-to-left letter in a direction isolate, U+2067 ... U+2069
  (`isolate_rtl_text`). The isolate is invisible and has zero width, and makes the string one
  right-to-left unit wherever it is drawn, custom-painted text included. Text built in code
  around a translated word (`label + ": " + value`) keeps its left-to-right order of parts.
  The G'MIC lookups (`gmic_display_text.cpp`) isolate the same way, and so does Qt's own
  catalog (`QtCatalogTranslator`), whose strings were written for a mirrored window. Its
  `QShortcut` key names are the exception: never isolated, and a name Qt's catalog wrote in
  Hebrew or Arabic letters (Space, the arrows) is dropped, so every key name is Latin as in
  Patchy's own text and a shortcut reads `Ctrl+Shift+Space`.
- **Qt's standard texts come from Patchy's catalog.** The standard buttons (Save, Discard,
  Close, Reset, Yes to All), the Show Details button and the edit menu of a text field or spin
  box are listed in `kQtTextsInPatchysCatalog` (`localization.cpp`) under Qt's own contexts
  (`QPlatformTheme`, `QGnomeTheme`, `QCocoaTheme`, `QMessageBox`, `QLineEdit`,
  `QWidgetTextControl`, `QAbstractSpinBox`), so lupdate puts them in every catalog. Patchy's
  translator is installed after Qt's and therefore asked first. Hebrew and Arabic reword them
  in the catalog's style (a Hebrew action noun where Qt has a masculine imperative, Arabic
  without full vowel marks, Discard as "without saving", its meaning in the one prompt that
  uses it); every other language holds Qt's own text, so nothing changes there until a
  translator edits it. A source in that list must stay identical to Qt's. A desktop whose
  platform theme supplies its own button texts (KDE) is not affected by the catalog.
  `ui_language_rtl_qt_texts_follow_the_catalog_and_are_isolated`.
- **What is not isolated:** text without a right-to-left letter (so no other language ever
  holds an isolate), rich text (anything with a tag: a text document takes each paragraph's
  direction from its first strong letter, so a Hebrew or Arabic paragraph lays out right to
  left by itself; no rich-text translation starts with a Latin word), and the trailing
  pattern of a file-dialog filter (`" (*.png)"` stays outside, because the dialog reads it).
  Each line of a multi-line string gets its own isolate.
- **Catalogs stay bare.** A `.ts` file holds no direction mark or isolate; the validator
  rejects one. Translators write plain text.
- **Names are data.** A translated default that becomes a layer, folder, path or document
  name, a preset name, a file name, or anything saved or handed to a script must not keep the
  isolate. About a hundred call sites build such names, so the stripping lives at the entry
  points, where a new call site is covered without knowing about it:
  - the core: `Layer`, `DocumentPath` and `DocumentChannel` drop it in their constructors
    and `set_name` (`without_rtl_isolates`, `src/support/string_utils.hpp`);
  - documents: `add_document_session` strips the title;
  - preset stores: `PresetLibraryT::rename_entry`/`set_entry_folder` and each library's add
    function (brush tips, patterns, styles, gradients, contours, custom shapes, assets, Saved
    Looks), plus the writers of crop, New Document, stroke and shortcut-set presets;
  - files: `get_save_file_name` (every save dialog) and `sanitized_file_name` (batch
    exports) strip the suggested and the returned name;
  - scripts and the connector: `ScriptEngineHost::throw_js_error`, the connector's error and
    log text, `--script-output` and the console help.
  A new kind of store strips in its own add and rename functions
  (`without_direction_isolates` for a `QString`, `plain_utf8` for a `std::string`). A loop
  that looks for an unused name compares bare text, or it never finds a match. Code that
  inspects translated text (`endsWith`, `left(n)`, a mnemonic or ellipsis strip, a typed
  unit) works on the bare text and isolates the result again when it is shown.
  `ui_language_rtl_default_names_carry_no_direction_isolates`, `names_drop_the_right_to_left_isolate`
  (core) and the `ui_*_names_carry_no_direction_isolates` tests of each store guard this.
- **Accelerators** follow the CJK catalogs: the English letter in parentheses, `(&F)`,
  before a trailing `...` or `:`. It works whichever keyboard layout is active.
- **Unit abbreviations** (`px`, `pt`, `%`) and key names stay Latin, digits stay Western;
  numbers typed and shown follow the system locale as in every language.
- **Arabic is written without vowel marks**, except where the bare spelling would be read as
  another word: the passive of a verb (حُفظ "was saved" beside حفظ "Save"), tanween kasr on
  جارٍ, a shadda that separates two words. Tanween fath is not written.
- **Fonts.** No font is added for either language, and both always draw: the table and the
  one Linux fallback are in [fonts.md](fonts.md#hebrew-and-arabic-always-draw). On Windows
  an Arabic interface leads with Segoe UI, because Arial's Arabic is too small beside its
  Latin; the web build names a bundled family per language (`wasm_script_fallback_families`).
- **The Windows installer** shows its translated messages with right-to-left reading order
  (`Get-PatchyMessageBoxOptions`, `Set-PatchyLabelText` in `InstallPatchy.ps1`).

## Why not mirror

Surveyed December 2026 (issue 758). Qt mirrors what layouts build; Patchy's interface is
largely hand-built: 88 `paintEvent` overrides, 13 item delegates, 5 layouts that place from
the left edge (the options bar among them), about 96 `move`/`setGeometry` calls, 87 popup
placements and about 42 per-side stylesheet rules. Running with Qt's `-reverse` switch lost
the File and Edit menus under the window buttons, reversed the R, G, B fields, and mirrored
the panels while the options bar and tool palette stayed. About 25 surfaces would need
hand-written right-to-left code, the canvas and every graph widget a guard to stay left to
right, and each new painted widget, delegate, popup and stylesheet rule could break it again
with nobody on the project able to see the damage. File and layer names with Latin text
would also reorder in a mirrored window. Photoshop's Middle Eastern edition keeps a
left-to-right interface too.
