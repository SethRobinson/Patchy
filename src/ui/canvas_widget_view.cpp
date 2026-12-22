// CanvasWidget's view implementation, split out of canvas_widget.cpp: the
// zoom accessors and zoom/fit/center commands, spacebar and pen panning,
// pan constraining and view-changed notification, the wheel-zoom setting,
// widget/document coordinate mapping, and the Zoom tool's drag preview and
// pen zoom drag. Pure function moves from canvas_widget.cpp; behavior must
// stay identical.

#include "ui/canvas_widget.hpp"

#include "core/smart_object.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget_shared.hpp"
#include "ui/tool_modifier_style.hpp"
#include "ui/view_zoom_gestures.hpp"

#include <QApplication>
#include <QColor>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QRegion>
#include <QScrollBar>
#include <QString>
#include <QVariant>
#include <QWidget>
#include <QWindow>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

namespace patchy::ui {

namespace {

constexpr double kMinZoom = 0.0001;  // 0.01%, Photoshop's floor: a grid of artboards fits the window
// Zooming out stops once the canvas's longer side would be shorter than this many screen
// pixels (the zoom is never forced above 100% for it), so a small canvas stays a visible
// speck: 0.01% is reached only by documents 80000 pixels or longer (GitHub issue 865).
constexpr double kMinimumCanvasLongSideScreenPixels = 8.0;
constexpr double kMaxZoom = 128.0;
// One pixel of drag-zoom travel (the pen ZoomCanvas button vertically, Scrubby
// Zoom horizontally) multiplies the zoom by kZoomDragFactorPerPixel
// (view_zoom_gestures.hpp, shared with the dialog previews): about 70 px doubles it.
constexpr double kMinimumVisibleDocumentFraction = 0.10;
// The pan limit keeps at least this many screen pixels of the canvas in the view area on
// each axis, or the whole canvas when it is smaller (GitHub issue 865).
constexpr double kMinimumVisibleScreenPixels = 16.0;
constexpr int kScrollBarSingleStep = 20;
// Fit on Screen's and the Zoom-tool marquee's margin, per side of the view area.
// Just enough to keep edge handles and marching ants clear of the rulers and
// scroll bars (GitHub issue 585).
constexpr double kFitMarginPerSide = 10.0;

// The allowed range per axis for the start of the kept box (kept_view_box), in widget
// coordinates: at least 16 screen pixels or 10% of the box (or of the view area, whichever
// is smaller), and the whole box when it is smaller than that, stay inside the view area,
// the part of the widget the rulers and scroll bars leave free (GitHub issue 865). The
// scroll bars derive their range from the same rule so bar scrolling and hand-tool panning
// can never disagree.
struct PanAxisRange {
  double minimum;
  double maximum;
};

PanAxisRange pan_axis_range(double area_start, double area_span, double kept_span) noexcept {
  const auto minimum_visible =
      std::min({kept_span, area_span,
                std::max(kMinimumVisibleScreenPixels,
                         std::min(area_span, kept_span) * kMinimumVisibleDocumentFraction)});
  return {area_start + minimum_visible - kept_span, area_start + area_span - minimum_visible};
}

double constrained_kept_axis(double start, double area_start, double area_span, double kept_span) noexcept {
  if (!std::isfinite(start) || area_span <= 0.0 || kept_span <= 0.0) {
    return start;
  }

  const auto range = pan_axis_range(area_start, area_span, kept_span);
  return std::clamp(start, range.minimum, range.maximum);
}

// The part of the canvas the pan limit keeps in view: an axis-aligned box, `offset` from
// `pan`. Upright, flipped or turned by a right angle it is the canvas itself. At any other
// angle it is the bounding box shrunk about its center until its corners lie on the turned
// canvas, so the strip kept on screen is canvas, never an empty corner of the bounding box.
struct KeptBox {
  QPointF offset;
  QSizeF size;
};

KeptBox kept_view_box(const CanvasViewTransform& view, QSizeF document_size) noexcept {
  const auto extent = view.extent();
  const auto bounds = view.bounds_offset();
  const auto zoom = view.zoom();
  const auto across = view.map_vector_to_widget(QPointF(1.0, 0.0));
  const auto cosine = zoom > 0.0 ? std::abs(across.x()) / zoom : 1.0;
  const auto sine = zoom > 0.0 ? std::abs(across.y()) / zoom : 0.0;
  if (sine < 1e-9 || cosine < 1e-9 || extent.width() <= 0.0 || extent.height() <= 0.0) {
    return {bounds, extent};
  }
  // A box of half sizes (k * hw, k * hh) about the center lies inside the turned canvas
  // (W by H on screen) when its corners do: k * (hw|c| + hh|s|) <= W / 2 and
  // k * (hw|s| + hh|c|) <= H / 2.
  const auto half_width = extent.width() / 2.0;
  const auto half_height = extent.height() / 2.0;
  const auto scale = std::clamp(
      std::min(zoom * document_size.width() / 2.0 / (half_width * cosine + half_height * sine),
               zoom * document_size.height() / 2.0 / (half_width * sine + half_height * cosine)),
      0.0, 1.0);
  const QSizeF size(extent.width() * scale, extent.height() * scale);
  return {bounds + QPointF((extent.width() - size.width()) / 2.0, (extent.height() - size.height()) / 2.0), size};
}

// The pan that centers the (rotated) document's bounding box in `area`.
QPointF centered_pan(const QRectF& area, const CanvasViewTransform& view) noexcept {
  const auto extent = view.extent();
  const auto offset = view.bounds_offset();
  return QPointF(area.left() + (area.width() - extent.width()) / 2.0 - offset.x(),
                 area.top() + (area.height() - extent.height()) / 2.0 - offset.y());
}

}  // namespace

double CanvasWidget::zoom() const noexcept {
  return zoom_;
}

CanvasViewTransform CanvasWidget::view_transform() const noexcept {
  const QSizeF document_size = document_ != nullptr ? QSizeF(document_->width(), document_->height()) : QSizeF();
  const bool upright_frame = upright_overlay_depth_ > 0;
  const auto angle = upright_frame ? 0.0 : view_rotation_degrees_;
  return CanvasViewTransform(zoom_, pan_, angle, document_size, !upright_frame && view_flipped_horizontally_,
                             !upright_frame && view_flipped_vertically_);
}

CanvasViewTransform CanvasWidget::view_turn() const noexcept {
  return CanvasViewTransform(1.0, QPointF(), view_rotation_degrees_, QSizeF(), view_flipped_horizontally_,
                             view_flipped_vertically_);
}

bool CanvasWidget::view_axis_aligned() const noexcept {
  return upright_overlay_depth_ > 0 || !view_turned();
}

CanvasWidget::UprightOverlayScope::UprightOverlayScope(const CanvasWidget& canvas, QPainter* painter)
    : canvas_(canvas), active_(canvas.view_turned()) {
  if (!active_) {
    return;
  }
  // Only the outermost scope turns the painter; a nested one is already in the frame.
  if (painter != nullptr && canvas_.upright_overlay_depth_ == 0) {
    painter_ = painter;
    painter_->save();
    painter_->setTransform(canvas_.upright_overlay_to_widget(), true);
  }
  ++canvas_.upright_overlay_depth_;
}

CanvasWidget::UprightOverlayScope::~UprightOverlayScope() {
  if (!active_) {
    return;
  }
  --canvas_.upright_overlay_depth_;
  if (painter_ != nullptr) {
    painter_->restore();
  }
}

QTransform CanvasWidget::upright_overlay_to_widget() const {
  if (!view_turned()) {
    return {};
  }
  // The rotated (or flipped) view is the upright one turned about the document origin's
  // screen point.
  const auto turn = view_turn().to_widget();
  return QTransform::fromTranslate(-pan_.x(), -pan_.y()) * turn * QTransform::fromTranslate(pan_.x(), pan_.y());
}

QPointF CanvasWidget::upright_overlay_point(QPointF widget_point) const {
  if (!view_turned() || upright_overlay_depth_ > 0) {
    return widget_point;
  }
  return pan_ + view_turn().map_vector_to_document(widget_point - pan_);
}

QPoint CanvasWidget::upright_overlay_point(QPoint widget_point) const {
  return upright_overlay_point(QPointF(widget_point)).toPoint();
}

QRect CanvasWidget::overlay_view_rect() const {
  return overlay_exposed_rect(rect());
}

QRect CanvasWidget::overlay_exposed_rect(QRect exposed_rect) const {
  if (!view_turned() || upright_overlay_depth_ == 0) {
    return exposed_rect;
  }
  return upright_overlay_to_widget().inverted().mapRect(QRectF(exposed_rect)).toAlignedRect().adjusted(-1, -1, 1, 1);
}

double CanvasWidget::view_rotation() const noexcept {
  // The user's angle: without the turn a Crop session adds to keep its box upright
  // (GitHub issue 699). The two are the same number whenever no such session runs.
  return view_user_rotation_degrees_;
}

void CanvasWidget::set_view_rotation(double degrees) {
  finish_zoom_animation();
  view_user_rotation_degrees_ = CanvasViewTransform::normalized_angle(degrees);
  const auto angle =
      crop_view_turn_degrees_ == 0.0
          ? view_user_rotation_degrees_
          : CanvasViewTransform::normalized_angle(view_user_rotation_degrees_ + crop_view_turn_degrees_);
  if (angle == view_rotation_degrees_) {
    return;
  }
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0) {
    view_rotation_degrees_ = angle;
    update();
    notify_view_changed();
    return;
  }
  // Pivot on the view area's center: the document point there stays there.
  const auto pivot = view_content_rect().center();
  const auto document_anchor = view_transform().map_to_document(pivot);
  view_rotation_degrees_ = angle;
  pan_ = view_transform().pan_placing(document_anchor, pivot);
  constrain_pan();
  update_tool_cursor();
  update();
  notify_view_changed();
}

