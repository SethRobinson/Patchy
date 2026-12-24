// CanvasWidget's rulers/grid/guides/snapping implementation, split out of
// canvas_widget.cpp: the selection-edges / rulers / grid / guides / snap
// settings accessors and toggles, the ruler unit menu, guide add/clear/
// selection, the snapping math (snapped_document_point/_f,
// append_snap_target_candidates, snapped_rect_delta,
// snapped_marquee_current_point, snapped_move_delta), and the guide drag
// lifecycle. Pure function moves from canvas_widget.cpp; behavior must stay
// identical.

#include "ui/canvas_widget.hpp"

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_render_utils.hpp"
#include "core/pixel_grid.hpp"
#include "core/smart_object.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/measurement_units.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/theme_backdrop.hpp"
#include "ui/theme_palette.hpp"

#include <QAction>
#include <QScopeGuard>
#include <QPainter>
#include <QColor>
#include <QMenu>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QString>
#include <Qt>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr double kSnapToleranceScreenPixels = 8.0;

double guide_position_pixels(const DocumentGuide& guide) noexcept {
  return static_cast<double>(guide.position_32) / 32.0;
}

std::int32_t guide_position_32(double pixels) noexcept {
  return static_cast<std::int32_t>(std::lround(pixels * 32.0));
}

using SnapCandidate = CanvasWidget::SnapCandidate;
using SnapKind = CanvasWidget::SnapMatch::Kind;

// The three snap lines per axis of a rect: both edges and the center. `rect`
// is a QRect in document pixels, so its far edge is right() + 1.
void append_rect_snap_candidates(QRect rect, SnapKind kind, std::vector<SnapCandidate>& x_candidates,
                                 std::vector<SnapCandidate>& y_candidates) {
  if (rect.isEmpty()) {
    return;
  }
  const auto left = static_cast<double>(rect.left());
  const auto top = static_cast<double>(rect.top());
  const auto right = static_cast<double>(rect.right() + 1);
  const auto bottom = static_cast<double>(rect.bottom() + 1);
  const QRectF span(left, top, right - left, bottom - top);
  x_candidates.push_back(SnapCandidate{left, span, kind});
  x_candidates.push_back(SnapCandidate{(left + right) * 0.5, span, kind});
  x_candidates.push_back(SnapCandidate{right, span, kind});
  y_candidates.push_back(SnapCandidate{top, span, kind});
  y_candidates.push_back(SnapCandidate{(top + bottom) * 0.5, span, kind});
  y_candidates.push_back(SnapCandidate{bottom, span, kind});
}

// Other layers' snap lines. A leaf contributes the rect the Move tool itself
// shows for it (the opaque raster extent or a text frame, docs/alignment.md),
// falling back to the effect-padded render bounds for layers that have no
// Move rect (16-bit, adjustment, locked smart objects), so every document that
// snapped before still does. Folders only recurse: their children are the
// objects a user lines up with. Hidden trees, zero-opacity layers, and the
// moving set itself (`exclude_ids`) contribute nothing.
void append_layer_snap_candidates(const std::vector<Layer>& layers, const std::vector<LayerId>& exclude_ids,
                                  std::vector<SnapCandidate>& x_candidates,
                                  std::vector<SnapCandidate>& y_candidates) {
  for (const auto& layer : layers) {
    if (!layer.visible() || layer.opacity() <= 0.0F) {
      continue;
    }
    if (layer.kind() == LayerKind::Group) {
      append_layer_snap_candidates(layer.children(), exclude_ids, x_candidates, y_candidates);
      continue;
    }
    if (std::find(exclude_ids.begin(), exclude_ids.end(), layer.id()) != exclude_ids.end()) {
      continue;
    }
    auto rect = move_layer_outline_bounds(layer);
    if (!rect.has_value() || rect->empty()) {
      const auto render = layer_render_bounds(layer);
      if (render.empty()) {
        continue;
      }
      rect = render;
    }
    append_rect_snap_candidates(to_qrect(*rect), SnapKind::Layer, x_candidates, y_candidates);
  }
}

}  // namespace

void CanvasWidget::set_selection_edges_visible(bool visible) noexcept {
  if (selection_edges_visible_ == visible) {
    return;
  }
  selection_edges_visible_ = visible;
  update();
}

bool CanvasWidget::selection_edges_visible() const noexcept {
  return selection_edges_visible_;
}

void CanvasWidget::set_show_selection_edges(bool show) noexcept {
  if (show_selection_edges_ == show) {
    return;
  }
  show_selection_edges_ = show;
  update();
}

bool CanvasWidget::show_selection_edges() const noexcept {
  return show_selection_edges_;
}

bool CanvasWidget::selection_edges_drawn() const noexcept {
  return show_selection_edges_ && selection_edges_visible_;
}

void CanvasWidget::set_extras_visible(bool visible) {
  extras_visible_ = visible;
  if ((extras_covered_ & view_extra_bit(ViewExtra::SelectionEdges)) != 0) {
    selection_edges_visible_ = visible;
  }
  update();
}

bool CanvasWidget::extras_visible() const noexcept {
  return extras_visible_;
}

void CanvasWidget::toggle_extras_visible() {
  // A selection made while Extras was off shows its edges (they reset on every new
  // selection), so the press that follows hides them rather than bringing the rest back.
  const bool reshown_selection = !extras_visible_ &&
                                 (extras_covered_ & view_extra_bit(ViewExtra::SelectionEdges)) != 0 &&
                                 selection_edges_visible_ && !quick_mask_active_ && !selection_.isEmpty();
  set_extras_visible(!extras_visible_ && !reshown_selection);
  if (status_callback_) {
    status_callback_(extras_visible_ ? tr("Showing extras") : tr("Hiding extras"));
  }
}

void CanvasWidget::set_extras_covered(std::uint32_t covered) {
  if (extras_covered_ == covered) {
    return;
  }
  extras_covered_ = covered;
  if (!extras_visible_) {
    // Extras is off: the edges follow whether it still covers them.
    selection_edges_visible_ = (covered & view_extra_bit(ViewExtra::SelectionEdges)) == 0;
  }
  update();
}

std::uint32_t CanvasWidget::extras_covered() const noexcept {
  return extras_covered_;
}

bool CanvasWidget::extra_shown(ViewExtra extra) const noexcept {
  return extras_visible_ || (extras_covered_ & view_extra_bit(extra)) == 0;
}

