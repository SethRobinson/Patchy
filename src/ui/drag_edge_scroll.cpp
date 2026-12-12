#include "ui/drag_edge_scroll.hpp"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <utility>

namespace patchy::ui {

namespace {

// How many pixels `value` is past the span [start, end): negative before it, positive after,
// zero inside. A pointer on the first pixel outside is one pixel past.
double pixels_past_span(double value, double start, double end) noexcept {
  if (value < start) {
    return value - start;
  }
  if (value >= end) {
    return value - end + 1.0;
  }
  return 0.0;
}

double step_for_depth(double depth) noexcept {
  if (depth == 0.0) {
    return 0.0;
  }
  const auto magnitude = std::clamp(kDragEdgeScrollMinStep + kDragEdgeScrollStepPerPixel * std::abs(depth),
                                    kDragEdgeScrollMinStep, kDragEdgeScrollMaxStep);
  return depth < 0.0 ? -magnitude : magnitude;
}

}  // namespace

QPointF drag_edge_scroll_step(const DragEdgeScrollArea& area, QPointF pointer) noexcept {
  if (area.view.isEmpty()) {
    return {};
  }
  // Past the band on either axis nothing scrolls for a drag that reaches no farther: the
  // pointer is over something else.
  if (area.reach == DragEdgeScrollReach::Band &&
      (area.band.isEmpty() || pixels_past_span(pointer.x(), area.band.left(), area.band.right()) != 0.0 ||
       pixels_past_span(pointer.y(), area.band.top(), area.band.bottom()) != 0.0)) {
    return {};
  }
  return QPointF(step_for_depth(pixels_past_span(pointer.x(), area.view.left(), area.view.right())),
                 step_for_depth(pixels_past_span(pointer.y(), area.view.top(), area.view.bottom())));
}

DragEdgeScroller::DragEdgeScroller() {
  timer_.setInterval(kDragEdgeScrollIntervalMs);
  QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] { step(); });
}

void DragEdgeScroller::begin(Client client) {
  client_ = std::move(client);
  pointer_moved();
}

void DragEdgeScroller::pointer_moved() {
  if (!client_.has_value()) {
    return;
  }
  const auto pointer = client_->pointer();
  if (!pointer.has_value()) {
    stop();
    return;
  }
  set_armed(!drag_edge_scroll_step(client_->area(), *pointer).isNull());
}

void DragEdgeScroller::stop() {
  client_.reset();
  set_armed(false);
}

DragEdgeScroller::State DragEdgeScroller::state() const noexcept {
  if (!client_.has_value()) {
    return State::Idle;
  }
  return armed_ ? State::Scrolling : State::Paused;
}

void DragEdgeScroller::set_timer_enabled_for_testing(bool enabled) {
  timer_enabled_ = enabled;
  set_armed(armed_);
}

bool DragEdgeScroller::step_for_testing() {
  return armed_ && step();
}

void DragEdgeScroller::set_armed(bool armed) {
  armed_ = armed;
  if (armed_ && timer_enabled_) {
    if (!timer_.isActive()) {
      timer_.start();
    }
  } else {
    timer_.stop();
  }
}

bool DragEdgeScroller::step() {
  if (!client_.has_value()) {
    set_armed(false);
    return false;
  }
  // A copy: applying the drag again runs its move handling, which may begin or stop tracking.
  const auto client = *client_;
  const auto pointer = client.pointer();
  if (!pointer.has_value()) {
    stop();
    return false;
  }
  const auto step = drag_edge_scroll_step(client.area(), *pointer);
  if (step.isNull() || !client.scroll(step)) {
    // Nothing to scroll from here, or the view is at its limit: wait for the pointer to move.
    set_armed(false);
    return false;
  }
  client.reapply(*pointer);
  return true;
}

}  // namespace patchy::ui
