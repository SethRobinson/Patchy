#pragma once
// One document-owned line plan drives raster output, editable PDF and text geometry.
// QTextLine handles remain valid only while built.document lives and is not relaid out.
#include "ui/text_document.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_path_layout.hpp"
#include "core/pixel_buffer.hpp"
#include <QPointF>
#include <QRectF>
#include <QTransform>
#include <optional>
#include <vector>
class QPainter;
namespace patchy::ui {
// Vertical point text in the text-local space its transform maps: Photoshop's anchor and the box of
// the letters' cells (kLayerMetadataTextVerticalPlace).
struct VerticalTextPlace {
  QPointF anchor;
  QRectF cells;
};

// Layout metrics of a render, stored as kLayerMetadataTextFirstBaseline & co. so the Qt-free
// PSD writer can place Photoshop's re-layout on this raster. An empty optional means "does not
// apply" (vertical type; the inset and fraction on Photoshop-layout layers, whose plan already
// follows Photoshop's rules and must stay byte-stable).
struct TextLayoutMetrics {
  std::optional<double> first_baseline;
  std::optional<double> box_baseline_inset;
  std::optional<double> auto_leading;
  std::optional<double> raster_top;  // point text: local_rect.top(), the raster's top row from the origin
  // Point text whose first line is centered or right-aligned: that line's justification point
  // from the origin (kLayerMetadataTextAnchorX). Unset for left-aligned text.
  std::optional<double> anchor_x;
  // Vertical point text: Photoshop's anchor (VerticalTextLayoutPlan::anchor) from the raster's
  // top-left corner, in the raster's pixels, and whether a letter is drawn off its column.
  // `vertical_anchor_needed`: the raster's size and the layer's base size do not tell the anchor
  // (psd::vertical_text_anchor_of_raster), because of such a letter, or letters of another size or a
  // horizontal scale. The layer stores the anchor then (kLayerMetadataTextVerticalAnchor).
  std::optional<QPointF> vertical_anchor;
  std::optional<VerticalTextPlace> vertical_place;
  bool vertical_letters_shifted{false};
  bool vertical_anchor_needed{false};
};


struct RenderedTextPixels {
  PixelBuffer pixels;
  QRectF local_rect;
  TextLayoutMetrics metrics;
  bool hidden_lines{false};  // TextRenderPlan::hidden_lines
};


// The vertical layout plan a render pass draws, bleed included, so the caret geometry and the
// glyphs come from one placement. `box_scale` scales the frame dims (a transform fold),
// `size_scale` the bleed's size basis (the fold plus any PSD-frame layout scale).
// `layout_rect` is the raster of the columns alone: the editor's box and hit area. `local_rect` is the
// raster drawn; it reaches further left or right, above all left of the origin, where a letter a
// baseline shift moved or a horizontal scale widened stands outside the other. Every placement adds its
// top-left.
struct VerticalRenderPlan {
  VerticalTextLayoutPlan plan;
  double bleed{0.0};
  QRectF layout_rect;
  QRectF local_rect;
};


// Everything the rasterizer decides BEFORE it touches a paint device: the laid-out
// document, the line plan, the local rect, and the residual document transform. The
// QImage render and the editable-PDF text export both draw the same plan, so the PDF's
// real text lands exactly where the layer's raster does.
// One underline or strikethrough bar in the plan's local units (GitHub issue 346).
struct TextDecorationRect {
  QRectF rect;
  QColor color;
};

// Where Photoshop draws a font's lines, as fractions of the em (COM captures of 18 faces at
// 200 px): the underline is centred halfway between the face's underline position and its
// lowest point (head yMin), with the post table's thickness; a CFF face's underline position is
// its CFF value (the post value minus half the thickness). The strikethrough is centred at half
// the x-height, with the same thickness.
struct TextDecorationMetrics {
  double underline_center{0.15};  // below the baseline
  double strike_center{0.26};     // above the baseline
  double thickness{0.05};
};
TextDecorationMetrics text_decoration_metrics(const QFont& font);

// Photoshop's Strong anti-aliasing (/AntiAlias 2) draws each glyph heavier than Smooth: its
// rasters match the Smooth outline filled and stroked with a pen this many DOCUMENT pixels wide,
// at every size from 8 to 72 px in Arial and Georgia (docs/text-anti-alias.md). Advances do not
// change.
inline constexpr double kStrongAntiAliasStrokePixels = 0.25;
// Photoshop samples coverage on a 4 x 4 grid (alpha in sixteenths, edges on quarter pixels), so
// an edge that covers less than 1/8 of a pixel misses every sample: such faint pixels are dropped.
inline constexpr int kStrongAntiAliasMinimumAlpha = 32;

struct TextRenderPlan {
  TextRenderDocument built;
  QRectF local_rect;
  std::vector<BoxTextLineRenderItem> line_render_items;
  std::vector<TextDecorationRect> decorations;
  QTransform document_transform;  // post-fold residual (identity when none was supplied)
  bool has_document_transform{false};
  // text_layout_magnification of the layout: local_rect, the lines and the bars are this many times
  // larger than the text, and document_transform takes it back.
  double magnification{1.0};
  bool faux_italic_render{false};
  // Photoshop layout through an axis-aligned transform: every glyph origin is moved onto
  // the document pixel grid as it is drawn (draw_line_glyphs_pixel_aligned).
  bool pixel_align_glyphs{false};
  // Strong anti-aliasing: the extra outline pen in the plan's LOCAL units
  // (kStrongAntiAliasStrokePixels over the transform's scale); 0 for every other mode. A
  // raster-only weight: the editable PDF export clears it so its glyphs stay real text.
  double strong_stroke{0.0};
  // Vertical type: the cell plan replaces the line items (which stay empty).
  bool vertical{false};
  bool area{false};
  // Text along a path: `path_plan.line` is also the one entry of line_render_items, in straight
  // space; draw_text_render_plan sets its glyphs along the contour and bends the decoration bars
  // (docs/path-text.md).
  bool path{false};
  TextPathLinePlan path_plan;
  VerticalTextLayoutPlan vertical_plan;
  // A box frame or area contour hid one or more lines of the story: what the Type tool's
  // overflow marker shows (issue 631). Never set under TextToolSettings::keep_overflow_lines.
  bool hidden_lines{false};
};


VerticalRenderPlan vertical_render_plan(const QTextDocument& document, const TextToolSettings& settings,
                                        double box_scale, double size_scale);
TextRenderPlan build_text_render_plan(const TextToolSettings& settings, QColor color, std::int32_t max_width,
                                      const QString& paragraph_runs, const QString& rich_text_runs,
                                      std::optional<QRectF> requested_local_rect, double metric_scale,
                                      const QTransform& document_transform_in, double layout_scale_in);
// What the letters of a line cover, faux bold's stroke and faux italic's lean included: from the glyph
// outlines, so to a fraction of a layout pixel (line_glyph_ink_rect rounds outward). The document and the
// line's origin are in layout pixels. Null without a visible letter.
[[nodiscard]] QRectF text_line_outline_rect(const QTextDocument& document, const BoxTextLineRenderItem& line);
// The same for all lines of straight horizontal text, where its plan draws them.
[[nodiscard]] QRectF text_plan_outline_rect(const TextRenderPlan& plan);
// How much wider than its layout text has to be drawn: what a whole-percent stretch leaves out.
[[nodiscard]] double dominant_run_width_residual(const QTextDocument& document, double metric_scale);
void draw_text_render_plan(const TextRenderPlan& plan, QPainter& painter);
RenderedTextPixels render_text_pixels_with_local_rect(const TextToolSettings& settings, QColor color,
                                                      std::int32_t max_width,
                                                      const QString& paragraph_runs = QString(),
                                                      const QString& rich_text_runs = QString(),
                                                      std::optional<QRectF> requested_local_rect = std::nullopt,
                                                      double metric_scale = 1.0,
                                                      const QTransform& document_transform_in = QTransform(),
                                                      double layout_scale_in = 1.0);

}  // namespace patchy::ui
