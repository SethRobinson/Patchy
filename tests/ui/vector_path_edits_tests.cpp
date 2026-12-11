// GitHub #555: point and segment commands (Break Path at Point, Join End Points, Merge into One
// Point, Delete Segment) from Layer > Shape and the path context menu, and the component commands:
// Edit > Cut/Copy/Paste of selected shapes, Color Selected Shapes, Move/Copy Selected Shapes to
// New Layer (docs/vector-path-edits.md, "Point and segment commands", "Component commands").
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"
#include "scripting_test_support.hpp"
#include "import_print_resolution_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "ui/options_flow_layout.hpp"
#include "core/vector_compound.hpp"
#include "core/vector_shape.hpp"
#include "psd/psd_document_io.hpp"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLayout>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <iostream>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

void shape_drag(patchy::ui::CanvasWidget& canvas, QPoint document_from, QPoint document_to) {
  drag(canvas, canvas.widget_position_for_document_point(document_from),
       canvas.widget_position_for_document_point(document_to));
  QApplication::processEvents();
}

void click(patchy::ui::CanvasWidget& canvas, QPoint document_point) {
  shape_drag(canvas, document_point, document_point);
}

patchy::LayerId make_rect_shape_layer(patchy::ui::MainWindow& window, patchy::ui::CanvasWidget& canvas, QPoint from,
                                      QPoint to) {
  canvas.set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  shape_drag(canvas, from, to);
  const auto active = patchy::ui::MainWindowTestAccess::document(window).active_layer_id();
  CHECK(active.has_value());
  return *active;
}

const patchy::VectorShapeContent& shape_of(patchy::Document& document, patchy::LayerId id) {
  const auto* layer = std::as_const(document).find_layer(id);
  CHECK(layer != nullptr && layer->vector_shape() != nullptr);
  return *layer->vector_shape();
}

patchy::PathSubpath square(double left, double top, double size, int group,
                           patchy::PathCombineOp op = patchy::PathCombineOp::Add) {
  patchy::PathSubpath subpath;
  subpath.shape_group = group;
  subpath.op = op;
  for (const auto& [x, y] : std::vector<std::pair<double, double>>{
           {left, top}, {left + size, top}, {left + size, top + size}, {left, top + size}}) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = y;
    subpath.anchors.push_back(anchor);
  }
  return subpath;
}

// Writes `path` into the target through the canvas's edit route (a shape layer re-renders).
void set_target_path(patchy::ui::CanvasWidget& canvas, patchy::VectorPath path) {
  std::vector<int> groups;
  for (const auto& subpath : path.subpaths) {
    groups.push_back(subpath.shape_group);
  }
  canvas.replace_path_edit_target(std::move(path), groups);
  QApplication::processEvents();
}

// The layer's rendered RGBA at a document point (all zero outside it).
std::array<int, 4> layer_rgba_at(patchy::Document& document, patchy::LayerId id, QPoint point) {
  const auto* layer = std::as_const(document).find_layer(id);
  CHECK(layer != nullptr);
  const auto bounds = layer->bounds();
  const int x = point.x() - bounds.x;
  const int y = point.y() - bounds.y;
  const auto& pixels = layer->pixels();
  if (x < 0 || y < 0 || x >= pixels.width() || y >= pixels.height() || pixels.format().channels < 4) {
    return {0, 0, 0, 0};
  }
  const auto* px = pixels.pixel(x, y);
  return {px[0], px[1], px[2], px[3]};
}

// Runs `act` on the canvas path menu once it opens (menu.exec blocks until it closes).
template <typename Act>
void with_path_menu_at(patchy::ui::CanvasWidget& canvas, QPoint document_point, Act act) {
  bool opened = false;
  QTimer::singleShot(0, [act, &opened] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("canvasPathContextMenu")) {
        continue;
      }
      opened = true;
      act(*menu);
      menu->close();
      return;
    }
  });
  const auto widget_point = canvas.widget_position_for_document_point(document_point);
  CHECK(canvas.show_path_context_menu(QPointF(widget_point), canvas.mapToGlobal(widget_point)));
  QApplication::processEvents();
  CHECK(opened);
}

QAction* menu_action(QMenu& menu, const char* object_name) {
  for (auto* action : menu.actions()) {
    if (action->objectName() == QLatin1String(object_name)) {
      return action;
    }
  }
  CHECK(false);
  return nullptr;
}

// A submenu of the path menu by its object name (canvasPathSelectedShapesMenu,
// canvasPathCombineShapesMenu: the shape commands sit one level down, GitHub #800).
QMenu& path_submenu(QMenu& menu, const char* object_name) {
  for (auto* action : menu.actions()) {
    if (action->menu() != nullptr && action->menu()->objectName() == QLatin1String(object_name)) {
      return *action->menu();
    }
  }
  CHECK(false);
  return menu;
}

std::size_t undo_depth(patchy::ui::MainWindow& window) {
  return patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
}

// A closed rectangle: Delete Segment opens it, Break Path at Point (menu) opens it at a corner,
// Join End Points closes it again, Merge into One Point (menu, over a segment) collapses an edge.
// Each is one undo step, and the open path survives a PSD round trip.
void ui_path_point_commands_edit_menus_and_undo() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 220));
  // An outline only, so the open edge shows.
  {
    auto content = shape_of(document, id);
    content.fill.kind = patchy::VectorFillKind::None;
    content.stroke.enabled = true;
    content.stroke.width = 8.0;
    content.stroke.alignment = patchy::VectorStrokeAlignment::Center;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{30, 90, 200};
    document.find_layer(id)->set_vector_shape(content);
    set_target_path(*canvas, content.path);
  }
  canvas->set_tool(patchy::ui::CanvasTool::DirectSelect);
  QApplication::processEvents();
  auto* break_action = require_action(window, "pathBreakAtPointAction");
  auto* join_action = require_action(window, "pathJoinEndPointsAction");
  auto* merge_action = require_action(window, "pathMergePointsAction");
  auto* delete_action = require_action(window, "pathDeleteSegmentAction");
  CHECK(!break_action->isEnabled() && !join_action->isEnabled() && !delete_action->isEnabled());

  // A Shift+click on a segment selects its two points (a plain click adds a point): the segment
  // commands apply, Join does not.
  {
    const auto top = canvas->widget_position_for_document_point(QPoint(200, 100));
    send_mouse(*canvas, QEvent::MouseButtonPress, top, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    send_mouse(*canvas, QEvent::MouseButtonRelease, top, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QApplication::processEvents();
  }
  CHECK(canvas->path_edit_selected_anchor_count() == 2);
  CHECK(delete_action->isEnabled() && merge_action->isEnabled() && break_action->isEnabled());
  CHECK(!join_action->isEnabled());
  save_widget_artifact("ui_i555_delete_segment_before", *canvas);
  auto undo_before = undo_depth(window);
  delete_action->trigger();
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths.size() == 1);
  CHECK(!shape_of(document, id).path.subpaths[0].closed);
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  CHECK(undo_depth(window) == undo_before + 1);
  // The top edge's stroke is gone; the left edge's stays.
  CHECK(layer_rgba_at(document, id, QPoint(200, 100))[3] == 0);
  CHECK(layer_rgba_at(document, id, QPoint(100, 160))[3] > 200);
  save_widget_artifact("ui_i555_delete_segment_after", *canvas);
  // PSD keeps the open path.
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  const patchy::Layer* reread_layer = nullptr;
  for (const auto& layer : reread.layers()) {
    if (patchy::layer_is_vector_shape(layer)) {
      reread_layer = &layer;
    }
  }
  CHECK(reread_layer != nullptr && reread_layer->vector_shape()->path.subpaths.size() == 1);
  CHECK(!reread_layer->vector_shape()->path.subpaths[0].closed);
  CHECK(reread_layer->vector_shape()->path.subpaths[0].anchors.size() == 4);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths[0].closed);

  // The menu lists the four commands; over a corner Break applies.
  with_path_menu_at(*canvas, QPoint(100, 100), [&](QMenu& menu) {
    CHECK(menu_action(menu, "pathMenuBreakAtPointAction")->isEnabled());
    CHECK(!menu_action(menu, "pathMenuJoinEndPointsAction")->isEnabled());
    CHECK(menu_action(menu, "pathMenuMergePointsAction") != nullptr);
    CHECK(menu_action(menu, "pathMenuDeleteSegmentAction") != nullptr);
    save_widget_artifact("ui_i555_path_menu", menu);
    menu_action(menu, "pathMenuBreakAtPointAction")->trigger();
  });
  const auto& opened = shape_of(document, id).path.subpaths[0];
  CHECK(!opened.closed && opened.anchors.size() == 5);
  // Both new end points are selected, so Join closes the path again (they coincide: one point).
  CHECK(canvas->path_edit_selected_anchor_count() == 2);
  CHECK(join_action->isEnabled());
  undo_before = undo_depth(window);
  join_action->trigger();
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths[0].closed);
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  CHECK(undo_depth(window) == undo_before + 1);

  // Merge over the right edge collapses it into one point at its middle.
  with_path_menu_at(*canvas, QPoint(300, 160), [&](QMenu& menu) {
    auto* merge = menu_action(menu, "pathMenuMergePointsAction");
    CHECK(merge->isEnabled());
    merge->trigger();
  });
  const auto& merged = shape_of(document, id).path.subpaths[0];
  CHECK(merged.closed && merged.anchors.size() == 3);
  CHECK(std::any_of(merged.anchors.begin(), merged.anchors.end(), [](const patchy::PathAnchor& anchor) {
    return std::abs(anchor.anchor_x - 300.0) < 0.5 && std::abs(anchor.anchor_y - 160.0) < 0.5;
  }));
}

