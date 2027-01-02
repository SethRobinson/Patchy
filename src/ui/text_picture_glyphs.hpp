#pragma once

#include <QColor>
#include <QPointF>
#include <QRawFont>
#include <QRectF>

class QPainter;
class QTextCharFormat;
class QTextDocument;

namespace patchy::ui {

// Emoji faces draw pictures in colours of their own, not outlines in the text's colour
// (docs/text-emoji.md). Qt's font engines draw most of them well, and those stay the engine's. These
// functions find the others and draw them: pictures DirectWrite cuts at the glyph box or leaves out
// because they are large, pictures in a layout magnified for precision (text_layout_magnification), and
// pictures in a PDF, where Qt writes their silhouette.

// Whether `font` has such pictures at all (COLR, CBDT, sbix or SVG).
[[nodiscard]] bool font_draws_pictures(const QRawFont& font);

// Whether `glyph` is one: an emoji face has plain letters too.
[[nodiscard]] bool glyph_is_picture(const QRawFont& font, quint32 glyph);

// Where the whole picture of `glyph` has ink around its origin, in pixels of `font`. Null for none.
[[nodiscard]] QRectF picture_glyph_ink(const QRawFont& font, quint32 glyph);

// QRawFont::boundingRect, with the parts of a picture that reach past the box its face gives.
[[nodiscard]] QRectF drawn_glyph_box(const QRawFont& font, quint32 glyph);

// What `painter`'s font engine makes of `glyph` under the transform the painter has.
enum class EnginePicture {
  Whole,    // no picture, or one drawn as it should be
  Cut,      // drawn with a part missing
  Missing,  // not drawn at all
};
[[nodiscard]] EnginePicture engine_picture(const QPainter& painter, const QRawFont& font, quint32 glyph);

// Whether `painter` writes text as text instead of pixels (a PDF, an SVG, a printer), which turns a picture
// into its silhouette.
[[nodiscard]] bool painter_keeps_text(const QPainter& painter);

// Whether draw_picture_glyph has to draw `glyph` in place of `painter`'s font engine.
[[nodiscard]] bool picture_needs_drawing(const QPainter& painter, const QRawFont& font, quint32 glyph);

// Draws the picture of `glyph` with its origin at `origin`, as large as `font` says, under whatever
// transform the painter has.
void draw_picture_glyph(QPainter& painter, const QPointF& origin, const QRawFont& font, quint32 glyph,
                        const QColor& color);

// Qt's FreeType engine keeps the advance of a picture in sixteen bits, ten of them whole pixels: one wider
// than 512 px comes back 1024 px short, or more. The letter spacing of such a letter makes it up, and
// text_picture_advance_correction says how much of a format's letter spacing that is.
void correct_picture_glyph_advances(QTextDocument& document);
[[nodiscard]] double text_picture_advance_correction(const QTextCharFormat& format);

// The advance of one glyph without that loss, where `given` is what the engine says.
[[nodiscard]] double picture_glyph_advance(const QRawFont& font, quint32 glyph, double given);

}  // namespace patchy::ui
