// Esc during the drag that draws a gradient, a line or a shape (GitHub issue 762 follow-up,
// docs/tools.md, "Esc during a drag"): the drag is dropped, everything is as it was before the
// press, and the rest of the drag, button still down, is nobody's.
#include "core/document.hpp"
#include "core/document_channel.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_shape.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "smart_filter_test_support.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QComboBox>
#include <QFocusEvent>
#include <QImage>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QTabletEvent>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;

// What a drag draws on.
enum class Target { Content, LayerMask, Channel, QuickMask, SmartFilterMask };

const char* name_of(Target target) {
  switch (target) {
    case Target::Content:
      return "layer";
    case Target::LayerMask:
      return "layer mask";
    case Target::Channel:
      return "channel";
    case Target::QuickMask:
      return "Quick Mask";
    case Target::SmartFilterMask:
      return "Smart Filter mask";
  }
  return "";
}

// One of the drags: the tool, and its Mode combo's entry (Shape, Path, Pixels; Pixels, Fill Layer
// for the Gradient tool).
struct DrawingDrag {
  const char* name;
  const char* action;
  int mode;
  bool pixel_shapes_pend{true};  // off: the shape is painted at the release, as before issue 716
};

constexpr int kShapeMode = 0;
constexpr int kPathMode = 1;
constexpr int kPixelsMode = 2;
constexpr int kGradientPixels = 0;
constexpr int kGradientFillLayer = 1;

std::vector<DrawingDrag> every_drawing_drag() {
  std::vector<DrawingDrag> drags{{"Gradient, Pixels", "toolGradientAction", kGradientPixels},
                                 {"Gradient, Fill Layer", "toolGradientAction", kGradientFillLayer}};
  struct ToolName {
    const char* name;
    const char* action;
  };
  for (const auto& tool : {ToolName{"Line", "toolLineAction"}, ToolName{"Rectangle", "toolRectAction"},
                           ToolName{"Ellipse", "toolEllipseAction"}, ToolName{"Polygon", "toolPolygonAction"},
                           ToolName{"Custom Shape", "toolCustomShapeAction"}}) {
    for (const int mode : {kShapeMode, kPathMode, kPixelsMode}) {
      drags.push_back({tool.name, tool.action, mode});
    }
  }
  drags.push_back({"Rectangle painted at the release", "toolRectAction", kPixelsMode, false});
  drags.push_back({"Polygon painted at the release", "toolPolygonAction", kPixelsMode, false});
  return drags;
}

struct EscapeSettingsGuard {
  VectorSettingsGuard vector;
  SettingsValueRestorer active_tool{QStringLiteral("tools/activeTool")};
  SettingsValueRestorer gradient_mode{QStringLiteral("tools/gradientMode")};
  SettingsValueRestorer gradient_method{QStringLiteral("tools/gradientMethod")};
  SettingsValueRestorer gradient_stops{QStringLiteral("tools/gradientStops")};
  SettingsValueRestorer gradient_custom{QStringLiteral("tools/gradientUseCustomStops")};
  SettingsValueRestorer gradient_definition{QStringLiteral("tools/gradientDefinition")};
};

void pick(patchy::ui::MainWindow& window, const DrawingDrag& drawing) {
  auto* const canvas = require_canvas(window);
  require_action(window, drawing.action)->trigger();
  QApplication::processEvents();
  const bool gradient = std::string_view(drawing.action) == "toolGradientAction";
  auto* mode =
      window.findChild<QComboBox*>(gradient ? QStringLiteral("gradientModeCombo") : QStringLiteral("vectorModeCombo"));
  CHECK(mode != nullptr);
  if (mode != nullptr) {
    mode->setCurrentIndex(drawing.mode);
  }
  QApplication::processEvents();
  canvas->set_pixel_shapes_stay_pending(drawing.pixel_shapes_pend);
  if (gradient) {
    canvas->set_gradient_method(patchy::GradientMethod::Linear);
    canvas->set_gradient_opacity(100);
    canvas->set_gradient_reverse(false);
    canvas->set_gradient_stops(std::vector<patchy::GradientStop>{
        patchy::GradientStop{0.0F, patchy::EditColor{0, 0, 0, 255}},
        patchy::GradientStop{1.0F, patchy::EditColor{255, 255, 255, 255}}});
  }
  if (canvas->tool() == CanvasTool::CustomShape && canvas->custom_shape_path() == nullptr) {
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Ellipse;
    params.right = 1.0;
    params.bottom = 1.0;
    auto path = std::make_shared<patchy::VectorPath>();
    path->subpaths = patchy::generate_live_shape_subpaths(params);
    canvas->set_custom_shape_path(std::move(path));
  }
  // The shapes paint in the foreground's gray (a style with no paint of its own), not in the options
  // bar's fill: that is black, which changes nothing on a Quick Mask with no selection.
  auto style = canvas->shape_pixel_style();
  style.fill_paint.reset();
  style.stroke_paint.reset();
  canvas->set_shape_pixel_style(style);
  canvas->set_primary_color(QColor(70, 70, 70));
}

