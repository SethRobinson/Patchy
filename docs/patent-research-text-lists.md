# Patent research: bullets and numbering (GitHub #899)

Engineering record of the searches made on 2027-01-02, each before its part was built: lists, then [lists that start while typing](#lists-that-start-while-typing), then [a start number the user types](#a-start-number-the-user-types). The binding limits are in [legal-constraints-interface.md](legal-constraints-interface.md#bullets-and-numbering); the design is in [text-lists.md](text-lists.md). Claims were read at the USPTO Patent Public Search service ([method](patent-research.md#reading-patent-text)) on that day. An end date is the earliest non-provisional filing date plus 20 years plus the term adjustment, before any terminal disclaimer; the service gives no fee or lapse status.

## The design compared

A paragraph has a list style (a bullet or a kind of number) and a level. The marker is drawn in front of the paragraph's first line from those two settings; it is never part of the text. An item is always exactly one paragraph. Numbers are counted from the top of the text layer:

- a numbered paragraph counts on from the last one of its own style and level;
- a shallower item of its style starts the deeper levels again;
- a paragraph without a list ends every count, so the next number is a 1 again;
- a bullet ends the counts at its own level and deeper.

Taking the list off a paragraph leaves a plain paragraph: no marker, no item indent, and no tie to the item above it. A list starts where the user sets one in the panel, or types its mark.

## Claims in force: one item made of several paragraphs

Adobe's family "System and method for editing an item list in electronic content". Its description names one item per paragraph, with a second list started below a separate paragraph, as the conventional way (paragraphs 14 and 15), and claims the other way: an item of several paragraphs, with the numbers going on past the ones that have none.

| Patent | To about | What the independent claims need | The design |
| --- | --- | --- | --- |
| US 7945595 B1, filed 2008-05-12 (+424 days), claims 1, 8, 11, 16 and 21 | 2029-07 | 1, 11, 16, 21: an item converted to "a separate paragraph below the first item", which becomes "a part of the first item", and another item below it with "continuity being maintained between the first item and the another item". 8: a command that suppresses the marker, a separate paragraph without one, a command that resumes it "in continuity", and one that makes the separate paragraph a further item | No paragraph is part of another paragraph's item, and no number goes on past a paragraph without one |
| US 8396900 B1, its continuation, filed 2011-04-06 (+35 days), claims 1, 8, 11 and 18 | 2028-06 | 1, 11: a second item converted to "a separate paragraph of the first item", so that it becomes "a part of the first item". No continuity element. 8, 18: an item "comprising a plurality of paragraphs", one of which is converted to a further item between two numbers in continuity | A paragraph whose list is taken off belongs to no item and keeps no item indent. An item never has two paragraphs |
| US 8849869 B2, its continuation, filed 2013-03-11, claims 1, 9, 14 and 18 | 2028-05 | 1, 14: as claim 1 of US 8396900, for items created in the document. 9, 18: as its claim 8 | The same |

A line break inside a paragraph (Shift+Enter) gives an item a second line without a marker. It is the same paragraph, and there is no command that turns such a line into an item or an item into such a line.

## Photoshop files that hold the other kind of list

Photoshop counts on past a plain paragraph. A file may therefore hold 1, 2, a plain paragraph, and 3. Patchy keeps the file's list settings as they are and keeps showing Photoshop's pixels until the layer's text is drawn again; then it draws its own count, 1, 2, a plain paragraph, 1. The file gains nothing that names the plain paragraph as part of an item, because Photoshop stores nothing of the kind: only a style and a level per paragraph.

## Also read, without a step of the design

- Adobe US 11430166 B1 (to about 2041-09): a number laid over a copy of an image as the bullet. Patchy's markers are letters of the font; image bullets are not built.
- Google US 9384176 B2 (a document model with a list entity referred to from the character string), Microsoft US 7650566 B1 (list definitions and instances in a markup file) and US 7370274 B1 (formatting objects by reference).
- Microsoft US 9384172 B2: multi-level lists detected in fixed-format documents. Patchy detects no lists.
- WeTransfer US 9965445 B2, US 10521493 B2 and US 11379650 B2: a format that starts from a gesture.
- Published applications US 2026/0330720 and US 2026/0244841 (Adobe): hierarchical document data, and widows and orphans in it.

Seen by title only: Apple US 8380753, Microsoft US 7836399 and US 7295708, Konica Minolta US 10310710 and US 9842251, Adobe US 11769006, US 12124794 and US 10839139.

## Lists that start while typing

A search of its own, made on 2027-01-02 before it was built.

### The design, step by step

1. **Trigger.** A space typed straight after one of 15 fixed marks (`-`, `*`, `1.`, `a)` and the like), when the mark was typed at the first place of a paragraph without a list. Only the letters typed last, without a break, are looked at.
2. **The typed characters.** The mark and the space are removed, and the paragraph gets the list style, as from the Paragraph panel. No other paragraph is read or changed.
3. **What is shown.** The list. No highlight, button, menu or message.
4. **Undo.** The change is one ordinary step of the edit. Undo puts the two characters back. Nothing records that it was undone.
5. **The preference.** A box the user ticks or clears. Nothing else turns the function on or off.

### Compared

| Document | To about | What the independent claims need | The design |
| --- | --- | --- | --- |
| Slack US 10430512 B1 and US 11636260 B2 (one family, with US 2020/0151388) | 2038-05 | A trigger in the input gives a structured message in a group-based communication interface; the structured message is parsed back to plain text, and that is sent to a communication server for storage | No messages, no way back to plain text, no server |
| M. Nusbaum US 8732575 B2, claims 1, 8 and 14 (listed active by Google Patents, read that day) | 2032-10 | The number of undos of one kind of automatic formatting is monitored and compared with a stored threshold, and that formatting is disabled when it is exceeded | No undo is counted or stored, and nothing but the preference turns it off |
| Adobe US 2026/0099662 A1 (application, filed 2024-10-07; not granted when read) | | Several complex regular expressions are generated for list-marker patterns; lists are found with them in received text; the markers found are replaced with ones that inherit a style package | A fixed table, one mark that was just typed, no search of text, no style package |
| I.Q. Joe US 12204848 B2 (with US 11003839, US 11386260 and US 11861297) | | A typed word is corrected and highlighted, and a mechanism on the highlighted word puts the original back | No word is corrected, nothing is highlighted |
| Oracle US 12277158 B2 (and US 2024/0126800) | | A query, rows parsed by list-detection rules, a second set of content made from them | None of these |

**Watch:** the claims of US 2026/0099662 as granted. Look at them before the table grows into patterns, or before lists are found in text that is already there.

Also read, without a step of the design: Apple US 11188308 and US 10204096, Google US 9384176, Adobe US 11042694 and US 11610046, Atlassian US 12216984, SAP US 10635855, US 12340184 (a table from three or more rows), US 9286935, and the published applications US 2017/0046319, US 2025/0200276 (Canva) and US 2013/0205205.

### Published earlier work

- **Microsoft US 5778402** (filed 1995-06-07, issued 1998-07-07, its term over) and its continuation US 5900004: formatting a document as the user types. The description has the same case: an asterisk typed as a paragraph's first character, a space and a word become a bulleted paragraph, which Undo takes back.
- **Word 95 and Word 97**: Microsoft's article Q157478, "What's New in Word 97", says that Word makes numbered and bulleted lists when a list is begun with a number or an asterisk, new in Word 95. Q159941 and Q165301 name the option for it, "AutoFormat As You Type".
- **OpenOffice Writer's guide** (2008): `-`, `*` or `+`, or a number and a period, then a space.
- **Google Docs** (Workspace Updates, 2014-09-16): `*` or `-` and a space, `1)` or `a.` and a space; on by default, with a preference.
- **Microsoft US 5761689** (automatic correction while typing, filed 1994-09-01) and US 6583798 (a mark and a menu beside an automatic change, filed 2000-07-21): their terms are over. Patchy shows no such mark.

### Queries

Claim text, titles and descriptions: a list with typing, keystroke, space, automatic format, trigger, markdown or shortcut; list detection; undo of an automatic format; autocorrect. Classes G06F40/103, G06F40/106, G06F40/109, G06F40/117, G06F40/166 and G06F17/24. Assignees Microsoft, Adobe, Apple, Google, Atlassian, Notion, Canva, Figma, Slack, Samsung and Tencent.

## A start number the user types

A read of its own, made on 2027-01-02 before it was built: every independent claim of US 7945595 (1, 8, 11, 16, 21), US 8396900 (1, 8, 11, 18) and US 8849869 (1, 9, 14, 18) word for word, and the description of US 7945595.

### The design, step by step

1. **The value.** The user types a number for one numbered item, in the Paragraph panel or in a script. It is stored with that paragraph.
2. **What is drawn.** That item shows the number, and the items after it count on from it by the rules above. An item without one counts as before: from 1, and from 1 again after a plain paragraph.
3. **It is fixed.** Items added, removed or turned into plain paragraphs above it leave it as it is. Only the user changes or clears it. Without it, the item counts as one that never had it.
4. **Nothing suggests it.** No command, button or key goes on from the list above, the field is never filled in, and nothing says what number the list above ended at. Photoshop's own count is never turned into one.

### Compared

The case is 1, 2, a plain paragraph, and an item the user sets to 3.

| Claims | What they need | The design |
| --- | --- | --- |
| US 7945595 claims 1, 11, 16 and 21; US 8396900 claims 1 and 11; US 8849869 claims 1 and 14 | A separate paragraph that is "a part of the first item", or (21) a first item "comprising N paragraphs" | A plain paragraph belongs to no item and has no item indent, with a start number below it or without |
| US 8396900 claims 8 and 18; US 8849869 claims 9 and 18 | A first item "comprising a plurality of paragraphs", one of which is turned into a further item | The same: an item is one paragraph |
| US 7945595 claim 8 | See below | See below |

Claim 8 of US 7945595 names no part of an item, so each of its steps was compared:

| Step of claim 8 | The design |
| --- | --- |
| "receiving a command to resume presentation of an ordered demarcation", and "in response to the command to resume, a second ordered item demarcation being presented" | There is no such command. Turning the list on starts a count, and the item shows 1. The 3 is shown because the user typed it |
| "order continuity being maintained between the first ordered demarcation and the second ordered demarcation, the continuity being independent of the separate paragraph" | Nothing relates the two numbers. The 3 is not computed from the items above, and it stays 3 when one of them is added or removed |
| "converting the separate paragraph to the further item, the converting causing a further order demarcation [...] being between the first order demarcation and the second demarcation in continuity" | The plain paragraph made an item counts on and shows 3, and the item that was set still shows 3: 1, 2, 3, 3. No number is made room for |

The description of US 7945595 sets its method apart from this design. Paragraph 15 calls it the usual approach to start a second list below the separate paragraph, with a first item "ordered to begin where the last item in the first list ends", and names the drawback: when an item of the first list goes, "the user is usually required to update the numbering in the second list". That is step 3 above.

### Published earlier work

- **HTML 3.2** (W3C Recommendation, 1997-01-14): `START` on an ordered list and `VALUE` on an item set the number, and "You can't indicate that numbering should be continued from a previous list".
- **HTML 4.01** (1999-12-24), 10.2: "it is not possible to continue list numbering automatically from a previous list [...]. However, authors can reset the number of a list item by setting its value attribute. Numbering continues from the new value for subsequent list items." `start=3` means C in a letter list and iii in a Roman one.
- **CSS2** (1998-05-12), 12.5: `counter-reset` with an integer.
- **RTF 1.5** (Microsoft, April 1997, for Word 97): `\pnstart` "Start at number", and `\levelstartat`, the start-at value of a list level.
- **OpenDocument 1.0** (OASIS Standard, 2005-05-01), 4.3.2: `text:start-value` on a list item "restarts the numbering of the list at the current item". Its `text:continue-numbering`, a list that follows the one before it, is what Patchy leaves out.
- **InDesign CS3**, described by the University of Wisconsin-Eau Claire ("Working with Bulleted and Numbered Lists", updated 2008-08-01; a guide to a 2007 program): "If you want to insert text without a number between list items, you must use the Start At mode option to continue sequentially numbering paragraphs after the non-numbered one."

### Also read, without a step of the design

Microsoft US 9384172 B2 (lists found in fixed-format documents), US 10360286 B2 (colors that mark layout objects, to test a conversion) and US 9798925 B2 (Foxit, seen by title), Canon US 7281209 B2 (page numbers of a document's sections, each with a start), Sony US 7984076 B2 (sentences taken from structured text), US 12277383 B2 (footnote numbers), IBM US 4357680 (text blocks, filed 1980) and the application US 2002/0107896 (reference numbers in a patent draft).

### Queries

Claim text: start, initial or beginning number or value with a numbered list; restart or continue with numbering; list item with start value; ordered or numbered list with paragraph; renumber with list or paragraph; number or counter with paragraph and start, initial or reset; list marker, label or number; automatic numbering. Titles: numbering with paragraph, outline or document; list with bullet, number or item. Descriptions: "start at", "starting number", "start value", "restart numbering". Classes G06F40, G06F17 and G06F3, and the 14 patents that cite the Adobe family.

## Published earlier work

- **CSS2** (W3C Recommendation, 1998-05-12), 12.5 "Automatic counters and numbering" and 12.5.1 "Nested counters and scope": generated numbers that are not part of the text, and a counter of its own for each nesting level, so an outer list goes on after an inner one.
- **HTML 4.01** (W3C Recommendation, 1999-12-24), 10.2 and 10.3: ordered and unordered lists, lists nested in each other, `list-style-type` kinds of numbers, hanging layout by the browser.

## Queries

USPTO service, US patents and published applications. Claim text and titles: bulleted or numbered list with paragraph; list style; list marker; list item with indent; hanging indent; nested list; list level; renumber; bullet character and bullet glyph; item demarcation. Classes G06F40/103, G06F40/106, G06F40/109 and G06F40/166 with bullet. Assignees Adobe, Apple, Google, Canva and Figma.

## Not compared

- Lists found in text that is pasted, opened or already there; marks learned from the user or made from patterns; a list that turns itself off after undos; a button or mark beside a list that started.
- A command or key that goes on from the list above, a number suggested or filled in from it, a start number that follows the items above it or is taken from a file's own count, and a list that starts from a typed `4.`.
- An item of several paragraphs, or a number that goes on past a paragraph without one: nothing before 2029-07-10 (US 7945595), then a new look at the family.
- Bullets made from an image, lists shared between text layers, detecting lists in imported text.

Only US documents were searched, and a keyword sweep cannot prove a negative.
