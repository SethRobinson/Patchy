# Patent research record: Shift on the polygon's vertex point (GitHub #815)

Split from [patent-research-shape-handles.md](patent-research-shape-handles.md). Search and claim
reading of 2026-12-30, before the code. US claims were read from the USPTO Patent Public Search
text ([method](patent-research.md#reading-patent-text)). End dates are computed: the earliest
non-provisional filing plus 20 years plus the USPTO term adjustment, with fees and terminal
disclaimers not checked. The binding rule is "Shape drag points" in
[legal-constraints-interface.md](legal-constraints-interface.md#shape-drag-points).

Question: may Shift, held while the first vertex point of a finished live polygon or star is
dragged, snap the vertex's angle to the stops the Polygon drawing drag already has? This record
also finishes the open item of the parent record: the class queries of 2026-11-13 had been read
for their first result page only.

## What is built

- The angle of the vertex about the unchanged center goes to the nearest of two sets: every 15
  degrees, and the directions that lay the bottom side flat (90 - 180 / sides degrees plus whole
  turns of 360 / sides). The radius stays the pointer's distance.
- Both sets are arithmetic on a fixed step and the polygon's own side count
  (`snap_polygon_drag_angle`). No side, edge or segment of this or any other object is measured,
  collected or compared.
- Nothing is drawn for it: no guide, line, arc, highlight or readout. The two discs are as before.
- Without Shift, and for the center point and a line's ends, nothing changes.

## Published earlier work

| Source | Date | What it shows |
|---|---|---|
| US 5729673 (Avid) | Filed 1995-04-07, granted 1998-03-17 | A handle turns an object: "If the editor presses a key on the keyboard, such as the shift key, while he or she moves the handle, the interface will cause the rotation to be quantized to 15-degree increments." |
| US 5588098 (Apple) | Filed 1995-06-07, continuing an application of 1991-11-22; granted 1996-12-24 | "increment angles would be constrained to multiples of 45 degrees when the shift key is held down during rotations". |
| US 5793377 (Autodesk) | Filed 1995-11-22, granted 1998-08-11 | An object drawn or modified in three-dimensional space takes the nearest of a set of angles at an increment the user chose (claim 1); 30 degree steps in the description. No key is named. |
| US 5426729 (Microsoft) | Filed 1992-06-24, granted 1995-06-20 | Adjust handles on predefined shapes, stars and hexagons among them. |
| Inkscape 0.45 key and mouse reference (inkscape.org/doc/keys045.html) | Release 0.45 was announced on the www-svg list on 2007-02-05 | Star tool: "Ctrl+mouse drag snap star to angle steps", "The default angle step is 15 degrees". Spiral tool: "Ctrl+mouse drag snap handles to angle steps", the outer one turning and scaling the shape. Node tool: a node's handle also snaps "to the handle's original angle, its continuation and perpendiculars", stops that come from the shape beside the fixed steps. |

Together: a key held while a handle turns a drawn shape, 15 degree steps included, and a handle
that turns and scales a parametric shape about its center.

## Searches

**Class queries, read to the end.** USPTO grants, every listed title:

| Query | G06F 3/04845 | G06T 11/2x |
|---|---|---|
| polygon, handle, vertex, center, drag | 104 | 31 |
| line, end point, handle, drag | 268 | 286 |

The CPC scheme has moved the content of G06T 11/20 (now 1,016 grants) into 11/23 and 11/26, so
the second column is `G06T11/2$.cpc.`. The query endpoint of Google Patents answered again: every
page it offered for the four held queries was read by title (124, 78, 527 and 177 results; for the
527 it returned 408 rows).

**Queries for the new behaviour**, USPTO grants and for most of them published applications:
Shift, modifier or constrain with an angle and an increment in the claims (20 grants, 4
applications); a modifier key with rotation in the claims (151, 43); snap with angle or rotation
in the claims (108, 24); 15, 30, 45 or 90 degree snapping during a drag (247 grants); a side, edge
or bottom made horizontal or parallel with rotation (9 and 10 grants, 2 applications); rotation
snapped to an axis or edge (8, 4); a polygon or star with rotation and drag in the claims (26, 8);
handles in the claims (1 and 2); a rotation constrained by a key during a drag (3 and 9). By
holder: Adobe with polygon, star or live shape (18, 5), with modifier keys (24), with angle
snapping (42, 4); other drawing program makers (42 and 181); Lucid (44).

## Claims read

No independent claim read describes a key that snaps the angle of a shape's vertex handle. The
nearest live ones, each with what its independent claims require:

| Patent | Holder, subject | Ends about | What the independent claims require |
|---|---|---|---|
| US 11250607, US 11967010 | Adobe, angular snapping guides | 2040-10-26, 2041-03-14 | Angular linear segments determined from digital design objects in the document; one of them selected by comparing the user's movement with their angles (US 11250607: through angular bins and signed distances); an angular snapping guide for that segment displayed. |
| US 11461947 | Adobe, constrained modification of vector graphics | 2041-02-26 | A selected segment; an active region of segments that form a geometric primitive; an adjacent region of influence with a connected third segment; a constraint found from the primitive; an update from the edit and the constraint. |
| US 11182937, US 11769280 | Adobe, Bezier handles moved together | 2040-07-08 | A group of curvature handles that follow the angle and length of a reference handle. |
| US 11295535, US 12182954 | Adobe, locally repeating geometry | 2040-09-25, 2040-07-01 | A repeating part of a path matched to the edited segments, and the edit applied to it through a transform. |
| US 12561863 | Adobe, circular arcs | 2043-09-26 | Arc segments edited with continuity kept. |
| US 9311755 | Microsoft, self-disclosing control points | 2033-09-30 | A 3D graphics object with an embedded control point that carries program code and a constraint. |
| US 10102310 | Siemens, precise manipulation | 2037-03-09 | Displayed, selectable directions of constraint for a part, and motion scaled by the pointer's distance from the part. |
| US 9436369 | Disney, precise rotation by touch | 2034-09-26 | An on-screen rotation tool, with a match to a second object. |
| US 10089965 | Simbulus, movement of objects | 2035-10-23 | Target orientations that follow from how an object fits another one. |
| US 8319775 | Shaping a linear segment | 2031-09-27 | A bend point between a segment's two ends, projected on release onto radials from the nearer end. |

How the design differs:

- **US 11250607 and US 11967010.** The stops are a fixed step and a number from the side count: no
  segment is determined from any object, none is selected, and no guide is displayed. A stop taken
  from the direction of an object's side, or a line that shows the matched angle, would be the
  first thing to compare with them.
- **US 11461947.** The vertex point selects no segment, and no region or neighbouring segment is
  found. The whole outline is generated again from the parameters.
- **US 11182937, US 11769280, US 11295535, US 12182954, US 12561863.** No curvature handle, no
  repeating part is searched for, no arc segment is edited.
- **US 9311755, US 10102310, US 9436369, US 10089965, US 8319775.** No embedded program, no
  directions offered on the canvas, no scaled motion, no rotation tool, no second object, no bend
  point. The angle is applied during the drag, not on release.

Also read, in full or for the opening of each independent claim, and further away. Adobe:
US 9053553, 10008014, 10460483, 10621759, 10628981, 10705700, 10839139, 11037341, 11321884,
11367231, 11372529, 11755817, 11769279, 11907515, 12086911, 12423889, 12554387, 12681626 and
12847356. Apple: US 8416205, 8421762, 8438500, 8566721, 8610714, 10871886 and 11287960. Microsoft:
US 8161379 and 9223761. Autodesk: US 6346943, 6911981, 6919887 and 7634324. Canva: US 12482063,
12591952, 12669925 and 12717464. Others: US 7046246, 7053914, 8839153 and 10346013. Published
applications: US 2005/0024322, 2007/0266307, 2013/0169687, 2020/0320891, 2022/0028140,
2025/0053693, 2025/0217021 and 2026/0057577.

## Outcome (decided 2026-12-30)

Built as described above. Seth chose on 2026-12-30 to finish this search and then build the step.
Still kept out, each needing its own check first:

- A stop that comes from the direction of a side, edge or segment of any object, this polygon's
  own drawn outline included.
- A guide, line, arc, highlight or readout for the angle, and the alignment guide on the vertex
  point.
- A rule for Shift or Alt on the center point or a line's ends.
- Any other behaviour of the points, and everything the parent record keeps out.

## Not verified

- Documents outside the US: CN 110956674 B (a graph adjusting method), CN 117827067 A and
  JP 6041958 B2 turned up by title and could not be opened (Google Patents answered HTTP 503).
- Fee, lapse and disclaimer status of every patent above.
- 119 of the 527 rows Google counted for "line, end point, handle, drag" in G06F 3/04845; the USPTO
  list for the same words was read whole.
- Titles decided which claims were opened. No full assignee sweep was made for Apple, Microsoft,
  Corel, Serif, Figma or Canva, and Adobe's filings of 2019 to 2021 were searched by keyword and
  class only.
- When Ctrl on a star's vertex handle first worked in Inkscape: the 0.45 reference dates it for the
  star's drawing drag and the spiral's handles, and the manuals that describe it for the star's
  handle are undated.
