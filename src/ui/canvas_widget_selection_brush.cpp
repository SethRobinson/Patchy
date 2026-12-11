// CanvasWidget's Selection Brush (GitHub issue 801; docs/selection-brush.md): a round brush
// that paints selection coverage. The stroke's coverage lives in core
// (core/selection_brush.hpp); this file owns the stroke lifecycle, the coverage-weighted tint of
// the resulting selection, the brush cursor and the tool's options.
//
// Legal boundary (docs/legal-constraints-selection.md, "Selection Brush"): the stroke paints
// exactly where the pointer goes. It never reads an image pixel, so it has no color or edge
// test, no region growing, no segmentation and no snapping; it shows no icon, pin or other
// clickable marker for a painted selection; and nothing of a stroke is kept once it is
// committed. Keep it that way: a change that makes the stroke follow the image needs a new
// review first.

#include "ui/canvas_widget.hpp"

#include "core/selection_brush.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/qt_geometry.hpp"

#include <QColor>
#include <QCursor>
#include <QImage>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QScopedValueRollback>
#include <QRgb>
#include <Qt>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

namespace patchy::ui {

void CanvasWidget::set_selection_brush_size(int size) {
  const QRect previous_outline =
      brush_hover_position_valid_ && brush_outline_uses_overlay() ? brush_hover_outline_rect() : QRect();
  selection_brush_size_ = std::clamp(size, patchy::kMinSelectionBrushSize, patchy::kMaxSelectionBrushSize);
  update_tool_cursor();
  invalidate_brush_hover_outline(previous_outline);
}

int CanvasWidget::selection_brush_size() const noexcept {
  return selection_brush_size_;
}

void CanvasWidget::set_selection_brush_hardness(int percent) {
  const QRect previous_outline =
      brush_hover_position_valid_ && brush_outline_uses_overlay() ? brush_hover_outline_rect() : QRect();
  selection_brush_hardness_ = std::clamp(percent, 0, 100);
  update_tool_cursor();
  invalidate_brush_hover_outline(previous_outline);
}

int CanvasWidget::selection_brush_hardness() const noexcept {
  return selection_brush_hardness_;
}

void CanvasWidget::set_selection_brush_opacity(int percent) {
  selection_brush_opacity_ = std::clamp(percent, 0, 100);
}

int CanvasWidget::selection_brush_opacity() const noexcept {
  return selection_brush_opacity_;
}

void CanvasWidget::set_selection_brush_overlay(QColor color, int opacity_percent) {
  if (!color.isValid()) {
    color = QColor(255, 0, 0);  // color-literal-ok: Quick Mask's red, the overlay's default
  }
  color.setAlpha(255);
  const int opacity = std::clamp(opacity_percent, 0, 100);
  if (selection_brush_overlay_color_ != color || selection_brush_overlay_opacity_ != opacity) {
    selection_brush_overlay_color_ = color;
    selection_brush_overlay_opacity_ = opacity;
    selection_brush_tiles_.clear();
    if (tool_ == CanvasTool::SelectionBrush) {
      update();
    }
  }
}

QColor CanvasWidget::selection_brush_overlay_color() const noexcept {
  return selection_brush_overlay_color_;
}

int CanvasWidget::selection_brush_overlay_opacity() const noexcept {
  return selection_brush_overlay_opacity_;
}

bool CanvasWidget::selection_brush_stroke_active() const noexcept {
  return selection_brushing_;
}

namespace {
constexpr int kOverlayTileSize = 128;

template <typename Function>
void for_selection_tiles(QRect bounds, Function visit) {
  if (bounds.isEmpty()) {
    return;
  }
  for (int y = bounds.top() / kOverlayTileSize; y <= bounds.bottom() / kOverlayTileSize; ++y) {
    for (int x = bounds.left() / kOverlayTileSize; x <= bounds.right() / kOverlayTileSize; ++x) {
      visit(QPoint(x * kOverlayTileSize, y * kOverlayTileSize));
    }
  }
}
}  // namespace

std::int64_t CanvasWidget::selection_brush_overlay_pixels() const noexcept {
  return static_cast<std::int64_t>(selection_brush_tiles_.size()) * kOverlayTileSize * kOverlayTileSize;
}

void CanvasWidget::begin_selection_brush_stroke(QPoint document_point, Qt::KeyboardModifiers modifiers) {
  if (document_ == nullptr) {
    return;
  }
  capture_selection_before_edit();
  // The tool has Add and Subtract only. Shift adds and the subtract key subtracts, as on the
  // other selection tools; with nothing selected there is nothing to subtract from, so the
  // keys leave the tool's own mode (selection_operation).
  auto operation = selection_operation(modifiers);
  if (operation != SelectionMode::Subtract) {
    operation = SelectionMode::Add;
  }
  selection_operation_ = operation;
  selection_brushing_ = true;
  selection_brush_stroke_.emplace(document_->width(), document_->height(), selection_brush_size_,
                                  selection_brush_hardness_, selection_brush_opacity_);
  selection_brush_last_document_point_ = document_point;
  stamp_selection_brush_segment(document_point, document_point);
}

void CanvasWidget::extend_selection_brush_stroke(QPoint document_point) {
  if (!selection_brushing_ || document_point == selection_brush_last_document_point_) {
    return;
  }
  stamp_selection_brush_segment(selection_brush_last_document_point_, document_point);
  selection_brush_last_document_point_ = document_point;
}

void CanvasWidget::cancel_selection_brush_stroke() {
  if (!selection_brush_stroke_) {
    return;
  }
  const auto shown = to_qrect(selection_brush_stroke_->painted_rect());
  selection_brushing_ = false;
  selection_brush_stroke_.reset();
  clear_selection_before_edit();
  invalidate_selection_brush_tiles(shown);
  update(widget_rect_for_document_rect(shown));
}

void CanvasWidget::invalidate_selection_brush_tiles(QRect dirty) {
  for_selection_tiles(dirty, [this](QPoint origin) { selection_brush_tiles_.remove(origin); });
}

void CanvasWidget::stamp_selection_brush_segment(QPoint from, QPoint to) {
  const auto dirty = to_qrect(selection_brush_stroke_->stamp(from.x(), from.y(), to.x(), to.y()));
  if (!dirty.isEmpty()) {
    invalidate_selection_brush_tiles(dirty);
    update(widget_rect_for_document_rect(dirty));
  }
}

// The release: the stroke's coverage joins the selection by the plain boolean, as one undo
// step named after the tool. Nothing of the stroke is kept afterward.
void CanvasWidget::finish_selection_brush_stroke() {
  if (!selection_brushing_) {
    return;
  }
  selection_brushing_ = false;
  auto stroke = std::move(selection_brush_stroke_);
  selection_brush_stroke_.reset();
  if (document_ == nullptr || !stroke.has_value() || stroke->empty()) {
    restore_selection_before_edit();
    clear_selection_before_edit();
    update();
    return;
  }

  const auto bounds = to_qrect(stroke->painted_rect());
  const auto coverage = stroke->painted_coverage();
  QImage mask(bounds.size(), QImage::Format_Grayscale8);
  for (int y = 0; y < bounds.height(); ++y) {
    std::memcpy(mask.scanLine(y),
                coverage.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(bounds.width()),
                static_cast<std::size_t>(bounds.width()));
  }
  const bool subtract = selection_operation_ == SelectionMode::Subtract;
  // Other selection edits invalidate the whole display. Here every pixel outside the
  // stroke is identical. Rebuild touched tiles from the committed selection at release.
  invalidate_selection_brush_tiles(bounds);
  {
    const QScopedValueRollback<bool> committing(committing_selection_brush_, true);
    combine_selection_from_mask(bounds, std::move(mask));
  }
  if (status_callback_) {
    status_callback_(subtract ? tr("Selection Brush subtracted from the selection")
                              : tr("Selection Brush added to the selection"));
  }
  record_selection_history(tr("Selection Brush"), selection_snapshot_before_edit());
  clear_selection_before_edit();
  refresh_info_display();
  update(widget_rect_for_document_rect(bounds));
}

QImage CanvasWidget::selection_brush_tile(QRect bounds, const std::array<QRgb, 256>& colors) const {
  // Use the same document coverage that a commit combines. A hard region is rasterized
  // only over this tile, and a soft selection is a row copy.
  const auto base = selection_coverage_buffer(bounds);
  QImage image(bounds.size(), QImage::Format_ARGB32_Premultiplied);
  if (image.isNull()) {
    return {};
  }
  const auto plane = selection_brush_stroke_ ? to_qrect(selection_brush_stroke_->plane_rect()) : QRect();
  const auto overlap = plane.intersected(bounds);
  for (int y = 0; y < bounds.height(); ++y) {
    const auto row = base.row(y);
    auto* out = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (int x = 0; x < bounds.width(); ++x) {
      out[x] = colors[row[x]];
    }
    const int doc_y = bounds.y() + y;
    if (!overlap.isEmpty() && doc_y >= overlap.top() && doc_y <= overlap.bottom()) {
      const auto stroke = selection_brush_stroke_->plane_row(doc_y);
      for (int doc_x = overlap.left(); doc_x <= overlap.right(); ++doc_x) {
        const int x = doc_x - bounds.x();
        const auto value = stroke[doc_x - plane.x()];
        const int combined = selection_operation_ == SelectionMode::Subtract
                                 ? row[x] * (255 - value) / 255
                                 : std::max(row[x], value);
        out[x] = colors[combined];
      }
    }
  }
  return image;
}

void CanvasWidget::draw_selection_brush_overlay(QPainter& painter, const QRectF& target_rect, QRect exposed) {
  if (tool_ != CanvasTool::SelectionBrush || quick_mask_active_ || !selection_edges_drawn() ||
      !document_ || selection_brush_overlay_opacity_ == 0 || free_transform_floats_selection() ||
      free_transform_targets_selection()) {
    return;
  }
  QRect bounds = selection_.boundingRect();
  if (selection_brush_stroke_) {
    bounds = bounds.united(to_qrect(selection_brush_stroke_->painted_rect()));
  }
  if (bounds.isEmpty()) {
    return;
  }
  painter.save();
  painter.translate(target_rect.topLeft());
  painter.scale(target_rect.width() / document_->width(), target_rect.height() / document_->height());
  const auto visible = painter.worldTransform().inverted().mapRect(QRectF(exposed)).toAlignedRect();
  std::array<QRgb, 256> colors;
  for (int value = 0; value < 256; ++value) {
    const int alpha = (value * selection_brush_overlay_opacity_ + 50) / 100;
    colors[value] = qPremultiply(qRgba(selection_brush_overlay_color_.red(), selection_brush_overlay_color_.green(),
                                       selection_brush_overlay_color_.blue(), alpha));
  }
  painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom_ < 1.0);
  for_selection_tiles(bounds.intersected(visible), [&](QPoint origin) {
    auto found = selection_brush_tiles_.constFind(origin);
    if (found == selection_brush_tiles_.constEnd()) {
      const QRect tile(origin, QSize(kOverlayTileSize, kOverlayTileSize));
      found = selection_brush_tiles_.insert(origin, selection_brush_tile(tile, colors));
    }
    painter.drawImage(origin, found.value());
  });
  painter.restore();
}

