#include "ui/color_field_widgets.hpp"

#include "ui/dialog_utils.hpp"

#include <QBrush>
#include <QColor>
#include <QConicalGradient>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <QSizePolicy>

#include <algorithm>
#include <cmath>

namespace patchy::ui {

namespace {
constexpr double kPi = 3.14159265358979323846;
}  // namespace

int rounded_scaled_channel(int position, int maximum_position, int maximum_value) {
  if (maximum_position <= 0) {
    return 0;
  }
  return std::clamp(static_cast<int>(std::lround(static_cast<double>(position) * maximum_value / maximum_position)), 0,
                    maximum_value);
}

QImage render_saturation_value_image(int hue, QSize size) {
  if (size.isEmpty()) {
    return {};
  }
  QImage image(size, QImage::Format_RGB32);
  const auto max_x = std::max(1, size.width() - 1);
  const auto max_y = std::max(1, size.height() - 1);
  for (int y = 0; y < size.height(); ++y) {
    auto* scanline = reinterpret_cast<QRgb*>(image.scanLine(y));
    const int value = 255 - rounded_scaled_channel(y, max_y, 255);
    for (int x = 0; x < size.width(); ++x) {
      const int saturation = rounded_scaled_channel(x, max_x, 255);
      scanline[x] = QColor::fromHsv(hue, saturation, value).rgb();
    }
  }
  return image;
}

void draw_crosshair_marker(QPainter& painter, QPointF center) {
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(QColor(10, 10, 10), 3.0));
  painter.drawLine(center + QPointF(-8.0, 0.0), center + QPointF(8.0, 0.0));
  painter.drawLine(center + QPointF(0.0, -8.0), center + QPointF(0.0, 8.0));
  painter.setPen(QPen(QColor(245, 245, 245), 1.0));
  painter.drawLine(center + QPointF(-8.0, 0.0), center + QPointF(8.0, 0.0));
  painter.drawLine(center + QPointF(0.0, -8.0), center + QPointF(0.0, 8.0));
}

ColorPlaneWidget::ColorPlaneWidget(HsvFieldSource& source, QWidget* parent) : QWidget(parent), source_(source) {
  setObjectName(QStringLiteral("patchyColorPlane"));
  setCursor(Qt::CrossCursor);
  setMinimumSize(kDefaultSize, kDefaultSize);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  setFocusPolicy(Qt::ClickFocus);  // Edit > Copy/Paste route to the picker
  coalesce_widget_drag_moves(*this);
}

void ColorPlaneWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  const auto paint_size = size();
  if (paint_size.isEmpty()) {
    return;
  }

  const auto max_x = std::max(1, paint_size.width() - 1);
  const auto max_y = std::max(1, paint_size.height() - 1);

  if (plane_hue_ != source_.hue() || plane_.size() != paint_size) {
    plane_ = render_saturation_value_image(source_.hue(), paint_size);
    plane_hue_ = source_.hue();
    ++plane_render_count_;
  }
  QPainter painter(this);
  painter.drawImage(QPoint(0, 0), plane_);
  painter.setPen(QPen(QColor(26, 26, 26), 1));
  painter.drawRect(rect().adjusted(0, 0, -1, -1));

  const double cursor_x = static_cast<double>(source_.saturation()) / 255.0 * max_x;
  const double cursor_y = static_cast<double>(255 - source_.value()) / 255.0 * max_y;
  draw_crosshair_marker(painter, QPointF(cursor_x, cursor_y));
}

