# Emoji in text

An emoji is a picture in its own colours (COLR, CBDT, sbix or SVG tables), not an outline in the text's colour. Qt's font engines draw most of them well, and those stay the engine's, pixel for pixel. `src/ui/text_picture_glyphs.{hpp,cpp}` finds the ones an engine gets wrong and draws them; `text_render.cpp` asks it in every kind of text (point, box, area, vertical, path, turned, Photoshop layout).

## What the engines get wrong

| Engine | Fault | What Patchy does |
| --- | --- | --- |
| DirectWrite (Windows, Qt 6.8.3) | Draws nothing, and reports nothing, when the picture's box covers more than about 280,000 device pixels: the Segoe UI Emoji smiley from 511 px, the heart between 512 and 600 | `engine_draws_as_large` tries a strip of 16 rows from the middle of every picture above 200,000, and draws the picture when the strip is empty (`EnginePicture::Missing`) |
| DirectWrite | Cuts a picture at the box of the glyph's plain outline. 112 of the 3487 emoji in Segoe UI Emoji 1.70 reach more than 0.02 em past it: the heart loses 0.022 em of its top | Reads the COLR version 0 layers and compares their box (`EnginePicture::Cut`) |
| FreeType (Linux, the offscreen platform) | Keeps a picture's advance in 26.6 fixed point in sixteen bits: one of 512 px or more comes back 1024 px short, so the next letter stands on top of it. Seen with Segoe UI Emoji on Qt 6.8.3 and the COLR version 1 Noto Color Emoji on Qt 6.12.1; the bitmap (CBDT) Noto is right on 6.12.1 | `correct_picture_glyph_advances` lays each letter out at 128 px too and puts the difference in its letter spacing (`kTextPictureAdvanceFormatProperty`); code that reads letter spacing for itself subtracts `text_picture_advance_correction`. Path text takes `picture_glyph_advance` |
| FreeType | After `QRawFont::pathForGlyph` on a face of bitmaps alone it draws none of that face's glyphs any more | Never ask for it unless the face has `glyf` or `CFF` (`PictureFace::outlines`) |
| FreeType | `QRawFont::unitsPerEm` of a face of bitmaps alone is the size of its bitmaps (109 for the CBDT Noto, whose tables count 2048), which made the box of a warp five times too high | `warp_box_font_fractions` reads the units from `head` |
| CoreText (macOS) | A glyph run draws no picture that is turned, slanted or mirrored, text on a path included. `QTextLine::draw` does, but Patchy fills outlines there ([platform-sites.md](platform-sites.md)) | `EnginePicture::Missing` for every such transform |
| Qt's PDF engine | Writes the silhouette in the text's colour | Draws the picture itself, below |

CoreText gets Apple Color Emoji and Noto Color Emoji right at every size up to 1000 px. It gives no outline for any glyph of a face with pictures (`pathForGlyph` is empty), so there are no layers on macOS and a picture is always the engine's image. DirectWrite in Qt 6.8.3 draws no picture of a face with COLR version 1 alone (the Noto Color Emoji of the font download) at any size; Patchy has no picture to take from it either.

## How Patchy draws one

- **Layers.** COLR version 0 is flat outlines on top of each other, each with a palette colour. They are filled as paths, sharp at every size and in a PDF. Only when the engine shows the same picture at 96 px (`same_picture`): a face can hold version 1 gradients as well, which FreeType draws and DirectWrite does not, and one text must not show both.
- **Images.** Every other picture is the engine's own, drawn at twice the size it is seen at, up to 1024 px, or at 400 px where the engine refuses that, and resampled. Past those sizes its edges get softer.
- **What was worked out is kept**: the tables of a face, the layers and ink of a picture, its images (64 MB) and the answers of the trial strip, so typing beside a large emoji draws it from memory.
- **The letters beside it do not move.** Ordinary text is drawn by `QTextLine::draw`, and a glyph run of the same letters rounds some of them to another pixel. `PictureLine` therefore lets Qt draw the whole line, with the boxes of the cut pictures clipped out, and adds the pictures. A letter that reaches into such a box turns the clip off, and the whole picture then covers the cut one.
- **Bounds** take `drawn_glyph_box`, the engine's box with the layers' ink, so the layer holds all of a picture.
- **Faux bold and Strong anti-aliasing** stroke an outline. Pictures are left out of that (`glyph_runs_with_pictures_apart`, and `PictureLine` where Qt would do the stroking); the letters around them are not.
- **Bold and italic** of a face that has neither are the engine's, which thickens and slants its pictures as well. The outlines of the layers come from it with both, so style and weight are part of the key of everything kept (`face_key`).
- **A magnified layout** ([text-fit-lines.md](text-fit-lines.md)) draws all its pictures this way, as no engine draws one thousands of pixels large.

## In a PDF with editable layers

`painter_keeps_text` is true there: the letters go out as text, and each picture as filled outlines (or as an image, for a face without flat layers) in its place. An image's empty pixels get the colour of the nearest ink (`with_colors_around`): a PDF keeps colours and transparency apart, and a reader that scales the page would mix their black into the rim. So an emoji is not text in the file: it cannot be searched or copied, and reading the PDF back gives shapes. SVG export writes text layers as images ([svg.md](svg.md)), which keep the colours.

## Tests

`tests/layered_emoji_font.hpp` writes a small face with two pictures of known area, one of which its plain outline cuts. `ui_text_emoji_are_whole_at_every_size` measures them in a child process in eleven kinds of text from 60 to 700 px, with the system's emoji and a PDF after them (the rim of an image in it too); `..._on_the_windows_engine` does the same on DirectWrite, which the offscreen platform never uses. `ui_text_emoji_preview_matches_the_layer` types one in a session and warps it. `patchy_ui_visual_tests --text-emoji-probe` runs the child alone and prints its measurements (`PATCHY_UI_TEST_PLATFORM=windows` for DirectWrite).