// Zoom-scaled brush circle with the Add or Subtract badge in its center, and a dashed inner
// ring where full coverage ends when the edge is soft. Rebuilt per call like the Brush
// cursor: it depends on the live size, hardness and zoom.
QCursor CanvasWidget::selection_brush_cursor(SelectionMode mode) const {
  const auto diameter =
      std::max(3, static_cast<int>(std::round(static_cast<double>(selection_brush_size_) * zoom_)));
  const auto extent = std::clamp(diameter + 5, 21, 160);
  QPixmap pixmap(extent, extent);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  const QPoint center(extent / 2, extent / 2);
  const auto radius = std::max(2, std::min(diameter, extent - 5) / 2);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(kSelectionCursorInk, 1));
  painter.drawEllipse(center, radius, radius);
  painter.setPen(QPen(kSelectionCursorHalo, 1));
  painter.drawEllipse(center, std::max(1, radius - 1), std::max(1, radius - 1));
  if (selection_brush_hardness_ < 100 && radius >= 8) {
    const auto softness = static_cast<double>(100 - selection_brush_hardness_) / 100.0;
    const auto inner = std::max(1.0, static_cast<double>(radius) * (1.0 - softness));
    if (inner >= 3.0) {
      painter.setPen(QPen(kSelectionCursorHalo, 1, Qt::DashLine));
      painter.drawEllipse(QPointF(center), inner, inner);
    }
  }
  paint_selection_mode_badge(painter, mode == SelectionMode::Subtract ? SelectionMode::Subtract : SelectionMode::Add,
                             QPointF(center));
  painter.end();
  return QCursor(pixmap, center.x(), center.y());
}

}  // namespace patchy::ui