// Two open lines: a marquee over their near ends, then Join connects them into one path.
void ui_path_join_end_points_connects_two_open_paths() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 220));
  patchy::VectorPath lines;
  for (const auto& [x0, x1, group] : std::vector<std::tuple<double, double, int>>{{100, 200, 0}, {220, 320, 1}}) {
    patchy::PathSubpath line;
    line.closed = false;
    line.shape_group = group;
    for (const double x : {x0, x1}) {
      patchy::PathAnchor anchor;
      anchor.anchor_x = anchor.in_x = anchor.out_x = x;
      anchor.anchor_y = anchor.in_y = anchor.out_y = 300.0;
      line.anchors.push_back(anchor);
    }
    lines.subpaths.push_back(line);
  }
  set_target_path(*canvas, lines);
  canvas->set_tool(patchy::ui::CanvasTool::DirectSelect);
  shape_drag(*canvas, QPoint(190, 280), QPoint(230, 320));
  CHECK(canvas->path_edit_selected_anchor_count() == 2);
  auto* join_action = require_action(window, "pathJoinEndPointsAction");
  CHECK(join_action->isEnabled());
  join_action->trigger();
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths.size() == 1);
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths.size() == 2);
  // Merge into One Point makes the two ends one point at (210, 300).
  shape_drag(*canvas, QPoint(190, 280), QPoint(230, 320));
  require_action(window, "pathMergePointsAction")->trigger();
  QApplication::processEvents();
  const auto& one = shape_of(document, id).path.subpaths;
  CHECK(one.size() == 1 && one[0].anchors.size() == 3);
  CHECK(std::abs(one[0].anchors[1].anchor_x - 210.0) < 1e-6);
}

// Path Select picks the donut's hole; Edit > Copy and Paste put it into another shape layer with
// its Subtract op; Edit > Cut takes it out again; Paste with no path target makes a new layer.
void ui_path_components_cut_copy_paste_round_trip() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto pixel_layer = *document.active_layer_id();
  const auto donut = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 300));
  patchy::VectorPath path;
  path.subpaths = {square(100, 100, 200, 0), square(150, 150, 100, 1, patchy::PathCombineOp::Subtract)};
  set_target_path(*canvas, path);
  const auto other = make_rect_shape_layer(window, *canvas, QPoint(400, 100), QPoint(600, 300));

  patchy::ui::MainWindowTestAccess::select_layers(window, {donut}, donut);
  QApplication::processEvents();
  canvas->set_tool(patchy::ui::CanvasTool::PathSelect);
  click(*canvas, QPoint(150, 200));  // the hole's left edge
  CHECK((canvas->path_edit_selected_groups() == std::vector<int>{1}));
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Copied 1 shape(s)"));
  CHECK(shape_of(document, donut).path.subpaths.size() == 2);  // a copy leaves the source

  patchy::ui::MainWindowTestAccess::select_layers(window, {other}, other);
  QApplication::processEvents();
  auto undo_before = undo_depth(window);
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  const auto& pasted = shape_of(document, other).path.subpaths;
  CHECK(pasted.size() == 2);
  CHECK(pasted[1].op == patchy::PathCombineOp::Subtract && pasted[1].shape_group != pasted[0].shape_group);
  CHECK(std::abs(pasted[1].anchors[0].anchor_x - 150.0) < 1e-6);  // in place
  CHECK(undo_depth(window) == undo_before + 1);
  CHECK(canvas->path_edit_selected_groups().size() == 1);  // the pasted shape is selected
  CHECK(layer_rgba_at(document, other, QPoint(200, 200))[3] == 0);  // it cuts nothing there
  CHECK(layer_rgba_at(document, other, QPoint(500, 200))[3] > 200);

  // Cut takes the selected shape out again, one undo step.
  undo_before = undo_depth(window);
  require_action(window, "editCutAction")->trigger();
  QApplication::processEvents();
  CHECK(shape_of(document, other).path.subpaths.size() == 1);
  CHECK(undo_depth(window) == undo_before + 1);

  // With a pixel layer active there is no path target: Paste makes a new shape layer, and the
  // lone hole paints its own square there instead of the canvas around it.
  patchy::ui::MainWindowTestAccess::select_layers(window, {pixel_layer}, pixel_layer);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  QApplication::processEvents();
  const auto layers_before = document.layers().size();
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before + 1);
  const auto created = *document.active_layer_id();
  CHECK(created != pixel_layer && patchy::layer_is_vector_shape(*std::as_const(document).find_layer(created)));
  CHECK(shape_of(document, created).path.subpaths.size() == 1);
  CHECK(shape_of(document, created).path.subpaths[0].op == patchy::PathCombineOp::Add);
  CHECK(layer_rgba_at(document, created, QPoint(200, 200))[3] > 200);
  CHECK(layer_rgba_at(document, created, QPoint(120, 120))[3] == 0);
}

// Color Selected Shapes gives one of two squares its own paint part (it survives a PSD round
// trip); Move Selected Shapes to New Layer takes it to a new layer above, Copy (from the path
// menu) leaves the source whole.
void ui_path_components_color_and_move_to_new_layer() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(200, 200));
  patchy::VectorPath path;
  path.subpaths = {square(100, 100, 100, 0), square(300, 100, 100, 1)};
  set_target_path(*canvas, path);
  {
    auto content = shape_of(document, id);
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{200, 30, 30};
    document.find_layer(id)->set_vector_shape(content);
    set_target_path(*canvas, content.path);
  }
  canvas->set_tool(patchy::ui::CanvasTool::PathSelect);
  click(*canvas, QPoint(300, 150));  // the right square's left edge
  CHECK((canvas->path_edit_selected_groups() == std::vector<int>{1}));
  CHECK(require_action(window, "pathShapesColorAction")->isEnabled());
  auto undo_before = undo_depth(window);
  CHECK(patchy::ui::MainWindowTestAccess::set_selected_path_components_color(window, QColor(20, 40, 220)));
  QApplication::processEvents();
  CHECK(undo_depth(window) == undo_before + 1);
  CHECK(shape_of(document, id).parts.size() == 2);
  const auto right = layer_rgba_at(document, id, QPoint(350, 150));
  const auto left = layer_rgba_at(document, id, QPoint(150, 150));
  CHECK(right[2] > 180 && right[0] < 60 && right[3] > 200);
  CHECK(left[0] > 180 && left[2] < 60 && left[3] > 200);
  CHECK(canvas->path_edit_selected_groups().size() == 1);  // the selection stays
  save_widget_artifact("ui_i555_shape_colors", *canvas);
  // PSD writes the two paints and reads one layer back.
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  bool found = false;
  for (const auto& layer : reread.layers()) {
    if (patchy::layer_is_vector_shape(layer) && layer.vector_shape()->parts.size() == 2) {
      found = true;
      CHECK(layer.vector_shape()->parts[1].fill.color == (patchy::RgbColor{20, 40, 220}));
    }
  }
  CHECK(found);

  // Copy Selected Shapes to New Layer from the path menu leaves the source whole.
  const auto layers_before = document.layers().size();
  with_path_menu_at(*canvas, QPoint(300, 150), [&](QMenu& menu) {
    auto& shapes_menu = path_submenu(menu, "canvasPathSelectedShapesMenu");
    CHECK(shapes_menu.menuAction()->isEnabled());
    CHECK(menu_action(shapes_menu, "pathShapesCutAction")->isEnabled());
    CHECK(menu_action(shapes_menu, "pathShapesColorAction")->isEnabled());
    auto* copy = menu_action(shapes_menu, "pathShapesCopyToNewLayerAction");
    CHECK(copy->isEnabled());
    save_widget_artifact("ui_i555_shapes_menu", menu);
    copy->trigger();
  });
  CHECK(document.layers().size() == layers_before + 1);
  CHECK(shape_of(document, id).path.subpaths.size() == 2);
  const auto copy_id = *document.active_layer_id();
  CHECK(shape_of(document, copy_id).path.subpaths.size() == 1);
  CHECK(layer_rgba_at(document, copy_id, QPoint(350, 150))[2] > 180);  // its blue paint came along
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before);

  // Move takes it off the source, one undo step; the moved shape stays selected on its new layer.
  patchy::ui::MainWindowTestAccess::select_layers(window, {id}, id);
  QApplication::processEvents();
  click(*canvas, QPoint(300, 150));
  CHECK((canvas->path_edit_selected_groups() == std::vector<int>{1}));
  undo_before = undo_depth(window);
  require_action(window, "pathShapesToNewLayerAction")->trigger();
  QApplication::processEvents();
  CHECK(undo_depth(window) == undo_before + 1);
  CHECK(document.layers().size() == layers_before + 1);
  CHECK(shape_of(document, id).path.subpaths.size() == 1);
  CHECK(layer_rgba_at(document, id, QPoint(350, 150))[3] == 0);
  const auto moved = *document.active_layer_id();
  CHECK(moved != id && shape_of(document, moved).path.subpaths.size() == 1);
  CHECK(canvas->path_edit_selected_groups().size() == 1);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before);
  CHECK(shape_of(document, id).path.subpaths.size() == 2);
}


