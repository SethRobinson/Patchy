# Vector PSD encodings (observed, Photoshop 27.8)

Split from [vector-tools.md](vector-tools.md): the on-disk shapes of shape and fill layers, vector masks, strokes, live shapes and document paths, pinned by the fixtures in [vector-fixtures.md](vector-fixtures.md). Compatibility contract: [ps-compat.md](ps-compat.md).

Codec: src/psd/psd_vector.cpp (vmsk/vsms, SoCo/GdFl/PtFl, vstk, vogk, path
resources); model: src/core/vector_shape.hpp.

## Shape and fill layer structure

- A shape layer is an ordinary layer record carrying a fill content block
  (`SoCo` solid / `GdFl` gradient / `PtFl` pattern) plus a `vmsk` vector
  mask block; live shapes add `vogk` (+ a 4-byte `vowv` = u32 2 beside it;
  PS wrote vowv for rect and line kinds but not ellipse; Patchy writes it
  with every vogk); stroked shapes add `vstk`.
- **Two hard open-refusal rules** (byte bisection with COM open tests; the
  rule text and regression-test names live in ps-compat.md):
  1. Every `PtFl` fill or `vstk` stroke pattern id MUST resolve in the file's
     `Patt`/`Pat2`/`Pat3`. `collect_referenced_pattern_ids` collects vector
     and style ids; missing tiles get 1x1 transparent placeholders.
     `PatternStore::adopt` heals placeholders on re-pick.
  2. Partial `vogk` group coverage is rejected. `origination_covers_path_groups`
     gates writing vogk/vowv; import drops partial blocks. Resaves use PS's
     plain-path fallback.
- Color channels are EMPTY: bounds (0,0,0,0), 2-byte compression markers
  including transparency -1. Readers rasterize vectors; writer:
  src/psd/psd_layer_records.cpp. Raster masks retain their own channels.
- Layer record flags: bit 3 + **bit 4** (0x18; bit 4 = "pixel data
  irrelevant"); write both on shape/fill layers.
- `lnsr` = 'cont' for content layers ('bgnd' for Background). PS names:
  "Color Fill 1" (path-created), "Rectangle 1", "Ellipse 1", "Line 1".
- A plain fill layer is the same structure with an empty or absent `vmsk`.
- `vscg`: content key (SoCo/GdFl/PtFl, 4 bytes), descriptorVersion 16, paint.
  Without a fill block, vstk `fillEnabled=true` uses this paint as FILL,
  independent of stroke paint. Otherwise Fill is None; vscg supplies stroke
  paint only when vstk lacks strokeStyleContent. Untouched vscg/vmsk/vsms
  stay verbatim. Edits write SoCo/GdFl/PtFl + vstk + vmsk, retaining gradient
  settings and unmodeled paint fields. Missing vstk/path or unparseable
  required paint locks as "unparsed". Tests: `psd_legacy_vscg_*`.

## Shape pixels in Photoshop CS files

How a file stores a shape layer's pixels depends on the Photoshop that wrote it
(a scan of the local corpus, December 2026, GitHub #783):

- **Photoshop CS and ImageReady 8 (2003)**: the record covers the whole canvas
  and its color and transparency channels hold the fill everywhere, opaque.
  The path's coverage exists only as the baked plane in channel -2: a 20-byte
  mask section, flags 0x08 (bit 3, no parameters), default color 0, rectangle
  = the path's hull grown about a pixel and not clipped to the canvas (it can
  lie wholly outside). Layer flags 0x08, without bit 4.
- **CS3 and later**, when they store pixels: the pixels are already cut. The
  stored alpha equals the baked plane byte for byte and the record's rectangle
  is the plane's (CS5, CS6, CC and CC 2017 files). With a `vstk` block (CS6 on)
  the pixels are the finished shape, stroke included, so their alpha can
  exceed the plane.
- Reader rule (`cut_uncut_shape_pixels_to_baked_plane`, src/psd/psd_vector.cpp):
  a shape layer with no `vstk`, an enabled path and a plain bit-3 plane (no
  mask parameters, no real-user-mask fields, not disabled) whose stored alpha
  exceeds the plane anywhere has the CS layout. The layer's pixels become the
  fill over the plane's rectangle with the plane as their alpha, so it holds
  what a later Photoshop would have stored and stays Photoshop's render
  (`kVectorRasterStatusPhotoshop`). The plane is used instead of a redraw of
  the path because it is the coverage Photoshop composited with: the result
  matches the file's saved composite to the pixel, anti-aliasing included.
  Cut pixels never exceed their plane, so every other layout is left exactly
  as read.
- The stored pixels end at the canvas while the plane holds the whole shape.
  A move translates a shape's pixels without redrawing it, so pixels cut only
  where they were stored showed a straight edge at the old canvas border once
  the layer moved. A **solid** fill is therefore completed past the stored
  pixels with the fill's color. A gradient or pattern fill is known only where
  it was stored: when its plane runs past the stored pixels the layer is left
  empty and `finalize_vector_layers` draws the shape from its path. The same
  happens for a plane with default color 255 (coverage everywhere outside its
  rectangle) and for one over 64 million pixels.
- Without the cut each shape filled its whole layer and the top one hid the
  document. An ordinary layer's vector mask in these files has the same plain
  bit-3 plane; it is dropped and the mask is drawn from the path, as before.
- Saved again, the shape is the modern record (empty channels, flags 0x18, no
  mask section), which Photoshop draws from the path.
- Checked with four ImageReady 8 files of the reporter's (December 2026, kept
  outside the repository). Against the composite saved in each file the open
  is exact on 99.8% of the pixels in the two files with few layer effects, and
  nearer to it than Photoshop 2027's own flatten of the same file on three of
  the four. Photoshop 2027 opens Patchy's saves of all four without a
  warning; its flatten of a save equals its flatten of the original on three.
  On the fourth it draws one shape's Drop Shadow and Bevel edge darker for the
  modern record than for the 2003 one (it does the same for a save made
  before this rule existed), which is Photoshop's own difference between the
  two layouts, not something the save loses.
