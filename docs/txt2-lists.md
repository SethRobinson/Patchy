# Bullets and numbering in Photoshop files

Part of [txt2.md](txt2.md) (the block's format, key map and writer). What Photoshop 28 stores for a list and how it draws one, measured over COM on 2027-01-02. What Patchy does with it, and where its numbers differ on purpose: [text-lists.md](text-lists.md).

Captures: `local-test-fixtures/psd/lists/` (gitignored; a `.psd` and a `.png` each), made by `scripts/dev/txt2/ps-capture-lists.ps1` from throwaway documents. It sets a list the way the Paragraph panel does: Action Manager `set` on the `textLayer`'s `paragraphStyle`, with a `listStyle` object of class `listStyleDetails` (`listStylePredefinedTag`, or `bulletListStyleTag`) and the integer `listTier`.

## Records

- **Only the Txt2 block has lists.** A paragraph sheet's `/36` is an index into the ListStyleSet `/0/9/0[]` or `/nil`, and `/37` the level. Without a list they are `/36 /nil /37 0`. The TySh EngineData has one paragraph run per paragraph and no list key, so a layer read through the old-text path can carry no list.
- **Levels are 0 to 8.** Photoshop writes 0 for a 9.
- **ListStyleSet** `/0/9`: `/0 [ << /0 << /0 (name) /6 kind >> >> ... ]` and `/1 [ << /0 index >> ... ]`. Photoshop 2026 and 2027 write the same eleven in every file, and so does Patchy's template. Files of older versions have no `/0/9`; the writer adds the set when a paragraph needs it (`text_list_styles_are_added_to_a_block_without_them`).

| Index | `/0` name (each ends in `ListStyleTag`) | `/6` kind | Patchy's name |
| --- | --- | --- | --- |
| 0 | `kPredefinedNumeric` | 1 | `number` |
| 1 | `kPredefinedUppercaseAlpha` | 2 | `upperAlpha` |
| 2 | `kPredefinedLowercaseAlpha` | 3 | `lowerAlpha` |
| 3 | `kPredefinedUppercaseRomanNum` | 4 | `upperRoman` |
| 4 | `kPredefinedLowercaseRomanNum` | 5 | `lowerRoman` |
| 5 | `kPredefinedBullet` | 6 | `bullet` |
| 6 | `kPredefinedDashBullet` | 6 | `dash` |
| 7 | `kPredefinedEmptyCircleBullet` | 6 | `circle` |
| 8 | `kPredefinedFilledSquareBullet` | 6 | `square` |
| 9 | `kPredefinedSingleZeroPrefixNumeric` | 7 | `number01` |
| 10 | `kPredefinedDoubleZeroPrefixNumeric` | 8 | `number001` |

The reader goes by the name, so a file whose set has another order reads right.

## Markers

| Style | Levels 0 to 8, first item |
| --- | --- |
| number | `1.` `A.` `I.` `a.` `i.` `1)` `A)` `I)` `a)` |
| number01, number001 | `01.` or `001.`, then as number |
| upperAlpha | `A.` `1.` `a.` `(1)` `(a)` `i.` `A.` `1.` `a.` |
| lowerAlpha | `a.` `1.` `i.` `a)` `1)` `i)` `(a)` `(1)` `(i)` |
| upperRoman | `I.` `A.` `1.` `a.` `(1)` `(a)` `i.` `I.` `A.` |
| lowerRoman | `i.` `a.` `i)` `a)` `(i)` `(a)` `i]` `a]` `[i]` |
| bullet | • ▪ ◦ ▫ and again from the first |
| dash | - ▪ ◦ ▫ |
| circle | ◦ ▪ • ▫ |
| square | ▪ • ◦ ▫ |

After `z` come `aa`, `bb`, `cc`: the letter again, as often as the alphabet went round.

## Places

- **The text's offset** for a style and level is the level's start, plus the widest marker any item of that style and level has in the layer, plus 18 px. The 18 px are the layer's own pixels and change with neither the type size nor the resolution.
- **A level starts** at the text offset of the level above it in the same style. A level no item has is 18 px wide.
- **The first line**: the marker at start indent + first line indent + the level's start, the text at start indent + first line indent + the offset. **The lines that wrap**: start indent + the offset.
- **A line break inside an item** (Shift+Return, `\x03` in the text) starts a line like a wrapped one: no marker, no number. The file has a paragraph run for each of its lines, with the same settings. With one run over both, Photoshop lays them out as one line, so `split_paragraph_runs_at_line_breaks` writes them apart and the reader joins them.
- **Empty items** have a marker, at the end of a text too.
- **Aligned text** is laid out in the width that is left, and the marker keeps its distance in front of the first line.
- **Point text** moves away from its anchor by the whole offset, whichever way it is aligned; vertical point text does too, down the column.
- **Right to left** everything is mirrored, the marker too: `1.` is drawn with its period on the left.
- **Vertical**: the marker's characters stand on each other at the top of the first column, one em each, then the 18 px; the next columns start at the offset.

## Look

A marker takes the font, size, color, horizontal scale and baseline shift of the paragraph's first letter; an empty item has a marker too, in the look of its paragraph mark. Underline, tracking and capitals do not reach it.

[Dynamic Text](txt2-dynamic-text.md) keeps the setting of its paragraphs and draws no markers (a Block, Photoshop 2027).

## Counting

Photoshop counts on past a plain paragraph and past a bullet of any level (`gap_plain.psd`, `gap_bullet.psd`). Patchy does not ([text-lists.md](text-lists.md#counting)).

**No start number was found in Photoshop's files.** In the 113 captures the two paragraph keys and the ListStyleSet above are all a list adds, and no entry holds a first number. In `gap_plain.psd` the item after the plain paragraph, which Photoshop draws as 3, has the same sheet as the first one. Patchy keeps its [start numbers](text-lists.md#start-numbers) in an image resource of its own (4218) and writes no key of its own into these records.
