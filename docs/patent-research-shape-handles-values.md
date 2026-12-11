# Patent research record: a polygon's values in fields (GitHub #798, #820)

Split from [patent-research-shape-handles.md](patent-research-shape-handles.md): the numbers a
live Polygon or star takes in fields, never from a canvas handle. The binding rules are in
[legal-constraints-interface.md](legal-constraints-interface.md#shape-drag-points); the design is
in [vector-tools-polygons.md](vector-tools-polygons.md). This is an engineering record of the
design and of the published patents considered, in the conventions of
[patent-research.md](patent-research.md). Claim text was read at the USPTO Patent Public Search
service ([method](patent-research.md#reading-patent-text)) unless a row says otherwise; end
dates are filing date plus 20 years plus the term adjustment in the USPTO record, before any
terminal disclaimer, and fee status is Google Patents' listing where given.

## Polygon corner radius (GitHub #798)

Compared and decided 2026-12-10. Question: may a live Polygon get one Corner radius, a number
in the Polygon tool's options bar, Shape Appearance, the Properties panel and the scripting
geometry, that rounds every outer corner alike? It has no canvas handle and no per-corner
value. Photoshop files carry the same number as `keyOriginPolyCornerRadius`
([vector-psd-encodings.md](vector-psd-encodings.md)).

| Patent | Holder, subject | Priority, estimated expiry | What every independent claim requires |
|---|---|---|---|
| US 12125128 (published as US 2023/0005195 A1, "Free Form Radius Editing") | Adobe | 2021-06-30, Active to 2042-11-10; family 84786200 lists no continuation | Claims 1 and 10: edge segments, corner segments among them, found by identifying the path vectors that outline image objects; radius values found from those vectors and kept in a cache; an editing input that identifies an edit to the radius of a *selected* corner segment; corners found in the cache whose radius equals the selected one; all of them resized together. Claim 16: the same on the outlines of text letters. The published claims (1, 11, 19) lacked the simultaneous resize but required the same selected corner and the search for corners of equal radius. |
| US 10249067 | Adobe | 2015-03-19, 2036-02-23 | Per-point radii and a change to a neighbour's radius ([table above](#patents-read)). |

How the Corner radius differs:

- **US 12125128.** The radius is a parameter of the shape the polygon generator takes. Nothing
  measures corners on an outline, keeps per-corner radii, takes an edit on a selected corner or
  looks for other corners with the same radius: every outer corner is rounded because the
  number applies to all of them. Rebuilding Patchy's own polygon from its saved path (the
  #643 recognizer, rounded corners included) and reading Photoshop's record are a fit of the
  generator's parameters: the result is one shape parameter, never per-corner data.
- **US 10249067.** No point has a radius and no corner adjusts another.

Outcome: built as described. Kept out, each needing its own check: a canvas handle for the
radius, per-corner radii on a polygon, selecting a corner to round it, and rounding corners
found on arbitrary paths or text outlines.

## A star's Inner radius and curved sides (GitHub #820)

Compared and decided 2026-12-12. Question: may a live star get (a) one Inner radius that
rounds every inner corner alike and (b) a Left curve and a Right curve that bow the two sides
of every point, all three typed in the Properties panel, Shape Appearance and the scripting
geometry? They are generator values: the star is regenerated from its parameters when one
changes. No canvas handle, no value for one point, no selected corner.

### What is built

- Inner radius: every indent becomes a circular arc of that radius between its two sides.
- Left curve and Right curve (-100..100 percent): each side of a point is a quadratic curve
  whose bow is that percent of half the side's length. Equal values make petals, one value
  alone a pinwheel.
- Sides stays a whole number (3 to 100) everywhere it is set.
- The Corner radius and the Inner radius are limited separately, each by the star's own
  geometry: an arc may reach at most the apex of the shorter of its corner's two sides, and
  a point's arc and an indent's arc never use the same half of a side. Typing one radius
  never changes the other, stored or drawn.

### Patents read

| Patent | Holder, subject | Filed; end by the count above | What every independent claim requires |
|---|---|---|---|
| US 7864179 B1 | Adobe, "Fractional parametric polystar methods and apparatus" | 2007-04-13, 886 days: 2029-09-15. Google lists it Expired - Fee Related, lapsed 2023-01-04 (unchecked at the USPTO) | Claims 1, 23 and 27: a star points input "as a non-integer value greater than three" and a star with "a number of star points equal to an integer portion of the star points input parameter plus one, a fractional one of the star points being differentiated from integer ones of the star points by a radial length". Claims 15 and 25: a polygon sides input as a non-integer value, the whole sides drawn as regular sides and "two sides rendered as adjacent symmetrical bezier curves". An outer roundness that draws points as lobes (claims 10 to 12) and an inner roundness (claims 13, 14) appear only in claims that depend on claim 1. |
| US 10249067 B2 | Adobe, control of shape interaction | 2015-03-19, 341 days: 2036-02-23 | Claim 1: a shape "described using a plurality of points, each of the points having an associated radius"; an input that modifies the radius of one point; a test whether that causes "an intersection of the associated radius of at least one other point ... neighboring the one point"; then "modifying ... the associated radius of the at least one other point ... such that the associated radius of the one point is maintained and intersection does not occur". Claims 8 and 17 add direct interaction with the point. |
| US 12125128 B2 | Adobe, free form radius editing | 2021-06-30, 498 days: 2042-11-10 | A selected corner found on an outline, a search for corners of equal radius, all resized together ([above](#polygon-corner-radius-github-798)). |
| US 8878777 B2 | Apple, corner control | 2012-01-06, 285 days | Claim 1: corner control elements for the corners of a display field, each with an angled or a rounded state, and a radius control whose icon changes with the value. |
| US 11455762 B2, US 12367625 B2 | Adobe, text border tool and corner options | 2017-12-14 and 2022-09-26 | Borders placed around text from font metrics and offsets (claim 1 of each); corner types are in dependent claims. |

Also listed by the queries and set aside after their independent claims or the matching
passage were read: Apple US 8760464 (a superellipse mask for a color correction) and
US 9396565 (non-circular corner portions of a border), Microsoft US 5426729 (an adjust handle
on a predefined shape, filed 1992), Tencent US 12039652 (animation encoding; "polystar" only in
the description), Canva US 11727193 (curved text).

### How the star values differ

- **US 7864179.** Sides and star points are whole numbers in every field and in scripts, so
  the fractional point or side every independent claim requires does not exist. The roundness
  claims add to that fractional star and inherit the requirement. Correction to the
  [#690 table](patent-research-shape-handles.md#patents-read): the fractional star point is
  told apart "by a radial length"; the curved sides are in the polygon claims (15, 25).
- **US 10249067.** A star with two radii could be described as points that each have a
  radius, and a typed Inner radius as an input that modifies one of them. The remaining steps
  are absent: nothing tests one corner's radius against a neighbour's, and no radius is
  changed because of another. Each radius has its own limit from the star's sides (the legs
  described above), the typed value is the only one an edit clamps, and the generator applies
  the two limits independently.
- **US 12125128.** No corner is found on an outline, selected or matched by radius: each
  radius is one parameter of the generator.
- **US 8878777 and the text border pair.** No per-corner control, no icon that follows the
  value, no text border.

No patent found claims a left and a right curve for the sides of a star's points.

### Earlier published work

Quotes were collected by a search pass on 2026-12-12 from dated cover discs indexed at
discmaster.textfiles.com (the date is the file's timestamp on the disc), the Inkscape wiki and
Adobe's help archive; the Inkscape, 3D Studio MAX and Canvas pages were fetched twice.

| Source | Date evidence | What it shows |
|---|---|---|
| CorelXARA 1.1, QuickShapes (program strings and help) | Files dated 1995-11 | "Stellation radius & offset", "Primary curvature ratio", "Stellation curvature ratio"; "To warp the edges of a QuickShape ... Drag to reform the sides of the object." |
| CorelDRAW 6 help, Polygon tool | File dated 1995-08-11 | Editing one node of a polygon edits all the associated nodes: "allowing you to create star-based designs such as flowers, pinwheels, or kaleidoscopes." |
| 3D Studio MAX R2 help, Star | File dated 1997-10-20 | "Fillet Radius 1: Set this to round the inner vertices (the valleys) of the star." "Distortion: Set this to rotate the outer vertices (the points) about the center of the star." |
| Photoshop 6.0, Polygon Options | Tryout file dated 2000-12-05 | "Smooth Indents" ("Use rounded indents instead of sharp indents") and "Smooth Corners". |
| Canvas 8 help, Multigon | File dated 2001-03-30 | "Turn this option on to smooth the object's angles." "For stars, enter a value of more or less than 0 degrees to bend the points." |
| Karbon14 (KOffice 1.2.94), vstar.h | File dated 2003-07-14 | "Roundness - uses curves instead of lines for the star shape." |
| Inkscape 0.39 release notes | Release mail of 2004-07-19 | "A wild variety of central-symmetric curvilinear shapes, including softly rounded stars and polygons, can be created using the new Roundedness control ... for the star tool." |
| After Effects CS3 user guide | 2007 copyright page | A polystar's Inner Radius, Inner Roundness and Outer Roundness as numeric properties. |

What each covers: a numeric fillet for a star's inner vertices (1997), rounded indents as a
polygon option (2000), a star whose sides are curves by one number (1995, 2003, 2004), and
points bent to one side by a number (2001). All are more than 20 years old except After
Effects CS3, which is listed for its dated wording only.

### Queries (USPTO, 2026-12-12)

Granted patents (USPAT) and published applications (US-PGPUB), claim text unless noted;
counts are USPAT / US-PGPUB, `-` where one database was not run. `[A]` is
`(G06T11/$.cpc. OR G06F3/048$.cpc.)`.

- `((star OR polystar) WITH (round$5 OR curv$5 OR bow$3 OR petal$1)).clm. AND [A]`: 7 / 3
- `(star SAME ("inner radius" OR "inner vertex" OR "inner vertices" OR indent$5 OR concav$3)).clm.` with G06T, G06F3/048: 1 / 1
- `((polygon WITH (side OR edge) WITH (curv$5 OR bow$3 OR bulg$3)).clm.) AND G06T11/20$.cpc. AND @ad>="20050101"`: 1 / -
- `(polygon WITH (side$1 OR edge$1) WITH (curve$1 OR curved OR arc$1) WITH (parameter$1 OR slider OR amount)).clm. AND [A] AND @ad>="20040101"`: 2 / -
- `((star OR polystar OR polygon) WITH (round$5 OR curv$5 OR bow$3 OR petal$1) WITH (corner$1 OR side$1 OR edge$1 OR point$1 OR vertex OR vertices)).clm. AND G06T11/20$.cpc. AND @ad>="20060101"`: - / 3
- `(shape WITH (petal$1 OR pinwheel OR swirl$3)).clm. AND [A]`: 4 / -
- `(roundness WITH (parameter OR value OR input)).clm. AND (star OR polygon OR shape).clm. AND [A]`: 6 / 2
- `(shape$1 SAME point$1 SAME (associated ADJ radius)).clm.`: 1 / 1 (US 10249067 and its publication)
- `(polystar OR (star ADJ shape)).ti.`: 9 / -; `(polygon OR star OR polystar).ti. AND adobe.as.`: 8 / -
- `adobe.as. AND (corner$1 WITH radius).clm. AND G06T11/$.cpc.`: 3 / -
- `serif.as.`, `(serif ADJ europe).as.` and `xara.as.`: 0 / 0; Canva shape and vector titles: 9 (hand-drawn shape recognition, deformable text shapes); Figma, Corel, Apple, Microsoft and Autodesk polygon or star titles: 9, none on a star's corners or sides.

Every hit's title was read; the ones about a drawn star or polygon are in the table above
(US 7864179 is the only hit of the star and curved-side queries that is).

### Outcome

Built as described. Kept out, each needing its own check: a canvas handle for the Inner
radius or a curve; a value for one point, one indent or one side; a fractional Sides or point
count; and any step that changes one radius because another radius was changed or because two
arcs would meet (the limits stay separate and geometric).

### Not verified

- Fee and lapse status other than Google's listing for US 7864179; whether a lapsed patent
  could be revived was not looked at.
- US documents only: no EP, GB or WO search, which matters for Serif and Xara (UK
  companies); a zero for an assignee name does not prove there is no patent under another
  name. Applications filed in about the last 18 months are not published yet.
- The searches are keyword and class based; a claim that names a star's indent or curved
  side in other words would be missed. The two large full-text result sets for "live corner"
  and "live shape" (88 and 104 hits) were read by title for the first 30 each.
- Dates of Affinity Designer's Star tool (its help page carries none), the After Effects CS3
  ship month, and that Xara's "stellation curvature ratio" rounds the inner vertices (inferred
  from the string names). The disc quotes other than the three pages fetched twice were read
  once.
