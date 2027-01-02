// An adjustment layer Patchy only keeps (Photoshop's Clarity and Dehaze here) takes no pixels
// (GitHub issue 894, follow-up; docs/adjustment-kinds-placeholders.md): Patchy
// would show paint there that Photoshop does not. Every tool, command and script call that
// writes the active layer's pixels answers with one message and leaves the document, its
// history and the layer's revisions alone. The layer's mask still paints, ordinary empty
// layers still take paint, and paint an older Patchy left there survives until it is cleared.
#include "core/adjustment_layer.hpp"
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/palette.hpp"
#include "core/pixel_buffer.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/gmic_library.hpp"
#include "ui/main_window.hpp"
#include "ui/script_engine.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QListWidget>
#include <QRect>
#include <QRegion>
#include <QStatusBar>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::backlog_contains;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;

const QString kRefusal = QStringLiteral(
    "Select another layer: this adjustment is only kept for Photoshop and can't take pixels.");
const QString kMergeRefusal =
    QStringLiteral("The layer to merge onto is an adjustment layer kept for Photoshop and can't take pixels.");
constexpr int kWidth = 240;
constexpr int kHeight = 180;
const QRect kOldPaint(60, 50, 100, 70);
const QRect kSelection(80, 60, 50, 40);

// Photoshop's `clrd` block with Clarity 40 and Dehaze 30: its documented descriptor layout,
// written out by hand.
std::vector<std::uint8_t> clarity_dehaze_block() {
  std::vector<std::uint8_t> bytes{0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                                  0x00, 0x00, 'n',  'u',  'l',  'l',  0x00, 0x00, 0x00, 0x02};
  for (const auto& [key, value] : {std::pair<std::string, std::uint8_t>{"clarity", std::uint8_t{40}},
                                   std::pair<std::string, std::uint8_t>{"dehaze", std::uint8_t{30}}}) {
    bytes.insert(bytes.end(), {0x00, 0x00, 0x00, static_cast<std::uint8_t>(key.size())});
    bytes.insert(bytes.end(), key.begin(), key.end());
    bytes.insert(bytes.end(), {'l', 'o', 'n', 'g', 0x00, 0x00, 0x00, value});
  }
  while (bytes.size() % 4U != 0U) {
    bytes.push_back(0);
  }
  return bytes;
}

bool keeps_its_block(const patchy::Layer& layer) {
  const auto& blocks = layer.unknown_psd_blocks();
  return std::any_of(blocks.begin(), blocks.end(), [](const patchy::UnknownPsdBlock& block) {
    return block.key == "clrd" && block.payload == clarity_dehaze_block();
  });
}

std::string kept_kind(const patchy::Layer& layer) {
  const auto found = layer.metadata().find(patchy::kLayerMetadataAdjustmentPlaceholderKind);
  return found != layer.metadata().end() ? found->second : std::string();
}

bool has_pixel(const patchy::Layer& layer, int x, int y, QColor color) {
  const auto bounds = layer.bounds();
  if (layer.pixels().empty() || !bounds.contains(x, y)) {
    return false;
  }
  const auto* pixel = layer.pixels().pixel(x - bounds.x, y - bounds.y);
  return pixel[0] == color.red() && pixel[1] == color.green() && pixel[2] == color.blue() &&
         (layer.pixels().format().channels < 4 || pixel[3] == 255U);
}

const patchy::Layer& only_layer_named(const patchy::Document& document, const char* name) {
  const auto* layer = patchy::test::ui::scripting_support::layer_named(document, name);
  CHECK(layer != nullptr);
  return *layer;
}

constexpr const char* kKeptName = "Clarity and dehaze 1";

