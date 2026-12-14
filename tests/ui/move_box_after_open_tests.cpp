// The Move tool's transform box after a document opens (GitHub issue 785): the layer
// the open made active stays active, but the box stays hidden until the user picks a
// layer (canvas click, Layers panel row, Select > All Layers), takes the Move tool, or
// starts a move or transform. Every check reads the box the way a user meets it: the
// options bar's transform state, the resize cursor over a corner, and the pixels.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/script_engine.hpp"
#include "test_harness.hpp"
#include <QAction>
#include <QApplication>
#include <QColor>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QImage>
#include <QListWidget>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QTabWidget>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;

const QRect kRedBounds(48, 48, 96, 72);
const QRect kBlueBounds(264, 168, 120, 96);  // the top layer: the one an open makes active

// A white bottom layer, "Red" and "Blue" on top, written as a layered PSD.
QString write_layered_file(const QString& name) {
  const auto dir = QFileInfo(QStringLiteral("test-artifacts/move-box-after-open")).absoluteFilePath();
  CHECK(QDir().mkpath(dir));
  patchy::Document document(480, 360, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paper", solid_pixels(480, 360, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto add = [&document](const char* layer_name, QRect bounds, QColor color) {
    patchy::Layer layer(document.allocate_layer_id(), layer_name,
                        solid_pixels(bounds.width(), bounds.height(), patchy::PixelFormat::rgba8(), color));
    layer.set_bounds(patchy::Rect{bounds.x(), bounds.y(), bounds.width(), bounds.height()});
    document.add_layer(std::move(layer));
  };
  add("Red", kRedBounds, QColor(220, 40, 40));
  add("Blue", kBlueBounds, QColor(40, 90, 220));
  const auto path = dir + QLatin1Char('/') + name;
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(path));
  return path;
}

const patchy::Layer* layer_named(const patchy::Document& document, std::string_view name) {
  for (const auto& layer : document.layers()) {
    if (layer.name() == name) {
      return &layer;
    }
  }
  return nullptr;
}

QRect bounds_of(const patchy::Document& document, std::string_view name) {
  const auto* layer = layer_named(document, name);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return {};
  }
  const auto bounds = layer->bounds();
  return QRect(bounds.x, bounds.y, bounds.width, bounds.height);
}

bool is_resize_shape(Qt::CursorShape shape) {
  return shape == Qt::SizeHorCursor || shape == Qt::SizeVerCursor || shape == Qt::SizeFDiagCursor ||
         shape == Qt::SizeBDiagCursor;
}

// A window with the Move tool active before anything opens, as in the report.
struct MoveWindow {
  patchy::ui::MainWindow window;

  MoveWindow() {
    show_window(window);  // holds the suite's default document, so the tool has a canvas
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
  }

  // File > Open on a fresh copy of the layered file; returns the new document's canvas.
  patchy::ui::CanvasWidget& open(const QString& name) {
    MainWindowTestAccess::open_document_path(window, write_layered_file(name));
    QApplication::processEvents();
    auto* canvas = require_canvas(window);
    CHECK(canvas->tool() == patchy::ui::CanvasTool::Move);
    canvas->set_snap_enabled(false);
    canvas->set_auto_select_layer(true);
    QApplication::processEvents();
    return *canvas;
  }

  patchy::Document& document() { return MainWindowTestAccess::document(window); }

  // The open keeps a layer active (the top one), box or no box.
  void expect_top_layer_active() {
    const auto* blue = layer_named(std::as_const(document()), "Blue");
    CHECK(blue != nullptr);
    CHECK(blue != nullptr && std::as_const(document()).active_layer_id() == blue->id());
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    CHECK(layer_list != nullptr && layer_list->selectedItems().size() == 1);
    CHECK(layer_list != nullptr && require_layer_item(*layer_list, QStringLiteral("Blue"))->isSelected());
  }
};

