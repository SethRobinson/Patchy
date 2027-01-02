// Pen tool session (anchor placement, smooth-handle drags, close/finish/
// cancel, construction overlay) and path editing (PathSelect/DirectSelect
// drags, marquee, nudges, pen add/delete/convert on the target path). The
// committed pen path leaves through vector_path_committed_callback_; path
// edits mutate the active shape layer or work path directly with undo armed
// through before_edit_callback_ (the painting-tools convention).
//
// NOTE: canvas_widget_pen.cpp is TABLET INPUT (pressure, tilt, pen buttons),
// not this vector Pen tool.
#include "ui/canvas_widget.hpp"
#include "ui/theme_palette.hpp"

#include "core/document_path.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "core/text_area.hpp"
#include "core/vector_compound.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "ui/canvas_types.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/modifier_names.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/tool_cursors.hpp"

#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QDateTime>
#include <QKeyEvent>
#include <QLatin1String>
#include <QLineF>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintDevice>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPoint>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QScopeGuard>
#include <QString>
#include <QTransform>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <qlatin1stringview.h>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr double kPenCloseHitRadiusPx = 8.0;   // screen pixels
constexpr double kPenSmoothDragThresholdPx = 2.0;  // document pixels
constexpr double kPathHitRadiusPx = 7.0;       // half of the 14 px hit rect

// Hit tests run on every pointer move of the arrow tools, over every shape layer of the
// document (GitHub #818: 12 ms a move on a page of 344 shapes, and Wayland delivers every
// motion). A curve stays inside the box of its anchors and handles, so a box the pointer is
// not near answers for the whole path, subpath or segment without sampling it.
std::atomic<std::uint64_t> g_path_hit_segments_sampled{0};
std::atomic<bool> g_path_hit_box_rejection{true};

// How far, in document pixels, a point may be from something that is within `widget_reach`
// widget pixels of it on screen. One more widget pixel covers the upright view's origin, which
// path_point_to_screen rounds to a whole pixel.
double document_hit_reach(double widget_reach, double zoom) {
  return (widget_reach + 1.0) / std::max(zoom, 1e-9);
}

struct ControlBox {
  double left{std::numeric_limits<double>::infinity()};
  double top{std::numeric_limits<double>::infinity()};
  double right{-std::numeric_limits<double>::infinity()};
  double bottom{-std::numeric_limits<double>::infinity()};

  void include(double x, double y) noexcept {
    left = std::min(left, x);
    right = std::max(right, x);
    top = std::min(top, y);
    bottom = std::max(bottom, y);
  }
  void include(const PathAnchor& anchor) noexcept {
    include(anchor.anchor_x, anchor.anchor_y);
    include(anchor.in_x, anchor.in_y);
    include(anchor.out_x, anchor.out_y);
  }
  // False only when `point` is farther than `reach` from the box (an empty box reaches nothing).
  [[nodiscard]] bool reaches(QPointF point, double reach) const noexcept {
    if (!g_path_hit_box_rejection.load(std::memory_order_relaxed)) {
      return right >= left;  // the reference: every box that holds a point is sampled
    }
    return point.x() >= left - reach && point.x() <= right + reach && point.y() >= top - reach &&
           point.y() <= bottom + reach;
  }
};

ControlBox subpath_control_box(const PathSubpath& subpath) noexcept {
  ControlBox box;
  for (const auto& anchor : subpath.anchors) {
    box.include(anchor);
  }
  return box;
}

// path_point_to_screen with the view's terms read once, for a loop over many points.
struct PathScreenMap {
  bool aligned{true};
  QPointF origin;
  double zoom{1.0};
  CanvasViewTransform transform;

  [[nodiscard]] QPointF operator()(double x, double y) const noexcept {
    return aligned ? QPointF(origin.x() + x * zoom, origin.y() + y * zoom) : transform.map_to_widget(QPointF(x, y));
  }
};

// A dragged point snaps onto another point of its path within this many screen pixels, and the
// overlay rings the target this wide (GitHub #555).
constexpr double kWeldSnapPx = 8.0;

// One axis of a cubic segment folded into [lo, hi]: its two ends and the points
// between them where the curve turns back (the roots of its derivative).
void include_cubic_extent(double p0, double p1, double p2, double p3, double& lo, double& hi) {
  const auto include = [&lo, &hi](double value) {
    lo = std::min(lo, value);
    hi = std::max(hi, value);
  };
  include(p0);
  include(p3);
  const auto [end_lo, end_hi] = std::minmax(p0, p3);
  if (p1 >= end_lo && p1 <= end_hi && p2 >= end_lo && p2 <= end_hi) {
    return;  // a straight side, or handles that never pass the ends
  }
  const auto at = [&](double t) {
    const auto u = 1.0 - t;
    return u * u * u * p0 + 3.0 * u * u * t * p1 + 3.0 * u * t * t * p2 + t * t * t * p3;
  };
  const auto include_at = [&](double t) {
    if (t > 0.0 && t < 1.0) {
      include(at(t));
    }
  };
  // B'(t) / 3 = a t^2 + b t + c
  const auto a = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
  const auto b = 2.0 * (p0 - 2.0 * p1 + p2);
  const auto c = p1 - p0;
  if (std::abs(a) < 1e-12) {
    if (std::abs(b) > 1e-12) {
      include_at(-c / b);
    }
    return;
  }
  const auto discriminant = b * b - 4.0 * a * c;
  if (discriminant < 0.0) {
    return;
  }
  const auto root = std::sqrt(discriminant);
  include_at((-b + root) / (2.0 * a));
  include_at((-b - root) / (2.0 * a));
}

// The tight bounds (curve extents, not the control hull) of each shape group of
// `path` that `keys` selects, appended to `rects` shifted by `-applied`. False when
// a selected group is only partly selected: that drag moves points, not shapes.
bool append_selected_shape_bounds(const VectorPath& path, const std::set<std::pair<int, int>>& keys,
                                  QPointF applied, std::vector<QRectF>& rects) {
  struct Extent {
    double left{std::numeric_limits<double>::max()};
    double top{std::numeric_limits<double>::max()};
    double right{std::numeric_limits<double>::lowest()};
    double bottom{std::numeric_limits<double>::lowest()};
  };
  std::map<int, Extent> groups;
  for (const auto& key : keys) {
    if (key.first >= 0 && key.first < static_cast<int>(path.subpaths.size())) {
      groups.try_emplace(path.subpaths[static_cast<std::size_t>(key.first)].shape_group);
    }
  }
  for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
    const auto& subpath = path.subpaths[static_cast<std::size_t>(s)];
    const auto group = groups.find(subpath.shape_group);
    if (group == groups.end()) {
      continue;
    }
    auto& extent = group->second;
    const auto count = static_cast<int>(subpath.anchors.size());
    for (int a = 0; a < count; ++a) {
      if (!keys.contains({s, a})) {
        return false;
      }
      const auto& from = subpath.anchors[static_cast<std::size_t>(a)];
      if (a + 1 == count && (!subpath.closed || count == 1)) {
        // The last point of an open subpath (or a lone point) starts no segment.
        extent.left = std::min(extent.left, from.anchor_x);
        extent.right = std::max(extent.right, from.anchor_x);
        extent.top = std::min(extent.top, from.anchor_y);
        extent.bottom = std::max(extent.bottom, from.anchor_y);
        continue;
      }
      const auto& to = subpath.anchors[static_cast<std::size_t>((a + 1) % count)];
      include_cubic_extent(from.anchor_x, from.out_x, to.in_x, to.anchor_x, extent.left, extent.right);
      include_cubic_extent(from.anchor_y, from.out_y, to.in_y, to.anchor_y, extent.top, extent.bottom);
    }
  }
  for (const auto& [group, extent] : groups) {
    if (extent.right < extent.left || extent.bottom < extent.top) {
      continue;  // a group with no points
    }
    rects.push_back(QRectF(extent.left - applied.x(), extent.top - applied.y(), extent.right - extent.left,
                           extent.bottom - extent.top));
  }
  return true;
}

// The curve parameter of the point on segment (a, b) nearest `point` (document space), searched
// finely around `t`, the hit test's coarse answer: a click adds its point where it was made.
double nearest_segment_t(const PathAnchor& a, const PathAnchor& b, double t, QPointF point) {
  const auto at = [&a, &b](double s) {
    const double u = 1.0 - s;
    return QPointF(u * u * u * a.anchor_x + 3 * u * u * s * a.out_x + 3 * u * s * s * b.in_x + s * s * s * b.anchor_x,
                   u * u * u * a.anchor_y + 3 * u * u * s * a.out_y + 3 * u * s * s * b.in_y + s * s * s * b.anchor_y);
  };
  double best_t = t;
  double best = std::numeric_limits<double>::max();
  double low = std::max(0.0, t - 1.0 / 24.0);
  double high = std::min(1.0, t + 1.0 / 24.0);
  for (int round = 0; round < 3; ++round) {
    constexpr int kSteps = 32;
    for (int step = 0; step <= kSteps; ++step) {
      const double s = low + (high - low) * step / kSteps;
      const auto p = at(s);
      const double distance = std::hypot(p.x() - point.x(), p.y() - point.y());
      if (distance < best) {
        best = distance;
        best_t = s;
      }
    }
    const double span = (high - low) / kSteps;
    low = std::max(0.0, best_t - span);
    high = std::min(1.0, best_t + span);
  }
  return best_t;
}
constexpr double kWeldRingRadiusPx = 9.0;
// Handle knobs grab from a little farther than anchors (GitHub issue 105: the
// knobs were too small to hit); a press closer to the anchor stays the anchor's.
constexpr double kHandleHitRadiusPx = 9.0;
constexpr qint64 kPathNudgeCoalesceMs = 800;

// One subpath in document space; contains() closes an open one implicitly.
QPainterPath subpath_painter_path(const PathSubpath& subpath) {
  QPainterPath outline;
  if (subpath.anchors.empty()) {
    return outline;
  }
  outline.moveTo(subpath.anchors[0].anchor_x, subpath.anchors[0].anchor_y);
  const auto anchor_count = subpath.anchors.size();
  const auto segment_count = subpath.closed ? anchor_count : anchor_count - 1;
  for (std::size_t i = 0; i < segment_count; ++i) {
    const auto& a = subpath.anchors[i];
    const auto& b = subpath.anchors[(i + 1) % anchor_count];
    outline.cubicTo(a.out_x, a.out_y, b.in_x, b.in_y, b.anchor_x, b.anchor_y);
  }
  if (subpath.closed) {
    outline.closeSubpath();
  }
  return outline;
}

// The topmost shape group whose filled outline contains the document point
// (GitHub issue 248: a Path Select press inside a shape grabs it), or nullopt.
std::optional<int> shape_group_containing(const VectorPath& path, QPointF document_point) {
  for (auto it = path.subpaths.rbegin(); it != path.subpaths.rend(); ++it) {
    // Outside the box of its anchors and handles is outside the outline: no path is built.
    if (it->anchors.size() >= 3 && subpath_control_box(*it).reaches(document_point, 0.0) &&
        subpath_painter_path(*it).contains(document_point)) {
      return it->shape_group;
    }
  }
  return std::nullopt;
}

// True when a marquee rect touches the subpath: its outline crosses the rect,
// or (closed) its fill overlaps it.
bool subpath_touches_rect(const PathSubpath& subpath, const QRectF& rect) {
  const auto outline = subpath_painter_path(subpath);
  if (subpath.closed) {
    return outline.intersects(rect);
  }
  const QLineF edges[] = {QLineF(rect.topLeft(), rect.topRight()), QLineF(rect.topRight(), rect.bottomRight()),
                          QLineF(rect.bottomRight(), rect.bottomLeft()),
                          QLineF(rect.bottomLeft(), rect.topLeft())};
  for (const auto& polygon : outline.toSubpathPolygons()) {
    for (int i = 0; i < polygon.size(); ++i) {
      if (rect.contains(polygon[i])) {
        return true;
      }
      if (i + 1 < polygon.size()) {
        const QLineF piece(polygon[i], polygon[i + 1]);
        for (const auto& edge : edges) {
          if (piece.intersects(edge, nullptr) == QLineF::BoundedIntersection) {
            return true;
          }
        }
      }
    }
  }
  return false;
}

// De Casteljau split of the cubic (a.anchor, a.out, b.in, b.anchor) at t,
// yielding the inserted anchor and the adjusted neighbor handles. Preserves
// the curve exactly (the Pen add-anchor rule).
PathAnchor split_segment_anchor(PathAnchor& a, PathAnchor& b, double t) {
  const auto lerp = [](double p, double q, double t_value) { return p + (q - p) * t_value; };
  const double ax = a.anchor_x, ay = a.anchor_y;
  const double bx = b.anchor_x, by = b.anchor_y;
  const double p1x = a.out_x, p1y = a.out_y;
  const double p2x = b.in_x, p2y = b.in_y;
  const double q0x = lerp(ax, p1x, t), q0y = lerp(ay, p1y, t);
  const double q1x = lerp(p1x, p2x, t), q1y = lerp(p1y, p2y, t);
  const double q2x = lerp(p2x, bx, t), q2y = lerp(p2y, by, t);
  const double r0x = lerp(q0x, q1x, t), r0y = lerp(q0y, q1y, t);
  const double r1x = lerp(q1x, q2x, t), r1y = lerp(q1y, q2y, t);
  PathAnchor inserted;
  inserted.anchor_x = lerp(r0x, r1x, t);
  inserted.anchor_y = lerp(r0y, r1y, t);
  inserted.in_x = r0x;
  inserted.in_y = r0y;
  inserted.out_x = r1x;
  inserted.out_y = r1y;
  inserted.smooth = true;
  a.out_x = q0x;
  a.out_y = q0y;
  b.in_x = q2x;
  b.in_y = q2y;
  return inserted;
}

}  // namespace

void CanvasWidget::set_vector_path_committed_callback(
    std::function<void(patchy::VectorPath, bool, VectorPathSource)> callback) {
  vector_path_committed_callback_ = std::move(callback);
}

void CanvasWidget::set_shape_preview_appearance_callback(
    std::function<std::optional<ShapePreviewAppearance>()> callback) {
  shape_preview_appearance_callback_ = std::move(callback);
}

void CanvasWidget::set_polygon_sides(int sides) noexcept {
  polygon_sides_ = std::clamp(sides, 3, 100);
  pending_pixel_shape_inputs_changed();
}

int CanvasWidget::polygon_sides() const noexcept {
  return polygon_sides_;
}

void CanvasWidget::set_polygon_star_inset(int percent) noexcept {
  polygon_star_inset_ = std::clamp(percent, 0, 99);
  pending_pixel_shape_inputs_changed();
}

int CanvasWidget::polygon_star_inset() const noexcept {
  return polygon_star_inset_;
}

void CanvasWidget::set_polygon_corner_radius(int radius) noexcept {
  polygon_corner_radius_ = std::clamp(radius, 0, 30000);
  pending_pixel_shape_inputs_changed();
}

int CanvasWidget::polygon_corner_radius() const noexcept {
  return polygon_corner_radius_;
}

void CanvasWidget::set_polygon_inner_radius(int radius) noexcept {
  polygon_inner_radius_ = std::clamp(radius, 0, 30000);
  pending_pixel_shape_inputs_changed();
}

int CanvasWidget::polygon_inner_radius() const noexcept {
  return polygon_inner_radius_;
}

void CanvasWidget::set_polygon_left_curve(int percent) noexcept {
  polygon_left_curve_ = std::clamp(percent, kPolygonCurveMin, kPolygonCurveMax);
  pending_pixel_shape_inputs_changed();
}

int CanvasWidget::polygon_left_curve() const noexcept {
  return polygon_left_curve_;
}

void CanvasWidget::set_polygon_right_curve(int percent) noexcept {
  polygon_right_curve_ = std::clamp(percent, kPolygonCurveMin, kPolygonCurveMax);
  pending_pixel_shape_inputs_changed();
}

int CanvasWidget::polygon_right_curve() const noexcept {
  return polygon_right_curve_;
}

void CanvasWidget::apply_polygon_tool_shaping(LiveShapeParams& params) const {
  // The curves first: both radius limits follow them (GitHub #820).
  params.polygon_left_curve = polygon_left_curve_;
  params.polygon_right_curve = polygon_right_curve_;
  params.polygon_corner_radius =
      std::min<double>(polygon_corner_radius_, live_polygon_edit_corner_radius_limit(params));
  set_live_polygon_inner_radius(params, polygon_inner_radius_);
}

void CanvasWidget::set_custom_shape_path(std::shared_ptr<const patchy::VectorPath> path) {
  custom_shape_path_ = std::move(path);
  pending_pixel_shape_inputs_changed();
}

const patchy::VectorPath* CanvasWidget::custom_shape_path() const noexcept {
  return custom_shape_path_.get();
}

void CanvasWidget::set_custom_shape_keep_proportions(bool keep) noexcept {
  custom_shape_keep_proportions_ = keep;
}

bool CanvasWidget::custom_shape_keep_proportions() const noexcept {
  return custom_shape_keep_proportions_;
}

double CanvasWidget::polygon_drag_angle(QPointF center, QPointF radius_point) const {
  const double angle = std::atan2(radius_point.y() - center.y(), radius_point.x() - center.x());
  // Shift: the nearest 15 degree step, or the direction that lays the bottom side flat when
  // that is nearer (GitHub #754, #815).
  return shape_shift_constrained_ && tool_ == CanvasTool::Polygon ? snap_polygon_drag_angle(angle, polygon_sides_)
                                                                 : angle;
}

// The live polygon a center-out drag to `radius_point` makes: the first vertex points at the
// drag cursor (with Shift along the snapped direction, at the cursor's distance), and the
// Corner radius is the bar's, held to what an edit may store (GitHub #798).
LiveShapeParams CanvasWidget::polygon_drag_params(QPointF center, QPointF radius_point) const {
  const auto dx = radius_point.x() - center.x(), dy = radius_point.y() - center.y();
  const auto radius = std::hypot(dx, dy);
  LiveShapeParams params;
  params.kind = LiveShapeKind::Polygon;
  params.left = center.x() - radius;
  params.top = center.y() - radius;
  params.right = center.x() + radius;
  params.bottom = center.y() + radius;
  params.polygon_sides = polygon_sides_;
  params.polygon_star_inset = polygon_star_inset_;
  params.polygon_angle = polygon_drag_angle(center, radius_point);
  apply_polygon_tool_shaping(params);
  return params;
}

// The outline of that polygon: what the drag previews and, in Path and Pixels modes, commits.
PathSubpath CanvasWidget::polygon_drag_subpath(QPointF center, QPointF radius_point) const {
  const auto dx = radius_point.x() - center.x(), dy = radius_point.y() - center.y();
  const auto params = polygon_drag_params(center, radius_point);
  if (live_polygon_star_shaping_active(params)) {
    // An Inner radius or curved sides (GitHub #820): the live polygon's own outline.
    auto generated = generate_live_shape_subpaths(params);
    return generated.size() == 1 ? std::move(generated.front()) : PathSubpath{};
  }
  return generate_polygon_subpath(center.x(), center.y(), std::hypot(dx, dy), params.polygon_angle,
                                  polygon_sides_, polygon_star_inset_, params.polygon_corner_radius);
}

void CanvasWidget::set_polygon_committed_callback(std::function<void(LiveShapeParams)> callback) {
  polygon_committed_callback_ = std::move(callback);
}

void CanvasWidget::commit_polygon_drag(QPointF center, QPointF radius_point) {
  auto subpath = polygon_drag_subpath(center, radius_point);
  if (subpath.anchors.empty()) {
    return;
  }
  if (polygon_committed_callback_) {
    polygon_committed_callback_(polygon_drag_params(center, radius_point));
    return;
  }
  if (!vector_path_committed_callback_) {
    return;
  }
  VectorPath path;
  path.subpaths.push_back(std::move(subpath));
  vector_path_committed_callback_(std::move(path), true, VectorPathSource::Polygon);
}

void CanvasWidget::commit_custom_shape_drag(QRectF bounds) {
  if (custom_shape_path_ == nullptr || custom_shape_path_->empty() ||
      !vector_path_committed_callback_ || bounds.width() < 1.0 || bounds.height() < 1.0) {
    return;
  }
  auto path = *custom_shape_path_;
  transform_vector_path(path, {bounds.width(), 0.0, 0.0, bounds.height(), bounds.x(), bounds.y()});
  vector_path_committed_callback_(std::move(path), true, VectorPathSource::CustomShape);
}

bool CanvasWidget::pen_session_active() const noexcept {
  return pen_session_active_;
}

void CanvasWidget::commit_pen_path(bool closed) {
  if (!pen_session_active_) {
    return;
  }
  auto anchors = std::move(pen_anchors_);
  pen_anchors_.clear();
  pen_session_active_ = false;
  pen_handle_dragging_ = false;
  pen_session_drag_anchor_ = -1;
  const auto continuation = std::move(pen_continuation_);
  pen_continuation_.reset();
  update();
  const auto minimum_anchors = closed ? 3U : 2U;
  if (continuation.has_value()) {
    // The session continued an open subpath from one of its ends (GitHub issue 248):
    // the result replaces that subpath in place, as one edit, while it is still
    // the one the session started from.
    const auto* path = path_edit_target_path();
    if (path == nullptr || path_edit_target_owner_key() != continuation->owner || continuation->subpath < 0 ||
        continuation->subpath >= static_cast<int>(path->subpaths.size()) ||
        path->subpaths[static_cast<std::size_t>(continuation->subpath)] != continuation->original) {
      return;  // the target changed under the session: keep it as it is
    }
    if (anchors.size() < minimum_anchors ||
        (!closed && anchors.size() <= continuation->original.anchors.size())) {
      return;  // nothing added
    }
    if (continuation->reversed) {
      // Back to the subpath's own direction, so a compound fill keeps its winding.
      std::reverse(anchors.begin(), anchors.end());
      for (auto& anchor : anchors) {
        std::swap(anchor.in_x, anchor.out_x);
        std::swap(anchor.in_y, anchor.out_y);
      }
    }
    auto working = *path;
    auto& subpath = working.subpaths[static_cast<std::size_t>(continuation->subpath)];
    subpath.anchors = std::move(anchors);
    subpath.closed = closed;
    const std::vector<int> touched_groups = {subpath.shape_group};
    path_edit_undo_armed_ = false;
    apply_path_edit(std::move(working), tr("Extend path"), touched_groups);
    path_edit_undo_armed_ = false;
    return;
  }
  if (anchors.size() < minimum_anchors) {
    return;
  }
  PathSubpath subpath;
  subpath.anchors = std::move(anchors);
  subpath.closed = closed;
  subpath.op = PathCombineOp::Add;
  if (layer_edit_target_ == LayerEditTarget::VectorMask) {
    std::vector<PathSubpath> subpaths;
    subpaths.push_back(std::move(subpath));
    add_subpaths_to_vector_mask(std::move(subpaths), tr("Add to vector mask"));
    return;
  }
  if (!vector_path_committed_callback_) {
    return;
  }
  VectorPath path;
  path.subpaths.push_back(std::move(subpath));
  vector_path_committed_callback_(std::move(path), closed, VectorPathSource::Pen);
}

void CanvasWidget::cancel_pen_path() {
  if (!pen_session_active_) {
    return;
  }
  pen_continuation_.reset();
  pen_anchors_.clear();
  pen_session_active_ = false;
  pen_handle_dragging_ = false;
  pen_session_drag_anchor_ = -1;
  update();
}

bool CanvasWidget::pen_click_closes_path(QPointF document_point) const {
  if (!pen_session_active_ || pen_anchors_.size() < 3) {
    return false;
  }
  const auto& first = pen_anchors_.front();
  const auto dx = (document_point.x() - first.anchor_x) * zoom_;
  const auto dy = (document_point.y() - first.anchor_y) * zoom_;
  return std::hypot(dx, dy) <= kPenCloseHitRadiusPx;
}