void CanvasWidget::set_rulers_visible(bool visible) {
  if (rulers_visible_ == visible) {
    return;
  }
  rulers_visible_ = visible;
  reclip_children_to_view();
  // The view area changed, and with it the pan limit and the scroll bar ranges (GitHub
  // issue 865): the canvas must not stay parked under a ruler that just came in.
  if (isVisible() && constrain_pan()) {
    notify_view_changed();
  } else {
    sync_scroll_bars();
  }
  update();
}

bool CanvasWidget::rulers_visible() const noexcept {
  return rulers_visible_;
}

void CanvasWidget::set_ruler_unit(MeasurementUnit unit) noexcept {
  if (ruler_unit_ == unit) {
    return;
  }
  ruler_unit_ = unit;
  if (rulers_visible_) {
    update();
  }
}

MeasurementUnit CanvasWidget::ruler_unit() const noexcept {
  return ruler_unit_;
}

void CanvasWidget::set_ruler_unit_change_requested_callback(std::function<void(MeasurementUnit)> callback) {
  ruler_unit_change_requested_callback_ = std::move(callback);
}

double CanvasWidget::ruler_pixels_per_unit(bool horizontal_axis) const noexcept {
  if (document_ == nullptr) {
    return 1.0;
  }
  switch (ruler_unit_) {
    case MeasurementUnit::Pixels:
      return 1.0;
    case MeasurementUnit::Percent:
      return std::max(horizontal_axis ? document_->width() : document_->height(), 1) / 100.0;
    default: {
      const auto& print_settings = document_->print_settings();
      const auto ppi = sanitized_document_ppi(horizontal_axis ? print_settings.horizontal_ppi
                                                              : print_settings.vertical_ppi);
      return ppi / measurement_units_per_inch(ruler_unit_);
    }
  }
}

void CanvasWidget::show_ruler_unit_menu(QPoint global_position) {
  QMenu menu(this);
  menu.setObjectName(QStringLiteral("canvasRulerUnitMenu"));
  for (const auto unit : {MeasurementUnit::Pixels, MeasurementUnit::Inches, MeasurementUnit::Centimeters,
                          MeasurementUnit::Millimeters, MeasurementUnit::Points, MeasurementUnit::Percent}) {
    auto* action = menu.addAction(measurement_unit_name(unit));
    action->setCheckable(true);
    action->setChecked(unit == ruler_unit_);
    connect(action, &QAction::triggered, this, [this, unit] {
      if (ruler_unit_change_requested_callback_) {
        ruler_unit_change_requested_callback_(unit);
      } else {
        set_ruler_unit(unit);
      }
    });
  }
  menu.exec(global_position);
}

void CanvasWidget::set_grid_visible(bool visible) noexcept {
  if (grid_visible_ == visible) {
    return;
  }
  grid_visible_ = visible;
  update();
}

bool CanvasWidget::grid_visible() const noexcept {
  return grid_visible_;
}

void CanvasWidget::set_pixel_grid_visible(bool visible) noexcept {
  if (pixel_grid_visible_ == visible) {
    return;
  }
  pixel_grid_visible_ = visible;
  update();
}

bool CanvasWidget::pixel_grid_visible() const noexcept {
  return pixel_grid_visible_;
}

void CanvasWidget::set_pixel_grid_min_zoom_percent(int percent) noexcept {
  percent = valid_pixel_grid_min_zoom_percent(percent);
  if (pixel_grid_min_zoom_percent_ == percent) {
    return;
  }
  pixel_grid_min_zoom_percent_ = percent;
  update();
}

int CanvasWidget::pixel_grid_min_zoom_percent() const noexcept {
  return pixel_grid_min_zoom_percent_;
}

bool CanvasWidget::pixel_grid_drawn() const noexcept {
  // The tolerance keeps a zoom set to exactly the threshold at a fractional device pixel
  // ratio (4 / 1.5 * 1.5) on the grid side.
  constexpr double kThresholdTolerance = 1e-9;
  return pixel_grid_visible_ && extra_shown(ViewExtra::PixelGrid) &&
         view_zoom() >= pixel_grid_min_zoom_percent_ / 100.0 - kThresholdTolerance;
}

bool CanvasWidget::deep_zoom_pixels_active() const noexcept {
  // The per-device-pixel raster is axis-aligned; a rotated view draws under its transform.
  return !view_turned() && (uses_deep_zoom_pixel_renderer(view_zoom()) || pixel_grid_drawn());
}

void CanvasWidget::set_guides_visible(bool visible) noexcept {
  if (guides_visible_ == visible) {
    return;
  }
  guides_visible_ = visible;
  update();
}

bool CanvasWidget::guides_visible() const noexcept {
  return guides_visible_;
}

void CanvasWidget::set_guides_locked(bool locked) noexcept {
  guides_locked_ = locked;
  update_tool_cursor();
}

bool CanvasWidget::guides_locked() const noexcept {
  return guides_locked_;
}

void CanvasWidget::set_snap_enabled(bool enabled) noexcept {
  snap_enabled_ = enabled;
}

bool CanvasWidget::snap_enabled() const noexcept {
  return snap_enabled_;
}

void CanvasWidget::set_snap_to_guides(bool enabled) noexcept {
  snap_to_guides_ = enabled;
}

bool CanvasWidget::snap_to_guides() const noexcept {
  return snap_to_guides_;
}

void CanvasWidget::set_snap_to_grid(bool enabled) noexcept {
  snap_to_grid_ = enabled;
}

bool CanvasWidget::snap_to_grid() const noexcept {
  return snap_to_grid_;
}

void CanvasWidget::set_snap_to_document(bool enabled) noexcept {
  snap_to_document_ = enabled;
}

bool CanvasWidget::snap_to_document() const noexcept {
  return snap_to_document_;
}

void CanvasWidget::set_snap_to_layers(bool enabled) noexcept {
  snap_to_layers_ = enabled;
}

bool CanvasWidget::snap_to_layers() const noexcept {
  return snap_to_layers_;
}

void CanvasWidget::set_snap_to_selection(bool enabled) noexcept {
  snap_to_selection_ = enabled;
}

bool CanvasWidget::snap_to_selection() const noexcept {
  return snap_to_selection_;
}

void CanvasWidget::set_grid_subdivisions(int subdivisions) noexcept {
  grid_subdivisions_ = std::clamp(subdivisions, 1, 64);
  update();
}

int CanvasWidget::grid_subdivisions() const noexcept {
  return grid_subdivisions_;
}

void CanvasWidget::set_grid_style(int style) noexcept {
  grid_style_ = std::clamp(style, 0, 1);
  update();
}

int CanvasWidget::grid_style() const noexcept {
  return grid_style_;
}

