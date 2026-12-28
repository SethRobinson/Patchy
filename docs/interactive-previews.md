# Interactive drag previews: Move proxy/base machinery

[performance.md](performance.md) owns the universal rules; the stress harness is in [stress-test.md](stress-test.md). Read this before changing the Move tool's drag previews or the preview-scaled document; the free-transform drag preview is in [free-transform-preview.md](free-transform-preview.md).

Related documents:

- [interactive-previews-drag-coalescing.md](interactive-previews-drag-coalescing.md): drag move coalescing on Wayland, the drags it covers, tests and live timings.
- [interactive-previews-dialog-sliders.md](interactive-previews-dialog-sliders.md): slider drags in preview dialogs on large images (GitHub #601), region preview refreshes, worker-built display mips.

## Visibility render waits

`set_layer_visibility` updates the flags and rows immediately, then calls
`layer_visibility_changed`. The canvas patches visibility in its scaled scene,
invalidates the stationary Move backdrop, and queues a full snapshot refresh.
Same-turn edits coalesce before snapshotting; there is one active refresh and
one latest pending state. Completion checks its generation. Paint holds the
previous image, while the dirty flag forces exact-pixel readers to refresh.
Other edits cancel the hold and retain full invalidation, so a partial patch
cannot leave stale pixels from an unfinished visibility refresh.

Folder visibility still rebuilds rows to preserve all inherited control states;
the persistent viewport owns the sweep's grab. The native-window eye-sweep
regression injects slow rendering, crosses expanded/collapsed folders, releases
outside the list, and compares the settled canvas with a full refresh.
Do not remove `ExcludeUserInputEvents` from synchronous processing waits:
those workers read the live Document and must retain their reentrancy guards.

## Blend mode steps

Layer blend changes take the same snapshot refresh when they come as steps: the closed
combo's arrows, Home/End, Page Up/Down and wheel, and Next/Previous Blend Mode
(Shift+Plus/Minus, #476) move the combo through `step_blend_mode_combo_to`, and
`set_active_layer_blend` sees `blend_mode_combo_stepping` and calls
`document_changed_async_preview` instead of re-rendering the layer's area on the GUI
thread. A press costs a few milliseconds; a quick run renders the mode it lands on (at most
one render in flight plus one pending). A choice from the open list (after its own async
hover preview, #367) still renders at once. Pinned by
`ui_layer_blend_mode_fast_steps_render_only_the_landing_mode` (2400x1600: 1 to 6 ms a
press on a 12th-gen i7).

## Move-drag proxy preview

Heavy Move-tool drags latch onto a translated-snapshot proxy (canvas_widget_move.cpp / canvas_widget_events.cpp):

- The gate `moving_layers_should_use_outline_preview` measures WORK, not extent: the sum of every moving layer's canvas-clipped effect rect (averaged over the old and new deltas), against compile-time area thresholds (lower for styled layers). A dragged folder of overlapping stacked copies costs one composite per member per preview patch, so the per-layer sum predicts the frame cost while a bounding box stays tiny. For disjoint layers the sum never exceeds the bounding-box area, so the stress contract calibration holds.
- Folder styles count: `MovingLayer.expensive_style` includes every ancestor whose `group_style_renders`, and `MovingLayer.ancestor_effect_padding` SUMS the styled ancestors' `layer_style_effect_padding` per nesting level (mirroring the compositor's nested outsets; core's `layer_effect_padding` maxes and must not be used for this). The padding feeds `moving_layer_effect_rect`, which sizes the gate metric, the live preview patches, the base-cache hole, and the release patch region, so a styled folder's shadow spill is repainted on commit.
- On latch (sticky per drag, counted once in `move_proxy_previews`): build the base cache (moving layers hidden via render overrides; `ensure_move_base_cache` never toggles `set_visible`, which bumps revisions and cold-invalidates the style-mask/alpha-bounds caches) plus a one-time snapshot of ONLY the moving subtree (`ensure_move_proxy_image`): non-moving non-adjustment leaves are hidden, so intra-set blending, clip runs, styled ancestor folders, and adjustment layers bake in. Snapshots above `kMoveProxyMaxPixels` downscale by sqrt like the transform proxy; above `kMoveProxyLastResortSnapshotArea` the drag keeps the dashed outline (counted in `move_outline_previews`). Per frame the paint is base + one translated blit.
- Off-canvas content: the compositor clips renders to the canvas, so a set hanging off it snapshots shifted onto the canvas through bounds overrides (`move_proxy_snapshot_shift`, whole 2^level blocks, both the synchronous and worker builds) and `move_proxy_document_rect_` maps back; only a set larger than the canvas stays clipped. The dashed outline also draws on the pasteboard, so `moving_layers_outline_dirty_rect` is the one drag repaint NOT clipped to the canvas (release repaints it too). Pinned by `ui_move_proxy_snapshots_offcanvas_layer_content` and `ui_move_outline_repaints_on_pasteboard`.
- Approximations until release (same contract as the transform proxy): blend modes against the real backdrop read as Normal, deep-zoom (>= 6x) blits skip the deep-zoom raster and its pixel grid. Group effect geometry is exact for pure translation (effects derive from the silhouette, which translates rigidly). Mouse release schedules accurate patches when a hold or cold-preparation request exists; other expensive releases use `force_processing_wait`.
- Time escape hatch: the area gate only prices the MOVING layers, so a cheap layer dragged across an expensive styled stack stays live no matter how slow it is. A live preview frame slower than `live_preview_frame_latch_ms()` (canvas_widget_shared.cpp; env `PATCHY_MOVE_LIVE_LATCH_MS`, where 0 latches after any live frame, is the test hook) latches the proxy on the next move. The latch PERSISTS across drags of the same moving set at the same composite level (`move_live_latch_key`, mirroring the transform session latch), so a re-drag proxies from its first frame; document/tool/lock changes or a key mismatch at press re-price. Machine-dependent by design; the stress contract steps stay well under the threshold on the reference machine.
- A move drag never synchronously recomposites a dirty render cache: the drag path has no `ensure_render_cache` call. The base build is self-sufficient (scaled document at level >= 1; at level 0 a dirty cache takes one banded whole-canvas hidden-layer render), and the post-release async refresh owns full invalidations.
- Retention across drags: the base cache and proxy snapshot survive a commit on the precommit-patch and zero-delta release routes, keyed by the sorted moving ids + build composite level (`move_preview_cache_reuses` counts one reuse per press). The base excludes the moving set so its translation cannot invalidate it; the proxy rect translates by the committed delta (losing mip-grid alignment, the same AA-phase approximation every mid-drag blit has), and a snapshot still canvas-clipped after the shift is dropped instead. Every external change funnels through `invalidate_retained_move_caches` - document_changed_impl plus the bypassing overloads (`document_changed()`, `document_changed_async_preview`, `force_refresh`, the mask/channel edit branches), which drop the preview-scaled document except for visibility-only updates - and a change landing mid-drag defers the clear to release (no retention that drag).
- Release-commit integrity: the commit captures `commit_delta`, the moving set, and the committed ids into locals at release entry and reads only those through patch render, layer mutation, and retention. Canvas input handlers drop user input while `processing_render_wait_active_` (releases are parked in `deferred_wait_release_` and replayed after the outermost wait unwinds so open gestures still end), and ShortcutOverride is accepted, because the wasm nested waits deliver DOM input synchronously (see wasm.md). The precommit-patch route also marks an in-flight async render-cache refresh pending (its snapshot predates the commit; the completion re-snapshots instead of installing stale pre-move pixels), and `patch_render_cache_patches` fails closed: one invalid patch rejects the whole set so the release falls back to `document_changed_effect_bounds`. Pinned by `ui_move_commit_ignores_reentrant_input_during_processing_wait` plus the pinball fixture test's force-refresh pixel comparison.
- Latch hitch bounded by banded renders: the base-hole and snapshot renders go through `qimage_from_document_rect_with_hidden_layers_banded` (image_document_io.cpp), horizontal bands across workers. PREVIEW-ONLY: band-windowed style blurs can differ ~1-2/255 from the unbanded render near styled layers; commit and render-cache patch paths never consume banded output.

Large/deep documents use `should_prepare_move_preview_async`, sharing the
full-refresh size/layer thresholds. A cold Move starts one snapshot worker and
draws a moving outline immediately with the animated, nonblocking
"Rendering preview..." canvas badge. Its animation continues while the pointer
is stationary; the badge disappears on completion, release or cancellation,
even if an abandoned worker is still finishing. Other preview operations retain
their delayed badge. The worker builds the scaled scene, hidden
backdrop and proxy; completion checks cancellation, gesture generation, moving
IDs and preview level, then paints at the current delta. A superseding request
waits for the existing worker; cancellation is checked between preparation
stages. Small documents and single-threaded wasm retain synchronous preparation.
Release before readiness still commits geometry and queues accurate patches,
holding the prior canvas until they land. Approximate pixels never enter the
accurate render cache. `render_settled()` includes preview work;
`manylayers` reports first-frame, preview-ready and final-settle times separately.
`PATCHY_PERF_VERIFY_FINAL=1` additionally compares the settled canvas with a
fresh full render after timing.

A drag released before its worker finishes keeps the worker (`MovePreviewAdoption`). The
release records the worker's generation and what it committed instead of cancelling, on the
routes that retain caches (deferred, precommit patch, zero delta) while the worker still
serves that selection and level (`move_preview_worker_serves`). The completion then installs
the base and the proxy, its rect moved by the committed deltas, as the selection's retained
caches (`move_preview_adoptions`), or as the preview of a further drag of the same selection
that is already under way; a scaled document from before those releases is refitted
(`retarget_preview_scaled_for_committed_move`) or left to the canvas's own copy.
`cancel_move_preview` drops the record, so everything that invalidates retained caches (any
other document change, a press on another selection, a zoom level change) still discards the
result. A canvas-clipped proxy is not kept, as after a commit. Without the adoption a drag shorter
than the preparation (0.9 to 1.2 s on the 4000x2781 pinball poster, i9-14900HX) throws it
away and never leaves the dashed outline; with it the second and later drags of a layer
start on the proxy. A worker also
finishes its scaled-surface build when cancelled and publishes that `PreviewScaleCache`
(guarded by `preview_scale_cache_epoch_`, bumped when the document is replaced), about half
of a cold preparation that the next drag of any layer reuses. Pinned by
`ui_move_short_drag_keeps_its_background_preview_for_the_next_drag`; `patchy_perf_tests
movesweep` (`PATCHY_PERF_MANYLAYERS_PSD`, `PATCHY_PERF_SWEEP_LAYERS`) repeats short and held
drags over a document's top layers and prints, per drag, the first move, the time to the
preview and whether the press reused or adopted one. Still slow there: the first drag of
each layer shows the outline for 0.35 to 1.2 s while its backdrop renders, and below the
background threshold (the 1200x849 poster) that first build runs in the move handler, 0.3 to
0.7 s once per layer.

Idle focus loss preserves completed base/proxy images and the slow-frame latch;
focus loss during a gesture still cancels it. Visibility patches the scaled
scene in place. Other invalidations drop the scene but preserve reusable
surface mip buffers. A clipped proxy rebuilds on the next drag. Tool, document, selection and zoom boundaries still validate or
discard the retained images.

Artboards (docs/artboards.md, "Fast paths"): the proxy snapshot unclips the moving layers' artboards and paint clips the blit to the artboard the content lands in; the live patches render from the re-nested copy auto-nesting will produce.

## Masks carried by a folder

The bounds overrides place the moving leaves' pixels and raster masks. The masks a folder carries ([move-tool.md](move-tool.md#masks-that-move)) and the leaves' linked vector masks have no override, so previews render a copy of the document (full or preview-scaled) with those masks already at the drag's delta: `moved_masks_source` keeps one copy per base document, level and delta, and `place_moved_layer_masks` computes a scaled mask's position from the full-res layer, as the commit's refit does. The copy shares its pixel buffers; a clipped vector mask is baked again in it. `move_mask_preview_document_` is dropped with the other move preview sources (`reset_move_preview_sources`).

A folder's mask can also cover content that stays (an adjustment's reach, a position-locked layer in the folder). The base image holds that content under the mask's old place, so a commit that moves such a mask drops the retained base (`base_content_moved`), and a proxy drag shows it, and anything seen through a mask that does not move, only roughly until release (`moving_layers_pass_still_mask`). Live patches are exact.

## Drag move coalescing

Wayland delivers every pointer motion uncompressed (X11, Windows and macOS merge them), so a drag that does real work per move queued seconds of moves on Linux. `defer_coalesced_drag_move` (canvas_widget_events.cpp) applies only the newest move of each event-loop pass, for every canvas tool, from a mouse or a pen (a drag that builds a path keeps every point); presses, releases and keys apply the recorded move first. Every new drag follows [the rule](interactive-previews-drag-coalescing.md#rule-for-new-drags); the drags covered, the audit, tests and Wayland timings: [interactive-previews-drag-coalescing.md](interactive-previews-drag-coalescing.md).

## Deferred Move commit

A Move release defers its accurate full-res patches (vacated plus destination region) instead of rendering them under the processing overlay (`render_document_patches_with_processing`) whenever that render would wait (`force_processing_wait` or `dirty_region_should_use_processing_wait`) and a preview frame can be held (`can_hold_move_commit_preview`: a base cache plus either the proxy or live patches rendered at the release delta; never on single-threaded wasm. A canvas-clipped proxy still holds: its gap beats the freeze):

- The layer bounds and metadata change at once and the history entry is pushed as before; the panel and host are notified immediately.
- `arm_move_commit_hold` copies the base (possibly mip-sized) plus the proxy at its committed rect, or the live patches; `paintEvent` draws that hold instead of the render cache while `move_commit_job_` is pending (the transform hold's rules). Past the standard overlay delay the "Processing..." badge shows over the hold (`background_refresh_overlay_visible`; also during a same-size async full refresh, as after Undo). A repaint marks that refresh pending only if an invalidation bumped the generation since its snapshot (`async_render_cache_in_flight_generation_`); the badge's own repaints must not, or a refresh slower than the badge delay restarts at every completion forever (`ui_background_refresh_lands_while_processing_badge_animates`).
- `start_move_commit_job` snapshots the document (COW) and renders the accurate patches on a tracked worker; the queued completion (`finish_move_commit_job`) patches the render cache if its generation still matches, otherwise it does nothing. The cache is stale inside the job region but NEVER dirty meanwhile, so no full refresh races the job.
- Exact-pixel readers wait: the Magic Wand / Quick Select / Magnetic Lasso source captures, the curves clipping preview, `rebuild_transform_base_cache`, and the level-0 `ensure_move_base_cache` call `wait_for_move_commit_job` (the processing-overlay wait) before reading the cache. Paint never waits, and `ensure_render_cache` itself does not either (`QWidget::paintingActive()` is false inside `paintEvent` here, so a guard there would block every repaint on the job). `render_settled()` is false while a job is pending, so test settle loops cover it.
- Any other document change cancels the job: `document_changed_impl` folds the job region into a partial invalidation first; the full-invalidation entry points (`document_changed`, `document_changed_async_preview`, `force_refresh`, `active_edit_target_changed_impl`, `set_document_internal`) just cancel, since they refresh everything. A further Move commit replaces the pending request over the union of all unlanded regions from the newer snapshot.
- Arrow-key nudges defer the same way without a hold ([move-tool.md](move-tool.md#arrow-key-nudges)): the cache shows the layers where the last landed render put them. A held key replaces the request faster than a render finishes, so a nudge's request does not cancel the render in flight and its completion lands even though it is superseded (`MoveCommitJob::lands_superseded`, counted in `move_intermediate_patches`). That is sound only while nothing but further nudges touched the document: `chain_start` is the generation of the first job since the last cancel, and a completion from before it never lands. A hold left by a Move release keeps covering the cache, so those frames wait for the final one.
- Diagnostics: `move_deferred_commits` counts deferred releases and nudges; a landed job counts as a `move_precommit_patches` patch. `PATCHY_RENDER_TRACE=1` prints `deferred=1` on the release line; `manylayers` (below) times it end to end.
- Tests: `ui_move_release_defers_accurate_patches_behind_a_hold`, `ui_move_deferred_commit_yields_to_undo`, `ui_move_deferred_commit_serves_exact_pixels_to_readers`, `ui_move_second_drag_while_commit_pending_merges_jobs`, `ui_move_deferred_commit_shows_processing_badge_after_delay` (all on `DeferredMoveScene`: proxy latched via `PATCHY_MOVE_LIVE_LATCH_MS=0`, worker slowed by `PATCHY_PROCESSING_RENDER_TEST_DELAY_MS`). The reentrancy test keeps the synchronous route on purpose (its release delta differs from the last live patch, so no hold exists).

`MoveCommitWorker` bounds accurate Move work to one running render plus one
replaceable pending request per canvas. Requests accumulate all unlanded dirty
regions and carry the latest immutable snapshot. Supersession cancels at region
boundaries; an active region finishes safely. Replaced pending promises resolve
without rendering. The worker drains the queue itself, so exact-pixel readers
can wait without needing UI completion delivery to launch the latest work.
Readers recheck for a replaced job after each wait. Generation checks still
reject obsolete results. Rapid-commit and Undo regressions compare final pixels
against independent full refreshes.

## Display-resolution move previews

`PreviewScaleCache` retains one level of pixel, raster-mask and vector-mask
surfaces per current layer. Keys compare COW storage identity, shape, format and
level. Owning the source prevents pointer reuse and makes subsequent mutations
detach; no pixel scans are needed to check a hit. Every build copies current
metadata and rescales styles/geometry, reusing only unchanged raster buffers.
Deleted layers and removed surfaces are pruned, level changes replace the
cache, and document/session replacement drops it. Background preparation uses
its own cache copy and publishes it only with a valid result.

At zoom <= 50% the move drag composites its previews from a PREVIEW-ONLY scaled document: `build_preview_scaled_document` (core/layer_render_utils.cpp) copies the document (PixelBuffers are COW) and box-downscales every raster surface by 2^level - layer pixels (alpha-weighted; deep ones per typed sample), masks, vector-mask caches - with bounds floored and buffer-matched, and style falloffs (shadow/glow/stroke/satin/bevel sizes and distances, vector feather) divided to match. Ids and structure are preserved so the move overrides work unchanged. `preview_composite_level_for_zoom` (canvas_widget_shared.cpp) is the display mip level clamped to 3. The canvas caches one scaled document (`preview_scaled_document_`, prepared per level, kept across drags and visibility changes, otherwise rebuilt from the reusable surface cache); the move base cache, proxy snapshot, and live patches all render from it at 4^level less cost, patch `document_rect`s staying full-res while the images draw directly as their own mips. A committed move whose release patched the render cache keeps the scaled document and REFITS its copies of the moved layers (`retarget_preview_scaled_for_committed_move` -> `retarget_preview_scaled_layer_bounds`, recomputing positions from the committed full-res layers, never translating by a scaled delta, which floors differently); the proxy snapshot renders moved layers from the scaled document WITHOUT bounds overrides. `RenderCacheDiagnostics::move_scaled_previews` counts one live-path engagement per drag. Approximation contract: blending downscaled sources is not the same math as downscaling a full-res composite, pattern fills keep full-res tiles, and scaled patches are never reused for the release cache patch - release always renders full-res.

At pixel-aligned zoom paint places a patch through the base image's own mapping (`pixel_aligned_target_rect` origin plus `document_rect` times its scale). Rounding the patch's own rect put move, transform and warp patches a pixel off the base under a fractional pan: `toAlignedRect()` rounds outward, `std::round` treats a negative half-pixel pan differently (GitHub #200).

## Free-transform preview

The free-transform drag preview (base cache, region patches, clip-group blits, the proxy latch) is in [free-transform-preview.md](free-transform-preview.md), multi-target Free Transform in [free-transform-targets.md](free-transform-targets.md).

## Path overlay during drags

`draw_path_edit_overlay` maps a layer-owned path (shape path, vector-mask path, panel-selected shape outlines) through `CanvasWidget::layer_preview_transform(id)`: the Move delta while the layer is in `moving_layers_`, or `free_transform_preview_delta()` (the session's `free_transform_delta`) while it is the transform target. Display only; hit-testing keeps document coordinates because the session owns the mouse. Document paths (work path, saved rows) stay put. A shape layer's own path draws only under the path and shape tools (vector-tools.md), so under Move it shows no outline; a vector-mask path rides the Move drag. `path_overlay_preview_document_rect()` (old and new extents, padded for anchor squares) joins the move repaint in `mouseMoveEvent` and `transform_preview_document_rect()`, so the bounded drag repaints never leave a stale outline. Pinned by `ui_path_overlay_follows_move_drag` and `ui_path_overlay_follows_free_transform`. The drag readout panel ([tools-transform-modifiers.md](tools-transform-modifiers.md)) rides the same rule: `update_drag_readout_region` unions its last painted and next widget rects on every drag frame (painting records the rect, GitHub issue 352), and release/cancel clear it (`ui_move_handle_drag_readout_leaves_no_trail`).