// A photo-like Background and the kept Clarity and Dehaze layer above it, as Patchy reads them
// from a PSD. `old_paint` puts an orange block on the kept layer, as an older Patchy could.
patchy::Document kept_adjustment_document(bool old_paint, bool masked = false) {
  patchy::Document source(kWidth, kHeight, patchy::PixelFormat::rgba8());
  auto photo = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(90, 120, 150));
  fill_pixel_rect(photo, QRect(20, 20, 60, 60), QColor(200, 30, 30));
  source.add_pixel_layer("Background", std::move(photo));
  patchy::Layer kept(source.allocate_layer_id(), kKeptName, patchy::LayerKind::Pixel);
  kept.metadata()[patchy::kLayerMetadataAdjustmentPlaceholderKind] = "clarity_dehaze";
  kept.unknown_psd_blocks().push_back(patchy::UnknownPsdBlock{"clrd", clarity_dehaze_block()});
  if (old_paint) {
    kept.set_pixels(
        solid_pixels(kOldPaint.width(), kOldPaint.height(), patchy::PixelFormat::rgba8(), QColor(240, 130, 20)));
    kept.set_bounds(patchy::Rect{kOldPaint.x(), kOldPaint.y(), kOldPaint.width(), kOldPaint.height()});
  }
  if (masked) {
    patchy::LayerMask mask;
    mask.bounds = patchy::Rect{0, 0, kWidth, kHeight};
    mask.pixels = patchy::PixelBuffer(kWidth, kHeight, patchy::PixelFormat::gray8());
    for (int y = 0; y < kHeight; ++y) {
      auto row = mask.pixels.row(y);
      std::fill(row.begin(), row.end(), std::uint8_t{255});
    }
    kept.set_mask(std::move(mask));
  }
  source.add_layer(std::move(kept));
  auto read = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(source));
  const auto& layer = only_layer_named(read, kKeptName);
  CHECK(layer.kind() == patchy::LayerKind::Pixel);
  CHECK(kept_kind(layer) == "clarity_dehaze");
  CHECK(keeps_its_block(layer));
  CHECK(layer.pixels().empty() == !old_paint);
  return read;
}

struct LayerState {
  std::uint64_t render{};
  std::uint64_t content{};
  std::uint64_t pixel{};
  patchy::LayerId id{};
  patchy::Rect bounds{};
  std::vector<std::uint8_t> bytes;
  bool operator==(const LayerState& other) const {
    return render == other.render && content == other.content && pixel == other.pixel && id == other.id &&
           bounds.x == other.bounds.x && bounds.y == other.bounds.y && bounds.width == other.bounds.width &&
           bounds.height == other.bounds.height && bytes == other.bytes;
  }
};

std::vector<LayerState> layer_states(const patchy::Document& document) {
  std::vector<LayerState> states;
  for (const auto& layer : document.layers()) {
    const auto data = layer.pixels().data();
    states.push_back({layer.render_revision(), layer.content_revision(), layer.pixel_revision(), layer.id(),
                      layer.bounds(), std::vector<std::uint8_t>(data.begin(), data.end())});
  }
  return states;
}

struct Scene {
  VectorSettingsGuard vector_settings;
  SettingsValueRestorer active_tool{QStringLiteral("tools/activeTool")};
  patchy::ui::MainWindow window;
  CanvasWidget* canvas{nullptr};
  patchy::LayerId kept{};
  QStringList problems;
  QStringList dialogs_opened;
  QTimer dialog_guard;

