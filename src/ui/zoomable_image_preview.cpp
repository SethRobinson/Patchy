#include "ui/zoomable_image_preview.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/theme_palette.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui/background_workers.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/modifier_names.hpp"
#include "ui/space_key_grab.hpp"
#include "ui/tool_modifier_style.hpp"
#include "ui/view_zoom_gestures.hpp"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QLineEdit>
#include <QNativeGestureEvent>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QPointer>
#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QString>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace patchy::ui {

namespace {

constexpr double kMinimumZoom = 0.0625;
constexpr double kMaximumZoom = 16.0;
// Fit mode may go below the zoom buttons' floor so a very large image still
// fits the widget whole.
constexpr double kMinimumFitZoom = 0.01;
constexpr double kOverlayHandleHitRadius = 11.0;
// Scrubby Zoom's sensitivity and click slop are the canvas Zoom tool's (view_zoom_gestures.hpp).
constexpr double kScrubFactorPerPixel = kZoomDragFactorPerPixel;
constexpr double kScrubClickSlop = kZoomClickSlopPx;
// A zoom rectangle is fitted with this much room on each side, as the canvas fits its own.
constexpr double kMarqueeFitMargin = 10.0;

// A field that is typed in keeps Space (a Size field takes "5 mm").
[[nodiscard]] bool widget_takes_typed_text(const QWidget* widget) {
  if (qobject_cast<const QLineEdit*>(widget) != nullptr || qobject_cast<const QAbstractSpinBox*>(widget) != nullptr ||
      qobject_cast<const QTextEdit*>(widget) != nullptr || qobject_cast<const QPlainTextEdit*>(widget) != nullptr) {
    return true;
  }
  const auto* combo = qobject_cast<const QComboBox*>(widget);
  return combo != nullptr && combo->isEditable();
}

// The modifiers once `event`'s own key has gone down or come up: a key event's
// modifiers() are those from before it.
[[nodiscard]] Qt::KeyboardModifiers modifiers_after_key(const QKeyEvent& event) {
  auto modifiers = event.modifiers();
  const bool down = event.type() == QEvent::KeyPress || event.type() == QEvent::ShortcutOverride;
  switch (event.key()) {
    case Qt::Key_Control:
      modifiers.setFlag(Qt::ControlModifier, down);
      break;
    case Qt::Key_Alt:
      modifiers.setFlag(Qt::AltModifier, down);
      break;
    case Qt::Key_Shift:
      modifiers.setFlag(Qt::ShiftModifier, down);
      break;
    case Qt::Key_Meta:
      modifiers.setFlag(Qt::MetaModifier, down);
      break;
    default:
      break;
  }
  return modifiers;
}
[[nodiscard]] QColor overlay_accent() { return theme().accent_control; }
constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] double normalized_degrees(double degrees) {
  if (!std::isfinite(degrees)) {
    return 0.0;
  }
  auto normalized = std::remainder(degrees, 360.0);
  if (normalized < -180.0) {
    normalized += 360.0;
  }
  return normalized;
}

[[nodiscard]] QPointF tilt_tangent(double degrees) {
  const auto radians = degrees * kPi / 180.0;
  // Match Patchy's Angle presentation: positive degrees turn
  // counterclockwise in image space, whose Y axis points down.
  return {std::cos(radians), -std::sin(radians)};
}

[[nodiscard]] QPointF tilt_normal(double degrees) {
  const auto tangent = tilt_tangent(degrees);
  return {-tangent.y(), tangent.x()};
}

}  // namespace

struct ZoomableImagePreview::ScaleState {
  struct Request { QImage image; QSize size; std::uint64_t generation; };
  std::optional<Request> pending;
  bool in_flight{false};
  qint64 requested_key{0};
  QSize requested_size;
  std::uint64_t generation{0};
};

ZoomableImagePreview::ZoomableImagePreview(QWidget* parent) : QWidget(parent) {
  scale_state_ = std::make_shared<ScaleState>();
  setMinimumSize(420, 300);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setCursor(Qt::OpenHandCursor);
  // Pans, scrubs and overlay handles all take the newest point; Liquify's strokes opt out.
  coalesce_widget_drag_moves(*this);
  refresh_interaction_tooltip();
  publish_state();
  publish_overlay_state();
}

void ZoomableImagePreview::set_image(QImage image, QSize logical_size) {
  if (logical_size.isEmpty()) logical_size = image.size();
  image_ = std::move(image);
  set_logical_size(logical_size);
}

void ZoomableImagePreview::set_logical_size(QSize logical_size) {
  const auto size_changed = logical_size_ != logical_size;
  logical_size_ = logical_size;
  if (size_changed) {
    scaled_image_ = {};
    fit_mode_ = true;
    pan_offset_ = {};
  }
  clamp_pan();
  publish_state();
  update();
}

void ZoomableImagePreview::replace_image(QImage image, QSize logical_size, QPointF origin_shift) {
  if (logical_size.isEmpty()) logical_size = image.size();
  if (fit_mode_ || logical_size_.isEmpty()) {
    image_ = std::move(image);
    set_logical_size(logical_size);
    return;
  }
  // Keep the zoom and put the new frame where the old one's content now sits.
  const auto z = zoom();
  const auto new_top_left = displayed_rect().topLeft() + origin_shift * z;
  image_ = std::move(image);
  if (logical_size_ != logical_size) scaled_image_ = {};
  logical_size_ = logical_size;
  const QPointF centered((width() - logical_size_.width() * z) / 2.0,
                         (height() - logical_size_.height() * z) / 2.0);
  pan_offset_ = new_top_left - centered;
  clamp_pan();
  publish_state();
  update();
}

void ZoomableImagePreview::set_detail_image(QImage image, QRectF logical_rect) {
  detail_image_ = std::move(image);
  detail_rect_ = detail_image_.isNull() ? QRectF() : logical_rect;
  update();
}

const QImage& ZoomableImagePreview::detail_image() const noexcept { return detail_image_; }

QRectF ZoomableImagePreview::detail_rect() const noexcept { return detail_rect_; }

QRectF ZoomableImagePreview::visible_logical_rect() const {
  const auto target = displayed_rect();
  const auto z = zoom();
  if (target.isEmpty() || z <= 0.0) return {};
  const auto visible = target.intersected(QRectF(rect()));
  if (visible.isEmpty()) return {};
  return QRectF((visible.topLeft() - target.topLeft()) / z, visible.size() / z)
      .intersected(QRectF(QPointF(0.0, 0.0), QSizeF(logical_size_)));
}

void ZoomableImagePreview::set_view_changed_callback(std::function<void()> callback) {
  view_changed_callback_ = std::move(callback);
}

QSize ZoomableImagePreview::logical_size() const noexcept { return logical_size_; }

bool ZoomableImagePreview::panning() const noexcept { return panning_; }

const QImage& ZoomableImagePreview::image() const noexcept { return image_; }

double ZoomableImagePreview::zoom() const {
  return fit_mode_ ? fit_zoom() : zoom_;
}

bool ZoomableImagePreview::fit_mode() const noexcept { return fit_mode_; }

ZoomableImagePreview::ViewState ZoomableImagePreview::view_state() const {
  return ViewState{fit_mode_, zoom_, pan_offset_};
}

void ZoomableImagePreview::set_view_state(const ViewState& state) {
  fit_mode_ = state.fit;
  zoom_ = std::clamp(state.zoom, minimum_zoom(), kMaximumZoom);
  pan_offset_ = state.pan;
  clamp_pan();
  publish_state();
  update();
}

void ZoomableImagePreview::zoom_to_fit() {
  fit_mode_ = true;
  pan_offset_ = {};
  publish_state();
  update();
}

void ZoomableImagePreview::zoom_to(double factor,
                                   std::optional<QPointF> anchor) {
  const auto previous_zoom = zoom();
  const auto target = std::clamp(factor, minimum_zoom(), kMaximumZoom);
  const QPointF widget_center(width() / 2.0, height() / 2.0);
  const auto anchor_point = anchor.value_or(widget_center);
  if (!logical_size_.isEmpty() && previous_zoom > 0.0) {
    const auto old_top_left = displayed_rect().topLeft();
    const auto image_point = (anchor_point - old_top_left) / previous_zoom;
    const QPointF centered_top_left((width() - logical_size_.width() * target) / 2.0,
                                    (height() - logical_size_.height() * target) / 2.0);
    pan_offset_ = anchor_point - centered_top_left - image_point * target;
  }
  fit_mode_ = false;
  zoom_ = target;
  clamp_pan();
  publish_state();
  update();
}

void ZoomableImagePreview::zoom_step(int direction,
                                     std::optional<QPointF> anchor) {
  static constexpr std::array<double, 15> kSteps = {
      kMinimumZoom, 0.125, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 1.0,
      1.5,          2.0,   3.0,  4.0,       6.0, 8.0,       12.0,
      kMaximumZoom};
  const auto current = zoom();
  auto target = direction > 0 ? kMaximumZoom : minimum_zoom();
  if (direction > 0) {
    for (const auto step : kSteps) {
      if (step > current * 1.001) {
        target = step;
        break;
      }
    }
  } else {
    for (auto it = kSteps.rbegin(); it != kSteps.rend(); ++it) {
      if (*it < current * 0.999) {
        target = *it;
        break;
      }
    }
  }
  zoom_to(target, anchor);
}

void ZoomableImagePreview::set_scrubby_zoom(bool enabled) {
  if (scrubby_zoom_ == enabled) return;
  scrubby_zoom_ = enabled;
  scrub_armed_ = false;
  scrub_started_ = false;
  refresh_interaction_tooltip();
  setProperty("previewScrubbyZoom", enabled);
  update_interaction_cursor(mapFromGlobal(QCursor::pos()));
}

bool ZoomableImagePreview::scrubby_zoom() const noexcept { return scrubby_zoom_; }

void ZoomableImagePreview::set_pan_buttons(Qt::MouseButtons buttons) { pan_buttons_ = buttons; }

