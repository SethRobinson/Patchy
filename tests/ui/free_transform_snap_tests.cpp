// Free Transform snapping and its alignment guides (GitHub issue 878): a drag inside the
// box snaps the box's own edges and center, a resize shows the guide of the line the
// grabbed side landed on, and a proportional corner lands on the line it is near. See
// docs/alignment-free-transform.md.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/smart_object.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/theme_palette.hpp"
#include "ui/view_extras.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include <QAction>
#include <QApplication>
#include <QFocusEvent>
#include <QImage>
#include <QPainter>
#include <QTextEdit>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using Access = patchy::ui::MainWindowTestAccess;
using Canvas = patchy::ui::CanvasWidget;
using Kind = Canvas::SnapMatch::Kind;

patchy::Layer solid_layer(patchy::Document& document, const char* name, patchy::Rect bounds, QColor color) {
  patchy::Layer layer(document.allocate_layer_id(), name,
                      solid_pixels(bounds.width, bounds.height, patchy::PixelFormat::rgba8(), color));
  layer.set_bounds(bounds);
  return layer;
}

bool match_is(const std::optional<Canvas::SnapMatch>& match, Kind kind, double position) {
  return match.has_value() && match->kind == kind && std::abs(match->position - position) < 1e-9;
}

// Canvas 420x300 (center 210,150) with a solid target at 250,40 80x60 (edges and center at
// x 250, 290, 330 and y 40, 70, 100) and a 100x60 mover at 40,200 (x 40, 90, 140 and y 200,
// 230, 260). Move tool, 100% zoom, snapping on: the 8 px reach is 8 document pixels.
struct TransformSnapScene {
  patchy::ui::MainWindow window;
  Canvas* canvas{nullptr};
  std::vector<patchy::LayerId> movers;

  explicit TransformSnapScene(patchy::Rect mover = patchy::Rect{40, 200, 100, 60}, int canvas_width = 420) {
    patchy::Document document(canvas_width, 300, patchy::PixelFormat::rgba8());
    document.add_layer(solid_layer(document, "Target", patchy::Rect{250, 40, 80, 60}, QColor(40, 180, 90)));
    auto layer = solid_layer(document, "Mover", mover, QColor(220, 40, 40));
    movers = {layer.id()};
    document.add_layer(std::move(layer));
    open(std::move(document));
  }

  explicit TransformSnapScene(patchy::Document document, std::vector<patchy::LayerId> ids) : movers(std::move(ids)) {
    open(std::move(document));
  }

  void open(patchy::Document document) {
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Transform Snap Scene"));
    QApplication::processEvents();
    canvas = require_canvas(window);
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    canvas->set_show_transform_controls(false);
    canvas->set_auto_select_layer(false);
    canvas->set_snap_enabled(true);
    canvas->set_snap_to_layers(true);
    canvas->set_snap_to_document(true);
    canvas->set_zoom(1.0);
    Access::select_layers(window, movers, movers.back());
    QApplication::processEvents();
  }