- Tests: `psd_cs_shape_layer_pixels_are_cut_by_the_baked_plane`,
  `psd_cs_shape_layer_cut_leaves_other_layouts_alone`,
  `psd_cs_shape_layer_past_the_canvas_keeps_its_whole_shape` (generated
  fixtures).

## vmsk / vsms (vector mask path)

- Payload: u32 version = 3, u32 flags (bit 0 invert, bit 1 not-linked, bit 2
  disabled), then 26-byte path records, padded to even length. `vsms` is a
  legacy alternate (same payload; PS 27.8 writes `vmsk`): read both, write
  vmsk.
- Record order: one selector-6 record (fill rule; observed all zeros), one
  selector-8 record (initial fill; u16 observed 0), then per subpath a length
  record followed by its knot records.
- Length record (selector 0 = closed, 3 = open), after the u16 selector: u16
  knot count; u16 combine op (**0 = xor, 1 = add/union, 2 = subtract,
  3 = intersect**); u16 fill-rule field (+6); 4 zero bytes; u32 shape-group
  index (0,1,2,... in file order; ties the group to its `vogk`
  keyOriginIndex); 10 zero bytes.
- **Compound groups** (several contours sharing one group index: a donut,
  Convert to Shape glyphs, custom-shape stamps; pinned by byte-patched
  probes): the group's LEAD record carries the op and the +6 field (1 = fill
  the group even-odd, 2 = nonzero winding; PS's own compound shapes write 2);
  every CONTINUATION record carries op 0xFFFF and +6 field 0. A continuation
  written with its own op and +6 field 1 is a separate united contour: PS
  fills such a donut solid. The writer emits the continuation form for any
  subpath sharing the previous subpath's `shape_group` (lead: its op, +6 = 1,
  matching the renderer's even-odd group rule); the reader gives a 0xFFFF
  continuation its lead's op. PS resaves the +6 = 1 lead unchanged. Nonzero
  is not modeled: an untouched +6 = 2 layer re-emits verbatim, an edited one
  regenerates as even-odd (differs only for same-winding nested contours).
  Fixtures: [vector-fixtures.md](vector-fixtures.md).
- CS4-era files use the same grammar: leads op 1 / +6 = 2, cutouts UNSET
  (0xFFFF, +6 field 0), group index 0 on every record (Flat-filter-list.psd).
  A 0xFFFF record whose group differs from the previous record's maps to xor
  (parity fill). Pinned by `psd_legacy_vmsk_unset_combine_op_fills_by_parity`;
  real-file coverage rides `psd_16_bit_flat_filter_list_loads_if_available`.