std::string digest(std::span<const std::uint8_t> bytes) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (const auto byte : bytes) {
    hash = (hash ^ byte) * 1099511628211ULL;
  }
  return std::to_string(bytes.size()) + ":" + std::to_string(hash);
}

void note_layers(const std::vector<patchy::Layer>& layers, const std::string& prefix,
                 std::map<std::string, std::string>& facts) {
  facts[prefix + "layers"] = std::to_string(layers.size());
  for (std::size_t index = 0; index < layers.size(); ++index) {
    const auto& layer = layers[index];
    const auto key = prefix + std::to_string(index);
    const auto bounds = layer.bounds();
    facts[key] = layer.name() + " " + std::to_string(bounds.x) + "," + std::to_string(bounds.y) + " " +
                 std::to_string(bounds.width) + "x" + std::to_string(bounds.height) + " " +
                 digest(layer.pixels().data());
    if (layer.mask().has_value()) {
      const auto mask_bounds = layer.mask()->bounds;
      facts[key + " mask"] = std::to_string(mask_bounds.x) + "," + std::to_string(mask_bounds.y) + " " +
                             std::to_string(mask_bounds.width) + "x" + std::to_string(mask_bounds.height) + " " +
                             digest(layer.mask()->pixels.data());
    }
    if (layer.smart_filter_stack() != nullptr) {
      facts[key + " filter mask"] = digest(layer.smart_filter_stack()->mask.pixels.data());
    }
    note_layers(layer.children(), key + "/", facts);
  }
}

// Everything a drag could leave behind: the document, the masks being edited, the history and the
// saved state, and the picture on screen.
struct DragState {
  std::map<std::string, std::string> facts;
  QImage picture;
};

DragState drag_state(patchy::ui::MainWindow& window) {
  auto* const canvas = require_canvas(window);
  for (int wait = 0; wait < 400; ++wait) {
    canvas->repaint();
    QApplication::processEvents();
    if (canvas->render_settled()) {
      break;
    }
  }
  DragState state;
  auto& facts = state.facts;
  const auto& document = std::as_const(MainWindowTestAccess::document(window));
  note_layers(document.layers(), "layer ", facts);
  for (const auto& channel : document.channels()) {
    facts["channel " + channel.name()] = digest(channel.pixels().data());
  }
  facts["paths"] = std::to_string(document.paths().size());
  facts["active layer"] = std::to_string(document.active_layer_id().value_or(0));
  facts["quick mask"] = canvas->quick_mask_active() ? digest(canvas->quick_mask_pixels().data()) : "off";
  facts["edited filter mask"] =
      canvas->editing_smart_filter_mask() ? digest(canvas->smart_filter_mask_pixels().data()) : "none";
  facts["edit target"] = std::to_string(static_cast<int>(canvas->layer_edit_target()));
  facts["pending shape"] = canvas->has_pending_pixel_shape() ? "yes" : "no";
  facts["gradient preview"] = canvas->gradient_fill_view_preview_shown() ? "shown" : "none";
  facts["undo steps"] = std::to_string(MainWindowTestAccess::active_session_undo_depth(window));
  facts["redo steps"] = std::to_string(MainWindowTestAccess::active_session_redo_depth(window));
  facts["history label"] = MainWindowTestAccess::current_history_label(window).toStdString();
  facts["unsaved changes"] = MainWindowTestAccess::active_session_is_modified(window) ? "yes" : "no";
  state.picture = render_widget_image(*canvas);
  return state;
}