void CanvasWidget::set_grid_color(QColor color) noexcept {
  if (!color.isValid()) {
    return;
  }
  grid_color_ = color;
  update();
}

QColor CanvasWidget::grid_color() const noexcept {
  return grid_color_;
}

void CanvasWidget::set_backdrop_color_override(std::optional<QColor> color) {
  if (color.has_value() && !color->isValid()) {
    color.reset();
  }
  if (color.has_value()) {
    color->setAlpha(255);
  }
  if (backdrop_color_override_ == color) {
    return;
  }
  backdrop_color_override_ = color;
  update();
}

std::optional<QColor> CanvasWidget::backdrop_color_override() const noexcept {
  return backdrop_color_override_;
}

QColor CanvasWidget::backdrop_color() const {
  return backdrop_color_override_.value_or(theme().canvas_backdrop);
}

void CanvasWidget::fill_pasteboard(QPainter& painter, const QRectF& area) const {
  if (!backdrop_color_override_.has_value() &&
      paint_theme_backdrop(painter, area.toAlignedRect(), *this, theme().canvas_backdrop)) {
    return;
  }
  painter.fillRect(area, backdrop_color());
}

void CanvasWidget::set_backdrop_color_change_requested_callback(
    std::function<void(std::optional<QColor>)> callback) {
  backdrop_color_change_requested_callback_ = std::move(callback);
}

void CanvasWidget::set_custom_backdrop_color_requested_callback(std::function<void()> callback) {
  custom_backdrop_color_requested_callback_ = std::move(callback);
}

void CanvasWidget::set_guide_color(QColor color) noexcept {
  if (!color.isValid()) {
    return;
  }
  guide_color_ = color;
  update();
}

QColor CanvasWidget::guide_color() const noexcept {
  return guide_color_;
}

void CanvasWidget::add_guide(GuideOrientation orientation, std::int32_t position_32) {
  if (document_ == nullptr) {
    return;
  }
  // A guide may sit on the pasteboard, before or past the canvas (GitHub issue 231).
  constexpr auto limit_32 = kMaxGuideOffsetPixels * 32;
  DocumentGuide guide{orientation, std::clamp(position_32, -limit_32, limit_32)};
  if (before_edit_callback_) {
    before_edit_callback_(tr("New Guide"));
  }
  document_->guides().push_back(guide);
  selected_guide_index_ = static_cast<int>(document_->guides().size()) - 1;
  document_changed();
}

void CanvasWidget::clear_guides() {
  if (document_ == nullptr || document_->guides().empty() || guides_locked_) {
    return;
  }
  if (before_edit_callback_) {
    before_edit_callback_(tr("Clear Guides"));
  }
  document_->guides().clear();
  selected_guide_index_ = -1;
  document_changed();
}

void CanvasWidget::clear_selected_guides() {
  if (document_ == nullptr || guides_locked_ || selected_guide_index_ < 0 ||
      selected_guide_index_ >= static_cast<int>(document_->guides().size())) {
    return;
  }
  if (before_edit_callback_) {
    before_edit_callback_(tr("Clear Selected Guide"));
  }
  document_->guides().erase(document_->guides().begin() + selected_guide_index_);
  selected_guide_index_ = -1;
  document_changed();
}

bool CanvasWidget::has_selected_guides() const noexcept {
  return document_ != nullptr && selected_guide_index_ >= 0 &&
         selected_guide_index_ < static_cast<int>(document_->guides().size());
}

QPoint CanvasWidget::snapped_document_point(QPoint point) const {
  return snapped_document_point_with_matches(point).point;
}

// The plain point snap (guides, grid, then document / selection / layers) with the line that
// won on each axis. The match's source_span is the snapped point; a caller that shows the
// guide (GitHub issue 864) widens it to the shape it draws.
CanvasWidget::PointSnapResult CanvasWidget::snapped_document_point_with_matches(
    QPoint point, std::optional<double> center_anchor_x, std::optional<double> center_anchor_y) const {
  PointSnapResult result;
  result.point = point;
  if (document_ == nullptr || !snap_enabled_) {
    return result;
  }

  const auto tolerance = kSnapToleranceScreenPixels / std::max(zoom_, 0.0001);
  auto snapped_x = static_cast<double>(point.x());
  auto snapped_y = static_cast<double>(point.y());
  double best_x = tolerance + 0.0001;
  double best_y = tolerance + 0.0001;
  std::optional<SnapCandidate> match_x;
  std::optional<SnapCandidate> match_y;

  const auto consider_x = [&](const SnapCandidate& candidate) {
    const auto distance = std::abs(candidate.position - static_cast<double>(point.x()));
    if (distance <= best_x) {
      best_x = distance;
      snapped_x = candidate.position;
      match_x = candidate;
    }
  };
  const auto consider_y = [&](const SnapCandidate& candidate) {
    const auto distance = std::abs(candidate.position - static_cast<double>(point.y()));
    if (distance <= best_y) {
      best_y = distance;
      snapped_y = candidate.position;
      match_y = candidate;
    }
  };

  // Historical consideration order (ties resolve to the last candidate):
  // guides, grid, then document / selection / layers.
  std::vector<SnapCandidate> x_candidates;
  std::vector<SnapCandidate> y_candidates;
  // A Free Transform drag must not snap to the edges the session's own layers
  // still occupy in the document (the pixels only move at commit): a press
  // inside the box a few pixels from the layer's old edge otherwise nudged the
  // box onto it on release, so the double-click that commits moved the layer.
  collect_snap_candidates(free_transform_snap_exclude_ids(), x_candidates, y_candidates);
  for (const auto& candidate : x_candidates) {
    if (candidate.kind == SnapKind::Guide) {
      consider_x(candidate);
    }
  }
  for (const auto& candidate : y_candidates) {
    if (candidate.kind == SnapKind::Guide) {
      consider_y(candidate);
    }
  }

  if (snap_to_grid_ && grid_visible_) {
    const auto step_x = grid_cycle_pixels(document_->grid_settings().horizontal_cycle_32) /
                        static_cast<double>(std::max(1, grid_subdivisions_));
    const auto step_y = grid_cycle_pixels(document_->grid_settings().vertical_cycle_32) /
                        static_cast<double>(std::max(1, grid_subdivisions_));
    const QRectF document_span(0.0, 0.0, static_cast<double>(document_->width()),
                               static_cast<double>(document_->height()));
    if (step_x > 0.0) {
      consider_x({std::round(static_cast<double>(point.x()) / step_x) * step_x, document_span, SnapKind::Grid});
    }
    if (step_y > 0.0) {
      consider_y({std::round(static_cast<double>(point.y()) / step_y) * step_y, document_span, SnapKind::Grid});
    }
  }

  for (const auto& candidate : x_candidates) {
    if (candidate.kind != SnapKind::Guide) {
      consider_x(candidate);
    }
  }
  for (const auto& candidate : y_candidates) {
    if (candidate.kind != SnapKind::Guide) {
      consider_y(candidate);
    }
  }

  // The drawn shape's center as a second source (GitHub issue 864 follow-up): on an axis with
  // an anchor, the midpoint of the anchor and the point is compared with the same lines (no
  // grid), each line's coordinate against it, the nearest inside the tolerance. It is tested
  // on every move whatever was pressed, and replaces the point's own match only when strictly
  // nearer (docs/legal-constraints-interface.md, "Shape drag points"). The point becomes
  // 2 * line - anchor, rounded to whole pixels below; the center then sits within half a
  // pixel of the line (exactly on it for whole and half-pixel lines). A line within the
  // tolerance of the anchor is no center target: the shape would shrink onto it (a press snapped
  // to the canvas corner, then a short drag, put the center on the edge through that corner).
  const auto consider_center = [&](const std::vector<SnapCandidate>& candidates, double anchor, double coordinate,
                                   double& best, double& snapped, std::optional<SnapCandidate>& match) {
    const auto center = (anchor + coordinate) * 0.5;
    double best_center = best;
    std::optional<SnapCandidate> center_match;
    for (const auto& candidate : candidates) {
      if (std::abs(candidate.position - anchor) <= tolerance) {
        continue;
      }
      const auto distance = std::abs(candidate.position - center);
      if (distance <= best_center && (center_match.has_value() || distance < best)) {
        best_center = distance;
        center_match = candidate;
      }
    }
    if (!center_match.has_value()) {
      return false;
    }
    best = best_center;
    snapped = (2.0 * center_match->position) - anchor;
    match = center_match;
    return true;
  };
  if (center_anchor_x.has_value()) {
    result.center_x = consider_center(x_candidates, *center_anchor_x, static_cast<double>(point.x()), best_x,
                                      snapped_x, match_x);
  }
  if (center_anchor_y.has_value()) {
    result.center_y = consider_center(y_candidates, *center_anchor_y, static_cast<double>(point.y()), best_y,
                                      snapped_y, match_y);
  }

  result.point = QPoint(static_cast<int>(std::lround(snapped_x)), static_cast<int>(std::lround(snapped_y)));
  const QRectF landed(QPointF(result.point), QSizeF(0.0, 0.0));
  if (match_x.has_value()) {
    result.x = SnapMatch{match_x->kind, match_x->position, landed, match_x->span};
  }
  if (match_y.has_value()) {
    result.y = SnapMatch{match_y->kind, match_y->position, landed, match_y->span};
  }
  return result;
}

