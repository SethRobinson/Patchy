// Space held is the Hand on every tool (GitHub issue 825): a press pans, so a hover shows the
// hand cursor and none of the tool's hover cursors, and the tool's cursor returns with the key.
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/space_key_grab.hpp"
#include "ui/zoomable_image_preview.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QScopeGuard>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;

// What a cursor looks like: its shape, and the pixmap and hot spot of a drawn one.
struct CursorLook {
  Qt::CursorShape shape{Qt::ArrowCursor};
  QImage image;
  QPoint hot_spot;
};

CursorLook look_of(const QCursor& cursor) {
  CursorLook look;
  look.shape = cursor.shape();
  if (look.shape == Qt::BitmapCursor) {
    look.image = cursor.pixmap().toImage();
    look.hot_spot = cursor.hotSpot();
  }
  return look;
}

bool same_look(const CursorLook& a, const CursorLook& b) {
  return a.shape == b.shape && a.hot_spot == b.hot_spot && a.image == b.image;
}

const char* cursor_name(Qt::CursorShape shape) {
  switch (shape) {
    case Qt::OpenHandCursor:
      return "the open hand";
    case Qt::ClosedHandCursor:
      return "the closed hand";
    case Qt::SizeAllCursor:
      return "the four-way move arrow";
    case Qt::BitmapCursor:
      return "the tool's own cursor";
    case Qt::CrossCursor:
      return "the crosshair";
    case Qt::ArrowCursor:
      return "the arrow";
    case Qt::IBeamCursor:
      return "the I-beam";
    case Qt::SizeFDiagCursor:
    case Qt::SizeBDiagCursor:
    case Qt::SizeHorCursor:
    case Qt::SizeVerCursor:
      return "a resize arrow";
    default:
      return "another cursor";
  }
}

void hover(CanvasWidget& canvas, QPoint widget_point) {
  send_mouse(canvas, QEvent::MouseMove, widget_point, Qt::NoButton, Qt::NoButton);
}