bool CanvasWidget::handle_pen_press(QMouseEvent* event, QPointF document_point) {
  if (!pen_family_tool_active() || event->button() != Qt::LeftButton) {
    return false;
  }
  if (edit_locked_) {
    show_edit_locked_message();
    return true;
  }
  const bool vector_mask_target =
      layer_edit_target_ == LayerEditTarget::VectorMask && vector_mask_target_layer() != nullptr;
  if (document_ == nullptr || quick_mask_active_ ||
      (layer_edit_target_ != LayerEditTarget::Content && !vector_mask_target)) {
    report_status_error(tr("The Pen tool draws paths on layer content"));
    return true;
  }
  // Ctrl temporarily acts as Direct Select (the classic pen accelerator):
  // adjust anchors or handles without leaving the Pen, release to keep drawing.
  if ((event->modifiers() & Qt::ControlModifier) != 0) {
    return handle_pen_ctrl_press(event, document_point);
  }
  if (pen_click_closes_path(document_point)) {
    commit_pen_path(true);
    return true;
  }
  // A click on an open path's end point continues that path (GitHub issue 248)
  // rather than deleting the point; Alt still converts it.
  if (tool_ == CanvasTool::Pen && !pen_session_active_ && (event->modifiers() & Qt::AltModifier) == 0) {
    if (const auto end = pen_open_endpoint_at(QPointF(event->position())); end.has_value()) {
      const auto* path = path_edit_target_path();
      const auto& subpath = path->subpaths[static_cast<std::size_t>(end->first)];
      clear_path_edit_selection();
      pen_anchors_ = subpath.anchors;
      const bool reversed = end->second && pen_anchors_.size() > 1;
      if (reversed) {
        // The session always grows at its last anchor: run the subpath backwards.
        std::reverse(pen_anchors_.begin(), pen_anchors_.end());
        for (auto& anchor : pen_anchors_) {
          std::swap(anchor.in_x, anchor.out_x);
          std::swap(anchor.in_y, anchor.out_y);
        }
      }
      pen_continuation_ = PenContinuation{end->first, path_edit_target_owner_key(), subpath, reversed};
      pen_session_active_ = true;
      pen_handle_dragging_ = true;
      pen_handles_broken_ = false;
      pen_hover_document_ = document_point;
      if (status_callback_) {
        status_callback_(resolve_modifier_names(
            tr("Click to add points, drag for curves; Shift keeps 45 degrees. Click the first point to close; "
               "Enter or %CTRL%+click away ends an open path; Esc cancels.")));
      }
      update();
      return true;
    }
  }
  // Clicking the target path's anchors/segments edits instead of starting a
  // new subpath (Photoshop's auto add/delete/convert pen behavior).
  if (pen_modifies_existing_path(event, document_point)) {
    return true;
  }
  if (tool_ != CanvasTool::Pen) {
    return true;  // the anchor tools never draw: a miss does nothing (Photoshop)
  }
  const bool starting_session = !pen_session_active_;
  if (starting_session) {
    // A leftover Ctrl selection must not keep Delete/Backspace targeting
    // committed anchors while the session owns those keys.
    clear_path_edit_selection();
  }
  auto snapped = snapped_document_point_f(document_point);
  if (!starting_session && !pen_anchors_.empty() && (event->modifiers() & Qt::ShiftModifier) != 0) {
    // Shift: the new point sits on a 45-degree line from the last one.
    const QPointF previous(pen_anchors_.back().anchor_x, pen_anchors_.back().anchor_y);
    snapped = previous + constrain_drag_to_axes(snapped - previous);
  }
  PathAnchor anchor;
  anchor.anchor_x = snapped.x();
  anchor.anchor_y = snapped.y();
  anchor.in_x = snapped.x();
  anchor.in_y = snapped.y();
  anchor.out_x = snapped.x();
  anchor.out_y = snapped.y();
  anchor.smooth = false;
  pen_anchors_.push_back(anchor);
  pen_session_active_ = true;
  pen_handle_dragging_ = true;
  pen_handles_broken_ = false;
  pen_hover_document_ = snapped;
  if (starting_session && status_callback_) {
    status_callback_(resolve_modifier_names(
        tr("Click to add points, drag for curves; Shift keeps 45 degrees. Click the first point to close; "
           "Enter or %CTRL%+click away ends an open path; Esc cancels.")));
  }
  update();
  return true;
}

// Ctrl+press with the Pen: Direct Select semantics without switching tools.
// Mid-session the drag moves an anchor of the in-progress path; otherwise the
// gesture latches onto the path-edit handlers until release.
bool CanvasWidget::handle_pen_ctrl_press(QMouseEvent* event, QPointF document_point) {
  if (pen_session_active_) {
    const auto index = pen_session_anchor_at(QPointF(event->position()));
    if (index >= 0) {
      pen_session_drag_anchor_ = index;
      pen_session_drag_last_document_ = document_point;
      update();
      return true;
    }
    // Ctrl+click away from the path's points ends it open (GitHub issue 248);
    // Ctrl never extends or closes it.
    commit_pen_path(false);
    return true;
  }
  if (path_edit_target_path() == nullptr) {
    return true;  // nothing to select; a modifier chord should not flash an error
  }
  pen_temp_direct_select_ = true;
  return handle_path_edit_press(event, document_point);
}

// Ctrl+press with a shape tool: Path Select semantics without switching tools
// (GitHub issue 312). The gesture latches onto the path-edit handlers until
// release; releasing Ctrl mid-drag keeps it, and the next plain press draws.
bool CanvasWidget::handle_shape_ctrl_press(QMouseEvent* event, QPointF document_point) {
  if (edit_locked_) {
    show_edit_locked_message();
    return true;
  }
  if (path_edit_target_path() == nullptr) {
    // Nothing targeted yet: a press on a shape layer picks it, like Path Select.
    if (auto* picked = topmost_path_pick_layer_at(QPointF(event->position())); picked != nullptr) {
      activate_layer(*picked);
    }
    if (path_edit_target_path() == nullptr) {
      return true;  // nothing to select; a modifier chord should not flash an error
    }
  }
  shape_temp_path_select_ = true;
  set_shape_ctrl_path_select(true);
  return handle_path_edit_press(event, document_point);
}

// Photoshop's unlinked mask rule: with the vector mask targeted and unlinked, Move drags
// the mask path and leaves the layer's pixels where they are. A linked mask (or the
// pixels targeted) takes the ordinary Move path, which carries a linked mask along.
bool CanvasWidget::handle_move_vector_mask_press(QMouseEvent* event, QPointF document_point) {
  if (tool_ != CanvasTool::Move || event->button() != Qt::LeftButton ||
      layer_edit_target_ != LayerEditTarget::VectorMask ||
      (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier)) != 0) {
    return false;
  }
  const auto* layer = vector_mask_target_layer();
  if (layer == nullptr || !layer->vector_mask()->unlinked) {
    return false;
  }
  if (edit_locked_) {
    show_edit_locked_message();
    return true;
  }
  if (layer_effectively_locks_position(*layer)) {
    report_status_error(tr("Layer position is locked."));
    return true;
  }
  const auto& path = layer->vector_mask()->path;
  if (path.subpaths.empty()) {
    report_status_error(tr("The vector mask has no path to move yet. Draw one with the Pen or a shape tool."));
    return true;
  }
  clear_path_edit_selection();
  for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
    for (int a = 0; a < static_cast<int>(path.subpaths[static_cast<std::size_t>(s)].anchors.size()); ++a) {
      path_selected_anchors_.insert({s, a});
    }
  }
  move_vector_mask_drag_ = true;
  path_selection_by_path_select_ = true;
  path_drag_break_pair_ = false;
  path_drag_duplicate_pending_ = false;
  path_edit_undo_armed_ = false;
  path_edit_changed_ = false;
  path_drag_last_document_ = document_point;
  path_drag_origin_document_ = document_point;
  path_drag_raw_document_ = document_point;
  path_drag_applied_delta_ = QPointF(0.0, 0.0);
  path_drag_snap_sources_ready_ = false;
  path_drag_snap_armed_ = false;
  path_weld_target_.reset();
  path_drag_mode_ = PathEditDrag::Anchors;
  path_drag_anchor_ = {0, 0};
  notify_path_selection_changed();
  update();
  return true;
}

void CanvasWidget::set_shape_ctrl_path_select(bool active) {
  if (!shape_tool_active()) {
    active = false;
  }
  if (shape_ctrl_path_select_ == active) {
    return;
  }
  shape_ctrl_path_select_ = active;
  path_hover_hint_target_ = PathHoverTarget::None;
  update_tool_cursor();
  update();  // the path overlay shows its editing view only while Ctrl is held
}

int CanvasWidget::pen_session_anchor_at(QPointF widget_point) const {
  for (int i = 0; i < static_cast<int>(pen_anchors_.size()); ++i) {
    const auto& anchor = pen_anchors_[static_cast<std::size_t>(i)];
    const auto screen = path_point_to_screen(anchor.anchor_x, anchor.anchor_y);
    if (std::hypot(screen.x() - widget_point.x(), screen.y() - widget_point.y()) <=
        kPathHitRadiusPx) {
      return i;
    }
  }
  return -1;
}

bool CanvasWidget::handle_pen_move(QMouseEvent* event, QPointF document_point) {
  if (!pen_family_tool_active()) {
    return false;
  }
  pen_hover_document_ = document_point;
  if (pen_temp_direct_select_) {
    return handle_path_edit_move(event, document_point);
  }
  if (pen_session_drag_anchor_ >= 0) {
    if (pen_session_drag_anchor_ >= static_cast<int>(pen_anchors_.size()) ||
        (event->buttons() & Qt::LeftButton) == 0) {
      pen_session_drag_anchor_ = -1;  // popped anchor or a lost release
      return true;
    }
    auto& anchor = pen_anchors_[static_cast<std::size_t>(pen_session_drag_anchor_)];
    const auto dx = document_point.x() - pen_session_drag_last_document_.x();
    const auto dy = document_point.y() - pen_session_drag_last_document_.y();
    pen_session_drag_last_document_ = document_point;
    anchor.anchor_x += dx;
    anchor.anchor_y += dy;
    anchor.in_x += dx;
    anchor.in_y += dy;
    anchor.out_x += dx;
    anchor.out_y += dy;
    update();
    return true;
  }
  if (pen_handle_dragging_ && !pen_anchors_.empty() &&
      (event->buttons() & Qt::LeftButton) != 0) {
    auto& anchor = pen_anchors_.back();
    auto handle_point = document_point;
    if ((event->modifiers() & Qt::ShiftModifier) != 0) {
      // Shift: the handle keeps to a 45-degree direction from its anchor.
      const QPointF anchor_point(anchor.anchor_x, anchor.anchor_y);
      handle_point = anchor_point + constrain_drag_to_axes(document_point - anchor_point);
    }
    const auto distance = std::hypot(handle_point.x() - anchor.anchor_x,
                                     handle_point.y() - anchor.anchor_y);
    if (distance >= kPenSmoothDragThresholdPx) {
      anchor.out_x = handle_point.x();
      anchor.out_y = handle_point.y();
      if ((event->modifiers() & Qt::AltModifier) != 0) {
        // Alt breaks the pair: the incoming handle keeps its position.
        pen_handles_broken_ = true;
        anchor.smooth = false;
      } else if (!pen_handles_broken_) {
        anchor.in_x = 2.0 * anchor.anchor_x - handle_point.x();
        anchor.in_y = 2.0 * anchor.anchor_y - handle_point.y();
        anchor.smooth = true;
      }
    }
  }
  if (pen_session_active_) {
    update();
  }
  return pen_session_active_;
}

bool CanvasWidget::handle_pen_release(QMouseEvent* event) {
  if (!pen_family_tool_active() || event->button() != Qt::LeftButton) {
    return false;
  }
  if (pen_temp_direct_select_) {
    const bool handled = handle_path_edit_release(event);
    pen_temp_direct_select_ = false;
    apply_pen_cursor(QPointF(event->position()), event->modifiers());
    return handled;
  }
  if (pen_session_drag_anchor_ >= 0) {
    pen_session_drag_anchor_ = -1;
    apply_pen_cursor(QPointF(event->position()), event->modifiers());
    update();
    return true;
  }
  pen_handle_dragging_ = false;
  return pen_session_active_;
}

bool CanvasWidget::handle_pen_key(QKeyEvent* event) {
  if (tool_ != CanvasTool::Pen || !pen_session_active_) {
    return false;
  }
  switch (event->key()) {
    case Qt::Key_Backspace:
    case Qt::Key_Delete:
      if (!pen_anchors_.empty()) {
        pen_anchors_.pop_back();
      }
      pen_session_drag_anchor_ = -1;  // the dragged anchor may just have popped
      if (pen_anchors_.empty()) {
        pen_session_active_ = false;
        pen_handle_dragging_ = false;
        pen_continuation_.reset();
      }
      update();
      return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      commit_pen_path(false);
      return true;
    case Qt::Key_Escape:
      cancel_pen_path();
      return true;
    default:
      return false;
  }
}

// Path overlay glyphs. GitHub issue 105 asked for points and handles that read
// without zooming in. Size alone did not do it: the controls need CONTRAST on every
// background (a light pasteboard, a pale photo, a saturated shape fill), which is
// how Photoshop and Figma get away with small glyphs. So every glyph is three-tone:
// a dark 1 px edge, a white band, and the accent (a saturated blue rather than the
// old pale one); handle lines ride on a translucent dark halo. A second pass
// (October 2026) found the curve itself, a bare 1.2 px line, still lost on a busy
// photo at 100%: the outline now rides the same halo at 2 px. Glyphs stay at
// Photoshop's scale (8 px): 10 and 12 px read as too big beside it (Seth,
// October 2026); knobs are easier to hit through kHandleHitRadiusPx instead.
namespace {
constexpr double kAnchorHalf = 4.0;  // 8 px square
constexpr double kKnobRadius = 4.0;  // 8 px round knob
// Widget pixels a glyph can reach past its point (half size, edge, antialiasing and
// the line halo); repaint regions around path points pad by this much.
constexpr double kGlyphReach = 8.0;

[[nodiscard]] QColor path_overlay_accent() {
  return QColor(30, 136, 255);
}

[[nodiscard]] QColor glyph_ink() {
  return QColor(20, 24, 30);
}

// Unselected: white square, dark edge, accent inner ring (Photoshop's hollow anchor).
// Selected: accent square, dark edge, white inner ring (its solid anchor).
void draw_anchor_glyph(QPainter& painter, QPointF center, bool selected, const QColor& accent) {
  const QRectF box(center.x() - kAnchorHalf, center.y() - kAnchorHalf, 2.0 * kAnchorHalf, 2.0 * kAnchorHalf);
  painter.setPen(QPen(glyph_ink(), 1.0));
  painter.setBrush(selected ? QBrush(accent) : QBrush(Qt::white));
  painter.drawRect(box);
  painter.setPen(QPen(selected ? QColor(Qt::white) : accent, 1.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(box.adjusted(1.0, 1.0, -1.0, -1.0));
}

// A white disc with a dark edge and an accent dot in the middle.
void draw_knob_glyph(QPainter& painter, QPointF center, const QColor& accent) {
  painter.setPen(QPen(glyph_ink(), 1.0));
  painter.setBrush(Qt::white);
  painter.drawEllipse(center, kKnobRadius, kKnobRadius);
  painter.setPen(Qt::NoPen);
  painter.setBrush(accent);
  painter.drawEllipse(center, kKnobRadius - 1.75, kKnobRadius - 1.75);
}

// The direction line from an anchor to its handle knob: a 1.6 px accent line on a
// 3.5 px translucent dark halo, visible over light and saturated pixels alike.
void draw_handle_line(QPainter& painter, QPointF from, QPointF to, const QColor& accent) {
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(QColor(0, 0, 0, 120), 3.5, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(from, to);
  painter.setPen(QPen(accent, 1.6, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(from, to);
}

// A path outline: a 1-device-pixel accent hairline with no halo (GitHub issue 238), so it
// reads as an overlay rather than a stroke of the artwork. It shifts half a device pixel so an
// edge on whole widget pixels covers one pixel row instead of smearing over two.
void draw_path_outline(QPainter& painter, const QPainterPath& outline, const QColor& accent,
                       Qt::PenStyle style = Qt::SolidLine) {
  const qreal ratio = painter.device() != nullptr ? std::max<qreal>(1.0, painter.device()->devicePixelRatioF()) : 1.0;
  painter.save();
  painter.translate(0.5 / ratio, 0.5 / ratio);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(accent, 1.0 / ratio, style, Qt::FlatCap, Qt::MiterJoin));
  painter.drawPath(outline);
  painter.restore();
}
}  // namespace

void CanvasWidget::draw_path_preview_outline(QPainter& painter, const QPainterPath& outline) const {
  if (outline.isEmpty()) {
    return;
  }
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  draw_path_outline(painter, outline, path_overlay_accent());
  painter.restore();
}

void CanvasWidget::draw_pen_overlay(QPainter& painter) {
  if (tool_ != CanvasTool::Pen || !pen_session_active_ || pen_anchors_.empty()) {
    return;
  }
  const auto to_screen = [this](double x, double y) { return path_point_to_screen(x, y); };

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QColor accent = path_overlay_accent();

  QPainterPath outline;
  outline.moveTo(to_screen(pen_anchors_[0].anchor_x, pen_anchors_[0].anchor_y));
  for (std::size_t i = 1; i < pen_anchors_.size(); ++i) {
    const auto& previous = pen_anchors_[i - 1];
    const auto& current = pen_anchors_[i];
    outline.cubicTo(to_screen(previous.out_x, previous.out_y),
                    to_screen(current.in_x, current.in_y),
                    to_screen(current.anchor_x, current.anchor_y));
  }
  // Preview segment from the last anchor to the cursor.
  const auto& last = pen_anchors_.back();
  const auto preview_target = pen_click_closes_path(pen_hover_document_)
                                  ? QPointF(pen_anchors_.front().anchor_x,
                                            pen_anchors_.front().anchor_y)
                                  : pen_hover_document_;
  QPainterPath preview;
  preview.moveTo(to_screen(last.anchor_x, last.anchor_y));
  preview.cubicTo(to_screen(last.out_x, last.out_y),
                  to_screen(preview_target.x(), preview_target.y()),
                  to_screen(preview_target.x(), preview_target.y()));

  draw_path_outline(painter, outline, accent);
  draw_path_outline(painter, preview, accent, Qt::DashLine);

  // Handles of the anchor under construction.
  if (pen_handle_dragging_ && last.smooth) {
    draw_handle_line(painter, to_screen(last.in_x, last.in_y), to_screen(last.anchor_x, last.anchor_y), accent);
    draw_handle_line(painter, to_screen(last.anchor_x, last.anchor_y), to_screen(last.out_x, last.out_y), accent);
    draw_knob_glyph(painter, to_screen(last.in_x, last.in_y), accent);
    draw_knob_glyph(painter, to_screen(last.out_x, last.out_y), accent);
  }

  // Anchor squares; the first anchor doubles as the close target and draws hollow.
  for (std::size_t i = 0; i < pen_anchors_.size(); ++i) {
    const auto center = to_screen(pen_anchors_[i].anchor_x, pen_anchors_[i].anchor_y);
    const bool close_target = i == 0 && pen_anchors_.size() >= 3;
    draw_anchor_glyph(painter, center, !close_target, accent);
  }
  painter.restore();
}

// --- Path editing ---

bool CanvasWidget::path_edit_tool_active() const noexcept {
  return tool_ == CanvasTool::PathSelect || tool_ == CanvasTool::DirectSelect ||
         pen_family_tool_active() || (tool_ == CanvasTool::Move && move_vector_mask_drag_) ||
         (shape_tool_active() && !drawing_shape_ && (shape_ctrl_path_select_ || shape_temp_path_select_));
}

bool CanvasWidget::shape_tool_active() const noexcept {
  return tool_ == CanvasTool::Line || tool_ == CanvasTool::Rectangle || tool_ == CanvasTool::Ellipse ||
         tool_ == CanvasTool::Polygon || tool_ == CanvasTool::CustomShape;
}

bool CanvasWidget::target_path_outline_tool_allows() const {
  if (path_edit_tool_active()) {
    return true;
  }
  if (!panel_path_targeted_) {
    return false;
  }
  // Right after an open the active layer's own text boundary (path or area text) stays
  // hidden with the Move box until a layer pick (GitHub issue 785): the open made that layer
  // active, the user did not target its contour.
  if (move_transform_box_awaits_layer_pick_ && !active_document_path_.has_value() &&
      layer_edit_target_ != LayerEditTarget::VectorMask && text_area_edit_target_path() != nullptr) {
    return false;
  }
  // A work path, saved path or vector mask outline draws with any tool. A shape layer's own
  // path draws only under the shape tools: under Brush or Move, Photoshop shows none, and
  // the outline read as part of the artwork.
  const auto* layer = path_edit_target_layer();
  const bool shape_layer_path = layer != nullptr && path_edit_target_path() == &layer->vector_shape()->path;
  return !shape_layer_path || shape_tool_active();
}

bool CanvasWidget::pen_family_tool_active() const noexcept {
  return tool_ == CanvasTool::Pen || tool_ == CanvasTool::AddAnchor ||
         tool_ == CanvasTool::DeleteAnchor || tool_ == CanvasTool::ConvertPoint;
}

CanvasTool CanvasWidget::path_edit_tool() const noexcept {
  if (pen_family_tool_active() && pen_temp_direct_select_) {
    return CanvasTool::DirectSelect;
  }
  if (shape_tool_active() && !drawing_shape_ && (shape_ctrl_path_select_ || shape_temp_path_select_)) {
    return CanvasTool::PathSelect;
  }
  if (tool_ == CanvasTool::Move && move_vector_mask_drag_) {
    return CanvasTool::PathSelect;
  }
  if (arrow_swap_active_) {
    // Ctrl held: the other arrow (GitHub issue 248).
    if (tool_ == CanvasTool::PathSelect) {
      return CanvasTool::DirectSelect;
    }
    if (tool_ == CanvasTool::DirectSelect) {
      return CanvasTool::PathSelect;
    }
  }
  return tool_;
}

void CanvasWidget::set_arrow_swap(bool active) {
  if (tool_ != CanvasTool::PathSelect && tool_ != CanvasTool::DirectSelect) {
    active = false;
  }
  if (arrow_swap_active_ == active) {
    return;
  }
  arrow_swap_active_ = active;
  path_hover_hint_target_ = PathHoverTarget::None;  // the next hover hints for the other tool
  apply_arrow_cursor();
  update();  // knobs are Direct Select's: they show and hide with the swap
}

void CanvasWidget::apply_arrow_cursor() {
  if (tool_ != CanvasTool::PathSelect && tool_ != CanvasTool::DirectSelect) {
    return;
  }
  if (path_transform_active_) {
    apply_path_transform_cursor(last_mouse_position_, path_transform_cursor_modifiers_);
    return;
  }
  if (path_edit_tool() == CanvasTool::DirectSelect) {
    // Over a segment a click adds a point: the plus badge says so (GitHub #555).
    const bool adds = path_drag_mode_ == PathEditDrag::None && direct_select_click_adds_point() &&
                      path_hover_target_at(QPointF(last_mouse_position_)) == PathHoverTarget::Segment;
    setCursor(adds ? direct_select_add_cursor() : direct_select_cursor());
    return;
  }
  setCursor(path_select_cursor());
}

bool CanvasWidget::direct_select_click_adds_point() const {
  // The arrow tools only: the Pen's Ctrl latch keeps the Pen's own add (Auto Add/Delete).
  return (tool_ == CanvasTool::PathSelect || tool_ == CanvasTool::DirectSelect) &&
         path_edit_tool() == CanvasTool::DirectSelect && path_edit_target_path() != nullptr && !edit_locked_;
}

void CanvasWidget::set_pen_auto_add_delete(bool enabled) {
  if (pen_auto_add_delete_ == enabled) {
    return;
  }
  pen_auto_add_delete_ = enabled;
  update_tool_cursor();
}

bool CanvasWidget::pen_auto_add_delete() const noexcept {
  return pen_auto_add_delete_;
}

CanvasWidget::PenEditMode CanvasWidget::pen_edit_mode() const noexcept {
  switch (tool_) {
    case CanvasTool::AddAnchor:
      return PenEditMode::AddOnly;
    case CanvasTool::DeleteAnchor:
      return PenEditMode::DeleteOnly;
    case CanvasTool::ConvertPoint:
      return PenEditMode::ConvertOnly;
    default:
      return pen_auto_add_delete_ ? PenEditMode::Auto : PenEditMode::DrawOnly;
  }
}

CanvasWidget::PenHoverHit CanvasWidget::filter_pen_hit(PenHoverHit hit, PenEditMode mode) noexcept {
  if (hit.action == PenHoverAction::Draw || hit.action == PenHoverAction::Close ||
      hit.action == PenHoverAction::Continue) {
    return hit;
  }
  switch (mode) {
    case PenEditMode::Auto:
      return hit;
    case PenEditMode::DrawOnly:
      hit.action = PenHoverAction::Draw;
      return hit;
    case PenEditMode::AddOnly:
      if (hit.action != PenHoverAction::Add) {
        hit.action = PenHoverAction::Draw;
      }
      return hit;
    case PenEditMode::DeleteOnly:
      hit.action = hit.anchor.first >= 0 ? PenHoverAction::Delete : PenHoverAction::Draw;
      return hit;
    case PenEditMode::ConvertOnly:
      hit.action = hit.anchor.first >= 0 ? PenHoverAction::Convert : PenHoverAction::Draw;
      return hit;
  }
  return hit;
}

Layer* CanvasWidget::path_edit_target_layer() const {
  if (document_ == nullptr) {
    return nullptr;
  }
  const auto active = document_->active_layer_id();
  if (!active.has_value()) {
    return nullptr;
  }
  auto* layer = document_->find_layer(*active);
  if (layer != nullptr && layer_is_vector_shape(*layer) && vector_lock_reason(*layer).empty()) {
    return layer;
  }
  return nullptr;
}

std::pair<int, std::uint64_t> CanvasWidget::path_edit_target_owner_key() const {
  if (document_ == nullptr) {
    return {0, 0};
  }
  const auto active = std::as_const(*document_).active_layer_id();
  if (layer_edit_target_ == LayerEditTarget::VectorMask) {
    return {1, active.value_or(0)};
  }
  if (active_document_path_.has_value()) {
    return {2, *active_document_path_};
  }
  if (text_area_edit_target_path() != nullptr) {
    return {3, active.value_or(0)};
  }
  if (const auto* layer = path_edit_target_layer(); layer != nullptr) {
    return {4, layer->id()};
  }
  return {5, 0};  // the work path
}

void CanvasWidget::drop_point_selection_if_target_changed() {
  if (path_selected_anchors_.empty()) {
    path_selection_owner_.reset();
    return;
  }
  const auto owner = path_edit_target_owner_key();
  if (!path_selection_owner_.has_value()) {
    path_selection_owner_ = owner;  // made without a notify: it belongs to this target
    return;
  }
  if (*path_selection_owner_ == owner) {
    return;
  }
  // The indices point into another path now: editing them would change the
  // wrong layer's points.
  path_selected_anchors_.clear();
  path_selection_owner_.reset();
  notify_path_selection_changed();
  update();
}

bool CanvasWidget::clear_path_anchor_selection() {
  if (path_selected_anchors_.empty() && extra_selected_anchors_.empty()) {
    return false;
  }
  path_selected_anchors_.clear();
  extra_selected_anchors_.clear();
  notify_path_selection_changed();
  update();
  return true;
}

void CanvasWidget::expand_path_selection_to_groups() {
  bool changed = false;
  const auto expand = [&changed](const VectorPath& path, std::set<std::pair<int, int>>& keys) {
    std::set<int> groups;
    for (const auto& key : keys) {
      if (key.first >= 0 && key.first < static_cast<int>(path.subpaths.size())) {
        groups.insert(path.subpaths[static_cast<std::size_t>(key.first)].shape_group);
      }
    }
    for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
      const auto& subpath = path.subpaths[static_cast<std::size_t>(s)];
      if (!groups.contains(subpath.shape_group)) {
        continue;
      }
      for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
        changed = keys.insert({s, a}).second || changed;
      }
    }
  };
  if (const auto* path = path_edit_target_path(); path != nullptr && !path_selected_anchors_.empty()) {
    expand(*path, path_selected_anchors_);
  }
  for (auto& [id, keys] : extra_selected_anchors_) {
    if (const auto* layer = extra_edit_shape_layer(id); layer != nullptr) {
      expand(layer->vector_shape()->path, keys);
    }
  }
  path_selection_by_path_select_ = true;
  if (changed) {
    notify_path_selection_changed();
    update();
  }
}

bool CanvasWidget::path_select_press_group(const VectorPath& path, int group, bool additive) {
  std::vector<std::pair<int, int>> keys;
  for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
    if (path.subpaths[static_cast<std::size_t>(s)].shape_group != group) {
      continue;
    }
    for (int a = 0; a < static_cast<int>(path.subpaths[static_cast<std::size_t>(s)].anchors.size()); ++a) {
      keys.push_back({s, a});
    }
  }
  const bool selected = !keys.empty() && std::all_of(keys.begin(), keys.end(), [this](const auto& key) {
    return path_selected_anchors_.contains(key);
  });
  if (additive && selected) {
    for (const auto& key : keys) {
      path_selected_anchors_.erase(key);
    }
    return false;
  }
  if (!additive && !selected) {
    path_selected_anchors_.clear();
    extra_selected_anchors_.clear();
  }
  path_selected_anchors_.insert(keys.begin(), keys.end());
  return true;
}

Layer* CanvasWidget::topmost_path_pick_layer_at(QPointF widget_point) const {
  if (document_ == nullptr) {
    return nullptr;
  }
  const auto document_point = document_position_f(widget_point);
  const double reach = document_hit_reach(kPathHitRadiusPx, zoom_);
  const std::function<const Layer*(const std::vector<Layer>&)> walk =
      [&](const std::vector<Layer>& layers) -> const Layer* {
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
      const auto& layer = *it;
      if (!layer.visible()) {
        continue;
      }
      if (layer.kind() == LayerKind::Group) {
        if (const auto* found = walk(layer.children()); found != nullptr) {
          return found;
        }
        continue;
      }
      if (!layer_is_vector_shape(layer) || !vector_lock_reason(layer).empty()) {
        continue;
      }
      const auto& path = layer.vector_shape()->path;
      // Most shapes are nowhere near the pointer: the box of the whole path says so.
      ControlBox box;
      for (const auto& subpath : path.subpaths) {
        for (const auto& anchor : subpath.anchors) {
          box.include(anchor);
        }
      }
      if (!box.reaches(document_point, reach)) {
        continue;
      }
      std::pair<int, int> segment{-1, -1};
      double segment_t = 0.0;
      if (anchor_hit_in(path, widget_point).first >= 0 || segment_hit_in(path, widget_point, segment, segment_t) ||
          shape_group_containing(path, document_point).has_value()) {
        return &layer;
      }
    }
    return nullptr;
  };
  return const_cast<Layer*>(walk(std::as_const(*document_).layers()));
}

