#pragma once

// Edge scrolling for drags (GitHub issue 809; docs/view-navigation.md, "Edge scrolling during
// drags"). While a drag holds the button and the pointer sits just outside the viewport, over
// the strips beside it (the rulers and scroll bars), the view scrolls that way on a timer and
// the drag is applied again at the pointer after every step, so what is dragged follows the
// newly shown area while the mouse is still. Farther out (the toolbox, a panel, the tabs, the
// status bar, another window) each drag chooses (DragEdgeScrollReach): the scrolling pauses and
// the drag carries on untouched, or the view keeps scrolling toward the pointer.
//
// DragEdgeScroller is the shared part: the timer and the step for a pointer position. A drag
// joins by handing it a Client (where the viewport is, where the pointer is, how to scroll, how
// to apply the drag again) and telling it when the pointer moved.

#include <QPointF>
#include <QRectF>
#include <QTimer>

#include <functional>
#include <optional>

namespace patchy::ui {

// How far past the viewport a drag still scrolls the view.
enum class DragEdgeScrollReach {
  // Over the band only: past it the scrolling pauses (a Move drag, a Free Transform move).
  Band,
  // Wherever the pointer is outside the viewport, over a panel or outside the window too, with
  // no pause (a text selection drag).
  Anywhere,
};

struct DragEdgeScrollArea {
  QRectF view;  // the visible viewport, in the coordinates the pointer is given in
  QRectF band;  // the viewport plus the strips beside it that scroll
  DragEdgeScrollReach reach{DragEdgeScrollReach::Band};
};

// One timer step every kDragEdgeScrollIntervalMs. A step moves the view kDragEdgeScrollMinStep
// pixels at the viewport's edge, kDragEdgeScrollStepPerPixel more for each pixel the pointer is
// past it, and never more than kDragEdgeScrollMaxStep: the speed rises a little across a ruler
// or a scroll bar and stops there (160 to 720 pixels a second), however far out the pointer is.
inline constexpr int kDragEdgeScrollIntervalMs = 25;
inline constexpr double kDragEdgeScrollMinStep = 4.0;
inline constexpr double kDragEdgeScrollMaxStep = 18.0;
inline constexpr double kDragEdgeScrollStepPerPixel = 0.5;

// The pixels one step scrolls for a pointer at `pointer`, signed per axis toward the side the
// pointer left the viewport on. Null inside the viewport, and outside the band unless the
// area's reach is Anywhere.
[[nodiscard]] QPointF drag_edge_scroll_step(const DragEdgeScrollArea& area, QPointF pointer) noexcept;

class DragEdgeScroller {
public:
  struct Client {
    std::function<DragEdgeScrollArea()> area;
    // Where the pointer is now; nothing once the drag is over, which ends the tracking.
    std::function<std::optional<QPointF>()> pointer;
    // Scrolls the view by `step`. False when the view did not move (its scroll limit).
    std::function<bool(QPointF step)> scroll;
    // Applies the drag again at `pointer`, after a scroll. One preview update per step.
    std::function<void(QPointF pointer)> reapply;
  };
  // Idle: no drag is tracked. Paused: a drag is tracked and nothing scrolls (the pointer is
  // in the viewport, past the band of a drag that stops there, or the view is at its limit).
  // Scrolling: steps are running.
  enum class State { Idle, Paused, Scrolling };

  DragEdgeScroller();

  // Starts tracking a drag (replacing any other) and reads its pointer.
  void begin(Client client);
  // The tracked drag's pointer moved: starts or pauses the steps for where it is now.
  void pointer_moved();
  void stop();

  [[nodiscard]] State state() const noexcept;

  // Tests: with the timer off, steps run only through step_for_testing, which does what one
  // timer shot would and reports whether the view scrolled.
  void set_timer_enabled_for_testing(bool enabled);
  bool step_for_testing();

private:
  bool step();
  void set_armed(bool armed);

  QTimer timer_;
  std::optional<Client> client_;
  bool armed_{false};
  bool timer_enabled_{true};
};

}  // namespace patchy::ui
