// View rotation (docs/view-navigation-rotation.md): the CanvasViewTransform mapping, the
// canvas pivoting on the view center, navigation (Fit, scroll bars) on the rotated
// document's bounding box, rotated drawing, input, overlays and text editing.
#include "ui/canvas_view_transform.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/command_search.hpp"
#include "ui/hotkey_registry.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include "scripting_test_support.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QComboBox>
#include <QTimer>
#include <QDoubleSpinBox>
#include <QScrollBar>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QTest>
#include <QTextEdit>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;
using namespace patchy::test::ui::scripting_support;

namespace {

bool near(double a, double b, double tolerance = 1e-6) {
  return std::abs(a - b) <= tolerance;
}

bool near(QPointF a, QPointF b, double tolerance = 1e-6) {
  return near(a.x(), b.x(), tolerance) && near(a.y(), b.y(), tolerance);
}

void ui_view_transform_round_trips_at_any_angle() {
  using patchy::ui::CanvasViewTransform;
  const QSizeF document(300.0, 200.0);
  for (const double angle : {0.0, 37.0, 90.0, 180.0, -135.0, -90.0, 359.0}) {
    const CanvasViewTransform view(1.75, QPointF(12.5, -40.25), angle, document);
    for (const QPointF point : {QPointF(0.0, 0.0), QPointF(300.0, 200.0), QPointF(17.25, 133.5)}) {
      CHECK(near(view.map_to_document(view.map_to_widget(point)), point, 1e-9));
      CHECK(near(view.to_widget().map(point), view.map_to_widget(point), 1e-9));
    }
    // The bounding box starts at pan + bounds_offset and spans extent().
    const auto bounds = view.widget_bounds_of_document_rect(QRectF(QPointF(0.0, 0.0), document));
    CHECK(near(bounds.topLeft(), view.pan() + view.bounds_offset(), 1e-9));
    CHECK(near(bounds.width(), view.extent().width(), 1e-9));
    CHECK(near(bounds.height(), view.extent().height(), 1e-9));
  }
  // Angle 0 is the plain per-axis arithmetic, bit for bit.
  const CanvasViewTransform upright(1.3, QPointF(7.1, 9.3), 0.0, document);
  CHECK(upright.axis_aligned());
  CHECK(upright.map_to_widget(QPointF(5.5, 6.25)) == QPointF(7.1 + 5.5 * 1.3, 9.3 + 6.25 * 1.3));
  CHECK(upright.map_to_document(QPointF(40.0, 50.0)) == QPointF((40.0 - 7.1) / 1.3, (50.0 - 9.3) / 1.3));
  CHECK(upright.bounds_offset() == QPointF(0.0, 0.0));
  // Right angles are exact: whole pixels stay whole.
  const CanvasViewTransform quarter(2.0, QPointF(100.0, 10.0), 90.0, document);
  CHECK(quarter.map_to_widget(QPointF(3.0, 4.0)) == QPointF(100.0 - 8.0, 10.0 + 6.0));
  CHECK(near(quarter.extent().width(), 400.0) && near(quarter.extent().height(), 600.0));
  // Wrapping into (-180, 180].
  CHECK(CanvasViewTransform::normalized_angle(540.0) == 180.0);
  CHECK(CanvasViewTransform::normalized_angle(-180.0) == 180.0);
  CHECK(CanvasViewTransform::normalized_angle(-370.0) == -10.0);
  CHECK(CanvasViewTransform::normalized_angle(360.0) == 0.0);
}

void ui_view_rotation_pivots_on_the_view_center() {
  patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(300, 200, patchy::PixelFormat::rgba8(), QColor(90, 120, 200)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(500, 400);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(1.0);

  const auto pivot = canvas.view_content_rect().center();
  const auto before = canvas.document_point_for_widget_position(pivot);
  canvas.set_view_rotation(30.0);
  CHECK(canvas.view_rotation() == 30.0);
  CHECK(!canvas.view_axis_aligned());
  CHECK(near(canvas.document_point_for_widget_position(pivot), before, 1e-6));
  // Funnel round trip under rotation.
  const QPointF document_point(123.25, 45.5);
  CHECK(near(canvas.document_point_for_widget_position(canvas.widget_position_f(document_point)), document_point,
             1e-9));
  // The document's x axis points 30 degrees clockwise on screen.
  const auto along_x = canvas.widget_position_f(QPointF(100.0, 0.0)) - canvas.widget_position_f(QPointF(0.0, 0.0));
  CHECK(near(std::atan2(along_x.y(), along_x.x()) * 180.0 / 3.14159265358979323846, 30.0, 1e-9));

  canvas.set_view_rotation(390.0);  // wraps to 30: no change
  CHECK(canvas.view_rotation() == 30.0);
  canvas.set_view_rotation(0.0);
  CHECK(canvas.view_axis_aligned());
  CHECK(near(canvas.document_point_for_widget_position(pivot), before, 1e-6));
}

void ui_view_rotation_fit_and_scroll_use_the_rotated_bounds() {
  patchy::Document document(400, 100, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(400, 100, patchy::PixelFormat::rgba8(), QColor(200, 60, 40)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(500, 500);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();

  canvas.set_view_rotation(90.0);
  canvas.fit_to_view();
  // Turned a quarter, the wide strip stands upright: its 400 px side fits the height.
  const auto area = canvas.view_content_rect();
  const auto bounds = canvas.view_transform().widget_bounds_of_document_rect(QRectF(0.0, 0.0, 400.0, 100.0));
  CHECK(bounds.top() >= area.top() - 0.5);
  CHECK(bounds.bottom() <= area.bottom() + 0.5);
  CHECK(bounds.height() > bounds.width());
  CHECK(near(bounds.center(), area.center(), 0.5));

  canvas.set_view_rotation(45.0);
  canvas.fit_to_view();
  const auto diagonal = canvas.view_transform().widget_bounds_of_document_rect(QRectF(0.0, 0.0, 400.0, 100.0));
  CHECK(area.adjusted(-0.5, -0.5, 0.5, 0.5).contains(diagonal));

  // Zoomed in, the scroll bars span the rotated bounding box: moving a bar pans it.
  canvas.set_zoom_centered(4.0);
  const auto extent = canvas.view_transform().extent();
  QScrollBar* wide_bar = nullptr;
  for (auto* bar : canvas.findChildren<QScrollBar*>()) {
    if (bar->orientation() == Qt::Horizontal) {
      wide_bar = bar;
    }
  }
  CHECK(wide_bar != nullptr);
  if (wide_bar != nullptr) {
    CHECK(wide_bar->maximum() > 0);
    CHECK(wide_bar->maximum() + wide_bar->pageStep() >= static_cast<int>(extent.width() * 0.8));
    const auto before = canvas.widget_position_f(QPointF(200.0, 50.0));
    wide_bar->setValue(wide_bar->value() + 50);
    const auto after = canvas.widget_position_f(QPointF(200.0, 50.0));
    CHECK(near(after.x() - before.x(), -50.0, 1.0));
    CHECK(near(after.y(), before.y(), 1e-6));
  }
}

// A document whose every pixel has its own color, so a misplaced pixel shows.
patchy::PixelBuffer gradient_pixels(int width, int height) {
  auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(Qt::black));
  const auto data = pixels.data();
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto* pixel =
          data.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
      pixel[0] = static_cast<std::uint8_t>(20 + x * 9);
      pixel[1] = static_cast<std::uint8_t>(20 + y * 13);
      pixel[2] = static_cast<std::uint8_t>(((x + y) % 2) * 200 + 30);
      pixel[3] = 255;
    }
  }
  return pixels;
}

// Every document pixel shows, at its mapped center, in its own color: the rotated draw
// places the image exactly where the view transform says, and the upright view still does.
void ui_view_rotation_renders_each_pixel_under_its_mapped_center() {
  constexpr int kWidth = 20;
  constexpr int kHeight = 14;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", gradient_pixels(kWidth, kHeight));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(420, 420);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(8.0);

  for (const double angle : {0.0, 90.0, 180.0, 30.0, -63.0}) {
    canvas.set_view_rotation(angle);
    canvas.center_document_in_view();
    const auto frame = canvas.grab().toImage();
    const auto ratio = frame.devicePixelRatio();
    const auto area = canvas.view_content_rect().adjusted(2.0, 2.0, -2.0, -2.0);
    int checked = 0;
    int wrong = 0;
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        const auto center = canvas.widget_position_f(QPointF(x + 0.5, y + 0.5));
        if (!area.contains(center)) {
          continue;
        }
        ++checked;
        const auto shown = frame.pixelColor(QPoint(static_cast<int>(center.x() * ratio),
                                                   static_cast<int>(center.y() * ratio)));
        const QColor expected(20 + x * 9, 20 + y * 13, ((x + y) % 2) * 200 + 30);
        if (!color_close(shown, expected, 3)) {
          ++wrong;
        }
      }
    }
    CHECK(checked > kWidth * kHeight / 2);
    CHECK(wrong == 0);
  }
}

