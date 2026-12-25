#include "core/brush_tip.hpp"
#include "formats/document_flatten.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include <QAction>
#include <QApplication>
#include <QFocusEvent>
#include <QInputDevice>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QTabletEvent>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;

void ui_pen_pressure_controls_brush_size_and_opacity() {
  patchy::Document document(96, 48, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(96, 48, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 120);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.set_pen_input_settings(patchy::ui::CanvasWidget::PenInputSettings{});
  canvas.show();
  QApplication::processEvents();

  const auto low = canvas.widget_position_for_document_point(QPoint(24, 24));
  send_tablet(canvas, QEvent::TabletPress, low, 0.10);
  send_tablet(canvas, QEvent::TabletRelease, low, 0.0, Qt::LeftButton, Qt::NoButton);
  const auto high = canvas.widget_position_for_document_point(QPoint(66, 24));
  send_tablet(canvas, QEvent::TabletPress, high, 1.0);
  send_tablet(canvas, QEvent::TabletRelease, high, 0.0, Qt::LeftButton, Qt::NoButton);

  const auto* painted = document.find_layer(layer_id);
  CHECK(painted != nullptr);
  const auto& pixels = painted->pixels();
  const auto row_alpha_count = [&pixels](int y, int left, int right) {
    int count = 0;
    for (int x = left; x <= right; ++x) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++count;
      }
    }
    return count;
  };
  const auto* low_center = pixels.pixel(24, 24);
  const auto* high_center = pixels.pixel(66, 24);
  CHECK(low_center[3] > 0U);
  CHECK(low_center[3] < 80U);
  CHECK(high_center[3] >= 250U);
  CHECK(row_alpha_count(24, 56, 76) > row_alpha_count(24, 14, 34) * 2);

  const auto sample = canvas.last_pen_input_sample();
  CHECK(sample.has_value());
  CHECK(sample->pressure_available);
  CHECK(sample->pointer_type == patchy::ui::CanvasWidget::PenInputSample::PointerType::Pen);
}

void ui_pen_pressure_respects_brush_control_override() {
  // A brush whose dynamics set a size/opacity control (including Off) owns that aspect and the
  // global pressure preferences leave it alone — per aspect, Brush tool only.
  patchy::Document document(144, 48, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer(
      "Paint", solid_pixels(144, 48, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(288, 120);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.set_pen_input_settings(patchy::ui::CanvasWidget::PenInputSettings{});  // globals all on
  canvas.show();
  QApplication::processEvents();

  const auto& pixels = document.find_layer(layer_id)->pixels();
  const auto row_alpha_count = [&pixels](int y, int left, int right, int threshold) {
    int count = 0;
    for (int x = left; x <= right; ++x) {
      if (pixels.pixel(x, y)[3] > threshold) {
        ++count;
      }
    }
    return count;
  };
  const auto tap = [&canvas](QPoint document_point, qreal pressure,
                             QPointingDevice::PointerType pointer =
                                 QPointingDevice::PointerType::Pen) {
    const auto position = canvas.widget_position_for_document_point(document_point);
    send_tablet(canvas, QEvent::TabletPress, position, pressure, Qt::LeftButton, Qt::LeftButton,
                Qt::NoModifier, pointer);
    send_tablet(canvas, QEvent::TabletRelease, position, 0.0, Qt::LeftButton, Qt::NoButton,
                Qt::NoModifier, pointer);
  };

  // Size control Off: a light tap paints at the full 20px width, while opacity (still on the
  // global preference) stays pressure-faded — the override is per aspect.
  patchy::BrushDynamics size_off;
  size_off.size_control = patchy::BrushDynamicControl::Off;
  CHECK(!size_off.active());  // suppression-only overrides stay on the procedural path
  canvas.set_brush_dynamics(size_off);
  tap(QPoint(24, 24), 0.10);
  CHECK(row_alpha_count(24, 14, 34, 0) >= 17);
  CHECK(pixels.pixel(24, 24)[3] > 0U);
  CHECK(pixels.pixel(24, 24)[3] < 90U);

  // Opacity control Off as well: the same light tap now paints full-strength and full-width.
  auto both_off = size_off;
  both_off.opacity_control = patchy::BrushDynamicControl::Off;
  canvas.set_brush_dynamics(both_off);
  tap(QPoint(72, 24), 0.10);
  CHECK(row_alpha_count(24, 62, 82, 0) >= 17);
  CHECK(pixels.pixel(72, 24)[3] >= 250U);

  // Back to the defaults (follow the global preferences): the light tap shrinks like today.
  canvas.set_brush_dynamics(patchy::BrushDynamics{});
  tap(QPoint(120, 24), 0.10);
  const auto global_width = row_alpha_count(24, 110, 130, 0);
  CHECK(global_width >= 3);
  CHECK(global_width <= 10);

  // The pen's eraser end never runs dynamics, so the brush override must not leak to it: a
  // medium-pressure erase over the solid dab still cuts a pressure-sized (narrow) hole.
  canvas.set_brush_dynamics(both_off);
  tap(QPoint(72, 24), 0.30, QPointingDevice::PointerType::Eraser);
  const auto erased_width = row_alpha_count(24, 62, 82, 0) - row_alpha_count(24, 62, 82, 200);
  CHECK(erased_width >= 3);
  CHECK(erased_width <= 14);
}

void ui_pen_missing_pressure_uses_full_pressure_and_hover_does_not_paint() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(160, 120);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.show();
  QApplication::processEvents();

  const auto no_pressure_caps = QInputDevice::Capabilities(QInputDevice::Capability::Position);
  send_tablet(canvas, QEvent::TabletMove, canvas.widget_position_for_document_point(QPoint(8, 8)), 0.0,
              Qt::NoButton, Qt::NoButton, Qt::NoModifier, QPointingDevice::PointerType::Pen, no_pressure_caps);
  CHECK(document.find_layer(layer_id)->pixels().pixel(8, 8)[3] == 0U);

  const auto center = canvas.widget_position_for_document_point(QPoint(32, 24));
  send_tablet(canvas, QEvent::TabletPress, center, 0.0, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier,
              QPointingDevice::PointerType::Pen, no_pressure_caps);
  send_tablet(canvas, QEvent::TabletRelease, center, 0.0, Qt::LeftButton, Qt::NoButton, Qt::NoModifier,
              QPointingDevice::PointerType::Pen, no_pressure_caps);

  const auto& pixels = document.find_layer(layer_id)->pixels();
  CHECK(pixels.pixel(32, 24)[3] >= 250U);
  int width = 0;
  for (int x = 20; x <= 44; ++x) {
    if (pixels.pixel(x, 24)[3] > 0U) {
      ++width;
    }
  }
  CHECK(width >= 17);
  const auto sample = canvas.last_pen_input_sample();
  CHECK(sample.has_value());
  CHECK(!sample->pressure_available);
  CHECK(sample->pressure == 1.0F);
}

void ui_pen_eraser_tip_temporarily_erases_without_switching_tool() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(160, 120);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.show();
  QApplication::processEvents();

  const auto center = canvas.widget_position_for_document_point(QPoint(32, 24));
  send_tablet(canvas, QEvent::TabletPress, center, 1.0);
  send_tablet(canvas, QEvent::TabletRelease, center, 0.0, Qt::LeftButton, Qt::NoButton);
  CHECK(document.find_layer(layer_id)->pixels().pixel(32, 24)[3] >= 250U);

  send_tablet(canvas, QEvent::TabletPress, center, 1.0, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier,
              QPointingDevice::PointerType::Eraser);
  send_tablet(canvas, QEvent::TabletRelease, center, 0.0, Qt::LeftButton, Qt::NoButton, Qt::NoModifier,
              QPointingDevice::PointerType::Eraser);
  CHECK(document.find_layer(layer_id)->pixels().pixel(32, 24)[3] == 0U);
  CHECK(canvas.tool() == patchy::ui::CanvasTool::Brush);
  const auto sample = canvas.last_pen_input_sample();
  CHECK(sample.has_value());
  CHECK(sample->pointer_type == patchy::ui::CanvasWidget::PenInputSample::PointerType::Eraser);
}

void ui_pen_barrel_button_pans_instead_of_painting() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);
  canvas.show();
  QApplication::processEvents();

  const auto before_origin = canvas.widget_position_for_document_point(QPoint(0, 0));
  const auto start = QPoint(70, 60);
  send_tablet(canvas, QEvent::TabletPress, start, 1.0, Qt::RightButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletMove, start + QPoint(35, 18), 1.0, Qt::NoButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletRelease, start + QPoint(35, 18), 0.0, Qt::RightButton, Qt::NoButton);
  const auto after_origin = canvas.widget_position_for_document_point(QPoint(0, 0));

  CHECK(after_origin != before_origin);
  const auto& pixels = document.find_layer(layer_id)->pixels();
  int painted_pixels = 0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++painted_pixels;
      }
    }
  }
  CHECK(painted_pixels == 0);
}