std::vector<const DocumentPath*> CanvasWidget::background_document_paths() const {
  std::vector<const DocumentPath*> result;
  if (document_ == nullptr) {
    return result;
  }
  const auto& doc = std::as_const(*document_);
  const auto* target = path_edit_target_path();
  const auto add = [&](const DocumentPath* path) {
    if (path != nullptr && !path->path().subpaths.empty() && &path->path() != target &&
        std::find(result.begin(), result.end(), path) == result.end()) {
      result.push_back(path);
    }
  };
  if (last_saved_path_target_.has_value()) {
    add(doc.find_path(*last_saved_path_target_));
  }
  add(doc.work_path());
  return result;
}

bool CanvasWidget::document_path_outline_hit(const DocumentPath& path, QPointF widget_point) const {
  std::pair<int, int> segment{-1, -1};
  double segment_t = 0.0;
  return anchor_hit_in(path.path(), widget_point).first >= 0 ||
         segment_hit_in(path.path(), widget_point, segment, segment_t);
}

CanvasWidget::PathPick CanvasWidget::path_pick_at(QPointF widget_point) const {
  PathPick pick;
  if (document_ == nullptr) {
    return pick;
  }
  const auto document_point = document_position_f(widget_point);
  const auto paths = background_document_paths();
  // A document path draws no fill, so its points and outline outrank shape layers (they
  // sit in the overlay above every layer) and its inside only counts where no shape is.
  for (const auto* path : paths) {
    if (document_path_outline_hit(*path, widget_point)) {
      pick.document_path = path->id();
      return pick;
    }
  }
  if (auto* layer = topmost_path_pick_layer_at(widget_point); layer != nullptr) {
    if (&std::as_const(*layer).vector_shape()->path != path_edit_target_path()) {
      pick.layer = layer;
    }
    return pick;
  }
  for (const auto* path : paths) {
    if (shape_group_containing(path->path(), document_point).has_value()) {
      pick.document_path = path->id();
      return pick;
    }
  }
  return pick;
}

bool CanvasWidget::retarget_path_pick(const PathPick& pick) {
  if (document_ == nullptr || pick.empty()) {
    return false;
  }
  if (pick.layer != nullptr) {
    const auto* picked_path = &std::as_const(*pick.layer).vector_shape()->path;
    activate_layer(*pick.layer);
    if (path_edit_target_path() != picked_path && active_document_path_.has_value()) {
      // The layer was already active under a targeted work or saved path: drop that target
      // so the layer's own path takes over (Photoshop retargets on a shape pick).
      if (path_retarget_callback_) {
        path_retarget_callback_(std::nullopt);
      } else {
        set_active_document_path(std::nullopt);
      }
    }
    return path_edit_target_path() == picked_path;
  }
  const auto* path = std::as_const(*document_).find_path(*pick.document_path);
  if (path == nullptr) {
    return false;
  }
  if (path_retarget_callback_) {
    path_retarget_callback_(pick.document_path);
  } else {
    set_active_document_path(pick.document_path);
    set_panel_path_targeted(true);
  }
  return path_edit_target_path() == &path->path();
}

void CanvasWidget::set_active_document_path(std::optional<DocumentPathId> id) {
  if (active_document_path_ == id) {
    return;
  }
  cancel_path_transform();
  const auto* previous_target = path_edit_target_path();
  active_document_path_ = id;
  if (id.has_value() && document_ != nullptr) {
    if (const auto* path = std::as_const(*document_).find_path(*id);
        path != nullptr && path->kind() == DocumentPathKind::Saved) {
      last_saved_path_target_ = id;
    }
  }
  // Targeting the path the tools already edit (the work path they fell back
  // to) keeps its point selection.
  if (path_edit_target_path() != previous_target) {
    clear_path_edit_selection();
  }
  refresh_type_tool_cursor();
  update();
}

std::optional<DocumentPathId> CanvasWidget::active_document_path() const noexcept {
  return active_document_path_;
}

void CanvasWidget::set_panel_path_targeted(bool targeted) {
  if (panel_path_targeted_ == targeted) {
    return;
  }
  panel_path_targeted_ = targeted;
  refresh_type_tool_cursor();
  update();
}

bool CanvasWidget::panel_path_targeted() const noexcept {
  return panel_path_targeted_;
}

void CanvasWidget::set_panel_selected_layer_ids(std::vector<LayerId> ids) {
  if (panel_selected_layer_ids_ == ids) {
    return;
  }
  panel_selected_layer_ids_ = std::move(ids);
  drop_point_selection_if_target_changed();
  // A layer dropped from the panel selection loses its point selection.
  const auto erased = std::erase_if(extra_selected_anchors_, [this](const auto& entry) {
    return std::find(panel_selected_layer_ids_.begin(), panel_selected_layer_ids_.end(),
                     entry.first) == panel_selected_layer_ids_.end();
  });
  if (erased > 0) {
    notify_path_selection_changed();
  }
  if (path_edit_tool_active()) {
    update();
  }
}

void CanvasWidget::set_target_path_visible(bool visible) {
  if (target_path_visible_ == visible) {
    return;
  }
  target_path_visible_ = visible;
  refresh_type_tool_cursor();
  update();
}

bool CanvasWidget::target_path_visible() const noexcept {
  return target_path_visible_;
}

void CanvasWidget::set_path_display_dismiss_callback(std::function<void()> callback) {
  path_display_dismiss_callback_ = std::move(callback);
}

void CanvasWidget::set_path_load_selection_callback(std::function<void()> callback) {
  path_load_selection_callback_ = std::move(callback);
}

void CanvasWidget::set_edit_text_layer_callback(std::function<bool()> callback) {
  edit_text_layer_callback_ = std::move(callback);
}

void CanvasWidget::set_path_edited_callback(std::function<void()> callback) {
  path_edited_callback_ = std::move(callback);
}

void CanvasWidget::set_path_selection_changed_callback(std::function<void()> callback) {
  path_selection_changed_callback_ = std::move(callback);
}

void CanvasWidget::set_path_retarget_callback(std::function<void(std::optional<DocumentPathId>)> callback) {
  path_retarget_callback_ = std::move(callback);
}

void CanvasWidget::set_shape_layers_emptied_callback(
    std::function<void(const std::vector<LayerId>&)> callback) {
  shape_layers_emptied_callback_ = std::move(callback);
}

void CanvasWidget::notify_path_selection_changed() {
  if (path_selected_anchors_.empty()) {
    path_selection_owner_.reset();
  } else {
    path_selection_owner_ = path_edit_target_owner_key();
  }
  if (path_selection_changed_callback_) {
    path_selection_changed_callback_();
  }
}

const VectorPath* CanvasWidget::text_area_edit_target_path() const {
  if (!document_) return nullptr;
  const auto active = std::as_const(*document_).active_layer_id();
  const auto* layer = active ? std::as_const(*document_).find_layer(*active) : nullptr;
  if (!layer || text_geometry_is_protected(*layer) ||
      (!layer->metadata().contains(kLayerMetadataTextArea) && !layer->metadata().contains(kLayerMetadataTextPath))) {
    return nullptr;
  }
  if (text_area_path_layer_ != active || text_area_path_revision_ != layer->render_revision()) {
    // The area contour, or the contour path text runs along (docs/path-text.md).
    text_area_path_cache_ = text_area_in_document(*layer);
    if (!text_area_path_cache_) text_area_path_cache_ = text_path_in_document(*layer);
    text_area_path_layer_ = active;
    text_area_path_revision_ = layer->render_revision();
  }
  return text_area_path_cache_ ? &*text_area_path_cache_ : nullptr;
}

const VectorPath* CanvasWidget::path_edit_target_path() const {
  if (layer_edit_target_ == LayerEditTarget::VectorMask) {
    if (const auto* layer = vector_mask_target_layer(); layer != nullptr) {
      return &layer->vector_mask()->path;
    }
    return nullptr;
  }
  if (active_document_path_.has_value() && document_ != nullptr) {
    if (const auto* path = std::as_const(*document_).find_path(*active_document_path_);
        path != nullptr) {
      return &path->path();
    }
  }
  if (const auto* area = text_area_edit_target_path()) return area;
  if (const auto* layer = path_edit_target_layer(); layer != nullptr) {
    return &layer->vector_shape()->path;
  }
  if (document_ != nullptr) {
    if (const auto* work = document_->work_path(); work != nullptr) {
      return &work->path();
    }
  }
  return nullptr;
}

Layer* CanvasWidget::vector_mask_target_layer() const {
  if (document_ == nullptr) {
    return nullptr;
  }
  const auto active = document_->active_layer_id();
  if (!active.has_value()) {
    return nullptr;
  }
  auto* layer = document_->find_layer(*active);
  if (layer != nullptr && layer->vector_mask() != nullptr && vector_lock_reason(*layer).empty()) {
    return layer;
  }
  return nullptr;
}

void CanvasWidget::add_subpaths_to_vector_mask(std::vector<PathSubpath> subpaths,
                                               const QString& label) {
  auto* layer = vector_mask_target_layer();
  if (layer == nullptr || subpaths.empty() || document_ == nullptr) {
    return;
  }
  if (before_edit_callback_) {
    before_edit_callback_(label);
  }
  auto mask = *layer->vector_mask();
  // A Hide All mask is an inverted empty path: an added shape would hide itself and
  // reveal the rest. Drawing into it reveals the shape instead (#447), so the first
  // shape clears the inversion; later shapes add to the revealed area.
  if (mask.inverted && mask.path.subpaths.empty()) {
    mask.inverted = false;
  }
  const auto group = mask.path.next_shape_group();
  for (auto& subpath : subpaths) {
    subpath.shape_group = group;
    mask.path.subpaths.push_back(std::move(subpath));
  }
  const auto old_effect_rect =
      to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()));
  layer->set_vector_mask(std::move(mask));
  mark_layer_vector_block_dirty(*layer);
  update_vector_mask_raster(*layer, Rect::from_size(document_->width(), document_->height()));
  // Bounded: the mask only attenuates this layer, so a full-canvas
  // recomposite per commit is wasted work.
  document_changed_effect_bounds(old_effect_rect.united(
      to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()))));
  if (path_edited_callback_) {
    path_edited_callback_();
  }
}

void CanvasWidget::arm_path_edit_undo(const QString& label) {
  if (!path_edit_undo_armed_) {
    if (before_edit_callback_) {
      before_edit_callback_(label);
    }
    path_edit_undo_armed_ = true;
  }
}

void CanvasWidget::apply_path_edit(VectorPath path, const QString& label,
                                   const std::vector<int>& touched_groups, const std::map<int, int>& group_copies) {
  if (document_ == nullptr) {
    return;
  }
  arm_path_edit_undo(label);
  replace_path_edit_target(std::move(path), touched_groups, group_copies);
}

namespace {

// The reach of the path overlay in document space: anchors plus the direction
// handles and their knobs, which the layer's own bounds do not cover (a handle
// pulled above a shape). Empty for a path with no anchors.
QRectF path_control_bounds(const VectorPath& path) {
  bool any = false;
  double left = 0.0;
  double top = 0.0;
  double right = 0.0;
  double bottom = 0.0;
  const auto include = [&](double x, double y) {
    if (!any) {
      left = right = x;
      top = bottom = y;
      any = true;
      return;
    }
    left = std::min(left, x);
    right = std::max(right, x);
    top = std::min(top, y);
    bottom = std::max(bottom, y);
  };
  for (const auto& subpath : path.subpaths) {
    for (const auto& anchor : subpath.anchors) {
      include(anchor.anchor_x, anchor.anchor_y);
      include(anchor.in_x, anchor.in_y);
      include(anchor.out_x, anchor.out_y);
    }
  }
  return any ? QRectF(QPointF(left, top), QPointF(right, bottom)) : QRectF();
}

// Where the filled area of an edited path can change. As the path moves from its
// old to its new control points every boundary point travels within the hull of
// the matching old and new piece of its segment, so thin boxes along each changed
// segment (de Casteljau pieces, old and new controls) cover the change; a dragged
// anchor's two segments sweep a band, not the shape. Structural edits (a subpath,
// anchor, closing or combine change) answer with `whole`, both paths' bounds.
std::vector<QRect> changed_path_boxes(const VectorPath* old_path, const VectorPath& new_path, const QRectF& whole) {
  const std::vector<QRect> everything{whole.toAlignedRect().adjusted(-2, -2, 2, 2)};
  if (old_path == nullptr || old_path->subpaths.size() != new_path.subpaths.size()) {
    return everything;
  }
  struct Point {
    double x;
    double y;
  };
  const auto lerp = [](Point a, Point b, double t) { return Point{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; };
  // The control points of the piece [t0, t1] of a cubic.
  const auto piece = [&lerp](const std::array<Point, 4>& c, double t0, double t1) {
    const auto split_right = [&lerp](const std::array<Point, 4>& q, double t) {
      const auto ab = lerp(q[0], q[1], t);
      const auto bc = lerp(q[1], q[2], t);
      const auto cd = lerp(q[2], q[3], t);
      const auto abc = lerp(ab, bc, t);
      const auto bcd = lerp(bc, cd, t);
      return std::array<Point, 4>{lerp(abc, bcd, t), bcd, cd, q[3]};
    };
    const auto split_left = [&lerp](const std::array<Point, 4>& q, double t) {
      const auto ab = lerp(q[0], q[1], t);
      const auto bc = lerp(q[1], q[2], t);
      const auto cd = lerp(q[2], q[3], t);
      const auto abc = lerp(ab, bc, t);
      const auto bcd = lerp(bc, cd, t);
      return std::array<Point, 4>{q[0], ab, abc, lerp(abc, bcd, t)};
    };
    const auto right = split_right(c, t0);
    return t0 >= 1.0 ? right : split_left(right, (t1 - t0) / (1.0 - t0));
  };
  const auto controls = [](const PathSubpath& subpath, std::size_t from) {
    const auto& a = subpath.anchors[from];
    const auto& b = subpath.anchors[(from + 1) % subpath.anchors.size()];
    return std::array<Point, 4>{Point{a.anchor_x, a.anchor_y}, Point{a.out_x, a.out_y}, Point{b.in_x, b.in_y},
                                Point{b.anchor_x, b.anchor_y}};
  };
  constexpr int kPieces = 24;
  std::vector<QRect> boxes;
  for (std::size_t s = 0; s < new_path.subpaths.size(); ++s) {
    const auto& before = old_path->subpaths[s];
    const auto& after = new_path.subpaths[s];
    if (before.anchors.size() != after.anchors.size() || before.closed != after.closed || before.op != after.op ||
        before.shape_group != after.shape_group) {
      return everything;
    }
    const auto count = after.anchors.size();
    if (count < 2) {
      if (count == 1 && !(before.anchors[0] == after.anchors[0])) {
        return everything;
      }
      continue;
    }
    // Segment i runs from anchor i to i + 1; an open subpath has no closing one. An
    // open path still fills its implied chord, so its end anchors also move the
    // chord: that edit takes the whole box.
    const auto segments = after.closed ? count : count - 1;
    std::vector<bool> changed(segments, false);
    for (std::size_t a = 0; a < count; ++a) {
      if (before.anchors[a] == after.anchors[a]) {
        continue;
      }
      if (!after.closed && (a == 0 || a + 1 == count)) {
        return everything;
      }
      if (a < segments) {
        changed[a] = true;
      }
      if (after.closed) {
        changed[(a + count - 1) % count] = true;
      } else if (a > 0) {
        changed[a - 1] = true;
      }
    }
    for (std::size_t i = 0; i < segments; ++i) {
      if (!changed[i]) {
        continue;
      }
      const auto old_controls = controls(before, i);
      const auto new_controls = controls(after, i);
      for (int k = 0; k < kPieces; ++k) {
        const auto t0 = static_cast<double>(k) / kPieces;
        const auto t1 = static_cast<double>(k + 1) / kPieces;
        double left = 1e300;
        double top = 1e300;
        double right = -1e300;
        double bottom = -1e300;
        for (const auto* source : {&old_controls, &new_controls}) {
          for (const auto& point : piece(*source, t0, t1)) {
            left = std::min(left, point.x);
            top = std::min(top, point.y);
            right = std::max(right, point.x);
            bottom = std::max(bottom, point.y);
          }
        }
        boxes.push_back(QRectF(QPointF(left, top), QPointF(right, bottom)).toAlignedRect().adjusted(-2, -2, 2, 2));
      }
    }
  }
  return boxes;
}

}  // namespace

void CanvasWidget::finish_path_drag_rasters() {
  if (path_drag_raster_lag_.empty()) {
    return;
  }
  const auto pending = std::exchange(path_drag_raster_lag_, {});
  if (document_ == nullptr) {
    return;
  }
  const auto canvas = Rect::from_size(document_->width(), document_->height());
  QRegion dirty;
  for (const auto& entry : pending) {
    auto* layer = document_->find_layer(entry.first);
    if (layer == nullptr || std::as_const(*layer).vector_shape() == nullptr) {
      continue;
    }
    dirty += to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()));
    ++render_cache_diagnostics_.path_drag_rerasters;
    update_vector_shape_raster(*layer, canvas, &document_->metadata().patterns);
    dirty += to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()));
  }
  if (!dirty.isEmpty()) {
    document_changed_effect_bounds(dirty);
  }
}

bool CanvasWidget::draft_path_drag_effects(Layer& layer) {
  if (document_ == nullptr ||
      std::find(path_drag_effects_hidden_layers_.begin(), path_drag_effects_hidden_layers_.end(), layer.id()) !=
          path_drag_effects_hidden_layers_.end()) {
    return false;
  }
  const auto& style = std::as_const(layer).layer_style();
  if (!style.effects_visible || style.empty() ||
      !layer_style_preview_is_expensive(std::as_const(layer),
                                        Rect::from_size(document_->width(), document_->height()))) {
    return false;
  }
  const auto full = to_qrect(layer_bounds_with_effects(std::as_const(layer), std::as_const(layer).bounds()));
  layer.layer_style().effects_visible = false;
  path_drag_effects_hidden_layers_.push_back(layer.id());
  document_changed_effect_bounds(full);
  return true;
}

void CanvasWidget::restore_path_drag_effects() {
  if (path_drag_effects_hidden_layers_.empty()) {
    return;
  }
  const auto hidden = std::exchange(path_drag_effects_hidden_layers_, {});
  if (document_ == nullptr) {
    return;
  }
  QRegion shown;
  for (const auto id : hidden) {
    auto* layer = document_->find_layer(id);
    if (layer == nullptr || std::as_const(*layer).layer_style().effects_visible) {
      continue;
    }
    layer->layer_style().effects_visible = true;
    shown += to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()));
  }
  if (!shown.isEmpty()) {
    document_changed_effect_bounds(shown);
  }
}