// Prints what differs. The picture counts as one fact.
bool same_state(const DragState& expected, const DragState& actual, const std::string& when) {
  bool same = true;
  auto keys = expected.facts;
  keys.insert(actual.facts.begin(), actual.facts.end());
  for (const auto& [key, unused] : keys) {
    const auto before = expected.facts.find(key);
    const auto after = actual.facts.find(key);
    const auto was = before == expected.facts.end() ? std::string("missing") : before->second;
    const auto is = after == actual.facts.end() ? std::string("missing") : after->second;
    if (was != is) {
      std::printf("[INFO] %s: %s was \"%.90s\", is \"%.90s\"\n", when.c_str(), key.c_str(), was.c_str(), is.c_str());
      same = false;
    }
  }
  if (expected.picture != actual.picture) {
    const auto bounds = image_mismatch_bounds_rgba(expected.picture, actual.picture).value_or(QRect());
    std::printf("[INFO] %s: the picture differs in %d,%d %dx%d\n", when.c_str(), bounds.x(), bounds.y(),
                bounds.width(), bounds.height());
    same = false;
  }
  return same;
}

// A 40 x 40 document with something for every target: the committed Smart Filter fixture with a
// saved channel and a masked pixel layer "Paint" on top.
patchy::Document document_with_every_target() {
  auto document = patchy::psd::DocumentIo::read_file(
      patchy::test::committed_psd_fixture_path("photoshop-smart-filter-model.psd"));
  const auto width = document.width();
  const auto height = document.height();
  patchy::PixelBuffer channel(width, height, patchy::PixelFormat::gray8());
  channel.clear(200);
  const auto channel_id = document.allocate_channel_id();
  document.add_channel(
      patchy::DocumentChannel(channel_id, "Saved", patchy::DocumentChannelKind::Alpha, std::move(channel)));
  auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(60, 140, 200));
  fill_pixel_rect(pixels, QRect(0, 0, width / 2, height / 2), QColor(230, 180, 60));
  patchy::Layer paint(document.allocate_layer_id(), "Paint", std::move(pixels));
  patchy::LayerMask mask;
  mask.bounds = patchy::Rect::from_size(width, height);
  mask.pixels = patchy::PixelBuffer(width, height, patchy::PixelFormat::gray8());
  mask.pixels.clear(220);
  paint.set_mask(std::move(mask));
  const auto paint_id = std::as_const(paint).id();
  document.add_layer(std::move(paint));
  document.set_active_layer(paint_id);
  return document;
}

constexpr const char* kFilterLayer = "Layer mask plus Smart Filter mask";

// Makes `target` what the tools draw on, in a session whose tools draw on the layer.
void choose_target(patchy::ui::MainWindow& window, Target target) {
  auto* const canvas = require_canvas(window);
  auto* layers = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* channels = window.findChild<QListWidget*>(QStringLiteral("channelList"));
  CHECK(layers != nullptr && channels != nullptr);
  if (layers == nullptr || channels == nullptr) {
    return;
  }
  switch (target) {
    case Target::Content:
      break;
    case Target::LayerMask:
      canvas->set_layer_edit_target(CanvasWidget::LayerEditTarget::Mask);
      CHECK(canvas->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask);
      break;
    case Target::Channel:
      channels->setCurrentItem(require_layer_item(*channels, QStringLiteral("Saved")));
      QApplication::processEvents();
      CHECK(canvas->layer_edit_target() == CanvasWidget::LayerEditTarget::DocumentChannel);
      break;
    case Target::QuickMask:
      canvas->set_quick_mask_active(true);
      CHECK(canvas->quick_mask_active());
      break;
    case Target::SmartFilterMask:
      select_named_layer(window, QString::fromLatin1(kFilterLayer));
      layers->scrollToItem(require_layer_item(*layers, QString::fromLatin1(kFilterLayer)));
      QApplication::processEvents();
      click_layer_row_thumbnail(*layers, QString::fromLatin1(kFilterLayer),
                                QStringLiteral("layerSmartFilterMaskThumbnail"));
      CHECK(canvas->editing_smart_filter_mask());
      break;
  }
  QApplication::processEvents();
}

// One undone step (Redo has something to lose) in a session that counts as saved.
void undo_one_step(patchy::ui::MainWindow& window) {
  MainWindowTestAccess::push_undo_snapshot(window, QStringLiteral("Undone Step"));
  MainWindowTestAccess::undo(window);
  MainWindowTestAccess::mark_active_session_saved(window);
  QApplication::processEvents();
}

// A fresh session with one undone step that counts as saved, and the edit target `target`.
void open_scene(patchy::ui::MainWindow& window, const patchy::Document& document, Target target) {
  window.add_document_session(document, QStringLiteral("Escape"));
  QApplication::processEvents();
  auto* const canvas = require_canvas(window);
  canvas->set_selection_dash_offset_for_testing(0);
  canvas->set_zoom(8.0);
  canvas->center_document_in_view();
  undo_one_step(window);
  choose_target(window, target);
  CHECK(MainWindowTestAccess::active_session_redo_depth(window) == 1);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
}