// The box around `bounds`: the options bar has its transform state and the bottom-right
// corner shows a resize cursor (the Move tool's own cursors are never a resize shape).
bool box_shown(patchy::ui::CanvasWidget& canvas, QRect bounds) {
  const auto corner = canvas.widget_position_for_document_point(QPoint(bounds.right() + 1, bounds.bottom() + 1));
  send_mouse(canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();
  const bool cursor = is_resize_shape(canvas.cursor().shape());
  const bool state = canvas.transform_controls_state().has_value();
  CHECK(cursor == state);
  return cursor && state;
}

QImage grab_without_pointer(patchy::ui::CanvasWidget& canvas) {
  send_mouse(canvas, QEvent::MouseMove, QPoint(2, 2), Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();
  return canvas.grab().toImage();
}

void click(patchy::ui::CanvasWidget& canvas, QPoint document_point) {
  const auto position = canvas.widget_position_for_document_point(document_point);
  send_mouse(canvas, QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

void ui_move_box_hidden_after_open_until_layer_pick() {
  MoveWindow scene;
  auto& canvas = scene.open(QStringLiteral("click.psd"));
  scene.expect_top_layer_active();
  CHECK(canvas.show_transform_controls());
  // The review shot comes first so a build that still shows the box records it too.
  (void)grab_without_pointer(canvas);
  save_widget_artifact("ui_issue_785_after_open", scene.window);

  // Nothing is drawn: the canvas looks as it does with Transform Controls off.
  CHECK(!box_shown(canvas, kBlueBounds));
  const auto hidden = grab_without_pointer(canvas);
  canvas.set_show_transform_controls(false);
  const auto controls_off = grab_without_pointer(canvas);
  canvas.set_show_transform_controls(true);
  CHECK(hidden == controls_off);
  CHECK(grab_without_pointer(canvas) == hidden);

  // A click on the layer picks it, and the box is there from then on.
  click(canvas, kBlueBounds.center());
  scene.expect_top_layer_active();
  CHECK(box_shown(canvas, kBlueBounds));
  CHECK(grab_without_pointer(canvas) != hidden);
  CHECK(bounds_of(scene.document(), "Blue") == kBlueBounds);  // the click moved nothing
  save_widget_artifact("ui_issue_785_after_layer_click", scene.window);

  // Once shown it behaves as before: another layer, then the first again.
  click(canvas, kRedBounds.center());
  CHECK(box_shown(canvas, kRedBounds));
  click(canvas, kBlueBounds.center());
  CHECK(box_shown(canvas, kBlueBounds));

  // A click on the other layer straight after an open picks that one.
  auto& second = scene.open(QStringLiteral("click-other.psd"));
  CHECK(!box_shown(second, kBlueBounds));
  click(second, kRedBounds.center());
  CHECK(box_shown(second, kRedBounds));
}

void ui_move_box_after_open_shows_for_layers_panel_picks() {
  MoveWindow scene;
  auto* layer_list = scene.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  // A click on the row that is already selected changes no selection, and is still a pick.
  auto& canvas = scene.open(QStringLiteral("panel-same-row.psd"));
  CHECK(!box_shown(canvas, kBlueBounds));
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Blue"), QStringLiteral("layerContentThumbnail"));
  scene.expect_top_layer_active();
  CHECK(box_shown(canvas, kBlueBounds));

  // Another row.
  auto& other = scene.open(QStringLiteral("panel-other-row.psd"));
  CHECK(!box_shown(other, kBlueBounds));
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Red"), QStringLiteral("layerContentThumbnail"));
  CHECK(box_shown(other, kRedBounds));

  // Select > All Layers.
  auto& all = scene.open(QStringLiteral("panel-all-layers.psd"));
  CHECK(!box_shown(all, kBlueBounds));
  require_hotkey_action(scene.window, QStringLiteral("select.all_layers"))->trigger();
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() >= 2);
  CHECK(all.transform_controls_state().has_value());

  // Escape deselects as always (nothing to frame), and the next row click frames its layer.
  auto& escaped = scene.open(QStringLiteral("panel-escape.psd"));
  CHECK(!box_shown(escaped, kBlueBounds));
  send_key(escaped, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().isEmpty());
  CHECK(!std::as_const(scene.document()).active_layer_id().has_value());
  CHECK(!box_shown(escaped, kBlueBounds));
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Blue"), QStringLiteral("layerContentThumbnail"));
  CHECK(box_shown(escaped, kBlueBounds));
}

void ui_move_drag_and_transform_work_right_after_open() {
  MoveWindow scene;

  // Auto-Select off: a drag from anywhere moves the layer the open made active.
  auto& canvas = scene.open(QStringLiteral("drag-anywhere.psd"));
  canvas.set_auto_select_layer(false);
  CHECK(!box_shown(canvas, kBlueBounds));
  const auto depth = MainWindowTestAccess::active_session_undo_depth(scene.window);
  drag(canvas, canvas.widget_position_for_document_point(QPoint(30, 300)),
       canvas.widget_position_for_document_point(QPoint(55, 310)));
  QApplication::processEvents();
  const auto moved = kBlueBounds.translated(25, 10);
  CHECK(bounds_of(scene.document(), "Blue") == moved);
  CHECK(bounds_of(scene.document(), "Red") == kRedBounds);
  CHECK(MainWindowTestAccess::active_session_undo_depth(scene.window) == depth + 1);
  CHECK(box_shown(canvas, moved));

  // Auto-Select on: a drag that starts on the layer moves it.
  auto& picked = scene.open(QStringLiteral("drag-on-layer.psd"));
  CHECK(!box_shown(picked, kBlueBounds));
  drag(picked, picked.widget_position_for_document_point(kBlueBounds.center()),
       picked.widget_position_for_document_point(kBlueBounds.center() + QPoint(-30, -20)));
  QApplication::processEvents();
  CHECK(bounds_of(scene.document(), "Blue") == kBlueBounds.translated(-30, -20));
  CHECK(box_shown(picked, kBlueBounds.translated(-30, -20)));

  // The corner of the hidden box is no handle: a press there resizes nothing.
  auto& corner = scene.open(QStringLiteral("drag-hidden-corner.psd"));
  corner.set_auto_select_layer(false);
  const QPoint bottom_right(kBlueBounds.right() + 1, kBlueBounds.bottom() + 1);
  drag(corner, corner.widget_position_for_document_point(bottom_right),
       corner.widget_position_for_document_point(bottom_right + QPoint(12, 8)));
  QApplication::processEvents();
  CHECK(!corner.free_transform_active());
  CHECK(bounds_of(scene.document(), "Blue") == kBlueBounds.translated(12, 8));  // moved, same size

  // Free Transform starts on the active layer; after it the box stays.
  auto& transformed = scene.open(QStringLiteral("free-transform.psd"));
  CHECK(!box_shown(transformed, kBlueBounds));
  require_hotkey_action(scene.window, QStringLiteral("edit.free_transform"))->trigger();
  QApplication::processEvents();
  CHECK(transformed.free_transform_active());
  const auto state = transformed.transform_controls_state();
  CHECK(state.has_value() && state->active);
  send_key(transformed, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!transformed.free_transform_active());
  CHECK(bounds_of(scene.document(), "Blue") == kBlueBounds);
  CHECK(box_shown(transformed, kBlueBounds));

  // An arrow key nudges the active layer.
  auto& nudged = scene.open(QStringLiteral("nudge.psd"));
  CHECK(!box_shown(nudged, kBlueBounds));
  nudged.setFocus();
  send_key(nudged, Qt::Key_Right);
  QApplication::processEvents();
  CHECK(bounds_of(scene.document(), "Blue") == kBlueBounds.translated(1, 0));
  CHECK(box_shown(nudged, kBlueBounds.translated(1, 0)));

  // Taking the Move tool again asks for its box.
  auto& retaken = scene.open(QStringLiteral("tool.psd"));
  CHECK(!box_shown(retaken, kBlueBounds));
  require_action_by_text(scene.window, QStringLiteral("Brush"))->trigger();
  require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(box_shown(retaken, kBlueBounds));
}

void ui_move_box_after_open_survives_undo_tabs_and_reopen() {
  MoveWindow scene;
  auto* tabs = scene.window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);

  // An edit made without picking anything, its undo and its redo leave the box hidden:
  // history swaps the document under the canvas and the panel re-selects the same layer.
  auto& first = scene.open(QStringLiteral("undo.psd"));
  const auto first_tab = tabs->currentIndex();
  CHECK(!box_shown(first, kBlueBounds));
  require_hotkey_action(scene.window, QStringLiteral("select.all"))->trigger();
  QApplication::processEvents();
  CHECK(first.selected_document_rect().has_value());
  CHECK(!box_shown(first, kBlueBounds));
  MainWindowTestAccess::undo(scene.window);
  QApplication::processEvents();
  CHECK(!first.selected_document_rect().has_value());
  scene.expect_top_layer_active();
  CHECK(!box_shown(first, kBlueBounds));
  MainWindowTestAccess::redo(scene.window);
  QApplication::processEvents();
  CHECK(!box_shown(first, kBlueBounds));
  MainWindowTestAccess::undo(scene.window);
  QApplication::processEvents();

  // Each document keeps its own state across tab switches.
  click(first, kBlueBounds.center());
  CHECK(box_shown(first, kBlueBounds));
  auto& second = scene.open(QStringLiteral("tab.psd"));
  const auto second_tab = tabs->currentIndex();
  CHECK(second_tab != first_tab);
  CHECK(!box_shown(second, kBlueBounds));
  tabs->setCurrentIndex(first_tab);
  QApplication::processEvents();
  CHECK(require_canvas(scene.window) == &first);
  CHECK(box_shown(first, kBlueBounds));
  tabs->setCurrentIndex(second_tab);
  QApplication::processEvents();
  CHECK(require_canvas(scene.window) == &second);
  scene.expect_top_layer_active();
  CHECK(!box_shown(second, kBlueBounds));

  // A shown box stays through undo and redo of a move.
  click(second, kBlueBounds.center());
  CHECK(box_shown(second, kBlueBounds));
  drag(second, second.widget_position_for_document_point(kBlueBounds.center()),
       second.widget_position_for_document_point(kBlueBounds.center() + QPoint(10, 10)));
  QApplication::processEvents();
  CHECK(box_shown(second, kBlueBounds.translated(10, 10)));
  MainWindowTestAccess::undo(scene.window);
  QApplication::processEvents();
  CHECK(bounds_of(scene.document(), "Blue") == kBlueBounds);
  CHECK(box_shown(second, kBlueBounds));
  MainWindowTestAccess::redo(scene.window);
  QApplication::processEvents();
  CHECK(box_shown(second, kBlueBounds.translated(10, 10)));

  // File > Revert reads the file again (a new canvas in the same tab): as after an open.
  auto& third = scene.open(QStringLiteral("revert.psd"));
  click(third, kBlueBounds.center());
  CHECK(box_shown(third, kBlueBounds));
  auto* revert = require_action(scene.window, "fileRevertAction");
  CHECK(revert->isEnabled());
  if (revert->isEnabled()) {
    revert->trigger();
    QApplication::processEvents();
    auto* reverted = require_canvas(scene.window);
    reverted->set_snap_enabled(false);
    reverted->set_auto_select_layer(true);
    scene.expect_top_layer_active();
    CHECK(!box_shown(*reverted, kBlueBounds));
    click(*reverted, kBlueBounds.center());
    CHECK(box_shown(*reverted, kBlueBounds));
  }

  // File > New goes the same way. Its Background takes no box either way, so the canvas
  // is asked directly; a layer added there is a new selection, which shows the box.
  MainWindowTestAccess::create_document(scene.window, 96, 64);
  QApplication::processEvents();
  auto* fresh = require_canvas(scene.window);
  CHECK(fresh->tool() == patchy::ui::CanvasTool::Move);
  CHECK(fresh->move_transform_box_awaits_layer_pick());
  CHECK(!first.move_transform_box_awaits_layer_pick());
}

// The reporter's launch: Move is the stored tool, so the first document's canvas gets it
// from the startup settings load rather than from a tool the window already had.
void ui_move_box_hidden_for_first_document_with_stored_move_tool() {
  SettingsValueRestorer saved_tool(QStringLiteral("tools/activeTool"));
  patchy::ui::app_settings().setValue(QStringLiteral("tools/activeTool"), QStringLiteral("tools.move"));

  patchy::ui::MainWindow window;
  show_window_empty(window);
  MainWindowTestAccess::open_document_path(window, write_layered_file(QStringLiteral("first-document.psd")));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Move);
  canvas->set_snap_enabled(false);
  canvas->set_auto_select_layer(true);
  CHECK(canvas->show_transform_controls());
  CHECK(!box_shown(*canvas, kBlueBounds));
  click(*canvas, kBlueBounds.center());
  CHECK(box_shown(*canvas, kBlueBounds));
}

// --- The active layer's text boundary after an open (GitHub issue 785 follow-up) ---

// Writes a PSD whose top layer is text on a closed oval ("Ring") or area text in a
// rectangle ("Frame"), through the scripting API, and closes the scripted document.
QString write_text_boundary_file(patchy::ui::MainWindow& window, const QString& name, bool area) {
  const auto dir = QFileInfo(QStringLiteral("test-artifacts/move-box-after-open")).absoluteFilePath();
  CHECK(QDir().mkpath(dir));
  const auto path = dir + QLatin1Char('/') + name;
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = "move-box-text-boundary";
  options.unattended = true;
  const auto source =
      QStringLiteral(
          "var d=app.newDocument(480,360);"
          "var ring={subpaths:[{closed:true,anchors:["
          "{x:240,y:60,inX:173.7,inY:60,outX:306.3,outY:60},"
          "{x:400,y:180,inX:400,inY:113.7,outX:400,outY:246.3},"
          "{x:240,y:300,inX:306.3,inY:300,outX:173.7,outY:300},"
          "{x:80,y:180,inX:80,inY:246.3,outX:80,outY:113.7}]}]};"
          "var frame={subpaths:[{closed:true,anchors:[{x:60,y:60},{x:420,y:60},{x:420,y:300},{x:60,y:300}]}]};"
          "var t=%1?d.addTextLayer('Fresh greens and sunflowers. '.repeat(6),{font:'Arial',size:22,area:frame})"
          ":d.addTextLayer('MIDORI ORGANICS FRESH FROM THE FIELD',{font:'Arial',size:26,path:ring});"
          "t.name=%2;"
          "if(!d.saveAs(%3))throw Error('save');d.close();")
          .arg(area ? QStringLiteral("true") : QStringLiteral("false"),
               area ? QStringLiteral("'Frame'") : QStringLiteral("'Ring'"),
               QStringLiteral("'") + QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')) + QStringLiteral("'"));
  const bool started = host.run_source(source, options);
  CHECK(started);
  QElapsedTimer timer;
  timer.start();
  while (host.run_active() && timer.elapsed() < 30000) {
    QApplication::processEvents(QEventLoop::AllEvents, 10);
  }
  CHECK(!host.run_active());
  if (host.last_run_had_error()) {
    for (const auto& message : host.message_backlog()) {
      std::fprintf(stderr, "%s\n", message.toUtf8().constData());
    }
  }
  CHECK(!host.last_run_had_error());
  return path;
}

// Whether the canvas draws the targeted path outline: the canvas with View > Show >
// Target Path on differs from the same canvas with it off.
bool text_boundary_drawn(patchy::ui::CanvasWidget& canvas) {
  const auto shown = grab_without_pointer(canvas);
  canvas.set_target_path_visible(false);
  const auto hidden = grab_without_pointer(canvas);
  canvas.set_target_path_visible(true);
  QApplication::processEvents();
  return shown != hidden;
}

struct TextBoundaryWindow {
  MoveWindow scene;
  QString ring_file;
  QString frame_file;

  TextBoundaryWindow() {
    scene.window.set_cli_automation_mode(true);  // the scripts' missing-font substitution
    ring_file = write_text_boundary_file(scene.window, QStringLiteral("text-on-path.psd"), false);
    frame_file = write_text_boundary_file(scene.window, QStringLiteral("area-text.psd"), true);
    // The scripted documents are gone; Move is the tool, as in the report.
    require_action_by_text(scene.window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
  }

  patchy::ui::CanvasWidget& open(const QString& file) {
    MainWindowTestAccess::open_document_path(scene.window, file);
    QApplication::processEvents();
    auto* canvas = require_canvas(scene.window);
    CHECK(canvas->tool() == patchy::ui::CanvasTool::Move);
    canvas->set_snap_enabled(false);
    canvas->set_auto_select_layer(false);
    // The open targets the top layer's own boundary row, as it always has.
    MainWindowTestAccess::refresh_paths_panel(scene.window);
    QApplication::processEvents();
    CHECK(canvas->panel_path_targeted());
    CHECK(canvas->text_area_edit_target_path() != nullptr);
    CHECK(canvas->move_transform_box_awaits_layer_pick());
    return *canvas;
  }
};

void ui_move_box_after_open_hides_the_text_boundary_until_a_pick() {
  TextBoundaryWindow fixture;
  auto& window = fixture.scene.window;
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }

  // Text on a path: no box and no contour after the open; the review shot comes first.
  auto& ring = fixture.open(fixture.ring_file);
  (void)grab_without_pointer(ring);
  save_widget_artifact("ui_issue_785_text_boundary_after_open", window);
  CHECK(!text_boundary_drawn(ring));
  // A Layers row pick brings back both.
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Ring"), QStringLiteral("layerContentThumbnail"));
  CHECK(!ring.move_transform_box_awaits_layer_pick());
  CHECK(text_boundary_drawn(ring));
  save_widget_artifact("ui_issue_785_text_boundary_after_layer_pick", window);

  // Taking a path tool shows the contour, and it stays when Move comes back.
  auto& pen = fixture.open(fixture.ring_file);
  CHECK(!text_boundary_drawn(pen));
  require_action(window, "toolPenAction")->trigger();
  QApplication::processEvents();
  CHECK(text_boundary_drawn(pen));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(text_boundary_drawn(pen));

  // A canvas click is a pick too.
  auto& clicked = fixture.open(fixture.ring_file);
  CHECK(!text_boundary_drawn(clicked));
  click(clicked, QPoint(240, 180));
  CHECK(text_boundary_drawn(clicked));

  // So is a click on the boundary's own row in the Paths panel.
  auto& row = fixture.open(fixture.ring_file);
  CHECK(!text_boundary_drawn(row));
  auto* paths = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths != nullptr && paths->count() >= 1);
  if (paths != nullptr && paths->count() >= 1) {
    click_widget_like_a_user(*paths->viewport(), paths->visualItemRect(paths->item(0)).center());
    QApplication::processEvents();
    CHECK(paths->item(0)->text() == QStringLiteral("Ring Text Boundary"));
    CHECK(text_boundary_drawn(row));
  }

  // Area text follows the same rule.
  auto& frame = fixture.open(fixture.frame_file);
  CHECK(!text_boundary_drawn(frame));
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Frame"), QStringLiteral("layerContentThumbnail"));
  CHECK(text_boundary_drawn(frame));
}

}  // namespace

std::vector<patchy::test::TestCase> move_box_after_open_tests() {
  return {
      {"ui_move_box_hidden_after_open_until_layer_pick", ui_move_box_hidden_after_open_until_layer_pick},
      {"ui_move_box_after_open_shows_for_layers_panel_picks", ui_move_box_after_open_shows_for_layers_panel_picks},
      {"ui_move_drag_and_transform_work_right_after_open", ui_move_drag_and_transform_work_right_after_open},
      {"ui_move_box_after_open_survives_undo_tabs_and_reopen", ui_move_box_after_open_survives_undo_tabs_and_reopen},
      {"ui_move_box_hidden_for_first_document_with_stored_move_tool",
       ui_move_box_hidden_for_first_document_with_stored_move_tool},
      {"ui_move_box_after_open_hides_the_text_boundary_until_a_pick",
       ui_move_box_after_open_hides_the_text_boundary_until_a_pick},
  };
}
