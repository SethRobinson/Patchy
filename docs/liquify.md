# Liquify

This document is the implementation, PSD-interoperability, and legal contract for Patchy's manual Liquify workspace.

## Product and UI contract

`Filter > Liquify...` opens a dedicated brush workspace. Liquify is not a `FilterRegistry` entry: it is an ordered sequence of gestures rather than one named invocation with stable parameters. It therefore does not appear in the Filter Gallery, cannot be saved in a Look, and has no private filter identifier. Its persisted hotkey command ID is `filter.liquify`; the default is Ctrl+Shift+X.

The tools are Warp, Reconstruct, Smooth, Twirl, Pucker, Bloat, Freeze, and Thaw. Twirl rotates clockwise; Alt/Option reverses it. Brush Size is 5 through 2000 px; Pressure and Density are 1 through 100 percent. The freeze mask is an edit-time protection field shown as a blue overlay. Restore All clears both displacement and protection. Cancel changes nothing. Apply renders once from the immutable original pixels, respects the document selection, keeps the original layer bounds, and creates one undo entry. Pixels outside the source bounds are edge-clamped, so a deformation at a layer edge does not create a transparent seam.

`LiquifyMesh` stores inverse displacement in signed 24.8 fixed point on a grid of nodes. Rendering normalizes the grid to the target dimensions, so one mesh renders the fitted view's 720 px proxy, a reduced copy, a part of the layer and Apply's full layer with the same relative deformation. Final resampling uses deterministic fixed-point bilinear weights and premultiplied RGBA. Do not replace this with `std::uniform_*`, toolchain-specific interpolation, or a per-repaint full-layer render. The constructor's defaults (a node every 8 mesh pixels, at most 129 an axis) are the grid `liquify_strokes_and_render_are_pinned` pins; the workspace edits its own ([The grid](#the-grid)).