void CanvasWidget::set_view_flipped_horizontally(bool flipped) {
  set_view_turn(view_user_rotation_degrees_, flipped, view_flipped_vertically_);
}

void CanvasWidget::set_view_flipped_vertically(bool flipped) {
  set_view_turn(view_user_rotation_degrees_, view_flipped_horizontally_, flipped);
}

void CanvasWidget::reset_view_turn() {
  set_view_turn(0.0, false, false);
}

void CanvasWidget::set_view_turn(double user_degrees, bool flip_horizontal, bool flip_vertical) {
  const auto user_angle = CanvasViewTransform::normalized_angle(user_degrees);
  if (user_angle == view_user_rotation_degrees_ && flip_horizontal == view_flipped_horizontally_ &&
      flip_vertical == view_flipped_vertically_) {
    return;
  }
  finish_zoom_animation();
  const bool has_document = document_ != nullptr && document_->width() > 0 && document_->height() > 0;
  // Turn and mirror about the view area's center: the document point there stays there.
  const auto pivot = view_content_rect().center();
  const auto document_anchor = has_document ? view_transform().map_to_document(pivot) : QPointF();
  view_user_rotation_degrees_ = user_angle;
  view_flipped_horizontally_ = flip_horizontal;
  view_flipped_vertically_ = flip_vertical;
  // Move Image Under Crop Box turns the view the other way while mirrored.
  crop_view_turn_degrees_ = crop_view_follow_turn();
  view_rotation_degrees_ =
      crop_view_turn_degrees_ == 0.0
          ? view_user_rotation_degrees_
          : CanvasViewTransform::normalized_angle(view_user_rotation_degrees_ + crop_view_turn_degrees_);
  if (has_document) {
    pan_ = view_transform().pan_placing(document_anchor, pivot);
    constrain_pan();
    update_tool_cursor();
  }
  update();
  notify_view_changed();
}

double CanvasWidget::view_zoom() const noexcept {
  return zoom_ * devicePixelRatioF();
}

void CanvasWidget::set_view_zoom(double view_zoom) {
  set_zoom(view_zoom / std::max(0.01, devicePixelRatioF()));
}

void CanvasWidget::set_view_zoom_centered(double view_zoom) {
  set_zoom_centered(view_zoom / std::max(0.01, devicePixelRatioF()));
}

double CanvasWidget::minimum_view_zoom() const noexcept {
  if (document_ == nullptr) {
    return kMinZoom;
  }
  const auto longest = std::max(document_->width(), document_->height());
  if (longest <= 0) {
    return kMinZoom;
  }
  // Screen pixels are logical: the longer side is 8 of them at this view zoom.
  const auto ratio = std::max(0.01, devicePixelRatioF());
  return std::clamp(kMinimumCanvasLongSideScreenPixels * ratio / static_cast<double>(longest), kMinZoom, 1.0);
}

double CanvasWidget::clamp_logical_zoom(double logical_zoom) const noexcept {
  const auto ratio = std::max(0.01, devicePixelRatioF());
  return std::clamp(logical_zoom * ratio, minimum_view_zoom(), kMaxZoom) / ratio;
}

void CanvasWidget::set_zoom(double zoom) {
  finish_zoom_animation();
  const auto clamped = clamp_logical_zoom(zoom);
  if (std::abs(clamped - zoom_) < 0.0001) {
    return;
  }
  zoom_ = clamped;
  constrain_pan();
  update_tool_cursor();
  update();
  notify_view_changed();
}

void CanvasWidget::set_zoom_centered(double zoom) {
  finish_zoom_animation();
  const auto clamped = clamp_logical_zoom(zoom);
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0) {
    set_zoom(clamped);
    return;
  }
  ZoomTraceScope trace("zoom_step", zoom_);
  const auto area = view_content_rect();
  const auto viewport_center = area.center();
  // Anchor the document point under the viewport center, clamped to the
  // document bounds: when a geometry change left the view off-center, a raw
  // center anchor can sit in the grey margin and pin empty space, pushing the
  // document almost entirely off screen at the new zoom.
  const auto center_point = view_transform().map_to_document(viewport_center);
  const QPointF document_anchor(std::clamp(center_point.x(), 0.0, static_cast<double>(document_->width())),
                                std::clamp(center_point.y(), 0.0, static_cast<double>(document_->height())));
  const auto old_zoom = zoom_;
  const auto old_pan = pan_;
  zoom_ = clamped;
  pan_ = view_transform().pan_placing(document_anchor, viewport_center);
  // Photoshop's scroll model, applied per axis at preset time: a document
  // that fits the window is centered, and one that overflows never shows grey
  // past its edges (hand-tool overscroll stays free afterwards).
  // Both measured in the view area, so neither the rulers nor the scroll bars
  // cover a document edge. A rotated view applies the rule to the document's
  // bounding box.
  const auto view = view_transform();
  const auto extent = view.extent();
  const auto offset = view.bounds_offset();
  const auto document_width = extent.width();
  const auto document_height = extent.height();
  if (document_width <= area.width()) {
    pan_.setX(area.left() + (area.width() - document_width) / 2.0 - offset.x());
  } else {
    pan_.setX(std::clamp(pan_.x() + offset.x(), area.right() - document_width, area.left()) - offset.x());
  }
  if (document_height <= area.height()) {
    pan_.setY(area.top() + (area.height() - document_height) / 2.0 - offset.y());
  } else {
    pan_.setY(std::clamp(pan_.y() + offset.y(), area.bottom() - document_height, area.top()) - offset.y());
  }
  constrain_pan();
  if (std::abs(old_zoom - zoom_) < 0.0001 && (pan_ - old_pan).manhattanLength() < 0.01) {
    return;
  }
  update_tool_cursor();
  update();
  notify_view_changed();
}