// A brush stroke under a rotated view paints where the pointer is: the press lands on
// the document point under it, and a drag along a document row stays on that row.
void ui_view_rotation_brush_paints_under_the_pointer() {
  patchy::Document document(120, 80, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(120, 80, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(360, 360);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(5);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(2.0);
  canvas.set_view_rotation(30.0);

  const auto widget_point = [&canvas](QPoint document_point) {
    return canvas.widget_position_f(QPointF(document_point) + QPointF(0.5, 0.5)).toPoint();
  };
  send_mouse(canvas, QEvent::MouseButtonPress, widget_point(QPoint(20, 30)), Qt::LeftButton, Qt::LeftButton);
  for (int x = 24; x <= 80; x += 4) {
    send_mouse(canvas, QEvent::MouseMove, widget_point(QPoint(x, 30)), Qt::NoButton, Qt::LeftButton);
  }
  send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(QPoint(80, 30)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(canvas_pixel(canvas, QPoint(20, 30)).red() < 80);
  CHECK(canvas_pixel(canvas, QPoint(50, 30)).red() < 80);
  CHECK(canvas_pixel(canvas, QPoint(80, 30)).red() < 80);
  // Off the row stays white: the stroke followed the document row, not a screen line.
  CHECK(color_close(canvas_pixel(canvas, QPoint(50, 40)), QColor(Qt::white), 2));
  CHECK(color_close(canvas_pixel(canvas, QPoint(80, 20)), QColor(Qt::white), 2));
}

// A Rectangular Marquee dragged under a rotated view selects a rectangle on the
// document's axes, from the press point to the release point (as in other editors).
void ui_view_rotation_marquee_selects_a_document_rectangle() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(360, 360);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(2.0);
  canvas.set_view_rotation(-40.0);

  const auto widget_point = [&canvas](QPoint document_point) {
    return canvas.widget_position_f(QPointF(document_point)).toPoint();
  };
  send_mouse(canvas, QEvent::MouseButtonPress, widget_point(QPoint(20, 15)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, widget_point(QPoint(50, 40)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, widget_point(QPoint(90, 70)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(QPoint(90, 70)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(canvas.has_selection());
  const auto bounds = canvas.selected_document_region().boundingRect();
  CHECK(std::abs(bounds.left() - 20) <= 1 && std::abs(bounds.top() - 15) <= 1);
  CHECK(std::abs(bounds.right() + 1 - 90) <= 1 && std::abs(bounds.bottom() + 1 - 70) <= 1);
  // A full rectangle: the corners of the bounds are selected too.
  CHECK(canvas.selection_contains(QPoint(22, 68)));
  CHECK(canvas.selection_contains(QPoint(88, 17)));
}

// Free Transform under a quarter turn: the box's handles sit on the turned corners, the
// resize cursor points along the corner's on-screen direction, and dragging a corner
// resizes the box in document space.
void ui_view_rotation_free_transform_handles_follow_the_view() {
  patchy::Document document(160, 110, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", gradient_pixels(160, 110));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(480, 480);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(1.5);
  canvas.set_view_rotation(90.0);
  CHECK(canvas.begin_free_transform());
  QApplication::processEvents();

  const auto corner = canvas.widget_position_f(QPointF(160.0, 110.0)).toPoint();
  send_mouse(canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
  // The bottom-right corner points down-right on an upright box; turned a quarter
  // clockwise it points down-left.
  CHECK(canvas.cursor().shape() == Qt::SizeBDiagCursor);
  const auto middle = canvas.widget_position_f(QPointF(80.0, 55.0)).toPoint();
  send_mouse(canvas, QEvent::MouseMove, middle, Qt::NoButton, Qt::NoButton);
  CHECK(canvas.cursor().shape() == Qt::SizeAllCursor);

  const auto target = canvas.widget_position_f(QPointF(190.0, 130.0)).toPoint();
  send_mouse(canvas, QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, (corner + target) / 2, Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, target, Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, target, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto quad = canvas.free_transform_quad();
  CHECK(near(quad[0], QPointF(0.0, 0.0), 1.0));
  CHECK(near(quad[2], QPointF(190.0, 130.0), 1.5));
  save_widget_artifact("view_rotation_free_transform", canvas);
  canvas.cancel_free_transform();
}

// Every overlay family draws under a rotated view without leaving the frame: rulers,
// grid, guides, the selection's ants and the crop box. The capture is the visual check.
void ui_view_rotation_overlays_draw_under_rotation() {
  patchy::Document document(160, 110, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", gradient_pixels(160, 110));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 440);
  canvas.set_document(&document);
  canvas.set_rulers_visible(true);
  canvas.set_grid_visible(true);
  canvas.add_guide(patchy::GuideOrientation::Vertical, 40 * 32);
  canvas.add_guide(patchy::GuideOrientation::Horizontal, 30 * 32);
  canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(2.0);
  canvas.set_view_rotation(25.0);

  const auto widget_point = [&canvas](QPoint document_point) {
    return canvas.widget_position_f(QPointF(document_point)).toPoint();
  };
  send_mouse(canvas, QEvent::MouseButtonPress, widget_point(QPoint(30, 20)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, widget_point(QPoint(100, 80)), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(QPoint(100, 80)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas.has_selection());
  const auto overlays = canvas.grab().toImage();
  CHECK(!overlays.isNull());
  save_widget_artifact("view_rotation_overlays", canvas);

  canvas.set_tool(patchy::ui::CanvasTool::Crop);
  QApplication::processEvents();
  if (canvas.crop_session_active()) {
    save_widget_artifact("view_rotation_crop", canvas);
    canvas.cancel_crop_session();
  }
  // Back upright, the same document draws exactly as before the turn.
  canvas.set_view_rotation(0.0);
  CHECK(canvas.view_axis_aligned());
}


// Typing under a rotated view edits through the transformed overlay, which turns with the
// canvas: the plain inline editor is an upright widget and could not.
void ui_view_rotation_text_editing_turns_with_the_view() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  CHECK(canvas != nullptr);
  if (canvas == nullptr) {
    return;
  }
  canvas->set_view_rotation(30.0);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto click = canvas->widget_position_f(QPointF(120.0, 120.0)).toPoint();
  send_mouse(*canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  QTest::keyClicks(editor, QStringLiteral("Turned"));
  process_events_for(200);
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
  CHECK(overlay != nullptr && overlay->isVisible());
  if (overlay == nullptr) {
    return;
  }
  // The editor outline's top edge runs along the document's x axis: 30 degrees on screen.
  const auto polygon = overlay->property("patchy.transformedTextEditorPolygon").toList();
  CHECK(polygon.size() == 4);
  if (polygon.size() == 4) {
    const auto edge = polygon[1].toPointF() - polygon[0].toPointF();
    CHECK(near(std::atan2(edge.y(), edge.x()) * 180.0 / 3.14159265358979323846, 30.0, 0.5));
  }
  save_widget_artifact("view_rotation_text", *canvas);
}


// The Rotate View tool (R): the palette groups it with the Hand, a drag turns the view
// about the view center, Shift snaps to 15 degrees, Escape turns it upright, and the View
// menu steps 15 degrees. The options bar's angle follows the view.
void ui_view_rotation_tool_and_commands() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  CHECK(canvas != nullptr);
  if (canvas == nullptr) {
    return;
  }
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_R);
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::RotateView);
  CHECK(require_action(window, "toolRotateViewAction")->isChecked());

  const auto pivot = canvas->view_content_rect().center();
  const auto start = (pivot + QPointF(120.0, 0.0)).toPoint();
  // A quarter turn clockwise around the pivot, held to 15-degree steps by Shift.
  const auto end = (pivot + QPointF(3.0, 120.0)).toPoint();
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, (pivot + QPointF(85.0, 85.0)).toPoint(), Qt::NoButton, Qt::LeftButton,
             Qt::ShiftModifier);
  CHECK(canvas->rotating_view());
  send_mouse(*canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(!canvas->rotating_view());
  CHECK(near(canvas->view_rotation(), 90.0, 1e-9));
  auto* angle_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("rotateViewAngleSpin"));
  CHECK(angle_spin != nullptr && near(angle_spin->value(), 90.0, 0.05));

  require_action(window, "viewRotateLeftAction")->trigger();
  CHECK(near(canvas->view_rotation(), 75.0, 1e-9));
  require_action(window, "viewRotateRightAction")->trigger();
  require_action(window, "viewRotateRightAction")->trigger();
  CHECK(near(canvas->view_rotation(), 105.0, 1e-9));
  if (angle_spin != nullptr) {
    angle_spin->setValue(-30.0);
    CHECK(near(canvas->view_rotation(), -30.0, 1e-9));
  }
  QApplication::processEvents();
  save_widget_artifact("view_rotation_window", window);

  QTest::keyClick(canvas, Qt::Key_Escape);
  CHECK(canvas->view_rotation() == 0.0);
  // An unused Escape turns the view upright with any tool; a Free Transform's Escape
  // cancels the transform first and leaves the view turned.
  require_action(window, "toolBrushAction")->trigger();
  canvas->set_view_rotation(30.0);
  QTest::keyClick(canvas, Qt::Key_Escape);
  CHECK(canvas->view_rotation() == 0.0);
  require_action(window, "toolMoveAction")->trigger();
  canvas->set_view_rotation(30.0);
  if (canvas->begin_free_transform()) {
    QTest::keyClick(canvas, Qt::Key_Escape);
    CHECK(!canvas->free_transform_active());
    CHECK(canvas->view_rotation() == 30.0);
  }
  QTest::keyClick(canvas, Qt::Key_Escape);
  CHECK(canvas->view_rotation() == 0.0);
  canvas->set_view_rotation(45.0);
  require_action(window, "viewRotateResetAction")->trigger();
  CHECK(canvas->view_rotation() == 0.0);
  // Smudge gave R to Rotate View; the detail group's Shift+R still reaches it.
  CHECK(require_action(window, "toolSmudgeAction")->shortcut().isEmpty());
}

// The View menu under its title with one submenu open beside its row, painted onto the
// window grab and saved as `name` (with `name`_view_menu and `name`_submenu beside it). The
// submenu goes where a screen with room shows it, right of its row with the first entry
// level with it: the narrow offscreen screen may have put the popup on the other side.
void save_view_menu_with_submenu(patchy::ui::MainWindow& window, QMenu& view_menu, QMenu& submenu, QAction& first,
                                 const std::string& name) {
  auto* entry = submenu.menuAction();
  const auto title_rect = window.menuBar()->actionGeometry(view_menu.menuAction());
  view_menu.popup(window.menuBar()->mapToGlobal(title_rect.bottomLeft()));
  QApplication::processEvents();
  view_menu.setActiveAction(entry);
  submenu.popup(view_menu.mapToGlobal(view_menu.actionGeometry(entry).topRight()));
  QApplication::processEvents();
  submenu.setActiveAction(&first);
  QApplication::processEvents();
  CHECK(view_menu.isVisible() && submenu.isVisible());
  const auto view_shot = capture_widget_artifact(name + "_view_menu", view_menu);
  const auto submenu_shot = capture_widget_artifact(name + "_submenu", submenu);
  auto shot = window.grab().toImage();
  const auto ratio = shot.devicePixelRatio();
  const auto window_origin = window.mapToGlobal(QPoint(0, 0));
  const QRect view_rect(view_menu.mapToGlobal(QPoint(0, 0)) - window_origin, view_menu.size());
  const auto entry_row = view_menu.actionGeometry(entry);
  const QRect submenu_rect(
      QPoint(view_rect.right() + 1 + view_menu.style()->pixelMetric(QStyle::PM_SubMenuOverlap, nullptr, &view_menu),
             view_rect.top() + entry_row.top() - submenu.actionGeometry(&first).top()),
      submenu.size());
  if (!view_shot.isNull() && !submenu_shot.isNull()) {
    {
      QPainter painter(&shot);
      painter.drawImage(view_rect.topLeft(), view_shot);
      painter.drawImage(submenu_rect.topLeft(), submenu_shot);
    }
    const auto crop = view_rect.united(submenu_rect).adjusted(-8, -(title_rect.height() + 8), 40, 12)
                          .intersected(QRect(QPoint(0, 0), window.size()));
    save_image_artifact(name, shot.copy(QRect(crop.topLeft() * ratio, crop.size() * ratio)));
  }
  submenu.close();
  view_menu.close();
  QApplication::processEvents();
}

// GitHub issue 827: the three rotate commands sit in View > Rotate View, with a separator
// after the zoom rows and one before Proof Colors, so the View menu fits a small screen.
// Only the menu place moved: the object names, command ids and (empty) default keys stay.
void ui_view_menu_groups_rotate_commands_in_a_submenu() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* rotate_menu = window.findChild<QMenu*>(QStringLiteral("viewRotateMenu"));
  CHECK(rotate_menu != nullptr);
  if (rotate_menu == nullptr) {
    return;
  }
  auto* view_menu = qobject_cast<QMenu*>(rotate_menu->parent());
  CHECK(view_menu != nullptr);
  if (view_menu == nullptr) {
    return;
  }
  auto* rotate_entry = rotate_menu->menuAction();
  CHECK(rotate_entry->text() == QStringLiteral("Rotate View"));
  CHECK(rotate_entry->menuRole() == QAction::NoRole);
  CHECK(rotate_entry->isEnabled());

  auto* left = require_action(window, "viewRotateLeftAction");
  auto* right = require_action(window, "viewRotateRightAction");
  auto* reset = require_action(window, "viewRotateResetAction");
  auto* flip = require_action(window, "viewFlipHorizontalAction");
  auto* flip_vertical = require_action(window, "viewFlipVerticalAction");
  const auto rotate_actions = rotate_menu->actions();
  CHECK(rotate_actions.size() == 6);
  if (rotate_actions.size() == 6) {
    CHECK(rotate_actions[0] == left && rotate_actions[1] == right && rotate_actions[2] == reset);
    CHECK(rotate_actions[3]->isSeparator());
    CHECK(rotate_actions[4] == flip && rotate_actions[5] == flip_vertical);
  }
  const struct {
    QAction* action;
    const char* id;
    const char* text;
  } commands[] = {
      {left, "view.rotate_left", "Rotate View Left"},
      {right, "view.rotate_right", "Rotate View Right"},
      {reset, "view.rotate_reset", "Reset View"},
  };
  for (const auto& command : commands) {
    CHECK(command.action->text() == QLatin1String(command.text));
    CHECK(command.action->menuRole() == QAction::NoRole);
    CHECK(require_hotkey_action(window, QLatin1String(command.id)) == command.action);
    const auto* registered = window.hotkey_registry().find_command(QLatin1String(command.id));
    CHECK(registered != nullptr && registered->default_shortcuts.isEmpty());
    CHECK(command.action->shortcut().isEmpty());
  }

  // The top of the View menu: zoom rows | Rotate View, Dynamic Vector Preview | Proof |
  // Extras.
  const auto view_actions = view_menu->actions();
  const QList<QAction*> expected_top{require_action(window, "viewZoomInAction"),
                                     require_action(window, "viewZoomOutAction"),
                                     require_action(window, "viewFitOnScreenAction"),
                                     require_action(window, "viewFillScreenAction"),
                                     require_action(window, "viewActualPixelsAction"),
                                     require_action(window, "viewZoom200Action"),
                                     nullptr,
                                     rotate_entry,
                                     require_action(window, "viewVectorPreviewAction"),
                                     nullptr,
                                     window.findChild<QMenu*>(QStringLiteral("viewProofMenu"))->menuAction(),
                                     nullptr,
                                     require_action(window, "viewExtrasAction")};
  CHECK(view_actions.size() > expected_top.size());
  if (view_actions.size() > expected_top.size()) {
    for (qsizetype index = 0; index < expected_top.size(); ++index) {
      if (expected_top[index] == nullptr) {
        CHECK(view_actions[index]->isSeparator());
      } else {
        CHECK(view_actions[index] == expected_top[index]);
      }
    }
  }
  for (const auto& command : commands) {
    CHECK(!view_actions.contains(command.action));
  }

  // Search Commands and the Keyboard Shortcuts editor walk the menus, so both still list
  // the three commands, now under View > Rotate View.
  int listed = 0;
  patchy::ui::for_each_menu_bar_command(
      window.menuBar(), true, [&](QAction* action, const QString& top, const QStringList& submenus) {
        if (action == left || action == right || action == reset) {
          ++listed;
          CHECK(top == QStringLiteral("View"));
          CHECK(submenus == QStringList{QStringLiteral("Rotate View")});
        }
      });
  CHECK(listed == 3);

  // The commands still turn the view from their new place.
  auto* canvas = require_canvas(window);
  right->trigger();
  CHECK(near(canvas->view_rotation(), 15.0, 1e-9));
  left->trigger();
  left->trigger();
  CHECK(near(canvas->view_rotation(), -15.0, 1e-9));
  reset->trigger();
  CHECK(canvas->view_rotation() == 0.0);

  // The capture shows both flips checked (GitHub issue 865 follow-up).
  flip->trigger();
  flip_vertical->trigger();
  CHECK(flip->isChecked() && flip_vertical->isChecked());

  // The capture comes last (a popped-up menu leaves the window's shortcuts unmatched on
  // macOS).
  save_view_menu_with_submenu(window, *view_menu, *rotate_menu, *left, "ui_view_menu_rotate_submenu");
}

// GitHub issue 827 follow-up: the menu was still a little taller than the reporter's screen.
// Proof Colors and Gamut Warning share View > Proof, and Seamless Tile Preview and Seamless
// Tiling in Window share View > Seamless Tiling, so the View menu is two rows shorter. Only
// the menu place moved: object names, command ids, default keys and the checks stay.
void ui_view_menu_groups_proof_and_seamless_tiling_in_submenus() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* proof_menu = window.findChild<QMenu*>(QStringLiteral("viewProofMenu"));
  auto* seamless_menu = window.findChild<QMenu*>(QStringLiteral("viewSeamlessTilingMenu"));
  auto* rotate_menu = window.findChild<QMenu*>(QStringLiteral("viewRotateMenu"));
  CHECK(proof_menu != nullptr && seamless_menu != nullptr && rotate_menu != nullptr);
  if (proof_menu == nullptr || seamless_menu == nullptr || rotate_menu == nullptr) {
    return;
  }
  auto* view_menu = qobject_cast<QMenu*>(proof_menu->parent());
  CHECK(view_menu != nullptr && seamless_menu->parent() == view_menu);
  if (view_menu == nullptr) {
    return;
  }
  auto* proof_colors = require_action(window, "viewProofColorsAction");
  auto* gamut_warning = require_action(window, "viewGamutWarningAction");
  auto* tile_preview = require_action(window, "viewTilePreviewAction");
  auto* tiling_mode = require_action(window, "viewTilingModeAction");
  CHECK(proof_menu->actions() == (QList<QAction*>{proof_colors, gamut_warning}));
  CHECK(seamless_menu->actions() == (QList<QAction*>{tile_preview, tiling_mode}));
  const struct {
    QMenu* menu;
    const char* title;
  } submenus[] = {{proof_menu, "Proof"}, {seamless_menu, "Seamless Tiling"}};
  for (const auto& submenu : submenus) {
    CHECK(submenu.menu->menuAction()->text() == QLatin1String(submenu.title));
    CHECK(submenu.menu->menuAction()->menuRole() == QAction::NoRole);
    CHECK(submenu.menu->menuAction()->isEnabled());
  }
  const struct {
    QAction* action;
    const char* id;
    const char* text;
    const char* submenu;
  } commands[] = {
      {proof_colors, "view.proof_colors", "Proof Colors", "Proof"},
      {gamut_warning, "view.gamut_warning", "Gamut Warning", "Proof"},
      {tile_preview, "view.tile_preview", "Seamless &Tile Preview", "Seamless Tiling"},
      {tiling_mode, "view.show_tiling", "Seamless Tiling in &Window", "Seamless Tiling"},
  };
  for (const auto& command : commands) {
    CHECK(command.action->text() == QLatin1String(command.text));
    CHECK(command.action->menuRole() == QAction::NoRole);
    CHECK(command.action->isCheckable());
    CHECK(!command.action->isChecked());
    CHECK(require_hotkey_action(window, QLatin1String(command.id)) == command.action);
    const auto* registered = window.hotkey_registry().find_command(QLatin1String(command.id));
    CHECK(registered != nullptr);
    if (registered != nullptr) {
      CHECK(command.action->shortcuts() == registered->default_shortcuts);
    }
  }

  // The whole top level of the View menu: zoom rows | Rotate View, Dynamic Vector Preview |
  // Proof | Extras, Show | rulers, snapping and guides | Seamless Tiling | screen modes and
  // the panels toggle.
  const auto view_actions = view_menu->actions();
  const QList<QAction*> expected{require_action(window, "viewZoomInAction"),
                                 require_action(window, "viewZoomOutAction"),
                                 require_action(window, "viewFitOnScreenAction"),
                                 require_action(window, "viewFillScreenAction"),
                                 require_action(window, "viewActualPixelsAction"),
                                 require_action(window, "viewZoom200Action"),
                                 nullptr,
                                 rotate_menu->menuAction(),
                                 require_action(window, "viewVectorPreviewAction"),
                                 nullptr,
                                 proof_menu->menuAction(),
                                 nullptr,
                                 require_action(window, "viewExtrasAction")};
  CHECK(view_actions.size() > expected.size());
  if (view_actions.size() > expected.size()) {
    for (qsizetype index = 0; index < expected.size(); ++index) {
      if (expected[index] == nullptr) {
        CHECK(view_actions[index]->isSeparator());
      } else {
        CHECK(view_actions[index] == expected[index]);
      }
    }
  }
  const auto seamless_index = view_actions.indexOf(seamless_menu->menuAction());
  CHECK(seamless_index > 0 && seamless_index + 1 < view_actions.size());
  if (seamless_index > 0 && seamless_index + 1 < view_actions.size()) {
    CHECK(view_actions[seamless_index - 1]->isSeparator());
    CHECK(view_actions[seamless_index + 1]->isSeparator());
  }
  int rows = 0;
  int separators = 0;
  for (const auto* action : view_actions) {
    if (!action->isVisible()) {
      continue;
    }
    if (action->isSeparator()) {
      ++separators;
    } else {
      ++rows;
    }
  }
  std::printf("View menu: %d rows, %d separators, %d px high\n", rows, separators, view_menu->sizeHint().height());
  CHECK(rows == 19);
  CHECK(separators == 6);
  for (const auto& command : commands) {
    CHECK(!view_actions.contains(command.action));
  }

  // Search Commands and the Keyboard Shortcuts editor walk the menus, so both still list
  // the four commands, now under their submenu.
  int listed = 0;
  patchy::ui::for_each_menu_bar_command(
      window.menuBar(), true, [&](QAction* action, const QString& top, const QStringList& path) {
        for (const auto& command : commands) {
          if (action == command.action) {
            ++listed;
            CHECK(top == QStringLiteral("View"));
            CHECK(path == QStringList{QLatin1String(command.submenu)});
          }
        }
      });
  CHECK(listed == 4);

  // The commands still work from their new place.
  auto* canvas = require_canvas(window);
  proof_colors->trigger();
  CHECK(proof_colors->isChecked());
  gamut_warning->trigger();
  CHECK(gamut_warning->isChecked());
  proof_colors->trigger();
  gamut_warning->trigger();
  CHECK(!proof_colors->isChecked() && !gamut_warning->isChecked());
  tiling_mode->trigger();
  CHECK(tiling_mode->isChecked() && canvas->tiling_preview_enabled());
  tiling_mode->trigger();
  CHECK(!tiling_mode->isChecked() && !canvas->tiling_preview_enabled());
  tile_preview->trigger();
  QApplication::processEvents();
  CHECK(tile_preview->isChecked());
  tile_preview->trigger();
  QApplication::processEvents();
  CHECK(!tile_preview->isChecked());

  save_view_menu_with_submenu(window, *view_menu, *proof_menu, *proof_colors, "ui_view_menu_proof_submenu");
  save_view_menu_with_submenu(window, *view_menu, *seamless_menu, *tile_preview, "ui_view_menu_seamless_submenu");
}

void ui_content_outside_canvas() {
  patchy::Document document(128, 88, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paper", solid_pixels(128, 88, patchy::PixelFormat::rgba8(), QColor(236, 224, 196)));
  auto& stripe = document.add_layer(patchy::Layer(document.allocate_layer_id(), "Stripe",
      solid_pixels(104, 36, patchy::PixelFormat::rgba8(), QColor(26, 153, 151))));
  stripe.set_bounds({56, 28, 104, 36});
  patchy::ui::CanvasWidget canvas;
  canvas.resize(460, 320);
  canvas.set_document(&document);
  canvas.show();
  canvas.set_zoom_centered(2.0);
  canvas.center_document_in_view();
  QApplication::processEvents();
  const auto frame = [&] { return canvas.grab().toImage(); };
  const auto sample = [&](const QImage& image, int x, int y) {
    return image.pixelColor((canvas.widget_position_f(QPointF(x, y)) * image.devicePixelRatio()).toPoint());
  };
  const auto wait_for_refresh = [&](int previous) {
    CHECK(QTest::qWaitFor([&] { return canvas.render_cache_diagnostics().outside_canvas_refreshes > previous; }, 5000));
  };
  const auto off = frame();
  const auto paper = sample(off, 20, 40);
  const auto ink = sample(off, 100, 40);
  const auto backdrop = sample(off, 142, 40);
  CHECK(ink == QColor(26, 153, 151));
  CHECK(backdrop == sample(off, 142, 17));
  CHECK(canvas.render_cache_diagnostics().outside_canvas_refreshes == 0);
  canvas.set_show_outside_canvas(true);
  wait_for_refresh(0);
  const auto shown = frame();
  const auto ghost = sample(shown, 142, 40);
  CHECK(std::abs(ghost.green() - (0.44 * ink.green() + 0.56 * backdrop.green())) <= 2.0);
  CHECK(ghost != backdrop && ghost != ink);
  CHECK(sample(shown, 20, 40) == paper);
  const auto a = canvas.widget_position_f(QPointF(1, 1)) * off.devicePixelRatio();
  const auto b = canvas.widget_position_f(QPointF(127, 87)) * off.devicePixelRatio();
  const QRect inside(a.toPoint(), b.toPoint());
  CHECK(shown.copy(inside) == off.copy(inside));
  save_widget_artifact("outside_canvas", canvas);
  canvas.set_view_rotation(25.0);
  CHECK(sample(frame(), 142, 40) == ghost);
  canvas.set_view_rotation(0.0);
  canvas.center_document_in_view();
  CHECK(sample(frame(), 142, 40) == ghost);
  CHECK(canvas.render_cache_diagnostics().outside_canvas_refreshes == 1);

  // A masked part of the overhang must disappear after the edit.
  patchy::PixelBuffer mask(104, 36, patchy::PixelFormat::gray8());
  mask.clear(255);
  for (int y = 0; y < mask.height(); ++y) {
    for (int x = 80; x < mask.width(); ++x) *mask.pixel(x, y) = 0;
  }
  stripe.set_mask(patchy::LayerMask{stripe.bounds(), std::move(mask), 255, false});
  canvas.document_changed();
  wait_for_refresh(1);
  CHECK(sample(frame(), 142, 40) == backdrop);
  CHECK(sample(frame(), 132, 40) == ghost);
  stripe.set_visible(false);
  canvas.document_changed();
  wait_for_refresh(2);
  CHECK(sample(frame(), 132, 40) == backdrop);
  stripe.set_visible(true);
  stripe.clear_mask();
  canvas.document_changed();
  wait_for_refresh(3);

  canvas.set_tool(patchy::ui::CanvasTool::Move);
  CHECK(canvas.begin_free_transform());
  const auto state = canvas.transform_controls_state();
  CHECK(state.has_value());
  CHECK(canvas.set_transform_controls_state(state->reference_position + QPointF(0, 24), 100, 100, 0));
  wait_for_refresh(4);
  CHECK(sample(frame(), 142, 71) == ghost);
  CHECK(sample(frame(), 142, 40) == backdrop);
  canvas.cancel_free_transform();
  const auto restored = [&] { return sample(frame(), 142, 40) == ghost; };
  CHECK(QTest::qWaitFor(restored, 5000));
  canvas.set_snap_enabled(false);
  canvas.set_auto_select_layer(false);
  canvas.set_show_transform_controls(false);
  const auto press = canvas.widget_position_f(QPointF(105, 46)).toPoint();
  const auto drag_to = canvas.widget_position_f(QPointF(105, 66)).toPoint();
  send_mouse(canvas, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, drag_to, Qt::NoButton, Qt::LeftButton);
  CHECK(QTest::qWaitFor([&] { return sample(frame(), 142, 75) == ghost; }, 5000));
  CHECK(sample(frame(), 142, 38) == backdrop);
  send_mouse(canvas, QEvent::MouseButtonRelease, drag_to, Qt::LeftButton, Qt::NoButton);
  CHECK(QTest::qWaitFor([&] { return sample(frame(), 142, 75) == ghost; }, 5000));
  canvas.set_show_outside_canvas(false);
  CHECK(sample(frame(), 142, 40) == backdrop);
}

void ui_saved_selection_menu() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), Qt::white));
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Selections"));
  show_window(window);
  auto* transparency = require_action(window, "selectLayerTransparencyAction");
  for (auto* action : window.menuBar()->actions()) {
    auto* menu = action->menu();
    if (menu && menu->actions().contains(transparency)) {
      auto* save = require_action(window, "selectSaveSelectionAction");
      auto* load = require_action(window, "selectLoadSelectionAction");
      CHECK(menu->actions().contains(save) && menu->actions().contains(load));
      CHECK(!save->isEnabled() && !load->isEnabled());
      auto* canvas = require_canvas(window);
      patchy::PixelBuffer coverage(64, 48, patchy::PixelFormat::gray8());
      coverage.clear(0);
      *coverage.pixel(20, 20) = 192;
      canvas->replace_selection_from_grayscale(coverage, QStringLiteral("Selection"));
      CHECK(save->isEnabled());
      save->trigger();
      auto& doc = patchy::ui::MainWindowTestAccess::document(window);
      CHECK(doc.channels().size() == 1u);
      CHECK(*std::as_const(doc).channels().front().pixels().pixel(20, 20) == 192);
      CHECK(load->isEnabled());
      menu->popup(window.mapToGlobal(QPoint(120, 40)));
      QApplication::processEvents();
      save_widget_artifact("saved_selection_menu", *menu);
      menu->hide();
      // A spot and a duplicate name test the list filter and ID-based lookup.
      const auto name = std::as_const(doc).channels().front().name();
      coverage.clear(255);
      doc.add_channel({doc.allocate_channel_id(), "Spot", patchy::DocumentChannelKind::Spot, coverage});
      *coverage.pixel(20, 20) = 128;
      doc.add_channel({doc.allocate_channel_id(), name, patchy::DocumentChannelKind::Alpha, coverage});
      const std::array<int, 4> expected{128, 192, 95, 96};
      for (int op = 0; op < 4; ++op) {
        *coverage.pixel(20, 20) = 192;
        canvas->apply_grayscale_to_selection(coverage);
        QTimer::singleShot(0, guarded([op] {
          auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
          CHECK(dialog != nullptr);
          auto* channels = dialog->findChild<QComboBox*>(QStringLiteral("savedSelectionChannel"));
          auto* operations = dialog->findChild<QComboBox*>(QStringLiteral("savedSelectionOperation"));
          CHECK(channels && operations);
          CHECK(channels->count() == 2 && channels->itemText(0) == channels->itemText(1));
          channels->setCurrentIndex(1);
          operations->setCurrentIndex(op);
          dialog->accept();
        }));
        load->trigger();
        CHECK(canvas->selection_alpha_at(QPoint(20, 20)) == expected[static_cast<std::size_t>(op)]);
      }
      return;
    }
  }
  CHECK(false);
}

void ui_outside_canvas_setting_persists() {
  const QString key = QStringLiteral("view/contentOutsideCanvas");
  SettingsValueRestorer restore(key);
  patchy::ui::app_settings().remove(key);
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* action = require_action(window, "viewContentOutsideCanvasAction");
    CHECK(!action->isChecked());
    action->trigger();
    CHECK(action->isChecked());
    CHECK(patchy::ui::app_settings().value(key).toBool());
    auto* canvas = require_canvas(window);
    patchy::ui::MainWindowTestAccess::float_active_document(window);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_is_floated(window));
    CHECK(QTest::qWaitFor([&] { return canvas->render_cache_diagnostics().outside_canvas_refreshes > 0; }, 5000));
  }
  patchy::ui::MainWindow reopened;
  show_window(reopened);
  CHECK(require_action(reopened, "viewContentOutsideCanvasAction")->isChecked());
}

void ui_script_ui_view_rotation() {
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    console.log('start=' + patchy.ui.rotation);
    patchy.ui.rotation = 30;
    console.log('thirty=' + patchy.ui.rotation);
    patchy.ui.rotation = 370;
    console.log('wrapped=' + patchy.ui.rotation);
    patchy.ui.rotation = -180;
    console.log('half=' + patchy.ui.rotation);
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("start=0")));
  CHECK(backlog_contains(window, QStringLiteral("thirty=30")));
  CHECK(backlog_contains(window, QStringLiteral("wrapped=10")));
  CHECK(backlog_contains(window, QStringLiteral("half=180")));
  CHECK(!run_script(window, QStringLiteral("patchy.ui.rotation = NaN;")));
  CHECK(run_script(window, QStringLiteral("console.log('kept=' + patchy.ui.rotation);")));
  CHECK(backlog_contains(window, QStringLiteral("kept=180")));
}