void ui_pen_secondary_button_picks_color_without_painting() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer(
      "Paint", solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(40, 160, 220, 255)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);

  QColor picked;
  canvas.set_color_picked_callback([&picked](QColor color) { picked = color; });
  canvas.show();
  QApplication::processEvents();

  const auto point = QPoint(70, 60);
  send_tablet(canvas, QEvent::TabletPress, point, 1.0, Qt::MiddleButton, Qt::MiddleButton);
  send_tablet(canvas, QEvent::TabletMove, point + QPoint(10, 6), 1.0, Qt::NoButton, Qt::MiddleButton);
  send_tablet(canvas, QEvent::TabletRelease, point + QPoint(10, 6), 0.0, Qt::MiddleButton, Qt::NoButton);

  CHECK(picked.isValid());
  CHECK(picked.red() == 40);
  CHECK(picked.green() == 160);
  CHECK(picked.blue() == 220);

  const auto& pixels = document.find_layer(layer_id)->pixels();
  int black_pixels = 0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      const auto pixel = pixels.pixel(x, y);
      if (pixel[0] == 0U && pixel[1] == 0U && pixel[2] == 0U && pixel[3] > 0U) {
        ++black_pixels;
      }
    }
  }
  CHECK(black_pixels == 0);
}

void ui_pen_button_action_routes_to_callback() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);

  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::Undo;
  canvas.set_pen_input_settings(settings);

  std::vector<patchy::ui::PenButtonAction> actions;
  canvas.set_pen_button_action_callback(
      [&actions](patchy::ui::PenButtonAction action) { actions.push_back(action); });
  canvas.show();
  QApplication::processEvents();

  const auto point = QPoint(70, 60);
  send_tablet(canvas, QEvent::TabletPress, point, 1.0, Qt::RightButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletMove, point + QPoint(12, 8), 1.0, Qt::NoButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletRelease, point + QPoint(12, 8), 0.0, Qt::RightButton, Qt::NoButton);

  CHECK(actions.size() == 1);
  CHECK(actions.front() == patchy::ui::PenButtonAction::Undo);

  const auto& pixels = document.find_layer(layer_id)->pixels();
  int painted_pixels = 0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++painted_pixels;
      }
    }
  }
  CHECK(painted_pixels == 0);
}

void ui_pen_zoom_button_drag_changes_zoom_without_painting() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);

  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::ZoomCanvas;
  canvas.set_pen_input_settings(settings);
  canvas.show();
  QApplication::processEvents();

  const auto before_zoom = canvas.zoom();
  const auto start = QPoint(90, 100);
  send_tablet(canvas, QEvent::TabletPress, start, 1.0, Qt::RightButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletMove, start + QPoint(0, -40), 1.0, Qt::NoButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletRelease, start + QPoint(0, -40), 0.0, Qt::RightButton, Qt::NoButton);
  const auto after_zoom = canvas.zoom();

  CHECK(after_zoom > before_zoom);

  const auto& pixels = document.find_layer(layer_id)->pixels();
  int painted_pixels = 0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++painted_pixels;
      }
    }
  }
  CHECK(painted_pixels == 0);
}

