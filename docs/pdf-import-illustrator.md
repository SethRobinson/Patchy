# PDF import: Illustrator .ai files

Split from [pdf-import.md](pdf-import.md): how an Illustrator `.ai` opens as the PDF it is, the two kinds Patchy turns away, and what a battery of files saved by Illustrator itself showed.

## Illustrator .ai files

Illustrator 9 and later write `.ai` as a PDF file, so an `.ai` opens as the PDF it is (issue 778). Patchy reads only that PDF: Illustrator's own private data in the file (the `AIPrivateData` streams) is never read, and nothing is ever written as `.ai`.

- **One question for reading, one for writing.** `opens_as_pdf_extension` (pdf_import.hpp: `.pdf` or `.ai`) is what every open route asks: the viewer and Import PDF (`open_document_path`, `load_document_interactive_once`), the non-interactive read, drops and the drop that opens through an import dialog, the folder scan that skips PDFs, Reopen and Revert, the Photoshop-layers probe, and Recent thumbnails. `is_pdf_extension` (`.pdf` only) stays the save-side question, so Save, Save As and Export know no `.ai`. `is_read_only_source_extension` counts `.ai`, which makes Save on an imported `.ai` a Save As that suggests `<name>.psd`. `formats::extensions_share_format` puts `ai` in the `pdf` family, so the open-by-content path sees no wrong name and adds no "named .ai" note. Image documents from the Images choice are `<file without .ai>-<n>`.
- **The filter row** "Illustrator Document (*.ai)" is read-only (no save extensions) and exists where `pdf_import_is_available()`. Like PDF, `.ai` is left out of every platform's "Open with" list (`claimed_nowhere`, open_with_registration_tests.cpp): a double-click belongs to Illustrator.
- **Three kinds of `.ai`** (`formats/illustrator_file`, Qt-free; `ui/illustrator_open` reads the file and keeps the last answer). `classify_illustrator_file` answers `Pdf`, `PdfWithoutContent`, `PostScript` or `Other`. A PDF it cannot look into (encrypted, damaged) counts as `Pdf`, so the PDF reader gives its own verdict.
- **PostScript** is `%!PS` at the start (after a byte-order mark, white space or a Ctrl-D) or an EPS preview header. Illustrator 31 writes it for the Illustrator 8, Illustrator 3 and Japanese Illustrator 3 compatibility levels (`%%Creator: Adobe Illustrator(R) 8.0`, `(TM) 3.2`); every level from 9 up is a PDF.
- **Saved without PDF content** ("Create PDF Compatible File" off). The file is still a PDF with one page, whatever the number of artboards, and that page stands in for the artwork: its content clips to the page and draws ONE form XObject eight times across it, and the form holds only Illustrator's note in kerned `TJ` pieces ("This is an Adobe Illustrator File that was / saved without PDF Content. ..."). `page_is_only_a_tiled_text_form` recognizes that shape, so the language of the note does not matter: the page has Illustrator's `/PieceInfo /Illustrator` entry, its own content (under 64 KB) holds nothing but `q Q re W n cm TL gs` and `Do` of one name, and that form's content holds only text operators with at least one show-text. Real artwork never matches: its content opens with a layer's marked content (`/OC /MC0 BDC`, or `/Layer /MC0 BDC` at the 9 and 10 levels), which is not in the accepted set. Reading the `/PieceInfo` key is all this takes from Illustrator's dictionary. The English words remain a second signal (the page's string operands, or the text the interpreter recovers, lower-cased with everything but letters and digits collapsed to single spaces, holding `saved without pdf content`) for a file of another make or shape. Only an English Illustrator was available: a note in another language is covered by the shape test and a made-up German file, not by a file a localized Illustrator saved.
- **The two unreadable kinds stop before any PDF window.** `unreadable_illustrator_file_reason` gives each its own translated sentence; `open_document_path` keeps such a file out of the viewer, and the interactive and non-interactive reads throw the sentence, so it reaches the Open failed box (or the log of an unattended run). `Other` (a PNG someone named `.ai`) stays off the viewer and Import PDF and opens by its content with the usual note.
- Tests: `illustrator_file_kinds_are_told_apart` (core, made-up files of each shape), `ui_illustrator_ai_opens_like_a_pdf` (a Unicode path through the viewer, Import PDF editable and Images, Save, an unattended script) and `ui_illustrator_ai_without_pdf_content_or_postscript_says_so`; with local fixtures `ui_pdf_local_stamp_ai_imports_like_the_pdf_if_available` and the two battery tests below.

## What the Illustrator battery found

December 2026, Illustrator 31.0 (2027) on Windows, driven through its scripting interface (COM `Illustrator.Application`, `DoJavaScript`; own documents only, closed without saving). The files live in `local-test-fixtures/illustrator/` with a README, the scripts that made them (`scripts/`) and Illustrator's own PNG of every artboard (`reference/`). They are never committed: the committed tests use made-up files of each shape found.