  explicit Scene(patchy::Document document) {
    kept = only_layer_named(document, kKeptName).id();
    document.set_active_layer(kept);
    window.add_document_session(std::move(document), QStringLiteral("Kept adjustment"));
    show_window(window);
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    canvas->center_document_in_view();
    canvas->set_snap_enabled(false);
    canvas->set_primary_color(QColor(230, 20, 90));
    canvas->set_brush_size(20);
    canvas->set_brush_opacity(100);
    QApplication::processEvents();
    CHECK(MainWindowTestAccess::document(window).active_layer_id() == std::optional<patchy::LayerId>(kept));
    MainWindowTestAccess::mark_active_session_saved(window);
    // A command that got past the refusal may open its dialog: close it and report that
    // instead of parking the run in a modal loop. Closed from a fresh event, so a question the
    // close itself asks is closed too (a timer never fires inside its own slot).
    QObject::connect(&dialog_guard, &QTimer::timeout, [this] {
      QDialog* open = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      // Levels, Curves and the filters wait in a dialog that is not modal (run_non_modal_dialog).
      for (auto* widget : QApplication::topLevelWidgets()) {
        if (open == nullptr && widget->isVisible()) {
          open = qobject_cast<QDialog*>(widget);
        }
      }
      if (open == nullptr) {
        return;
      }
      if (!dialogs_opened.contains(open->objectName())) {
        dialogs_opened << open->objectName();
      }
      QMetaObject::invokeMethod(open, &QDialog::reject, Qt::QueuedConnection);
    });
    dialog_guard.start(50);
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& kept_layer() {
    const auto* layer = std::as_const(document()).find_layer(kept);
    CHECK(layer != nullptr);
    return *layer;
  }
  [[nodiscard]] std::size_t undo_depth() { return MainWindowTestAccess::active_session_undo_depth(window); }
  [[nodiscard]] QString message() { return window.statusBar()->currentMessage(); }

  void trigger(const char* command) {
    require_hotkey_action(window, QString::fromLatin1(command))->trigger();
    QApplication::processEvents();
  }

  void select(QRect rect) {
    CanvasWidget::SelectionSnapshot snapshot;
    snapshot.selection = QRegion(rect);
    snapshot.display_region = QRegion(rect);
    canvas->apply_selection_snapshot(snapshot);
    QApplication::processEvents();
  }

  void stroke(QPoint from, QPoint to) {
    drag_document_pixel_centers(*canvas, {from, to}, 6);
    QApplication::processEvents();
  }

  void click(QPoint at) {
    const auto point = widget_center_of_document_pixel(*canvas, at);
    send_mouse(*canvas, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  }

  // Runs `action` and records what it did besides showing `expected`. A step it recorded is
  // undone, so the next attempt starts from the same document.
  void expect_refused(const QString& name, const std::function<void()>& action, const QString& expected = kRefusal) {
    const auto before = layer_states(std::as_const(document()));
    const auto depth = undo_depth();
    dialogs_opened.clear();
    window.statusBar()->clearMessage();
    action();
    QApplication::processEvents();
    QStringList found;
    if (message() != expected) {
      found << QStringLiteral("message \"%1\"").arg(message());
    }
    if (!dialogs_opened.isEmpty()) {
      found << QStringLiteral("opened ") + dialogs_opened.join(QLatin1Char(' '));
    }
    if (layer_states(std::as_const(document())) != before) {
      found << QStringLiteral("a layer or its revisions changed");
    }
    if (undo_depth() != depth) {
      found << QStringLiteral("an undo step was recorded");
    }
    if (MainWindowTestAccess::active_session_is_modified(window)) {
      found << QStringLiteral("the document is marked modified");
    }
    if (!found.isEmpty()) {
      problems << name + QStringLiteral(": ") + found.join(QStringLiteral(", "));
    }
    while (undo_depth() > depth) {
      MainWindowTestAccess::undo(window);
      QApplication::processEvents();
    }
    document().set_active_layer(kept);
    MainWindowTestAccess::mark_active_session_saved(window);
  }

  void check_all_refused() {
    for (const auto& problem : problems) {
      std::fprintf(stderr, "[FAIL-DETAIL] %s\n", problem.toUtf8().constData());
    }
    CHECK(problems.isEmpty());
  }
};

// Every canvas tool that writes the active layer's pixels.
void ui_kept_adjustment_refuses_every_painting_tool() {
  for (const bool old_paint : {false, true}) {
    Scene scene(kept_adjustment_document(old_paint));
    const auto with_tool = [&](const char* tool, const std::function<void()>& gesture) {
      scene.trigger(tool);
      scene.expect_refused(QString::fromLatin1(tool) + (old_paint ? QStringLiteral(" over old paint") : QString()),
                           gesture);
    };
    const auto drag_across = [&] { scene.stroke(QPoint(70, 70), QPoint(140, 100)); };
    patchy::PatternResource pattern;
    pattern.id = "patchy-test-kept-adjustment";
    pattern.name = "Kept adjustment test";
    pattern.tile = solid_pixels(4, 4, patchy::PixelFormat::rgba8(), QColor(30, 200, 90));
    scene.canvas->set_pattern_stamp_pattern(pattern);
    for (const char* tool :
         {"tools.brush", "tools.mixer_brush", "tools.pattern_stamp", "tools.color_replacement", "tools.eraser",
          "tools.background_eraser", "tools.smudge", "tools.blur", "tools.sharpen", "tools.dodge", "tools.burn",
          "tools.sponge", "tools.spot_healing", "tools.gradient"}) {
      with_tool(tool, drag_across);
    }
    for (const char* tool : {"tools.magic_eraser", "tools.fill", "tools.red_eye"}) {
      with_tool(tool, [&] { scene.click(QPoint(100, 80)); });
    }
    for (const char* tool : {"tools.clone", "tools.healing"}) {
      scene.canvas->set_clone_source(QPoint(30, 30));
      with_tool(tool, drag_across);
    }
    for (const char* tool : {"tools.rect", "tools.ellipse", "tools.line", "tools.polygon"}) {
      scene.trigger(tool);
      scene.canvas->set_vector_tool_mode(patchy::ui::VectorToolMode::Pixels);
      scene.expect_refused(QString::fromLatin1(tool) + QStringLiteral(" in Pixels mode"), drag_across);
    }
    scene.select(kSelection);
    for (const char* tool : {"tools.patch", "tools.content_aware_move"}) {
      with_tool(tool, [&] { scene.stroke(QPoint(100, 80), QPoint(160, 110)); });
    }
    scene.check_all_refused();
    CHECK(scene.kept_layer().pixels().empty() == !old_paint);
  }
}

// Every command that writes the active layer's pixels, filters and adjustments included.
void ui_kept_adjustment_refuses_every_pixel_command() {
  for (const bool old_paint : {false, true}) {
    Scene scene(kept_adjustment_document(old_paint, /*masked=*/true));
    const auto suffix = old_paint ? QStringLiteral(" over old paint") : QString();
    const auto command = [&](const char* id) {
      scene.expect_refused(QString::fromLatin1(id) + suffix, [&] { scene.trigger(id); });
    };
    if (patchy::ui::gmic_filters_available()) {
      scene.expect_refused(QStringLiteral("G'MIC Sepia") + suffix, [&] {
        CHECK(!scene.window.apply_gmic_filter("fx_sepia", {}));
      });
    }
    for (const char* id :
         {"image.add_invisible_watermark", "layer.fill", "layer.fill_background", "edit.fill", "image.levels", "image.curves", "image.hue_saturation",
          "image.color_balance", "image.exposure", "image.auto_all", "filter.liquify", "filter.gallery",
          "filter.camera_raw_filter", "filter.perspective_planes"}) {
      command(id);
    }
    scene.select(kSelection);
    command("edit.stroke_selection");
    command("edit.remove_object");
    command("layer.fill");
    scene.canvas->clear_selection();
    scene.expect_refused(QStringLiteral("Gaussian Blur") + suffix, [&] {
      MainWindowTestAccess::apply_filter_with_dialog(scene.window, QStringLiteral("patchy.filters.gaussian_blur"));
    });
    scene.expect_refused(QStringLiteral("Last Filter") + suffix, [&] {
      MainWindowTestAccess::apply_filter_without_dialog(scene.window, QStringLiteral("patchy.filters.invert"), {});
    });
    scene.check_all_refused();

    // Apply Layer Mask would throw the adjustment's mask away: unavailable, and the mask stays.
    const auto depth = scene.undo_depth();
    if (auto* apply = require_hotkey_action(scene.window, QStringLiteral("layer.apply_mask")); apply->isEnabled()) {
      apply->trigger();
      QApplication::processEvents();
      CHECK(scene.message() == kRefusal);
    }
    CHECK(scene.kept_layer().mask().has_value());
    CHECK(scene.undo_depth() == depth);

    // Snap Layer to Palette, in a palette document.
    patchy::DocumentPaletteEditing editing;
    editing.palette.colors = {patchy::RgbColor{0, 0, 0}, patchy::RgbColor{255, 0, 0}, patchy::RgbColor{255, 255, 255}};
    editing.palette_revision = 903;
    scene.document().palette_editing() = editing;
    MainWindowTestAccess::refresh_document_info(scene.window);
    QApplication::processEvents();
    command("image.snap_layer_to_palette");
    scene.check_all_refused();
  }
}

// An 8BF plug-in from the Filter menu, and from a script.
void ui_kept_adjustment_refuses_a_plug_in() {
#ifndef Q_OS_WIN
  patchy::test::skip("8BF plug-ins run on Windows only");
#else
  require_filter_foundry_fixtures();
  for (const bool old_paint : {false, true}) {
    Scene scene(kept_adjustment_document(old_paint));
    auto* plug_in = require_legacy_plugin_action(scene.window, QStringLiteral("White to Transparent"));
    scene.expect_refused(QStringLiteral("White to Transparent"), [&] { plug_in->trigger(); });
    scene.check_all_refused();
    CHECK(run_script(scene.window, QStringLiteral(R"JS(
      var plugIn = patchy.plugins.list().filter(function (entry) { return /White to Transparent/i.test(entry.name); })[0];
      try { app.activeDocument.activeLayer.applyPlugin(plugIn.id); console.log('applyPlugin ran'); }
      catch (e) { console.log('applyPlugin threw ' + e.message); }
    )JS")));
    CHECK(backlog_contains(scene.window, QStringLiteral("applyPlugin threw ") + kRefusal));
  }
#endif
}

// Fill Path and Stroke Path from the Paths panel: greyed out, with the reason.
void ui_kept_adjustment_refuses_path_commands() {
  for (const bool old_paint : {false, true}) {
    Scene scene(kept_adjustment_document(old_paint));
    scene.trigger("tools.rect");
    auto* mode = scene.window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
    CHECK(mode != nullptr);
    mode->setCurrentIndex(mode->findText(QStringLiteral("Path")));
    scene.stroke(QPoint(70, 60), QPoint(150, 120));
    CHECK(scene.document().work_path() != nullptr);
    auto* paths = scene.window.findChild<QListWidget*>(QStringLiteral("pathsList"));
    CHECK(paths != nullptr);
    paths->setCurrentRow(0);
    QApplication::processEvents();
    const auto background = only_layer_named(std::as_const(scene.document()), "Background").id();
    for (const char* name : {"pathFillAction", "pathStrokeAction"}) {
      const auto* action = scene.window.findChild<QAction*>(QString::fromLatin1(name));
      CHECK(action != nullptr);
      MainWindowTestAccess::select_layers(scene.window, {scene.kept}, scene.kept);
      MainWindowTestAccess::refresh_paths_panel(scene.window);
      CHECK(!action->isEnabled());
      CHECK(action->property(patchy::ui::kActionDisabledReasonProperty).toString() == kRefusal);
      MainWindowTestAccess::select_layers(scene.window, {background}, background);
      MainWindowTestAccess::refresh_paths_panel(scene.window);
      CHECK(action->isEnabled());
    }
  }
}

// A merge has to put the upper layer's pixels somewhere: not onto the kept layer.
void ui_kept_adjustment_refuses_merge_onto_it() {
  for (const bool old_paint : {false, true}) {
    auto document = kept_adjustment_document(old_paint);
    const auto upper = document
                           .add_pixel_layer("Paint", solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(),
                                                                  QColor(20, 160, 60)))
                           .id();
    Scene scene(std::move(document));
    MainWindowTestAccess::select_layers(scene.window, {upper}, upper);
    QApplication::processEvents();
    scene.expect_refused(QStringLiteral("Merge Down onto the kept layer"), [&] { scene.trigger("layer.merge_down"); },
                         kMergeRefusal);
    scene.check_all_refused();
    CHECK(std::as_const(scene.document()).layers().size() == 3U);
    CHECK(keeps_its_block(scene.kept_layer()));
  }
}

// The tools that turn a refusal into a cursor do it here, and the Move tool shows no four-way
// arrow over selected pixels it would not move.
void ui_kept_adjustment_cursor_matches_the_refusal() {
  Scene scene(kept_adjustment_document(/*old_paint=*/true));
  auto& canvas = *scene.canvas;
  const auto hover = [&](QPoint at) {
    send_mouse(canvas, QEvent::MouseMove, widget_center_of_document_pixel(canvas, at), Qt::NoButton, Qt::NoButton);
    QApplication::processEvents();
    return canvas.cursor().shape();
  };
  canvas.set_clone_source(QPoint(30, 30));
  for (const char* tool : {"tools.clone", "tools.healing"}) {
    scene.trigger(tool);
    CHECK(hover(QPoint(100, 80)) == Qt::ForbiddenCursor);
  }
  scene.select(kSelection);
  for (const char* tool : {"tools.patch", "tools.content_aware_move"}) {
    scene.trigger(tool);
    CHECK(hover(QPoint(100, 80)) == Qt::ForbiddenCursor);
  }
  scene.trigger("tools.move");
  canvas.set_auto_select_layer(false);
  CHECK(hover(QPoint(100, 80)) != Qt::SizeAllCursor);
  scene.expect_refused(QStringLiteral("Move tool on selected pixels"),
                       [&] { scene.stroke(QPoint(100, 80), QPoint(130, 100)); });
  for (const char* command : {"edit.free_transform", "edit.transform_scale", "edit.transform_skew"}) {
    scene.expect_refused(QString::fromLatin1(command) + QStringLiteral(" on selected pixels"),
                         [&] { scene.trigger(command); });
  }
  scene.check_all_refused();
  CHECK(!canvas.free_transform_active());

  // The same hovers on the ordinary layer below: the tools work there.
  const auto background = only_layer_named(std::as_const(scene.document()), "Background").id();
  MainWindowTestAccess::select_layers(scene.window, {background}, background);
  for (const char* tool : {"tools.clone", "tools.healing", "tools.patch"}) {
    scene.trigger(tool);
    CHECK(hover(QPoint(100, 80)) != Qt::ForbiddenCursor);
  }
}

// What the layer itself allows stays as it was: its mask, its place, name, opacity, blend mode
// and visibility, a copy, deleting it, and a save with its block unchanged.
void ui_kept_adjustment_mask_and_layer_commands_still_work() {
  Scene scene(kept_adjustment_document(/*old_paint=*/false, /*masked=*/true));
  auto& canvas = *scene.canvas;
  canvas.set_layer_edit_target(CanvasWidget::LayerEditTarget::Mask);
  CHECK(canvas.layer_edit_target() == CanvasWidget::LayerEditTarget::Mask);
  scene.trigger("tools.brush");
  canvas.set_primary_color(Qt::black);
  canvas.set_brush_softness(0);
  const auto depth = scene.undo_depth();
  scene.window.statusBar()->clearMessage();
  scene.stroke(QPoint(70, 70), QPoint(140, 100));
  CHECK(scene.message() != kRefusal);
  CHECK(scene.undo_depth() == depth + 1U);
  const auto mask_at = [&](int x, int y) {
    const auto& mask = scene.kept_layer().mask();
    CHECK(mask.has_value());
    return *mask->pixels.pixel(x - mask->bounds.x, y - mask->bounds.y);
  };
  CHECK(mask_at(70, 70) == 0U);
  CHECK(mask_at(10, 10) == 255U);
  CHECK(scene.kept_layer().pixels().empty());
  save_widget_artifact("ui_kept_adjustment_mask_paint", scene.window);
  scene.trigger("layer.fill");  // the mask again
  CHECK(mask_at(10, 10) == 0U);
  CHECK(scene.kept_layer().pixels().empty());
  canvas.set_layer_edit_target(CanvasWidget::LayerEditTarget::Content);

  CHECK(run_script(scene.window, QStringLiteral(R"JS(
    var layer = app.activeDocument.activeLayer;
    layer.name = 'Renamed';
    layer.opacity = 50;
    layer.blendMode = 'multiply';
    layer.visible = false;
  )JS")));
  CHECK(scene.kept_layer().name() == "Renamed");
  CHECK(!scene.kept_layer().visible());
  CHECK(scene.kept_layer().blend_mode() == patchy::BlendMode::Multiply);
  scene.trigger("layer.move_down");
  CHECK(std::as_const(scene.document()).layers().front().id() == scene.kept);
  scene.trigger("layer.duplicate");
  CHECK(std::as_const(scene.document()).layers().size() == 3U);

  const auto saved = patchy::psd::DocumentIo::read(
      patchy::psd::DocumentIo::write_layered_rgb8(std::as_const(scene.document())));
  int kept_layers = 0;
  for (const auto& layer : saved.layers()) {
    if (kept_kind(layer) == "clarity_dehaze") {
      ++kept_layers;
      CHECK(keeps_its_block(layer));
      CHECK(layer.pixels().empty());
    }
  }
  CHECK(kept_layers == 2);
  MainWindowTestAccess::select_layers(scene.window, {scene.kept}, scene.kept);
  scene.trigger("layer.delete");
  CHECK(std::as_const(scene.document()).find_layer(scene.kept) == nullptr);
}

// The rule reads the kept mark, not the missing pixels.
void ui_ordinary_empty_layer_still_takes_paint() {
  auto document = kept_adjustment_document(/*old_paint=*/false);
  patchy::Layer empty(document.allocate_layer_id(), "Empty", patchy::LayerKind::Pixel);
  empty.set_pixels(patchy::PixelBuffer(0, 0, patchy::PixelFormat::rgba8()));
  const auto empty_id = empty.id();
  document.add_layer(std::move(empty));
  Scene scene(std::move(document));
  MainWindowTestAccess::select_layers(scene.window, {empty_id}, empty_id);
  scene.trigger("tools.brush");
  const auto depth = scene.undo_depth();
  scene.stroke(QPoint(70, 70), QPoint(140, 100));
  CHECK(scene.undo_depth() == depth + 1U);
  const auto* painted = std::as_const(scene.document()).find_layer(empty_id);
  CHECK(painted != nullptr && !painted->pixels().empty());
  CHECK(scene.kept_layer().pixels().empty());
}

// Paint an older Patchy put on a kept layer: it opens, saves and reopens unchanged, lifts to a
// normal layer, and once nothing of it is left the layer saves as the empty adjustment again.
void ui_kept_adjustment_old_paint_survives_lifts_and_clears() {
  const QColor orange(240, 130, 20);
  const auto reread = [](Scene& scene) {
    return patchy::psd::DocumentIo::read(
        patchy::psd::DocumentIo::write_layered_rgb8(std::as_const(scene.document())));
  };
  {
    Scene scene(kept_adjustment_document(/*old_paint=*/true));
    CHECK(has_pixel(scene.kept_layer(), 65, 55, orange));
    const auto saved = reread(scene);
    const auto& layer = only_layer_named(saved, kKeptName);
    CHECK(has_pixel(layer, 65, 55, orange) && has_pixel(layer, 155, 115, orange));
    CHECK(kept_kind(layer) == "clarity_dehaze" && keeps_its_block(layer));

    // Clear with a selection takes only that part; the rest stays.
    scene.select(kSelection);
    scene.trigger("layer.clear");
    CHECK(has_pixel(scene.kept_layer(), 65, 55, orange));
    CHECK(!has_pixel(scene.kept_layer(), 100, 80, orange));
    scene.canvas->clear_selection();
    const auto depth = scene.undo_depth();
    scene.trigger("layer.clear");
    CHECK(scene.undo_depth() == depth + 1U);
    CHECK(scene.kept_layer().pixels().empty());
    const auto cleared = reread(scene);
    const auto& empty = only_layer_named(cleared, kKeptName);
    CHECK(empty.pixels().empty());
    CHECK(kept_kind(empty) == "clarity_dehaze" && keeps_its_block(empty));
    MainWindowTestAccess::undo(scene.window);
    CHECK(has_pixel(scene.kept_layer(), 65, 55, orange));
  }
  {
    Scene scene(kept_adjustment_document(/*old_paint=*/true));
    scene.select(QRect(0, 0, kWidth, kHeight));
    scene.trigger("layer.via_cut");
    const auto& document = std::as_const(scene.document());
    CHECK(document.layers().size() == 3U);
    CHECK(scene.kept_layer().pixels().empty());
    const auto* lifted = document.find_layer(*document.active_layer_id());
    CHECK(lifted != nullptr && lifted->id() != scene.kept);
    CHECK(has_pixel(*lifted, 65, 55, orange));
    CHECK(kept_kind(*lifted).empty());
    // The lifted paint is an ordinary layer: it takes a stroke.
    scene.canvas->clear_selection();
    scene.trigger("tools.brush");
    const auto depth = scene.undo_depth();
    scene.stroke(QPoint(70, 70), QPoint(140, 100));
    CHECK(scene.undo_depth() == depth + 1U);
  }
}

// A script (and the MCP connector, which runs the same calls) gets an error it can catch.
void ui_script_kept_adjustment_pixel_calls_throw() {
  struct Call {
    const char* name;
    const char* source;
  };
  std::vector<Call> calls{
      {"fill", "layer.fill('#ff0000')"},
      {"fillRect", "layer.fillRect(10, 10, 40, 40, '#ff0000')"},
      {"setPixels", "layer.setPixels({x: 0, y: 0, width: 1, height: 1, data: new Uint8Array([255, 0, 0, 255]).buffer})"},
      {"drawStrokes", "layer.drawStrokes([{color: '#ff0000', size: 8, points: [{x: 20, y: 20}, {x: 60, y: 40}]}])"},
      {"fillPath", "layer.fillPath(path, {paint: '#ff0000'})"},
      {"strokePath", "layer.strokePath(path, {color: '#ff0000', size: 3})"},
      {"applyFilter", "layer.applyFilter('patchy.filters.gaussian_blur', {radius: 4})"},
      {"applyCameraRawFilter", "layer.applyCameraRawFilter({exposure: 1})"},
      {"replaceColor", "layer.replaceColor({points: [{x: 80, y: 70}], color: '#00ff00'})"},
      {"eraseBackground", "layer.eraseBackground({points: [{x: 80, y: 70}]})"},
      {"magicErase", "layer.magicErase({x: 80, y: 70})"},
      {"redEye", "layer.redEye({x: 80, y: 70})"},
      {"removeObject", "layer.removeObject()"},
  };
  if (patchy::ui::gmic_filters_available()) {
    calls.push_back({"applyGmic", "layer.applyGmic('fx_sepia')"});
  }
  for (const bool old_paint : {false, true}) {
    Scene scene(kept_adjustment_document(old_paint));
    scene.select(kSelection);
    MainWindowTestAccess::mark_active_session_saved(scene.window);
    const auto before = layer_states(std::as_const(scene.document()));
    const auto depth = scene.undo_depth();
    auto source = QStringLiteral(
        "var layer = app.activeDocument.activeLayer;\n"
        "var path = {subpaths: [{anchors: [{x: 20, y: 20}, {x: 80, y: 20}, {x: 50, y: 70}]}]};\n");
    for (const auto& call : calls) {
      source += QStringLiteral("try { %1; console.log('%2 ran'); } catch (e) { console.log('%2 threw ' + e.message); }\n")
                    .arg(QString::fromLatin1(call.source), QString::fromLatin1(call.name));
    }
    CHECK(run_script(scene.window, source));
    bool all_threw = true;
    for (const auto& call : calls) {
      if (!backlog_contains(scene.window, QString::fromLatin1(call.name) + QStringLiteral(" threw ") + kRefusal)) {
        all_threw = false;
        std::fprintf(stderr, "[FAIL-DETAIL] script %s%s did not throw the refusal\n", call.name,
                     old_paint ? " over old paint" : "");
      }
    }
    if (!all_threw) {
      for (const auto& line : scene.window.script_engine_host().message_backlog()) {
        std::fprintf(stderr, "[FAIL-DETAIL] %s\n", line.toUtf8().constData());
      }
    }
    CHECK(all_threw);
    CHECK(layer_states(std::as_const(scene.document())) == before);
    CHECK(scene.undo_depth() == depth);
    CHECK(!MainWindowTestAccess::active_session_is_modified(scene.window));
  }
}

// Review capture for the desk card: a brush stroke on the kept layer, answered in the status bar.
void ui_kept_adjustment_refusal_review_capture() {
  Scene scene(kept_adjustment_document(/*old_paint=*/false));
  scene.window.resize(1200, 760);
  QApplication::processEvents();
  scene.trigger("tools.brush");
  scene.stroke(QPoint(50, 60), QPoint(190, 120));
  CHECK(scene.message() == kRefusal);
  save_widget_artifact("ui_kept_adjustment_brush_refused", scene.window);
}

}  // namespace

std::vector<patchy::test::TestCase> adjustment_placeholder_tests() {
  return {
      {"ui_kept_adjustment_refuses_every_painting_tool", ui_kept_adjustment_refuses_every_painting_tool},
      {"ui_kept_adjustment_refuses_every_pixel_command", ui_kept_adjustment_refuses_every_pixel_command},
      {"ui_kept_adjustment_refuses_a_plug_in", ui_kept_adjustment_refuses_a_plug_in},
      {"ui_kept_adjustment_refuses_path_commands", ui_kept_adjustment_refuses_path_commands},
      {"ui_kept_adjustment_refuses_merge_onto_it", ui_kept_adjustment_refuses_merge_onto_it},
      {"ui_kept_adjustment_cursor_matches_the_refusal", ui_kept_adjustment_cursor_matches_the_refusal},
      {"ui_kept_adjustment_mask_and_layer_commands_still_work", ui_kept_adjustment_mask_and_layer_commands_still_work},
      {"ui_ordinary_empty_layer_still_takes_paint", ui_ordinary_empty_layer_still_takes_paint},
      {"ui_kept_adjustment_old_paint_survives_lifts_and_clears",
       ui_kept_adjustment_old_paint_survives_lifts_and_clears},
      {"ui_script_kept_adjustment_pixel_calls_throw", ui_script_kept_adjustment_pixel_calls_throw},
      {"ui_kept_adjustment_refusal_review_capture", ui_kept_adjustment_refusal_review_capture},
  };
}