void ui_pen_button_mouse_clicks_follow_pen_actions_when_pen_hovering() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);

  // The user's Wacom setup: pen buttons emitted by the driver as plain
  // right/middle mouse clicks, Upper = pan, Lower = zoom drag.
  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::PanCanvas;
  settings.secondary_button_action = patchy::ui::PenButtonAction::ZoomCanvas;
  canvas.set_pen_input_settings(settings);
  canvas.show();
  QApplication::processEvents();

  // A bare mouse middle-drag (no pen in proximity) keeps the classic pan.
  const auto start = QPoint(90, 100);
  const auto before_mouse_zoom = canvas.zoom();
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::MiddleButton, Qt::MiddleButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(0, -40), Qt::NoButton, Qt::MiddleButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(0, -40), Qt::MiddleButton, Qt::NoButton);
  CHECK(canvas.zoom() == before_mouse_zoom);

  // The same middle-drag right after a hover tablet event is the pen's lower
  // button: it must run the configured zoom drag instead of panning.
  send_tablet(canvas, QEvent::TabletMove, start, 0.0, Qt::NoButton, Qt::NoButton);
  const auto before_pen_zoom = canvas.zoom();
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::MiddleButton, Qt::MiddleButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(0, -40), Qt::NoButton, Qt::MiddleButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(0, -40), Qt::MiddleButton, Qt::NoButton);
  CHECK(canvas.zoom() > before_pen_zoom);

  // The gesture must not leave painting suppressed or a pan/zoom stuck on.
  const auto paint_from = canvas.widget_position_for_document_point(QPoint(30, 30));
  const auto paint_to = canvas.widget_position_for_document_point(QPoint(60, 30));
  drag(canvas, paint_from, paint_to);
  const auto& pixels = document.find_layer(layer_id)->pixels();
  int painted_pixels = 0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++painted_pixels;
      }
    }
  }
  CHECK(painted_pixels > 0);
}

void ui_pen_button_sets_clone_source() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Clone);

  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::SetCloneSource;
  canvas.set_pen_input_settings(settings);

  QString status;
  canvas.set_status_callback([&status](QString message) { status = std::move(message); });
  canvas.show();
  QApplication::processEvents();

  const auto widget_point = canvas.widget_position_for_document_point(QPoint(40, 30));
  send_tablet(canvas, QEvent::TabletPress, widget_point, 1.0, Qt::RightButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletRelease, widget_point, 0.0, Qt::RightButton, Qt::NoButton);

  CHECK(status.contains(QStringLiteral("Clone source set")));
}

void ui_pen_tip_paints_after_dropped_barrel_release() {
  patchy::Document document(128, 96, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(128, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(20);

  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::PickColor;
  canvas.set_pen_input_settings(settings);
  canvas.show();
  QApplication::processEvents();

  // Barrel button press with no matching release (as some tablet drivers send
  // the release as a plain mouse event) must not leave painting suppressed.
  const auto point = QPoint(80, 70);
  send_tablet(canvas, QEvent::TabletPress, point, 1.0, Qt::RightButton, Qt::RightButton);

  const auto stroke = QPoint(60, 50);
  send_tablet(canvas, QEvent::TabletPress, stroke, 1.0, Qt::LeftButton, Qt::LeftButton);
  send_tablet(canvas, QEvent::TabletMove, stroke + QPoint(6, 4), 1.0, Qt::NoButton, Qt::LeftButton);
  send_tablet(canvas, QEvent::TabletRelease, stroke + QPoint(6, 4), 0.0, Qt::LeftButton, Qt::NoButton);

  const auto& pixels = document.find_layer(layer_id)->pixels();
  int painted_pixels = 0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++painted_pixels;
      }
    }
  }
  CHECK(painted_pixels > 0);
}

void ui_pen_swap_colors_action_routes_to_callback() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(64, 64, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(120, 120);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);

  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::SwapColors;
  canvas.set_pen_input_settings(settings);

  std::vector<patchy::ui::PenButtonAction> actions;
  canvas.set_pen_button_action_callback(
      [&actions](patchy::ui::PenButtonAction action) { actions.push_back(action); });
  canvas.show();
  QApplication::processEvents();

  const auto point = QPoint(60, 60);
  send_tablet(canvas, QEvent::TabletPress, point, 1.0, Qt::RightButton, Qt::RightButton);
  send_tablet(canvas, QEvent::TabletRelease, point, 0.0, Qt::RightButton, Qt::NoButton);

  CHECK(actions.size() == 1);
  CHECK(actions.front() == patchy::ui::PenButtonAction::SwapColors);
}