**The files.** One small document saved through every option (23 saves: each compatibility level, PDF content on and off at six levels, compression off, an embedded profile), and 15 content documents: point, area, path, rotated and tracked text; linear, radial and opacity-stop gradients; a clipping mask, blend modes, a group with a mode and opacity, a knockout group, an isolated group; CMYK process and spot colors, with and without an embedded profile; caps, joins, dashes and a hairline; compound paths with holes and an island; symbol instances; embedded, linked and missing-link images; drop shadow, blur and a rasterized object; three artboards of different sizes with one far from the origin; a 6000 x 4000 pt artboard; pattern fills; a gradient mesh (from Illustrator's own symbol library). Plus `presets/`: the 161 library and template files Illustrator installs, saved by a dozen versions from CS2 to 2026 on both platforms.

**Results.**

| What | Result |
|---|---|
| Compatibility levels | 3, Japanese 3 and 8 are PostScript and get that message. 9, 10, CS and CS2 write PDF 1.4, CS3 to CC write 1.5, 2020 and current write 1.6: all open. |
| Saved without PDF content | All 11 battery saves (levels 9 to current, compressed or not, one to three artboards) and 146 of the 161 installed files get the message; the same 146 a byte search for the note's words finds. |
| Artboards | Each artboard is a PDF page, in order, with its own size; Import PDF lists them all. A save without PDF content has one page. |
| Flattened import | Matches Illustrator's render on every file (mean difference about 1 level of 255 or less, 3.7 on the CMYK file through another profile). PDFium does not do knockout groups. |
| Editable import | Matches on text (39 layers for a document with path text: every glyph on a path is its own run), compound paths, symbols, strokes, images, effects (shadows and blurs arrive as images with their soft masks), artboards, CMYK and spot colors, clipping and blend modes. |
| Images list | Embedded, linked and missing-link images are all in the PDF and listed; a live effect adds its raster. |

**Fixed from it** (each with a core test on a made-up file):

- Dash lengths were left in user units while the stroke width was scaled, so at 144 ppi dashes came out half as long: `Interpreter::paint` scales the dash array and offset with the width (`pdf_vector_import_scales_dashes_with_the_page`).
- Gradients were given the Linear method, which blends in linear light (red to blue through bright magenta); a PDF shading and an SVG gradient blend the colors as written, which is Classic with smoothness 0 (`gradient_fill_from_shading`, and the SVG reader the same).
- A radial gradient was sized against the box's longer side; the renderer measures it along the chord at the gradient's angle (the height at the default 90 degrees), so on a page wider than tall it came out too small. `formats::place_radial_gradient` and its inverse `vector_export::gradient_export_geometry` now use that chord (`pdf_vector_import_gradients_blend_as_written_and_radials_keep_their_size`).
- CMYK numbers went through the ink formula, which makes process colors neon (100 percent cyan as 0, 255, 255). They now go through the profile an ICCBased space embeds, else the working CMYK space ([cmyk.md](cmyk.md)), 8-bit CMYK images row by row through `CmykToRgbTransform` (`pdf_interpreter_converts_cmyk_through_profiles`). Where the working space is the formula nothing changes.
- An isolated group (`/I true`) whose objects have blend modes of their own gets a folder even when the group is drawn Normal at full opacity, so a Difference shape inside no longer acts on the page behind it (`pdf_vector_import_keeps_blend_modes_inside_isolated_groups`).

**Known gaps in the editable import** (the flattened import shows all of them right, except knockout):

| Gap | What comes in | Size |
|---|---|---|
| Gradient meshes (shading types 4 to 7), and freeform gradients, which Illustrator writes the same way | Nothing, with a notice | Large: a mesh rasterizer, or a raster layer per mesh |
| Gradient opacity stops, opacity masks (an `/SMask` in the graphics state) | The artwork without the mask, with a notice | Medium: a luminosity soft mask rendered to a layer mask |
| Pattern fills | A flat color, with a notice | Medium: tiling patterns as pattern fills |
| Knockout groups (`/K true`) | Ordinary blending | Medium: no layer equivalent |
| Text on a path | One text layer per glyph, placed right | Medium: rebuilding path text from glyph runs |

Not reachable through Illustrator's scripting, so not in the battery: opacity masks, freeform gradients and variable-width strokes made by hand. Fonts were not judged: the test host draws most names in a stand-in.

Tests on the fixtures: `ui_illustrator_local_battery_matches_references_if_available` puts every battery file through what a user gets (the message, or Import PDF flattened and editable for every page) and compares with Illustrator's render, writing `test-artifacts/illustrator-battery/report.tsv` and the pictures; `illustrator_local_presets_classify_and_read_if_available` (core) classifies and reads the 161 installed files.