// Seth's report (#555 follow-up): Direct Select several points of a filled shape, Break Path at
// Point, and the shape grew spikes. Drive it as a user does (Rectangle tool with the toolbar's
// appearance, a corner dragged into a quad, a marquee over points, Layer > Shape) and check the
// layer and the canvas at 100% and zoomed in.
void check_break_renders_cleanly(bool with_stroke, patchy::VectorStrokeAlignment alignment) {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 260));
  canvas->set_tool(patchy::ui::CanvasTool::DirectSelect);
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(100, 100), QPoint(220, 60));  // the top-left corner up and right
  if (with_stroke) {
    // A thick black stroke with miter joins, outside the edge, as the toolbar sets it.
    auto content = shape_of(document, id);
    content.stroke.enabled = true;
    content.stroke.width = 8.0;
    content.stroke.alignment = alignment;
    content.stroke.join = patchy::VectorStrokeJoin::Miter;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{0, 0, 0};
    document.find_layer(id)->set_vector_shape(content);
    set_target_path(*canvas, content.path);
  }
  const auto hull = shape_of(document, id).path;
  const auto bounds = hull.bounds();
  CHECK(bounds.has_value());
  int run = 0;
  int total_stray = 0;
  for (const auto& marquee : std::vector<std::pair<QPoint, QPoint>>{{QPoint(280, 40), QPoint(320, 280)},
                                                                    {QPoint(60, 20), QPoint(340, 290)},
                                                                    {QPoint(200, 40), QPoint(240, 80)}}) {
    if (run > 0) {
      patchy::ui::MainWindowTestAccess::undo(window);  // back to the closed quad
      QApplication::processEvents();
    }
    shape_drag(*canvas, marquee.first, marquee.second);
    CHECK(canvas->path_edit_selected_anchor_count() >= 1);
    auto* break_action = require_action(window, "pathBreakAtPointAction");
    CHECK(break_action->isEnabled());
    break_action->trigger();
    QApplication::processEvents();
    const auto* layer = std::as_const(document).find_layer(id);
    const auto layer_bounds = layer->bounds();
    std::cerr << "break stroke " << with_stroke << " align " << static_cast<int>(alignment) << " run " << run << ": subpaths " << layer->vector_shape()->path.subpaths.size()
              << " layer bounds " << layer_bounds.x << "," << layer_bounds.y << " " << layer_bounds.width << "x"
              << layer_bounds.height << " path " << bounds->left << "," << bounds->top << " - " << bounds->right
              << "," << bounds->bottom << "\n";
    // Every point broken leaves two-point pieces: open lines with no area, so a fill-only shape
    // shows nothing (the pieces still stroke).
    // A miter at the quad's acute corner reaches a few widths out; the spikes reached 100 px and more.
    const int slack = with_stroke ? 36 : 1;
    if (!layer_bounds.empty()) {
      CHECK(layer_bounds.x >= std::floor(bounds->left) - slack && layer_bounds.y >= std::floor(bounds->top) - slack);
      CHECK(layer_bounds.x + layer_bounds.width <= std::ceil(bounds->right) + slack);
      CHECK(layer_bounds.y + layer_bounds.height <= std::ceil(bounds->bottom) + slack);
    }
    for (const double zoom : {1.0, 3.0}) {
      canvas->set_view_zoom_centered(zoom);
      QApplication::processEvents();
      // Wait for the canvas to be current (the stress runner's settle), not a fixed 200 ms.
      canvas->repaint();
      CHECK(process_events_until([canvas] { return canvas->render_settled(); }, 30000));
      const auto image = canvas->grab().toImage();
      save_image_artifact("ui_i555_break_" + std::string(with_stroke ? "stroke" : "fill") +
                              std::to_string(static_cast<int>(alignment)) + "_run" + std::to_string(run) + "_zoom" +
                              std::to_string(static_cast<int>(zoom)),
                          image);
      // Dark pixels outside the shape's box (grown by the overlay glyphs) are artifacts.
      const auto top_left = canvas->widget_position_for_document_point(
          QPoint(static_cast<int>(std::floor(bounds->left)), static_cast<int>(std::floor(bounds->top))));
      const auto bottom_right = canvas->widget_position_for_document_point(
          QPoint(static_cast<int>(std::ceil(bounds->right)), static_cast<int>(std::ceil(bounds->bottom))));
      const int reach = 12 + (with_stroke ? static_cast<int>(std::ceil(36.0 * zoom)) : 0);
      const QRect allowed = QRect(top_left, bottom_right).adjusted(-reach, -reach, reach, reach);
      int stray = 0;
      for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
          const auto color = image.pixelColor(x, y);
          // Pure black only (the scroll bars and frame are dark gray), inside the viewport.
          if (!allowed.contains(x, y) && color.red() < 16 && color.green() < 16 && color.blue() < 16 &&
              x > 2 && y > 2 && x < image.width() - 24 && y < image.height() - 24) {
            const auto doc_point = canvas->document_point_for_widget_position(QPointF(x, y));
            if (doc_point.x() >= 0 && doc_point.y() >= 0 && doc_point.x() < document.width() &&
                doc_point.y() < document.height()) {
              ++stray;
            }
          }
        }
      }
      std::cerr << "  zoom " << zoom << " stray dark pixels " << stray << "\n";
      total_stray += stray;
    }
    canvas->set_view_zoom_centered(1.0);
    QApplication::processEvents();
    ++run;
  }
  CHECK(total_stray == 0);
}
void ui_path_break_several_points_renders_cleanly() {
  check_break_renders_cleanly(false, patchy::VectorStrokeAlignment::Inside);
  for (const auto alignment : {patchy::VectorStrokeAlignment::Inside, patchy::VectorStrokeAlignment::Center,
                               patchy::VectorStrokeAlignment::Outside}) {
    check_break_renders_cleanly(true, alignment);
  }
}


// Merge Shapes (#555 part 1): the options-bar button bakes the live combine of every shape in the
// layer into one outline that renders the same, moves and point-edits as one shape, and survives
// a PSD round trip; two selected shape layers merge into one.
void ui_path_merge_shapes_bakes_the_combine() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(260, 220));
  patchy::VectorPath path;
  path.subpaths = {square(100, 100, 120, 0), square(180, 160, 120, 1),
                   square(130, 130, 40, 2, patchy::PathCombineOp::Subtract)};
  set_target_path(*canvas, path);
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  auto* button = window.findChild<QPushButton*>(QStringLiteral("vectorMergeShapesButton"));
  CHECK(button != nullptr && button->isVisible() && button->isEnabled());
  // A framed push button, as tall as the bar's fields (the issue 91 height test).
  CHECK(button->height() == window.findChild<QComboBox*>(QStringLiteral("vectorCombineCombo"))->height());
  save_widget_artifact("ui_i555_merge_button_bar", *button->parentWidget());
  const std::vector<QPoint> probes{{110, 110}, {150, 150}, {250, 250}, {290, 290}, {200, 200}, {120, 280}, {280, 110}};
  std::vector<int> before;
  for (const auto& probe : probes) {
    before.push_back(layer_rgba_at(document, id, probe)[3]);
  }
  save_widget_artifact("ui_i555_merge_before", *canvas);
  const auto undo_before = undo_depth(window);
  button->click();
  QApplication::processEvents();
  CHECK(undo_depth(window) == undo_before + 1);
  const auto& merged = shape_of(document, id).path;
  std::vector<int> groups;
  for (const auto& subpath : merged.subpaths) {
    if (std::find(groups.begin(), groups.end(), subpath.shape_group) == groups.end()) {
      groups.push_back(subpath.shape_group);
    }
  }
  CHECK(groups.size() == 1);
  CHECK(merged.subpaths.size() == 2);  // the outline and the hole
  for (std::size_t i = 0; i < probes.size(); ++i) {
    CHECK(std::abs(layer_rgba_at(document, id, probes[i])[3] - before[i]) < 8);
  }
  CHECK(canvas->path_edit_selected_groups().size() == 1);  // the merged shape is selected
  save_widget_artifact("ui_i555_merge_after", *canvas);
  // It moves as one shape: a Path Select drag on its edge moves the outline and the hole.
  shape_drag(*canvas, QPoint(100, 160), QPoint(120, 160));
  CHECK(layer_rgba_at(document, id, QPoint(110, 110))[3] == 0);
  CHECK(layer_rgba_at(document, id, QPoint(160, 150))[3] == 0);  // the hole moved with it
  CHECK(layer_rgba_at(document, id, QPoint(130, 110))[3] > 200);
  // PSD keeps the merged outline.
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  bool found = false;
  for (const auto& layer : reread.layers()) {
    if (patchy::layer_is_vector_shape(layer)) {
      found = true;
      CHECK(layer.vector_shape()->path.subpaths.size() == 2);
    }
  }
  CHECK(found);

  // Two shape layers selected in the Layers panel merge into one layer and one outline.
  const auto second = make_rect_shape_layer(window, *canvas, QPoint(400, 100), QPoint(500, 200));
  const auto third = make_rect_shape_layer(window, *canvas, QPoint(450, 150), QPoint(550, 250));
  patchy::ui::MainWindowTestAccess::select_layers(window, {second, third}, third);
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  auto* merge_action = require_action(window, "pathMergeShapesAction");
  CHECK(merge_action->isEnabled());
  const auto layers_before = document.layers().size();
  merge_action->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before - 1);
  const auto survivor = *document.active_layer_id();
  CHECK(shape_of(document, survivor).path.subpaths.size() == 1);
  CHECK(shape_of(document, survivor).path.subpaths[0].anchors.size() == 8);
}