void ZoomableImagePreview::set_view_bounds(const QRectF& bounds, double margin) {
  const QRectF next = bounds.isEmpty() ? QRectF() : bounds;
  const double next_margin = next.isEmpty() ? 0.0 : std::max(0.0, margin);
  if (next == view_bounds_ && next_margin == view_margin_) {
    return;
  }
  view_bounds_ = next;
  view_margin_ = next_margin;
  clamp_pan();
  publish_state();
  update();
}

void ZoomableImagePreview::pan_by(QPointF delta) {
  if (fit_mode_ || logical_size_.isEmpty()) {
    return;
  }
  pan_offset_ += delta;
  clamp_pan();
  publish_state();
  update();
}

void ZoomableImagePreview::refresh_interaction_tooltip() {
  const auto description =
      scrubby_zoom_ ? resolve_modifier_names(QObject::tr("Drag left or right to zoom. Click zooms in, %ALT%-click zooms "
                                                         "out. Hold Space or use the middle button to pan."))
                    : QObject::tr("Drag to pan. The mouse wheel zooms.");
  setToolTip(description);
  setAccessibleDescription(description);
}

void ZoomableImagePreview::set_zoom_changed_callback(
    std::function<void()> callback) {
  zoom_changed_ = std::move(callback);
  publish_state();
}

void ZoomableImagePreview::set_center_radius_overlay(
    std::optional<NormalizedCenterRadiusOverlay> overlay) {
  if (overlay) {
    overlay->center.setX(std::clamp(overlay->center.x(), 0.0, 1.0));
    overlay->center.setY(std::clamp(overlay->center.y(), 0.0, 1.0));
    if (overlay->radius) {
      overlay->radius = std::clamp(*overlay->radius, 0.0, 1.0);
    }
  }
  if (center_radius_overlay_ == overlay) {
    return;
  }
  if (!overlay && (active_overlay_handle_ == OverlayHandle::Center ||
                   active_overlay_handle_ == OverlayHandle::Radius)) {
    active_overlay_handle_ = OverlayHandle::None;
    overlay_drag_changed_ = false;
    center_radius_gesture_start_.reset();
  }
  center_radius_overlay_ = std::move(overlay);
  if (active_overlay_handle_ == OverlayHandle::None &&
      center_radius_overlay_) {
    last_requested_overlay_ = *center_radius_overlay_;
  }
  const auto description = center_radius_overlay_
                               ? QObject::tr(
                                     "Drag the center or radius handle to "
                                     "position the filter. Drag elsewhere to "
                                     "pan; the mouse wheel zooms.")
                               : QObject::tr(
                                     "Drag to pan. The mouse wheel zooms.");
  setAccessibleDescription(description);
  setToolTip(description);
  publish_overlay_state();
  update();
}

const std::optional<NormalizedCenterRadiusOverlay>&
ZoomableImagePreview::center_radius_overlay() const noexcept {
  return center_radius_overlay_;
}

void ZoomableImagePreview::set_center_radius_changed_callback(
    std::function<void(NormalizedCenterRadiusOverlay, bool)> callback) {
  center_radius_changed_ = std::move(callback);
}

void ZoomableImagePreview::set_tilt_shift_overlay(
    std::optional<NormalizedTiltShiftOverlay> overlay) {
  if (overlay) {
    overlay->center.setX(std::clamp(overlay->center.x(), 0.0, 1.0));
    overlay->center.setY(std::clamp(overlay->center.y(), 0.0, 1.0));
    overlay->angle_degrees = normalized_degrees(overlay->angle_degrees);
    overlay->focus_half_width =
        std::clamp(overlay->focus_half_width, 0.0, 1.0);
    overlay->transition_width =
        std::clamp(overlay->transition_width, 0.0, 1.0);
  }
  if (tilt_shift_overlay_ == overlay) {
    return;
  }
  if (!overlay &&
      (active_overlay_handle_ == OverlayHandle::TiltCenter ||
       active_overlay_handle_ == OverlayHandle::TiltAngle ||
       active_overlay_handle_ == OverlayHandle::TiltFocus ||
       active_overlay_handle_ == OverlayHandle::TiltTransition)) {
    active_overlay_handle_ = OverlayHandle::None;
    overlay_drag_changed_ = false;
    tilt_shift_gesture_start_.reset();
  }
  tilt_shift_overlay_ = std::move(overlay);
  if (active_overlay_handle_ == OverlayHandle::None && tilt_shift_overlay_) {
    last_requested_tilt_shift_overlay_ = *tilt_shift_overlay_;
  }
  publish_overlay_state();
  update();
}

const std::optional<NormalizedTiltShiftOverlay>&
ZoomableImagePreview::tilt_shift_overlay() const noexcept {
  return tilt_shift_overlay_;
}

void ZoomableImagePreview::set_tilt_shift_changed_callback(
    std::function<void(NormalizedTiltShiftOverlay, bool)> callback) {
  tilt_shift_changed_ = std::move(callback);
}

void ZoomableImagePreview::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  paint_backdrop(painter);
  if (logical_size_.isEmpty()) {
    return;
  }
  paint_content(painter, displayed_rect());
  draw_center_radius_overlay(painter);
  draw_tilt_shift_overlay(painter);
  if (hand_drag_ == HandDrag::ZoomRect) {
    const auto marquee = QRectF(widget_point(marquee_start_), widget_point(marquee_current_)).normalized().toRect();
    if (marquee.width() >= 2 || marquee.height() >= 2) {
      paint_zoom_marquee(painter, marquee, 0);
    }
  }
}

void ZoomableImagePreview::paint_backdrop(QPainter& painter) {
  painter.fillRect(rect(), theme().canvas_backdrop);
}

void ZoomableImagePreview::paint_content(QPainter& painter, const QRectF& target) {
  if (image_.isNull()) {
    return;
  }
  const auto visible_target = target.intersected(QRectF(rect()));
  if (visible_target.isEmpty()) {
    return;
  }
  painter.save();
  painter.setClipRect(visible_target);
  // The canvas's light transparency checkerboard in every color scheme (it depicts
  // alpha, not chrome), never a darkened copy for Dark.
  const auto paint_checkerboard = [&painter](const QRectF& area) {
    constexpr int tile = 12;
    const auto left = static_cast<int>(std::floor(area.left() / tile)) * tile;
    const auto top = static_cast<int>(std::floor(area.top() / tile)) * tile;
    const auto right = static_cast<int>(std::ceil(area.right()));
    const auto bottom = static_cast<int>(std::ceil(area.bottom()));
    for (int y = top; y < bottom; y += tile) {
      for (int x = left; x < right; x += tile) {
        const auto light = ((x / tile) + (y / tile)) % 2 == 0;
        painter.fillRect(QRect(x, y, tile, tile),
                         light ? checkerboard_light_square() : checkerboard_dark_square());
      }
    }
  };
  paint_checkerboard(visible_target);
  // An image smaller than its logical size (a filter dialog's reduced proxy of a large
  // layer) is smoothed when magnified too, so it does not look blocky before its detail lands.
  painter.setRenderHint(QPainter::SmoothPixmapTransform,
                        zoom() < 1.0 || image_.width() < logical_size_.width());
  const bool reduced = target.width() * devicePixelRatioF() < image_.width() && zoom() < 1.0;
  if (!reduced) painter.drawImage(target, image_);
  else if (!scaled_image_.isNull()) painter.drawImage(target, scaled_image_);
  if (!detail_image_.isNull() && !detail_rect_.isEmpty()) {
    const auto z = zoom();
    const QRectF detail_target(target.topLeft() + detail_rect_.topLeft() * z, detail_rect_.size() * z);
    const auto detail_area = visible_target.intersected(detail_target);
    if (!detail_area.isEmpty()) {
      // The detail replaces what lies under it: its transparent pixels show the
      // checkerboard, not the reduced image.
      painter.setClipRect(detail_area);
      paint_checkerboard(detail_area);
      painter.setRenderHint(QPainter::SmoothPixmapTransform, z < 1.0);
      painter.drawImage(detail_target, detail_image_);
    }
  }
  painter.restore();
  painter.setPen(theme().canvas_document_border);
  painter.drawRect(target.adjusted(-1.0, -1.0, 0.0, 0.0));
}

QCursor ZoomableImagePreview::interaction_cursor(bool is_panning) const {
  return is_panning ? Qt::ClosedHandCursor : Qt::OpenHandCursor;
}

void ZoomableImagePreview::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  clamp_pan();
  publish_state();
}

bool ZoomableImagePreview::event(QEvent* event) {
  if (navigation_ && event->type() == QEvent::NativeGesture) {
    const auto* gesture = static_cast<QNativeGestureEvent*>(event);
    if (gesture->gestureType() == Qt::ZoomNativeGesture) {
      // A trackpad pinch (macOS): value() is this step's scale change. About the pointer,
      // and dropped under a drag, as on the canvas.
      if (hand_drag_ == HandDrag::None && !panning_ && !navigation_blocked_by_gesture()) {
        zoom_to(zoom() * (1.0 + gesture->value()), gesture->position());
      }
      event->accept();
      return true;
    }
  }
  const auto handled = QWidget::event(event);
  if (event->type() == QEvent::DevicePixelRatioChange) {
    request_display_cache();
    update();
  }
  return handled;
}

void ZoomableImagePreview::request_display_cache() {
  if (!scale_state_) return;
  const auto target = displayed_rect().size() * devicePixelRatioF();
  const QSize size(std::max(1, static_cast<int>(std::ceil(target.width()))),
                   std::max(1, static_cast<int>(std::ceil(target.height()))));
  if (image_.isNull() || zoom() >= 1.0 || size.width() >= image_.width()) {
    ++scale_state_->generation;
    scale_state_->pending.reset();
    scale_state_->requested_key = 0;
    setProperty("previewScaleReady", true);
    return;
  }
  if (scaled_source_key_ == image_.cacheKey() && scaled_size_ == size) {
    if (scale_state_->requested_key != image_.cacheKey() || scale_state_->requested_size != size) {
      ++scale_state_->generation;
      scale_state_->pending.reset();
      scale_state_->requested_key = image_.cacheKey();
      scale_state_->requested_size = size;
    }
    setProperty("previewScaleReady", true);
    return;
  }
  setProperty("previewScaleReady", false);
  if (scale_state_->requested_key == image_.cacheKey() && scale_state_->requested_size == size) return;
  scale_state_->requested_key = image_.cacheKey();
  scale_state_->requested_size = size;
  scale_state_->pending = ScaleState::Request{image_, size, ++scale_state_->generation};
  if (!scale_state_->in_flight) start_display_cache();
}