// The flips View > Rotate View offers, as (horizontal, vertical) pairs: each alone and both.
constexpr std::array<std::pair<bool, bool>, 3> kViewFlips{
    std::pair{true, false}, std::pair{false, true}, std::pair{true, true}};

void set_flips(patchy::ui::CanvasWidget& canvas, std::pair<bool, bool> flips) {
  canvas.set_view_flipped_horizontally(flips.first);
  canvas.set_view_flipped_vertically(flips.second);
}

// View > Rotate View > Flip Horizontal and Flip Vertical (GitHub issue 865): the view is
// mirrored before its turn, every mapping round trips, and directions convert both ways.
void ui_view_flip_transform_round_trips_with_rotation() {
  using patchy::ui::CanvasViewTransform;
  const QSizeF document(300.0, 200.0);
  for (const auto& [mirror_x, mirror_y] : kViewFlips) {
    for (const double angle : {0.0, 37.0, 90.0, 180.0, -135.0}) {
      const CanvasViewTransform view(1.75, QPointF(12.5, -40.25), angle, document, mirror_x, mirror_y);
      CHECK(view.mirrored_x() == mirror_x && view.mirrored_y() == mirror_y);
      CHECK(view.mirrored() == (mirror_x != mirror_y));
      CHECK(!view.axis_aligned());
      for (const QPointF point : {QPointF(0.0, 0.0), QPointF(300.0, 200.0), QPointF(17.25, 133.5)}) {
        CHECK(near(view.map_to_document(view.map_to_widget(point)), point, 1e-9));
        CHECK(near(view.to_widget().map(point), view.map_to_widget(point), 1e-9));
        CHECK(near(view.to_document().map(view.map_to_widget(point)), point, 1e-9));
      }
      const auto bounds = view.widget_bounds_of_document_rect(QRectF(QPointF(0.0, 0.0), document));
      CHECK(near(bounds.topLeft(), view.pan() + view.bounds_offset(), 1e-9));
      CHECK(near(bounds.width(), view.extent().width(), 1e-9));
      CHECK(near(bounds.height(), view.extent().height(), 1e-9));
      // One mirror reverses the turn of the document's axes on screen; two are a half turn.
      CHECK((view.to_widget().determinant() < 0.0) == view.mirrored());
      // A document direction and its screen direction convert both ways.
      for (const double direction : {0.0, 45.0, 120.0, -30.0}) {
        CHECK(near(CanvasViewTransform::normalized_angle(view.document_angle(view.screen_angle(direction)) -
                                                          direction),
                   0.0, 1e-9));
        const auto unit = view.map_vector_to_widget(QPointF(std::cos(direction * std::numbers::pi / 180.0),
                                                            std::sin(direction * std::numbers::pi / 180.0)));
        const auto shown = std::atan2(unit.y(), unit.x()) * 180.0 / std::numbers::pi;
        CHECK(near(CanvasViewTransform::normalized_angle(shown - view.screen_angle(direction)), 0.0, 1e-9));
      }
    }
  }
  // Upright and flipped left to right: document x runs right to left, y stays down.
  const CanvasViewTransform flipped(2.0, QPointF(100.0, 10.0), 0.0, document, true);
  CHECK(flipped.map_to_widget(QPointF(3.0, 4.0)) == QPointF(100.0 - 6.0, 10.0 + 8.0));
  CHECK(flipped.bounds_offset() == QPointF(-600.0, 0.0));
  // Flipped top to bottom: y runs up, x stays right.
  const CanvasViewTransform vertical(2.0, QPointF(100.0, 10.0), 0.0, document, false, true);
  CHECK(vertical.map_to_widget(QPointF(3.0, 4.0)) == QPointF(100.0 + 6.0, 10.0 - 8.0));
  CHECK(vertical.bounds_offset() == QPointF(0.0, -400.0));
  // Both flips map like a half turn.
  const CanvasViewTransform both(1.5, QPointF(7.0, 9.0), 30.0, document, true, true);
  const CanvasViewTransform half(1.5, QPointF(7.0, 9.0), -150.0, document);
  for (const QPointF point : {QPointF(0.0, 0.0), QPointF(300.0, 200.0), QPointF(17.25, 133.5)}) {
    CHECK(near(both.map_to_widget(point), half.map_to_widget(point), 1e-9));
  }
  // A quarter turn after the left-right mirror: document x points up the screen.
  const CanvasViewTransform quarter(1.0, QPointF(), 90.0, document, true);
  CHECK(near(quarter.map_vector_to_widget(QPointF(1.0, 0.0)), QPointF(0.0, -1.0), 1e-12));
  CHECK(near(quarter.map_vector_to_widget(QPointF(0.0, 1.0)), QPointF(-1.0, 0.0), 1e-12));
}