void close_scene(patchy::ui::MainWindow& window) {
  MainWindowTestAccess::mark_active_session_saved(window);
  MainWindowTestAccess::close_document_tab(window, static_cast<int>(MainWindowTestAccess::session_count(window)) - 1);
  QApplication::processEvents();
}

struct DragPoints {
  QPoint from;
  QPoint to;
};

DragPoints drag_points(CanvasWidget& canvas) {
  return {canvas.widget_position_for_document_point(QPoint(8, 10)),
          canvas.widget_position_for_document_point(QPoint(31, 27))};
}

void hover(CanvasWidget& canvas, QPoint position) {
  send_mouse(canvas, QEvent::MouseMove, position, Qt::NoButton, Qt::NoButton);
}

void press(CanvasWidget& canvas, QPoint position) {
  send_mouse(canvas, QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
}

void move(CanvasWidget& canvas, QPoint position) {
  send_mouse(canvas, QEvent::MouseMove, position, Qt::NoButton, Qt::LeftButton);
}

void release(CanvasWidget& canvas, QPoint position) {
  send_mouse(canvas, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
}

// An Esc the way the window system delivers one: offered to the shortcuts first, then the key.
// Returns whether the canvas kept it from them.
bool escape(CanvasWidget& canvas, bool auto_repeat = false) {
  QKeyEvent shortcut(QEvent::ShortcutOverride, Qt::Key_Escape, Qt::NoModifier, QString(), auto_repeat);
  shortcut.ignore();
  QApplication::sendEvent(&canvas, &shortcut);
  QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, QString(), auto_repeat);
  QApplication::sendEvent(&canvas, &key);
  QApplication::processEvents();
  return shortcut.isAccepted();
}

// Whether the window still edits `target`, as open_scene left it.
bool edits(patchy::ui::MainWindow& window, Target target) {
  const auto* const canvas = require_canvas(window);
  const auto edit_target = canvas->layer_edit_target();
  switch (target) {
    case Target::Content:
      return !canvas->quick_mask_active() && edit_target == CanvasWidget::LayerEditTarget::Content;
    case Target::LayerMask:
      return edit_target == CanvasWidget::LayerEditTarget::Mask;
    case Target::Channel:
      return edit_target == CanvasWidget::LayerEditTarget::DocumentChannel;
    case Target::QuickMask:
      return canvas->quick_mask_active();
    case Target::SmartFilterMask:
      return canvas->editing_smart_filter_mask();
  }
  return false;
}

// Every drag on every target. Returns the scenes where `check` failed. Opening a session is most of
// a scene's time, so a target's drags share one for as long as each hands it back unchanged.
template <typename Check>
int failing_scenes(patchy::ui::MainWindow& window, const patchy::Document& document, Check check) {
  int failed = 0;
  for (const auto target : {Target::Content, Target::LayerMask, Target::Channel, Target::QuickMask,
                            Target::SmartFilterMask}) {
    open_scene(window, document, target);
    const auto opened = drag_state(window);
    for (const auto& drawing : every_drawing_drag()) {
      const auto name = std::string(drawing.name) + " mode " + std::to_string(drawing.mode) + " on the " +
                        name_of(target);
      pick(window, drawing);
      const bool good = check(name);
      if (!good) {
        std::printf("[INFO] %s: WRONG\n", name.c_str());
      }
      failed += good ? 0 : 1;
      // Back to one undone step in a document that counts as saved.
      while (good && MainWindowTestAccess::active_session_undo_depth(window) > 0) {
        MainWindowTestAccess::undo(window);
      }
      if (good) {
        undo_one_step(window);
        if (!edits(window, target)) {
          choose_target(window, target);  // an undo leaves a Smart Filter mask
        }
      }
      if (!good || drag_state(window).facts != opened.facts) {
        close_scene(window);
        open_scene(window, document, target);
      }
      // Each tool switch retires option bar widgets, which only a running event loop would delete:
      // left alone they make every later switch slower.
      QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    close_scene(window);
  }
  return failed;
}

}  // namespace

// Every drag that draws a gradient, a line or a shape, in every mode, on everything it can draw on:
// Esc drops it. The document, the edited mask, the history with its Redo, the saved state and the
// picture are what they were before the press, right after Esc and again after the rest of the drag
// and its release. The drag must show something before the Esc, or the case checks nothing.
void ui_shape_drag_escape_restores_everything() {
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  const auto document = document_with_every_target();
  int scenes = 0;
  const auto failed = failing_scenes(window, document, [&](const std::string& name) {
    ++scenes;
    auto* const canvas = require_canvas(window);
    const auto [from, to] = drag_points(*canvas);
    hover(*canvas, to);
    const auto before = drag_state(window);
    press(*canvas, from);
    move(*canvas, from + (to - from) / 3);
    move(*canvas, to);
    bool good = true;
    if (!canvas->pointer_gesture_active()) {
      std::printf("[INFO] %s: the press started no drag\n", name.c_str());
      good = false;
    }
    if (render_widget_image(*canvas) == before.picture) {
      std::printf("[INFO] %s: the drag shows nothing\n", name.c_str());
      good = false;
    }
    if (!escape(*canvas)) {
      std::printf("[INFO] %s: the shortcuts could take the Esc\n", name.c_str());
      good = false;
    }
    good = same_state(before, drag_state(window), name + ", after Esc") && good;
    move(*canvas, from + QPoint(60, 90));
    move(*canvas, to);
    good = same_state(before, drag_state(window), name + ", moved on after Esc") && good;
    release(*canvas, to);
    good = same_state(before, drag_state(window), name + ", after the release") && good;
    if (canvas->pointer_gesture_active()) {
      std::printf("[INFO] %s: a gesture is still active after the release\n", name.c_str());
      good = false;
    }
    // Redo still has its step.
    MainWindowTestAccess::redo(window);
    if (MainWindowTestAccess::active_session_redo_depth(window) != 0 ||
        MainWindowTestAccess::current_history_label(window) != QStringLiteral("Undone Step")) {
      std::printf("[INFO] %s: Redo did not bring its step back\n", name.c_str());
      good = false;
    }
    return good;
  });
  std::printf("[INFO] %d of %d drags kept something after Esc\n", failed, scenes);
  CHECK(scenes == 95);
  CHECK(failed == 0);
}

// The other half of the matrix above: without Esc every one of those drags leaves its mark, as one
// undo step that is recorded at the release (a pending pixel shape at its commit), so a drag in
// progress has touched neither Redo nor the saved state.
void ui_shape_drag_records_its_step_at_the_release() {
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  const auto document = document_with_every_target();
  const auto failed = failing_scenes(window, document, [&](const std::string& name) {
    auto* const canvas = require_canvas(window);
    const auto [from, to] = drag_points(*canvas);
    hover(*canvas, to);
    const auto before = drag_state(window);
    press(*canvas, from);
    move(*canvas, to);
    bool good = true;
    auto dragging = drag_state(window);
    dragging.picture = before.picture;  // the preview shows, of course
    dragging.facts["gradient preview"] = before.facts.at("gradient preview");
    good = same_state(before, dragging, name + ", during the drag") && good;
    release(*canvas, to);
    canvas->commit_pending_pixel_shape();
    const auto after = drag_state(window);
    if (after.facts.at("undo steps") != std::to_string(std::stoi(before.facts.at("undo steps")) + 1) ||
        after.facts.at("redo steps") != "0") {
      std::printf("[INFO] %s: %s undo and %s redo steps after the release\n", name.c_str(),
                  after.facts.at("undo steps").c_str(), after.facts.at("redo steps").c_str());
      good = false;
    }
    MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    if (drag_state(window).facts.at("undo steps") != before.facts.at("undo steps")) {
      std::printf("[INFO] %s: Undo did not take the step back\n", name.c_str());
      good = false;
    }
    return good;
  });
  CHECK(failed == 0);
}

// One Esc does one thing. While the button is still down neither the cancelling Esc, nor its
// key repeats, nor a second Esc turns the view upright, leaves full screen or deselects the layers.
// With the button up an unused Esc does each of those, one per press, as always.
void ui_shape_drag_escape_does_only_the_cancel() {
  using patchy::ui::MainWindow;
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  const auto document = document_with_every_target();
  for (const auto& drawing :
       {DrawingDrag{"Gradient, Pixels", "toolGradientAction", kGradientPixels},
        DrawingDrag{"Gradient, Fill Layer", "toolGradientAction", kGradientFillLayer},
        DrawingDrag{"Line", "toolLineAction", kPixelsMode}, DrawingDrag{"Rectangle", "toolRectAction", kPixelsMode},
        DrawingDrag{"Ellipse", "toolEllipseAction", kShapeMode}, DrawingDrag{"Polygon", "toolPolygonAction", kPathMode}}) {
    open_scene(window, document, Target::Content);
    pick(window, drawing);
    auto* const canvas = require_canvas(window);
    require_action(window, "viewScreenModeFullAction")->trigger();
    process_events_for(50);
    canvas->setFocus();
    canvas->set_view_rotation(30.0);
    QApplication::processEvents();
    CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreen);
    const auto active = std::as_const(MainWindowTestAccess::document(window)).active_layer_id();
    CHECK(active.has_value());
    const auto untouched = [&] {
      return canvas->view_rotation() == 30.0 && window.screen_mode() == MainWindow::ScreenMode::FullScreen &&
             std::as_const(MainWindowTestAccess::document(window)).active_layer_id() == active;
    };
    const auto [from, to] = drag_points(*canvas);
    press(*canvas, from);
    move(*canvas, to);
    CHECK(escape(*canvas));
    CHECK(untouched());
    for (int repeat = 0; repeat < 3; ++repeat) {
      CHECK(escape(*canvas, true));  // the key held down
      CHECK(untouched());
    }
    CHECK(escape(*canvas));  // pressed again
    CHECK(untouched());
    move(*canvas, from + QPoint(40, 60));
    CHECK(escape(*canvas));
    CHECK(untouched());
    // The arrows nudge nothing while the button is down.
    send_key(*canvas, Qt::Key_Right);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0);
    release(*canvas, to);
    CHECK(untouched());

    escape(*canvas);
    CHECK(canvas->view_rotation() == 0.0);
    CHECK(window.screen_mode() == MainWindow::ScreenMode::FullScreen);
    escape(*canvas);
    CHECK(window.screen_mode() == MainWindow::ScreenMode::Standard);
    CHECK(std::as_const(MainWindowTestAccess::document(window)).active_layer_id() == active);
    escape(*canvas);
    CHECK(!std::as_const(MainWindowTestAccess::document(window)).active_layer_id().has_value());
    process_events_for(50);
    close_scene(window);
  }
}