void CanvasWidget::zoom_at_widget_point(QPointF widget_position, double factor) {
  ZoomTraceScope trace("zoom_step", zoom_);
  if (factor <= 0.0 || !std::isfinite(factor)) {
    return;
  }
  finish_zoom_animation();
  const auto document_anchor = view_transform().map_to_document(widget_position);
  const auto old_zoom = zoom_;
  zoom_ = clamp_logical_zoom(zoom_ * factor);
  if (std::abs(old_zoom - zoom_) < 0.0001) {
    return;
  }
  pan_ = view_transform().pan_placing(document_anchor, widget_position);
  constrain_pan();
  update_tool_cursor();
  update();
  notify_view_changed();
}

namespace {

// Tests pin the smooth-zoom duration; unset, a windowed session animates and an
// offscreen one (the test suites, headless runs) lands at once.
std::optional<int>& zoom_animation_duration_override() {
  static std::optional<int> duration;
  return duration;
}

}  // namespace

bool CanvasWidget::accepts_touchpad_manipulation() const noexcept {
  return document_ != nullptr && !processing_render_wait_active_ && !view_gesture_blocked_by_pointer();
}

void CanvasWidget::apply_touchpad_manipulation(QPointF pan_delta, double zoom_factor, QPointF anchor_widget) {
  if (!accepts_touchpad_manipulation()) {
    return;
  }
  if (zoom_factor > 0.0 && std::isfinite(zoom_factor) && zoom_factor != 1.0) {
    zoom_at_widget_point(anchor_widget, zoom_factor);
    return;
  }
  if (pan_delta.isNull()) {
    return;
  }
  finish_zoom_animation();
  const auto old_pan = pan_;
  pan_ += pan_delta;
  constrain_pan();
  if (pan_ != old_pan) {
    update();
    notify_view_changed();
  }
}

int CanvasWidget::zoom_animation_duration_ms() const {
  if (const auto& pinned = zoom_animation_duration_override(); pinned.has_value()) {
    return *pinned;
  }
#ifdef Q_OS_WASM
  // On a slow view the intermediate backing stores cannot reach the browser before
  // the glide ends. Put the requested zoom in the first available frame.
  constexpr int frame_budget_ms = 17;
  return last_view_paint_ms_ >= frame_budget_ms ? 0 : kZoomAnimationMs / 2;
#else
  static const bool offscreen =
      QGuiApplication::platformName().compare(QStringLiteral("offscreen"), Qt::CaseInsensitive) == 0;
  return offscreen ? 0 : kZoomAnimationMs;
#endif
}

void CanvasWidget::set_zoom_animation_duration_for_testing(std::optional<int> milliseconds) {
  zoom_animation_duration_override() = milliseconds;
}

namespace {

std::optional<CanvasWidget::ZoomAnimationDriver>& zoom_animation_driver_override() {
  static std::optional<CanvasWidget::ZoomAnimationDriver> driver;
  return driver;
}

}  // namespace

CanvasWidget::ZoomAnimationDriver CanvasWidget::zoom_animation_driver() {
  if (const auto& pinned = zoom_animation_driver_override(); pinned.has_value()) {
    return *pinned;
  }
#ifdef Q_OS_WASM
  return ZoomAnimationDriver::WindowUpdates;
#else
  return ZoomAnimationDriver::Timer;
#endif
}

void CanvasWidget::set_zoom_animation_driver_for_testing(std::optional<ZoomAnimationDriver> driver) {
  zoom_animation_driver_override() = driver;
}

bool CanvasWidget::request_navigation_frame() {
  auto* handle = window()->windowHandle();
  if (handle == nullptr) {
    return false;
  }
  navigation_frame_window_ = handle;
  handle->requestUpdate();
  return true;
}

void CanvasWidget::schedule_zoom_animation_frame() {
  if (zoom_animation_driver() == ZoomAnimationDriver::WindowUpdates) {
    // The next frame the window shows: in the web build Qt asks the browser for an
    // animation frame, so the step before it has reached the page by then. The request
    // arrives as an UpdateRequest for the window, which eventFilter takes.
    if (request_navigation_frame()) {
      zoom_animation_timer_.stop();
      return;
    }
  }
  if (!zoom_animation_timer_.isActive()) {
    zoom_animation_timer_.start(kZoomAnimationTickMs, Qt::PreciseTimer, this);
  }
}

bool CanvasWidget::zoom_animation_active() const noexcept {
  return zoom_animation_.active;
}

void CanvasWidget::zoom_at_widget_point_animated(QPointF widget_position, double factor) {
  const auto duration = zoom_animation_duration_ms();
  if (duration <= 0) {
    zoom_at_widget_point(widget_position, factor);
    return;
  }
  if (factor <= 0.0 || !std::isfinite(factor)) {
    return;
  }
  // Where the plain step lands, worked out the way zoom_at_widget_point does but from the
  // step still on its way when one is running, so a burst of notches ends exactly where
  // the same notches end without the animation. The view shown now is where this one starts.
  const auto shown_zoom = zoom_;
  const auto shown_pan = pan_;
  if (zoom_animation_.active) {
    zoom_ = zoom_animation_.target_zoom;
    pan_ = zoom_animation_.target_pan;
  }
  const auto document_anchor = view_transform().map_to_document(widget_position);
  const auto old_zoom = zoom_;
  zoom_ = clamp_logical_zoom(zoom_ * factor);
  if (std::abs(old_zoom - zoom_) < 0.0001) {
    // At a zoom limit: nothing new to reach, and a running step keeps going.
    zoom_ = shown_zoom;
    pan_ = shown_pan;
    return;
  }
  pan_ = view_transform().pan_placing(document_anchor, widget_position);
  constrain_pan();
  zoom_animation_.target_zoom = zoom_;
  zoom_animation_.target_pan = pan_;
  zoom_ = shown_zoom;
  pan_ = shown_pan;
  zoom_animation_.start_zoom = shown_zoom;
  zoom_animation_.start_pan = shown_pan;
  zoom_animation_.shown_zoom = shown_zoom;
  zoom_animation_.shown_pan = shown_pan;
  zoom_animation_.duration_ms = duration;
  zoom_animation_.active = true;
  zoom_animation_.clock.start();
  zoom_animation_.steps = 0;
  zoom_animation_.last_step_ms = 0;
  schedule_zoom_animation_frame();
}