// Flipping pivots on the view center and draws each document pixel under its mirrored
// position, for each flip alone and combined with a rotation; flipping back restores the
// upright view.
void ui_view_flip_renders_each_pixel_under_its_mapped_center() {
  constexpr int kWidth = 20;
  constexpr int kHeight = 14;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", gradient_pixels(kWidth, kHeight));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(420, 420);
  canvas.set_document(&document);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(8.0);

  const auto pivot = canvas.view_content_rect().center();
  const auto before = canvas.document_point_for_widget_position(pivot);
  CHECK(canvas.widget_position_f(QPointF(0.0, 7.0)).x() < canvas.widget_position_f(QPointF(kWidth, 7.0)).x());
  CHECK(canvas.widget_position_f(QPointF(10.0, 0.0)).y() < canvas.widget_position_f(QPointF(10.0, kHeight)).y());
  canvas.set_view_flipped_horizontally(true);
  CHECK(canvas.view_flipped_horizontally() && !canvas.view_flipped_vertically());
  CHECK(!canvas.view_axis_aligned());
  CHECK(near(canvas.document_point_for_widget_position(pivot), before, 1e-6));
  CHECK(canvas.widget_position_f(QPointF(0.0, 7.0)).x() > canvas.widget_position_f(QPointF(kWidth, 7.0)).x());
  canvas.set_view_flipped_horizontally(false);
  canvas.set_view_flipped_vertically(true);
  CHECK(!canvas.view_flipped_horizontally() && canvas.view_flipped_vertically());
  CHECK(near(canvas.document_point_for_widget_position(pivot), before, 1e-6));
  CHECK(canvas.widget_position_f(QPointF(10.0, 0.0)).y() > canvas.widget_position_f(QPointF(10.0, kHeight)).y());
  CHECK(canvas.widget_position_f(QPointF(0.0, 7.0)).x() < canvas.widget_position_f(QPointF(kWidth, 7.0)).x());
  const QPointF document_point(13.25, 4.5);
  CHECK(near(canvas.document_point_for_widget_position(canvas.widget_position_f(document_point)), document_point,
             1e-9));

  for (const auto& flips : kViewFlips) {
    set_flips(canvas, flips);
    for (const double angle : {0.0, 90.0, 30.0, -63.0}) {
      canvas.set_view_rotation(angle);
      canvas.center_document_in_view();
      const auto frame = canvas.grab().toImage();
      const auto ratio = frame.devicePixelRatio();
      const auto area = canvas.view_content_rect().adjusted(2.0, 2.0, -2.0, -2.0);
      int checked = 0;
      int wrong = 0;
      for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
          const auto center = canvas.widget_position_f(QPointF(x + 0.5, y + 0.5));
          if (!area.contains(center)) {
            continue;
          }
          ++checked;
          const auto shown = frame.pixelColor(QPoint(static_cast<int>(center.x() * ratio),
                                                     static_cast<int>(center.y() * ratio)));
          const QColor expected(20 + x * 9, 20 + y * 13, ((x + y) % 2) * 200 + 30);
          if (!color_close(shown, expected, 3)) {
            ++wrong;
          }
        }
      }
      CHECK(checked > kWidth * kHeight / 2);
      CHECK(wrong == 0);
    }
  }
  canvas.reset_view_turn();
  CHECK(canvas.view_rotation() == 0.0);
  CHECK(!canvas.view_flipped_horizontally() && !canvas.view_flipped_vertically());
  CHECK(canvas.view_axis_aligned());
  CHECK(canvas.widget_position_f(QPointF(0.0, 7.0)).x() < canvas.widget_position_f(QPointF(kWidth, 7.0)).x());
}

