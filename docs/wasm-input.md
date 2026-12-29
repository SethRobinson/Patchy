# WebAssembly input, keyboard focus, and the pending-event queue

How browser input reaches Qt in the wasm build, the failure modes that
follow from it (stolen keyboard focus, misplaced dialog initial focus, the
pending-event queue crash), and the guards Patchy installs. Companion to [wasm.md](wasm.md); read this
before touching input handling, hotkeys, focus, or the processing waits in
the wasm build. Verified against Qt 6.10.3
(`qtbase/src/corelib/platform/wasm/qwasmsuspendresumecontrol.cpp`,
`src/plugins/platforms/wasm/qwasmwindow.cpp`, `qwasminputcontext.cpp`).

## How input is delivered

- Every DOM event handler Qt registers goes through
  `QWasmSuspendResumeControl`: the page-side handler only pushes the event
  into `Module.qtSuspendResumeControl.pendingEvents` and resolves the
  suspended instance's resume promise. The C++ handler runs later, when
  `sendPendingEvents()` drains the queue.
- When the app is idle (suspended in `processEvents`), that drain happens in
  a microtask inside the same DOM dispatch, so `preventDefault()` from the
  C++ handler still lands in time and browser default actions are canceled.
- When the main thread is busy in wasm, or suspended outside
  `processEvents`, arriving events are queued with their dispatch already
  finished: `preventDefault()` comes far too late and **the browser executes
  the default action of every such event**.
- `ExcludeUserInputEvents` is a no-op on wasm (unimplemented in
  `QEventDispatcherWasm::sendNativeEvents`); input reaches widgets even
  inside a nested `exec`.

## Wheel events: trackpad or mouse wheel

