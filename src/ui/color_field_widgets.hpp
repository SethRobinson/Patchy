#pragma once

// The saturation/value field, the vertical hue strip and the hue wheel, shared by the
// color picker window (color_panel.cpp, its Hue Cube and Wheel tabs) and the docked Color
// panel (color_dock_panel.cpp, its Hue Cube and Wheel views). All draw and edit an
// HsvFieldSource, which owns the HSV state and decides what a pick changes.

#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QWidget>

class QMouseEvent;
class QPainter;
class QPaintEvent;

namespace patchy::ui {

// The color a field shows and edits. Hue is 0..359; saturation and value 0..255.
class HsvFieldSource {
public:
  virtual ~HsvFieldSource() = default;

  [[nodiscard]] virtual int hue() const = 0;
  [[nodiscard]] virtual int saturation() const = 0;
  [[nodiscard]] virtual int value() const = 0;

  // An accepted press starts a pick with the press event's own modifiers (never
  // QApplication::keyboardModifiers()); the moves that follow belong to it until
  // end_field_pick, so a modifier read here holds for the whole drag.
  virtual bool begin_field_pick(Qt::KeyboardModifiers modifiers, Qt::MouseButton button = Qt::LeftButton) {
    Q_UNUSED(modifiers);
    return button == Qt::LeftButton;
  }
  virtual void end_field_pick() {}
  virtual void set_saturation_value_from_point(QPoint point, QSize size) = 0;
  // A pick on the hue strip or the wheel's ring: a hue in degrees, 0..359.
  virtual void set_hue_degrees(int hue) = 0;
};

// position / maximum_position scaled onto 0..maximum_value, rounded and clamped.
[[nodiscard]] int rounded_scaled_channel(int position, int maximum_position, int maximum_value);
// The saturation (x) / value (y) gradient for one hue.
[[nodiscard]] QImage render_saturation_value_image(int hue, QSize size);
// A two-tone crosshair (dark halo, light core) that stays visible over any color.
void draw_crosshair_marker(QPainter& painter, QPointF center);

// Saturation (x) by value (y) for the source's hue, with a crosshair at its color.
class ColorPlaneWidget final : public QWidget {
public:
  static constexpr int kDefaultSize = 188;

  ColorPlaneWidget(HsvFieldSource& source, QWidget* parent);

  [[nodiscard]] QSize sizeHint() const override { return {kDefaultSize, kDefaultSize}; }
  // How many times the gradient was rendered (the drag-cost tests read it).
  [[nodiscard]] int plane_render_count() const noexcept { return plane_render_count_; }

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

private:
  HsvFieldSource& source_;
  Qt::MouseButton pick_button_{Qt::NoButton};
  // The gradient is rendered only when the hue or the size changes, not per repaint.
  QImage plane_;
  int plane_hue_{-1};
  int plane_render_count_{0};
};

// The hues from 359 at the top to 0 at the bottom, with a line at the source's hue: the highest value
// is at the top, as in the Color panel's vertical Hue slider (GitHub issue 873).
class HueSliderWidget final : public QWidget {
public:
  // 19 px of color and a 1 px border on each side, in the color windows and the Color panel.
  static constexpr int kDefaultWidth = 21;

  HueSliderWidget(HsvFieldSource& source, QWidget* parent);

  // The hue of a row on a strip `height` px high, a row past an end giving that end's, and the row
  // of a hue. The strip's colors, its line and its picks all go through these.
  [[nodiscard]] static int hue_at(int row, int height);
  [[nodiscard]] static int row_of(int hue, int height);

  [[nodiscard]] QSize sizeHint() const override { return {kDefaultWidth, ColorPlaneWidget::kDefaultSize}; }

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

private:
  HsvFieldSource& source_;
  Qt::MouseButton pick_button_{Qt::NoButton};
};

// A hue ring (counter-clockwise from 3 o'clock, red at 0) around a saturation (x) by value
// (y) square for the source's hue, with a marker on the ring at the hue and a crosshair at
// the color. A press on the ring turns the hue, one in the square sets saturation and value,
// and the press's region owns the drag. It keeps square and centered in any size; below
// kDefaultSize the ring narrows with it, to half of kRingWidth.
class ColorWheelWidget final : public QWidget {
public:
  static constexpr int kDefaultSize = 188;
  static constexpr int kMinimumSize = 150;
  static constexpr int kRingWidth = 20;

  struct Geometry {
    QPointF center;
    double outer{0.0};
    double inner{0.0};
    QRect square;
  };

  ColorWheelWidget(HsvFieldSource& source, QWidget* parent);

  [[nodiscard]] QSize sizeHint() const override { return {kDefaultSize, kDefaultSize}; }
  [[nodiscard]] Geometry wheel_geometry() const;
  // How many times the square's gradient was rendered (the drag-cost tests read it).
  [[nodiscard]] int plane_render_count() const noexcept { return plane_render_count_; }

protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

private:
  enum class Region { None, Ring, Square };

  [[nodiscard]] Region hit_test(QPoint pos) const;
  void apply(QPoint pos);

  HsvFieldSource& source_;
  Region active_{Region::None};
  Qt::MouseButton pick_button_{Qt::NoButton};
  // The square's gradient is rendered only when the hue or the size changes.
  QImage plane_;
  int plane_hue_{-1};
  int plane_render_count_{0};
};

}  // namespace patchy::ui
