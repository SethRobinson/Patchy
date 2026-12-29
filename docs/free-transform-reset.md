# Reset Rotation and Skew

Edit > Transform > Reset Rotation and Skew (`editResetRotationSkewAction`, hotkey id `edit.reset_rotation_skew`, no default key), below Warp behind a separator and in the canvas menu's Transform submenu, takes the turn and the slant out of the transform stored with a text layer or a Smart Object. The layer is drawn again from its text or its contents, never by turning the pixels it already has. In an open Free Transform the same action works on the box ([below](#inside-a-free-transform)). Session behavior of Free Transform itself is in [free-transform.md](free-transform.md); the searches made before it was built are in [patent-research-reset-transform.md](patent-research-reset-transform.md).

Code: `src/ui/main_window_reset_transform.cpp` (targets, Smart Objects, linked masks, action state, the command), `MainWindow::stand_text_layer_upright` in `main_window.cpp` (text, beside the renderer it needs), `upright_scale_of_linear_part` in `core/layer_metadata` (the split).

## What is kept

- **Size.** The linear part is read as size, then horizontal skew, then rotation: width scale = length of the baseline vector, height scale = determinant / that length. A skew followed by a rotation is undone exactly, and the size is the one before the skew. A plain skew along one axis (either axis still level) keeps the diagonal, so a vertical skew does not grow the width.
- **Mirror.** A negative determinant keeps one flip: the reading with the smaller rotation, a left-right flip when both need a quarter turn. A 180 degree turn (both scales negative) is a rotation and goes.
- **Center.** Each layer turns about its own center. Text is drawn twice: the first drawing gives the upright size, the second puts its center where that point of the text was. The result starts on a whole pixel: text always, a Smart Object with the pixel-grid setting on (its size is never rounded).
- **Warp and Smart Filters.** A text warp, a Smart Object warp and the filter stack stay and are rendered again.
- **Tolerance.** Under 0.0001 of the axis length (about 0.006 degrees) counts as level, so rounding stored in a file does not enable the command.

## Targets and state

- `layer_turn` classifies a layer: unsupported (pixels, shapes, adjustments, protected text, a Smart Object with a lock reason other than `external`), upright, turned, or distorted. The action is on when a selected layer is turned or distorted and its position is not locked; it is refreshed with the document actions, the Layers panel, the canvas change callbacks, both Transform menus' `aboutToShow` and Search Commands.
- A folder stands for every layer in it. Linked partners of a selected layer are not pulled in. Layers that do not qualify are skipped.
- A Smart Object whose placement is no parallelogram (over 0.5 px off) keeps the command enabled and gets a status message: taking out the turn alone would drop its perspective.
- All layers change on a copy of the document and land in one undo step. A layer that cannot be drawn (a missing linked file) is left as it was and named in the status bar; the others still change.
- An open text editor is finished first. Off during a Warp or path transform session, in Quick Mask, and with a channel or a Smart Filter mask as the edit target.
- Linked raster and vector masks go through the same map as the layer (`transformed_linked_raster_mask`, `transform_layer_vector_data`), as in a Free Transform commit.
- Text whose font is missing asks through `confirm_missing_font_transform`; its saved pixels are turned instead, because nothing here can draw the letters, and the raster status stays what it was.

## Text cases in `stand_text_layer_upright`

`patchy.text.transform` is written from the upright size itself, so its off-diagonal terms are exactly zero; the imported `patchy.psd.text.transform` stays, as after a Free Transform.

- Patchy point text: drawn as a commit draws it, with its whole buffer, whose center Free Transform turned it about; turned, slanted or upside down, it comes back to the pixel. Patchy box and contour text: `rerender_text_layer_through_stored_transform`.
- Imported unwarped text: the plan of `imported_preview_text_plan_transform` moved by the same map. Point text first draws that plan and compares its ink center with the layer's own: over 2 px apart, the layer's letters decide. The TySh `boundingBox` that the plan pins to is loose in files Patchy saved with turned point text (the mapped-back raster rectangle, not the glyphs), which would move the text by tens of pixels. Box text calibrates its advances against the file's raster turned upright, so lines wrap where they did.
- Imported warped text still on the file's warp box: `apply_text_warp_to_layer`, then the file's own baseline anchor and box are stored again, because Photoshop checks that box when it opens the file ([warp-text.md](warp-text.md)). Once a warp edit has re-anchored it, `render_warped_text_pixels_for_layer`.
- Vertical point text always keeps its untrimmed buffer when upright: the PSD writer finds the anchor from it. Turned, it is saved with its transform and placed by its anchor after a reopen ([Turned vertical text](text-render-calibration-vertical-rtl.md#turned-vertical-text)).

## Inside a Free Transform

The same action (menu, shortcut, and the session's right-click menu, under Rotate Left) stands the open box upright and leaves the session open: one session step, so Undo inside the session takes it back, Esc drops everything, and Apply writes one history entry. `session_reset` (main_window_reset_transform.cpp) decides what there is to take out:

- **One text layer or Smart Object** (`free_transform_whole_layer`; a linked Smart Object too, which runs the multi-target session alone): the stored transform and the box's together, read as the command would read them after Apply. When the stored transform is turned, the layer is drawn upright on a copy of the document (`stand_layer_upright`) and that drawing becomes the box's content (`CanvasWidget::UprightLayer`, `use_transform_upright_layer`): its source image, its original rect and so W, H and Angle are the upright layer's. The document is untouched until Apply.
- **Everything else** (pixels, shapes, selected pixels, Transform Selection, several layers or a folder, a box over a pending warp): only the session's own rotation and skew; its flips stay. Gray when there is none.
- **A distorted box** (no parallelogram): gray, or for a Smart Object the command's own message.

The box turns about its current center, so a move or a resize made in the session stays; W and H follow the size rule above. Taking back a turn returns the box exactly to its original rect, so Apply then changes nothing.

- `transform_upright_layer_` is part of `TransformSessionStep`: undo and redo swap the content with the geometry. `transform_session_delta` maps the box's content; whatever still sits in the committed layer's frame (linked masks, the path overlay, the hand-off to Warp) goes through `transform_layer_delta`, which starts with the step to the upright drawing. Drag stand-ins render `transform_upright_document`.
- Apply (`commit_transform_upright_layer`) has the host draw the layer upright in the document, so an untouched box gives exactly the command's layer. A box that was also moved or resized is passed along (`placed`), and the layer is drawn once at that place and size: imported box text wraps from its text instead of scaling its pixels, and type with a loose `boundingBox` stays under the box. A box turned again or mirrored after the reset transforms the upright layer like a new session.
- A layer that cannot be drawn (a missing linked file) refuses the reset with the reason; at Apply it restores the document and ends the session. The missing-font question comes at Apply, as for any Free Transform.

## Coverage

`upright_scale_splits_turn_slant_and_size` (core); `ui_reset_transform_` (tests/ui/reset_transform_tests.cpp; `ui_reset_transform_in_session_` for the open box); the place in the menus in `ui_free_transform_mode_menu_entries` and `ui_transform_session_context_menu_applies_and_cancels`. The fixture `test-fixtures/psd/photoshop-reset-transform.psd` holds each case turned and, hidden, as Photoshop drew it upright; `scripts/dev/capture-reset-transform.ps1` makes it.