void CanvasWidget::advance_zoom_animation() {
  if (!zoom_animation_.active) {
    zoom_animation_timer_.stop();
    return;
  }
  const auto elapsed = zoom_animation_.clock.elapsed();
  auto progress = static_cast<double>(elapsed) / static_cast<double>(std::max(1, zoom_animation_.duration_ms));
  // Paced by the window's frames (the web build), a frame that took more than half the
  // glide to show means two or three frames in all: the glide would only delay the zoom,
  // so the next frame is the last. The timer mode keeps its steps whatever they cost.
  if (!navigation_frame_window_.isNull() && zoom_animation_.steps > 0 &&
      (elapsed - zoom_animation_.last_step_ms) * 2 > zoom_animation_.duration_ms) {
    progress = 1.0;
  }
  ++zoom_animation_.steps;
  zoom_animation_.last_step_ms = elapsed;
  apply_zoom_animation_progress(progress);
}

void CanvasWidget::finish_zoom_animation() {
  if (zoom_animation_.active) {
    apply_zoom_animation_progress(1.0);
  }
}

void CanvasWidget::step_zoom_animation_for_testing(double progress) {
  if (zoom_animation_.active) {
    apply_zoom_animation_progress(progress);
  }
}

void CanvasWidget::apply_zoom_animation_progress(double progress) {
  auto& animation = zoom_animation_;
  if (!animation.active) {
    return;
  }
  if (zoom_ != animation.shown_zoom || pan_ != animation.shown_pan) {
    // Something else placed the view since the last frame (every view command finishes
    // the animation first; this is the net under the ones that do not): its view stands.
    animation.active = false;
    zoom_animation_timer_.stop();
    return;
  }
  if (progress >= 1.0) {
    zoom_ = animation.target_zoom;
    pan_ = animation.target_pan;
    animation.active = false;
    zoom_animation_timer_.stop();
  } else {
    // Ease out, and scale about the one widget point the start and the end views agree
    // on: every frame is then a plain zoom about that point and the last lands on the
    // target without a jump. The view maps a document point d to pan + zoom * R(d).
    const auto t = std::clamp(progress, 0.0, 1.0);
    const auto eased = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
    const auto zoom_ratio = animation.target_zoom / animation.start_zoom;
    if (std::abs(zoom_ratio - 1.0) < 1e-9) {
      zoom_ = animation.target_zoom;
      pan_ = animation.start_pan + (animation.target_pan - animation.start_pan) * eased;
    } else {
      const auto fixed_point = (animation.target_pan - animation.start_pan * zoom_ratio) / (1.0 - zoom_ratio);
      const auto scale = std::pow(zoom_ratio, eased);
      zoom_ = animation.start_zoom * scale;
      pan_ = fixed_point + (animation.start_pan - fixed_point) * scale;
    }
  }
  animation.shown_zoom = zoom_;
  animation.shown_pan = pan_;
  update_tool_cursor();
  update();
  notify_view_changed();
}

QRectF CanvasWidget::view_content_rect() const {
  const auto left = rulers_visible_ ? kLeftRulerWidth : 0;
  const auto top = rulers_visible_ ? kTopRulerHeight : 0;
  // The bars are shown whenever a document is open (sync_scroll_bars) and take
  // the same sizeHint thickness there, so a Fill that overflows one axis does
  // not bring a bar in afterwards.
  int right = 0;
  int bottom = 0;
  if (document_ != nullptr && document_->width() > 0 && document_->height() > 0 &&
      vertical_scroll_bar_ != nullptr && horizontal_scroll_bar_ != nullptr) {
    right = std::max(1, vertical_scroll_bar_->sizeHint().width());
    bottom = std::max(1, horizontal_scroll_bar_->sizeHint().height());
  }
  return QRectF(left, top, std::max(1, width() - left - right), std::max(1, height() - top - bottom));
}

bool CanvasWidget::scroll_bar_at(QPoint widget_point) const {
  for (const auto* bar : {horizontal_scroll_bar_, vertical_scroll_bar_}) {
    if (bar != nullptr && bar->isVisible() && bar->geometry().contains(widget_point)) {
      return true;
    }
  }
  return false;
}

namespace {

// Dynamic properties on a child clip_child_to_view keeps inside the view.
constexpr const char* kViewClippedChildProperty = "patchy.viewClippedChild";
constexpr const char* kViewClipShapeProperty = "patchy.viewClipShape";

}  // namespace

void CanvasWidget::clip_child_to_view(QWidget& child, std::optional<QRegion> shape) {
  if (child.parentWidget() != this) {
    return;
  }
  if (!child.property(kViewClippedChildProperty).toBool()) {
    child.setProperty(kViewClippedChildProperty, true);
    // Moves and resizes re-apply the clip (eventFilter), whoever placed the child.
    child.installEventFilter(this);
  }
  child.setProperty(kViewClipShapeProperty,
                    shape.has_value() && !shape->isEmpty() ? QVariant::fromValue(*shape) : QVariant());
  apply_view_clip(child);
}

void CanvasWidget::apply_view_clip(QWidget& child) const {
  const auto stored = child.property(kViewClipShapeProperty);
  const bool shaped = stored.isValid();
  const QRegion shape = shaped ? stored.value<QRegion>() : QRegion(child.rect());
  const auto view = view_content_rect().toAlignedRect().translated(-child.pos());
  const QRegion visible = shape.intersected(view);
  if (!shaped && view.contains(child.rect())) {
    child.clearMask();
  } else if (visible.isEmpty()) {
    // An empty mask would show the whole child. Hiding it is no answer either: the editor
    // would lose focus and end the session, a handle being dragged would drop its drag.
    child.setMask(QRegion(-1, -1, 1, 1));
  } else {
    child.setMask(visible);
  }
}

void CanvasWidget::reclip_children_to_view() const {
  for (auto* child : findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (child->property(kViewClippedChildProperty).toBool()) {
      apply_view_clip(*child);
    }
  }
}

double CanvasWidget::fit_logical_zoom() const {
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return 0.0;
  }
  const auto area = view_content_rect();
  const auto available_width = std::max(1.0, area.width() - 2.0 * kFitMarginPerSide);
  const auto available_height = std::max(1.0, area.height() - 2.0 * kFitMarginPerSide);
  const auto unit_extent = CanvasViewTransform(1.0, QPointF(), view_rotation_degrees_,
                                               QSizeF(document_->width(), document_->height()))
                               .extent();
  return clamp_logical_zoom(
      std::min(available_width / unit_extent.width(), available_height / unit_extent.height()));
}

void CanvasWidget::fit_to_view() {
  finish_zoom_animation();
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return;
  }

  const auto area = view_content_rect();
  zoom_ = fit_logical_zoom();
  pan_ = centered_pan(area, view_transform());
  constrain_pan();
  update();
  notify_view_changed();
}

void CanvasWidget::fit_to_view_without_enlarging() {
  finish_zoom_animation();
  fit_to_view();
  if (document_ != nullptr && view_zoom() > 1.0) {
    set_view_zoom(1.0);
    center_document_in_view();
  }
}

void CanvasWidget::fill_to_view() {
  finish_zoom_animation();
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return;
  }

  const auto area = view_content_rect();
  const auto unit_extent = CanvasViewTransform(1.0, QPointF(), view_rotation_degrees_,
                                               QSizeF(document_->width(), document_->height()))
                               .extent();
  zoom_ = clamp_logical_zoom(std::max(area.width() / unit_extent.width(), area.height() / unit_extent.height()));
  pan_ = centered_pan(area, view_transform());
  constrain_pan();
  update();
  notify_view_changed();
}

