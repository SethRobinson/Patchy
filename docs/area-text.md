# Text inside shapes

Area text owns a copy of one closed Bézier contour. The Type tool gives existing
text priority, then the targeted path, then an eligible visible shape under the
pointer. Editing the source shape does not change the text boundary. Text that runs
along a path or a shape's edge is [text on a path](path-text.md): a click on the line
itself starts that, a click inside the shape starts area text.
While editing, the frame's corner and side handles scale its contour about the opposite
corner or side (a side handle along one axis only; [text-tool.md](text-tool.md), issue 684).

## Native geometry

Photoshop COM captures use self-authored documents and Arial, with independent
flattened renders saved after the layered PSD. The text descriptor's
`textShape[0].path` accepts rectangles, triangles, ellipses, concave outlines and
self-intersections. Supplying multiple path components or multiple subpaths in a
component retains only the first contour: a second inner rectangle does not create
a hole, and a second disconnected rectangle does not receive overflow. Combine
operations on discarded components do not change this behavior. The retained
contour is independent of the original path or shape.

The committed `photoshop-area-{triangle,concave,ellipse}.psd` files were generated
through Photoshop's Action Manager. They contain black Arial 24 px text inside a
boundary with document origin (80,60) and extent 500 by 400 px. Text is eight
repetitions of `One two three four five six seven eight nine ten.` separated by
spaces. The concave contour is
`(0,0),(500,0),(500,400),(320,400),(320,150),(180,150),(180,400),(0,400)`.
Its first five lines occupy the whole width; subsequent lines fill the left span
then the right span on each baseline. The triangle has vertices
`(250,0),(500,400),(0,400)` and line lengths
`4,10,14,17,19,26,24,31,33,36,40,46`, including trailing spaces. Hidden text remains
in the story. Native triangle captures at 8, 16 and 32 bits have identical geometry.

The first Arial 24 px triangle baseline is 74.78372 px below the frame origin;
following baselines advance 28.8 px. Rectangle and ellipse first baselines are
17.18372 px. Probes at 12, 24, 48 and 96 px establish the cap-height first baseline
and the band covering approximately 90% of cap height above the baseline.
Descenders may overhang. Typography otherwise uses existing text capabilities.

The mixed-size triangle changes characters 12 through 39 to 48 px. Its native
line lengths are `4,10,10,10,24,37,39,44`, with baselines
`74.78372,132.38373,189.98373,247.58374,305.18375,333.98373,362.78372,391.58371`.
A larger run in the next word can move the current line down to a wider span.
The layout checks that opportunity before fixing the line break.

`scripts/dev/capture-area-text.ps1` reproduces the 25-case native matrix, including
compound inputs, winding, mixed sizes, paragraph alignment, boundary edits,
transforms, vertical type and depth. `scripts/dev/area-text-reference.py <capture-dir>
<output.json>` extracts the native cubic coordinates and cached line spans. The
measured directory is committed as `test-fixtures/psd/area-text-reference.json`;
the six principal PSD fixtures have independent BMP references beside them.
Photoshop's last line count can include its terminal paragraph character, which
`QTextLine::textLength()` excludes.

