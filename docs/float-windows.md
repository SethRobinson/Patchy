# Float windows: documents can leave the tab bar

Window > Arrange > Float in Window (also on the tab context menu) moves a document's canvas out of
the tab widget into a `DocumentFloatWindow` (src/ui/document_float_window.{hpp,cpp}): a
MainWindow-parented `Qt::Window` with a native frame, so two documents can be visible at
once (a second monitor works) while every panel stays in the main window and follows the
focused document. Window > Arrange > Dock to Tabs and Consolidate All to Tabs reverse it
(the tab returns at its remembered index, clamped); closing a float closes that document
with the usual save prompt, and Cancel keeps both the window and the document. Hotkey ids
(persisted, never rename): `window.float_document`, `window.dock_document`,
`window.consolidate_all_to_tabs`, `window.float_all`, `window.tile_windows`,
`window.cascade_windows`, all without default shortcuts.

Window > Documents (`windowDocumentsMenu`, the last row of the Window menu) lists every open
document, tabbed or floated: `windowDocument<N>Action`, numbered 1 to 9 as mnemonics, checked =
active; triggering one activates the session by id. It is a submenu so that the Window menu's
height does not depend on how many documents are open (GitHub issue 879).
`rebuild_window_document_entries` runs on the Window menu's `aboutToShow`, not the submenu's,
because it also hides the row and the separator above it when no document is open. Tests:
`ui_window_menu_lists_open_documents`, `ui_window_menu_keeps_open_documents_in_a_submenu`.

## The document menu

A floated document has no tab, so the tab's right-click menu
([document-tabs.md](document-tabs.md)) opens from its window instead, with Dock to Tabs
(`documentTabDockAction`) in place of Float in Window. Both menus come from
`MainWindow::populate_document_context_menu`, so they hold the same entries, and each acts
on that window's document.

- **Windows**: a right-click on the float's title bar opens it.
  `DocumentFloatWindow::nativeEvent` takes the `WM_CONTEXTMENU` whose position hit-tests
  as `HTCAPTION` (`handle_native_message`) and opens the menu from a 0 ms timer, after the
  message has returned. That message is the one to take: `DefWindowProc` makes it from the
  caption's right-button messages and opens the system menu from it, and Qt passes it on
  for a point outside the client area. A `WM_NCRBUTTONUP` on `HTCAPTION` is taken the same
  way, and a second message within 250 ms is swallowed, so one click opens one menu
  whichever of the two Windows delivers. A keyboard context menu (position -1) and the
  client area are left alone. The system menu (Restore, Move, Size,
  Minimize, Maximize, Close) stays on the window icon (left or right click) and on
  Alt+Space; it is not appended to the document menu. The click position comes from the
  message, scaled through the window's own frame rectangle.
- **macOS and Linux (X11, Wayland)**: the system owns the title bar and sends the
  application nothing for a click on it, so there is no title-bar menu. Every entry has a
  menu-bar command that acts on the focused document, which is the float once it is
  clicked: File > Close and Close All, Window > Arrange > Dock to Tabs, Image > Duplicate
  Document, Edit > Copy Image to Clipboard, F12 for Revert, File > Metadata > Scan for
  Watermarks. Reopen Document, Reveal, Copy File Path, Rename File and Close Others are on
  a tab's menu only: dock the document to reach them.
- `MainWindow::show_float_window_context_menu` activates the float's document first
  (`activate_document_canvas`), as any click on a float does; when a preview dialog's edit
  lock refuses that, no menu opens. The menu is owned by the main window, because Close and
  Dock to Tabs on it release the float. Dock to Tabs runs after the menu has closed.
- `DocumentFloatWindow::show_document_menu(global_position)` is the entry point on every
  platform, and what the tests call.

Test: `ui_float_window_document_menu_matches_the_tab_menu`
(tests/ui/document_rename_tests.cpp): the same entries as the tab menu, activation, each
entry on the float's document, and on Windows the title-bar message. Run on the real
Windows platform (`PATCHY_UI_TEST_PLATFORM=windows`) it posts the message to the float's
window, checks that the icon still opens the system menu and saves
`float_document_menu_on_title_bar.png`. No test clicks the real mouse.

## Gestures and arrangement

