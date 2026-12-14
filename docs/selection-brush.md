# Selection Brush

The Selection Brush (`CanvasTool::SelectionBrush`, command id `tools.selection_brush`, GitHub issue 801) is the fourth tool of the Lasso group: a round brush that paints a selection. The binding limits are the "Selection Brush" entry in [legal-constraints-selection.md](legal-constraints-selection.md#selection-brush); read it before changing what a stroke selects or shows. The other selection tools are in [selection-tools.md](selection-tools.md) and [lasso-tools.md](lasso-tools.md); Quick Mask, the older way to paint a selection with any paint tool, is in selection-tools.md.

## What a stroke does

- **Coverage is the stroke's own footprint.** `patchy::SelectionBrushStroke` (`src/core/selection_brush.hpp`, Qt-free) lays one capsule per pointer segment into a gray8 plane: a pixel's value is `brush_coverage` of its distance to the segment (the Brush's procedural round tip; radius is Size / 2 in whole pixels, softness is 100 minus Hardness), scaled by brush opacity (100% by default), and the plane keeps the maximum, so overlapping segments never compound. A 1 px tip covers the pixels within half a pixel of the line. No image pixel is read anywhere in the tool: nothing snaps, grows or segments. That is the legal boundary, not a simplification.
- **The plane follows the stroke, not the canvas.** It covers a rect around what was painted and grows in steps (at least 256 px a side, or half its size), clipped to the canvas. Memory and per-segment work follow the stroke's area.
- **Press, move, release** (`canvas_widget_selection_brush.cpp`): the press moves the brush circle to the press point and captures the selection (`capture_selection_before_edit`), picks the operation and stamps one dab; each move stamps a segment; the release hands the painted rect to `combine_selection_from_mask`, which adds by maximum or subtracts by `selection * (255 - stroke) / 255` (the soft-selection combine every selection tool uses; it combines only the stroke's rect, so a release costs the same on a large image: [selection-tools-regions.md](selection-tools-regions.md#large-selections-a-commit-costs-the-change-not-the-canvas)), records one selection history entry named "Selection Brush" and drops the stroke. The selection itself changes only on release. Esc during a stroke drops it; so does losing focus.
- **A press shows hidden edges again** (local-082). Ctrl+H (View > Extras) hides the tint and the ants, and a stroke painted then would show nothing at all, so the press sets `selection_edges_visible_` as a press of the marquees, the lassos, Quick Select and the Magic Wand does. Extras itself stays off and the next Ctrl+H hides the edges again ([view-navigation.md](view-navigation.md#extras-view--extras-ctrlh)); View > Show > Selection Edges unticked keeps them hidden.
- **Add and Subtract only.** The tool is the eleventh selection tool (`selection_tool_index` 10; its stored mode starts on Add), so it has the group's options-bar buttons, cursor badge, key filter and Ctrl+drag temporary Move ([selection-tools.md](selection-tools.md)). The press reads its own event's modifiers through `selection_operation`: Shift adds, the subtract key (Alt; Ctrl in the GIMP-style tool modifiers) subtracts, anything else is the stored mode, and every result other than Subtract is Add. With nothing selected the keys leave the stored mode, as on the other selection tools: there is nothing to subtract from.
- **Works without a layer and at every depth.** A stroke touches only the selection, so it needs no active layer and behaves the same on 8, 16 and 32-bit documents. Quick Mask and a Smart Filter mask refuse it like the other selection tools.

## Overlay

Selecting the tool tints the whole committed selection and draws its marching ants over the tint (GitHub issue 823: the tint alone read as "no selection"). The tint tracks the result of each Add or Subtract stroke as it is painted and stays in place at release. Partial selection coverage scales the tint, including feathered edges and existing selections. The ants are the ones every selection tool draws ([selection-tools-regions.md](selection-tools-regions.md)), and they follow the stroke while it is painted (GitHub issue 834 follow-up). Both views respect selection visibility, and the overlay at 0% leaves the ants alone.

- **Live ants are traced off the paint path.** A retrace costs 5 to 18 ms on a 20 Mpx selection, as much as the rest of a frame, so neither a move nor a paint traces. Each marching-ants tick (120 ms) during a stroke runs `schedule_selection_brush_live_outline`: the GUI thread copies the plane over the rect the stroke changed since the last job, and a worker (`run_tracked_background_worker`) combines it with the committed selection as the commit will (`combine_selection_alpha`; on an empty selection the stroke itself), takes the pixels at least half selected (the ants' `selection_display_region_` rule), puts them in place of that rect in the live region and traces it for the view exactly as `ensure_selection_outline_screen_path` would. One job runs at a time, so the ants lag the pointer by at most a tick plus a trace; the paint draws the last result, mapped through the view change if the view moved since. Until the first result lands they stay on the committed selection. The live region equals the outline the release commits (`ui_selection_brush_ants_follow_the_stroke_while_painting`).
- **The release traces on a worker too** (`trace_selection_outline_in_background`). Its first repaint keeps the ants that were on screen (the live ones, else the committed selection's) and the result goes into the outline caches when it lands, as if the paint had traced it. Any outline invalidation or shift before then (`selection_outline_generation_`) drops the job and the paint traces as before. The reference (`set_selection_fast_paths_for_testing(false)`) still traces in the paint.

The canvas caches the tint in 128 px tiles of "tile space" (`selection_brush_overlay_scale`): document pixels from 100% up, screen pixels below it, where a tile pixel is the mean of its block of document pixels and the tiles are copied to the screen unscaled (a turned view draws them through its transform). A repaint blits visible tiles and builds missing ones from document selection coverage, combined with the active stroke where they overlap, by the same combine a commit uses. Each move patches, in the tiles the cache holds, only the spans the stamp raised (`SelectionBrushStroke::changed_spans`, `patch_selection_brush_tiles`) and repaints that rect. The release keeps the tiles: they were drawn by the combine the commit uses, so they already show the result and its repaint rebuilds nothing (the reference drops and rebuilds them). Cancellation drops the stroke's tiles; the next paint reads them from the committed selection. Other selection edits, tint changes and a new zoom below 100% invalidate the cache.

## Speed with a large tip

The report of issue 823 (a 5001 x 4000 photo at 21%, Size 763, Hardness 88%) trailed the pointer: every move walked the capsule's whole box pixel by pixel, dropped the about 56 document-resolution tiles under it, rebuilt them at the next paint and drew them scaled. What keeps a move cheap now:

- **The stamp fills runs.** Along a row the coverage falls on both sides of the column nearest the segment, so `stamp` finds the ends of the full run and of the covered run by binary search over the same per-pixel coverage, fills the full run and computes only the fading bands, skipping pixels the stroke already covered as far. A segment that starts where the last one ended (on whole pixels, the last one at most 1024 px long) also skips the pixels nearest its own start: the last stamp laid the whole tip there. `stamp_reference` is the pixel-by-pixel walk it must match byte for byte.
- **A soft tip reads its fading band from a table** (local-082: Hardness 25% cost 8 ms a move where 100% cost half a millisecond, every pixel of the band paying a division, a square root and the smoothstep). On whole pixels, which is what the canvas sends, a pixel nearest an end of the segment lies a whole squared distance from it, and the reference computes exactly that number there (its `along` is 0 or 1). `tip_value_table` holds `TipShape::value` for every whole squared distance up to the radius squared, filled by that function, so a lookup is its result. The half ring ahead of the segment's end, most of a soft band, is lookups; only the pixels beside the segment itself keep the per-pixel math. The last table is kept for the next stroke (at most 262,145 bytes, for the 1024 px tip). A segment with a fractional end or one past 16,777,216 px takes the old path.
- **A move redraws what it changed.** The stamp reports the spans it raised; the tiles are patched in place and no tile is built twice during a stroke.
- **Tiles are in screen pixels below 100%.** A repaint of the whole canvas (every marching-ants tick) copies them, whatever the document's size.

`CanvasWidget::set_selection_fast_paths_for_testing(false)` runs the reference: `stamp_reference`, document-resolution tiles at every zoom, every tile under a move's box rebuilt. `patchy_perf_tests selectionbrushlag` replays the report (`PATCHY_PERF_SELECTION_REFERENCE=1` for the reference in the same session, `PATCHY_PERF_SAMPLER=1` for a profile). Timings on a 6-core i7-8700K, medians per pointer move (fast drag of 30 screen pixels a move / slow drag of 4), reference against fast in one session:

| Per move | Reference | Fast |
| --- | --- | --- |
| The move (stamp, tiles dropped or patched) | 2.5 / 3.5 ms | 1.8 / 2.6 ms |
| Repaint of what it changed | 8.5 / 6.2 ms | 0.6 / 0.5 ms |
| Both (worst frame) | 11.5 / 9.7 ms (25 ms) | 2.5 / 3.1 ms (9 ms) |
| Repaint of the whole canvas, as on a marching-ants tick | 6.1 to 8.5 ms | 3.5 to 4.2 ms |

The same scenario with `PATCHY_PERF_SELECTION_HARDNESS=25` (`PATCHY_PERF_SELECTION_BRUSH_SIZE` sets the tip), the same machine, the move alone (fast / slow drag), before and after the table:

| Hardness | Before | After |
| --- | --- | --- |
| 25% | 7.9 / 7.1 ms (worst 15 ms) | 3.7 / 1.9 ms (worst 10 ms) |
| 100% | 0.5 / 0.6 ms | 0.5 / 0.5 ms |

What a move still costs at a soft setting is the band beside the segment itself, which grows with the length of the step, and the tint patch of the larger area a soft tip raises.

### Stroke start and release (GitHub issue 834 follow-up)

"The brush still jumps when you start the new one": the press itself was never the cost (the plane is a rect around the first dab, about 1.6 Mpx for the 763 px tip, so a press takes 1 to 2.5 ms). A press right after a release waited for the release: its commit and a first repaint that retraced the ants and rebuilt the stroke's tint tiles from the commit. That repaint now draws the kept tiles and the ants that were on screen, and the trace runs on a worker (Overlay). `selectionbrushlag` times the press, its repaint and the first move of each stroke, and two strokes pressed right after a release before the event loop painted it (`add_after_release`, `subtract_after_release`). MAPPY (i7-12700KF), one session each, before and after:

| | Before | After |
| --- | --- | --- |
| Press (handler) | 1.0 to 2.4 ms | 1.0 to 2.6 ms |
| Release's first repaint | 26 to 47 ms | 6.5 to 8.4 ms |
| Release to the next stroke's first dab on screen | 62 to 64 ms | 35 to 37 ms |
| Move median (frame median), live ants included after | 1.1 to 2.0 ms (1.7 to 3.1 ms) | 1.1 to 2.1 ms (1.6 to 3.2 ms) |

What a quick release-and-press still waits for is the commit (13 to 28 ms here): `combine_selection_from_mask` rebuilds the selection's regions and partial-alpha test over the bounds of the whole selection, so it grows with the selection, not the stroke. The scenario's press repaint (6 to 10 ms) also carries the brush circle's jump from the last stroke's end to the new press, which a real pointer's hover moves would already have drawn. The scenario's last phases move the painted selection with the Move tool: [free-transform-targets.md](free-transform-targets.md#transforming-the-selected-pixels-github-issue-399).

## Options and keys

| Control (object name) | Key under `tools/` | Notes |
|---|---|---|
| Add to Selection, Subtract from Selection (`selectionAddModeAction`, `selectionSubtractModeAction`) | none (session) | The shared selection mode buttons; New and Intersect are not listed for this tool |
| Size (`selectionBrushSizeSpin`, `selectionBrushSizeSlider`) | `selectionBrushSize` | 1 to 1024 px, default 40. Its own value, not the Brush's |
| Hardness (`selectionBrushHardnessSpin`) | `selectionBrushHardness` | 0 to 100%, default 100. Lower values fade the edge, so it is partly selected |
| Opacity (`selectionBrushOpacitySpin`) | `selectionBrushOpacity` | Selection strength per stroke, 0 to 100%, default 100. Overlapping segments in one stroke keep their maximum |
| Overlay color and opacity (`selectionBrushOverlayColorButton`, `selectionBrushOverlayOpacitySpin`) | `selectionBrushOverlayColor` ("#rrggbb"), `selectionBrushOverlayOpacity` | Applied to every open canvas (`apply_selection_brush_overlay`) |

- `[` and `]` step Size and Shift+`[` / Shift+`]` step Hardness by quarters, through the same commands the brushes use (`brush.smaller`, `brush.larger`, `brush.softer`, `brush.harder`). Alt+right-drag sets Size (horizontal) and Hardness (vertical) with the brushes' readout.
- The cursor is a circle of the tool's Size with a plus or minus badge, and a dashed inner ring where full coverage ends when Hardness is under 100. Past the OS cursor size it becomes the canvas outline the brushes use (`tool_has_own_brush_outline`).
- The tool has no key of its own: Shift+L reaches it through the Lasso group's cycle, and Keyboard Shortcuts can bind `tools.selection_brush`.
- Digit keys set the selected layers' opacity.
- It is not one of the tools a filter dialog leaves live ([selection-tools.md](selection-tools.md#selection-edits-under-a-filter-dialog)).

## Queued moves

A stroke builds a path from its points, so it follows the every-point rule of [interactive-previews-drag-coalescing.md](interactive-previews-drag-coalescing.md#rule-for-new-drags): `coalescing_retouch_stroke` names `selection_brushing_`, recorded moves reach the stroke as folded positions (`coalesced_stroke_positions`), and the selection equals the one the same moves make sent one by one.

## Tests

- Core (`tests/core/selection_brush_tests.cpp`): `selection_brush_hard_tip_covers_exactly_its_disc`, `selection_brush_hardness_fades_the_edge`, `selection_brush_segment_is_a_capsule_and_overlaps_do_not_compound`, `selection_brush_one_pixel_tip_draws_a_connected_line`, `selection_brush_plane_follows_the_stroke_and_clips_to_the_canvas`, `selection_brush_size_and_hardness_are_clamped`, `selection_brush_stamp_matches_reference` (random strokes through both stamps, and the changed spans), `selection_brush_large_soft_tips_match_reference` (tips of 299 to 1024 px at Hardness 0 to 100 on whole pixels, the table's path, against the reference after every segment).
- UI (`tests/ui/selection_brush_tests.cpp`): `ui_selection_brush_is_in_the_lasso_flyout`, `ui_selection_brush_options_bar_drives_the_tool`, `ui_selection_brush_adds_and_subtracts_one_undo_step_per_stroke` (Alt, Shift, Esc, empty subtract), `ui_selection_brush_soft_edge_selects_partly_at_every_depth`, `ui_selection_brush_shows_overlay_while_painting`, `ui_selection_brush_stroke_coalesces_queued_moves_and_keeps_its_path`, `ui_selection_brush_options_persist_across_windows`, `ui_selection_brush_alt_right_drag_sets_size_and_hardness`.
- UI coverage also includes `ui_selection_brush_path_through_release` at fit and 100%, `ui_selection_brush_strength_and_visibility`, and `ui_selection_brush_large_photo_preview` on the local 8000 x 6000 fixture.
- local-082: `ui_selection_brush_press_shows_hidden_selection_edges` (Ctrl+H, then an Add and a Subtract press; Extras stays off; View > Show > Selection Edges unticked stays hidden) and `ui_selection_brush_soft_strokes_and_move_match_reference` (tests/ui/selection_mask_ops_tests.cpp: 300 px strokes at 25% and 100% on two windows, one on the reference stamp, then a Move drag of the selection).
- Issue 834 follow-up: `ui_selection_brush_ants_follow_the_stroke_while_painting` (the report's setup: the press's plane holds the first dab and is under an eighth of the canvas; live ants on an Add, a Subtract and an Add at 100%, with no committed-outline trace on the paint path; the live region equals the committed outline; the release keeps the live ants until its worker trace lands; kept tint tiles equal rebuilt ones).
- Issue 823: `ui_selection_brush_shows_marching_ants_with_the_tint` (the report's setup: ants when the tool is picked, on the committed selection during a stroke with the ants timer stopped, on the result after an Add and a Subtract release, hidden with Extras) and `ui_selection_brush_moves_patch_the_tint_instead_of_rebuilding_it` (no tile built twice during a stroke; patched tiles equal rebuilt ones at 25%, 100%, 300% and on a turned view).
