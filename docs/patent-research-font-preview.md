# Patent research: a hovered font or style shown on the canvas (GitHub #887)

Engineering record of the search made on 2026-12-27, before the feature was built. The binding limits are in [legal-constraints-interface.md](legal-constraints-interface.md#font-and-style-preview-on-the-canvas); the design is in [font-canvas-preview.md](font-canvas-preview.md). Claims were read at the USPTO Patent Public Search service. An end date is the earliest non-provisional filing date plus 20 years plus the term adjustment, before any terminal disclaimer; the service gives no fee or lapse status.

## The design compared

While the options bar's font list or style list is open, the entry under the pointer, or the one an arrow key reaches, is laid out in a copy of the document's own text and drawn over the canvas in the place of that text. One entry at a time. A pick applies it as one undo step; closing the list drops the drawing. The document does not change until the pick.

## Published earlier work that describes it

The closest patents found are past their terms, and their text describes the same steps:

- **Corel, "Real time preview"**: US 6731309 (filed 1998-08-28, ended 2018-08-28), US 7827483 (continuation, 1010 days of adjustment, ended about 2021-06-03), US 9092119 (146 days, about 2019-01-21) and US 8700996 (2018-08-28). Claim 1 of US 7827483: identify a font in a menu or toolbar by hovering over it for a predetermined time, put its font code into the active document and update the display without a confirmation, push the change onto the undo stack when it is confirmed, and take it out when another font is identified or none is confirmed. Dependent claims name a graphics editor and selected text.
- **Microsoft, gallery previews**: US 7231602 (filed 2000-11-29, 729 days, about 2022-11-28), US 7594174 (same priority, 337 days, about 2021-11), US 8146016 (filed 2004-09-30, 383 days, about 2025-10-18), US 10521081 (191 days, about 2025-04-09) and US 9645698 (458 days, about 2026-01-01): formatting from a gallery shown on the document while the pointer is over it.

Patchy's preview differs from the Corel text in one respect that has nothing to do with the patents: it never writes the font into the document before the pick ([why](font-canvas-preview.md#nothing-is-stored-before-the-pick)).

## In force, and what each needs

| Patent | To about | What its claims need that the design does not have |
| --- | --- | --- |
| Adobe US 11062080 | 2039-10 | Font tables kept encrypted or obfuscated in caches and decrypted in part for a preview |
| Adobe US 11403456 (continuation) | 2039-09-10 | A downloaded font file cut down to custom tables for the preview |
| Adobe US 10592590 | 2036-09 | Previews of fonts that are not on the computer, from a transmitted character subset, with the rest downloaded later |
| Adobe US 10210141 | 2036-06 | A mark on the canvas at a character that has alternate glyphs, opening them there |
| Celartem US 8413051 | 2031-03 | Several preview panes over the page that can be removed, are drawn transparent, and merge into one scrolling pane |
| Microsoft US 9940744 | not computed | Remote fonts with a temporary fallback until they arrive |
| Microsoft US 10140269 | not computed | Proposed changes to a spreadsheet |
| NHN US 8281284 | not computed | Temporary nodes in a web page editor |

US 11301124 and US 9606702 (Microsoft) were seen in the lists and not read in detail; HTC US 9152240 could not be read (the request timed out).

## Own text in the font list's sample area (2026-12-29)

Compared before it was built (GitHub #887 follow-up). The list's existing sample area showed the pointed-at font's name and a stock sentence; it now shows the start of the user's selected text in place of the sentence. Against the limits above: the fonts are the ones the computer or Patchy already has, loaded whole, with no download, subset or encrypted cache (US 10592590, US 11062080, US 11403456); it is one fixed area inside the open list, not panes over the page that can be removed, are transparent or merge (US 8413051); nothing new is drawn on the canvas (US 10210141); one font shows at a time, the one the user is on, and the text decides nothing about which fonts are listed or in what order. The watch item on several samples at once is not reached. No new query was run, and no conflict was found. The same change adds a preference that turns the canvas preview off, which adds no step to compare.

## Queries

USPTO service, US patents and published applications: title and claim-text queries on font or typeface with preview, hover, live preview, temporary and menu; the assignees Adobe, Apple, Google, Microsoft, Monotype, Corel and Canva; the classes G06F40/109, G06F3/0482 and G06F40/103 with font and preview words; and the later documents that cite US 7827483, US 6731309 and US 8146016. No patent in force was found on showing an installed font on the document's own text while a list is browsed. A keyword sweep cannot prove a negative, and only US documents were searched.

Watch items: repeat the assignee and class queries before the preview gains fonts that are not installed, several samples at once, or suggestions.