void ui_pen_tilt_shape_can_elongate_brush_dabs() {
  patchy::Document document(80, 64, patchy::PixelFormat::rgba8());
  auto& layer = document.add_pixel_layer("Paint",
                                         solid_pixels(80, 64, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  const auto layer_id = layer.id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(180, 140);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(31);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  auto settings = patchy::ui::CanvasWidget::PenInputSettings{};
  settings.pressure_size = false;
  settings.pressure_opacity = false;
  settings.tilt_shape = true;
  settings.tilt_min_roundness_percent = 20;
  canvas.set_pen_input_settings(settings);
  canvas.show();
  QApplication::processEvents();

  const auto center = canvas.widget_position_for_document_point(QPoint(40, 32));
  send_tablet(canvas, QEvent::TabletPress, center, 1.0, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier,
              QPointingDevice::PointerType::Pen,
              QInputDevice::Capability::Position | QInputDevice::Capability::Pressure |
                  QInputDevice::Capability::XTilt | QInputDevice::Capability::YTilt |
                  QInputDevice::Capability::Rotation | QInputDevice::Capability::TangentialPressure |
                  QInputDevice::Capability::ZPosition,
              80.0F, 0.0F, 0.0, 0.25F, 12.0F);
  send_tablet(canvas, QEvent::TabletRelease, center, 0.0, Qt::LeftButton, Qt::NoButton, Qt::NoModifier,
              QPointingDevice::PointerType::Pen,
              QInputDevice::Capability::Position | QInputDevice::Capability::Pressure |
                  QInputDevice::Capability::XTilt | QInputDevice::Capability::YTilt |
                  QInputDevice::Capability::Rotation | QInputDevice::Capability::TangentialPressure |
                  QInputDevice::Capability::ZPosition,
              80.0F, 0.0F, 0.0, 0.25F, 12.0F);

  const auto& pixels = document.find_layer(layer_id)->pixels();
  int horizontal = 0;
  for (int x = 0; x < pixels.width(); ++x) {
    if (pixels.pixel(x, 32)[3] > 0U) {
      ++horizontal;
    }
  }
  int vertical = 0;
  for (int y = 0; y < pixels.height(); ++y) {
    if (pixels.pixel(40, y)[3] > 0U) {
      ++vertical;
    }
  }
  CHECK(horizontal > vertical * 2);
  const auto sample = canvas.last_pen_input_sample();
  CHECK(sample.has_value());
  CHECK(sample->tilt_available);
  CHECK(sample->rotation_available);
  CHECK(sample->tangential_pressure_available);
  CHECK(sample->z_available);
  CHECK(sample->x_tilt == 80.0F);
}

// Queued pen moves (discussion #883). A pen's moves coalesce per event-loop pass like a mouse's
// (docs/interactive-previews-drag-coalescing.md): a pan or a zoom drag applies the newest one, a
// stroke keeps every one with its own pressure, tilt, rotation and wheel.
struct PenReport {
  QPoint position;
  double pressure{1.0};
  float x_tilt{0.0F};
  float y_tilt{0.0F};
  double rotation{0.0};
  float wheel{0.0F};
};

std::unique_ptr<QTabletEvent> pen_move_event(QWidget& widget, const PenReport& report,
                                             Qt::MouseButtons buttons = Qt::LeftButton) {
  const auto& device = tablet_test_device(
      QPointingDevice::PointerType::Pen,
      QInputDevice::Capability::Position | QInputDevice::Capability::Pressure | QInputDevice::Capability::XTilt |
          QInputDevice::Capability::YTilt | QInputDevice::Capability::Rotation |
          QInputDevice::Capability::TangentialPressure | QInputDevice::Capability::ZPosition);
  return std::make_unique<QTabletEvent>(QEvent::TabletMove, &device, QPointF(report.position),
                                        QPointF(widget.mapToGlobal(report.position)), report.pressure, report.x_tilt,
                                        report.y_tilt, report.wheel, report.rotation, 0.0F, Qt::NoModifier,
                                        Qt::NoButton, buttons);
}

// As the window system queues it, for the next event-loop pass.
void post_pen_move(QWidget& widget, const PenReport& report, Qt::MouseButtons buttons = Qt::LeftButton) {
  QApplication::postEvent(&widget, pen_move_event(widget, report, buttons).release());
}

// Delivered now, with no event-loop pass after it.
void deliver_pen_move(QWidget& widget, const PenReport& report, Qt::MouseButtons buttons = Qt::LeftButton) {
  const auto event = pen_move_event(widget, report, buttons);
  QApplication::sendEvent(&widget, event.get());
}

// The pen leaves the tablet: the application hears it, no widget does.
void send_pen_leaves(QPoint position) {
  const auto& device = tablet_test_device(QPointingDevice::PointerType::Pen, QInputDevice::Capability::Pressure);
  QTabletEvent leave(QEvent::TabletLeaveProximity, &device, QPointF(position), QPointF(position), 0.0, 0.0F, 0.0F,
                     0.0F, 0.0, 0.0F, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
  QApplication::sendEvent(qApp, &leave);
}

void process_three_passes() {
  QApplication::processEvents();
  QApplication::processEvents();
  QApplication::processEvents();
}

void set_queued(patchy::ui::CanvasWidget& canvas, bool queued) {
  canvas.set_drag_move_coalescing_for_testing(queued ? patchy::ui::CanvasWidget::DragMoveCoalescing::AllMoves
                                                     : patchy::ui::CanvasWidget::DragMoveCoalescing::Off);
}

patchy::PixelBuffer pen_test_photo(int width, int height) {
  auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 255));
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = static_cast<std::uint8_t>((x * 7 + y * 3) % 256);
      px[1] = static_cast<std::uint8_t>((y * 5) % 256);
      px[2] = static_cast<std::uint8_t>(((x ^ y) * 11) % 256);
    }
  }
  return pixels;
}