void CanvasWidget::replace_path_edit_target(VectorPath path, const std::vector<int>& touched_groups,
                                            const std::map<int, int>& group_copies) {
  if (document_ == nullptr) {
    return;
  }
  // Every branch below repaints the layer's bounds, but a live anchor or handle
  // drag also moves the overlay, whose knobs reach past those bounds: without
  // this the old knobs stayed on screen as a trail (GitHub issue 105). Old and
  // new control bounds are joined and repainted whatever branch returns.
  QRectF overlay = path_control_bounds(path);
  if (const auto* current = path_edit_target_path(); current != nullptr) {
    overlay = overlay.united(path_control_bounds(*current));
  }
  const auto repaint_overlay = qScopeGuard([this, overlay] {
    if (!overlay.isEmpty()) {
      constexpr int kPad = static_cast<int>(kGlyphReach) + 2;  // glyphs plus antialiasing slack
      update(widget_rect_for_document_rect(overlay).toAlignedRect().adjusted(-kPad, -kPad, kPad, kPad));
    }
  });
  if (layer_edit_target_ == LayerEditTarget::VectorMask) {
    if (auto* layer = vector_mask_target_layer(); layer != nullptr) {
      // Runs on EVERY anchor-drag mouse move (#447 follow-up): coverage changes only
      // inside the old and new paths' control hulls, so only that rect re-rasterizes
      // and only it, grown by the layer's effect reach, recomposites. The layer's
      // whole effect rect (often the canvas) made every move a full recomposite.
      const auto canvas = Rect::from_size(document_->width(), document_->height());
      if (path_drag_mode_ != PathEditDrag::None && path_drag_mode_ != PathEditDrag::Marquee) {
        // Draft effects for the drag: a canvas-sized layer's Bevel or shadows rebuild
        // their masks over the whole layer each move (about a second at 2000x3000).
        // The undo snapshot was taken before this, so history never sees it.
        static_cast<void>(draft_path_drag_effects(*layer));
      }
      auto boxes = changed_path_boxes(path_edit_target_path(), path, overlay);
      // A band of many small boxes decomposes into more rects than a partial refresh
      // takes (kMaxDirtyRegionRects); join neighbouring pieces until it fits.
      const auto padding = layer_effect_padding(std::as_const(*layer));
      const auto region_rects = [&boxes, padding] {
        QRegion region;
        for (const auto& box : boxes) {
          region += box.adjusted(-padding, -padding, padding, padding);
        }
        return region.rectCount();
      };
      while (boxes.size() > 1 && region_rects() > 32) {
        std::vector<QRect> joined;
        joined.reserve((boxes.size() + 1) / 2);
        for (std::size_t i = 0; i < boxes.size(); i += 2) {
          joined.push_back(i + 1 < boxes.size() ? boxes[i].united(boxes[i + 1]) : boxes[i]);
        }
        boxes = std::move(joined);
      }
      std::vector<Rect> dirty;
      dirty.reserve(boxes.size());
      for (const auto& box : boxes) {
        dirty.push_back(Rect{box.x(), box.y(), box.width(), box.height()});
      }
      auto mask = *std::as_const(*layer).vector_mask();
      const bool feathered = mask.feather > 0.05;
      mask.path = std::move(path);
      layer->set_vector_mask(std::move(mask));
      mark_layer_vector_block_dirty(*layer);
      if (feathered || overlay.isEmpty()) {
        const auto old_effect_rect = to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()));
        update_vector_mask_raster(*layer, canvas);
        document_changed_effect_bounds(old_effect_rect.united(
            to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()))));
      } else {
        update_vector_mask_raster_region(*layer, canvas, dirty);
        QRegion repaint;
        for (const auto& rect : dirty) {
          repaint += to_qrect(layer_bounds_with_effects(std::as_const(*layer), rect));
        }
        if (!repaint.isEmpty()) {
          document_changed_effect_bounds(repaint);
        }
      }
      if (path_edited_callback_) {
        path_edited_callback_();
      }
    }
    return;
  }
  if (active_document_path_.has_value()) {
    if (auto* target = document_->find_path(*active_document_path_); target != nullptr) {
      target->set_path(std::move(path));
      update();
      if (path_edited_callback_) {
        path_edited_callback_();
      }
    }
    return;
  }
  if (text_area_edit_target_path()) {
    auto* layer = document_->find_layer(*document_->active_layer_id());
    const bool on_path = layer != nullptr && text_path_for_layer(std::as_const(*layer)).has_value();
    const auto valid_contour = [on_path](const VectorPath& contour) {
      return on_path ? valid_text_path(contour) : valid_text_area(contour);
    };
    if (!layer || !valid_contour(path) || !vector_lock_reason(std::as_const(*layer)).empty()) return;
    const auto affine = text_area_transform(std::as_const(*layer));
    bool invertible = false;
    const auto inverse = QTransform(affine[0], affine[1], affine[2], affine[3], affine[4], affine[5]).inverted(&invertible);
    if (!invertible) return;
    transform_vector_path(path, {inverse.m11(), inverse.m12(), inverse.m21(), inverse.m22(), inverse.dx(), inverse.dy()});
    if (!valid_contour(path)) return;
    const auto original = *layer;
    const auto old_rect = to_qrect(layer_bounds_with_effects(std::as_const(*layer), layer->bounds()));
    if (on_path) {
      // The range is in segment units, so it stays where it was on the reshaped contour.
      const auto range = text_path_range_for_layer(std::as_const(*layer), path);
      layer->metadata()[kLayerMetadataTextPath] = serialize_vector_path(path);
      layer->metadata()[kLayerMetadataTextPathRange] = serialize_text_path_range(range);
    } else {
      layer->metadata()[kLayerMetadataTextArea] = serialize_vector_path(path);
    }
    layer->metadata()[kLayerMetadataTextRasterStatus] = "patchy_raster";
    layer->metadata()[kLayerMetadataTextLayoutMode] = kTextLayoutModePhotoshop;
    const auto bounds = path.bounds();
    layer->metadata()[kLayerMetadataTextBoxWidth] = std::to_string(std::max(16, static_cast<int>(std::ceil(bounds->right))));
    layer->metadata()[kLayerMetadataTextBoxHeight] = std::to_string(std::max(16, static_cast<int>(std::ceil(bounds->bottom))));
    if (!rerender_text_layer_through_stored_transform(*layer)) { *layer = original; return; }
    document_changed_effect_bounds(old_rect.united(to_qrect(layer_bounds_with_effects(std::as_const(*layer), layer->bounds()))));
    if (path_edited_callback_) path_edited_callback_();
    return;
  }
  if (auto* layer = path_edit_target_layer(); layer != nullptr) {
    write_shape_layer_path(*layer, std::move(path), touched_groups, group_copies, path_drag_whole_translation_);
  } else if (auto* work = document_->work_path(); work != nullptr) {
    work->set_path(std::move(path));
    update();
    if (path_edited_callback_) {
      path_edited_callback_();
    }
  }
}

void CanvasWidget::write_shape_layer_path(Layer& layer, VectorPath path,
                                          const std::vector<int>& touched_groups,
                                          const std::map<int, int>& group_copies,
                                          std::optional<QPointF> whole_path_translation) {
  const auto old_effect_rect =
      to_qrect(layer_bounds_with_effects(std::as_const(layer), std::as_const(layer).bounds()));
  auto content = *std::as_const(layer).vector_shape();
  content.path = std::move(path);
  keep_or_drop_live_shapes_after_path_edit(content, touched_groups);
  // A merged shape paints only the groups its parts list (GitHub issue 312).
  copy_vector_part_groups(content, group_copies);
  // Paint anchored to the canvas (a pattern's phase, a gradient not aligned with the
  // layer) does not travel with the shape, so a shifted raster would preview it wrong.
  const auto paint_travels = [](const VectorFill& fill) {
    return fill.kind != VectorFillKind::Pattern &&
           (fill.kind != VectorFillKind::Gradient || fill.gradient.align_with_layer);
  };
  if (whole_path_translation.has_value() && group_copies.empty() && !std::as_const(layer).pixels().empty() &&
      paint_travels(content.fill) && (!content.stroke.enabled || paint_travels(content.stroke.content))) {
    // A Path Select drag of every shape on the layer (GitHub #678): the raster moves by
    // whole pixels like a Move-tool drag and keeps its content-keyed caches (style masks,
    // alpha bounds), so a move costs a recomposite of the old and new rects only. The
    // fractional remainder, and anything the canvas clipped off the raster, catch up in
    // finish_path_drag_rasters' single re-bake at release.
    auto& lag = path_drag_raster_lag_[layer.id()];
    lag.translation += *whole_path_translation;
    const QPoint target(static_cast<int>(std::lround(lag.translation.x())),
                        static_cast<int>(std::lround(lag.translation.y())));
    const auto shift = target - lag.applied;
    lag.applied = target;
    layer.set_vector_shape_translated(std::move(content));
    mark_layer_vector_block_dirty(layer);
    if (!shift.isNull()) {
      auto bounds = std::as_const(layer).bounds();
      bounds.x += shift.x();
      bounds.y += shift.y();
      layer.set_bounds(bounds);
    }
  } else {
    if (path_drag_mode_ != PathEditDrag::None && path_drag_mode_ != PathEditDrag::Marquee) {
      // A point or handle drag re-bakes the shape on every move, and each bake gives the
      // layer's effects new masks over the whole layer: with five effects on a 1500 px
      // shape that was 220 of a move's 260 ms on 32 threads. They are drafted (hidden)
      // until release, like a vector mask drag's. The whole-shape drag above keeps them:
      // its shifted raster keeps their masks.
      static_cast<void>(draft_path_drag_effects(layer));
    }
    path_drag_raster_lag_.erase(layer.id());
    layer.set_vector_shape(std::move(content));
    layer.metadata()[kLayerMetadataVectorRasterStatus] = kVectorRasterStatusPatchy;
    mark_layer_vector_block_dirty(layer);
    ++render_cache_diagnostics_.path_drag_rerasters;
    update_vector_shape_raster(layer, Rect::from_size(document_->width(), document_->height()),
                               &document_->metadata().patterns);
  }
  // Bounded: this runs on EVERY anchor-drag mouse move; the full-canvas
  // recomposite it replaced was the drag's dominant cost (the re-bake can
  // move the layer's bounds, hence the old/new union).
  const QRegion changed = QRegion(old_effect_rect).united(
      to_qrect(layer_bounds_with_effects(std::as_const(layer), std::as_const(layer).bounds())));
  if (path_edit_drag_moves_points()) {
    document_changed_drag_region(changed);
  } else {
    document_changed_effect_bounds(changed);
  }
  if (path_edited_callback_) {
    path_edited_callback_();
  }
}

const Layer* CanvasWidget::extra_edit_shape_layer(LayerId id) const {
  if (document_ == nullptr) {
    return nullptr;
  }
  const auto* layer = std::as_const(*document_).find_layer(id);
  if (layer == nullptr || !layer_is_vector_shape(*layer) || layer->vector_shape() == nullptr ||
      !vector_lock_reason(*layer).empty()) {
    return nullptr;
  }
  const auto& layers = std::as_const(*document_).layers();
  if (patchy::layer_effectively_locks_image_pixels(layers, id) ||
      patchy::layer_is_effectively_locked(layers, id)) {
    return nullptr;
  }
  if (&layer->vector_shape()->path == path_edit_target_path()) {
    return nullptr;  // the primary target edits through apply_path_edit
  }
  return layer;
}

void CanvasWidget::prune_extra_path_selection() {
  bool changed = false;
  for (auto it = extra_selected_anchors_.begin(); it != extra_selected_anchors_.end();) {
    const auto* layer = extra_edit_shape_layer(it->first);
    if (layer == nullptr) {
      it = extra_selected_anchors_.erase(it);
      changed = true;
      continue;
    }
    const auto& path = layer->vector_shape()->path;
    const auto erased = std::erase_if(it->second, [&path](const std::pair<int, int>& key) {
      return key.first < 0 || key.first >= static_cast<int>(path.subpaths.size()) ||
             key.second < 0 ||
             key.second >= static_cast<int>(
                 path.subpaths[static_cast<std::size_t>(key.first)].anchors.size());
    });
    changed = changed || erased > 0;
    if (it->second.empty()) {
      it = extra_selected_anchors_.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }
  if (changed) {
    notify_path_selection_changed();
  }
}

QPointF CanvasWidget::path_point_to_screen(double x, double y) const {
  if (!view_axis_aligned()) {
    return widget_position_f(QPointF(x, y));
  }
  const auto origin = widget_position_for_document_point(QPoint(0, 0));
  return QPointF(origin.x() + x * zoom_, origin.y() + y * zoom_);
}

QTransform CanvasWidget::layer_preview_transform(LayerId id) const {
  if (moving_layer_ && !move_preview_delta_.isNull()) {
    for (const auto& moving : moving_layers_) {
      if (moving.id == id) {
        return QTransform::fromTranslate(move_preview_delta_.x(), move_preview_delta_.y());
      }
    }
  }
  if (transforming_layer_) {
    if (transform_layer_id_.has_value() && *transform_layer_id_ == id) {
      return free_transform_preview_delta();
    }
    for (const auto& target : transform_targets_) {
      if (target.id == id) {
        return free_transform_preview_delta();
      }
    }
  }
  return {};
}

QRectF CanvasWidget::path_overlay_preview_document_rect() const {
  if ((!moving_layer_ && !transforming_layer_) || path_transform_active_ ||
      !target_path_visible_ || !extra_shown(ViewExtra::TargetPath) || pen_session_active_ ||
      document_ == nullptr) {
    return {};
  }
  const bool editing = path_edit_tool_active();
  if (!target_path_outline_tool_allows()) {
    return {};
  }
  QRectF dirty;
  const auto add_layer = [this, &dirty](const Layer& layer, const VectorPath& path) {
    const auto transform = layer_preview_transform(layer.id());
    if (transform.isIdentity()) {
      return;
    }
    const auto bounds = path.bounds();
    if (!bounds.has_value()) {
      return;
    }
    const QRectF rect(QPointF(bounds->left, bounds->top), QPointF(bounds->right, bounds->bottom));
    // Anchor squares and handle knobs extend a few widget pixels past the path.
    const auto pad = kGlyphReach / std::max(zoom_, 1e-6);
    dirty = dirty.united(rect.adjusted(-pad, -pad, pad, pad))
                .united(transform.mapRect(rect).adjusted(-pad, -pad, pad, pad));
  };
  if (layer_edit_target_ == LayerEditTarget::VectorMask) {
    if (const auto* layer = vector_mask_target_layer(); layer != nullptr) {
      add_layer(*layer, layer->vector_mask()->path);
    }
  } else if (!active_document_path_.has_value()) {
    if (const auto* layer = path_edit_target_layer(); layer != nullptr) {
      add_layer(*layer, layer->vector_shape()->path);
    }
  }
  if (editing) {
    for (const auto id : panel_selected_layer_ids_) {
      const auto* layer = std::as_const(*document_).find_layer(id);
      if (layer != nullptr && layer->vector_shape() != nullptr) {
        add_layer(*layer, layer->vector_shape()->path);
      }
    }
  }
  return dirty;
}

std::pair<int, int> CanvasWidget::path_anchor_at(QPointF widget_point) const {
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return {-1, -1};
  }
  return anchor_hit_in(*path, widget_point);
}

std::pair<int, int> CanvasWidget::anchor_hit_in(const VectorPath& path, QPointF widget_point) const {
  const PathScreenMap to_screen{view_axis_aligned(), QPointF(widget_position_for_document_point(QPoint(0, 0))), zoom_,
                                view_transform()};
  const auto document_point = document_position_f(widget_point);
  const double reach = document_hit_reach(kPathHitRadiusPx, zoom_);
  const bool reject_far = g_path_hit_box_rejection.load(std::memory_order_relaxed);
  for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
    const auto& anchors = path.subpaths[static_cast<std::size_t>(s)].anchors;
    for (int a = 0; a < static_cast<int>(anchors.size()); ++a) {
      const auto& anchor = anchors[static_cast<std::size_t>(a)];
      if (reject_far && (std::abs(anchor.anchor_x - document_point.x()) > reach ||
                         std::abs(anchor.anchor_y - document_point.y()) > reach)) {
        continue;  // farther than the hit radius on one axis already
      }
      const auto screen = to_screen(anchor.anchor_x, anchor.anchor_y);
      if (std::hypot(screen.x() - widget_point.x(), screen.y() - widget_point.y()) <=
          kPathHitRadiusPx) {
        return {s, a};
      }
    }
  }
  return {-1, -1};
}

int CanvasWidget::path_handle_at(QPointF widget_point, std::pair<int, int>& anchor) const {
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return 0;
  }
  // Handles are only visible (and grabbable) on selected anchors.
  for (const auto& key : path_selected_anchors_) {
    const auto s = static_cast<std::size_t>(key.first);
    const auto a = static_cast<std::size_t>(key.second);
    if (s >= path->subpaths.size() || a >= path->subpaths[s].anchors.size()) {
      continue;
    }
    const auto& anchor_data = path->subpaths[s].anchors[a];
    // A collapsed handle (corner anchors keep in == out == anchor) sits on the
    // anchor square; it is not grabbable there - the anchor drag wins.
    const auto anchor_screen = path_point_to_screen(anchor_data.anchor_x, anchor_data.anchor_y);
    const auto grabbable = [&](QPointF handle_screen) {
      const auto to_handle = std::hypot(handle_screen.x() - widget_point.x(), handle_screen.y() - widget_point.y());
      const auto to_anchor = std::hypot(anchor_screen.x() - widget_point.x(), anchor_screen.y() - widget_point.y());
      return std::hypot(handle_screen.x() - anchor_screen.x(),
                        handle_screen.y() - anchor_screen.y()) > 0.5 &&
             to_handle <= kHandleHitRadiusPx && (to_handle < to_anchor || to_anchor > kPathHitRadiusPx);
    };
    if (grabbable(path_point_to_screen(anchor_data.in_x, anchor_data.in_y))) {
      anchor = key;
      return -1;
    }
    if (grabbable(path_point_to_screen(anchor_data.out_x, anchor_data.out_y))) {
      anchor = key;
      return 1;
    }
  }
  return 0;
}

bool CanvasWidget::path_segment_at(QPointF widget_point, std::pair<int, int>& segment,
                                   double& segment_t) const {
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return false;
  }
  return segment_hit_in(*path, widget_point, segment, segment_t);
}

bool CanvasWidget::segment_hit_in(const VectorPath& path, QPointF widget_point,
                                  std::pair<int, int>& segment, double& segment_t) const {
  double best_distance = kPathHitRadiusPx;
  bool found = false;
  const PathScreenMap to_screen{view_axis_aligned(), QPointF(widget_position_for_document_point(QPoint(0, 0))), zoom_,
                                view_transform()};
  const auto document_point = document_position_f(widget_point);
  const double reach = document_hit_reach(kPathHitRadiusPx, zoom_);
  for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
    const auto& subpath = path.subpaths[static_cast<std::size_t>(s)];
    const auto anchor_count = static_cast<int>(subpath.anchors.size());
    if (anchor_count < 2) {
      continue;
    }
    const auto segment_count = subpath.closed ? anchor_count : anchor_count - 1;
    for (int i = 0; i < segment_count; ++i) {
      const auto& a = subpath.anchors[static_cast<std::size_t>(i)];
      const auto& b = subpath.anchors[static_cast<std::size_t>((i + 1) % anchor_count)];
      // Every sample lies in the box of the segment's four control points: one the pointer
      // is not near has no sample within the hit radius.
      ControlBox box;
      box.include(a.anchor_x, a.anchor_y);
      box.include(a.out_x, a.out_y);
      box.include(b.in_x, b.in_y);
      box.include(b.anchor_x, b.anchor_y);
      if (!box.reaches(document_point, reach)) {
        continue;
      }
      g_path_hit_segments_sampled.fetch_add(1, std::memory_order_relaxed);
      // Sample the cubic in screen space; 24 steps is plenty at hit precision.
      QPointF previous = to_screen(a.anchor_x, a.anchor_y);
      for (int step = 1; step <= 24; ++step) {
        const double t = static_cast<double>(step) / 24.0;
        const double u = 1.0 - t;
        const double x = u * u * u * a.anchor_x + 3 * u * u * t * a.out_x + 3 * u * t * t * b.in_x +
                         t * t * t * b.anchor_x;
        const double y = u * u * u * a.anchor_y + 3 * u * u * t * a.out_y + 3 * u * t * t * b.in_y +
                         t * t * t * b.anchor_y;
        const auto current = to_screen(x, y);
        // Distance from the click to this sample segment's midpoint suffices
        // at this sampling density.
        const auto mid = (previous + current) / 2.0;
        const auto distance = std::hypot(mid.x() - widget_point.x(), mid.y() - widget_point.y());
        if (distance < best_distance) {
          best_distance = distance;
          segment = {s, i};
          segment_t = t - 0.5 / 24.0;
          found = true;
        }
        previous = current;
      }
    }
  }
  return found;
}

bool CanvasWidget::handle_path_edit_press(QMouseEvent* event, QPointF document_point) {
  if ((tool_ == CanvasTool::PathSelect || tool_ == CanvasTool::DirectSelect) &&
      event->button() == Qt::LeftButton && !path_transform_active_) {
    // Ctrl at the press swaps the arrows for the whole gesture.
    set_arrow_swap((event->modifiers() & Qt::ControlModifier) != 0);
  }
  const auto edit_tool = path_edit_tool();
  if ((edit_tool != CanvasTool::PathSelect && edit_tool != CanvasTool::DirectSelect) ||
      event->button() != Qt::LeftButton) {
    return false;
  }
  if (edit_locked_) {
    show_edit_locked_message();
    return true;
  }
  if (path_transform_active_) {
    return handle_path_transform_press(document_point, QPointF(event->position()), event->modifiers());
  }
  drop_point_selection_if_target_changed();
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    // No target (a pixel layer is active, as after deleting the last shape of a
    // shape layer): a shape layer under the pointer still takes the press
    // (GitHub issue 315).
    if (!path_press_repicked_) {
      if (const auto pick = path_pick_at(QPointF(event->position())); retarget_path_pick(pick)) {
        clear_path_edit_selection();
        path_press_repicked_ = true;
        const auto reset = qScopeGuard([this] { path_press_repicked_ = false; });
        return handle_path_edit_press(event, document_point);
      }
    }
    report_status_error(tr("Select a shape layer or draw a path first"));
    return true;
  }
  // The selection follows the tool that presses (the Ctrl swap included): Path
  // Select's whole shapes do not carry into a Direct Select press, and Direct
  // Select's points become their whole shapes under Path Select.
  if (!path_selected_anchors_.empty() || !extra_selected_anchors_.empty()) {
    if (edit_tool == CanvasTool::DirectSelect && path_selection_by_path_select_) {
      path_selected_anchors_.clear();
      extra_selected_anchors_.clear();
      notify_path_selection_changed();
    } else if (edit_tool == CanvasTool::PathSelect && !path_selection_by_path_select_) {
      expand_path_selection_to_groups();
    }
  }
  path_selection_by_path_select_ = edit_tool == CanvasTool::PathSelect;
  const bool alt = (event->modifiers() & Qt::AltModifier) != 0;
  path_drag_break_pair_ = false;
  path_drag_duplicate_pending_ = false;
  path_edit_undo_armed_ = false;
  path_edit_changed_ = false;
  path_drag_last_document_ = document_point;
  path_drag_origin_document_ = document_point;
  path_drag_raw_document_ = document_point;
  path_drag_applied_delta_ = QPointF(0.0, 0.0);
  path_drag_snap_sources_ready_ = false;
  path_drag_snap_armed_ = false;
  path_weld_target_.reset();
  path_segment_click_.reset();
  const auto selection_before = path_selected_anchors_;
  const auto extras_before = extra_selected_anchors_;
  const auto notify_if_changed = [&] {
    if (path_selected_anchors_ != selection_before || extra_selected_anchors_ != extras_before) {
      notify_path_selection_changed();
    }
  };

  const auto widget_point = QPointF(event->position());
  // Handle knobs are Direct Select's (Path Select moves whole shapes and draws
  // none; GitHub issue 248 tool roles).
  if (edit_tool == CanvasTool::DirectSelect) {
    std::pair<int, int> handle_anchor{-1, -1};
    if (const auto side = path_handle_at(widget_point, handle_anchor); side != 0) {
      path_drag_mode_ = side < 0 ? PathEditDrag::HandleIn : PathEditDrag::HandleOut;
      path_drag_anchor_ = handle_anchor;
      path_drag_break_pair_ = alt;  // Alt-drag breaks a smooth pair
      update();
      return true;
    }
    // Alt+click on a point or segment selects its whole subpath.
    if (alt) {
      int subpath_index = path_anchor_at(widget_point).first;
      if (subpath_index < 0) {
        std::pair<int, int> segment{-1, -1};
        double segment_t = 0.0;
        if (path_segment_at(widget_point, segment, segment_t)) {
          subpath_index = segment.first;
        }
      }
      if (subpath_index >= 0) {
        if ((event->modifiers() & Qt::ShiftModifier) == 0) {
          path_selected_anchors_.clear();
          extra_selected_anchors_.clear();
        }
        const auto anchor_count =
            static_cast<int>(path->subpaths[static_cast<std::size_t>(subpath_index)].anchors.size());
        for (int a = 0; a < anchor_count; ++a) {
          path_selected_anchors_.insert({subpath_index, a});
        }
        path_drag_mode_ = PathEditDrag::Anchors;
        path_drag_anchor_ = {subpath_index, 0};
        notify_if_changed();
        update();
        return true;
      }
    }
  }
  if (const auto anchor = path_anchor_at(widget_point); anchor.first >= 0) {
    const bool additive = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (edit_tool == CanvasTool::PathSelect) {
      // Whole shape-group selection.
      if (!path_select_press_group(*path, path->subpaths[static_cast<std::size_t>(anchor.first)].shape_group,
                                   additive)) {
        path_drag_mode_ = PathEditDrag::None;  // Shift deselected it
        notify_if_changed();
        update();
        return true;
      }
      path_drag_duplicate_pending_ = alt;  // Alt-drag duplicates
    } else {
      if (additive) {
        if (path_selected_anchors_.contains(anchor)) {
          path_selected_anchors_.erase(anchor);
        } else {
          path_selected_anchors_.insert(anchor);
        }
      } else if (!path_selected_anchors_.contains(anchor)) {
        path_selected_anchors_ = {anchor};
        extra_selected_anchors_.clear();
      }
    }
    path_drag_mode_ = PathEditDrag::Anchors;
    path_drag_anchor_ = anchor;
    notify_if_changed();
    update();
    return true;
  }
  // Anchors of the other panel-selected shape layers hit-test too (cross-layer
  // Direct Select); their keys live in extra_selected_anchors_ per layer.
  if (edit_tool == CanvasTool::DirectSelect) {
    for (const auto id : panel_selected_layer_ids_) {
      const auto* extra_layer = extra_edit_shape_layer(id);
      if (extra_layer == nullptr) {
        continue;
      }
      const auto hit = anchor_hit_in(extra_layer->vector_shape()->path, widget_point);
      if (hit.first < 0) {
        continue;
      }
      auto& keys = extra_selected_anchors_[id];
      if ((event->modifiers() & Qt::ShiftModifier) != 0) {
        if (keys.contains(hit)) {
          keys.erase(hit);
          if (keys.empty()) {
            extra_selected_anchors_.erase(id);
          }
        } else {
          keys.insert(hit);
        }
      } else if (!keys.contains(hit)) {
        path_selected_anchors_.clear();
        extra_selected_anchors_.clear();
        extra_selected_anchors_[id] = {hit};
      }
      path_drag_mode_ = PathEditDrag::Anchors;
      path_drag_anchor_ = {-1, -1};
      notify_if_changed();
      update();
      return true;
    }
  }
  std::pair<int, int> segment{-1, -1};
  double segment_t = 0.0;
  if (path_segment_at(widget_point, segment, segment_t)) {
    const auto& subpath = path->subpaths[static_cast<std::size_t>(segment.first)];
    const auto anchor_count = static_cast<int>(subpath.anchors.size());
    if (edit_tool == CanvasTool::PathSelect) {
      if (!path_select_press_group(*path, subpath.shape_group, (event->modifiers() & Qt::ShiftModifier) != 0)) {
        path_drag_mode_ = PathEditDrag::None;  // Shift deselected it
        notify_if_changed();
        update();
        return true;
      }
      path_drag_duplicate_pending_ = alt;  // Alt-drag duplicates
    } else {
      // A segment whose ends are already selected drags the whole selection
      // (a marquee followed by a drag on any of its lines); Shift adds the
      // segment to it; otherwise the segment becomes the selection.
      const std::pair<int, int> start{segment.first, segment.second};
      const std::pair<int, int> end{segment.first, (segment.second + 1) % anchor_count};
      if ((event->modifiers() & Qt::ShiftModifier) != 0) {
        path_selected_anchors_.insert(start);
        path_selected_anchors_.insert(end);
      } else {
        if (!path_selected_anchors_.contains(start) || !path_selected_anchors_.contains(end)) {
          path_selected_anchors_ = {start, end};
          extra_selected_anchors_.clear();
        }
        // A plain click (no drag) adds a point here on release (GitHub #555).
        if (direct_select_click_adds_point()) {
          PenHoverHit add;
          add.action = PenHoverAction::Add;
          add.segment = segment;
          add.segment_t = nearest_segment_t(subpath.anchors[static_cast<std::size_t>(segment.second)],
                                            subpath.anchors[static_cast<std::size_t>((segment.second + 1) % anchor_count)],
                                            segment_t, document_position_f(widget_point));
          path_segment_click_ = add;
          path_segment_click_press_ = widget_point;
        }
      }
    }
    path_drag_mode_ = PathEditDrag::Anchors;
    path_drag_anchor_ = segment;
    notify_if_changed();
    update();
    return true;
  }
  // Segments of the other panel-selected shape layers select their two ends.
  if (edit_tool == CanvasTool::DirectSelect) {
    for (const auto id : panel_selected_layer_ids_) {
      const auto* extra_layer = extra_edit_shape_layer(id);
      if (extra_layer == nullptr) {
        continue;
      }
      const auto& extra_path = extra_layer->vector_shape()->path;
      std::pair<int, int> extra_segment{-1, -1};
      double extra_t = 0.0;
      if (!segment_hit_in(extra_path, widget_point, extra_segment, extra_t)) {
        continue;
      }
      const auto anchor_count = static_cast<int>(
          extra_path.subpaths[static_cast<std::size_t>(extra_segment.first)].anchors.size());
      const std::pair<int, int> start{extra_segment.first, extra_segment.second};
      const std::pair<int, int> end{extra_segment.first,
                                    (extra_segment.second + 1) % anchor_count};
      auto& keys = extra_selected_anchors_[id];
      if ((event->modifiers() & Qt::ShiftModifier) != 0) {
        keys.insert(start);
        keys.insert(end);
      } else if (!keys.contains(start) || !keys.contains(end)) {
        path_selected_anchors_.clear();
        extra_selected_anchors_.clear();
        extra_selected_anchors_[id] = {start, end};
      }
      path_drag_mode_ = PathEditDrag::Anchors;
      path_drag_anchor_ = {-1, -1};
      notify_if_changed();
      update();
      return true;
    }
  }
  // Another shape layer under the pointer (topmost first, by its points,
  // outline or fill) becomes the target and takes this same press, so one
  // press picks and drags it (GitHub issue 248). Pixel layers are never picked.
  // The work path (or the saved path targeted last) is picked the same way (GitHub #521),
  // by its points and outline before any shape layer; its inside never outranks the
  // target's own fill.
  if (!path_press_repicked_) {
    if (const auto pick = path_pick_at(widget_point); !pick.empty()) {
      const auto* picked_path =
          pick.document_path.has_value() ? std::as_const(*document_).find_path(*pick.document_path) : nullptr;
      const bool inside_only_pick = picked_path != nullptr && !document_path_outline_hit(*picked_path, widget_point);
      const bool target_fill_hit = edit_tool == CanvasTool::PathSelect &&
                                   shape_group_containing(*path, document_point).has_value();
      if (!(inside_only_pick && target_fill_hit) && retarget_path_pick(pick)) {
        clear_path_edit_selection();
        path_press_repicked_ = true;
        const auto reset = qScopeGuard([this] { path_press_repicked_ = false; });
        return handle_path_edit_press(event, document_point);
      }
    }
  }
  // Path Select: a press inside a shape's fill selects that shape and drags it.
  if (edit_tool == CanvasTool::PathSelect) {
    if (const auto group = shape_group_containing(*path, document_point); group.has_value()) {
      if (!path_select_press_group(*path, *group, (event->modifiers() & Qt::ShiftModifier) != 0)) {
        path_drag_mode_ = PathEditDrag::None;  // Shift deselected it
        notify_if_changed();
        update();
        return true;
      }
      path_drag_duplicate_pending_ = alt;  // Alt-drag duplicates
      path_drag_mode_ = PathEditDrag::Anchors;
      path_drag_anchor_ = {-1, -1};
      notify_if_changed();
      update();
      return true;
    }
  }
  // Empty space: marquee selection.
  path_drag_mode_ = PathEditDrag::Marquee;
  path_marquee_start_ = document_point;
  path_marquee_current_ = document_point;
  path_marquee_raw_current_ = document_point;
  if ((event->modifiers() & Qt::ShiftModifier) == 0) {
    path_selected_anchors_.clear();
    extra_selected_anchors_.clear();
  }
  notify_if_changed();
  update();
  return true;
}