Workspace controls (GitHub #296 follow-ups). The workspace keeps its own history: every stroke (Freeze and Thaw included), Restore All, and each accepted Reconstruct is one step, up to 100 ([History](#history)). Ctrl+Z, Ctrl+Shift+Z and Ctrl+Y (Command on macOS) and the Undo and Redo buttons walk it; a new step drops the redo steps; the document's undo stack still sees only Apply. Keys are window shortcuts on the modal dialog, which blocks the main window's application shortcuts, so none reaches the document: Photoshop's tool letters W R E C S B F D (each tool tooltip names its letter), `[` and `]` for brush size by `proportional_brush_step` (Shift for the coarse step, as on the canvas), and P for the Preview checkbox. Rate (1 to 100, default 80; Rate 100 is 60 stationary dabs per second) makes Twirl, Pucker, Bloat and Reconstruct keep adding a dab at the last point while the button is held without moving; Warp, Smooth, Freeze and Thaw act only on motion. With Stylus Pressure on (default), a pen's pressure from the last tablet event scales Pressure for the mouse events Qt synthesizes from it; the tablet event itself is left unaccepted. Show Mesh draws the grid where the image moved (a node at p drawn at p minus its inverse displacement), about one line per 16 screen pixels on whole multiples of a node step (so lines stay on their nodes while the view pans), a point about every 4 pixels along it and only the part in view, as a dark and a light line like the brush outline. Preview off shows the original layer. Reconstruct... opens an Amount (0 to 100 percent, default 100) that `LiquifyMesh::reconstruct` applies live: each node keeps `1 - amount * (1 - freeze / 255)` of its displacement, so frozen areas stay; OK records one step and Cancel restores the mesh.

Interactive cost (GitHub #296, #867). A brush move only updates the mesh; the pixels render in the preview's paint, once per painted frame, so a burst of pointer events (high-rate mice and tablets, Wayland compositors that deliver every motion frame) never queues one render per event. A dab visits only the nodes its radius can reach (a chord per row, a squared-distance reject before the exact `hypot` test, row strips on the fan-out workers from 65,536 nodes), and the mesh reports the part it changed (`take_changed_bounds`), so the paint renders and repaints only that part ([Zoom, pan and the sharp view](#zoom-pan-and-the-sharp-view)). Hovering repaints only the brush outline's old and new rectangles. `LiquifyMesh::render` keeps the original integer arithmetic term for term but hoists repeated work: each field is interpolated along x once per grid row, a sample at a whole-pixel position copies that pixel, and four equal alphas skip the per-channel division (it cancels exactly). Outputs of 65,536 pixels or more (the full-resolution Apply, the visible part of a zoomed view, the part of the proxy a large brush changed) render in parallel row strips; with a progress callback the rows go in bands and progress and cancellation are checked between bands on the calling thread. `liquify_strokes_and_render_are_pinned` holds digests recorded before the speedup; any change to them is a change to Liquify output. The preview's blue freeze overlay clamps a bright blue at 255.

Freeze and Thaw modify only the protection field. Warp adds the inverse of the pointer motion. Reconstruct tends displacement toward identity. Smooth tends each protected node toward its four-neighbor displacement average. Twirl, Pucker, and Bloat add bounded inverse offsets around each brush dab. Completed displacement, not the gesture history, is the full-resolution render input.

Selection clipping never searches a `QRegion` per pixel. The preview caches a
proxy-sized byte mask when the dialog opens, mapping the region's spans through
the existing endpoint-aligned, floor-rounded source samples (including one-pixel
axes and offset layers). Every gesture reuses that mask. Final Apply restores
unselected row spans from the original pixels in one region walk, then blends a
soft selection's edge by its coverage (`blend_by_selection_coverage`); the preview
mask stays hard. Both paths remain usable with fragmented wand
selections; no full-resolution selection mask is allocated for the proxy.

## Zoom, pan and the sharp view

GitHub #867. `LiquifyPreviewWidget` is a `ZoomableImagePreview` whose logical size is the layer's, so 100% is one layer pixel a screen pixel. It opens at Fit (12 px of room) and carries the shared zoom row (`add_preview_zoom_controls`, prefix `liquify`).

- **Navigation** is the canvas's, through `ZoomableImagePreview::set_canvas_navigation` ([view-navigation-zoom-tool.md](view-navigation-zoom-tool.md#previews-with-the-canvass-navigation)): the wheel by the canvas's wheel rules, Space and a left drag for the Hand (pan; with Ctrl a rectangle to zoom into, or a live zoom when the Zoom tool's Scrubby Zoom is ticked; with Alt a live zoom; the keys switch the mode mid-drag; a Ctrl or Alt click steps in or out), the middle button for a pan. `MainWindow::liquify_dialog` hands over the canvas's `input/wheelZooms`, `input/scrollDevice` and `tools/zoomScrubby`. Window shortcuts add the canvas's default view keys: Ctrl++ and Ctrl+=, Ctrl+-, Ctrl+0 (Fit), Ctrl+1 and Ctrl+Alt+0 (100%); each zoom button's tooltip names its key.
- **Navigation is never a stroke.** `navigation_takes_press` is asked before a press becomes a dab, moves and releases go to the base class while `navigating()`, the brush outline hides, and no history step is made. Space is taken wherever the focus is in the window (a focused button or check box is not pressed), except in a field that is typed in (the Size field takes "5 mm"). Alt without Space still reverses Twirl. Under a stroke Space waits and a trackpad's scroll and pinch are dropped.
- **Pointer mapping.** `image_rect()` is where the layer sits: the base class's rectangle, started on a whole pixel when zoomed (layer pixels at 100% and above keep sharp edges), and at Fit the proxy's own size at whole pixels when it is within a pixel of that (the proxy is copied, not resampled). The pointer, the brush size and the mesh are all in layer pixels; the outline's radius is `size * zoom / 2`. A press starts a stroke only on the layer; once started, the stroke follows the pointer off the layer and out of the window, and ends at the release or at a move without the button.
- **What renders.** While the proxy has a pixel for every screen pixel (Fit, and any zoom of a layer no larger than the proxy) the proxy renders, as before. Zoomed in on a larger layer, the visible part renders from the layer's own pixels (`LiquifyMesh::render_region`, byte for byte what Apply writes there) or, below 100%, from the smallest reduced copy that still has a pixel for every screen pixel: halves of the layer down to the proxy's size, each made on first use. The region is the visible rectangle plus a pixel, so a frame costs at most about four times the widget's pixels, whatever the layer's size. Pixels larger than a screen pixel are drawn square, as on the canvas.
- **Parts, not frames.** `render_part` is the one path to the screen (warp, freeze overlay, the original where nothing is selected) and renders a rectangle of a copy into the image that holds it. After a brush move only the part the mesh reports changed (`take_changed_bounds`) renders and repaints; a pan or zoom that keeps the level copies the pixels still in view and renders the strips that came in; hovering renders nothing. The proxy's image and the zoomed view's go stale separately, so a stroke made zoomed in is brought to the proxy when the view returns to Fit. `ui_liquify_partial_renders_match_a_full_render` compares each case with a render from nothing.
- **Overlays line up.** The transparency checkerboard (8 px squares from the layer's corner), the frame, the freeze overlay (`freeze_mask_region`), Show Mesh, Preview off (the copy's own pixels) and the unselected area (`level_selection_mask`, the proxy's sampling for any copy) all use `image_rect()`.
- **Queued moves.** A compositor that delivers every motion (Wayland) queues many moves a frame. Moves of a stroke are applied at the end of the event-loop pass (`apply_stroke_points`): of the moves one pass brought, those a dab spacing (a tenth of the brush) from the last applied point, and the newest. One move a pass, the usual case, is applied as before. A pan, a scrub or the Hand takes only the newest move of a pass (`defer_widget_drag_move`); the stroke opts out of that, since it needs its points.

## The grid

The workspace's mesh (`liquify_workspace_mesh`) is in layer pixels: a node every 3 px, at most 2049 on the longer edge (wider spacing past 6144 px), and a Smooth reach that keeps Smooth as strong as on the grid it replaced. Until #867 the workspace edited the 720 px proxy's grid, a node every 8 proxy pixels: 44 px apart on a 4000 px layer, where a brush under about 60 px fell between nodes.

Chosen by measurement (`patchy_perf_tests liquifydrag`, December 2026, an i7-12700KF, opt-dev build, 4000x3000 layer; one Warp segment of 34 px, and how many of 400 scattered 5 px dabs reach a node at all):

| Spacing | Nodes | Field | Default brush (300 px) | Largest brush (2000 px) | 5 px dab reaches a node |
| --- | --- | --- | --- | --- | --- |
| 44 px (the old grid) | 92 x 70 | 0.06 MB | under 0.01 ms | 0.06 ms | 1% |
| 8 px | 501 x 376 | 1.6 MB | 0.09 ms | 1.8 ms | 30% |
| 4 px | 1001 x 751 | 6.5 MB | 0.33 ms | 2.2 ms | 96% |
| 3 px | 1335 x 1001 | 11.5 MB | 0.59 ms | 3.9 ms | 100% |
| 2 px | 2001 x 1501 | 25.8 MB | 1.32 ms | 8.5 ms | 100% |

3 px is the widest spacing at which the smallest brush always has a node inside it (the farthest a point can be from a node is 2.1 px, the brush's radius 2.5 px); 2 px costs over twice as much, in time and in memory, for the same answer. Apply does not depend on the grid (90 to 104 ms across the table). On an M2 Ultra the same dabs take 0.10 ms and 0.34 ms at 3 px. Do not coarsen the grid without rerunning the table: `ui_liquify_small_brush_changes_a_large_layer` fails when the small brush stops working.

Smooth averages a node with its neighbors, so the same dab spreads a field less on a finer grid. `LiquifyMesh`'s `smooth_reach` makes it look that many nodes away, the far four and the near four together (the far four alone would smooth each of reach x reach interleaved grids by itself). `liquify_workspace_mesh` solves `(reach^2 + 1) * spacing^2 / 9 = old_spacing^2 / 5` for the reach. `liquify_smooth_reach_keeps_the_brush_strength_on_a_fine_grid` pins the effect: twelve dabs leave 49% of a bump on the old grid, 93% on a 2 px grid without a reach, 50% with it.

## History

A step is a `LiquifyMeshPatch`: the node values an edit replaced, in tiles of 32 by 32 nodes (9 KB each). `apply_stroke` takes a patch and fills in each tile the first time a dab reaches it; `swap_patch` exchanges a patch with the mesh, which is the undo and, called again, the redo. A stroke costs what it touched (29 KB for a short 40 px stroke on a 4000x3000 layer); Restore All and Reconstruct... are whole-field steps (`whole_patch`: 12.4 MB on that layer). The history keeps `kLiquifyHistoryLimit` steps (100) and at most `kLiquifyHistoryByteBudget` (256 MB) of node values across undo and redo, dropping the oldest undo steps first and never the newest, so layers up to about 1700 px keep 100 whole-field steps and any layer keeps 100 ordinary strokes. A press that reaches no node leaves no step.

## PSD and Smart Object behavior

Liquify is a destructive pixel edit on an editable RGB/RGBA pixel layer. The workspace always edits 8-bit pixels: a 16-bit layer is warped on an 8-bit copy and the change folds back at depth (`apply_eight_bit_edit_at_depth`, so untouched samples keep full precision), and 32-bit documents disable the command (`filter.liquify`; [high-bit-depth.md](high-bit-depth.md)). A PSD stores the resulting pixels through the normal layer channel path; no private Patchy resource or filter descriptor is added. Photoshop therefore sees the same raster result. Selection clipping, undo, palette compliance warnings, and subsequent PSD saves behave like other destructive pixel edits.

Do not synthesize Photoshop's native Liquify Smart Filter descriptor. Its descriptor and render-cache shape have not been calibrated from clean-room output. Patchy refuses Liquify on a Smart Object and asks the user to rasterize first. An imported Smart Object containing an unsupported Photoshop Liquify entry remains on the existing byte-preserved, preview-locked path. This prevents a direct or partial edit from dropping unknown native fields or replacing Photoshop's stored preview.

If native Smart Filter support is added later, first capture Photoshop-authored before/after PSDs that differ in one manual setting at a time, document the descriptor and FEid behavior in [smart-filters-native.md](smart-filters-native.md), and make the whole-stack support decision fail closed. Do not infer a descriptor from UI labels or copy Adobe specification prose.

## Patent boundary

Patchy's implementation is limited to explicit manual brush gestures over a generic displacement grid. Adobe's classic brush-warp family, including US 6,765,589, US 7,098,932, and US 7,567,263, is expired. The implementation uses independently written fixed-grid math and no Photoshop SDK code or Adobe asset.

Face-aware Liquify is deliberately excluded. US 9,646,195 remains active and claims face-landmark meshes, automatic facial feature regions, combined deformation fields, and feature-specific controls. Never add face detection, face landmarks, automatic eye/nose/mouth regions, face-specific sliders, or a UI that derives deformation controls from a detected face without a new legal review. A generic user-painted mask or manual brush is not permission to add an automatic face path behind it.

Relevant public records:

- [Adobe classic brush-warp patent family (US 7,098,932)](https://patents.google.com/patent/US7098932B2/en)
- [Adobe face-aware Liquify patent (US 9,646,195)](https://patents.google.com/patent/US9646195B1/en)
- [Adobe Liquify user documentation](https://helpx.adobe.com/photoshop/desktop/effects-filters/artistic-stylize-filters/use-liquify-to-distort-an-image.html)

## Regression coverage

- `liquify_mesh_is_deterministic_and_reconstructable`
- `liquify_freeze_mask_protects_the_deformation_field`
- `liquify_render_preserves_identity_and_scales_the_field`
- `liquify_strokes_and_render_are_pinned` (every tool, RGBA with zero and partial alpha, RGB, scaled, capped-grid and one-pixel outputs)
- `liquify_reconstruct_by_amount_respects_freeze`
- `liquify_fine_grid_gives_a_small_brush_an_effect`, `liquify_region_render_matches_the_full_render`, `liquify_patches_undo_and_redo_only_the_touched_tiles`, `liquify_freeze_mask_region_matches_freeze_strength`, `liquify_smooth_reach_keeps_the_brush_strength_on_a_fine_grid`
- Zoom and pan (#867): `ui_liquify_zoom_row_and_keys_set_the_view`, `ui_liquify_wheel_zooms_at_the_pointer_and_pans_like_the_canvas`, `ui_liquify_space_drag_pans_and_ctrl_alt_drags_zoom`, `ui_liquify_hand_drag_switches_modes_with_the_keys`, `ui_liquify_space_works_from_any_focus_but_typing`, `ui_liquify_pointer_maps_to_the_layer_when_zoomed_and_panned` (also a stroke that leaves the window), `ui_liquify_zoomed_view_shows_layer_pixels_that_match_apply` (a 100% view against Apply pixel for pixel, the level and region rendered, the checkerboard, Preview off, the freeze overlay, the mesh, an unselected area), `ui_liquify_partial_renders_match_a_full_render`, `ui_liquify_stroke_applies_queued_moves_by_dab_spacing`, `ui_liquify_small_brush_changes_a_large_layer`, `ui_liquify_history_stays_within_its_byte_budget`, `ui_liquify_zoomed_dialog_captures_in_both_schemes` (issue shots)
- `ui_liquify_undo_redo_steps_strokes_and_restore`, `ui_liquify_keys_choose_tools_and_size_without_reaching_the_main_window`, `ui_liquify_rate_and_pen_pressure`, `ui_liquify_mesh_preview_toggle_and_reconstruct_amount`, and `ui_liquify_dialog_captures_in_both_schemes` (issue shots in `test-artifacts/liquify`)
- `patchy_perf_tests liquifydrag`: dialog open, each Warp move and what the application then renders and paints for it (the pass is run and the paints counted), at Fit, 50%, 100% and 400% with the smallest, the default and the largest brush, a pan, and Apply, on 4000x3000 and 6000x4000 layers; then the proxy's per-stroke and per-render cost and the grid table above. Ceilings: frame median under 10 ms, Apply under 400 ms. October 2026 on an M2 Ultra: frames 2 to 4 ms, Apply 14 ms (4000x3000) and 20 ms (6000x4000). December 2026 (#867) there: every frame under 2 ms (default brush 0.3 ms at Fit, 0.8 ms at 100%, largest brush 1.2 to 1.9 ms, a pan 0.4 ms), Apply 12 and 20 ms. On an i7-12700KF (opt-dev, the suites' below-normal priority) before and after #867: default brush at Fit 7.8 to 1.0 ms and 6.9 to 1.2 ms, largest brush at Fit 11.9 to 8.3 ms and 8.7 to 9.1 ms, zoomed in 0.1 to 2.7 ms with the smallest and the default brush and 6 to 10.7 ms with the largest, a pan 1.1 ms, Apply 121 to 119 ms and 202 to 155 ms.
- `ui_filter_catalog_and_menu_contracts_are_stable`
- `ui_liquify_dialog_exposes_manual_tools_and_brush_controls`
- `ui_liquify_action_applies_selection_as_one_undo_step`
- `ui_liquify_fragmented_selection_preview_and_apply`
- `ui_liquify_preview_shows_transparency_checkerboard` (transparent pixels over the canvas checkerboard, the theme backdrop around the image)
- `ui_liquify_preview_selection_preserves_sample_mapping` (offset layers, clipped
  regions, downsampled proxies, and one-pixel axes compared with scalar sampling)

Keep an exact identity-render test. A zero-displacement mesh must return byte-identical pixels. Keep cancellation and monotonic progress covered independently from tool math.
