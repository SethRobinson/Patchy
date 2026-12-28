# Patent research: a command that takes rotation and skew out of a layer

Engineering record of the search made on 2026-12-28, before the command was built. The command is described in [free-transform-reset.md](free-transform-reset.md). Claims were read at the USPTO Patent Public Search service, which gives no fee or lapse status. Dates are filing dates, with the term adjustment where the service showed one.

## The design compared

Edit > Transform > Reset Rotation and Skew reads the affine transform already stored with a text layer or a Smart Object, splits its linear part by arithmetic into a turn, a slant and a size, stores the size alone about the same center, and draws the layer again from its text or its contents. One command, one undo step, no dialog. Nothing is detected: the angle comes from the stored numbers, never from pixels, glyph shapes, a trained model or a camera's tilt.

## Published earlier work

- **Adobe InDesign CS3 User Guide (2007)**: a Clear Transformations command for the selected objects. Seen as a search-result excerpt of the manual (its page 385); the page itself did not load.
- **CorelDRAW help, "Transform objects"**: Object > Clear Transformations; the page says a user can take all transformations off an object at any time. Read on Corel's site in its 2020 edition.
- Adobe Illustrator's Reset Bounding Box and Photoshop's reset of a Smart Object's transform are known here only from search-result excerpts: Adobe's help site refuses automated reads.

## Patents read, and what each one's claims need

| Patent | Filed | What its claims need that the design does not have |
| --- | --- | --- |
| Adobe US 9576348 (+110 days) and continuation US 9928439 | 2014-11-14 | A text region found in an image's pixels, a homography that corrects its distortion, and character recognition |
| Adobe US 11393072 (+230 days) | 2020-06-26 | A machine learning model that predicts an image's rotation angle and orientation |
| Canva US 12131566 (+1 day) | 2022-02-28 | Text extracted from a PDF, with glyph rotation reverted to group glyphs into lines and paragraphs |
| Adobe US 10922863 | 2018-06-21 | A cache of glyph outlines with a transformation matrix, and an edit applied to every instance of a glyph |
| Adobe US 12818538 (+283 days) | 2023-12-18 | Concentric radial repeats whose radii are aligned (upright instances only in dependent claim 2) |
| Facebook US 10310721 | 2018-12-10, parent 2015-06-18 | A perspective adjustment of a photo with an automatic zoom that fills the frame |
| Adobe US 9972109 (+256 days) | 2015-07-30 | Undo out of order, with tile records of the areas each operation touched |
| Adobe US 8589345 | 2012-03-22 | Executable modification stubs hosted on a server and applied to an object file |

None of the claims read names a stored layer transform whose rotation and skew a command takes out, so no design limit was recorded in the legal constraints.

## Queries

USPTO service, US patents and published applications, claim text: reset, restore, revert, clear, remove and undo near rotation, skew, shear, orientation and transformation, within the assignees Adobe, Apple, Microsoft, Google, Canva, Figma, Corel, Serif and Autodesk and within the classes G06T11/60, G06T3/60, G06T3/00, G06T11/203, G06F3/04845 and G06F40/109; "smart object"; "upright" and "original orientation"; "non-destructive"; a transformation matrix with layer, object, artwork or text; a single command with rotate or transform; and a bounding box with reset or rotate (Adobe). A keyword sweep cannot prove a negative, and only US documents were searched.

Watch items: repeat the queries before the command gains an angle it detects itself (from pixels, letter shapes or a photo's horizon), a suggested correction, or a perspective correction.