QPointF CanvasWidget::snapped_document_point_f(QPointF point) const {
  const auto snapped = snapped_document_point(QPoint(static_cast<int>(std::lround(point.x())),
                                                    static_cast<int>(std::lround(point.y()))));
  return QPointF(snapped);
}

void CanvasWidget::collect_snap_candidates(const std::vector<LayerId>& exclude_ids,
                                           std::vector<SnapCandidate>& x_candidates,
                                           std::vector<SnapCandidate>& y_candidates) const {
  if (document_ == nullptr) {
    return;
  }
  const auto& document = std::as_const(*document_);
  const QRectF document_span(0.0, 0.0, static_cast<double>(document.width()),
                             static_cast<double>(document.height()));

  if (snap_to_guides_) {
    for (const auto& guide : document.guides()) {
      const SnapCandidate candidate{guide_position_pixels(guide), document_span, SnapKind::Guide};
      if (guide.orientation == GuideOrientation::Vertical) {
        x_candidates.push_back(candidate);
      } else {
        y_candidates.push_back(candidate);
      }
    }
  }
  if (snap_to_document_) {
    const auto width = static_cast<double>(document.width());
    const auto height = static_cast<double>(document.height());
    x_candidates.push_back(SnapCandidate{0.0, document_span, SnapKind::Document});
    x_candidates.push_back(SnapCandidate{width * 0.5, document_span, SnapKind::Document});
    x_candidates.push_back(SnapCandidate{width, document_span, SnapKind::Document});
    y_candidates.push_back(SnapCandidate{0.0, document_span, SnapKind::Document});
    y_candidates.push_back(SnapCandidate{height * 0.5, document_span, SnapKind::Document});
    y_candidates.push_back(SnapCandidate{height, document_span, SnapKind::Document});
  }
  // The selection a marquee gesture is writing must not be its own target:
  // every move would otherwise snap back to where the rect was one event ago
  // and the drag would stutter in tolerance-sized jumps. A Free Transform drag that takes
  // the selection along must not snap back to where it started either.
  if (snap_to_selection_ && !selection_.isEmpty() && !selection_is_live_gesture_output() &&
      !transform_drag_carries_selection()) {
    append_rect_snap_candidates(selection_.boundingRect(), SnapKind::Selection, x_candidates, y_candidates);
  }
  if (snap_to_layers_) {
    append_layer_snap_candidates(document.layers(), exclude_ids, x_candidates, y_candidates);
  }
}

void CanvasWidget::append_snap_target_candidates(std::vector<double>& x_candidates,
                                                 std::vector<double>& y_candidates) const {
  std::vector<SnapCandidate> x_lines;
  std::vector<SnapCandidate> y_lines;
  collect_snap_candidates({}, x_lines, y_lines);
  for (const auto& candidate : x_lines) {
    x_candidates.push_back(candidate.position);
  }
  for (const auto& candidate : y_lines) {
    y_candidates.push_back(candidate.position);
  }
}

