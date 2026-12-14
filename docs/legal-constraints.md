# Binding legal and licensing constraints

Read before touching a feature below or one near it. Licensing, file formats, trademarks, bundled assets, the GEGL bundle and the Flatpak's SANE and libgphoto2: [legal-licensing.md](legal-licensing.md). Claim-level records: [patent-research.md](patent-research.md), [audit](patent-research-audit.md), [inpainting](patent-research-inpainting.md), [content-aware move](patent-research-content-aware-move.md), [content-aware scale](patent-research-content-aware-scale.md), [alignment](patent-research-alignment.md), [selection](patent-research-selection.md), [G'MIC](patent-research-gmic.md), [soft proofing](patent-research-proofing.md), [formats and codecs](patent-research-formats.md), [artboards](patent-research-artboards.md), [Blur Gallery](patent-research-blur-gallery.md), [adjustments](patent-research-adjustments.md) ([Photoshop 27 layers](patent-research-adjustments-photoshop-27.md)), [Smart Sharpen](patent-research-smart-sharpen.md), [watermarks](patent-research-watermarks.md), [perspective](patent-research-perspective.md), [filters](patent-research-filters.md), [Lens Flare and Flame](patent-research-fire.md), [prompt-driven generation](patent-research-generative.md), [book scanning](patent-research-book-scanning.md), [text recognition](patent-research-text-recognition.md), [shape drag points](patent-research-shape-handles.md), [crop interaction](patent-research-crop.md), [cylinder warp](patent-research-cylinder-warp.md), [home screen](patent-research-home-screen.md), [asset panels](patent-research-assets.md), [pixel outline](patent-research-pixel-outline.md).

These docs and the records they link are engineering comparisons: each states what a claim requires, what Patchy's design does, how they differ, and dated watch items, with decisions dated rather than attributed to a person. No verdicts or conclusions; `scripts/check-docs.py` rejects that wording. When the patent sites refuse requests, read claim text through the USPTO service: [patent-research.md](patent-research.md#reading-patent-text).

Related documents:

- [legal-constraints-scanning.md](legal-constraints-scanning.md): the Divide Scanned Photos, Scan a Book to PDF and text recognition (OCR) entries, indexed below under "Scanned-photo division", "Book scanning" and "Text recognition".
- [legal-constraints-interface.md](legal-constraints-interface.md): the canvas context menu, Layers panel filter, Home Screen recent files, Assets panel, Painted Pixel Outline and Shape drag points entries.
- [legal-constraints-filters.md](legal-constraints-filters.md): the filter, Smart Object, retouching and G'MIC entries, indexed below under "Filters and Smart Objects" and "G'MIC engine".
- [legal-constraints-selection.md](legal-constraints-selection.md): the selection tool and command entries (Quick Select, automatic selection, Magnetic Lasso, Selection Brush, Color Range), the Color Replacement tool and the Background Eraser, indexed below under "Selection tools".
- [legal-licensing.md](legal-licensing.md): licensing, file formats and codecs, trademarks, bundled assets, the GEGL bundle and the Flatpak's scanner and camera libraries.

Compatibility records: [smart-objects.md](smart-objects.md), [selection-tools.md](selection-tools.md), [liquify.md](liquify.md), [brushes.md](brushes.md), [vector-tools.md](vector-tools.md), [image-trace.md](image-trace.md), [file-formats.md](file-formats.md), [af-format.md](af-format.md), [pdn-format.md](pdn-format.md).

## Selection tools

These entries are in [legal-constraints-selection.md](legal-constraints-selection.md); one index line per feature:

