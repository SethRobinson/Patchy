// CanvasWidget's Selection Brush (GitHub issue 801; docs/selection-brush.md): a round brush
// that paints selection coverage. The stroke's coverage lives in core
// (core/selection_brush.hpp); this file owns the stroke lifecycle, the tinted overlay a stroke
// shows while it is painted, the brush cursor and the tool's options.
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

void CanvasWidget::set_selection_brush_overlay(QColor color, int opacity_percent) {
  if (!color.isValid()) {
    color = QColor(255, 0, 0);  // color-literal-ok: Quick Mask's red, the overlay's default
  }
  color.setAlpha(255);
  selection_brush_overlay_color_ = color;
  selection_brush_overlay_opacity_ = std::clamp(opacity_percent, 0, 100);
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

std::int64_t CanvasWidget::selection_brush_overlay_pixels() const noexcept {
  return static_cast<std::int64_t>(selection_brush_overlay_image_.width()) * selection_brush_overlay_image_.height();
}

void CanvasWidget::begin_selection_brush_stroke(QPoint document_point, Qt::KeyboardModifiers modifiers) {
  if (document_ == nullptr) {
    return;
  }
  selection_edges_visible_ = true;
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
                                  selection_brush_hardness_);
  selection_brush_overlay_image_ = QImage();
  selection_brush_overlay_rect_ = QRect();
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
  const bool was_active = selection_brushing_;
  const auto shown = selection_brush_overlay_rect_;
  selection_brushing_ = false;
  selection_brush_stroke_.reset();
  selection_brush_overlay_image_ = QImage();
  selection_brush_overlay_rect_ = QRect();
  if (was_active && !shown.isEmpty()) {
    update(widget_rect_for_document_rect(shown));
  }
}

// One segment of the stroke: the coverage in core, then the same rect of the tinted overlay.
// The work follows the segment's own box, never the canvas or the selection.
void CanvasWidget::stamp_selection_brush_segment(QPoint from, QPoint to) {
  if (document_ == nullptr || !selection_brush_stroke_.has_value()) {
    return;
  }
  auto& stroke = *selection_brush_stroke_;
  const auto dirty = to_qrect(stroke.stamp(from.x(), from.y(), to.x(), to.y()));
  if (dirty.isEmpty()) {
    return;
  }
  // The overlay covers the same rect as the coverage plane, so it grows when the plane does.
  const auto plane = to_qrect(stroke.plane_rect());
  if (plane != selection_brush_overlay_rect_) {
    QImage grown(plane.size(), QImage::Format_ARGB32_Premultiplied);
    if (grown.isNull()) {
      return;
    }
    grown.fill(Qt::transparent);
    if (!selection_brush_overlay_image_.isNull()) {
      const auto offset = selection_brush_overlay_rect_.topLeft() - plane.topLeft();
      const auto bytes = static_cast<std::size_t>(selection_brush_overlay_image_.width()) * sizeof(QRgb);
      for (int y = 0; y < selection_brush_overlay_image_.height(); ++y) {
        std::memcpy(grown.scanLine(y + offset.y()) + static_cast<std::size_t>(offset.x()) * sizeof(QRgb),
                    selection_brush_overlay_image_.constScanLine(y), bytes);
      }
    }
    selection_brush_overlay_image_ = std::move(grown);
    selection_brush_overlay_rect_ = plane;
  }
  const auto red = selection_brush_overlay_color_.red();
  const auto green = selection_brush_overlay_color_.green();
  const auto blue = selection_brush_overlay_color_.blue();
  const auto opacity = selection_brush_overlay_opacity_;
  for (int y = dirty.top(); y <= dirty.bottom(); ++y) {
    const auto coverage = stroke.plane_row(y);
    auto* row = reinterpret_cast<QRgb*>(selection_brush_overlay_image_.scanLine(y - plane.top()));
    for (int x = dirty.left(); x <= dirty.right(); ++x) {
      const auto column = x - plane.left();
      const auto alpha = (static_cast<int>(coverage[static_cast<std::size_t>(column)]) * opacity + 50) / 100;
      const auto premultiply = [alpha](int component) {
        return static_cast<QRgb>((component * alpha + 127) / 255);
      };
      row[column] = (static_cast<QRgb>(alpha) << 24U) | (premultiply(red) << 16U) | (premultiply(green) << 8U) |
                    premultiply(blue);
    }
  }
  update(widget_rect_for_document_rect(dirty));
}

// The release: the stroke's coverage joins the selection by the plain boolean, as one undo
// step named after the tool. Nothing of the stroke is kept afterward.
void CanvasWidget::finish_selection_brush_stroke() {
  if (!selection_brushing_) {
    return;
  }
  selection_brushing_ = false;
  const auto shown = selection_brush_overlay_rect_;
  auto stroke = std::move(selection_brush_stroke_);
  selection_brush_stroke_.reset();
  selection_brush_overlay_image_ = QImage();
  selection_brush_overlay_rect_ = QRect();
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
  combine_selection_from_mask(bounds, std::move(mask));
  if (status_callback_) {
    status_callback_(subtract ? tr("Selection Brush subtracted from the selection")
                              : tr("Selection Brush added to the selection"));
  }
  record_selection_history(tr("Selection Brush"), selection_snapshot_before_edit());
  clear_selection_before_edit();
  refresh_info_display();
  if (!shown.isEmpty()) {
    update(widget_rect_for_document_rect(shown));
  }
  update();
}

// The stroke in progress as a tint over the canvas: the cached overlay image, scaled with the
// document. Called inside the document's clip and view transform, like the mask overlays.
void CanvasWidget::draw_selection_brush_overlay(QPainter& painter, const QRectF& target_rect) const {
  if (!selection_brushing_ || selection_brush_overlay_image_.isNull() || document_ == nullptr ||
      document_->width() <= 0 || document_->height() <= 0) {
    return;
  }
  const auto scale_x = target_rect.width() / static_cast<double>(document_->width());
  const auto scale_y = target_rect.height() / static_cast<double>(document_->height());
  const auto& rect = selection_brush_overlay_rect_;
  const QRectF target(target_rect.left() + rect.x() * scale_x, target_rect.top() + rect.y() * scale_y,
                      rect.width() * scale_x, rect.height() * scale_y);
  painter.save();
  painter.setRenderHint(QPainter::SmoothPixmapTransform, scale_x < 1.0);
  painter.drawImage(target, selection_brush_overlay_image_, QRectF(selection_brush_overlay_image_.rect()));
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