void CanvasWidget::center_document_in_view() {
  finish_zoom_animation();
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return;
  }

  const auto area = view_content_rect();
  pan_ = centered_pan(area, view_transform());
  constrain_pan();
  update();
  notify_view_changed();
}

void CanvasWidget::scroll_view(ViewScroll scroll) {
  finish_zoom_animation();
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return;
  }
  const auto area = view_content_rect();
  // Per axis: the pan range that keeps the image covering the view area, from the far edge
  // (`last`, the image's end at the area's end) to the near one (`first`, its start at the
  // area's start). Paging moves by one area span inside that range; a view already parked
  // past an edge (a Hand drag into the pasteboard) is not pulled back by a page the other way.
  const auto axis = [](double pan, double area_start, double area_span, double image_span, int step) {
    if (image_span <= area_span) {
      return pan;
    }
    const double first = area_start;
    const double last = area_start + area_span - image_span;
    if (step == -2) {
      return first;
    }
    if (step == 2) {
      return last;
    }
    if (step < 0) {
      return std::max(pan, std::min(pan + area_span, first));
    }
    return std::min(pan, std::max(pan - area_span, last));
  };
  // A rotated view pages over the document's bounding box.
  const auto view = view_transform();
  const auto image_width = view.extent().width();
  const auto image_height = view.extent().height();
  const auto offset = view.bounds_offset();
  int horizontal = 0;
  int vertical = 0;
  switch (scroll) {
    case ViewScroll::TopLeft:
      horizontal = vertical = -2;
      break;
    case ViewScroll::BottomRight:
      horizontal = vertical = 2;
      break;
    case ViewScroll::PageUp:
      vertical = -1;
      break;
    case ViewScroll::PageDown:
      vertical = 1;
      break;
    case ViewScroll::PageLeft:
      horizontal = -1;
      break;
    case ViewScroll::PageRight:
      horizontal = 1;
      break;
  }
  const auto old_pan = pan_;
  if (horizontal != 0) {
    pan_.setX(axis(pan_.x() + offset.x(), area.left(), area.width(), image_width, horizontal) - offset.x());
  }
  if (vertical != 0) {
    pan_.setY(axis(pan_.y() + offset.y(), area.top(), area.height(), image_height, vertical) - offset.y());
  }
  constrain_pan();
  if (pan_ == old_pan) {
    return;
  }
  update_tool_cursor();
  update();
  notify_view_changed();
}

void CanvasWidget::zoom_to_document_rect(QRect document_rect) {
  finish_zoom_animation();
  zoom_to_document_rect(QRectF(document_rect.normalized()), kFitMarginPerSide);
}

bool CanvasWidget::zoom_to_document_rect(QRectF document_rect, double margin_per_side) {
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return false;
  }

  document_rect = document_rect.normalized().intersected(QRectF(0, 0, document_->width(), document_->height()));
  // Reject only a degenerate point; a thin strip still zooms to fit its longer
  // axis (the divisions below stay safe: each span is taken as at least 1px).
  if (document_rect.isEmpty() || (document_rect.width() <= 1.0 && document_rect.height() <= 1.0)) {
    return false;
  }

  const auto margin = std::isfinite(margin_per_side) ? std::max(0.0, margin_per_side) : kFitMarginPerSide;
  const auto area = view_content_rect();
  const auto available_width = std::max(1.0, area.width() - 2.0 * margin);
  const auto available_height = std::max(1.0, area.height() - 2.0 * margin);
  if (view_axis_aligned()) {
    zoom_ = clamp_logical_zoom(std::min(available_width / std::max(1.0, document_rect.width()),
                                        available_height / std::max(1.0, document_rect.height())));
    pan_ = QPointF(area.left() + (area.width() - document_rect.width() * zoom_) / 2.0 - document_rect.x() * zoom_,
                   area.top() + (area.height() - document_rect.height() * zoom_) / 2.0 - document_rect.y() * zoom_);
  } else {
    // Rotated: fit the rect's on-screen bounding box and center the rect.
    const auto unit_bounds =
        CanvasViewTransform(1.0, QPointF(), view_rotation_degrees_, QSizeF(document_->width(), document_->height()),
                            view_flipped_horizontally_, view_flipped_vertically_)
            .widget_bounds_of_document_rect(document_rect);
    zoom_ = clamp_logical_zoom(std::min(available_width / std::max(1.0, unit_bounds.width()),
                                        available_height / std::max(1.0, unit_bounds.height())));
    pan_ = view_transform().pan_placing(document_rect.center(), area.center());
  }
  constrain_pan();
  update_tool_cursor();
  update();
  notify_view_changed();
  return true;
}

QPointF CanvasWidget::view_center_document_point() const {
  return view_transform().map_to_document(view_content_rect().center());
}

void CanvasWidget::center_view_on_document_point(QPointF document_point, std::optional<double> view_zoom) {
  finish_zoom_animation();
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return;
  }
  if (view_zoom.has_value()) {
    zoom_ = clamp_logical_zoom(*view_zoom / std::max(0.01, devicePixelRatioF()));
  }
  // The point is kept on the document, so the view center never parks in the grey margin.
  const QPointF anchor(std::clamp(document_point.x(), 0.0, static_cast<double>(document_->width())),
                       std::clamp(document_point.y(), 0.0, static_cast<double>(document_->height())));
  pan_ = view_transform().pan_placing(anchor, view_content_rect().center());
  constrain_pan();
  update_tool_cursor();
  update();
  notify_view_changed();
}

void CanvasWidget::set_spacebar_panning(bool enabled) {
  if (spacebar_panning_ == enabled) {
    return;
  }
  spacebar_panning_ = enabled;
  if (!panning_) {
    update_tool_cursor();
  }
  invalidate_brush_overlay();
  refresh_stroke_connect_preview();  // Shift held first showed its line (GitHub issue 875)
  if (enabled) {
    clear_tool_hover_feedback();
  } else {
    restore_tool_hover(QApplication::keyboardModifiers());
  }
}

bool CanvasWidget::begin_pan_at_global_position(QPoint global_position) {
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0) {
    return false;
  }
  clear_move_hover_outline();
  last_mouse_position_ = mapFromGlobal(global_position);
  panning_ = true;
  setCursor(Qt::ClosedHandCursor);
  return true;
}

bool CanvasWidget::pan_to_global_position(QPoint global_position) {
  if (!panning_) {
    return false;
  }
  clear_move_hover_outline();
  const auto position = mapFromGlobal(global_position);
  const auto delta = position - last_mouse_position_;
  const auto old_pan = pan_;
  pan_ += QPointF(delta);
  constrain_pan();
  last_mouse_position_ = position;
  if (pan_ != old_pan) {
    update();
    notify_view_changed();
  }
  return true;
}

void CanvasWidget::stop_pan_motion() {
  panning_ = false;
#ifdef Q_OS_WASM
  if (!pan_display_image_.pixels.isNull()) {
    pan_display_image_ = {};
    update();  // Restore the exact subpixel sampling at the final pan position.
  }
#endif
}

bool CanvasWidget::end_pan() {
  if (!panning_) {
    return false;
  }
  if (hand_drag_mode_ == HandDragMode::Pan) {
    hand_drag_mode_ = HandDragMode::None;  // the Hand's drag ends with its pan
  }
  stop_pan_motion();
  update_tool_cursor();
  return true;
}

