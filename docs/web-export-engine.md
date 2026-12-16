# Export for Web: preview engine

Split from [web-export.md](web-export.md): the background engine that encodes every format for
File > Export for Web and the File size of the save options dialogs, and how the preview plays an
animation.

## Preview engine

`WebExportPreviewEngine` has two lanes, each with one worker at a time: lane 0 encodes the
selected format, lane 1 the other rows one after another (fast formats first). A slow AVIF or JPEG
XL encode in lane 1 therefore never delays the selected format, and the UI thread only keeps
books. `request()` replaces both queues and bumps the generation; a queued job whose generation
is stale when its worker starts is dropped unrun, and one already running finishes and is cached
by signature. The narrowed source and the prepared document are made under a mutex once and then
shared read-only by both lanes. AVIF and JPEG XL sizes are only computed in the background after
their row has been selected once in that dialog (until then the row says "select to encode"): on
a large photo libaom and libjxl take seconds, and encoding them for every quality change of
another format would keep a core busy for nothing. GIF and PNG (full color and palette) do the
same from `kWebExportDeferredPixels` (3 megapixels) of output, the size fields or the Pixel art
factor (`web_export_output_pixels`, `web_export_format_is_slow`; GitHub issue 571). Measured on
a 6192 x 4128 photo (encode plus read-back, after the shared prepare): full PNG about 8 s (Linux)
to 15 s (Windows), nearly all of it zlib in Qt's PNG writer, which the preview cannot change
because Save writes the previewed bytes; GIF and palette PNG 3.6 to 11 s before the quantizer
speedups above. Below the threshold they encode in the background as before. Each job:

1. Narrows the source to 8 bits once per dialog.
2. Prepares the resized, trimmed, sRGB-converted stand-in (`export_transformed_document`), cached
   by its geometry signature, and its display image (`flat_export_qimage`, ARGB32 premultiplied).
3. Encodes through `encode_flat_image_bytes` (the real `write_flat_image_file` into a private
   temporary folder) with `without_export_transforms` options plus JPEG's background fill, or from
   the whole document for an animated WebP.
4. Decodes the bytes (`decode_web_export_bytes`): Qt's readers for JPEG, WebP, PNG and GIF,
   `avif::read_avif` and `jxl::read_jxl` for the other two (an animation shows frame 1). A
   `size_only` job stops before this step and returns only the bytes.

