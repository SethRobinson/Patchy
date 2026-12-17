# Missing-font suggestions and font downloads: claim comparison (December 2026)

Split from [patent-research-font-matching.md](patent-research-font-matching.md). Engineering claim comparison for three parts of GitHub issue 844, made before they were built (merged 2026-12-17) and checked against the built design on 2026-12-18 for Adobe US 2026/0147973: suggesting open replacements for a missing font from a prepared table, downloading open fonts on request, and searching a Google Fonts index from Find Matching Font. Binding boundary: "Missing fonts and font downloads" in [legal-constraints-scanning.md](legal-constraints-scanning.md#missing-fonts-and-font-downloads). License terms: [legal-licensing.md](legal-licensing.md#google-fonts-catalog).

Claims were read from the granted text (or the published application where noted) at the USPTO Patent Public Search service on 2026-12-17 ([method](patent-research.md#reading-patent-text)); application status was read the same day from the legal event list on each publication's Google Patents page. End dates are estimates: earliest non-provisional US filing plus 20 years plus term adjustment, before any terminal disclaimer or lapse. Not read: prosecution histories, claims as amended after publication, non-US family members. A keyword sweep of US documents cannot show that nothing else exists.

## Designs as compared

- **Table.** Made ahead of time, off the user's computer: each font is drawn as the same fixed sample lines, font against font, and Google Fonts families are ranked by normalized correlation, line shape, stroke weight, slant and letter size at one point size, with no trained model. Patchy ships only the result: a font name and up to three family names with a closeness value. At run time the missing font's name is looked up. Nothing is read from the document except that name.
- **Offer.** The Missing Fonts dialog names the missing font when the catalog has it, else the hand-written substitute pairs, else the table's families. The user picks, and a button downloads the picked fonts. The question before an edit of imported text in a missing font has a font list that starts on the same suggestion. An installed stand-in is checked for having the text's characters, and for nothing else about the text. The catalog list (names, file addresses, sizes, checksums, licenses) ships with Patchy.
- **Download.** One whole, unmodified font file per request from a fixed address, only after a click; kept in Patchy's own folder and registered for Patchy alone. Installing for every application is a separate button that opens the file in the operating system's font installer.
- **After the pick.** Text edited in the picked font keeps its size and spacing. A text box whose last line the picked font alone hides grows by up to a third of the text size, unless the saved picture ends too high to show that line. This runs on the one font already picked and never compares, orders or suggests fonts.
- **Index search.** Find Matching Font, after the user turns it on, also compares the selection with small grayscale letter pictures of the catalog's styles, composed on the computer into the typed line. Only Use Font on a catalog result downloads anything: that one font.

## Table

| Patent | Est. end | Independent claims require | Patchy's design |
|---|---|---|---|
| Canva US 12792819 | 2042-11-30 | Text in an embedded original font family; the family is not in the supported fonts data; a mapping record retrieved by that family, holding a replacement family **and a spacing modifier**; a new character spacing computed from the original spacing and the modifier; the text rendered with both | The lookup by name and the replacement family are alike. The table holds no spacing, width or size value and none is applied |
| Canva US 11907640 | 2042-05-11 | Glyph counts and the combined glyph width of the document's text, compared with each candidate family's combined width, to select the family | The document's text is never measured; the choice was made ahead of time on fixed sample lines |
| Adobe US 2026/0147973 (application) | see Watch items | As published, all 20 claims read: the font is unavailable; fonts selected by the layout its metadata indicates (claims 1, 13), or by visual similarity between an image of the document region and the region drawn in candidate fonts (claim 9); presented to replace it. The dependent claims add a preview, kerning, spacing or overset as the layout, an image of a region in the metadata, a machine learning model, replacement images, a mean square error and sorting | Neither the document's layout nor an image of its text is used to select, sort or present a font. Every selection the description gives works from an image or metadata of the document's own text ([0022], [0031], [0035] to [0042]) |
| Adobe US 12608966 | 2044-08-26 | A first image of a text frame in its first font and second images of its string within the frame's bounds, ranked by pixel-wise alignment | No text frame and no rendering of the document's text, at run time or ahead of time |
| Adobe US 10409896 | 2038-02-02 | Missing glyphs in a document; features extracted from their source font; target fonts ranked by similarity and by how many of the missing glyphs each replaces; shown for each missing glyph | No per-glyph list, no feature extraction at run time, no glyph replacement score |
| Adobe US 11386310 | 2040-12-01 | A machine learning model classifies the text's context category, which picks the replacement in a print system | No model, no reading of the text's subject |
| Adobe US 11295181 | 2040-02-22 | A font descriptor from the document compared with local descriptors; a local font's outlines modified to look like the source font | No descriptor, no modified outlines |
| Adobe US 11036915, claim 12 | 2036-03-10 | A request for fonts similar to a selected font; a pre-computed list made off the device **and** a supplemental list the device generates; font feature vectors compared with a threshold | One static table; the device generates no entries; no feature vectors |
| Adobe US 10783409, claim 8 | 2036-09-19 | A received font descriptor with the version value of a similarity model | No descriptor and no model version |
| Monotype US 9317777, US 9805288 | 2034-04-02; 2033-10-04 | A machine learning system trained on feature differences and people's similarity ratings | No learning system and no ratings |
| Celartem US 9519625 | 2031-11-22 | Information of the substitute font modified from the match, and the document changed to require it | The downloaded font's information is never modified |
| Infraware US 9229913; Konica Minolta US 8416243 | 2034-05-14; 2031-03-10 | Per-font reference sizes giving a new size for the replacement; characters scaled by ratios relating the two fonts | The text keeps its size; no ratio is stored or applied |
| Kingsoft US 12554919 | 2042-06-20 | A collaborative document typeset in a supported font by the original font's character sizes | No character sizes of the missing font |
| CSR Imaging US 8953182, US 9063682 | 2033-08-25; 2033-12-30 | A font strategy table of target font names that gains an entry for each unlisted name, with widths and emulation data sent to a printing device (US 9063682: downloading unlisted font data from a third party) | No printing device; the table is never extended from documents and holds no widths |

## Offer and download

| Patent | Est. end | Independent claims require | Patchy's design |
|---|---|---|---|
| Monotype US 9817615 | 2032-12-03 | A software agent acting on its own parses each character of the text to find that font information is absent, and requests it without user input | The missing font is known by name; nothing is requested until the user clicks |
| Apple US 8271470 | 2030-03-19 | For an unavailable font a document asks for, a search scope is determined in which at least one storage location is prohibited; the font found there is registered | One fixed catalog; no search of folders, volumes or networks and no scope to determine |
| Adobe US 10592590, claim 8 | 2036-09-18 | Fonts similar to a selected font; previews requested from a service for the absent ones; subsets of character information received and installed; then the rest of the chosen font | No preview request; a download is one whole file, never the remainder of a partial one |
| Microsoft US 10095529, US 10445111 | 2036-06-07 | A remote font call on application launch, for a font mapped from a linguistic characteristic | No launch trigger, no language mapping |
| Microsoft US 9940744 | 2035-03-11 | Text drawn in a local fallback while the remote font's data arrives, then drawn again | The layer keeps its saved pixels until the user resolves it |
| Adobe US 10657312; US 11030389; US 10503811 | 2036 to 2037 | A stub font first; a compressed character set sent to a repository | Whole files from fixed addresses; nothing about the text is sent |
| IBM US 11113450 | 2038-11-11 | A module decides by itself that a web page's font is unknown and adds it to the system fonts | Nothing is added without a click, and never to the system by Patchy itself |
| IBM US 8671342 | 2031-07-08 | A link to a font source inside a message's metadata; drawing instructions fetched from it | No address is ever taken from the document |
| Xerox US 9513851 | 2033-05-19 | A print service sends the user a message of options (upload a font, a link to one, an equivalent) and holds the print job | No print job or service |
| Celartem US 12536366, US 8555162, US 7958448 | 2029 to 2044 | Activation rules for cloud assets; font sets around an application's launch; fonts split out of suitcases | None of these steps |

## Index search in Find Matching Font

The matcher's own comparison is in [the parent record](patent-research-font-matching.md) and does not change: the reference stays the selected pixels and the typed text. New elements only:

| Patent | Est. end | Independent claims require | Patchy's design |
|---|---|---|---|
| Adobe US 11036915, claims 1 and 12 | 2036-03-10 | A selected font as the query, its representation retrieved from a stored list; a list the device extends when a font is installed | The query is pixels. The index is static: no entries are made for installed, added or downloaded fonts |
| Adobe US 10592590, claim 8 | 2036-09-18 | As above | The index is fetched whole, before any search and not for a list of absent fonts; results are drawn from it; the chosen font is one whole file |
| Brother US 2026/0268105 (application, claim 17 as published) | about 2046-03 if granted | The user picks a server font and enters a string; both are sent to a server, which returns display data | The typed text never leaves the computer |
| Celartem US 8488886; Google US 8755595 | 2031-10-05; 2031-12-05 | Single-glyph XOR against stored prototypes; per-character boxes refined and output as training data | The stored letters are composed into one line and compared as a line |

## Earlier work

- Adobe US 6073148 (priority 1995-12-07, term ended 2015): a document asks for a font the computer lacks; it is shown in a substitute, the desired font is obtained from a connected source, and the text is shown again in it. Adobe US 5185818 (filed 1991): substituting a font for one the computer lacks by matching each character's width.
- Celartem US 7197706 (filed 2000-08-30): a database of font specifications looked up when a document opens.
- Applications published and later abandoned, so no claim of theirs is in force in the US: Celartem US 2014/0035927 (a list of non-system fonts inside an application; the picked one enabled in that application only), Celartem US 2014/0280693 (a font fetched from a service into an application's own storage and activated there), Founder US 2014/0317497 (the user picks a font from a server's list and it is downloaded for one program), Microsoft US 2019/0171694 (previews of downloadable fonts from a local file of glyph outlines).

## Watch items

- **Adobe US 2026/0147973 (application 18/959,573) is about to issue.** Non-final action 2026-08-26, response 2026-09-17, notice of allowance 2026-10-05, issue fee paid 2026-11-06. Not granted on 2026-12-18: the query `18/959573.app.` finds nothing in the granted database, which then held the patents of 2026-12-15 (the same query form finds US 12792819 by its number). **The allowed claims have not been read** and can differ from the published ones. They are in the 2026-09-17 response and the notice of allowance, which Patent Center, the Open Data Portal and Global Dossier show only to a signed-in USPTO.gov account; the granted text needs no account. Patents issue on Tuesdays. Read them before the first release with any part of this feature. If granted, the term runs to about 2044-11-25 plus any adjustment.
- Canva US 12792819 is a continuation of US 11907640; a further continuation could be pending unpublished, and it has a European member, EP 4099209 A1 (status not read). Recheck the family before each release that changes the table.
- Recheck the Adobe US 12608966 family and Brother US 2026/0268105 on the same occasions.

## Facts that would change the comparison

- Any spacing, width, tracking, size or scale value in the table, or applied when a font is replaced.
- Measuring the document's text, its frame or its saved pixels to choose a replacement, or a Find Matching Font entry in the Missing Fonts dialog.
- A font in the missing-font question marked, ordered or preselected because Find Matching Font found it. Its Recent section lists the fonts used last, from any command, in order of use; Find Matching Font itself runs only from its own command, on pixels the user selected and text the user typed.
- The box growth or its check run for more than the picked font, or its result used to suggest one.
- Table or index entries made on the user's computer, or sent back from it.
- A download with no click; a font address taken from a document; a search of folders, drives or networks for a missing font.
- Partial font files, letter outlines in the index, previews drawn by a server, or the typed text in a request.
- Changing a downloaded font's names, metrics or outlines.

## Queries

USPAT and US-PGPUB, claim text, filed on or after 2006-12-01, on 2026-12-17: about 35 subject queries over font with table, mapping, name or family with substitute, replacement or alternative; missing, unavailable or unsupported fonts; download, install and activate with user interface terms; font-to-font similarity, grouping and ranking; original font; plus title and assignee lists for Adobe, Canva, Celartem and Extensis, and class G06F40/109. About 800 new titles were triaged and the claims of 42 further documents read. Two queries (license display beside a download; an image index with a download) returned nothing.