// Merge Shapes (#587 follow-up): the overlapping squares fuse and the separate ellipse joins the
// one merged shape with its anchors and handles unchanged. Split Shapes then gives one shape per
// outline again (ellipse unchanged), from the Layer > Shape action, the path menu and the bar.
void ui_path_merge_shapes_keeps_separate_shape_points() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(60, 90), QPoint(170, 200));
  patchy::PathSubpath ellipse;
  ellipse.shape_group = 2;
  {
    constexpr double k = 0.5522847498;
    constexpr double cx = 340.0;
    constexpr double cy = 160.0;
    constexpr double rx = 80.0;
    constexpr double ry = 50.0;
    const double points[4][2] = {{cx + rx, cy}, {cx, cy + ry}, {cx - rx, cy}, {cx, cy - ry}};
    const double tangents[4][2] = {{0, ry}, {-rx, 0}, {0, -ry}, {rx, 0}};
    for (int i = 0; i < 4; ++i) {
      patchy::PathAnchor anchor;
      anchor.anchor_x = points[i][0];
      anchor.anchor_y = points[i][1];
      anchor.in_x = points[i][0] - tangents[i][0] * k;
      anchor.in_y = points[i][1] - tangents[i][1] * k;
      anchor.out_x = points[i][0] + tangents[i][0] * k;
      anchor.out_y = points[i][1] + tangents[i][1] * k;
      anchor.smooth = true;
      ellipse.anchors.push_back(anchor);
    }
  }
  patchy::VectorPath path;
  path.subpaths = {square(60, 90, 110, 0), square(130, 150, 90, 1), ellipse};
  set_target_path(*canvas, path);
  require_action(window, "toolPathSelectAction")->trigger();
  canvas->select_path_groups({0, 1, 2});
  QApplication::processEvents();
  save_widget_artifact("ui_i587_merge_before", *canvas);
  auto* merge_action = require_action(window, "pathMergeShapesAction");
  auto* split_action = require_action(window, "pathSplitShapesAction");
  auto* split_button = window.findChild<QPushButton*>(QStringLiteral("vectorSplitShapesButton"));
  CHECK(split_button != nullptr && split_button->isVisible());
  CHECK(merge_action->isEnabled());
  CHECK(split_action->isEnabled() == false);  // three shapes of one outline each: nothing to split
  CHECK(split_button != nullptr && !split_button->isEnabled());
  const auto undo_before = undo_depth(window);
  merge_action->trigger();
  QApplication::processEvents();
  save_widget_artifact("ui_i587_merge_after", *canvas);
  CHECK(undo_depth(window) == undo_before + 1);
  const auto merged = shape_of(document, id).path;
  CHECK(merged.subpaths.size() == 2);
  if (merged.subpaths.size() != 2) {
    return;
  }
  CHECK(merged.subpaths[0].anchors.size() == 8);  // the fused squares
  CHECK(merged.subpaths[0].shape_group == 0 && merged.subpaths[1].shape_group == 0);  // one shape
  CHECK(merged.subpaths[1].anchors == ellipse.anchors && merged.subpaths[1].closed == ellipse.closed);
  CHECK((canvas->path_edit_selected_groups() == std::vector<int>{0}));
  std::cerr << "merge status: " << window.statusBar()->currentMessage().toStdString() << '\n';
  CHECK(window.statusBar()->currentMessage() ==
        QStringLiteral("Merged 3 shape(s) into one shape; 1 that overlap nothing kept their points"));

  // Split Shapes: one shape per outline again, the ellipse unchanged, one undo step.
  QApplication::processEvents();
  CHECK(split_action->isEnabled());
  CHECK(split_button != nullptr && split_button->isEnabled());
  bool menu_listed = false;
  QTimer::singleShot(0, [&menu_listed] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("canvasPathContextMenu")) {
        continue;
      }
      for (auto* action : menu->actions()) {
        menu_listed = menu_listed || (action->objectName() == QStringLiteral("pathSplitShapesAction") &&
                                      action->isEnabled());
      }
      menu->close();
      return;
    }
  });
  const auto widget_point = canvas->widget_position_for_document_point(QPoint(100, 120));
  CHECK(canvas->show_path_context_menu(QPointF(widget_point), canvas->mapToGlobal(widget_point)));
  QApplication::processEvents();
  CHECK(menu_listed);
  const auto undo_merged = undo_depth(window);
  save_widget_artifact("ui_i587_split_button_bar", *split_button->parentWidget());
  split_button->click();
  QApplication::processEvents();
  CHECK(undo_depth(window) == undo_merged + 1);
  const auto split = shape_of(document, id).path;
  CHECK(split.subpaths.size() == 2);
  if (split.subpaths.size() != 2) {
    return;
  }
  CHECK(split.subpaths[0] == merged.subpaths[0]);
  CHECK(split.subpaths[1].shape_group == 1 && split.subpaths[1].anchors == ellipse.anchors);
  CHECK((canvas->path_edit_selected_groups() == std::vector<int>{0, 1}));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Split into 2 shape(s)"));
  QApplication::processEvents();
  CHECK(!split_action->isEnabled());  // each shape is one outline now
  CHECK(split_action->property("patchy.disabledReason").toString() ==
        QStringLiteral("The selected shapes have no separate outlines to split"));
  // The ellipse is a shape of its own again: picked alone, only its points show.
  canvas->select_path_groups({1});
  QApplication::processEvents();
  save_widget_artifact("ui_i587_split_after", *canvas);
  // Undo brings the merged shape back.
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path == merged);
}

// Weld while editing: a Direct Select drag of an end point snaps onto the other line's end point
// (a ring shows it) and the release joins them in the drag's undo step; Alt places it freely.
void ui_path_weld_on_drag_joins_end_points() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(200, 200));
  patchy::VectorPath lines;
  for (const auto& [x0, x1, group] : std::vector<std::tuple<double, double, int>>{{100, 200, 0}, {230, 330, 1}}) {
    patchy::PathSubpath line;
    line.closed = false;
    line.shape_group = group;
    for (const double x : {x0, x1}) {
      patchy::PathAnchor anchor;
      anchor.anchor_x = anchor.in_x = anchor.out_x = x;
      anchor.anchor_y = anchor.in_y = anchor.out_y = 300.0;
      line.anchors.push_back(anchor);
    }
    lines.subpaths.push_back(line);
  }
  {
    auto content = shape_of(document, id);
    content.fill.kind = patchy::VectorFillKind::None;
    content.stroke.enabled = true;
    content.stroke.width = 6.0;
    content.stroke.alignment = patchy::VectorStrokeAlignment::Center;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{30, 90, 200};
    document.find_layer(id)->set_vector_shape(content);
    set_target_path(*canvas, lines);
  }
  require_action(window, "toolDirectSelectAction")->trigger();
  QApplication::processEvents();

  // Alt held: the point lands where it is dropped, no snap, no join.
  const auto from = canvas->widget_position_for_document_point(QPoint(200, 300));
  const auto near = canvas->widget_position_for_document_point(QPoint(225, 303));
  click(*canvas, QPoint(200, 300));
  CHECK(canvas->path_edit_selected_anchor_count() == 1);
  send_mouse(*canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseMove, near, Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, near, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths.size() == 2);
  CHECK(std::abs(shape_of(document, id).path.subpaths[0].anchors[1].anchor_x - 225.0) < 0.5);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(std::abs(shape_of(document, id).path.subpaths[0].anchors[1].anchor_x - 200.0) < 0.5);

  // Without Alt it snaps onto (230, 300), rings it, and the release joins the two lines.
  click(*canvas, QPoint(200, 300));
  const auto undo_before = undo_depth(window);
  send_mouse(*canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseMove, near, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(std::abs(shape_of(document, id).path.subpaths[0].anchors[1].anchor_x - 230.0) < 1e-6);
  std::cerr << "weld status: " << window.statusBar()->currentMessage().toStdString() << '\n';
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Release to join the end points")));
  save_widget_artifact("ui_i555_weld_snap", *canvas);
  send_mouse(*canvas, QEvent::MouseButtonRelease, near, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  const auto& joined = shape_of(document, id).path.subpaths;
  CHECK(joined.size() == 1 && joined[0].anchors.size() == 3);
  CHECK(undo_depth(window) == undo_before + 1);
  save_widget_artifact("ui_i555_weld_joined", *canvas);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths.size() == 2);

  // Dragging the open end of a line onto its other end closes it.
  click(*canvas, QPoint(330, 300));
  send_mouse(*canvas, QEvent::MouseButtonPress, canvas->widget_position_for_document_point(QPoint(330, 300)),
             Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(QPoint(280, 250)), Qt::NoButton,
             Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(QPoint(233, 297)), Qt::NoButton,
             Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(QPoint(233, 297)),
             Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  // A two-point line cannot close on itself (one point), so it only snapped there.
  CHECK(shape_of(document, id).path.subpaths.size() == 2);
  CHECK(std::abs(shape_of(document, id).path.subpaths[1].anchors[1].anchor_x - 230.0) < 1e-6);
}


// Splitting a shape in two (#555 usage sweep): Shift+click two opposite corners with Direct
// Select, Break Path at Point, Join End Points: two closed halves, two undo steps.
void ui_path_split_shape_with_break_and_join() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 220));
  require_action(window, "toolDirectSelectAction")->trigger();
  QApplication::processEvents();
  click(*canvas, QPoint(100, 100));
  const auto corner = canvas->widget_position_for_document_point(QPoint(300, 220));
  send_mouse(*canvas, QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, corner, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->path_edit_selected_anchor_count() == 2);
  const auto undo_before = undo_depth(window);
  require_action(window, "pathBreakAtPointAction")->trigger();
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths.size() == 2);
  auto* join = require_action(window, "pathJoinEndPointsAction");
  CHECK(join->isEnabled());
  join->trigger();
  QApplication::processEvents();
  const auto& halves = shape_of(document, id).path.subpaths;
  CHECK(halves.size() == 2 && halves[0].closed && halves[1].closed);
  CHECK(undo_depth(window) == undo_before + 2);
  // The fill is unchanged: both triangles together cover the rectangle.
  CHECK(layer_rgba_at(document, id, QPoint(150, 200))[3] > 200);
  CHECK(layer_rgba_at(document, id, QPoint(250, 120))[3] > 200);
}


// Shapes inside one layer align (#555 usage sweep): Path Select two of them, Layer > Arrange >
// Align Left Edges; the layer itself stays put and the shapes stay selected.
void ui_path_align_shapes_inside_a_layer() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(200, 200));
  patchy::VectorPath path;
  path.subpaths = {square(100, 100, 60, 0), square(220, 220, 80, 1)};
  set_target_path(*canvas, path);
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  click(*canvas, QPoint(100, 130));
  const auto second = canvas->widget_position_for_document_point(QPoint(220, 260));
  send_mouse(*canvas, QEvent::MouseButtonPress, second, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, second, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->path_edit_selected_groups().size() == 2);
  auto* align = require_action(window, "layerAlignLeftAction");
  CHECK(align->isEnabled());
  const auto undo_before = undo_depth(window);
  align->trigger();
  QApplication::processEvents();
  CHECK(undo_depth(window) == undo_before + 1);
  const auto& aligned = shape_of(document, id).path.subpaths;
  CHECK(std::abs(aligned[1].anchors[0].anchor_x - 100.0) < 1e-6);
  CHECK(std::abs(aligned[1].anchors[0].anchor_y - 220.0) < 1e-6);
  CHECK(canvas->path_edit_selected_groups().size() == 2);
}


// Seth's question (#555): dropping a point on its neighbour merges the two into one point on
// release (the segment between them shrank to nothing), in the drag's undo step; a point that is
// not a neighbour or an end point only snaps; Alt places it freely.
int anchor_index_at(const patchy::PathSubpath& subpath, double x, double y) {
  for (int i = 0; i < static_cast<int>(subpath.anchors.size()); ++i) {
    const auto& anchor = subpath.anchors[static_cast<std::size_t>(i)];
    if (std::abs(anchor.anchor_x - x) < 0.5 && std::abs(anchor.anchor_y - y) < 0.5) {
      return i;
    }
  }
  return -1;
}

