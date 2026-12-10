# Selection Brush

The Selection Brush (`CanvasTool::SelectionBrush`, command id `tools.selection_brush`, GitHub issue 801) is the fourth tool of the Lasso group: a round brush that paints a selection. The binding limits are the "Selection Brush" entry in [legal-constraints-selection.md](legal-constraints-selection.md#selection-brush); read it before changing what a stroke selects or shows. The other selection tools are in [selection-tools.md](selection-tools.md) and [lasso-tools.md](lasso-tools.md); Quick Mask, the older way to paint a selection with any paint tool, is in selection-tools.md.

## What a stroke does

- **Coverage is the stroke's own footprint.** `patchy::SelectionBrushStroke` (`src/core/selection_brush.hpp`, Qt-free) lays one capsule per pointer segment into a gray8 plane: a pixel's value is `brush_coverage` of its distance to the segment (the Brush's procedural round tip; radius is Size / 2 in whole pixels, softness is 100 minus Hardness), and the plane keeps the maximum, so overlapping segments never compound. A 1 px tip covers the pixels within half a pixel of the line. No image pixel is read anywhere in the tool: nothing snaps, grows or segments. That is the legal boundary, not a simplification.
- **The plane follows the stroke, not the canvas.** It covers a rect around what was painted and grows in steps (at least 256 px a side, or half its size), clipped to the canvas. Memory and per-segment work follow the stroke's area.
- **Press, move, release** (`canvas_widget_selection_brush.cpp`): the press captures the selection (`capture_selection_before_edit`), picks the operation and stamps one dab; each move stamps a segment; the release hands the painted rect to `combine_selection_from_mask`, which adds by maximum or subtracts by `selection * (255 - stroke) / 255` (the soft-selection combine every selection tool uses; it combines only the stroke's rect, so a release costs the same on a large image: [selection-tools-regions.md](selection-tools-regions.md#large-selections-a-commit-costs-the-change-not-the-canvas)), records one selection history entry named "Selection Brush" and drops the stroke. The selection itself changes only on release. Esc during a stroke drops it; so does losing focus.
- **Add and Subtract only.** The tool is the eleventh selection tool (`selection_tool_index` 10; its stored mode starts on Add), so it has the group's options-bar buttons, cursor badge, key filter and Ctrl+drag temporary Move ([selection-tools.md](selection-tools.md)). The press reads its own event's modifiers through `selection_operation`: Shift adds, the subtract key (Alt; Ctrl in the GIMP-style tool modifiers) subtracts, anything else is the stored mode, and every result other than Subtract is Add. With nothing selected the keys leave the stored mode, as on the other selection tools: there is nothing to subtract from.
- **Works without a layer and at every depth.** A stroke touches only the selection, so it needs no active layer and behaves the same on 8, 16 and 32-bit documents. Quick Mask and a Smart Filter mask refuse it like the other selection tools.

## Overlay

While a stroke is drawn, its footprint shows as a tint: `selection_brush_overlay_image_`, an ARGB copy of the coverage plane in the overlay color at coverage times the overlay opacity. Each segment repaints only its own box of that image and updates only that part of the widget; `draw_selection_brush_overlay` draws the cached image inside the document's clip and view transform, so a repaint costs a blit, never a pass over the layer or the selection. The marching ants of the selection before the stroke stay as they are during the stroke; on release the tint goes and the outline shows the new selection. The color and opacity are the user's (default: Quick Mask's red at 50%), never chrome.

## Options and keys

| Control (object name) | Key under `tools/` | Notes |
|---|---|---|
| Add to Selection, Subtract from Selection (`selectionAddModeAction`, `selectionSubtractModeAction`) | none (session) | The shared selection mode buttons; New and Intersect are not listed for this tool |
| Size (`selectionBrushSizeSpin`, `selectionBrushSizeSlider`) | `selectionBrushSize` | 1 to 1024 px, default 40. Its own value, not the Brush's |
| Hardness (`selectionBrushHardnessSpin`) | `selectionBrushHardness` | 0 to 100%, default 100. Lower values fade the edge, so it is partly selected |
| Overlay color and opacity (`selectionBrushOverlayColorButton`, `selectionBrushOverlayOpacitySpin`) | `selectionBrushOverlayColor` ("#rrggbb"), `selectionBrushOverlayOpacity` | Applied to every open canvas (`apply_selection_brush_overlay`) |

- `[` and `]` step Size and Shift+`[` / Shift+`]` step Hardness by quarters, through the same commands the brushes use (`brush.smaller`, `brush.larger`, `brush.softer`, `brush.harder`). Alt+right-drag sets Size (horizontal) and Hardness (vertical) with the brushes' readout.
- The cursor is a circle of the tool's Size with a plus or minus badge, and a dashed inner ring where full coverage ends when Hardness is under 100. Past the OS cursor size it becomes the canvas outline the brushes use (`tool_has_own_brush_outline`).
- The tool has no key of its own: Shift+L reaches it through the Lasso group's cycle, and Keyboard Shortcuts can bind `tools.selection_brush`.
- Digit keys set the selected layers' opacity (the tool has no opacity of its own).
- It is not one of the tools a filter dialog leaves live ([selection-tools.md](selection-tools.md#selection-edits-under-a-filter-dialog)).

## Queued moves

A stroke builds a path from its points, so it follows the every-point rule of [interactive-previews-drag-coalescing.md](interactive-previews-drag-coalescing.md#rule-for-new-drags): `coalescing_retouch_stroke` names `selection_brushing_`, recorded moves reach the stroke as folded positions (`coalesced_stroke_positions`), and the selection equals the one the same moves make sent one by one.

## Tests

- Core (`tests/core/selection_brush_tests.cpp`): `selection_brush_hard_tip_covers_exactly_its_disc`, `selection_brush_hardness_fades_the_edge`, `selection_brush_segment_is_a_capsule_and_overlaps_do_not_compound`, `selection_brush_one_pixel_tip_draws_a_connected_line`, `selection_brush_plane_follows_the_stroke_and_clips_to_the_canvas`, `selection_brush_size_and_hardness_are_clamped`.
- UI (`tests/ui/selection_brush_tests.cpp`): `ui_selection_brush_is_in_the_lasso_flyout`, `ui_selection_brush_options_bar_drives_the_tool`, `ui_selection_brush_adds_and_subtracts_one_undo_step_per_stroke` (Alt, Shift, Esc, empty subtract), `ui_selection_brush_soft_edge_selects_partly_at_every_depth`, `ui_selection_brush_shows_overlay_while_painting`, `ui_selection_brush_stroke_coalesces_queued_moves_and_keeps_its_path`, `ui_selection_brush_options_persist_across_windows`, `ui_selection_brush_alt_right_drag_sets_size_and_hardness`.
