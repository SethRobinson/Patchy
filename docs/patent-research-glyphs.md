# Patent research: the Glyphs panel (GitHub #900)

Engineering record of a search made on 2027-01-02, before the panel was built. The binding limits are in [legal-constraints-interface.md](legal-constraints-interface.md#glyphs-panel); the design is in [glyphs-panel.md](glyphs-panel.md). Claims were read at the USPTO Patent Public Search service ([method](patent-research.md#reading-patent-text)) on that day. An end date is the earliest non-provisional filing date plus 20 years plus the term adjustment, before any terminal disclaimer; the service gives no fee or lapse status.

## The design compared

**Characters.** A panel in the right column shows the characters of one font as a grid, drawn in that font: every Unicode code the font has, in code order. A menu narrows them by kind or by Unicode block. A search box takes a character, a code (`U+2605`, `2605`) or words of a character's name. The words are looked up in Patchy's own copy of the Unicode list of names; the grid then shows those of the found characters that the font can draw. A double-click or Enter types the character into the text being edited. A short row holds the characters inserted last.

**Other forms.** A second view of the same panel lists the other glyphs the font has for the **one character selected in the text**: one cell per glyph, in the font's order, the ordinary form first. A double-click gives that one character the glyph. The text keeps its character. The ordinary form takes the glyph off again.

Nothing of either view is drawn, marked or offered on the canvas.

## Claims in force

| Patent | To about | What the independent claims need | The design |
| --- | --- | --- | --- |
| Adobe US 10210141 B2, "Stylizing text by replacing glyph with alternate glyph", filed 2016-05-09 (+35 days), claims 1, 9 and 16 | 2036-06 | An indicator shown **inside the bounding box of the displayed glyph** when alternates exist, the alternates then offered **next to that box**, and the swap made by removing typographic features of the glyph and applying others | No indicator and no list at the text. The alternates are in the panel only, and only after the user opens that view |
| Adobe US 10366142 B2, "Identifier based glyph search", filed 2016-05-06 (+357 days), claims 1, 9 and 17 | 2037-04 | A query split into tokens, a font named by the input, a search **within that font** of identifiers **contained within the font** (glyph names, Unicode values, glyph numbers, CIDs) for ones that contain a token, and the glyphs found offered for placement | The search reads the Unicode list of names, which is no part of any font, and never a name, number or code inside the font. A code is looked up exactly. What the font can draw is only a filter on the result |
| Adobe US 11733785 B2, filed 2019-11-07 (+69 days), claims 1, 10 and 15 | 2040-01 | 1, 15: a default glyph picked in a first panel opens a second one with its alternates, and the one picked there becomes the font's default for text typed later. 10: glyphs of other fonts offered by a neural network's measure of likeness | The view starts from a character in the text, not from a cell. A pick changes that one character. No default changes, and typed text never takes a pick over |
| Monotype US 9626337 B2, filed 2014-01-09 (+171 days), claims 1, 11 and 21 | 2034-06 | A set of choices that exclude each other, each standing for one **typographical feature** of the font that can be applied to the text portion, shown for applying that feature | A cell stands for a glyph. The view names, lists and groups no features |
| Adobe US 11763064 B2, filed 2021-10-28 | 2041-10 | The kind of a swash found from a glyph's bounding box, and sequences of candidate glyphs | Nothing is detected, and a glyph is shown because the font lists it for the character |
| Adobe US 11763065 B2, filed 2019-10-24 (+114 days) | 2040-02 | A measure of how much a replacement improves the text, and a popup near it | Nothing is measured, ranked or recommended |
| Adobe US 11809806 B2, filed 2021-07-06 (+331 days) | 2042-06 | Glyphs put into clusters by likeness | The font's own order |
| Adobe US 11030388 B2, filed 2018-09-25 (+24 days) | 2038-10 | A glyph's edited outline kept as a custom glyph | Only glyphs the font has |
| Adobe US 11631206 B2, filed 2021-06-10 (+43 days) | 2041-07 | Text selected by a path drawn over it | The text edit's own selection |
| Adobe US 9465776 B2, filed 2013-11-26 (+331 days) | 2034-10 | The font list narrowed to fonts that have the glyphs the user selected | The font list never depends on a glyph |

No continuation of US 10210141 was found, and only US 11501477 cites it. Also read, without a step of the design: US 11314925 (Saudi Aramco, fonts for diacritics).

## Against the rule that was there before

The font preview entry said "no glyph alternates on the canvas: no mark at a character that offers other glyphs for it". That is what the independent claims of US 10210141 need, so the rule stays as it is. It does not speak of a panel, and neither do those claims.

## Published earlier work

- **Adobe Illustrator CS5** (manual last updated 2011-11-08, pages 335 and 336, `help.adobe.com/archive/en_US/illustrator/cs5/illustrator_cs5_help.pdf`): a Glyphs panel with the font's glyphs, a menu that narrows them, a double-click that inserts at the cursor, and an entry "Alternates For Current Selection" that lists the alternates of the character selected in the text.
- **PopChar X** (Ergonis; the product goes back to 1987): TidBITS, 2006-07-03, describes version 3.0 with a search field that takes a letter or a Unicode name and shows the matches in the chosen font; Macworld, 2008-07-09, describes version 4: type "euro", click the character, and it goes into the document.
- **Windows Character Map**: a grid of a font's characters, an advanced view with groups by Unicode subrange, and a search by name and by code, since Windows XP.
- **BabelMap**: search by name and by code point.

## Queries

USPTO service, US patents and some published applications. Titles with glyph, assignee Adobe (two queries, 42 and 21 results). Claim text: alternate glyph; glyph with panel or palette; panel with insert; character map, palette or picker; inserting a special character; recent, frequent or favorite glyphs; suggested or recommended glyphs; search by code point with insert; a grid of a font's characters with insert; search in an emoji panel; choosing or applying an OpenType feature; ligature or swash with font; variant glyph; stylistic set. Classes G06F40/109 and G06F3/0482 with glyph. Documents that cite US 10210141, US 11733785 and US 10366142.

## Not compared

- Search by a drawing of the glyph, by likeness, or across fonts. Names, numbers or codes stored inside a font.
- Other forms for more than one character at a time, for text typed later, or of ligatures and letter groups. Choosing by feature, or a preview of the text with each form.
- Anything at the text itself: a mark, a button, a popup or a list on the canvas.

Only US documents were searched, and a keyword sweep cannot prove a negative.