bool CanvasWidget::handle_path_edit_move(QMouseEvent* event, QPointF document_point) {
  const auto edit_tool = path_edit_tool();
  if (edit_tool != CanvasTool::PathSelect && edit_tool != CanvasTool::DirectSelect) {
    return false;
  }
  if (path_transform_active_) {
    return handle_path_transform_move(event, document_point);
  }
  if (path_drag_mode_ == PathEditDrag::None || (event->buttons() & Qt::LeftButton) == 0) {
    return true;  // hover only
  }
  if (path_drag_mode_ == PathEditDrag::Marquee) {
    if (spacebar_repositioning_drag_rect_) {
      // Space held: the whole rect follows the pointer instead of resizing.
      const auto delta = document_point - QPointF(spacebar_reposition_last_document_position_);
      spacebar_reposition_last_document_position_ = document_point.toPoint();
      path_marquee_start_ += delta;
      path_marquee_current_ += delta;
      path_marquee_raw_current_ += delta;
      update();
      return true;
    }
    path_marquee_raw_current_ = document_point;
    path_marquee_current_ = constrain_marquee_current(document_point, event->modifiers());
    update();
    return true;
  }
  if (path_segment_click_.has_value()) {
    // A segment press is a click (add a point) until it moves past the drag distance; then it
    // drags the segment as before, from where it was pressed.
    if ((event->position() - path_segment_click_press_).manhattanLength() < QApplication::startDragDistance()) {
      return true;
    }
    path_segment_click_.reset();
  }
  path_drag_raw_document_ = document_point;
  path_drag_pending_modifiers_ = event->modifiers();
  if (!path_drag_apply_pending_) {
    path_drag_apply_pending_ = true;
    QMetaObject::invokeMethod(this, [this] { flush_pending_path_edit_drag(); }, Qt::QueuedConnection);
  }
  return true;
}

void CanvasWidget::flush_pending_path_edit_drag() {
  if (!path_drag_apply_pending_) {
    return;
  }
  path_drag_apply_pending_ = false;
  if (path_drag_mode_ == PathEditDrag::None || path_drag_mode_ == PathEditDrag::Marquee) {
    return;  // the drag ended or was cancelled before the apply ran
  }
  update_path_edit_drag(path_drag_raw_document_, path_drag_pending_modifiers_);
}

QPointF CanvasWidget::constrain_marquee_current(QPointF current,
                                                Qt::KeyboardModifiers modifiers) const {
  if ((modifiers & Qt::ShiftModifier) == 0) {
    return current;
  }
  const auto dx = current.x() - path_marquee_start_.x();
  const auto dy = current.y() - path_marquee_start_.y();
  const auto side = std::min(std::abs(dx), std::abs(dy));
  return QPointF(path_marquee_start_.x() + std::copysign(side, dx),
                 path_marquee_start_.y() + std::copysign(side, dy));
}

QPointF CanvasWidget::constrain_drag_to_axes(QPointF total_delta) noexcept {
  if (total_delta.isNull()) {
    return total_delta;
  }
  // Photoshop-style: snap the drag direction to the nearest 45-degree axis,
  // re-evaluated per call against the TOTAL delta from the press point (never
  // latched), then project the delta onto that axis so the points follow the
  // mouse's projection along it. The exact 0.0/1.0 components matter: a
  // horizontal drag must produce a dy of exactly 0.0 so the no-op early-out
  // in update_path_edit_drag stays honest.
  constexpr double kSnap = std::numbers::pi / 4.0;
  const auto angle = std::atan2(total_delta.y(), total_delta.x());
  // lround(angle / kSnap) is in [-4, 4]; -4 & 7 == 4 folds -pi onto +pi.
  const auto octant = static_cast<int>(std::lround(angle / kSnap)) & 7;
  constexpr double kDiag = std::numbers::sqrt2 / 2.0;
  constexpr std::array<std::pair<double, double>, 8> kDirections{{{1.0, 0.0},
                                                                 {kDiag, kDiag},
                                                                 {0.0, 1.0},
                                                                 {-kDiag, kDiag},
                                                                 {-1.0, 0.0},
                                                                 {-kDiag, -kDiag},
                                                                 {0.0, -1.0},
                                                                 {kDiag, -kDiag}}};
  const QPointF direction(kDirections[static_cast<std::size_t>(octant)].first,
                          kDirections[static_cast<std::size_t>(octant)].second);
  const auto t = total_delta.x() * direction.x() + total_delta.y() * direction.y();
  return QPointF(direction.x() * t, direction.y() * t);
}

void CanvasWidget::collect_shape_drag_snap_sources(const VectorPath& path) {
  path_drag_snap_sources_.clear();
  path_drag_snap_exclude_ids_.clear();
  path_drag_snap_sources_ready_ = true;
  // Gathered on the first snapping move: the shapes are where the press found them
  // plus what the drag has applied so far, which comes back out here.
  bool whole_shapes = append_selected_shape_bounds(path, path_selected_anchors_, path_drag_applied_delta_,
                                                   path_drag_snap_sources_);
  // The layer a moved shape lives in is never its own target: its edges follow the
  // drag one move behind and would hold the shape back. A vector mask and a Paths
  // panel path move no layer, so they leave none out.
  if (const auto owner = path_edit_target_owner_key(); (owner.first == 3 || owner.first == 4) && owner.second != 0) {
    path_drag_snap_exclude_ids_.push_back(static_cast<LayerId>(owner.second));
  }
  for (const auto& [id, keys] : extra_selected_anchors_) {
    const auto* extra_layer = extra_edit_shape_layer(id);
    if (extra_layer == nullptr || keys.empty()) {
      continue;
    }
    whole_shapes = append_selected_shape_bounds(extra_layer->vector_shape()->path, keys, path_drag_applied_delta_,
                                                path_drag_snap_sources_) &&
                   whole_shapes;
    path_drag_snap_exclude_ids_.push_back(id);
  }
  if (!whole_shapes) {
    path_drag_snap_sources_.clear();  // part of a shape is moving: no bounds to snap
  }
}

QPointF CanvasWidget::snapped_shape_drag_total(const VectorPath& path, QPointF raw_total,
                                               Qt::KeyboardModifiers modifiers) {
  const bool shift = (modifiers & Qt::ShiftModifier) != 0;
  const auto constrained = shift ? constrain_drag_to_axes(raw_total) : raw_total;
  // Snapping starts once the press has become a drag, as the Move tool's does, and
  // stays on for the rest of it.
  if (!path_drag_snap_armed_ &&
      (std::abs(raw_total.x()) + std::abs(raw_total.y())) * zoom_ >= QApplication::startDragDistance()) {
    path_drag_snap_armed_ = true;
  }
  // constrain_drag_to_axes leaves an exact 0.0 on the axis it pins; on a diagonal
  // the two axes hold each other, so neither is free to snap.
  const bool pinned_x = shift && constrained.x() == 0.0;
  const bool pinned_y = shift && constrained.y() == 0.0;
  const bool diagonal = shift && !pinned_x && !pinned_y;
  // Ctrl held while the Move tool drags an unlinked vector mask skips snapping but
  // keeps the guides of exact line-ups, as for a layer drag (GitHub issue 843).
  if (path_drag_snap_armed_ && snap_enabled_ && !diagonal && document_ != nullptr) {
    if (!path_drag_snap_sources_ready_) {
      collect_shape_drag_snap_sources(path);
    }
    return snap_whole_shape_drag(path_drag_snap_sources_, path_drag_snap_exclude_ids_, constrained, pinned_x,
                                 pinned_y, move_tool_drag_skips_snap(modifiers));
  }
  move_snap_x_.reset();
  move_snap_y_.reset();
  update_move_snap_guides_region();
  return constrained;
}

QPointF CanvasWidget::snap_whole_shape_drag(const std::vector<QRectF>& sources,
                                            const std::vector<LayerId>& exclude_ids, QPointF total, bool pinned_x,
                                            bool pinned_y, bool exact_only, bool whole_pixel_total) {
  // Every edge and the center of every moved shape is a source, whatever point
  // was grabbed (docs/legal-constraints.md, alignment guides): the Move tool's scan.
  const auto snap = snapped_rects_delta_with_matches(sources, exclude_ids, total, whole_pixel_total, exact_only);
  // Constrain, snap, constrain again: the pinned axis takes no correction and
  // shows no guide (docs/alignment.md).
  const QPointF snapped(pinned_x ? total.x() : snap.delta.x(), pinned_y ? total.y() : snap.delta.y());
  const auto dropped = snapped - snap.delta;  // the correction the pinned axis gave back
  const auto keep = [dropped](std::optional<SnapMatch> match) {
    if (match.has_value()) {
      match->source_span.translate(dropped);
    }
    return match;
  };
  move_snap_x_ = pinned_x ? std::nullopt : keep(snap.x);
  move_snap_y_ = pinned_y ? std::nullopt : keep(snap.y);
  update_move_snap_guides_region();
  return snapped;
}

std::optional<QRectF> CanvasWidget::shape_group_snap_bounds(const VectorPath& path, int shape_group) {
  std::set<std::pair<int, int>> keys;
  for (int s = 0; s < static_cast<int>(path.subpaths.size()); ++s) {
    const auto& subpath = path.subpaths[static_cast<std::size_t>(s)];
    if (subpath.shape_group != shape_group) {
      continue;
    }
    for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
      keys.insert({s, a});
    }
  }
  std::vector<QRectF> rects;
  if (!append_selected_shape_bounds(path, keys, QPointF(), rects) || rects.empty()) {
    return std::nullopt;
  }
  return rects.front();
}

bool CanvasWidget::update_path_edit_drag(QPointF document_point, Qt::KeyboardModifiers modifiers) {
  // Every caller passes the latest pointer position, so a queued apply is covered.
  path_drag_apply_pending_ = false;
  const auto edit_tool = path_edit_tool();
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return true;
  }
  if (path_drag_duplicate_pending_ && path_drag_mode_ == PathEditDrag::Anchors) {
    // Path Select Alt-drag (GitHub issue 248): the first move copies every selected
    // shape into new groups of the same path and drags the copies; the copy and the
    // drag are one undo step.
    path_drag_duplicate_pending_ = false;
    std::set<int> groups;
    for (const auto& key : path_selected_anchors_) {
      if (key.first >= 0 && key.first < static_cast<int>(path->subpaths.size())) {
        groups.insert(path->subpaths[static_cast<std::size_t>(key.first)].shape_group);
      }
    }
    if (!groups.empty()) {
      auto working = *path;
      std::map<int, int> copies;
      auto next_group = working.next_shape_group();
      std::set<std::pair<int, int>> selection;
      const auto original_count = static_cast<int>(working.subpaths.size());
      for (int s = 0; s < original_count; ++s) {
        auto copy = working.subpaths[static_cast<std::size_t>(s)];
        if (!groups.contains(copy.shape_group)) {
          continue;
        }
        if (!copies.contains(copy.shape_group)) {
          copies[copy.shape_group] = next_group++;
        }
        copy.shape_group = copies[copy.shape_group];
        const auto index = static_cast<int>(working.subpaths.size());
        for (int a = 0; a < static_cast<int>(copy.anchors.size()); ++a) {
          selection.insert({index, a});
        }
        working.subpaths.push_back(std::move(copy));
      }
      std::vector<int> new_groups;
      for (const auto& [original, copy] : copies) {
        new_groups.push_back(copy);
      }
      apply_path_edit(std::move(working), tr("Duplicate shape"), new_groups, copies);
      path_selected_anchors_ = std::move(selection);
      extra_selected_anchors_.clear();
      notify_path_selection_changed();
      path = path_edit_target_path();
      if (path == nullptr) {
        return true;
      }
    }
  }
  double dx = 0.0;
  double dy = 0.0;
  bool weld_hint_due = false;  // shown after the edit, whose undo label also reaches the status bar
  if (path_drag_mode_ == PathEditDrag::Anchors) {
    // Anchor drags track the total delta from the press so Shift can constrain
    // (and un-constrain) against it; each frame still applies an increment.
    const auto raw_total = document_point - path_drag_origin_document_;
    // A whole-shape drag (Path Select, Ctrl in a shape tool, the Move tool on an
    // unlinked vector mask) snaps the shapes' bounds like the Move tool snaps a
    // layer (GitHub issue 695); a Direct Select point drag keeps its own rules.
    auto effective_total = edit_tool == CanvasTool::PathSelect
                               ? snapped_shape_drag_total(*path, raw_total, modifiers)
                               : (modifiers & Qt::ShiftModifier) != 0 ? constrain_drag_to_axes(raw_total)
                                                                      : raw_total;
    // One point dragged with Direct Select snaps onto another point of the path; dropped on an
    // end point it welds there (GitHub #555). Alt held turns the snap off.
    const auto previous_weld = path_weld_target_;
    path_weld_target_.reset();
    if (edit_tool == CanvasTool::DirectSelect && path_selected_anchors_.size() == 1 &&
        extra_selected_anchors_.empty() && (modifiers & Qt::AltModifier) == 0) {
      const auto key = *path_selected_anchors_.begin();
      if (key.first >= 0 && key.first < static_cast<int>(path->subpaths.size()) && key.second >= 0 &&
          key.second < static_cast<int>(path->subpaths[static_cast<std::size_t>(key.first)].anchors.size())) {
        const auto& dragged = path->subpaths[static_cast<std::size_t>(key.first)].anchors[static_cast<std::size_t>(key.second)];
        const QPointF would_be(dragged.anchor_x + effective_total.x() - path_drag_applied_delta_.x(),
                               dragged.anchor_y + effective_total.y() - path_drag_applied_delta_.y());
        double best = kWeldSnapPx / std::max(zoom_, 1e-6);
        for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
          const auto& anchors = path->subpaths[static_cast<std::size_t>(s)].anchors;
          for (int a = 0; a < static_cast<int>(anchors.size()); ++a) {
            if (s == key.first && a == key.second) {
              continue;
            }
            const auto& other = anchors[static_cast<std::size_t>(a)];
            const double distance = std::hypot(other.anchor_x - would_be.x(), other.anchor_y - would_be.y());
            if (distance <= best) {
              best = distance;
              path_weld_target_ = std::pair{s, a};
            }
          }
        }
        if (path_weld_target_.has_value()) {
          const auto& target = path->subpaths[static_cast<std::size_t>(path_weld_target_->first)]
                                   .anchors[static_cast<std::size_t>(path_weld_target_->second)];
          effective_total += QPointF(target.anchor_x - would_be.x(), target.anchor_y - would_be.y());
        }
      }
    }
    if (path_weld_target_ != previous_weld) {
      update();  // the snap ring
      weld_hint_due = path_weld_target_.has_value();
    }
    dx = effective_total.x() - path_drag_applied_delta_.x();
    dy = effective_total.y() - path_drag_applied_delta_.y();
    if (dx == 0.0 && dy == 0.0) {
      return true;
    }
    path_drag_applied_delta_ = effective_total;
  } else {
    dx = document_point.x() - path_drag_last_document_.x();
    dy = document_point.y() - path_drag_last_document_.y();
    if (dx == 0.0 && dy == 0.0) {
      return true;
    }
  }
  path_drag_last_document_ = document_point;
  ++render_cache_diagnostics_.path_drag_applies;
  prune_path_edit_selection(*path);
  prune_extra_path_selection();
  const auto label = edit_tool == CanvasTool::PathSelect && path_drag_mode_ == PathEditDrag::Anchors
                         ? tr("Move shape")
                         : tr("Edit path");
  // Cross-layer part of the drag: selected anchors on the other panel-selected
  // shape layers move by the same delta, inside the same armed undo entry (the
  // snapshot is document-wide, so N layers still coalesce into one entry).
  if (path_drag_mode_ == PathEditDrag::Anchors) {
    for (const auto& [id, keys] : extra_selected_anchors_) {
      const auto* extra_layer = extra_edit_shape_layer(id);
      if (extra_layer == nullptr || keys.empty()) {
        continue;
      }
      auto extra_working = extra_layer->vector_shape()->path;
      std::vector<int> extra_touched;
      for (const auto& key : keys) {
        auto& anchor = extra_working.subpaths[static_cast<std::size_t>(key.first)]
                           .anchors[static_cast<std::size_t>(key.second)];
        anchor.anchor_x += dx;
        anchor.anchor_y += dy;
        anchor.in_x += dx;
        anchor.in_y += dy;
        anchor.out_x += dx;
        anchor.out_y += dy;
        const auto group =
            extra_working.subpaths[static_cast<std::size_t>(key.first)].shape_group;
        if (std::find(extra_touched.begin(), extra_touched.end(), group) == extra_touched.end()) {
          extra_touched.push_back(group);
        }
      }
      std::size_t extra_anchor_count = 0;
      for (const auto& subpath : extra_working.subpaths) {
        extra_anchor_count += subpath.anchors.size();
      }
      arm_path_edit_undo(label);
      path_edit_changed_ = true;
      write_shape_layer_path(*document_->find_layer(id), std::move(extra_working), extra_touched, {},
                             keys.size() == extra_anchor_count ? std::optional<QPointF>(QPointF(dx, dy))
                                                               : std::nullopt);
    }
    if (path_selected_anchors_.empty()) {
      update();
      return true;  // extras-only drag: nothing to write on the primary target
    }
  }
  const auto drag_anchor_valid =
      path_drag_anchor_.first >= 0 &&
      path_drag_anchor_.first < static_cast<int>(path->subpaths.size()) &&
      path_drag_anchor_.second >= 0 &&
      path_drag_anchor_.second <
          static_cast<int>(
              path->subpaths[static_cast<std::size_t>(path_drag_anchor_.first)].anchors.size());
  if (path_drag_mode_ != PathEditDrag::Anchors && !drag_anchor_valid) {
    return true;  // the dragged anchor vanished under an outside edit
  }
  auto working = *path;
  std::vector<int> touched_groups;
  const auto touch_group = [&working, &touched_groups](int subpath_index) {
    const auto group = working.subpaths[static_cast<std::size_t>(subpath_index)].shape_group;
    if (std::find(touched_groups.begin(), touched_groups.end(), group) == touched_groups.end()) {
      touched_groups.push_back(group);
    }
  };
  if (path_drag_mode_ == PathEditDrag::Anchors) {
    for (const auto& key : path_selected_anchors_) {
      auto& anchor = working.subpaths[static_cast<std::size_t>(key.first)]
                         .anchors[static_cast<std::size_t>(key.second)];
      anchor.anchor_x += dx;
      anchor.anchor_y += dy;
      anchor.in_x += dx;
      anchor.in_y += dy;
      anchor.out_x += dx;
      anchor.out_y += dy;
      touch_group(key.first);
    }
  } else {
    auto& anchor = working.subpaths[static_cast<std::size_t>(path_drag_anchor_.first)]
                       .anchors[static_cast<std::size_t>(path_drag_anchor_.second)];
    // A smooth pair stays colinear: the opposite handle turns with the dragged one
    // and keeps its own length (it is not forced to mirror). Alt at the press
    // breaks the pair, and only the dragged handle moves.
    const auto keep_colinear = [&anchor](double moved_x, double moved_y, double& other_x, double& other_y) {
      const double away_x = anchor.anchor_x - moved_x;
      const double away_y = anchor.anchor_y - moved_y;
      const double away = std::hypot(away_x, away_y);
      const double length = std::hypot(other_x - anchor.anchor_x, other_y - anchor.anchor_y);
      if (away > 1e-9) {
        other_x = anchor.anchor_x + away_x / away * length;
        other_y = anchor.anchor_y + away_y / away * length;
      }
    };
    if (path_drag_break_pair_) {
      anchor.smooth = false;
    }
    if (path_drag_mode_ == PathEditDrag::HandleIn) {
      anchor.in_x += dx;
      anchor.in_y += dy;
      if (anchor.smooth) {
        keep_colinear(anchor.in_x, anchor.in_y, anchor.out_x, anchor.out_y);
      }
    } else {
      anchor.out_x += dx;
      anchor.out_y += dy;
      if (anchor.smooth) {
        keep_colinear(anchor.out_x, anchor.out_y, anchor.in_x, anchor.in_y);
      }
    }
    touch_group(path_drag_anchor_.first);
  }
  path_edit_changed_ = true;
  if (path_drag_mode_ == PathEditDrag::Anchors) {
    // Every anchor moved by (dx, dy): a whole-path translation (GitHub #678).
    std::size_t anchor_count = 0;
    for (const auto& subpath : working.subpaths) {
      anchor_count += subpath.anchors.size();
    }
    if (path_selected_anchors_.size() == anchor_count) {
      path_drag_whole_translation_ = QPointF(dx, dy);
    }
  }
  {
    const auto clear_translation = qScopeGuard([this] { path_drag_whole_translation_.reset(); });
    apply_path_edit(std::move(working), label, touched_groups);
  }
  if (weld_hint_due && status_callback_) {
    const auto* edited = path_edit_target_path();
    if (edited != nullptr) {
      status_callback_(path_weld_hint(*edited));
    }
  }
  return true;
}