The save options dialogs reuse the engine for "File size:" (GitHub issues 855 and 856;
`FileSizeEstimate` in image_save_options_dialog.cpp). Given the document, `prompt_gif_save_options`
and the JPEG, WebP, JPEG 2000, AVIF, JPEG XL and Export As PNG forms of
`prompt_image_save_options` put `saveOptionsFileSizeLabel` at the left of OK and Cancel
(`saveOptionsButtonRow`, after AVIF's info mark), copy the document once and keep one engine per
dialog. Save As PNG has no options dialog, so no size. `web_export_size_job` turns the dialog's
`ImageSaveOptions` and the file extension into a size-only job: the Export section's geometry
(read with `apply_export_section(..., persist false)`, so nothing is stored until OK), the
metadata policy, the animation when chosen, no sRGB conversion; the bytes are what the save
writes. JPEG, WebP and GIF encode the prepared 8-bit stand-in above; PNG, JPEG 2000, AVIF and
JPEG XL keep more than 8 bits per channel, so their job (`as_saved`) runs the save's own
`encode_flat_image_bytes` call on the source document, JPEG 2000 being no `WebExportFormat`. An
option a writer reads must be in the job's signature, or changing it shows the old size.

Every input of the dialog (checks, radios, spin boxes, combos, the background swatch's color
property) triggers a new signature; a cached one shows at once, otherwise the last size shows
with " ..." and the request goes out after 200 ms. Results of older signatures are ignored, and the
dialog's `finished` closes the engine without waiting: an encoder cannot be interrupted, so a
slow AVIF or JPEG XL encode finishes on its worker and is dropped, and a newer choice waits for it
(" ..." meanwhile). On a noisy 3580 x 5370 photo (32-thread laptop, December 2026) PNG, JPEG 2000 and AVIF at
speed 6 took 16 to 24 s each, and AVIF at speed 2 about 6 minutes. A prompt without a document (Export Sprite Sheet, Export Layers, image
sequences) has no File size.

Results are cached by signature (format, geometry, metadata and the format's options; at most 12),
so equal settings never encode twice and switching back is instant. The dialog shows a result only
when its signature matches the current settings; until then the last image stays up with
"encoding...", and a row whose settings changed keeps its last size, in italics with " ...",
until the new size lands. Settings changes restart a 200 ms debounce. Save reuses the current result's bytes
(`write_encoded_image_file`, a QSaveFile); while the current settings are still encoding, Save
waits for them. With no current result, `export_for_web` encodes on the save worker.

Panes (`WebExportPane`, a ZoomableImagePreview) draw only cached images: below 100% each image's
smooth reduction is built once per size on a worker (`ScaledImageCache`). Each pane draws a
frame (`group_box_border`) in every view. View modes (the "View:" buttons, in this order): Split
(a divider at a fraction of the pane width, original left, result right, dragged with the
mouse), Side by side (a second pane; `ZoomableImagePreview::view_state`/`set_view_state` keep
zoom and pan in step across every showing pane), 4-up (GitHub issue 571; token `quad`) and
Result only. 4-up shows the
original top left, the result top right, and below them the selected format at 50% and 25% of
its quality (`web_export_reduced_settings`: rounded, clamped to the format's minimum, so 60 gives
30 and 15; GIF and palette PNG halve and quarter Colors). Each tile's tag names its quality and
size; a format with nothing to reduce (full-color PNG, lossless) shows a note in the lower tiles.
The two extra jobs go to the second lane right after the selected format's job, only while 4-up
is on, so AVIF and JPEG XL stay off the UI thread like every encode. An animated tile keeps its
own cached frames and shows the main result's frame index as it plays and steps (`show_frame`
only picks cached images; a tile with fewer frames stays on its last; probe `webExportFrameIndex`
on each tile). The panes share one minimum area (300 x 420) in every view, split between them,
so switching views never resizes the dialog. One row under the preview (`webExportViewRow`,
never wrapped; its width is the dialog's minimum): "View:" and the view buttons, then "Zoom:",
the amount as a plain percent (`webExportZoomLabel`, sized for "1600%" plus room), - and + of
one width, 100% and Fit at the right edge; Fit is checkable and checked while the preview fits. The zoom controls come from `add_preview_zoom_controls` (`zoomable_image_preview.hpp`), which the filter settings dialog, Image Trace and Convert to Indexed Color share (GitHub issue 667); - and + are a `PairedWidthButton` pair, each at least as wide as the other's own size hint.
The view, zoom and frame-stepper buttons are framed push buttons with no explicit minimum width,
so none is ever narrower than its text; Play/Pause is as wide as the wider of its two texts.
`ui_web_export_preview_buttons_fit_at_minimum_size` checks every button and label under the
preview at the minimum size in every language, still and animated. The busy spinner
(`webExportBusySpinner`, test probe `webExportBusy`) turns only while the shown result, and in
4-up its two tiles, is still encoding; background rows never keep it turning. `ScaledImageCache` keeps up to 64 reductions per size by image,
so an animation's frames are reduced once each and then reused as it loops.

### Animation playback

An animated result (GIF, WebP, JPEG XL or PNG with "Animation from visible layers" and 2+ frames) plays
in the preview (Seth, October 27, 2026):

- The worker decodes every frame of the encoded bytes (`decode_web_export_animation`): Qt's GIF
  reader with `nextImageDelay`, `webp::decode_animation`, `apng::read_animated_png` (composited
  frames, millisecond delays), and `jxl::read_jxl` (frame layers, delays
  from their names), so palette, dither, lossy artifacts and the written delays (layer-name times
  included) are what plays. The source frames come from `for_each_animation_export_frame`, the
  same frame list and per-frame transforms the animated writers encode (visible top-level layers,
  top first, with the "all" layer rules; [animation.md](animation.md#frames-and-layers-named-all)). Both are cached as 8-bit display images in
  `WebExportResult::frames`/`original_frames` with `frame_delays_ms`; the source is already
  narrowed to 8 bits, so no deep image reaches the painter.
- Memory: both sides together stay under `kWebExportAnimationCacheBytes` (384 MB); above it the
  preview keeps the first frames and the info line says so (`frames_total` is the file's count).
- The dialog keeps the playing result until another animated result for the selected format
  replaces it, so playback continues on the last frames while a new encode runs; a stale
  generation's frames are never shown (results are matched by signature as before).
- A single-shot timer (`webExportPlaybackTimer`) shows the next cached frame and restarts with
  that frame's delay (under 20 ms plays at 100 ms, as browsers do); it never decodes or
  composites. It stops on a still format, on Pause, at the end without Loop, and on close
  (`QDialog::finished`).
- Controls (`webExportPlaybackControls`, shown only then): Play/Pause (playing by default),
  previous and next frame (which pause), "Frame 2 of 4 (0.50 s)", Loop (on). Zoom, pan, the
  divider and the compare modes keep working while it plays; the info line adds the frame count
  and the time per loop. Test probes on `webExportPreview`: `webExportFrameIndex`,
  `webExportFrameCount`, `webExportPlaying`.

