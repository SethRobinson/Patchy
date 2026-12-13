#pragma once

// Recognized text as editable text layers (docs/ocr.md, "Text layers"): each block of
// recognized lines is laid out, sized, coloured and drawn here, in document coordinates,
// ready for MainWindow to wrap in a layer (make_recognized_text_group in main_window.cpp,
// which owns the text metadata writers).
//
// Binding rules (the "Text recognition" entry of docs/legal-constraints-scanning.md): the
// font family is the caller's (the user's pick); nothing here names, classifies or matches a
// typeface, and no candidate font is rendered to compare with the image. Size comes from
// fitting each line's length against that family, colour from sampling the line's pixels,
// and an italic face from the measured slant of the line's ink. Weight and serif, sans or
// monospace class are not estimated.

#include "core/pixel_buffer.hpp"
#include "ocr/ocr_engine.hpp"
#include "ocr/ocr_layout.hpp"
#include "ui/text_document.hpp"
#include "ui/text_render.hpp"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QRectF>
#include <QString>
#include <QTransform>

#include <optional>
#include <vector>

namespace patchy::ui {

// One text layer per block of text, or one per recognized line. The tokens are persisted
// (ocr/grouping) and are script option values: never rename one.
enum class OcrGrouping { Blocks, Lines };
[[nodiscard]] QString ocr_grouping_token(OcrGrouping grouping);
[[nodiscard]] std::optional<OcrGrouping> ocr_grouping_from_token(const QString& token);

struct OcrLayerStyle {
  QString family;         // the user's font
  int anti_alias{3};      // the text tool's anti-aliasing
  // Size, colour and slant from the image. Off: `size` and `color` as given, upright.
  bool match_style{true};
  int size{36};
  QColor color{Qt::black};  // color-literal-ok: text color of a document layer
  // A colour the caller fixed (a script's `color`), used even while matching the rest.
  std::optional<QColor> fixed_color;
  // "Show text and hide original": the Paper colour the text will stand on instead of the
  // original. A sampled text colour with under 3 to 1 contrast against it is replaced
  // (recognized_text_color_on_paper). Unset for the modes that leave the original showing.
  std::optional<QColor> paper;
};

// A text layer drawn and placed: what MainWindow stores on a Layer.
struct RecognizedTextLayer {
  QString name;
  TextToolSettings settings;
  QColor color;
  QString rich_text_runs;
  QString paragraph_runs;
  PixelBuffer pixels;  // RGBA8
  Rect bounds;         // document coordinates
  TextLayoutMetrics metrics;
  // Text-local to document, for a line the engine reported turned; unset for upright text,
  // which is plain point text at `bounds`.
  std::optional<QTransform> transform;
  // The recognized lines this layer holds (indices into the Result), in reading order.
  std::vector<std::size_t> lines;
};

// `result` is in the pixels of `source` (straight-alpha RGBA8888, what the engine read);
// `origin` is where that image's top left sits in the document. Layers come back in reading
// order. Empty lines are skipped; a block whose text cannot be drawn is left out.
[[nodiscard]] std::vector<RecognizedTextLayer> build_recognized_text_layers(const ocr::Result& result,
                                                                           const QImage& source, QPoint origin,
                                                                           OcrGrouping grouping,
                                                                           const OcrLayerStyle& style);

// The colour of the text inside `box` of a straight-alpha RGBA8888 image read over white:
// the background is the per-channel median of the ring just outside the box, the text the
// mean of the fifth of the box's pixels farthest from it. Black when nothing in the box
// stands out from the background. When the box's own colours show that the ring is not
// what the letters stand on (it crosses another area, or runs through heavy letters), the
// background is the box's main colours that also surround it (docs/ocr.md, "Color").
[[nodiscard]] QColor sampled_text_color(const QImage& source, const QRectF& box);

// The same sample with the background it was measured against (the ring's median, or the
// most common of the box's background colours).
struct SampledLineColors {
  QColor text;
  QColor background;
};
[[nodiscard]] SampledLineColors sampled_line_colors(const QImage& source, const QRectF& box);

// The WCAG 2 contrast ratio of two opaque sRGB colours, 1 to 21.
[[nodiscard]] double color_contrast_ratio(const QColor& a, const QColor& b);

// The colour a line's text takes on the Paper of "Show text and hide original": its sampled
// text colour while that has at least 3 to 1 contrast with `paper`; else the line's own
// sampled background (dark text on an orange button becomes orange text) when that has; else
// black or white, whichever contrasts more with `paper`. Only the layer's colour changes:
// nothing is painted or filled.
[[nodiscard]] QColor recognized_text_color_on_paper(const SampledLineColors& sampled, const QColor& paper);

// The colour of the Paper layer under the text of "Show text and hide original": white,
// unless the image that was read is dark (text sampled from a dark page is light, and would
// not show on white). Then it is the image's own background: the per-channel median of the
// whole image, read over white. One flat colour for the whole area, whatever the text.
[[nodiscard]] QColor recognized_text_paper_color(const QImage& source);

// The slant of the ink inside `box`, in degrees clockwise from upright (an italic face
// leans about 10 to 14): the shear that makes the box's column profile sharpest, tried in
// two-degree steps from -4 to 24. 0 when the box holds too little to measure.
[[nodiscard]] double measured_slant_degrees(const QImage& source, const QRectF& box);

// The name a text layer takes from its text, as an editor commit derives it.
[[nodiscard]] QString recognized_text_layer_name(const QString& text);

}  // namespace patchy::ui