// Presses on `from`, moves to `to` and releases there, with `modifiers` during the move and
// release; `before_release` runs while the drag is held.
template <typename Held>
void drag_point(patchy::ui::CanvasWidget& canvas, QPoint from, QPoint to, Qt::KeyboardModifiers modifiers,
                Held before_release) {
  const auto press = canvas.widget_position_for_document_point(from);
  const auto drop = canvas.widget_position_for_document_point(to);
  send_mouse(canvas, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(canvas, QEvent::MouseMove, drop, Qt::NoButton, Qt::LeftButton, modifiers);
  QApplication::processEvents();
  before_release();
  send_mouse(canvas, QEvent::MouseButtonRelease, drop, Qt::LeftButton, Qt::NoButton, modifiers);
  QApplication::processEvents();
}

// No two neighbouring points of any subpath sit at the same place (a zero-length segment).
bool has_zero_length_segment(const patchy::VectorPath& path) {
  for (const auto& subpath : path.subpaths) {
    const auto count = subpath.anchors.size();
    const auto segments = subpath.closed ? count : count - 1;
    for (std::size_t i = 0; i < segments; ++i) {
      const auto& a = subpath.anchors[i];
      const auto& b = subpath.anchors[(i + 1) % count];
      if (std::hypot(a.anchor_x - b.anchor_x, a.anchor_y - b.anchor_y) < 0.01) {
        return true;
      }
    }
  }
  return false;
}

void ui_path_weld_on_drag_merges_neighbours() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 220));
  require_action(window, "toolDirectSelectAction")->trigger();
  QApplication::processEvents();
  const auto outline = [&]() -> const patchy::PathSubpath& { return shape_of(document, id).path.subpaths[0]; };
  CHECK(outline().closed && outline().anchors.size() == 4);

  // Alt held: the corner lands on the next one and stays two points.
  click(*canvas, QPoint(100, 100));
  drag_point(*canvas, QPoint(100, 100), QPoint(296, 103), Qt::AltModifier, [] {});
  CHECK(outline().anchors.size() == 4);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(anchor_index_at(outline(), 100, 100) >= 0);

  // Onto its neighbour: a double ring and the hint while held, one point (a triangle) after.
  click(*canvas, QPoint(100, 100));
  const auto undo_before = undo_depth(window);
  drag_point(*canvas, QPoint(100, 100), QPoint(296, 103), Qt::NoModifier, [&] {
    CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Release to merge the points")));
    save_widget_artifact("ui_i555_weld_merge_snap", *canvas);
  });
  CHECK(outline().closed && outline().anchors.size() == 3);
  CHECK(anchor_index_at(outline(), 300, 100) >= 0 && anchor_index_at(outline(), 100, 100) < 0);
  CHECK(!has_zero_length_segment(shape_of(document, id).path));
  CHECK(undo_depth(window) == undo_before + 1);
  CHECK(canvas->path_edit_selected_anchor_count() == 1);
  // The triangle renders: filled inside, nothing beyond its corners.
  CHECK(layer_rgba_at(document, id, QPoint(280, 180))[3] > 200);
  CHECK(layer_rgba_at(document, id, QPoint(120, 120))[3] == 0);
  const auto bounds = std::as_const(document).find_layer(id)->bounds();
  CHECK(bounds.x >= 99 && bounds.y >= 99 && bounds.x + bounds.width <= 301 && bounds.y + bounds.height <= 221);
  save_widget_artifact("ui_i555_weld_merge_triangle", *canvas);

  // A triangle's corner onto the next only snaps: two points cannot make a shape.
  click(*canvas, QPoint(300, 100));
  drag_point(*canvas, QPoint(300, 100), QPoint(297, 217), Qt::NoModifier, [&] {
    CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Snapped to a point")));
  });
  CHECK(outline().anchors.size() == 3);
  patchy::ui::MainWindowTestAccess::undo(window);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(outline().anchors.size() == 4);

  // Across the closing segment: the last corner onto the first.
  const int last = static_cast<int>(outline().anchors.size()) - 1;
  const auto last_point = QPoint(static_cast<int>(outline().anchors[static_cast<std::size_t>(last)].anchor_x),
                                 static_cast<int>(outline().anchors[static_cast<std::size_t>(last)].anchor_y));
  const auto first_point = QPoint(static_cast<int>(outline().anchors[0].anchor_x),
                                  static_cast<int>(outline().anchors[0].anchor_y));
  click(*canvas, last_point);
  drag_point(*canvas, last_point, first_point + QPoint(3, 3), Qt::NoModifier, [] {});
  CHECK(outline().closed && outline().anchors.size() == 3);
  CHECK(!has_zero_length_segment(shape_of(document, id).path));
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();

  // Opposite corners are not neighbours: the point only snaps and two points stay there.
  click(*canvas, QPoint(100, 100));
  drag_point(*canvas, QPoint(100, 100), QPoint(297, 217), Qt::NoModifier, [&] {
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Only end points or neighbouring points")));
  });
  CHECK(outline().anchors.size() == 4);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();

  // An open path: the second point onto the third merges them; the ends stay.
  patchy::VectorPath line;
  patchy::PathSubpath open;
  open.closed = false;
  for (const double x : {100.0, 200.0, 300.0, 400.0}) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = 300.0;
    open.anchors.push_back(anchor);
  }
  line.subpaths = {open};
  set_target_path(*canvas, line);
  click(*canvas, QPoint(200, 300));
  drag_point(*canvas, QPoint(200, 300), QPoint(296, 302), Qt::NoModifier, [] {});
  CHECK(!outline().closed && outline().anchors.size() == 3);
  CHECK(anchor_index_at(outline(), 300, 300) == 1);
  CHECK(!has_zero_length_segment(shape_of(document, id).path));
}


// Seth's ask (#555): with Direct Select, a segment under the pointer shows a plus and a plain click
// adds a point there (selected, one "Add anchor" step); a drag still reshapes without adding,
// Shift+click selects the segment, Alt+click the whole subpath; the Pen's Ctrl latch adds nothing.
void ui_direct_select_click_on_segment_adds_a_point() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  const auto id = make_rect_shape_layer(window, *canvas, QPoint(100, 100), QPoint(300, 220));
  // A curved top edge, so the added point must keep the curve's shape.
  {
    auto path = shape_of(document, id).path;
    auto& anchors = path.subpaths[0].anchors;
    for (auto& anchor : anchors) {
      if (std::abs(anchor.anchor_y - 100.0) < 0.5 && std::abs(anchor.anchor_x - 100.0) < 0.5) {
        anchor.out_y = 60.0;
        anchor.out_x = 160.0;
      }
      if (std::abs(anchor.anchor_y - 100.0) < 0.5 && std::abs(anchor.anchor_x - 300.0) < 0.5) {
        anchor.in_y = 60.0;
        anchor.in_x = 240.0;
      }
    }
    set_target_path(*canvas, path);
  }
  const auto curve_before = shape_of(document, id).path;
  require_action(window, "toolDirectSelectAction")->trigger();
  QApplication::processEvents();
  const auto hover = [&](QPoint point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(point), Qt::NoButton,
               Qt::NoButton, modifiers);
    QApplication::processEvents();
    return canvas->cursor().pixmap().toImage();
  };
  // The top edge's middle (the curve bulges to y = 70 there).
  const QPoint on_edge(200, 70);
  const auto plain = hover(QPoint(500, 400));
  const auto over_point = hover(QPoint(100, 220));
  const auto over_edge = hover(on_edge);
  CHECK(over_point == plain);
  CHECK(over_edge != plain);
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Click to add a point")));
  save_widget_artifact("ui_i555_direct_select_add_cursor", *canvas);
  {
    // The cursor itself, enlarged, for the card.
    auto cursor_image = over_edge.scaled(over_edge.size() * 3, Qt::KeepAspectRatio, Qt::FastTransformation);
    save_image_artifact("ui_i555_direct_select_add_cursor_badge", cursor_image);
  }

  // A plain click adds exactly one point on the curve, selected, in one undo step; the curve
  // keeps its shape (the fill is the same along it).
  const std::vector<QPoint> probes{{200, 72}, {200, 66}, {130, 85}, {270, 85}, {200, 150}};
  std::vector<int> alpha_before;
  for (const auto& probe : probes) {
    alpha_before.push_back(layer_rgba_at(document, id, probe)[3]);
  }
  const auto undo_before = undo_depth(window);
  click(*canvas, on_edge);
  const auto& added = shape_of(document, id).path.subpaths[0];
  CHECK(added.anchors.size() == 5);
  CHECK(undo_depth(window) == undo_before + 1);
  CHECK(canvas->path_edit_selected_anchor_count() == 1);
  int near_click = 0;
  for (const auto& anchor : added.anchors) {
    if (std::hypot(anchor.anchor_x - 200.0, anchor.anchor_y - 70.0) < 3.0) {
      ++near_click;
    }
  }
  CHECK(near_click == 1);
  for (std::size_t i = 0; i < probes.size(); ++i) {
    CHECK(std::abs(layer_rgba_at(document, id, probes[i])[3] - alpha_before[i]) <= 2);
  }
  save_widget_artifact("ui_i555_direct_select_added_point", *canvas);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path == curve_before);

  // A drag reshapes the segment and adds nothing.
  shape_drag(*canvas, QPoint(300, 160), QPoint(330, 160));  // the right edge
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  CHECK(std::abs(shape_of(document, id).path.subpaths[0].anchors[2].anchor_x - 330.0) < 0.5 ||
        std::abs(shape_of(document, id).path.subpaths[0].anchors[1].anchor_x - 330.0) < 0.5);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();

  // Shift+click selects the segment's two points and adds nothing.
  const auto right = canvas->widget_position_for_document_point(QPoint(300, 160));
  click(*canvas, QPoint(500, 400));  // empty canvas: deselect
  send_mouse(*canvas, QEvent::MouseButtonPress, right, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, right, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  CHECK(canvas->path_edit_selected_anchor_count() == 2);
  CHECK(require_action(window, "pathDeleteSegmentAction")->isEnabled());

  // Alt+click selects the whole subpath and adds nothing.
  send_mouse(*canvas, QEvent::MouseButtonPress, right, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, right, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  CHECK(canvas->path_edit_selected_anchor_count() == 4);

  // The Pen's Ctrl latch: a Ctrl+click on the edge selects like Direct Select and adds nothing
  // (the Pen adds through its own Auto Add/Delete click, once).
  require_action(window, "toolPenAction")->trigger();
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonPress, right, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, right, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 4);
  click(*canvas, QPoint(300, 160));  // a plain Pen click with Auto Add/Delete adds one point
  CHECK(shape_of(document, id).path.subpaths[0].anchors.size() == 5);
}