bool CanvasWidget::constrain_pan() noexcept {
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0) {
    return false;
  }

  const auto area = view_content_rect();
  // A view zoomed out below the floor for this document (the document shrank, or the
  // window moved to a screen of another pixel ratio) comes up to it about the view center.
  bool zoom_changed = false;
  const auto ratio = std::max(0.01, devicePixelRatioF());
  const auto floor_view_zoom = minimum_view_zoom();
  if (zoom_ * ratio < floor_view_zoom * (1.0 - 1e-9)) {
    const auto anchor = view_transform().map_to_document(area.center());
    zoom_ = floor_view_zoom / ratio;
    pan_ = view_transform().pan_placing(anchor, area.center());
    zoom_changed = true;
  }

  // Per axis on the kept box (the document itself while upright), inside the view area.
  const auto box = kept_view_box(view_transform(), QSizeF(document_->width(), document_->height()));
  const auto constrained = QPointF(
      constrained_kept_axis(pan_.x() + box.offset.x(), area.left(), area.width(), box.size.width()) - box.offset.x(),
      constrained_kept_axis(pan_.y() + box.offset.y(), area.top(), area.height(), box.size.height()) -
          box.offset.y());
  if (constrained == pan_) {
    return zoom_changed;
  }

  pan_ = constrained;
  return true;
}

bool CanvasWidget::keep_view_centered_across_resize(QSize old_size) noexcept {
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 ||
      height() <= 0 || !old_size.isValid() || old_size.width() <= 0 || old_size.height() <= 0) {
    return false;
  }
  // Per axis: a document that fits stays centered; otherwise the document point under the
  // viewport center stays there. A fitting document the user parked off center keeps its
  // offset from the center instead of snapping back.
  const auto axis = [](double pan, double old_span, double new_span, double document_span) {
    const bool was_centered =
        document_span > old_span || std::abs(pan - (old_span - document_span) / 2.0) < 1.0;
    if (document_span <= new_span && was_centered) {
      return (new_span - document_span) / 2.0;
    }
    return pan + (new_span - old_span) / 2.0;
  };
  // Spans and pans are taken in the view area (the rulers and scroll bars keep
  // their thickness across a resize), so a document Fit placed stays centered there.
  const auto area = view_content_rect();
  const auto band_width = static_cast<double>(width()) - area.width();
  const auto band_height = static_cast<double>(height()) - area.height();
  const auto view = view_transform();
  const auto extent = view.extent();
  const auto offset = view.bounds_offset();
  const auto old_pan = pan_;
  pan_ = QPointF(area.left() +
                     axis(pan_.x() + offset.x() - area.left(),
                          static_cast<double>(old_size.width()) - band_width, area.width(), extent.width()) -
                     offset.x(),
                 area.top() +
                     axis(pan_.y() + offset.y() - area.top(),
                          static_cast<double>(old_size.height()) - band_height, area.height(), extent.height()) -
                     offset.y());
  return pan_ != old_pan;
}

void CanvasWidget::shift_view_for_document_offset(QPoint document_shift) {
  if (document_shift.isNull()) {
    return;
  }
  pan_ -= view_transform().map_vector_to_widget(QPointF(document_shift));
  constrain_pan();
  update();
  notify_view_changed();
}

void CanvasWidget::notify_view_changed() {
  ZoomTraceScope trace("view_changed", zoom_);
  view_size_ = size();
  sync_scroll_bars();  // before the callback so observers see consistent bars
  // The warp preview covers only the area on screen at the view's level.
  schedule_warp_preview_view_refresh();
  refresh_type_tool_cursor();  // another part of the document is under the pointer now
  if (view_changed_callback_) {
    view_changed_callback_();
  }
}

void CanvasWidget::sync_scroll_bars() {
  if (horizontal_scroll_bar_ == nullptr || vertical_scroll_bar_ == nullptr) {
    return;
  }
  syncing_scroll_bars_ = true;

  // Right and bottom edges, each shortened so the corner square stays free
  // (Photoshop layout). setGeometry no-ops when unchanged.
  const auto bar_thickness_v = std::max(1, vertical_scroll_bar_->sizeHint().width());
  const auto bar_thickness_h = std::max(1, horizontal_scroll_bar_->sizeHint().height());
  horizontal_scroll_bar_->setGeometry(0, height() - bar_thickness_h,
                                      std::max(0, width() - bar_thickness_v), bar_thickness_h);
  vertical_scroll_bar_->setGeometry(width() - bar_thickness_v, 0, bar_thickness_v,
                                    std::max(0, height() - bar_thickness_h));

  const bool bars_visible = document_ != nullptr && document_->width() > 0 && document_->height() > 0 &&
                            width() > 0 && height() > 0;
  horizontal_scroll_bar_->setVisible(bars_visible);
  vertical_scroll_bar_->setVisible(bars_visible);
  if (bars_visible) {
    const auto sync_axis = [](QScrollBar& bar, double start, double area_start, double area_span,
                              double kept_span) {
      const auto range = pan_axis_range(area_start, area_span, kept_span);
      // Worst case fits int: a 300000 px document side at 128x zoom plus the
      // viewport is ~38.4M, and Qt's slider pixel math is qint64.
      const auto maximum = std::max(0, qRound(range.maximum - range.minimum));
      bar.setRange(0, maximum);
      bar.setPageStep(std::max(1, qRound(area_span)));  // proportional thumb, like Photoshop
      bar.setSingleStep(kScrollBarSingleStep);
      // maximum and value are rounded independently, hence the explicit clamp.
      bar.setValue(std::clamp(qRound(range.maximum - start), 0, maximum));
    };
    const auto area = view_content_rect();
    const auto box = kept_view_box(view_transform(), QSizeF(document_->width(), document_->height()));
    sync_axis(*horizontal_scroll_bar_, pan_.x() + box.offset.x(), area.left(), area.width(), box.size.width());
    sync_axis(*vertical_scroll_bar_, pan_.y() + box.offset.y(), area.top(), area.height(), box.size.height());
    horizontal_scroll_bar_->raise();  // stay above later-created children (inline text editor)
    vertical_scroll_bar_->raise();
  }
  syncing_scroll_bars_ = false;
  reclip_children_to_view();  // the bars come and go with the document
}

void CanvasWidget::handle_scroll_bar_value_changed(Qt::Orientation orientation, int value) {
  if (syncing_scroll_bars_ || document_ == nullptr || document_->width() <= 0 || document_->height() <= 0) {
    return;
  }
  finish_zoom_animation();
  const bool horizontal = orientation == Qt::Horizontal;
  const auto area = view_content_rect();
  const auto area_start = horizontal ? area.left() : area.top();
  const auto area_span = horizontal ? area.width() : area.height();
  const auto box = kept_view_box(view_transform(), QSizeF(document_->width(), document_->height()));
  const auto kept_span = horizontal ? box.size.width() : box.size.height();
  if (area_span <= 0.0 || kept_span <= 0.0) {
    return;
  }
  const auto offset = horizontal ? box.offset.x() : box.offset.y();
  const auto target =
      pan_axis_range(area_start, area_span, kept_span).maximum - static_cast<double>(value) - offset;
  auto& component = horizontal ? pan_.rx() : pan_.ry();
  if (component == target) {
    return;
  }
  component = target;
  constrain_pan();  // no-op by construction (target is inside the clamp range); safety net
  update();
  notify_view_changed();
}

