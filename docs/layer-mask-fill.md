# A picture into a layer mask

GitHub issue 893. Two ways to turn a layer's picture into another layer's raster mask, both in
`main_window_layer_mask_fill.cpp` over the pixel work in `core/layer_mask_fill.hpp`:

- **Paste** or Paste in Place while a layer mask is the edit target (`CanvasWidget::LayerEditTarget::Mask`).
- **Drop** a layer from the Layers panel on another layer's mask thumbnail. The dragged layer keeps its place.

## The mask value

Coverage is brightness times alpha: white shows, black hides, grays are in between, and transparent parts
hide as black does. Brightness is the display-encoded 30/59/11 gray that loading the Composite channel as
a selection uses ([channels.md](channels.md)). It is computed at the picture's own depth and stored at the
document's, so 16 and 32-bit masks keep their in-between values; 32-bit colors brighter than white reveal
fully and no more.

Without a selection the picture replaces the whole mask: its bounds become the picture's (cut to the
canvas) and `default_color` becomes 0, so everything around the picture hides. Disabled state, density,
feather and the mask link stay. The mask is one undo step, the status bar names the layer whose mask
changed, and the edit target stays where it was.

The source is drawn by itself into a scratch document of the target's size and depth
(`render_mask_picture`): text, shapes, Smart Objects and folders give their rendered picture, with their
own masks, styles, opacity and blending, and hidden layers show when every copied layer is hidden (the
layer that serves as a mask often is). A source that draws nothing (an adjustment layer, an empty layer,
a picture off the canvas) refuses with a status message, before the undo step. Locked image pixels on the
target refuse as painting on the mask does.

## Paste

`paste_layer_mask_target` decides. Quick Mask (Paste is off there), a saved channel, a Smart Filter mask
and a vector mask are other targets, and Paste treats them as before. Selecting a row targets the layer's picture, so only
a mask thumbnail the user clicked, or a mask just added, takes a paste. Copied SVG, copied files, paths
copied as text, shapes copied into a path and colors pasted into a picker or palette are handled earlier
in `paste_clipboard` and never fill a mask.

Copied pixels and images from other programs use Paste's own placement (`place_clipboard_pixels`,
[tools.md](tools.md#clipboard-pixel-placement)); whole copied layers keep their document position.

With an active selection only the selected part of the mask changes, each pixel by the selection's
strength; the mask's bounds grow to hold it and its value outside them stays. Selected area the
picture does not cover hides. The selection stays active, unlike Paste of a new layer, since the next step
is often another edit of the same part.

## Drop

`LayerListWidget::mask_drop_target_at` finds the thumbnail with the hit test Ctrl-click uses, and
`dropEvent` records a `LayerMaskDropRequest`, which `MainWindow::handle_layer_drop` runs after the drag
ends. It takes one layer (a folder counts as one) dragged within the listed document. These stay ordinary
drops on the row: Alt-drags (duplicate), several layers, a drag from another document, the layer's own
mask thumbnail (a press on it that slips must not overwrite the mask), and vector and Smart Filter mask
thumbnails. A drop ignores the active selection and uses the layer's document position.

Over such a thumbnail the list shows a frame and wash around it (`layerDropMaskHighlightIndicator`)
instead of the insertion line or folder outline, never both, and the cursor carries the copy badge.

## Tests

Core `layer_mask_fill_` (coverage, depths, replace, blend). UI `ui_layer_mask_paste_`,
`ui_layer_mask_drop_` and `ui_layer_mask_fill_` (tests/ui/layer_mask_fill_tests.cpp); the two
`_shows_in_window` tests also save whole-window pictures of the drag, the drop and the paste.
