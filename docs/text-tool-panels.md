# Character panel, Paragraph panel and multi-layer edits

Split from [text-tool.md](text-tool.md): options-bar and Character panel edits that reach every selected text layer without a session, where color picks land while text is being edited, the Character and Paragraph panels, and the Type menu.

## No session: every selected text layer (GitHub issue 31)

- **Family, size, face, anti-alias, alignment, color, the bar's toggles and the Character panel
  reach every selected text layer.** Each options-bar slot reads its widget FIRST, then
  `apply_text_character_edit` runs one hidden session per layer of
  `text_character_target_layer_ids()` (the active text layer, then the panel selection; unlocked
  text layers only) and commits them as ONE "Type" step: the first commit that reaches a push
  site takes the snapshot and `text_commit_snapshot_suppressed_` skips the rest. A layer whose
  edit lambda returns false (faux bold on warped text) is canceled alone and its status error is
  re-shown after the loop. The panel selection is re-selected after (commits rebuild
  the rows); alignment selects the whole object first, like the direction combo.
- **Re-entrancy.** The hidden sessions rewrite the bar from each layer they open, so
  `applying_text_options_to_layers_` makes every slot return during a pass, and add_text_at's
  size-spin write is signal-blocked like the family combo. The size spin has keyboard tracking
  OFF (Enter, focus loss or a step applies). The text color panel is
  live, so its layer apply is debounced (`apply_text_color_to_selected_layers_debounced`). A
  Palette swatch click takes the same apply (Type tool or open panel;
  [palette-mode.md](palette-mode.md)).