// GitHub #818: with Path Select or Direct Select every pointer move asks which shape of the
// document a press would pick, and that sampled every segment of every shape layer: 12 ms a
// move on an imported page of 344 shapes. Wayland delivers every motion, so a pan, a scroll
// bar drag, a zoom or a click on another tool waited seconds behind the moves. A shape, a
// subpath or a segment the pointer is not near now answers from the box of its anchors and
// handles. The answers must equal the walk that samples everything, upright, zoomed and
// turned, and the segments sampled must follow what is under the pointer, not the page.
void ui_path_select_hover_samples_only_shapes_near_the_pointer() {
  namespace script = patchy::test::ui::scripting_support;
  using patchy::ui::CanvasWidget;
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);  // 1024 x 768
  CHECK(script::run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    for (var row = 0; row < 6; ++row) {
      for (var column = 0; column < 8; ++column) {
        var x = 20 + column * 124;
        var y = 16 + row * 124;
        var kind = (row + column) % 3;
        var geometry = kind == 0 ? {type: 'ellipse', x: x, y: y, width: 84, height: 96}
                     : kind == 1 ? {type: 'roundedRectangle', x: x, y: y, width: 96, height: 76, radius: 22}
                                 : {type: 'rectangle', x: x, y: y, width: 70, height: 100};
        doc.addShape('Shape ' + row + '.' + column, geometry, {fill: '#3c78d8'});
      }
    }
    doc.addShape('Over the others', {type: 'ellipse', x: 150, y: 130, width: 330, height: 290}, {fill: '#c04000'});
  )JS")));
  QApplication::processEvents();
  std::vector<patchy::LayerId> shape_ids;
  std::size_t segment_count = 0;
  std::vector<QPointF> control_points;  // anchors and handles
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.vector_shape() == nullptr) {
      continue;
    }
    shape_ids.push_back(layer.id());
    for (const auto& subpath : layer.vector_shape()->path.subpaths) {
      segment_count += subpath.anchors.size();
      for (const auto& anchor : subpath.anchors) {
        control_points.push_back(QPointF(anchor.anchor_x, anchor.anchor_y));
        control_points.push_back(QPointF(anchor.in_x, anchor.in_y));
        control_points.push_back(QPointF(anchor.out_x, anchor.out_y));
      }
    }
  }
  CHECK(shape_ids.size() == 49U);
  if (shape_ids.size() != 49U) {
    return;
  }
  const auto restore = qScopeGuard([] { CanvasWidget::set_path_hit_box_rejection_for_testing(true); });

  struct Answer {
    patchy::LayerId pick{};
    int target{0};
    bool operator==(const Answer&) const = default;
  };
  struct Pass {
    std::vector<Answer> answers;
    std::uint64_t sampled{0};
    std::uint64_t worst{0};
  };
  // The canvas on a grid, and around every anchor and handle at both sides of the hit radius
  // (7 px for a point, 9 for a handle).
  const auto probe_points = [&] {
    std::vector<QPointF> points;
    for (int y = 3; y < canvas->height(); y += 13) {
      for (int x = 3; x < canvas->width(); x += 13) {
        points.push_back(QPointF(x + 0.25, y + 0.5));
      }
    }
    for (const auto& control : control_points) {
      const auto at = canvas->widget_position_f(control);
      for (const auto& offset : {QPointF(6.4, 0.0), QPointF(7.6, 0.0), QPointF(0.0, -6.4), QPointF(-5.2, 5.2)}) {
        points.push_back(at + offset);
      }
    }
    return points;
  };
  const auto ask = [&](const std::vector<QPointF>& points, bool bounded) {
    CanvasWidget::set_path_hit_box_rejection_for_testing(bounded);
    Pass pass;
    pass.answers.reserve(points.size());
    const auto start = CanvasWidget::path_hit_segments_sampled_for_testing();
    for (const auto& point : points) {
      const auto before = CanvasWidget::path_hit_segments_sampled_for_testing();
      pass.answers.push_back({canvas->path_pick_layer_for_testing(point), canvas->path_hover_target_for_testing(point)});
      pass.worst = std::max(pass.worst, CanvasWidget::path_hit_segments_sampled_for_testing() - before);
    }
    pass.sampled = CanvasWidget::path_hit_segments_sampled_for_testing() - start;
    CanvasWidget::set_path_hit_box_rejection_for_testing(true);
    return pass;
  };
  std::set<patchy::LayerId> picked;
  std::set<int> targets;
  const auto compare = [&](const char* label) {
    QApplication::processEvents();
    const auto points = probe_points();
    const auto bounded = ask(points, true);
    const auto reference = ask(points, false);
    std::size_t different = 0;
    for (std::size_t index = 0; index < points.size(); ++index) {
      if (bounded.answers[index] != reference.answers[index]) {
        if (++different <= 5U) {
          std::printf("[INFO] %s: at %.2f,%.2f the bounded test picks layer %llu, part %d; the full walk layer %llu, "
                      "part %d\n",
                      label, points[index].x(), points[index].y(),
                      static_cast<unsigned long long>(bounded.answers[index].pick), bounded.answers[index].target,
                      static_cast<unsigned long long>(reference.answers[index].pick),
                      reference.answers[index].target);
        }
      }
      if (bounded.answers[index].pick != 0) {
        picked.insert(bounded.answers[index].pick);
      }
      targets.insert(bounded.answers[index].target);
    }
    std::printf("  %-44s %5zu points: %8llu segments sampled (worst move %3llu), %9llu by the full walk "
                "(worst %4llu)\n",
                label, points.size(), static_cast<unsigned long long>(bounded.sampled),
                static_cast<unsigned long long>(bounded.worst), static_cast<unsigned long long>(reference.sampled),
                static_cast<unsigned long long>(reference.worst));
    CHECK(different == 0U);
    // A move samples the few segments under the pointer; the full walk every segment of the page.
    CHECK(bounded.worst <= 32U);
    CHECK(reference.worst >= segment_count);
    CHECK(bounded.sampled * 20U <= reference.sampled);
  };

  // No target path: a pixel layer is active, so a hover asks only which shape a press picks.
  const auto background = std::as_const(document).layers().front().id();
  patchy::ui::MainWindowTestAccess::select_layers(window, {background}, background);
  require_action(window, "toolPathSelectAction")->trigger();
  canvas->set_view_zoom_centered(1.0);
  compare("Path Select, no target, 100%");
  // A shape targeted and selected: its own anchors, segments and inside come first.
  click(*canvas, QPoint(300, 270));
  CHECK(canvas->path_edit_selected_anchor_count() > 0);
  compare("Path Select, shape selected, 100%");
  canvas->set_zoom(2.5);
  canvas->center_view_on_document_point(QPointF(330.0, 300.0));
  compare("Path Select, shape selected, 250%");
  canvas->set_zoom(0.6);
  canvas->center_view_on_document_point(QPointF(512.0, 384.0));
  compare("Path Select, shape selected, 60%");
  // Direct Select: the selected points' handles are hit too.
  require_action(window, "toolDirectSelectAction")->trigger();
  canvas->set_zoom(1.7);
  canvas->center_view_on_document_point(QPointF(330.0, 300.0));
  {
    const auto from = canvas->widget_position_for_document_point(QPoint(120, 100));
    const auto to = canvas->widget_position_for_document_point(QPoint(520, 460));
    drag(*canvas, from, to);  // a marquee over the big ellipse's points
    QApplication::processEvents();
  }
  CHECK(canvas->path_edit_selected_anchor_count() > 0);
  compare("Direct Select, points selected, 170%");
  canvas->set_view_rotation(33.0);
  compare("Direct Select, points selected, turned 33");
  require_action(window, "toolPathSelectAction")->trigger();
  compare("Path Select, turned 33");
  canvas->set_view_rotation(0.0);
  // The probes met every kind of answer: most shapes picked, and a point, a handle, a segment
  // and the inside of the target.
  CHECK(picked.size() >= 40U);
  for (const int target : {0, 1, 2, 3, 4}) {
    CHECK(targets.contains(target));
  }
}