QPoint CanvasWidget::widget_position_for_document_point(QPoint document_position) const {
  return widget_position(document_position);
}

void CanvasWidget::set_wheel_zooms(bool enabled) noexcept {
  wheel_zooms_ = enabled;
}

bool CanvasWidget::wheel_zooms() const noexcept {
  return wheel_zooms_;
}

void CanvasWidget::set_scroll_device(ScrollDevicePreference preference) noexcept {
  scroll_device_ = preference;
}

ScrollDevicePreference CanvasWidget::scroll_device() const noexcept {
  return scroll_device_;
}

void CanvasWidget::set_zoom_scrubby(bool enabled) noexcept {
  zoom_scrubby_ = enabled;
}

bool CanvasWidget::zoom_scrubby() const noexcept {
  return zoom_scrubby_;
}

void CanvasWidget::set_zoom_tool_zooms_out(bool enabled) {
  if (zoom_tool_zooms_out_ == enabled) {
    return;
  }
  zoom_tool_zooms_out_ = enabled;
  if (tool_ == CanvasTool::Zoom) {
    update_tool_cursor();
    update();
  }
}

bool CanvasWidget::zoom_tool_zooms_out() const noexcept {
  return zoom_tool_zooms_out_;
}

bool CanvasWidget::zoom_tool_zoom_out_active(Qt::KeyboardModifiers modifiers) const noexcept {
  // Alt, or Ctrl in the GIMP-style and Krita-style tool modifiers (GitHub issue 302).
  return zoom_tool_zooms_out_ != tool_modifier_held(ToolModifierRole::ZoomOut, CanvasTool::Zoom, modifiers);
}

QPointF CanvasWidget::zoom_click_anchor(QPointF widget_pos) const {
  // A press in the grey margin zooms toward the nearest point on the document
  // frame rather than toward the empty space under the cursor.
  if (document_ == nullptr) {
    return widget_pos;
  }
  if (!view_axis_aligned()) {
    const auto view = view_transform();
    const auto point = view.map_to_document(widget_pos);
    return view.map_to_widget(QPointF(std::clamp(point.x(), 0.0, static_cast<double>(document_->width())),
                                      std::clamp(point.y(), 0.0, static_cast<double>(document_->height()))));
  }
  const QRectF frame(widget_position_f(QPointF(0.0, 0.0)),
                     widget_position_f(QPointF(document_->width(), document_->height())));
  return QPointF(std::clamp(widget_pos.x(), frame.left(), frame.right()),
                 std::clamp(widget_pos.y(), frame.top(), frame.bottom()));
}

void CanvasWidget::zoom_click_step(QPointF widget_position, bool zoom_out) {
  if (document_ == nullptr) {
    return;
  }
  // A click in the grey margin zooms toward the nearest point on the document
  // frame rather than toward the empty space under the cursor. The step follows
  // Photoshop's zoom ladder (GitHub issue 77): from a rung to its neighbour,
  // from between rungs to the next one.
  const auto current_view_zoom = view_zoom();
  const auto next_view_zoom = next_zoom_ladder_step(current_view_zoom, !zoom_out);
  zoom_at_widget_point(zoom_click_anchor(widget_position), next_view_zoom / current_view_zoom);
}

bool CanvasWidget::zoom_to_marquee(QPoint release_widget_position) {
  static_assert(kZoomClickSlopPx == ::patchy::ui::kZoomClickSlopPx, "the previews share the canvas's click slop");
  if (document_ == nullptr) {
    return false;
  }
  zoom_current_ = clamped_document_point(*document_, document_position(release_widget_position));
  const auto widget_drag = (release_widget_position - widget_position(zoom_start_)).manhattanLength();
  const auto zoom_rect = normalized_rect(zoom_start_, zoom_current_);
  if (widget_drag < kZoomClickSlopPx || (zoom_rect.width() <= 1 && zoom_rect.height() <= 1)) {
    return false;
  }
  zoom_to_document_rect(zoom_rect);
  return true;
}

bool CanvasWidget::hand_click_zooms(Qt::KeyboardModifiers modifiers) noexcept {
  return (modifiers & (Qt::ControlModifier | Qt::AltModifier)) != 0;
}

CanvasWidget::HandDragMode CanvasWidget::hand_drag_mode_for(Qt::KeyboardModifiers modifiers) const noexcept {
  if ((modifiers & Qt::AltModifier) != 0) {
    return HandDragMode::ZoomScrub;
  }
  if ((modifiers & Qt::ControlModifier) != 0) {
    // The Zoom tool's own choice between its two drags (tools/zoomScrubby).
    return zoom_scrubby_ ? HandDragMode::ZoomScrub : HandDragMode::ZoomRect;
  }
  if ((modifiers & Qt::ShiftModifier) != 0 && document_ != nullptr) {
    return HandDragMode::Rotate;  // GitHub issue 875
  }
  return HandDragMode::Pan;
}

void CanvasWidget::begin_hand_drag(const QMouseEvent& event) {
  const auto modifiers = event.modifiers();
  const bool alt = (modifiers & Qt::AltModifier) != 0;
  hand_drag_press_pos_ = event.pos();
  hand_drag_travelled_ = false;
  hand_drag_click_ = !hand_click_zooms(modifiers) ? HandDragClick::None
                     : alt                        ? HandDragClick::Out
                                                  : HandDragClick::In;
  set_hand_drag_mode(hand_drag_mode_for(modifiers), alt, event.position());
}

void CanvasWidget::set_hand_drag_mode(HandDragMode mode, bool alt, QPointF widget_position) {
  if (hand_drag_mode_ == HandDragMode::Pan) {
    stop_pan_motion();
  } else if (hand_drag_mode_ == HandDragMode::Rotate) {
    end_rotate_view_drag(false);  // the angle reached stays
  }
  hand_drag_mode_ = mode;
  hand_drag_alt_ = alt;
  switch (mode) {
    case HandDragMode::Pan:
      panning_ = true;  // its moves read last_mouse_position_, which every mode keeps current
      break;
    case HandDragMode::ZoomRect: {
      // Clamped to the frame like the Zoom tool's: a marquee begun in the grey margin stays on
      // the canvas edge.
      const auto point = document_position(widget_position.toPoint());
      zoom_start_ = document_ != nullptr ? clamped_document_point(*document_, point) : point;
      zoom_current_ = zoom_start_;
      break;
    }
    case HandDragMode::ZoomScrub:
      zoom_drag_anchor_widget_ = zoom_click_anchor(widget_position);
      zoom_drag_last_pos_ = widget_position;
      break;
    case HandDragMode::Rotate:
      begin_rotate_view_drag(widget_position);
      break;
    case HandDragMode::None:
    case HandDragMode::Cancelled:
      break;
  }
  update_tool_cursor();
  // The info panel's "Zoom" rectangle and the marquee come and go with the mode.
  emit_info_for_widget_position(widget_position.toPoint());
  update();
}

