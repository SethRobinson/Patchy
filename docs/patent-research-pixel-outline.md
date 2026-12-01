# Painted Pixel Outline: patent research record

Engineering research record for View > Show > Painted Pixel Outline (GitHub discussion 745; design in [painted-pixel-outline.md](painted-pixel-outline.md)), December 1, 2026, made before any code. The binding summary lives in [legal-constraints-interface.md](legal-constraints-interface.md#painted-pixel-outline); read that first. This is an engineering record of the design and of the published patents considered.

## Design compared

A view option, off by default. While it is on, the canvas draws a one-color line of fixed screen width around every area of the active layer whose stored alpha (times its enabled masks) is above zero, down to one pixel. The line lies outside the area. Zoomed out, a block of pixels counts when any pixel in it does, so a lone pixel keeps a mark. The document, its rendering, the checkerboard and saved files do not change. Nothing is animated, detected, classified, selected or deleted, and the option is the same for every layer.

## Sweep

- USPTO Patent Public Search ([patent-research.md](patent-research.md#reading-patent-text)), 2026-12-01, full text of issued US patents. Queries paired outline, contour, border or highlight with non-transparent pixels, stray, isolated or residual pixels, low or nearly transparent alpha, alpha channel defects, constant width on screen and zoom; title and abstract queries covered alpha or transparency with displaying, visualizing or indicating, also limited to Adobe; assignee queries covered Serif, Corel, Celsys and Canva. Three queries ran on published applications. Results were read by title, and the closest by claim (below).
- Web searches on outlining non-transparent pixels, highlighting stray pixels and zoom-independent alpha overlays. They led to US 2014/0002487, the published application of US 9865230, and to the earlier publication below.
- No patent that claims outlining a layer's non-transparent pixels was found.

Limits of the sweep: no class sweep, no foreign families, and several proximity queries returned nothing in the forms tried, so it is not exhaustive. Fee status was not read.

## Findings

Claims read from the USPTO service on 2026-12-01. Unless a line says otherwise, an end date is the filing date plus 20 years plus the term adjustment the service reports, before any terminal disclaimer.

- **Microsoft US 9865230 B2, "Animated visualization of alpha channel transparency"** (filed 2012-07-02, adjustment 549 days, to about 2034-01-02). All claims read. Independent claims 1, 8 and 15 each require a partly transparent image shown over a background pattern made for inspecting alpha, with that pattern animated so that it appears to move (claim 8 adds zooming the image without the pattern). Patchy's checkerboard does not move and the outline is a static line in front of the image: no background pattern is altered or animated.
- **Adobe US 7636097 B1 (image tracing)**: see the next section.
- **Adobe US 7181687 B2, "Previewing the effects of flattening transparency"** (filed 2002-06-27, adjustment 571 days, so a term to about 2024-01-19). Claims 1 and 42 were read in part. Both concern a preview of a process that flattens a document's transparent vector objects. The outline previews no such process. The claims of its relative US 7827485 were not read.
- **Read at claim 1 only**: Canva US 12430831 (a text effect made of a stroke, a transparent fill and a shadow), Corel US 7386169 (tracing and clustering edge pixels of an image), Adobe US 11348246 and US 11694334 (finding a vector object from points the user gives, through a mask and a polyline), Adobe US 10922860 (line drawings from neural networks) and Adobe US 12499520 (a model that marks errors in generated content). The outline applies no text effect, traces and clusters no edges, finds no object and runs no model.

Earlier publication of the technique: Loreen Leedy, "Cleaning up stray pixels in Photoshop", studioloreen.blogspot.com, March 30, 2009 (page read on 2026-12-01): a Stroke layer style, 3 to 5 pixels, outside, in a bright contrasting color, put on a layer to show its stray pixels and removed afterwards.

## Image tracing (US 7636097)

The "Vector tracing" entry of [legal-constraints.md](legal-constraints.md#vector-tracing) keeps overlay and outline renditions of a trace's source out of the trace preview and off the canvas until 2028-02-28. All 19 claims were read for this option. The service reports an adjustment of 433 days, which gives 2027-04-24; the entry keeps the later date recorded in August 2026.

- Claims 1 and 13 require a trace of a first image, the first image and its trace displayed overlapping, a displayed selector that indicates several configurations of the first image, the user's selection from it, and the first image produced in that configuration for the overlapping display. Neither requires detecting a modification or re-tracing.
- Claim 11 requires the overlapping display with a selectable rendition of at least one image, a kept trace object that holds the trace parameters, and re-tracing in real time after a parameter changes, with both images displayed overlapping again.
- Claims 4, 6 and 16, which depend on 1 and 13, add an outlined configuration of the trace.

The August 2026 record had put modification detection and re-tracing into claim 1. They are in claims 7 to 9, 11, 12 and 17 to 19. [patent-research.md](patent-research.md) is corrected.

How the option meets a trace:

- **In the trace dialog**: its preview draws only the traced result and has no outline option.
- **On the canvas while the dialog is open**: every canvas stops drawing the outline until the dialog closes.
- **After a trace**: the trace hides its source layer, and a hidden layer gets no outline. The frontmost traced shape becomes active and gets the same outline any active layer gets.
- **A source the user shows and selects again** gets that outline too, possibly with the trace visible above or below it. The option keeps no link between the two layers. It is an on/off command for whichever layer is active, not a selector of configurations of the first image; the layer itself is drawn as before. It keeps no trace object and never re-traces.

So the option adds no configuration selector (claims 1 and 13) and no kept trace object or re-tracing (claim 11). The entry's limit on renditions of the source stays as it is for the trace feature: nothing there may show, offer or keep an outline or overlay of the source.

Watch items: the parts of the sweep listed under its limits, before the option gains another kind of mark; US 7636097 at 2028-02-28.