// A capture for the issue, saved only when PATCHY_TEST_ISSUE_825_SHOTS is set: the window
// around the pointer at twice the size, with the canvas's cursor drawn in where the pointer is
// (a window grab shows no pointer) and a line naming it.
void save_pointer_shot(QWidget& window, CanvasWidget& canvas, QPoint canvas_point, const QString& name,
                       const QString& caption) {
  if (!qEnvironmentVariableIsSet("PATCHY_TEST_ISSUE_825_SHOTS")) {
    return;
  }
  QApplication::processEvents();
  auto image = window.grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
  image.setDevicePixelRatio(1.0);
  const QPointF tip(canvas.mapTo(&window, canvas_point));
  const auto cursor = canvas.cursor();
  {
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.translate(tip);
    const QColor ink(15, 15, 15);
    if (cursor.shape() == Qt::BitmapCursor) {
      auto pixmap = cursor.pixmap();
      const auto size = pixmap.deviceIndependentSize();
      painter.drawPixmap(QRectF(QPointF(-cursor.hotSpot().x(), -cursor.hotSpot().y()), size), pixmap,
                         QRectF(pixmap.rect()));
    } else if (cursor.shape() == Qt::OpenHandCursor) {
      // A palm, four fingers and a thumb, about the pointer's size.
      QPainterPath hand;
      hand.setFillRule(Qt::WindingFill);
      hand.addRoundedRect(QRectF(-6, -1, 13, 11), 4, 4);
      hand.addRoundedRect(QRectF(-6, -8, 3.2, 10), 1.6, 1.6);
      hand.addRoundedRect(QRectF(-2.7, -10, 3.2, 12), 1.6, 1.6);
      hand.addRoundedRect(QRectF(0.6, -9, 3.2, 11), 1.6, 1.6);
      hand.addRoundedRect(QRectF(3.9, -7, 3.2, 9), 1.6, 1.6);
      QPainterPath thumb;
      thumb.moveTo(-5.5, 4);
      thumb.lineTo(-10, -0.5);
      thumb.lineTo(-8, -2.5);
      thumb.lineTo(-3, 2);
      thumb.closeSubpath();
      hand.addPath(thumb);
      painter.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(Qt::white);
      painter.drawPath(hand.simplified());
    } else if (cursor.shape() == Qt::SizeAllCursor) {
      QPainterPath arrows;
      for (int turn = 0; turn < 4; ++turn) {
        QTransform spin;
        spin.rotate(90.0 * turn);
        QPainterPath arm;
        arm.moveTo(0, 0);
        arm.lineTo(0, -10);
        arm.moveTo(-3.5, -6.5);
        arm.lineTo(0, -10);
        arm.lineTo(3.5, -6.5);
        arrows.addPath(spin.map(arm));
      }
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(Qt::white, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPath(arrows);
      painter.setPen(QPen(ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPath(arrows);
    } else {
      QPolygonF arrow;
      arrow << QPointF(0, 0) << QPointF(0, 17) << QPointF(4.5, 13) << QPointF(8, 20) << QPointF(10.5, 18.5)
            << QPointF(7.2, 12) << QPointF(12.5, 12);
      painter.setPen(QPen(ink, 1.2));
      painter.setBrush(Qt::white);
      painter.drawPolygon(arrow);
    }
  }
  const QRect around = QRect(tip.toPoint() - QPoint(190, 130), QSize(380, 260)).intersected(image.rect());
  const auto zoomed = image.copy(around).scaled(around.size() * 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  constexpr int kCaptionHeight = 34;
  QImage sheet(zoomed.width(), zoomed.height() + kCaptionHeight, QImage::Format_ARGB32_Premultiplied);
  sheet.fill(QColor(32, 34, 38));
  {
    QPainter painter(&sheet);
    painter.drawImage(0, 0, zoomed);
    auto font = painter.font();
    font.setPixelSize(15);
    painter.setFont(font);
    painter.setPen(QColor(235, 238, 242));
    painter.drawText(QRect(10, zoomed.height(), sheet.width() - 20, kCaptionHeight), Qt::AlignVCenter | Qt::AlignLeft,
                     caption + QStringLiteral(": ") + QString::fromLatin1(cursor_name(cursor.shape())));
  }
  QDir().mkpath(QStringLiteral("test-artifacts/ui_issue_825"));
  sheet.save(QStringLiteral("test-artifacts/ui_issue_825/%1.png").arg(name));
}

// A 480x360 document at 100%: a white Background and an opaque "Box" layer at (100,90) 200x140,
// the active one.
struct Scene {
  patchy::ui::MainWindow window;
  CanvasWidget* canvas{nullptr};

  Scene() {
    patchy::Document document(480, 360, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Background", solid_pixels(480, 360, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    patchy::Layer layer(document.allocate_layer_id(), "Box",
                        solid_pixels(200, 140, patchy::PixelFormat::rgba8(), QColor(230, 120, 40)));
    layer.set_bounds(patchy::Rect{100, 90, 200, 140});
    document.add_layer(std::move(layer));
    window.add_document_session(std::move(document), QStringLiteral("Space hand"));
    show_window(window);
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    canvas->center_document_in_view();
    canvas->set_snap_enabled(false);
    canvas->set_show_transform_controls(false);
    canvas->setFocus();
    QApplication::processEvents();
  }

  [[nodiscard]] QPoint at(int x, int y) const { return canvas->widget_position_for_document_point(QPoint(x, y)); }

  void pick(const char* action) {
    require_action(window, action)->trigger();
    QApplication::processEvents();
  }
};

struct SpaceHandReport {
  std::vector<std::string> problems;
  int spots{0};

  void fail(const char* what, const char* step, const QCursor& got) {
    std::printf("[INFO] %s: %s, the canvas shows %s\n", what, step, cursor_name(got.shape()));
    problems.push_back(std::string(what) + ": " + step);
  }
};

// The pointer rests at `at`, where `what` shows its hover cursor. Space held: the hand, through
// every move over the spot. Space released: the tool's cursor again, the pointer still.
void expect_space_hand(SpaceHandReport& report, Scene& scene, const char* what, QPoint at,
                       const char* shot = nullptr, const char* shot_caption = nullptr) {
  auto& canvas = *scene.canvas;
  const QPoint beside = at + QPoint(2, 1);
  hover(canvas, beside);
  hover(canvas, at);
  const auto tool = look_of(canvas.cursor());
  ++report.spots;
  if (tool.shape == Qt::OpenHandCursor || tool.shape == Qt::ClosedHandCursor) {
    report.fail(what, "the tool's own hover cursor is a hand, so the spot checks nothing", canvas.cursor());
    return;
  }
  send_key_press(canvas, Qt::Key_Space);
  if (canvas.cursor().shape() != Qt::OpenHandCursor) {
    report.fail(what, "Space pressed", canvas.cursor());
  }
  hover(canvas, beside);
  if (canvas.cursor().shape() != Qt::OpenHandCursor) {
    report.fail(what, "the first move with Space held", canvas.cursor());
  }
  hover(canvas, at);
  if (canvas.cursor().shape() != Qt::OpenHandCursor) {
    report.fail(what, "a second move with Space held", canvas.cursor());
  }
  if (shot != nullptr) {
    save_pointer_shot(scene.window, canvas, at, QString::fromLatin1(shot), QString::fromLatin1(shot_caption));
  }
  send_key_release(canvas, Qt::Key_Space);
  if (!same_look(look_of(canvas.cursor()), tool)) {
    report.fail(what, "Space released with the pointer still", canvas.cursor());
  }
  hover(canvas, beside);
  hover(canvas, at);
  if (!same_look(look_of(canvas.cursor()), tool)) {
    report.fail(what, "a move after Space was released", canvas.cursor());
  }
}

void finish(const SpaceHandReport& report, int expected_spots) {
  std::printf("[INFO] %d spots checked, %zu problems\n", report.spots, report.problems.size());
  CHECK(report.spots == expected_spots);
  CHECK(report.problems.empty());
}

// The tools whose mouse-move branches set their hover cursor themselves: over each one's hover
// spot the hand stays while Space is held (the issue: Crop and Path Select showed their own).
void ui_space_keeps_hand_cursor_over_tool_hover_spots() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  SettingsValueRestorer gradient_mode(QStringLiteral("tools/gradientMode"));
  SettingsValueRestorer gradient_method(QStringLiteral("tools/gradientMethod"));
  SpaceHandReport report;
  {
    // Crop: a box is open as soon as the tool is picked; a drag draws the user's own.
    Scene scene;
    scene.pick("toolCropAction");
    scene.canvas->set_crop_ratio(0.0, 0.0);
    drag(*scene.canvas, scene.at(120, 80), scene.at(360, 280));
    QApplication::processEvents();
    const auto box = scene.canvas->crop_session_rect();
    CHECK(box.has_value());
    if (box.has_value()) {
      expect_space_hand(report, scene, "Crop, inside the box", scene.at(box->center().x(), box->center().y()),
                        "crop", "Crop, Space held over the open crop box. Pointer");
      expect_space_hand(report, scene, "Crop, a corner handle", scene.at(box->left(), box->top()));
      expect_space_hand(report, scene, "Crop, outside the box", scene.at(40, 30));
    }
  }
  {
    // A shape layer, then the tools that work on it.
    Scene scene;
    scene.pick("toolRectAction");
    if (auto* radius = scene.window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin")); radius != nullptr) {
      radius->setValue(0);
    }
    drag(*scene.canvas, scene.at(320, 250), scene.at(440, 330));
    QApplication::processEvents();
    const auto& document = std::as_const(MainWindowTestAccess::document(scene.window));
    const auto active = document.active_layer_id();
    CHECK(active.has_value());
    const auto* shape = active.has_value() ? document.find_layer(*active) : nullptr;
    CHECK(shape != nullptr && shape->vector_shape() != nullptr);
    expect_space_hand(report, scene, "Rectangle, a resize handle of the shape", scene.at(440, 330));
    scene.pick("toolPathSelectAction");
    expect_space_hand(report, scene, "Path Select, over the shape", scene.at(380, 290), "path_select",
                      "Path Select, Space held over a shape. Pointer");
    expect_space_hand(report, scene, "Path Select, off the shape", scene.at(60, 40));
    scene.pick("toolDirectSelectAction");
    expect_space_hand(report, scene, "Direct Select, a point of the shape", scene.at(320, 250));
    scene.pick("toolPenAction");
    expect_space_hand(report, scene, "Pen, a segment of the shape", scene.at(380, 250));
    // An open path: the first point is down, the next is still to come.
    const auto first = scene.at(60, 300);
    drag(*scene.canvas, first, first);
    QApplication::processEvents();
    CHECK(scene.canvas->pen_session_active());
    expect_space_hand(report, scene, "Pen, an open path", scene.at(110, 320));
    CHECK(scene.canvas->pen_session_active());
    send_key(*scene.canvas, Qt::Key_Escape);
  }
  {
    Scene scene;
    scene.pick("toolPerspectiveCropAction");
    drag(*scene.canvas, scene.at(120, 80), scene.at(360, 280));
    QApplication::processEvents();
    CHECK(scene.canvas->perspective_crop_session_pending());
    expect_space_hand(report, scene, "Perspective Crop, inside the quad", scene.at(240, 180));
    expect_space_hand(report, scene, "Perspective Crop, a corner", scene.at(120, 80));
  }
  {
    Scene scene;
    scene.pick("toolRulerAction");
    drag(*scene.canvas, scene.at(120, 80), scene.at(360, 280));
    QApplication::processEvents();
    CHECK(scene.canvas->ruler_line().has_value());
    expect_space_hand(report, scene, "Ruler, on the line", scene.at(240, 180));
    expect_space_hand(report, scene, "Ruler, off the line", scene.at(60, 300));
  }
  {
    Scene scene;
    scene.pick("toolArtboardAction");
    CHECK(scene.canvas->tool() == CanvasTool::Artboard);
    expect_space_hand(report, scene, "Artboard", scene.at(240, 180));
  }
  {
    // A Gradient Fill layer shows its handles under the Gradient tool.
    Scene scene;
    scene.pick("toolGradientAction");
    if (auto* mode = scene.window.findChild<QComboBox*>(QStringLiteral("gradientModeCombo")); mode != nullptr) {
      mode->setCurrentIndex(1);
    }
    QApplication::processEvents();
    CHECK(scene.canvas->gradient_tool_mode() == patchy::ui::GradientToolMode::FillLayer);
    drag(*scene.canvas, scene.at(100, 150), scene.at(300, 150));
    QApplication::processEvents();
    CHECK(scene.canvas->gradient_fill_handles().has_value());
    using Kind = CanvasWidget::GradientHandlePartKind;
    const auto end =
        scene.canvas->gradient_fill_handle_widget_position(CanvasWidget::GradientHandlePart{Kind::End, -1});
    CHECK(end.has_value());
    if (end.has_value()) {
      expect_space_hand(report, scene, "Gradient, the end handle", end->toPoint());
      CHECK(scene.canvas->gradient_handle_cursor() == CanvasWidget::GradientHandleCursor::Move);
    }
    expect_space_hand(report, scene, "Gradient, the line between the handles", scene.at(200, 150) + QPoint(0, 5));
  }
  {
    Scene scene;
    scene.pick("toolMoveAction");
    require_action(scene.window, "editWarpTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(scene.canvas->warp_transform_active());
    expect_space_hand(report, scene, "Warp, inside the cage", scene.at(190, 150));
    expect_space_hand(report, scene, "Warp, a cage corner", scene.at(100, 90));
    send_key(*scene.canvas, Qt::Key_Escape);
  }
  {
    Scene scene;
    scene.pick("toolMoveAction");
    require_action(scene.window, "editFreeTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(scene.canvas->free_transform_active());
    expect_space_hand(report, scene, "Free Transform, a corner handle", scene.at(300, 230));
    send_key(*scene.canvas, Qt::Key_Escape);
  }
  finish(report, 19);
}

// The tools that take the plain idle path, and its hover zones: the Move box's handles and the
// inside of a selection. The hand held there before the fix too; they are the controls.
void ui_space_keeps_hand_cursor_on_idle_path_tools() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  SpaceHandReport report;
  {
    Scene scene;
    scene.pick("toolMoveAction");
    expect_space_hand(report, scene, "Move, over the layer", scene.at(200, 160));
    scene.canvas->set_show_transform_controls(true);
    QApplication::processEvents();
    expect_space_hand(report, scene, "Move, a handle of the transform box", scene.at(300, 230));
  }
  {
    Scene scene;
    scene.pick("toolBrushAction");
    expect_space_hand(report, scene, "Brush", scene.at(200, 160));
  }
  {
    Scene scene;
    scene.pick("toolTypeAction");
    expect_space_hand(report, scene, "Type, not editing", scene.at(380, 60));
  }
  {
    Scene scene;
    scene.pick("toolMarqueeAction");
    drag(*scene.canvas, scene.at(320, 60), scene.at(440, 160));
    QApplication::processEvents();
    CHECK(scene.canvas->has_selection());
    expect_space_hand(report, scene, "Marquee, inside the selection", scene.at(380, 110));
    expect_space_hand(report, scene, "Marquee, a corner of the selection", scene.at(320, 60));
  }
  finish(report, 6);
}

// A trace that follows the pointer with the button up keeps following while Space is held:
// only the cursor and the hover feedback are the Hand's, the tool's state is not frozen.
void ui_space_hover_leaves_a_polygonal_lasso_trace_following() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick("toolPolygonalLassoAction");
  for (const auto point : {scene.at(60, 60), scene.at(180, 60)}) {
    send_mouse(canvas, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
  }
  CHECK(canvas.polygon_lasso_active());
  CHECK(canvas.polygon_lasso_vertex_count() == 2);
  hover(canvas, scene.at(180, 140));
  CHECK(canvas.polygon_lasso_rubber_band_end() == QPoint(180, 140));
  send_key_press(canvas, Qt::Key_Space);
  CHECK(canvas.cursor().shape() == Qt::OpenHandCursor);
  hover(canvas, scene.at(240, 200));
  CHECK(canvas.cursor().shape() == Qt::OpenHandCursor);
  CHECK(canvas.polygon_lasso_rubber_band_end() == QPoint(240, 200));
  send_key_release(canvas, Qt::Key_Space);
  CHECK(canvas.cursor().shape() != Qt::OpenHandCursor);
  CHECK(canvas.polygon_lasso_active());
  CHECK(canvas.polygon_lasso_vertex_count() == 2);
  send_key(canvas, Qt::Key_Escape);
}

// Space held hides the Move tool's hover outline (a press pans, it selects nothing) and the key
// release brings it back with the pointer still.
void ui_space_hover_hides_move_hover_outline_until_release() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick("toolMoveAction");
  canvas.set_auto_select_layer(true);
  const QColor outline_color(95, 170, 255);
  const QRect box_edges = QRect(scene.at(100, 90), scene.at(300, 230)).adjusted(-2, -2, 2, 2);
  const auto outline_pixels = [&] {
    QApplication::processEvents();
    return count_pixels_close(canvas.grab().toImage(), box_edges, outline_color, 18);
  };
  const auto over_box = scene.at(200, 160);
  hover(canvas, over_box + QPoint(2, 1));
  hover(canvas, over_box);
  const auto outlined = outline_pixels();
  std::printf("[INFO] hover outline pixels: %d\n", outlined);
  CHECK(outlined > 40);
  send_key_press(canvas, Qt::Key_Space);
  CHECK(outline_pixels() < 6);
  hover(canvas, over_box + QPoint(2, 1));
  CHECK(outline_pixels() < 6);
  CHECK(canvas.cursor().shape() == Qt::OpenHandCursor);
  send_key_release(canvas, Qt::Key_Space);
  CHECK(outline_pixels() == outlined);
}

// Input for the tests where a panel has the keyboard when Space goes down: keys go to the
// widget that has the keyboard, as the window system sends them, and mouse events go to the
// canvas with the modifiers held.
struct PanelSpaceInput {
  CanvasWidget& canvas;
  Qt::KeyboardModifiers held{Qt::NoModifier};

  static Qt::KeyboardModifier bit_of(int key) {
    return key == Qt::Key_Control ? Qt::ControlModifier
           : key == Qt::Key_Alt   ? Qt::AltModifier
           : key == Qt::Key_Shift ? Qt::ShiftModifier
                                  : Qt::NoModifier;
  }
  void key_down(int key) {
    send_key_press(*QApplication::focusWidget(), key, held);
    held |= bit_of(key);
  }
  void key_up(int key) {
    held &= ~Qt::KeyboardModifiers(bit_of(key));
    send_key_release(*QApplication::focusWidget(), key, held);
  }
  void press(QPoint at) { send_mouse(canvas, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, held); }
  void move(QPoint to) { send_mouse(canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, held); }
  void release(QPoint at) { send_mouse(canvas, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, held); }
  // A move with no button down.
  void rest(QPoint at) { send_mouse(canvas, QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton, held); }
};

// With the keyboard on a panel when Space goes down, the Hand's drag on the canvas still follows
// Ctrl and Alt (GitHub issue 865): pan, the zoom rectangle, the live zoom, and back to the pan.
void ui_space_from_a_panel_drag_follows_the_keys() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick("toolBrushAction");
  canvas.set_zoom_scrubby(false);
  auto* layer_list = scene.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  PanelSpaceInput input{canvas};
  const auto origin = [&scene] { return scene.at(0, 0); };
  const auto zoom_is = [&canvas](double expected) { return std::abs(canvas.view_zoom() - expected) < 0.01; };
  layer_list->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  CHECK(QApplication::focusWidget() == layer_list);
  const QPoint p = scene.at(240, 180);
  input.rest(p);
  input.key_down(Qt::Key_Space);
  CHECK(QApplication::focusWidget() == layer_list);

  const auto start = origin();
  input.press(p);
  std::printf("[INFO] after the press on the canvas the keyboard is on %s\n",
              QApplication::focusWidget() == &canvas       ? "the canvas"
              : QApplication::focusWidget() == layer_list ? "the layer list"
                                                          : "another widget");
  input.move(p + QPoint(30, 20));
  CHECK(origin() == start + QPoint(30, 20));  // no key: the pan
  input.key_down(Qt::Key_Control);
  input.move(p + QPoint(90, 70));
  CHECK(origin() == start + QPoint(30, 20));  // Ctrl: the rectangle, the view holds still
  CHECK(zoom_is(1.0));
  input.key_up(Qt::Key_Control);
  input.move(p + QPoint(100, 80));
  CHECK(origin() == start + QPoint(40, 30));  // Ctrl up: the rectangle is dropped, the pan goes on
  CHECK(zoom_is(1.0));
  input.key_down(Qt::Key_Alt);
  input.move(p + QPoint(140, 80));
  CHECK(zoom_is(std::pow(1.01, 40)));  // Alt: the live zoom
  input.key_up(Qt::Key_Alt);
  const auto zoomed = canvas.view_zoom();
  const auto panned = origin();
  input.move(p + QPoint(150, 90));
  CHECK(origin() == panned + QPoint(10, 10));
  input.release(p + QPoint(150, 90));
  CHECK(zoom_is(zoomed));

  // The button released with Ctrl down zooms into the rectangle.
  canvas.set_zoom(1.0);
  canvas.center_document_in_view();
  QApplication::processEvents();
  input.key_down(Qt::Key_Control);
  input.press(p + QPoint(-60, -40));
  input.move(p + QPoint(60, 40));
  CHECK(zoom_is(1.0));
  input.release(p + QPoint(60, 40));
  CHECK(canvas.view_zoom() > 1.5);
  input.key_up(Qt::Key_Control);
  input.key_up(Qt::Key_Space);
  CHECK(canvas.tool() == CanvasTool::Brush);
}

// Space + Shift with the keyboard on a panel (GitHub issue 875): a drag on the canvas turns the
// view, Shift up mid-drag pans on, and the application-wide cursor of the Space hold shows the
// canvas's (the Rotate View tool's cursor, then the closed hand). Over the panel a drag pans.
void ui_space_from_a_panel_shift_drag_turns_the_view() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  auto* layer_list = scene.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->viewport() != nullptr);
  if (layer_list == nullptr || layer_list->viewport() == nullptr) {
    return;
  }
  const auto pivot = canvas.view_content_rect().center();
  const auto around = [pivot](double degrees) {
    const auto radians = degrees * 3.14159265358979323846 / 180.0;
    return (pivot + 120.0 * QPointF(std::cos(radians), std::sin(radians))).toPoint();
  };
  const auto degrees_between = [pivot](QPoint from, QPoint to) {
    const auto a = QPointF(from) - pivot;
    const auto b = QPointF(to) - pivot;
    return std::remainder(
        (std::atan2(b.y(), b.x()) - std::atan2(a.y(), a.x())) * 180.0 / 3.14159265358979323846, 360.0);
  };
  const auto shown = [&canvas] {
    return QApplication::overrideCursor() != nullptr ? *QApplication::overrideCursor() : canvas.cursor();
  };
  const auto from = around(-30.0);
  const auto to = around(8.0);
  canvas.set_tool(CanvasTool::RotateView);
  hover(canvas, from);
  const auto turn_cursor = look_of(canvas.cursor());
  scene.pick("toolBrushAction");
  hover(canvas, from);
  const auto brush_cursor = look_of(canvas.cursor());

  PanelSpaceInput input{canvas};
  for (const bool shift_first : {false, true}) {
    canvas.set_view_rotation(0.0);
    layer_list->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    CHECK(QApplication::focusWidget() == layer_list);
    input.rest(from);
    input.key_down(shift_first ? Qt::Key_Shift : Qt::Key_Space);
    input.key_down(shift_first ? Qt::Key_Space : Qt::Key_Shift);
    CHECK(QApplication::overrideCursor() != nullptr);
    CHECK(same_look(look_of(shown()), turn_cursor));
    input.press(from);
    CHECK(canvas.rotating_view());
    CHECK(shown().shape() == Qt::ClosedHandCursor);
    input.move(to);
    CHECK(std::abs(canvas.view_rotation() - degrees_between(from, to)) < 1e-6);
    input.key_up(Qt::Key_Shift);
    CHECK(!canvas.rotating_view());
    CHECK(shown().shape() == Qt::ClosedHandCursor);
    const auto origin = scene.at(0, 0);
    input.move(to + QPoint(12, 7));
    CHECK((scene.at(0, 0) - origin - QPoint(12, 7)).manhattanLength() <= 1);
    CHECK(std::abs(canvas.view_rotation() - degrees_between(from, to)) < 1e-6);
    input.release(to + QPoint(12, 7));
    CHECK(shown().shape() == Qt::OpenHandCursor);
    input.key_up(Qt::Key_Space);
    CHECK(QApplication::overrideCursor() == nullptr);
    input.rest(from);
    CHECK(same_look(look_of(canvas.cursor()), brush_cursor));
    CHECK(canvas.tool() == CanvasTool::Brush);
  }

  // Begun over the panel, the drag is the window's pan, whatever the keys.
  canvas.set_view_rotation(0.0);
  layer_list->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  input.key_down(Qt::Key_Space);
  input.key_down(Qt::Key_Shift);
  const auto start = scene.at(0, 0);
  const auto panel_point = layer_list->viewport()->rect().center();
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonPress, panel_point, Qt::LeftButton, Qt::LeftButton,
             input.held);
  send_mouse(*layer_list->viewport(), QEvent::MouseMove, panel_point + QPoint(30, 20), Qt::NoButton, Qt::LeftButton,
             input.held);
  CHECK(scene.at(0, 0) == start + QPoint(30, 20));
  CHECK(!canvas.rotating_view());
  CHECK(canvas.view_rotation() == 0.0);
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonRelease, panel_point + QPoint(30, 20), Qt::LeftButton,
             Qt::NoButton, input.held);
  input.key_up(Qt::Key_Shift);
  input.key_up(Qt::Key_Space);
  CHECK(QApplication::overrideCursor() == nullptr);
}