- Knot records: selector 1 (closed smooth/linked), 2 (closed corner), 4
  (open smooth), 5 (open corner). Three coordinate pairs, each (y then x),
  each value i32 8.24 fixed point as a FRACTION of the canvas dimension
  (y/height, x/width). Pair order: **control toward the PREVIOUS anchor (in),
  then the anchor, then the control toward the NEXT anchor (out)**, pinned
  numerically against PS's live-ellipse knots and a rule-distinguishing donut
  render. Corner knots store all three pairs equal when no handles.

## Render semantics (pinned by fixture BMPs)

Implemented by src/core/vector_raster.hpp:

- Within one subpath the fill rule is EVEN-ODD (pentagram center hollow).
- Subpaths combine SEQUENTIALLY by their op over accumulated coverage:
  add = union, subtract = remove, intersect = keep common, xor = toggle. Ops
  act between subpath groups; coverage does not even-odd across groups
  (overlap of two add rects stays filled).
- First-subpath op: Subtract first = full canvas minus the shape
  (accumulator starts full); Add/Intersect/Xor first = exactly the shape.
- Open subpaths fill their implied closing chord. An empty path means "cover
  everything" (the fill-layer rule).
- Contours sharing one group index fill EVEN-ODD together (pinned by
  `patchy-compound-group.bmp`: holes for same- and opposite-winding inner
  contours, inner-first order, and a nested island).

## SoCo / GdFl / PtFl (fill content)

All are u32 descriptorVersion 16 + a descriptor with class `null`:

- `SoCo`: `Clr ` object, class `RGBC`, keys `Rd  `/`Grn `/`Bl  ` doubles.
- `GdFl` (defaults omitted; captured non-default set):
  `gradientsInterpolationMethod` enum
  `gradientInterpolationMethodType`=`Gcls`, `Angl` UntF #Ang, `Type` enum
  `GrdT`, `noisePreSeed` long, `Grad` object class `Grdn` name "Gradient":
  the same Grad shape the layer-style parser (`parse_gradient`) reads (Nm,
  GrdF=CstS, Intr doub 4096, Clrs list of Clrt, Trns list of TrnS).
- `PtFl`: `Ptrn` object {`Nm  ` TEXT, `Idnt` TEXT guid}; scale/phase omitted
  at defaults. Pattern tiles ride the document-global `Patt` block.

## vstk (stroke)

