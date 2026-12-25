# Document tab context menu

Read this before changing the menu a right-click on a document tab opens, Duplicate Document,
Copy Image to Clipboard, Rename File, Revert, the full-path tab tooltips and Properties File line, or what opening an already open file
does, the Reload or Keep question included.
Floating a document (also on this menu) is in [float-windows.md](float-windows.md).

`MainWindow::populate_document_context_menu` (src/ui/main_window_sessions.cpp) builds the
list for one document session, fresh each time, and two menus show it:
`documentTabContextMenu` on a tab's right-click (`show_document_tab_context_menu`) and
`documentFloatContextMenu` for a floated document, which has no tab
(`show_float_window_context_menu`: a right-click on its window's title bar on Windows,
[float-windows.md](float-windows.md#the-document-menu)). A new entry goes in the builder,
never in one of the two menus. Every entry finds its document by session id when it runs.

| Item | objectName | Notes |
|---|---|---|
| Close / Close Others / Close All | `documentTabClose*Action` | Close Others needs a second document |
| Float in Window | `documentTabFloatAction` | on wasm it shows the [desktop-only prompt](wasm.md#desktop-only-commands) |
| Dock to Tabs | `documentTabDockAction` | in Float in Window's place for a floated document; off under a preview dialog |
| Duplicate Document | `documentTabDuplicateAction` | after a separator; below |
| Copy Image to Clipboard | `documentTabCopyImageAction` | below; a separator follows |
| Reopen Document | `documentTabReopenAction` | reloads the file in place; asks first when modified |
| Revert | `documentTabRevertAction` | Revert below for the clicked document; shows F12 |
| Reveal in Explorer (Finder, file manager) | `documentTabRevealAction` | per-platform label |
| Copy File Path | `documentTabCopyPathAction` | native separators |
| Rename File... | `documentTabRenameFileAction` | below; hidden on wasm |
| Scan for Watermarks... | `documentTabScanForWatermarksAction` | after a separator; File > Metadata > Scan for Watermarks for the clicked document |

Close Others closes every other document, tabbed or floated
(`close_other_document_sessions`), and Float in Window, Dock to Tabs, Duplicate Document and
Copy Image to Clipboard show the key of their Window, Image and Edit menu commands.

The file items act on the session under the clicked tab (by session id, since the session
may close while the menu is open) and are disabled when it has no path: a never-saved
document or an embedded Smart Object's tab. Rename File is also disabled on a linked Smart
Object's tab, whose path is the parent's link target.

Scan for Watermarks works on any document, saved or not. It activates the clicked document
(after the menu has closed), then runs `show_file_info_dialog(true)`: File Info on its
Watermarks page with the scan already run ([watermarks.md](watermarks.md#scan-results)). The
item shows the shortcut of File > Metadata > Scan for Watermarks... (`fileScanForWatermarksAction`, hotkey
id `file.scan_for_watermarks`, no default key), which owns the key.

## Duplicate Document

A new tab with an independent copy of the clicked document, for trying changes while the
original stays as it is. `MainWindow::duplicate_document_session` (main_window_sessions.cpp);
Image > Duplicate Document (`imageDuplicateDocumentAction`, hotkey id
`image.duplicate_document`, no default key) is the same command for the active document, and
the tab item shows its key. Both work on any document, saved or not; a preview dialog's edit
lock refuses them.

- **What is copied**: the `Document` by value, which is everything a file holds (every layer,
  hidden ones included, groups, masks, effects, Smart Objects, text, vectors, channels,
  guides, paths, artboards, color mode, bit depth, profile, resolution, metadata), plus the
  undo history (`SessionHistory`, by value), the selection, the Layers panel's open and
  closed folders and effect rows, an Alt-click eye isolation, CMYK Proof and the Perspective
  Planes. Pixels are copy-on-write in documents, history states and stroke patches, so the
  two share memory until one paints and no edit, undo or redo reaches the other. The
  history budget counts the copy's states like any document's.
- **What is settled first**: a pending Free Transform or pixel shape in the clicked document,
  and, when it is the active one, an open text edit and a coalesced opacity, fill or blend
  edit. The copy is the document as its tab shows it.
- **Not copied**: the file path, save options, import notes, the Layers panel filter, and a
  Smart Object link. A copy of an Edit Contents tab is a plain document: its Save does not
  write back into the parent.
- **The copy's state**: no path, so Save goes to Save As and the original's file is never
  written; `saved_revision` is -1, a revision no state has, so the copy counts as unsaved
  however far it is undone and closing it asks. The revision counters go on from the
  source's, because history states carry the revisions they restore.
- **Name** (`duplicate_document_title`, main_window_files.cpp): "photo.psd" becomes
  "photo copy.psd", keeping the extension so Save As suggests the same format; a title that
  does not end in a format Patchy opens ("Untitled-1", "photo.psd (Recovered)") takes
  " copy" at its end. `next_duplicate_name` numbers it against every open tab ("photo copy
  2.psd"), as Duplicate Layer numbers layers.
- **Place**: the tab right after its original, active, at the opening view. A floated
  original's copy is the last tab.
- `add_document_session`'s `before_activation` callback hands the history and panel state
  over before the new tab's panels are built, so the History and Layers rows are built once.

## Copy Image to Clipboard

Puts the clicked document's picture on the system clipboard for another program: the whole
canvas as its visible layers show it, whatever is selected. `MainWindow::copy_document_image_to_clipboard`
(main_window_layer_ops.cpp); Edit > Copy Image to Clipboard (`editCopyImageToClipboardAction`,
hotkey id `edit.copy_image_to_clipboard`, no default key) is the same command for the active
document.

- It is Copy Merged without a selection, for a document that need not be the active one
  (`copy_composite_to_clipboard`, shared with `copy_merged`): the same render at the
  document's depth, the same clipboard formats with alpha
  ([clipboard.md](clipboard.md#edit--copy-and-the-system-clipboard)), a 16 or 32-bit
  document encoded for display to 8 bits, and Patchy's own clipboard set to the copied
  pixels at the document's depth, so Paste in Patchy adds them as a layer.
- The active document, the tool and every selection stay as they are, and nothing is added
  to any history. A pending Free Transform in the clicked document is settled first, as
  Copy Merged does.
- A document with no visible pixel refuses with a warning and keeps the clipboard, like
  Copy over transparent pixels.

Tests: `ui_document_tab_duplicate_document_is_independent`,
`ui_document_tab_copy_image_to_clipboard_copies_the_clicked_document`; captures
`ui_document_tab_duplicate_review_captures` (`duplicate_document_tab_menu_*`,
`duplicate_document_window_*`), all in tests/ui/document_rename_tests.cpp.

## Rename File

Renames the document's file on disk, in its folder. Safe while the document is open:
every reader loads the whole file into memory and closes it, so no handle is held on any
platform. Code: `src/ui/document_file_rename.{hpp,cpp}` (name rules, the rename, the dialog)
and `MainWindow::rename_document_file` / `adopt_renamed_document_path`
(src/ui/main_window_files.cpp).

- **Dialog** (`patchyRenameFileDialog`, through `exec_dialog`): the stem in
  `renameFileNameEdit`, pre-filled and selected; the extension is fixed text
  (`renameFileExtensionLabel`, everything from the last dot), so a rename never changes
  the format. Problems show in `renameFileProblemLabel` (the warning banner roles) while
  typing, with OK (labelled Rename) disabled. An unchanged name closes with nothing done.
  A rename the disk refuses keeps the dialog open with the reason, for another name.
- **Name rules** (`file_name_problem`): not blank, not only dots and spaces, no `/`, `\` or
  control characters, not a Windows device name (CON, PRN, AUX, NUL, COM0-9, LPT0-9, with
  any extension; refused on every platform so the file stays usable on Windows), at most
  255 characters (UTF-8 bytes off Windows). Windows also refuses `< > : " | ? *` and a
  trailing dot or space; macOS refuses `:`.
- **Never replaces a file** (`rename_file_without_replacing`): Windows uses `MoveFileExW`
  without `MOVEFILE_REPLACE_EXISTING` (its error codes tell a sharing violation, "open in
  another program", from the rest); elsewhere `QFile::rename`, whose engine refuses an
  existing target. Never `std::filesystem::rename` or the atomic writer's replacing rename.
  A target that exists is refused unless it is the same file under a case-only change
  (`std::filesystem::equivalent` plus a case-insensitive name match): `photo.psd` to
  `Photo.psd` on a case-insensitive volume goes through a unique
  `<name>.<pid>-<random>.patchy-rename` sibling, and back if the second step fails.
- **After the rename**: every session whose path is the old file (compared without case on
  Windows and macOS) takes the new path; a title equal to the old name, or starting with it
  and a space ("photo.psd (Recovered)"), takes the new name; `image_save_options_path`
  follows. Nothing marks the session saved: unsaved edits stay and the next Save writes
  the new name. Then the recent-files entry is replaced where it stands
  (`replace_recent_file`, which also clears both names from the missing and confirmed
  caches), the recovery sidecar is rewritten (`DocumentRecoveryCoordinator::refresh_sidecar`,
  keeping the copy's `savedAt`; a write in flight is followed by the rewrite), and
  `refresh_document_tab_titles` updates tabs, float titles and the window title (macOS
  `windowFilePath` included). Window > Documents rebuilds when the Window menu opens. Scripts read `doc.name` and
  `doc.path` live, and the MCP state fingerprint changes by itself.
- **Not touched**: other documents that link the file as an external Smart Object (the
  same as a rename in the file manager; they relink).

No scripting function: the UI tests drive the real menu and dialog, so none was needed.

## Full path

Two open files with one name, from different folders, tell apart by their paths (local-032):

- **Tab tooltip**: every document tab's tooltip is the document's full path with native
  separators (`session_file_path_text`). `MainWindow::set_document_tab_label` sets the tab's
  text and tooltip together; every place a tab is added, reinserted or retitled goes through
  it (`add_document_session`, Dock to Tabs, `refresh_document_tab_titles`), so the tooltip
  follows open, Save As, Rename File and Revert. A document without a path says why
  (`session_no_file_text`): "Not saved yet", or "Smart Object in <parent>" for an embedded
  Smart Object's contents tab. A linked Smart Object's tab shows its linked file, the file
  its Save writes.
- **Properties panel**: `documentPathLabel` (`DocumentPathLabel`,
  src/ui/document_path_label.{hpp,cpp}), right under the document summary line, reads
  "File: <path>" for the active document (`refresh_properties_document_path`, run from
  `refresh_document_info` and `refresh_document_tab_titles`), or the same no-path text. A
  path too long for the panel is elided in the middle; the full path stays in its tooltip and
  in its right-click Copy File Path (the tab menu's own string). The line is selectable only
  while it is shown whole, so a selection never copies an elided path. Hidden with no
  document.
- Float windows keep the title alone in their title bar; the Properties line covers them
  while they are active.

Test: `ui_document_tab_path_tooltip_tells_same_names_apart` (tests/ui/document_rename_tests.cpp;
two `apple.psd` from two folders, one with a non-ASCII name; Save As, Rename File, elision, an
untitled document). Captures: `ui_document_tab_path_tooltip_review_captures`
(`document_path_properties_*`, `document_path_tab_tooltip_*`, a sample path set on the
widgets so no machine path shows).

## Opening a file that is already open

A Photoshop template (`.psdt`) is the exception: every open is a new untitled document ([file-formats-psd.md](file-formats-psd.md#templates-psdt)).

`MainWindow::open_document_path` (src/ui/main_window_files.cpp), which File > Open (each
picked file), Open Recent, drops on the window, the tab bar or an empty Layers panel, and a
second launch's forwarded files all go through, first looks for a session showing the file
(`session_for_file_path`, keyed by `file_identity_key` in src/ui/qt_paths.hpp: the canonical
path when the file exists, else the cleaned absolute path, case-folded on Windows and macOS
only). A match is activated (`activate_document_session`, so a floating document's window
comes forward), the file moves to the top of Open Recent and the status bar says "<name> is
already open" (GitHub issue 560). Nothing else happens unless the file changed on disk (next
section). Open Folder skips images already open and never asks, changed or not. Untitled and pathless sessions (browser
picks, PDF pages after the first) never match; a renamed file matches by its new path.
Open Recent File tags such a file's row "open" and keeps it enabled, because choosing it is
this switch (GitHub issue 787; [ui-conventions-menus.md](ui-conventions-menus.md#recent-files)).

A file dropped on a document's canvas asks by default whether to open it this way or embed it
in that document as a Smart Object (Preferences > Application "Files dropped on a canvas:" or
the question's "Don't ask again" saves either answer); drops on the tab bar or outside a canvas
always open tabs ([smart-object-editing.md](smart-object-editing.md), "Canvas drops").

`OpenExisting::LoadCopy` loads another copy instead: `app.open` in scripts (documented to return
a new document), Edit Contents of a linked Smart Object (an open copy may belong to another
parent), the stress test's PSD reloads, and the test helper `MainWindowTestAccess::open_document_path`
(tests reopen files they just saved; `open_document_path_as_user` takes the user path).
UI tests: `ui_open_already_open_file_switches_to_its_tab`, `ui_unicode_open_twice_keeps_one_document`.

## A file that changed on disk

Opening an already open file whose disk copy changed since Patchy loaded or saved it brings its
document forward, then asks Reload or Keep (`changedFileMessageBox`,
`MainWindow::ask_to_reload_changed_file`). Nothing watches files, and nothing is compared at any
other time: no polling, no stat on activation or before Save.

- **What is compared**: `DocumentSession::disk_stamp`, a `FileStamp` (src/ui/file_stamp.hpp:
  size and modified time in milliseconds). A change that keeps both (a tool that restores the
  time, a second write within the file system's time step) is not seen; a new time alone
  counts as a change. Only the file the user is opening is compared.
- **When it is taken**: before a load reads the file (open, Open Folder, Reopen Document,
  Revert, Reload), so a write during the read still counts; in
  `DocumentSaveCoordinator::write_prepared` right after the writer replaced the file (a
  worker's write is waited for), which covers Save, Save As, scripted saves and a linked
  Smart Object's tab; after Divide Scanned Photos saves and opens its photos. A rename keeps
  size and time, so it keeps the stamp and cannot hide another program's change. A recovered
  document has none until its first save (its pixels never came from the file, and recovery
  must not stat a path nobody asked to open), so it only switches.
- **Copies**: an export to another file leaves the stamp alone. A flattened copy saved over
  the document's own file is Patchy's save of it and updates the stamp; an export over it
  (Export Flat Image, a script's `exportAs`) does not, so the next open asks.
- **The prompt**: with unsaved changes it warns that Reload loses them. Keep is the default
  and the answer to Esc and closing the box, with or without unsaved changes: a reload
  cannot be undone, and the Enter that opened the file may still be down. Keep changes
  nothing, the stamp included, so every later open of a file that still differs asks again.
- **Reload** is Revert's reload (`replace_session_with_its_file`), asked once. Pending text
  and shape edits are finished before the unsaved-changes check. A file that went away
  meanwhile reports it, and one that does not open reports why; both keep the document.
- **Only a switch, no prompt**: a missing, unreadable or locked file; a document
  `session_can_revert` refuses (a linked or embedded Smart Object's tab); scripts and
  unattended runs; while a preview dialog, another modal dialog, a save or a filter wait is
  up (`changed_file_prompt_allowed`, checked at the open, before the prompt and after the
  answer), because what is up may go on with the document a Reload would close. A document
  whose Smart Object contents are open says to close them instead of offering Reload.
- **Several documents of one file**: when the first match no longer fits the disk but
  another one does (Save As onto an open file, a second copy), that one is activated and
  nothing asks (`session_matching_disk`).
- **Several files**: the prompt is an open-time prompt (`run_or_hold_open_prompts`). The whole
  batch opens, then each changed file asks with its own tab in front, then the tab the batch
  ended on comes back. The prompts of a batch are themselves a batch, so a reloaded file's
  notices wait for the remaining questions.
- **Home Screen pictures**: the stamp goes with the picture an open document hands the
  thumbnail cache; the worker uses the file instead when it is another version, so an
  outdated document never becomes the new file's picture (after Keep, Reload or a close).

UI filters `ui_changed_file_` and `ui_unicode_changed_file_reloads`
(tests/ui/changed_file_reload_tests.cpp); captures `changed_file_*`.

## Tests

UI filter `ui_document_tab_rename_file` (tests/ui/document_rename_tests.cpp): path, title,
tab, window title, recent position and sidecar after a rename with the document still
modified, then Save to the new name; an existing target refused with both files unchanged;
a case-only rename; invalid names and the unchanged name; the item disabled for an
untitled document; Unicode folder and names; Dark and Light captures
(`rename_file_tab_menu_*`, `rename_file_dialog_*`). The other menu items:
`ui_document_tab_context_menu` (tests/ui/layer_context_lifecycle_tests.cpp); Scan for
Watermarks: `ui_document_tab_scan_for_watermarks` (tests/ui/file_info_tests.cpp, capture
`ui_document_tab_menu_scan_for_watermarks`).

## Revert

`file.revert` (F12, GitHub issue 584; `MainWindow::revert_active_document` in main_window_files.cpp) reloads the active document from its file. It has no menu-bar row (issue 619): the window carries `fileRevertAction` (F12, Search Commands), and the tab menu's Revert (enabled by `session_can_revert` for the clicked tab's document, off under a preview dialog) activates that document after the menu closes and runs the same command (`ui_issue_619_preferences_in_edit_and_revert_in_tab_menu`). Enabled for a document with a file in a format File > Open reads (or one opened by its content), never for an untitled document or an Edit Contents tab (`active_document_can_revert`). A modified document asks first (`revertDocumentMessageBox`); one with open smart object contents is refused. The file opens as a new session before the old one closes without a save prompt, so a file that no longer opens leaves the document as it was; the new tab moves to the old tab's place. Not undoable; the file is only read. A floated document comes back as the last tab: only a docked one has a place to return to. The load and swap are `replace_session_with_its_file`, shared with Reload above. Test: `ui_issue_584_revert_reloads_the_saved_file`.