These captures exercise Photoshop's Action Manager text-path descriptor. They
establish which contours that descriptor retains; they do not establish an
additional boolean conversion performed by every possible Photoshop UI gesture.
Area flow uses the existing Qt shaping and paragraph capabilities. In horizontal areas
Photoshop's emergency word splitting and hyphenation in very narrow terminal spans can
differ, self-intersection fragments included. Vertical areas split long words as Photoshop
does ([calibration](text-render-calibration-vertical-rtl.md#boxes-and-areas)).
Font substitution also retains the substitute face's own cap height and advances.

## Model and layout

`patchy.text.area` stores `serialize_vector_path` in text-local coordinates, under
the existing text affine. `patchy.text.flow` remains `box` for frame machinery.
This metadata participates in document snapshots, duplication and recovery. Geometry
is independent of pixel depth; the normal text rendering boundary supplies its cache.

`text_area_layout` flattens cubic segments and calculates spans containing a whole
line band. Removing each boundary segment's swept horizontal interval from the
initial inside spans covers concavities and crossings between sample rows.
`QTextLayout` shapes each line with existing character formats. Rendering and
`TextLineGeometry` consume these same lines. Vertical flow reuses the vertical
grapheme model, the words and the column places of vertical boxes with rotated flow
geometry. All iteration is bounded.
Sparse stories in frames larger than 16 million square pixels allocate their
visible ink bounds rather than the full contour rectangle.

## Box text overflow

Boxed render paths gate whole LINES, never raster rows (`box_text_line_overflows_frame`): a line
shows while its baseline is inside the frame (PS 2026, Arial 24 px: baseline 45.98 shows in a
46 px box, hides in 45) and draws whole, descenders included; later lines hide with it. The
story's first line always draws (an empty layer cannot be clicked). Only the
frame gates: a re-edit's old raster rect widens the buffer, never the gate (issue 621). The
editor, Photoshop-layout and metadata re-render paths share this in
`render_text_pixels_with_local_rect`; the metadata path keeps the frame's buffer corner and
width and grows the bottom.
A line draws in its own band (`boxed_text_line_clip_rect`: line box plus bleeds, frame width).
Letters off the line by a baseline shift, superscript and subscript included, widen that band up or
down to their own ink (`line_shifted_glyph_ink_rect`; shifts past 8192 px keep the plain band); a
line without them keeps its band, buffer and pixels exactly. A shift never hides or shows a line.
Photoshop 2027 does the same: boxed letters equal point text pixel for pixel, over the frame top too,
a raised line whose baseline is past the frame stays hidden, a lowered one that fits draws whole.
Vertical type does it at the frame's sides ([calibration](text-render-calibration-vertical-rtl.md#letters-off-their-column)).
Letters lifted over the frame top on the first line start the metadata buffer above the frame, so
place every boxed raster at the frame corner plus `RenderedTextPixels::local_rect.topLeft()`
(`draw_text_raster_from_metadata` for Rasterize and Merge). A layer whose saved raster still has
those letters cut opens by its frame, not its ink
(`keep_text_editor_frame_when_source_ink_was_cut`), or the text would drop by what was missing.
Tests: `ui_text_box_baseline_shift_*`, `ui_text_box_without_baseline_shift_is_unchanged`.
`test-fixtures/psd/photoshop-box-text-overflow.psd` (BMP flatten beside it) is a Photoshop box
whose second line overflows; its story keeps that line.
The imported-text metric calibration (`calibrated_box_text_metric_scale`) renders with
`TextToolSettings::keep_overflow_lines`: a substituted font that runs long shows as extra lines,
which is what starts its scale search (`ui_tips_psd_speed_mode_line_clip_if_available`, Linux).
The comparison counts bands of ink in each raster. A narrow stroke between denser rows
keeps them in one band. This lets a semicolon descend below the rest of a line without
triggering a width adjustment and changing the paragraph's word breaks
(`ui_arduboy_psd_text_update_preserves_line_breaks_if_available`).
Known gap: an imported PSD frame's commit crops the last line's descenders at the frame bottom
(the live render draws them; `ui_imported_psd_box_text_line_clip_renders_full_visible_line_after_edit`).

Overflow marker (issue 631): while the Type tool edits a box or area frame that hides lines, its
bottom right handle shows a plus in the handle border's theme role (`TextBoxResizeHandle` on
flat sessions, `paint_text_box_controls` on the transformed overlay). Canvas overlay only. The
fact is `hidden_lines` on the render plan (`BoxTextRenderPlan`, area `PhotoshopTextLayoutPlan`,
`TextRenderPlan`, `RenderedTextPixels`), set where the gate drops a line and never under
`keep_overflow_lines`. A live preview reports it from its own render; sessions without one lay
the story out once per change of `text_editor_hidden_lines_key` (`build_text_render_plan`, no
raster), so pans and repaints do no layout. Vertical boxes and areas report the columns they hide
the same way (`VerticalTextLayoutPlan::hidden_columns`). Hovering the marked
handle shows a tooltip saying some text does not fit (`text_overflow_marker_tooltip`; hidden on a
drag and when the plus clears). Tests: `ui_box_text_overflow_marker_on_bottom_right_handle`,
`ui_box_text_overflow_marker_tooltip`. Handles removed at a commit lose their
names before the deferred delete, so a re-edit right after shows fresh handles; `canvas.grab()`
paints them, so a test that measures text ink on a live session hides them first
(`dark_text_bounds_without_box_handles` in `psd_text_import_tests.cpp`).

## PSD and PSB

The boundary is in `Txt2`, frame set `/0/8/0[]`, addressed through the object's
`/1/0/0/0` frame index. Area frames use `/0/2/6 [-3 -3]` and matching `-3` values
in `/0/2/11`. Box and point frames use `-2` and `-1`. Area coordinates are
`/0/1/0`: eight numbers per cubic segment, ordered start anchor, outgoing control,
next incoming control, next anchor. Segments form one closed contour. An optional
six-number `/0/2/2` affine maps these into text-local space; the layer's `TySh`
transform maps them into document space. `TySh` carries box type, orientation,
transform, text and formatting; the document frame supplies its shape.
On platforms without DirectWrite, authored text (area frames included) resolves each
face's PostScript name from its OpenType name table for both native font lists
([font-resolution.md](font-resolution.md)). A display family such as `Arial` is not
interchangeable with Photoshop's `ArialMT` face name.

Untouched imports keep their frame, text object and saved raster. Edited objects
author their native frame from the renderer's local boundary. Unrecognized native
geometry receives `patchy.text.geometry_protected` and cannot enter a destructive
text edit. Its original native data remains preserved.
The older named-key engine uses `DocumentResources/TextFrameSet/Resources`,
`Resource/Data/TextOnPathTRange`, and `DocumentObjects/TextObjects/View/Frames`.
Its known point (`[-1 -1]`) and box (`[-2 -2]`) frames keep their established edit
behavior. Other named-key geometry is preserved and protected.
Adding an area frame to a document whose preserved engine cannot be authored
(including named-key engines and untouched Photoshop 5.x type records) refuses
PSD/PSB save with an explicit error. It never silently writes a rectangle or drops
the older text data. Copy the area layer into a new document to save it as native
area text. Supporting mixed legacy engines is separate codec work.

## Scripting

`addTextLayer(text, {area: path})` copies a `PatchyVectorPath` in document coordinates.
It accepts one closed contour; `area` and `box` are mutually exclusive. The boundary
determines position, so `x` and `y` do not move it. `layer.textArea` reads a detached
document-coordinate snapshot and writes through the ordinary text session. Assigning
`null` converts an area frame to a rectangular paragraph frame. Validate before
mutation; edits preserve overflow text, formatting and undo.
