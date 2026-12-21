#pragma once

// What the canvas and the dialog previews share for their zoom gestures
// (docs/view-navigation-zoom-tool.md): the live zoom's sensitivity, the travel that
// turns a click into a drag, the Zoom tool's magnifier cursor and its marquee.

#include <QCursor>
#include <QRect>

class QPainter;

namespace patchy::ui {

// A live zoom drag multiplies the zoom by this for every pixel of horizontal travel
// (right zooms in): Scrubby Zoom, the Hand's Alt drag, the pen's ZoomCanvas drag and the
// previews' own.
inline constexpr double kZoomDragFactorPerPixel = 1.01;
// A press that travels less than this (Manhattan, widget pixels) is a click.
inline constexpr int kZoomClickSlopPx = 8;

// The magnifier with a + badge, or a - one for zooming out, legible over any artwork.
[[nodiscard]] QCursor zoom_magnifier_cursor(bool zoom_out);

// The rectangle a zoom drag will fit the view to, in widget coordinates: a faint fill
// under a dark and a light dashed line. `dash_offset` moves the dashes (the canvas
// animates them with its selection outline).
void paint_zoom_marquee(QPainter& painter, const QRect& widget_rect, int dash_offset);

}  // namespace patchy::ui
