#pragma once

// A precision touchpad's two-finger pan and pinch on Windows, taken through Direct
// Manipulation the way browsers take them (GitHub issue 805): the wheel messages Windows
// otherwise makes of them wait for a large movement, lock to one axis at the start, and
// turn a pinch into whole Ctrl+wheel notches. docs/view-navigation-wheel.md, "Windows:
// Direct Manipulation", has the design and what was measured.

#include <QPointF>

class QWidget;

namespace patchy::ui {

class CanvasWidget;

// Turns the content transform Direct Manipulation reports for a gesture (translation in
// device pixels and scale, both since the gesture's reset) into the steps the canvas
// applies. A frame that scales is a pinch and its translation is dropped: the transform
// moves the content to keep the pinch center still, and the canvas zooms about the pointer
// instead. Any other frame pans.
class TouchpadManipulationTracker {
 public:
  struct Step {
    QPointF pan;       // widget pixels
    double zoom{1.0};  // factor, 1 for a pan
    [[nodiscard]] bool empty() const noexcept { return pan.isNull() && zoom == 1.0; }
  };

  void reset() noexcept;
  [[nodiscard]] Step update(double x, double y, double scale, double device_pixel_ratio) noexcept;

 private:
  double last_x_{0.0};
  double last_y_{0.0};
  double last_scale_{1.0};
};

// Windows: starts taking touchpad contacts over a canvas (a native event filter; each
// top-level window gets its viewport when a canvas in it is shown or first touched). A
// no-op elsewhere, offscreen, and where Direct Manipulation is missing, which leaves the
// wheel-message path of wheel_input.hpp in charge. Safe to call more than once.
void install_touchpad_direct_manipulation();

// Windows: makes sure the top-level window of `widget` has its viewport.
void ensure_touchpad_direct_manipulation(QWidget* widget);

}  // namespace patchy::ui