// A brush stroke in a flipped and turned view paints where the pointer is: a drag along a
// document row stays on that row, from the press point to the release point.
void ui_view_flip_brush_paints_under_the_pointer() {
  patchy::Document document(120, 80, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paint", solid_pixels(120, 80, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(360, 360);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Brush);
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_size(5);
  canvas.set_brush_opacity(100);
  canvas.set_brush_softness(0);
  canvas.show();
  QApplication::processEvents();
  canvas.set_zoom_centered(2.0);

  int row = 10;
  for (const auto& flips : kViewFlips) {
    for (const double angle : {0.0, 30.0}) {
      set_flips(canvas, flips);
      canvas.set_view_rotation(angle);
      const auto widget_point = [&canvas](QPoint document_point) {
        return canvas.widget_position_f(QPointF(document_point) + QPointF(0.5, 0.5)).toPoint();
      };
      if (angle == 0.0) {
        // Document x 20 shows right of x 80 only when flipped left to right.
        CHECK((widget_point(QPoint(20, row)).x() > widget_point(QPoint(80, row)).x()) == flips.first);
      }
      send_mouse(canvas, QEvent::MouseButtonPress, widget_point(QPoint(20, row)), Qt::LeftButton, Qt::LeftButton);
      for (int x = 24; x <= 80; x += 4) {
        send_mouse(canvas, QEvent::MouseMove, widget_point(QPoint(x, row)), Qt::NoButton, Qt::LeftButton);
      }
      send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(QPoint(80, row)), Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();

      CHECK(canvas_pixel(canvas, QPoint(20, row)).red() < 80);
      CHECK(canvas_pixel(canvas, QPoint(50, row)).red() < 80);
      CHECK(canvas_pixel(canvas, QPoint(80, row)).red() < 80);
      // Past the row's ends and between rows stays white: nothing was painted mirrored.
      CHECK(color_close(canvas_pixel(canvas, QPoint(50, row + 5)), QColor(Qt::white), 2));
      CHECK(color_close(canvas_pixel(canvas, QPoint(100, row)), QColor(Qt::white), 2));
      CHECK(color_close(canvas_pixel(canvas, QPoint(8, row)), QColor(Qt::white), 2));
      row += 10;
    }
  }
}

// A Move drag in a flipped view moves the layer by the document delta under the pointer: a
// drag right and down on screen moves it left (flipped left to right) or up (flipped top to
// bottom) in the document. The bottom-right handle shows where the flips put it, so its resize
// cursor is the diagonal it shows on.
void ui_view_flip_move_drag_follows_the_pointer() {
  patchy::Document document(96, 72, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(96, 72, patchy::PixelFormat::rgba8(), QColor(235, 235, 235)));
  patchy::Layer paint(document.allocate_layer_id(), "Paint",
                      solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(60, 130, 230)));
  paint.set_bounds(patchy::Rect{28, 20, 40, 30});
  const auto paint_id = paint.id();
  document.add_layer(std::move(paint));
  document.set_active_layer(paint_id);
  patchy::ui::CanvasWidget canvas;
  canvas.resize(420, 320);
  canvas.set_document(&document);
  canvas.set_snap_enabled(false);
  canvas.set_grid_visible(false);
  canvas.set_guides_visible(false);
  canvas.set_pixel_grid_visible(false);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(false);
  canvas.set_show_transform_controls(true);
  canvas.show();
  canvas.set_view_zoom_centered(3.0);
  QApplication::processEvents();

  const QRect original(28, 20, 40, 30);
  for (const auto& flips : kViewFlips) {
    set_flips(canvas, flips);
    QApplication::processEvents();
    CHECK(canvas.active_layer_document_rect() == original);
    const auto corner = canvas.widget_position_for_document_point(QPoint(68, 50));
    const auto top_left = canvas.widget_position_for_document_point(QPoint(28, 20));
    CHECK((corner.x() < top_left.x()) == flips.first);
    CHECK((corner.y() < top_left.y()) == flips.second);
    send_mouse(canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
    // One flip puts the corner on the other diagonal; both put it back on its own.
    CHECK(canvas.cursor().shape() == (flips.first != flips.second ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor));

    const auto inside = canvas.widget_position_for_document_point(QPoint(48, 35));
    drag(canvas, inside, inside + QPoint(12, 9));
    CHECK(canvas.active_layer_document_rect() ==
          original.translated(flips.first ? -4 : 4, flips.second ? -3 : 3));
    drag(canvas, inside + QPoint(12, 9), inside);
    CHECK(canvas.active_layer_document_rect() == original);
  }
}

// The commands: View > Rotate View > Flip Horizontal and Flip Vertical, checkable, per
// document, no default key (Krita-style binds Krita's M to Flip Horizontal), Search Commands
// descriptions, and not undoable. Reset View (the menu, the Rotate View tool's button and
// Escape in that tool) turns the view upright and the flips off; Escape with another tool
// turns the view upright and leaves a flip alone.
void ui_view_flip_command_follows_each_document() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* flip = require_action(window, "viewFlipHorizontalAction");
  auto* flip_vertical = require_action(window, "viewFlipVerticalAction");
  auto* reset = require_action(window, "viewRotateResetAction");
  auto* rotate_menu = window.findChild<QMenu*>(QStringLiteral("viewRotateMenu"));
  CHECK(rotate_menu != nullptr && rotate_menu->actions().contains(flip) &&
        rotate_menu->actions().contains(flip_vertical));
  const struct {
    QAction* action;
    const char* id;
    const char* text;
  } flips[] = {{flip, "view.flip_horizontal", "Flip Horizontal"},
               {flip_vertical, "view.flip_vertical", "Flip Vertical"}};
  for (const auto& command : flips) {
    CHECK(command.action->isCheckable());
    CHECK(!command.action->isChecked());
    CHECK(command.action->text() == QLatin1String(command.text));
    CHECK(command.action->menuRole() == QAction::NoRole);
    CHECK(require_hotkey_action(window, QLatin1String(command.id)) == command.action);
    const auto* registered = window.hotkey_registry().find_command(QLatin1String(command.id));
    CHECK(registered != nullptr && registered->default_shortcuts.isEmpty());
    CHECK(!patchy::ui::command_search_description(QLatin1String(command.id)).isEmpty());
  }

  using Access = patchy::ui::MainWindowTestAccess;
  auto* first = require_canvas(window);
  const auto undo_before = Access::active_session_undo_depth(window);
  flip->trigger();
  flip_vertical->trigger();
  CHECK(first->view_flipped_horizontally() && first->view_flipped_vertically());
  CHECK(flip->isChecked() && flip_vertical->isChecked());
  CHECK(Access::active_session_undo_depth(window) == undo_before);
  // Both on is the picture of a half turn, but the check marks stay what the user picked.
  CHECK(first->view_rotation() == 0.0);
  // A second document starts unflipped; switching back shows the first one's state.
  Access::create_document(window, 200, 150);
  QApplication::processEvents();
  auto* second = require_canvas(window);
  CHECK(second != first);
  CHECK(!second->view_flipped_horizontally() && !second->view_flipped_vertically());
  CHECK(!flip->isChecked() && !flip_vertical->isChecked());
  Access::activate_session(window, 0);
  QApplication::processEvents();
  CHECK(require_canvas(window) == first);
  CHECK(flip->isChecked() && flip_vertical->isChecked());

  // Reset View from the menu: upright and unflipped.
  first->set_view_rotation(30.0);
  reset->trigger();
  CHECK(first->view_rotation() == 0.0);
  CHECK(!first->view_flipped_horizontally() && !first->view_flipped_vertically());
  CHECK(!flip->isChecked() && !flip_vertical->isChecked());
  CHECK(reset->text() == QStringLiteral("Reset View"));

  // The Rotate View tool's Reset View button does the same.
  require_action(window, "toolRotateViewAction")->trigger();
  QApplication::processEvents();
  auto* button = window.findChild<QPushButton*>(QStringLiteral("rotateViewResetButton"));
  CHECK(button != nullptr);
  flip_vertical->trigger();
  first->set_view_rotation(-45.0);
  if (button != nullptr) {
    button->click();
  }
  CHECK(first->view_rotation() == 0.0);
  CHECK(!first->view_flipped_vertically() && !flip_vertical->isChecked());

  // Escape in the Rotate View tool too, flipped but not turned included.
  flip->trigger();
  first->setFocus();
  QTest::keyClick(first, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!first->view_flipped_horizontally() && !flip->isChecked());
  flip->trigger();
  first->set_view_rotation(20.0);
  QTest::keyClick(first, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(first->view_rotation() == 0.0);
  CHECK(!first->view_flipped_horizontally());

  // Escape with another tool turns the view upright and leaves the flip on.
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  QApplication::processEvents();
  flip->trigger();
  first->set_view_rotation(20.0);
  first->setFocus();
  QTest::keyClick(first, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(first->view_rotation() == 0.0);
  CHECK(first->view_flipped_horizontally() && flip->isChecked());
  flip->trigger();
  CHECK(!first->view_flipped_horizontally() && !flip->isChecked());
}

void ui_script_ui_view_flip_horizontal() {
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    console.log('start=' + patchy.ui.flipHorizontal + ',' + patchy.ui.flipVertical);
    patchy.ui.flipHorizontal = true;
    console.log('on=' + patchy.ui.flipHorizontal);
    patchy.ui.flipHorizontal = false;
    console.log('off=' + patchy.ui.flipHorizontal);
    patchy.ui.flipVertical = true;
    console.log('vertical=' + patchy.ui.flipVertical + ',' + patchy.ui.flipHorizontal);
    patchy.ui.flipHorizontal = true;
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("start=false,false")));
  CHECK(backlog_contains(window, QStringLiteral("on=true")));
  CHECK(backlog_contains(window, QStringLiteral("off=false")));
  CHECK(backlog_contains(window, QStringLiteral("vertical=true,false")));
  CHECK(require_canvas(window)->view_flipped_horizontally());
  CHECK(require_canvas(window)->view_flipped_vertically());
  CHECK(require_action(window, "viewFlipHorizontalAction")->isChecked());
  CHECK(require_action(window, "viewFlipVerticalAction")->isChecked());
}

}  // namespace