QPoint CanvasWidget::snapped_rect_delta(QRect source_rect, QPoint raw_delta) const {
  if (document_ == nullptr || !snap_enabled_ || source_rect.isEmpty()) {
    return raw_delta;
  }

  const auto tolerance = kSnapToleranceScreenPixels / std::max(zoom_, 0.0001);
  auto adjusted_x = static_cast<double>(raw_delta.x());
  auto adjusted_y = static_cast<double>(raw_delta.y());
  double best_x = tolerance + 0.0001;
  double best_y = tolerance + 0.0001;

  std::vector<double> target_x;
  std::vector<double> target_y;
  append_snap_target_candidates(target_x, target_y);

  const auto consider_x = [&](double source, double target) {
    const auto correction = target - (source + static_cast<double>(raw_delta.x()));
    const auto distance = std::abs(correction);
    if (distance <= best_x) {
      best_x = distance;
      adjusted_x = static_cast<double>(raw_delta.x()) + correction;
    }
  };
  const auto consider_y = [&](double source, double target) {
    const auto correction = target - (source + static_cast<double>(raw_delta.y()));
    const auto distance = std::abs(correction);
    if (distance <= best_y) {
      best_y = distance;
      adjusted_y = static_cast<double>(raw_delta.y()) + correction;
    }
  };
  const auto consider_grid_x = [&](double source) {
    if (!snap_to_grid_ || !grid_visible_) {
      return;
    }
    const auto step = grid_cycle_pixels(document_->grid_settings().horizontal_cycle_32) /
                      static_cast<double>(std::max(1, grid_subdivisions_));
    if (step > 0.0) {
      consider_x(source, std::round((source + static_cast<double>(raw_delta.x())) / step) * step);
    }
  };
  const auto consider_grid_y = [&](double source) {
    if (!snap_to_grid_ || !grid_visible_) {
      return;
    }
    const auto step = grid_cycle_pixels(document_->grid_settings().vertical_cycle_32) /
                      static_cast<double>(std::max(1, grid_subdivisions_));
    if (step > 0.0) {
      consider_y(source, std::round((source + static_cast<double>(raw_delta.y())) / step) * step);
    }
  };

  const auto left = static_cast<double>(source_rect.left());
  const auto right = static_cast<double>(source_rect.right() + 1);
  const auto top = static_cast<double>(source_rect.top());
  const auto bottom = static_cast<double>(source_rect.bottom() + 1);
  const std::array<double, 3> source_x{left, (left + right) * 0.5, right};
  const std::array<double, 3> source_y{top, (top + bottom) * 0.5, bottom};
  for (const auto source : source_x) {
    for (const auto target : target_x) {
      consider_x(source, target);
    }
    consider_grid_x(source);
  }
  for (const auto source : source_y) {
    for (const auto target : target_y) {
      consider_y(source, target);
    }
    consider_grid_y(source);
  }

  return QPoint(static_cast<int>(std::lround(adjusted_x)), static_cast<int>(std::lround(adjusted_y)));
}

QPoint CanvasWidget::snapped_marquee_current_point(QPoint anchor, QPoint current) const {
  if (document_ == nullptr || !snap_enabled_) {
    return current;
  }

  const auto rect = marquee_selection_rect(anchor, current);
  if (rect.isEmpty()) {
    return current;
  }

  const auto tolerance = kSnapToleranceScreenPixels / std::max(zoom_, 0.0001);
  auto adjusted_x = static_cast<double>(current.x());
  auto adjusted_y = static_cast<double>(current.y());
  double best_x = tolerance + 0.0001;
  double best_y = tolerance + 0.0001;

  std::vector<double> target_x;
  std::vector<double> target_y;
  append_snap_target_candidates(target_x, target_y);

  const auto active_x_edge = current.x() < anchor.x() ? static_cast<double>(rect.left())
                                                      : static_cast<double>(rect.right() + 1);
  const auto active_y_edge = current.y() < anchor.y() ? static_cast<double>(rect.top())
                                                      : static_cast<double>(rect.bottom() + 1);

  const auto consider_x = [&](double target) {
    const auto correction = target - active_x_edge;
    const auto distance = std::abs(correction);
    if (distance <= best_x) {
      best_x = distance;
      adjusted_x = static_cast<double>(current.x()) + correction;
    }
  };
  const auto consider_y = [&](double target) {
    const auto correction = target - active_y_edge;
    const auto distance = std::abs(correction);
    if (distance <= best_y) {
      best_y = distance;
      adjusted_y = static_cast<double>(current.y()) + correction;
    }
  };

  for (const auto target : target_x) {
    consider_x(target);
  }
  for (const auto target : target_y) {
    consider_y(target);
  }
  if (snap_to_grid_ && grid_visible_) {
    const auto step_x = grid_cycle_pixels(document_->grid_settings().horizontal_cycle_32) /
                        static_cast<double>(std::max(1, grid_subdivisions_));
    const auto step_y = grid_cycle_pixels(document_->grid_settings().vertical_cycle_32) /
                        static_cast<double>(std::max(1, grid_subdivisions_));
    if (step_x > 0.0) {
      consider_x(std::round(active_x_edge / step_x) * step_x);
    }
    if (step_y > 0.0) {
      consider_y(std::round(active_y_edge / step_y) * step_y);
    }
  }

  return QPoint(static_cast<int>(std::lround(adjusted_x)), static_cast<int>(std::lround(adjusted_y)));
}

bool CanvasWidget::move_tool_drag_skips_snap(Qt::KeyboardModifiers modifiers) const noexcept {
  return tool_ == CanvasTool::Move && modifiers.testFlag(Qt::ControlModifier);
}

QPoint CanvasWidget::snapped_move_delta(QPoint raw_delta) const {
  return snapped_move_delta_with_matches(raw_delta).delta;
}

CanvasWidget::MoveSnapResult CanvasWidget::snapped_move_delta_with_matches(QPoint raw_delta, bool exact_only) const {
  MoveSnapResult result;
  result.delta = raw_delta;
  if (document_ == nullptr || !snap_enabled_ || moving_layers_.empty()) {
    return result;
  }

  // Every feature of every moving layer is a snap source regardless of where
  // the drag was grabbed (docs/legal-constraints.md, alignment guides): the
  // moving set itself is excluded from the targets so a layer never snaps back
  // to its own start position.
  std::vector<LayerId> moving_ids;
  std::vector<QRectF> source_rects;
  moving_ids.reserve(moving_layers_.size());
  source_rects.reserve(moving_layers_.size());
  for (const auto& moving_layer : moving_layers_) {
    moving_ids.push_back(moving_layer.id);
    const auto rect = moving_layer_outline_rect(moving_layer, QPoint());
    if (!rect.isEmpty()) {
      source_rects.push_back(QRectF(rect));
    }
  }
  // Layers sit on whole pixels, so the snapped delta is rounded to them.
  const auto snap = snapped_rects_delta_with_matches(source_rects, moving_ids, QPointF(raw_delta), true, exact_only);
  result.delta = QPoint(static_cast<int>(std::lround(snap.delta.x())), static_cast<int>(std::lround(snap.delta.y())));
  result.x = snap.x;
  result.y = snap.y;
  return result;
}

