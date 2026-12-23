# Layers panel: rebuilds and absent rows

Split from [layer-panel.md](layer-panel.md): how `refresh_layer_list` rebuilds the rows, which edits replace, add or remove rows in place instead, rows whose widgets wait for the event loop, scrolling, row masks, and why a layer may have no row.

## Rebuild passes

`MainWindow::refresh_layer_list` (main_window_layer_panel.cpp) rebuilds in
passes: configure every `QListWidgetItem` while parentless, insert ALL items, then
attach row widgets. The order is load-bearing: `setData`/`setToolTip` on an inserted
item emits `dataChanged` and layout work, and each `setItemWidget` editor index makes
every LATER insert pay an update walk (interleaving goes quadratic). Never mutate an
inserted item mid-rebuild or attach a row widget before the last item is in.
While the widgets are attached, `LayerListWidget::set_attaching_rows` holds the base class's
`updateEditorGeometries`: every progress pump runs a layout pass, and placing all rows attached so
far in each one took most of the time a 2056-layer file spends in the panel (#876). Turning it off
places them once.
Duplicate Layer adds only its copies' rows (`insert_duplicated_layer_rows`, #402).
Profiling: [performance.md](performance.md) (`layerpanel`, `manylayers`, `duplicate`).
A return to a document shown before (`defer_offscreen_layer_rows_`, #853) attaches only the row
widgets in or within half a view of the view; `build_deferred_layer_rows` adds the rest on later event-loop
turns (12 ms passes, in-view rows first); any rebuild drops them
(`ui_tab_switch_builds_layer_rows_in_view_first`).

New sessions build rows once; row attachment pumps paints/timers with input excluded
and the preview edit lock held, refusing recursive rebuilds. Slow setup shows an opening
dialog while the spinner animates; hide the welcome panel before inserting the tab. `ui_large_document_session_keeps_loading_responsive`
pins spinner frames during row construction; `ui_start_panel_recent_files_open_on_click` pins one rebuild.

## Edits that touch only some rows

Opening or closing folders (arrow, Alt-click, Ctrl+Alt-click) removes and adds only those
folders' child rows (`update_layer_rows_for_folder_toggle`, the #859 follow-up); all other rows keep
their widgets and thumbnails, selected rows that still show stay selected, and an active layer whose
row goes leaves nothing selected until it returns. New rows out of view get their widgets through
`build_deferred_layer_rows`. It falls back to `refresh_layer_list` when a filter is on, refreshes are
deferred, the arrow column changes or the rows no longer match the tree
(`ui_layer_folder_toggle_keeps_the_other_rows`).

Layer Style CANCEL skips `refresh_layer_list`: it restores the pre-dialog state, so
only the previewed thumbnail moved (`refresh_layer_thumbnails` + `refresh_layer_controls`).
Committing rebuilds. Artboard edits that keep every layer in place (resize, plain move,
background) restamp thumbnails the same way (`finish_artboard_edit`'s `rows_unchanged`).
The end of a text session on an existing layer (commit, unchanged commit, cancel) rebuilds only
that layer's row (`replace_layer_row_in_place` through `refresh_text_session_layer_row`): the
item keeps its place and selection, takes a fresh item's text, tooltip and size, and gets a new
row widget. It falls back to `refresh_layer_list` when a filter is on, refreshes are deferred, the
arrow column changes, a row names a layer the document no longer has, or the row's neighbours or
depth no longer match the tree. A full rebuild of the 375 rows of issue 778's imported
Illustrator page took 0.6 to 0.8 s on each Escape and redrew the whole panel
(`ui_text_session_end_rebuilds_only_the_edited_row`). The batch text passes (Replace All, Update
All Text Layers, the missing-font replacements) end the same way for up to eight layers:
`end_deferred_panel_refreshes` takes the layers whose rows are all that changed and replaces
each in place, skipping a layer inside a collapsed folder (it has no row), and rebuilds once
when there are more or one cannot be replaced
(`ui_find_replace_text_replace_all_refreshes_only_the_changed_rows`). Each in-place row also
restyles and remeasures every row, which is why the count is capped.

## Script rebuilds

During guarded automation, script rebuilds call `refresh_layer_list(true)`: old row widgets are captured before clearing and deleted after detachment. Manual callbacks and editable pauses use ordinary deferred deletion so the input receiver outlives the event. `ui_mcp_layer_rows_stay_bounded_during_long_script` pins the live-widget bound during execution.

## Selection and scrolling

Canvas-driven selection never rebuilds existing rows. `reveal_layer_in_layer_list` (Move-tool auto-select, `active_layer_changed_callback`) and `select_layers_in_layer_list` (rectangle and modifier selection) rebuild only when a collapsed ancestor must open, the name filter must clear, or a target has no row; else they select the existing row (`layer_row_item`) for the ordinary selection handler. Pinned by `ui_move_auto_select_click_keeps_existing_layer_rows`. Both scroll through `scroll_layer_row_into_view`: a row already wholly on screen keeps the scroll position, an off-screen row is centered, and the badge buttons pass `clicked_in_panel` so a partly visible row under the pointer stays put too (#266, `ui_layer_smart_object_badge_click_keeps_panel_scroll`).

## Row masks

Row masks: `LayerListWidget::update_row_viewport_masks` (on scroll, resize, range, value and focus changes) masks the rows under the raised scroll bars. Scroll-bar rects map through global coordinates (the bars are siblings of the viewport). Only rows in view change. Test: `ui_layer_list_row_masks_map_scroll_bars_without_warnings`.

## Absent rows

The list may omit rows: collapsed folders and the filter (the name text in `layerNameFilterEdit` and the filter menu's criteria) rebuild without rows for excluded layers ([layer-panel-filter.md](layer-panel-filter.md)). Never assume every layer has a row, and never add a "row exists but hidden" state: absent rows are the one not-shown state consumers handle. While any filter is active (`layer_list_filter_active`), `LayerListWidget::set_drag_blocked` refuses drag reordering because a reorder would silently move filtered-out layers; each refused attempt reports through `show_status_error` (it names the name filter while there is name text) and leftover held-button moves are swallowed so the base view cannot start a drag-selection sweep.
