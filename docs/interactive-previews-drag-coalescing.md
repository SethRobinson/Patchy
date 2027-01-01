# Drag move coalescing

Split from [interactive-previews.md](interactive-previews.md): the rule every new drag follows, how the canvas and the widgets apply only the newest pointer move of an event-loop pass, how presses, releases and keys flush the recorded move, the tests that pin it, the audits of every drag (November and December 2026) and the live Wayland timings.

## Rule for new drags

Wayland delivers every pointer motion (the AppImage's Qt 6.8.3 hands all of them to Patchy; X11, Windows, macOS and the Flatpak's Qt, measured on 6.11, merge them), so a drag whose move handler costs more than about a millisecond queues moves on a fast mouse and falls seconds behind on a slow machine. This was fixed one drag at a time in GitHub #207, #314, #443, #444, #478, #597, #660, #677, #678, #700 and #705. A pen's reports queue the same way on every system (discussion #883). Since December 2026 no drag has to be remembered: the canvas coalesces every move, and a test fails on a widget drag nobody classified.

- **Canvas drags coalesce by themselves**, a hover too, whatever the tool, from a mouse and from a pen: `defer_coalesced_drag_move` records every window-system move but the first of a pass, the pass end replays the newest through `mouseMoveEvent`. There is no list to join. A new drag answers one question, whether its newest point is all it needs, by listing its `mouseMoveEvent` branch in `ui_canvas_drag_branches_follow_the_wayland_drag_rule` (tests/ui/drag_coalescing_tests.cpp), which fails on a branch nobody listed; a new tool runs through `ui_every_canvas_tool_coalesces_queued_moves` and its pen twin without being added.
- **A move must not depend on the moves before it.** Between two applied moves the pointer may have gone anywhere, as on the systems that merge moves. Read a delta from the last applied position or from the press, never count moves, and read state a press, a key or a release changes only after the flush (below).
- **Widget drags opt in with one line**, `coalesce_widget_drag_moves(*this)` in the constructor (dialog_utils.hpp): moves with a button held then go through the app-wide filter that already covers every pressed `QAbstractSlider` and splitter handle; scrub fields go through `ScrubGesture` ([ui-conventions-dialogs.md](ui-conventions-dialogs.md#scrub-move-coalescing)). A base class opts its subclasses in (`ZoomableImagePreview`), and one whose drag collects points opts out again (`coalesce_widget_drag_moves(*this, false)`, Liquify). A drag an event filter handles instead (the Type tool's box handles, a panel section, the window's edge), or a widget only some of whose drags are positional (Liquify's pan, Perspective Planes), calls `defer_widget_drag_move(widget, event)` at the top of its move handling, returns when it is true, and, in a filter, calls `flush_widget_drag_move()` before it handles the release. Opting in is explicit because item views, text editors and widgets that collect points need every move. `ui_widget_drags_follow_the_wayland_drag_rule` reads src/ui for `mouseMoveEvent` overrides and `QEvent::MouseMove` filters and fails on one that is not listed with how it keeps up.
- **Latest only, or every point.** A positional drag (a handle, a box, a move, a pan, a marquee) applies only the newest move; that is what the other platforms already deliver. A drag that builds a path from its points keeps every one: it joins `drag_keeps_every_point` (canvas_widget.hpp), `defer_coalesced_drag_move` then records each into `pending_stroke_positions_`, and its `mouseMoveEvent` branch walks `replayed_drag_positions` before its own point, so the result equals the moves applied one by one. The Lasso, the Polygon Lasso's freehand run, Quick Selection and Spot Healing do this; every paint stroke and a Selection Brush stroke (`coalescing_retouch_stroke`) take the same positions as folded samples (`coalesced_stroke_positions`). A drag that reads its delta from the last applied position (panning: `last_mouse_position_`, the scrubby zoom and the Hand's live zoom: `zoom_drag_last_pos_`) stays correct, since a recorded move updates neither.
- **Pen moves.** A tablet move coalesces like the mouse move `dispatch_tablet_as_mouse` makes of it (discussion #883). `PendingDragMove::pen` and each `StrokeInputPoint::pen` hold the event's own `PenInputSample`; the replay runs as a tablet event (`replay_drag_move` sets `handling_tablet_event_`), and a stroke makes each point's sample the active one before it paints it. A recorded move leaves the last applied sample active, so the Airbrush, Smoothing and toning timers keep the pressure of the point they paint. `tabletEvent` applies the record before a press, a release or a change of barrel buttons, `eventFilter` when the pen leaves proximity, and a pen's record never mixes with a mouse's: whichever comes second applies the other's first. A pen gesture `dispatch_tablet_as_mouse` handles itself, without a mouse move, records through `defer_pen_gesture_move` (the pen button's zoom drag and its brush size drag). A widget that takes no tablet event gets a pen's moves as the mouse moves Qt makes of them, on the path a mouse's take, so the widget filter covers them.
- **Flush points.** Presses, releases, keys, shortcuts (`ShortcutOverride`), the wheel, focus loss, the pointer leaving, and a move with other buttons or modifiers held apply the recorded move first (`flush_pending_drag_move`; the widget filter does the same), so a drop, a Shift constraint, Space moving a box, Escape or an anchor click acts where the pointer was. A drag that ends any other way (a timer, a prompt) calls `flush_pending_drag_move` before it reads the position; `cancel_pointer_gestures` drops the record, and so does hiding the canvas for a hover's.
- **Edge scrolling** ([view-navigation.md](view-navigation.md#edge-scrolling-during-drags), GitHub #809) replays a Move, Free Transform move or text selection drag from a timer after each scroll step (a text selection also with the pointer over a panel or outside the window). A step is one preview update: it takes a move recorded for the current pass as its pointer and applies it itself, so nothing is applied twice (`ui_move_drag_edge_scroll_coalesces_queued_moves`).
- **Only window-system moves coalesce**, so tests that send moves one by one see each applied.
- **The test.** Turn coalescing on for posted moves (`set_drag_move_coalescing_for_testing(DragMoveCoalescing::AllMoves)`, or `set_slider_drag_coalescing_all_moves_for_testing(true)` for widgets), post 30 moves at once, process events three times and check 29 coalesced (`drag_moves_coalesced`, `slider_drag_moves_coalesced_for_testing`) and the drag stands at the 30th, or where the same moves sent one by one leave it. Then send one move (applied, opens a pass) and one more (recorded), release, and check the result sits at the recorded move and the drag is one undo step. A stroke compares queued and sent bytes. Canvas gestures: add a line to the tables behind `ui_every_canvas_tool_coalesces_queued_moves`, `ui_crop_and_zoom_drags_coalesce_queued_moves` and `ui_handle_drags_coalesce_queued_moves`, which compare everything the gesture leaves, the picture on screen included, by mouse and by pen; a widget: `ui_control_drags_coalesce_queued_moves`. `ui_window_system_moves_coalesce_on_canvas_and_controls` sends moves the way a window system does, with the test switches off. Other patterns: `ui_book_scan_view_pan_coalesces_queued_moves` (a widget pan), `ui_gradient_fill_handle_drag_coalesces_queued_moves`, `ui_path_transform_drag_coalesces_queued_moves`, `ui_text_box_resize_drag_coalesces_queued_moves`, `ui_view_and_selection_drags_coalesce_queued_moves`, `ui_mixer_and_pattern_stamp_strokes_coalesce_queued_moves_and_keep_bytes`, and for a pen `ui_pen_view_drags_coalesce_queued_moves` and `ui_pen_strokes_coalesce_queued_moves_and_keep_bytes`.
- **Measuring on Linux.** `patchy_perf_tests canvasdrag_live` with `scripts/dev/wayland-popups/live-canvas-drag.sh <shape|gradient|pathtransform> <on|off> [pace] [hogs]` on the headless sway rig ([wayland.md](wayland.md)): `NATIVE=1` runs the aqt Qt 6.8.3 build (`remote-build.ps1 -Target linux -NativeQt`), which takes every move, and `hogs 3` holds the app to a quarter of a core. The Flatpak's Qt 6.11 merges moves and hides the lag.

## The November 2026 audit

`patchy_perf_tests dragaudit` times one move of every canvas drag, sent one by one so nothing coalesces, on a 3600x5400 noisy photo with a pentagon shape layer at fit (14% zoom), brushes at 300 px, and the repaint after it; `burst` lines post 60 moves at once and time the drain with the coalescing off and on (`PATCHY_PERF_DRAGAUDIT_CASES=name,...` picks cases). Measurements from November 2026 used an i9-14900HX with 32 threads:

| Drag (now coalesced) | One move | 60 queued, every move applied | 60 queued, coalesced |
| --- | --- | --- | --- |
| Path Select transform box (Ctrl+T), moving the pentagon | 373 ms | 22.1 s | 0.83 s |
| Pattern Stamp, 300 px | 40 ms | 1.90 s | 1.58 s (every point kept) |
| Type tool box handle, 40 sentences | 20 ms | 1.61 s | 0.06 s |
| Mixer Brush, 300 px | 16 ms | 0.99 s | 0.98 s (every point kept) |
| Magnetic Lasso trace (hover) | 8.6 ms (max 18) | 1.39 s | 0.10 s |
| Scrubby zoom | 1.9 ms | 115 ms | 35 ms |
| Rotate View | 1.6 ms | 98 ms | 34 ms |
| Panning | 1.6 ms | 88 ms | 21 ms |
| Ellipse Marquee | 1.1 ms (max 3.0) | 511 ms | 67 ms |

A stroke keeps every point, so its dabs still cost what they cost (Brush's own batch, GitHub #677, is what made Brush cheap); coalescing it saves the per-event work and the repaints between. The transform box's live fill re-rasterizes the layer at full resolution, so even coalesced it shows about three steps a second on this document: a cheaper preview for it (a proxy, or a translate-only shift like Path Select's) is the open follow-up.

On the Linux sway rig (`live-canvas-drag.sh pathtransform`, 2554 moves in 1.0 s, Qt 6.8.3 `NATIVE=1`): coalescing off, the release was handled 216 s late at full speed and not within 180 s on a quarter core (`hogs 3`); on, 0.23 s late at full speed and 1.0 s on a quarter core.

The other canvas drags only moved an overlay (under 0.3 ms a move, Spot Healing 0.7 ms at 300 px) and were left out then; since December 2026 they coalesce with the rest. Brush, Eraser, Clone and the toning brushes already coalesced (Brush 15 ms and Clone 7 ms a move at 300 px).

## Pen moves (discussion #883)

Until December 2026 `defer_coalesced_drag_move` skipped every tablet event, so each queued pen move was applied alone while a mouse's merged. The report (a tablet lags and panning stutters, the mouse is fine) named no system, tablet or canvas and was not reproduced: this gap is a likely cause, not a confirmed one. `patchy_perf_tests dragaudit` with `PATCHY_PERF_DRAGAUDIT_CASES=pen_bursts` posts 60 pen moves at once on the audit's document at fit, pressure on Size and Opacity; `paced300` is a second of reports at 300 a second. On an i7-12700KF (20 threads):

| 60 queued pen moves | Every move applied | Coalesced |
| --- | --- | --- |
| Pen button pan | 44 ms | 9 ms |
| Hand tool pan | 37 ms | 10 ms |
| Pen button zoom | 47 ms | 19 ms |
| Brush, 30 px, hard | 41 ms | 40 ms (every point kept) |
| Brush, 30 px, Soft 50% | 33 ms | 28 ms (every point kept) |
| Brush, 300 px, hard | 284 ms | 254 ms (every point kept) |
| Brush, 300 px, Soft 50% | 90 ms | 81 ms (every point kept) |

At 300 reports a second this machine kept up either way (the last move landed within about a frame), so the lag itself needs a slower machine, a bigger brush or a faster tablet. A stroke gains little, since every dab is still painted. Two costs of a long merged stroke were removed with it, both in [performance-strokes.md](performance-strokes.md): the redraw of one box around the whole diagonal, and a separate thread fan-out for the first dab of every point whose pressure changed the opacity.

Two other pen readers need nothing: Liquify only stores the pressure of a tablet event, and its strokes run on mouse moves it already batches with each point's pressure; the screen color picker reads only a tablet press.

## The December 2026 audit: every tool and control (discussion #883)

Until then a drag coalesced only when somebody had listed it, and Crop, the Zoom tool's box, the Lasso family, Warp handles, guides, artboards, new shapes, the Ruler, most hovers and nearly every custom control were not listed. The list is gone: the canvas coalesces every move, and every custom widget with a drag opts in or says why not.

`patchy_perf_tests dragaudit` with `PATCHY_PERF_DRAGAUDIT_CASES=queues` (the audit's photo at fit), `layer_queues` (2600x1800, 320 pixel layers and 60 shapes) and `dialogs` posts 60 moves at once and times the drain with the repaint that ends it, coalescing off and on, by mouse and by pen (`PATCHY_PERF_DRAGAUDIT_QUEUES=name,...` picks drags). On an i7-12700KF (20 threads), the range over mouse and pen and two runs; a repaint alone is 5 to 15 ms of it:

| 60 queued moves, every move applied / coalesced | Photo | Many layers |
| --- | --- | --- |
| Zoom tool, Scrubby Zoom | 49 to 56 / 16 to 18 ms | 40 to 44 / 8 to 9 ms |
| Rotate View | 41 to 43 / 13 to 19 ms | 46 to 49 / 14 to 18 ms |
| Hand pan | 35 to 39 / 9 to 10 ms | 41 to 54 / 14 to 17 ms |
| Marquee | 53 to 75 / 40 to 105 ms | 107 to 224 / 19 to 104 ms |
| Warp handle | 9 to 36 / 6 to 9 ms | 41 to 64 / 19 to 30 ms |
| Drawing a shape | 12 to 21 / 11 to 14 ms | 44 to 47 / 17 to 22 ms |
| Move tool, one shape layer | 14 to 22 / 11 to 13 ms | 32 to 45 / 20 ms |
| A new gradient | 19 / 17 to 18 ms | 60 to 63 / 38 to 43 ms |
| Crop: a new box, a corner, inside the box | 10 to 14 / 10 to 16 ms | 31 to 34 / 16 to 24 ms |
| Crop: turning, Straighten | 11 to 22 / 11 to 16 ms | 15 to 21 / 16 to 21 ms |
| Perspective Crop, box and corner | 15 to 22 / 13 to 24 ms | 24 to 28 / 21 to 29 ms |
| Zoom tool, zoom box | 10 to 19 / 8 to 19 ms | 14 to 19 / 15 to 29 ms |
| Guide, artboard | 11 to 16 / 9 to 13 ms | 28 to 36 / 17 to 21 ms |
| Type tool: box drag; hover | 27 to 38 / 8 to 30 ms; 15 to 24 / 6 to 7 ms | 31 to 46 / 29 to 34 ms; 17 to 23 / 9 to 12 ms |
| Lasso, Quick Selection (every point kept) | 15 to 22 / 13 to 19 ms | 19 to 24 / 13 to 23 ms |
| Spot Healing, 300 px (every point kept) | 82 / 80 to 110 ms | 80 / 78 to 80 ms |

Red Eye, Patch, Content-Aware Move, Object Selection, the Ruler, the Pen's handles and the other tools' hovers take under 25 ms either way (Object Selection's press adds up to 55 ms). None of the newly covered drags was seconds behind on this machine: Crop, which only draws a box, costs about the same either way on the photo, and the gain grows with the layers a move has to look at (snapping, a shape's preview). The Curves graph's 60 moves took 13 ms and take 4 ms, the Levels histogram's 7 and 4 ms, before the preview they feed, which `CoalescedPreviewEmitter` already throttles.

Left alone, with the reason:

- **Every move matters.** Strokes in Liquify (its own batch, [liquify.md](liquify.md)) and Perspective Planes (Clone and Paint), the Layers panel's visibility sweep (it needs the rows it crosses), a script's own canvas (scripts get every move they are sent) and Qt's text editors.
- **Qt or the system runs the drag.** Drag and drop out of the Layers panel, swatches, Recent Files and thumbnails, document tab reordering, and window moves by the system.
- **Hovers over widgets.** They pick a cursor or a highlight. The canvas's hovers coalesce.
- **Work done for each pen report before the canvas sees it** (`MainWindow`'s event filter: the pen's cursor override and hover tooltip): 6 microseconds a report on Windows. On X11 and Wayland Qt sets an override cursor on every window again, so an unchanged one is not set twice there (`set_canvas_pen_cursor_override`); that part follows from Qt's source and was not measured.

That Qt turns the pen moves a control does not take into mouse moves the widget filter coalesces was checked once with tablet reports sent through Qt's own window-system queue (not a kept test: it needs Qt's private API): a slider, a dial, Crop and the Zoom tool each took 30 reports as one or two moves. No real tablet and no live Wayland session was part of this audit.

## How it works

Wayland delivers every pointer motion uncompressed (X11, Windows and macOS merge them), and each Move-tool or Free Transform drag move recomposites its preview, so a fast pointer queued seconds of moves and the canvas repainted about once a second (GitHub #207, #443, #444; the Path Select twin is #314). `defer_coalesced_drag_move` (canvas_widget_events.cpp) applies the first move of an event-loop pass at once and only records later ones; a queued call at the pass end applies the latest recorded position and opens the next pass. The Hand's drag follows the keys (GitHub #865, #875): one that switches its mode applies the recorded move first. The Type tool's box handles and corner rotate zones (#684) coalesce through `defer_widget_drag_move`. Scrubs: [ui-conventions-dialogs.md](ui-conventions-dialogs.md#scrub-move-coalescing). Counted in `drag_moves_coalesced`; pinned by `ui_move_drag_coalesces_queued_moves`, `ui_free_transform_drag_coalesces_queued_moves`, `ui_pick_drag_coalesces_queued_moves`, `ui_selection_tool_ctrl_drag_coalesces_queued_moves` (a selection tool's Ctrl drag enters the same two states, GitHub #753) and the two drags' own tests; `patchy_perf_tests textdrag` times a 120-move burst both ways. `textdrag_live` (`live-drag.sh`) and `canvasdrag_live` (`live-canvas-drag.sh`, in `scripts/dev/wayland-popups/`) time a real Wayland drag on the headless sway rig (move queueing delay, repaint lag and gaps against the moves' compositor timestamps). On an i7-1360P laptop a 120-move burst on a pixel layer takes 187 ms applied one by one and 20 ms coalesced (October 2026).

## Type tool moves and text selection drags (GitHub #778)

On an imported Illustrator page of 375 layers (the reporter's Stamp.pdf) with a footer line open, one Type tool pointer move over the page took 6.3 ms on an i7-1360P laptop and 2.8 ms inside the open line. On the AppImage's Qt 6.8.3 a mouse reporting 500 to 1000 times a second queued seconds of that work: the caret stopped blinking, a dragged selection showed up to 10 s late and Escape waited behind the moves. The November 2026 audit had listed the Type tool's drags as cheap on its photo document. Most of the cost was per-move work outside any drag, removed at its source ([performance.md](performance.md#text-edit-sessions)); what a move still costs coalesces:

- **Every canvas move of the Type tool coalesces**, as every tool's does since: the hover (the cursor asks `type_tool_target_at` what a press would work on), the drag that follows the press that opened a line (`dragging_text_entry_selection_`) and a new text box's rectangle. All are positional.
- **A selection drag inside the open line** goes through `defer_widget_drag_move` on the editor's viewport (MainWindow's filter handles it, `handle_text_editor_viewport_mouse_event`). A line that edits through `TransformedTextEditOverlay` (transformed text, a turned view) gets every move of its drags from the same filter (`handle_text_editor_transform_overlay_event`), which defers them on the canvas while `drag_active()` holds (a selection, a box handle or a path handle) and flushes before the release; the replay is placed by its global position, like every move of that drag.
- Pinned by `ui_text_selection_drags_coalesce_queued_moves` (30 queued moves of each kind, flat, on the overlay of a turned view, and from the press that opens a line: 29 coalesced, the selection where the same moves applied one by one leave it, a move recorded right before the release lands). `ui_pdf_local_stamp_footer_session_event_costs_if_available` prints what a move, a drag step, a key and a caret blink cost on the reporter's page, sent one by one and as a queued burst.

## Path Select and Direct Select hover (GitHub #818)

With either arrow tool every pointer move asks what a press would do: the part of the target path under the pointer (`path_hover_target_at`) and, away from it, which shape layer a press would pick (`path_pick_at`, `topmost_path_pick_layer_at`). That sampled every segment of every visible shape layer at 24 points: 12 ms a move on an i7-1360P laptop on the reporter's imported Illustrator page (3300x2550, 375 layers, 344 of them shapes holding 5,991 anchors), with a shape selected or not. On the AppImage's Qt 6.8.3 a pan, a scroll bar drag, a wheel zoom or a click on another tool waited behind the queued moves.

- **The hit tests reject by box first** (canvas_widget_vector_tools.cpp). A curve stays inside the box of its anchors and handles, so `topmost_path_pick_layer_at` skips a shape layer whose path box the pointer is not near, `segment_hit_in` samples only the segments whose four control points' box reaches the pointer, `anchor_hit_in` skips an anchor farther than the radius on one axis, and `shape_group_containing` builds a `QPainterPath` only for a subpath whose box holds the point. The reach is the hit radius plus one widget pixel, in document pixels (`document_hit_reach`: the pixel covers the upright view's origin, which `path_point_to_screen` rounds). The points that are tested still map with `path_point_to_screen`'s arithmetic, its view terms read once a call (`PathScreenMap`). A move is left with one pass over the anchors' coordinates: 0.2 ms on that page, where the Move tool's hover takes 0.5 ms.
- **Every canvas move of Path Select and Direct Select coalesces**, the hover included.
- Pinned by `ui_path_select_hover_samples_only_shapes_near_the_pointer` (the bounded tests' answers against the walk that samples everything, `set_path_hit_box_rejection_for_testing(false)`, on a grid and around every anchor and handle, upright, zoomed and turned; at most 32 segments sampled a move) and `ui_path_select_hover_moves_coalesce`. `ui_pdf_local_stamp_path_select_view_costs_if_available` prints what a pan, a scroll bar step, a wheel step, a pointer move and a tool switch cost on the reporter's page. The tool switch's own cost there was the options bar's ([options-bar.md](options-bar.md)).

## Path Select and Gradient Fill handles (GitHub #678, #705)

Both drags coalesce since November 2026 (`path_edit_drag_moves_points`: Path Select and Direct Select point, handle and whole-shape drags, a shape tool's Ctrl drag and the Pen's Ctrl latch; `gradient_handle_drag_`). Path Select already queued one apply per event-loop pass (#314); the canvas coalescing also skips the rest of `mouseMoveEvent` for a recorded move, and the replayed move feeds that queued apply. A Path Select step also refreshes its region on the UI thread even past half the canvas (`document_changed_drag_region`; [vector-commands.md](vector-commands.md)). Pinned by `ui_path_select_drag_coalesces_moves_and_keeps_the_fill_current` and `ui_gradient_fill_handle_drag_coalesces_queued_moves`.

`patchy_perf_tests canvasdrag_live` (`PATCHY_PERF_CANVASDRAG_KIND=shape|gradient`) with `scripts/dev/wayland-popups/live-canvas-drag.sh <shape|gradient> <on|off> [pace] [hogs]` drags on the sway rig: a Path Select drag of a pentagon over a 3600x5400 noisy photo (its corner past the canvas edge, like the reporter's), or a 1280x720 Gradient Fill's end handle (`DOC=WxH` sets either document's size; the 3580x5370 runs of GitHub #714 are in [gradients-fill-handles.md](gradients-fill-handles.md)). It also reports `stale_paints` (repaints while the composite was older than the document) and `lag_px` (the dragged point's distance from the pointer at each repaint). Measured on the 24-thread Linux rig with 2554 moves in 3.4 s, `hogs 3` pinning the app to a quarter of a core:

| Case | Before | After |
| --- | --- | --- |
| Gradient handle, Qt 6.8.3, quarter core | the release handled 102 s late, 3 repaints | 22 ms late, 29 repaints (116 ms apart) |
| Gradient handle, Qt 6.8.3, full speed | 15 ms late, 636 repaints | 15 ms late, 372 repaints |
| Gradient handle, Qt 6.11, quarter core | 374 ms late, 19 repaints (191 ms apart) | 26 ms late, 26 repaints (104 ms apart) |
| Path Select, Qt 6.8.3, full speed | 56 of 73 repaints showed a stale fill | 0 of 472 stale |
| Path Select, Qt 6.8.3, quarter core | 5 of 40 stale, release 155 ms late | 0 of 58 stale, release 74 ms late |
| Path Select, Qt 6.11, full speed | 27 of 149 stale | 0 of 484 stale |

Qt 6.11 (the Flatpak) merges motion before Patchy sees it (1351 of the 3000 moves sent at full speed, 39 on a quarter core), so its lag stayed mild; the AppImage's Qt 6.8.3 delivers all of them.