// Every move of Path Select and Direct Select applies only the newest position of an
// event-loop pass (GitHub #818): the hover asks what a press would pick, a walk over every
// shape layer, and Wayland delivers every motion.
void ui_path_select_hover_moves_coalesce() {
  using patchy::ui::CanvasWidget;
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_view_zoom_centered(1.0);
  (void)make_rect_shape_layer(window, *canvas, QPoint(300, 200), QPoint(520, 420));
  const auto restore =
      qScopeGuard([canvas] { canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::Default); });
  struct Case {
    const char* action;
    QPoint end;            // document point the burst ends on
    const char* hint;      // what the status bar says there
  };
  // Path Select ends inside the shape, Direct Select on its top edge.
  for (const auto& entry : {Case{"toolPathSelectAction", QPoint(410, 310), "Click to select the shape"},
                            Case{"toolDirectSelectAction", QPoint(410, 200), "segment"}}) {
    require_action(window, entry.action)->trigger();
    QApplication::processEvents();
    const auto start = canvas->widget_position_for_document_point(QPoint(120, 80));  // off the shape
    const auto end = canvas->widget_position_for_document_point(entry.end);
    const auto hover = [&](QPoint position, bool queued) {
      auto* event = new QMouseEvent(QEvent::MouseMove, QPointF(position), QPointF(canvas->mapToGlobal(position)),
                                    Qt::NoButton, Qt::NoButton, Qt::NoModifier);
      if (queued) {
        QApplication::postEvent(canvas, event);
      } else {
        QApplication::sendEvent(canvas, event);
        delete event;
      }
    };
    for (const bool queued : {false, true}) {
      canvas->set_drag_move_coalescing_for_testing(queued ? CanvasWidget::DragMoveCoalescing::AllMoves
                                                          : CanvasWidget::DragMoveCoalescing::Default);
      hover(start, false);
      QApplication::processEvents();
      window.statusBar()->clearMessage();
      const auto before = canvas->render_cache_diagnostics().drag_moves_coalesced;
      for (int move = 1; move <= 30; ++move) {
        hover(start + (end - start) * move / 30, queued);
      }
      QApplication::processEvents();
      QApplication::processEvents();
      QApplication::processEvents();
      const auto coalesced = canvas->render_cache_diagnostics().drag_moves_coalesced - before;
      std::printf("  %s: %d of 30 %s hover moves coalesced; status '%s'\n", entry.action, coalesced,
                  queued ? "queued" : "sent", qPrintable(window.statusBar()->currentMessage()));
      CHECK(coalesced == (queued ? 29 : 0));
      // The newest move was applied: the hint is the one for where the pointer stopped.
      CHECK(window.statusBar()->currentMessage().contains(QString::fromLatin1(entry.hint)));
    }
    // A press applies the move recorded before it, so it acts where the pointer is.
    canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
    QApplication::processEvents();
    window.statusBar()->clearMessage();
    const auto replayed = canvas->render_cache_diagnostics().drag_moves_replayed;
    hover(start, false);  // applied, opens a pass
    hover(end, false);    // recorded
    CHECK(canvas->render_cache_diagnostics().drag_moves_replayed == replayed);
    CHECK(!window.statusBar()->currentMessage().contains(QString::fromLatin1(entry.hint)));
    send_mouse(*canvas, QEvent::MouseButtonPress, end, Qt::LeftButton, Qt::LeftButton);
    CHECK(canvas->render_cache_diagnostics().drag_moves_replayed == replayed + 1);
    send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(canvas->path_edit_selected_anchor_count() > 0);
    send_key(*canvas, Qt::Key_Escape);
    QApplication::processEvents();
  }
}

// GitHub #818: with a shape layer active, Path Select's options row holds the shape controls.
// A switch to another tool showed and hid them one at a time, each show laid the bar out at
// once, and every layout measured every tool's row again: about twenty full measures a
// switch, 150 ms on a laptop. The controls the refresh syncs by name were also searched for
// from the window, a walk over the Layers panel's rows first. One refresh now measures the
// rows once, finds its controls inside the bar, and leaves the bar laid out as a fresh layout
// would.
void ui_tool_switch_with_a_shape_layer_measures_the_options_bar_once() {
  VectorSettingsGuard settings_guard;
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_view_zoom_centered(1.0);
  (void)make_rect_shape_layer(window, *canvas, QPoint(300, 200), QPoint(520, 420));
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  click(*canvas, QPoint(410, 310));
  CHECK(canvas->path_edit_selected_anchor_count() > 0);
  auto* bar = window.findChild<QWidget*>(QStringLiteral("OptionsContent"));
  CHECK(bar != nullptr && bar->layout() != nullptr);
  if (bar == nullptr || bar->layout() == nullptr) {
    return;
  }
  const auto shown_controls = [bar] {
    std::vector<std::pair<QString, QRect>> shown;
    for (int index = 0; index < bar->layout()->count(); ++index) {
      if (auto* widget = bar->layout()->itemAt(index)->widget(); widget != nullptr && !widget->isHidden()) {
        shown.emplace_back(widget->objectName(), widget->geometry());
      }
    }
    return shown;
  };
  const auto path_select_row = shown_controls();
  std::uint64_t worst_measures = 0;
  for (const auto* other :
       {"toolMoveAction", "toolBrushAction", "toolRectAction", "toolDirectSelectAction", "toolTypeAction"}) {
    for (const auto* action : {other, "toolPathSelectAction"}) {
      const auto measured = patchy::ui::FlowLayout::rows_measured_for_testing();
      const auto searched = patchy::ui::options_bar_window_searches_for_testing();
      require_action(window, action)->trigger();
      QApplication::processEvents();
      const auto measures = patchy::ui::FlowLayout::rows_measured_for_testing() - measured;
      const auto searches = patchy::ui::options_bar_window_searches_for_testing() - searched;
      worst_measures = std::max(worst_measures, measures);
      if (measures > 6U || searches != 0U) {
        std::printf("[INFO] to %s: the rows measured %llu times, %llu searches from the window\n", action,
                    static_cast<unsigned long long>(measures), static_cast<unsigned long long>(searches));
      }
      // Two refreshes a switch (the canvas's tool callback and the action's own), each one
      // measure going in and one for the layout after it.
      CHECK(measures <= 6U);
      CHECK(searches == 0U);
      // What the swap left is what a layout from scratch gives.
      const auto after_switch = shown_controls();
      bar->layout()->invalidate();
      bar->layout()->activate();
      QApplication::processEvents();
      CHECK(shown_controls() == after_switch);
    }
    // Back on Path Select the row is the one it started with, control for control.
    CHECK(shown_controls() == path_select_row);
  }
  std::printf("  most row measures in one tool switch: %llu\n", static_cast<unsigned long long>(worst_measures));
}

