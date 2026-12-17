// The hover cursor names the gesture a press makes. Every check here hovers, reads the canvas's
// cursor, and where it matters presses at the same spot and looks at what moved. The cursor must
// agree on every route to it: a mouse move, a modifier key with the pointer still, and a refresh.
#include "core/layer_metadata.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/tool_cursors.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QRegularExpression>
#include <QSpontaneKeyEvent>
#include <QTransform>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;

// A 480x360 document at 100%: a position-locked white Background and an opaque "Box" layer at
// (100,90) 200x140, the active one.
struct Scene {
  patchy::ui::MainWindow window;
  CanvasWidget* canvas{nullptr};
  patchy::LayerId box{};

  Scene() {
    patchy::Document document(480, 360, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Background", solid_pixels(480, 360, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    patchy::set_layer_locks_position(document.layers().front(), true);
    patchy::Layer layer(document.allocate_layer_id(), "Box",
                        solid_pixels(200, 140, patchy::PixelFormat::rgba8(), QColor(230, 120, 40)));
    layer.set_bounds(patchy::Rect{100, 90, 200, 140});
    box = layer.id();
    document.add_layer(std::move(layer));
    window.add_document_session(std::move(document), QStringLiteral("Hover cursor"));
    show_window(window);
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    canvas->center_document_in_view();
    canvas->set_snap_enabled(false);
    canvas->set_show_transform_controls(false);
    canvas->set_auto_select_layer(true);
    canvas->setFocus();
    QApplication::processEvents();
  }

  [[nodiscard]] QPoint at(int x, int y) const { return canvas->widget_position_for_document_point(QPoint(x, y)); }

  void pick(const QString& action) {
    require_action(window, action.toUtf8().constData())->trigger();
    QApplication::processEvents();
  }

  void hover(QPoint widget_point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(*canvas, QEvent::MouseMove, widget_point, Qt::NoButton, Qt::NoButton, modifiers);
  }

  [[nodiscard]] Qt::CursorShape shape() const { return canvas->cursor().shape(); }

  // The canvas's cursor again by the route without a mouse move (focus, zoom, window activation).
  // That one reads the live keyboard, where offscreen keeps the keys a test sent: they are let
  // go of first, as cleanup_after_visual_test does.
  void refresh() {
    if (QApplication::keyboardModifiers() != Qt::NoModifier) {
      QWidget sink;
      QKeyEvent release(QEvent::KeyRelease, Qt::Key_unknown, Qt::NoModifier);
      QSpontaneKeyEvent::setSpontaneous(&release);
      QApplication::instance()->notify(&sink, &release);
    }
    canvas->refresh_tool_cursor();
  }

  // The view a tool's own drag may have panned, zoomed or turned.
  void reset_view() {
    canvas->set_view_rotation(0.0);
    canvas->set_zoom(1.0);
    canvas->center_document_in_view();
    QApplication::processEvents();
  }

  void select(QRect rect) {
    CanvasWidget::SelectionSnapshot snapshot;
    snapshot.selection = QRegion(rect);
    snapshot.display_region = QRegion(rect);
    canvas->apply_selection_snapshot(snapshot);
    QApplication::processEvents();
  }

  patchy::Document& document() { return MainWindowTestAccess::document(window); }

  void add_vertical_guide(int x) {
    document().guides().push_back(patchy::DocumentGuide{patchy::GuideOrientation::Vertical, x * 32});
    canvas->update();
    QApplication::processEvents();
  }
};

// Every tool of the palette, its flyout members included.
std::vector<QString> palette_tool_actions(patchy::ui::MainWindow& window) {
  static const QRegularExpression name(QStringLiteral("^tool(?!Cycle).*Action$"));
  std::vector<QString> names;
  for (const auto* action : window.findChildren<QAction*>()) {
    if (action->isCheckable() && name.match(action->objectName()).hasMatch() &&
        std::find(names.begin(), names.end(), action->objectName()) == names.end()) {
      names.push_back(action->objectName());
    }
  }
  return names;
}

bool is_move_pointer(const QCursor& cursor) {
  return cursor.shape() == Qt::BitmapCursor &&
         cursor.pixmap().toImage() == patchy::ui::move_pointer_cursor().pixmap().toImage();
}

// A capture for the review, saved only when PATCHY_TEST_CURSOR_SHOTS is set: the window with the
// canvas's cursor drawn in where the pointer is (a window grab shows no pointer).
void save_pointer_shot(Scene& scene, QPoint canvas_point, const QString& name) {
  if (!qEnvironmentVariableIsSet("PATCHY_TEST_CURSOR_SHOTS")) {
    return;
  }
  QApplication::processEvents();
  auto image = scene.window.grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
  image.setDevicePixelRatio(1.0);
  const QPointF tip(scene.canvas->mapTo(&scene.window, canvas_point));
  QPainterPath ink;
  if (scene.shape() == Qt::SizeAllCursor) {
    for (int turn = 0; turn < 4; ++turn) {
      QTransform spin;
      spin.rotate(90.0 * turn);
      QPainterPath arm;
      arm.moveTo(0, 0);
      arm.lineTo(0, -10);
      arm.moveTo(-3.5, -6.5);
      arm.lineTo(0, -10);
      arm.lineTo(3.5, -6.5);
      ink.addPath(spin.map(arm));
    }
  } else if (scene.shape() == Qt::CrossCursor) {
    ink.moveTo(-10, 0);
    ink.lineTo(10, 0);
    ink.moveTo(0, -10);
    ink.lineTo(0, 10);
  }
  {
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.translate(tip);
    painter.setPen(QPen(Qt::white, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(ink);
    painter.setPen(QPen(QColor(15, 15, 15), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(ink);
  }
  QDir().mkpath(QStringLiteral("test-artifacts/ui_tool_hover_cursor"));
  const QRect around = QRect(tip.toPoint() - QPoint(330, 250), QSize(660, 500)).intersected(image.rect());
  image.copy(around).save(QStringLiteral("test-artifacts/ui_tool_hover_cursor/%1.png").arg(name));
}

// Picking Crop frames the whole canvas, and a press inside that frame draws a new box: the
// pointer there is the crosshair, never the four-way arrow of a box that moves.
void ui_crop_hover_cursor_matches_press() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  SettingsValueRestorer ratio_w(QStringLiteral("tools/cropRatioWidth"));
  SettingsValueRestorer ratio_h(QStringLiteral("tools/cropRatioHeight"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick(QStringLiteral("toolCropAction"));
  canvas.set_crop_ratio(0.0, 0.0);
  const auto inside = scene.at(240, 180);
  const auto expect_at = [&](QPoint point, Qt::CursorShape expected) {
    scene.hover(point);
    CHECK(scene.shape() == expected);
    scene.refresh();
    CHECK(scene.shape() == expected);
  };

  // The untouched frame: crosshair inside, the resize arrows on its edges and corners, the
  // rotate hint off the canvas.
  CHECK(canvas.crop_session_rect() == QRect(0, 0, 480, 360));
  scene.hover(inside);
  save_pointer_shot(scene, inside, QStringLiteral("crop_untouched_frame"));
  expect_at(inside, Qt::CrossCursor);
  expect_at(scene.at(0, 180), Qt::SizeHorCursor);
  expect_at(scene.at(480, 180), Qt::SizeHorCursor);
  expect_at(scene.at(240, 0), Qt::SizeVerCursor);
  expect_at(scene.at(480, 360), Qt::SizeFDiagCursor);
  expect_at(scene.at(-40, 180), Qt::BitmapCursor);

  // Ctrl (one Straighten line) is the cross everywhere, and lets go of it with the key.
  scene.hover(scene.at(0, 180));
  send_key_press(canvas, Qt::Key_Control);
  CHECK(scene.shape() == Qt::CrossCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  CHECK(scene.shape() == Qt::SizeHorCursor);

  // The press does draw, and keeps the crosshair while it does, off the canvas too.
  scene.hover(scene.at(120, 80));
  send_mouse(canvas, QEvent::MouseButtonPress, scene.at(120, 80), Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, scene.at(360, 280), Qt::NoButton, Qt::LeftButton);
  CHECK(scene.shape() == Qt::CrossCursor);
  send_mouse(canvas, QEvent::MouseButtonRelease, scene.at(360, 280), Qt::LeftButton, Qt::NoButton);
  const auto box = canvas.crop_session_rect();
  CHECK(box.has_value() && box->topLeft() == QPoint(120, 80) && box->width() < 300);

  // A box of the user's own moves from the inside.
  scene.hover(inside);
  save_pointer_shot(scene, inside, QStringLiteral("crop_own_box"));
  expect_at(inside, Qt::SizeAllCursor);
  expect_at(scene.at(120, 180), Qt::SizeHorCursor);
  expect_at(scene.at(60, 180), Qt::BitmapCursor);  // on the canvas, off the box: a drag rotates
  drag(canvas, inside, inside + QPoint(20, 10));
  CHECK(canvas.crop_session_rect() == box->translated(20, 10));

  // Esc puts the frame back, an arrow key makes it a box: the pointer follows without moving.
  scene.hover(inside);
  send_key(canvas, Qt::Key_Escape);
  CHECK(canvas.crop_session_rect() == QRect(0, 0, 480, 360));
  CHECK(scene.shape() == Qt::CrossCursor);
  send_key(canvas, Qt::Key_Right);
  CHECK(canvas.crop_session_rect() == QRect(1, 0, 480, 360));
  CHECK(scene.shape() == Qt::SizeAllCursor);
  send_key(canvas, Qt::Key_Escape);

  // A ratio fits the frame inside the canvas: beside it a press draws as well.
  canvas.set_crop_ratio(1.0, 1.0);
  CHECK(canvas.crop_session_rect() == QRect(60, 0, 360, 360));
  expect_at(inside, Qt::CrossCursor);
  expect_at(scene.at(20, 180), Qt::CrossCursor);
  canvas.set_crop_ratio(0.0, 0.0);

  // Move Image Under Crop Box: the hand where a drag slides the image, which the untouched
  // frame does not do either.
  auto options = canvas.crop_overlay_options();
  const auto saved_options = options;
  options.move_image = true;
  canvas.set_crop_overlay_options(options);
  expect_at(inside, Qt::CrossCursor);
  drag(canvas, scene.at(120, 80), scene.at(360, 280));
  const auto own = canvas.crop_session_rect();
  CHECK(own.has_value());
  expect_at(scene.at(own->center().x(), own->center().y()), Qt::OpenHandCursor);
  canvas.set_crop_overlay_options(saved_options);

  // A selection becomes the box when the tool is picked: that box moves.
  scene.pick(QStringLiteral("toolMarqueeAction"));
  scene.select(QRect(100, 80, 200, 160));
  scene.pick(QStringLiteral("toolCropAction"));
  CHECK(canvas.crop_session_rect() == QRect(100, 80, 200, 160));
  expect_at(scene.at(200, 160), Qt::SizeAllCursor);
}

// Every tool of the palette at rest over a layer: the four-way arrow shows exactly where a drag
// moves something.
void ui_tool_hover_four_way_cursor_only_where_a_press_moves() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  const auto tools = palette_tool_actions(scene.window);
  CHECK(tools.size() >= 45U);
  int four_way = 0;
  bool crop_seen = false;
  for (const auto& tool : tools) {
    scene.pick(tool);
    crop_seen = crop_seen || canvas.tool() == CanvasTool::Crop;
    for (const auto point : {QPoint(200, 160), QPoint(40, 40), QPoint(-20, 160)}) {
      const auto at = scene.at(point.x(), point.y());
      scene.hover(at + QPoint(1, 1));
      scene.hover(at);
      if (scene.shape() != Qt::SizeAllCursor) {
        continue;
      }
      ++four_way;
      const auto bounds = std::as_const(scene.document()).find_layer(scene.box)->bounds();
      const auto depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
      drag(canvas, at, at + QPoint(30, 20));
      QApplication::processEvents();
      const auto moved = std::as_const(scene.document()).find_layer(scene.box)->bounds();
      if (moved.x != bounds.x + 30 || moved.y != bounds.y + 20) {
        std::printf("[INFO] %s shows the four-way arrow at %d,%d, where a drag moves nothing\n",
                    qPrintable(tool), point.x(), point.y());
      }
      CHECK(moved.x == bounds.x + 30 && moved.y == bounds.y + 20);
      while (MainWindowTestAccess::active_session_undo_depth(scene.window) > depth) {
        MainWindowTestAccess::undo(scene.window);
      }
      QApplication::processEvents();
    }
  }
  CHECK(crop_seen);
  CHECK(four_way >= 1);  // the Move tool over the layer
}

// The tools whose plain press inside a selection drags it: the four-way arrow comes and goes with
// the modifier keys, the selection itself and the zoom, the pointer still.
void ui_selection_hover_cursor_follows_keys_and_selection_changes() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  const QRect selection(60, 60, 160, 140);
  for (const auto* tool : {"toolMarqueeAction", "toolEllipticalMarqueeAction", "toolLassoAction",
                           "toolPolygonalLassoAction", "toolMagneticLassoAction", "toolMagicWandAction",
                           "toolPatchAction", "toolContentAwareMoveAction"}) {
    scene.reset_view();
    const auto inside = scene.at(140, 130);
    scene.pick(QString::fromLatin1(tool));
    scene.select(selection);
    scene.hover(inside);
    CHECK(scene.shape() == Qt::SizeAllCursor);
    scene.refresh();
    CHECK(scene.shape() == Qt::SizeAllCursor);
    for (const auto& [key, bit] : {std::pair{Qt::Key_Shift, Qt::ShiftModifier}, std::pair{Qt::Key_Alt, Qt::AltModifier}}) {
      // Shift and Alt change the selection's shape instead.
      send_key_press(canvas, key);
      CHECK(scene.shape() == Qt::BitmapCursor);
      scene.hover(inside, bit);
      CHECK(scene.shape() == Qt::BitmapCursor);
      send_key_release(canvas, key, bit);
      CHECK(scene.shape() == Qt::SizeAllCursor);
    }
    scene.refresh();
    canvas.clear_selection();
    CHECK(scene.shape() == Qt::BitmapCursor);
    canvas.select_all();
    CHECK(scene.shape() == Qt::SizeAllCursor);
    scene.select(selection);
    canvas.zoom_at_widget_point(QPointF(inside), 1.25);
    CHECK(scene.shape() == Qt::SizeAllCursor);
  }
  scene.reset_view();
  const auto inside = scene.at(140, 130);

  // Patch refuses a locked layer, so its cursor promises no drag there.
  scene.pick(QStringLiteral("toolPatchAction"));
  scene.select(selection);
  patchy::set_layer_lock_flags(*scene.document().find_layer(scene.box), patchy::kLayerLockAll);
  scene.hover(inside);
  CHECK(scene.shape() == Qt::ForbiddenCursor);
  patchy::set_layer_lock_flags(*scene.document().find_layer(scene.box), patchy::kLayerLockNone);

  // The tools that start a new selection inside an old one never show it.
  for (const auto* tool : {"toolQuickSelectAction", "toolObjectSelectionAction", "toolSelectionBrushAction"}) {
    scene.pick(QString::fromLatin1(tool));
    scene.select(selection);
    scene.hover(inside);
    CHECK(scene.shape() != Qt::SizeAllCursor);
  }
}

// Ctrl makes the Move tool's press a layer selection, and Quick Mask and a channel view refuse
// the press: the arrow with the move badge says no drag starts there.
void ui_move_hover_cursor_yields_to_ctrl_and_refused_targets() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick(QStringLiteral("toolMoveAction"));
  const auto over_box = scene.at(200, 160);
  scene.hover(over_box);
  CHECK(scene.shape() == Qt::SizeAllCursor);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(is_move_pointer(canvas.cursor()));
  scene.hover(over_box + QPoint(2, 1), Qt::ControlModifier);
  CHECK(is_move_pointer(canvas.cursor()));
  const auto bounds = std::as_const(scene.document()).find_layer(scene.box)->bounds();
  drag(canvas, over_box, over_box + QPoint(30, 20), Qt::ControlModifier);
  CHECK(std::as_const(scene.document()).find_layer(scene.box)->bounds() == bounds);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  scene.hover(over_box);
  CHECK(scene.shape() == Qt::SizeAllCursor);

  // Ctrl during a move only skips snapping: the arrow stays.
  send_mouse(canvas, QEvent::MouseButtonPress, over_box, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, over_box + QPoint(30, 20), Qt::NoButton, Qt::LeftButton);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(scene.shape() == Qt::SizeAllCursor);
  send_mouse(canvas, QEvent::MouseMove, over_box + QPoint(40, 20), Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
  CHECK(scene.shape() == Qt::SizeAllCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, over_box + QPoint(40, 20), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // Inside a selection the press moves the selected pixels, but not of a position-locked layer.
  scene.select(QRect(150, 120, 100, 80));
  scene.hover(over_box);
  CHECK(scene.shape() == Qt::SizeAllCursor);
  patchy::set_layer_locks_position(*scene.document().find_layer(scene.box), true);
  scene.hover(over_box);
  CHECK(is_move_pointer(canvas.cursor()));
  patchy::set_layer_locks_position(*scene.document().find_layer(scene.box), false);
  canvas.clear_selection();

  const auto expect_refused = [&] {
    scene.hover(over_box);
    CHECK(is_move_pointer(canvas.cursor()));
    const auto before = std::as_const(scene.document()).find_layer(scene.box)->bounds();
    drag(canvas, over_box, over_box + QPoint(30, 20));
    CHECK(std::as_const(scene.document()).find_layer(scene.box)->bounds() == before);
  };
  canvas.set_component_channel_preview(CanvasWidget::LayerEditTarget::ComponentRed);
  expect_refused();
  // A selection tool's temporary Move is refused there too.
  scene.pick(QStringLiteral("toolMarqueeAction"));
  scene.hover(over_box);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(scene.shape() != Qt::SizeAllCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  canvas.set_layer_edit_target(CanvasWidget::LayerEditTarget::Content);
  scene.pick(QStringLiteral("toolMoveAction"));
  canvas.set_quick_mask_active(true);
  expect_refused();
  // So is a painting tool's, for a tool Quick Mask refuses; the Brush paints there and moves.
  scene.pick(QStringLiteral("toolSmudgeAction"));
  scene.hover(over_box);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(scene.shape() != Qt::SizeAllCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  scene.pick(QStringLiteral("toolBrushAction"));
  scene.hover(over_box);
  send_key_press(canvas, Qt::Key_Control);
  CHECK(scene.shape() == Qt::SizeAllCursor);
  send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
  canvas.set_quick_mask_active(false);
}

// Over a ruler guide with Ctrl held, every tool: the split cursor shows exactly where the press
// takes the guide, on the key and on the move. A locked guide is only selected: the arrow.
void ui_guide_hover_cursor_matches_press_in_every_tool() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  Scene scene;
  auto& canvas = *scene.canvas;
  constexpr int kGuideX = 150;
  scene.add_vertical_guide(kGuideX);
  int grabs = 0;
  int kept = 0;
  for (const auto& tool : palette_tool_actions(scene.window)) {
    scene.reset_view();
    const auto on_guide = scene.at(kGuideX, 160);
    scene.pick(tool);
    scene.hover(on_guide);
    send_key_press(canvas, Qt::Key_Control);
    const bool on_key = scene.shape() == Qt::SplitHCursor;
    scene.hover(on_guide + QPoint(1, 1), Qt::ControlModifier);
    const bool on_move = scene.shape() == Qt::SplitHCursor;
    const auto depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
    drag(canvas, on_guide, on_guide + QPoint(25, 0), Qt::ControlModifier);
    QApplication::processEvents();
    const auto& guides = std::as_const(scene.document()).guides();
    CHECK(guides.size() == 1U);
    const bool taken = guides.front().position_32 != kGuideX * 32;
    send_key_release(canvas, Qt::Key_Control, Qt::ControlModifier);
    if (on_key != taken || on_move != taken) {
      std::printf("[INFO] %s: the press %s the guide, the split cursor shows %s on the key, %s on the move\n",
                  qPrintable(tool), taken ? "takes" : "leaves", on_key ? "yes" : "no", on_move ? "yes" : "no");
    }
    CHECK(on_key == taken);
    CHECK(on_move == taken);
    taken ? ++grabs : ++kept;
    canvas.cancel_free_transform();
    while (MainWindowTestAccess::active_session_undo_depth(scene.window) > depth) {
      MainWindowTestAccess::undo(scene.window);
    }
    scene.document().guides() = {patchy::DocumentGuide{patchy::GuideOrientation::Vertical, kGuideX * 32}};
    QApplication::processEvents();
  }
  std::printf("[INFO] %d tools take the guide, %d keep the press\n", grabs, kept);
  CHECK(grabs > 25);
  CHECK(kept > 8);

  scene.reset_view();
  const auto on_guide = scene.at(kGuideX, 160);
  canvas.set_guides_locked(true);
  scene.pick(QStringLiteral("toolMoveAction"));
  scene.hover(on_guide);
  CHECK(scene.shape() == Qt::ArrowCursor);
  const auto bounds = std::as_const(scene.document()).find_layer(scene.box)->bounds();
  drag(canvas, on_guide, on_guide + QPoint(25, 0));
  CHECK(std::as_const(scene.document()).find_layer(scene.box)->bounds() == bounds);
  canvas.set_guides_locked(false);
}

// A gradient handle under the Gradient tool: Alt (the color pick) and Ctrl are the tool's, and
// the handle's cursor returns with the key, the pointer still.
void ui_gradient_handle_hover_cursor_follows_modifier_keys() {
  SettingsValueRestorer active_tool(QStringLiteral("tools/activeTool"));
  SettingsValueRestorer gradient_mode(QStringLiteral("tools/gradientMode"));
  SettingsValueRestorer gradient_method(QStringLiteral("tools/gradientMethod"));
  Scene scene;
  auto& canvas = *scene.canvas;
  scene.pick(QStringLiteral("toolGradientAction"));
  auto* mode = scene.window.findChild<QComboBox*>(QStringLiteral("gradientModeCombo"));
  CHECK(mode != nullptr);
  mode->setCurrentIndex(1);
  QApplication::processEvents();
  drag(canvas, scene.at(100, 150), scene.at(300, 150));
  QApplication::processEvents();
  using Kind = CanvasWidget::GradientHandlePartKind;
  const auto end = canvas.gradient_fill_handle_widget_position(CanvasWidget::GradientHandlePart{Kind::End, -1});
  CHECK(end.has_value());
  const auto at = end->toPoint();
  scene.hover(at);
  CHECK(scene.shape() == Qt::SizeAllCursor);
  for (const auto& [key, bit] :
       {std::pair{Qt::Key_Alt, Qt::AltModifier}, std::pair{Qt::Key_Control, Qt::ControlModifier}}) {
    send_key_press(canvas, key);
    CHECK(scene.shape() != Qt::SizeAllCursor);
    scene.hover(at, bit);
    CHECK(scene.shape() != Qt::SizeAllCursor);
    send_key_release(canvas, key, bit);
    CHECK(scene.shape() == Qt::SizeAllCursor);
  }
}

}  // namespace

std::vector<patchy::test::TestCase> tool_hover_cursor_tests() {
  return {
      {"ui_crop_hover_cursor_matches_press", ui_crop_hover_cursor_matches_press},
      {"ui_tool_hover_four_way_cursor_only_where_a_press_moves",
       ui_tool_hover_four_way_cursor_only_where_a_press_moves},
      {"ui_selection_hover_cursor_follows_keys_and_selection_changes",
       ui_selection_hover_cursor_follows_keys_and_selection_changes},
      {"ui_move_hover_cursor_yields_to_ctrl_and_refused_targets",
       ui_move_hover_cursor_yields_to_ctrl_and_refused_targets},
      {"ui_guide_hover_cursor_matches_press_in_every_tool", ui_guide_hover_cursor_matches_press_in_every_tool},
      {"ui_gradient_handle_hover_cursor_follows_modifier_keys",
       ui_gradient_handle_hover_cursor_follows_modifier_keys},
  };
}