bool CanvasWidget::handle_path_edit_release(QMouseEvent* event) {
  const auto edit_tool = path_edit_tool();
  if (edit_tool != CanvasTool::PathSelect && edit_tool != CanvasTool::DirectSelect) {
    return false;
  }
  if (event->button() != Qt::LeftButton) {
    return true;
  }
  if (path_transform_active_) {
    path_transform_drag_handle_ = TransformHandle::None;
    return true;
  }
  // The last moves before the release land first, so the drop is where the pointer was.
  flush_pending_path_edit_drag();
  if (path_drag_mode_ == PathEditDrag::Anchors && path_weld_target_.has_value()) {
    weld_dragged_path_point();
  }
  finish_path_drag_rasters();
  path_weld_target_.reset();
  clear_move_snap_guides();  // a whole-shape drag's alignment guides end with it
  if (path_segment_click_.has_value()) {
    // A click on a segment adds a point there (the Pen's Add anchor edit) and selects it.
    const auto add = *path_segment_click_;
    path_segment_click_.reset();
    path_drag_mode_ = PathEditDrag::None;
    if (apply_pen_hover_edit(add)) {
      path_selected_anchors_ = {{add.segment.first, add.segment.second + 1}};
      extra_selected_anchors_.clear();
      notify_path_selection_changed();
    }
    restore_path_drag_effects();
    update();
    return true;
  }
  if (path_drag_mode_ == PathEditDrag::Marquee) {
    const auto* path = path_edit_target_path();
    path_selection_by_path_select_ = edit_tool == CanvasTool::PathSelect;
    if (path != nullptr) {
      const auto selection_before = path_selected_anchors_;
      const auto rect = QRectF(path_marquee_start_, path_marquee_current_).normalized();
      std::set<int> groups_in_box;
      for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
        const auto& subpath = path->subpaths[static_cast<std::size_t>(s)];
        for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
          const auto& anchor = subpath.anchors[static_cast<std::size_t>(a)];
          if (rect.contains(QPointF(anchor.anchor_x, anchor.anchor_y))) {
            if (edit_tool == CanvasTool::DirectSelect) {
              path_selected_anchors_.insert({s, a});
            } else {
              groups_in_box.insert(subpath.shape_group);
            }
          }
        }
      }
      if (edit_tool == CanvasTool::PathSelect) {
        // Any shape the rect touches, anchors inside it or not (GitHub issue 248).
        for (const auto& subpath : path->subpaths) {
          if (!groups_in_box.contains(subpath.shape_group) && subpath_touches_rect(subpath, rect)) {
            groups_in_box.insert(subpath.shape_group);
          }
        }
        for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
          if (!groups_in_box.contains(path->subpaths[static_cast<std::size_t>(s)].shape_group)) {
            continue;
          }
          for (int a = 0;
               a < static_cast<int>(path->subpaths[static_cast<std::size_t>(s)].anchors.size());
               ++a) {
            path_selected_anchors_.insert({s, a});
          }
        }
      }
      // The marquee also captures anchors of the other panel-selected shape
      // layers (cross-layer Direct Select).
      bool extras_changed = false;
      if (edit_tool == CanvasTool::DirectSelect) {
        for (const auto id : panel_selected_layer_ids_) {
          const auto* extra_layer = extra_edit_shape_layer(id);
          if (extra_layer == nullptr) {
            continue;
          }
          const auto& extra_path = extra_layer->vector_shape()->path;
          std::set<std::pair<int, int>> hits;
          for (int s = 0; s < static_cast<int>(extra_path.subpaths.size()); ++s) {
            const auto& subpath = extra_path.subpaths[static_cast<std::size_t>(s)];
            for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
              const auto& anchor = subpath.anchors[static_cast<std::size_t>(a)];
              if (rect.contains(QPointF(anchor.anchor_x, anchor.anchor_y))) {
                hits.insert({s, a});
              }
            }
          }
          if (hits.empty()) {
            continue;
          }
          auto& keys = extra_selected_anchors_[id];
          for (const auto& hit : hits) {
            extras_changed = keys.insert(hit).second || extras_changed;
          }
        }
      }
      if (path_selected_anchors_ != selection_before || extras_changed) {
        notify_path_selection_changed();
      }
    }
  }
  path_drag_mode_ = PathEditDrag::None;
  restore_path_drag_effects();
  update();
  return true;
}

void CanvasWidget::prune_path_edit_selection(const VectorPath& path) {
  const auto erased = std::erase_if(path_selected_anchors_, [&path](const std::pair<int, int>& key) {
    return key.first < 0 || key.first >= static_cast<int>(path.subpaths.size()) ||
           key.second < 0 ||
           key.second >= static_cast<int>(
               path.subpaths[static_cast<std::size_t>(key.first)].anchors.size());
  });
  if (erased > 0) {
    notify_path_selection_changed();
  }
}

void CanvasWidget::delete_selected_path_anchors() {
  const auto* path = path_edit_target_path();
  if (path != nullptr) {
    prune_path_edit_selection(*path);
  }
  prune_extra_path_selection();
  const bool primary = path != nullptr && !path_selected_anchors_.empty();
  if (!primary && extra_selected_anchors_.empty()) {
    return;
  }
  path_edit_undo_armed_ = false;
  // A shape layer left with no subpath would fill the whole canvas (an empty
  // path means full coverage), so the host deletes it in the same undo entry
  // (GitHub issue 315). Vector masks, saved paths and the work path keep theirs.
  std::vector<LayerId> emptied_shape_layers;
  if (primary) {
    const auto* shape_layer = path_edit_target_layer();
    const bool shape_target = layer_edit_target_ != LayerEditTarget::VectorMask &&
                              shape_layer != nullptr && &shape_layer->vector_shape()->path == path;
    // A plain id read only when shape_target holds: GCC 12 (the AppImage compiler) reports
    // -Wmaybe-uninitialized on an optional built by a ternary.
    const LayerId shape_layer_id = shape_target ? shape_layer->id() : LayerId{};
    auto working = *path;
    std::vector<int> touched_groups;
    // Erase in reverse index order so earlier keys stay valid.
    for (auto it = path_selected_anchors_.rbegin(); it != path_selected_anchors_.rend(); ++it) {
      auto& subpath = working.subpaths[static_cast<std::size_t>(it->first)];
      subpath.anchors.erase(subpath.anchors.begin() + it->second);
      if (std::find(touched_groups.begin(), touched_groups.end(), subpath.shape_group) ==
          touched_groups.end()) {
        touched_groups.push_back(subpath.shape_group);
      }
    }
    std::erase_if(working.subpaths,
                  [](const PathSubpath& subpath) { return subpath.anchors.size() < 2; });
    path_selected_anchors_.clear();
    if (shape_target && working.subpaths.empty()) {
      emptied_shape_layers.push_back(shape_layer_id);
    }
    apply_path_edit(std::move(working), tr("Delete anchors"), touched_groups);
  }
  // Cross-layer selections delete too, inside the same undo entry.
  for (const auto& [id, keys] : extra_selected_anchors_) {
    const auto* extra_layer = extra_edit_shape_layer(id);
    if (extra_layer == nullptr || keys.empty()) {
      continue;
    }
    auto working = extra_layer->vector_shape()->path;
    std::vector<int> touched_groups;
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
      auto& subpath = working.subpaths[static_cast<std::size_t>(it->first)];
      subpath.anchors.erase(subpath.anchors.begin() + it->second);
      if (std::find(touched_groups.begin(), touched_groups.end(), subpath.shape_group) ==
          touched_groups.end()) {
        touched_groups.push_back(subpath.shape_group);
      }
    }
    std::erase_if(working.subpaths,
                  [](const PathSubpath& subpath) { return subpath.anchors.size() < 2; });
    if (working.subpaths.empty()) {
      emptied_shape_layers.push_back(id);
    }
    arm_path_edit_undo(tr("Delete anchors"));
    write_shape_layer_path(*document_->find_layer(id), std::move(working), touched_groups);
  }
  extra_selected_anchors_.clear();
  notify_path_selection_changed();
  if (!emptied_shape_layers.empty() && shape_layers_emptied_callback_) {
    shape_layers_emptied_callback_(emptied_shape_layers);
  }
  path_edit_undo_armed_ = false;
  update();
}

bool CanvasWidget::handle_path_edit_key(QKeyEvent* event) {
  if (!path_edit_tool_active()) {
    return false;
  }
  drop_point_selection_if_target_changed();
  if (path_transform_active_) {
    return handle_path_transform_key(event);
  }
  // The Pen family only owns the selection keys once a Ctrl+click selected
  // anchors (Delete/Backspace remove them, Escape clears); arrows stay off
  // so hotkeys keep them.
  const bool selection_key = event->key() == Qt::Key_Delete ||
                             event->key() == Qt::Key_Backspace ||
                             event->key() == Qt::Key_Escape;
  if (!path_edit_has_selection() || (pen_family_tool_active() && !selection_key)) {
    // Photoshop's second-stage Escape: with no anchors selected (and no pen
    // session - handle_pen_key already consumed that), Esc dismisses the
    // targeted path display via the Paths panel. Sessions whose own Escape
    // handlers run later in keyPressEvent (guide drags, warp/free transform,
    // text-rect drags) keep priority - never swallow their cancel key.
    if (event->key() == Qt::Key_Escape && panel_path_targeted_ &&
        path_display_dismiss_callback_ && !dragging_guide_ && !warping_layer_ &&
        !transforming_layer_ && !dragging_text_rect_) {
      path_display_dismiss_callback_();
      return true;
    }
    return false;
  }
  switch (event->key()) {
    case Qt::Key_Backspace:
    case Qt::Key_Delete:
      delete_selected_path_anchors();
      return true;
    case Qt::Key_Escape:
      clear_path_edit_selection();
      return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: {
      const auto* path = path_edit_target_path();
      if (path != nullptr) {
        prune_path_edit_selection(*path);
      }
      prune_extra_path_selection();
      const bool primary = path != nullptr && !path_selected_anchors_.empty();
      if (!primary && extra_selected_anchors_.empty()) {
        return true;
      }
      const double step = (event->modifiers() & Qt::ShiftModifier) != 0 ? 10.0 : 1.0;
      const double dx = event->key() == Qt::Key_Left ? -step
                        : event->key() == Qt::Key_Right ? step
                                                        : 0.0;
      const double dy = event->key() == Qt::Key_Up ? -step
                        : event->key() == Qt::Key_Down ? step
                                                       : 0.0;
      // Coalesce a burst of nudges into one undo entry.
      const auto now = QDateTime::currentMSecsSinceEpoch();
      if (now - path_nudge_last_ms_ > kPathNudgeCoalesceMs) {
        path_edit_undo_armed_ = false;
      }
      path_nudge_last_ms_ = now;
      const auto nudge_keys = [dx, dy](VectorPath& working,
                                       const std::set<std::pair<int, int>>& keys,
                                       std::vector<int>& touched_groups) {
        for (const auto& key : keys) {
          auto& anchor = working.subpaths[static_cast<std::size_t>(key.first)]
                             .anchors[static_cast<std::size_t>(key.second)];
          anchor.anchor_x += dx;
          anchor.anchor_y += dy;
          anchor.in_x += dx;
          anchor.in_y += dy;
          anchor.out_x += dx;
          anchor.out_y += dy;
          const auto group = working.subpaths[static_cast<std::size_t>(key.first)].shape_group;
          if (std::find(touched_groups.begin(), touched_groups.end(), group) ==
              touched_groups.end()) {
            touched_groups.push_back(group);
          }
        }
      };
      if (primary) {
        auto working = *path;
        std::vector<int> touched_groups;
        nudge_keys(working, path_selected_anchors_, touched_groups);
        apply_path_edit(std::move(working), tr("Nudge anchors"), touched_groups);
      }
      for (const auto& [id, keys] : extra_selected_anchors_) {
        const auto* extra_layer = extra_edit_shape_layer(id);
        if (extra_layer == nullptr || keys.empty()) {
          continue;
        }
        auto working = extra_layer->vector_shape()->path;
        std::vector<int> touched_groups;
        nudge_keys(working, keys, touched_groups);
        arm_path_edit_undo(tr("Nudge anchors"));
        write_shape_layer_path(*document_->find_layer(id), std::move(working), touched_groups);
      }
      return true;
    }
    default:
      return false;
  }
}

CanvasWidget::PenHoverHit CanvasWidget::pen_hover_hit(QPointF widget_point, QPointF document_point,
                                                      Qt::KeyboardModifiers modifiers) const {
  auto hit = filter_pen_hit(pen_hover_hit_raw(widget_point, document_point, modifiers), pen_edit_mode());
  if (tool_ == CanvasTool::Pen && !pen_session_active_ && (modifiers & Qt::AltModifier) == 0 &&
      (hit.action == PenHoverAction::Delete || hit.action == PenHoverAction::Draw)) {
    if (const auto end = pen_open_endpoint_at(widget_point); end.has_value()) {
      hit.action = PenHoverAction::Continue;  // what handle_pen_press does there
    }
  }
  return hit;
}

std::optional<std::pair<int, bool>> CanvasWidget::pen_open_endpoint_at(QPointF widget_point) const {
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return std::nullopt;
  }
  for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
    const auto& subpath = path->subpaths[static_cast<std::size_t>(s)];
    if (subpath.closed || subpath.anchors.empty()) {
      continue;
    }
    const auto near = [&](const PathAnchor& anchor) {
      const auto screen = path_point_to_screen(anchor.anchor_x, anchor.anchor_y);
      return std::hypot(screen.x() - widget_point.x(), screen.y() - widget_point.y()) <= kPathHitRadiusPx;
    };
    if (near(subpath.anchors.back())) {
      return std::pair<int, bool>{s, false};
    }
    if (near(subpath.anchors.front())) {
      return std::pair<int, bool>{s, true};
    }
  }
  return std::nullopt;
}

CanvasWidget::PenHoverHit CanvasWidget::pen_hover_hit_raw(QPointF widget_point,
                                                          QPointF document_point,
                                                          Qt::KeyboardModifiers modifiers) const {
  PenHoverHit hit;
  if (pen_click_closes_path(document_point)) {
    hit.action = PenHoverAction::Close;
    return hit;
  }
  if (pen_session_active_) {
    return hit;  // mid-session clicks always extend the path
  }
  if (path_edit_target_path() == nullptr) {
    return hit;
  }
  if (hit.anchor = path_anchor_at(widget_point); hit.anchor.first >= 0) {
    hit.action = (modifiers & Qt::AltModifier) != 0 ? PenHoverAction::Convert
                                                    : PenHoverAction::Delete;
    return hit;
  }
  if (path_segment_at(widget_point, hit.segment, hit.segment_t)) {
    hit.action = PenHoverAction::Add;  // Alt deliberately ignored over segments
  }
  return hit;
}

bool CanvasWidget::pen_modifies_existing_path(QMouseEvent* event, QPointF document_point) {
  return apply_pen_hover_edit(
      pen_hover_hit(QPointF(event->position()), document_point, event->modifiers()));
}

bool CanvasWidget::apply_pen_hover_edit(const PenHoverHit& hit) {
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return false;
  }
  switch (hit.action) {
    case PenHoverAction::Convert: {
      // Convert point: smooth <-> corner.
      auto working = *path;
      auto& subpath = working.subpaths[static_cast<std::size_t>(hit.anchor.first)];
      const auto group = subpath.shape_group;
      path_edit_undo_armed_ = false;
      auto& anchor_data = subpath.anchors[static_cast<std::size_t>(hit.anchor.second)];
      if (anchor_data.smooth || anchor_data.in_x != anchor_data.anchor_x ||
          anchor_data.in_y != anchor_data.anchor_y || anchor_data.out_x != anchor_data.anchor_x ||
          anchor_data.out_y != anchor_data.anchor_y) {
        anchor_data.smooth = false;
        anchor_data.in_x = anchor_data.anchor_x;
        anchor_data.in_y = anchor_data.anchor_y;
        anchor_data.out_x = anchor_data.anchor_x;
        anchor_data.out_y = anchor_data.anchor_y;
      } else {
        // Corner -> smooth: derive handles from the neighbor direction.
        const auto anchor_count = static_cast<int>(subpath.anchors.size());
        const auto& previous =
            subpath.anchors[static_cast<std::size_t>((hit.anchor.second + anchor_count - 1) % anchor_count)];
        const auto& next =
            subpath.anchors[static_cast<std::size_t>((hit.anchor.second + 1) % anchor_count)];
        const double tangent_x = (next.anchor_x - previous.anchor_x) / 6.0;
        const double tangent_y = (next.anchor_y - previous.anchor_y) / 6.0;
        anchor_data.smooth = true;
        anchor_data.in_x = anchor_data.anchor_x - tangent_x;
        anchor_data.in_y = anchor_data.anchor_y - tangent_y;
        anchor_data.out_x = anchor_data.anchor_x + tangent_x;
        anchor_data.out_y = anchor_data.anchor_y + tangent_y;
      }
      apply_path_edit(std::move(working), tr("Convert point"), {group});
      return true;
    }
    case PenHoverAction::Delete: {
      // Delete the clicked anchor (Photoshop's auto delete-anchor).
      auto working = *path;
      auto& subpath = working.subpaths[static_cast<std::size_t>(hit.anchor.first)];
      const auto group = subpath.shape_group;
      path_edit_undo_armed_ = false;
      subpath.anchors.erase(subpath.anchors.begin() + hit.anchor.second);
      if (subpath.anchors.size() < 2) {
        working.subpaths.erase(working.subpaths.begin() + hit.anchor.first);
      }
      path_selected_anchors_.clear();
      apply_path_edit(std::move(working), tr("Delete anchor"), {group});
      return true;
    }
    case PenHoverAction::Add: {
      auto working = *path;
      auto& subpath = working.subpaths[static_cast<std::size_t>(hit.segment.first)];
      const auto group = subpath.shape_group;
      const auto anchor_count = static_cast<int>(subpath.anchors.size());
      auto& a = subpath.anchors[static_cast<std::size_t>(hit.segment.second)];
      auto& b = subpath.anchors[static_cast<std::size_t>((hit.segment.second + 1) % anchor_count)];
      const auto inserted = split_segment_anchor(a, b, std::clamp(hit.segment_t, 0.05, 0.95));
      subpath.anchors.insert(subpath.anchors.begin() + hit.segment.second + 1, inserted);
      path_edit_undo_armed_ = false;
      apply_path_edit(std::move(working), tr("Add anchor"), {group});
      return true;
    }
    default:
      return false;  // Draw and Close: the press handler owns those
  }
}

bool CanvasWidget::path_edit_has_selection() const noexcept {
  return path_edit_selected_anchor_count() > 0;
}

std::vector<int> CanvasWidget::path_edit_selected_groups() const {
  std::vector<int> groups;
  const auto* path = path_edit_target_path();
  if (path == nullptr || path_selected_anchors_.empty() ||
      (path_selection_owner_.has_value() && *path_selection_owner_ != path_edit_target_owner_key())) {
    return groups;
  }
  for (const auto& key : path_selected_anchors_) {
    if (key.first >= 0 && key.first < static_cast<int>(path->subpaths.size())) {
      groups.push_back(path->subpaths[static_cast<std::size_t>(key.first)].shape_group);
    }
  }
  std::sort(groups.begin(), groups.end());
  groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
  return groups;
}

void CanvasWidget::select_path_groups(const std::vector<int>& groups) {
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return;
  }
  path_selected_anchors_.clear();
  extra_selected_anchors_.clear();
  for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
    const auto& subpath = path->subpaths[static_cast<std::size_t>(s)];
    if (std::find(groups.begin(), groups.end(), subpath.shape_group) == groups.end()) {
      continue;
    }
    for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
      path_selected_anchors_.insert({s, a});
    }
  }
  notify_path_selection_changed();
  update();
}

int CanvasWidget::path_edit_selected_anchor_count() const noexcept {
  auto count = path_selected_anchors_.size();
  for (const auto& [id, keys] : extra_selected_anchors_) {
    count += keys.size();
  }
  return static_cast<int>(count);
}

void CanvasWidget::update_path_hover_hint(PenHoverAction action) {
  const auto previous = path_hover_hint_action_;
  path_hover_hint_action_ = action;
  if (action == previous || action == PenHoverAction::Draw || !status_callback_) {
    return;
  }
  // Ctrl latches Direct Select for the whole Pen family, so every hint names
  // the Ctrl-drag move gesture alongside the click edit.
  switch (action) {
    case PenHoverAction::Add:
      status_callback_(resolve_modifier_names(tr("Click to add a point here. %CTRL%-drag moves the segment.")));
      return;
    case PenHoverAction::Delete:
      status_callback_(resolve_modifier_names(
          tool_ == CanvasTool::Pen ? tr("Click to delete this point. %CTRL%-drag moves it. %ALT%+click "
                                        "converts it between corner and smooth.")
                                   : tr("Click to delete this point. %CTRL%-drag moves it.")));
      return;
    case PenHoverAction::Convert:
      status_callback_(tr("Click to convert this point between corner and smooth"));
      return;
    case PenHoverAction::Close:
      status_callback_(tr("Click to close the path"));
      return;
    case PenHoverAction::Continue:
      status_callback_(tr("Click to continue the path from this end point"));
      return;
    case PenHoverAction::Draw:
      return;
  }
}

void CanvasWidget::set_path_hit_box_rejection_for_testing(bool enabled) noexcept {
  g_path_hit_box_rejection.store(enabled, std::memory_order_relaxed);
}

std::uint64_t CanvasWidget::path_hit_segments_sampled_for_testing() noexcept {
  return g_path_hit_segments_sampled.load(std::memory_order_relaxed);
}

LayerId CanvasWidget::path_pick_layer_for_testing(QPointF widget_point) const {
  const auto* layer = topmost_path_pick_layer_at(widget_point);
  return layer != nullptr ? layer->id() : LayerId{0};
}

int CanvasWidget::path_hover_target_for_testing(QPointF widget_point) const {
  return static_cast<int>(path_hover_target_at(widget_point));
}

CanvasWidget::PathHoverTarget CanvasWidget::path_hover_target_at(QPointF widget_point) const {
  if (path_edit_target_path() == nullptr) {
    return !path_pick_at(widget_point).empty() ? PathHoverTarget::Fill : PathHoverTarget::None;
  }
  std::pair<int, int> handle_anchor{-1, -1};
  if (path_edit_tool() == CanvasTool::DirectSelect && path_handle_at(widget_point, handle_anchor) != 0) {
    return PathHoverTarget::Handle;
  }
  if (path_anchor_at(widget_point).first >= 0) {
    return PathHoverTarget::Anchor;
  }
  std::pair<int, int> segment{-1, -1};
  double segment_t = 0.0;
  if (path_segment_at(widget_point, segment, segment_t)) {
    return PathHoverTarget::Segment;
  }
  if (path_edit_tool() == CanvasTool::PathSelect &&
      shape_group_containing(*path_edit_target_path(), document_position_f(widget_point)).has_value()) {
    return PathHoverTarget::Fill;
  }
  if (!path_pick_at(widget_point).empty()) {
    return PathHoverTarget::Fill;  // a press picks that shape layer or document path
  }
  return PathHoverTarget::None;
}

void CanvasWidget::update_path_select_hover_hint(PathHoverTarget target) {
  const auto previous = path_hover_hint_target_;
  path_hover_hint_target_ = target;
  if (target == previous || target == PathHoverTarget::None || !status_callback_) {
    return;
  }
  if (path_edit_tool() == CanvasTool::PathSelect) {
    status_callback_(
        resolve_modifier_names(tr("Click to select the shape, drag to move it. %CTRL%+T transforms it.")));
    return;
  }
  switch (target) {
    case PathHoverTarget::Anchor:
      status_callback_(tr("Drag to move the point; drop an end point on another to join them. Shift+click "
                          "adds to the selection. Right-click for Break, Join and Merge."));
      return;
    case PathHoverTarget::Handle:
      status_callback_(tr("Drag the handle to reshape the curve"));
      return;
    case PathHoverTarget::Segment:
      status_callback_(direct_select_click_adds_point()
                           ? tr("Click to add a point, drag to reshape, Shift+click to select the segment")
                           : tr("Drag to move the segment, or the whole selection when its points are selected"));
      return;
    case PathHoverTarget::Fill:
    case PathHoverTarget::None:
      return;
  }
}