The reader also accepts the four-character class `Strk` with the same keys, which
Photoshop opens as a shape (psd-tools' `issues/issue397.psd`). An imported shape keeps
Photoshop's stored pixels unless they lie wholly off the canvas while its path
lands on it; then `finalize_vector_layers` redraws it from the path, as Photoshop
does (that file's raster sits at 2352, 1548 on a 240x186 canvas). A shape with
Feather or Density is redrawn too: the stored pixels hold neither
([why](vector-tools-appearance.md#feather-and-density-in-files-photoshop-saved)).
Uncut pixels from Photoshop CS are cut by their baked plane first
([above](#shape-pixels-in-photoshop-cs-files)).
Patchy writes:

u32 descriptorVersion 16 + descriptor class `strokeStyle`, 16 items in this
exact order (PS-canonical): strokeStyleVersion (long 2), strokeEnabled,
fillEnabled, strokeStyleLineWidth (#Pxl), strokeStyleLineDashOffset (#Pnt),
strokeStyleMiterLimit (doub 100), strokeStyleLineCapType,
strokeStyleLineJoinType, strokeStyleLineAlignment (Butt/Round/Square,
Miter/Round/Bevel, Inside/Center/Outside enums), strokeStyleScaleLock,
strokeStyleStrokeAdjust, strokeStyleLineDashSet (VlLs of UntF `#Nne`; dash
lengths in stroke-width multiples), strokeStyleBlendMode (enum `BlnM` as
FULL stringID "normal"), strokeStyleOpacity (#Prc), strokeStyleContent
(Objc solidColorLayer/gradientLayer/patternLayer, same shapes as the fill
content blocks), strokeStyleResolution (doub 72; converts point-based
widths). Full enum spellings in src/psd/psd_vector.cpp.

## vogk (vector origination / live shapes)

u32 version 1 + u32 descriptorVersion 16 + descriptor class `null` holding
`keyDescriptorList` (VlLs), one entry per live subpath group. Entry items in
captured order (kind-dependent):

- Rect (keyOriginType 1): keyOriginType, keyOriginResolution,
  keyOriginShapeBBox (unitValueQuadVersion 1 + Top/Left/Btom/Rght UntF
  #Pxl), keyOriginBoxCorners (rectangleCornerA..D points), Trnf (xx,xy,yx,
  yy,tx,ty doubles), keyOriginIndex.
- Rounded rect (type 2): the rect set plus keyOriginRRectRadii
  {unitValueQuadVersion, **topRight, topLeft, bottomLeft, bottomRight** UntF
  #Pxl; note the order} inserted after keyOriginResolution.
- Ellipse (type 5): the rect set minus keyOriginBoxCorners.
- Line (type 4): keyOriginType, keyOriginResolution, keyOriginShapeBBox,
  Trnf, keyOriginLineEnd, keyOriginLineStart, keyOriginLineWeight,
  keyOriginLineArrowSt/ArrowEnd, keyOriginLineArrWdth/ArrLngth,
  keyOriginLineArrConc, keyOriginLineWidthArrowUnitPixels/
  LengthArrowUnitPixels, keyOriginBoxCorners, keyOriginIndex. Arrow keys
  come from the plain line's defaults (not COM-authored); Patchy-authored
  arrows were verified by reopening in PS. ArrWdth/ArrLngth are doubles,
  ArrConc a long percent; PS 2026 reads back what Patchy writes (pixels,
  flags true, up to 30000 px: [limits](vector-tools-lines.md#arrowhead-size-limits);
  and a hand-patched 500/1000 with flags false) through
  `executeActionGet`. `changePathDetails` over COM did not regenerate a
  line (November 2026), so how PS draws flag-false sizes is unprobed.
- App-level (`executeActionGet`) path-drawn subpaths report keyActionMode
  entries instead of live-shape data.
- Polygon (type 8; PS 2027, GitHub #797, the reporter's two 5-sided polygons):
  keyOriginType, keyOriginBoxCorners (the outline's tight box), keyOriginPolySides,
  keyOriginPolyCornerRadius (px; absent when 0), keyOriginShapeBBox,
  keyOriginPolyPreviousTightBoxCorners, keyOriginPolyTrueRectCorners (the SHARP outline's
  box), keyOriginPolyPixelHSF 1, Trnf identity, keyOriginIndex, keyOriginResolution. The
  shape is the regular polygon with its first vertex up, stretched so the sharp outline fills
  TrueRect (129 x 124 and 153 x 168 there: not square), each corner then a circular arc of the
  radius in document space (two knots a corner, arc handles (4/3) tan(turn/4) r), starting at
  the top corner's arc start, clockwise. Patchy's generator reproduces both to 0.001 px.
  `live_polygon_from_photoshop_record` reads only that form (a Trnf other than identity, a
  star ratio, smooth corners or indents, or a pixel aspect other than 1 stay Custom), and
  the reader keeps it only when the stored path matches (`live_polygon_matches_group`); the
  writer puts the record back while the parameters still equal it and writes none for a
  changed or Patchy-made polygon. Unprobed: stars, rotation, even side counts' orientation;
  COM cannot make or change a polygon (`changePathDetails`: "program error", December 2026).
- Polygon/triangle (type 7; PS 2026, November 2026, seen only on an unrotated
  3-sided shape in a third-party file): keyOriginType, keyOriginBoxCorners,
  keyOriginPolySides, keyOriginShapeBBox (the outline's tight box; no
  unitValueQuadVersion), keyOriginPolyPreviousTightBoxCorners,
  keyOriginPolyTrueRectCorners, keyOriginPolyPixelHSF (1.0), Trnf (a
  non-identity scale), keyOriginIndex, keyOriginResolution last; a resave adds
  keyOriginMaxPolyOuterCornerRadius. PS's terminology also lists
  keyOriginPolyStarRatio (percent), keyOriginPolyCornerRadius,
  keyOriginPolySmthCrns and keyOriginPolySmthIndnt. Unprobed: COM cannot
  author one (`Mk` contentLayer with the `polygon` or `triangle` shape class
  fails with "program error"; a work-path `setd` too), and `changePathDetails`
  with those keys returns but changes nothing, so star, rotation and stretch
  are unknown. Type 7 reads as Custom (raw descriptor kept).

Live-shape knot constructions (kappa handles, corner orders):
src/core/vector_live_shapes.hpp.

## Patchy's star resource

A star with an Inner radius or curved sides (GitHub #820,
[vector-tools-polygons.md](vector-tools-polygons.md#a-stars-inner-radius-and-curved-sides)) has
no Photoshop record and no vogk entry. Its layer is an ordinary shape layer (vmsk path, fill,
stroke), and its live parameters travel in plug-in image resource 4215
(`kImageResourcePatchyStarShapes`): `'PtcG'`, u16 version 1, u16 reserved 0, u32 count, then count
76-byte entries of u32 `lyid`, the box as four f64 (left, top, right, bottom), i32 sides, i32 star
inset, f64 first-vertex angle in radians, f64 corner radius, f64 inner radius, i32 left curve,
i32 right curve; each f64 is an IEEE 754 binary64 written big-endian. The curves are -200..200
(GitHub #824; -100..100 in Patchy 1.52, which ignores the whole record when one is past its
range, so its stars open there as plain paths).
`prepare_compound_vector_psd` gives such a layer a `lyid`. Only a layer whose one outline is
exactly what its star parameters generate gets an entry, so every other document writes no
resource and the bytes it always wrote. `apply_star_shape_resource` runs before the vector
layers are finished: a malformed record is ignored as a whole, and an entry is skipped when its
layer is gone, shares its id, already has live parameters or parts, or its outline is no longer
the star the entry generates (`live_polygon_matches_group`). Photoshop 2027 (28.0) opens the
test's file without a prompt, four shape layers kept (December 2026); it may drop the resource
on a resave, and the star is then a plain path. Test:
`psd_star_inner_radius_and_curves_use_plugin_resource`.

## GdFl gradient fill geometry (probe5c/5d/5e)

- Linear span = the CENTER CHORD of the aligned bounds:
  min(w/|cos a|, h/|sin a|), centered on the bounds center (measured within
  0.5 px at angles 0/20/37/60/75/90). Layer-style overlays deliberately keep
  their corner-to-corner projection (GradientSpanBasis::LayerProjection);
  the two agree at exact axis angles. Pixel-corner sampling, the whole-pixel
  ends, and a maskless fill layer aligning to its user mask's visible bounds:
  [gradients.md](gradients.md), "Gradient fill layer geometry".
- Classic easing applies even to TWO-stop ramps: per-segment catmull-rom
  with duplicated virtual endpoints (f(t) = 0.5t + 1.5t^2 - t^3 for a plain
  2-stop ramp), scaled by smoothness/4096. The OPACITY ramp eases
  identically. Midpoints are the piecewise-linear law through
  (midpoint, 50%) and apply BEFORE the ease.

## Stroke rasterization (winding, lattice, bounds)

- Multi-group closed paths stroke their resolved Boolean boundary, removing
  interior seams. Split intersections and side-fill tests form directed contour
  walks for the existing stroker. Editable paths and PSD blocks stay intact.
- Aligned dashes retain original-width caps; zero-length dots carry their
  path tangent. Geometry, tests and residuals:
  [vector-fixtures.md](vector-fixtures.md).
- An Inside or Outside stroke shares the path's edge pixels with the fill
  (beside it or inside it, never stacked as independent coverage); rule and
  Photoshop probes:
  [vector-tools-appearance.md](vector-tools-appearance.md#fill-and-stroke-on-shared-edge-pixels).
- The stroker builds the band as a union of per-segment quads plus join/cap
  wedges under the nonzero rule; every loop must carry the SAME orientation
  (append_outline_loop normalizes by signed area), or an opposite-winding
  wedge cancels the quads it overlaps
  (stroke_arc_band_has_no_winding_notches).
- subpath_polyline snaps every vertex (anchors included) to the flattener's
  1/256 lattice so sub-quantum micro-segments cannot seed miter spikes
  (limit 100 admits turns to 178.85 degrees). The coverage band is sized
  from the emitted outline's true hull; stroke curves flatten through the
  same adaptive flatten_cubic as fills. Pinned by
  stroke_bezier_circle_is_translation_stable,
  stroke_miter_spike_stays_in_bounds,
  stroke_curve_is_insensitive_to_sub_quantum_anchor_jitter, and the
  circle-nonlattice entry of stroke_golden_digests_are_stable.
- Known gap: PS's `strokeStyleMiterLimit` 100 (a bare doub, not #Prc) may
  be a percentage rather than the SVG-style ratio Patchy reads; settle with
  a COM probe of an acute mitered corner at limit 100 vs 4.

## Interior effects vs the vector stroke

Overlays cover the fill plane only and the vector stroke composites above
them; the calibration and renderer notes live in
[layer-effects-render.md](layer-effects-render.md).

PS's baked derived plane (mask flags bit 3) holds UNFEATHERED path coverage;
the feather applies at render. Patchy bakes its own feathered cache: the
raster mask's gaussian (mask_feather_blur) but NOT canvas-clamped: a path
ending on the canvas edge fades there (photoshop-vector-mask-feather.psd).

## Vector masks on layers (mask data section, channels)

- Vector-mask-ONLY layer: no mask section or channel, except on an adjustment
  layer ([psd-layer-blocks.md](psd-layer-blocks.md#adjustment-records)).
- Raster + vector masks: the 20-byte section holds the raster mask
  (channel -2); the vector mask stays in vmsk.
- A SHAPE layer's own path carries the same parameters
  (photoshop-shape-feather.psd, PS 27.9): section flags 0x18, derived plane =
  plain path coverage (hull +-1), and only the SET parameter bits (feather
  alone 27 -> 28 bytes padded, density alone 20). Model:
  `VectorShapeContent::feather/density` (reader drops the derived plane).
  Render (BMP-pinned): feather blurs the WHOLE rendered shape, stroke
  included, unclamped at the canvas (`feather_shape_raster`); density shows
  the fill everywhere at (255 - density)/255 (`apply_shape_density`), or with
  a stroke the stroke's paint, over the canvas and the fill
  ([vector-tools-appearance.md](vector-tools-appearance.md#density-with-a-stroke)).
- Density/feather use the parameters form: section flags bit 4, then a
  parameter flags byte (bit 0 user density u8, bit 1 user feather f64, bit 2
  vector density u8 raw, bit 3 vector feather f64 BE), values in that order.
  With a vector parameter set PS ALSO bakes a derived plane into -2 (section
  flags bit 3, section rect = baked rect).
- Raster + PARAMETERIZED vector mask (photoshop-both-masks-params.psd): a
  48-byte section. -2 is PS's COMBINED render (flags 0x18); the painted mask
  is channel -3, sized by the real-user-mask fields (flags u8, default u8,
  rect), which sit BEFORE the parameter byte (Adobe's spec says after).
  Patchy loads -3 as the mask and drops -2. Real fields need bit 3 or no
  bit 4 (PS reads Patchy's 40-byte painted all-four form parameters-first).
- Raster-mask density/feather (photoshop-user-mask-params.psd): PS sets bits
  0/1 singly, pads the section to a multiple of 4, keeps -2 the PAINTED
  plane. Both apply at render (LayerMask::density/feather): density as the
  vector mask's; feather = gaussian sigma = feather px
  (feathered_layer_mask), edge-clamped at the canvas (feather_canvas).
- Zero-area -2/-3 raster masks remain empty gray8 LayerMasks; default color
  supplies coverage everywhere. Never substitute derived vector coverage.
  Save the mask record and empty raw -2 channel on pixel, shape, adjustment,
  and group layers, retaining bounds, density, feather and disabled/link
  state. Tests: `psd_empty_user_masks_*`, `psd_empty_real_user_mask_*`,
  `psd_testy_legacy_fills_and_masks_round_trip_if_available`.
- COM gotchas: vectorMaskFeather/Density setd needs the vector mask path
  selected first; feather needs its OWN setd call.

## Document path image resources and PSB

Resource-id constants live in src/core/document_path.hpp.

- Saved paths: resources 2000..2997, resource NAME = path name, payload =
  raw 26-byte record stream (selector 6, selector 8, then subpaths; the vmsk
  grammar WITHOUT the version/flags header).
- Work path: resource 1025, same payload, no name.
- Clipping path selector: resource 2999: pascal path name (even-padded) +
  4 zero bytes + 0x01 (trailing bytes recorded verbatim; re-emit as
  captured).
- PS re-sorts/upserts these like any resource; Patchy preserves unknown ones
  wholesale.
- PSB: all vector keys use the 8BIM signature + 4-byte length form (none are
  in the 8-byte-length set, `tagged_block_length_is_u64` in
  src/psd/psd_io_common.cpp). Fixture: photoshop-shape.psb.