CanvasWidget::RectSnapResult CanvasWidget::snapped_rects_delta_with_matches(const std::vector<QRectF>& source_rects,
                                                                           const std::vector<LayerId>& exclude_ids,
                                                                           QPointF raw_delta,
                                                                           bool whole_pixel_delta,
                                                                           bool exact_only) const {
  RectSnapResult result;
  result.delta = raw_delta;
  if (document_ == nullptr || !snap_enabled_ || source_rects.empty()) {
    return result;
  }

  // Exact-only (Ctrl held, GitHub issue 843) runs the same scan, so the guide shows,
  // but nothing pulls. A line counts as matched where the feature sits as close to it
  // as the drag can put it: within half a step of the positions the delta takes (a
  // whole pixel for layers, more when zoomed out; a screen pixel for shapes). An
  // odd-sized layer's center sits on a half pixel and never lands on a whole-pixel
  // line exactly (the second follow-up on issue 843). The window is half-open, so a
  // half-pixel center shows the guide on one step, not on both sides of the line: the
  // step a snap would round to (std::lround, halves away from zero), so the guide
  // shows where releasing Ctrl would land the layer.
  constexpr double kExactEpsilon = 1e-6;
  const auto zoom = std::max(zoom_, 0.0001);
  const auto exact_half_step = (whole_pixel_delta ? std::max(1.0, 1.0 / zoom) : 1.0 / zoom) / 2.0;
  const auto tolerance = exact_only ? exact_half_step + kExactEpsilon : kSnapToleranceScreenPixels / zoom;
  const auto in_reach = [&](double correction, double raw) {
    if (!exact_only) {
      return true;
    }
    // `raw + correction` is the delta that puts the feature on the line.
    return raw + correction >= 0.0 ? correction < exact_half_step - kExactEpsilon
                                   : correction > -exact_half_step + kExactEpsilon;
  };
  auto adjusted_x = raw_delta.x();
  auto adjusted_y = raw_delta.y();
  double best_x = exact_only ? tolerance : tolerance + 0.0001;
  double best_y = exact_only ? tolerance : tolerance + 0.0001;

  // The shared scan of the Move tool and the whole-shape drag (docs/alignment.md):
  // both edges and the center of every source rect against every target line, a
  // plain linear comparison, whatever point the drag was grabbed by
  // (docs/legal-constraints.md, alignment guides).
  std::vector<SnapCandidate> target_x;
  std::vector<SnapCandidate> target_y;
  collect_snap_candidates(exclude_ids, target_x, target_y);

  // The winning source feature per axis, so the guide can span every moving
  // rect that shares it.
  std::optional<double> matched_source_x;
  std::optional<double> matched_source_y;
  const auto consider_x = [&](double source, const SnapCandidate& target, QRectF source_span) {
    const auto correction = target.position - (source + raw_delta.x());
    const auto distance = std::abs(correction);
    if (distance <= best_x && in_reach(correction, raw_delta.x())) {
      best_x = distance;
      adjusted_x = raw_delta.x() + correction;
      result.x = SnapMatch{target.kind, target.position, source_span, target.span};
      matched_source_x = source;
    }
  };
  const auto consider_y = [&](double source, const SnapCandidate& target, QRectF source_span) {
    const auto correction = target.position - (source + raw_delta.y());
    const auto distance = std::abs(correction);
    if (distance <= best_y && in_reach(correction, raw_delta.y())) {
      best_y = distance;
      adjusted_y = raw_delta.y() + correction;
      result.y = SnapMatch{target.kind, target.position, source_span, target.span};
      matched_source_y = source;
    }
  };
  const auto consider_grid_x = [&](double source, QRectF source_span) {
    if (!snap_to_grid_ || !grid_visible_) {
      return;
    }
    const auto step = grid_cycle_pixels(document_->grid_settings().horizontal_cycle_32) /
                      static_cast<double>(std::max(1, grid_subdivisions_));
    if (step <= 0.0) {
      return;
    }
    const auto position = std::round((source + raw_delta.x()) / step) * step;
    consider_x(source, SnapCandidate{position, QRectF(), SnapKind::Grid}, source_span);
  };
  const auto consider_grid_y = [&](double source, QRectF source_span) {
    if (!snap_to_grid_ || !grid_visible_) {
      return;
    }
    const auto step = grid_cycle_pixels(document_->grid_settings().vertical_cycle_32) /
                      static_cast<double>(std::max(1, grid_subdivisions_));
    if (step <= 0.0) {
      return;
    }
    const auto position = std::round((source + raw_delta.y()) / step) * step;
    consider_y(source, SnapCandidate{position, QRectF(), SnapKind::Grid}, source_span);
  };

  const auto features_x = [](const QRectF& rect) {
    return std::array<double, 3>{rect.left(), rect.left() + rect.width() / 2.0, rect.left() + rect.width()};
  };
  const auto features_y = [](const QRectF& rect) {
    return std::array<double, 3>{rect.top(), rect.top() + rect.height() / 2.0, rect.top() + rect.height()};
  };
  for (const auto& rect : source_rects) {
    for (const auto source : features_x(rect)) {
      for (const auto& target : target_x) {
        consider_x(source, target, rect);
      }
      consider_grid_x(source, rect);
    }
    for (const auto source : features_y(rect)) {
      for (const auto& target : target_y) {
        consider_y(source, target, rect);
      }
      consider_grid_y(source, rect);
    }
  }

  if (exact_only) {
    result.delta = raw_delta;
  } else {
    result.delta = whole_pixel_delta ? QPointF(static_cast<double>(std::lround(adjusted_x)),
                                               static_cast<double>(std::lround(adjusted_y)))
                                     : QPointF(adjusted_x, adjusted_y);
  }
  // Report the matched lines where the set actually lands (the final delta),
  // spanning every moving rect that carries the winning feature.
  const auto finish_match = [&](std::optional<SnapMatch>& match, const std::optional<double>& matched_source,
                                bool horizontal) {
    if (!match.has_value() || !matched_source.has_value()) {
      return;
    }
    QRectF span;
    bool any = false;  // a hairline's rect is empty, so a flag says whether `span` holds one yet
    for (const auto& rect : source_rects) {
      const auto features = horizontal ? features_x(rect) : features_y(rect);
      if (std::any_of(features.begin(), features.end(),
                      [&](double feature) { return std::abs(feature - *matched_source) < 1e-6; })) {
        const auto moved = rect.translated(result.delta);
        span = any ? span.united(moved) : moved;
        any = true;
      }
    }
    if (any) {
      match->source_span = span;
    }
  };
  finish_match(result.x, matched_source_x, true);
  finish_match(result.y, matched_source_y, false);
  return result;
}

