#pragma once

#include <QColor>
#include <QPointF>
#include <QRawFont>
#include <QRectF>

class QPainter;
class QTextDocument;

namespace patchy::ui {

// Emoji faces draw pictures in colours of their own, not outlines in the text's colour. The layout of
// fitted text is built magnified (text_layout_magnification) and filled from the glyphs' outlines, which
// for a picture is a silhouette, and no font engine draws a picture thousands of pixels large. So these
// take the pictures at a size the engines do draw.

// Whether `font` has such pictures (COLR, CBDT, sbix or SVG).
[[nodiscard]] bool font_draws_pictures(const QRawFont& font);

// Where the picture of `glyph` has ink around its origin, in pixels of `font`. Null for none.
[[nodiscard]] QRectF picture_glyph_ink(const QRawFont& font, quint32 glyph);

// Draws the picture of `glyph` with its origin at `origin`, as large as `font` says, under whatever
// transform the painter has.
void draw_picture_glyph(QPainter& painter, const QPointF& origin, const QRawFont& font, quint32 glyph,
                        const QColor& color);

// Qt's FreeType engine keeps the advance of a picture in sixteen bits, ten of them whole pixels: one wider
// than 512 px comes back 1024 px short, or more. The letter spacing of such a letter makes it up.
void correct_picture_glyph_advances(QTextDocument& document);

}  // namespace patchy::ui