// Moves that wait in the queue (Wayland and pens deliver every one): those from before the Esc are
// dropped with the drag, those that arrive after it do not bring it back, from the mouse and from a
// pen. The next press then draws as usual.
void ui_shape_drag_escape_is_not_undone_by_queued_moves() {
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  const auto document = document_with_every_target();
  for (const bool pen : {false, true}) {
    for (const auto& drawing :
         {DrawingDrag{"Gradient, Pixels", "toolGradientAction", kGradientPixels},
          DrawingDrag{"Gradient, Fill Layer", "toolGradientAction", kGradientFillLayer},
          DrawingDrag{"Line", "toolLineAction", kPixelsMode},
          DrawingDrag{"Rectangle", "toolRectAction", kPixelsMode},
          DrawingDrag{"Custom Shape", "toolCustomShapeAction", kShapeMode}}) {
      const auto name = std::string(drawing.name) + (pen ? " with a pen" : " with the mouse");
      open_scene(window, document, Target::Content);
      pick(window, drawing);
      auto* const canvas = require_canvas(window);
      const auto [from, to] = drag_points(*canvas);
      const auto& device = tablet_test_device(
          QPointingDevice::PointerType::Pen, QInputDevice::Capability::Position | QInputDevice::Capability::Pressure);
      const auto post_move = [&, canvas = canvas](QPoint position) {
        const QPointF global(canvas->mapToGlobal(position));
        if (pen) {
          QApplication::postEvent(canvas, new QTabletEvent(QEvent::TabletMove, &device, QPointF(position), global, 0.6,
                                                           0.0F, 0.0F, 0.0F, 0.0, 0.0F, Qt::NoModifier, Qt::NoButton,
                                                           Qt::LeftButton));
        } else {
          QApplication::postEvent(canvas, new QMouseEvent(QEvent::MouseMove, QPointF(position), global, Qt::NoButton,
                                                          Qt::LeftButton, Qt::NoModifier));
        }
      };
      const auto button = [&, canvas = canvas](bool down, QPoint position) {
        if (pen) {
          send_tablet(*canvas, down ? QEvent::TabletPress : QEvent::TabletRelease, position, down ? 0.6 : 0.0,
                      Qt::LeftButton, down ? Qt::LeftButton : Qt::NoButton);
        } else if (down) {
          press(*canvas, position);
        } else {
          release(*canvas, position);
        }
      };
      hover(*canvas, to);
      const auto before = drag_state(window);
      canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
      button(true, from);
      for (int step = 1; step <= 10; ++step) {
        post_move(from + (to - from) * step / 20);
      }
      QApplication::processEvents();
      CHECK(canvas->pointer_gesture_active());
      // One is recorded, more wait in the queue, then the key comes in.
      for (int step = 11; step <= 20; ++step) {
        post_move(from + (to - from) * step / 20);
      }
      QKeyEvent key(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
      QApplication::sendEvent(canvas, &key);
      for (int pass = 0; pass < 4; ++pass) {
        QApplication::processEvents();
      }
      bool good = same_state(before, drag_state(window), name + ", with the waiting moves");
      for (int step = 1; step <= 10; ++step) {
        post_move(to - (to - from) * step / 20);
      }
      post_move(to);
      for (int pass = 0; pass < 4; ++pass) {
        QApplication::processEvents();
      }
      good = same_state(before, drag_state(window), name + ", with later moves") && good;
      button(false, to);
      good = same_state(before, drag_state(window), name + ", after the release") && good;
      CHECK(good);
      CHECK(!canvas->pointer_gesture_active());

      // The next drag is an ordinary one.
      button(true, from);
      for (int step = 1; step <= 20; ++step) {
        post_move(from + (to - from) * step / 20);
      }
      QApplication::processEvents();
      button(false, to);
      canvas->commit_pending_pixel_shape();
      QApplication::processEvents();
      CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 1);
      canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::Default);
      if (pen) {
        QTabletEvent leave(QEvent::TabletLeaveProximity, &device, QPointF(to), QPointF(to), 0.0, 0.0F, 0.0F, 0.0F, 0.0,
                           0.0F, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        QApplication::sendEvent(qApp, &leave);
      }
      close_scene(window);
    }
  }
}