int CanvasWidget::guide_at_widget_position(QPoint widget_position) const {
  if (document_ == nullptr || !guides_visible_ || !extra_shown(ViewExtra::Guides)) {
    return -1;
  }
  // Guides run across the whole view, so one on the pasteboard is grabbed there too
  // (GitHub issue 231); the rulers and their corner belong to the rulers.
  if (!rect().contains(widget_position) || over_ruler_bars(widget_position)) {
    return -1;
  }
  const auto document_point = document_position_f(QPointF(widget_position));

  constexpr double kGuideHitPixels = 4.0;
  const auto tolerance = kGuideHitPixels / std::max(zoom_, 0.0001);
  for (int index = static_cast<int>(document_->guides().size()) - 1; index >= 0; --index) {
    const auto& guide = document_->guides()[static_cast<std::size_t>(index)];
    const auto pixels = guide_position_pixels(guide);
    const auto distance = guide.orientation == GuideOrientation::Vertical
                              ? std::abs(document_point.x() - pixels)
                              : std::abs(document_point.y() - pixels);
    if (distance <= tolerance) {
      return index;
    }
  }
  return -1;
}

GuideOrientation CanvasWidget::guide_orientation_from_ruler(QPoint widget_position) const noexcept {
  const bool top_ruler = widget_position.y() < kTopRulerHeight && widget_position.x() >= kLeftRulerWidth;
  // A guide runs along its ruler on screen. Turned more than 45 degrees, the screen's
  // horizontal is nearer the document's y axis, so the guide takes the other orientation.
  const auto turn = std::abs(view_rotation_degrees_);
  const bool axes_swapped = turn > 45.0 && turn < 135.0;
  return top_ruler != axes_swapped ? GuideOrientation::Horizontal : GuideOrientation::Vertical;
}

bool CanvasWidget::widget_position_in_ruler(QPoint widget_position) const noexcept {
  return rulers_visible_ &&
         ((widget_position.y() >= 0 && widget_position.y() < kTopRulerHeight &&
           widget_position.x() >= kLeftRulerWidth) ||
          (widget_position.x() >= 0 && widget_position.x() < kLeftRulerWidth &&
           widget_position.y() >= kTopRulerHeight));
}

bool CanvasWidget::over_ruler_bars(QPoint widget_position) const noexcept {
  return rulers_visible_ && (widget_position.x() < kLeftRulerWidth || widget_position.y() < kTopRulerHeight);
}

void CanvasWidget::clear_guide_selection() noexcept {
  if (selected_guide_index_ < 0) {
    return;
  }
  selected_guide_index_ = -1;
  update();
}

int CanvasWidget::guide_press_index_at(QPoint widget_position, Qt::KeyboardModifiers modifiers) const {
  if ((edit_locked_ && tool_ != CanvasTool::Zoom) || spacebar_panning_ || transforming_layer_ || warping_layer_ ||
      mask_target_refuses_tool(tool_)) {
    return -1;
  }
  switch (tool_) {
    // These own every left press, Ctrl or not.
    case CanvasTool::Pan:
    case CanvasTool::RotateView:
    case CanvasTool::Artboard:
    case CanvasTool::Crop:
    case CanvasTool::PerspectiveCrop:
    case CanvasTool::Pen:
    case CanvasTool::AddAnchor:
    case CanvasTool::DeleteAnchor:
    case CanvasTool::ConvertPoint:
    case CanvasTool::PathSelect:
    case CanvasTool::DirectSelect:
      return -1;
    default:
      break;
  }
  if (tool_ != CanvasTool::Move && !modifiers.testFlag(Qt::ControlModifier)) {
    return -1;
  }
  return guide_at_widget_position(widget_position);
}

bool CanvasWidget::apply_guide_press_cursor(QPoint widget_position, Qt::KeyboardModifiers modifiers) {
  const auto index = guide_press_index_at(widget_position, modifiers);
  if (index < 0) {
    return false;
  }
  if (guides_locked_) {
    setCursor(Qt::ArrowCursor);
    return true;
  }
  const auto& document = *document_;
  const auto orientation = document.guides()[static_cast<std::size_t>(index)].orientation;
  setCursor(orientation == GuideOrientation::Vertical ? Qt::SplitHCursor : Qt::SplitVCursor);
  return true;
}

void CanvasWidget::begin_guide_drag(int guide_index, QPoint widget_position) {
  if (document_ == nullptr || guide_index < 0 || guide_index >= static_cast<int>(document_->guides().size())) {
    return;
  }
  selected_guide_index_ = guide_index;
  if (guides_locked_) {
    update();
    return;
  }
  const auto& guide = document_->guides()[static_cast<std::size_t>(guide_index)];
  dragging_guide_ = true;
  creating_guide_ = false;
  guide_drag_remove_ = false;
  guide_drag_orientation_ = guide.orientation;
  guide_drag_position_32_ = guide.position_32;
  guide_drag_original_orientation_ = guide.orientation;
  guide_drag_original_position_32_ = guide.position_32;
  guide_drag_press_widget_ = widget_position;
  const auto press_point = document_position_f(QPointF(widget_position));
  guide_drag_grab_offset_ = guide_position_pixels(guide) -
                            (guide.orientation == GuideOrientation::Vertical ? press_point.x() : press_point.y());
  update_guide_drag(widget_position, Qt::NoModifier);
}

void CanvasWidget::apply_guide_drag_cursor() {
  // The same mapping as the Move tool's hover over a guide: a vertical guide moves sideways.
  setCursor(guide_drag_orientation_ == GuideOrientation::Vertical ? Qt::SplitHCursor : Qt::SplitVCursor);
}

void CanvasWidget::begin_new_guide_drag(QPoint widget_position) {
  if (document_ == nullptr) {
    return;
  }
  dragging_guide_ = true;
  creating_guide_ = true;
  guide_drag_remove_ = false;
  selected_guide_index_ = -1;
  guide_drag_orientation_ = guide_orientation_from_ruler(widget_position);
  guide_drag_original_orientation_ = guide_drag_orientation_;
  guide_drag_original_position_32_ = 0;
  guide_drag_position_32_ = 0;
  guide_drag_press_widget_ = widget_position;
  guide_drag_grab_offset_ = 0.0;
  update_guide_drag(widget_position, Qt::NoModifier);
}

