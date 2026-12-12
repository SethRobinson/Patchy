// CanvasWidget's edge scrolling during drags (GitHub issue 809; docs/view-navigation.md, "Edge
// scrolling during drags"): the canvas side of DragEdgeScroller. A Move drag, a Free Transform
// move and the Type tool's text selection drags scroll the view while the pointer is over the
// rulers or the scroll bars, and each step applies the drag again where the pointer is. A text
// selection drag keeps scrolling wherever the pointer is outside the view; the others pause
// past the rulers and scroll bars.

#include "ui/canvas_widget.hpp"

#include <QMouseEvent>
#include <QScopedValueRollback>

#include <algorithm>
#include <utility>

namespace patchy::ui {

namespace {

// A side of the view with nothing beside it inside the canvas (the rulers are off) scrolls
// from the strip this wide just past the canvas edge, and from the view's outermost pixel, so
// a canvas that ends at the screen edge still scrolls.
constexpr double kEdgeScrollFallbackBand = 16.0;

}  // namespace

DragEdgeScrollArea CanvasWidget::drag_edge_scroll_area() const {
  DragEdgeScrollArea area;
  area.view = view_content_rect();
  area.band = QRectF(rect());
  double left = area.view.left();
  double top = area.view.top();
  double right = area.view.right();
  double bottom = area.view.bottom();
  double band_left = area.band.left();
  double band_top = area.band.top();
  double band_right = area.band.right();
  double band_bottom = area.band.bottom();
  if (left - band_left < 1.0) {
    left += 1.0;
    band_left = left - kEdgeScrollFallbackBand;
  }
  if (top - band_top < 1.0) {
    top += 1.0;
    band_top = top - kEdgeScrollFallbackBand;
  }
  if (band_right - right < 1.0) {
    right -= 1.0;
    band_right = right + kEdgeScrollFallbackBand;
  }
  if (band_bottom - bottom < 1.0) {
    bottom -= 1.0;
    band_bottom = bottom + kEdgeScrollFallbackBand;
  }
  area.view = QRectF(QPointF(left, top), QPointF(right, bottom));
  area.band = QRectF(QPointF(band_left, band_top), QPointF(band_right, band_bottom));
  area.reach = drag_edge_scroll_reach();
  return area;
}

DragEdgeScrollReach CanvasWidget::drag_edge_scroll_reach() const noexcept {
  if (drag_edge_scroll_owner_ == DragEdgeScrollOwner::External) {
    return drag_edge_scroll_external_reach_;
  }
  // Selecting text never pauses: the pointer may be anywhere while the selection grows (the
  // follow-up on GitHub issue 809). A dragged layer stops at the rulers and scroll bars.
  return dragging_text_entry_selection_ ? DragEdgeScrollReach::Anywhere : DragEdgeScrollReach::Band;
}

bool CanvasWidget::edge_scroll_drag_active() const noexcept {
  return moving_layer_ || (dragging_transform_ && transform_drag_handle_ == TransformHandle::Move) ||
         dragging_text_entry_selection_;
}

bool CanvasWidget::scroll_view_for_drag(QPointF step) {
  if (document_ == nullptr || document_->width() <= 0 || document_->height() <= 0 || width() <= 0 || height() <= 0 ||
      processing_render_wait_active_) {
    return false;
  }
  finish_zoom_animation();
  // An axis the image fits on stays put (scroll_view's rule): nothing is hidden that way.
  // The other scrolls to the pan limit every scroll shares (constrain_pan).
  const auto area = view_content_rect();
  const auto extent = view_transform().extent();
  if (extent.width() <= area.width()) {
    step.setX(0.0);
  }
  if (extent.height() <= area.height()) {
    step.setY(0.0);
  }
  if (step.isNull()) {
    return false;
  }
  const auto old_pan = pan_;
  pan_ -= step;
  constrain_pan();
  if (pan_ == old_pan) {
    return false;
  }
  ++render_cache_diagnostics_.drag_edge_scroll_steps;
  update();
  notify_view_changed();
  return true;
}

void CanvasWidget::sync_canvas_drag_edge_scroll(const QMouseEvent* applied_move) {
  if (!edge_scroll_drag_active() || (applied_move != nullptr && applied_move->buttons() == Qt::NoButton)) {
    // The drag ended, or a move says nobody holds a button (the release went elsewhere).
    if (drag_edge_scroll_owner_ == DragEdgeScrollOwner::Canvas) {
      end_drag_edge_scroll();
    }
    return;
  }
  if (applied_move == nullptr) {
    return;
  }
  drag_edge_scroll_move_ = PendingDragMove{applied_move->position(), applied_move->globalPosition(),
                                           applied_move->buttons(), applied_move->modifiers()};
  // The scroller drops a drag by itself once its pointer is gone, so ask it too.
  if (drag_edge_scroll_owner_ == DragEdgeScrollOwner::Canvas &&
      drag_edge_scroller_.state() != DragEdgeScroller::State::Idle) {
    drag_edge_scroller_.pointer_moved();
    return;
  }
  drag_edge_scroll_owner_ = DragEdgeScrollOwner::Canvas;
  drag_edge_scroll_external_reapply_ = nullptr;
  drag_edge_scroll_external_reach_ = DragEdgeScrollReach::Band;
  DragEdgeScroller::Client client;
  client.area = [this] { return drag_edge_scroll_area(); };
  client.pointer = [this]() -> std::optional<QPointF> {
    if (!edge_scroll_drag_active()) {
      return std::nullopt;
    }
    // A move recorded for this event-loop pass is where the pointer is now.
    return pending_drag_move_.has_value() ? pending_drag_move_->position : drag_edge_scroll_move_.position;
  };
  client.scroll = [this](QPointF step) { return scroll_view_for_drag(step); };
  client.reapply = [this](QPointF) { replay_drag_move_after_edge_scroll(); };
  drag_edge_scroller_.begin(std::move(client));
}

void CanvasWidget::replay_drag_move_after_edge_scroll() {
  if (!edge_scroll_drag_active()) {
    return;
  }
  // The step takes the place of the recorded move's own apply: one preview update for both.
  if (pending_drag_move_.has_value()) {
    drag_edge_scroll_move_ = *pending_drag_move_;
    pending_drag_move_.reset();
    pending_stroke_positions_.clear();
  }
  const auto move = drag_edge_scroll_move_;
  QMouseEvent replay(QEvent::MouseMove, move.position, move.global_position, Qt::NoButton, move.buttons,
                     move.modifiers);
  const QScopedValueRollback replaying(replaying_drag_move_, true);
  mouseMoveEvent(&replay);
}

void CanvasWidget::track_external_drag_edge_scroll(QPointF global_position, DragEdgeScrollReach reach,
                                                   std::function<bool(QPointF global_position)> reapply) {
  drag_edge_scroll_external_pointer_ = QPointF(mapFromGlobal(global_position));
  drag_edge_scroll_external_reach_ = reach;
  drag_edge_scroll_external_reapply_ = std::move(reapply);
  if (drag_edge_scroll_owner_ == DragEdgeScrollOwner::External &&
      drag_edge_scroller_.state() != DragEdgeScroller::State::Idle) {
    drag_edge_scroller_.pointer_moved();
    return;
  }
  drag_edge_scroll_owner_ = DragEdgeScrollOwner::External;
  DragEdgeScroller::Client client;
  client.area = [this] { return drag_edge_scroll_area(); };
  client.pointer = [this]() -> std::optional<QPointF> {
    if (!drag_edge_scroll_external_reapply_) {
      return std::nullopt;
    }
    return drag_edge_scroll_external_pointer_;
  };
  client.scroll = [this](QPointF step) { return scroll_view_for_drag(step); };
  client.reapply = [this](QPointF pointer) {
    // A copy: the drag's own handling may track again, or end, while this runs.
    const auto reapply = drag_edge_scroll_external_reapply_;
    if (reapply && !reapply(QPointF(mapToGlobal(pointer))) &&
        drag_edge_scroll_owner_ == DragEdgeScrollOwner::External) {
      end_drag_edge_scroll();
    }
  };
  drag_edge_scroller_.begin(std::move(client));
}

void CanvasWidget::end_external_drag_edge_scroll() {
  if (drag_edge_scroll_owner_ == DragEdgeScrollOwner::External) {
    end_drag_edge_scroll();
  }
}

void CanvasWidget::end_drag_edge_scroll() {
  drag_edge_scroll_owner_ = DragEdgeScrollOwner::None;
  drag_edge_scroll_external_reapply_ = nullptr;
  drag_edge_scroll_external_reach_ = DragEdgeScrollReach::Band;
  drag_edge_scroller_.stop();
}

DragEdgeScroller::State CanvasWidget::drag_edge_scroll_state() const noexcept {
  return drag_edge_scroller_.state();
}

void CanvasWidget::set_drag_edge_scroll_timer_enabled_for_testing(bool enabled) {
  drag_edge_scroller_.set_timer_enabled_for_testing(enabled);
}

bool CanvasWidget::step_drag_edge_scroll_for_testing() {
  return drag_edge_scroller_.step_for_testing();
}

}  // namespace patchy::ui
