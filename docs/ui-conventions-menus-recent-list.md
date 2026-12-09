# Recent files list: open files, keyboard, sort order

Split from [ui-conventions-menus.md](ui-conventions-menus.md): the "open" marker the recent lists put on files open now, the Home Screen list's keyboard use, the order its Recent Files are shown in (GitHub issue 793), and the length of the recent list. Binding limits: [legal-constraints-interface.md](legal-constraints-interface.md#home-screen-recent-files) (one flat list; fixed keys of the file; a plain one-key menu), recorded before the build in [patent-research-home-screen.md](patent-research-home-screen.md#sort-orders-and-attribute-filters-github-issue-793-2026-12-09).

## Open files and keyboard

**Open files** (GitHub issue 787). A row whose file is open in this window now (a document's
file or a PDF viewer's, `MainWindow::open_file_paths`) carries an "open" chip after its name,
in the mask-edit chip's colors (`accent_bright`, `text_on_accent_bright`,
`accent_bright_border`); the name elides first so the chip always shows, and a grid cell has
it in the picture's top left corner. The row stays enabled: choosing it switches to that
document (or brings the viewer forward), with the "already open" message and the Reload or
Keep question of [document-tabs.md](document-tabs.md). `RecentFileList::set_open_paths`
compares `recent_open_path_key` text (cleaned absolute path, no case on Windows and macOS),
never the disk, so a menu open stats nothing. The marks are pushed when Open Recent File is
about to show (its rows are not rebuilt then), when the menu or the Home Screen is rebuilt or
shown, and on the Home Screen's 2 s refresh tick (a PDF viewer closed behind it). The Home
Screen shows only with no document open, so there only a PDF viewer marks a row. The plain
paged menu under a native menu bar has no marks. Tests (`tests/ui/recent_open_marker_tests.cpp`):
`ui_open_recent_marks_open_files`, `ui_home_screen_recent_marks_open_pdf_viewer`.

**Keyboard.** `RecentFileList::enable_keyboard_rows` (the Home Screen's list only) makes the
list a Tab stop while it holds a real row; the no-match placeholder is none. It never takes
focus from a click. The arrow keys move the selected row or cell, Enter opens it (the panel's
event filter, not `itemActivated`, which would open a file twice beside `itemClicked`). The
selection, with the accent outline of a focused control, is drawn only while the list has the
keyboard, and it stays on its file when the rows are refilled. Test:
`ui_home_screen_arrow_keys_and_enter_open_recent_files`.

## Sort order

- **Controls.** The Recent Files header holds a Sort menu button (`startPanelRecentSortButton`, "Sort: <key>", `InstantPopup`, its style indicator hidden as on the other text menu buttons; the bundled fonts have no triangle glyph) and a direction button (`startPanelRecentSortDirectionButton`, a down arrow for the key's own order, an up arrow for its reverse) between the filter and List and Grid, in one layout of the section (`recent_sort_pair_`; a wrapper widget cut their bottom border off, because the application's QToolButton rule makes these buttons taller than the fixed height they are given). The menu (`startPanelRecentSortMenu`) has four checkable, exclusive actions: Recent, Name, Type, File size (`startPanelRecentSort{Recent,Name,Type,Size}Action`, `QAction::NoRole`). Both buttons take Tab focus (after the filter, before List and Grid) and have the Clear button's look; the direction button's tooltip and accessible name say the current order ("Newest first", "Oldest first", "A to Z", "Z to A", "Largest first", "Smallest first"). The browser build keeps no recent files and never shows them.
- **Orders** (`sorted_recent_paths`, `src/ui/recent_file_sort.{hpp,cpp}`): Recent is the stored list (newest first), reversed oldest first. Name is the file name, Type the extension (none first) then the file name, both without case and in natural order (`natural_name_collator`: "img2" before "img10"), A to Z, reversed Z to A. File size is bytes, largest first, reversed smallest first. Entries whose keys are equal keep newest first in both directions. Type is one flat list: no heading, section or group per extension. Choosing another key starts it in its own order; the direction button reverses the current key.
- **Sizes.** The background existence check (`schedule_recent_history_check`) already stats each local entry; the same `QFileInfo` gives its size, which MainWindow keeps (`recent_file_sizes_`) and passes to the panel (`set_recent_file_sizes`). Nothing stats on the UI thread and nothing extra is read. Network entries are never stat'ed, so they have no size; an entry saved while a check ran has none until the next one. Entries without a size sort after every known size, newest first, in both directions. Choosing File size (`recent_file_sizes_wanted`) and recording a file while File size is chosen start a check at once instead of waiting for the 30 s throttle. A size that moves an entry refills the rows; the keyboard row stays on its file, and a size that moves nothing refills nothing.
- **Stored** under `startPanel/recentFilesSortKey` (the token `recent`, `name`, `type` or `size`) and `startPanel/recentFilesSortReversed` (bool), both compatibility contracts written when the user chooses. No key, or a token this build does not know, is Recent; no direction is the key's own order. The tokens are persisted identifiers (`recent_file_sort_key_token`; `RecentFileSortKey` is append-only).
- **Everything else follows the order.** The list and the grid show the same order; the filter narrows the sorted rows; Enter opens the top row of what is shown. The Open Recent File and Folder menus stay newest first. `show_newest_recent_file` (a file just recorded, the panel shown again) clears the filter and scrolls to the top in Recent order; in any other order it scrolls only as far as the newest file's row, wherever the order puts it. A change of key or direction scrolls to the top unless the keyboard is in the list, which keeps its file in view.
- **Narrow panel.** `place_recent_sort_controls` keeps the pair beside the filter while the section's width (the panel's, up to the section cap) holds the header's minimum plus the pair; otherwise the pair moves to a line of its own under the header, right-aligned with the box (`recent_sort_line_`, a layout of the same widget, so the move never reparents the buttons or changes the Tab order). The panel's floor (`required_width`) counts the header without the pair, so it stays 435 px in English at the default text size.
- Tests (`tests/ui/start_panel_sort_tests.cpp`): `ui_recent_file_sort_orders_keys_directions_and_ties`, `ui_start_panel_recent_sort_menu_orders_and_persists`, `ui_start_panel_recent_sort_shows_the_newest_file_in_its_place`, `ui_start_panel_recent_sort_sizes_arrive_without_moving_the_keyboard`, `ui_start_panel_recent_sort_goes_under_the_header_when_narrow`, `ui_start_panel_recent_sort_issue_shots`, `ui_start_panel_recent_sort_buttons_are_drawn_whole`, `ui_recent_files_keep_five_hundred_entries`.

## List length

The stored recent files are capped at 500 (`kMaxRecentFiles`, `main_window_files.cpp`; 200 until GitHub issue 793) and the start panel's own guard against a hand-edited settings file matches (`kMaxRecentEntries`). Recent folders stay at 200 (`kMaxRecentFolders`). The Open Recent File menu lists every entry in its one scrolling list (`ui_open_recent_lists_every_file_in_one_scrolling_list`). Startup cost with 500 entries: [startup-performance-home-screen.md](startup-performance-home-screen.md#500-recent-files-and-the-sort-order).