#if defined(PATCHY_HAVE_QT_PDF)
// GitHub #818: what a pan, a scroll bar step, a wheel step, a pointer move and a tool switch
// cost on the reporter's Stamp page (375 layers, 344 of them shapes) with the Move tool, with
// Path Select and nothing selected, and with one of its shapes selected. Prints the timings.
// PATCHY_STAMP_PROBE_ZOOM sets the zoom, PATCHY_STAMP_PROBE_PPI the import resolution,
// PATCHY_STAMP_PROBE_POINT ("x,y", document pixels) the shape that is clicked and
// PATCHY_STAMP_PROBE_LIST lists the shapes low on the page.
void ui_pdf_local_stamp_path_select_view_costs_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  const auto fixture = QString::fromStdString(fixture_path.string());

  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 1000);
  QApplication::processEvents();
  const auto ppi = qEnvironmentVariable("PATCHY_STAMP_PROBE_PPI", QStringLiteral("300"));
  // Tool switches on the blank start document, for comparison with the page's.
  const auto time_switches = [&](const char* state) {
    for (const auto* other : {"toolMoveAction", "toolRectAction", "toolBrushAction", "toolHandAction"}) {
      double there = 0.0;
      double back = 0.0;
      const auto measured = patchy::ui::FlowLayout::rows_measured_for_testing();
      const auto searched = patchy::ui::options_bar_window_searches_for_testing();
      for (int round = 0; round < 5; ++round) {
        QElapsedTimer timer;
        timer.start();
        require_action(window, other)->trigger();
        QApplication::processEvents();
        there += static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
        timer.restart();
        require_action(window, "toolPathSelectAction")->trigger();
        QApplication::processEvents();
        back += static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
      }
      std::printf("  %-28s Path Select to %-16s %7.2f ms, back %7.2f ms; a switch measures the bar's rows %.1f "
                  "times and searches the window %.1f times\n",
                  state, other, there / 5.0, back / 5.0,
                  static_cast<double>(patchy::ui::FlowLayout::rows_measured_for_testing() - measured) / 10.0,
                  static_cast<double>(patchy::ui::options_bar_window_searches_for_testing() - searched) / 10.0);
    }
    std::fflush(stdout);
  };
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  time_switches("blank document:");
  {
    auto clicked = std::make_shared<bool>(false);
    auto step = std::make_shared<std::function<bool()>>();
    *step = [clicked, ppi] {
      auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
      if (dialog == nullptr) {
        return false;
      }
      auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
      auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
      auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
      auto* target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
      if (resolution == nullptr || mode == nullptr || import_button == nullptr || target == nullptr) {
        return false;
      }
      target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
      mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
      resolution->setCurrentText(ppi);
      import_button->click();
      *clicked = true;
      return true;
    };
    import_print_resolution_support::drive_modal_dialog(step);
    patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
    CHECK(*clicked);
  }
  auto* canvas = require_canvas(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));

  struct Shape {
    patchy::LayerId id{};
    std::string name;
    patchy::Rect bounds{};
    std::size_t subpaths{0};
    std::size_t anchors{0};
  };
  std::vector<Shape> shapes;
  std::size_t layer_count = 0;
  std::size_t anchor_total = 0;
  const std::function<void(const std::vector<patchy::Layer>&)> walk = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      ++layer_count;
      walk(layer.children());
      if (layer.vector_shape() == nullptr) {
        continue;
      }
      Shape shape;
      shape.id = layer.id();
      shape.name = layer.name();
      shape.bounds = layer.bounds();
      shape.subpaths = layer.vector_shape()->path.subpaths.size();
      for (const auto& subpath : layer.vector_shape()->path.subpaths) {
        shape.anchors += subpath.anchors.size();
      }
      anchor_total += shape.anchors;
      shapes.push_back(std::move(shape));
    }
  };
  walk(document.layers());
  std::printf("  document %dx%d, %zu layers, %zu shape layers holding %zu anchors\n", document.width(),
              document.height(), layer_count, shapes.size(), anchor_total);
  const bool list_shapes = qEnvironmentVariableIsSet("PATCHY_STAMP_PROBE_LIST");
  for (const auto& shape : shapes) {
    if (list_shapes && shape.bounds.y > document.height() * 6 / 10) {
      std::printf("    shape %llu '%s' at %d,%d %dx%d: %zu subpaths, %zu anchors\n",
                  static_cast<unsigned long long>(shape.id), shape.name.c_str(), shape.bounds.x, shape.bounds.y,
                  shape.bounds.width, shape.bounds.height, shape.subpaths, shape.anchors);
    }
  }
  // The clicked shape: the point given, else a letter-sized shape low on the page.
  std::optional<QPoint> click_point;
  const Shape* picked = nullptr;
  if (const auto parts = qEnvironmentVariable("PATCHY_STAMP_PROBE_POINT").split(QLatin1Char(','));
      parts.size() == 2) {
    click_point = QPoint(parts[0].toInt(), parts[1].toInt());
  }
  for (const auto& shape : shapes) {
    if (click_point.has_value()) {
      break;
    }
    if (shape.bounds.y > document.height() * 7 / 10 && shape.bounds.height > document.height() / 120 &&
        shape.bounds.height < document.height() / 25 && shape.bounds.width < document.width() / 25 &&
        (picked == nullptr || shape.bounds.x > picked->bounds.x)) {
      picked = &shape;
    }
  }
  CHECK(click_point.has_value() || picked != nullptr);
  if (!click_point.has_value() && picked == nullptr) {
    return;
  }
  const QPointF focus = click_point.has_value()
                            ? QPointF(*click_point)
                            : QPointF(picked->bounds.x + picked->bounds.width / 2.0,
                                      picked->bounds.y + picked->bounds.height / 2.0);
  bool zoom_ok = false;
  const double requested_zoom = qEnvironmentVariable("PATCHY_STAMP_PROBE_ZOOM").toDouble(&zoom_ok);
  const double zoom = zoom_ok && requested_zoom > 0.0 ? requested_zoom : 5.6;

  struct PaintCounter : QObject {
    int paints{0};
    bool eventFilter(QObject* watched, QEvent* event) override {
      if (event->type() == QEvent::Paint) {
        ++paints;
      }
      return QObject::eventFilter(watched, event);
    }
  };
  PaintCounter counter;
  canvas->installEventFilter(&counter);
  const auto settle = [&] {
    QElapsedTimer timer;
    timer.start();
    QApplication::processEvents();
    (void)process_events_until([&] { return canvas->render_settled() && !canvas->zoom_animation_active(); }, 20000);
    QApplication::processEvents();
    return static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
  };
  const auto require_tool = [&](const char* name) { require_action(window, name)->trigger(); };
  const auto reset_view = [&] {
    canvas->set_zoom(zoom);
    canvas->center_view_on_document_point(focus);
    (void)settle();
  };
  // `count` steps, each followed by the paint it asks for (what a user watches), then the same
  // steps sent back to back with one paint at the end (what a queue of pending input costs).
  const auto timed = [&](const std::string& label, int count, const std::function<void(int)>& send) {
    for (const bool queued : {false, true}) {
      reset_view();
      const auto rebuilds = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window);
      const auto replaced = patchy::ui::MainWindowTestAccess::layer_row_replace_count(window);
      const auto before = canvas->render_cache_diagnostics();
      counter.paints = 0;
      qint64 worst = 0;
      QElapsedTimer total;
      total.start();
      for (int index = 0; index < count; ++index) {
        QElapsedTimer one;
        one.start();
        send(index);
        if (!queued) {
          QApplication::processEvents();
        }
        worst = std::max(worst, one.nsecsElapsed());
      }
      const auto steps_ms = static_cast<double>(total.nsecsElapsed()) / 1.0e6;
      const auto settle_ms = settle();
      const auto after = canvas->render_cache_diagnostics();
      std::printf("  %-52s %3d steps %9.2f ms (%8.3f each, worst %8.3f), settle %8.2f ms, %3d paints, "
                  "full refreshes %d, patches %d, vector frames %d, panel rebuilds %llu, rows %llu\n",
                  (label + (queued ? " [queued]" : " [painted]")).c_str(), count, steps_ms,
                  steps_ms / std::max(1, count), static_cast<double>(worst) / 1.0e6, settle_ms, counter.paints,
                  after.full_refreshes - before.full_refreshes, after.partial_patches - before.partial_patches,
                  after.vector_preview_renders - before.vector_preview_renders,
                  static_cast<unsigned long long>(patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window) -
                                                  rebuilds),
                  static_cast<unsigned long long>(patchy::ui::MainWindowTestAccess::layer_row_replace_count(window) -
                                                  replaced));
      std::fflush(stdout);
    }
  };
  const auto raw_mouse = [&](QEvent::Type type, QPoint position, Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent event(type, QPointF(position), canvas->mapToGlobal(QPointF(position)), button, buttons,
                      Qt::NoModifier);
    QApplication::sendEvent(canvas, &event);
  };
  const auto raw_wheel = [&](int delta, Qt::KeyboardModifiers modifiers) {
    const QPoint at(canvas->width() / 2, canvas->height() / 2);
    QWheelEvent event(QPointF(at), QPointF(canvas->mapToGlobal(at)), QPoint(), QPoint(0, delta), Qt::NoButton,
                      modifiers, Qt::NoScrollPhase, false);
    QApplication::sendEvent(canvas, &event);
  };
  auto* horizontal_bar = canvas->findChild<QScrollBar*>(QStringLiteral("canvasHorizontalScrollBar"));
  CHECK(horizontal_bar != nullptr);
  if (horizontal_bar == nullptr) {
    return;
  }
  const auto run_view_actions = [&](const std::string& state) {
    const QPoint center(canvas->width() / 2, canvas->height() / 2);
    // Space and a drag: the hand.
    timed(state + ": pan drag (Space)", 60, [&](int index) {
      if (index == 0) {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
        QApplication::sendEvent(canvas, &press);
        raw_mouse(QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
      }
      raw_mouse(QEvent::MouseMove, center + QPoint((index % 30) * 4, (index % 20) * 3), Qt::NoButton,
                Qt::LeftButton);
      if (index == 59) {
        raw_mouse(QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
        QApplication::sendEvent(canvas, &release);
      }
    });
    timed(state + ": horizontal scroll bar", 60, [&](int index) {
      horizontal_bar->setValue(horizontal_bar->value() + (index < 30 ? 6 : -6));
    });
    timed(state + ": wheel scroll (Ctrl+wheel)", 40, [&](int index) {
      raw_wheel(index < 20 ? -120 : 120, Qt::ControlModifier);
    });
    timed(state + ": wheel zoom (Alt+wheel)", 16, [&](int index) {
      raw_wheel(index < 8 ? -120 : 120, Qt::AltModifier);
    });
    timed(state + ": pointer moves over the page", 200, [&](int index) {
      raw_mouse(QEvent::MouseMove, QPoint(canvas->width() / 5 + index * 3, canvas->height() / 4 + index), Qt::NoButton,
                Qt::NoButton);
    });
  };
  const auto select_shape = [&] {
    require_tool("toolPathSelectAction");
    reset_view();
    if (canvas->path_edit_selected_anchor_count() > 0) {
      return true;
    }
    std::vector<QPointF> tries;
    if (click_point.has_value()) {
      tries.push_back(QPointF(*click_point));
    } else {
      for (int row = 1; row < 8; ++row) {
        for (int column = 1; column < 8; ++column) {
          tries.push_back(QPointF(picked->bounds.x + picked->bounds.width * column / 8.0,
                                  picked->bounds.y + picked->bounds.height * row / 8.0));
        }
      }
    }
    for (const auto& point : tries) {
      click_widget_like_a_user(*canvas, canvas->widget_position_for_document_point(point.toPoint()));
      QApplication::processEvents();
      if (canvas->path_edit_selected_anchor_count() > 0) {
        (void)settle();
        std::printf("  Path Select picked a shape at %d,%d: %d anchors selected\n", point.toPoint().x(),
                    point.toPoint().y(), canvas->path_edit_selected_anchor_count());
        return true;
      }
    }
    return false;
  };

  std::printf("  zoom %.2f around %.0f,%.0f%s\n", zoom, focus.x(), focus.y(),
              picked != nullptr ? (" ('" + picked->name + "')").c_str() : "");
  require_tool("toolMoveAction");
  reset_view();
  run_view_actions("Move tool");
  require_tool("toolPathSelectAction");
  reset_view();
  CHECK(canvas->path_edit_selected_anchor_count() == 0);
  run_view_actions("Path Select, nothing selected");
  const bool selected = select_shape();
  CHECK(selected);
  if (!selected) {
    return;
  }
  run_view_actions("Path Select, shape selected");

  // Tool switches from Path Select and back, with the shape selected and after Escape.
  time_switches("the page, shape selected:");
  send_key(*canvas, Qt::Key_Escape);
  (void)settle();
  CHECK(canvas->path_edit_selected_anchor_count() == 0);
  time_switches("the page, nothing selected:");
  canvas->removeEventFilter(&counter);
}
#endif

}  // namespace

std::vector<patchy::test::TestCase> vector_path_edits_tests() {
  return {
      {"ui_direct_select_click_on_segment_adds_a_point", ui_direct_select_click_on_segment_adds_a_point},
      {"ui_path_weld_on_drag_merges_neighbours", ui_path_weld_on_drag_merges_neighbours},
      {"ui_path_align_shapes_inside_a_layer", ui_path_align_shapes_inside_a_layer},
      {"ui_path_split_shape_with_break_and_join", ui_path_split_shape_with_break_and_join},
      {"ui_path_merge_shapes_bakes_the_combine", ui_path_merge_shapes_bakes_the_combine},
      {"ui_path_merge_shapes_keeps_separate_shape_points", ui_path_merge_shapes_keeps_separate_shape_points},
      {"ui_path_weld_on_drag_joins_end_points", ui_path_weld_on_drag_joins_end_points},
      {"ui_path_break_several_points_renders_cleanly", ui_path_break_several_points_renders_cleanly},
      {"ui_path_point_commands_edit_menus_and_undo", ui_path_point_commands_edit_menus_and_undo},
      {"ui_path_join_end_points_connects_two_open_paths", ui_path_join_end_points_connects_two_open_paths},
      {"ui_path_components_cut_copy_paste_round_trip", ui_path_components_cut_copy_paste_round_trip},
      {"ui_path_components_color_and_move_to_new_layer", ui_path_components_color_and_move_to_new_layer},
      {"ui_path_select_hover_samples_only_shapes_near_the_pointer",
       ui_path_select_hover_samples_only_shapes_near_the_pointer},
      {"ui_path_select_hover_moves_coalesce", ui_path_select_hover_moves_coalesce},
      {"ui_tool_switch_with_a_shape_layer_measures_the_options_bar_once",
       ui_tool_switch_with_a_shape_layer_measures_the_options_bar_once},
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_local_stamp_path_select_view_costs_if_available",
       ui_pdf_local_stamp_path_select_view_costs_if_available},
#endif
  };
}
