#pragma once

// Find Matching Font's Create Text Layer (docs/font-matching.md, "Create Text Layer"): one line
// of point text in the face the user picked from the result list, drawn through the text engine
// and placed so its ink starts where the selected line's ink starts.
//
// Binding rules (docs/legal-constraints-scanning.md, "Font matching"): the layer's text is only
// ever text the user typed. Text that Read Text filled in never reaches a layer, a canvas
// drawing or the clipboard: for it the dialog hands back a place to type and no text. The layer
// is in the face the user picked from the result list, at the row's fitted size and letter
// spacing, in the line's sampled colour: never larger, never in another font when the picked one
// is missing (then no layer is made or started), never in another colour, never a translation.
// The layer is ordinary, fully opaque point text; the image under it is never changed, nothing is
// filled or erased, no shape is made, and no model takes part.

#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "ui/text_document.hpp"
#include "ui/text_render.hpp"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QString>

#include <optional>

namespace patchy::ui {

// The face of a result row as the text engine takes it.
struct FontMatchTextFace {
  QString family;
  QString style;          // as the family lists it; empty for Regular
  int pixel_size{0};      // the row's fitted size
  double tracking{0.0};   // letter spacing as a fraction of the size (FontMatchCandidate::tracking)
  int anti_alias{3};      // the Type tool's anti-aliasing
  QColor color{Qt::black};  // color-literal-ok: text color of a document layer
};

// One line drawn, with what a text layer stores about it.
struct FontMatchTextLine {
  TextToolSettings settings;
  QColor color;
  QString rich_text_runs;
  QString paragraph_runs;
  PixelBuffer pixels;       // RGBA8
  QPoint raster_offset;     // the raster's top left, from the text origin (whole pixels)
  Rect ink;                 // the drawn ink, in the raster's pixels
  TextLayoutMetrics metrics;
};

// The style of `family` a result row means: `style` when the family lists it (the list's own
// spelling), else the face with the same bold and italic (a font just added may name its styles
// its own way). Empty for the regular face.
[[nodiscard]] QString font_match_face_style(const QString& family, const QString& style);

// Whether Patchy lists `family`, so a line drawn in it is drawn in that font and no substitute.
[[nodiscard]] bool font_match_family_available(const QString& family);

// What the user is told when the picked font is not there: no text layer was made.
[[nodiscard]] QString font_match_missing_family_message(const QString& family);

// Draws `text` as one line of point text in `face`. Unset when the text is empty, when the
// face's family is not available (never a substitute font) or when nothing drew.
[[nodiscard]] std::optional<FontMatchTextLine> draw_font_match_text_line(const QString& text,
                                                                         const FontMatchTextFace& face);

// Where the text origin (the point a Type tool click gives new point text) goes so that the
// ink of `line` starts at `ink_top_left`.
[[nodiscard]] QPoint font_match_text_origin(const FontMatchTextLine& line, QPoint ink_top_left);

// The colour of the lettering in the selected pixels: the mean of the pixels the comparison
// counts as full ink (core/font_match.hpp). A plain average, black when nothing stands out.
[[nodiscard]] QColor font_match_text_color(const QImage& selection);

// Letter spacing as the text engine counts it (1/1000 em) for a result row's fraction of the size.
[[nodiscard]] double font_match_engine_tracking(double tracking);

}  // namespace patchy::ui
