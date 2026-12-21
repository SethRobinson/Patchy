# Move tool: layer selection from the canvas

Split from [move-tool.md](move-tool.md): the Move tool's rectangle pre-selection, its canvas layer menu, and which layers a click, Ctrl/Shift/Alt click, rectangle or off-canvas drag selects.

## Rectangle pre-selection

GitHub issue 171: while a selection rectangle is dragged, the targets releasing it would select carry the hover outline, drawn beside it in `paintEvent`. `collect_move_selection_candidates` walks the tree once when the rectangle starts (visible, unlocked leaves with a Move rect, each tagged with its target and unioned into a per-target outline); each pointer move then runs `move_selection_matches` (rect intersection against the document-clipped box, deduplicated in stack order) and repaints only the outlines that appear or disappear. Nothing proportional to layer pixels runs per move or per repaint: Move rects come from the `pixel_revision`-keyed alpha-bounds cache ([performance.md](performance.md)). Release re-collects and matches with the same functions, so the outline and the result cannot disagree. Escape and every other cancel clear the outlines with the box; the panel selection changes only on release.

Coverage: `ui_move_rectangle_outlines_layers_before_release`, `ui_move_auto_select_group_picks_outermost_group`, `ui_move_auto_select_group_moves_selected_child_alone`, `ui_move_auto_select_target_persists_across_windows`, plus the distribute-button checks in `ui_layer_distribute_requires_three_units_and_spaces_evenly` and `ui_layer_arrange_menu_hosts_align_and_distribute`.

## Move-tool layer menu

A right-click on the canvas with Move active opens `canvasContextMenu` on
release (the right button never pans; the Move-tool layer entries are the last
section of the shared canvas context menu, see "Canvas right-click menu" in
[tools.md](tools.md)). It lists the hit leaf layers from top to bottom, including occluded
layers and children of collapsed or filtered folders. Folder paths distinguish
nested names. Picking a row replaces the layer selection; **Select All Layers
Here** appears for multiple hits and selects them with the topmost active. Works
with Auto-Select off; locks do not block explicit selection.

These entries close the menu, below a separator after every command section, with **Select All
Layers Here** above the names (Seth on GitHub #842). On the active layer the menu starts with
Free Transform and the Transform and Rotate & Flip submenus (shape layers: after Shape
Appearance), a text or shape layer's other commands follow them, and Duplicate Layer with
Convert to Smart Object (on a smart object: the Smart Objects submenu) comes before the list;
[canvas-context-menu.md](canvas-context-menu.md) owns those sections.

Hit testing reads the const tree once, using raster alpha and masks or the text
rectangle. Hidden and zero-opacity trees, transparent pixels, masked-out
folder contents, and a clipped layer off its base's pixels (issue 782,
`ui_move_layer_menu_lists_clipped_layer_only_on_its_base`) are excluded. Empty canvas space opens no menu. Selection uses the
rectangle-selection panel callback (rows revealed, count updated, no pixel or history edits).

Crossing Qt's drag threshold cancels the pending menu even when the pointer returns to
its start. Rulers, tablet-button actions, Space/middle-button panning, and active
transform sessions keep their handling. Tool/document changes and edit locks close the
popup; focus loss cancels a pending click. The `ui_move_layer_menu` tests pin it.

## Layer selection from the canvas

The panel-side selection rules are in [layer-panel-selection.md](layer-panel-selection.md#click-selection).

Ctrl+click (Command on macOS) selects just the clicked layer and Shift+click toggles it, with Auto-Select on or off (#73, Ctrl too); a held Ctrl shows the hover outline with Auto-Select off. Alt-drag duplicates the dragged selection roots on the first drag frame and moves the copies, one "Duplicate layer" step, never on a bare Alt+click (#69). With Auto-Select on, a plain click selects only the clicked leaf (a selected member or folder included); collapse waits for release so dragging a selected member still moves the whole set. Shift-drag adds an unselected target before moving the enlarged selection, keeps a selected one, and constrains movement to an axis. Ctrl-drag always draws a layer-selection rectangle, over artwork and with Auto-Select off. With Auto-Select on, dragging empty space also draws a rectangle, the pasteboard outside the selected transform box included; a position-locked Background is empty space. "Empty space" means outside every movable layer's Move rect (`move_layer_outline_bounds`: the opaque raster extent, or a text layer's frame): `CanvasWidget::topmost_move_layer_at` runs three passes (Photoshop parity): a visible pixel under the point, a selected layer whose rect contains it, the topmost such layer, so a press on a transparent pixel inside an outline grabs it. A clipped layer counts only where its clipping base shows it (GitHub issue 782, `MoveClipRunCoverage`): on a visible pixel of the base in the pixel pass (a folder base: of any layer in it), inside the base's opaque bounds in the topmost-rect pass, nowhere while the base is hidden; a clip flag with no base renders unclipped and hits as before. The hover outline and the lock status message share the lookup; the right-click layer menu lists only layers with real pixels under the pointer, and the pasteboard picks like the canvas: a layer outside the document is outlined, grabbed and listed there (`ui_move_tool_outlines_and_moves_off_canvas_layer`). Ctrl bypasses the passive box's Move and rotate zones (its corners and sides distort, above); rulers, guides, panning and transform sessions keep priority. Pinned by `ui_move_tool_grabs_transparent_pixel_inside_layer_rect`, `ui_move_tool_prefers_selected_layer_rect_over_topmost_rect`.

With Auto-Select off, a plain drag anywhere in the document workspace moves the selected movable layers, even with their pixels and transform box entirely offscreen. Passive controls never consume the first drag outside their box. With Auto-Select on and Transform Controls enabled, the selected box's off-canvas interior moves the selected set (folders and multiple layers included) before the empty-space rectangle path; its Move cursor and resize/rotate handles stay usable outside the document. Ctrl-drag, guides, panning, locks and active transform sessions keep their priority. Manual moves preserve off-canvas coordinates. Tests: `ui_move_auto_select_off_recovers_offscreen_layer_from_anywhere`, `ui_move_auto_select_on_drags_off_canvas_box_interior`, `ui_move_off_canvas`.

Rectangle intent and Shift-add mode latch at press; a plain rectangle replaces the selection, Shift adds. Matching (cached Move outline bounds, clipped to the document) previews while dragging and reruns on release ([Rectangle pre-selection](#rectangle-pre-selection)). Any positive overlap selects an eligible leaf, occluded leaves and children of collapsed folders included; hidden, zero-opacity, position-locked and non-movable layers are skipped, group restrictions inherited. The active layer stays active while selected; otherwise the topmost match becomes active. Toggling the last selected layer keeps it. With Auto-Select on (or Ctrl held), a plain click on empty space or on the pasteboard that never becomes a rectangle, and an in-document rectangle that matches nothing, both deselect every layer (`CanvasWidget::request_layer_deselection`); Shift-clicks and Shift-rectangles keep the selection, and a position-locked Background counts as empty space, so clicking it deselects. A rectangle drawn entirely outside the document keeps the selection: matching is clipped to the document, so the box may enclose off-canvas artwork the matcher cannot see. Escape, focus loss, tool/document changes and edit locking discard pending gestures. Layer selection changes neither pixel selections nor history.