// GitHub issue 865 follow-up: Space pressed while a panel has the keyboard is the window's key
// (a drag anywhere in the window pans), and it puts an application-wide cursor up. Over the
// canvas that cursor is the canvas's own Hand cursor: the open hand, the magnifier while Ctrl
// or Alt is held (minus for Alt), the closed hand while panning and the magnifier during a
// rectangle or a live zoom, changing on the key event itself. The keys still switch the drag.
// A pan begun over a panel keeps its closed hand, and nothing is left up when it all ends.
void ui_space_from_a_panel_shows_the_canvas_hand_cursor() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick("toolBrushAction");
  canvas.set_zoom_scrubby(false);
  auto* layer_list = scene.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->viewport() != nullptr);
  if (layer_list == nullptr || layer_list->viewport() == nullptr) {
    return;
  }
  // What the pointer shows: the application's cursor while one is up, else the canvas's.
  const auto shown = [&canvas] {
    return QApplication::overrideCursor() != nullptr ? *QApplication::overrideCursor() : canvas.cursor();
  };
  const auto shows = [&shown](const CursorLook& look) { return same_look(look_of(shown()), look); };
  PanelSpaceInput input{canvas};
  const auto origin = [&scene] { return scene.at(0, 0); };
  const auto focus_panel = [layer_list] {
    layer_list->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    CHECK(QApplication::focusWidget() == layer_list);
  };
  const auto frame = [&canvas] {
    canvas.set_zoom(1.0);
    canvas.center_document_in_view();
    QApplication::processEvents();
  };

  // The cursors to expect, from the canvas with the keyboard on it.
  canvas.setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  const QPoint p = scene.at(240, 180);
  input.rest(p);
  const auto brush = look_of(canvas.cursor());
  input.key_down(Qt::Key_Space);
  CHECK(canvas.cursor().shape() == Qt::OpenHandCursor);
  input.key_down(Qt::Key_Control);
  const auto zoom_in = look_of(canvas.cursor());
  input.key_up(Qt::Key_Control);
  input.key_down(Qt::Key_Alt);
  const auto zoom_out = look_of(canvas.cursor());
  input.key_up(Qt::Key_Alt);
  input.key_up(Qt::Key_Space);
  CHECK(zoom_in.shape == Qt::BitmapCursor && zoom_out.shape == Qt::BitmapCursor);
  CHECK(!same_look(zoom_in, zoom_out));
  CHECK(same_look(look_of(canvas.cursor()), brush));
  CHECK(QApplication::overrideCursor() == nullptr);

  // Space from the layer list, the pointer resting over the canvas: the keys change the cursor
  // at once, with the pointer still.
  focus_panel();
  input.rest(p);
  input.key_down(Qt::Key_Space);
  CHECK(QApplication::overrideCursor() != nullptr);
  CHECK(shown().shape() == Qt::OpenHandCursor);
  input.rest(p + QPoint(1, 0));
  CHECK(shown().shape() == Qt::OpenHandCursor);
  input.key_down(Qt::Key_Control);
  CHECK(shows(zoom_in));
  input.key_up(Qt::Key_Control);
  CHECK(shown().shape() == Qt::OpenHandCursor);
  input.key_down(Qt::Key_Alt);
  CHECK(shows(zoom_out));
  input.key_up(Qt::Key_Alt);
  CHECK(shown().shape() == Qt::OpenHandCursor);

  // One drag through all three modes: the cursor follows, and so does the drag.
  frame();
  auto start = origin();
  input.press(p);
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  input.move(p + QPoint(30, 20));
  CHECK(origin() == start + QPoint(30, 20));
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  input.key_down(Qt::Key_Control);
  CHECK(shows(zoom_in));
  input.move(p + QPoint(90, 70));
  CHECK(origin() == start + QPoint(30, 20));  // the rectangle: the view holds still
  CHECK(std::abs(canvas.view_zoom() - 1.0) < 0.001);
  CHECK(shows(zoom_in));
  input.key_up(Qt::Key_Control);
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  input.move(p + QPoint(100, 80));
  CHECK(origin() == start + QPoint(40, 30));  // panning again, from the pointer
  input.key_down(Qt::Key_Alt);
  CHECK(shows(zoom_out));
  input.move(p + QPoint(140, 80));
  CHECK(std::abs(canvas.view_zoom() - std::pow(1.01, 40)) < 0.01);  // the live zoom
  CHECK(shows(zoom_out));
  input.key_up(Qt::Key_Alt);
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  input.release(p + QPoint(140, 80));
  CHECK(shown().shape() == Qt::OpenHandCursor);  // Space is still down

  // A Ctrl drag from its press: the magnifier throughout, and the release zooms into the rectangle.
  frame();
  input.key_down(Qt::Key_Control);
  CHECK(shows(zoom_in));
  input.press(p + QPoint(-60, -40));
  CHECK(shows(zoom_in));
  input.move(p + QPoint(60, 40));
  CHECK(shows(zoom_in));
  input.release(p + QPoint(60, 40));
  CHECK(canvas.view_zoom() > 1.5);
  CHECK(shows(zoom_in));
  input.key_up(Qt::Key_Control);
  CHECK(shown().shape() == Qt::OpenHandCursor);
  input.key_up(Qt::Key_Space);
  CHECK(QApplication::overrideCursor() == nullptr);
  CHECK(canvas.cursor().shape() != Qt::OpenHandCursor && canvas.cursor().shape() != Qt::ClosedHandCursor);

  // Space let go before the button: the drag keeps its cursor, and the release leaves nothing up.
  frame();
  focus_panel();
  input.rest(p);
  input.key_down(Qt::Key_Space);
  input.press(p);
  input.move(p + QPoint(20, 10));
  input.key_up(Qt::Key_Space);
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  input.release(p + QPoint(20, 10));
  CHECK(QApplication::overrideCursor() == nullptr);
  input.rest(p + QPoint(21, 10));
  input.rest(p + QPoint(20, 10));
  CHECK(same_look(look_of(shown()), brush));

  // A release that went to another window: the next move without the button ends the drag.
  focus_panel();
  input.rest(p);
  input.key_down(Qt::Key_Space);
  input.key_down(Qt::Key_Alt);
  input.press(p);
  input.move(p + QPoint(20, 0));
  CHECK(shows(zoom_out));
  input.rest(p + QPoint(40, 0));
  CHECK(shows(zoom_out));  // a hover again: Alt and Space are still down
  input.key_up(Qt::Key_Alt);
  CHECK(shown().shape() == Qt::OpenHandCursor);
  input.key_up(Qt::Key_Space);
  CHECK(QApplication::overrideCursor() == nullptr);

  // Another application taking over mid-drag ends everything.
  frame();
  focus_panel();
  input.rest(p);
  input.key_down(Qt::Key_Space);
  input.key_down(Qt::Key_Control);
  input.press(p);
  input.move(p + QPoint(40, 30));
  CHECK(shows(zoom_in));
  {
    QEvent deactivate(QEvent::ApplicationDeactivate);
    QApplication::sendEvent(qApp, &deactivate);
    QApplication::processEvents();
  }
  input.held = Qt::NoModifier;
  CHECK(QApplication::overrideCursor() == nullptr);
  send_mouse(canvas, QEvent::MouseButtonRelease, p + QPoint(40, 30), Qt::LeftButton, Qt::NoButton);
  CHECK(std::abs(canvas.view_zoom() - 1.0) < 0.001);
  CHECK(QApplication::overrideCursor() == nullptr);

  // A pan begun over a panel is the window's: the closed hand, and it only pans, whatever the keys.
  frame();
  focus_panel();
  input.key_down(Qt::Key_Space);
  input.key_down(Qt::Key_Control);
  start = origin();
  const auto panel_point = layer_list->viewport()->rect().center();
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonPress, panel_point, Qt::LeftButton, Qt::LeftButton,
             input.held);
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  send_mouse(*layer_list->viewport(), QEvent::MouseMove, panel_point + QPoint(40, 25), Qt::NoButton, Qt::LeftButton,
             input.held);
  CHECK(shown().shape() == Qt::ClosedHandCursor);
  CHECK(origin() == start + QPoint(40, 25));
  CHECK(std::abs(canvas.view_zoom() - 1.0) < 0.001);
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonRelease, panel_point + QPoint(40, 25), Qt::LeftButton,
             Qt::NoButton, input.held);
  CHECK(std::abs(canvas.view_zoom() - 1.0) < 0.001);
  CHECK(shown().shape() == Qt::OpenHandCursor);  // over the panel, where a press pans
  input.key_up(Qt::Key_Control);
  input.key_up(Qt::Key_Space);
  CHECK(QApplication::overrideCursor() == nullptr);
}