std::vector<patchy::test::TestCase> view_rotation_tests() {
  return {
      {"ui_view_transform_round_trips_at_any_angle", ui_view_transform_round_trips_at_any_angle},
      {"ui_view_rotation_pivots_on_the_view_center", ui_view_rotation_pivots_on_the_view_center},
      {"ui_view_rotation_fit_and_scroll_use_the_rotated_bounds",
       ui_view_rotation_fit_and_scroll_use_the_rotated_bounds},
      {"ui_view_rotation_renders_each_pixel_under_its_mapped_center",
       ui_view_rotation_renders_each_pixel_under_its_mapped_center},
      {"ui_view_rotation_brush_paints_under_the_pointer", ui_view_rotation_brush_paints_under_the_pointer},
      {"ui_view_rotation_marquee_selects_a_document_rectangle",
       ui_view_rotation_marquee_selects_a_document_rectangle},
      {"ui_view_rotation_free_transform_handles_follow_the_view",
       ui_view_rotation_free_transform_handles_follow_the_view},
      {"ui_view_rotation_overlays_draw_under_rotation", ui_view_rotation_overlays_draw_under_rotation},
      {"ui_view_rotation_text_editing_turns_with_the_view", ui_view_rotation_text_editing_turns_with_the_view},
      {"ui_view_rotation_tool_and_commands", ui_view_rotation_tool_and_commands},
      {"ui_view_menu_groups_rotate_commands_in_a_submenu", ui_view_menu_groups_rotate_commands_in_a_submenu},
      {"ui_view_menu_groups_proof_and_seamless_tiling_in_submenus",
       ui_view_menu_groups_proof_and_seamless_tiling_in_submenus},
      {"ui_outside_canvas_setting_persists", ui_outside_canvas_setting_persists},
      {"ui_content_outside_canvas", ui_content_outside_canvas},
      {"ui_saved_selection_menu", ui_saved_selection_menu},
      {"ui_script_ui_view_rotation", ui_script_ui_view_rotation},
      {"ui_view_flip_transform_round_trips_with_rotation", ui_view_flip_transform_round_trips_with_rotation},
      {"ui_view_flip_renders_each_pixel_under_its_mapped_center",
       ui_view_flip_renders_each_pixel_under_its_mapped_center},
      {"ui_view_flip_brush_paints_under_the_pointer", ui_view_flip_brush_paints_under_the_pointer},
      {"ui_view_flip_move_drag_follows_the_pointer", ui_view_flip_move_drag_follows_the_pointer},
      {"ui_view_flip_command_follows_each_document", ui_view_flip_command_follows_each_document},
      {"ui_script_ui_view_flip_horizontal", ui_script_ui_view_flip_horizontal},
  };
}
