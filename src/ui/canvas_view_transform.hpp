#pragma once

#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSizeF>
#include <QTransform>

namespace patchy::ui {

// The canvas view's mapping between document and widget coordinates
// (docs/view-navigation-rotation.md):
//
//   widget = pan + R(angle) * M * zoom * document
//
// M = diag(sx, sy) holds View > Flip Horizontal (sx = -1) and Flip Vertical (sy = -1):
// the document is mirrored about its own axes first, then turned, so the Rotate View
// tool still turns the picture the way the pointer travels.
//
// `pan` is the widget position of the document origin, as before rotation, so a
// change of document size keeps the origin in place. Panning, scroll bars, Fit and
// centering work per axis on the rotated document's bounding box, whose top-left is
// `pan + bounds_offset()` and whose size is `extent()`. At angle 0 the offset is
// exactly zero and every mapping is the plain per-axis `pan + zoom * document`
// arithmetic (and its exact inverse), so an unrotated, unmirrored view stays
// bit-identical to the code that predates rotation.
class CanvasViewTransform {
 public:
  CanvasViewTransform() = default;
  CanvasViewTransform(double zoom, QPointF pan, double angle_degrees, QSizeF document_size,
                      bool mirror_x = false, bool mirror_y = false) noexcept;

  [[nodiscard]] double zoom() const noexcept { return zoom_; }
  [[nodiscard]] QPointF pan() const noexcept { return pan_; }
  [[nodiscard]] double angle_degrees() const noexcept { return angle_; }
  [[nodiscard]] bool mirrored_x() const noexcept { return mirror_x_; }
  [[nodiscard]] bool mirrored_y() const noexcept { return mirror_y_; }
  // One mirror, not both: the view shows the document's turns reversed (det < 0). Both
  // mirrors together are a half turn, which keeps the sense of every turn.
  [[nodiscard]] bool mirrored() const noexcept { return mirror_x_ != mirror_y_; }
  // True for angle 0 without a mirror only: the upright view every axis-aligned fast
  // path needs.
  [[nodiscard]] bool axis_aligned() const noexcept { return angle_ == 0.0 && !mirror_x_ && !mirror_y_; }
  // A document direction angle (degrees, clockwise from +x) as the screen shows it, and
  // back: mirrored first, then the view angle added. Not wrapped.
  [[nodiscard]] double screen_angle(double document_degrees) const noexcept {
    return angle_ + mirrored_angle(document_degrees);
  }
  [[nodiscard]] double document_angle(double screen_degrees) const noexcept {
    return mirrored_angle(screen_degrees - angle_);
  }

  [[nodiscard]] QPointF map_to_widget(QPointF document_point) const noexcept;
  [[nodiscard]] QPointF map_to_document(QPointF widget_point) const noexcept;
  // Direction-only mappings (no translation): a document-space delta on screen and back.
  [[nodiscard]] QPointF map_vector_to_widget(QPointF document_vector) const noexcept;
  [[nodiscard]] QPointF map_vector_to_document(QPointF widget_vector) const noexcept;
  [[nodiscard]] QTransform to_widget() const noexcept;
  [[nodiscard]] QTransform to_document() const noexcept;

  // The four corners of a document rect on screen, clockwise from its top-left.
  [[nodiscard]] QPolygonF map_document_rect(const QRectF& document_rect) const;
  // Bounding boxes across the two spaces (the rect itself at angle 0).
  [[nodiscard]] QRectF widget_bounds_of_document_rect(const QRectF& document_rect) const noexcept;
  [[nodiscard]] QRectF document_bounds_of_widget_rect(const QRectF& widget_rect) const noexcept;

  // The zoomed, rotated document's bounding-box size in widget units, and the
  // vector from `pan` to that box's top-left corner ((0, 0) at angle 0).
  [[nodiscard]] QSizeF extent() const noexcept;
  [[nodiscard]] QPointF bounds_offset() const noexcept { return bounds_offset_; }
  // The pan that puts `document_point` at `widget_point` at this zoom and angle.
  [[nodiscard]] QPointF pan_placing(QPointF document_point, QPointF widget_point) const noexcept;

  // An angle in degrees wrapped into (-180, 180]; non-finite input gives 0.
  [[nodiscard]] static double normalized_angle(double degrees) noexcept;

 private:
  double zoom_{1.0};
  QPointF pan_{};
  double angle_{0.0};
  QSizeF document_size_{};
  bool mirror_x_{false};
  bool mirror_y_{false};
  // A direction angle through M (its own inverse): 180 - d, -d or 180 + d.
  [[nodiscard]] double mirrored_angle(double degrees) const noexcept {
    if (mirror_x_ && mirror_y_) {
      return degrees + 180.0;
    }
    return mirror_x_ ? 180.0 - degrees : mirror_y_ ? -degrees : degrees;
  }
  // cos and sin of the angle; exact 0/1/-1 at right angles.
  double cos_{1.0};
  double sin_{0.0};
  // The linear part R(angle) * M as a row-major 2x2 matrix (widget = pan + m * zoom * document),
  // and its inverse M * R(angle)^T (M is its own inverse).
  double m00_{1.0};
  double m01_{0.0};
  double m10_{0.0};
  double m11_{1.0};
  double i00_{1.0};
  double i01_{0.0};
  double i10_{0.0};
  double i11_{1.0};
  QPointF bounds_offset_{};
};

}  // namespace patchy::ui