void ui_pen_view_drags_coalesce_queued_moves() {
  using patchy::ui::CanvasTool;
  using patchy::ui::PenButtonAction;
  struct Case {
    const char* name;
    CanvasTool tool;
    Qt::MouseButton button;
    PenButtonAction action;
    bool space;
    QPoint step;
  };
  const Case cases[] = {
      {"pen button pan", CanvasTool::Brush, Qt::RightButton, PenButtonAction::PanCanvas, false, QPoint(4, 3)},
      {"Hand tool pan", CanvasTool::Pan, Qt::LeftButton, PenButtonAction::None, false, QPoint(4, 3)},
      {"Space pan", CanvasTool::Brush, Qt::LeftButton, PenButtonAction::None, true, QPoint(4, 3)},
      {"pen button zoom", CanvasTool::Brush, Qt::RightButton, PenButtonAction::ZoomCanvas, false, QPoint(0, -2)},
  };
  struct State {
    QPointF origin;
    double zoom{0.0};
  };
  for (const auto& entry : cases) {
    struct Result {
      int coalesced{0};
      State dragged;
      State released;
    };
    const auto run = [&entry](bool queued) {
      patchy::Document document(1600, 1200, patchy::PixelFormat::rgba8());
      const auto layer_id = document.add_pixel_layer("Photo", pen_test_photo(1600, 1200)).id();
      const auto before_bytes = std::as_const(*document.find_layer(layer_id)).pixels();
      patchy::ui::CanvasWidget canvas;
      canvas.resize(640, 480);
      canvas.set_document(&document);
      canvas.set_zoom(0.25);
      canvas.set_tool(entry.tool);
      patchy::ui::CanvasWidget::PenInputSettings settings;
      settings.primary_button_action = entry.action;
      canvas.set_pen_input_settings(settings);
      set_queued(canvas, queued);
      canvas.show();
      QApplication::processEvents();
      const auto state = [&canvas] { return State{canvas.widget_position_f(QPointF(0.0, 0.0)), canvas.zoom()}; };
      if (entry.space) {
        QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &space);
      }
      const auto start = canvas.widget_position_for_document_point(QPoint(600, 400));
      send_tablet(canvas, QEvent::TabletPress, start, 0.5, entry.button, entry.button);
      const auto coalesced_before = canvas.render_cache_diagnostics().drag_moves_coalesced;
      for (int move = 1; move <= 30; ++move) {
        const PenReport report{start + entry.step * move, 0.5};
        if (queued) {
          post_pen_move(canvas, report, entry.button);
        } else {
          deliver_pen_move(canvas, report, entry.button);
        }
      }
      process_three_passes();
      Result result;
      result.coalesced = canvas.render_cache_diagnostics().drag_moves_coalesced - coalesced_before;
      result.dragged = state();
      // One move applied, one only recorded, then the release.
      deliver_pen_move(canvas, PenReport{start + entry.step * 34, 0.5}, entry.button);
      deliver_pen_move(canvas, PenReport{start + entry.step * 40, 0.5}, entry.button);
      send_tablet(canvas, QEvent::TabletRelease, start + entry.step * 40, 0.0, entry.button, Qt::NoButton);
      result.released = state();
      if (entry.space) {
        QKeyEvent space(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &space);
      }
      const auto& after_bytes = std::as_const(*document.find_layer(layer_id)).pixels();
      CHECK(std::ranges::equal(before_bytes.data(), after_bytes.data()));  // and nothing was painted
      return result;
    };
    const auto sent = run(false);
    const auto queued = run(true);
    std::printf("[INFO] %s: %d of 30 queued pen moves coalesced\n", entry.name, queued.coalesced);
    CHECK(sent.coalesced == 0);
    CHECK(queued.coalesced == 29);
    const auto same = [&entry](const State& a, const State& b) {
      // A zoom drag takes the pan limits at every step it applies, so only its zoom compares.
      const auto close = entry.action == PenButtonAction::ZoomCanvas
                             ? std::abs(a.zoom - b.zoom) < 1.0e-6
                             : std::abs(a.origin.x() - b.origin.x()) < 0.01 && std::abs(a.origin.y() - b.origin.y()) < 0.01;
      if (!close) {
        std::printf("[INFO] %s: origin %.2f,%.2f zoom %.5f against %.2f,%.2f zoom %.5f\n", entry.name, a.origin.x(),
                    a.origin.y(), a.zoom, b.origin.x(), b.origin.y(), b.zoom);
      }
      return close;
    };
    CHECK(same(queued.dragged, sent.dragged));
    CHECK(same(queued.released, sent.released));
    CHECK(!same(sent.dragged, sent.released));
  }
}

void ui_pen_strokes_coalesce_queued_moves_and_keep_bytes() {
  using patchy::ui::CanvasTool;
  struct Case {
    const char* name;
    CanvasTool tool;
    int size;
    int softness;
    bool tilt_shape;
    bool tip_dynamics;
    bool reads_pen;  // the pen's pressure or tilt changes what this stroke paints
  };
  const Case cases[] = {
      {"Brush, hard", CanvasTool::Brush, 41, 0, false, false, true},
      {"Brush, soft (one dab batch)", CanvasTool::Brush, 61, 60, false, false, true},
      {"Brush, soft, tilt shapes it", CanvasTool::Brush, 61, 60, true, false, true},
      {"Brush, tip with pen dynamics", CanvasTool::Brush, 48, 0, false, true, true},
      {"Eraser, soft", CanvasTool::Eraser, 61, 40, false, false, true},
      {"Mixer Brush", CanvasTool::MixerBrush, 41, 30, false, false, true},
      {"Clone", CanvasTool::Clone, 51, 30, false, false, true},
      {"Selection Brush", CanvasTool::SelectionBrush, 31, 40, false, false, false},
  };
  for (const auto& entry : cases) {
    struct Result {
      std::vector<std::uint8_t> bytes;
      int coalesced{0};
    };
    enum class Pen { Queued, Sent, SentAtOnePressure };
    const auto paint = [&entry](Pen pen) {
      constexpr int kWidth = 700;
      constexpr int kHeight = 500;
      const bool queued = pen == Pen::Queued;
      patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
      const auto layer_id = document.add_pixel_layer("Photo", pen_test_photo(kWidth, kHeight)).id();
      patchy::ui::CanvasWidget canvas;
      canvas.resize(480, 360);
      canvas.set_document(&document);
      canvas.set_zoom(0.5);
      set_queued(canvas, queued);
      canvas.show();
      QApplication::processEvents();
      canvas.set_tool(entry.tool);
      canvas.set_primary_color(QColor(30, 90, 200));
      canvas.set_brush_size(entry.size);
      canvas.set_brush_softness(entry.softness);
      canvas.set_brush_opacity(80);
      canvas.set_brush_flow(100);
      canvas.set_brush_build_up(false);
      patchy::ui::CanvasWidget::PenInputSettings settings;
      settings.tilt_shape = entry.tilt_shape;
      canvas.set_pen_input_settings(settings);
      if (entry.tip_dynamics) {
        auto tip = std::make_shared<patchy::BrushTip>();
        tip->width = 24;
        tip->height = 8;
        tip->mask.assign(24U * 8U, 255);
        tip->default_spacing = 0.2;
        canvas.set_brush_tip(tip, QStringLiteral("pen-coalescing-bar"));
        patchy::BrushDynamics dynamics;
        dynamics.size_control = patchy::BrushDynamicControl::PenPressure;
        dynamics.angle_control = patchy::BrushDynamicControl::PenRotation;
        dynamics.roundness_control = patchy::BrushDynamicControl::PenTilt;
        dynamics.opacity_control = patchy::BrushDynamicControl::StylusWheel;
        dynamics.scatter = 0.4;
        canvas.set_brush_dynamics(dynamics);
        canvas.set_brush_dynamics_test_seed(1234);
      }
      if (entry.tool == CanvasTool::Clone) {
        canvas.set_clone_source(QPoint(500, 380));
      }
      if (entry.tool == CanvasTool::SelectionBrush) {
        canvas.set_selection_mode(patchy::ui::SelectionMode::Add);
        canvas.set_selection_brush_size(entry.size);
        canvas.set_selection_brush_hardness(60);
      }
      // A zigzag with every axis of the pen on its own rhythm: a sample that took its
      // neighbour's pressure, tilt or rotation, or a dropped point, changes the bytes.
      std::vector<PenReport> path;
      for (int index = 0; index <= 90; ++index) {
        const auto t = static_cast<double>(index);
        const auto travel = std::fmod(14.0 * t, 800.0);
        const QPointF point(100.0 + (travel < 400.0 ? travel : 800.0 - travel), 100.0 + 3.0 * t);
        PenReport report;
        report.position = canvas.widget_position_for_document_point(point.toPoint());
        if (pen != Pen::SentAtOnePressure) {
          report.pressure = 0.5 + 0.45 * std::sin(t * 0.7);
          report.x_tilt = static_cast<float>(50.0 * std::sin(t * 0.31));
          report.y_tilt = static_cast<float>(40.0 * std::cos(t * 0.23));
          report.rotation = std::fmod(t * 17.0, 360.0);
          report.wheel = static_cast<float>(0.8 * std::sin(t * 0.43));
        }
        path.push_back(report);
      }
      for (int wait = 0; wait < 200 && !canvas.render_settled(); ++wait) {
        canvas.repaint();
        QApplication::processEvents();
      }
      const auto before = canvas.render_cache_diagnostics();
      send_tablet(canvas, QEvent::TabletPress, path.front().position, path.front().pressure);
      for (std::size_t index = 1; index < path.size(); ++index) {
        if (queued) {
          // In bursts of nine per event-loop pass, then thirty at once.
          post_pen_move(canvas, path[index]);
          if (index % 9 == 0 && index <= 54) {
            QApplication::processEvents();
          }
        } else {
          deliver_pen_move(canvas, path[index]);
        }
      }
      process_three_passes();
      send_tablet(canvas, QEvent::TabletRelease, path.back().position, 0.0, Qt::LeftButton, Qt::NoButton);
      Result result;
      if (entry.tool == CanvasTool::SelectionBrush) {
        CHECK(canvas.has_selection());
        const auto selection = canvas.selection_as_grayscale();
        result.bytes.assign(selection.data().begin(), selection.data().end());
      } else {
        const auto bytes = std::as_const(*document.find_layer(layer_id)).pixels().data();
        result.bytes.assign(bytes.begin(), bytes.end());
      }
      result.coalesced = canvas.render_cache_diagnostics().drag_moves_coalesced - before.drag_moves_coalesced;
      return result;
    };
    const auto sent = paint(Pen::Sent);
    const auto queued = paint(Pen::Queued);
    std::printf("[INFO] %s: %d of 90 pen moves coalesced\n", entry.name, queued.coalesced);
    CHECK(sent.coalesced == 0);
    CHECK(queued.coalesced >= 70);
    CHECK(!sent.bytes.empty());
    if (queued.bytes != sent.bytes) {
      std::printf("[INFO] %s: the queued stroke's bytes differ from the sent one's\n", entry.name);
      CHECK(false);
    }
    if (entry.reads_pen) {
      CHECK(paint(Pen::SentAtOnePressure).bytes != sent.bytes);
    }
  }
}