// GitHub issue 865 follow-up: an X server repeats a held Space after Alt goes down, and the
// desktop takes each repeat as its Alt+Space shortcut. On X11 Patchy therefore holds the
// keyboard from the Space press to the release. The suites run offscreen, so a stand-in
// backend counts what the window is asked: one grab at the press and none for the repeats, the
// grab kept through Alt and the zoom drag, and let go at the release, when the canvas or the
// window loses the keyboard, when the view is hidden, and when the key falls silent. A popup
// keeps Qt's own grab. Without the backend (any platform but xcb) nothing is asked at all.
void ui_space_hold_keeps_the_x11_keyboard_grab_until_the_hold_ends() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  struct Calls {
    int grabs{0};
    int ungrabs{0};
    QWindow* window{nullptr};
    bool refuse{false};
  };
  static Calls calls;
  calls = {};
  const auto use_backend = [](int silence_limit_ms) {
    patchy::ui::set_space_key_grab_backend_for_testing(
        {[](QWindow* window) {
           ++calls.grabs;
           calls.window = window;
           return !calls.refuse;
         },
         [](QWindow* window) {
           ++calls.ungrabs;
           calls.window = window;
         }},
        silence_limit_ms);
  };
  const auto restore_backend = qScopeGuard([] { patchy::ui::set_space_key_grab_backend_for_testing({}); });
  const auto repeat = [](QWidget& widget, QEvent::Type type) {
    QKeyEvent event(type, Qt::Key_Space, Qt::NoModifier, QString(), true);
    QApplication::sendEvent(&widget, &event);
    QApplication::processEvents();
  };
  const auto counts = [](int grabs, int ungrabs) { return calls.grabs == grabs && calls.ungrabs == ungrabs; };

  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick("toolBrushAction");
  canvas.set_zoom_scrubby(false);
  auto* layer_list = scene.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }

  // No backend and not xcb: the hold asks for nothing.
  send_key_press(canvas, Qt::Key_Space);
  CHECK(!patchy::ui::space_key_grab_active());
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(0, 0));

  use_backend(0);

  // The press takes it once, on the canvas's window; repeats ask no more; the release lets go.
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(1, 0));
  CHECK(calls.window == scene.window.windowHandle());
  CHECK(patchy::ui::space_key_grab_active());
  for (int i = 0; i < 3; ++i) {
    repeat(canvas, QEvent::KeyRelease);
    repeat(canvas, QEvent::KeyPress);
  }
  CHECK(counts(1, 0));
  CHECK(patchy::ui::space_key_grab_active());
  // Alt joins and the drag zooms live, the keyboard still held.
  const QPoint p = scene.at(240, 180);
  send_key_press(canvas, Qt::Key_Alt);
  send_mouse(canvas, QEvent::MouseButtonPress, p, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(canvas, QEvent::MouseMove, p + QPoint(40, 0), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  repeat(canvas, QEvent::KeyRelease);
  repeat(canvas, QEvent::KeyPress);
  CHECK(std::abs(canvas.view_zoom() - std::pow(1.01, 40)) < 0.01);
  send_mouse(canvas, QEvent::MouseButtonRelease, p + QPoint(40, 0), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  send_key_release(canvas, Qt::Key_Alt, Qt::NoModifier);
  CHECK(counts(1, 0));
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(1, 1));
  CHECK(calls.window == scene.window.windowHandle());
  CHECK(!patchy::ui::space_key_grab_active());
  CHECK(canvas.tool() == CanvasTool::Brush);
  canvas.set_zoom(1.0);
  canvas.center_document_in_view();

  // Space sliding a marquee drag holds it too (Alt draws that marquee from its center).
  scene.pick("toolMarqueeAction");
  send_mouse(canvas, QEvent::MouseButtonPress, scene.at(60, 60), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, scene.at(120, 110), Qt::NoButton, Qt::LeftButton);
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(2, 1));
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(2, 2));
  send_mouse(canvas, QEvent::MouseButtonRelease, scene.at(120, 110), Qt::LeftButton, Qt::NoButton);
  scene.pick("toolBrushAction");

  // The canvas losing the keyboard ends the hold.
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(3, 2));
  layer_list->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  CHECK(counts(3, 3));
  CHECK(!patchy::ui::space_key_grab_active());
  // The key is still down and still repeating, to the panel now: nothing takes the grab back.
  repeat(*layer_list, QEvent::KeyRelease);
  repeat(*layer_list, QEvent::KeyPress);
  send_key_release(*layer_list, Qt::Key_Space);
  CHECK(counts(3, 3));

  // Space pressed with a panel holding the keyboard is the window's Hand, and holds it as well.
  send_key_press(*layer_list, Qt::Key_Space);
  CHECK(counts(4, 3));
  CHECK(calls.window == scene.window.windowHandle());
  send_key_release(*layer_list, Qt::Key_Space);
  CHECK(counts(4, 4));
  canvas.setFocus();
  QApplication::processEvents();

  // The window deactivating ends it (the key's release goes to whoever has the keyboard then).
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(5, 4));
  {
    QEvent deactivate(QEvent::WindowDeactivate);
    QApplication::sendEvent(&scene.window, &deactivate);
  }
  CHECK(counts(5, 5));
  CHECK(!patchy::ui::space_key_grab_active());
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(5, 5));

  // So does the application deactivating.
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(6, 5));
  {
    QEvent deactivate(QEvent::ApplicationDeactivate);
    QApplication::sendEvent(qApp, &deactivate);
  }
  CHECK(counts(6, 6));
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(6, 6));
  canvas.setFocus();
  QApplication::processEvents();

  // A hidden view lets go: its Space release may never come to it.
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(7, 6));
  canvas.hide();
  CHECK(counts(7, 7));
  canvas.show();
  canvas.setFocus();
  QApplication::processEvents();
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(7, 7));

  // A refused request is tried again at the next repeat, and nothing is let go that was never
  // held.
  calls.refuse = true;
  send_key_press(canvas, Qt::Key_Space);
  CHECK(counts(8, 7));
  calls.refuse = false;
  repeat(canvas, QEvent::KeyRelease);
  repeat(canvas, QEvent::KeyPress);
  CHECK(calls.grabs > 8 && calls.ungrabs == 7);
  const int granted = calls.grabs;
  repeat(canvas, QEvent::KeyRelease);
  repeat(canvas, QEvent::KeyPress);
  CHECK(counts(granted, 7));
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(granted, 8));
  calls.refuse = true;
  send_key_press(canvas, Qt::Key_Space);
  send_key_release(canvas, Qt::Key_Space);
  CHECK(calls.grabs > granted && calls.ungrabs == 8);
  calls.refuse = false;
  calls.grabs = calls.ungrabs = 0;

  // An open popup holds the keyboard by Qt's own grab: the hold neither takes it from the
  // popup nor drops it under the popup, and takes it at the first repeat after the popup closed.
  {
    QMenu menu(&scene.window);
    menu.addAction(QStringLiteral("Item"));
    send_key_press(canvas, Qt::Key_Space);
    CHECK(counts(1, 0));
    menu.popup(scene.window.mapToGlobal(QPoint(40, 40)));
    QApplication::processEvents();
    CHECK(QApplication::activePopupWidget() == &menu);
    const int before = calls.grabs;
    const int let_go = calls.ungrabs;
    if (patchy::ui::space_key_grab_active()) {
      // The canvas kept its hold under the popup: the end must leave the popup's grab alone.
      send_key_release(canvas, Qt::Key_Space);
      CHECK(counts(before, let_go));
    }
    CHECK(!patchy::ui::space_key_grab_active());
    send_key_press(canvas, Qt::Key_Space);
    CHECK(patchy::ui::space_key_grab_active());
    CHECK(counts(before, let_go));  // not taken from the popup
    repeat(canvas, QEvent::KeyRelease);
    repeat(canvas, QEvent::KeyPress);
    CHECK(counts(before, let_go));
    menu.close();
    QApplication::processEvents();
    CHECK(QApplication::activePopupWidget() == nullptr);
    // macOS offscreen has no active window right after a popup closes, and a window that goes
    // inactive ends the hold. Everywhere else it goes on.
    const bool still_held = patchy::ui::space_key_grab_active();
#if !defined(Q_OS_MACOS)
    CHECK(still_held);
#endif
    if (still_held) {
      repeat(canvas, QEvent::KeyRelease);
      repeat(canvas, QEvent::KeyPress);
      CHECK(counts(before + 1, let_go));  // the popup's grab went with it: taken now
      send_key_release(canvas, Qt::Key_Space);
      CHECK(counts(before + 1, let_go + 1));
    } else {
      send_key_release(canvas, Qt::Key_Space);
      CHECK(counts(before, let_go));  // never taken from the popup, so nothing to let go
    }
    CHECK(!patchy::ui::space_key_grab_active());
    canvas.setFocus();
    QApplication::processEvents();
  }

  // A key that falls silent (a missed release) lets go by itself, and a repeat inside the limit
  // keeps it. A machine that stalls past the limit between two repeats ends the hold rightly,
  // so a round with such a gap says nothing and is played again.
  constexpr int kSilenceMs = 200;
  constexpr int kGapMs = 120;  // two of them pass the limit, one does not
  use_backend(kSilenceMs);
  bool kept = false;
  for (int round = 0; round < 5 && !kept; ++round) {
    calls.grabs = calls.ungrabs = 0;
    QElapsedTimer heard;
    heard.start();
    send_key_press(canvas, Qt::Key_Space);
    process_events_for(kGapMs);
    const auto first_gap = heard.restart();
    repeat(canvas, QEvent::KeyRelease);
    repeat(canvas, QEvent::KeyPress);
    process_events_for(kGapMs);
    const auto second_gap = heard.elapsed();
    if (std::max(first_gap, second_gap) > kSilenceMs * 9 / 10) {
      std::printf("[INFO] round %d stalled (%lld and %lld ms between repeats): played again\n", round,
                  static_cast<long long>(first_gap), static_cast<long long>(second_gap));
      send_key_release(canvas, Qt::Key_Space);
      continue;
    }
    CHECK(counts(1, 0));
    kept = true;
  }
  CHECK(kept);
  CHECK(process_events_until([&] { return counts(1, 1); }));
  CHECK(!patchy::ui::space_key_grab_active());
  send_key_release(canvas, Qt::Key_Space);
  CHECK(counts(1, 1));

  // A dialog preview with the canvas's navigation (Liquify) holds it for its own window.
  calls.grabs = calls.ungrabs = 0;
  use_backend(0);
  {
    QWidget host;
    auto* layout = new QVBoxLayout(&host);
    auto* preview = new patchy::ui::ZoomableImagePreview(&host);
    layout->addWidget(preview);
    QImage image(64, 48, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    preview->set_image(image);
    preview->set_canvas_navigation(patchy::ui::CanvasNavigation{});
    host.resize(320, 240);
    host.show();
    host.activateWindow();
    preview->setFocus();
    QApplication::processEvents();
    send_key_press(*preview, Qt::Key_Space);
    if (calls.grabs == 0) {
      std::printf("[INFO] the preview's window did not take the keyboard offscreen (active window: %s)\n",
                  QApplication::activeWindow() == &host ? "the host" : "another");
    }
    CHECK(counts(1, 0));
    CHECK(calls.window == host.windowHandle());
    send_key_release(*preview, Qt::Key_Space);
    CHECK(counts(1, 1));
    // Closing the window with the key down lets go.
    send_key_press(*preview, Qt::Key_Space);
    CHECK(counts(2, 1));
    host.close();
    CHECK(counts(2, 2));
    CHECK(!patchy::ui::space_key_grab_active());
  }
}

}  // namespace

std::vector<patchy::test::TestCase> space_hand_cursor_tests() {
  return {
      {"ui_space_keeps_hand_cursor_over_tool_hover_spots", ui_space_keeps_hand_cursor_over_tool_hover_spots},
      {"ui_space_keeps_hand_cursor_on_idle_path_tools", ui_space_keeps_hand_cursor_on_idle_path_tools},
      {"ui_space_hover_leaves_a_polygonal_lasso_trace_following",
       ui_space_hover_leaves_a_polygonal_lasso_trace_following},
      {"ui_space_hover_hides_move_hover_outline_until_release",
       ui_space_hover_hides_move_hover_outline_until_release},
      {"ui_space_from_a_panel_drag_follows_the_keys", ui_space_from_a_panel_drag_follows_the_keys},
      {"ui_space_from_a_panel_shift_drag_turns_the_view", ui_space_from_a_panel_shift_drag_turns_the_view},
      {"ui_space_from_a_panel_shows_the_canvas_hand_cursor", ui_space_from_a_panel_shows_the_canvas_hand_cursor},
      {"ui_space_hold_keeps_the_x11_keyboard_grab_until_the_hold_ends",
       ui_space_hold_keeps_the_x11_keyboard_grab_until_the_hold_ends},
  };
}