bool CanvasWidget::show_path_context_menu(QPointF widget_point, QPoint global_position) {
  if (!path_edit_tool_active() || document_ == nullptr || pen_session_active_ ||
      path_transform_active_) {
    return false;
  }
  if (path_edit_target_path() == nullptr) {
    return false;
  }
  // The host's path commands, fetched first: the host may target this path in
  // the Paths panel so the commands that act on the panel's row are enabled.
  const auto host_entries =
      path_context_actions_callback_ ? path_context_actions_callback_() : QList<PathContextEntry>{};
  const auto* path = path_edit_target_path();
  if (path == nullptr) {
    return false;
  }
  // The raw hit, not the tool's filtered one: the menu names the edits explicitly, so it
  // offers them under every path tool and with Auto Add/Delete off.
  const auto hit =
      pen_hover_hit_raw(widget_point, document_position_f(widget_point), Qt::NoModifier);
  const bool over_anchor = hit.anchor.first >= 0;
  const bool over_segment = !over_anchor && hit.segment.first >= 0;
  prune_path_edit_selection(*path);
  const bool has_selection = !path_selected_anchors_.empty();
  // Path Select's selection is whole shapes, so its entries say so; the point
  // entries act on what is under the pointer and keep their names.
  const bool shapes = path_edit_tool() == CanvasTool::PathSelect;
  // The menu leaves out what cannot apply to this click (GitHub #800: with every entry
  // listed it was taller than a 768 px screen, and Qt pushed the last entry into a second
  // column). The seven point entries act on the point or segment under the pointer, else on
  // the selected points, so they show only then; Path Select's whole-shape selection is not
  // one they act on (plan_path_point_command). The two selection entries show only with a
  // selection. Entries that do show keep their greyed-out states.
  const bool show_point_entries = over_anchor || over_segment || (has_selection && !shapes);

  QMenu menu(this);
  menu.setObjectName(QStringLiteral("canvasPathContextMenu"));
  install_disabled_reason_tooltips(menu);  // why a host command is greyed out
  // Called before a section's first entry, so a section left out leaves no separator
  // behind: none leads or ends the menu, none is doubled.
  const auto begin_section = [&menu] {
    if (const auto actions = menu.actions(); !actions.isEmpty() && !actions.constLast()->isSeparator()) {
      menu.addSeparator();
    }
  };
  if (show_point_entries) {
    const auto add_edit_action = [this, &menu, hit](const QString& text, const char* object_name,
                                                    bool enabled, PenHoverAction action) {
      auto* menu_action = menu.addAction(text);
      menu_action->setObjectName(QLatin1String(object_name));
      menu_action->setEnabled(enabled);
      connect(menu_action, &QAction::triggered, this, [this, hit, action] {
        auto edit = hit;
        edit.action = action;
        apply_pen_hover_edit(edit);
      });
    };
    add_edit_action(tr("Add Anchor Point"), "pathMenuAddAnchorAction", over_segment,
                    PenHoverAction::Add);
    add_edit_action(tr("Delete Anchor Point"), "pathMenuDeleteAnchorAction", over_anchor,
                    PenHoverAction::Delete);
    add_edit_action(tr("Convert Point"), "pathMenuConvertPointAction", over_anchor,
                    PenHoverAction::Convert);
    // Break, Join, Merge, Delete Segment (GitHub #555): the point or segment under the
    // pointer, else the selected points.
    begin_section();
    add_path_point_command_entries(menu, hit);
  }
  if (has_selection) {
    begin_section();
    auto* delete_selected_action =
        menu.addAction(shapes ? tr("Delete Selected Shapes") : tr("Delete Selected Points"));
    delete_selected_action->setObjectName(QStringLiteral("pathMenuDeleteSelectedAction"));
    connect(delete_selected_action, &QAction::triggered, this,
            [this] { delete_selected_path_anchors(); });
    auto* deselect_action = menu.addAction(shapes ? tr("Deselect Shapes") : tr("Deselect Points"));
    deselect_action->setObjectName(QStringLiteral("pathMenuDeselectAction"));
    connect(deselect_action, &QAction::triggered, this, [this] { clear_path_edit_selection(); });
  }
  begin_section();
  // begin_path_transform is Path Select / Direct Select only (the Pen family
  // falls through to the layer transform, like Photoshop).
  const bool select_tool = tool_ == CanvasTool::PathSelect || tool_ == CanvasTool::DirectSelect;
  const bool transform_points = tool_ == CanvasTool::DirectSelect && has_selection;
  auto* transform_action =
      menu.addAction(transform_points ? tr("Free Transform Points") : tr("Free Transform Path"));
  transform_action->setObjectName(QStringLiteral("pathMenuFreeTransformAction"));
  transform_action->setEnabled(select_tool && !path->subpaths.empty());
  connect(transform_action, &QAction::triggered, this, [this] { begin_path_transform(); });
  // The host's rows: the Paths panel's own QActions, so hotkeys and enable state stay in
  // step. The shape commands come grouped in submenus (GitHub #800: listed one by one they
  // made the menu taller than a 768 px screen whenever points were in play).
  bool host_section_open = false;
  const auto begin_host_row = [&begin_section, &host_section_open] {
    if (!host_section_open) {
      begin_section();
      host_section_open = true;
    }
  };
  for (const auto& entry : host_entries) {
    if (!entry.submenu_title.isEmpty()) {
      const bool any_visible = std::any_of(entry.submenu_actions.begin(), entry.submenu_actions.end(),
                                           [](const QAction* action) { return action != nullptr && action->isVisible(); });
      if (!any_visible) {
        continue;
      }
      begin_host_row();
      auto* submenu = menu.addMenu(entry.submenu_title);
      submenu->setObjectName(entry.submenu_object_name);
      install_disabled_reason_tooltips(*submenu);  // each entry keeps its reason in there
      bool any_enabled = false;
      QString first_reason;
      for (auto* action : entry.submenu_actions) {
        if (action == nullptr) {
          if (const auto rows = submenu->actions(); !rows.isEmpty() && !rows.constLast()->isSeparator()) {
            submenu->addSeparator();
          }
        } else if (action->isVisible()) {
          submenu->addAction(action);
          any_enabled = any_enabled || action->isEnabled();
          if (first_reason.isEmpty()) {
            first_reason = action->property(kActionDisabledReasonProperty).toString();
          }
        }
      }
      if (const auto rows = submenu->actions(); !rows.isEmpty() && rows.constLast()->isSeparator()) {
        submenu->removeAction(rows.constLast());
      }
      // A submenu with nothing to pick greys out, so the top level shows at a glance that
      // none of it applies; its row carries the first reason its entries give.
      if (!any_enabled) {
        submenu->menuAction()->setEnabled(false);
        submenu->menuAction()->setProperty(kActionDisabledReasonProperty, first_reason);
      }
    } else if (entry.action == nullptr) {
      host_section_open = false;
    } else if (entry.action->isVisible()) {
      begin_host_row();
      menu.addAction(entry.action);
    }
  }
  menu.exec(global_position);
  update_tool_cursor();
  update();
  return true;
}


bool CanvasWidget::combine_selected_path_components(PathCombineOp op, const QString& label) {
  const auto* path = path_edit_target_path();
  const auto groups = path_edit_selected_groups();
  if (path == nullptr || groups.size() < 2 || edit_locked_) {
    return false;
  }
  // Stacking order is path order: the group whose first subpath comes first is the base.
  int base = -1;
  for (const auto& subpath : path->subpaths) {
    if (std::find(groups.begin(), groups.end(), subpath.shape_group) != groups.end()) {
      base = subpath.shape_group;
      break;
    }
  }
  auto working = *path;
  bool changed = false;
  for (auto& subpath : working.subpaths) {
    if (subpath.shape_group != base &&
        std::find(groups.begin(), groups.end(), subpath.shape_group) != groups.end() && subpath.op != op) {
      subpath.op = op;
      changed = true;
    }
  }
  if (!changed) {
    return true;  // already combined that way
  }
  path_edit_undo_armed_ = false;
  apply_path_edit(std::move(working), label, {});
  path_edit_undo_armed_ = false;
  return true;
}

void CanvasWidget::set_selected_subpaths_combine_op(PathCombineOp op) {
  const auto* path = path_edit_target_path();
  if (path == nullptr || path_selected_anchors_.empty()) {
    return;
  }
  const auto groups = path_edit_selected_groups();
  auto working = *path;
  bool changed = false;
  for (auto& subpath : working.subpaths) {
    if (std::find(groups.begin(), groups.end(), subpath.shape_group) != groups.end() &&
        subpath.op != op) {
      subpath.op = op;
      changed = true;
    }
  }
  if (!changed) {
    return;
  }
  path_edit_undo_armed_ = false;
  apply_path_edit(std::move(working), tr("Change shape combine mode"), {});
  path_edit_undo_armed_ = false;
}

void CanvasWidget::clear_path_edit_selection() {
  if (path_drag_mode_ == PathEditDrag::Anchors) {
    // Escape mid-drag drops what was moving: its alignment guides go with it.
    clear_move_snap_guides();
    path_drag_snap_sources_.clear();
    path_drag_snap_sources_ready_ = true;
  }
  if (!path_selected_anchors_.empty() || !extra_selected_anchors_.empty()) {
    path_selected_anchors_.clear();
    extra_selected_anchors_.clear();
    notify_path_selection_changed();
    update();
  }
}

void CanvasWidget::draw_path_edit_overlay(QPainter& painter) {
  if (path_transform_active_) {
    draw_path_transform_overlay(painter);  // an active session always shows its box
    return;
  }
  if (!target_path_visible_) {
    return;  // View > Show > Target Path is off
  }
  if (!extra_shown(ViewExtra::TargetPath)) {
    return;  // View > Extras (Ctrl+H) hides the points and outline while it covers them
  }
  // The work path (and the saved path targeted last) stay drawn as plain outlines under the
  // path and shape tools while another path is the target, so picking a shape layer never
  // makes them vanish, and Path Select can pick them back (GitHub #521).
  if ((path_edit_tool_active() || shape_tool_active()) && !pen_session_active_) {
    const auto background = background_document_paths();
    if (!background.empty()) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing, true);
      for (const auto* document_path : background) {
        QPainterPath outline;
        for (const auto& subpath : document_path->path().subpaths) {
          if (subpath.anchors.empty()) {
            continue;
          }
          outline.moveTo(path_point_to_screen(subpath.anchors[0].anchor_x, subpath.anchors[0].anchor_y));
          const auto anchor_count = subpath.anchors.size();
          const auto segment_count = subpath.closed ? anchor_count : anchor_count - 1;
          for (std::size_t i = 0; i < segment_count; ++i) {
            const auto& a = subpath.anchors[i];
            const auto& b = subpath.anchors[(i + 1) % anchor_count];
            outline.cubicTo(path_point_to_screen(a.out_x, a.out_y), path_point_to_screen(b.in_x, b.in_y),
                            path_point_to_screen(b.anchor_x, b.anchor_y));
          }
        }
        draw_path_outline(painter, outline, path_overlay_accent());
      }
      painter.restore();
    }
  }
  // A targeted Paths-panel row draws its outline with other tools too (a shape
  // layer's own path only under the shape tools, GitHub issue 238); anchors,
  // handles, and the marquee are editing surfaces and stay path-tool-only.
  const bool editing = path_edit_tool_active();
  if (!target_path_outline_tool_allows() || pen_session_active_) {
    return;
  }
  const auto* path = path_edit_target_path();
  if (path == nullptr || path->subpaths.empty()) {
    return;
  }
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QColor accent = path_overlay_accent();

  // A layer-owned target path rides its layer's Move/Free Transform preview
  // (display only); document paths (work path, saved rows) stay put.
  QTransform target_transform;
  if (layer_edit_target_ == LayerEditTarget::VectorMask) {
    if (const auto* layer = vector_mask_target_layer(); layer != nullptr) {
      target_transform = layer_preview_transform(layer->id());
    }
  } else if (!active_document_path_.has_value()) {
    if (const auto* layer = path_edit_target_layer();
        layer != nullptr && &layer->vector_shape()->path == path) {
      target_transform = layer_preview_transform(layer->id());
    }
  }
  const auto to_screen = [this](const QTransform& transform, double x, double y) {
    const auto mapped = transform.map(QPointF(x, y));
    return path_point_to_screen(mapped.x(), mapped.y());
  };
  const auto build_outline = [&to_screen](const VectorPath& source, const QTransform& transform) {
    QPainterPath outline;
    for (const auto& subpath : source.subpaths) {
      if (subpath.anchors.empty()) {
        continue;
      }
      outline.moveTo(to_screen(transform, subpath.anchors[0].anchor_x, subpath.anchors[0].anchor_y));
      const auto anchor_count = subpath.anchors.size();
      const auto segment_count = subpath.closed ? anchor_count : anchor_count - 1;
      for (std::size_t i = 0; i < segment_count; ++i) {
        const auto& a = subpath.anchors[i];
        const auto& b = subpath.anchors[(i + 1) % anchor_count];
        outline.cubicTo(to_screen(transform, a.out_x, a.out_y), to_screen(transform, b.in_x, b.in_y),
                        to_screen(transform, b.anchor_x, b.anchor_y));
      }
    }
    return outline;
  };
  draw_path_outline(painter, build_outline(*path, target_transform), accent);

  if (!editing) {
    painter.restore();
    return;
  }

  // Other panel-selected shape layers draw too (outline + hollow anchors), so
  // a multi-layer selection shows every shape's points; only the target path
  // above gets filled anchors, handles, and edits.
  if (document_ != nullptr) {
    for (const auto id : panel_selected_layer_ids_) {
      const auto* layer = std::as_const(*document_).find_layer(id);
      if (layer == nullptr || layer->vector_shape() == nullptr) {
        continue;
      }
      const auto& extra = layer->vector_shape()->path;
      if (&extra == path || extra.subpaths.empty()) {
        continue;  // the editing target already drew
      }
      const auto extra_transform = layer_preview_transform(id);
      draw_path_outline(painter, build_outline(extra, extra_transform), accent);
      const auto selected_it = extra_selected_anchors_.find(id);
      for (int s = 0; s < static_cast<int>(extra.subpaths.size()); ++s) {
        const auto& subpath = extra.subpaths[static_cast<std::size_t>(s)];
        for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
          const auto& anchor = subpath.anchors[static_cast<std::size_t>(a)];
          const auto center = to_screen(extra_transform, anchor.anchor_x, anchor.anchor_y);
          const bool selected = selected_it != extra_selected_anchors_.end() &&
                                selected_it->second.contains({s, a});
          if (path_edit_tool() == CanvasTool::PathSelect && !selected) {
            continue;  // Path Select shows unselected shapes as outlines only
          }
          draw_anchor_glyph(painter, center, selected, accent);
        }
      }
    }
  }

  // Handles of selected anchors: Direct Select's editing surface, and the Pen
  // family's while a point stays selected, so a Ctrl-drag (the latch, which is
  // Direct Select) can find them after the button and Ctrl come up (Seth on GitHub
  // issue 248). Path Select moves whole shapes and draws none.
  painter.setPen(QPen(accent, 1.0));
  static const std::set<std::pair<int, int>> kNoKnobs;
  const auto& knob_anchors = path_edit_tool() == CanvasTool::DirectSelect || pen_family_tool_active()
                                 ? path_selected_anchors_
                                 : kNoKnobs;
  for (const auto& key : knob_anchors) {
    const auto s = static_cast<std::size_t>(key.first);
    const auto a = static_cast<std::size_t>(key.second);
    if (s >= path->subpaths.size() || a >= path->subpaths[s].anchors.size()) {
      continue;
    }
    const auto& anchor = path->subpaths[s].anchors[a];
    const auto center = to_screen(target_transform, anchor.anchor_x, anchor.anchor_y);
    const auto in_screen = to_screen(target_transform, anchor.in_x, anchor.in_y);
    const auto out_screen = to_screen(target_transform, anchor.out_x, anchor.out_y);
    draw_handle_line(painter, in_screen, center, accent);
    draw_handle_line(painter, center, out_screen, accent);
    draw_knob_glyph(painter, in_screen, accent);
    draw_knob_glyph(painter, out_screen, accent);
  }

  // Anchor squares: filled when selected, hollow otherwise. Path Select draws
  // only the selected shape's (an unselected one is just its outline, so a
  // blank click visibly deselects; GitHub issue 248).
  const bool selected_anchors_only = path_edit_tool() == CanvasTool::PathSelect;
  for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
    const auto& subpath = path->subpaths[static_cast<std::size_t>(s)];
    for (int a = 0; a < static_cast<int>(subpath.anchors.size()); ++a) {
      const bool selected = path_selected_anchors_.contains({s, a});
      if (selected_anchors_only && !selected) {
        continue;
      }
      const auto center = to_screen(target_transform, subpath.anchors[static_cast<std::size_t>(a)].anchor_x,
                                    subpath.anchors[static_cast<std::size_t>(a)].anchor_y);
      draw_anchor_glyph(painter, center, selected, accent);
    }
  }

  if (path_weld_target_.has_value() && path_drag_mode_ == PathEditDrag::Anchors &&
      path_weld_target_->first < static_cast<int>(path->subpaths.size()) &&
      path_weld_target_->second <
          static_cast<int>(path->subpaths[static_cast<std::size_t>(path_weld_target_->first)].anchors.size())) {
    // The snap target (GitHub #555): a ring, doubled where releasing joins the two end points.
    const auto& target = path->subpaths[static_cast<std::size_t>(path_weld_target_->first)]
                             .anchors[static_cast<std::size_t>(path_weld_target_->second)];
    const auto center = to_screen(target_transform, target.anchor_x, target.anchor_y);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0, 0, 0, 120), 3.5));
    painter.drawEllipse(center, kWeldRingRadiusPx, kWeldRingRadiusPx);
    painter.setPen(QPen(accent, 1.6));
    painter.drawEllipse(center, kWeldRingRadiusPx, kWeldRingRadiusPx);
    if (plan_path_weld(*path).kind != PathWeld::Kind::SnapOnly) {
      painter.drawEllipse(center, kWeldRingRadiusPx + 4.0, kWeldRingRadiusPx + 4.0);
    }
  }
  if (path_drag_mode_ == PathEditDrag::Marquee) {
    painter.setPen(QPen(accent, 1.0, Qt::DashLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(path_point_to_screen(path_marquee_start_.x(), path_marquee_start_.y()),
                            path_point_to_screen(path_marquee_current_.x(),
                                                 path_marquee_current_.y())));
  }
  painter.restore();
}

// --- Path free-transform session ---

bool CanvasWidget::path_transform_active() const noexcept {
  return path_transform_active_;
}

bool CanvasWidget::begin_path_transform() {
  if (path_transform_active_) {
    return true;  // Ctrl+T during the session is a no-op, not a restart
  }
  // Path Select / Direct Select only: the Pen's mouse handlers would keep
  // adding anchors under a session (Pen users fall through to the layer
  // transform, like Photoshop).
  if (tool_ != CanvasTool::PathSelect && tool_ != CanvasTool::DirectSelect) {
    return false;
  }
  const auto* path = path_edit_target_path();
  if (path == nullptr || path->subpaths.empty()) {
    return false;
  }
  prune_path_edit_selection(*path);
  // Direct Select with anchors selected transforms just those anchors
  // (Photoshop's Free Transform Points); otherwise the whole path.
  std::set<std::pair<int, int>> subset;
  drop_point_selection_if_target_changed();
  arrow_swap_active_ = false;  // the shortcut's Ctrl is no tool swap
  if (tool_ == CanvasTool::PathSelect) {
    expand_path_selection_to_groups();  // Path Select transforms its selected shapes
  }
  if (!path_selected_anchors_.empty()) {
    subset = path_selected_anchors_;
  }
  // The box wraps the anchor points and their handles (the bezier hull).
  double min_x = std::numeric_limits<double>::max();
  double min_y = std::numeric_limits<double>::max();
  double max_x = std::numeric_limits<double>::lowest();
  double max_y = std::numeric_limits<double>::lowest();
  bool any = false;
  for (int s = 0; s < static_cast<int>(path->subpaths.size()); ++s) {
    const auto& anchors = path->subpaths[static_cast<std::size_t>(s)].anchors;
    for (int a = 0; a < static_cast<int>(anchors.size()); ++a) {
      if (!subset.empty() && !subset.contains({s, a})) {
        continue;
      }
      const auto& anchor = anchors[static_cast<std::size_t>(a)];
      for (const auto& [x, y] : {std::pair{anchor.anchor_x, anchor.anchor_y},
                                 std::pair{anchor.in_x, anchor.in_y},
                                 std::pair{anchor.out_x, anchor.out_y}}) {
        min_x = std::min(min_x, x);
        min_y = std::min(min_y, y);
        max_x = std::max(max_x, x);
        max_y = std::max(max_y, y);
        any = true;
      }
    }
  }
  if (!any) {
    return false;
  }
  path_transform_active_ = true;
  close_brush_panel();
  path_transform_original_ = *path;
  path_transform_subset_ = std::move(subset);
  path_transform_original_rect_ = QRectF(QPointF(min_x, min_y), QPointF(max_x, max_y));
  path_transform_current_rect_ = path_transform_original_rect_;
  path_transform_angle_ = 0.0;
  path_transform_drag_handle_ = TransformHandle::None;
  path_transform_corner_offsets_ = {};
  path_transform_drag_kind_ = TransformDragKind::Scale;
  path_transform_owner_snapshot_.reset();
  path_transform_live_path_.reset();
  path_transform_owner_document_ = document_;
  path_transform_owner_is_mask_ = layer_edit_target_ == LayerEditTarget::VectorMask;
  if (path_transform_owner_is_mask_) {
    if (const auto* layer = vector_mask_target_layer(); layer != nullptr) {
      path_transform_owner_snapshot_ = std::as_const(*layer);
    }
  } else if (!active_document_path_.has_value() && text_area_edit_target_path() == nullptr) {
    if (const auto* layer = path_edit_target_layer(); layer != nullptr) {
      path_transform_owner_snapshot_ = std::as_const(*layer);
    }
  }
  if (status_callback_) {
    status_callback_(tr("Transform path: drag inside to move, handles to scale, outside to "
                        "rotate. Enter commits, Esc cancels."));
  }
  update_tool_cursor();
  update();
  return true;
}

QPointF CanvasWidget::path_transform_map_point(QPointF document_point) const {
  const auto& original = path_transform_original_rect_;
  const auto& current = path_transform_current_rect_;
  const double sx =
      std::abs(original.width()) > 1e-9 ? current.width() / original.width() : 1.0;
  const double sy =
      std::abs(original.height()) > 1e-9 ? current.height() / original.height() : 1.0;
  QPointF mapped(current.left() + (document_point.x() - original.left()) * sx,
                 current.top() + (document_point.y() - original.top()) * sy);
  if (path_transform_angle_ != 0.0) {
    const auto center = current.center();
    const double cos_a = std::cos(path_transform_angle_);
    const double sin_a = std::sin(path_transform_angle_);
    const QPointF delta = mapped - center;
    mapped = center + QPointF(delta.x() * cos_a - delta.y() * sin_a,
                              delta.x() * sin_a + delta.y() * cos_a);
  }
  return mapped;
}

QTransform CanvasWidget::path_transform_affine() const {
  const auto& original = path_transform_original_rect_;
  const auto& current = path_transform_current_rect_;
  const double sx = std::abs(original.width()) > 1e-9 ? current.width() / original.width() : 1.0;
  const double sy = std::abs(original.height()) > 1e-9 ? current.height() / original.height() : 1.0;
  auto affine = QTransform::fromTranslate(-original.left(), -original.top()) * QTransform::fromScale(sx, sy) *
                QTransform::fromTranslate(current.left(), current.top());
  if (path_transform_angle_ != 0.0) {
    const auto center = current.center();
    QTransform rotation;
    rotation.rotateRadians(path_transform_angle_);
    affine = affine * QTransform::fromTranslate(-center.x(), -center.y()) * rotation *
             QTransform::fromTranslate(center.x(), center.y());
  }
  return affine;
}

std::array<QPointF, 4> CanvasWidget::path_transform_original_corners() const {
  const auto& rect = path_transform_original_rect_;
  return {rect.topLeft(), rect.topRight(), rect.bottomRight(), rect.bottomLeft()};
}

std::array<QPointF, 4> CanvasWidget::path_transform_quad(const std::array<QPointF, 4>& offsets) const {
  const auto affine = path_transform_affine();
  const auto corners = path_transform_original_corners();
  std::array<QPointF, 4> quad{};
  for (std::size_t i = 0; i < quad.size(); ++i) {
    quad[i] = affine.map(corners[i] + offsets[i]);
  }
  return quad;
}

bool CanvasWidget::path_transform_distorted() const noexcept {
  return std::any_of(path_transform_corner_offsets_.begin(), path_transform_corner_offsets_.end(),
                     [](QPointF offset) { return !offset.isNull(); });
}

