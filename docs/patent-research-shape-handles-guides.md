# Patent research record: alignment guide for snapped shape points (GitHub #864)

Split from [patent-research-shape-handles.md](patent-research-shape-handles.md). Claim check of
2026-12-19, before any code. Claims read from the USPTO Patent Public Search text
([method](patent-research.md#reading-patent-text)); end dates are computed from its filing date
and term adjustment, fees and terminal disclaimers not checked. The binding rules are
"Shape drag points" and "Alignment guides and Align/Distribute" in
[legal-constraints-interface.md](legal-constraints-interface.md).

Question (GitHub issue 864): when a point being drawn or dragged snaps to a layer, canvas or
selection edge or center, may Patchy draw the Move tool's alignment guide through the matched
target, removed on release and Esc? The points: a line's end in its drawing drag and in an
end-point drag, and the moving corner or end of the Rectangle, Ellipse, Polygon and other shape
drawing drags. The snapped point stays what it is: the drawing drag's current point (the
pointer through `snapped_document_point`), or the pressed end plus the pointer's travel
(`update_shape_point_drag`). No cursor-following line, no source picked from the grab point.

## Claims read

**Adobe US 9442623, "Guide line snapping"** (filed 2008-06-19, granted 2016-09-13; 20 years
plus the 1952-day adjustment gives 2033-10-23). All 20 claims read. Independent claims 1, 10,
15 and 18 share three steps: a perpendicular "current distance" from "a cursor guide line that
passes through a given current cursor location" to "a reference point"; "candidate guide lines
that comprise a subset of a larger group of guide lines and that are associated with at least
one drawing object", each with a perpendicular reference distance to that point "within a range
defined by a snapping tolerance and the current distance"; and "displaying a snapping location
on a closest one of the subset as measured from the current cursor location including
displaying the snapping location separately from a display of the current cursor location".
Claim 10 adds that both distances are measured along an axis of a coordinate system with the
reference point as origin. Dependent: claim 2 an angle for the cursor guide line; claim 8 that
angle "zero degrees or ninety degrees, such that the reference distance comprises a distance
measured along one of an x-axis or a y-axis"; claims 4, 5, 6, 7, 13 and 20 the binary search,
the sorted multi-map, the bounds in a sorted array and the reference-distance table; claim 11
the cursor guide line drawn broken; claim 14 "displaying the snapping location and the closest
one of the subset"; claim 19 "a line segment on the closest one of the subset defined by the
current cursor location and the snapping location".

Correction to the earlier record: [patent-research-alignment.md](patent-research-alignment.md)
put the sorted multimaps and binary search in claim 1. They are only in dependent claims.

**Adobe US 9250786 and US 10061496** (to 2034-03-17 and 2034-08-14): read in full again; the
independent claims are as recorded in
[patent-research-shape-handles.md](patent-research-shape-handles.md#center-point-snapping-github-695-follow-up).
New for this question: claim 10 of each, "visually identifying the current target feature" in
response to determining it (US 9250786 claim 10 also the source feature; US 10061496 claim 9).
US 10061496 claims 2 and 13: a first visual indication on each source feature in response to
the press, then a second one on the chosen source.

## Reading against the proposal

- **Drawing drags, US 9250786 and US 10061496.** No source object exists at the press and no
  distance from the press to features of an object is evaluated: the snapped point is the
  pointer. No counterpart for the shortest-distance step.
- **Line end-point drags, US 9250786 and US 10061496.** As recorded in
  [Handle drags that snap](patent-research-shape-handles.md#handle-drags-that-snap), the hit
  test that takes the nearer end has a counterpart for the shortest-distance step; the snap is
  kept on published prior art (US 6993709, Inkscape 0.47, Illustrator CS4). The guide is
  claim 10's element. The same prior art shows it: Inkscape 0.47 "a snap indicator will shortly
  be shown at that node" (2009); Illustrator CS3 below (2007). Both are before 2013-07-16.
  US 10061496 claim 2 needs indications made in response to the press; a live line's two discs
  are drawn before any press and nothing changes at it. The guide would rest on that prior art, as the snap does.
- **All the proposed points, US 9442623.** Patchy has no cursor guide line, no reference point
  and no reference distances: `snapped_document_point` compares each target line's coordinate
  with the point's and keeps the nearest inside the tolerance. That difference is in the
  wording only for axis-aligned lines: with the document origin as the reference point and the
  angle at zero or ninety degrees (claim 8), a point's x is its vertical line's distance to the
  origin, and the tolerance test selects the claim's subset. Read that way, the drawing drags'
  snap as Patchy has shipped it already has a counterpart for every step of claims 1, 8, 10, 15
  and 18 (the moved corner is drawn at the snapped location, the pointer where it is), and the
  proposed guide is claim 14's "the closest one of the subset" displayed. The line end-point
  drag's point is the pointer plus the press offset, not the cursor location; the claim may
  still be argued to reach it. Claim 19's segment from the cursor to the snapping location is
  not proposed and stays out, as do claims 4 to 7, 13 and 20 (no sorted or indexed structure).

## Prior art for the cursor-snap guide

Adobe Illustrator CS3 User Guide (Adobe's own archive,
help.adobe.com/archive/en_US/illustrator/cs3/illustrator_cs3_help.pdf, "2007 Copyright Adobe
Systems Incorporated", page 49, "About Smart Guides"), before the 2008-06-19 priority date:

- "Smart Guides are temporary snap-to guides that help you create, align, edit, and transform
  objects relative to other objects."
- "When you create an object with the pen or shape tools, use the Smart Guides to position a new
  object's anchor points relative to an existing object."
- "When you move an object, use the Smart Guides to align your cursor to construction guides and
  existing paths. The alignment is based on the position of the pointer, not the edges of the
  object".
- Preferences: "Construction Guides Displays guidelines in the file as you use Smart Guides";
  "Angles Sets angles at which you want guidelines drawn from the anchor points of a nearby
  object"; "Snapping Tolerance Specifies the number of points the pointer must be from another
  object for Smart Guides to take effect"; "Text Label Hints Displays information about the
  position the cursor is currently snapped to".

That is the proposed behavior in use: a pointer drawing a shape snaps, within a tolerance, to
guide lines through features of other objects (zero and ninety degrees among the angles), and
the guideline is displayed. Photoshop CS3's guide (2007, in
[patent-research-shape-handles.md](patent-research-shape-handles.md#handle-drags-that-snap))
has shape drawing snapping to layers and the document bounds without a guide. What the CS3
text does not show is how Illustrator computed the snap; US 9442623's independent claims state
the comparison through a reference point, and its dependent claims the indexed search.

## Outcome (2026-12-19, decided 2026-12-20)

US 9442623 claims 1, 8 and 14 read, word for word, on a cursor snap that draws the matched
line unless "cursor guide line" and "reference point" are taken to need the structure Patchy
lacks. Taken to Seth before any code (desk card i864); on 2026-12-20 he chose to build it on
that difference plus the 2007 Illustrator manual and Inkscape 0.47, the same kind of
published-before-priority basis the handle drags rest on. Built: the guide for the Line,
Rectangle, Ellipse, Polygon and Custom Shape drawing drags and a live line's end drags
(`snapped_document_point_with_matches`, [alignment.md](alignment.md#snapped-shape-points)). Kept
out: claim 19's segment from the cursor to the snapping location, any cursor-following line,
sorted or indexed candidates, a source chosen from the press, and the guide on the polygon's
vertex point. The binding rule is in
[legal-constraints-interface.md](legal-constraints-interface.md#shape-drag-points).

Not verified: the examiner's citations of US 9442623 (whether Illustrator's Smart Guides were
before the examiner); the Illustrator 8 (1998) manual's wording; any claim construction of
"cursor guide line".

## The center as a second source, and guides on box handles (GitHub #864 follow-up)

Compared 2026-12-21, before any code. Claims re-read from the Google Patents text of
US 9250786 (claims 1, 4, 10), US 10061496 (claims 1, 2) and US 9442623 (claim 1); they are as
recorded above and in
[patent-research-shape-handles.md](patent-research-shape-handles.md#center-point-snapping-github-695-follow-up).
Question: (a) may the eight box handles of a Rectangle, Ellipse or Custom Shape, and of the
pending pixel shape, show the guide as a line's ends do; (b) may the drawn shape's center (a
line's midpoint) be a second snap source in the drawing drags, the line end drags and the box
handle drags?

**The design.** On an axis where the drawn shape's center is the midpoint of a fixed point (the
press of a drawing drag, a line's other end, the box's opposite side) and the moving point,
both are compared with every target line on every move: the point as before, the center as
(fixed + point) / 2, each line's coordinate against each, nearest inside the tolerance. The
center replaces the point's match only when strictly nearer its line; then the point is
2 * line - fixed on whole pixels. A target line within the tolerance of the fixed point is
skipped for the center (the shape would shrink onto it): that compares a target with the fixed
point and selects no source. No distance from the press to either source is evaluated:
the center is a member of every such drag's sources whatever was pressed, and the press only
decides, as before, which point or handle is dragged. Where the center is not that midpoint
(Alt from the center, the polygon, Shift's square or angle step, Fixed Ratio or Fixed Size,
Shift on a corner handle, a turned box) only the point snaps.

**US 9250786 and US 10061496, claim 1.** The step these claims add to a snap is "determining a
source feature ... in response to the source feature having a shortest distance among the
respective distances to the first location" (US 10061496: "based on"), the first location
being where the drag starts; claim 4 selects among several objects' source features "based on
the first location". The center is never determined that way: it is a source of every move of
the drag, not chosen at the press, given no priority, and it snaps only by its nearness to a
target. The handle or end itself is still the hit-tested point of
[Handle drags that snap](patent-research-shape-handles.md#handle-drags-that-snap), on that
record's prior art. A center that is the only source, preferred over the point, or enabled by
where the press fell would add the step; each stays out. Inkscape 0.47's list of what it
"can consider ... for snapping" includes "Midpoints of line segments" and "Midpoints of bounding
box edges", and 0.46 "Objects, for which snapping now optionally considers the rotation center"
(wiki.inkscape.org release notes, 2009 and 2008): midpoints and centers as snap points of a
drag were published before the 2013-07-16 priority date. The Move tool and the whole-shape
drags have used the center as a source under the same rule since 2026-09.

**US 9442623.** The comparison is the linear one recorded above (claims 4 to 7, 13 and 20 not
present). The center is not the cursor location and no line passes through the cursor; the
guide is drawn on the matched line from the target to the drawn shape, never claim 19's segment
from the cursor to the snapping location.

**The guide on box handles.** A box handle's point is the pointer plus the press offset, as a
line end's is, and its guide rests on the same basis as the line end guide above (Illustrator
CS3's Smart Guides "help you create, align, edit, and transform objects relative to other
objects", 2007; Inkscape 0.47's snap indicator). US 10061496 claim 2's indications made in
response to the press: the box's handles are drawn before any press and nothing changes at it.

**Rule check (the standing instruction of 2026-12-19).** Each limit of the "Shape drag points"
rule read against these claims tracks one of their elements (the press-distance step, the
linear search, claim 19's segment); none asks for less than those elements, so the rule only
widens: the limit of 2026-11-13 that a handle drag snaps "the point whose hit zone was
pressed and nothing else" now also admits the drawn shape's center as described.

Built 2026-12-21: [alignment.md](alignment.md#snapped-shape-points). Not verified: Inkscape
0.47's behaviour while scaling with the selector (which of its listed points snap in that drag);
the exact release dates of Inkscape 0.46 and 0.47 on Inkscape's own pages.

## Free Transform: the box's move and its handles (GitHub #878)

Compared 2026-12-24, before any code. All claims of US 9250786, US 10061496 and US 9442623 re-read
that day from the USPTO text; they are as recorded above. Question: (a) may a drag inside the Free
Transform box snap the box's edges and center and show the guides, (b) may the box's eight handles
show the guide of the line they land on, (c) may a proportional corner land on the line it is near?

**(a) The move.** The box handed to the Move tool's scan (`snapped_rects_delta_with_matches`) is one
source rect: both edges and the center of its bounding rect on each axis, compared with every target
line on every move, whatever was pressed. It replaces a snap of the pointer. This is the rule of
["Alignment guides and Align/Distribute"](legal-constraints-interface.md#alignment-guides-and-aligndistribute)
word for word; no equal spacing, no distance shown because of a snap (the readout of the drag's
travel is the one that was there and does not depend on snapping).

**(b) The guide on the handles.** The snap itself is older than the guide and is in
[Handle drags that snap](patent-research-shape-handles.md#handle-drags-that-snap), which names these
handles: a press takes the handle whose zone it is in, and that point snaps. The guide adds claim 10
of US 9250786 and of US 10061496 (the target identified visually) and claim 14 of US 9442623 (the
closest line displayed), as it did for a line's end and the shape tools' box handles. A resize also
has a counterpart in US 9250786 claim 7 and US 10061496 claim 6 ("causing a non-uniform
transformation of the source object"), dependent claims that add nothing to the choice of the source
feature. The basis is the one recorded above, published before 2008-06-19 and 2013-07-16, with two
sources that describe a transform by name:

| Source | Date evidence | What it describes |
|---|---|---|
| Adobe Illustrator CS3 User Guide, page 49 (Adobe's archive, read 2026-12-24) | "2007 Copyright Adobe Systems Incorporated" | "When you transform an object, Smart Guides automatically appear to assist the transformation."; preference "Transform Tools Displays information when you scale, rotate, and shear objects" |
| Microsoft US 7287241 B2, "Snaplines for control object positioning" (USPTO text, all 42 claims read) | Filed 2003-06-17, published 2004-12-23 as US 2004/0261012, granted 2007-10-23; 20 years plus the 825-day adjustment ends 2025-09-19 | Claim 1: a selected object's snapline that comes within a set distance of another object's snapline snaps to it. Claim 8: "by one of moving or resizing the selected control"; claim 12: position monitored "while the selected control is being resized"; claim 10: "drawing a temporary line along an alignment path between" the two snaplines on the snap. The description puts snaplines on a control's edges and center |

What does not change: each target line's coordinate is compared with the handle's own, with no line
through the cursor, no reference point and no sorted or indexed candidates (US 9442623 claims 4 to
7, 13 and 20), and no segment from the cursor to the line (claim 19). No indication appears at the
press (US 10061496 claim 2): the handles are drawn before it and nothing changes at it.

**(c) The proportional corner.** With the proportions kept, the grabbed corner cannot follow the
pointer: it slides along the box's diagonal. The point compared with the target lines is that corner
where the box draws it, its x with the vertical lines and its y with the horizontal ones; the nearer
match sets the scale, so that side lands on its line. The source is still the one point whose zone
was pressed. It is not picked among the box's features, and no distance to the press is evaluated
during the drag.

Left out: the box's center as a second source of a resize (the shape tools' box handles have it; not
asked for here), the skew, distort and perspective drags, which keep their pointer snap and show no
guide, and a guide for a handle that is not on the line (a side of a turned box, a side the
proportions or the minimum size moved away).

Not verified: how Illustrator CS3 chose the point it aligned during a transform; the fee status of
US 7287241.