// A cancelled drag whose release never came (it went to another window) is over with the first
// move that has no button down, with the next press, and with the keyboard leaving: Esc then means
// what it always does. A drag that ends without its release, Esc or not, records nothing.
void ui_shape_drag_without_its_release_leaves_nothing() {
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  const auto document = document_with_every_target();
  const DrawingDrag line{"Line", "toolLineAction", kPixelsMode};
  open_scene(window, document, Target::Content);
  pick(window, line);
  auto* const canvas = require_canvas(window);
  const auto [from, to] = drag_points(*canvas);
  const auto lose_focus = [canvas = canvas] {
    QFocusEvent focus_out(QEvent::FocusOut, Qt::OtherFocusReason);
    QApplication::sendEvent(canvas, &focus_out);
    QApplication::processEvents();
  };
  const auto cancelled_drag = [&, canvas = canvas, from = from, to = to] {
    canvas->set_view_rotation(20.0);
    press(*canvas, from);
    move(*canvas, to);
    escape(*canvas);
    CHECK(canvas->pointer_gesture_active());
    CHECK(canvas->view_rotation() == 20.0);
  };
  cancelled_drag();
  hover(*canvas, to);
  CHECK(!canvas->pointer_gesture_active());
  escape(*canvas);
  CHECK(canvas->view_rotation() == 0.0);

  cancelled_drag();
  lose_focus();
  CHECK(!canvas->pointer_gesture_active());
  escape(*canvas);
  CHECK(canvas->view_rotation() == 0.0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));

  cancelled_drag();
  canvas->set_view_rotation(0.0);
  press(*canvas, from);  // the release before it was lost
  move(*canvas, to);
  release(*canvas, to);
  CHECK(!canvas->pointer_gesture_active());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 1);
  MainWindowTestAccess::undo(window);
  close_scene(window);

  // No Esc at all: the keyboard leaves in the middle of the drag, or the tool changes under it.
  for (const auto& drawing : {DrawingDrag{"Gradient, Pixels", "toolGradientAction", kGradientPixels}, line,
                              DrawingDrag{"Rectangle", "toolRectAction", kPixelsMode, false}}) {
    for (const bool tool_changes : {false, true}) {
      open_scene(window, document, Target::Content);
      pick(window, drawing);
      auto* const scene_canvas = require_canvas(window);
      const auto points = drag_points(*scene_canvas);
      press(*scene_canvas, points.from);
      move(*scene_canvas, points.to);
      CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0);
      if (tool_changes) {
        scene_canvas->set_tool(CanvasTool::Brush);
      } else {
        QFocusEvent focus_out(QEvent::FocusOut, Qt::OtherFocusReason);
        QApplication::sendEvent(scene_canvas, &focus_out);
      }
      release(*scene_canvas, points.to);
      QApplication::processEvents();
      CHECK(!scene_canvas->pointer_gesture_active());
      CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0);
      CHECK(MainWindowTestAccess::active_session_redo_depth(window) == 1);
      CHECK(!MainWindowTestAccess::active_session_is_modified(window));
      close_scene(window);
    }
  }
}