- [Quick Select: one solve on mouse release](legal-constraints-selection.md#selection-tools)
- [Automatic selection (Select Subject, Object Selection, their script calls)](legal-constraints-selection.md#selection-tools)
- [Magnetic Lasso](legal-constraints-selection.md#selection-tools)
- [Selection Brush](legal-constraints-selection.md#selection-brush) (decided 2026-12-10; [record](patent-research-selection.md#selection-brush-github-801)): round-tip coverage where the pointer goes; no clickable marker on a painted selection, no read of image pixels
- [Color Range](legal-constraints-selection.md#color-range) (decided 2026-11-12, ships as built): linear rules on each pixel's own color; no Gaussian or clustered color model, no range mask on an adjustment
- [Color Replacement tool](legal-constraints-selection.md#color-replacement-tool) (a brush; decided 2026-11-13, ships as built; [record](patent-research-color-replacement.md)): one sampled RGB point per dab, repainted at once; the Background Eraser (GitHub 727) is the same brush erasing instead and rests on the same decision

## Filters and Smart Objects

These entries are in [legal-constraints-filters.md](legal-constraints-filters.md); one index line per feature:

- [Surface Blur, Median and Dust & Scratches](legal-constraints-filters.md#filters-and-smart-objects)
- [Tilt-Shift Blur](legal-constraints-filters.md#filters-and-smart-objects)
- [Lens Blur, Iris Blur and imported Blur Gallery](legal-constraints-filters.md#filters-and-smart-objects)
- [Liquify](legal-constraints-filters.md#filters-and-smart-objects)
- [Plastic Wrap](legal-constraints-filters.md#filters-and-smart-objects)
- [Lens Flare and Flame](legal-constraints-filters.md#filters-and-smart-objects)
- [Unsharp Mask, Motion Blur, Smart Sharpen and Sharpen Edges](legal-constraints-filters.md#filters-and-smart-objects)
- [Auto Tone, Auto Contrast and Auto Color](legal-constraints-filters.md#filters-and-smart-objects)
- [Content-aware fill and exemplar inpainting](legal-constraints-filters.md#filters-and-smart-objects), with the US 11393077, US 12530821 and US 8655112 notes
- [Spot Healing, Remove Object, the Patch tool and the Healing Brush](legal-constraints-filters.md#filters-and-smart-objects)
- [Content-Aware Move and the Patch tool drag](legal-constraints-filters.md#filters-and-smart-objects)
- [Content-Aware Scale (seam carving)](legal-constraints-filters.md#filters-and-smart-objects): not built; nothing before 2027-03-06
- [Red Eye](legal-constraints-filters.md#filters-and-smart-objects)

## G'MIC engine

Its entries (patch-based algorithms, the filter allowlist, point handles, exclusions inside the interpreter, external programs and network access, licensing) are in [legal-constraints-filters.md](legal-constraints-filters.md#gmic-engine).

## GEGL filters

- **Patchy's own GEGL is built without Median Blur, Focus Blur and Red Eye Removal** (`PATCHY_GEGL_DROPPED`, removed from GEGL's build lists, not merely hidden; review of 2026-11-02, [gegl-filters.md](gegl-filters.md#legal-review)). Its Vibrance is offered under the same boundary as Patchy's own (adjustment-layers bullet below). A new GEGL version or operation needs the same review before it ships; licensing is in [legal-licensing.md](legal-licensing.md#gegl-operations-through-a-helper).

## Brush behavior

- **Flow and Airbrush remain flat-stamp operations.** They may repeat the current 2D stamp at fixed spatial/time cadences and cap accumulated paint at Opacity. Do not add particles, a 3D spray cone, stylus-pose projection, velocity-dependent deposition, bristle or fluid simulation, wet/dirty paint, or bidirectional transfer without re-reading US 8854342 and the US 9600907/10489937 family.
- **Brush Texture is one static world-anchored grayscale mask.** Pressure, velocity, direction, rotation, and stylus pose may not select, compose, or weight texture channels while US 10902645 and US 8896579 are active.
- **Color Dynamics** only interpolates the two selected colors and applies direct HSV offsets. It may not sample the canvas, mix paint, or build a 3D RGB Bezier path (US 10924633).
- **Wet Edges** keeps one maximum-coverage union mask per stroke with no canvas-color feedback, paint store, fluid, pigment, paper, drying, or pickup simulation.
- **Dual Brush** remains one fixed secondary computed mask, never a component graph or hierarchy.
- **Mixer Brush** runs LIMITED continuous pickup (claim re-review 2026-08-14, [record](patent-research.md)). The pickup store is ONE running premultiplied-RGBA average fed only by per-dab footprint samples of the canvas. It must NEVER be seeded from or blended with the foreground/deposit color: the foreground enters only a transient per-dab linear interpolation whose result is never written back (Microsoft US 7768525 claim 14, to 2028-03-07; re-check then). Still prohibited: per-pixel/per-bristle brush state or any spatial pickup texture, paint-amount/fill channels (US 8749572), erodible height-map tips or persisted worn state (US 10217253), non-linear curvature-parameterized color mixing (US 10924633 B1), region-sweep loading modes or multi-cell brush models (US 8654143), and fluid/drying/cleaning simulation beyond the calibrated Wet-0 linear dry-out. ABR input-driven texture depth imports as a static depth with a notice.
- **Pattern Stamp** performs a direct lookup into one static tile. It may not inspect the destination for illumination, gradients, shading, or reflections; adapt or synthesize the pattern from content; or assemble runtime texture channels driven by pressure, direction, velocity, or orientation (US 9864922 and US 10902645). Edit > Fill's Pattern contents (GitHub issue 743, 2026-11-21, [design](fill-command.md#pattern)) is the same lookup over the selection, with one tile repeated from the document origin, and keeps the same limits; scripted or generated tile arrangements are not built.

## Interactive previews

- **Reduced-resolution composite previews stay** (Move, Free Transform; decided 2026-10-20, [record](patent-research-preview.md)): re-check Adobe US 9058699 at 2029-02-02 and US 8380005 at 2031-12-23.

## Vector tracing

- **Trace Image to Shapes traces once, on explicit request, into static shape layers** (August 2026, [record](patent-research.md), [design](image-trace.md)). The traced group has no link back to its source layer: never add a live tracing object that re-traces when the source pixels change, never re-trace automatically after the dialog closes, and never add overlay or outline renditions of the source in the preview or on the canvas before 2028-02-28 (Adobe US 7636097; [how the Painted Pixel Outline view option meets a trace](legal-constraints-interface.md#painted-pixel-outline)). Parameters stay global for the whole layer: no per-region, brush-painted, or localized tracing parameters (Adobe US 9972073 / US 10521889, to 2036). No gesture-driven path extraction between two user-picked points on detected edges (Adobe US 11257256, to 2040). The fitter stays the per-run Schneider fit with independent runs: no coordinated global least-squares smoothness solve across adjacent segments, no tangent-vector construction with angle/curvature thresholds placing segmentation points (Bending Spoons US 10212457 family, to 2036).

## Scanned-photo division

This entry is in [legal-constraints-scanning.md](legal-constraints-scanning.md#scanned-photo-division): Divide Scanned Photos detects once, on explicit request, on a still image, with fixed geometry and no content classification.

## Book scanning

This entry is in [legal-constraints-scanning.md](legal-constraints-scanning.md#book-scanning): Scan a Book to PDF finds pages once per explicit scan, with fixed geometry, and cuts them by rotation only.

## Text recognition

These entries are in [legal-constraints-scanning.md](legal-constraints-scanning.md#text-recognition) (design rules set 2026-11-16): recognition only on request with the user's engine and language; lines from a network's probability map, cropped as rectangles; the pixels under recognized text never erased or filled and no font identified; blocks from line spacing only; one run per line in searchable PDFs.

## Alignment guides and Align/Distribute

- **Alignment snapping snaps edges and centers only, never spacing** (September 2026, [record](patent-research-alignment.md), [design](alignment.md)). While a layer is dragged, Patchy may snap its edges and centers to other layers' opaque bounds, the selection, guides, the grid, and the canvas, and draw a line through the matched edge or center. It must never position a dragged layer equidistant between other layers or at a neighbouring pair's spacing, and must never show spacing or distance measurements during a drag (Adobe US 10782861, to 2036). Every edge and center of every moving layer is a snap source regardless of where the drag was grabbed (Adobe US 9250786 and its continuation US 10061496, to 2034). A whole-shape drag (Path Select, Ctrl in a shape tool; GitHub issue 695, 2026-11-11; a live polygon's center point, 2026-11-13, "Shape drag points" below; a pending pixel shape dragged by its inside, GitHub issue 716, 2026-11-13, the same call with its box as the one source rect) runs the same scan on the bounds of the moved shapes under the same rules: every edge and the center of each moved shape, never features chosen from the grab point. The snap search stays a plain linear comparison of edge coordinates against a tolerance, with no cursor guide line, reference-point distance index, or sorted candidate structure (Adobe US 9442623, to 2033). Targets are layer bounds and user-drawn geometry only, never objects detected inside a layer's pixels (Adobe US 11562488, to 2041). Keep the one-shot Align and Distribute commands out of the drag path.

## Perspective editing

- **Perspective Planes** (built; [record](patent-research-perspective.md), [design](perspective-planes.md)): until EP 2038848 lapses (about May 2027) every paste, clone stroke (source included) and paint stays on one plane, never continued onto the next, and planes come only from user input. A warp (not built) is quads and corner drags through a homography: no user-locked edge, line or point, no pins and no auto-straighten before 2033.

## Cylinder warp

- **Cylinder is one ordinary warp patch that shows the whole layer** (November 2026, [record](patent-research-cylinder-warp.md), [design](warp.md#cylinder)). Until 2043-07-12 (Adobe US 12307626): never several patches with a zero-width patch at a side edge, never content hidden or collapsed behind a computed silhouette, no cylinder handles or perspective control of its own, and never a re-render of a Photoshop `warpCylinder` record (it keeps Photoshop's preview), without a new claim read.

## Artboards

- **No artboard is chosen from edit history** (October 2026, [record](patent-research-artboards.md)): a new artboard's size and place come from the user's explicit input or from the artboard whose add button was clicked, never from the most recently edited artboard (Adobe US 8667406, to 2031-02-04). Angular snapping, cross-artboard change propagation and content reflow need a new review.

## Adjustment layers

- **Black & White mixes only the user's six weights** (October 2026, [record](patent-research-adjustments.md)). Never derive the weights or the gray from image content, such as an Auto button (Adobe US 7706606, to 2029), and never drive the weights from one control along a path (Apple US 9092893, to 2032), without a new review.
- **Vibrance's gain stays a fixed function of each pixel's own values** (claim comparison of 2026-11-02, [record](patent-research-adjustments.md)). Until 2032-03-22 (Apple US 8638338; continuation US 9639965 to 2028-09-29), never a slider that gives colors outside a protected color region the plain saturation amount and colors inside it an amount scaled by distance from reference colors (skin tones or any other), and never a nearest-reference-color search, without a new review. Hue/Saturation's band ranges keep Photoshop's pre-2007 range-and-falloff form. GEGL's `gegl:vibrance` (one chroma offset for every pixel) stays inside this boundary.
- **Photoshop 27's layers: Temperature and Tint, the newer Vibrance and the eyedropper are built; Clarity and Dehaze, and Grain are placeholders** (GitHub issue 802, claims read 2026-12-10 and 2026-12-14, [record](patent-research-adjustments-photoshop-27.md), [format](adjustment-kinds-photoshop-27.md)). Limits:
  - Temperature and Tint are two user sliders driving one fixed per-pixel map. Never, without a new review: a white balance chosen or estimated from the image (training images, Adobe US 11044450, to 2039-09-12), an automatic choice among color balance modes (Apple US 8885936, to 2033-04-27), a cast color measured from the image and removed by a luminance-weighted shift along one direction (Apple US 9099024, to 2033-05-16), colors matched between images or frames through this path (NVIDIA US 12462447, to 2044-02-26), or a color profile made from the slider white (Adobe US 7684080, to 2027-07-24).
  - The White Balance eyedropper only sets the two sliders from one clicked color (no second estimate, averaged or edge cast, or mode list: US 9099024).
  - The newer Vibrance keeps the Vibrance boundary above (a smooth hue weight, no color table).
  - Dehaze is not built as haze removal. Until 2031-06-23 (Microsoft US 8340461) and 2035-03-14 (Adobe US 9508126; US 9305339 to 2034-07-01, US 9508129 and US 9646364 to 2035-11-06): no transmission, haze thickness or atmospheric light estimated from the image, per pixel or per patch, and no trained haze model. A uniform veil amount set only by the user is the one form open without a new review.
  - Clarity is one fixed-radius local contrast term: lightness minus its blur, scaled by the slider and a fixed midtone weight. No base layer compression or range split (Adobe US 8831340 family, to 2034-11-06), no model image (MIT US 8081838, to 2029-12-10), and no edge-aware or multi-scale decomposition without a new sweep.
  - Grain is position-hashed noise with Amount, Size and Roughness. Until 2035-02-12 (Apple US 9652867): no film speed or ISO control, no grain field made by blurring and then unsharp-masking a noise field from one control value, no blend-then-average second pass.
- **Color Lookup applies only the table in the user's own file or a LUT file the user picks** (October 2026, [record](patent-research-adjustments.md)). Patchy reads the LUT text a `clrL` block keeps (`.cube`, `.3dl`, `.look`) and its embedded ICC device-link or abstract profile, and applies the table unmodified by fixed interpolation. A LUT file the user picks, in those formats only, is embedded in the user's document as Photoshop embeds it. Never ship, copy, recreate, fetch, or list by name the looks Photoshop or any third party bundles. An unedited `clrL` block is written back byte for byte. Never add, without a new review: LUT generation from image content, learned looks, look matching between images, table editing, or LUT export.

## Soft proof and gamut warning

- **Proof Colors and Gamut Warning stay the generic ICC view** (October 2026, record linked above, [design](cmyk.md)). One fixed transform through the user's chosen CMYK profile and rendering intent, and one flat fill for out-of-gamut colors, both from Little CMS, applied to the whole canvas view on the user's menu choice. Never add, without a new review: a view correction for a measured monitor, paper white or viewing condition beyond the ICC intents; a proof chosen or adjusted per region or from image content; automatic editing of pixels into gamut; learned gamut mapping.

## Prompt-driven image generation

- **OpenAI Image Tools results are plain pixel layers from the user's own prompt** (November 2026, [record](patent-research-generative.md), [design](openai-images.md)). Create sends the user's prompt and optional reference images with no mask and no selection input. Edit and Remove (re-checked 2026-11-06) send the visible image around the user's selection and `background: opaque`; Remove adds a mask from that selection only and a fixed instruction, and no reference images; Edit adds a markup overlay that only outlines that selection, the user's prompt with fixed instructions appended, and the user's reference images if any (decision of 2026-11-06, US 12573004; never a mask with references, never a mask and markup together); the result layer's mask is the selection captured at the click, grown and feathered only by the user's Edge blend amount. Never: detect an object in a result to make a mask (US 12462456); describe the document's elements to the service (US 12530821); generate or complete a prompt from image content or metadata (US 12579606); offer Expand sizes from a list of the model's output aspect ratios (US 12626423); crop and extend in one Expand, or rotate the image against the new canvas (US 2025/0124626); pick a command or mode from the mask's shape (US 12608858); keep a generative layer that stores its prompt, mask, seeds or variants for regeneration. Open decision for a later change, with the claim elements involved in the record (Edit and Remove as built take the cautious side): a transparent background in a selection-masked request (US 12462456). Decided 2026-11-06: Edit's markup request may carry reference images (US 12573004 claims 1 and 11; the encoders and model run on OpenAI's servers); a mask still never goes with references. Expand (built 2026-11-06) takes the new canvas only from the user's per-side pixel fields, only grows it, sends the frame with no mask, and adds a layer over the original that is opaque to a depth set by the user's Blend amount and then fades to clear over a fixed width (a feather, with the same per-channel mean tone offset as Edit); the original layer stays untouched underneath. Animate (built 2026-11-06) sends a prompt, optionally one image and never a mask, and opens the returned GIF's frames as plain layers (Full color, 2026-11-07: the frames as one PNG sheet cut into equal panels; see the record); it never runs generation over the frames of an existing animation (US 12573124). Describe (built 2026-11-06) shows a text model's description of the current image as text only: never copied into a prompt or sent with an image request (US 12579606), never a comparison of versions or the edit history (US 12579831). Seams (2026-11-06): only a mask dilation and feather set by the user's Edge blend amount and a per-channel mean tone offset; no learned border refiner (US 2026/0253186) and no gradient-domain blending without a new review. Animate's fixed sprite-sheet wrapper is constant text, never generated by a language model (AU 2023206192). Variations stay in the dialog, never in the document. Changing any tab needs a design re-check against the record.

## Watermark detection

- **Detect and embed only** (decided 2026-10-23; [watermarks.md](watermarks.md)): no remover or other model without a new decision. Adobe's MIT TrustMark models are the one exception to the Adobe-assets rule in [legal-licensing.md](legal-licensing.md): on request, never bundled, rehosted unchanged with Adobe's LICENSE.

## Canvas context menus

Moved to [legal-constraints-interface.md](legal-constraints-interface.md#canvas-context-menus).

## Layers panel filter

Moved to [legal-constraints-interface.md](legal-constraints-interface.md#layers-panel-filter).

## Home Screen recent files

In [legal-constraints-interface.md](legal-constraints-interface.md#home-screen-recent-files) (GitHub issue 750, decided 2026-11-26): one flat recent list, one cached picture of one size per file.

## Assets panel

In [legal-constraints-interface.md](legal-constraints-interface.md#assets-panel) (GitHub issue 751, decided 2026-11-26): one whole local file per asset, no tie to its source or placed copies, nothing synced or suggested.

## Shape drag points

Moved to [legal-constraints-interface.md](legal-constraints-interface.md#shape-drag-points).

## Crop interaction

- **Move Image Under Crop Box is built within these limits** (GitHub issue 699, claim comparison and decision of 2026-11-11, [record](patent-research-crop.md), [design](crop-tool.md#move-image-under-crop-box)). The mode is off by default; with it on, the crop box keeps its place on screen and the view pans and turns behind it. Apple's 2011 family (six US patents and NL 2009172, all in force) describes a crop box that keeps its place on screen while the image pans, zooms and turns behind it. In either mode the Crop tool keeps these limits: a rotation of the box, the view or the image never changes the zoom or the box size, and nothing tests whether a canvas edge shows inside the box (US 9158455, to 2033-09-21; US 9767535, to 2031-07-12; BlackBerry US 9201566, to 2033); no zoom follows a box change by itself, during the drag or after it, and a re-centering only pans (US 10546366, to 2031-07-12; ByteDance US 12008684, to 2041); one overlay, the user's choice, for every gesture, never a finer grid for turning than for moving (US 10762601, to 2031-07-12); the outside of the box is drawn the same way during a gesture and after it (Brother US 11699416, to 2035-10-12); no snapping to preset ratios (Google US 10101891, to 2036), no horizon detection and no rotation dial (Apple US 9569078 family, to 2033). The mode itself is what claims 14 and 15 of US 11532072 and claims 4 to 7 of US 11120525 (both to 2031-07-12) and NL 2009172 (to 2032-07-11) add to a ratio list and a translucent shield, both of which Patchy already has. No design limit separates the mode from those claims; what differs is that Adobe's Lightroom 1.0 guide described it in February 2007, four years before the family's priority date. Decided 2026-11-11: the mode is built, and for those three it rests on the earlier publications E1 to E4 of the record, the same kind of decision as the composite-preview one of 2026-10-20 ("Interactive previews" above). `ui_crop_move_image_keeps_the_recorded_limits` fails when the zoom, box-size, one-overlay, same-outside or no-snapping limit is broken, and `ui_crop_move_image_recenters_by_pan_after_handle_drag` when the re-centering does more than pan. Re-check 2031-07-12, 2032-07-11 and 2033-09-21.
- **The Crop Straighten line is built within these limits** (GitHub issue 702, compared and decided 2026-11-11, [record](patent-research-crop.md#straighten-by-a-drawn-line-github-702), [design](crop-tool-straighten.md)). Sony JP 4640470 B2 (Japan; in force per its register, read 2026-11-11, to 2028-08-18) claims a line derived from the user's drag and the displayed image's tilt corrected from it against a reference line; the gesture has every element, and so does the Ruler's Straighten Image as it ships. What differs is that Lightroom 1.0's guide (February 2007) and Photoshop's measure line with Rotate Canvas > Arbitrary (since 5.5) described it before the 2008-08-18 filing. Decided 2026-11-11: built, resting for that patent on those publications (E5, E6). It keeps the limits above and turns the box once, on release, never while the line is drawn. Re-check 2026-12-10 (fee) and 2028-08-18.

## Format, copyright, trademarks, and assets

Moved to [legal-licensing.md](legal-licensing.md#format-copyright-trademarks-and-assets).