- **Color picks during a session** (issue 371, `tests/ui/text_color_targets_tests.cpp`). The Text
  Color window (button OK, still live) finds the session open at each pick, so another word or
  layer selected meanwhile takes it; once the session it was opened from is over, a pick is a
  foreground pick. Foreground changes share `apply_foreground_color` (canvas foreground, the
  session's selection, live shape paint): the Foreground Color window and the Color panel;
  Swatches, Swap and Default Colors recolor the selection too. A click in the Color or Swatches
  panel is exempt from the focus-loss commit (`is_text_option_widget`; the Color panel takes
  click focus itself) and hands the keyboard back.
- **The bar mirrors the active text layer** (`sync_text_options_from_active_layer`, from
  `refresh_options_bar` and `refresh_layer_controls`, keyed so an unchanged layer costs nothing;
  the alignment buttons read the first paragraph run). A mixed selection shows the active
  layer's values, the color button keeps the primary color, and a pixel layer leaves the bar
  alone (it seeds the next new layer). Sizes travel through the zoomed editor, so a size typed at
  a very low zoom can round; the bar shows what landed. Sizes are whole document pixels: the bar shows the fewest-decimal points naming them (`text_pixels_to_points`: 67 px at 96 ppi shows 50, not 50.25) and keeps a typed value that names the same pixels (`text_points_for_display`; issue 371, `ui_text_size_*`).
- Tests: `ui_text_options_bar_*_to_selected_layers_without_session`,
  `ui_text_options_bar_follows_active_text_layer`,
  `ui_text_character_panel_edits_all_selected_layers_without_session`.

## Options bar toggles

GitHub issue 673; built in `main_window_actions_options_bar.cpp`, synced by
`sync_text_options_bar_toggles` (from `sync_text_character_dialog_from_editor`, so at every
session, selection and commit boundary; a layer is read once per revision) and
`sync_text_alignment_buttons_from_editor` / `sync_text_orientation_controls_from_editor`.

- **Bold, Italic, Underline** are the Character panel's faux bold, faux italic and underline,
  through the same apply calls (`apply_text_character_faux_bold_to_active_editor(bool)`, the
  italic twin, `apply_text_character_style_to_active_editor(4, on)`), so one Type step each
  and the panel and bar show each other's changes. They do not seed new text, and turn off with
  no session or text layer to edit.
- **Justify** sits on top of L / C / R, which show the last line; it is its own toggle, so the bar
  puts it in the Vertical and RTL section, and its icon is four full lines: Left + Justify is `justify`,
  Center + Justify `justifyCenter`, Right + Justify `justifyRight`; `justifyAll` checks Justify
  with none of L / C / R (the sync lifts the group's exclusivity to clear them). Pressing L, C
  or R while Justify is on keeps it and changes the last line; Justify off returns to the plain
  alignment (Left from Justify all). L and R are sides: a right-to-left paragraph stores the
  opposite name, and point text and text on a path show a stored justify mode as its plain
  alignment with Justify disabled ([text-tool-alignment.md](text-tool-alignment.md#justify-modes)).
- **Vertical** and **RTL** are icon buttons (`text_flow_toggle_icon`), named for screen readers
  and explained by their tooltips.
- **RTL** is checked only for an explicit right to left paragraph (Auto shows unchecked); a
  press applies right to left, the next left to right, through
  `apply_text_direction_to_active_editor`. Off with no text to edit.
- **Anti-alias** is not on the bar. `text_anti_alias_` holds what the Type tool shows (the
  session's or target layer's value, else the next new layer's, saved as `tools/textSmoothing`);
  `show_text_anti_alias` mirrors it into the Character panel's Anti-alias list and
  `choose_text_anti_alias` (the list and Type > Anti-Alias) applies, saves and mirrors.
- Tests (`tests/ui/text_options_bar_toggles_tests.cpp`):
  `ui_text_options_bar_style_toggles_follow_the_character_panel`,
  `ui_text_options_bar_justify_toggle_sets_the_justify_modes`,
  `ui_text_options_bar_rtl_toggle_sets_the_paragraph_direction`,
  `ui_text_anti_alias_default_survives_without_the_bar_list`.

## Character panel

- Options bar > Character... (Text tool); two style rows first ([text-character-styles.md](text-character-styles.md)), leading with Auto leading below, [kerning](#kerning), tracking, H/V scales, Baseline shift, Rotate Latin, Anti-alias (it stays enabled with no text, since it also sets the next new layer's value). The leading field is never locked: a typed value turns Auto leading off. Number fields apply on Enter, focus loss or +/-. Inline, it applies to the selection (a bare caret: the whole object); otherwise to every selected unlocked text layer (no-session section above), warped text included, and stays usable after switching tools.
- **A field changes only its own setting.** Horizontal and vertical scale are one apply function that takes the axis, so each letter keeps its other scale; a Paragraph field sends only itself, so the selected paragraphs keep their other four. A field shows the first letter's (first paragraph's) value, and Qt reports no change when that same number is typed again: `apply_text_value_typed_again` applies it at Enter or focus loss when the letters or paragraphs under edit differ (Leading, Tracking, both scales, Baseline shift, the Paragraph fields and the bar's Size). So 0 typed over the 0 in Baseline shift puts all letters on the line. A field nobody typed in applies nothing. Test: `ui_text_panel_field_changes_only_its_own_setting`.
- **Faux bold is refused on warped layers** (Photoshop parity, [warp-text.md](warp-text.md)): enabling Faux Bold on a session whose layer has an active Warp Text shows a status error and reverts; unchecking stays allowed so imported faux+warp files can be fixed. Ctrl+B's faux fallback refuses the same way; a family with a real Bold face keeps toggling. Faux italic is unrestricted.
- Without an inline session, the panel reads the first character's format from the active layer's stored runs (transform vertical scale and document resolution applied to displayed leading). A change opens a hidden session per target layer (`add_text_at(..., show_editor=false)`) and commits through the normal Type undo/render path, without preview or focus; mixed run sizes and colors survive. Opening the panel mutates nothing. The scripting `text` setter rides the same session ([scripting.md](scripting.md)).
- Controls disable with neither a live session nor an editable text layer (pixel locks, transform sessions); `refresh_options_bar` and `refresh_layer_controls` resync the panel on session, selection, lock and history changes. Tests: `ui_text_character_panel_tracks_session_and_layer`, `ui_text_character_panel_edits_selected_layer_without_session`.
- Double-clicking a T thumbnail opens the layer with all text selected (Type tool, zoom and pan kept); the deferred callback re-checks the session since entry may rebuild the rows (`ui_text_thumbnail_double_click_selects_all_without_zoom`).
- Fit lines to width, Word gap and Line gap, and the fields they turn off: [text-fit-lines.md](text-fit-lines.md#controls).
- Fixed leading opts the layer into the Photoshop layout marker at commit (Qt-natural layout ignores it).
- **Baseline shift** (`textCharacterBaselineShiftSpin`, GitHub issue 778): points, positive up, negative down, like Photoshop's field. It reads and writes `kTextBaselineShiftFormatProperty` (editor pixels in a session, as size and leading are; runs column 15, Txt2 `/9`, TySh `/BaselineShift`), which the engine already drew for PSD, GIMP and PDF text. `set_text_format_baseline_shift`, shared with the [baseline keys](text-edit-keys.md), also sets the format's `baselineOffset`, which the open editor draws from. The glyph-run draw, the clip bands and the decoration bars read the property, but `QTextLine::draw` (plain runs in Patchy's own layout) draws from `baselineOffset`, a percentage of the font's HEIGHT (ascent + descent), not of its size: whatever sets the property sets both, from `QFontMetricsF(font).height()` (`ui_text_box_baseline_shift_moves_letters_by_its_size`). Like the other fields it applies to the selection, with a bare caret or no session to the whole object, so a value typed on a layer whose letters sit at different heights (a PDF import's stepped run, [pdf-import-text.md](pdf-import-text.md)) gives them all that one height. Superscript and Subscript add their own offset on top ([text-character-styles.md](text-character-styles.md)). A text box makes room for shifted letters, over its top edge too ([area-text.md](area-text.md#box-text-overflow)). In vertical text the letters move sideways, to the right when raised ([calibration](text-render-calibration-vertical-rtl.md#letters-off-their-column)). Test: `ui_text_character_panel_baseline_shift_raises_the_selection`.

### Kerning

`TextKerningSpinBox` (`textCharacterKerningSpin`, `src/ui/text_kerning_spin_box.cpp`, GitHub issue 897), with the **Metrics** button (`textCharacterMetricsButton`) beside it. `sync_text_character_kerning` shows the setting, `apply_text_character_kerning` sets it. What a number means and how it is drawn: [text-render-calibration-kerning.md](text-render-calibration-kerning.md).

- **With a bare caret it is the gap at the caret**, not the whole text as the panel's other fields: the same gap Alt+Left and Alt+Right move ([text-edit-keys.md](text-edit-keys.md#kerning-at-the-caret)), found by the same `text_letter_gap`. At the start or end of a paragraph, beside a line break and in an empty text there is none: the field is empty and off, and so it is without a text layer. It is no default for new text.
- **A selection, or the selected layers with no edit open**: every letter takes the number. The field shows the first letter's setting, like the others.
- **It shows** a number (manual, 0 included), "Metrics", "Metrics (-111)" at a caret (the font's own number for the pair), or "Optical". The font's number is measured at 1000 px (`text_gap_kerning_number`), so it is the same at every size and zoom. Optical comes from a file: the field names it, keeps it and never offers it, since Patchy can't draw it.
- **Only a typed number, a step or the button writes.** A visit, an emptied field and letters typed in it change nothing. The number behind "Metrics (-111)" typed in is a new, manual setting although the field's value is the same; `take_typed_number` tells. Steps are 10, from the number shown (from the font's own in "Metrics (-111)").
- **The Metrics button** is on while any letter under the edit has another setting, so it also works on a selection whose first letter has Metrics. (With several layers selected it is always on; the others are not laid out just to look.)
- **Back to Metrics beside a kerned letter.** Applied text states the font's kerning as numbers in the gaps before a kerned letter. Setting the kerned gap back takes those numbers away again (`unstate_font_kerning_before`), back to the first that is not the font's own. A gap set back while the next one stays kerned says Metrics until the edit is applied, and a number after it is opened again. Letters stay where they are in both cases.

Tests: `ui_text_kerning_field_*` (`tests/ui/text_edit_shortcut_tests.cpp`).

## Paragraph panel

- Options bar > Paragraph... (Text tool); edits alignment (Left, Center, Right and the four justify modes, [text-tool-alignment.md](text-tool-alignment.md#justify-modes)) plus Photoshop's five metrics (first line, left and right indent, space before and after). The fields show points at the document's text PPI and store document pixels, as `patchy.text.paragraph_runs` (v2 columns 4 to 8) and the TySh EngineData carry them. A negative first line indent with a positive left indent is a hanging indent (`/Hanging true` in the EngineData).
- Same session model as the Character panel: inline, a change merges into the block formats of the paragraphs the selection touches (a bare caret: its own paragraph); with no session, into every paragraph of every selected unlocked text layer through the hidden-session path, one Type undo step. Block margins live in editor pixels (document px times the canvas zoom, divided by a PSD-frame session's display scale, the same conversion leading uses).
- The panel reads the caret's paragraph in a session, else the active layer's first paragraph (1:1 render document); `sync_text_character_dialog_from_editor` and the alignment sync refresh it.
- Scripting: `layer.textParagraph` (read the first paragraph, set merges into every paragraph) and the `paragraph` option of `addTextLayer`, document pixels ([scripting.md](scripting.md)). Tests: `ui_text_paragraph_panel_sets_indents_and_spacing`, `ui_script_text_paragraph_reads_and_sets_metrics`.
- The List, List level and Start number rows set bullets and numbering per paragraph: [text-lists.md](text-lists.md).

## Type menu

GitHub issue 650; built in `main_window_actions_tool_palette.cpp` (`typeMenu`). Rows: Character..., Paragraph...; Alignment, Direction, Orientation; [Fit Lines to Width](text-fit-lines.md#controls); Anti-Alias, OpenType; Create Work Path, Convert to Shape ([text-outlines.md](text-outlines.md)); Rasterize Type Layer, Warp Text...; Update All Text Layers, Replace All Missing Fonts, Resolve Missing Fonts... ([font-resolution-missing-fonts.md](font-resolution-missing-fonts.md#missing-fonts)); Paste Lorem Ipsum; Recognize Text (OCR)..., Copy Text from Image ([ocr.md](ocr.md#type-menu-commands)). The Type tool is not a row (the palette and T pick it).

- **Every entry calls its control's own path**, so it is the same single "Type" step: the dialogs' openers, `apply_text_alignment_to_active_editor` (an alignment name, the four justify modes included), `apply_text_direction_to_active_editor`, `apply_text_orientation`, `choose_text_anti_alias` (the Character panel's Anti-alias list too: applies and stores `tools/textSmoothing`), `apply_text_character_style_to_active_editor` (the Character panel's second toggle row), `rasterize_layer_ids` on the selected text layers only (`rasterize_text_layers`), `request_warp_text_dialog`. Never add a second apply path here.
- **Checks and enabled state come from `refresh_type_menu_states`** on the menu's `aboutToShow` (and `show_command_search`): the live session, else `text_character_target_layer()`, else the next new layer's seeds. Alignment, Direction and OpenType need text; Orientation and Anti-Alias are also on with the Type tool active (they seed the next layer, like their bar controls). Only the submenu entries turn off: the actions stay enabled so a key bound to one still fires, and an OpenType toggle re-reads the text before flipping, so a stale check never inverts it.
- Hotkey ids `type.character_panel`, `type.paragraph_panel`, `type.align_*`, `type.direction_*`, `type.orientation_*`, `type.anti_alias_*`, `type.opentype_*`, `type.rasterize`, `type.warp_text`, `type.update_all_text_layers`, `type.replace_all_missing_fonts`, `type.resolve_missing_fonts`, `type.paste_lorem_ipsum`, `type.recognize_text`, `type.copy_text_from_image`; no default keys. The issue 686 entries need only a document: with nothing to act on they say so on the status bar. Oldstyle figures and Ornaments are not modeled (no `onum`/`ornm` feature in the text code), so the OpenType submenu leaves them out.
- **Paste Lorem Ipsum** (issue 686, `type.paste_lorem_ipsum`, `paste_lorem_ipsum`): the standard Latin paragraph, never translated. An open session takes it at the caret (replacing a selection) through `apply_text_character_edit`, so the commit is the step; with no session, every `text_character_target_layer_ids()` layer gets it after its text, a space apart, as one "Type" step; with neither, a new paragraph layer in the Type tool's options opens at the view center, its frame 60% of the visible document width, and `fit_text_editor_box_height_to_text` sets the frame's height to the laid-out text (centered on the view) before the commit, so no line is hidden.
- Tests: `ui_type_menu_rows_and_enabled_states`, `ui_type_menu_applies_to_selected_text_layer`, `ui_type_paste_lorem_ipsum_appends_inserts_and_creates` (tests/ui/text_outline_tests.cpp).
