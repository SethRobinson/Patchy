# Scripting API: earlier behavioral changes

Split from [scripting-api-changes.md](scripting-api-changes.md): what changed in the behavior of
existing calls before the entries that file still holds, one line each, newest first.
`app.apiVersion` stayed 1 throughout. Additions are not listed: `scripts/bundled/patchy.d.ts` and
the scripting guide describe the current API, and every identifier in it is permanent. The full
entries this list was condensed from are in git history (the `docs/scripting-api-changes-*.md`
archives as of commit `8bc436da2`).

## December 2026

- 2026-12-05: `app.open` of a Photoshop template (`.psdt`) returns a new untitled document (`doc.name` without the extension, `doc.path` empty), so the template is never saved over; before, it opened with `doc.path` set to the template ([file-formats-psd.md](file-formats-psd.md#templates-psdt)).
- 2026-12-04: `layer.applyFilter("patchy.filters.auto_color")` and `app.runCommand("image.auto_all")` follow the Auto Color calibrated against Photoshop (black and white points and a per-channel gamma); before, each channel's mean moved to 128 ([adjustments-calibration.md](adjustments-calibration.md#auto-color)).
- 2026-12-02: `app.buildBookPdf` with `pageSize: "median"` grows an axis for pages clearly larger than the median and fills beside smaller pages with white; before, larger pages were cut to the median and smaller ones showed the scanner's background ([book-scan-page-sizes.md](book-scan-page-sizes.md)).

## November 2026

- 2026-11-17: `recognizeText` with `layers: "replace"` and a sampled color under 3 to 1 contrast with the Paper uses the line's background color (or black or white) instead ([ocr.md](ocr.md#text-layers)).
- 2026-11-17: with the `ppocr` engine, `recognizeText` boxes are where the ink is rather than the recognizer's padded rectangle, and lines join a block at 2.2 times their mean thickness apart (was the thicker line's) ([ocr-engines.md](ocr-engines.md#pp-ocr), [ocr-blocks.md](ocr-blocks.md#measurements)).
- 2026-11-17: `recognizeText` with `grouping: "blocks"` never puts two lines of one row into one text layer, and the `"replace"` Paper over a dark image takes its background color; before, side-by-side lines could share a layer and the Paper was always white ([ocr-blocks.md](ocr-blocks.md#one-line-per-row)).
- 2026-11-11: `doc.resizeCanvas` that leaves Background pixels past the canvas (or any resize without options) turns the Background into an unlocked "Layer 0" keeping every pixel; before, the layer kept the Background's name and locks (GitHub issue 701, [background-layer.md](background-layer.md#canvas-changes)).
- 2026-11-10: `addShape` with a `line` geometry centers the stroke unless the appearance names an `alignment` (was inside), and `updateShape`'s weight scaling stops an arrow head at 30000 px ([vector-tools-lines.md](vector-tools-lines.md#a-lines-stroke)).
- 2026-11-10: `layer.applyFilter` on a smart object adds the filter as a Smart Filter and throws for a filter without a Smart Filter mapping; it filtered the cached preview before, which the next re-render discarded. Pinned by `ui_smart_filter_script_*`.
- 2026-11-09: `patchy.ui.captureWindow` leaves the running script's own status-bar indicator (Running script, Stop, Pause, Slow) out of the capture.
- 2026-11-06: `app.listFonts()` names families without Qt's " [Foundry]" suffix and lists a family two foundries install once; a text family given with the suffix resolves to the plain one.
- 2026-11-06: every animated export (`exportAnimatedWebp`, `exportAnimatedPng`, the `animate` save key) reads layers named "all": a top-level layer named "all" is drawn in every frame and is not a frame, and a top-level group named "all" turns each unit inside it into a frame ([animation.md](animation.md#frames-and-layers-named-all)).
- 2026-11-05: `updateShape` with a line geometry replacing a line keeps that line's arrowhead proportions and concavity when `arrowWidth`, `arrowLength` or `arrowConcavity` are left out; they were reset to 5 and 10 times the weight and 0.
- 2026-11-03 (companions): a manifest's relative `workingDirectory` resolves against the manifest's folder (it was Patchy's working folder), and inside an AppImage a companion no longer inherits `APPDIR`, `APPIMAGE`, `ARGV0`, `OWD` or the platform theme AppRun chose ([companions.md](companions.md#companions-menu)).
- 2026-11-02 (MCP): the attach socket serves up to four clients at once instead of refusing a second one with `workspace_unavailable`; a request while another client's script runs gets `busy`.

## October 2026

- 2026-10-31: shape stroke `dashes` take 0 entries (a dot with round or square caps); the list still needs one value above 0. Any 0 was refused before.
- 2026-10-28: a `--headless` run on Windows loads the installed fonts at startup, so scripts, exports and screenshots resolve fonts as a windowed run does.
- 2026-10-28: the built-in brush presets lead with `soft_round` (named "Round"), then `hard_round` (25 px, the old Round's values). `brushes.listPresets()` no longer lists `round`; `getPreset("round")` and `presetId: "round"` still work and return `hard_round`.
- 2026-10-27: an explicit `thumbnail: true` for `.jpg` writes the EXIF thumbnail with every `metadata` choice (with `"none"`, a minimal EXIF holding only the thumbnail).
- 2026-10-26: `patchy.ui.toolPalette.showGearButton` is a no-op: it always reads false and setting it is ignored (the palette's gear button is gone; the key stays).
- 2026-10-25: `layer.transform` on a pixel layer while the document has a selection transforms only the selected pixels, and the selection follows them ([free-transform-targets.md](free-transform-targets.md#transforming-the-selected-pixels-github-issue-399)).
- 2026-10-24: `layer.redEye` uses the revised Red Eye method ([red-eye.md](red-eye.md)): Darken Amount 100 keeps a quarter of the brightness instead of going black. Options and result keys are unchanged.
- 2026-10-23: opening a file in another RGB profile converts it to sRGB unless the `imports/convertRgbProfilesToSrgb` preference is off ([rgb-profiles.md](rgb-profiles.md)).
- 2026-10-23: saved metadata follows `app.saveMetadataPreferences`: with mode `"none"` PSD and PSB saves write no save stamp; with `"personal"` and `askBeforeAdding: false`, `saveAs` (never `exportAs`) adds the name, copyright and contact to files that carry metadata and do not name the user.
- 2026-10-23: with the watermark preference `addOnSave: "always"`, `saveAs` and `exportAs` to PNG, JPEG, WebP, BMP, flat TIFF, JPEG XL and AVIF write a TrustMark-marked file; `"ask"` never asks a script and adds nothing.
- 2026-10-21: `layer.drawStrokes` and `layer.strokePath` accept 16 and 32-bit pixel layers (the refusal now reads "Strokes require an unlocked pixel layer."); `doc.flatten()`, `doc.renderPreview` and the connector's previews work on 16 and 32-bit documents, where they threw.
- 2026-10-20: `drawStrokes` strokes and `patchy.brushes` settings accept `opacity` and `flow` of 0 (was 1..100): a 0% stroke paints nothing.
- 2026-10-19: `doc.saveAs` to `.tif`/`.tiff` of a document with layers a flat file would lose writes a layered TIFF by default; `layers: false` keeps the flat file, and `exportAs`, `colorMode: "cmyk"` and `--export` stay flat ([tiff.md](tiff.md)).
- 2026-10-18: `patchy.ui.zoom` clamps to 0.01..12800 (was 5..12800).
- 2026-10-18: `selection.selectAll()` selects the active layer's artboard when that layer is on one, and a pixel paste lands centered on the target artboard ([artboards.md](artboards.md)).
- 2026-10-18: on an artboard, `layer.bounds`, `x`, `y` and `moveTo` use the artboard's rect, and a move carries the rect with the content; `doc.groupLayers` and `doc.moveLayers` refuse to put an artboard into a group.
- 2026-10-18: exporting a PDF by groups includes hidden top-level groups and crops a PDF import's page folders to their own page size.
- 2026-10-15: `app.open` of a CMYK JPEG or TIFF converts through the file's CMYK profile (else the working one), and the document opens with `doc.cmykProof` true when the working space has a profile. Without a `colorMode` option, `saveAs`/`exportAs` of a CMYK Proof document write `.jpg`, `.tif` and flattened `.pdf` in CMYK ([cmyk.md](cmyk.md)).
- 2026-10-14: `layer.applyGmic` changes every layer `inputLayers` chooses that it may change, in one undo step; locked, text, shape and Smart Object layers among them are only read. A filter made for one image runs on each chosen layer alone at its own size, and its further results become new layers below that layer (above it when it is named Background). A filter made for several layers gets them lined up on the document. With `hidden` on a visible layer the hidden layers change in place. It throws when none of the chosen layers can be changed, on Quick Mask, for an `inputLayers` value that matches no layer, and for a run that would not fit in memory. A long filter is not stopped by the inactivity limit, and stopping the script stops the filter. Pinned by `ui_gmic_filter_changes_every_chosen_layer`.
- 2026-10-12: `layer.applyFilter` honors the selection like the Filter menu: only selected pixels change and the layer keeps its bounds (it filtered the whole layer). A soft selection blends `applyFilter` and `layer.fill` by its coverage.
- 2026-10-12: `objectSelect({rect})` encodes the box's surroundings at full resolution when the box is small against the image, so results change slightly; it runs the High Quality model once that is downloaded, unless the tool's Model setting says Standard.
- 2026-10-12: the web build has Object Selection: the first `objectSelect` downloads the models and waits, and throws "The document changed during automatic selection." if the document closed or changed size meanwhile.
- 2026-10-12: builds without the subject model report `subjectSelectionAvailable` false, and `selectSubject`, `selectBackground` and `layer.removeBackground` throw "Select Subject is not included in this build of Patchy".
- 2026-10-11: saves write the document's File Info metadata ([file-info.md](file-info.md)); `objectSelect({sampleAllLayers: false})` accepts shape, text and other non-pixel layers.
- 2026-10-10: `patchy.io.writeTextFile` writes through a temporary and a replacing rename, so a failed write leaves the previous file intact, and throws `Could not write <path>: <reason>` instead of returning silently.
- 2026-10-10: saving or exporting a 16 or 32-bit document to an 8-bit-only format writes an 8-bit copy instead of returning false; the document keeps its depth.
- 2026-10-09: `doc.exportAs` is a copy export: the document's path, title and modified state never change. It was identical to `saveAs` before; scripts that relied on it retargeting the document call `saveAs`.
- 2026-10-09: `saveAs`/`exportAs` options are strict (an unknown key, a wrong type, an out-of-range value or a key for another extension throws before anything is written); a scripted save no longer rewrites the user's Save Options defaults and skips the saved-channels and Aseprite fill-opacity prompts.
- 2026-10-09: `app.runCommand` refuses `script.*` command ids, because one script runs at a time.
- 2026-10-09: 16 and 32-bit editing is on by default: a 16 or 32-bit file opened with `app.open` keeps its depth; `getPixels` and `setPixels` stay RGBA8 and convert at the boundary; `layer.applyPlugin` runs on 16-bit layers through an 8-bit copy and throws for a 32-bit layer; on a 32-bit document the `layer.blendMode` setter throws for the modes Photoshop refuses at 32 bits, and `convertBitDepth(32)` sets layers in those modes to Normal ([high-bit-depth.md](high-bit-depth.md)).
- 2026-10-07: `doc.resizeImage` without a method is Automatic (Bicubic Sharper for a reduction, Bicubic Smoother for an enlargement) instead of fixed bilinear; reductions average their footprint and alpha interpolates premultiplied ([resampling.md](resampling.md)).
- 2026-10-06: `patchy.ui.zoom` is the view zoom in percent where 100 is one document pixel per device pixel, so on a scaled display it differs from the widget scale by the device pixel ratio.
- 2026-10-02: text font warnings treat compact family spellings such as `LiberationSans` as the same font as `Liberation Sans`.
- 2026-10-01: `doc.resizeImage` re-renders every editable embedded and every resolvable linked smart object from its source; a linked file that is missing or cannot be decoded keeps the resampled preview without throwing.
- 2026-10-01: text font warnings name their cause (`font has no glyphs for this text, rendered with a fallback: <family>` beside `font not available`), and `layer.text`, `setTextRuns`, `textAlign`, `textParagraph`, `textOrientation` and `textDirection` log them too. They are console lines, never dialogs.
- 2026-10-01: `layer.moveTo` and the `x`/`y` setters move a layer the way the Move tool does: the shape model, smart-object quads, text transform, vector-mask data and a linked mask travel with it. An unlinked mask stays where it is (it moved with the layer before). Pinned by `ui_script_move_*`.

## September 2026 and earlier

- 2026-09-26: `doc.addTextLayer` renders exactly the face its `font`, `bold` and `italic` name (it took the options bar's face or font before), commits `size` exactly at every canvas zoom, and logs a console warning for a family that is not installed. On Windows `font` also accepts a face's full name or PostScript name.
- 2026-09-25: the `layer.text` setter replaces the text the way retyping it does, so the new text keeps the first character's run formatting.
- 2026-09-22: `app.exportPdf` with `lossless: false` writes JPEG quality 90 (it was Qt's fixed 94), and gray pages are written as one channel.
- 2026-09-09: RAW opens through `app.open` and MCP read the photo's `.rawprefs` sidecar, with current defaults for missing or unsupported settings; automated opens never write sidecars ([camera-raw.md](camera-raw.md)).
- 2026-09-08 (MCP): attached discovery survives an absent or closed Patchy: `workspace_unavailable` reports absence, `workspace_disconnected` an interrupted request with `retrySafe: false`; requests are never replayed, and reattachment requires a fresh state token ([ai-control.md](ai-control.md)).
- 2026-09-08: `doc.mergeLayers` keeps different colors and strokes in one vector layer instead of inheriting the bottom paint ([layer-merging.md](layer-merging.md)).
- 2026-09-08: successful unattended opens and saves update the shared recent files and folders.
- 2026-09-08: window captures, `patchy.ui.captureWindow` included, wait up to 60 seconds for Dynamic Vector Preview's current render and return false on timeout.
- 2026-09-06: `layer.fillRect`, `selection.selectRect` and `selection.selectEllipse` throw for a side over 30000; `layer.opacity` refuses NaN; `patchy.io.readTextFile` throws for files over 256 MB; `doc.activeLayer` refuses a layer wrapper from another document.
- 2026-09-06: forwarded unattended scripts suppress file and close prompts and use default RAW and PDF imports; forms reject missing keys; `app.runCommand` refuses `edit.undo`, `edit.redo` and `file.quit` during a run; selections clip to the canvas; assigning empty text clears its raster.
- 2026-08-25: `layer.traceToShapes` `colors` extends to 2..256 (values above 64 were clamped to 64), and with a document selection it picks its palette from the whole layer; `paletteFromLayer: false` restores selection-scoped colors ([image-trace.md](image-trace.md)).
- 2026-08-24: `layer.traceToShapes` honors the document selection.
- August 2026: `patchy.filters.auto_contrast` switched from a per-channel to a composite stretch (the id is unchanged), and the three auto command ids apply at once with no settings dialog ([filters.md](filters.md)).
- July 2026: `getPixels` reads 8-bit RGB layers expanded to RGBA with alpha 255 (it threw); `addTextLayer`'s `size` is document pixels (it depended on the canvas zoom); setting `activeLayer` reveals the row in the Layers panel.