void ColorPlaneWidget::mousePressEvent(QMouseEvent* event) {
  if (source_.begin_field_pick(event->modifiers(), event->button())) {
    pick_button_ = event->button();
    source_.set_saturation_value_from_point(event->position().toPoint(), size());
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void ColorPlaneWidget::mouseMoveEvent(QMouseEvent* event) {
  if (pick_button_ != Qt::NoButton && (event->buttons() & pick_button_) != 0) {
    source_.set_saturation_value_from_point(event->position().toPoint(), size());
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void ColorPlaneWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (pick_button_ != Qt::NoButton && event->button() == pick_button_) {
    pick_button_ = Qt::NoButton;
    source_.end_field_pick();
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

HueSliderWidget::HueSliderWidget(HsvFieldSource& source, QWidget* parent) : QWidget(parent), source_(source) {
  setObjectName(QStringLiteral("patchyHueSlider"));
  setCursor(Qt::PointingHandCursor);
  setMinimumSize(kDefaultWidth, ColorPlaneWidget::kDefaultSize);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  setFocusPolicy(Qt::ClickFocus);
  coalesce_widget_drag_moves(*this);
}

int HueSliderWidget::hue_at(int row, int height) {
  const int last = std::max(1, height - 1);
  return rounded_scaled_channel(last - row, last, 359);
}

int HueSliderWidget::row_of(int hue, int height) {
  const int last = std::max(1, height - 1);
  return last - rounded_scaled_channel(hue, 359, last);
}

void HueSliderWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  for (int y = 0; y < height(); ++y) {
    painter.setPen(QColor::fromHsv(hue_at(y, height()), 255, 255));
    painter.drawLine(0, y, width() - 1, y);
  }

  painter.setPen(QPen(QColor(26, 26, 26), 1));
  painter.drawRect(rect().adjusted(0, 0, -1, -1));

  const int marker_y = row_of(source_.hue(), height());
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(QColor(0, 0, 0), 3.0));
  painter.drawLine(QPointF(0.0, marker_y), QPointF(width() - 1.0, marker_y));
  painter.setPen(QPen(QColor(245, 245, 245), 1.0));
  painter.drawLine(QPointF(0.0, marker_y), QPointF(width() - 1.0, marker_y));
}

void HueSliderWidget::mousePressEvent(QMouseEvent* event) {
  if (source_.begin_field_pick(event->modifiers(), event->button())) {
    pick_button_ = event->button();
    source_.set_hue_degrees(hue_at(event->position().toPoint().y(), height()));
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void HueSliderWidget::mouseMoveEvent(QMouseEvent* event) {
  if (pick_button_ != Qt::NoButton && (event->buttons() & pick_button_) != 0) {
    source_.set_hue_degrees(hue_at(event->position().toPoint().y(), height()));
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void HueSliderWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (pick_button_ != Qt::NoButton && event->button() == pick_button_) {
    pick_button_ = Qt::NoButton;
    source_.end_field_pick();
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

ColorWheelWidget::ColorWheelWidget(HsvFieldSource& source, QWidget* parent) : QWidget(parent), source_(source) {
  setObjectName(QStringLiteral("patchyColorWheel"));
  setCursor(Qt::CrossCursor);
  setMinimumSize(kMinimumSize, kMinimumSize);
  // Expands to fill its page; the wheel stays square and centered in what it gets.
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setFocusPolicy(Qt::ClickFocus);
  coalesce_widget_drag_moves(*this);
}

ColorWheelWidget::Geometry ColorWheelWidget::wheel_geometry() const {
  const double side = std::min(width(), height());
  const QPointF center(width() / 2.0, height() / 2.0);
  const double outer = std::max(0.0, side / 2.0 - 2.0);
  // Below the default size the ring narrows with the wheel (to half its width), so a small
  // wheel in a short panel keeps a usable square.
  const double ring =
      side >= kDefaultSize ? kRingWidth : std::max(kRingWidth / 2.0, kRingWidth * side / kDefaultSize);
  const double inner = std::max(0.0, outer - ring);
  const double square_side = std::max(8.0, inner * std::sqrt(2.0) - 2.0);
  const QRectF square(center.x() - square_side / 2.0, center.y() - square_side / 2.0, square_side, square_side);
  return {center, outer, inner, square.toRect()};
}

void ColorWheelWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  const auto geometry = wheel_geometry();
  if (geometry.outer <= 0.0) {
    return;
  }

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);

  // Hue ring: a conical sweep clipped to the annulus. Qt's conical gradient runs
  // counter-clockwise from 3 o'clock, which is the same convention the press hit-test
  // uses (atan2 of the inverted y), so marker and gradient stay aligned.
  QConicalGradient ring(geometry.center, 0.0);
  for (int stop = 0; stop <= 6; ++stop) {
    ring.setColorAt(stop / 6.0, QColor::fromHsv((stop * 60) % 360, 255, 255));
  }
  QPainterPath ring_path;
  ring_path.addEllipse(geometry.center, geometry.outer, geometry.outer);
  QPainterPath hole;
  hole.addEllipse(geometry.center, geometry.inner, geometry.inner);
  painter.fillPath(ring_path.subtracted(hole), QBrush(ring));
  painter.setPen(QPen(QColor(26, 26, 26), 1));
  painter.setBrush(Qt::NoBrush);
  painter.drawEllipse(geometry.center, geometry.outer, geometry.outer);
  painter.drawEllipse(geometry.center, geometry.inner, geometry.inner);

  // Inner saturation/value square for the current hue, rendered only on a hue or size change.
  const QRect square = geometry.square;
  if (plane_hue_ != source_.hue() || plane_.size() != square.size()) {
    plane_ = render_saturation_value_image(source_.hue(), square.size());
    plane_hue_ = source_.hue();
    ++plane_render_count_;
  }
  painter.drawImage(square.topLeft(), plane_);
  painter.setPen(QPen(QColor(26, 26, 26), 1));
  painter.drawRect(square.adjusted(0, 0, -1, -1));

  // Hue marker on the ring, two-tone so it reads over any hue.
  const double angle = source_.hue() * kPi / 180.0;
  const double mid_radius = (geometry.outer + geometry.inner) / 2.0;
  const QPointF hue_marker(geometry.center.x() + mid_radius * std::cos(angle),
                           geometry.center.y() - mid_radius * std::sin(angle));
  painter.setPen(QPen(QColor(20, 20, 20), 3.0));
  painter.drawEllipse(hue_marker, 6.0, 6.0);
  painter.setPen(QPen(QColor(245, 245, 245), 1.5));
  painter.drawEllipse(hue_marker, 6.0, 6.0);

  // Saturation/value crosshair inside the square.
  const double cursor_x =
      square.left() + static_cast<double>(source_.saturation()) / 255.0 * std::max(1, square.width() - 1);
  const double cursor_y =
      square.top() + static_cast<double>(255 - source_.value()) / 255.0 * std::max(1, square.height() - 1);
  draw_crosshair_marker(painter, QPointF(cursor_x, cursor_y));
}

ColorWheelWidget::Region ColorWheelWidget::hit_test(QPoint pos) const {
  const auto geometry = wheel_geometry();
  const double distance = std::hypot(pos.x() - geometry.center.x(), pos.y() - geometry.center.y());
  if (distance >= geometry.inner - 2.0 && distance <= geometry.outer + 6.0) {
    return Region::Ring;
  }
  if (distance < geometry.inner) {
    return Region::Square;
  }
  return Region::None;
}

void ColorWheelWidget::apply(QPoint pos) {
  const auto geometry = wheel_geometry();
  if (active_ == Region::Ring) {
    double degrees = std::atan2(geometry.center.y() - pos.y(), pos.x() - geometry.center.x()) * 180.0 / kPi;
    if (degrees < 0.0) {
      degrees += 360.0;
    }
    source_.set_hue_degrees(static_cast<int>(std::lround(degrees)) % 360);
    return;
  }
  if (active_ == Region::Square) {
    const QRect square = geometry.square;
    const QPoint local(std::clamp(pos.x() - square.left(), 0, std::max(1, square.width() - 1)),
                       std::clamp(pos.y() - square.top(), 0, std::max(1, square.height() - 1)));
    source_.set_saturation_value_from_point(local, square.size());
  }
}

void ColorWheelWidget::mousePressEvent(QMouseEvent* event) {
  // Left, or right where it sets the background (begin_field_pick decides); the press's
  // button owns the drag until its release. A press outside the ring and the square
  // (the corners) picks nothing.
  if (pick_button_ == Qt::NoButton) {
    const auto region = hit_test(event->position().toPoint());
    if (region != Region::None && source_.begin_field_pick(event->modifiers(), event->button())) {
      pick_button_ = event->button();
      active_ = region;
      apply(event->position().toPoint());
      event->accept();
      return;
    }
  }
  QWidget::mousePressEvent(event);
}

void ColorWheelWidget::mouseMoveEvent(QMouseEvent* event) {
  if (pick_button_ != Qt::NoButton && (event->buttons() & pick_button_) != 0 && active_ != Region::None) {
    apply(event->position().toPoint());
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void ColorWheelWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (pick_button_ != Qt::NoButton && event->button() == pick_button_) {
    pick_button_ = Qt::NoButton;
    active_ = Region::None;
    source_.end_field_pick();
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

}  // namespace patchy::ui