void CanvasWidget::update_guide_drag(QPoint widget_position, Qt::KeyboardModifiers modifiers) {
  if (!dragging_guide_ || document_ == nullptr) {
    return;
  }

  auto orientation = guide_drag_original_orientation_;
  if ((modifiers & Qt::AltModifier) != 0) {
    orientation = orientation == GuideOrientation::Vertical ? GuideOrientation::Horizontal : GuideOrientation::Vertical;
  }
  guide_drag_orientation_ = orientation;
  apply_guide_drag_cursor();

  if (!creating_guide_ && widget_position == guide_drag_press_widget_ &&
      orientation == guide_drag_original_orientation_) {
    // No travel yet: the guide stays exactly where it was, fractional or not.
    guide_drag_remove_ = false;
    guide_drag_position_32_ = guide_drag_original_position_32_;
    update();
    update_drag_readout_region();
    return;
  }

  const auto document_point = document_position_f(QPointF(widget_position));
  const auto grab_offset = orientation == guide_drag_original_orientation_ ? guide_drag_grab_offset_ : 0.0;
  const auto axis_position =
      (orientation == GuideOrientation::Vertical ? document_point.x() : document_point.y()) + grab_offset;
  const auto extent = static_cast<double>(orientation == GuideOrientation::Vertical ? document_->width() : document_->height());
  // A free drag lands on a whole pixel (GitHub issue 197), rounded like every other
  // pixel-grid placement (halves up, core/pixel_grid.hpp). The Shift ruler ticks and the
  // snap targets below keep their exact lines: a grid line or an odd canvas's center can
  // sit between pixels on purpose. New Guide keeps a typed decimal, as Photoshop does.
  auto snapped_position = snap_to_pixel_grid(axis_position);

  if ((modifiers & Qt::ShiftModifier) != 0) {
    // Shift snaps to the ruler's minor ticks in the active ruler unit (a vertical
    // guide moves along the horizontal axis).
    const bool horizontal_axis = orientation == GuideOrientation::Vertical;
    const auto pixels_per_unit = ruler_pixels_per_unit(horizontal_axis);
    const auto steps = ruler_tick_steps(ruler_unit_, pixels_per_unit * zoom_);
    const auto tick = std::max(1e-6, steps.major / steps.subdivisions * pixels_per_unit);
    snapped_position = std::round(axis_position / tick) * tick;
  } else if (snap_enabled_) {
    const auto tolerance = kSnapToleranceScreenPixels / std::max(zoom_, 0.0001);
    double best = tolerance + 0.0001;
    const auto consider = [&](double candidate) {
      const auto distance = std::abs(candidate - axis_position);
      if (distance <= best) {
        best = distance;
        snapped_position = candidate;
      }
    };
    if (snap_to_grid_ && grid_visible_) {
      const auto step =
          (orientation == GuideOrientation::Vertical
               ? grid_cycle_pixels(document_->grid_settings().horizontal_cycle_32)
               : grid_cycle_pixels(document_->grid_settings().vertical_cycle_32)) /
          static_cast<double>(std::max(1, grid_subdivisions_));
      if (step > 0.0) {
        consider(std::round(axis_position / step) * step);
      }
    }
    if (snap_to_document_) {
      consider(0.0);
      consider(extent * 0.5);
      consider(extent);
    }
    // Selection and layer lines through the shared walker (guides and the
    // document are handled above, so only those two kinds are consumed).
    std::vector<SnapCandidate> x_candidates;
    std::vector<SnapCandidate> y_candidates;
    collect_snap_candidates({}, x_candidates, y_candidates);
    const auto& candidates = orientation == GuideOrientation::Vertical ? x_candidates : y_candidates;
    for (const auto& candidate : candidates) {
      if (candidate.kind == SnapKind::Selection || candidate.kind == SnapKind::Layer) {
        consider(candidate.position);
      }
    }
  }

  // A guide dropped on the pasteboard stays there, as in Photoshop (GitHub issue 231);
  // dropping it on a ruler or outside the view removes it (and cancels a new one).
  guide_drag_remove_ = !rect().contains(widget_position) || over_ruler_bars(widget_position);
  constexpr auto limit = static_cast<double>(kMaxGuideOffsetPixels);
  snapped_position = std::clamp(snapped_position, -limit, limit);
  guide_drag_position_32_ = guide_position_32(snapped_position);
  update();
  // The whole widget repaints above; this keeps the status-bar mirror current.
  update_drag_readout_region();
}

void CanvasWidget::finish_guide_drag(QPoint widget_position, Qt::KeyboardModifiers modifiers) {
  if (!dragging_guide_ || document_ == nullptr) {
    return;
  }
  update_guide_drag(widget_position, modifiers);
  clear_drag_readout();
  // Every way out below hands the cursor back: the tool's, or the arrow over a ruler.
  ruler_hover_ = rect().contains(widget_position) && over_ruler_bars(widget_position);
  const auto restore_cursor = qScopeGuard([this] { update_tool_cursor(); });

  if (creating_guide_) {
    if (!guide_drag_remove_) {
      if (before_edit_callback_) {
        before_edit_callback_(tr("New Guide"));
      }
      document_->guides().push_back(DocumentGuide{guide_drag_orientation_, guide_drag_position_32_});
      selected_guide_index_ = static_cast<int>(document_->guides().size()) - 1;
      dragging_guide_ = false;
      creating_guide_ = false;
      document_changed();
      return;
    }
  } else if (selected_guide_index_ >= 0 && selected_guide_index_ < static_cast<int>(document_->guides().size())) {
    const auto changed = guide_drag_remove_ || guide_drag_orientation_ != guide_drag_original_orientation_ ||
                         guide_drag_position_32_ != guide_drag_original_position_32_;
    if (changed && before_edit_callback_) {
      before_edit_callback_(guide_drag_remove_ ? tr("Clear Selected Guide") : tr("Move Guide"));
    }
    if (changed) {
      if (guide_drag_remove_) {
        document_->guides().erase(document_->guides().begin() + selected_guide_index_);
        selected_guide_index_ = -1;
      } else {
        auto& guide = document_->guides()[static_cast<std::size_t>(selected_guide_index_)];
        guide.orientation = guide_drag_orientation_;
        guide.position_32 = guide_drag_position_32_;
      }
      dragging_guide_ = false;
      creating_guide_ = false;
      document_changed();
      return;
    }
  }

  dragging_guide_ = false;
  creating_guide_ = false;
  guide_drag_remove_ = false;
  update();
}

void CanvasWidget::cancel_guide_drag() {
  if (!dragging_guide_) {
    return;
  }
  dragging_guide_ = false;
  creating_guide_ = false;
  guide_drag_remove_ = false;
  clear_drag_readout();
  update_tool_cursor();
  update();
}

}  // namespace patchy::ui