// Esc after the release of a pixel shape that stays editable drops the pending shape, and Space
// held to move the shape being drawn is over with the Esc that cancels the drag.
void ui_shape_drag_escape_leaves_pending_shapes_and_space_alone() {
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  const auto document = document_with_every_target();
  open_scene(window, document, Target::Content);
  pick(window, DrawingDrag{"Rectangle", "toolRectAction", kPixelsMode});
  auto* const canvas = require_canvas(window);
  const auto [from, to] = drag_points(*canvas);
  hover(*canvas, to);
  const auto before = drag_state(window);
  press(*canvas, from);
  move(*canvas, to);
  release(*canvas, to);
  CHECK(canvas->has_pending_pixel_shape());
  escape(*canvas);
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(same_state(before, drag_state(window), "a pending shape after Esc"));

  press(*canvas, from);
  move(*canvas, to);
  send_key_press(*canvas, Qt::Key_Space);
  move(*canvas, to + QPoint(16, 8));
  escape(*canvas);
  send_key_release(*canvas, Qt::Key_Space);
  move(*canvas, to);
  release(*canvas, to);
  CHECK(!canvas->pointer_gesture_active());
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(same_state(before, drag_state(window), "a drag moved with Space after Esc"));
  close_scene(window);
}

// The pictures of the change: a gradient drag with the History panel in view, then Esc and the
// release.
void ui_shape_drag_escape_pictures() {
  const EscapeSettingsGuard settings_guard;
  auto&& [window_ref, first_canvas] = ShownWindowFixture{};
  (void)first_canvas;
  auto& window = window_ref;
  constexpr int kWidth = 480;
  constexpr int kHeight = 320;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Sky", solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(120, 180, 230)));
  auto hills = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(120, 180, 230));
  fill_pixel_rect(hills, QRect(0, 200, kWidth, 120), QColor(70, 150, 80));
  fill_pixel_rect(hills, QRect(300, 110, 90, 90), QColor(200, 90, 60));
  document.add_pixel_layer("Hills", std::move(hills));
  window.add_document_session(std::move(document), QStringLiteral("Landscape"));
  QApplication::processEvents();
  auto* const canvas = require_canvas(window);
  pick(window, DrawingDrag{"Gradient, Pixels", "toolGradientAction", kGradientPixels});
  MainWindowTestAccess::show_panel(window, QStringLiteral("historyDock"));
  canvas->set_zoom_centered(1.0);
  QApplication::processEvents();
  const auto from = canvas->widget_position_for_document_point(QPoint(60, 60));
  const auto to = canvas->widget_position_for_document_point(QPoint(420, 260));
  press(*canvas, from);
  move(*canvas, to);
  save_widget_artifact("ui_shape_drag_escape_1_dragging", window);
  escape(*canvas);
  save_widget_artifact("ui_shape_drag_escape_2_after_esc", window);
  move(*canvas, to + QPoint(-20, 0));
  release(*canvas, to);
  static_cast<void>(drag_state(window));
  save_widget_artifact("ui_shape_drag_escape_3_after_the_release", window);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == 0);
}

std::vector<patchy::test::TestCase> shape_drag_escape_tests() {
  return {
      {"ui_shape_drag_escape_restores_everything", ui_shape_drag_escape_restores_everything},
      {"ui_shape_drag_records_its_step_at_the_release", ui_shape_drag_records_its_step_at_the_release},
      {"ui_shape_drag_escape_does_only_the_cancel", ui_shape_drag_escape_does_only_the_cancel},
      {"ui_shape_drag_escape_is_not_undone_by_queued_moves", ui_shape_drag_escape_is_not_undone_by_queued_moves},
      {"ui_shape_drag_without_its_release_leaves_nothing", ui_shape_drag_without_its_release_leaves_nothing},
      {"ui_shape_drag_escape_leaves_pending_shapes_and_space_alone",
       ui_shape_drag_escape_leaves_pending_shapes_and_space_alone},
      {"ui_shape_drag_escape_pictures", ui_shape_drag_escape_pictures},
  };
}