- **Tear-off**: dragging a tab 24+ px above or below the tab bar floats its document at
  the cursor and hands the drag to `startSystemMove` so the window keeps following in
  the same motion (horizontal dragging stays QTabBar's reorder). Implemented in the
  MainWindow event filter on the tab bar; `tear_off_document_tab` first sends the bar a
  synthetic release so QTabBar's internal move-drag ends before its tab vanishes.
- **Drag to dock**: dropping a float on the tab-bar strip docks it.
  `DocumentFloatWindow::moveEvent` notifies `handle_float_window_drag_moved`, which arms
  a 150 ms settle timer ONLY while the left button is held (so programmatic moves from
  creation/Tile/Cascade never dock anything); when the moves stop and the button is up,
  `maybe_dock_float_at(window, QCursor::pos())` checks `float_dock_zone_global()` (the tab bar's
  strip, or the tab widget's top strip when no tabs remain). The candidate is tracked by
  session id, never a window pointer. While the drag hovers the zone, a translucent
  palette-Highlight overlay (`floatDockHighlight`, mouse-transparent, lazily created)
  lights the strip so the user can see that releasing will dock.
- **Window > Arrange > Float All in Windows / Tile / Cascade**: Photoshop's arrange semantics.
  Tile and Cascade first float every document, then lay the float windows out over the
  DOCUMENT WORKSPACE (`document_workspace_global()`: the tab-widget area, so the tool
  palette, options bar, and panels stay visible; falls back to the screen's work area
  when the workspace is degenerate) as a near-square grid / staggered stack at 60% size,
  restoring a minimized main window first so the workspace rect is real. New floats also spawn cascaded from the workspace's
  corner. The active document's window is raised last and stays active.
  `set_frame_geometry` compensates for native frame margins so tiled windows do not
  overlap their title bars (offscreen reports no frame and degrades to plain
  setGeometry).

## Invariants

- `canvas_` is the single source of truth for the ACTIVE document: `session()` /
  `document()` / `has_active_document()` resolve through it, and every activation source
  (tab `currentChanged`, `tabBarClicked` on the already-current tab, float
  `WindowActivate`, canvas `FocusIn` and canvas `MouseButtonPress`/`TabletPress` in the
  app-level event filter) funnels through `activate_document_canvas`, which settles any
  open inline text edit BEFORE reassigning `canvas_` (the commit rasterizes into the
  active session). Never derive the active document from the tab widget's current index:
  a floated document has no tab.
- Clicking a dock panel, the menu bar, or the main window title bar does NOT move
  activation away from a float (Photoshop behavior: panels edit the focused document
  wherever it lives). Qt re-focuses the main window's remembered focus child (the tabbed
  canvas that was active last) with `ActiveWindowFocusReason` BEFORE delivering the click
  that re-activated the window, so the FocusIn branch ignores `ActiveWindowFocusReason`,
  `PopupFocusReason`, and `MenuBarFocusReason`, and drops that stale focus one event
  later so canvas key handlers cannot edit a document the panels are not showing. A real
  press on a canvas activates its document through the MouseButtonPress/TabletPress
  branch instead: the canvas may already hold focus, so `mousePressEvent`'s `setFocus`
  alone fires no FocusIn. Layers-panel buttons take `Qt::NoFocus` for the same reason.
  `ui_float_activation_survives_main_window_refocus` pins it.
- A QTabWidget always has a current tab, but while a float holds the active document no
  tab IS the active document. `refresh_document_tab_active_state` (called at the end of
  `activate_document_canvas`) sets `documentTabsInactive` on the document tab bar
  (`documentTabBar`) whenever the current tab's canvas is not `canvas_`, and the theme
  rule `QTabBar#documentTabBar[documentTabsInactive="true"]::tab:selected` paints that
  tab like an unselected one (Photoshop dims it the same way).
  `ui_document_tab_looks_inactive_while_float_holds_the_active_document` pins it.
- Canvas history callbacks (`set_before_edit_callback`, the selection-history callback)
  resolve `session_for_canvas(canvas)` at fire time, so an edit or an async completion
  lands in the OWNING session's undo stack regardless of which document is active, and
  the undo selection snapshot is captured from the owning canvas. UI-refresh callbacks
  gate on `canvas == canvas_`. A new pixel-mutating canvas callback must follow the same
  split (route data by owning session, gate UI on the active canvas). Inside the
  session-targeted `push_undo_snapshot`/`push_selection_history`, the History panel,
  status-bar label, and the pending layer-opacity flush run only when the target IS the
  active session; the shared History panel mirrors the active document alone, and
  `activate_document_canvas` rebuilds it from the incoming session's stacks
  (`refresh_history_panel`), so a background session's rows appear when it activates.
- Close paths are session-based: `close_document_session` is the real close (Close All /
  Close Others iterate `sessions_`; the smart-object child recursion resolves children by
  session id, since a floated child has no tab index and closing one child can
  recursively close another). `close_document_tab(int)` is the thin tab-index wrapper
  (the tab close button, the tab context menu's Close, the stress test,
  `MainWindowTestAccess`). After a close, `fallback_active_canvas()`
  keeps the invariant "`canvas_ == nullptr` iff no sessions" (current tab first, then the
  most recent float), and closing a BACKGROUND document never moves activation.
- The preview-dialog edit lock stores the locked CANVAS
  (`preview_dialog_edit_lock_canvas_`, a QPointer, not a tab index) and edit-locks EVERY
  session canvas: a float stays clickable while a Levels-style dialog is open, so
  activation snap-back alone would not stop its first click from editing. Activating any
  other canvas while locked snaps back (raising the locked float when the locked
  document is floated) and shows the standard message. Sessions created while locked
  (drag & drop, second-instance open) join the lock in `add_document_session`, which
  also skips stealing activation from the locked document.
- Hotkeys work inside floats because float creation `addAction`s every
  `hotkey_registry_.commands()` action onto the window, so Qt's shortcut context matches
  when an associated widget lives in the active window (`HotkeyRegistry::apply_to_actions`
  also sets `Qt::ApplicationShortcut` on every registered action; both associations stay).
  The snapshot is complete because every `register_hotkey` call happens during
  MainWindow construction except the per-script commands, and
  `MainWindow::refresh_script_commands` adds each newly registered script action to every
  existing float itself (docs/scripting.md "Script hotkeys"). Any other late registration
  must do the same.
- `MainWindow::closeEvent` hides all floats after the session confirm loop: a visible
  owned top-level would block `lastWindowClosed` (the tile-preview hazard). The float is
  released with `hide()` + `deleteLater()`, never a synchronous delete (it may be inside
  its own `closeEvent`), and its canvas is detached with `take_canvas()` first.
- The main window's quit loop owns every save prompt: during OS session end
  (`QGuiApplication::isSavingSession()`, Qt's default handling delivers closeEvent to every
  top-level) a float accepts WITHOUT closing its document, and a cancelled close re-shows
  the floats the shutdown already hid.
- Quit, Close All and a single close share `confirm_close_session`: Yes whose save does not
  settle the document (Save As cancelled, a write error) asks about the same document again;
  only Cancel ends the close (GitHub issue 359). Quit closes each modified document as soon as
  it is answered (`CloseConfirmation::AlreadyConfirmed`), so Cancel keeps only the documents
  not yet answered; unmodified ones stay open until the quit is settled.
- No to All (local-041): quit, Close All and Close Others run inside a `CloseBatchScope`
  (`MainWindow::close_batch_`, the ids the close walks). While another batch document still
  has unsaved changes, the prompt adds `QMessageBox::NoToAll` ("No to &All", plain A answers
  it); the last one asked and every single close keep Yes, No and Cancel. No to All discards
  that document and sets `discard_all`, so the batch's remaining documents close unasked (an
  Edit Contents parent included). A document outside the batch, such as the kept tab of
  Close Others closed with its smart object parent, is still asked. Nested scopes join the
  outer batch.
- `--screenshot` captures the main window only; floated documents are not in the grab.

## Deliberately out of scope

Float geometry persistence across restarts (floats always start tabbed on relaunch) and
a second view of the same document (selection and overlays live per-canvas).

The wasm build disables the feature entirely: a browser tab cannot host separate movable
windows (no window manager, no `startSystemMove`), so `float_document_session` no-ops
there and the tear-off gesture is compiled out. Float in Window, Float All in Windows,
Tile, Cascade and the tab context menu's Float item stay and answer with the desktop-only
prompt; Dock to Tabs and Consolidate All to Tabs are hidden (still registered for
hotkey-id stability). See [wasm.md](wasm.md#desktop-only-commands).

Coverage: the `ui_float_*`, `ui_window_float_all_*`, and `ui_tab_drag_out_*` tests in
tests/ui/float_window_tests.cpp.
