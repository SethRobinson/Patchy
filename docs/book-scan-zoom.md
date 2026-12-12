# Scan a Book to PDF: zoom and pan in the box editor

[Back to Scan a Book to PDF](book-scan.md)

The box editor of the cover step and of the scanning step (`BookScanPreview` in `src/ui/book_scan_dialog.cpp`) can be zoomed and moved to look at a scan closely. The view is a way of looking only: nothing is detected, measured or changed from what it shows. Tests: [book-scan-tests.md](book-scan-tests.md).

## Controls

- **The mouse wheel zooms at the pointer**, one step of the dialog previews' zoom ladder per notch; a wheel that reports fractions of a notch adds them up to whole notches.
- **A drag with the middle or the right button moves the view.** The right button too, because the editor has no context menu. The left button keeps editing: the boxes, their edges and the divider or spine lines. A press of another button during a drag starts nothing, and a wheel turn during a box drag or a pan is ignored: the scan holds still under the pointer until the box is let go.
- **A trackpad's two-finger scroll moves the view**, as on the canvas ([view-navigation-wheel.md](view-navigation-wheel.md#wheel-and-trackpad-scrolling), the same classifier, `CanvasWidget::wheel_event_is_continuous_scroll`); with Ctrl or Alt held it zooms in proportion to the travel, and a pinch zooms at the pointer.
- **The zoom row** under the scan is the one every dialog preview has (`add_preview_zoom_controls`, prefixes `bookScanCover` and `bookScanSpread`): the amount, - + 100% Fit. Its tooltips are the wizard's own, since every control of the scanning step has a sentence ([book-scan-pages-per-scan.md](book-scan-pages-per-scan.md)); the editor's tooltip names the wheel and the drags.
- **Space still scans.** The editor is NoFocus, and the row's buttons take neither the focus nor the default.
- **100% is one scan pixel per screen pixel**, on a scaled display too: the preview's logical size is the scan in device-independent pixels (`logical_scan_size`), so its zoom 1 is that, and a `DevicePixelRatioChange` sets it again. The amount shown is that zoom.

## One implementation

`BookScanPreview` derives from `ZoomableImagePreview` ([code-organization-modules.md](code-organization-modules.md)): the zoom steps and limits, the anchored zoom, the pan drag, the clamp and the row's wiring are that class's. The editor paints inside `paint_backdrop` and `paint_content` and handles the left button, the wheel and the hover cursor itself. Four additions to the base class carry what the editor needs and leave the other dialogs as they were:

- `set_pan_buttons`: which buttons pan (the left and the middle one by default).
- `set_view_bounds(bounds, margin)`: what Fit shows and the pan is held to when that is more than the image. The editor passes the scan united with a box that reaches past it, with 14 pixels of room (`kViewMargin`), so every edge of such a box can be reached; without it the bounds are the scan.
- `pan_by`: a pan step for the trackpad scroll.
- `view_changed()`: called whenever the zoom, the pan or the size changes. The editor keeps `view_origin_` and `view_scale_` from it and publishes them as `bookScanViewOrigin` and `bookScanViewScale` (where the scan's top left corner is drawn, and widget pixels per scan pixel), which the tests drive the editor with.

## When the view returns to Fit

- **Another image returns to Fit**: another scan or the cover shown, a new scan, a rescan, a changed turn of the scan or of the book. `set_image` tells "another image" by the screen-sized copy it is given (its `cacheKey`, with the scan's file and turn): the wizard builds a new copy for each of those and passes the same one again after an edit.
- **The same image keeps the view**: a box or line dragged, Tilt, a binding margin, Use, a refresh of the step, the window resized. Zoomed in, none of them returns to Fit.
- **At Fit the view follows the box** as before: fixed from the press of a drag to its release (`update_view` returns during a drag), then fitted to the scan and the box as they are ([book-scan-page-sizes.md](book-scan-page-sizes.md#the-box-editor-shows-the-whole-box)).
- **The pan is clamped** to the scan, or to the scan and a box past it: the scan cannot be dragged out of sight.

## The scan's own pixels

Up to the scale of the screen-sized copy ([Scan copies](book-scan.md#scan-copies), longest side 1600 pixels) the editor draws that copy, as it always did: scanning, selecting pages and opening a book read nothing more at Fit. Zoomed in past that scale it shows the scan's own pixels.

- **Read once the zoom needs them** (`request_detail`: not at Fit, the zoom past the copy's scale, the editor shown), in a worker (`run_tracked_background_worker`, `load_book_scan_detail`): the file's bytes, decoded, turned upright, with halved copies down to the copy's scale (`BookScanDetail`). The copy is shown until the read comes back.
- **Bounded memory.** One scan at a time, the one shown; let go when another image is shown, when the editor is hidden (another step) and before its file changes. The scan's own level holds at most `kDetailMaxBytes` (200 MB: a color page of 8.5 x 11.7 inches at 600 dpi is 143 MB); a larger scan is kept reduced to that, and 100% then shows the reduced pixels smoothed. The halved copies add up to a third.
- **A stale read is dropped.** Every request and every release raises a generation; a result of an older one is discarded (`bookScanDetailStaleLoads` counts them for the tests).
- **The scan file is never held when the wizard needs it.** A worker opens the file only under `BookScanDetailState::file_mutex` and only while the generation is still its own, reads the bytes and closes it before decoding. The wizard calls `release_scan_details` before a scan file is replaced or deleted (a scan that finished, Delete, Start Over, deleting the project after an export): it raises the generation under that mutex, so no read holds the file then and none opens it afterwards.
- **A repaint draws what is in view.** `draw_scan` draws the visible part from the level whose scale is the smallest at or above the zoom, so no repaint reads more of the scan than the widget shows. The scan's own pixels are drawn exact at 100% and from 200% (as on the canvas, [view-navigation.md](view-navigation.md#display-interpolation)) and smoothed between.
- Test surface: `bookScanDetailState` (`none`, `loading`, `ready`, `failed`), `bookScanDetailScale` (the kept level's pixels per scan pixel), `bookScanDetailBytes`; `bookScanDrawnSource` and `bookScanDrawnScale` (the rectangle the last repaint drew from, in the drawn image's pixels, and that image's pixels per scan pixel, 0 when nothing was drawn), which the tests hold to the widget's size at the zoom instead of timing a repaint; `PATCHY_BOOK_SCAN_DETAIL_BYTES` sets a smaller budget.

## Drag coalescing

A pan repaints the scan on every move, so the editor calls `coalesce_widget_drag_moves` ([rule](interactive-previews-drag-coalescing.md#rule-for-new-drags)): of the moves of one event-loop pass only the newest is applied, and a press, a release or a key applies a recorded one first. The pan reads its place from the press, so a skipped move loses nothing. Box drags go through the same filter and are positional too. Pinned by `ui_book_scan_view_pan_coalesces_queued_moves`.

## Not built

Zoom in the review step's preview. Keyboard zoom keys: the wizard's keys stay Scan, Select All and Delete.