void CanvasWidget::sync_hand_drag_mode(Qt::KeyboardModifiers modifiers) {
  if (hand_drag_mode_ == HandDragMode::None || hand_drag_mode_ == HandDragMode::Cancelled ||
      (!spacebar_panning_ && tool_ != CanvasTool::Pan)) {
    return;
  }
  const bool alt = (modifiers & Qt::AltModifier) != 0;
  const auto mode = hand_drag_mode_for(modifiers);
  if (mode == hand_drag_mode_ && (mode != HandDragMode::ZoomScrub || alt == hand_drag_alt_)) {
    return;
  }
  // A move still queued was made in the mode that ends here: it lands first.
  flush_pending_drag_move();
  if (hand_drag_mode_ == HandDragMode::None) {
    return;
  }
  set_hand_drag_mode(mode, alt, QPointF(last_mouse_position_));
}

void CanvasWidget::finish_hand_drag(const QMouseEvent& event) {
  // A key that changed while another window had the keyboard still counts.
  sync_hand_drag_mode(event.modifiers());
  const auto mode = std::exchange(hand_drag_mode_, HandDragMode::None);
  const bool travelled = hand_drag_travelled_ ||
                         (event.pos() - hand_drag_press_pos_).manhattanLength() >= kZoomClickSlopPx;
  const auto click = std::exchange(hand_drag_click_, HandDragClick::None);
  hand_drag_travelled_ = false;
  if (mode == HandDragMode::Pan) {
    stop_pan_motion();
  } else if (mode == HandDragMode::Rotate) {
    end_rotate_view_drag(false);
  }
  // Ctrl still down: into the rectangle. A live zoom already applied itself on every move. A
  // press that never travelled is the click of the key held at the press, also when that key
  // came up just before the button.
  const bool zoomed = mode == HandDragMode::ZoomRect && zoom_to_marquee(event.pos());
  if (!zoomed && !travelled && click != HandDragClick::None) {
    zoom_click_step(event.position(), click == HandDragClick::Out);
  }
  emit_info_for_widget_position(event.pos());
  // The drag held its mode's cursor: back to the hand for the keys held now, or, when Space
  // came up mid-drag, to the tool's cursor and hover with the pointer still.
  last_mouse_position_ = event.pos();
  hover_modifier_override_ = event.modifiers();
  update_tool_cursor();
  hover_modifier_override_.reset();
  if (!spacebar_panning_ && tool_ != CanvasTool::Pan) {
    restore_tool_hover(event.modifiers());
  }
  update();
}

void CanvasWidget::end_hand_drag() {
  if (hand_drag_mode_ == HandDragMode::None) {
    return;
  }
  const auto mode = std::exchange(hand_drag_mode_, HandDragMode::None);
  hand_drag_click_ = HandDragClick::None;
  hand_drag_travelled_ = false;
  if (mode == HandDragMode::Pan) {
    (void)end_pan();
    return;
  }
  if (mode == HandDragMode::Rotate) {
    end_rotate_view_drag(false);
    return;
  }
  update_tool_cursor();
  update();  // the marquee goes
}

void CanvasWidget::draw_zoom_preview(QPainter& painter) const {
  // The Zoom tool's marquee: none while the click would zoom out (Alt, or the Zoom Out mode: a
  // point zoom, not a rectangle) or while a Scrubby Zoom drag is zooming live. The Hand's Ctrl
  // drag draws the same one (GitHub issue 865).
  const bool zoom_tool_marquee =
      zooming_ && !zoom_scrubbing_ && !zoom_tool_zoom_out_active(QApplication::keyboardModifiers());
  if (!zoom_tool_marquee && hand_drag_mode_ != HandDragMode::ZoomRect) {
    return;
  }

  const auto preview_rect = QRect(widget_position(zoom_start_), widget_position(zoom_current_)).normalized();
  if (preview_rect.width() < 2 && preview_rect.height() < 2) {
    return;
  }

  paint_zoom_marquee(painter, preview_rect, selection_dash_offset_);
}

QPoint CanvasWidget::document_position(const QPoint& widget_position) const {
  if (!view_axis_aligned()) {
    const auto point = view_transform().map_to_document(QPointF(widget_position));
    return QPoint(static_cast<int>(std::floor(point.x())), static_cast<int>(std::floor(point.y())));
  }
  const auto coordinate_from_widget = [this](int widget_coordinate, double pan, int limit) {
    auto coordinate = static_cast<int>(std::floor((static_cast<double>(widget_coordinate) - pan) / zoom_));
    if (document_ == nullptr || !deep_zoom_pixels_active()) {
      return coordinate;
    }
    const auto edge = [pan, this](int document_coordinate) {
      return static_cast<int>(std::round(pan + static_cast<double>(document_coordinate) * zoom_));
    };
    while (coordinate > 0 && edge(coordinate) > widget_coordinate) {
      --coordinate;
    }
    while (coordinate < limit && edge(coordinate + 1) <= widget_coordinate) {
      ++coordinate;
    }
    return coordinate;
  };
  const auto x = coordinate_from_widget(widget_position.x(), pan_.x(), document_ != nullptr ? document_->width() : 0);
  const auto y = coordinate_from_widget(widget_position.y(), pan_.y(), document_ != nullptr ? document_->height() : 0);
  return QPoint(x, y);
}

QPointF CanvasWidget::document_position_f(QPointF widget_position) const {
  return view_transform().map_to_document(widget_position);
}

QPointF CanvasWidget::stroke_position_f(QPointF widget_position) const {
  return document_position_f(widget_position) - QPointF(0.5, 0.5);
}

QPointF CanvasWidget::widget_position_for_stroke_point(QPointF stroke_point) const {
  return widget_position_f(stroke_point + QPointF(0.5, 0.5));
}

QPoint CanvasWidget::widget_position(const QPoint& document_position) const {
  const auto point = view_transform().map_to_widget(QPointF(document_position));
  return QPoint(static_cast<int>(std::round(point.x())), static_cast<int>(std::round(point.y())));
}

QPointF CanvasWidget::widget_position_f(QPointF document_position) const {
  return view_transform().map_to_widget(document_position);
}

void CanvasWidget::begin_zoom_drag(QPointF widget_position) {
  pen_zoom_dragging_ = true;
  zoom_drag_anchor_widget_ = widget_position;
  zoom_drag_last_pos_ = widget_position;
  setCursor(Qt::SizeVerCursor);
}

void CanvasWidget::update_zoom_drag(QPointF widget_position) {
  if (!pen_zoom_dragging_) {
    return;
  }
  // Dragging up zooms in, dragging down zooms out, anchored on the press point.
  const auto delta = zoom_drag_last_pos_.y() - widget_position.y();
  zoom_drag_last_pos_ = widget_position;
  apply_zoom_drag_step(delta);
}

void CanvasWidget::apply_zoom_drag_step(double delta_pixels) {
  if (std::abs(delta_pixels) < 0.001) {
    return;
  }
  zoom_at_widget_point(zoom_drag_anchor_widget_, std::pow(kZoomDragFactorPerPixel, delta_pixels));
}

void CanvasWidget::update_zoom_scrub(QPointF widget_position, bool& started) {
  if (!started &&
      (widget_position.toPoint() - zoom_drag_last_pos_.toPoint()).manhattanLength() >= kZoomClickSlopPx) {
    started = true;
  }
  if (started) {
    apply_zoom_drag_step(widget_position.x() - zoom_drag_last_pos_.x());
    zoom_drag_last_pos_ = widget_position;
  }
}

void CanvasWidget::end_zoom_drag() {
  if (!pen_zoom_dragging_) {
    return;
  }
  pen_zoom_dragging_ = false;
  update_tool_cursor();
}

}  // namespace patchy::ui