void ZoomableImagePreview::start_display_cache() {
  auto state = scale_state_;
  if (!state->pending) return;
  auto request = std::move(*state->pending);
  state->pending.reset();
  state->in_flight = true;
  auto* app = QCoreApplication::instance();
  const QPointer<ZoomableImagePreview> guard(this);
  run_tracked_background_worker([state, request = std::move(request), app, guard] {
    auto scaled = request.image.scaled(request.size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QMetaObject::invokeMethod(app, [state, request, scaled = std::move(scaled), guard]() mutable {
      state->in_flight = false;
      if (!guard) return;
      if (request.generation == state->generation) {
        guard->scaled_image_ = std::move(scaled);
        guard->scaled_size_ = request.size;
        guard->scaled_source_key_ = request.image.cacheKey();
        guard->setProperty("previewScaleReady", !guard->scaled_image_.isNull());
        guard->update();
      }
      if (state->pending) guard->start_display_cache();
    }, Qt::QueuedConnection);
  });
}

void ZoomableImagePreview::mousePressEvent(QMouseEvent* event) {
  if (navigation_) {
    navigation_modifiers_ = event->modifiers();
    // Momentum from a flick before this press must not carry into what the press starts.
    swallow_scroll_momentum_ = true;
    if (event->button() == Qt::LeftButton && space_held_ && hand_drag_ == HandDrag::None && !panning_) {
      begin_hand_drag(*event);
      event->accept();
      return;
    }
  }
  if (event->button() == Qt::LeftButton) {
    const auto overlay_handle = overlay_handle_at(event->position());
    if (overlay_handle != OverlayHandle::None) {
      active_overlay_handle_ = overlay_handle;
      overlay_drag_changed_ = false;
      setFocus(Qt::MouseFocusReason);
      update_interaction_cursor(event->position());
      publish_overlay_state();
      // Notify the host at gesture start so it can freeze any size-changing
      // preview before the pointer's coordinate system is captured.
      if ((overlay_handle == OverlayHandle::Center ||
           overlay_handle == OverlayHandle::Radius) &&
          center_radius_overlay_) {
        last_requested_overlay_ = *center_radius_overlay_;
        center_radius_gesture_start_ = last_requested_overlay_;
        request_center_radius_overlay(last_requested_overlay_, false);
      } else if (tilt_shift_overlay_) {
        last_requested_tilt_shift_overlay_ = *tilt_shift_overlay_;
        tilt_shift_gesture_start_ = last_requested_tilt_shift_overlay_;
        request_tilt_shift_overlay(last_requested_tilt_shift_overlay_, false);
      }
      update();
      event->accept();
      return;
    }
    if (scrubby_zoom_ && !space_held_) {
      scrub_armed_ = true;
      scrub_started_ = false;
      const auto frame = displayed_rect();
      scrub_anchor_ = frame.isEmpty() ? event->position()
                                      : QPointF(std::clamp(event->position().x(), frame.left(), frame.right()),
                                                std::clamp(event->position().y(), frame.top(), frame.bottom()));
      scrub_press_position_ = event->position();
      scrub_last_position_ = event->position();
      setFocus(Qt::MouseFocusReason);
      event->accept();
      return;
    }
  }
  if (pan_buttons_.testFlag(event->button()) && !panning_ && !scrub_armed_) {
    panning_ = true;
    pan_button_ = event->button();
    pan_press_position_ = event->position();
    pan_press_offset_ = pan_offset_;
    setCursor(interaction_cursor(true));
    if (navigation_) {
      navigation_changed();
    }
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void ZoomableImagePreview::mouseMoveEvent(QMouseEvent* event) {
  if (navigation_) {
    navigation_modifiers_ = event->modifiers();
    if (hand_drag_ != HandDrag::None) {
      if ((event->buttons() & Qt::LeftButton) != 0) {
        move_hand_drag(*event);
        event->accept();
        return;
      }
      end_hand_drag();  // the release went to another window
    }
  }
  if (active_overlay_handle_ != OverlayHandle::None &&
      (event->buttons() & Qt::LeftButton) != 0) {
    if (active_overlay_handle_ == OverlayHandle::Center ||
        active_overlay_handle_ == OverlayHandle::Radius) {
      const auto requested = requested_overlay_at(event->position());
      if (requested != last_requested_overlay_) {
        last_requested_overlay_ = requested;
        overlay_drag_changed_ = true;
        request_center_radius_overlay(requested, false);
      }
    } else {
      const auto requested = requested_tilt_overlay_at(event->position());
      if (requested != last_requested_tilt_shift_overlay_) {
        last_requested_tilt_shift_overlay_ = requested;
        overlay_drag_changed_ = true;
        request_tilt_shift_overlay(requested, false);
      }
    }
    event->accept();
    return;
  }
  if (scrub_armed_ && (event->buttons() & Qt::LeftButton) != 0) {
    const auto travel = event->position() - scrub_press_position_;
    if (!scrub_started_ && std::abs(travel.x()) + std::abs(travel.y()) >= kScrubClickSlop) scrub_started_ = true;
    if (scrub_started_) {
      const auto dx = event->position().x() - scrub_last_position_.x();
      scrub_last_position_ = event->position();
      if (dx != 0.0) zoom_to(zoom() * std::pow(kScrubFactorPerPixel, dx), scrub_anchor_);
    }
    event->accept();
    return;
  }
  if (panning_ && (event->buttons() & pan_button_) != 0) {
    pan_offset_ = pan_press_offset_ + event->position() - pan_press_position_;
    clamp_pan();
    publish_state();
    update();
    event->accept();
    return;
  }
  if (panning_ && (event->buttons() & pan_button_) == 0) {
    // The pan button's release went elsewhere (a popup took the mouse): the pan is over.
    panning_ = false;
    pan_button_ = Qt::NoButton;
    if (navigation_) {
      navigation_changed();
    }
  }
  update_interaction_cursor(event->position());
  QWidget::mouseMoveEvent(event);
}

void ZoomableImagePreview::mouseReleaseEvent(QMouseEvent* event) {
  if (navigation_) {
    navigation_modifiers_ = event->modifiers();
    if (event->button() == Qt::LeftButton && hand_drag_ != HandDrag::None) {
      finish_hand_drag(*event);
      event->accept();
      return;
    }
  }
  if (event->button() == Qt::LeftButton &&
      active_overlay_handle_ != OverlayHandle::None) {
    const auto finished_handle = active_overlay_handle_;
    if (finished_handle == OverlayHandle::Center ||
        finished_handle == OverlayHandle::Radius) {
      const auto requested = requested_overlay_at(event->position());
      if (requested != last_requested_overlay_) {
        last_requested_overlay_ = requested;
        overlay_drag_changed_ = true;
        request_center_radius_overlay(requested, false);
      }
    } else {
      const auto requested = requested_tilt_overlay_at(event->position());
      if (requested != last_requested_tilt_shift_overlay_) {
        last_requested_tilt_shift_overlay_ = requested;
        overlay_drag_changed_ = true;
        request_tilt_shift_overlay(requested, false);
      }
    }
    active_overlay_handle_ = OverlayHandle::None;
    publish_overlay_state();
    // Always finish a gesture that was announced on press. Even an unmoved
    // click lets the host resume a preview it froze for pointer stability.
    if (finished_handle == OverlayHandle::Center ||
        finished_handle == OverlayHandle::Radius) {
      request_center_radius_overlay(last_requested_overlay_, true);
      center_radius_gesture_start_.reset();
    } else {
      request_tilt_shift_overlay(last_requested_tilt_shift_overlay_, true);
      tilt_shift_gesture_start_.reset();
    }
    overlay_drag_changed_ = false;
    update_interaction_cursor(event->position());
    update();
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton && scrub_armed_) {
    const auto clicked = !scrub_started_;
    scrub_armed_ = false;
    scrub_started_ = false;
    // A click without travel is one Zoom-tool step; Alt steps out.
    if (clicked) zoom_step((event->modifiers() & Qt::AltModifier) != 0 ? -1 : 1, scrub_anchor_);
    update_interaction_cursor(event->position());
    event->accept();
    return;
  }
  if (event->button() == pan_button_ && panning_) {
    panning_ = false;
    pan_button_ = Qt::NoButton;
    update_interaction_cursor(event->position());
    if (navigation_) {
      navigation_changed();
    }
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void ZoomableImagePreview::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    if (overlay_handle_at(event->position()) != OverlayHandle::None) {
      event->accept();
      return;
    }
    // With Scrubby Zoom each click already stepped the zoom; a double-click
    // must not undo that by toggling Fit.
    if (scrubby_zoom_ && !space_held_) {
      event->accept();
      return;
    }
    if (fit_mode_) {
      zoom_to(1.0, event->position());
    } else {
      zoom_to_fit();
    }
    event->accept();
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

void ZoomableImagePreview::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Space && scrubby_zoom_) {
    if (!event->isAutoRepeat()) {
      space_held_ = true;
      update_interaction_cursor(mapFromGlobal(QCursor::pos()));
    }
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Escape &&
      active_overlay_handle_ != OverlayHandle::None) {
    const auto cancelled_handle = active_overlay_handle_;
    active_overlay_handle_ = OverlayHandle::None;
    overlay_drag_changed_ = false;
    if ((cancelled_handle == OverlayHandle::Center ||
         cancelled_handle == OverlayHandle::Radius) &&
        center_radius_gesture_start_) {
      last_requested_overlay_ = *center_radius_gesture_start_;
      request_center_radius_overlay(last_requested_overlay_, false);
      request_center_radius_overlay(last_requested_overlay_, true);
      center_radius_gesture_start_.reset();
    } else if (tilt_shift_gesture_start_) {
      last_requested_tilt_shift_overlay_ = *tilt_shift_gesture_start_;
      request_tilt_shift_overlay(last_requested_tilt_shift_overlay_, false);
      request_tilt_shift_overlay(last_requested_tilt_shift_overlay_, true);
      tilt_shift_gesture_start_.reset();
    }
    publish_overlay_state();
    update_interaction_cursor(mapFromGlobal(QCursor::pos()));
    update();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void ZoomableImagePreview::keyReleaseEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Space && scrubby_zoom_) {
    if (!event->isAutoRepeat()) {
      space_held_ = false;
      update_interaction_cursor(mapFromGlobal(QCursor::pos()));
    }
    event->accept();
    return;
  }
  QWidget::keyReleaseEvent(event);
}

void ZoomableImagePreview::focusOutEvent(QFocusEvent* event) {
  if (navigation_) {
    // Space is the window's here, wherever the focus goes inside it (eventFilter).
    QWidget::focusOutEvent(event);
    return;
  }
  space_held_ = false;
  scrub_armed_ = false;
  scrub_started_ = false;
  QWidget::focusOutEvent(event);
}

void ZoomableImagePreview::wheelEvent(QWheelEvent* event) {
  if (navigation_) {
    navigation_wheel(event);
    return;
  }
  const auto delta = event->angleDelta().y();
  if (delta == 0) {
    event->ignore();
    return;
  }
  zoom_step(delta > 0 ? 1 : -1, event->position());
  event->accept();
}

void ZoomableImagePreview::leaveEvent(QEvent* event) {
  if (!panning_ && !scrub_armed_ && active_overlay_handle_ == OverlayHandle::None && !navigating()) {
    setCursor(interaction_cursor(false));
  }
  QWidget::leaveEvent(event);
}

double ZoomableImagePreview::fit_zoom() const {
  if (logical_size_.isEmpty() || width() <= 0 || height() <= 0) {
    return 1.0;
  }
  if (!view_bounds_.isEmpty()) {
    // The bounds a subclass set, with its margin free on every side.
    const auto scale = std::min(std::max(1.0, width() - 2.0 * view_margin_) / view_bounds_.width(),
                                std::max(1.0, height() - 2.0 * view_margin_) / view_bounds_.height());
    return std::clamp(scale, kMinimumFitZoom, kMaximumZoom);
  }
  const auto scale =
      std::min(static_cast<double>(width()) / logical_size_.width(),
               static_cast<double>(height()) / logical_size_.height());
  return std::clamp(scale, kMinimumFitZoom, kMaximumZoom);
}

double ZoomableImagePreview::minimum_zoom() const {
  return std::min(fit_zoom(), kMinimumZoom);
}

QRectF ZoomableImagePreview::displayed_rect() const {
  if (logical_size_.isEmpty()) {
    return {};
  }
  const auto z = zoom();
  const QSizeF size(logical_size_.width() * z, logical_size_.height() * z);
  if (fit_mode_ && !view_bounds_.isEmpty()) {
    // Fit centers the bounds, which need not be centered on the image.
    return QRectF(QPointF(width() / 2.0, height() / 2.0) - view_bounds_.center() * z, size);
  }
  return QRectF(QPointF((width() - size.width()) / 2.0,
                        (height() - size.height()) / 2.0) +
                    pan_offset_,
                size);
}

QPointF ZoomableImagePreview::overlay_center_point(
    const NormalizedCenterRadiusOverlay& overlay) const {
  const auto target = displayed_rect();
  return QPointF(target.left() + overlay.center.x() * target.width(),
                 target.top() + overlay.center.y() * target.height());
}

double ZoomableImagePreview::overlay_radius_pixels(
    const NormalizedCenterRadiusOverlay& overlay) const {
  if (!overlay.radius) {
    return 0.0;
  }
  const auto target = displayed_rect();
  return *overlay.radius * std::min(target.width(), target.height()) / 2.0;
}

QPointF ZoomableImagePreview::overlay_radius_handle_point(
    const NormalizedCenterRadiusOverlay& overlay) const {
  const auto target = displayed_rect();
  const auto center = overlay_center_point(overlay);
  const auto radius = overlay_radius_pixels(overlay);
  const auto right_room = target.right() - center.x();
  const auto left_room = center.x() - target.left();
  return center + QPointF(right_room >= left_room ? radius : -radius, 0.0);
}

ZoomableImagePreview::OverlayHandle ZoomableImagePreview::overlay_handle_at(
    QPointF position) const {
  if (!center_radius_overlay_) {
    return tilt_overlay_handle_at(position);
  }
  if (image_.isNull()) {
    return OverlayHandle::None;
  }

  auto visible_target = displayed_rect().intersected(QRectF(rect()));
  if (visible_target.isEmpty()) {
    return OverlayHandle::None;
  }
  visible_target.adjust(-kOverlayHandleHitRadius, -kOverlayHandleHitRadius,
                        kOverlayHandleHitRadius, kOverlayHandleHitRadius);
  if (!visible_target.contains(position)) {
    return OverlayHandle::None;
  }

  const auto distance_squared = [](QPointF a, QPointF b) {
    const auto delta = a - b;
    return delta.x() * delta.x() + delta.y() * delta.y();
  };
  const auto hit_radius_squared =
      kOverlayHandleHitRadius * kOverlayHandleHitRadius;
  const auto center_distance = distance_squared(
      position, overlay_center_point(*center_radius_overlay_));
  const auto radius_distance = center_radius_overlay_->radius
                                   ? distance_squared(
                                         position,
                                         overlay_radius_handle_point(
                                             *center_radius_overlay_))
                                   : std::numeric_limits<double>::infinity();
  const auto center_hit = center_distance <= hit_radius_squared;
  const auto radius_hit = radius_distance <= hit_radius_squared;
  if (center_hit || radius_hit) {
    return radius_hit && radius_distance < center_distance
               ? OverlayHandle::Radius
               : OverlayHandle::Center;
  }
  return OverlayHandle::None;
}

NormalizedCenterRadiusOverlay ZoomableImagePreview::requested_overlay_at(
    QPointF position) const {
  auto requested = last_requested_overlay_;
  const auto target = displayed_rect();
  if (target.width() <= 0.0 || target.height() <= 0.0) {
    return requested;
  }

  if (active_overlay_handle_ == OverlayHandle::Center) {
    requested.center.setX(
        std::clamp((position.x() - target.left()) / target.width(), 0.0, 1.0));
    requested.center.setY(
        std::clamp((position.y() - target.top()) / target.height(), 0.0, 1.0));
  } else if (active_overlay_handle_ == OverlayHandle::Radius &&
             requested.radius) {
    const auto center = overlay_center_point(requested);
    const auto delta = position - center;
    const auto denominator = std::min(target.width(), target.height()) / 2.0;
    if (denominator > 0.0) {
      requested.radius =
          std::clamp(std::hypot(delta.x(), delta.y()) / denominator, 0.0,
                     1.0);
    }
  }
  return requested;
}

QPointF ZoomableImagePreview::tilt_center_point(
    const NormalizedTiltShiftOverlay& overlay) const {
  const auto target = displayed_rect();
  return QPointF(target.left() + overlay.center.x() * target.width(),
                 target.top() + overlay.center.y() * target.height());
}

QPointF ZoomableImagePreview::tilt_angle_handle_point(
    const NormalizedTiltShiftOverlay& overlay) const {
  const auto target = displayed_rect();
  const auto distance = std::clamp(
      std::min(target.width(), target.height()) * 0.18, 36.0, 72.0);
  return tilt_center_point(overlay) +
         tilt_tangent(overlay.angle_degrees) * distance;
}

QPointF ZoomableImagePreview::tilt_focus_handle_point(
    const NormalizedTiltShiftOverlay& overlay, double side) const {
  const auto target = displayed_rect();
  const auto distance = overlay.focus_half_width *
                        std::min(target.width(), target.height());
  return tilt_center_point(overlay) +
         tilt_normal(overlay.angle_degrees) * (side * distance) +
         tilt_tangent(overlay.angle_degrees) * (side * 7.0);
}

QPointF ZoomableImagePreview::tilt_transition_handle_point(
    const NormalizedTiltShiftOverlay& overlay, double side) const {
  const auto target = displayed_rect();
  const auto distance =
      (overlay.focus_half_width + overlay.transition_width) *
      std::min(target.width(), target.height());
  return tilt_center_point(overlay) +
         tilt_normal(overlay.angle_degrees) * (side * distance) +
         tilt_tangent(overlay.angle_degrees) * (side * 14.0);
}

ZoomableImagePreview::OverlayHandle
ZoomableImagePreview::tilt_overlay_handle_at(QPointF position) const {
  if (!tilt_shift_overlay_ || image_.isNull()) {
    return OverlayHandle::None;
  }
  auto visible_target = displayed_rect().intersected(QRectF(rect()));
  if (visible_target.isEmpty()) {
    return OverlayHandle::None;
  }
  visible_target.adjust(-kOverlayHandleHitRadius, -kOverlayHandleHitRadius,
                        kOverlayHandleHitRadius, kOverlayHandleHitRadius);
  if (!visible_target.contains(position)) {
    return OverlayHandle::None;
  }

  const auto distance_squared = [position](QPointF point) {
    const auto delta = position - point;
    return delta.x() * delta.x() + delta.y() * delta.y();
  };
  const auto& overlay = *tilt_shift_overlay_;
  const std::array<std::pair<OverlayHandle, QPointF>, 6> handles = {{
      {OverlayHandle::TiltCenter, tilt_center_point(overlay)},
      {OverlayHandle::TiltAngle, tilt_angle_handle_point(overlay)},
      {OverlayHandle::TiltFocus, tilt_focus_handle_point(overlay, 1.0)},
      {OverlayHandle::TiltFocus, tilt_focus_handle_point(overlay, -1.0)},
      {OverlayHandle::TiltTransition,
       tilt_transition_handle_point(overlay, 1.0)},
      {OverlayHandle::TiltTransition,
       tilt_transition_handle_point(overlay, -1.0)},
  }};
  auto closest = OverlayHandle::None;
  auto closest_distance = std::numeric_limits<double>::infinity();
  const auto hit_distance =
      kOverlayHandleHitRadius * kOverlayHandleHitRadius;
  for (const auto& [handle, point] : handles) {
    const auto distance = distance_squared(point);
    if (distance <= hit_distance && distance < closest_distance) {
      closest = handle;
      closest_distance = distance;
    }
  }
  return closest;
}

NormalizedTiltShiftOverlay ZoomableImagePreview::requested_tilt_overlay_at(
    QPointF position) const {
  auto requested = last_requested_tilt_shift_overlay_;
  const auto target = displayed_rect();
  const auto shorter = std::min(target.width(), target.height());
  if (target.width() <= 0.0 || target.height() <= 0.0 || shorter <= 0.0) {
    return requested;
  }
  if (active_overlay_handle_ == OverlayHandle::TiltCenter) {
    requested.center.setX(
        std::clamp((position.x() - target.left()) / target.width(), 0.0, 1.0));
    requested.center.setY(
        std::clamp((position.y() - target.top()) / target.height(), 0.0, 1.0));
    return requested;
  }

  const auto center = tilt_center_point(requested);
  const auto delta = position - center;
  if (active_overlay_handle_ == OverlayHandle::TiltAngle) {
    requested.angle_degrees = normalized_degrees(
        std::atan2(-delta.y(), delta.x()) * 180.0 / kPi);
    return requested;
  }
  const auto distance =
      std::abs(QPointF::dotProduct(
          delta, tilt_normal(requested.angle_degrees))) /
      shorter;
  if (active_overlay_handle_ == OverlayHandle::TiltFocus) {
    requested.focus_half_width = std::clamp(distance, 0.0, 1.0);
  } else if (active_overlay_handle_ == OverlayHandle::TiltTransition) {
    requested.transition_width =
        std::clamp(distance - requested.focus_half_width, 0.0, 1.0);
  }
  return requested;
}

void ZoomableImagePreview::draw_center_radius_overlay(
    QPainter& painter) const {
  if (!center_radius_overlay_ || image_.isNull()) {
    return;
  }

  const auto target = displayed_rect();
  const auto visible_target = target.intersected(QRectF(rect()));
  if (visible_target.isEmpty()) {
    return;
  }

  const auto& overlay = *center_radius_overlay_;
  const auto center = overlay_center_point(overlay);
  painter.save();
  painter.setClipRect(visible_target);
  painter.setRenderHint(QPainter::Antialiasing, true);

  if (overlay.radius) {
    const auto radius = overlay_radius_pixels(overlay);
    const QRectF circle(center.x() - radius, center.y() - radius,
                        radius * 2.0, radius * 2.0);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(18, 20, 23, 220), 4.0));
    painter.drawEllipse(circle);
    painter.setPen(QPen(overlay_accent(), 2.0));
    painter.drawEllipse(circle);

    const auto handle = overlay_radius_handle_point(overlay);
    painter.setPen(QPen(QColor(18, 20, 23, 220), 4.0,
                        Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(center, handle);
    painter.setPen(QPen(overlay_accent(), 2.0, Qt::SolidLine,
                        Qt::RoundCap));
    painter.drawLine(center, handle);
    painter.setPen(QPen(QColor(18, 20, 23), 1.5));
    painter.setBrush(overlay_accent());
    painter.drawEllipse(handle, 5.5, 5.5);
  }

  painter.setPen(QPen(QColor(18, 20, 23, 230), 5.0,
                      Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(center + QPointF(-9.0, 0.0),
                   center + QPointF(9.0, 0.0));
  painter.drawLine(center + QPointF(0.0, -9.0),
                   center + QPointF(0.0, 9.0));
  painter.setPen(QPen(overlay_accent(), 2.0, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(center + QPointF(-9.0, 0.0),
                   center + QPointF(9.0, 0.0));
  painter.drawLine(center + QPointF(0.0, -9.0),
                   center + QPointF(0.0, 9.0));
  painter.restore();
}

void ZoomableImagePreview::draw_tilt_shift_overlay(QPainter& painter) const {
  if (!tilt_shift_overlay_ || image_.isNull()) {
    return;
  }
  const auto target = displayed_rect();
  const auto visible_target = target.intersected(QRectF(rect()));
  if (visible_target.isEmpty()) {
    return;
  }

  const auto& overlay = *tilt_shift_overlay_;
  const auto center = tilt_center_point(overlay);
  // Patent design constraint (Apple US 8971623; docs/legal-constraints-filters.md):
  // the band boundaries carry no line or bar at all, only their handle dots.
  // Never draw a mark along a boundary, short or spanning;
  // ui_filter_gallery_tilt_shift_overlay_has_no_boundary_marks pins this.
  const auto visible_shorter =
      std::min(visible_target.width(), visible_target.height());
  // Keep an unpainted rim even at tiny zooms, at corners and when the image is
  // clipped by the viewport. Pen caps and the other handles must not bridge it.
  const auto rim = std::max(1.0, std::min(4.0, visible_shorter * 0.1));
  const auto overlay_clip = visible_target.adjusted(rim, rim, -rim, -rim);
  if (overlay_clip.isEmpty()) {
    return;
  }

  painter.save();
  painter.setClipRect(overlay_clip);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setBrush(Qt::NoBrush);

  const auto angle_handle = tilt_angle_handle_point(overlay);
  const auto opposite_angle_handle = center - (angle_handle - center);
  painter.setPen(QPen(QColor(18, 20, 23, 225), 4.0,
                      Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(opposite_angle_handle, angle_handle);
  painter.setPen(QPen(overlay_accent(), 2.0, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(opposite_angle_handle, angle_handle);

  const auto draw_handle = [&](QPointF point, bool filled) {
    painter.setPen(QPen(QColor(18, 20, 23, 230), 2.0));
    painter.setBrush(filled ? overlay_accent() : QColor(31, 33, 37, 225));
    painter.drawEllipse(point, 5.5, 5.5);
    if (!filled) {
      painter.setPen(QPen(overlay_accent(), 2.0));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(point, 4.0, 4.0);
    }
  };
  draw_handle(angle_handle, true);
  draw_handle(tilt_focus_handle_point(overlay, 1.0), true);
  draw_handle(tilt_focus_handle_point(overlay, -1.0), true);
  draw_handle(tilt_transition_handle_point(overlay, 1.0), false);
  draw_handle(tilt_transition_handle_point(overlay, -1.0), false);

  painter.setPen(QPen(QColor(18, 20, 23, 230), 5.0,
                      Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(center + QPointF(-9.0, 0.0),
                   center + QPointF(9.0, 0.0));
  painter.drawLine(center + QPointF(0.0, -9.0),
                   center + QPointF(0.0, 9.0));
  painter.setPen(QPen(overlay_accent(), 2.0, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(center + QPointF(-9.0, 0.0),
                   center + QPointF(9.0, 0.0));
  painter.drawLine(center + QPointF(0.0, -9.0),
                   center + QPointF(0.0, 9.0));
  painter.restore();
}

void ZoomableImagePreview::request_center_radius_overlay(
    NormalizedCenterRadiusOverlay overlay, bool gesture_finished) {
  overlay.center.setX(std::clamp(overlay.center.x(), 0.0, 1.0));
  overlay.center.setY(std::clamp(overlay.center.y(), 0.0, 1.0));
  if (overlay.radius) {
    overlay.radius = std::clamp(*overlay.radius, 0.0, 1.0);
  }
  if (center_radius_changed_) {
    center_radius_changed_(std::move(overlay), gesture_finished);
  }
}

void ZoomableImagePreview::request_tilt_shift_overlay(
    NormalizedTiltShiftOverlay overlay, bool gesture_finished) {
  overlay.center.setX(std::clamp(overlay.center.x(), 0.0, 1.0));
  overlay.center.setY(std::clamp(overlay.center.y(), 0.0, 1.0));
  overlay.angle_degrees = normalized_degrees(overlay.angle_degrees);
  overlay.focus_half_width =
      std::clamp(overlay.focus_half_width, 0.0, 1.0);
  overlay.transition_width =
      std::clamp(overlay.transition_width, 0.0, 1.0);
  if (tilt_shift_changed_) {
    tilt_shift_changed_(std::move(overlay), gesture_finished);
  }
}

void ZoomableImagePreview::update_interaction_cursor(QPointF position) {
  if (hand_drag_ != HandDrag::None) {
    // A drag in flight shows what it does now, whatever the keys say (Space may be up).
    setCursor(hand_drag_ == HandDrag::Pan ? QCursor(Qt::ClosedHandCursor) : zoom_magnifier_cursor(hand_drag_alt_));
    return;
  }
  if (panning_) {
    setCursor(interaction_cursor(true));
    return;
  }
  if (navigation_ && space_held_) {
    if ((navigation_modifiers_ & (Qt::ControlModifier | Qt::AltModifier)) != 0) {
      setCursor(zoom_magnifier_cursor((navigation_modifiers_ & Qt::AltModifier) != 0));
    } else {
      setCursor(Qt::OpenHandCursor);
    }
    return;
  }
  const auto handle = active_overlay_handle_ != OverlayHandle::None
                          ? active_overlay_handle_
                          : overlay_handle_at(position);
  if (handle == OverlayHandle::Center) {
    setCursor(Qt::SizeAllCursor);
  } else if (handle == OverlayHandle::Radius) {
    setCursor(Qt::SizeHorCursor);
  } else if (handle == OverlayHandle::TiltCenter) {
    setCursor(Qt::SizeAllCursor);
  } else if (handle == OverlayHandle::TiltAngle) {
    setCursor(Qt::CrossCursor);
  } else if (handle == OverlayHandle::TiltFocus ||
             handle == OverlayHandle::TiltTransition) {
    setCursor(Qt::SizeVerCursor);
  } else if (scrubby_zoom_ && !space_held_) {
    setCursor(Qt::SizeHorCursor);
  } else {
    setCursor(interaction_cursor(false));
  }
}

void ZoomableImagePreview::clamp_pan() {
  if (fit_mode_ || logical_size_.isEmpty()) {
    pan_offset_ = {};
    return;
  }
  const auto z = zoom();
  if (!view_bounds_.isEmpty()) {
    // The bounds stay in view: centered on an axis where they fit with their margin, else
    // panned no further than an edge of them, margin included, at the widget's edge.
    const auto clamp_axis = [this, z](double pan, double widget, double logical, double low, double high) {
      const auto image_start = (widget - logical * z) / 2.0;  // the image's edge at pan 0
      const auto start = image_start + low * z;
      const auto end = image_start + high * z;
      if (end - start <= widget - 2.0 * view_margin_) {
        return (widget - (end - start)) / 2.0 - start;
      }
      return std::clamp(pan, widget - view_margin_ - end, view_margin_ - start);
    };
    pan_offset_.setX(
        clamp_axis(pan_offset_.x(), width(), logical_size_.width(), view_bounds_.left(), view_bounds_.right()));
    pan_offset_.setY(
        clamp_axis(pan_offset_.y(), height(), logical_size_.height(), view_bounds_.top(), view_bounds_.bottom()));
    return;
  }
  const auto excess_x = std::max(0.0, logical_size_.width() * z - width());
  const auto excess_y = std::max(0.0, logical_size_.height() * z - height());
  pan_offset_.setX(std::clamp(pan_offset_.x(), -excess_x / 2.0,
                              excess_x / 2.0));
  pan_offset_.setY(std::clamp(pan_offset_.y(), -excess_y / 2.0,
                              excess_y / 2.0));
}

void ZoomableImagePreview::publish_state() {
  request_display_cache();
  setProperty("previewZoomPercent",
              static_cast<int>(std::lround(zoom() * 100.0)));
  setProperty("previewFitMode", fit_mode_);
  setProperty("previewPanOffset",
              QPoint(static_cast<int>(std::lround(pan_offset_.x())),
                     static_cast<int>(std::lround(pan_offset_.y()))));
  publish_overlay_state();
  if (zoom_changed_) {
    zoom_changed_();
  }
  if (view_changed_callback_) {
    view_changed_callback_();
  }
  view_changed();
}

void ZoomableImagePreview::publish_overlay_state() {
  const auto visible = center_radius_overlay_.has_value();
  const auto tilt_visible = tilt_shift_overlay_.has_value();
  const auto radius_visible =
      visible && center_radius_overlay_->radius.has_value();
  const auto center =
      visible ? center_radius_overlay_->center : QPointF(-1.0, -1.0);
  const auto radius = radius_visible ? *center_radius_overlay_->radius : -1.0;
  const auto handle_name = [this]() {
    switch (active_overlay_handle_) {
      case OverlayHandle::None:
        return QStringLiteral("none");
      case OverlayHandle::Center:
        return QStringLiteral("center");
      case OverlayHandle::Radius:
        return QStringLiteral("radius");
      case OverlayHandle::TiltCenter:
        return QStringLiteral("tiltCenter");
      case OverlayHandle::TiltAngle:
        return QStringLiteral("tiltAngle");
      case OverlayHandle::TiltFocus:
        return QStringLiteral("tiltFocus");
      case OverlayHandle::TiltTransition:
        return QStringLiteral("tiltTransition");
    }
    return QStringLiteral("none");
  }();

  setProperty("filterSpatialOverlayVisible", visible || tilt_visible);
  setProperty("filterSpatialRadiusVisible", radius_visible);
  setProperty("filterCenterXNormalized", center.x());
  setProperty("filterCenterYNormalized", center.y());
  setProperty("filterRadiusNormalized", radius);
  setProperty("filterCenterXPercent",
              visible ? static_cast<int>(std::lround(center.x() * 100.0)) : -1);
  setProperty("filterCenterYPercent",
              visible ? static_cast<int>(std::lround(center.y() * 100.0)) : -1);
  setProperty("filterRadiusPercent",
              radius_visible ? static_cast<int>(std::lround(radius * 100.0))
                             : -1);
  setProperty("filterSpatialDragging",
              active_overlay_handle_ != OverlayHandle::None);
  setProperty("filterSpatialDragHandle", handle_name);

  const auto tilt_center = tilt_visible
                               ? tilt_shift_overlay_->center
                               : QPointF(-1.0, -1.0);
  const auto tilt_angle =
      tilt_visible ? tilt_shift_overlay_->angle_degrees : 0.0;
  const auto tilt_focus =
      tilt_visible ? tilt_shift_overlay_->focus_half_width : -1.0;
  const auto tilt_transition =
      tilt_visible ? tilt_shift_overlay_->transition_width : -1.0;
  setProperty("filterTiltShiftOverlayVisible", tilt_visible);
  setProperty("filterTiltShiftCenterXNormalized", tilt_center.x());
  setProperty("filterTiltShiftCenterYNormalized", tilt_center.y());
  setProperty("filterTiltShiftAngleDegrees", tilt_angle);
  setProperty("filterTiltShiftFocusHalfWidthNormalized", tilt_focus);
  setProperty("filterTiltShiftTransitionWidthNormalized", tilt_transition);
  setProperty("filterTiltShiftFocusHalfWidthPercent",
              tilt_visible ? tilt_focus * 100.0 : -1.0);
  setProperty("filterTiltShiftTransitionWidthPercent",
              tilt_visible ? tilt_transition * 100.0 : -1.0);
  setProperty("filterTiltShiftDragging",
              active_overlay_handle_ == OverlayHandle::TiltCenter ||
                  active_overlay_handle_ == OverlayHandle::TiltAngle ||
                  active_overlay_handle_ == OverlayHandle::TiltFocus ||
                  active_overlay_handle_ == OverlayHandle::TiltTransition);
  setProperty("filterTiltShiftDragHandle",
              tilt_visible ? handle_name : QStringLiteral("none"));
  setProperty("filterTiltShiftCenterPoint",
              tilt_visible ? tilt_center_point(*tilt_shift_overlay_)
                           : QPointF(-1.0, -1.0));
  setProperty("filterTiltShiftAngleHandlePoint",
              tilt_visible ? tilt_angle_handle_point(*tilt_shift_overlay_)
                           : QPointF(-1.0, -1.0));
  setProperty("filterTiltShiftFocusHandlePoint",
              tilt_visible
                  ? tilt_focus_handle_point(*tilt_shift_overlay_, 1.0)
                  : QPointF(-1.0, -1.0));
  setProperty("filterTiltShiftTransitionHandlePoint",
              tilt_visible
                  ? tilt_transition_handle_point(*tilt_shift_overlay_, 1.0)
                  : QPointF(-1.0, -1.0));
}

void ZoomableImagePreview::set_canvas_navigation(std::optional<CanvasNavigation> navigation) {
  const bool was_on = navigation_.has_value();
  navigation_ = std::move(navigation);
  if (navigation_.has_value() == was_on) {
    return;
  }
  if (navigation_) {
    // Space is taken wherever the focus is in this widget's window, so the filter sits
    // on the application, like the main window's for the canvas.
    if (auto* app = QCoreApplication::instance(); app != nullptr) {
      app->installEventFilter(this);
    }
    install_wheel_source_hints();
  } else {
    if (auto* app = QCoreApplication::instance(); app != nullptr) {
      app->removeEventFilter(this);
    }
    end_hand_drag();
    space_held_ = false;
    end_space_key_grab(this);
  }
  update_interaction_cursor(mapFromGlobal(QCursor::pos()));
}

bool ZoomableImagePreview::navigating() const noexcept {
  return navigation_.has_value() && (space_held_ || hand_drag_ != HandDrag::None || panning_);
}

bool ZoomableImagePreview::navigation_takes_press(const QMouseEvent& event) const {
  if (!navigation_) {
    return false;
  }
  if (hand_drag_ != HandDrag::None || panning_) {
    return true;  // a second button during the drag is not a tool press either
  }
  return (event.button() == Qt::LeftButton && space_held_) || pan_buttons_.testFlag(event.button());
}

ZoomableImagePreview::HandDrag ZoomableImagePreview::hand_drag_mode_for(Qt::KeyboardModifiers modifiers) const noexcept {
  if ((modifiers & Qt::AltModifier) != 0) {
    return HandDrag::ZoomScrub;
  }
  if ((modifiers & Qt::ControlModifier) != 0) {
    // The Zoom tool's own choice between its two drags (tools/zoomScrubby).
    return navigation_ && navigation_->scrubby_zoom ? HandDrag::ZoomScrub : HandDrag::ZoomRect;
  }
  return HandDrag::Pan;
}

bool ZoomableImagePreview::navigation_key_target() const {
  if (!isVisible() || !isEnabled()) {
    return false;
  }
  // The key is this window's own: not a dialog opened over it, not another window.
  if (auto* modal = QApplication::activeModalWidget(); modal != nullptr && modal != window()) {
    return false;
  }
  const auto* focus = QApplication::focusWidget();
  if (focus == nullptr) {
    return window()->isActiveWindow();
  }
  return focus->window() == window() && !widget_takes_typed_text(focus);
}

QPointF ZoomableImagePreview::logical_point(QPointF widget_position) const {
  const auto z = zoom();
  return z > 0.0 ? (widget_position - displayed_rect().topLeft()) / z : QPointF();
}

QPointF ZoomableImagePreview::widget_point(QPointF logical_position) const {
  return displayed_rect().topLeft() + logical_position * zoom();
}

QPointF ZoomableImagePreview::clamped_to_frame(QPointF widget_position) const {
  // A press beside the image zooms toward the nearest point of its frame, not toward
  // the empty backdrop.
  const auto frame = displayed_rect();
  if (frame.isEmpty()) {
    return widget_position;
  }
  return QPointF(std::clamp(widget_position.x(), frame.left(), frame.right()),
                 std::clamp(widget_position.y(), frame.top(), frame.bottom()));
}

void ZoomableImagePreview::set_space_held(bool held) {
  if (space_held_ == held) {
    return;
  }
  space_held_ = held;
  // X11: the held key's repeats stay Patchy's while Alt zooms (GitHub issue 865).
  if (held) {
    begin_space_key_grab(this);
  } else {
    end_space_key_grab(this);
  }
  update_interaction_cursor(mapFromGlobal(QCursor::pos()));
  navigation_changed();
  update();
}

bool ZoomableImagePreview::eventFilter(QObject* watched, QEvent* event) {
  if (!navigation_) {
    return QWidget::eventFilter(watched, event);
  }
  switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
      auto* key_event = static_cast<QKeyEvent*>(event);
      const bool release = event->type() == QEvent::KeyRelease;
      if (key_event->key() == Qt::Key_Space) {
        if (release) {
          if (!space_held_) {
            return false;
          }
          if (!key_event->isAutoRepeat()) {
            set_space_held(false);
          }
          key_event->accept();
          return true;
        }
        if (!space_held_ && !navigation_key_target()) {
          return false;
        }
        // Taken here, the key never presses the focused button or ticks the focused
        // check box. The override is only claimed; the press that follows sets the state.
        // Under a stroke the key waits: its repeats arm the Hand once the stroke is over.
        if (event->type() == QEvent::KeyPress && !space_held_ && !navigation_blocked_by_gesture()) {
          navigation_modifiers_ = key_event->modifiers();
          set_space_held(true);
        }
        key_event->accept();
        return true;
      }
      if (event->type() != QEvent::ShortcutOverride &&
          (key_event->key() == Qt::Key_Control || key_event->key() == Qt::Key_Alt ||
           key_event->key() == Qt::Key_Meta) &&
          (space_held_ || hand_drag_ != HandDrag::None)) {
        // Ctrl and Alt switch the Hand's drag between its modes, and the hover cursor
        // between the hand and the magnifier; the key itself goes on to its widget.
        navigation_modifiers_ = modifiers_after_key(*key_event);
        if (hand_drag_ != HandDrag::None) {
          sync_hand_drag_mode(navigation_modifiers_);
        } else {
          update_interaction_cursor(mapFromGlobal(QCursor::pos()));
        }
      }
      return false;
    }
    case QEvent::WindowDeactivate:
      if (watched != window()) {
        return false;
      }
      [[fallthrough]];
    case QEvent::ApplicationDeactivate:
      // The key's release goes to whoever has the keyboard now.
      if (hand_drag_ != HandDrag::None && hand_drag_ != HandDrag::Pan) {
        end_hand_drag();
      }
      if (hand_drag_ == HandDrag::None) {
        set_space_held(false);
      } else {
        space_held_ = false;  // the pan goes on until its button comes up
        end_space_key_grab(this);
      }
      return false;
    default:
      return false;
  }
}

void ZoomableImagePreview::begin_hand_drag(const QMouseEvent& event) {
  const auto modifiers = event.modifiers();
  const bool alt = (modifiers & Qt::AltModifier) != 0;
  hand_press_position_ = event.position();
  hand_last_position_ = event.position();
  hand_travelled_ = false;
  // The click a release without travel makes, fixed at the press.
  hand_click_ = (modifiers & (Qt::ControlModifier | Qt::AltModifier)) == 0 ? HandClick::None
                : alt                                                     ? HandClick::Out
                                                                          : HandClick::In;
  set_hand_drag_mode(hand_drag_mode_for(modifiers), alt, event.position());
  navigation_changed();
}

void ZoomableImagePreview::set_hand_drag_mode(HandDrag mode, bool alt, QPointF widget_position) {
  // Every mode starts at the pointer's place, so a switch never moves the view.
  hand_drag_ = mode;
  hand_drag_alt_ = alt;
  switch (mode) {
    case HandDrag::Pan:
      pan_press_position_ = widget_position;
      pan_press_offset_ = pan_offset_;
      break;
    case HandDrag::ZoomRect: {
      const auto point = logical_point(widget_position);
      marquee_start_ = QPointF(std::clamp(point.x(), 0.0, static_cast<double>(logical_size_.width())),
                               std::clamp(point.y(), 0.0, static_cast<double>(logical_size_.height())));
      marquee_current_ = marquee_start_;
      break;
    }
    case HandDrag::ZoomScrub:
      scrub_anchor_ = clamped_to_frame(widget_position);
      scrub_last_position_ = widget_position;
      break;
    case HandDrag::None:
      break;
  }
  update_interaction_cursor(widget_position);
  update();  // the rectangle comes and goes with the mode
}

void ZoomableImagePreview::sync_hand_drag_mode(Qt::KeyboardModifiers modifiers) {
  // The drag follows the keys only while Space is held: Space let go keeps the mode
  // until the button comes up.
  if (hand_drag_ == HandDrag::None || !space_held_) {
    return;
  }
  const bool alt = (modifiers & Qt::AltModifier) != 0;
  const auto mode = hand_drag_mode_for(modifiers);
  if (mode == hand_drag_ && (mode != HandDrag::ZoomScrub || alt == hand_drag_alt_)) {
    return;
  }
  set_hand_drag_mode(mode, alt, hand_last_position_);
}

void ZoomableImagePreview::move_hand_drag(const QMouseEvent& event) {
  // A key that changed while another window had the keyboard still counts.
  sync_hand_drag_mode(event.modifiers());
  const auto position = event.position();
  const auto travel = position - hand_press_position_;
  if (!hand_travelled_ && std::abs(travel.x()) + std::abs(travel.y()) >= kScrubClickSlop) {
    hand_travelled_ = true;
  }
  switch (hand_drag_) {
    case HandDrag::Pan:
      pan_offset_ = pan_press_offset_ + position - pan_press_position_;
      clamp_pan();
      publish_state();
      update();
      break;
    case HandDrag::ZoomRect: {
      const auto point = logical_point(position);
      marquee_current_ = QPointF(std::clamp(point.x(), 0.0, static_cast<double>(logical_size_.width())),
                                 std::clamp(point.y(), 0.0, static_cast<double>(logical_size_.height())));
      update();
      break;
    }
    case HandDrag::ZoomScrub:
      // The live zoom waits for the click slop, then applies all of the travel at once.
      if (hand_travelled_) {
        const auto dx = position.x() - scrub_last_position_.x();
        scrub_last_position_ = position;
        if (dx != 0.0) {
          zoom_to(zoom() * std::pow(kScrubFactorPerPixel, dx), scrub_anchor_);
        }
      }
      break;
    case HandDrag::None:
      break;
  }
  hand_last_position_ = position;
}

bool ZoomableImagePreview::zoom_to_marquee(QPointF release_widget_position) {
  const auto point = logical_point(release_widget_position);
  marquee_current_ = QPointF(std::clamp(point.x(), 0.0, static_cast<double>(logical_size_.width())),
                             std::clamp(point.y(), 0.0, static_cast<double>(logical_size_.height())));
  const auto drag = release_widget_position - widget_point(marquee_start_);
  const auto marquee = QRectF(marquee_start_, marquee_current_).normalized();
  if (std::abs(drag.x()) + std::abs(drag.y()) < kScrubClickSlop || (marquee.width() <= 1.0 && marquee.height() <= 1.0)) {
    return false;
  }
  // Fit the rectangle to the widget, centered.
  const auto fit = std::min(std::max(1.0, width() - 2.0 * kMarqueeFitMargin) / std::max(marquee.width(), 1e-6),
                            std::max(1.0, height() - 2.0 * kMarqueeFitMargin) / std::max(marquee.height(), 1e-6));
  const auto target = std::clamp(fit, minimum_zoom(), kMaximumZoom);
  fit_mode_ = false;
  zoom_ = target;
  const QPointF centered_top_left((width() - logical_size_.width() * target) / 2.0,
                                  (height() - logical_size_.height() * target) / 2.0);
  pan_offset_ = QPointF(width() / 2.0, height() / 2.0) - marquee.center() * target - centered_top_left;
  clamp_pan();
  publish_state();
  update();
  return true;
}

void ZoomableImagePreview::finish_hand_drag(const QMouseEvent& event) {
  sync_hand_drag_mode(event.modifiers());
  const auto mode = std::exchange(hand_drag_, HandDrag::None);
  const auto travel = event.position() - hand_press_position_;
  const bool travelled = hand_travelled_ || std::abs(travel.x()) + std::abs(travel.y()) >= kScrubClickSlop;
  const auto click = std::exchange(hand_click_, HandClick::None);
  hand_travelled_ = false;
  // Ctrl still down: into the rectangle. A live zoom already applied itself on every
  // move. A press that never travelled is the click of the key held at the press, also
  // when that key came up just before the button.
  const bool zoomed = mode == HandDrag::ZoomRect && zoom_to_marquee(event.position());
  if (!zoomed && !travelled && click != HandClick::None) {
    zoom_step(click == HandClick::Out ? -1 : 1, clamped_to_frame(event.position()));
  }
  update_interaction_cursor(event.position());
  navigation_changed();
  update();
}

void ZoomableImagePreview::end_hand_drag() {
  if (hand_drag_ == HandDrag::None) {
    return;
  }
  hand_drag_ = HandDrag::None;
  hand_click_ = HandClick::None;
  hand_travelled_ = false;
  update_interaction_cursor(mapFromGlobal(QCursor::pos()));
  navigation_changed();
  update();  // the rectangle goes
}

// The canvas's wheel rules (CanvasWidget::wheelEvent, docs/view-navigation-wheel.md): a
// stepped wheel zooms at the pointer or pans by the preference and the modifiers, a
// trackpad's scroll pans on both axes, a pinch zooms. The step lands at once: the
// canvas's glide is its own.
void ZoomableImagePreview::navigation_wheel(QWheelEvent* event) {
  event->accept();
  if (logical_size_.isEmpty() || hand_drag_ != HandDrag::None || panning_) {
    return;  // the view holds still under its own drag
  }
  // In the GIMP-style tool modifiers Ctrl+wheel zooms and Alt+wheel pans as Ctrl does here.
  auto wheel_modifiers = event->modifiers();
  if (tool_modifier(ToolModifierRole::WheelZoom, CanvasTool::Zoom) == Qt::ControlModifier) {
    const auto ctrl = wheel_modifiers.testFlag(Qt::ControlModifier);
    wheel_modifiers.setFlag(Qt::ControlModifier, wheel_modifiers.testFlag(Qt::AltModifier));
    wheel_modifiers.setFlag(Qt::AltModifier, ctrl);
  }
  const auto zoom_by = [this, event](double factor) { zoom_to(zoom() * factor, event->position()); };

  const bool phased_scroll = CanvasWidget::wheel_event_is_continuous_scroll(*event);
  const bool unphased_scroll = !phased_scroll && event->phase() == Qt::NoScrollPhase &&
                               unphased_wheel_event_is_trackpad(*event, navigation_->scroll_device);
  if (phased_scroll || unphased_scroll) {
    if (event->phase() == Qt::ScrollBegin) {
      swallow_scroll_momentum_ = false;
    }
    // A palm on the trackpad must not slide the image under a stroke.
    if (navigation_blocked_by_gesture() ||
        (swallow_scroll_momentum_ && event->phase() == Qt::ScrollMomentum)) {
      return;
    }
    const auto delta = unphased_scroll                ? unphased_scroll_pixel_delta(*event)
                       : !event->pixelDelta().isNull() ? QPointF(event->pixelDelta())
                                                       : QPointF(event->angleDelta()) / 8.0;
    if (delta.isNull()) {
      return;
    }
    if (unphased_scroll && event->modifiers().testFlag(Qt::ControlModifier)) {
      // Where no phase arrives a pinch comes as Ctrl plus the scroll.
      zoom_by(unphased_pinch_zoom_factor(*event, delta));
      return;
    }
    if ((wheel_modifiers & Qt::AltModifier) != 0) {
      const auto travel = delta.y() != 0.0 ? delta.y() : delta.x();
      zoom_by(unphased_scroll ? CanvasWidget::continuous_scroll_zoom_factor(travel)
                              : CanvasWidget::wheel_zoom_factor(*event));
      return;
    }
    pan_by(unphased_scroll ? delta * unphased_scroll_pan_scale() : delta);
    return;
  }

  // A whole notch counts as 120 on every platform (macOS pairs it with a small pixelDelta).
  const auto angle_delta = event->angleDelta();
  const bool whole_notches = !angle_delta.isNull() && angle_delta.x() % 120 == 0 && angle_delta.y() % 120 == 0;
  const auto wheel_delta = whole_notches || event->pixelDelta().isNull() ? angle_delta : event->pixelDelta();
  const auto primary_delta = wheel_delta.y() != 0 ? wheel_delta.y() : wheel_delta.x();
  if (primary_delta == 0) {
    return;
  }
  // Alt+wheel always zooms. Checked first: Qt moves an Alt+wheel step onto the x axis on
  // Windows and Linux.
  if ((wheel_modifiers & Qt::AltModifier) != 0) {
    zoom_by(CanvasWidget::wheel_zoom_factor(*event));
    return;
  }
  constexpr double kWheelPanScale = 0.5;
  if (wheel_delta.y() == 0) {
    pan_by(QPointF(primary_delta * kWheelPanScale, 0.0));  // a tilt wheel, macOS's Shift+wheel
    return;
  }
  const bool wheel_zooms = navigation_->wheel_zooms;
  if (wheel_zooms && (wheel_modifiers & (Qt::ControlModifier | Qt::ShiftModifier)) == 0) {
    zoom_by(stepped_wheel_zoom_factor(*event, primary_delta));
    return;
  }
  // Photoshop's axes: with wheel zoom off a plain wheel scrolls vertically and Ctrl or
  // Shift horizontally; with it on Ctrl pans vertically, Shift horizontally.
  const bool pan_vertically = wheel_zooms ? (wheel_modifiers & Qt::ShiftModifier) == 0
                                          : (wheel_modifiers & (Qt::ControlModifier | Qt::ShiftModifier)) == 0;
  pan_by(pan_vertically ? QPointF(0.0, primary_delta * kWheelPanScale) : QPointF(primary_delta * kWheelPanScale, 0.0));
}

namespace {

// A label whose size hints also fit `widest`, so a longer amount never moves the row or clips.
class WideLabel final : public QLabel {
public:
  WideLabel(QString widest, QWidget* parent) : QLabel(parent), widest_(std::move(widest)) {}
  [[nodiscard]] QSize sizeHint() const override { return widened(QLabel::sizeHint()); }
  [[nodiscard]] QSize minimumSizeHint() const override { return widened(QLabel::minimumSizeHint()); }

private:
  [[nodiscard]] QSize widened(QSize hint) const {
    const auto margins = contentsMargins();
    hint.setWidth(
        std::max(hint.width(), fontMetrics().horizontalAdvance(widest_) + margins.left() + margins.right() + 4));
    return hint;
  }
  QString widest_;
};

// A push button at least as wide as its partner's own size hint, so - and + share one width
// in every font, theme and language (GitHub issue 667: "-" is narrower than "+").
class PairedWidthButton final : public QPushButton {
public:
  using QPushButton::QPushButton;
  void set_partner(PairedWidthButton* partner) { partner_ = partner; }
  [[nodiscard]] QSize sizeHint() const override {
    auto hint = QPushButton::sizeHint();
    if (partner_ != nullptr) {
      hint.setWidth(std::max(hint.width(), partner_->own_size_hint().width()));
    }
    return hint;
  }
  [[nodiscard]] QSize minimumSizeHint() const override {
    auto hint = QPushButton::minimumSizeHint();
    if (partner_ != nullptr) {
      hint.setWidth(std::max(hint.width(), partner_->own_minimum_size_hint().width()));
    }
    return hint;
  }

private:
  [[nodiscard]] QSize own_size_hint() const { return QPushButton::sizeHint(); }
  [[nodiscard]] QSize own_minimum_size_hint() const { return QPushButton::minimumSizeHint(); }
  QPointer<PairedWidthButton> partner_;
};

}  // namespace

PreviewZoomControls add_preview_zoom_controls(QHBoxLayout& row, QWidget* parent, const QString& object_prefix) {
  PreviewZoomControls controls;
  controls.caption = new QLabel(QObject::tr("Zoom:"), parent);
  controls.caption->setObjectName(object_prefix + QStringLiteral("ZoomCaption"));
  // The amount, as wide as its longest value (the zoom stops at 1600%) plus a little room.
  controls.amount = new WideLabel(QStringLiteral("1600%  "), parent);
  controls.amount->setObjectName(object_prefix + QStringLiteral("ZoomLabel"));
  controls.amount->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  // Framed push buttons, never narrower than their text; they never take focus or the
  // dialog's Enter. - and + share one width.
  const auto setup = [&](QPushButton* button, const QString& name, const QString& tooltip) {
    button->setObjectName(object_prefix + name);
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    button->setAutoDefault(false);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
  };
  const auto make_button = [&](const QString& name, const QString& text, const QString& tooltip) {
    return setup(new QPushButton(text, parent), name, tooltip);
  };
  auto* zoom_out = new PairedWidthButton(QStringLiteral("-"), parent);
  auto* zoom_in = new PairedWidthButton(QStringLiteral("+"), parent);
  zoom_out->set_partner(zoom_in);
  zoom_in->set_partner(zoom_out);
  controls.zoom_out = setup(zoom_out, QStringLiteral("ZoomOut"), QObject::tr("Zoom out"));
  controls.zoom_in = setup(zoom_in, QStringLiteral("ZoomIn"), QObject::tr("Zoom in"));
  controls.zoom_100 = make_button(QStringLiteral("Zoom100"), QStringLiteral("100%"),
                                  QObject::tr("Zoom to 100% (1 image pixel = 1 screen pixel)"));
  controls.fit = make_button(QStringLiteral("ZoomFit"), QObject::tr("Fit"), QObject::tr("Fit the image in the preview"));
  controls.fit->setCheckable(true);
  row.addWidget(controls.caption);
  row.addWidget(controls.amount);
  row.addWidget(controls.zoom_out);
  row.addWidget(controls.zoom_in);
  row.addWidget(controls.zoom_100);
  row.addWidget(controls.fit);
  return controls;
}

void connect_preview_zoom_controls(const PreviewZoomControls& controls, ZoomableImagePreview* preview) {
  if (preview == nullptr) {
    return;
  }
  const auto refresh = [controls, preview] {
    controls.amount->setText(QStringLiteral("%1%").arg(preview->property("previewZoomPercent").toInt()));
    const QSignalBlocker block(controls.fit);
    controls.fit->setChecked(preview->fit_mode());
  };
  preview->set_zoom_changed_callback(refresh);
  QObject::connect(controls.fit, &QPushButton::clicked, preview, [preview, refresh] {
    preview->zoom_to_fit();
    // A click on a checked Fit leaves it checked: the preview still fits.
    refresh();
  });
  QObject::connect(controls.zoom_100, &QPushButton::clicked, preview, [preview] { preview->zoom_to(1.0); });
  QObject::connect(controls.zoom_out, &QPushButton::clicked, preview, [preview] { preview->zoom_step(-1); });
  QObject::connect(controls.zoom_in, &QPushButton::clicked, preview, [preview] { preview->zoom_step(1); });
  if (preview->property("previewZoomPercent").isValid()) {
    refresh();
  }
}

}  // namespace patchy::ui
