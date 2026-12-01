# Painted Pixel Outline

View > Show > Painted Pixel Outline (GitHub discussion 745) draws a line on screen around everything on the active layer that is not fully transparent, for finding stray pixels. Read this before changing it. *(legal)*: the limits in [legal-constraints-interface.md](legal-constraints-interface.md#painted-pixel-outline) are binding.

It only shows pixels: it selects and deletes nothing, and it is never saved, exported or printed. It is an app-wide preference, off by default, so it stays on across layers, documents and restarts. Its name keeps it apart from the Move tool's layer outlines, which are boxes.

## Identifiers

All permanent.

- Commands: `view.painted_pixel_outline` (`viewTogglePaintedPixelOutlineAction`) and `view.painted_pixel_outline_options` (`viewPaintedPixelOutlineOptionsAction`), neither with a default shortcut.
- Settings: `view/paintedPixelOutline`, `view/paintedPixelOutlineWidth`, and `view/paintedPixelOutlineColor`, which exists only for a user color.
- Show Extras Options: `view/extras/paintedPixelOutline` (`ViewExtra::PaintedPixelOutline`, [Extras](view-navigation.md#extras-view--extras-ctrlh)).
- Scripting: `patchy.ui.paintedPixelOutline`. It has no color or width property.

## What it outlines

- **Any alpha above zero at the layer's stored bit depth** (`build_pixel_presence`, src/render/pixel_presence.cpp): 1/255, 1/65535, or any positive float. Transparent holes inside an element get an outline too.
- **The layer's own raster.** Text, shape and Smart Object layers use the raster they keep. Opacity, fill opacity, blend mode, effects and clipping are ignored, so a shadow or glow cannot hide a pixel.
- **Enabled layer and vector masks count**, with density and feather: what a mask hides completely is left out, and a mask value of 1 still shows the pixel. Disabled masks and the masks of groups are ignored.
- **The active layer only**, also with several layers selected. Nothing is drawn for a hidden layer or one in a hidden group, for groups and adjustment layers, or for a layer without an alpha channel such as Background.
- **Pixels beyond the canvas** count only while Content Outside Canvas is on and Seamless Tiling is off. The line itself may extend past the canvas edge.

## Drawing

`CanvasWidget::draw_painted_pixel_outline` (src/ui/canvas_widget_painted_pixels.cpp) runs after the layer boxes, transform handles, grid, guides and document border, and before the selection edges. A stray pixel often sets a corner of the layer's box, where a handle drawn later would hide its mark.

- **Presence bits**: one bit per pixel and a pyramid of halved levels. A block is set when any pixel in it is, never by an average.
- **Level**: each device pixel looks up the block under its center. The level is the finest one whose blocks span at least one device pixel, or the square root of two on a turned view, the side a square needs to hold a pixel center at any angle. A smaller block could fall between centers and a lone pixel would vanish. Zoomed out, the line can therefore sit up to about three device pixels away from the edge.
- **Mapping**: an upright view uses the composite's own mapping, including the cell edges of `deep_zoom_raster`. A turned view uses the inverse of `view_transform()`, so the overlay needs no upright frame.
- **Line**: the bits grow by a round brush of the chosen width, minus the bits themselves. The line lies outside the sampled blocks and is not antialiased. From 100% (about 141% on a turned view) a block is one pixel, so the checked pixel stays uncovered. Below that a line can cover part of a neighbouring gap. The width is in logical pixels, 1 to 10 (default 3), scaled by the device pixel ratio.
- **Color**: the user's, always opaque; otherwise the theme's `canvas_snap_guide`. Painted Pixel Outline Options changes both with a live preview, Cancel puts the old style back, and Restore Defaults returns to the theme's color.

## Caches and updates

- **The scan** is keyed on the layer, its pixel revision and the scanned part. A layer with a mask adds its content revision and the places of its masks. Moving a layer inside the canvas, or changing a style or opacity on a layer without a mask, scans nothing. Reads are const, so no revision moves. The scan runs during the paint, on the GUI thread and its workers, with no pixel copy: a background snapshot would make the next dab copy the layer's storage.
- **The frame** is one image of the layer's part of the view, keyed on the view, size, device pixel ratio, deep-zoom state and style. A plain repaint only draws it. Panning and zooming redraw it from the bits, so the cost follows the screen area.
- **A change repaints the whole view**, through a queued update, because the paint that notices it may cover only a dab or an undo patch. `refresh_painted_pixel_outline` repaints when another layer becomes active and when a stroke ends.
- **During a brush stroke** the outline stays as it was at the press, and the release updates it.
- **Moves, Free Transform and Warp** hide it until they end, because the stored pixels are not where the preview draws them. A transform of only the selection outline does not hide it.
- **While the Trace Image to Shapes dialog is open** every canvas hides it (`set_painted_pixel_outline_suspended`).
- `render_cache_diagnostics()` counts `painted_pixel_scans` and `painted_pixel_frames`.

## Timings

`ui_painted_pixel_outline_large_layer_timings` on an i7-12700KF, opt-dev, offscreen, one transparent layer holding a large element and 4,000 stray pixels, 1900 x 1000 view, December 1, 2026. "Fit" was 24% view zoom for the 20 Mpx layer and 14% for the 70 Mpx one. Repaint and pan values are medians of nine full-view paints. A pan frame draws a new outline frame; the first paint includes the scan. The test prints its numbers and asserts only the scan and frame counts; `PATCHY_TEST_PAINTED_PIXELS_WIDTH` and `_HEIGHT` set the layer size (default 5000 x 4000).

| Layer, zoom | Repaint off / on | Pan frame off / on | First paint |
| --- | --- | --- | --- |
| 20 Mpx, fit | 10.4 / 11.5 ms | 10.6 / 13.0 ms | 21.0 ms |
| 20 Mpx, 100% | 5.9 / 6.7 ms | 7.5 / 9.3 ms | 15.9 ms |
| 70 Mpx, fit | 5.3 / 6.1 ms | 5.4 / 7.6 ms | 21.3 ms |
| 70 Mpx, 100% | 4.8 / 5.1 ms | 4.8 / 7.3 ms | 22.0 ms |

Not measured: masked layers (their scan also builds mask coverage), turned views, 4K views and slower machines.

## Tests

Core: `pixel_presence_*` (every bit depth, the pyramid, partial scans, masks, the worker split). UI: `ui_painted_pixel_outline_*` in tests/ui/painted_pixel_outline_tests.cpp (zooms and angles, the ring when zoomed in, 16-bit alpha, cache counts, layer rules, stroke and undo, layers, documents and Extras, settings and scripting, saved files, Move and the trace dialog, timings). The options dialog is in `ui_offscreen_dialog_sweep`.