VectorPath CanvasWidget::path_transform_preview_path() const {
  if (path_transform_distorted()) {
    // Every anchor and handle through the homography onto the corner quad, the
    // map a distorted Free Transform applies to a shape layer's path.
    const auto corners = path_transform_original_corners();
    const auto quad = path_transform_quad(path_transform_corner_offsets_);
    QTransform homography;
    if (QTransform::quadToQuad(QPolygonF({corners[0], corners[1], corners[2], corners[3]}),
                               QPolygonF({quad[0], quad[1], quad[2], quad[3]}), homography)) {
      auto preview = path_transform_original_;
      for (int s = 0; s < static_cast<int>(preview.subpaths.size()); ++s) {
        auto& anchors = preview.subpaths[static_cast<std::size_t>(s)].anchors;
        for (int a = 0; a < static_cast<int>(anchors.size()); ++a) {
          if (!path_transform_subset_.empty() && !path_transform_subset_.contains({s, a})) {
            continue;
          }
          auto& anchor = anchors[static_cast<std::size_t>(a)];
          const auto mapped = homography.map(QPointF(anchor.anchor_x, anchor.anchor_y));
          const auto mapped_in = homography.map(QPointF(anchor.in_x, anchor.in_y));
          const auto mapped_out = homography.map(QPointF(anchor.out_x, anchor.out_y));
          anchor.anchor_x = mapped.x();
          anchor.anchor_y = mapped.y();
          anchor.in_x = mapped_in.x();
          anchor.in_y = mapped_in.y();
          anchor.out_x = mapped_out.x();
          anchor.out_y = mapped_out.y();
        }
      }
      return preview;
    }
  }
  auto preview = path_transform_original_;
  for (int s = 0; s < static_cast<int>(preview.subpaths.size()); ++s) {
    auto& anchors = preview.subpaths[static_cast<std::size_t>(s)].anchors;
    for (int a = 0; a < static_cast<int>(anchors.size()); ++a) {
      if (!path_transform_subset_.empty() && !path_transform_subset_.contains({s, a})) {
        continue;
      }
      auto& anchor = anchors[static_cast<std::size_t>(a)];
      const auto mapped = path_transform_map_point(QPointF(anchor.anchor_x, anchor.anchor_y));
      const auto mapped_in = path_transform_map_point(QPointF(anchor.in_x, anchor.in_y));
      const auto mapped_out = path_transform_map_point(QPointF(anchor.out_x, anchor.out_y));
      anchor.anchor_x = mapped.x();
      anchor.anchor_y = mapped.y();
      anchor.in_x = mapped_in.x();
      anchor.in_y = mapped_in.y();
      anchor.out_x = mapped_out.x();
      anchor.out_y = mapped_out.y();
    }
  }
  return preview;
}

namespace {

// The transform box corners in document space, rotated about the rect center.
std::array<QPointF, 4> rotated_rect_corners(const QRectF& rect, double angle) {
  const auto center = rect.center();
  const double cos_a = std::cos(angle);
  const double sin_a = std::sin(angle);
  const auto rotate = [&](QPointF point) {
    const QPointF delta = point - center;
    return center + QPointF(delta.x() * cos_a - delta.y() * sin_a,
                            delta.x() * sin_a + delta.y() * cos_a);
  };
  return {rotate(rect.topLeft()), rotate(rect.topRight()), rotate(rect.bottomRight()),
          rotate(rect.bottomLeft())};
}

}  // namespace

int CanvasWidget::path_transform_corner_index(TransformHandle corner) const {
  // The box corner the affine puts nearest this handle of the normalized,
  // rotated box (a flip swaps them).
  int handle_slot = 0;
  switch (corner) {
    case TransformHandle::TopLeft:
      handle_slot = 0;
      break;
    case TransformHandle::TopRight:
      handle_slot = 1;
      break;
    case TransformHandle::BottomRight:
      handle_slot = 2;
      break;
    case TransformHandle::BottomLeft:
      handle_slot = 3;
      break;
    default:
      return -1;
  }
  const auto target = rotated_rect_corners(path_transform_current_rect_.normalized(),
                                           path_transform_angle_)[static_cast<std::size_t>(handle_slot)];
  const auto mapped = path_transform_quad({});
  int best = 0;
  double best_distance = std::numeric_limits<double>::max();
  for (int i = 0; i < 4; ++i) {
    const auto offset = mapped[static_cast<std::size_t>(i)] - target;
    const auto distance = offset.x() * offset.x() + offset.y() * offset.y();
    if (distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  return best;
}

std::array<QPointF, 4> CanvasWidget::path_transform_handle_corners() const {
  if (!path_transform_distorted()) {
    return rotated_rect_corners(path_transform_current_rect_.normalized(), path_transform_angle_);
  }
  const auto quad = path_transform_quad(path_transform_corner_offsets_);
  std::array<QPointF, 4> corners{};
  const std::array<TransformHandle, 4> handles = {TransformHandle::TopLeft, TransformHandle::TopRight,
                                                  TransformHandle::BottomRight, TransformHandle::BottomLeft};
  for (std::size_t i = 0; i < corners.size(); ++i) {
    corners[i] = quad[static_cast<std::size_t>(path_transform_corner_index(handles[i]))];
  }
  return corners;
}

CanvasWidget::TransformHandle CanvasWidget::path_transform_handle_at(QPointF widget_point) const {
  constexpr double kHandleRadiusPx = 7.0;
  const auto rect = path_transform_current_rect_.normalized();
  const auto corners = path_transform_handle_corners();
  const auto to_screen = [this](QPointF point) {
    return path_point_to_screen(point.x(), point.y());
  };
  const auto near = [&](QPointF document_point) {
    const auto screen = to_screen(document_point);
    return std::hypot(screen.x() - widget_point.x(), screen.y() - widget_point.y()) <=
           kHandleRadiusPx;
  };
  if (near(corners[0])) {
    return TransformHandle::TopLeft;
  }
  if (near(corners[1])) {
    return TransformHandle::TopRight;
  }
  if (near(corners[2])) {
    return TransformHandle::BottomRight;
  }
  if (near(corners[3])) {
    return TransformHandle::BottomLeft;
  }
  if (near((corners[0] + corners[1]) / 2.0)) {
    return TransformHandle::Top;
  }
  if (near((corners[1] + corners[2]) / 2.0)) {
    return TransformHandle::Right;
  }
  if (near((corners[2] + corners[3]) / 2.0)) {
    return TransformHandle::Bottom;
  }
  if (near((corners[3] + corners[0]) / 2.0)) {
    return TransformHandle::Left;
  }
  // Inside (in box-local space) moves; anywhere outside rotates.
  const auto document_point = document_position_f(widget_point);
  const auto center = rect.center();
  const double cos_a = std::cos(-path_transform_angle_);
  const double sin_a = std::sin(-path_transform_angle_);
  const QPointF delta = document_point - center;
  const QPointF local = center + QPointF(delta.x() * cos_a - delta.y() * sin_a,
                                         delta.x() * sin_a + delta.y() * cos_a);
  const bool inside = path_transform_distorted()
                          ? QPolygonF({corners[0], corners[1], corners[2], corners[3]})
                                .containsPoint(document_point, Qt::OddEvenFill)
                          : rect.adjusted(-1.0, -1.0, 1.0, 1.0).contains(local);
  // A band along each edge resizes that side (GitHub issue 176, the pixel
  // session's rule): kEdgeBandPx outside the line, and inside at most a sixth of
  // the shorter on-screen side, so a small box keeps its Move interior.
  constexpr double kEdgeBandPx = 6.0;
  std::array<QPointF, 4> screen{};
  for (std::size_t i = 0; i < screen.size(); ++i) {
    screen[i] = to_screen(corners[i]);
  }
  const auto side_length = [&](std::size_t a, std::size_t b) {
    return std::hypot(screen[b].x() - screen[a].x(), screen[b].y() - screen[a].y());
  };
  const auto inner_band = std::min(kEdgeBandPx, std::min(side_length(0, 1), side_length(1, 2)) / 6.0);
  const std::array<TransformHandle, 4> edges = {TransformHandle::Top, TransformHandle::Right, TransformHandle::Bottom,
                                                TransformHandle::Left};
  for (std::size_t i = 0; i < edges.size(); ++i) {
    const auto a = screen[i];
    const auto b = screen[(i + 1) % screen.size()];
    const QPointF ab = b - a;
    const auto length_squared = ab.x() * ab.x() + ab.y() * ab.y();
    if (length_squared < 1e-9) {
      continue;
    }
    const QPointF ap = widget_point - a;
    const auto t = (ap.x() * ab.x() + ap.y() * ab.y()) / length_squared;
    if (t < 0.0 || t > 1.0) {
      continue;
    }
    const auto distance = std::abs(ap.x() * ab.y() - ap.y() * ab.x()) / std::sqrt(length_squared);
    if (distance <= (inside ? inner_band : kEdgeBandPx)) {
      return edges[i];
    }
  }
  return inside ? TransformHandle::Move : TransformHandle::Rotate;
}

void CanvasWidget::apply_path_transform_cursor(QPoint widget_point, Qt::KeyboardModifiers modifiers) {
  path_transform_cursor_modifiers_ = modifiers;
  const auto rect = path_transform_current_rect_.normalized();
  const auto degrees = path_transform_angle_ * 180.0 / std::numbers::pi;
  // Mid-drag the grabbed zone keeps its cursor wherever the pointer goes.
  const bool dragging = path_transform_drag_handle_ != TransformHandle::None;
  const auto handle = dragging ? path_transform_drag_handle_ : path_transform_handle_at(QPointF(widget_point));
  // Free Transform's gesture cursors (GitHub issue 225) where the held modifiers
  // make a corner or side drag a distort, skew or perspective.
  if ((transform_handle_is_corner(handle) || transform_handle_is_edge(handle)) &&
      apply_transform_gesture_cursor(dragging ? path_transform_drag_kind_
                                              : transform_drag_kind_for_mode(handle, modifiers,
                                                                             TransformDistortMode::None))) {
    return;
  }
  if (!path_transform_distorted()) {
    if (handle == TransformHandle::Rotate) {
      setCursor(transform_rotate_cursor_at(widget_point, rect, degrees, false));  // no stem handle here
    } else {
      set_transform_cursor_for_handle(handle, degrees);
    }
    return;
  }
  // A distorted box: directions come from the true quad, as in the pixel session.
  const auto document_corners = path_transform_handle_corners();
  std::array<QPointF, 4> screen{};
  for (std::size_t i = 0; i < screen.size(); ++i) {
    screen[i] = path_point_to_screen(document_corners[i].x(), document_corners[i].y());
  }
  if (handle == TransformHandle::Rotate) {
    auto best = TransformHandle::TopLeft;
    auto best_distance = std::numeric_limits<double>::max();
    const std::array<TransformHandle, 4> corners = {TransformHandle::TopLeft, TransformHandle::TopRight,
                                                    TransformHandle::BottomRight, TransformHandle::BottomLeft};
    for (std::size_t i = 0; i < corners.size(); ++i) {
      const auto distance = std::hypot(widget_point.x() - screen[i].x(), widget_point.y() - screen[i].y());
      if (distance < best_distance) {
        best = corners[i];
        best_distance = distance;
      }
    }
    setCursor(corner_rotate_cursor(transform_quad_handle_direction(screen, best)));
    return;
  }
  if (transform_handle_is_corner(handle) || transform_handle_is_edge(handle)) {
    // Right's base direction is 0 degrees, so the handle's own direction picks the shape. It is
    // measured on screen, so the view's turn (and flip), which the helper adds, comes back off.
    set_transform_cursor_for_handle(TransformHandle::Right,
                                    view_turn().document_angle(transform_quad_handle_direction(screen, handle)));
    return;
  }
  set_transform_cursor_for_handle(handle);
}

bool CanvasWidget::handle_path_transform_press(QPointF document_point, QPointF widget_point,
                                               Qt::KeyboardModifiers modifiers) {
  path_transform_drag_handle_ = path_transform_handle_at(widget_point);
  path_transform_drag_start_rect_ = path_transform_current_rect_;
  path_transform_drag_start_document_ = document_point;
  path_transform_drag_start_angle_ = path_transform_angle_;
  // Ctrl distorts a corner or moves a side, Ctrl+Shift slides a side (skew),
  // Ctrl+Alt+Shift drags a corner in perspective: Free Transform's gestures
  // (GitHub issue 225), here on every anchor and handle (GitHub issue 248).
  path_transform_drag_kind_ =
      transform_drag_kind_for_mode(path_transform_drag_handle_, modifiers, TransformDistortMode::None);
  if (path_transform_drag_kind_ != TransformDragKind::Scale) {
    path_transform_drag_start_offsets_ = path_transform_corner_offsets_;
    const auto quad = path_transform_quad(path_transform_corner_offsets_);
    QPointF grabbed;
    if (transform_handle_is_corner(path_transform_drag_handle_)) {
      grabbed = quad[static_cast<std::size_t>(path_transform_corner_index(path_transform_drag_handle_))];
    } else {
      const auto [first, second] = transform_edge_corner_handles(path_transform_drag_handle_);
      grabbed = (quad[static_cast<std::size_t>(path_transform_corner_index(first))] +
                 quad[static_cast<std::size_t>(path_transform_corner_index(second))]) /
                2.0;
    }
    path_transform_drag_grab_offset_ = grabbed - document_point;
  }
  apply_path_transform_cursor(widget_point.toPoint(), modifiers);
  return true;
}

bool CanvasWidget::handle_path_transform_move(QMouseEvent* event, QPointF document_point) {
  if (path_transform_drag_handle_ == TransformHandle::None ||
      (event->buttons() & Qt::LeftButton) == 0) {
    return true;  // hover only
  }
  if (path_transform_drag_kind_ != TransformDragKind::Scale) {
    // The box's affine stays fixed; the travel lands in the corner offsets in the
    // original box's frame, and Alt (read live) mirrors it about the center.
    bool invertible = false;
    const auto inverse = path_transform_affine().inverted(&invertible);
    if (!invertible) {
      return true;
    }
    const auto start = path_transform_drag_start_document_ + path_transform_drag_grab_offset_;
    const auto now = document_point + path_transform_drag_grab_offset_;
    const auto [first, second] = transform_edge_corner_handles(path_transform_drag_handle_);
    const auto offsets = transform_distorted_offsets(
        path_transform_drag_kind_, path_transform_corner_index(path_transform_drag_handle_),
        {path_transform_corner_index(first), path_transform_corner_index(second)},
        inverse.map(now) - inverse.map(start), (event->modifiers() & Qt::AltModifier) != 0,
        path_transform_drag_start_offsets_, path_transform_original_corners());
    // Never fold the quad (the #225 guard): a concave, self-crossing, collapsed or
    // inside-out frame keeps the last good shape.
    const auto start_winding = transform_quad_winding(path_transform_quad(path_transform_drag_start_offsets_));
    if (const auto winding = transform_quad_winding(path_transform_quad(offsets));
        winding == 0 || (start_winding != 0 && winding != start_winding)) {
      return true;
    }
    path_transform_corner_offsets_ = offsets;
    refresh_path_transform_live_fill();
    update();
    return true;
  }
  const auto delta = document_point - path_transform_drag_start_document_;
  auto rect = path_transform_drag_start_rect_;
  switch (path_transform_drag_handle_) {
    case TransformHandle::Move:
      rect.translate(delta);
      break;
    case TransformHandle::Rotate: {
      const auto center = path_transform_drag_start_rect_.normalized().center();
      const auto start = path_transform_drag_start_document_ - center;
      const auto now = document_point - center;
      if (std::hypot(start.x(), start.y()) > 1e-6 && std::hypot(now.x(), now.y()) > 1e-6) {
        auto angle = path_transform_drag_start_angle_ +
                     std::atan2(now.y(), now.x()) - std::atan2(start.y(), start.x());
        if ((event->modifiers() & Qt::ShiftModifier) != 0) {
          constexpr double kSnap = 15.0 * 3.14159265358979323846 / 180.0;
          angle = std::round(angle / kSnap) * kSnap;
        }
        path_transform_angle_ = angle;
      }
      refresh_path_transform_live_fill();
      update();
      return true;
    }
    default: {
      // Resize in box-local axes: rotate the drag delta back so the handles
      // stay attached to the rotated box edges.
      const double cos_a = std::cos(-path_transform_drag_start_angle_);
      const double sin_a = std::sin(-path_transform_drag_start_angle_);
      QPointF local_delta(delta.x() * cos_a - delta.y() * sin_a,
                          delta.x() * sin_a + delta.y() * cos_a);
      const bool moves_left = path_transform_drag_handle_ == TransformHandle::TopLeft ||
                              path_transform_drag_handle_ == TransformHandle::Left ||
                              path_transform_drag_handle_ == TransformHandle::BottomLeft;
      const bool moves_right = path_transform_drag_handle_ == TransformHandle::TopRight ||
                               path_transform_drag_handle_ == TransformHandle::Right ||
                               path_transform_drag_handle_ == TransformHandle::BottomRight;
      const bool moves_top = path_transform_drag_handle_ == TransformHandle::TopLeft ||
                             path_transform_drag_handle_ == TransformHandle::Top ||
                             path_transform_drag_handle_ == TransformHandle::TopRight;
      const bool moves_bottom = path_transform_drag_handle_ == TransformHandle::BottomLeft ||
                                path_transform_drag_handle_ == TransformHandle::Bottom ||
                                path_transform_drag_handle_ == TransformHandle::BottomRight;
      if (transform_drag_keeps_aspect(event->modifiers()) && (moves_left || moves_right) &&
          (moves_top || moves_bottom) && std::abs(path_transform_drag_start_rect_.width()) > 1e-9 &&
          std::abs(path_transform_drag_start_rect_.height()) > 1e-9) {
        // Aspect-locked corner: one shared magnitude from the per-axis scales
        // projected onto the box diagonal, each axis keeping its own sign, as
        // in the pixel session (update_free_transform_preview), so neither
        // axis is ignored and a pull straight across the anchor mirrors that
        // axis alone.
        const double width = std::abs(path_transform_drag_start_rect_.width());
        const double height = std::abs(path_transform_drag_start_rect_.height());
        const double scale_x = 1.0 + (moves_left ? -local_delta.x() : local_delta.x()) / width;
        const double scale_y = 1.0 + (moves_top ? -local_delta.y() : local_delta.y()) / height;
        const double magnitude = (std::abs(scale_x) * width * width + std::abs(scale_y) * height * height) /
                                 (width * width + height * height);
        const double factor_x = scale_x < 0.0 ? -magnitude : magnitude;
        const double factor_y = scale_y < 0.0 ? -magnitude : magnitude;
        local_delta.setX((moves_left ? -1.0 : 1.0) * (factor_x - 1.0) * width);
        local_delta.setY((moves_top ? -1.0 : 1.0) * (factor_y - 1.0) * height);
      }
      if (moves_left) {
        rect.setLeft(rect.left() + local_delta.x());
      }
      if (moves_right) {
        rect.setRight(rect.right() + local_delta.x());
      }
      if (moves_top) {
        rect.setTop(rect.top() + local_delta.y());
      }
      if (moves_bottom) {
        rect.setBottom(rect.bottom() + local_delta.y());
      }
      break;
    }
  }
  path_transform_current_rect_ = rect;
  refresh_path_transform_live_fill();
  update();
  return true;
}

bool CanvasWidget::handle_path_transform_key(QKeyEvent* event) {
  switch (event->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
      commit_path_transform();
      return true;
    case Qt::Key_Escape:
      cancel_path_transform();
      return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: {
      const double step = (event->modifiers() & Qt::ShiftModifier) != 0 ? 10.0 : 1.0;
      path_transform_current_rect_.translate(
          event->key() == Qt::Key_Left    ? -step
          : event->key() == Qt::Key_Right ? step
                                          : 0.0,
          event->key() == Qt::Key_Up     ? -step
          : event->key() == Qt::Key_Down ? step
                                         : 0.0);
      refresh_path_transform_live_fill();
      update();
      return true;
    }
    default:
      return false;
  }
}

void CanvasWidget::commit_path_transform() {
  if (!path_transform_active_) {
    return;
  }
  const bool changed = path_transform_current_rect_ != path_transform_original_rect_ ||
                       path_transform_angle_ != 0.0 || path_transform_distorted();
  auto transformed = path_transform_preview_path();
  const auto touched_groups = path_transform_touched_groups(transformed);
  // The live fill's writes were un-armed: put the original back so the undo
  // snapshot the commit arms holds it, then apply the result as one edit.
  restore_path_transform_owner();
  path_transform_active_ = false;
  path_transform_drag_handle_ = TransformHandle::None;
  if (changed) {
    path_edit_undo_armed_ = false;
    apply_path_edit(std::move(transformed), tr("Transform path"), touched_groups);
    path_edit_undo_armed_ = false;
    if (status_callback_) {
      status_callback_(tr("Transformed the path"));
    }
  }
  path_transform_original_ = VectorPath{};
  path_transform_subset_.clear();
  update_tool_cursor();
  update();
}

std::vector<int> CanvasWidget::path_transform_touched_groups(const VectorPath& transformed) const {
  // Direct edits drop the touched groups' live-shape annotations
  // (keyShapeInvalidated); collect the groups the transform touched.
  std::vector<int> touched_groups;
  for (int s = 0; s < static_cast<int>(transformed.subpaths.size()); ++s) {
    const auto& subpath = transformed.subpaths[static_cast<std::size_t>(s)];
    bool touched = path_transform_subset_.empty();
    if (!touched) {
      for (const auto& key : path_transform_subset_) {
        if (key.first == s) {
          touched = true;
          break;
        }
      }
    }
    if (touched && std::find(touched_groups.begin(), touched_groups.end(), subpath.shape_group) ==
                       touched_groups.end()) {
      touched_groups.push_back(subpath.shape_group);
    }
  }
  return touched_groups;
}

void CanvasWidget::refresh_path_transform_live_fill() {
  if (!path_transform_active_ || !path_transform_owner_snapshot_.has_value() || document_ == nullptr ||
      document_ != path_transform_owner_document_) {
    return;  // work paths and saved paths have no fill: the outline preview is all
  }
  auto preview = path_transform_preview_path();
  if (path_transform_live_path_.has_value() && *path_transform_live_path_ == preview) {
    return;
  }
  // One layer's re-raster per change, un-armed (the Direct Select drag cost);
  // the commit restores and re-applies it as the session's one undo entry.
  const auto touched_groups = path_transform_touched_groups(preview);
  path_transform_live_path_ = preview;
  replace_path_edit_target(std::move(preview), touched_groups);
}

void CanvasWidget::restore_path_transform_owner() {
  const auto snapshot = std::move(path_transform_owner_snapshot_);
  const auto written = std::move(path_transform_live_path_);
  path_transform_owner_snapshot_.reset();
  path_transform_live_path_.reset();
  if (!snapshot.has_value() || !written.has_value() || document_ == nullptr ||
      document_ != path_transform_owner_document_) {
    return;
  }
  auto* layer = document_->find_layer(snapshot->id());
  if (layer == nullptr) {
    return;
  }
  // Only while the layer still holds the session's last write: anything that
  // replaced it meanwhile (a history restore) wins.
  const auto& current = std::as_const(*layer);
  const auto* current_path = path_transform_owner_is_mask_
                                 ? (current.vector_mask() != nullptr ? &current.vector_mask()->path : nullptr)
                                 : (current.vector_shape() != nullptr ? &current.vector_shape()->path : nullptr);
  if (current_path == nullptr || *current_path != *written) {
    return;
  }
  const auto old_effect_rect = to_qrect(layer_bounds_with_effects(current, current.bounds()));
  *layer = *snapshot;
  document_changed_effect_bounds(old_effect_rect.united(
      to_qrect(layer_bounds_with_effects(std::as_const(*layer), std::as_const(*layer).bounds()))));
  if (path_edited_callback_) {
    path_edited_callback_();
  }
}

void CanvasWidget::cancel_path_transform() {
  if (!path_transform_active_) {
    return;
  }
  restore_path_transform_owner();
  path_transform_active_ = false;
  path_transform_drag_handle_ = TransformHandle::None;
  path_transform_original_ = VectorPath{};
  path_transform_subset_.clear();
  if (status_callback_) {
    status_callback_(tr("Cancelled the path transform"));
  }
  update_tool_cursor();
  update();
}

void CanvasWidget::draw_path_transform_overlay(QPainter& painter) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QColor accent = path_overlay_accent();

  // The transformed path outline.
  const auto preview = path_transform_preview_path();
  QPainterPath outline;
  for (const auto& subpath : preview.subpaths) {
    if (subpath.anchors.empty()) {
      continue;
    }
    outline.moveTo(path_point_to_screen(subpath.anchors[0].anchor_x, subpath.anchors[0].anchor_y));
    const auto anchor_count = subpath.anchors.size();
    const auto segment_count = subpath.closed ? anchor_count : anchor_count - 1;
    for (std::size_t i = 0; i < segment_count; ++i) {
      const auto& a = subpath.anchors[i];
      const auto& b = subpath.anchors[(i + 1) % anchor_count];
      outline.cubicTo(path_point_to_screen(a.out_x, a.out_y), path_point_to_screen(b.in_x, b.in_y),
                      path_point_to_screen(b.anchor_x, b.anchor_y));
    }
  }
  painter.setPen(QPen(accent, 1.2));
  painter.setBrush(Qt::NoBrush);
  painter.drawPath(outline);

  // The box (rotated, or the distorted quad) and its eight handles.
  const auto corners = path_transform_handle_corners();
  QPolygonF box;
  for (const auto& corner : corners) {
    box << path_point_to_screen(corner.x(), corner.y());
  }
  painter.setPen(QPen(theme().canvas_layer_selection_border, 1.0, Qt::DashLine));
  painter.drawPolygon(box);
  painter.setPen(QPen(QColor(30, 34, 40), 1.0));
  painter.setBrush(QBrush(QColor(245, 248, 252)));
  const auto draw_handle = [&](QPointF document_point) {
    const auto screen = path_point_to_screen(document_point.x(), document_point.y());
    painter.drawRect(QRectF(screen.x() - 3.0, screen.y() - 3.0, 6.0, 6.0));
  };
  for (std::size_t i = 0; i < corners.size(); ++i) {
    draw_handle(corners[i]);
    draw_handle((corners[i] + corners[(i + 1) % corners.size()]) / 2.0);
  }
  painter.restore();
}

}  // namespace patchy::ui