Qt's wasm plugin turns every DOM `wheel` event into a `QWheelEvent` with no scroll
phase, deltas rounded to whole pixels (line deltas times 12), and nothing about the
device; a trackpad pinch arrives as a wheel event with `ctrlKey` set. The canvas needs
the device to choose between panning and wheel zoom (GitHub issue 805), so
`install_wheel_source_hints()` (wheel_input.cpp, called from the `CanvasWidget`
constructor) registers a capture-phase, passive `wheel` listener on `window`. It runs
before Qt's handler in the same dispatch, never prevents or stops the event, and keeps
the newest event's fields (`deltaMode`, the deltas, the legacy `wheelDelta` pair,
`ctrlKey`) and the burst rule's clock in `window.__patchyWheelSource`, which the canvas reads when the
`QWheelEvent` arrives and classifies in C++ (`classify_browser_wheel_event`). A queued
event (busy main thread) reads the newest DOM event's fields, which within one gesture
come from the same device; the exact deltas
are used once, and only when they round to the event's own (Qt 6.10 delivers a second
`QWheelEvent` with no deltas for a DOM event that moved on both axes or rounded to nothing). Safari sends no
wheel event for a pinch: the same hook listens for `gesturestart`, `gesturechange` and
`gestureend`, prevents their default (the page zoom) and dispatches each scale step to
the element under the gesture as the Ctrl wheel event Chromium would send. On Android it
also notes the empty wheel event that opens a touchpad's scroll, until a `pointermove` or
`pointerdown`. The classification rules, the per-engine table and their limits are in
[view-navigation-wheel.md](view-navigation-wheel.md#telling-a-trackpad-from-a-mouse-wheel).

## Animations: pace them by the window's update requests

Qt paints a widget into its backing store inside its own event loop, and the store reaches
the page (`putImageData`, in Qt's animation-frame callback) only when that loop returns to
the browser. A short timer whose step takes longer than its interval is always overdue, so
the loop never returns and nothing is shown until the animation ends (GitHub issue 805: the
wheel zoom glide showed one frame after about 220 ms). Drive each step from
`QWindow::requestUpdate` instead, as `CanvasWidget::schedule_zoom_animation_frame` does: one
step per frame the browser shows ([view-navigation-wheel.md](view-navigation-wheel.md#smooth-wheel-zoom)).
Hand and Space-drag use the same window updates. A drag keeps its newest pointer
position until the update, with the normal release and modifier handling flushing
the pending move. Coalescing only within one Qt event-loop pass can still paint
several intermediate positions before the page receives one. Turning back at a pan
limit keeps the distance from the limit. During an upright drag the filtered composite
can reuse a viewport-sized raster with a margin for newly exposed content (8 Mpx cap).
Release repaints with the final view's exact sampling. Layers and overlays keep their
normal rendering paths.

## Keyboard focus: how hotkeys die and how they heal

Qt receives keydown only while one of its DOM elements owns browser focus
(the per-window contenteditable `.qt-window-focus-helper` div; keydown
listeners sit on the window's client-area div). Three thieves:

- **Patchy-side DOM interactions.** Creating or clicking a DOM element (the
  picker's `<input>`, the download anchor) moves browser focus off Qt.
  Call `restore_qt_dom_focus()` (dialog_utils_wasm) after any such
  interaction.
- **The bare-Alt browser default.** Tapping Alt alone makes Chrome focus its
  menu ("customize and control") button and Firefox open its menu bar;
  browser focus leaves Qt's DOM and hotkeys die until the app is clicked.
  Qt's preventDefault is structurally too late for this (queued dispatch,
  above), so `install_wasm_alt_key_guard()` (wasm_event_guard.cpp, installed
  in the MainWindow constructor) registers a synchronous capture-phase
  `keydown`/`keyup` listener on `window` that calls `preventDefault()` when
  `ev.key === "Alt"`. It never calls `stopPropagation()`: Qt must keep
  seeing bare Alt press/release (live cursor swaps, temporary eyedropper,
  gesture modifiers). Alt+key combos report the other key in `ev.key` and
  are untouched.
- **Un-prevented press defaults.** A mouse/pen press dispatched during a
  busy stint (heavy composite, undo Document copy, layer-thumbnail refresh)
  is queued un-prevented, and Chrome's mousedown default blurs the focused
  element: browser focus falls to `<body>`, Qt gets no keydown at all, every
  hotkey dies while the mouse keeps working. Qt never notices, and clicking
  the canvas cannot recover: `QWasmWindow::requestActivateWindow()` skips
  DOM `focus()` whenever an input context exists (it always does), and
  `QWasmInputContext::updateInputElement()`, the only DOM-refocus path, runs
  only when the Qt focus object CHANGES, which a click on the
  already-focused canvas never does (clicking a focus-taking panel widget,
  such as the Layers panel, does).

Heals installed (all call `restore_qt_dom_focus()`, which refocuses Qt only
when focus actually fell to the page body/html, so it never steals a
widget's keyboard):

- `MainWindow::eventFilter` on every `MouseButtonPress`/`TabletPress`
  (application-level filter): by the time the queued press reaches C++, the
  theft already happened, so healing on the press itself makes any click
  self-repair.
- `CanvasWidget::wait_for_processing_operation` when the outermost wait
  unwinds, and `end_processing_operation` at depth zero: covers Tab-key
  navigation theft and presses swallowed by the wait guards.

## Dialog initial focus: create-time activation lands one widget past

The wasm window stack activates a freshly inserted top window at
platform-window creation (`QWasmWindowTreeNode::onSubtreeChanged` calls
`requestActivateWindow()`). `QWidget::setVisible` reaches that through
`create()` BEFORE `show_helper()` sets `WA_WState_Visible`, and window-system
events are synchronous on wasm (`qwasmcompositor.cpp`), so
`QApplicationPrivate::setActiveWindow` runs while every widget in the dialog
still reports `isVisible() == false`. Its focus pass then rejects a focus
widget that was set before exec()/show() (plain `isVisible()` check) and
falls back to `focusNextPrevChild_helper`, whose `isVisibleTo()` check passes
for the not-yet-shown siblings: focus lands one widget PAST the intended one
(Image Size would open with Height focused instead of Width). Desktop platforms activate after the show and never see this state.

Guard: `WasmDialogInitialFocusGuard` (dialog_utils.cpp), installed app-wide
by `ensure_wasm_dialog_guards()` from `exec_dialog`, `run_non_modal_dialog`,
and the MainWindow constructor (the last covers dialog_utils_wasm.cpp's
direct `QDialog::exec` save prompt). A hidden dialog receiving
`WindowActivate` is the create-time activation's signature; the guard records
`focusWidget()` there (the activation events precede the focus pass) and
re-asserts it on the dialog's Show event, which arrives later in the same
setVisible pass: tree marked visible, first paint not yet done. Dialogs keep
pre-setting focus + selection before exec()/show(), unchanged.

## The pending-event queue crash and its guard

`QWasmSuspendResumeControl::sendPendingEvents()` (Qt 6.10) snapshots
`pendingEvents.length`, then `shift()`s that many times, invoking one C++
handler per event. A handler that nests an event loop (every slow-commit
processing wait does) re-enters `sendPendingEvents` and drains the same
queue. When the outer call resumes, its stale count `shift()`s an empty
queue and reads `["index"]` of `undefined`: the JS TypeError unwinds the
resumed Asyncify stack, the main exec loop is lost, and the tab parks dead
(mouse and keyboard both) with one console error, `Cannot read properties
of undefined (reading 'index')`. Trigger shape: input events queued behind
a press/release whose handler nests a wait, i.e. clicking or moving during
"Processing..." on a heavy document.

`install_wasm_pending_event_queue_guard()` (wasm_event_guard.cpp, installed
in the MainWindow constructor) registers a no-op handler with the control
(via the private QtCore header `qwasmsuspendresumecontrol_p.h`, pinned on
purpose) and patches the queue's `shift()` to return an
`{index: noop, arg: undefined}` sentinel instead of `undefined`, so
overshoot iterations dispatch to the no-op. Queue semantics are otherwise
untouched (`push` still sees the real array). Remove the guard and the
CorePrivate link when Qt re-reads the live length per iteration.

## Canvas guards during processing waits

**User input re-enters nested waits; the canvas guards it.** The wasm
plugin delivers DOM pointer and key input synchronously into a suspended
nested loop (see above). CanvasWidget's input handlers drop user input
while `processing_render_wait_active_`; mouse releases are parked and
replayed after the outermost wait unwinds (a dropped release would leave
the owning gesture latched), and ShortcutOverride is accepted so app-level
hotkeys cannot fire into a half-committed operation (an unguarded Move
release re-enters its own commit: mismatched deltas, ghost undo snapshots).
MainWindow's canvas event filter obeys the same rule: it leaves
`swallow_next_canvas_left_press_` untouched during a wait. The text
click-off commit runs INSIDE the press delivery (focus walk -> focus-loss
commit -> undo-snapshot wait), so a re-entrant release would clear the flag
before its press resumed and one click off would open a new text session
(`ui_text_click_off_commit_ignores_reentrant_release_during_wait`).
