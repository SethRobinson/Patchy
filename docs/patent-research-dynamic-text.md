# Patent research: lines sized to one width (Dynamic Text, GitHub #896)

Engineering record of the search made on 2027-01-01 and 2027-01-02, before such a layout was built. [What was built](#what-was-built) is compared at the end. The binding limits are in [legal-constraints-interface.md](legal-constraints-interface.md#lines-sized-to-one-width); how Patchy reads and keeps Photoshop's own Dynamic Text layers is in [txt2-dynamic-text.md](txt2-dynamic-text.md) and adds no layout of its own. Claims were read at the USPTO Patent Public Search service ([method](patent-research.md#reading-patent-text)) on those two days. An end date is the earliest non-provisional filing date plus 20 years plus the term adjustment, before any terminal disclaimer; the service gives no fee or lapse status.

## The design compared

A text layer may size every line so that its ink is as wide as the layer's width. The user types the words and sets the line breaks. For each line, on its own: measure the line at a reference size, multiply that size by the wanted width over the measured width. A word gap scales the spaces, a line gap is a fraction of the line height, and the height of the layer is whatever the lines add up to. Four parts are compared on their own:

- **a. Converting once**: a command sizes the lines of an ordinary text layer.
- **b. Fitting again while typing**: the same calculation after every keystroke.
- **c. Fitting again when the box is resized**: the same calculation with the new width.
- **d. Automatic line breaks**: the program, not the user, decides how many lines there are or where they break.

## Closest claims in force

| Patent | To about | What every independent claim needs | The design |
| --- | --- | --- | --- |
| Adobe US 11436404 B2, "automated resizing of text content responsive to layout changes", filed 2019-09-04 (+42 days), claims 1, 12 and 17 | 2039-10 | A layout change that changes a text frame's size; "determining a particular percentage of area of the first text frame covered by the first text content in the first font size"; a second font size chosen so that the percentage covered in the resized frame "is similar to the particular percentage"; resizing and showing the text | a, b: no frame changes size. c: the size of a line comes from its own width and the new box width; no area covered is measured, stored or matched |
| Apple US 8484562 B2, "Dynamic text adjustment", filed 2010-06-25 (+175 days), claims 1, 9, 12 and 18 | 2030-12 | Several candidate text regions, each with another number of lines; for each the smaller of the height and width ratios to the display region; the candidate with the largest of these; one reduced font size for the text | a to c: the line breaks are the user's, so there are no candidates with other line counts, and every line has its own size. d would need a claim comparison of its own |
| Adobe US 10964024 B2, filed 2019-06-26 (+36 days), claims 1, 9 and 15 | 2039-08 | The background of a digital image identified; a reference ratio of a message at a test font size from an image generation library; a target region found in that background; a font size that fits it; a combined image | No image is looked at and no region is searched for |
| Adobe US 11657510 B2 (its continuation, +186 days) | 2039-12 | Candidate background regions found per pixel and the largest one picked for the text | The same |
| Canva US 12494006 B2, filed 2023-10-27 | 2043-10 | Text bent to a deformable shape cut into slice boxes | Straight lines only. Relevant to text in a circle, an arch or a bow, which the design leaves out |
| Adobe US 12223253 B2, filed 2022-11-09 (+82 days) | 2043-01 | A trained classifier that picks a copyfitting change | No model |

Also read, each without a step that sizes lines to one width: Adobe US 9613007 (footnotes at the bottom of a shaped frame), US 10042539 (text settings from drawn lines), US 11170156 (drop word), US 11430166 (number bullets), US 11538210 (layouts ranked by text importance), US 12412024 (glyph intersections), US 12430501 (design variants), US 12810510 and US 12211129 (overlapping glyphs); Apple US 9846684 (spacing rules of a type style); Canva US 12182912; Google US 9275016; Microsoft US 10699072; Tencent US 12328486; Fuji Xerox US 6580438; the published applications US 2014/0040719 (Adobe, text fitted in two passes), US 2026/0141167, US 2008/0320386 and US 2004/0119714.

## Published earlier work

- **Microsoft US 6256650 B1** (filed 1998-05-18, past its term): text entered into a frame is resized automatically to fill it, again on every input. It describes a and b for a whole frame.
- **Datarover US 6441824 B2** (filed 1999-01-25, past its term): the largest text style that still fits, chosen again while the user types.
- **US 5263132** (1990, past its term): a passage's size and spacing changed to fit its column.
- **BigText**, an MIT-licensed jQuery plug-in whose repository starts on 2011-01-05, is described as one that "calculates the font-size and word-spacing needed to match a line of text to a specific width": per-line sizing to one width, and a word gap.
- **CSS Text Module Level 5** (W3C editor's draft, 2026-06-04): `text-fit: grow per-line-all` means "each line is scaled with its own scaling factor, including the last line of the block and lines that end in a forced break". Chrome's documentation has a guide to equal-width lines built on it. A browser lays the text out again whenever its box changes, which is c. This text is later than US 11436404's filing; it shows the calculation is in general use, not that it came first.

## Against the four parts

- **a and b**: no claim read has the steps. US 6256650 and BigText describe the calculation, the first on every input.
- **c**: US 11436404 is the one to keep a distance from. The design takes one number from the box, its width. It must not compute how much of a frame the text covers, before or after, and must not pick a size to bring such a ratio back, as a shortcut or for any other reason.
- **d**: kept out. Breaking a paragraph into the number of lines that fills a box best is where US 8484562 sits, to about December 2030. Breaking lines at a fixed width before sizing them compares no candidates, but it has not been compared and waits for its own claim read.
- **Circle, arch and bow**: kept out; nothing here compares them.

## What was built

Fit Lines to Width ([text-fit-lines.md](text-fit-lines.md), 2027-01-02) is the design above with parts a, b and c, without d and without curves. Step by step:

- `line_changes` takes two numbers for a line's size: the ink width of that line, measured as laid out, and the box width. The factor is the second over the first. The only other inputs are two caps, the largest and the smallest letter size.
- A box resize writes the new width and runs the same calculation. The old width, the old height and the area are not read, and nothing about the box's use of space is computed or stored: the record holds the switch and the two gaps.
- The height is an output: the sum of the lines and the gaps. The handles that would set it are hidden.
- The text is laid out as one line for each paragraph, with the paragraphs the user typed. No other line count is laid out or compared. The up to six passes repeat the same lines to correct rounding.
- A line without letters has no width to fit. It takes the smaller size of the two lines around it, as the room it keeps free.
- No picture is read. Lines are straight; Warp Text is applied afterwards to the finished text, as to any text.

## Queries

USPTO service, US patents and published applications. Claim text: a font size for each line with the same, equal or uniform width; each line scaled to an equal or common width; lines of the same width with font or scale; first line and second line with font size and width. All of these gave no hits. Titles and claims: text with bounding box, shape, fit, fill and resizing; Adobe filings since 2020 with text in the title; the classes G06F40/109 and G06F40/106; the assignees Canva, Figma, Snap, Meta, Microsoft, Google and Apple. No claim on Photoshop's Dynamic Text itself was found; an application filed in 2025 or later may not be published yet.

Re-check before adding d or any curved shape, and once after 2027-07 for applications filed when Dynamic Text was in beta. Only US documents were searched, and a keyword sweep cannot prove a negative.
