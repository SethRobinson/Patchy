# Font picker popup

The text bar's font family control (`FontPickerCombo`, `src/ui/font_picker.*`) is a `QFontComboBox`
whose popup is Patchy's own: a search box, Style and Language filters, the Favorites toggle, a
pane with the Recent section above a divider the user drags ("Recent pane" below), the family list
under it (or only the Favorites) and a hover/keyboard preview pane. The Resolve Missing Fonts dialog uses the same
control (so does Recognize Text's Font row, with no sections of its own), with two sections of its own above Recent ("Extra sections" below). Text-session rules for the popup (its objectName, picks that must apply) are in
[text-tool.md](text-tool.md#options-bar-while-an-editor-is-open). The options bar's picker also reports
the row the user points at, which the canvas shows ([font-canvas-preview.md](font-canvas-preview.md)),
and shows the user's own text in its preview pane.

Related documents:

- [font-picker-preview-pane.md](font-picker-preview-pane.md): the start of the user's own text in the options bar list's preview pane.

## Rows

- The popup's model (`FontListModel`) is rebuilt on every search keystroke and filter change from
  the combo's own family model. Rows carry `kFontPickerRowKindRole` (`FontPickerRowKind`: family,
  Recent header, All Fonts header, an extra section's header) and `kFontPickerRecentRowRole`.
  Headers have no item flags, so they cannot be selected or picked; Up/Down from the search box
  step over them, and Page Up/Down never rests on one. A header below the first row of the top
  sections draws the separator rule in `field_border` (`field_inset_border`, the list frame's
  color, sits a shade off the list background in Dark and the rule vanished; `menu_separator` is
  too faint in Light; issue 569 follow-up). The All Fonts header draws none: it heads its own pane
  under the divider.
- A pick commits by family name (`findText`), not by row: the same family can be both a Recent row
  and a full-list row.
- Family names are plain (#646 follow-up): the combo's model is a `QStringListModel` subclass that
  Qt still fills from `QFontDatabase::families()`, but its display and edit text drop Qt's
  " [Foundry]" suffix, so the closed control, `currentText()` and `currentFont()` name "Arial",
  never "Arial [TMC ]". The model keeps one row per foundry copy (Qt selects rows by its own list);
  the popup lists the family once. Recent and Favorites saved with a suffix read back plain, once.
- A family only Patchy has draws a small boxed P after its name (`kFontPickerPatchyOnlyRole`,
  [open-fonts.md](open-fonts.md#the-p-mark)).
- Row buttons (`font_picker_row_button_rect`, `FontPickerRowButton`): every family row has the
  favorite star at its right; Recent rows and the rows of an extra section with a `remove` action
  (`kFontPickerRowRemovableRole`) have the remove x rightmost with the star just left of it. Their space is reserved on every row so names never re-elide on hover. A favorite's star is
  filled in `font_favorite_star` always; an empty star and the x show on the hovered row only, in
  `text_secondary` (`text_primary` over the button). `RowButtonController`, an event filter on the
  list's viewport, owns presses inside a button rect: the row is neither selected nor picked, the
  action runs queued on release over the same button (it rebuilds the model), and a double click
  toggles twice. Clicks elsewhere on the row and all keyboard handling are untouched; there is no
  keyboard shortcut for the buttons.
- **Symbol faces** (issue 691 follow-up): a family whose Latin letters are not letters has its name
  drawn in the UI font with a short run of its own glyphs (`symbol_font_sample`, at most 9) at the
  right of the row, and the preview pane leads with the name in the UI font. That is a family that
  claims no Latin (Wingdings, Webdings, Symbol on Windows), or one that claims Latin and whose
  style class is Symbol ([below](#style-classification); `FontFamilyRenderInfo::symbol_glyphs`):
  URW's Standard Symbols PS and D050000L on Linux map Latin codes to Greek letters and dingbats.
  Its preview shows those glyphs under the Symbol label instead of the Latin pangram. The class
  comes from `FontStyleIndex` (one OS/2 read per family, the first time its row is painted,
  shared with the Style filter), so it holds with the English-names option on or off.
- The popup's current row starts on the current family's Recent row when it has one, else on its
  row in the full list. Either way the full list opens with the family's own row centered, and
  Recent is in view in its pane above.

## Recent pane

Recent used to be the top of the one list, so a popup that opened on a current family far down the
list had it out of sight (Seth, December 2026). The top sections now have a pane of their own.

- **Two views of one row model.** `textFontPickerSplitter` (a vertical `QSplitter`) holds
  `textFontPickerRecentList` above `textFontPickerList`. `FontListModel::pinned_row_count()` is the
  number of rows above the All Fonts header: the caller's extra sections and Recent, with their
  headers. The pinned view shows those through `PinnedRowsModel`, a prefix of the row model in
  which row n is row n; the full list holds every row and hides the pinned ones
  (`setRowHidden`, again after every rebuild, since a model reset clears it). The full list's
  current index is the popup's one current row, also while that row is a pinned one;
  the pinned view mirrors it (`mirror_current_row`), and a press on a pinned row sets it.
  A pick, the preview, the star and the x work the same in both views (each has its own
  `RowButtonController` and delegate).
- **When it shows.** While the row model has pinned rows. A search, the Favorites view, and a
  Style or Language filter that no recent font passes leave none, and the pane and the divider
  hide: the matches are the list. A filter that some recent fonts pass shrinks the pane to them.
- **Height** (`FontListFilter::fit_pinned_pane`, after every rebuild, when the popup opens and on
  every resize of the splitter). Never taller than its rows (the divider stops there, so there is
  no blank space under the last recent font), never shorter than a header and one font, and the
  full list keeps its least height. Inside that: the height the user dragged the divider to, stored
  in `ui/textFontPickerRecentPaneHeight` (int, pixels; a persisted identifier, absent until the
  first drag); without one, whole rows up to five and up to two fifths of the two lists' height.
  The pane keeps its height when the popup is resized (stretch 0). With extra sections the pane
  opens with whole rows up to three fifths, whatever is stored, and a drag there holds only while
  that popup is open, so the Missing Fonts dialog never changes the options bar's pane.
- **The divider** (`PaneDividerHandle`, 9 px) paints a short grip bar in `field_border`,
  `splitter_hover_bg` under the mouse and while dragged; it has no QSS. Its drag resizes two lists
  per move, so it opts in to `coalesce_widget_drag_moves`
  ([rule](interactive-previews-drag-coalescing.md#rule-for-new-drags)).
- **Keyboard** (the search box keeps the focus; `SearchKeyForwarder`). Up and Down cross the
  divider: Down from the last pinned font lands on the first font of the full list, which scrolls
  to its top, and Up from there goes back. Tab and Shift+Tab move the current row to the other
  pane: into the pinned pane on its first font, back in the full list on the font it left (the
  current family when the popup opened in the pane). Page Up and Page Down step as many fonts as
  the current row's pane shows, less one.
- The popup's first-open size is 440 x 580 (`ui/textFontPickerPopupSize` once resized).
- Tests: `ui_font_picker_recent_pane_stays_in_view`,
  `ui_font_picker_recent_pane_divider_drags_and_persists` (the queued-moves check included),
  `ui_font_picker_recent_separator_reads_in_both_schemes` (the grip's color).

## Extra sections (issue 692)

`FontPickerCombo::set_extra_sections` takes short sections (`FontPickerSection`: a translated
title and rows of a family with an optional note) that the popup lists above Recent, in the same
pane ([Recent pane](#recent-pane)). The Missing
Fonts dialog's rows use it for "Chosen before" and "Suggested"
([font-resolution-missing-fonts.md](font-resolution-missing-fonts.md#remembered-replacements));
the options bar's picker sets none and is unchanged.

- They follow the Recent section's rules: hidden while the search box has text and in the
  Favorites view, and their rows pass the Style and Language filters like any other. A family
  that is not installed is left out, and a section with no row to show has no header. "All Fonts"
  heads the full list whenever a section shows above it.
- A row is an ordinary family row (same pick, hover preview and favorite star) that also carries
  `kFontPickerExtraSectionRole` (the section's index, -1 elsewhere) and `kFontPickerRowNoteRole`:
  the note is drawn dim in the UI font at the right of the row and takes at most three fifths of
  the name's width.
- A section with a `remove` action (issue 692 follow-up: "Chosen before") gives each row the
  Recent x, with the section's own `remove_tooltip`. A click runs the action with the family and
  drops the row from the open list (scroll kept, popup open) and from the combo's sections
  (`remove_extra_section_row`), so the next popup leaves it out too; the family stays in the full
  list. Sections without one have no x.
- A popup with an extra section opens with its pane at the top, on the current family's topmost
  row. A rebuild puts the selection back in the section it was in (`row_zone`).
- Test: `ui_font_picker_extra_sections_sit_above_recent_and_follow_its_rules`.

## English names (issue 691)

Preferences > Application, "Show font names in English" (`ui/showFontNamesInEnglish`, a persisted
identifier, off by default) shows a family the font database lists in another script under its
English name. Font databases name a face for the user's locale
([font-resolution.md](font-resolution.md)), and some fonts carry only a native name on top of a
Latin PostScript name. Code: `src/ui/font_display_names.{hpp,cpp}`.

- **Display only.** The listed family stays the key: the combo's model, `currentFont()`, a row's
  `Qt::DisplayRole`, Recent, Favorites, the text engine and the PSD reader and writer never see the
  shown name. A family row draws `kFontPickerShownNameRole`; the preview pane's specimen line and
  the closed control show the same name. Hovering a renamed row gives the listed name as a tooltip.
- **The name comes from the face's own `name` table** (`english_family_name_from_name_table`, read
  through `QRawFont`, so every platform's font engine answers): the family record of the kind the
  database listed (GDI family id 1, or typographic family id 16) in Windows en-US, any Windows
  English, Macintosh English, then any record in Latin script; the other kind next; the
  PostScript name (id 6) last. A candidate must be Latin script whatever language it is filed
  under, and a family already named in Latin script (`font_name_is_latin`) is never opened.
  Records in a legacy Windows code page (encodings 2 to 6: Shift JIS, PRC, Big5, Wansung, Johab)
  and in a non-Roman Macintosh encoding count only when they hold ASCII, which reads the same in
  all of them; a legacy record may store it one character per 16-bit unit or two bytes per unit,
  and both are read. Font engines give no file path, so there is no file-name fallback.
- **One table per font database load** (`font_display_names()`): built on first use, one font
  engine load per family listed in another script, answers kept by family and style list so a
  later `fontDatabaseChanged` reopens nothing. Empty while the option is off. Nothing is read per
  repaint. A load measured 2 to 6 ms per family on Windows (154 system families, November 2026),
  paid once per launch when the options bar is built; there is no disk cache, so a machine with
  hundreds of such families is where one would be worth adding.
- **A shown name is unique** (`FontDisplayNames::build`): a name another family is listed or
  already shown under is dropped and that family keeps its listed name, so
  `family_for_display_name` always leads back to one family.
- **Same-face twins fold** (issue 691 follow-up 2). Qt's fontconfig database lists a face's
  second family name as a family of its own when that name's style differs: a font whose only
  Latin name is in its Macintosh Roman records and whose styles are "Regular" and "常规" is
  listed both as its Chinese family and as the Latin one. When a family's English name is a
  listed family that opens a face with the same `name` and `head` tables (`same_face_from_fonts`,
  asked only on such a clash), the family folds into that twin: it gets no row
  (`without_twins`), it shows the twin's name, `row_family` maps Recent, Favorites, extra
  sections and the popup's start row to the twin, and search on the twin reads the folded
  family's name too. Windows lists that font once, so nothing folds there. Tests:
  `ui_font_picker_folds_a_same_face_twin`, `ui_font_english_name_of_keyankeitian_if_available`
  (local fixture `fonts/KeYanKeTianKeAiTi-2.ttf`, a personal-use font never committed; Qt's
  offscreen platform on Windows lists it by FreeType's ASCII family name, seven question marks,
  so there the test checks only the file's name table).
- **Search** matches the listed and the shown name. The rows are ordered by shown name
  (case-insensitive) when any family has one; otherwise Qt's order stands.
- **Closed control.** `show_row_display_name` sets the line edit to the shown name with the combo's
  signals blocked, like a missing family's name: unblocked, the text would reach `QFontComboBox`
  through `currentTextChanged` and become `currentFont()`'s family. `row_family()` answers the
  listed family. Enter on a shown name typed into the control is taken by the combo's event
  filter, which selects the family's row: the stock handling would add the English name as a new
  row. The control's inline completion still completes listed names only.
- **Toggling** emits `FontDisplayNamesNotifier::changed`; every `FontPickerCombo` refreshes its
  closed control, and the next popup lists the new names. No restart.
- Tests inject names with `ScopedFontDisplayNameLookup`, because the offscreen font database
  lists every family in English.
- Checked once against a real database (November 2026, Windows, `PATCHY_UI_TEST_PLATFORM=
  windows:fontengine=gdi`): a session font (`AddFontResourceEx` before the suite starts) whose
  Windows name records are Chinese only and whose English name is a Macintosh record is listed
  under the Chinese name; with the option on, the row, the preview and the closed control show the
  English name, and `currentFont()` keeps the Chinese one. Qt 6.8's default Windows database is the
  DirectWrite one (154 families on a host where the GDI database lists 247): it does not list
  session fonts, and on an English Windows it lists no family in another script, so that path was
  not seen live.

## Recent section (issue 569)

- Every user pick (`QComboBox::activated`: a popup pick, or a name typed into the closed control
  that matches a family) moves the family to the front of `ui/textFontPickerRecentFamilies` (a
  string list, no repeats, at most 8 kept). Families no longer installed stay stored but are left
  out of the section.
- The section (header, its rows, the All Fonts header) shows only while the search box is empty:
  while searching the matches are the list. The Style and Language filters apply to it as to the
  full list; when nothing recent passes, no headers show. It sits in the pane above the divider
  ([Recent pane](#recent-pane)), so it stays in view wherever the full list is scrolled.

- The x on a Recent row (issue 569 follow-up) removes the family from the stored list
  (`remove_recent_font_family`) and rebuilds the rows keeping both panes' scroll positions; the
  popup stays open, the pane shrinks to the rows left and hides when nothing recent is left.

## Favorites (issue 630)

- The star toggles a family in `ui/textFontPickerFavoriteFamilies` (a string list in the order
  added; persisted identifier). Families no longer installed stay stored but never show. The
  model's `kFontPickerFavoriteRole` reads the popup's set of installed favorites.
- The star `QToolButton` (`textFontPickerFavoritesButton`, checkable, `Qt::NoFocus`) right of the
  Language combo switches to the Favorites view: a Favorites header, then every favorite that
  passes the search and both filters, in the full list's order; Recent and All Fonts hide. It is
  a separate toggle, not a Style entry, because favorites are not a style. With nothing to list,
  an `empty_note` row (unselectable) says how to add favorites or that none match. The toggle
  persists in `ui/textFontPickerFavoritesOnly` (bool), like the filters. Unstarring a row in the
  Favorites view removes it at once.

## Style and Language filters (issue 570)

Choices persist in `ui/textFontPickerStyleFilter` (tokens `all`, `serif`, `sans-serif`,
`slab-serif`, `script`, `decorative`, `symbol`, `monospace`, `variable`, `other`; new entries are
appended) and
`ui/textFontPickerLanguageFilter` (`all` or the `QFontDatabase::WritingSystem` enum key, such as
`Latin`). Both are persisted identifiers. The combos are `Qt::NoFocus`, so typing stays in the
search box, and Enter there always picks the highlighted font. Both lists use
`use_scrolling_list_popup` (at most `kLongListPopupRows` rows, scrolling; the Language list has
dozens of entries). `ComboListEnterGuard` keeps Enter and Return in an open list: it picks the row
and closes only that list (the key used to reach the font popup and close it), and the search box
hands Enter to any popup open above the font popup.

- Language lists All Languages, Sort by Language (below) and a separator, then
  `QFontDatabase::writingSystems()` sorted by translated name; a family passes when
  `QFontDatabase::families(system)` names it.
- Other lists the families whose category stays unknown after every step below (it reads tables
  like the class entries). Language has no such entry: Qt reports at least one writing system for
  every family.
- Monospace is `QFontDatabase::isFixedPitch`. Handwritten and Blackletter are not offered: no font
  field states them reliably (handwriting fonts carry the Script class, blackletter the
  Ornamental one).

### Sort by Language (issue 865 follow-up)

The Language entry under All Languages (token `by-language`, which no WritingSystem key can
equal; `writing_system_from_token` reads it as All Languages) lists every family, each under one
`language_header` row named with the combo's own `writingSystemName`. The headers replace "All
Fonts": with Recent or extra sections showing, the first language header heads the full list's
pane and draws no rule; so does one right under the Favorites header. Code:
`group_families_by_language`, `primary_writing_system`, `own_writing_systems`
(`src/ui/font_family_filters.*`).

- **Own writing systems** (`own_writing_systems`): the UI language's when it is not Latin, then
  the system locale's when that is another non-Latin one; with a Latin or unknown UI language,
  the locale's alone (Latin included). Vietnamese maps to Vietnamese, the rest by `QLocale::script`.
  Tests force them with `ScopedOwnWritingSystemsOverride`.
- **One section per family**, from `QFontDatabase::writingSystems(family)` only (no font load; Qt
  gives no main language and almost every CJK font also claims Latin): the first own non-Latin
  system it covers; else its first CJK system in the order Japanese, Korean, Simplified, Traditional
  Chinese; else Latin when it covers Latin with Greek or Cyrillic (a wide Latin font: Arial and
  Tahoma claim Hebrew, Arabic and Thai, Liberation Sans Hebrew); else its script beyond Latin and
  Latin's companions (Greek, Cyrillic, Armenian, Georgian, Vietnamese, Ogham, Runic), with several
  the one the fewest installed families cover (ties to the lower enum value); then Latin; then the
  rarest companion; else Symbol. A Symbol-class face that claims Latin (D050000L) stays under
  Latin: reading its class would load every font. Worked out once a popup, the first time the view
  shows.
- **Order**: the own systems that have families, then the rest by translated name (as the combo),
  Symbol last. A section with no row has no header.
- The Style filter, the search (matches stay under their headers) and the Favorites view (under its
  header) apply inside the sections; Recent is unchanged above. Headers skip like the others, and
  stepping onto a section's first font scrolls its header into view. The hidden-matches button
  counts nothing for it and leaves it chosen.

- **Sticky section header** (`StickySectionHeader`, `textFontPickerStickyHeader`, Seth: "the
  language of the section you're in should be visible at all times"). While the header of the
  full list's top row's section has scrolled out above the list, a child widget of the full list
  draws that header (the delegate's own painting over a `popup_list_bg` fill) at the viewport's
  top; the next header pushes it up by shrinking it from below, so the two never overlap. It is not
  a row: no focus, the keys never reach it, its accessible name is the language, and a click
  scrolls the section's own header to the top. `reveal` scrolls a row that would sit under it
  down by the covered height (`keep_clear_of_sticky_header`). The model keeps each row's section
  header and the next header (`language_section_header`, `next_language_header`), so a scroll
  costs O(1). It never covers the pinned pane and hides in every other Language mode. Test:
  `ui_font_picker_sort_by_language_sticky_header_shows_the_section`.

### Hidden matches (issue 647)

While the search box has text, `textFontPickerHiddenMatchesButton` (a flat `QToolButton` under the
list, `text_secondary` ink) counts the families that match the search but fail the Style or
Language filter ("More matches with All Styles and All Languages: %n"); in the Favorites view it
counts favorites only. It hides at zero, with an empty search, and while every filter is All.
Clicking it sets both combos to All. The count comes from the same pass over family names as the
rows, so it loads no font; families still waiting to be classified are not counted until read.

### Style classification

`src/core/font_style_class.*` (Qt-free) reads the OS/2 table; `FontStyleIndex`
(`src/ui/font_family_filters.*`) gets the tables through `QRawFont::fromFont(...).fontTable`, so
every platform's font engine answers without a file path.

1. PANOSE family type 5 (Latin Symbol) is Symbol, whatever the class says (Segoe MDL2 Assets carries
   class 8).
2. sFamilyClass (high byte): 1, 2, 3, 4 and 7 Serif (class 4, Clarendon, is Georgia and Century,
   so not Slab), 5 Slab Serif (Rockwell, Courier New), 8 Sans Serif, 9 Decorative, 10 Script,
   12 Symbol.
3. PANOSE: family type 3 Script, 4 Decorative; Latin Text with serif style 6 (Square) Slab Serif,
   2 to 10 Serif, 11 to 15 Sans Serif (15, Rounded, is Calibri and Carlito).
4. A family that claims the Symbol writing system and not Latin is Symbol.
5. The name-based class (`font_class_for_name`: the substitute table, then name words, then a few
   whole names: Standard Symbols PS and L, D050000L, whose Type 1 copies on Linux have no OS/2
   table): serif, sans, script, display (Decorative), symbol. Anything still unknown shows under
   All Styles and Other.

Variable is the presence of an `fvar` table. Many Google fonts (Montserrat, Oswald, Caveat) leave
both OS/2 fields zero and so only reach a style through their name.

### Cost and the cache

Reading a family loads one font engine, so the filter reads nothing until a table-reading filter
(every Style but All Styles and Monospace) is chosen; a row reads its own family when it is first
painted (Symbol faces, above), the engine its name is drawn with anyway. Unread families are then classified in 12 ms timer
slices with a "Reading font styles... N%" line; the list fills in every 400 ms and once at the end.
Answers are cached in memory and in `font-style-cache.txt` in the app's local data folder (a
versioned header line, then category token, variable flag, the family's joined
`QFontDatabase::styles` signature and the family name, tab separated). An entry whose style
signature changed is read again.

## Tests

`tests/core/font_style_class_tests.cpp` (`font_style_class_*`: synthetic OS/2 tables and the
bundled web fonts) and `tests/ui/font_picker_filter_tests.cpp` (`ui_font_picker_*`: Recent order,
cap, missing families, header skipping, filters, persistence, the Recent pane and its divider
([above](#recent-pane)), the divider grip's color in both schemes,
list height, Enter in an open list, Other, the favorite star, the Favorites view with filters and
persistence, the Recent x, the hidden-matches hint, plain names for foundry duplicates, Sort by Language
(`ui_font_language_groups_pick_one_section_per_family`,
`ui_font_picker_sort_by_language_groups_own_language_first`); English
names: `ui_font_english_name_*`, `ui_font_display_names_round_trip_to_the_listed_family`,
Symbol faces: `ui_font_picker_symbol_faces_show_a_readable_name`, which renames the bundled
Liberation Sans in memory and marks it Symbol, plus URW's fonts where installed or in
`local-test-fixtures/fonts/urw-base35`,
`ui_font_picker_shows_english_names_when_enabled`,
`ui_preferences_show_font_names_in_english_checkbox`); the popup's older cases are
`ui_text_font_picker_*` in `tests/ui/text_editor_font_picker_tests.cpp`.
