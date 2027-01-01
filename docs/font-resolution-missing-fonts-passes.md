# Passes over many text layers

Split from [font-resolution-missing-fonts.md](font-resolution-missing-fonts.md): the helper that commits many text layers as one command.

`MainWindow::commit_text_layers_in_hidden_sessions` (main_window_missing_fonts.cpp) serves Type > Resolve Missing Fonts, Replace All Missing Fonts and Update All Text Layers, and Replace All of [Find and Replace Text](text-find-replace.md). It opens one hidden Type session per layer and commits it through the normal path, all under one undo step taken before the first.

## Panel refreshes

- The pass defers the Layers panel, layer controls and options bar refreshes its commits ask for and runs each once at the end (`begin_deferred_panel_refreshes`/`end_deferred_panel_refreshes`, main_window.hpp). A rebuild per commit made the pass quadratic: each row asks for its fonts, and the replaced rows stay alive until the command returns (GitHub issue 686: a 144-layer file took minutes). The scripted text edits (`edit_text_layer_session`, `rerenderText` included) defer the same way per call and retire the old rows.
- The pass ends in this order: the active layer goes back, then the one Layers panel refresh, then a multi-row selection is put back. Refreshing before the active layer was restored took a second rebuild for it (GitHub issue 804).
- The refresh is the rows of the layers a session was opened on, each rebuilt in place, when there are at most `kLayerRowsReplacedInPlaceLimit` (8) of them and each can be ([layer-panel-rebuilds.md](layer-panel-rebuilds.md)); otherwise one rebuild. A Free Transform in progress is ended before the pass defers anything, since its refresh is not one of those rows.
- `available_text_family_match` answers from an index rebuilt only when `QFontDatabase::families()` changes.
- Tests: `ui_update_all_text_layers_refreshes_the_layers_panel_once`, `ui_find_replace_text_replace_all_refreshes_only_the_changed_rows`, `ui_script_rerender_text_rebuilds_the_layers_panel_a_fixed_number_of_times_per_call`.

## The options bar

GitHub issue 816. The layers of a pass are not the user's selection, so the pass never changes what the Type tool is set to:

- **The sessions do not write the bar** (`text_sessions_leave_options_bar_`, the flag the font list's preview copy sets too; `add_text_at` checks it), and the pass gives back the armed Vertical toggle that opening a session spends. Nothing has to be restored, so no layer, undo step or stored font (`remember_type_font`, [tool-options.md](tool-options.md#the-type-tools-font)) is involved.
- **The sync at the end** (`sync_text_options_from_active_layer`) shows the selected text layer: its new font when the pass replaced it, its own when only other layers changed, the missing-font mark when its font was left alone. With no text layer selected the bar keeps the user's font, style, size and smoothing. When there is no active layer to go back to, the last session's layer stays active and the bar shows it.
- Tests: `ui_resolve_missing_fonts_keeps_the_type_tools_font_and_size`, `ui_resolve_missing_fonts_shows_the_selected_text_layer`, `ui_text_layer_passes_keep_the_type_options_without_a_text_layer` (the three commands, with the Character and Paragraph panels open).
