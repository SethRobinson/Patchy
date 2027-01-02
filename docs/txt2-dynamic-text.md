# Photoshop Dynamic Text in a PSD

Photoshop 2027's Dynamic Text (GitHub issue 896) keeps the words of a type layer at one nominal size and sizes every line itself, to a Block (all lines equally wide), a circle, an arch or a bow. Patchy's own [Fit Lines to Width](text-fit-lines.md) *(legal)* sizes lines too, in ordinary text, and never writes a Dynamic Text layer. Patchy opens a Block as ordinary text that draws the same picture, shows the other shapes as Photoshop's pixels, and keeps the layer Dynamic for as long as its text is left alone. Everything here was captured from Photoshop 28.0 over COM on 2027-01-01 and 2027-01-02; the files are in `local-test-fixtures/psd/dynamic-text/`, each with Photoshop's own render.

Code: `src/psd/psd_dynamic_text.{hpp,cpp}`; the writer's part is in `build_text_engine_block` (psd_document_io.cpp). Parent: [txt2.md](txt2.md).

## Where the file has it

| Place | Key | Meaning |
|---|---|---|
| TySh text descriptor | `TxMg` enum | The shape: `TxBT` Block, `TxCR` circle, `TxSU` arch, `TxSD` bow. Ordinary text says `TxNM` (none) in the fixtures of Photoshop 26.9 and 26.11, and has no key in those up to 26.3 and from 27.8 on |
| | `TxLg`, `TxWG` doubles, `TxMP` bool | Line gap, word gap, `textDynamicMagicPath` (true) |
| TySh EngineData | `/FontSize` | The nominal size on every run; no line size anywhere. Point text (`/ShapeType 0`) |
| TySh `bounds`, `boundingBox` | | The fitted block, from its top left corner, where the transform puts the origin |
| Txt2 frame `/0/8/0[i]/0/2` | `/15` | `true` for Dynamic Text; ordinary frames have no such key |
| | `/16` | `1` for Block |
| | `/18` | `<< /0 line gap /1 word gap >>`, only when they are off the defaults (0.25 and 1) |
| Txt2 object `/1/1[i]/1/2` | layout cache | The only place with the line breaks and line sizes |

**Circle, arch and bow** are text on a path ([path-text.md](path-text.md)) with no `/15`: frame type 2, the contour in `/0/1/0`, and a range that stops just short of a full circle (0 to 3.94 of 4). `/0/2/11` holds `/19 true`, `/20` the factor on the nominal size (1.617 for the circle fixture), `/2` the panel's Position when it is off the default, and `/22 .025`. The descriptor names the shape and `TxMP` is true.

For a Block the frame decides, not the descriptor: a layer turned back into ordinary text over Action Manager loses `TxMg`, keeps `/15 true`, and still shows its sized lines over a 40 px `/FontSize`. So a `TxNM` beside a frame with `/15 true` is a Block too.

`dynamic_text_descriptor_shape` takes only the four known shapes. `TxNM` and any value a later Photoshop adds count as no shape: taking ordinary text for Dynamic costs every such layer its redraw from letters, while a new shape Patchy does not know still opens with Photoshop's pixels.

In the cache, each `/L` is one line, top to bottom: `/10` its baseline from the block's top, and in its `/S` segments `/16` the first character and `/15/0` the length, the break character included. Each word and each run of spaces is a `/GG` group: `/0/0` its position, `/6[]/21/1` the glyph positions ending in the group's advance, `/11/1` and `/11/2` the scale of the nominal size, `/11/7` the cap height (words only). The first word starts left of zero by its own side bearing, so what lines up is the ink. An empty line's group has no position.

## What Photoshop does with it

- Every line's ink is as wide as the block; the block is fitted into the layer's box by width or height, whichever binds. Paragraph alignment has no effect on the picture.
- It breaks lines of its own where that fills the box better: "big sale this week" is one line at a 200% line gap and two at the default.
- The panel takes a word gap of 0% to 300% (default 100%) and a line gap of 0% to 200% (default 25%), and says so when a number is out of range. The word gap multiplies the space's own width: 0 leaves no space, 3 is three spaces wide. The descriptor takes numbers below 0, which draw like 0.
- Clearing the panel's Dynamic fit box brings back ordinary box text at the nominal size, with the box's width and the block's height.
- Setting a gap over Action Manager lays nothing out until the next change; setting the layer's own `textClickPoint` again does.

## Reading

`apply_dynamic_block_layout` turns the record into ordinary point text before the layer is made: one paragraph per cached line (the space Photoshop broke at becomes the line break; a break without a space gets one of its own), each run's size and baseline shift times the line's scale, fixed leading from the baselines, a horizontal scale on the spaces for a word gap, and a small indent per line for the side bearing. A list's setting is dropped: Photoshop draws no markers in a Block. An empty line's size and leading also go on the line break before it, where Patchy's text keeps them. The transform's origin moves from the block's corner to the first baseline, with the bounds. Every line takes the first paragraph's side, because point text has one anchor. Centered lines get no indent: Photoshop ignores the indents of centered point text (probe, January 2027: `HHHH` at 40 px centered with a start or end indent of 40 px does not move; left and right aligned text moves by 40 px), so each can sit a pixel or so off its place in the Block. Patchy's own layout still moves centered point text by half an indent.

`kLayerMetadataPsdTextDynamic` marks the layer. It holds the shape, whether the lines were read, the distance the origin moved, a digest of the text settings, and the two gaps, which Fit Lines to Width starts from. A curved layer's frame holds keys the path reader does not accept, so its text is protected like that of any other unread path frame: the pixels stay and the Type tool refuses it. With no cache, lines that do not cover the text or vertical text, a Block opens with its words at the nominal size: its pixels are right, and a transform resamples them instead of drawing the text again.

The layer opens with Fit Lines to Width off. Opening such a text in the Type tool shows a yellow status note that an edit makes it ordinary text.

## Writing

- **Text as it was read** (untouched, moved, scaled, turned): the file's TySh goes out byte for byte with only its six transform numbers replaced, mapped back to the block's corner, and the Txt2 object stays with its layout cache. That cache is an exception to the rule that no cache is written: it is Photoshop's own, for the same object, and without it the next open would have no line sizes.
- **Edited text**: ordinary text with the sizes, breaks and leading it had, authored like any other regenerated layer. A Type session gives the line break before an empty line the format of the letters in front of it, as in any text, so after an edit Patchy draws that empty line at their size; the file has the right one.
- **A copy of the layer** shares the object by its index. When one of the two is edited, it gets an object of its own. A layer pasted from another file, whose index means some other object, is written as ordinary text.

## Driving it over Action Manager

`set` on the target `textLayer` with `textDynamicConvert` (enum of the same type): `textDynamicToBlockType`, `textDynamicToCircle`, `textDynamicToSemiCircleUp` (arch), `textDynamicToSemiCircleDown` (bow), `textDynamicToNoDynamic`; `textDynamicLineGap` and `textDynamicWordGapV2` are doubles. Only the Block is laid out this way. For the three curves the layer takes the setting but keeps its straight lines, its frame stays an ordinary box, and every re-layout holds Photoshop up for 30 to 130 seconds. Real curved layers come from the Dynamic Text button in the Type tool's options bar, which is how the fixtures were made.