  void begin() {
    require_action(window, "editFreeTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->free_transform_active());
    canvas->setFocus(Qt::MouseFocusReason);
  }

  [[nodiscard]] QPoint widget(QPoint document_point) const {
    return canvas->widget_position_for_document_point(document_point);
  }
  void press(QPoint at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(*canvas, QEvent::MouseButtonPress, widget(at), Qt::LeftButton, Qt::LeftButton, modifiers);
  }
  void move(QPoint at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(*canvas, QEvent::MouseMove, widget(at), Qt::NoButton, Qt::LeftButton, modifiers);
    QApplication::processEvents();
  }
  void release(QPoint at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(*canvas, QEvent::MouseButtonRelease, widget(at), Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
  }
  // Press, one step on the way, the end; the button stays down.
  void drag_to(QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    press(from, modifiers);
    move((from + to) / 2, modifiers);
    move(to, modifiers);
  }

  // The bounding rect of the box as it is drawn.
  [[nodiscard]] QRectF box() const {
    const auto quad = canvas->free_transform_quad();
    return QPolygonF({quad[0], quad[1], quad[2], quad[3]}).boundingRect();
  }
  [[nodiscard]] bool box_is(double left, double top, double right, double bottom, double tolerance = 1e-6) const {
    const auto rect = box();
    const bool same = std::abs(rect.left() - left) <= tolerance && std::abs(rect.top() - top) <= tolerance &&
                      std::abs(rect.right() - right) <= tolerance && std::abs(rect.bottom() - bottom) <= tolerance;
    if (!same) {
      std::fprintf(stderr, "box is %.4f %.4f %.4f %.4f\n", rect.left(), rect.top(), rect.right(), rect.bottom());
    }
    return same;
  }
  [[nodiscard]] const std::optional<Canvas::SnapMatch>& match_x() const { return canvas->move_snap_match_x(); }
  [[nodiscard]] const std::optional<Canvas::SnapMatch>& match_y() const { return canvas->move_snap_match_y(); }
  [[nodiscard]] bool no_matches() const { return !match_x().has_value() && !match_y().has_value(); }

  // The magenta guide is drawn through `at` (within a pixel across the line).
  [[nodiscard]] bool guide_drawn_at(QPoint at, bool vertical = true) const {
    const auto frame = canvas->grab().toImage();
    const auto point = widget(at);
    const auto expected = patchy::ui::theme().canvas_snap_guide;
    for (int d = -1; d <= 1; ++d) {
      if (color_close(frame.pixelColor(point + (vertical ? QPoint(d, 0) : QPoint(0, d))), expected, 40)) {
        return true;
      }
    }
    return false;
  }
  [[nodiscard]] patchy::Rect layer_bounds(std::size_t index = 0) const {
    const auto* layer =
        std::as_const(Access::document(const_cast<patchy::ui::MainWindow&>(window))).find_layer(movers.at(index));
    CHECK(layer != nullptr);
    return layer->bounds();
  }
};

bool rect_equals(const patchy::Rect& rect, int x, int y, int width, int height) {
  return rect.x == x && rect.y == y && rect.width == width && rect.height == height;
}

// Every drag inside the box presses at 115,215: 25 px from the right side and 15 from the
// top, far from the center, so a snap of the pointer never looks like one of the box.
constexpr QPoint kInside(115, 215);

void ui_free_transform_snap_move_lands_box_left_on_canvas_left() {
  TransformSnapScene scene;
  scene.begin();
  // 36 px left puts the box's left side at 4: it lands on the canvas edge.
  scene.drag_to(kInside, kInside + QPoint(-36, 3));
  CHECK(scene.box_is(0.0, 203.0, 100.0, 263.0));
  CHECK(match_is(scene.match_x(), Kind::Document, 0.0));
  CHECK(!scene.match_y().has_value());
  // Drawn over the canvas border, which runs along the same pixels.
  CHECK(scene.guide_drawn_at(QPoint(0, 150)));
  scene.release(kInside + QPoint(-36, 3));
  CHECK(scene.no_matches());
  CHECK(!scene.guide_drawn_at(QPoint(0, 150)));
  CHECK(scene.box_is(0.0, 203.0, 100.0, 263.0));
  send_key(*scene.canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!scene.canvas->free_transform_active());
  CHECK(rect_equals(scene.layer_bounds(), 0, 203, 100, 60));
}

void ui_free_transform_snap_move_centers_box_on_canvas() {
  TransformSnapScene scene;
  scene.begin();
  PaintRegionRecorder recorder(scene.canvas);
  scene.canvas->installEventFilter(&recorder);
  const auto end = kInside + QPoint(117, -77);
  scene.drag_to(kInside, end);
  save_widget_artifact("ui_free_transform_snap_move_center", *scene.canvas);
  CHECK(scene.box_is(160.0, 120.0, 260.0, 180.0));
  CHECK(match_is(scene.match_x(), Kind::Document, 210.0));
  CHECK(match_is(scene.match_y(), Kind::Document, 150.0));
  if (scene.match_x().has_value()) {
    CHECK(scene.match_x()->source_span == QRectF(160.0, 120.0, 100.0, 60.0));
  }
  CHECK(scene.guide_drawn_at(QPoint(210, 285)));
  CHECK(scene.guide_drawn_at(QPoint(400, 150), false));
  // Past the reach the box follows the pointer again and the guides go.
  scene.move(end + QPoint(-20, 8));
  CHECK(scene.no_matches());
  CHECK(!scene.guide_drawn_at(QPoint(210, 285)));
  scene.move(end);
  CHECK(match_is(scene.match_x(), Kind::Document, 210.0));
  recorder.reset();
  scene.release(end);
  CHECK(scene.no_matches());
  CHECK(recorder.region().contains(scene.widget(QPoint(210, 285))));
  CHECK(recorder.region().contains(scene.widget(QPoint(400, 150))));
  CHECK(!scene.guide_drawn_at(QPoint(210, 285)));
  CHECK(scene.box_is(160.0, 120.0, 260.0, 180.0));
}

void ui_free_transform_snap_move_centers_box_on_another_layer() {
  // The same travel from two grab points lands the same: no source is picked by the press.
  for (const auto press : {kInside, QPoint(65, 245)}) {
    TransformSnapScene scene;
    scene.begin();
    scene.drag_to(press, press + QPoint(197, -60));
    CHECK(scene.box_is(240.0, 140.0, 340.0, 200.0));
    CHECK(match_is(scene.match_x(), Kind::Layer, 290.0));
    CHECK(!scene.match_y().has_value());
    if (scene.match_x().has_value()) {
      CHECK(scene.match_x()->target_span == QRectF(250.0, 40.0, 80.0, 60.0));
    }
    CHECK(scene.guide_drawn_at(QPoint(290, 120)));
    scene.release(press + QPoint(197, -60));
    CHECK(scene.no_matches());
    CHECK(!scene.guide_drawn_at(QPoint(290, 120)));
  }
}

void ui_free_transform_snap_press_without_travel_leaves_box_alone() {
  // The box sits 4 px from the canvas edge, inside the reach.
  TransformSnapScene scene(patchy::Rect{4, 200, 100, 60});
  scene.begin();
  const QPoint inside(79, 215);
  scene.press(inside);
  scene.release(inside);
  CHECK(scene.box_is(4.0, 200.0, 104.0, 260.0));
  CHECK(scene.canvas->transform_session_undo_step_count() == 0);
  // A wobble moves the box by the wobble and never pulls it onto the edge.
  scene.press(inside);
  scene.move(inside + QPoint(2, 0));
  CHECK(scene.box_is(6.0, 200.0, 106.0, 260.0));
  CHECK(scene.no_matches());
  scene.move(inside);
  scene.release(inside);
  CHECK(scene.box_is(4.0, 200.0, 104.0, 260.0));
  // Once the drag has started it snaps, back at the press point too.
  scene.press(inside);
  scene.move(inside + QPoint(30, 0));
  scene.move(inside);
  CHECK(scene.box_is(0.0, 200.0, 100.0, 260.0));
  CHECK(match_is(scene.match_x(), Kind::Document, 0.0));
  scene.move(inside + QPoint(30, 0));
  scene.release(inside + QPoint(30, 0));
  CHECK(scene.box_is(34.0, 200.0, 134.0, 260.0));
  send_double_click(*scene.canvas, scene.widget(inside + QPoint(30, 0)));
  QApplication::processEvents();
  CHECK(!scene.canvas->free_transform_active());
  CHECK(rect_equals(scene.layer_bounds(), 34, 200, 100, 60));
}

// Each of the eight handles, resized freely (Shift), lands its sides on the lines in reach
// and shows a guide on the axes it moves, on no other.
void ui_free_transform_snap_resize_handles_show_guides() {
  struct Case {
    QPoint handle;
    QPoint end;
    std::optional<double> x;
    std::optional<double> y;
    Kind x_kind;
  };
  const std::array<Case, 8> cases = {{
      {QPoint(40, 200), QPoint(5, 153), 0.0, 150.0, Kind::Document},
      {QPoint(90, 200), QPoint(90, 153), std::nullopt, 150.0, Kind::Document},
      {QPoint(140, 200), QPoint(247, 153), 250.0, 150.0, Kind::Layer},
      {QPoint(140, 230), QPoint(247, 230), 250.0, std::nullopt, Kind::Layer},
      {QPoint(140, 260), QPoint(247, 296), 250.0, 300.0, Kind::Layer},
      {QPoint(90, 260), QPoint(90, 296), std::nullopt, 300.0, Kind::Document},
      {QPoint(40, 260), QPoint(5, 296), 0.0, 300.0, Kind::Document},
      {QPoint(40, 230), QPoint(5, 230), 0.0, std::nullopt, Kind::Document},
  }};
  TransformSnapScene scene;
  for (const auto& entry : cases) {
    scene.begin();
    scene.drag_to(entry.handle, entry.end, Qt::ShiftModifier);
    const double left = entry.handle.x() == 40 ? 0.0 : 40.0;
    const double right = entry.handle.x() == 140 ? 250.0 : 140.0;
    const double top = entry.handle.y() == 200 ? 150.0 : 200.0;
    const double bottom = entry.handle.y() == 260 ? 300.0 : 260.0;
    CHECK(scene.box_is(left, top, right, bottom));
    CHECK(entry.x.has_value() ? match_is(scene.match_x(), entry.x_kind, *entry.x) : !scene.match_x().has_value());
    CHECK(entry.y.has_value() ? match_is(scene.match_y(), Kind::Document, *entry.y) : !scene.match_y().has_value());
    // Esc closes the session, puts the layer back and drops the guides.
    send_key(*scene.canvas, Qt::Key_Escape);
    QApplication::processEvents();
    CHECK(!scene.canvas->free_transform_active());
    CHECK(scene.no_matches());
    scene.release(entry.end, Qt::ShiftModifier);
    CHECK(rect_equals(scene.layer_bounds(), 40, 200, 100, 60));
  }

  // The right side on the target's left edge: drawn, gone past the reach, gone on release.
  scene.begin();
  scene.drag_to(QPoint(140, 230), QPoint(247, 230));
  save_widget_artifact("ui_free_transform_snap_resize_side", *scene.canvas);
  CHECK(scene.guide_drawn_at(QPoint(250, 150)));
  if (scene.match_x().has_value()) {
    CHECK(scene.match_x()->source_span == QRectF(40.0, 200.0, 210.0, 60.0));
  }
  scene.move(QPoint(230, 230));
  CHECK(scene.no_matches());
  CHECK(!scene.guide_drawn_at(QPoint(250, 150)));
  scene.move(QPoint(247, 230));
  scene.release(QPoint(247, 230));
  CHECK(scene.no_matches());
  CHECK(!scene.guide_drawn_at(QPoint(250, 150)));
  CHECK(scene.box_is(40.0, 200.0, 250.0, 260.0));
}

// A plain corner drag keeps the proportions, so the corner slides along its diagonal: that
// corner lands on the line it is near, and a side off every line shows no guide.
void ui_free_transform_snap_proportional_corner_lands_on_line() {
  TransformSnapScene scene;
  scene.begin();
  const QPoint corner(140, 260);
  // The corner follows to 242.6, 321.6: 7.4 px from the target's left edge.
  scene.drag_to(corner, QPoint(246, 316));
  save_widget_artifact("ui_free_transform_snap_resize_corner", *scene.canvas);
  CHECK(scene.box_is(40.0, 200.0, 250.0, 326.0));
  CHECK(match_is(scene.match_x(), Kind::Layer, 250.0));
  CHECK(!scene.match_y().has_value());
  CHECK(scene.guide_drawn_at(QPoint(250, 150)));
  // The pointer is 2 px from the target's edge, the corner (228.2, 312.9) is not.
  scene.move(QPoint(248, 280));
  CHECK(scene.no_matches());
  CHECK(!scene.guide_drawn_at(QPoint(250, 150)));
  const auto loose = scene.box();
  CHECK(std::abs(loose.width() / loose.height() - (100.0 / 60.0)) < 1e-6);
  CHECK(std::abs(loose.right() - 228.235) < 0.01);

  // Alt scales about the center: the corner's y is nearest a line, the canvas bottom.
  scene.move(QPoint(206, 297), Qt::AltModifier);
  CHECK(scene.box_is(90.0 - 350.0 / 3.0, 160.0, 90.0 + 350.0 / 3.0, 300.0));
  CHECK(!scene.match_x().has_value());
  CHECK(match_is(scene.match_y(), Kind::Document, 300.0));
  scene.release(QPoint(206, 297), Qt::AltModifier);
  CHECK(scene.no_matches());
}

// A canvas with an odd width has its center on a half pixel: a freely resized side lands on
// the whole pixel beside it and still shows the guide it was pulled to.
void ui_free_transform_snap_resize_shows_half_pixel_center() {
  TransformSnapScene scene(patchy::Rect{40, 200, 100, 60}, 421);
  scene.begin();
  scene.drag_to(QPoint(140, 230), QPoint(207, 230));
  CHECK(scene.box_is(40.0, 200.0, 211.0, 260.0));
  CHECK(match_is(scene.match_x(), Kind::Document, 210.5));
  scene.release(QPoint(207, 230));
  CHECK(scene.no_matches());
}

void ui_free_transform_snap_follows_view_settings() {
  using patchy::ui::ViewExtra;
  TransformSnapScene scene;
  scene.begin();
  const auto left_drag = kInside + QPoint(-36, 3);
  const auto layer_drag = kInside + QPoint(197, -60);
  const auto run = [&scene](QPoint from, QPoint to) {
    scene.drag_to(from, to);
    const auto rect = scene.box();
    const bool matched = !scene.no_matches();
    send_key(*scene.canvas, Qt::Key_Escape);
    QApplication::processEvents();
    scene.release(to);
    scene.begin();
    return std::pair<QRectF, bool>{rect, matched};
  };
  // View > Snap off: the box and the side go where the pointer puts them.
  scene.canvas->set_snap_enabled(false);
  auto result = run(kInside, left_drag);
  CHECK(std::abs(result.first.left() - 4.0) < 1e-6 && !result.second);
  result = run(QPoint(140, 230), QPoint(247, 230));
  CHECK(std::abs(result.first.right() - 247.0) < 1.01 && std::abs(result.first.right() - 250.0) > 1.0);
  CHECK(!result.second);
  scene.canvas->set_snap_enabled(true);
  // Snap To > Document Bounds off.
  scene.canvas->set_snap_to_document(false);
  result = run(kInside, left_drag);
  CHECK(std::abs(result.first.left() - 4.0) < 1e-6 && !result.second);
  scene.canvas->set_snap_to_document(true);
  // Snap To > Layers off.
  scene.canvas->set_snap_to_layers(false);
  result = run(kInside, layer_drag);
  CHECK(std::abs(result.first.left() - 237.0) < 1e-6 && !result.second);
  scene.canvas->set_snap_to_layers(true);
  // Show > Smart Guides off: the box still snaps, nothing is drawn.
  const auto covered = scene.canvas->extras_covered();
  scene.canvas->set_extras_covered(covered | patchy::ui::view_extra_bit(ViewExtra::SmartGuides));
  scene.canvas->set_extras_visible(false);
  scene.drag_to(kInside, layer_drag);
  CHECK(match_is(scene.match_x(), Kind::Layer, 290.0));
  CHECK(!scene.guide_drawn_at(QPoint(290, 120)));
  scene.canvas->set_extras_visible(true);
  scene.canvas->set_extras_covered(covered);
  QApplication::processEvents();
  CHECK(scene.guide_drawn_at(QPoint(290, 120)));
  scene.release(layer_drag);
}

void ui_free_transform_snap_guides_clear_at_every_end() {
  const auto end = kInside + QPoint(197, -60);
  const QPoint on_guide(290, 120);
  {
    // Losing the keyboard mid-drag ends the drag, not the session.
    TransformSnapScene scene;
    scene.begin();
    scene.drag_to(kInside, end);
    CHECK(scene.guide_drawn_at(on_guide));
    QFocusEvent focus_out(QEvent::FocusOut);
    QApplication::sendEvent(scene.canvas, &focus_out);
    QApplication::processEvents();
    CHECK(scene.no_matches());
    CHECK(!scene.guide_drawn_at(on_guide));
    CHECK(scene.canvas->free_transform_active());
    scene.release(end);
  }
  {
    // A tool switch commits the session.
    TransformSnapScene scene;
    scene.begin();
    scene.drag_to(kInside, end);
    require_action_by_text(scene.window, QStringLiteral("Brush"))->trigger();
    QApplication::processEvents();
    CHECK(scene.no_matches());
    CHECK(!scene.guide_drawn_at(on_guide));
    CHECK(!scene.canvas->free_transform_active());
    scene.release(end);
  }
  {
    // Undo mid-drag, and Ctrl turning a resize into a distort.
    TransformSnapScene scene;
    scene.begin();
    scene.drag_to(kInside, end);
    CHECK(match_is(scene.match_x(), Kind::Layer, 290.0));
    Access::undo(scene.window);
    QApplication::processEvents();
    CHECK(scene.canvas->free_transform_active() || scene.no_matches());
    scene.release(end);
    CHECK(scene.no_matches());
    send_key(*scene.canvas, Qt::Key_Escape);
    QApplication::processEvents();

    scene.begin();
    scene.drag_to(QPoint(140, 230), QPoint(247, 230));
    CHECK(match_is(scene.match_x(), Kind::Layer, 250.0));
    scene.move(QPoint(247, 230), Qt::ControlModifier);
    CHECK(scene.no_matches());
    CHECK(!scene.guide_drawn_at(QPoint(250, 150)));
    scene.move(QPoint(247, 230));
    CHECK(match_is(scene.match_x(), Kind::Layer, 250.0));
    scene.release(QPoint(247, 230));
    CHECK(scene.no_matches());
  }
}

// A turned box moves by its bounding rect; its resize keeps the pointer snap and shows a
// guide only where the grabbed corner or side middle really lies on the line.
void ui_free_transform_snap_rotated_box() {
  TransformSnapScene scene;
  scene.begin();
  CHECK(scene.canvas->set_transform_controls_state(QPointF(90.0, 230.0), 100.0, 100.0, 30.0));
  const auto turned = scene.box();
  CHECK(std::abs(turned.left() - 31.699) < 0.01 && std::abs(turned.top() - 179.019) < 0.01);
  // 28 px left puts the lowest x at 3.7: it lands on the canvas edge exactly.
  scene.drag_to(QPoint(95, 235), QPoint(67, 235));
  save_widget_artifact("ui_free_transform_snap_rotated", *scene.canvas);
  CHECK(std::abs(scene.box().left()) < 1e-6);
  CHECK(std::abs(scene.box().top() - turned.top()) < 1e-6);
  CHECK(match_is(scene.match_x(), Kind::Document, 0.0));
  CHECK(!scene.match_y().has_value());
  scene.release(QPoint(67, 235));
  CHECK(scene.no_matches());

  // Shift on a corner: the grabbed corner itself lands on the target's left edge.
  const auto corner = scene.canvas->free_transform_quad()[2].toPoint();
  const QPoint near_edge(247, corner.y() - 5);
  scene.drag_to(corner, near_edge, Qt::ShiftModifier);
  CHECK(std::abs(scene.canvas->free_transform_quad()[2].x() - 250.0) < 1e-6);
  CHECK(match_is(scene.match_x(), Kind::Layer, 250.0));
  // Proportional, the corner slides off the line again: no guide.
  scene.move(near_edge);
  CHECK(std::abs(scene.canvas->free_transform_quad()[2].x() - 250.0) > 0.5);
  CHECK(!scene.match_x().has_value());
  scene.release(near_edge);
  send_key(*scene.canvas, Qt::Key_Escape);
  QApplication::processEvents();

  // A quarter turn: the layer's right side is the box's bottom, and lands on the canvas bottom.
  scene.begin();
  CHECK(scene.canvas->set_transform_controls_state(QPointF(90.0, 230.0), 100.0, 100.0, 90.0));
  CHECK(scene.box_is(60.0, 180.0, 120.0, 280.0));
  scene.drag_to(QPoint(90, 280), QPoint(90, 296));
  CHECK(scene.box_is(60.0, 180.0, 120.0, 300.0));
  CHECK(match_is(scene.match_y(), Kind::Document, 300.0));
  CHECK(!scene.match_x().has_value());
  scene.release(QPoint(90, 296));
}

// A picture to show in the smart object shots: a disc and a bar on a transparent ground,
// opaque at all four corners' edges so the box is the picture's own rect.
patchy::Layer badge_layer(patchy::Document& document, const char* name, patchy::Rect bounds, QColor color) {
  QImage image(bounds.width, bounds.height, QImage::Format_RGBA8888);
  image.fill(Qt::transparent);
  {
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(0.0, 0.0, bounds.width, bounds.height), 10.0, 10.0);
    painter.setBrush(QColor(255, 255, 255, 230));
    const auto inset = bounds.height * 0.2;
    painter.drawEllipse(QRectF(inset, inset, bounds.height - 2.0 * inset, bounds.height - 2.0 * inset));
    const auto bar_left = bounds.height * 1.0;
    painter.drawRect(QRectF(bar_left, bounds.height * 0.3, bounds.width - bar_left - inset, bounds.height * 0.14));
    painter.drawRect(QRectF(bar_left, bounds.height * 0.56, (bounds.width - bar_left - inset) * 0.7, bounds.height * 0.14));
  }
  auto pixels = solid_pixels(bounds.width, bounds.height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  for (int y = 0; y < bounds.height; ++y) {
    std::copy_n(image.constScanLine(y), static_cast<std::size_t>(bounds.width) * 4U, pixels.pixel(0, y));
  }
  patchy::Layer layer(document.allocate_layer_id(), name, std::move(pixels));
  layer.set_bounds(bounds);
  return layer;
}

// Two smart objects on a 640x440 canvas: "Logo" at 60,50 280x90 and the active "Placed logo"
// at 330,270 240x80.
struct SmartObjectSnapScene {
  static TransformSnapScene* make() {
    patchy::Document document(640, 440, patchy::PixelFormat::rgba8());
    document.add_layer(solid_layer(document, "Paper", patchy::Rect{0, 0, 640, 440}, QColor(238, 240, 244)));
    document.add_layer(badge_layer(document, "Logo", patchy::Rect{60, 50, 280, 90}, QColor(34, 110, 200)));
    auto mover = badge_layer(document, "Placed logo", patchy::Rect{330, 270, 240, 80}, QColor(200, 80, 50));
    const auto id = mover.id();
    document.add_layer(std::move(mover));
    return new TransformSnapScene(std::move(document), {id});
  }

  SmartObjectSnapScene() : owned(make()), scene(*owned) {
    require_action(scene.window, "layerConvertSmartObjectAction")->trigger();
    QApplication::processEvents();
    const auto active = std::as_const(Access::document(scene.window)).active_layer_id();
    CHECK(active.has_value());
    scene.movers = {active.value_or(scene.movers.front())};
    CHECK(is_smart());
    scene.begin();
    const auto start = scene.box();
    CHECK(std::abs(start.center().x() - 450.0) < 0.01 && std::abs(start.center().y() - 310.0) < 0.01);
  }

  [[nodiscard]] bool is_smart() const {
    const auto* layer = std::as_const(Access::document(scene.window)).find_layer(scene.movers.front());
    return layer != nullptr && patchy::layer_is_smart_object(*layer);
  }

  std::unique_ptr<TransformSnapScene> owned;
  TransformSnapScene& scene;
};

// Moved by a corner region of the box to 4 px off the canvas center on both axes.
void ui_free_transform_snap_smart_object_move() {
  SmartObjectSnapScene smart;
  auto& scene = smart.scene;
  const QPoint grab(540, 335);
  const auto to_center = grab + QPoint(-126, -86);
  scene.drag_to(grab, to_center);
  save_widget_artifact("ui_free_transform_snap_smart_object_move", *scene.canvas);
  CHECK(std::abs(scene.box().center().x() - 320.0) < 0.01 && std::abs(scene.box().center().y() - 220.0) < 0.01);
  // The Paper layer fills the canvas and shares its center.
  CHECK(match_is(scene.match_x(), Kind::Layer, 320.0));
  CHECK(match_is(scene.match_y(), Kind::Layer, 220.0));
  CHECK(scene.guide_drawn_at(QPoint(320, 400)));
  CHECK(scene.guide_drawn_at(QPoint(600, 220), false));
  scene.release(to_center);
  CHECK(scene.no_matches());
  send_key(*scene.canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(smart.is_smart());
}

// Resized by its bottom left corner, proportions kept: the left side lands on the other
// logo's left edge (the drag in the report's video).
void ui_free_transform_snap_smart_object_resize() {
  SmartObjectSnapScene smart;
  auto& scene = smart.scene;
  const auto corner = scene.box().bottomLeft().toPoint();
  const QPoint pulled(64, 425);
  scene.drag_to(corner, pulled);
  save_widget_artifact("ui_free_transform_snap_smart_object_resize", *scene.canvas);
  CHECK(std::abs(scene.box().left() - 60.0) < 1e-6);
  CHECK(match_is(scene.match_x(), Kind::Layer, 60.0));
  scene.release(pulled);
  CHECK(scene.no_matches());
  send_key(*scene.canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(smart.is_smart());
}

// A shape layer and a type layer, whose session box is the text's frame.
void ui_free_transform_snap_shape_and_text_layers() {
  {
    patchy::Document document(420, 300, patchy::PixelFormat::rgba8());
    document.add_layer(solid_layer(document, "Target", patchy::Rect{250, 40, 80, 60}, QColor(40, 180, 90)));
    patchy::Layer shape(document.allocate_layer_id(), "Shape", patchy::PixelBuffer());
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = 40;
    params.top = 200;
    params.right = 140;
    params.bottom = 260;
    patchy::populate_live_shape_box_corners(params);
    patchy::VectorShapeContent content;
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination.push_back(params);
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{60, 130, 230};
    shape.set_vector_shape(std::move(content));
    shape.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::update_vector_shape_raster(shape, patchy::Rect::from_size(420, 300), nullptr);
    const auto id = shape.id();
    document.add_layer(std::move(shape));
    TransformSnapScene scene(std::move(document), {id});
    scene.begin();
    CHECK(scene.box_is(40.0, 200.0, 140.0, 260.0));
    scene.drag_to(kInside, kInside + QPoint(197, -60));
    CHECK(scene.box_is(240.0, 140.0, 340.0, 200.0));
    CHECK(match_is(scene.match_x(), Kind::Layer, 290.0));
    scene.release(kInside + QPoint(197, -60));
    send_key(*scene.canvas, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(rect_equals(scene.layer_bounds(), 240, 140, 100, 60));
  }
  TransformSnapScene scene;
  scene.canvas->set_snap_to_layers(false);  // the canvas center is the one line in reach
  require_action_by_text(scene.window, QStringLiteral("Type"))->trigger();
  drag(*scene.canvas, scene.widget(QPoint(30, 110)), scene.widget(QPoint(170, 170)));
  QApplication::processEvents();
  auto* editor = scene.canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->setPlainText(QStringLiteral("Snap"));
  QApplication::processEvents();
  require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
  process_events_for(120);
  const auto active = std::as_const(Access::document(scene.window)).active_layer_id();
  CHECK(active.has_value() && active != std::optional<patchy::LayerId>(scene.movers.front()));
  scene.begin();
  const auto start = scene.box();
  const auto press = start.topLeft().toPoint() + QPoint(30, 20);
  const auto end = press + QPoint(static_cast<int>(std::lround(214.0 - start.center().x())), 0);
  scene.drag_to(press, end);
  CHECK(std::abs(scene.box().center().x() - 210.0) <= 0.5);
  CHECK(scene.box().size() == start.size());
  CHECK(match_is(scene.match_x(), Kind::Document, 210.0));
  scene.release(end);
  CHECK(scene.no_matches());
}

// Several layers, and a folder, move as one box: its edges and center snap.
void ui_free_transform_snap_multi_layer_and_folder() {
  for (const bool folder : {false, true}) {
    patchy::Document document(420, 300, patchy::PixelFormat::rgba8());
    document.add_layer(solid_layer(document, "Target", patchy::Rect{250, 40, 80, 60}, QColor(40, 180, 90)));
    auto first = solid_layer(document, "A", patchy::Rect{40, 200, 40, 60}, QColor(220, 40, 40));
    auto second = solid_layer(document, "B", patchy::Rect{100, 220, 40, 20}, QColor(40, 90, 220));
    const auto first_id = first.id();
    const auto second_id = second.id();
    std::vector<patchy::LayerId> selected{first_id, second_id};
    if (folder) {
      patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
      selected = {group.id()};
      group.add_child(std::move(first));
      group.add_child(std::move(second));
      document.add_layer(std::move(group));
    } else {
      document.add_layer(std::move(first));
      document.add_layer(std::move(second));
    }
    TransformSnapScene scene(std::move(document), selected);
    scene.begin();
    CHECK(scene.box_is(40.0, 200.0, 140.0, 260.0));
    const QPoint press(65, 245);
    const auto end = press + QPoint(117, -77);
    scene.drag_to(press, end);
    CHECK(scene.box_is(160.0, 120.0, 260.0, 180.0));
    CHECK(match_is(scene.match_x(), Kind::Document, 210.0));
    CHECK(match_is(scene.match_y(), Kind::Document, 150.0));
    CHECK(scene.guide_drawn_at(QPoint(210, 285)));
    scene.release(end);
    CHECK(scene.no_matches());
    send_key(*scene.canvas, Qt::Key_Return);
    QApplication::processEvents();
    scene.movers = {first_id, second_id};
    CHECK(rect_equals(scene.layer_bounds(0), 160, 120, 40, 60));
    CHECK(rect_equals(scene.layer_bounds(1), 220, 140, 40, 20));
  }
}

// Selected pixels: the selection moves with them, so its own start is no target, for a move
// or for a resize.
void ui_free_transform_snap_selected_pixels() {
  TransformSnapScene scene(patchy::Rect{20, 120, 200, 160});
  Canvas::SelectionSnapshot snapshot;
  snapshot.selection = QRegion(QRect(40, 200, 100, 60));
  snapshot.display_region = snapshot.selection;
  scene.canvas->apply_selection_snapshot(snapshot);
  QApplication::processEvents();
  scene.begin();
  CHECK(scene.box_is(40.0, 200.0, 140.0, 260.0));
  scene.press(kInside);
  scene.move(kInside + QPoint(30, 0));
  scene.move(kInside + QPoint(5, 4));
  CHECK(scene.box_is(45.0, 204.0, 145.0, 264.0));
  CHECK(scene.no_matches());
  scene.move(kInside + QPoint(117, -77));
  CHECK(scene.box_is(160.0, 120.0, 260.0, 180.0));
  CHECK(match_is(scene.match_x(), Kind::Document, 210.0));
  scene.release(kInside + QPoint(117, -77));
  send_key(*scene.canvas, Qt::Key_Escape);
  QApplication::processEvents();

  scene.begin();
  scene.drag_to(QPoint(140, 230), QPoint(145, 230));
  CHECK(std::abs(scene.box().right() - 140.0) > 3.0);
  CHECK(scene.no_matches());
  scene.release(QPoint(145, 230));
}

}  // namespace

std::vector<patchy::test::TestCase> free_transform_snap_tests() {
  return {
      {"ui_free_transform_snap_move_lands_box_left_on_canvas_left",
       ui_free_transform_snap_move_lands_box_left_on_canvas_left},
      {"ui_free_transform_snap_move_centers_box_on_canvas", ui_free_transform_snap_move_centers_box_on_canvas},
      {"ui_free_transform_snap_move_centers_box_on_another_layer",
       ui_free_transform_snap_move_centers_box_on_another_layer},
      {"ui_free_transform_snap_press_without_travel_leaves_box_alone",
       ui_free_transform_snap_press_without_travel_leaves_box_alone},
      {"ui_free_transform_snap_resize_handles_show_guides", ui_free_transform_snap_resize_handles_show_guides},
      {"ui_free_transform_snap_proportional_corner_lands_on_line",
       ui_free_transform_snap_proportional_corner_lands_on_line},
      {"ui_free_transform_snap_resize_shows_half_pixel_center",
       ui_free_transform_snap_resize_shows_half_pixel_center},
      {"ui_free_transform_snap_follows_view_settings", ui_free_transform_snap_follows_view_settings},
      {"ui_free_transform_snap_guides_clear_at_every_end", ui_free_transform_snap_guides_clear_at_every_end},
      {"ui_free_transform_snap_rotated_box", ui_free_transform_snap_rotated_box},
      {"ui_free_transform_snap_smart_object_move", ui_free_transform_snap_smart_object_move},
      {"ui_free_transform_snap_smart_object_resize", ui_free_transform_snap_smart_object_resize},
      {"ui_free_transform_snap_shape_and_text_layers", ui_free_transform_snap_shape_and_text_layers},
      {"ui_free_transform_snap_multi_layer_and_folder", ui_free_transform_snap_multi_layer_and_folder},
      {"ui_free_transform_snap_selected_pixels", ui_free_transform_snap_selected_pixels},
  };
}
