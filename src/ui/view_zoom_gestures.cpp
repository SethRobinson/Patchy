#include "ui/view_zoom_gestures.hpp"

#include <QColor>
#include <QPainter>
#include <QPen>
#include <QPixmap>

namespace patchy::ui {

QCursor zoom_magnifier_cursor(bool zoom_out) {
  QPixmap pixmap(24, 24);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  // Two passes: a dark stroke first to lay a halo, then the light ink on top so
  // the magnifier (and its +/- badge) stays legible over any canvas colour. The
  // badge is a + for zoom in and a - for zoom out.
  const auto draw = [&](const QPen& pen) {
    painter.setPen(pen);
    painter.drawEllipse(QRect(4, 4, 11, 11));
    painter.drawLine(13, 13, 21, 21);
    painter.drawLine(7, 10, 13, 10);
    if (!zoom_out) {
      painter.drawLine(10, 7, 10, 13);
    }
  };
  draw(QPen(QColor(20, 23, 28), 3));
  draw(QPen(QColor(245, 248, 252), 1.6));
  painter.end();
  return QCursor(pixmap, 10, 10);
}

void paint_zoom_marquee(QPainter& painter, const QRect& widget_rect, int dash_offset) {
  painter.save();
  painter.setBrush(QColor(65, 135, 220, 35));
  painter.setPen(Qt::NoPen);
  painter.drawRect(widget_rect);

  QPen dark(QColor(15, 18, 22), 1.0);
  dark.setDashPattern({4.0, 4.0});
  dark.setDashOffset(dash_offset + 4);
  dark.setCosmetic(true);
  QPen light(QColor(248, 250, 253), 1.0);
  light.setDashPattern({4.0, 4.0});
  light.setDashOffset(dash_offset);
  light.setCosmetic(true);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(dark);
  painter.drawRect(widget_rect);
  painter.setPen(light);
  painter.drawRect(widget_rect);
  painter.restore();
}

}  // namespace patchy::ui