// A long queued stroke redraws along its path, never the box around its whole diagonal, so a pen
// that catches up at once pays no more for it than move by move; and the screen shows the same.
void ui_pen_long_queued_stroke_redraws_along_its_path() {
  constexpr int kSize = 2000;
  for (const auto brush_size : {30, 200}) {
    struct Result {
      std::uint64_t redrawn{0};
      int full_refreshes{0};
      QImage shown;
    };
    const auto paint = [brush_size](bool queued) {
      patchy::Document document(kSize, kSize, patchy::PixelFormat::rgba8());
      document.add_pixel_layer("Photo", pen_test_photo(kSize, kSize));
      patchy::ui::CanvasWidget canvas;
      canvas.resize(560, 560);
      canvas.set_document(&document);
      canvas.set_zoom(0.25);
      set_queued(canvas, queued);
      canvas.show();
      QApplication::processEvents();
      canvas.set_tool(patchy::ui::CanvasTool::Brush);
      canvas.set_primary_color(QColor(220, 40, 30));
      canvas.set_brush_size(brush_size);
      canvas.set_brush_softness(50);
      canvas.set_brush_opacity(100);
      canvas.set_brush_flow(100);
      canvas.set_brush_build_up(false);
      canvas.set_pen_input_settings(patchy::ui::CanvasWidget::PenInputSettings{});
      const auto at = [&canvas](int along) {
        return canvas.widget_position_for_document_point(QPoint(200 + along * 1600 / 60, 200 + along * 1600 / 60));
      };
      for (int wait = 0; wait < 200 && !canvas.render_settled(); ++wait) {
        canvas.repaint();
        QApplication::processEvents();
      }
      send_tablet(canvas, QEvent::TabletPress, at(0), 0.55);
      canvas.repaint();
      const auto before = canvas.render_cache_diagnostics();
      for (int move = 1; move <= 60; ++move) {
        const PenReport report{at(move), 0.55 + 0.4 * std::sin(move * 0.21)};
        if (queued) {
          post_pen_move(canvas, report);
        } else {
          deliver_pen_move(canvas, report);
        }
      }
      process_three_passes();
      const auto after = canvas.render_cache_diagnostics();
      send_tablet(canvas, QEvent::TabletRelease, at(60), 0.0, Qt::LeftButton, Qt::NoButton);
      canvas.repaint();
      Result result;
      result.redrawn = after.dirty_region_pixels - before.dirty_region_pixels;
      result.full_refreshes = after.full_refreshes - before.full_refreshes;
      result.shown = canvas.grab().toImage();
      return result;
    };
    const auto sent = paint(false);
    const auto queued = paint(true);
    std::printf("[INFO] %d px brush: %.2f million pixels redrawn move by move, %.2f queued\n", brush_size,
                static_cast<double>(sent.redrawn) / 1.0e6, static_cast<double>(queued.redrawn) / 1.0e6);
    CHECK(sent.full_refreshes == 0);
    CHECK(queued.full_refreshes == 0);
    CHECK(queued.redrawn > 0);
    CHECK(queued.redrawn < std::max<std::uint64_t>(sent.redrawn, 600'000U));
    CHECK(queued.shown == sent.shown);
  }
}

// A pen move recorded right before the release lands, with its own pressure (the release reports
// none), and the stroke is one undo step.
void ui_pen_move_before_release_lands_with_its_pressure() {
  const auto paint = [](bool queued, double last_pressure) {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* canvas = require_canvas(window);
    require_action(window, "toolBrushAction")->trigger();
    QApplication::processEvents();
    canvas->set_view_zoom_centered(1.0);
    canvas->set_primary_color(QColor(10, 20, 30));
    canvas->set_brush_size(40);
    canvas->set_brush_softness(0);
    canvas->set_brush_opacity(100);
    canvas->set_brush_flow(100);
    canvas->set_brush_build_up(false);
    canvas->set_pen_input_settings(patchy::ui::CanvasWidget::PenInputSettings{});
    set_queued(*canvas, queued);
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    const auto flattened = [&document] {
      const auto pixels = patchy::flatten_document_rgba8(std::as_const(document));
      return std::vector<std::uint8_t>(pixels.data().begin(), pixels.data().end());
    };
    const auto before = flattened();
    const auto at = [canvas](int x, int y) { return canvas->widget_position_for_document_point(QPoint(x, y)); };
    send_tablet(*canvas, QEvent::TabletPress, at(200, 200), 0.1);
    const auto coalesced = canvas->render_cache_diagnostics().drag_moves_coalesced;
    deliver_pen_move(*canvas, PenReport{at(230, 200), 0.1});
    deliver_pen_move(*canvas, PenReport{at(300, 210), last_pressure});
    CHECK(canvas->render_cache_diagnostics().drag_moves_coalesced - coalesced == (queued ? 1 : 0));
    send_tablet(*canvas, QEvent::TabletRelease, at(300, 210), 0.0, Qt::LeftButton, Qt::NoButton);
    const auto painted = flattened();
    CHECK(painted != before);
    patchy::ui::MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    CHECK(flattened() == before);
    // Ends the pen's cursor over the window (update_pen_cursor_override), which is the application's.
    send_pen_leaves(at(300, 210));
    CHECK(QApplication::overrideCursor() == nullptr);
    return painted;
  };
  const auto sent = paint(false, 1.0);
  CHECK(paint(true, 1.0) == sent);
  CHECK(paint(false, 0.1) != sent);
}

// Whatever comes behind a pen's recorded move finds it applied: a change of barrel button, the
// pen leaving, a key, focus loss, a mouse press; and a mouse move never joins the pen's record.
void ui_pen_recorded_move_lands_before_other_input() {
  patchy::Document document(1600, 1200, patchy::PixelFormat::rgba8());
  const auto layer_id = document.add_pixel_layer("Photo", pen_test_photo(1600, 1200)).id();
  patchy::ui::CanvasWidget canvas;
  canvas.resize(640, 480);
  canvas.set_document(&document);
  canvas.set_zoom(0.25);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  patchy::ui::CanvasWidget::PenInputSettings settings;
  settings.primary_button_action = patchy::ui::PenButtonAction::PanCanvas;
  canvas.set_pen_input_settings(settings);
  set_queued(canvas, true);
  canvas.show();
  QApplication::processEvents();
  const auto start = canvas.widget_position_for_document_point(QPoint(600, 400));
  const auto check = [&](const char* name, const std::function<void(QPoint)>& input) {
    canvas.center_document_in_view();
    process_three_passes();
    const auto origin = canvas.widget_position_for_document_point(QPoint());
    send_tablet(canvas, QEvent::TabletPress, start, 0.5, Qt::RightButton, Qt::RightButton);
    deliver_pen_move(canvas, PenReport{start + QPoint(10, 5), 0.5}, Qt::RightButton);   // applied, opens a pass
    deliver_pen_move(canvas, PenReport{start + QPoint(25, 14), 0.5}, Qt::RightButton);  // recorded
    CHECK(canvas.widget_position_for_document_point(QPoint()) == origin + QPoint(10, 5));
    input(start + QPoint(25, 14));
    const auto landed = canvas.widget_position_for_document_point(QPoint()) - origin;
    if (landed != QPoint(25, 14)) {
      std::printf("[INFO] %s: the view stands at %d,%d\n", name, landed.x(), landed.y());
      CHECK(false);
    }
    send_tablet(canvas, QEvent::TabletRelease, start + QPoint(25, 14), 0.0, Qt::RightButton, Qt::NoButton);
    CHECK(canvas.widget_position_for_document_point(QPoint()) == origin + QPoint(25, 14));
  };
  check("barrel button change", [&](QPoint) {
    deliver_pen_move(canvas, PenReport{start + QPoint(60, 60), 0.5}, Qt::RightButton | Qt::MiddleButton);
    // That move is recorded in its turn; bring the pen back for the release below.
    deliver_pen_move(canvas, PenReport{start + QPoint(25, 14), 0.5}, Qt::RightButton | Qt::MiddleButton);
  });
  check("leaving proximity", send_pen_leaves);
  check("key", [&](QPoint) {
    QKeyEvent key(QEvent::KeyPress, Qt::Key_F13, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &key);
  });
  check("focus loss", [&](QPoint) {
    QFocusEvent focus_out(QEvent::FocusOut);
    QApplication::sendEvent(&canvas, &focus_out);
  });
  check("mouse move", [&](QPoint position) {
    QMouseEvent move(QEvent::MouseMove, QPointF(position), QPointF(canvas.mapToGlobal(position)), Qt::NoButton,
                     Qt::MiddleButton, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &move);
  });

  // A stroke cancelled with pen moves recorded drops them, samples and all.
  process_three_passes();
  send_tablet(canvas, QEvent::TabletPress, start, 0.5);
  const auto coalesced = canvas.render_cache_diagnostics().drag_moves_coalesced;
  deliver_pen_move(canvas, PenReport{start + QPoint(10, 0), 0.5});
  deliver_pen_move(canvas, PenReport{start + QPoint(20, 0), 0.9});
  deliver_pen_move(canvas, PenReport{start + QPoint(30, 0), 0.9});
  CHECK(canvas.render_cache_diagnostics().drag_moves_coalesced - coalesced == 2);
  canvas.set_document(&document);  // cancels the stroke, and starts the counters again
  const auto painted = std::as_const(*document.find_layer(layer_id)).pixels();
  process_three_passes();
  CHECK(canvas.render_cache_diagnostics().drag_moves_replayed == 0);
  CHECK(std::ranges::equal(painted.data(), std::as_const(*document.find_layer(layer_id)).pixels().data()));
}

// Between a pen move being recorded and applied, the Airbrush timer goes on painting where the
// stroke stands, with the pressure of that point; and a mouse move in the middle of a pen's
// queued stroke keeps its place and paints without the pen's pressure, as when sent.
void ui_pen_recorded_samples_keep_their_place_in_the_stroke() {
  const auto paint = [](bool queued) {
    patchy::Document document(700, 500, patchy::PixelFormat::rgba8());
    const auto layer_id = document.add_pixel_layer("Photo", pen_test_photo(700, 500)).id();
    patchy::ui::CanvasWidget canvas;
    canvas.resize(480, 360);
    canvas.set_document(&document);
    canvas.set_zoom(0.5);
    set_queued(canvas, queued);
    canvas.set_airbrush_timer_enabled_for_testing(false);
    canvas.show();
    QApplication::processEvents();
    canvas.set_tool(patchy::ui::CanvasTool::Brush);
    canvas.set_primary_color(QColor(200, 30, 60));
    canvas.set_brush_size(80);
    canvas.set_brush_softness(40);
    canvas.set_brush_opacity(100);
    canvas.set_brush_flow(30);
    canvas.set_brush_build_up(true);
    canvas.set_pen_input_settings(patchy::ui::CanvasWidget::PenInputSettings{});
    const auto at = [&canvas](int x, int y) { return canvas.widget_position_for_document_point(QPoint(x, y)); };
    send_tablet(canvas, QEvent::TabletPress, at(120, 120), 0.2);
    deliver_pen_move(canvas, PenReport{at(160, 130), 0.2});
    if (!queued) {
      CHECK(canvas.airbrush_tick_for_testing());
    }
    deliver_pen_move(canvas, PenReport{at(260, 150), 1.0});
    if (queued) {
      // The move above is only recorded, so this tick still paints the point before it.
      CHECK(canvas.airbrush_tick_for_testing());
    }
    process_three_passes();
    deliver_pen_move(canvas, PenReport{at(300, 200), 0.3});
    deliver_pen_move(canvas, PenReport{at(340, 260), 0.9});
    QMouseEvent mouse(QEvent::MouseMove, QPointF(at(380, 280)), QPointF(canvas.mapToGlobal(at(380, 280))),
                      Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &mouse);
    deliver_pen_move(canvas, PenReport{at(420, 260), 0.4});
    deliver_pen_move(canvas, PenReport{at(470, 200), 0.8});
    process_three_passes();
    send_tablet(canvas, QEvent::TabletRelease, at(470, 200), 0.0, Qt::LeftButton, Qt::NoButton);
    const auto bytes = std::as_const(*document.find_layer(layer_id)).pixels().data();
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
  };
  const auto queued = paint(true);
  const auto sent = paint(false);
  CHECK(queued == sent);
}

}  // namespace

std::vector<patchy::test::TestCase> pen_tablet_input_tests() {
  return {
      {"ui_pen_pressure_controls_brush_size_and_opacity",
       ui_pen_pressure_controls_brush_size_and_opacity},
      {"ui_pen_pressure_respects_brush_control_override", ui_pen_pressure_respects_brush_control_override},
      {"ui_pen_missing_pressure_uses_full_pressure_and_hover_does_not_paint",
       ui_pen_missing_pressure_uses_full_pressure_and_hover_does_not_paint},
      {"ui_pen_eraser_tip_temporarily_erases_without_switching_tool",
       ui_pen_eraser_tip_temporarily_erases_without_switching_tool},
      {"ui_pen_barrel_button_pans_instead_of_painting",
       ui_pen_barrel_button_pans_instead_of_painting},
      {"ui_pen_secondary_button_picks_color_without_painting",
       ui_pen_secondary_button_picks_color_without_painting},
      {"ui_pen_button_action_routes_to_callback",
       ui_pen_button_action_routes_to_callback},
      {"ui_pen_zoom_button_drag_changes_zoom_without_painting",
       ui_pen_zoom_button_drag_changes_zoom_without_painting},
      {"ui_pen_button_mouse_clicks_follow_pen_actions_when_pen_hovering",
       ui_pen_button_mouse_clicks_follow_pen_actions_when_pen_hovering},
      {"ui_pen_button_sets_clone_source", ui_pen_button_sets_clone_source},
      {"ui_pen_tip_paints_after_dropped_barrel_release",
       ui_pen_tip_paints_after_dropped_barrel_release},
      {"ui_pen_swap_colors_action_routes_to_callback",
       ui_pen_swap_colors_action_routes_to_callback},
      {"ui_pen_tilt_shape_can_elongate_brush_dabs",
       ui_pen_tilt_shape_can_elongate_brush_dabs},
      {"ui_pen_view_drags_coalesce_queued_moves", ui_pen_view_drags_coalesce_queued_moves},
      {"ui_pen_strokes_coalesce_queued_moves_and_keep_bytes", ui_pen_strokes_coalesce_queued_moves_and_keep_bytes},
      {"ui_pen_long_queued_stroke_redraws_along_its_path", ui_pen_long_queued_stroke_redraws_along_its_path},
      {"ui_pen_move_before_release_lands_with_its_pressure", ui_pen_move_before_release_lands_with_its_pressure},
      {"ui_pen_recorded_move_lands_before_other_input", ui_pen_recorded_move_lands_before_other_input},
      {"ui_pen_recorded_samples_keep_their_place_in_the_stroke",
       ui_pen_recorded_samples_keep_their_place_in_the_stroke},
  };
}
