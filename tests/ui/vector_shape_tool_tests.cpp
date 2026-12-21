#include <QJsonObject>
#include <QFormLayout>
#include <QScopeGuard>
#include <QGroupBox>
#include <QLayout>
#include <QScrollBar>
#include <QSlider>
#include <QStatusBar>
#include "ui/angle_dial.hpp"
#include "ui/modifier_names.hpp"
#include "render/compositor.hpp"
#include <QAbstractItemView>
#include <QListView>
#include <QStandardItemModel>
#include <QToolBar>
#include "ui/edit_conversions.hpp"
#include "ui/tool_cursors.hpp"
#include "ui/canvas_widget.hpp"
#include "core/pattern_presets.hpp"
#include "ui/theme_manager.hpp"
#include "ui/theme_palette.hpp"
#include "ui/main_window.hpp"
#include "ui/panel_column.hpp"
#include "ui/app_settings.hpp"
#include "test_harness.hpp"
#include <QApplication>
#include <QSet>
#include <QElapsedTimer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QMetaObject>
#include <QIODevice>
#include <QStringList>
#include <QWidget>
#include <atomic>
#include <filesystem>
#include <fstream>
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
// Shape-tool vector mode tests: Shape-mode drags create shape layers (with
// combine ops extending them), Path mode populates the work path, Pixels mode
// keeps the legacy raster commit, and the mode rides new sessions.
#include "ui_test_support.hpp"
#include "ui/color_panel.hpp"
#include "core/document_path.hpp"
#include "core/palette_presets.hpp"
#include "core/pixel_buffer.hpp"
#include "core/pixel_tools.hpp"
#include "core/vector_shape.hpp"
#include "core/vector_raster.hpp"
#include "ui/custom_shape_library.hpp"
#include "ui/gradient_library.hpp"
#include "ui/gradient_manager_dialog.hpp"
#include "ui/shape_appearance_dialog.hpp"
#include "ui/transparency_checkerboard.hpp"
#include <QScrollBar>
#include <QSet>
#include "ui/stroke_preset_manager_dialog.hpp"
#include <QMessageBox>
#include <QTreeWidget>
#include <QLineEdit>
#include "ui/default_custom_shapes.hpp"
#include "ui/preset_grid_widget.hpp"
#include "ui/preset_tree_widget.hpp"
#include "ui/custom_shape_manager_dialog.hpp"
#include "ui/custom_shape_picker.hpp"
#include <QTreeWidgetItemIterator>
#include "ui/blend_mode_ui.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/measurement_units.hpp"
#include "ui/pattern_library.hpp"
#include "ui/shape_appearance_dialog.hpp"
#include "ui/unit_spin_box.hpp"
#include "ui/qt_paths.hpp"
#include "csh_test_builder.hpp"
#include "local_psd_fixtures.hpp"
#include "unicode_path_names.hpp"
#include "psd/psd_document_io.hpp"
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSpinBox>
#include <QImage>
#include <QDialogButtonBox>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QSizeGrip>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTimer>
#include <QMouseEvent>
#include <QToolBar>
#include <QFontMetrics>
#include <QToolButton>
#include <QPushButton>
#include <QEvent>
#include <QPainter>
#include <QStyleFactory>
#include <QStyleOptionComboBox>
#include <QTest>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <cstdio>
#include <cstring>
#include <list>

using namespace patchy::test::ui;

namespace {

// VectorSettingsGuard moved to ui_test_support.hpp (the readme screenshot
// scenes pin the same vector tool keys).

void shape_drag(patchy::ui::CanvasWidget& canvas, QPoint document_from, QPoint document_to) {
  drag(canvas, canvas.widget_position_for_document_point(document_from),
       canvas.widget_position_for_document_point(document_to));
  QApplication::processEvents();
  // A shape drawn as pixels stays pending until it is committed (GitHub issue 716); these
  // tests read the painted result. The pending state has its own tests (ui_pending_pixel_shape_).
  canvas.commit_pending_pixel_shape();
  QApplication::processEvents();
}

void ui_shape_tool_creates_shape_layer_and_undoes() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Shape);
  // A leaked corner radius would turn the drag into an 8-anchor rounded rect.
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(120, 140), QPoint(320, 260));

  CHECK(document.layers().size() == initial_layers + 1);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Rectangle 1");
  CHECK(patchy::layer_is_vector_shape(*layer));
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->fill.kind == patchy::VectorFillKind::Solid);
  CHECK(!content->stroke.enabled);
  CHECK(content->path.subpaths.size() == 1);
  CHECK(content->path.subpaths[0].anchors.size() == 4);
  CHECK(content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::Rectangle);
  CHECK(std::abs(content->origination[0].left - 120.0) < 0.5);
  CHECK(std::abs(content->origination[0].bottom - 260.0) < 0.5);
  CHECK(layer->bounds().width == 200);
  CHECK(layer->bounds().height == 120);
  // Default appearance: black fill baked into the pixel cache.
  const auto center = canvas_pixel(*canvas, QPoint(220, 200));
  CHECK(color_close(center, Qt::black, 8));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == initial_layers);
  const auto after_undo = canvas_pixel(*canvas, QPoint(220, 200));
  CHECK(color_close(after_undo, Qt::white, 8));
}

// A shape or text drag may begin on the pasteboard, as in Photoshop: the press
// used to be refused outside the document, while marquee drags were not.
void ui_shape_and_text_drags_start_off_canvas() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();
  // Zoom out so the pasteboard around the document is inside the widget.
  canvas->set_zoom(0.5);
  canvas->set_snap_enabled(false);
  QApplication::processEvents();

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Shape);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  CHECK(canvas->rect().contains(canvas->widget_position_for_document_point(QPoint(-60, 40))));
  shape_drag(*canvas, QPoint(-60, 40), QPoint(150, 200));

  CHECK(document.layers().size() == initial_layers + 1);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = active.has_value() ? document.find_layer(*active) : nullptr;
  CHECK(layer != nullptr);
  if (layer != nullptr) {
    CHECK(patchy::layer_is_vector_shape(*layer));
    const auto* content = layer->vector_shape();
    CHECK(content != nullptr && content->origination.size() == 1);
    if (content != nullptr && content->origination.size() == 1) {
      CHECK(std::abs(content->origination[0].left - (-60.0)) < 0.5);
      CHECK(std::abs(content->origination[0].right - 150.0) < 0.5);
    }
    CHECK(layer->bounds().x == -60);
  }

  // The Text tool's box drag, from the pasteboard into the document.
  patchy::Document text_document(96, 64, patchy::PixelFormat::rgba8());
  patchy::ui::CanvasWidget text_canvas;
  text_canvas.resize(420, 300);
  text_canvas.set_document(&text_document);
  text_canvas.set_zoom(2.0);
  text_canvas.set_snap_enabled(false);
  QPoint requested_point;
  QRect requested_box;
  int requests = 0;
  text_canvas.set_text_requested_callback([&](QPoint point, QRect box) {
    requested_point = point;
    requested_box = box;
    ++requests;
  });
  text_canvas.set_tool(patchy::ui::CanvasTool::Text);
  text_canvas.show();
  QApplication::processEvents();
  drag(text_canvas, text_canvas.widget_position_for_document_point(QPoint(-12, -8)),
       text_canvas.widget_position_for_document_point(QPoint(40, 30)));
  CHECK(requests == 1);
  CHECK(requested_box.isValid());
  CHECK(requested_box.left() == -12);
  CHECK(requested_box.top() == -8);
  CHECK(requested_point == QPoint(-12, -8));
  // A plain click on the pasteboard places point text there too.
  click_widget_like_a_user(text_canvas, text_canvas.widget_position_for_document_point(QPoint(-20, 10)));
  CHECK(requests == 2);
  CHECK(requested_point == QPoint(-20, 10));
  CHECK(!requested_box.isValid() || requested_box.isEmpty());
}

void ui_shape_tool_combine_extends_active_shape_layer() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(100, 100), QPoint(400, 300));
  const auto layers_after_first = document.layers().size();

  auto* combine_combo = window.findChild<QComboBox*>(QStringLiteral("vectorCombineCombo"));
  CHECK(combine_combo != nullptr);
  combine_combo->setCurrentIndex(2);  // Subtract
  shape_drag(*canvas, QPoint(200, 160), QPoint(300, 240));

  CHECK(document.layers().size() == layers_after_first);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->path.subpaths.size() == 2);
  CHECK(content->path.subpaths[1].op == patchy::PathCombineOp::Subtract);
  CHECK(content->path.subpaths[1].shape_group == 1);
  CHECK(content->origination.size() == 2);
  CHECK(patchy::layer_vector_block_dirty(*layer));
  // The subtracted interior shows the white background again.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(250, 200)), Qt::white, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(150, 130)), Qt::black, 8));
}

void ui_shape_tool_path_mode_populates_work_path() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Path);

  shape_drag(*canvas, QPoint(150, 150), QPoint(350, 280));
  CHECK(document.layers().size() == initial_layers);
  const auto* work = document.work_path();
  CHECK(work != nullptr);
  CHECK(work->path().subpaths.size() == 1);
  CHECK(work->path().subpaths[0].anchors.size() == 4);
  CHECK(work->dirty());

  // A second drag extends the same work path in a new shape group.
  shape_drag(*canvas, QPoint(400, 150), QPoint(500, 250));
  CHECK(document.work_path()->path().subpaths.size() == 2);
  CHECK(document.work_path()->path().subpaths[1].shape_group == 1);

  // The persisted mode rides new document sessions.
  patchy::Document extra(320, 240, patchy::PixelFormat::rgb8());
  extra.add_pixel_layer("Base", solid_pixels(320, 240, patchy::PixelFormat::rgb8(), QColor(Qt::white)));
  window.add_document_session(std::move(extra), QStringLiteral("Second"));
  QApplication::processEvents();
  auto* second_canvas = require_canvas(window);
  CHECK(second_canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Path);
}

// A Palette swatch click recolors the options-bar solid Fill and the selected shape layer
// (GitHub issue 61); gradient paint is left alone.
void ui_palette_swatch_click_recolors_selected_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette_revision = 1;
  document.palette_editing() = editing;
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  auto* grid = window.findChild<QWidget*>(QStringLiteral("paletteSwatchGrid"));
  CHECK(grid != nullptr);
  const auto click_swatch = [grid](int index) {
    const QPoint center((index % 12) * 20 + 9, (index / 12) * 20 + 9);
    send_mouse(*grid, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*grid, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };
  const auto swatch = [preset](int index) { return preset->colors[static_cast<std::size_t>(index)]; };

  require_action_by_text(window, QStringLiteral("Ellipse"))->trigger();
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(0);  // Shape
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill = {};
  fill.kind = patchy::VectorFillKind::Solid;
  fill.color = {10, 20, 30};
  shape_drag(*canvas, QPoint(150, 150), QPoint(350, 280));
  const auto shape_id = std::as_const(document).active_layer_id();
  CHECK(shape_id.has_value());
  const auto shape = [&]() -> const patchy::VectorShapeContent* {
    const auto* layer = std::as_const(document).find_layer(shape_id.value_or(0));
    return layer != nullptr ? layer->vector_shape() : nullptr;
  };
  CHECK(shape() != nullptr);
  if (shape() == nullptr) {
    return;
  }
  CHECK(shape()->fill.color == (patchy::RgbColor{10, 20, 30}));

  // Solid fill: the box and the layer take the swatch, as one undo step.
  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  click_swatch(8);
  CHECK(fill.kind == patchy::VectorFillKind::Solid);
  CHECK(fill.color == swatch(8));
  CHECK(shape()->fill.color == swatch(8));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(canvas->primary_color() == QColor(swatch(8).red, swatch(8).green, swatch(8).blue));

  // Another tool: the swatch only sets the foreground.
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  QApplication::processEvents();
  click_swatch(9);
  CHECK(shape()->fill.color == swatch(8));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);

  // Gradient fill: left alone.
  require_action_by_text(window, QStringLiteral("Ellipse"))->trigger();
  QApplication::processEvents();
  fill.kind = patchy::VectorFillKind::Gradient;
  CHECK(patchy::ui::MainWindowTestAccess::apply_options_bar_appearance(window));
  const auto gradient_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  click_swatch(10);
  CHECK(shape()->fill.kind == patchy::VectorFillKind::Gradient);
  CHECK(shape()->fill.color == swatch(8));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == gradient_depth);
}

// GitHub issue 67: an Eyedropper pick recolors the selected shape layer and the options-bar
// solid Fill the way a swatch click does, as one undo step. An Alt-pick from a painting tool
// only sets the foreground.
void ui_eyedropper_pick_recolors_selected_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Two sample patches on the bottom pixel layer.
  patchy::Layer* background = nullptr;
  for (auto& layer : document.layers()) {
    if (layer.kind() == patchy::LayerKind::Pixel && !layer.pixels().empty()) {
      background = &layer;
      break;
    }
  }
  CHECK(background != nullptr);
  if (background == nullptr) {
    return;
  }
  fill_pixel_rect(background->pixels(), QRect(0, 0, 60, 60), QColor(200, 100, 50));
  fill_pixel_rect(background->pixels(), QRect(0, 70, 60, 60), QColor(20, 160, 90));
  canvas->document_changed();
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Ellipse"))->trigger();
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(0);  // Shape
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill = {};
  fill.kind = patchy::VectorFillKind::Solid;
  fill.color = {10, 20, 30};
  shape_drag(*canvas, QPoint(150, 150), QPoint(350, 280));
  const auto shape_id = std::as_const(document).active_layer_id();
  CHECK(shape_id.has_value());
  const auto shape = [&]() -> const patchy::VectorShapeContent* {
    const auto* layer = std::as_const(document).find_layer(shape_id.value_or(0));
    return layer != nullptr ? layer->vector_shape() : nullptr;
  };
  CHECK(shape() != nullptr);
  if (shape() == nullptr) {
    return;
  }

  const auto pick = [&](QPoint document_point, Qt::KeyboardModifiers modifiers) {
    const auto widget_point = canvas->widget_position_for_document_point(document_point);
    send_mouse(*canvas, QEvent::MouseButtonPress, widget_point, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
  };

  // Eyedropper tool: the shape and the Fill box take the picked color.
  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  require_action_by_text(window, QStringLiteral("Pick"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Eyedropper);
  pick(QPoint(30, 30), Qt::NoModifier);
  CHECK(canvas->primary_color() == QColor(200, 100, 50));
  CHECK(fill.color == (patchy::RgbColor{200, 100, 50}));
  CHECK(shape()->fill.color == (patchy::RgbColor{200, 100, 50}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);

  // Alt-pick from the Brush: foreground only.
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  QApplication::processEvents();
  pick(QPoint(30, 100), Qt::AltModifier);
  CHECK(canvas->primary_color() == QColor(20, 160, 90));
  CHECK(shape()->fill.color == (patchy::RgbColor{200, 100, 50}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);

  // Undo takes the shape back to its drawn color.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(shape() != nullptr && shape()->fill.color == (patchy::RgbColor{10, 20, 30}));
}

// GitHub issue 67: a color chosen in the Foreground color panel while a shape
// tool is active recolors the options-bar Fill and the selected shape, debounced
// so a drag through the picker is one undo step; gradient fills are left alone.
void ui_foreground_panel_color_recolors_selected_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  require_action_by_text(window, QStringLiteral("Ellipse"))->trigger();
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(0);  // Shape
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill = {};
  fill.kind = patchy::VectorFillKind::Solid;
  fill.color = {10, 20, 30};
  shape_drag(*canvas, QPoint(150, 150), QPoint(350, 280));
  const auto shape_id = std::as_const(document).active_layer_id();
  CHECK(shape_id.has_value());
  const auto shape = [&]() -> const patchy::VectorShapeContent* {
    const auto* layer = std::as_const(document).find_layer(shape_id.value_or(0));
    return layer != nullptr ? layer->vector_shape() : nullptr;
  };
  CHECK(shape() != nullptr);
  if (shape() == nullptr) {
    return;
  }

  auto* foreground_button = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  CHECK(foreground_button != nullptr);
  foreground_button->click();
  QApplication::processEvents();
  auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr);
  auto* picker = dialog != nullptr
                     ? dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"))
                     : nullptr;
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }

  // The Fill box follows at once; the layer follows after the debounce, as one step.
  const auto depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  picker->setCurrentColor(QColor(200, 100, 50));
  QApplication::processEvents();
  CHECK(canvas->primary_color() == QColor(200, 100, 50));
  CHECK(fill.color == (patchy::RgbColor{200, 100, 50}));
  process_events_for(400);
  CHECK(shape()->fill.color == (patchy::RgbColor{200, 100, 50}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);

  // Two quick changes (a drag through the picker) coalesce into one undo step.
  picker->setCurrentColor(QColor(10, 200, 10));
  picker->setCurrentColor(QColor(20, 160, 90));
  process_events_for(400);
  CHECK(shape()->fill.color == (patchy::RgbColor{20, 160, 90}));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);

  // Gradient fill: the paint kind is an explicit choice, so the color is ignored.
  fill.kind = patchy::VectorFillKind::Gradient;
  CHECK(patchy::ui::MainWindowTestAccess::apply_options_bar_appearance(window));
  const auto gradient_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  picker->setCurrentColor(QColor(220, 30, 30));
  process_events_for(400);
  CHECK(shape()->fill.kind == patchy::VectorFillKind::Gradient);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == gradient_depth);
  dialog->close();
  QApplication::processEvents();
}

void ui_shape_tool_pixels_mode_keeps_raster_commit() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(2);  // Pixels
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Pixels);
  canvas->set_primary_color(Qt::black);
  canvas->set_fill_shapes(true);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);

  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  CHECK(document.layers().size() == initial_layers);
  CHECK(document.work_path() == nullptr);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  CHECK(!patchy::layer_is_vector_shape(*document.find_layer(*active)));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), Qt::black, 8));
}

void ui_line_shape_layer_uses_weight_and_stroke_settings() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Line);
  auto* weight_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorLineWeightSpin"));
  CHECK(weight_spin != nullptr);
  weight_spin->setValue(10);

  shape_drag(*canvas, QPoint(100, 200), QPoint(300, 200));
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Line 1");
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::Line);
  CHECK(std::abs(content->origination[0].line_weight - 10.0) < 1e-9);
  // A 10 px weight centered on y=200 rasterizes a band 195..205.
  CHECK(layer->bounds().height == 10);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 200)), Qt::black, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 212)), Qt::white, 8));
}

void pen_click(patchy::ui::CanvasWidget& canvas, QPoint document_point) {
  const auto widget_point = canvas.widget_position_for_document_point(document_point);
  drag(canvas, widget_point, widget_point);
  QApplication::processEvents();
}

void ui_pen_tool_click_and_close_creates_shape_layer() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Shape);
  pen_click(*canvas, QPoint(100, 100));
  CHECK(canvas->pen_session_active());
  pen_click(*canvas, QPoint(300, 100));
  pen_click(*canvas, QPoint(200, 250));
  // Clicking the first anchor closes and commits the shape.
  pen_click(*canvas, QPoint(100, 100));
  CHECK(!canvas->pen_session_active());

  CHECK(document.layers().size() == initial_layers + 1);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Shape 1");
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->path.subpaths.size() == 1);
  CHECK(content->path.subpaths[0].closed);
  CHECK(content->path.subpaths[0].anchors.size() == 3);
  CHECK(content->origination.empty());
  // Default black fill inside the triangle; white outside.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 140)), Qt::black, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(110, 240)), Qt::white, 8));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == initial_layers);
}

void ui_pen_tool_path_mode_keys_and_handles() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  const auto initial_layers = document.layers().size();
  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path

  // Click, click, drag-for-smooth-handles, Backspace pops it, Enter commits.
  pen_click(*canvas, QPoint(100, 100));
  pen_click(*canvas, QPoint(260, 120));
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(200, 240)),
       canvas->widget_position_for_document_point(QPoint(260, 280)));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Backspace);
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->pen_session_active());
  const auto* work = document.work_path();
  CHECK(work != nullptr);
  CHECK(work->path().subpaths.size() == 1);
  CHECK(!work->path().subpaths[0].closed);
  CHECK(work->path().subpaths[0].anchors.size() == 2);
  CHECK(document.layers().size() == initial_layers);  // no shape layer in Path mode

  // A drag places a smooth anchor with mirrored handles.
  pen_click(*canvas, QPoint(400, 100));
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(500, 200)),
       canvas->widget_position_for_document_point(QPoint(540, 240)));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(document.work_path()->path().subpaths.size() == 2);
  const auto& smooth_subpath = document.work_path()->path().subpaths[1];
  CHECK(smooth_subpath.anchors.size() == 2);
  CHECK(smooth_subpath.anchors[1].smooth);
  CHECK(std::abs(smooth_subpath.anchors[1].out_x - 540.0) < 1.5);
  CHECK(std::abs(smooth_subpath.anchors[1].in_x - 460.0) < 1.5);

  // Escape cancels a session without touching the work path.
  pen_click(*canvas, QPoint(600, 100));
  pen_click(*canvas, QPoint(700, 100));
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->pen_session_active());
  CHECK(document.work_path()->path().subpaths.size() == 2);
}

// Creates a 200x120 rectangle shape layer at (100,100)-(300,220) and returns
// its layer id (Shape mode, zero corner radius).
patchy::LayerId make_rect_shape_layer(patchy::ui::MainWindow& window,
                                      patchy::ui::CanvasWidget& canvas) {
  canvas.set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  shape_drag(canvas, QPoint(100, 100), QPoint(300, 220));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  return *active;
}

void ui_direct_select_drags_anchor_with_single_undo() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  canvas->set_tool(patchy::ui::CanvasTool::DirectSelect);
  // Drag the top-left anchor from (100,100) to (60,70).
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(60, 70)));
  QApplication::processEvents();

  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_x - 60.0) < 1.0);
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_y - 70.0) < 1.0);
  // Editing the rectangle's anchors drops its live-shape annotation.
  CHECK(content->origination.empty());
  CHECK(patchy::layer_vector_block_dirty(*layer));
  CHECK(canvas->path_edit_has_selection());

  // The whole drag is one history entry: a single undo restores everything.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  const auto* restored = layer->vector_shape();
  CHECK(std::abs(restored->path.subpaths[0].anchors[0].anchor_x - 100.0) < 0.5);
  CHECK(restored->origination.size() == 1);
}

void ui_path_select_drags_whole_shape_group() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  canvas->set_tool(patchy::ui::CanvasTool::PathSelect);
  // Press on the top-left anchor: PathSelect grabs the whole group; drag by
  // (50, 30).
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(150, 130)));
  QApplication::processEvents();

  auto* layer = document.find_layer(layer_id);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  const auto& anchors = content->path.subpaths[0].anchors;
  CHECK(anchors.size() == 4);
  CHECK(std::abs(anchors[0].anchor_x - 150.0) < 1.0);
  CHECK(std::abs(anchors[2].anchor_x - 350.0) < 1.0);
  CHECK(std::abs(anchors[2].anchor_y - 250.0) < 1.0);
  CHECK(layer->bounds().x == 150);
  CHECK(layer->bounds().y == 130);
}

void ui_pen_adds_deletes_and_converts_anchors() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  // Click the middle of the top edge: adds an anchor (no new session).
  pen_click(*canvas, QPoint(200, 100));
  CHECK(!canvas->pen_session_active());
  auto* layer = document.find_layer(layer_id);
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 5);
  CHECK(layer->vector_shape()->origination.empty());
  // The insertion t comes from 24-step sampling, so the anchor lands within
  // half a sample step of the click.
  const auto inserted_x = layer->vector_shape()->path.subpaths[0].anchors[1].anchor_x;
  CHECK(std::abs(inserted_x - 200.0) < 12.0);

  // Clicking an anchor deletes it.
  const auto inserted_y = layer->vector_shape()->path.subpaths[0].anchors[1].anchor_y;
  pen_click(*canvas, QPoint(static_cast<int>(inserted_x), static_cast<int>(inserted_y)));
  CHECK(!canvas->pen_session_active());
  layer = document.find_layer(layer_id);
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 4);

  // Alt+click converts a corner anchor to smooth (handles appear).
  const auto corner = canvas->widget_position_for_document_point(QPoint(300, 100));
  send_mouse(*canvas, QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton,
             Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, corner, Qt::LeftButton, Qt::NoButton,
             Qt::AltModifier);
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  const auto& converted = layer->vector_shape()->path.subpaths[0].anchors[1];
  CHECK(converted.smooth);
  CHECK(std::abs(converted.out_x - converted.anchor_x) > 1.0);
}

void ui_path_select_combine_op_edit_applies() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  // Add an inner rectangle with Subtract (combine index 2).
  auto* combine_combo = window.findChild<QComboBox*>(QStringLiteral("vectorCombineCombo"));
  CHECK(combine_combo != nullptr);
  combine_combo->setCurrentIndex(2);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(160, 140), QPoint(240, 190));
  auto* layer = document.find_layer(layer_id);
  CHECK(layer->vector_shape()->path.subpaths.size() == 2);
  CHECK(layer->vector_shape()->path.subpaths[1].op == patchy::PathCombineOp::Subtract);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), Qt::white, 8));

  // Select the inner shape with PathSelect and flip it to Add via the combo.
  canvas->set_tool(patchy::ui::CanvasTool::PathSelect);
  const auto inner_anchor = canvas->widget_position_for_document_point(QPoint(160, 140));
  drag(*canvas, inner_anchor, inner_anchor);
  QApplication::processEvents();
  CHECK(canvas->path_edit_has_selection());
  combine_combo->setCurrentIndex(1);  // Add
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  CHECK(layer->vector_shape()->path.subpaths[1].op == patchy::PathCombineOp::Add);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), Qt::black, 8));
}

void ui_vector_mask_from_current_path_masks_layer() {
  VectorSettingsGuard settings_guard;
  patchy::Document base(400, 300, patchy::PixelFormat::rgb8());
  base.add_pixel_layer("Red", solid_pixels(400, 300, patchy::PixelFormat::rgb8(), QColor(200, 30, 30)));
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(base), QStringLiteral("Vector Mask"));
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Build a work path over the left half, then convert it to a vector mask.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(0, 0), QPoint(200, 300));
  CHECK(document.work_path() != nullptr);

  auto* action = window.findChild<QAction*>(QStringLiteral("layerVectorMaskCurrentPathAction"));
  CHECK(action != nullptr);
  action->trigger();
  QApplication::processEvents();

  const auto active = document.active_layer_id();
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->vector_mask() != nullptr);
  CHECK(layer->vector_mask()->path.subpaths.size() == 1);
  CHECK(canvas->layer_edit_target() == patchy::ui::CanvasWidget::LayerEditTarget::VectorMask);
  // Left half stays red, right half is masked to the checkerboard/white.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(100, 150)), QColor(200, 30, 30), 8));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(300, 150)), QColor(200, 30, 30), 8));

  // The row grew a vector-mask thumbnail.
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* item = require_layer_item(*layer_list, QStringLiteral("Red"));
  auto* row = layer_list->itemWidget(item);
  CHECK(row != nullptr);
  CHECK(row->findChild<QLabel*>(QStringLiteral("layerVectorMaskThumbnail")) != nullptr);

  // The pen extends the mask path while the vector-mask target is active.
  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  pen_click(*canvas, QPoint(250, 50));
  pen_click(*canvas, QPoint(380, 50));
  pen_click(*canvas, QPoint(320, 250));
  pen_click(*canvas, QPoint(250, 50));  // close
  QApplication::processEvents();
  layer = document.find_layer(*active);
  CHECK(layer->vector_mask()->path.subpaths.size() == 2);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(315, 100)), QColor(200, 30, 30), 8));
}

void ui_vector_mask_shift_click_disable_and_rasterize() {
  VectorSettingsGuard settings_guard;
  patchy::Document base(400, 300, patchy::PixelFormat::rgb8());
  base.add_pixel_layer("Red", solid_pixels(400, 300, patchy::PixelFormat::rgb8(), QColor(200, 30, 30)));
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(base), QStringLiteral("Vector Mask 2"));
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(0, 0), QPoint(200, 300));
  window.findChild<QAction*>(QStringLiteral("layerVectorMaskCurrentPathAction"))->trigger();
  QApplication::processEvents();
  const auto active = document.active_layer_id();

  // Shift-click the vector-mask thumbnail disables the mask (full red again).
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Red"),
                            QStringLiteral("layerVectorMaskThumbnail"), Qt::ShiftModifier);
  QApplication::processEvents();
  auto* layer = document.find_layer(*active);
  CHECK(layer->vector_mask() != nullptr);
  CHECK(layer->vector_mask()->disabled);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(300, 150)), QColor(200, 30, 30), 8));
  click_layer_row_thumbnail(*layer_list, QStringLiteral("Red"),
                            QStringLiteral("layerVectorMaskThumbnail"), Qt::ShiftModifier);
  QApplication::processEvents();
  layer = document.find_layer(*active);
  CHECK(!layer->vector_mask()->disabled);

  // Rasterize converts the coverage into the raster layer mask.
  window.findChild<QAction*>(QStringLiteral("layerVectorMaskRasterizeAction"))->trigger();
  QApplication::processEvents();
  layer = document.find_layer(*active);
  CHECK(layer->vector_mask() == nullptr);
  CHECK(layer->mask().has_value());
  CHECK(*layer->mask()->pixels.pixel(100, 150) == 255);
  CHECK(*layer->mask()->pixels.pixel(300, 150) == 0);
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(300, 150)), QColor(200, 30, 30), 8));

  // Delete the raster mask path: Vector Mask > Delete now errors politely
  // (no vector mask) without crashing.
  window.findChild<QAction*>(QStringLiteral("layerVectorMaskDeleteAction"))->trigger();
  QApplication::processEvents();
  CHECK(document.find_layer(*active)->mask().has_value());
}

QDialog* find_top_level_dialog(const QString& object_name);

void ui_free_transform_scales_shape_layer_crisply() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  auto* free_transform_action = window.findChild<QAction*>(QStringLiteral("editFreeTransformAction"));
  CHECK(free_transform_action != nullptr);
  free_transform_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  // Drag the bottom-right handle outward: (300,220) -> (500,340).
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(300, 220)),
       canvas->widget_position_for_document_point(QPoint(500, 340)));
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  const auto& anchors = content->path.subpaths[0].anchors;
  CHECK(std::abs(anchors[2].anchor_x - 500.0) < 2.0);
  CHECK(std::abs(anchors[2].anchor_y - 340.0) < 2.0);
  // A pure axis-aligned scale keeps the live-rect annotation, scaled.
  CHECK(content->origination.size() == 1);
  CHECK(std::abs(content->origination[0].right - 500.0) < 2.0);
  CHECK(patchy::layer_vector_block_dirty(*layer));
  // The re-raster is crisp: bounds match the scaled path, and the pixels come
  // from the rasterizer (fill reaches exactly to the new edges).
  CHECK(std::abs(layer->bounds().x - 100) <= 1);
  CHECK(std::abs(layer->bounds().x + layer->bounds().width - 500) <= 1);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(490, 330)), Qt::black, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(510, 330)), Qt::white, 8));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  CHECK(std::abs(layer->vector_shape()->path.subpaths[0].anchors[2].anchor_x - 300.0) < 0.5);
}

// Free Transform's box on a shape hugs the ink, stroke included, but the commit
// transforms only the path and keeps the stroke width. The path must map so the
// redrawn ink fills the dragged box: before, a 20 px outside stroke made the
// fixed corner creep 3 px per transform and the dragged corner miss the box.
void ui_free_transform_shape_with_outside_stroke_lands_on_box() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);
  {
    auto* layer = document.find_layer(layer_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    auto content = *layer->vector_shape();
    content.stroke.enabled = true;
    content.stroke.width = 20.0;
    content.stroke.alignment = patchy::VectorStrokeAlignment::Outside;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = patchy::RgbColor{200, 30, 30};
    layer->set_vector_shape(std::move(content));
    patchy::update_vector_shape_raster(*layer, patchy::Rect::from_size(document.width(), document.height()),
                                       &document.metadata().patterns);
    canvas->document_changed();
    QApplication::processEvents();
  }
  const auto ink = [&] { return document.find_layer(layer_id)->bounds(); };
  CHECK(ink().x == 80 && ink().y == 80 && ink().width == 240 && ink().height == 160);

  // Shift frees the aspect ratio (the Photoshop CC default pairing).
  const QPoint targets[] = {QPoint(400, 300), QPoint(360, 330)};
  for (const auto target : targets) {
    const auto before = ink();
    require_action(window, "editFreeTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->free_transform_active());
    drag(*canvas, canvas->widget_position_for_document_point(QPoint(before.x + before.width, before.y + before.height)),
         canvas->widget_position_for_document_point(target), Qt::ShiftModifier);
    QApplication::processEvents();
    send_key(*canvas, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(!canvas->free_transform_active());
    const auto after = ink();
    CHECK(std::abs(after.x - 80) <= 1 && std::abs(after.y - 80) <= 1);
    CHECK(std::abs(after.x + after.width - target.x()) <= 1);
    CHECK(std::abs(after.y + after.height - target.y()) <= 1);
    const auto* content = document.find_layer(layer_id)->vector_shape();
    CHECK(content != nullptr && content->stroke.width == 20.0);
    const auto path = content->path.bounds();
    CHECK(path.has_value() && std::abs(path->left - 100.0) < 1.0 && std::abs(path->right - (target.x() - 20.0)) < 1.0);
  }
}

// A Free Transform that leaves a shape wholly on the pasteboard used to bake
// it clipped to the canvas, i.e. to nothing: the Move tool reported "Click an
// editable layer to move" and the shape could not be brought back. The bake
// now covers the shape wherever it sits, so the plain Move drag returns it.
void ui_shape_moved_off_canvas_by_free_transform_moves_back() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  canvas->set_auto_select_layer(false);
  canvas->set_zoom(0.25);
  QApplication::processEvents();
  const auto on_canvas = canvas->widget_position_for_document_point(QPoint(200, 160));
  const auto below_canvas = canvas->widget_position_for_document_point(QPoint(200, 1300));

  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  drag(*canvas, on_canvas, below_canvas);
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  const auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr && !layer->pixels().empty());
  CHECK(layer->bounds().y > document.height() && layer->bounds().width == 200 && layer->bounds().height == 120);

  drag(*canvas, below_canvas, on_canvas);
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  CHECK(layer->bounds().x == 100 && layer->bounds().y == 100);
  CHECK(layer->bounds().width == 200 && layer->bounds().height == 120);
  const auto path = layer->vector_shape()->path.bounds();
  CHECK(path.has_value() && std::abs(path->top - 100.0) < 0.5 && std::abs(path->bottom - 220.0) < 0.5);
}

void ui_polygon_tool_creates_polygons_and_stars() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_sides(QStringLiteral("tools/polygonSides"));
  SettingsValueRestorer saved_inset(QStringLiteral("tools/polygonStarInset"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Polygon);
  auto* sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
  auto* inset = window.findChild<QSpinBox*>(QStringLiteral("polygonStarInsetSpin"));
  CHECK(sides != nullptr);
  CHECK(inset != nullptr);
  sides->setValue(6);
  inset->setValue(0);

  // Center-out drag: center (300,300), first vertex at the cursor (300,200).
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(300, 300)),
       canvas->widget_position_for_document_point(QPoint(300, 200)));
  QApplication::processEvents();
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Polygon 1");
  const auto& hexagon = layer->vector_shape()->path.subpaths[0];
  CHECK(hexagon.anchors.size() == 6);
  CHECK(std::abs(hexagon.anchors[0].anchor_x - 300.0) < 1.0);
  CHECK(std::abs(hexagon.anchors[0].anchor_y - 200.0) < 1.0);
  // Inside the hexagon, clear of the two drag points the Polygon tool draws on it (its
  // center and first vertex, GitHub #690).
  CHECK(color_close(canvas_pixel(*canvas, QPoint(300, 340)), Qt::black, 8));

  // Star inset doubles the point count.
  inset->setValue(50);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(600, 300)),
       canvas->widget_position_for_document_point(QPoint(600, 220)));
  QApplication::processEvents();
  layer = document.find_layer(*document.active_layer_id());
  CHECK(layer->name() == "Polygon 2");
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 12);
}

void ui_custom_shape_stamps_and_defines() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  CHECK(combo != nullptr);
  CHECK(combo->count() >= 17);  // the code-generated builtins
  const auto heart_index = combo->findData(QStringLiteral("shape.builtin.heart"));
  CHECK(heart_index >= 0);
  combo->setCurrentIndex(heart_index);
  QApplication::processEvents();
  CHECK(canvas->custom_shape_path() != nullptr);

  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(300, 300)));
  QApplication::processEvents();
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Custom Shape 1");
  CHECK(layer->vector_shape()->path.subpaths.size() == 1);
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 6);
  // The heart lobes cover the upper half's center.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 180)), Qt::black, 8));

  // Define Custom Shape from the active shape layer's path, then stamp it.
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  QStringList user_shapes_before;
  for (const auto& entry : library.entries()) {
    user_shapes_before.append(entry.storage_id);
  }
  const auto entries_before = combo->count();
  // The action prompts for a name, prefilled with the generated fallback.
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("defineCustomShapeDialog"));
    CHECK(dialog != nullptr);
    auto* name_edit = dialog->findChild<QLineEdit*>(QStringLiteral("defineCustomShapeNameEdit"));
    CHECK(name_edit != nullptr);
    CHECK(!name_edit->text().isEmpty());
    name_edit->setText(QStringLiteral("Test Heart Copy"));
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("editDefineCustomShapeAction"))->trigger();
  QApplication::processEvents();
  CHECK(combo->count() == entries_before + 1);
  CHECK(combo->currentText() == QStringLiteral("Test Heart Copy"));
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(500, 100)),
       canvas->widget_position_for_document_point(QPoint(600, 200)));
  QApplication::processEvents();
  layer = document.find_layer(*document.active_layer_id());
  CHECK(layer->name() == "Custom Shape 2");
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 6);

  // Remove the shape the test defined so runs never accumulate user entries.
  QStringList added;
  for (const auto& entry : library.entries()) {
    if (!user_shapes_before.contains(entry.storage_id)) {
      added.append(entry.storage_id);
    }
  }
  for (const auto& storage_id : added) {
    CHECK(library.remove_shape(storage_id));
  }
}

// Shift, and the options-bar W/H link, keep a custom shape in its own proportions while it
// is drawn; Alt draws it from the center (a Discord report from Kubuntu: neither kept the
// heart in proportion). The link leaves the Rectangle tool free.
void ui_custom_shape_shift_and_link_keep_proportions() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* link_button = window.findChild<QPushButton*>(QStringLiteral("vectorShapeLinkSizeButton"));
  CHECK(link_button != nullptr);

  require_action(window, "toolCustomShapeAction")->trigger();
  QApplication::processEvents();
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  CHECK(combo != nullptr);
  const auto select_shape = [&](const char* id) {
    const auto index = combo->findData(QString::fromLatin1(id));
    CHECK(index >= 0);
    combo->setCurrentIndex(index);
    QApplication::processEvents();
  };
  // The bounds of the shape the last drag drew (Shift at the press adds it to the active
  // shape layer, so read the newest subpath).
  const auto last_shape_bounds = [&]() -> std::optional<patchy::VectorPathBounds> {
    const auto* layer = document.find_layer(*document.active_layer_id());
    if (layer == nullptr || layer->vector_shape() == nullptr || layer->vector_shape()->path.subpaths.empty()) {
      return std::nullopt;
    }
    patchy::VectorPath last;
    last.subpaths.push_back(layer->vector_shape()->path.subpaths.back());
    return last.bounds();
  };
  const auto edge_near = [](double a, double b) { return std::abs(a - b) < 0.75; };

  // The link is off the Custom Shape bar (GitHub issue 716: its Style row took the W / H
  // group's place); it stays usable for this tool before any shape layer exists, from the
  // Properties panel's twin.
  CHECK(!link_button->isVisible());
  CHECK(link_button->isEnabled());
  CHECK(!link_button->isChecked());

  select_shape("shape.builtin.heart");
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 200));
  auto bounds = last_shape_bounds();
  CHECK(bounds.has_value() && edge_near(bounds->right - bounds->left, 200.0) &&
        edge_near(bounds->bottom - bounds->top, 100.0));

  // Shift: the heart is authored 1:1, so it comes out square, sized to the smaller axis.
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(400, 100)),
       canvas->widget_position_for_document_point(QPoint(600, 180)), Qt::ShiftModifier);
  QApplication::processEvents();
  bounds = last_shape_bounds();
  CHECK(bounds.has_value() && edge_near(bounds->left, 400.0) && edge_near(bounds->top, 100.0) &&
        edge_near(bounds->right - bounds->left, 80.0) && edge_near(bounds->bottom - bounds->top, 80.0));

  // Shift with a narrow shape keeps its own proportions (the bolt is 0.6:1).
  select_shape("shape.builtin.lightning");
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 300)),
       canvas->widget_position_for_document_point(QPoint(300, 400)), Qt::ShiftModifier);
  QApplication::processEvents();
  bounds = last_shape_bounds();
  CHECK(bounds.has_value() && edge_near(bounds->right - bounds->left, 60.0) &&
        edge_near(bounds->bottom - bounds->top, 100.0));

  // Alt draws from the center (the from-center rect is an inclusive pixel rect shared with
  // Rectangle and Ellipse, so its far edges may land one pixel in). The press is clear of
  // the active layer's box (it ends at 480, 400): within 28.8 px of that corner a drag
  // turns the shape instead (GitHub issue 716).
  select_shape("shape.builtin.heart");
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(540, 440)),
       canvas->widget_position_for_document_point(QPoint(580, 460)), Qt::AltModifier);
  QApplication::processEvents();
  bounds = last_shape_bounds();
  CHECK(bounds.has_value() && edge_near(bounds->left, 500.0) && edge_near(bounds->top, 420.0) &&
        bounds->right > 578.5 && bounds->right < 580.5 && bounds->bottom > 458.5 && bounds->bottom < 460.5);

  // The link on: a plain drag keeps the proportions too, and a new layer is made.
  const auto layers_before = document.layers().size();
  link_button->setChecked(true);
  QApplication::processEvents();
  CHECK(canvas->custom_shape_keep_proportions());
  shape_drag(*canvas, QPoint(550, 200), QPoint(750, 260));
  CHECK(document.layers().size() == layers_before + 1);
  bounds = last_shape_bounds();
  CHECK(bounds.has_value() && edge_near(bounds->left, 550.0) && edge_near(bounds->top, 200.0) &&
        edge_near(bounds->right - bounds->left, 60.0) && edge_near(bounds->bottom - bounds->top, 60.0));
  // Dragging up and left keeps it square at the press corner (QRect::normalized() moves an
  // up-left drag's edges one pixel in, as for every shape tool).
  shape_drag(*canvas, QPoint(700, 560), QPoint(500, 510));
  bounds = last_shape_bounds();
  CHECK(bounds.has_value() && bounds->right > 698.5 && bounds->right < 700.5 && bounds->bottom > 558.5 &&
        bounds->bottom < 560.5 && bounds->right - bounds->left > 47.5 &&
        edge_near(bounds->right - bounds->left, bounds->bottom - bounds->top));

  // The link leaves the Rectangle tool's drags free.
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(200, 450), QPoint(400, 510));
  bounds = last_shape_bounds();
  // Within a pixel: the drag end snaps to the up-left heart's top edge (y 511).
  CHECK(bounds.has_value() && edge_near(bounds->right - bounds->left, 200.0) &&
        bounds->bottom - bounds->top > 59.5 && bounds->bottom - bounds->top < 61.5);
  link_button->setChecked(false);
  QApplication::processEvents();
  CHECK(!canvas->custom_shape_keep_proportions());

  // Style Fixed Ratio does it from the bar: 1 : 1 is the shape's own proportions.
  require_action(window, "toolCustomShapeAction")->trigger();
  QApplication::processEvents();
  auto* style = window.findChild<QComboBox*>(QStringLiteral("shapeStyleCombo"));
  CHECK(style != nullptr && style->isVisible());
  if (style != nullptr) {
    style->setCurrentIndex(1);
    QApplication::processEvents();
    shape_drag(*canvas, QPoint(800, 300), QPoint(1000, 360));
    bounds = last_shape_bounds();
    CHECK(bounds.has_value() && bounds->right - bounds->left > 40.0 &&
          edge_near(bounds->right - bounds->left, bounds->bottom - bounds->top));
    style->setCurrentIndex(0);
    QApplication::processEvents();
  }
}

void ui_custom_shape_builtin_geometry_refreshes() {
  // Builtin shape geometry is code-authoritative: a sidecar materialized by
  // an older build (simulated by tampering the stored path into a triangle)
  // is rewritten to the current code geometry by restore_default_shapes(),
  // while a user rename survives and refreshes never count as adds.
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto storage = directory.filePath(QStringLiteral("shapes"));
  const auto heart_id = QStringLiteral("shape.builtin.heart");
  const patchy::ui::BuiltinCustomShape* builtin_heart = nullptr;
  for (const auto& builtin : patchy::ui::builtin_custom_shapes()) {
    if (heart_id == QLatin1String(builtin.id)) {
      builtin_heart = &builtin;
    }
  }
  CHECK(builtin_heart != nullptr);

  QString sidecar_file;
  {
    patchy::ui::CustomShapeLibrary library(storage);
    CHECK(library.restore_default_shapes() ==
          static_cast<int>(patchy::ui::builtin_custom_shapes().size()));
    const auto* heart = library.find_entry_by_shape_id(heart_id);
    CHECK(heart != nullptr);
    // rename_shape re-sorts the entry vector, so `heart` dangles afterwards;
    // capture the storage id first.
    const auto heart_storage_id = heart->storage_id;
    CHECK(library.rename_shape(heart_storage_id, QStringLiteral("My Heart")));
    sidecar_file = storage + QStringLiteral("/") + heart_storage_id + QStringLiteral(".json");
  }

  patchy::VectorPath triangle;
  patchy::PathSubpath triangle_subpath;
  for (const auto& [x, y] : {std::pair{0.5, 0.0}, {1.0, 1.0}, {0.0, 1.0}}) {
    patchy::PathAnchor anchor;
    anchor.anchor_x = anchor.in_x = anchor.out_x = x;
    anchor.anchor_y = anchor.in_y = anchor.out_y = y;
    triangle_subpath.anchors.push_back(anchor);
  }
  triangle.subpaths.push_back(triangle_subpath);
  {
    QFile file(sidecar_file);
    CHECK(file.open(QIODevice::ReadOnly));
    auto object = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    object.insert(QStringLiteral("path"),
                  QString::fromStdString(patchy::serialize_vector_path(triangle)));
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    file.close();
  }

  {
    patchy::ui::CustomShapeLibrary library(storage);
    const auto* heart = library.find_entry_by_shape_id(heart_id);
    CHECK(heart != nullptr);
    CHECK(heart->path == triangle);  // the tampered sidecar loaded as written
    CHECK(library.restore_default_shapes() == 0);
    heart = library.find_entry_by_shape_id(heart_id);
    CHECK(heart != nullptr);
    CHECK(heart->path == builtin_heart->path);
    CHECK(heart->name == QStringLiteral("My Heart"));
  }
  {
    // The refresh reached the sidecar, not just the in-memory entry.
    patchy::ui::CustomShapeLibrary library(storage);
    const auto* heart = library.find_entry_by_shape_id(heart_id);
    CHECK(heart != nullptr);
    CHECK(heart->path == builtin_heart->path);
    CHECK(heart->name == QStringLiteral("My Heart"));
  }
}

void ui_custom_shape_library_folders_duplicates_and_keeps_deleted_defaults() {
  // The library edits behind the Custom Shapes manager (GitHub issue 486).
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto storage = directory.filePath(QStringLiteral("shapes"));
  const auto heart_id = QStringLiteral("shape.builtin.heart");
  const auto builtin_count = static_cast<int>(patchy::ui::builtin_custom_shapes().size());
  QString heart_storage_id;
  QString copy_storage_id;
  {
    patchy::ui::CustomShapeLibrary library(storage);
    CHECK(library.restore_default_shapes() == builtin_count);
    CHECK(library.has_all_default_shapes_introduced_after(0));
    CHECK(library.default_shapes_match_factory());
    heart_storage_id = library.find_entry_by_shape_id(heart_id)->storage_id;
    int changes = 0;
    QObject::connect(&library, &patchy::ui::CustomShapeLibrary::changed, [&changes] { ++changes; });
    CHECK(library.set_shape_folder(heart_storage_id, QStringLiteral("Mine")));
    CHECK(library.find_entry(heart_storage_id)->folder == QStringLiteral("Mine"));
    copy_storage_id = library.duplicate_shape(heart_storage_id);
    CHECK(!copy_storage_id.isEmpty());
    const auto* copy = library.find_entry(copy_storage_id);
    CHECK(copy != nullptr);
    CHECK(copy->name == QStringLiteral("Heart Copy"));
    CHECK(copy->folder == QStringLiteral("Mine"));
    CHECK(copy->id.startsWith(QStringLiteral("shape.user.")));
    CHECK(copy->path == library.find_entry(heart_storage_id)->path);
    CHECK(library.rename_shape(heart_storage_id, QStringLiteral("My Heart")));
    CHECK(!library.default_shapes_match_factory());
    CHECK(changes == 3);
  }
  {
    // Folder, copy and rename reached the sidecars; Restore's reset puts the
    // builtin back under its factory name and folder and leaves the copy.
    patchy::ui::CustomShapeLibrary library(storage);
    CHECK(library.find_entry(heart_storage_id)->name == QStringLiteral("My Heart"));
    CHECK(library.find_entry(heart_storage_id)->folder == QStringLiteral("Mine"));
    CHECK(library.find_entry(copy_storage_id) != nullptr);
    CHECK(library.reset_default_shapes_to_factory() == 1);
    CHECK(library.find_entry(heart_storage_id)->name == QStringLiteral("Heart"));
    CHECK(library.find_entry(heart_storage_id)->folder == QStringLiteral("Symbols"));
    CHECK(library.default_shapes_match_factory());
    int changes = 0;
    QObject::connect(&library, &patchy::ui::CustomShapeLibrary::changed, [&changes] { ++changes; });
    CHECK(library.remove_shapes({heart_storage_id, copy_storage_id, QStringLiteral("missing")}) == 2);
    CHECK(changes == 1);
  }
  {
    // A seeded install (stamp at the current version) keeps the deleted
    // builtin deleted; the manager's Restore (version 0) brings it back.
    patchy::ui::CustomShapeLibrary library(storage);
    CHECK(library.find_entry_by_shape_id(heart_id) == nullptr);
    CHECK(library.find_entry(copy_storage_id) == nullptr);
    CHECK(library.restore_default_shapes(patchy::ui::kDefaultCustomShapesVersion) == 0);
    CHECK(library.find_entry_by_shape_id(heart_id) == nullptr);
    CHECK(library.has_all_default_shapes_introduced_after(patchy::ui::kDefaultCustomShapesVersion));
    CHECK(!library.has_all_default_shapes_introduced_after(0));
    CHECK(library.restore_default_shapes() == 1);
    CHECK(library.find_entry_by_shape_id(heart_id) != nullptr);
    CHECK(library.default_shapes_match_factory());
  }
}

void ui_custom_shape_manager_edits_reach_the_shape_picker() {
  // Edit > Presets > Shapes Manager... (GitHub issue 486): rename and
  // duplicate show in the options bar Shape picker at once, and Use Shape
  // picks the shape for the Custom Shape tool. The List view (the grid has its own test).
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  SettingsValueRestorer saved_manager_view{QString::fromLatin1(patchy::ui::kCustomShapeManagerGridViewKey)};
  patchy::ui::app_settings().setValue(QLatin1String(patchy::ui::kCustomShapeManagerGridViewKey), false);
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  QApplication::processEvents();
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  CHECK(combo != nullptr);
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  library.ensure_bundled_shapes_loaded(QStringLiteral(":/no-shape-pack"));  // builtins only: the pack has its own tests (GitHub #521)
  // A copy: add_shape reallocates the entry vector.
  const auto heart_path = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.heart"))->path;
  const auto storage_id = library.add_shape(QStringLiteral("Manager Shape"), heart_path);
  CHECK(!storage_id.isEmpty());
  const auto shape_id = library.find_entry(storage_id)->id;
  combo->setCurrentIndex(combo->findData(QStringLiteral("shape.builtin.star")));
  QApplication::processEvents();
  const auto count_before = combo->count();
  QString copy_storage_id;

  bool ran = false;
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("customShapeManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) {
      return;
    }
    auto* tree = static_cast<patchy::ui::PresetTreeWidget*>(
        manager->findChild<QTreeWidget*>(QStringLiteral("customShapeManagerTree")));
    auto* name_edit = manager->findChild<QLineEdit*>(QStringLiteral("customShapeManagerNameEdit"));
    auto* duplicate_button = manager->findChild<QPushButton*>(QStringLiteral("customShapeManagerDuplicateButton"));
    auto* use_button = manager->findChild<QPushButton*>(QStringLiteral("customShapeManagerUseButton"));
    auto* preview = manager->findChild<QLabel*>(QStringLiteral("customShapeManagerPreview"));
    CHECK(tree != nullptr && name_edit != nullptr && duplicate_button != nullptr && use_button != nullptr &&
          preview != nullptr);
    // The picker's current shape is preselected.
    CHECK(tree->current_id() == library.find_entry_by_shape_id(QStringLiteral("shape.builtin.star"))->storage_id);
    QTreeWidgetItem* row = nullptr;
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
      if (patchy::ui::PresetTreeWidget::item_entry_id(*it) == storage_id) {
        row = *it;
      }
    }
    CHECK(row != nullptr);
    tree->setCurrentItem(row);
    QApplication::processEvents();
    CHECK(name_edit->text() == QStringLiteral("Manager Shape"));
    CHECK(!preview->pixmap().isNull());
    name_edit->setText(QStringLiteral("Renamed Shape"));
    QMetaObject::invokeMethod(name_edit, "editingFinished");
    QApplication::processEvents();
    CHECK(combo->itemText(combo->findData(shape_id)) == QStringLiteral("Renamed Shape"));
    duplicate_button->click();
    QApplication::processEvents();
    CHECK(combo->count() == count_before + 1);
    copy_storage_id = tree->current_id();
    CHECK(library.find_entry(copy_storage_id) != nullptr &&
          library.find_entry(copy_storage_id)->name == QStringLiteral("Renamed Shape Copy"));
    // Back to the renamed shape, then Use Shape.
    for (QTreeWidgetItemIterator it(tree); *it != nullptr; ++it) {
      if (patchy::ui::PresetTreeWidget::item_entry_id(*it) == storage_id) {
        tree->setCurrentItem(*it);
      }
    }
    QApplication::processEvents();
    save_widget_artifact("ui_custom_shape_manager_dialog", *manager);
    CHECK(use_button->isEnabled());
    ran = true;
    use_button->click();
  }));
  require_action(window, "editPresetsCustomShapesAction")->trigger();
  QApplication::processEvents();
  CHECK(ran);
  CHECK(combo->currentData().toString() == shape_id);
  CHECK(canvas->custom_shape_path() != nullptr && *canvas->custom_shape_path() == heart_path);
  CHECK(library.remove_shapes({storage_id, copy_storage_id}) == 2);  // keep repeated runs clean
  CHECK(combo->findData(shape_id) < 0);
}

void ui_custom_shape_csh_import_reads_unicode_paths_and_stamps_holes() {
  // Photoshop .csh import (GitHub issue 486): CustomShapeLibrary::import_csh
  // behind the Custom Shapes manager's Import, then a stamp of the imported
  // frame keeps its hole.
  const auto bytes = patchy::test::make_test_csh(patchy::test::sample_test_csh_shapes());
  const auto dir = std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"custom-shape-csh"));
  QTemporaryDir library_dir;
  CHECK(library_dir.isValid());
  patchy::ui::CustomShapeLibrary scratch(library_dir.filePath(QStringLiteral("shapes")));
  for (const auto stem : patchy::test::kUnicodePathStems) {
    auto target = dir / patchy::test::unicode_path_piece(stem);
    target += ".csh";
    {
      std::ofstream out(target, std::ios::binary);
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    QString error;
    QStringList warnings;
    int changes = 0;
    const auto connection =
        QObject::connect(&scratch, &patchy::ui::CustomShapeLibrary::changed, [&changes] { ++changes; });
    const auto added = scratch.import_csh(patchy::ui::to_qstring(target), error, warnings);
    QObject::disconnect(connection);
    CHECK(added.size() == 2);
    CHECK(error.isEmpty() && warnings.isEmpty());
    CHECK(changes == 1);  // one refresh of the Shape picker per file
    const auto folder = QFileInfo(patchy::ui::to_qstring(target)).completeBaseName();
    for (const auto& storage_id : added) {
      const auto* entry = scratch.find_entry(storage_id);
      CHECK(entry != nullptr && entry->folder == folder);
      CHECK(entry != nullptr && entry->id.startsWith(QStringLiteral("shape.user.")));
    }
  }
  {
    QString error;
    QStringList warnings;
    CHECK(scratch.import_csh(patchy::ui::to_qstring(dir / "missing.csh"), error, warnings).isEmpty());
    CHECK(!error.isEmpty());
    auto garbage = dir / "garbage.csh";
    std::ofstream(garbage, std::ios::binary) << "not a shape file";
    error.clear();
    CHECK(scratch.import_csh(patchy::ui::to_qstring(garbage), error, warnings).isEmpty());
    CHECK(error == QStringLiteral("Not a Photoshop custom shapes file"));
  }

  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  QString error;
  QStringList warnings;
  auto first_file = dir / patchy::test::unicode_path_piece(patchy::test::kUnicodePathStems[0]);
  first_file += ".csh";
  const auto added = library.import_csh(patchy::ui::to_qstring(first_file), error, warnings);
  CHECK(added.size() == 2);
  if (added.size() != 2) {
    return;
  }
  const auto frame_id = library.find_entry(added.front())->name.startsWith(QStringLiteral("Frame"))
                            ? library.find_entry(added.front())->id
                            : library.find_entry(added.back())->id;
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  CHECK(combo != nullptr);
  const auto index = combo->findData(frame_id);
  CHECK(index >= 0);
  combo->setCurrentIndex(index);
  QApplication::processEvents();
  // The 2:1 frame lands on x 100..300, y 100..200; its hole on x 150..250, y 125..175.
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(300, 300)));
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(115, 150)), Qt::black, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 112)), Qt::black, 8));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(200, 150)), Qt::black, 60));
  save_widget_artifact("ui_custom_shape_csh_frame_stamp", *canvas);
  CHECK(library.remove_shapes(added) == 2);  // keep repeated runs clean

  // The CC0 zodiac pack in the manager, for the issue thread (local fixture).
  const auto zodiac = patchy::test::local_format_fixture_path("csh", "zodiac-signs.csh");
  if (std::filesystem::exists(zodiac)) {
    const auto pack = library.import_csh(patchy::ui::to_qstring(zodiac), error, warnings);
    CHECK(pack.size() == 12);
    for (const auto& storage_id : pack) {
      if (const auto* entry = library.find_entry(storage_id); entry != nullptr && entry->name == QStringLiteral("Leo")) {
        combo->setCurrentIndex(combo->findData(entry->id));
      }
    }
    QApplication::processEvents();
    bool captured = false;
    QTimer::singleShot(0, guarded([&] {
      auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("customShapeManagerDialog")));
      CHECK(manager != nullptr);
      if (manager == nullptr) {
        return;
      }
      save_widget_artifact("ui_custom_shape_manager_csh_import", *manager);
      captured = true;
      manager->reject();
    }));
    require_action(window, "editPresetsCustomShapesAction")->trigger();
    QApplication::processEvents();
    CHECK(captured);
    CHECK(library.remove_shapes(pack) == 12);
  }
}

// Pops up the Edit menu with `submenu` open beside it and saves both as one image (the
// issue-thread shot of Edit > Presets and Edit > Define New Preset).
void save_menu_with_open_submenu(QMenu& submenu, const std::string& name) {
  auto* edit_menu = qobject_cast<QMenu*>(submenu.parentWidget());
  if (edit_menu == nullptr) {
    return;
  }
  edit_menu->popup(QPoint(0, 0));
  QApplication::processEvents();
  const auto row = edit_menu->actionGeometry(submenu.menuAction());
  submenu.popup(edit_menu->mapToGlobal(QPoint(edit_menu->width() - 4, row.top())));
  QApplication::processEvents();
  auto edit_image = capture_widget_artifact(name + "_parent", *edit_menu);
  auto submenu_image = capture_widget_artifact(name + "_submenu", submenu);
  if (!edit_image.isNull() && !submenu_image.isNull()) {
    const auto dpr = edit_image.devicePixelRatio();
    edit_image.setDevicePixelRatio(1.0);  // compose in device pixels
    submenu_image.setDevicePixelRatio(1.0);
    const int gap = static_cast<int>(std::lround(4 * dpr));
    const int top = static_cast<int>(std::lround(row.top() * dpr));
    QImage combined(edit_image.width() - gap + submenu_image.width(),
                    std::max(edit_image.height(), top + submenu_image.height()), QImage::Format_ARGB32_Premultiplied);
    combined.fill(Qt::transparent);
    QPainter painter(&combined);
    painter.drawImage(QPoint(0, 0), edit_image);
    painter.drawImage(QPoint(edit_image.width() - gap, top), submenu_image);
    painter.end();
    save_image_artifact(name, combined);
  }
  submenu.hide();
  edit_menu->hide();
  QApplication::processEvents();
}

void ui_edit_define_menu_holds_the_define_commands() {
  // Seth, October 28, 2026 (GitHub issue 485 follow-up): the Define commands in one
  // Edit submenu right above Presets, same QActions, object names and hotkey ids. Define
  // Pattern joined them for GitHub issue 747.
  patchy::ui::MainWindow window;
  show_window(window);
  auto* define_menu = window.findChild<QMenu*>(QStringLiteral("editDefineMenu"));
  auto* presets_menu = window.findChild<QMenu*>(QStringLiteral("editPresetsMenu"));
  CHECK(define_menu != nullptr && presets_menu != nullptr);
  if (define_menu == nullptr || presets_menu == nullptr) {
    return;
  }
  CHECK(define_menu->title() == QStringLiteral("Define New Preset"));
  CHECK(define_menu->menuAction()->menuRole() == QAction::NoRole);
  const std::vector<std::pair<QString, QString>> expected{
      {QStringLiteral("editDefineBrushTipAction"), QStringLiteral("edit.define_brush_tip")},
      {QStringLiteral("editDefinePatternAction"), QStringLiteral("edit.define_pattern")},
      {QStringLiteral("editDefineCustomShapeAction"), QStringLiteral("edit.define_custom_shape")},
      {QStringLiteral("editDefineCustomShapeFromSvgAction"), QStringLiteral("edit.define_custom_shape_svg")}};
  const auto actions = define_menu->actions();
  CHECK(actions.size() == static_cast<qsizetype>(expected.size()));
  for (qsizetype index = 0; index < std::min<qsizetype>(actions.size(), expected.size()); ++index) {
    auto* action = actions[index];
    CHECK(action->objectName() == expected[static_cast<std::size_t>(index)].first);
    CHECK(action->menuRole() == QAction::NoRole);
    const auto* command = window.hotkey_registry().find_command(expected[static_cast<std::size_t>(index)].second);
    CHECK(command != nullptr && command->action.data() == action);
  }
  // None of them is left on the Edit menu itself, and Define sits right above Presets.
  auto* edit_menu = qobject_cast<QMenu*>(define_menu->parentWidget());
  CHECK(edit_menu != nullptr);
  if (edit_menu != nullptr) {
    const auto edit_actions = edit_menu->actions();
    const auto define_index = edit_actions.indexOf(define_menu->menuAction());
    CHECK(define_index >= 0 && edit_actions.indexOf(presets_menu->menuAction()) == define_index + 1);
    for (const auto& item : expected) {
      for (auto* action : edit_actions) {
        CHECK(action->objectName() != item.first);
      }
    }
  }
  // The SVG import needs no document; the others follow the document actions.
  CHECK(patchy::ui::command_works_without_document(*define_menu->menuAction(), QString()));
  save_menu_with_open_submenu(*define_menu, "ui_edit_define_menu_open");
}

QTreeWidgetItem* shape_tree_folder_row(QTreeWidget& tree, const QString& folder) {
  for (int index = 0; index < tree.topLevelItemCount(); ++index) {
    auto* item = tree.topLevelItem(index);
    if (item->data(0, patchy::ui::PresetTreeWidget::kFolderMarkerRole).toBool() &&
        item->data(0, Qt::UserRole).toString() == folder) {
      return item;
    }
  }
  return nullptr;
}

QTreeWidgetItem* shape_tree_entry_row(QTreeWidget& tree, const QString& storage_id) {
  for (QTreeWidgetItemIterator it(&tree); *it != nullptr; ++it) {
    if (patchy::ui::PresetTreeWidget::item_entry_id(*it) == storage_id) {
      return *it;
    }
  }
  return nullptr;
}

// The picker's remembered closed folders, minus the bundled pack's (GitHub #521), which start
// closed and are stored with them.
QStringList picker_collapsed_folders_without_bundled() {
  auto folders = patchy::ui::app_settings()
                     .value(QLatin1String(patchy::ui::kCustomShapePickerCollapsedFoldersKey))
                     .toStringList();
  for (const auto* bundled : patchy::ui::bundled_custom_shape_folders()) {
    folders.removeAll(QString::fromLatin1(bundled));
  }
  return folders;
}

void ui_custom_shape_picker_groups_folders_and_opens_the_manager() {
  // GitHub issue 486 (Seth, October 28, 2026): the Shape picker's dropdown is a folder tree
  // whose folders open and close (remembered), with search and a Shapes Manager... button.
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  SettingsValueRestorer saved_collapsed{QString::fromLatin1(patchy::ui::kCustomShapePickerCollapsedFoldersKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerCollapsedFoldersKey));
  // The List views (the grids have their own tests).
  SettingsValueRestorer saved_picker_view{QString::fromLatin1(patchy::ui::kCustomShapePickerGridViewKey)};
  SettingsValueRestorer saved_manager_view{QString::fromLatin1(patchy::ui::kCustomShapeManagerGridViewKey)};
  patchy::ui::app_settings().setValue(QLatin1String(patchy::ui::kCustomShapePickerGridViewKey), false);
  patchy::ui::app_settings().setValue(QLatin1String(patchy::ui::kCustomShapeManagerGridViewKey), false);
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  QApplication::processEvents();
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  auto* picker = dynamic_cast<patchy::ui::CustomShapePickerCombo*>(combo);
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  library.ensure_bundled_shapes_loaded(QStringLiteral(":/no-shape-pack"));  // builtins only: the pack has its own tests (GitHub #521)
  const auto heart_storage = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.heart"))->storage_id;
  const auto star_storage = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.star"))->storage_id;
  combo->setCurrentIndex(combo->findData(QStringLiteral("shape.builtin.heart")));
  QApplication::processEvents();

  const auto open_popup = [&]() -> patchy::ui::PresetTreeWidget* {
    picker->showPopup();
    QApplication::processEvents();
    auto* popup = picker->picker_popup();
    CHECK(popup != nullptr && popup->isVisible());
    if (popup == nullptr) {
      return nullptr;
    }
    return static_cast<patchy::ui::PresetTreeWidget*>(popup->findChild<QTreeWidget*>(QStringLiteral("customShapeComboTree")));
  };
  const auto close_popup = [&] {
    if (auto* popup = picker->picker_popup(); popup != nullptr) {
      popup->close();
    }
    QApplication::processEvents();
    QTest::qWait(300);  // past the reopen guard
  };

  auto* tree = open_popup();
  CHECK(tree != nullptr);
  if (tree == nullptr) {
    return;
  }
  // Folders with counts, both open at first, the current shape selected.
  auto* arrows = shape_tree_folder_row(*tree, QStringLiteral("Arrows"));
  auto* symbols = shape_tree_folder_row(*tree, QStringLiteral("Symbols"));
  CHECK(arrows != nullptr && symbols != nullptr);
  CHECK(arrows != nullptr && arrows->isExpanded() && arrows->text(0).startsWith(QStringLiteral("Arrows (")));
  CHECK(tree->current_id() == heart_storage);
  save_widget_artifact("ui_custom_shape_picker_popup", *picker->picker_popup());
  // Closing a folder is remembered for the next opening.
  if (arrows != nullptr) {
    arrows->setExpanded(false);
  }
  QApplication::processEvents();
  CHECK(picker_collapsed_folders_without_bundled() == QStringList{QStringLiteral("Arrows")});
  close_popup();
  tree = open_popup();
  CHECK(tree != nullptr);
  if (tree == nullptr) {
    return;
  }
  arrows = shape_tree_folder_row(*tree, QStringLiteral("Arrows"));
  symbols = shape_tree_folder_row(*tree, QStringLiteral("Symbols"));
  CHECK(arrows != nullptr && !arrows->isExpanded());
  CHECK(symbols != nullptr && symbols->isExpanded());
  tree->scrollToTop();
  QApplication::processEvents();
  save_widget_artifact("ui_custom_shape_picker_popup_folders", *picker->picker_popup());
  // Search, then Enter picks the first match.
  auto* filter = picker->picker_popup()->findChild<QLineEdit*>(QStringLiteral("customShapeComboFilter"));
  CHECK(filter != nullptr);
  if (filter != nullptr) {
    filter->setText(QStringLiteral("sta"));
    QApplication::processEvents();
    CHECK(tree->first_visible_entry_id() == star_storage);
    CHECK(arrows != nullptr && arrows->isHidden());
    QTest::keyClick(filter, Qt::Key_Return);
    QApplication::processEvents();
  }
  CHECK(combo->currentData().toString() == QStringLiteral("shape.builtin.star"));
  CHECK(picker->picker_popup() == nullptr || !picker->picker_popup()->isVisible());
  // Searching never overwrote the remembered folders.
  CHECK(picker_collapsed_folders_without_bundled() == QStringList{QStringLiteral("Arrows")});
  close_popup();

  // Shapes Manager... opens the manager on the current shape.
  tree = open_popup();
  QString manager_current;
  bool saw_manager = false;
  when_dialog_visible(QStringLiteral("customShapeManagerDialog"), [&](QDialog& shown) {
    auto* manager = &shown;
    saw_manager = true;
    CHECK(manager->windowTitle() == QStringLiteral("Shapes Manager"));
    auto* manager_tree =
        static_cast<patchy::ui::PresetTreeWidget*>(manager->findChild<QTreeWidget*>(QStringLiteral("customShapeManagerTree")));
    manager_current = manager_tree != nullptr ? manager_tree->current_id() : QString();
    manager->reject();
  });
  auto* manage = picker->picker_popup() != nullptr
                     ? picker->picker_popup()->findChild<QPushButton*>(QStringLiteral("customShapeComboManageButton"))
                     : nullptr;
  CHECK(manage != nullptr);
  if (manage != nullptr) {
    manage->click();
  }
  CHECK(process_events_until([&] { return saw_manager; }, 15000));
  CHECK(manager_current == star_storage);
}

void ui_custom_shape_manager_moves_and_renames_folders() {
  // Organizing in the Shapes Manager (Seth, October 28, 2026): Move to New Folder...,
  // Rename Folder..., and dropping shapes onto a folder row, in the List view.
  SettingsValueRestorer saved_manager_view{QString::fromLatin1(patchy::ui::kCustomShapeManagerGridViewKey)};
  patchy::ui::app_settings().setValue(QLatin1String(patchy::ui::kCustomShapeManagerGridViewKey), false);
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::CustomShapeLibrary library(directory.filePath(QStringLiteral("shapes")));
  CHECK(library.restore_default_shapes() > 0);
  const auto heart = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.heart"))->storage_id;
  const auto star = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.star"))->storage_id;
  const auto plus = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.plus"))->storage_id;
  const auto answer_folder_prompt = [](const QString& name) {
    QTimer::singleShot(0, guarded([name] {
      auto* prompt = qobject_cast<QInputDialog*>(find_top_level_dialog(QStringLiteral("customShapeManagerFolderNameDialog")));
      CHECK(prompt != nullptr);
      if (prompt != nullptr) {
        prompt->setTextValue(name);
        prompt->accept();
      }
    }));
  };
  bool ran = false;
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("customShapeManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) {
      return;
    }
    auto* tree =
        static_cast<patchy::ui::PresetTreeWidget*>(manager->findChild<QTreeWidget*>(QStringLiteral("customShapeManagerTree")));
    auto* new_folder = manager->findChild<QPushButton*>(QStringLiteral("customShapeManagerNewFolderButton"));
    auto* rename_folder = manager->findChild<QPushButton*>(QStringLiteral("customShapeManagerRenameFolderButton"));
    CHECK(tree != nullptr && new_folder != nullptr && rename_folder != nullptr);
    if (tree == nullptr || new_folder == nullptr || rename_folder == nullptr) {
      return;
    }
    // Two shapes into a new folder.
    tree->clearSelection();
    shape_tree_entry_row(*tree, heart)->setSelected(true);
    shape_tree_entry_row(*tree, star)->setSelected(true);
    QApplication::processEvents();
    CHECK(new_folder->isEnabled());
    CHECK(!rename_folder->isEnabled());
    answer_folder_prompt(QStringLiteral("Kit"));
    new_folder->click();
    QApplication::processEvents();
    CHECK(library.find_entry(heart)->folder == QStringLiteral("Kit"));
    CHECK(library.find_entry(star)->folder == QStringLiteral("Kit"));
    // Rename the folder from its row.
    auto* kit = shape_tree_folder_row(*tree, QStringLiteral("Kit"));
    CHECK(kit != nullptr);
    if (kit != nullptr) {
      tree->setCurrentItem(kit);
      QApplication::processEvents();
      CHECK(rename_folder->isEnabled());
      answer_folder_prompt(QStringLiteral("Kit 2"));
      rename_folder->click();
      QApplication::processEvents();
    }
    CHECK(library.find_entry(heart)->folder == QStringLiteral("Kit 2"));
    CHECK(library.find_entry(star)->folder == QStringLiteral("Kit 2"));
    // Drop Plus onto the renamed folder's row.
    tree->clearSelection();
    tree->setCurrentItem(shape_tree_entry_row(*tree, plus));
    auto* kit2 = shape_tree_folder_row(*tree, QStringLiteral("Kit 2"));
    CHECK(kit2 != nullptr);
    tree->drop_selected_on(kit2);
    QTest::qWait(20);
    QApplication::processEvents();
    CHECK(library.find_entry(plus)->folder == QStringLiteral("Kit 2"));
    kit2 = shape_tree_folder_row(*tree, QStringLiteral("Kit 2"));
    CHECK(kit2 != nullptr && kit2->childCount() == 3);
    save_widget_artifact("ui_custom_shape_manager_folders", *manager);
    // Dropping below the rows ungroups.
    tree->clearSelection();
    tree->setCurrentItem(shape_tree_entry_row(*tree, plus));
    tree->drop_selected_on(nullptr);
    QTest::qWait(20);
    QApplication::processEvents();
    CHECK(library.find_entry(plus)->folder.isEmpty());
    ran = true;
    manager->reject();
  }));
  (void)patchy::ui::request_custom_shape_manager(nullptr, library, QStringLiteral("shape.builtin.heart"));
  CHECK(ran);
  // The moves reached the sidecars.
  patchy::ui::CustomShapeLibrary reloaded(directory.filePath(QStringLiteral("shapes")));
  CHECK(reloaded.find_entry(heart) != nullptr && reloaded.find_entry(heart)->folder == QStringLiteral("Kit 2"));
  CHECK(reloaded.find_entry(plus) != nullptr && reloaded.find_entry(plus)->folder.isEmpty());
}

// The cells of `folder` in a Shapes grid, in grid order.
std::vector<QListWidgetItem*> shape_grid_folder_cells(patchy::ui::PresetGridWidget& grid, const QString& folder) {
  std::vector<QListWidgetItem*> cells;
  for (int row = 0; row < grid.count(); ++row) {
    auto* item = grid.item(row);
    if (!patchy::ui::PresetGridWidget::is_folder_item(item) &&
        item->data(patchy::ui::PresetGridWidget::kFolderRole).toString() == folder) {
      cells.push_back(item);
    }
  }
  return cells;
}

void ui_custom_shape_manager_grid_view_toggles_and_organizes() {
  // GitHub issue 486 follow-up (philipzae, October 28, 2026): the Shapes Manager shows a
  // thumbnail grid by default (names in the tooltips) whose folder headers still open and
  // close, organizing works there as in the list, and List / Grid switch views and are kept.
  SettingsValueRestorer saved_view{QString::fromLatin1(patchy::ui::kCustomShapeManagerGridViewKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapeManagerGridViewKey));
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::CustomShapeLibrary library(directory.filePath(QStringLiteral("shapes")));
  CHECK(library.restore_default_shapes() > 0);
  const auto heart = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.heart"))->storage_id;
  const auto star = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.star"))->storage_id;
  const auto plus = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.plus"))->storage_id;
  const auto arrow_right = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.arrow-right"))->storage_id;
  const auto answer_folder_prompt = [](const QString& name) {
    QTimer::singleShot(0, guarded([name] {
      auto* prompt = qobject_cast<QInputDialog*>(find_top_level_dialog(QStringLiteral("customShapeManagerFolderNameDialog")));
      CHECK(prompt != nullptr);
      if (prompt != nullptr) {
        prompt->setTextValue(name);
        prompt->accept();
      }
    }));
  };
  bool ran = false;
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("customShapeManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) {
      return;
    }
    auto* grid =
        static_cast<patchy::ui::PresetGridWidget*>(manager->findChild<QListWidget*>(QStringLiteral("customShapeManagerGrid")));
    auto* tree =
        static_cast<patchy::ui::PresetTreeWidget*>(manager->findChild<QTreeWidget*>(QStringLiteral("customShapeManagerTree")));
    auto* list_button = manager->findChild<QToolButton*>(QStringLiteral("customShapeManagerListViewButton"));
    auto* grid_button = manager->findChild<QToolButton*>(QStringLiteral("customShapeManagerGridViewButton"));
    auto* name_edit = manager->findChild<QLineEdit*>(QStringLiteral("customShapeManagerNameEdit"));
    auto* new_folder = manager->findChild<QPushButton*>(QStringLiteral("customShapeManagerNewFolderButton"));
    auto* rename_folder = manager->findChild<QPushButton*>(QStringLiteral("customShapeManagerRenameFolderButton"));
    CHECK(grid != nullptr && tree != nullptr && list_button != nullptr && grid_button != nullptr &&
          name_edit != nullptr && new_folder != nullptr && rename_folder != nullptr);
    if (grid == nullptr || tree == nullptr || list_button == nullptr || grid_button == nullptr ||
        name_edit == nullptr || new_folder == nullptr || rename_folder == nullptr) {
      return;
    }
    // Grid by default with the requested shape current; the name is in the tooltip only.
    CHECK(grid->isVisible() && !tree->isVisible());
    CHECK(grid_button->isChecked() && !list_button->isChecked());
    CHECK(grid->current_id() == heart);
    auto* heart_cell = grid->entry_item(heart);
    CHECK(heart_cell != nullptr);
    if (heart_cell == nullptr) {
      return;
    }
    CHECK(heart_cell->text().isEmpty());
    CHECK(heart_cell->toolTip() == QStringLiteral("Heart"));
    CHECK(heart_cell->data(Qt::AccessibleTextRole).toString() == QStringLiteral("Heart"));
    CHECK(name_edit->text() == QStringLiteral("Heart"));
    // Several cells to a row, under their folder's header.
    auto* symbols = grid->folder_item(QStringLiteral("Symbols"));
    auto* arrows = grid->folder_item(QStringLiteral("Arrows"));
    CHECK(symbols != nullptr && arrows != nullptr);
    if (symbols == nullptr || arrows == nullptr) {
      return;
    }
    CHECK(symbols->text().startsWith(QStringLiteral("Symbols (")));
    const auto symbol_cells = shape_grid_folder_cells(*grid, QStringLiteral("Symbols"));
    CHECK(symbol_cells.size() >= 3);
    if (symbol_cells.size() >= 3) {
      const auto first = grid->visualItemRect(symbol_cells[0]);
      const auto second = grid->visualItemRect(symbol_cells[1]);
      CHECK(first.top() == second.top() && second.left() > first.left());
      CHECK(first.top() >= grid->visualItemRect(symbols).bottom());
      CHECK(grid->visualItemRect(symbols).width() > 3 * first.width());
    }
    // The header's arrow closes the folder: its cells go, the header stays.
    const auto arrows_rect = grid->visualItemRect(arrows);
    QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, QPoint(arrows_rect.left() + 8, arrows_rect.center().y()));
    QApplication::processEvents();
    CHECK(!patchy::ui::PresetGridWidget::is_folder_expanded(arrows));
    CHECK(!arrows->isHidden());
    CHECK(grid->entry_item(arrow_right) != nullptr && grid->entry_item(arrow_right)->isHidden());
    CHECK(grid->collapsed_folders() == QStringList{QStringLiteral("Arrows")});
    // Two cells into a new folder.
    grid->clearSelection();
    grid->entry_item(heart)->setSelected(true);
    grid->entry_item(star)->setSelected(true);
    QApplication::processEvents();
    CHECK(grid->selected_ids().size() == 2);
    CHECK(new_folder->isEnabled());
    CHECK(!rename_folder->isEnabled());
    answer_folder_prompt(QStringLiteral("Kit"));
    new_folder->click();
    QApplication::processEvents();
    CHECK(library.find_entry(heart)->folder == QStringLiteral("Kit"));
    CHECK(library.find_entry(star)->folder == QStringLiteral("Kit"));
    CHECK(grid->folder_item(QStringLiteral("Kit")) != nullptr);
    // Arrows stayed closed across the reload.
    CHECK(grid->folder_item(QStringLiteral("Arrows")) != nullptr &&
          !patchy::ui::PresetGridWidget::is_folder_expanded(grid->folder_item(QStringLiteral("Arrows"))));
    // Rename the folder from its header.
    grid->setCurrentItem(grid->folder_item(QStringLiteral("Kit")));
    QApplication::processEvents();
    CHECK(rename_folder->isEnabled());
    answer_folder_prompt(QStringLiteral("Kit 2"));
    rename_folder->click();
    QApplication::processEvents();
    CHECK(library.find_entry(heart)->folder == QStringLiteral("Kit 2"));
    // Drop Plus onto the renamed folder's header.
    grid->clearSelection();
    grid->setCurrentItem(grid->entry_item(plus));
    grid->drop_selected_on(grid->folder_item(QStringLiteral("Kit 2")));
    QTest::qWait(20);
    QApplication::processEvents();
    CHECK(library.find_entry(plus)->folder == QStringLiteral("Kit 2"));
    CHECK(shape_grid_folder_cells(*grid, QStringLiteral("Kit 2")).size() == 3);
    // A selected header stands for its folder's shapes.
    grid->setCurrentItem(grid->folder_item(QStringLiteral("Kit 2")));
    QApplication::processEvents();
    CHECK(grid->selected_ids().size() == 3);
    grid->setCurrentItem(grid->entry_item(heart));
    grid->scrollToTop();
    QApplication::processEvents();
    save_widget_artifact("ui_custom_shape_manager_grid", *manager);
    // List keeps the current shape and the closed folder, and is remembered.
    list_button->click();
    QApplication::processEvents();
    CHECK(tree->isVisible() && !grid->isVisible());
    CHECK(list_button->isChecked());
    CHECK(tree->current_id() == heart);
    CHECK(name_edit->text() == QStringLiteral("Heart"));
    auto* arrows_row = shape_tree_folder_row(*tree, QStringLiteral("Arrows"));
    CHECK(arrows_row != nullptr && !arrows_row->isExpanded());
    CHECK(!patchy::ui::app_settings().value(QLatin1String(patchy::ui::kCustomShapeManagerGridViewKey), true).toBool());
    grid_button->click();
    QApplication::processEvents();
    CHECK(grid->isVisible() && grid->current_id() == heart);
    CHECK(patchy::ui::app_settings().value(QLatin1String(patchy::ui::kCustomShapeManagerGridViewKey), false).toBool());
    ran = true;
    manager->reject();
  }));
  (void)patchy::ui::request_custom_shape_manager(nullptr, library, QStringLiteral("shape.builtin.heart"));
  CHECK(ran);
}

void ui_custom_shape_picker_grid_view_picks_and_folds() {
  // GitHub issue 486 follow-up: the Shape picker's dropdown is a thumbnail grid by default;
  // a click on a folder header opens or closes it (remembered), search still filters, a click
  // on a cell picks the shape, and the List button brings the named list back (remembered).
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  SettingsValueRestorer saved_collapsed{QString::fromLatin1(patchy::ui::kCustomShapePickerCollapsedFoldersKey)};
  SettingsValueRestorer saved_view{QString::fromLatin1(patchy::ui::kCustomShapePickerGridViewKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerCollapsedFoldersKey));
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerGridViewKey));
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  QApplication::processEvents();
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  auto* picker = dynamic_cast<patchy::ui::CustomShapePickerCombo*>(combo);
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  library.ensure_bundled_shapes_loaded(QStringLiteral(":/no-shape-pack"));  // builtins only: the pack has its own tests (GitHub #521)
  const auto heart_storage = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.heart"))->storage_id;
  const auto star_storage = library.find_entry_by_shape_id(QStringLiteral("shape.builtin.star"))->storage_id;
  combo->setCurrentIndex(combo->findData(QStringLiteral("shape.builtin.heart")));
  QApplication::processEvents();
  const auto open_popup = [&]() -> QFrame* {
    picker->showPopup();
    QApplication::processEvents();
    auto* popup = picker->picker_popup();
    CHECK(popup != nullptr && popup->isVisible());
    return popup;
  };
  const auto close_popup = [&] {
    if (auto* popup = picker->picker_popup(); popup != nullptr) {
      popup->close();
    }
    QApplication::processEvents();
    QTest::qWait(300);  // past the reopen guard
  };
  const auto grid_of = [](QFrame* popup) {
    return static_cast<patchy::ui::PresetGridWidget*>(popup->findChild<QListWidget*>(QStringLiteral("customShapeComboGrid")));
  };
  const auto tree_of = [](QFrame* popup) {
    return static_cast<patchy::ui::PresetTreeWidget*>(popup->findChild<QTreeWidget*>(QStringLiteral("customShapeComboTree")));
  };

  auto* popup = open_popup();
  if (popup == nullptr) {
    return;
  }
  auto* grid = grid_of(popup);
  auto* tree = tree_of(popup);
  auto* filter = popup->findChild<QLineEdit*>(QStringLiteral("customShapeComboFilter"));
  CHECK(grid != nullptr && tree != nullptr && filter != nullptr);
  if (grid == nullptr || tree == nullptr || filter == nullptr) {
    return;
  }
  CHECK(grid->isVisible() && !tree->isVisible());
  CHECK(grid->current_id() == heart_storage);
  CHECK(grid->entry_item(heart_storage) != nullptr && grid->entry_item(heart_storage)->toolTip() == QStringLiteral("Heart"));
  CHECK(grid->entry_item(heart_storage) != nullptr && grid->entry_item(heart_storage)->text().isEmpty());
  // A click anywhere on a header closes the folder, remembered for the next opening.
  auto* arrows = grid->folder_item(QStringLiteral("Arrows"));
  CHECK(arrows != nullptr && patchy::ui::PresetGridWidget::is_folder_expanded(arrows));
  if (arrows == nullptr) {
    return;
  }
  QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, grid->visualItemRect(arrows).center());
  QApplication::processEvents();
  CHECK(!patchy::ui::PresetGridWidget::is_folder_expanded(arrows));
  CHECK(shape_grid_folder_cells(*grid, QStringLiteral("Arrows")).front()->isHidden());
  CHECK(picker_collapsed_folders_without_bundled() == QStringList{QStringLiteral("Arrows")});
  grid->scrollToTop();
  QApplication::processEvents();
  save_widget_artifact("ui_custom_shape_picker_grid", *popup);
  // Search shows the matches with their folders open; clearing it restores the closed one.
  filter->setText(QStringLiteral("sta"));
  QApplication::processEvents();
  CHECK(grid->first_visible_entry_id() == star_storage);
  CHECK(arrows->isHidden());
  filter->clear();
  QApplication::processEvents();
  CHECK(!arrows->isHidden() && !patchy::ui::PresetGridWidget::is_folder_expanded(arrows));
  // A click on a cell picks it.
  auto* star_cell = grid->entry_item(star_storage);
  CHECK(star_cell != nullptr);
  if (star_cell != nullptr) {
    grid->scrollToItem(star_cell);
    QApplication::processEvents();
    QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, grid->visualItemRect(star_cell).center());
    QApplication::processEvents();
  }
  CHECK(combo->currentData().toString() == QStringLiteral("shape.builtin.star"));
  CHECK(picker->picker_popup() == nullptr || !picker->picker_popup()->isVisible());
  close_popup();

  // List brings the named rows back with the same closed folder, and stays for the next opening.
  popup = open_popup();
  if (popup == nullptr) {
    return;
  }
  auto* list_button = popup->findChild<QToolButton*>(QStringLiteral("customShapeComboListViewButton"));
  CHECK(list_button != nullptr);
  if (list_button == nullptr) {
    return;
  }
  list_button->click();
  QApplication::processEvents();
  tree = tree_of(popup);
  CHECK(tree != nullptr && tree->isVisible() && !grid_of(popup)->isVisible());
  CHECK(tree != nullptr && tree->current_id() == star_storage);
  auto* arrows_row = tree != nullptr ? shape_tree_folder_row(*tree, QStringLiteral("Arrows")) : nullptr;
  CHECK(arrows_row != nullptr && !arrows_row->isExpanded());
  CHECK(!patchy::ui::app_settings().value(QLatin1String(patchy::ui::kCustomShapePickerGridViewKey), true).toBool());
  close_popup();
  popup = open_popup();
  if (popup == nullptr) {
    return;
  }
  CHECK(tree_of(popup)->isVisible() && !grid_of(popup)->isVisible());
  close_popup();
}

// How many cells share the first row of `folder`'s cells in a Shapes grid.
int shape_grid_first_row_columns(patchy::ui::PresetGridWidget& grid, const QString& folder) {
  const auto cells = shape_grid_folder_cells(grid, folder);
  if (cells.empty()) {
    return 0;
  }
  const auto top = grid.visualItemRect(cells.front()).top();
  return static_cast<int>(std::count_if(cells.begin(), cells.end(), [&](QListWidgetItem* cell) {
    return !cell->isHidden() && grid.visualItemRect(cell).top() == top;
  }));
}

// GitHub #521: the bundled game-icons.net pack is loaded only on request, once; its shapes
// are read-only, their ids unique and stable, each a closed outline in the unit box, credited.
void ui_custom_shape_bundled_pack_loads_on_request() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::CustomShapeLibrary library(directory.filePath(QStringLiteral("shapes")));
  CHECK(library.restore_default_shapes() > 0);
  const auto before = library.entries().size();
  CHECK(!library.bundled_shapes_loaded());
  const auto rook_id = QStringLiteral("shape.gameicons.skoll.chess-rook");
  CHECK(library.find_entry_by_shape_id(rook_id) == nullptr);
  int changes = 0;
  QObject::connect(&library, &patchy::ui::CustomShapeLibrary::changed, [&changes] { ++changes; });
  QElapsedTimer timer;
  timer.start();
  CHECK(library.ensure_bundled_shapes_loaded());
  const auto load_ms = timer.elapsed();
  CHECK(!library.ensure_bundled_shapes_loaded());  // once
  CHECK(changes == 1);
  const auto bundled = static_cast<int>(library.entries().size() - before);
  std::printf("[INFO] bundled custom shapes: %d loaded in %lld ms\n", bundled, static_cast<long long>(load_ms));
  CHECK(bundled >= 800 && bundled <= 1000);
  CHECK(load_ms < patchy::test::time_budget_ms(3000));
  // Permanent ids (documents and settings name them): a few pinned from the manifest.
  for (const auto* id : {"shape.gameicons.skoll.chess-rook", "shape.gameicons.delapouite.banjo",
                         "shape.gameicons.delapouite.spiky-wing"}) {
    CHECK(library.find_entry_by_shape_id(QLatin1String(id)) != nullptr);
  }
  QSet<QString> ids;
  QSet<QString> names;
  QStringList folders;
  for (const auto* folder : patchy::ui::bundled_custom_shape_folders()) {
    folders.append(QString::fromLatin1(folder));
  }
  // The pack's arrows and signs join the builtin folders (GitHub #521 follow-up).
  folders << QStringLiteral("Arrows") << QStringLiteral("Symbols");
  int arrows = 0;
  int symbols = 0;
  for (const auto& entry : library.entries()) {
    arrows += entry.bundled && entry.folder == QStringLiteral("Arrows") ? 1 : 0;
    symbols += entry.bundled && entry.folder == QStringLiteral("Symbols") ? 1 : 0;
    if (!entry.bundled) {
      continue;
    }
    CHECK(patchy::ui::is_bundled_custom_shape_id(entry.id));
    CHECK(entry.storage_id == entry.id);
    CHECK(!ids.contains(entry.id));
    CHECK(!names.contains(entry.name));
    ids.insert(entry.id);
    names.insert(entry.name);
    CHECK(folders.contains(entry.folder));
    CHECK(!entry.author.isEmpty());
    CHECK(entry.thumbnail.isNull());  // drawn when painted
    CHECK(!entry.path.subpaths.empty());
    for (const auto& subpath : entry.path.subpaths) {
      CHECK(subpath.closed && subpath.anchors.size() >= 2 && subpath.shape_group == 0);
    }
    const auto bounds = entry.path.bounds();
    CHECK(bounds.has_value());
    if (bounds.has_value()) {
      CHECK(bounds->left > -1e-6 && bounds->top > -1e-6 && bounds->right < 1.0 + 1e-6 && bounds->bottom < 1.0 + 1e-6);
      CHECK(std::abs(std::max(bounds->right - bounds->left, bounds->bottom - bounds->top) - 1.0) < 1e-6);
    }
  }
  CHECK(arrows >= 40 && symbols >= 90);
  for (const auto* id : {"shape.gameicons.lorc.james-bond-aperture", "shape.gameicons.lorc.dig-dug"}) {
    CHECK(library.find_entry_by_shape_id(QLatin1String(id)) == nullptr);  // franchise pieces: removed
  }
  for (const auto* id : {"shape.gameicons.delapouite.check-mark", "shape.gameicons.lorc.hazard-sign",
                         "shape.gameicons.delapouite.plain-arrow"}) {
    CHECK(library.find_entry_by_shape_id(QLatin1String(id)) != nullptr);
  }
  // Read-only: no rename, move or delete; Duplicate makes an editable user copy.
  const auto* rook = library.find_entry_by_shape_id(rook_id);
  CHECK(rook != nullptr);
  if (rook == nullptr) {
    return;
  }
  const auto rook_storage = rook->storage_id;
  const auto rook_name = rook->name;
  CHECK(!library.rename_shape(rook_storage, QStringLiteral("Mine")));
  CHECK(!library.set_shape_folder(rook_storage, QStringLiteral("Mine")));
  CHECK(library.move_shapes_to_folder({rook_storage}, QStringLiteral("Mine")) == 0);
  CHECK(library.remove_shapes({rook_storage}) == 0);
  CHECK(library.find_entry(rook_storage) != nullptr && library.find_entry(rook_storage)->name == rook_name);
  const auto copy_storage = library.duplicate_shape(rook_storage);
  CHECK(!copy_storage.isEmpty());
  const auto* copy = library.find_entry(copy_storage);
  CHECK(copy != nullptr && !copy->bundled && copy->id.startsWith(QStringLiteral("shape.user.")));
  CHECK(copy != nullptr && copy->path == library.find_entry(rook_storage)->path);
  CHECK(patchy::ui::custom_shape_tool_tip(*library.find_entry(rook_storage)).contains(QStringLiteral("game-icons.net")));
  CHECK(!patchy::ui::custom_shape_icon(*library.find_entry(rook_storage)).pixmap(32, 32).isNull());
  // A library made afresh holds no bundled shape until asked (nothing reaches the sidecars).
  patchy::ui::CustomShapeLibrary reopened(directory.filePath(QStringLiteral("shapes")));
  CHECK(reopened.find_entry_by_shape_id(rook_id) == nullptr);
  CHECK(reopened.find_entry(copy_storage) != nullptr);
}

// GitHub #521: the Shape picker opens quickly with the bundled pack, its folders closed; a
// folder opens to thumbnails with the author in the tooltip, and a pick stamps the shape.
void ui_custom_shape_picker_opens_with_the_bundled_pack() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  SettingsValueRestorer saved_collapsed{QString::fromLatin1(patchy::ui::kCustomShapePickerCollapsedFoldersKey)};
  SettingsValueRestorer saved_view{QString::fromLatin1(patchy::ui::kCustomShapePickerGridViewKey)};
  SettingsValueRestorer saved_size{QString::fromLatin1(patchy::ui::kCustomShapePickerSizeKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerCollapsedFoldersKey));
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerGridViewKey));
  patchy::ui::app_settings().setValue(QLatin1String(patchy::ui::kCustomShapePickerSizeKey), QSize(420, 460));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  QApplication::processEvents();
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  auto* picker = dynamic_cast<patchy::ui::CustomShapePickerCombo*>(combo);
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }
  CHECK(!patchy::ui::MainWindowTestAccess::custom_shape_library(window).bundled_shapes_loaded());
  QElapsedTimer timer;
  timer.start();
  picker->showPopup();
  QApplication::processEvents();
  const auto open_ms = timer.elapsed();
  std::printf("[INFO] Shape picker first opening with the bundled pack: %lld ms\n", static_cast<long long>(open_ms));
  CHECK(open_ms < patchy::test::time_budget_ms(2500));
  auto* popup = picker->picker_popup();
  CHECK(popup != nullptr && popup->isVisible());
  if (popup == nullptr) {
    return;
  }
  auto* grid = static_cast<patchy::ui::PresetGridWidget*>(popup->findChild<QListWidget*>(QStringLiteral("customShapeComboGrid")));
  CHECK(grid != nullptr);
  if (grid == nullptr) {
    return;
  }
  for (const auto* folder : patchy::ui::bundled_custom_shape_folders()) {
    auto* header = grid->folder_item(QString::fromLatin1(folder));
    CHECK(header != nullptr && !patchy::ui::PresetGridWidget::is_folder_expanded(header));
  }
  grid->scrollToTop();
  QApplication::processEvents();
  save_widget_artifact("ui_i521_picker_bundled_folders", *popup);
  // The builtin Symbols folder stays open and holds the pack's signs too.
  if (auto* symbols = grid->folder_item(QStringLiteral("Symbols")); symbols != nullptr) {
    CHECK(patchy::ui::PresetGridWidget::is_folder_expanded(symbols));
    CHECK(shape_grid_folder_cells(*grid, QStringLiteral("Symbols")).size() >= 100);
    grid->scrollToItem(symbols, QAbstractItemView::PositionAtTop);
    QApplication::processEvents();
    save_widget_artifact("ui_i521_picker_symbols_open", *popup);
  } else {
    CHECK(false);
  }
  auto* animals = grid->folder_item(QStringLiteral("Animals"));
  CHECK(animals != nullptr);
  if (animals == nullptr) {
    return;
  }
  QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, grid->visualItemRect(animals).center());
  QApplication::processEvents();
  CHECK(patchy::ui::PresetGridWidget::is_folder_expanded(animals));
  const auto cells = shape_grid_folder_cells(*grid, QStringLiteral("Animals"));
  CHECK(cells.size() >= 40);
  CHECK(!cells.empty() && !cells.front()->isHidden());
  CHECK(!cells.empty() && cells.front()->toolTip().contains(QStringLiteral("game-icons.net")));
  grid->scrollToItem(animals, QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  save_widget_artifact("ui_i521_picker_animals_open", *popup);
  // A pick stamps the shape with the Custom Shape tool.
  if (!cells.empty()) {
    const auto picked = patchy::ui::PresetGridWidget::item_entry_id(cells.front());
    QTest::mouseClick(grid->viewport(), Qt::LeftButton, {}, grid->visualItemRect(cells.front()).center());
    QApplication::processEvents();
    CHECK(combo->currentData().toString() == picked);
    CHECK(patchy::ui::is_bundled_custom_shape_id(combo->currentData().toString()));
  }
  QTest::qWait(300);
  const auto layers_before = document.layers().size();
  shape_drag(*canvas, QPoint(100, 100), QPoint(260, 260));
  CHECK(document.layers().size() == layers_before + 1);
  const auto* stamped = std::as_const(document).find_layer(*document.active_layer_id());
  CHECK(stamped != nullptr && stamped->vector_shape() != nullptr && !stamped->vector_shape()->path.empty());
}

void ui_custom_shape_picker_resizes_and_remembers_its_size() {
  // Seth (desk, October 28, 2026): the Shape picker's dropdown resizes from its corner grip,
  // the grid gains columns when it widens, and the size comes back on the next opening,
  // clamped to the screen.
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_shape(QStringLiteral("tools/customShapeId"));
  SettingsValueRestorer saved_collapsed{QString::fromLatin1(patchy::ui::kCustomShapePickerCollapsedFoldersKey)};
  SettingsValueRestorer saved_view{QString::fromLatin1(patchy::ui::kCustomShapePickerGridViewKey)};
  SettingsValueRestorer saved_size{QString::fromLatin1(patchy::ui::kCustomShapePickerSizeKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerCollapsedFoldersKey));
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerGridViewKey));
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kCustomShapePickerSizeKey));
  // The clamp on its own: the default for no stored size, the minimum, and the screen.
  CHECK(patchy::ui::custom_shape_picker_popup_size({}, QSize(1920, 1080)) ==
        QSize(patchy::ui::kCustomShapePickerDefaultWidth, patchy::ui::kCustomShapePickerDefaultHeight));
  CHECK(patchy::ui::custom_shape_picker_popup_size(QSize(50, 40), QSize(1920, 1080)) ==
        QSize(patchy::ui::kCustomShapePickerMinimumWidth, patchy::ui::kCustomShapePickerMinimumHeight));
  CHECK(patchy::ui::custom_shape_picker_popup_size(QSize(5000, 4000), QSize(1280, 700)) == QSize(1280, 700));
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  QApplication::processEvents();
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  auto* picker = dynamic_cast<patchy::ui::CustomShapePickerCombo*>(combo);
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }
  combo->setCurrentIndex(combo->findData(QStringLiteral("shape.builtin.heart")));
  QApplication::processEvents();
  const auto open_popup = [&]() -> QFrame* {
    picker->showPopup();
    QApplication::processEvents();
    auto* popup = picker->picker_popup();
    CHECK(popup != nullptr && popup->isVisible());
    return popup;
  };
  const auto close_popup = [&] {
    if (auto* popup = picker->picker_popup(); popup != nullptr) {
      popup->close();
    }
    QApplication::processEvents();
    QTest::qWait(300);  // past the reopen guard
  };
  const auto grid_of = [](QFrame* popup) {
    return static_cast<patchy::ui::PresetGridWidget*>(popup->findChild<QListWidget*>(QStringLiteral("customShapeComboGrid")));
  };

  auto* popup = open_popup();
  if (popup == nullptr) {
    return;
  }
  CHECK(popup->findChild<QSizeGrip*>(QStringLiteral("customShapeComboSizeGrip")) != nullptr);
  const auto first_size = popup->size();
  CHECK(first_size.width() >= patchy::ui::kCustomShapePickerDefaultWidth);
  auto* grid = grid_of(popup);
  CHECK(grid != nullptr);
  if (grid == nullptr) {
    return;
  }
  const auto columns_before = shape_grid_first_row_columns(*grid, QStringLiteral("Symbols"));
  // Wider and taller, as a drag on the grip does: the grid gets more columns and the height.
  const auto* screen = picker->screen();
  const auto available = screen != nullptr ? screen->availableGeometry().size() : QSize(1024, 768);
  const QSize enlarged(std::min(first_size.width() + 220, available.width()),
                       std::min(first_size.height() + 60, available.height()));
  popup->resize(enlarged);
  QApplication::processEvents();
  QTest::qWait(150);  // the list relayouts on a short timer after a resize
  QApplication::processEvents();
  const auto columns_after = shape_grid_first_row_columns(*grid, QStringLiteral("Symbols"));
  CHECK(columns_before > 0);
  CHECK(columns_after > columns_before);
  CHECK(grid->height() > 300);
  grid->scrollToTop();
  QApplication::processEvents();
  save_widget_artifact("ui_custom_shape_picker_resized", *popup);
  close_popup();
  CHECK(patchy::ui::app_settings().value(QLatin1String(patchy::ui::kCustomShapePickerSizeKey)).toSize() == enlarged);
  // The next opening comes back at that size.
  popup = open_popup();
  if (popup == nullptr) {
    return;
  }
  CHECK(popup->size() == enlarged);
  close_popup();
  // A size stored on a larger screen opens within this one.
  patchy::ui::app_settings().setValue(QLatin1String(patchy::ui::kCustomShapePickerSizeKey), QSize(20000, 15000));
  popup = open_popup();
  if (popup == nullptr) {
    return;
  }
  CHECK(popup->width() <= available.width() && popup->height() <= available.height());
  if (screen != nullptr) {
    CHECK(screen->availableGeometry().contains(popup->frameGeometry().topLeft()));
  }
  close_popup();
}

void ui_edit_presets_menu_lists_the_managers_in_order() {
  // GitHub issue 485: Edit > Presets gathers the preset managers.
  patchy::ui::MainWindow window;
  show_window(window);
  auto* presets = window.findChild<QMenu*>(QStringLiteral("editPresetsMenu"));
  CHECK(presets != nullptr);
  if (presets == nullptr) {
    return;
  }
  CHECK(presets->menuAction()->menuRole() == QAction::NoRole);
  QStringList entries;
  for (auto* action : presets->actions()) {
    if (action->isSeparator()) {
      entries << QStringLiteral("-");
      continue;
    }
    entries << action->objectName();
    CHECK(action->menuRole() == QAction::NoRole);
    CHECK(patchy::ui::command_works_without_document(*action, QString()));
  }
  const QStringList expected{QStringLiteral("editPresetsStylesAction"),
                             QStringLiteral("editPresetsContoursAction"),
                             QStringLiteral("-"),
                             QStringLiteral("editPresetsBrushTipsAction"),
                             QStringLiteral("editPresetsSavedBrushesAction"),
                             QStringLiteral("-"),
                             QStringLiteral("editPresetsGradientsAction"),
                             QStringLiteral("editPresetsPatternsAction"),
                             QStringLiteral("-"),
                             QStringLiteral("editPresetsCustomShapesAction"),
                             QStringLiteral("editPresetsStrokePresetsAction")};
  CHECK(entries == expected);
  QStringList texts;
  for (auto* action : presets->actions()) {
    if (!action->isSeparator()) {
      texts << action->text();
    }
  }
  CHECK(texts == (QStringList{QStringLiteral("Styles Manager..."), QStringLiteral("Contour Manager..."),
                              QStringLiteral("Brush Tips..."), QStringLiteral("Saved Brushes..."),
                              QStringLiteral("Gradient Manager..."), QStringLiteral("Pattern Manager..."),
                              QStringLiteral("Shapes Manager..."), QStringLiteral("Stroke Presets...")}));
  // The menu is built from the list the Preferences Presets page reads.
  QStringList listed;
  for (const auto& entry : patchy::ui::MainWindow::preset_manager_entries()) {
    listed << QLatin1String(entry.action_object_name);
  }
  QStringList menu_names = entries;
  menu_names.removeAll(QStringLiteral("-"));
  CHECK(listed == menu_names);
  // The open submenu beside the Edit menu, for the issue thread.
  save_menu_with_open_submenu(*presets, "ui_edit_presets_menu_open");
  // Each entry opens its manager; the Styles manager only manages from here.
  const std::vector<std::pair<const char*, QString>> dialogs{
      {"editPresetsStylesAction", QStringLiteral("styleManagerDialog")},
      {"editPresetsContoursAction", QStringLiteral("contourManagerDialog")},
      {"editPresetsBrushTipsAction", QStringLiteral("brushTipManagerDialog")},
      {"editPresetsSavedBrushesAction", QStringLiteral("brushPresetManager")},
      {"editPresetsGradientsAction", QStringLiteral("gradientManagerDialog")},
      {"editPresetsPatternsAction", QStringLiteral("patternManagerDialog")},
      {"editPresetsCustomShapesAction", QStringLiteral("customShapeManagerDialog")},
      {"editPresetsStrokePresetsAction", QStringLiteral("strokePresetManagerDialog")}};
  for (const auto& [action_name, dialog_name] : dialogs) {
    bool found = false;
    QTimer::singleShot(0, guarded([&, dialog_name] {
      auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(dialog_name));
      found = dialog != nullptr;
      if (dialog == nullptr) {
        return;
      }
      if (dialog_name == QStringLiteral("styleManagerDialog")) {
        auto* use_button = dialog->findChild<QPushButton*>(QStringLiteral("styleManagerUseButton"));
        CHECK(use_button != nullptr && !use_button->isVisible());
      }
      if (dialog_name == QStringLiteral("customShapeManagerDialog")) {
        save_widget_artifact("ui_custom_shape_manager_from_menu", *dialog);
      }
      dialog->reject();
    }));
    require_action(window, action_name)->trigger();
    QApplication::processEvents();
    if (!found) {
      std::cerr << "no dialog " << dialog_name.toStdString() << " from " << action_name << "\n";
    }
    CHECK(found);
  }
}

void ui_line_arrowheads_extend_the_shape() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_start(QStringLiteral("tools/lineArrowStart"));
  SettingsValueRestorer saved_end(QStringLiteral("tools/lineArrowEnd"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Line);
  auto* weight_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorLineWeightSpin"));
  CHECK(weight_spin != nullptr);
  weight_spin->setValue(6);
  // A glyph toggle since GitHub issue 174 (the checkboxes made the row wrap).
  auto* arrow_end = window.findChild<QPushButton*>(QStringLiteral("lineArrowEndButton"));
  CHECK(arrow_end != nullptr && arrow_end->isCheckable());
  arrow_end->setChecked(true);

  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 200)),
       canvas->widget_position_for_document_point(QPoint(400, 200)));
  QApplication::processEvents();
  auto* layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->path.subpaths.size() == 1);  // body and arrowhead as one outline
  CHECK(content->origination.size() == 1);
  CHECK(content->origination[0].arrow_end);
  // The head is four times as wide as the 6 px body (GitHub #813): bounds reach 12 px from the axis.
  CHECK(content->origination[0].arrow_width == 24 && content->origination[0].arrow_length == 30);
  CHECK(layer->bounds().height > 22 && layer->bounds().height < 28);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 200)), Qt::black, 8));
}

void ui_paths_panel_lists_saves_and_targets_paths() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A Path-mode drag creates the work path; the panel lists it.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  CHECK(window.findChild<QWidget*>(QStringLiteral("pathsDock")) != nullptr);
  patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("pathsDock"));
  QApplication::processEvents();
  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  CHECK(paths_list->count() == 1);
  CHECK(paths_list->item(0)->text() == QStringLiteral("Work Path"));
  CHECK(paths_list->item(0)->font().italic());

  // Double-click saves the work path under a generated name. (Emitted via the
  // signal: the tabified dock has no reliable item geometry offscreen.)
  QMetaObject::invokeMethod(paths_list, "itemDoubleClicked", Qt::DirectConnection,
                            Q_ARG(QListWidgetItem*, paths_list->item(0)));
  QApplication::processEvents();
  CHECK(document.work_path() == nullptr);
  CHECK(document.paths().size() == 1);
  CHECK(document.paths().front().name() == "Path 1");
  CHECK(paths_list->count() == 1);
  CHECK(!paths_list->item(0)->font().italic());

  // New Path creates an empty saved path and targets it: the next Path-mode
  // drag lands there instead of a fresh work path.
  window.findChild<QAction*>(QStringLiteral("pathNewAction"))->trigger();
  QApplication::processEvents();
  CHECK(document.paths().size() == 2);
  CHECK(canvas->active_document_path().has_value());
  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  shape_drag(*canvas, QPoint(400, 100), QPoint(500, 200));
  const auto* path2 = document.find_path(*canvas->active_document_path());
  CHECK(path2 != nullptr);
  CHECK(path2->path().subpaths.size() == 1);
  CHECK(document.work_path() == nullptr);

  // Clicking empty panel space deselects (back to the work-path routing).
  send_mouse(*paths_list->viewport(), QEvent::MouseButtonPress,
             QPoint(paths_list->viewport()->width() / 2, paths_list->viewport()->height() - 4),
             Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(!canvas->active_document_path().has_value());
}

void ui_paths_panel_fill_stroke_and_make_selection() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(200, 200), QPoint(400, 320));
  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  paths_list->setCurrentRow(0);
  QApplication::processEvents();

  // Fill Path paints the foreground color into the active raster layer (the
  // dialog's default contents).
  canvas->set_primary_color(QColor(30, 160, 40));
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("fillPathDialog"));
    CHECK(dialog != nullptr);
    dialog->findChild<QComboBox*>(QStringLiteral("fillPathContentsCombo"))->setCurrentIndex(0);
    dialog->findChild<QSpinBox*>(QStringLiteral("fillPathOpacitySpin"))->setValue(100);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathFillAction"))->trigger();
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(300, 260)), QColor(30, 160, 40), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(150, 260)), Qt::white, 8));

  // Stroke Path replays the path through the BRUSH ENGINE (one undo entry).
  // The targeted path's outline overlay draws with any tool and would cover
  // the stroke's center line in a widget grab, so deselect (empty-space
  // click) before sampling: the overlay must disappear and reveal the paint.
  canvas->set_primary_color(QColor(200, 40, 160));
  canvas->set_brush_size(8);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  const auto undo_depth_before =
      patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("strokePathDialog"));
    CHECK(dialog != nullptr);
    auto* simulate =
        dialog->findChild<QCheckBox*>(QStringLiteral("strokePathSimulatePressureCheck"));
    CHECK(simulate != nullptr);
    simulate->setChecked(false);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathStrokeAction"))->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) ==
        undo_depth_before + 1);
  send_mouse(*paths_list->viewport(), QEvent::MouseButtonPress,
             QPoint(paths_list->viewport()->width() / 2, paths_list->viewport()->height() - 4),
             Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 260)), QColor(200, 40, 160), 12));

  // Make Selection converts the path (re-select the row first).
  paths_list->setCurrentRow(0);
  QApplication::processEvents();
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("makeSelectionDialog"));
    CHECK(dialog != nullptr);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathMakeSelectionAction"))->trigger();
  QApplication::processEvents();
  const auto selection = canvas->selected_document_rect();
  CHECK(selection.has_value());
  CHECK(std::abs(selection->x() - 200) <= 1);
  CHECK(std::abs(selection->width() - 200) <= 2);

  // Delete Path removes it and clears the panel targeting.
  window.findChild<QAction*>(QStringLiteral("pathDeleteAction"))->trigger();
  QApplication::processEvents();
  CHECK(document.paths().empty());
  CHECK(paths_list->count() == 0);
}

QDialog* find_top_level_dialog(const QString& object_name) {
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == object_name) {
      return qobject_cast<QDialog*>(widget);
    }
  }
  return nullptr;
}

void ui_shape_appearance_dialog_commits_and_cancels() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());

  // Commit: enable a 6 px centered stroke and check the live preview fired.
  bool saw_live_preview = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* stroke_align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
    // No Stroke checkbox (GitHub issue 311): a disabled stroke reads Width 0, and the
    // rows stay enabled; a width above 0 turns the stroke on.
    CHECK(dialog->findChild<QCheckBox*>(QStringLiteral("shapeStrokeCheck")) == nullptr);
    CHECK(stroke_width != nullptr);
    CHECK(stroke_align != nullptr);
    CHECK(stroke_width->value() == 0.0);
    CHECK(stroke_width->isEnabled());
    CHECK(stroke_align->isEnabled());
    stroke_width->setValue(6.0);
    stroke_align->setCurrentIndex(1);  // Center
    // The preview reaches the layer when its render lands, outline and pixels together
    // (local-051 follow-up). The stroke color defaults to black over the black fill, so
    // check the model rather than pixels.
    saw_live_preview = process_events_until([&] {
      const auto* preview_layer = std::as_const(document).find_layer(*layer_id);
      return preview_layer != nullptr && preview_layer->vector_shape() != nullptr &&
             preview_layer->vector_shape()->stroke.enabled;
    });
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(saw_live_preview);
  auto* layer = document.find_layer(*layer_id);
  CHECK(layer != nullptr);
  CHECK(layer->vector_shape()->stroke.enabled);
  CHECK(std::abs(layer->vector_shape()->stroke.width - 6.0) < 1e-9);
  CHECK(layer->vector_shape()->stroke.alignment == patchy::VectorStrokeAlignment::Center);
  CHECK(patchy::layer_vector_block_dirty(*layer));

  // Cancel: change the width, reject, and expect no change to the model.
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    CHECK(stroke_width != nullptr);
    stroke_width->setValue(20.0);
    QApplication::processEvents();
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  layer = document.find_layer(*layer_id);
  CHECK(layer != nullptr);
  CHECK(std::abs(layer->vector_shape()->stroke.width - 6.0) < 1e-9);
}

// The layer's path bounds, for probing a stroke in document pixels.
QRectF shape_path_bounds(const patchy::VectorShapeContent& shape) {
  QRectF bounds;
  for (const auto& subpath : shape.path.subpaths) {
    for (const auto& anchor : subpath.anchors) {
      bounds = bounds.united(QRectF(anchor.anchor_x, anchor.anchor_y, 0.001, 0.001));
    }
  }
  return bounds;
}

// Opaque and clear pixel counts along a document row of a layer's bake.
std::pair<int, int> layer_row_ink(const patchy::Layer& layer, int y, int x0, int x1) {
  const auto bounds = layer.bounds();
  const auto& pixels = layer.pixels();
  int opaque = 0;
  int clear = 0;
  for (int x = x0; x < x1; ++x) {
    const int lx = x - bounds.x;
    const int ly = y - bounds.y;
    const bool inside = lx >= 0 && ly >= 0 && lx < pixels.width() && ly < pixels.height() &&
                        pixels.format().channels >= 4;
    const int alpha = inside ? static_cast<int>(pixels.pixel(lx, ly)[3]) : 0;
    opaque += alpha >= 200 ? 1 : 0;
    clear += alpha == 0 ? 1 : 0;
  }
  return {opaque, clear};
}

// GitHub #548 follow-up: Dashes > Custom is always offered and its Dash pattern field
// edits the dash and gap lengths (stroke widths). A typed pattern previews and
// commits, reopens as Custom with the same text, odd counts repeat once, and
// text that is not a pattern reverts.
void ui_shape_appearance_custom_dash_pattern_edits_stroke() {
  CHECK(patchy::ui::parse_dash_pattern_text(QStringLiteral("6 2 1 2")) ==
        std::optional<std::vector<double>>(std::vector<double>{6, 2, 1, 2}));
  CHECK(patchy::ui::parse_dash_pattern_text(QStringLiteral(" 5 ")) ==
        std::optional<std::vector<double>>(std::vector<double>{5, 5}));
  CHECK(patchy::ui::parse_dash_pattern_text(QStringLiteral("0 2.5")) ==
        std::optional<std::vector<double>>(std::vector<double>{0, 2.5}));
  CHECK(!patchy::ui::parse_dash_pattern_text(QStringLiteral("0 0")).has_value());
  CHECK(!patchy::ui::parse_dash_pattern_text(QStringLiteral("2 -1")).has_value());
  CHECK(!patchy::ui::parse_dash_pattern_text(QStringLiteral("dash")).has_value());
  CHECK(!patchy::ui::parse_dash_pattern_text(QString()).has_value());
  CHECK(patchy::ui::dash_pattern_text({6, 2, 1, 2}) == QStringLiteral("6 2 1 2"));

  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());

  const auto type_pattern = [](QLineEdit* edit, const QString& text) {
    edit->setText(text);
    edit->setModified(true);
    QMetaObject::invokeMethod(edit, "editingFinished", Qt::DirectConnection);
    QApplication::processEvents();
  };
  bool checked = false;
  std::vector<double> previewed;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
    auto* pattern = dialog->findChild<QLineEdit*>(QStringLiteral("shapeStrokeDashPatternEdit"));
    CHECK(width != nullptr && dashes != nullptr && pattern != nullptr);
    CHECK(dashes->count() == 9);
    const auto custom_row = dashes->count() - 1;
    CHECK(dashes->itemText(custom_row) == QObject::tr("Custom"));
    CHECK(!pattern->isVisibleTo(dialog));
    auto* align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
    CHECK(align != nullptr);
    width->setValue(4.0);
    align->setCurrentIndex(align->findData(static_cast<int>(patchy::VectorStrokeAlignment::Outside)));
    dashes->setCurrentIndex(custom_row);
    QApplication::processEvents();
    CHECK(pattern->isVisibleTo(dialog));
    CHECK(pattern->text() == QStringLiteral("4 2"));
    type_pattern(pattern, QStringLiteral("6 2 1 2"));
    // The preview reaches the layer when its render lands (local-051 follow-up).
    (void)process_events_until([&] {
      const auto* shown = std::as_const(document).find_layer(*layer_id);
      return shown != nullptr && shown->vector_shape() != nullptr &&
             shown->vector_shape()->stroke.dashes == std::vector<double>{6, 2, 1, 2};
    });
    const auto* preview = std::as_const(document).find_layer(*layer_id);
    CHECK(preview != nullptr && preview->vector_shape() != nullptr);
    previewed = preview->vector_shape()->stroke.dashes;
    ensure_artifact_dir();
    dialog->grab().save(QStringLiteral("test-artifacts/shape_appearance_custom_dash.png"));
    type_pattern(pattern, QStringLiteral("not a pattern"));
    CHECK(pattern->text() == QStringLiteral("6 2 1 2"));
    checked = true;
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
  CHECK((previewed == std::vector<double>{6, 2, 1, 2}));
  const auto* layer = std::as_const(document).find_layer(*layer_id);
  CHECK(layer != nullptr && layer->vector_shape() != nullptr);
  CHECK((layer->vector_shape()->stroke.dashes == std::vector<double>{6, 2, 1, 2}));

  // Reopen: the pattern shows as Custom with its text; an odd count repeats.
  checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
    auto* pattern = dialog->findChild<QLineEdit*>(QStringLiteral("shapeStrokeDashPatternEdit"));
    CHECK(dashes != nullptr && pattern != nullptr);
    CHECK(dashes->count() == 9);
    const auto custom_row = dashes->count() - 1;
    CHECK(dashes->currentIndex() == custom_row);
    CHECK(pattern->isVisibleTo(dialog));
    CHECK(pattern->text() == QStringLiteral("6 2 1 2"));
    type_pattern(pattern, QStringLiteral("3"));
    CHECK(pattern->text() == QStringLiteral("3 3"));
    // A preset hides the field; Custom brings the typed pattern back.
    dashes->setCurrentIndex(1);
    QApplication::processEvents();
    CHECK(!pattern->isVisibleTo(dialog));
    dashes->setCurrentIndex(custom_row);
    QApplication::processEvents();
    CHECK(pattern->text() == QStringLiteral("3 3"));
    checked = true;
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
  layer = std::as_const(document).find_layer(*layer_id);
  CHECK((layer->vector_shape()->stroke.dashes == std::vector<double>{3, 3}));
  const auto bounds = shape_path_bounds(*layer->vector_shape());
  const auto [opaque, clear] = layer_row_ink(*layer, static_cast<int>(bounds.top()) - 2,
                                             static_cast<int>(bounds.left()) + 8,
                                             static_cast<int>(bounds.right()) - 8);
  CHECK(opaque > 20);
  CHECK(clear > 20);
}

// GitHub #548 follow-up: Dotted draws on every cap. Zero-length dashes draw
// nothing with Butt caps (Photoshop and SVG agree), so Dotted on a Butt-capped
// stroke is one-width dashes and switches to {0, 2} for Round or Square caps.
void ui_shape_appearance_dotted_draws_on_butt_caps() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());

  const auto edit = [&](patchy::VectorStrokeCap cap, bool pick_dotted) {
    bool checked = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
      auto* align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
      auto* caps = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeCapCombo"));
      auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
      CHECK(width != nullptr && align != nullptr && caps != nullptr && dashes != nullptr);
      width->setValue(8.0);
      align->setCurrentIndex(align->findData(static_cast<int>(patchy::VectorStrokeAlignment::Outside)));
      const auto dotted_row = dashes->findData(static_cast<int>(patchy::StrokeDashPreset::Dotted));
      CHECK(dotted_row >= 0);
      if (pick_dotted) {
        // Picking Dotted sets Round caps; Caps can change after.
        dashes->setCurrentIndex(dotted_row);
        CHECK(caps->currentData().toInt() == static_cast<int>(patchy::VectorStrokeCap::Round));
      }
      caps->setCurrentIndex(caps->findData(static_cast<int>(cap)));
      QApplication::processEvents();
      CHECK(dashes->currentIndex() == dotted_row);
      checked = true;
      dialog->accept();
    }));
    patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
    QApplication::processEvents();
    CHECK(checked);
    const auto* layer = std::as_const(document).find_layer(*layer_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    return layer;
  };
  const auto expect_dots = [](const patchy::Layer& layer) {
    // The Outside stroke's top run sits above the fill: dots and gaps.
    const auto bounds = shape_path_bounds(*layer.vector_shape());
    const auto [opaque, clear] = layer_row_ink(layer, static_cast<int>(bounds.top()) - 4,
                                               static_cast<int>(bounds.left()) + 12,
                                               static_cast<int>(bounds.right()) - 12);
    CHECK(opaque > 40);
    CHECK(clear > 40);
  };

  const auto* layer = edit(patchy::VectorStrokeCap::Butt, true);
  CHECK(layer->vector_shape()->stroke.cap == patchy::VectorStrokeCap::Butt);
  CHECK((layer->vector_shape()->stroke.dashes == std::vector<double>{1.0, 1.0}));
  expect_dots(*layer);
  // Changing Caps keeps Dotted and swaps the pattern.
  layer = edit(patchy::VectorStrokeCap::Round, false);
  CHECK((layer->vector_shape()->stroke.dashes == std::vector<double>{0.0, 2.0}));
  expect_dots(*layer);
  layer = edit(patchy::VectorStrokeCap::Butt, false);
  CHECK((layer->vector_shape()->stroke.dashes == std::vector<double>{1.0, 1.0}));
  expect_dots(*layer);
}

// GitHub #548 follow-up: the Dashes combo lists the named presets with Custom
// last; each row writes its stroke_dash_preset_pattern for the current cap,
// the dash rows set Butt caps and the rows with dots Round caps and Round
// corners (apply_stroke_dash_preset), and a reopened layer shows its row.
void ui_shape_appearance_dash_presets_set_patterns() {
  using patchy::StrokeDashPreset;
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);

  struct Row {
    StrokeDashPreset preset;
    const char* label;
  };
  const std::array rows{Row{StrokeDashPreset::Solid, "Solid"},
                        Row{StrokeDashPreset::Dashed, "Dashed"},
                        Row{StrokeDashPreset::LongDashes, "Long dashes"},
                        Row{StrokeDashPreset::ShortDashes, "Short dashes"},
                        Row{StrokeDashPreset::Dotted, "Dotted"},
                        Row{StrokeDashPreset::SparseDots, "Sparse dots"},
                        Row{StrokeDashPreset::DashDot, "Dash dot"},
                        Row{StrokeDashPreset::DashDotDot, "Dash dot dot"}};
  // One wide, short rectangle per preset, stacked down the document.
  const int band = document.height() / static_cast<int>(rows.size() + 1);
  CHECK(band >= 24);
  const int left = document.width() / 10;
  const int right = document.width() - left;
  const double width = std::max(3.0, band / 6.0);
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const int top = band / 2 + static_cast<int>(i) * band + band / 4;
    shape_drag(*canvas, QPoint(left, top), QPoint(right, top + band / 2));
    const auto layer_id = document.active_layer_id();
    CHECK(layer_id.has_value());
    const auto& row = rows[i];
    bool checked = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
      auto* width_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
      auto* align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
      auto* caps = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeCapCombo"));
      auto* joins = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeJoinCombo"));
      auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
      CHECK(fill_kind != nullptr && width_spin != nullptr && align != nullptr && caps != nullptr &&
            joins != nullptr && dashes != nullptr);
      CHECK(dashes->count() == static_cast<int>(rows.size()) + 1);
      for (std::size_t r = 0; r < rows.size(); ++r) {
        CHECK(dashes->itemText(static_cast<int>(r)) == QObject::tr(rows[r].label));
        CHECK(dashes->itemData(static_cast<int>(r)).toInt() == static_cast<int>(rows[r].preset));
      }
      CHECK(dashes->itemText(dashes->count() - 1) == QObject::tr("Custom"));
      fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::None)));
      width_spin->setValue(width);
      align->setCurrentIndex(align->findData(static_cast<int>(patchy::VectorStrokeAlignment::Center)));
      // Start from Square caps and Bevel corners so every preset's own choice shows.
      caps->setCurrentIndex(caps->findData(static_cast<int>(patchy::VectorStrokeCap::Square)));
      joins->setCurrentIndex(joins->findData(static_cast<int>(patchy::VectorStrokeJoin::Bevel)));
      dashes->setCurrentIndex(static_cast<int>(i));
      QApplication::processEvents();
      CHECK(caps->currentData().toInt() ==
            static_cast<int>(patchy::stroke_dash_preset_cap(row.preset).value_or(patchy::VectorStrokeCap::Square)));
      CHECK(joins->currentData().toInt() ==
            static_cast<int>(patchy::stroke_dash_preset_join(row.preset).value_or(patchy::VectorStrokeJoin::Bevel)));
      if (row.preset == StrokeDashPreset::Dotted) {
        save_widget_artifact("shape_appearance_dotted_round_caps_corners", *dialog);
      }
      if (row.preset == StrokeDashPreset::SparseDots) {
        dashes->showPopup();
        QApplication::processEvents();
        auto* popup = dashes->view()->window();
        const auto dialog_shot = dialog->grab();
        const auto popup_shot = popup->grab();
        const QPoint at = dialog->mapFromGlobal(popup->mapToGlobal(QPoint(0, 0)));
        const QRect bounds = QRect(QPoint(0, 0), dialog_shot.size()).united(QRect(at, popup_shot.size()));
        QImage shot(bounds.size(), QImage::Format_ARGB32_Premultiplied);
        shot.fill(Qt::transparent);
        QPainter painter(&shot);
        painter.drawPixmap(-bounds.topLeft(), dialog_shot);
        painter.drawPixmap(at - bounds.topLeft(), popup_shot);
        painter.end();
        ensure_artifact_dir();
        shot.save(QStringLiteral("test-artifacts/shape_appearance_dash_presets_combo.png"));
        dashes->hidePopup();
        QApplication::processEvents();
      }
      checked = true;
      dialog->accept();
    }));
    patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
    QApplication::processEvents();
    CHECK(checked);
    const auto* layer = std::as_const(document).find_layer(*layer_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    const auto& stroke = layer->vector_shape()->stroke;
    CHECK(stroke.dashes == patchy::stroke_dash_preset_pattern(row.preset, stroke.cap));
    if (row.preset != StrokeDashPreset::Solid) {
      const auto bounds = shape_path_bounds(*layer->vector_shape());
      const auto [opaque, clear] =
          layer_row_ink(*layer, static_cast<int>(std::lround(bounds.top())), static_cast<int>(bounds.left()) + 8,
                        static_cast<int>(bounds.right()) - 8);
      CHECK(opaque > 20);
      CHECK(clear > 20);
    }

    // Reopened, the layer shows its own row; Round caps keep the preset.
    checked = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      auto* caps = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeCapCombo"));
      auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
      CHECK(caps != nullptr && dashes != nullptr);
      CHECK(dashes->currentIndex() == static_cast<int>(i));
      caps->setCurrentIndex(caps->findData(static_cast<int>(patchy::VectorStrokeCap::Round)));
      QApplication::processEvents();
      CHECK(dashes->currentIndex() == static_cast<int>(i));
      checked = true;
      dialog->accept();
    }));
    patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
    QApplication::processEvents();
    CHECK(checked);
    layer = std::as_const(document).find_layer(*layer_id);
    CHECK((layer->vector_shape()->stroke.dashes ==
           patchy::stroke_dash_preset_pattern(row.preset, patchy::VectorStrokeCap::Round)));
  }
  ensure_artifact_dir();
  patchy::ui::display_qimage_from_pixel_buffer(patchy::Compositor{}.flatten_rgb8(document))
      .save(QStringLiteral("test-artifacts/shape_appearance_dash_presets_canvas.png"));
}

// GitHub #557: Shape Appearance's Dash offset field (stroke widths, enabled
// only for a dashed stroke) previews live and saves to the layer. Save...
// beside Dashes stores Align, Caps, Corners, the dashes and the offset as a
// named preset in the app settings (a built-in's name is refused); the preset
// joins the Dashes list, picking it restores them, Delete removes it, and a
// reopened dialog shows the preset the layer matches.
void ui_shape_appearance_dash_offset_and_stroke_presets() {
  using patchy::ui::StrokeStylePreset;
  {
    const StrokeStylePreset preset{QStringLiteral("Offset dots"), patchy::VectorStrokeAlignment::Outside,
                                   patchy::VectorStrokeCap::Round, patchy::VectorStrokeJoin::Bevel,
                                   std::vector<double>{0.0, 2.5}, 1.25};
    StrokeStylePreset plain;
    plain.name = QStringLiteral("Plain");
    const auto parsed =
        patchy::ui::parse_stroke_style_presets_json(patchy::ui::stroke_style_presets_json({preset, plain}));
    CHECK(parsed.size() == 2);
    if (parsed.size() == 2) {
      CHECK(parsed[0].name == preset.name);
      CHECK(parsed[0].alignment == preset.alignment);
      CHECK(parsed[0].cap == preset.cap);
      CHECK(parsed[0].join == preset.join);
      CHECK(parsed[0].dashes == preset.dashes);
      CHECK(parsed[0].dash_offset == 1.25);
      CHECK(parsed[1].dashes.empty() && parsed[1].dash_offset == 0.0);
    }
    // Entries without a name or with an unusable pattern are skipped.
    CHECK(patchy::ui::parse_stroke_style_presets_json(QStringLiteral(
              R"([{"name":""},{"name":"a","dashes":[0,0]},{"name":"b","dashes":[-1,2]},{"name":"c","cap":"square"}])"))
              .size() == 1);
    CHECK(patchy::ui::parse_stroke_style_presets_json(QStringLiteral("not json")).empty());
    patchy::VectorStroke stroke;
    patchy::ui::apply_stroke_style_preset(stroke, preset);
    CHECK(patchy::ui::stroke_matches_style_preset(stroke, preset));
    stroke.dash_offset = 1.0;
    CHECK(!patchy::ui::stroke_matches_style_preset(stroke, preset));
  }

  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kStrokeStylePresetsKey));
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);
  const auto answer_name_prompt = [](const QString& name) {
    QTimer::singleShot(0, guarded([name] {
      auto* prompt = qobject_cast<QInputDialog*>(find_top_level_dialog(QStringLiteral("shapeStrokePresetNameDialog")));
      CHECK(prompt != nullptr);
      if (prompt != nullptr) {
        prompt->setTextValue(name);
        prompt->accept();
      }
    }));
  };
  // A built-in's name is refused: the prompt closes, then the warning is answered.
  const auto answer_refused_name = [](const QString& name) {
    QTimer::singleShot(0, guarded([name] {
      auto* prompt = qobject_cast<QInputDialog*>(find_top_level_dialog(QStringLiteral("shapeStrokePresetNameDialog")));
      CHECK(prompt != nullptr);
      if (prompt == nullptr) return;
      QTimer::singleShot(0, guarded([] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        CHECK(box != nullptr);
        if (box != nullptr) box->button(QMessageBox::Ok)->click();
      }));
      prompt->setTextValue(name);
      prompt->accept();
    }));
  };
  const auto stroke_of_layer = [&]() -> patchy::VectorStroke {
    const auto* layer = std::as_const(document).find_layer(layer_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    return layer != nullptr && layer->vector_shape() != nullptr ? layer->vector_shape()->stroke
                                                               : patchy::VectorStroke{};
  };

  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
    auto* caps = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeCapCombo"));
    auto* joins = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeJoinCombo"));
    auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
    auto* offset = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeDashOffsetSpin"));
    auto* save = dialog->findChild<QPushButton*>(QStringLiteral("shapeStrokePresetSaveButton"));
    auto* remove = dialog->findChild<QPushButton*>(QStringLiteral("shapeStrokePresetDeleteButton"));
    CHECK(width != nullptr && align != nullptr && caps != nullptr && joins != nullptr && dashes != nullptr &&
          offset != nullptr && save != nullptr && remove != nullptr);
    if (width == nullptr || align == nullptr || caps == nullptr || joins == nullptr || dashes == nullptr ||
        offset == nullptr || save == nullptr || remove == nullptr) {
      return;
    }
    // One list (GitHub #557 follow-up): no separate Preset combo; Save... and Delete sit in the
    // Dashes row, and the built-ins, saved presets and Custom share the Dashes combo.
    CHECK(dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePresetCombo")) == nullptr);
    CHECK(save->parentWidget() == dashes->parentWidget() && remove->parentWidget() == dashes->parentWidget());
    const int builtin_count = static_cast<int>(patchy::stroke_dash_presets_in_menu_order().size());
    CHECK(dashes->count() == builtin_count + 1 && !remove->isEnabled());
    width->setValue(6.0);
    align->setCurrentIndex(align->findData(static_cast<int>(patchy::VectorStrokeAlignment::Outside)));
    dashes->setCurrentIndex(dashes->findData(static_cast<int>(patchy::StrokeDashPreset::Solid)));
    QApplication::processEvents();
    CHECK(!offset->isEnabled());
    dashes->setCurrentIndex(dashes->findData(static_cast<int>(patchy::StrokeDashPreset::Dashed)));
    QApplication::processEvents();
    CHECK(offset->isEnabled());
    offset->setValue(1.5);
    joins->setCurrentIndex(joins->findData(static_cast<int>(patchy::VectorStrokeJoin::Bevel)));
    QApplication::processEvents();
    // The live preview applies once an in-flight preview render finishes.
    CHECK(process_events_until([&] { return stroke_of_layer().dash_offset == 1.5; }, 10000));

    answer_refused_name(QStringLiteral("dotted"));
    save->click();
    QApplication::processEvents();
    CHECK(patchy::ui::load_stroke_style_presets().empty());
    answer_name_prompt(QStringLiteral("Offset dashes"));
    save->click();
    QApplication::processEvents();
    // The built-ins, a separator, the saved preset, Custom.
    CHECK(dashes->count() == builtin_count + 3);
    CHECK(dashes->currentText() == QStringLiteral("Offset dashes") && remove->isEnabled());
    const auto stored = patchy::ui::load_stroke_style_presets();
    CHECK(stored.size() == 1);
    if (stored.size() == 1) {
      CHECK(stored[0].name == QStringLiteral("Offset dashes"));
      CHECK(stored[0].alignment == patchy::VectorStrokeAlignment::Outside);
      CHECK(stored[0].cap == patchy::VectorStrokeCap::Butt);
      CHECK(stored[0].join == patchy::VectorStrokeJoin::Bevel);
      CHECK((stored[0].dashes == std::vector<double>{2.0, 2.0}));
      CHECK(stored[0].dash_offset == 1.5);
    }
    patchy::test::ui::save_widget_artifact("issue557_shape_appearance_stroke_preset", *dialog);

    // Any other line setting leaves the preset; picking it brings everything back.
    caps->setCurrentIndex(caps->findData(static_cast<int>(patchy::VectorStrokeCap::Round)));
    QApplication::processEvents();
    CHECK(dashes->currentData().toInt() == static_cast<int>(patchy::StrokeDashPreset::Dashed));
    CHECK(!remove->isEnabled());
    dashes->setCurrentIndex(dashes->findData(static_cast<int>(patchy::StrokeDashPreset::Solid)));
    align->setCurrentIndex(align->findData(static_cast<int>(patchy::VectorStrokeAlignment::Center)));
    QApplication::processEvents();
    CHECK(!offset->isEnabled());
    dashes->setCurrentIndex(dashes->findText(QStringLiteral("Offset dashes")));
    QApplication::processEvents();
    CHECK(align->currentData().toInt() == static_cast<int>(patchy::VectorStrokeAlignment::Outside));
    CHECK(caps->currentData().toInt() == static_cast<int>(patchy::VectorStrokeCap::Butt));
    CHECK(joins->currentData().toInt() == static_cast<int>(patchy::VectorStrokeJoin::Bevel));
    CHECK(offset->isEnabled() && offset->value() == 1.5);
    CHECK(dashes->currentText() == QStringLiteral("Offset dashes"));
    CHECK(process_events_until([&] {
      const auto stroke = stroke_of_layer();
      return stroke.dashes == std::vector<double>{2.0, 2.0} && stroke.join == patchy::VectorStrokeJoin::Bevel;
    }, 10000));
    const auto previewed = stroke_of_layer();
    CHECK((previewed.dashes == std::vector<double>{2.0, 2.0}) && previewed.dash_offset == 1.5);

    // A second preset, then Delete removes the chosen one from the settings too.
    joins->setCurrentIndex(joins->findData(static_cast<int>(patchy::VectorStrokeJoin::Round)));
    QApplication::processEvents();
    answer_name_prompt(QStringLiteral("Round corners"));
    save->click();
    QApplication::processEvents();
    CHECK(dashes->count() == builtin_count + 4 && dashes->currentText() == QStringLiteral("Round corners"));
    remove->click();
    QApplication::processEvents();
    CHECK(dashes->count() == builtin_count + 3 && dashes->findText(QStringLiteral("Round corners")) < 0);
    CHECK(dashes->currentData().toInt() == static_cast<int>(patchy::StrokeDashPreset::Dashed));
    CHECK(patchy::ui::load_stroke_style_presets().size() == 1);
    dashes->setCurrentIndex(dashes->findText(QStringLiteral("Offset dashes")));
    QApplication::processEvents();
    checked = true;
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
  const auto stroke = stroke_of_layer();
  CHECK(stroke.alignment == patchy::VectorStrokeAlignment::Outside);
  CHECK(stroke.join == patchy::VectorStrokeJoin::Bevel);
  CHECK((stroke.dashes == std::vector<double>{2.0, 2.0}));
  CHECK(stroke.dash_offset == 1.5);

  // Reopened, the dialog shows the offset and the preset the layer matches.
  checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* offset = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeDashOffsetSpin"));
    auto* dashes = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeDashCombo"));
    CHECK(offset != nullptr && dashes != nullptr);
    if (offset == nullptr || dashes == nullptr) return;
    CHECK(offset->isEnabled() && offset->value() == 1.5);
    CHECK(dashes->currentText() == QStringLiteral("Offset dashes"));
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

// GitHub #552 follow-up: with a Gradient fill or stroke, Style, Angle, Scale
// and Reverse form a nested block under the Gradient row: its labels start at
// or after the Gradient picker (the outer field column), its fields share a
// column further right, and the rows around it keep the outer field column.
// The block hides with the other paint kinds.
void ui_shape_appearance_gradient_rows_indent() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);
  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* stroke_paint = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
    auto* fill_block = dialog->findChild<QWidget*>(QStringLiteral("shapeFillGradientBlock"));
    auto* stroke_block = dialog->findChild<QWidget*>(QStringLiteral("shapeStrokeGradientBlock"));
    CHECK(fill_kind != nullptr && stroke_paint != nullptr && width != nullptr && align != nullptr &&
          fill_block != nullptr && stroke_block != nullptr);
    if (fill_kind == nullptr || stroke_paint == nullptr || width == nullptr || align == nullptr ||
        fill_block == nullptr || stroke_block == nullptr) {
      return;
    }
    CHECK(!fill_block->isVisibleTo(dialog) && !stroke_block->isVisibleTo(dialog));
    fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    width->setValue(8.0);
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(fill_block->isVisibleTo(dialog) && stroke_block->isVisibleTo(dialog));
    const auto left = [dialog](const QWidget* widget) { return widget->mapTo(dialog, QPoint(0, 0)).x(); };
    const auto check_block = [&](QWidget* block, QWidget* outer_field, const char* gradient_name,
                                 const char* type_name, const char* angle_name, const char* scale_name,
                                 const char* reverse_name) {
      auto* gradient = dialog->findChild<QComboBox*>(QLatin1String(gradient_name));
      auto* type = dialog->findChild<QComboBox*>(QLatin1String(type_name));
      auto* angle = dialog->findChild<QAbstractSpinBox*>(QLatin1String(angle_name));
      auto* scale = dialog->findChild<QAbstractSpinBox*>(QLatin1String(scale_name));
      auto* reverse = dialog->findChild<QCheckBox*>(QLatin1String(reverse_name));
      auto* inner = qobject_cast<QFormLayout*>(block->layout());
      CHECK(gradient != nullptr && type != nullptr && angle != nullptr && scale != nullptr && reverse != nullptr &&
            inner != nullptr);
      if (gradient == nullptr || type == nullptr || angle == nullptr || scale == nullptr || reverse == nullptr ||
          inner == nullptr) {
        return;
      }
      const int gradient_x = left(gradient);
      // The rows outside the block keep the outer field column.
      CHECK(left(outer_field) == gradient_x);
      CHECK(block->isAncestorOf(type) && block->isAncestorOf(angle) && block->isAncestorOf(scale) &&
            block->isAncestorOf(reverse));
      const int field_x = left(type);
      CHECK(field_x > gradient_x + 20);
      for (QWidget* field : std::initializer_list<QWidget*>{type, angle->parentWidget(), scale->parentWidget()}) {
        auto* label = qobject_cast<QLabel*>(inner->labelForField(field));
        CHECK(label != nullptr && label->isVisibleTo(dialog));
        if (label != nullptr) {
          CHECK(left(label) >= gradient_x);
          CHECK(left(label) + label->width() <= field_x);
        }
        CHECK(left(field) == field_x);
      }
      CHECK(left(reverse) == field_x);
    };
    check_block(fill_block, fill_kind, "shapeFillGradientCombo", "shapeGradientTypeCombo", "shapeGradientAngleSpin",
                "shapeGradientScaleSpin", "shapeGradientReverseCheck");
    check_block(stroke_block, align, "shapeStrokeGradientCombo", "shapeStrokeGradientTypeCombo",
                "shapeStrokeGradientAngleSpin", "shapeStrokeGradientScaleSpin", "shapeStrokeGradientReverseCheck");
    // GitHub #679, across two columns since #565: Fill heads the left column and starts its
    // fields where that column's other sections do, Stroke's fields share one column on the
    // right, and each section's gradient block has one field column (check_block above).
    const auto x_of = [&](const char* name) {
      auto* widget = dialog->findChild<QWidget*>(QLatin1String(name));
      CHECK(widget != nullptr);
      return widget != nullptr ? left(widget) : -1;
    };
    CHECK(left(stroke_paint) == left(width->parentWidget()));
    CHECK(left(fill_kind) < left(stroke_paint));
    CHECK(left(fill_kind) == x_of("shapeFeatherSpin"));
    CHECK(left(fill_kind) == x_of("shapeGeometryXSpin"));
    // The Color row starts with its swatches (GitHub #565); Pick... follows them.
    CHECK(x_of("shapeFillColorRow") == left(fill_kind));
    CHECK(x_of("shapeFillColorButton") > left(fill_kind));
    CHECK(x_of("shapeFillGradientCombo") == left(fill_kind));
    CHECK(x_of("shapeStrokeGradientCombo") == left(stroke_paint));
    // GitHub issue 618: each angle field has its round dial in its row (before
    // the field since #713), and the dial drives the field.
    for (const auto* name : {"shapeGradientAngleDial", "shapeStrokeGradientAngleDial", "shapePatternAngleDial",
                             "shapeStrokePatternAngleDial"}) {
      CHECK(dialog->findChild<patchy::ui::AngleDial*>(QLatin1String(name)) != nullptr);
    }
    if (auto* dial = dialog->findChild<patchy::ui::AngleDial*>(QStringLiteral("shapeGradientAngleDial"));
        dial != nullptr) {
      auto* angle = dialog->findChild<QSpinBox*>(QStringLiteral("shapeGradientAngleSpin"));
      CHECK(angle != nullptr && angle->parentWidget()->isAncestorOf(dial));
      const auto top = (dial->center() + QPointF(0.0, -(dial->radius() - 1.0))).toPoint();
      send_mouse(*dial, QEvent::MouseButtonPress, top, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*dial, QEvent::MouseButtonRelease, top, Qt::LeftButton, Qt::NoButton);
      CHECK(angle != nullptr && angle->value() == 90);
      QApplication::processEvents();
    }
    patchy::test::ui::save_widget_artifact("issue552_shape_appearance_gradient_indent", *dialog);
    // The Fill group down to the stroke's gradient block, for the issue reply.
    auto* fill_group = fill_kind->parentWidget();
    while (fill_group != nullptr && qobject_cast<QGroupBox*>(fill_group) == nullptr) {
      fill_group = fill_group->parentWidget();
    }
    CHECK(fill_group != nullptr);
    if (fill_group != nullptr) {
      const QRect fill_rect(fill_group->mapTo(dialog, QPoint(0, 0)), fill_group->size());
      const QRect block_rect(stroke_block->mapTo(dialog, QPoint(0, 0)), stroke_block->size());
      const QRect crop(fill_rect.left(), fill_rect.top(), fill_rect.width(),
                       block_rect.bottom() + 8 - fill_rect.top());
      ensure_artifact_dir();
      dialog->grab(crop).save(QStringLiteral("test-artifacts/issue552_shape_appearance_gradient_indent_crop.png"));
    }
    // Another paint kind hides the whole block.
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Solid)));
    QApplication::processEvents();
    CHECK(!stroke_block->isVisibleTo(dialog));
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

// GitHub #713: an angle row reads dial, field, - / +, the order Layer Style's
// angle rows use, with a slider between the dial and the field since GitHub
// #565. The dial starts the row, the steppers stay in the column the Scale row
// keeps its steppers in, the label, dial, slider, field and steppers share one
// center line, and Tab reaches the dial, then the slider, then the field.
// Covers the gradient and the pattern angle of both Fill and Stroke.
void ui_shape_appearance_angle_rows_put_the_dial_before_the_field() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);
  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* stroke_paint = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    CHECK(fill_kind != nullptr && stroke_paint != nullptr && width != nullptr);
    if (fill_kind == nullptr || stroke_paint == nullptr || width == nullptr) return;
    const auto rect_in_dialog = [dialog](const QWidget* widget) {
      return QRect(widget->mapTo(dialog, QPoint(0, 0)), widget->size());
    };
    int rows_checked = 0;
    const auto check_row = [&](const char* block_name, const char* angle_name, const char* scale_name) {
      auto* block = dialog->findChild<QWidget*>(QLatin1String(block_name));
      auto* angle = dialog->findChild<QAbstractSpinBox*>(QLatin1String(angle_name));
      auto* scale = dialog->findChild<QAbstractSpinBox*>(QLatin1String(scale_name));
      CHECK(block != nullptr && angle != nullptr && scale != nullptr);
      if (block == nullptr || angle == nullptr || scale == nullptr) return;
      CHECK(block->isVisibleTo(dialog));
      auto* inner = qobject_cast<QFormLayout*>(block->layout());
      auto* row = angle->parentWidget();
      auto* dial =
          row->findChild<patchy::ui::AngleDial*>(patchy::ui::angle_dial_object_name(angle->objectName()));
      auto* decrease = row->findChild<QWidget*>(angle->objectName() + QStringLiteral("DecreaseButton"));
      auto* increase = row->findChild<QWidget*>(angle->objectName() + QStringLiteral("IncreaseButton"));
      auto* slider = row->findChild<QSlider*>();
      auto* scale_increase =
          scale->parentWidget()->findChild<QWidget*>(scale->objectName() + QStringLiteral("IncreaseButton"));
      auto* label = inner != nullptr ? qobject_cast<QLabel*>(inner->labelForField(row)) : nullptr;
      CHECK(inner != nullptr && dial != nullptr && decrease != nullptr && increase != nullptr &&
            slider != nullptr && scale_increase != nullptr && label != nullptr);
      if (inner == nullptr || dial == nullptr || decrease == nullptr || increase == nullptr ||
          slider == nullptr || scale_increase == nullptr || label == nullptr) {
        return;
      }
      const QRect row_rect = rect_in_dialog(row);
      const QRect dial_rect = rect_in_dialog(dial);
      const QRect slider_rect = rect_in_dialog(slider);
      const QRect field_rect = rect_in_dialog(angle);
      const QRect decrease_rect = rect_in_dialog(decrease);
      const QRect increase_rect = rect_in_dialog(increase);
      // Left to right: dial, slider, field, -, +.
      CHECK(dial_rect.left() == row_rect.left());
      CHECK(dial_rect.right() < slider_rect.left());
      CHECK(slider_rect.right() < field_rect.left());
      CHECK(field_rect.right() < decrease_rect.left());
      CHECK(decrease_rect.right() < increase_rect.left());
      // The steppers keep the column the Scale row's steppers sit in.
      CHECK(increase_rect.right() == rect_in_dialog(scale_increase).right());
      // The label, the dial, the field and the steppers share one center line.
      const int row_center = row_rect.center().y();
      const auto centered = [row_center](const QRect& rect) { return std::abs(rect.center().y() - row_center) <= 1; };
      CHECK(centered(dial_rect));
      CHECK(centered(slider_rect));
      CHECK(centered(field_rect));
      CHECK(centered(decrease_rect));
      CHECK(centered(increase_rect));
      CHECK(label->isVisibleTo(dialog));
      CHECK(label->alignment().testFlag(Qt::AlignVCenter));
      CHECK(centered(rect_in_dialog(label)));
      // Tab goes dial, slider, then field, as the row reads.
      const auto next_stop = [dialog](QWidget* from) {
        QWidget* next = from->nextInFocusChain();
        while (next != nullptr && next != from &&
               (!(next->focusPolicy() & Qt::TabFocus) || !next->isVisibleTo(dialog) || !next->isEnabled())) {
          next = next->nextInFocusChain();
        }
        return next;
      };
      CHECK(next_stop(dial) == slider);
      QWidget* next = next_stop(slider);
      CHECK(next == angle || (next != nullptr && next->focusProxy() == angle));
      ++rows_checked;
    };
    const auto set_paint = [&](patchy::VectorFillKind kind) {
      fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(kind)));
      stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(kind)));
      QApplication::processEvents();
      QApplication::processEvents();
    };
    width->setValue(8.0);
    set_paint(patchy::VectorFillKind::Gradient);
    // The Fill group down to the stroke's gradient block, for the issue reply:
    // taken before the checks, so a failing run still leaves its picture.
    const auto shot = patchy::test::ui::capture_widget_artifact("issue713_shape_appearance_angle_rows", *dialog);
    auto* stroke_block = dialog->findChild<QWidget*>(QStringLiteral("shapeStrokeGradientBlock"));
    QWidget* fill_group = fill_kind->parentWidget();
    while (fill_group != nullptr && qobject_cast<QGroupBox*>(fill_group) == nullptr) {
      fill_group = fill_group->parentWidget();
    }
    CHECK(fill_group != nullptr && stroke_block != nullptr && !shot.isNull());
    if (fill_group != nullptr && stroke_block != nullptr && !shot.isNull()) {
      const QRect fill_rect = rect_in_dialog(fill_group);
      const QRect crop(fill_rect.left(), fill_rect.top(), fill_rect.width(),
                       rect_in_dialog(stroke_block).bottom() + 8 - fill_rect.top());
      patchy::test::ui::save_image_artifact("issue713_shape_appearance_angle_rows_crop", shot.copy(crop));
    }
    check_row("shapeFillGradientBlock", "shapeGradientAngleSpin", "shapeGradientScaleSpin");
    check_row("shapeStrokeGradientBlock", "shapeStrokeGradientAngleSpin", "shapeStrokeGradientScaleSpin");
    set_paint(patchy::VectorFillKind::Pattern);
    check_row("shapeFillPatternBlock", "shapePatternAngleSpin", "shapePatternScaleSpin");
    check_row("shapeStrokePatternBlock", "shapeStrokePatternAngleSpin", "shapeStrokePatternScaleSpin");
    CHECK(rows_checked == 4);
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

// GitHub #552 follow-up: a Pattern fill or stroke nests Scale, Angle, Offset
// X/Y and Align with layer under the Pattern row the same way: labels at or
// after the Pattern picker, fields and the checkbox in one inner column, the
// outer rows unmoved, and the block hidden for the other paint kinds.
void ui_shape_appearance_pattern_rows_indent() {
  VectorSettingsGuard settings_guard;
  // Seed the default patterns into the test library (the app does on first
  // run) so the pickers in the reply screenshot show a real pattern; the
  // scratch library and the version setting go back afterwards.
  SettingsValueRestorer pattern_version_restorer(QStringLiteral("patterns/defaultPatternsVersion"));
  clear_pattern_test_state();
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("patterns/defaultPatternsVersion"), 0);
    settings.sync();
  }
  const auto clear_seeded_patterns = qScopeGuard([] { clear_pattern_test_state(); });
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);
  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* stroke_paint = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
    auto* fill_block = dialog->findChild<QWidget*>(QStringLiteral("shapeFillPatternBlock"));
    auto* stroke_block = dialog->findChild<QWidget*>(QStringLiteral("shapeStrokePatternBlock"));
    CHECK(fill_kind != nullptr && stroke_paint != nullptr && width != nullptr && align != nullptr &&
          fill_block != nullptr && stroke_block != nullptr);
    if (fill_kind == nullptr || stroke_paint == nullptr || width == nullptr || align == nullptr ||
        fill_block == nullptr || stroke_block == nullptr) {
      return;
    }
    CHECK(!fill_block->isVisibleTo(dialog) && !stroke_block->isVisibleTo(dialog));
    fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::Pattern)));
    width->setValue(8.0);
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Pattern)));
    // Visible patterns in both pickers, so the swatch and name show.
    for (const auto& [combo_name, pattern_name] :
         {std::pair{"shapeFillPatternCombo", "Bricks"}, std::pair{"shapeStrokePatternCombo", "Polka Dots"}}) {
      auto* combo = dialog->findChild<QComboBox*>(QLatin1String(combo_name));
      CHECK(combo != nullptr);
      if (combo == nullptr) continue;
      const int row = combo->findText(QLatin1String(pattern_name));
      CHECK(row >= 0);
      if (row >= 0) combo->setCurrentIndex(row);
    }
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(fill_block->isVisibleTo(dialog) && stroke_block->isVisibleTo(dialog));
    const auto left = [dialog](const QWidget* widget) { return widget->mapTo(dialog, QPoint(0, 0)).x(); };
    const auto check_block = [&](QWidget* block, QWidget* outer_field, const char* picker_name,
                                 const std::array<const char*, 4>& spin_names, const char* check_name) {
      auto* picker = dialog->findChild<QComboBox*>(QLatin1String(picker_name));
      auto* align_check = dialog->findChild<QCheckBox*>(QLatin1String(check_name));
      auto* inner = qobject_cast<QFormLayout*>(block->layout());
      CHECK(picker != nullptr && align_check != nullptr && inner != nullptr);
      if (picker == nullptr || align_check == nullptr || inner == nullptr) return;
      const int picker_x = left(picker);
      CHECK(left(outer_field) == picker_x);
      CHECK(block->isAncestorOf(align_check));
      std::optional<int> field_x;
      for (const char* name : spin_names) {
        auto* spin = dialog->findChild<QAbstractSpinBox*>(QLatin1String(name));
        CHECK(spin != nullptr && block->isAncestorOf(spin));
        if (spin == nullptr) continue;
        QWidget* field = spin->parentWidget();
        if (!field_x.has_value()) field_x = left(field);
        CHECK(left(field) == *field_x);
        auto* label = qobject_cast<QLabel*>(inner->labelForField(field));
        CHECK(label != nullptr && label->isVisibleTo(dialog));
        if (label != nullptr) {
          CHECK(left(label) >= picker_x);
          CHECK(left(label) + label->width() <= *field_x);
        }
      }
      CHECK(field_x.has_value() && *field_x > picker_x + 20);
      CHECK(field_x.has_value() && left(align_check) == *field_x);
    };
    check_block(fill_block, fill_kind, "shapeFillPatternCombo",
                {"shapePatternScaleSpin", "shapePatternAngleSpin", "shapePatternOffsetXSpin", "shapePatternOffsetYSpin"},
                "shapePatternAlignCheck");
    check_block(stroke_block, align, "shapeStrokePatternCombo",
                {"shapeStrokePatternScaleSpin", "shapeStrokePatternAngleSpin", "shapeStrokePatternOffsetXSpin",
                 "shapeStrokePatternOffsetYSpin"},
                "shapeStrokePatternAlignCheck");
    // GitHub #679, across two columns since #565: each section's Pattern row starts in its
    // own field column (the blocks' own columns are checked above).
    const auto x_of = [&](const char* name) {
      auto* widget = dialog->findChild<QWidget*>(QLatin1String(name));
      CHECK(widget != nullptr);
      return widget != nullptr ? left(widget) : -1;
    };
    CHECK(left(stroke_paint) == left(width->parentWidget()));
    CHECK(left(fill_kind) < left(stroke_paint));
    CHECK(x_of("shapeFillPatternCombo") == left(fill_kind));
    CHECK(x_of("shapeStrokePatternCombo") == left(stroke_paint));
    patchy::test::ui::save_widget_artifact("issue552_shape_appearance_pattern_block", *dialog);
    // The Fill group down to the stroke's pattern block, for the issue reply.
    auto* fill_group = fill_kind->parentWidget();
    while (fill_group != nullptr && qobject_cast<QGroupBox*>(fill_group) == nullptr) {
      fill_group = fill_group->parentWidget();
    }
    CHECK(fill_group != nullptr);
    if (fill_group != nullptr) {
      const QRect fill_rect(fill_group->mapTo(dialog, QPoint(0, 0)), fill_group->size());
      const QRect block_rect(stroke_block->mapTo(dialog, QPoint(0, 0)), stroke_block->size());
      const QRect crop(fill_rect.left(), fill_rect.top(), fill_rect.width(),
                       block_rect.bottom() + 8 - fill_rect.top());
      ensure_artifact_dir();
      dialog->grab(crop).save(QStringLiteral("test-artifacts/issue552_shape_appearance_pattern_block_crop.png"));
    }
    fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::Solid)));
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    QApplication::processEvents();
    CHECK(!fill_block->isVisibleTo(dialog) && !stroke_block->isVisibleTo(dialog));
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

// GitHub #556: the shape bars' dash combo, right after the Stroke swatch, lists
// Shape Appearance's presets. Picking one restyles the selected shape layer in
// one undo step with the preset's caps and corners (apply_stroke_dash_preset)
// and seeds the next shape; a selected shape whose pattern matches no preset
// shows the Custom row, which cannot be picked.
void ui_options_bar_dash_combo_applies_presets() {
  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  patchy::ui::app_settings().remove(QLatin1String(patchy::ui::kStrokeStylePresetsKey));
  using patchy::StrokeDashPreset;
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeDashCombo"));
  CHECK(radius_spin != nullptr && stroke_width != nullptr && combo != nullptr);
  radius_spin->setValue(0);
  stroke_width->setValue(6.0);
  QApplication::processEvents();

  const auto& presets = patchy::stroke_dash_presets_in_menu_order();
  const int custom_row = static_cast<int>(presets.size());
  // The built-ins, Custom, a separator and Manage Presets... (no saved presets here).
  CHECK(combo->count() == custom_row + 3);
  CHECK(combo->itemText(custom_row + 2) == QStringLiteral("Manage Presets..."));
  for (int row = 0; row < custom_row; ++row) {
    CHECK(combo->itemText(row) == patchy::ui::stroke_dash_preset_label(presets[static_cast<std::size_t>(row)]));
    CHECK(combo->itemData(row).toInt() == static_cast<int>(presets[static_cast<std::size_t>(row)]));
  }
  CHECK(combo->itemText(custom_row) == QObject::tr("Custom"));
  {
    // The closed combo shows every preset name in full (GitHub issue 556 follow-up).
    QStyleOptionComboBox option;
    option.initFrom(combo);
    option.rect = combo->rect();
    const QRect field =
        combo->style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, combo);
    const QFontMetrics metrics(combo->font());
    for (int row = 0; row < custom_row; ++row) {
      const int text_width = metrics.horizontalAdvance(combo->itemText(row));
      if (text_width > field.width()) {
        std::printf("  dash preset '%s' needs %d px, field %d px\n", qPrintable(combo->itemText(row)), text_width,
                    field.width());
      }
      CHECK(text_width <= field.width());
    }
  }
  auto* view = qobject_cast<QListView*>(combo->view());
  auto* model = qobject_cast<QStandardItemModel*>(combo->model());
  CHECK(view != nullptr && model != nullptr);
  CHECK(!model->item(custom_row)->isEnabled());
  CHECK(view->isRowHidden(custom_row));
  CHECK(combo->currentData().toInt() == static_cast<int>(StrokeDashPreset::Solid));

  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto first = document.active_layer_id();
  CHECK(first.has_value());
  QApplication::processEvents();
  CHECK(combo->isVisible() && combo->isEnabled());
  const auto stroke_of = [&](patchy::LayerId id) {
    const auto* layer = std::as_const(document).find_layer(id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    return layer->vector_shape()->stroke;
  };
  CHECK(stroke_of(*first).enabled);
  CHECK(stroke_of(*first).dashes.empty());

  // Dotted: Round caps and Round corners, one undo step.
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  combo->setCurrentIndex(combo->findData(static_cast<int>(StrokeDashPreset::Dotted)));
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  auto stroke = stroke_of(*first);
  CHECK(stroke.cap == patchy::VectorStrokeCap::Round);
  CHECK(stroke.join == patchy::VectorStrokeJoin::Round);
  CHECK(stroke.dashes == patchy::stroke_dash_preset_pattern(StrokeDashPreset::Dotted, patchy::VectorStrokeCap::Round));
  save_widget_artifact("issue_556_options_bar_dash_combo", *window.findChild<QToolBar*>(QStringLiteral("Options")));
  // Long dashes: Butt caps; the corners stay Round.
  combo->setCurrentIndex(combo->findData(static_cast<int>(StrokeDashPreset::LongDashes)));
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  stroke = stroke_of(*first);
  CHECK(stroke.cap == patchy::VectorStrokeCap::Butt);
  CHECK(stroke.join == patchy::VectorStrokeJoin::Round);
  CHECK(stroke.dashes == patchy::stroke_dash_preset_pattern(StrokeDashPreset::LongDashes, patchy::VectorStrokeCap::Butt));
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(stroke_of(*first).cap == patchy::VectorStrokeCap::Round);

  // The next shape takes the last pick.
  combo->setCurrentIndex(combo->findData(static_cast<int>(StrokeDashPreset::DashDot)));
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(100, 260), QPoint(300, 380));
  const auto second = document.active_layer_id();
  CHECK(second.has_value() && *second != *first);
  stroke = stroke_of(*second);
  CHECK(stroke.cap == patchy::VectorStrokeCap::Round);
  CHECK(stroke.join == patchy::VectorStrokeJoin::Round);
  CHECK(stroke.dashes == patchy::stroke_dash_preset_pattern(StrokeDashPreset::DashDot, patchy::VectorStrokeCap::Round));

  // An odd pattern on the first shape shows as Custom when it is selected, and the
  // preset for new shapes stays.
  if (auto* layer = document.find_layer(*first); layer != nullptr && layer->vector_shape() != nullptr) {
    auto content = *layer->vector_shape();
    content.stroke.dashes = {7.0, 1.5};  // no preset on any cap ({5, 3} is Round-cap Long dashes)
    layer->set_vector_shape(std::move(content));
  }
  MainWindowTestAccess::select_layers(window, {*first}, *first);
  QApplication::processEvents();
  CHECK(combo->currentIndex() == custom_row);
  CHECK(!view->isRowHidden(custom_row));
  MainWindowTestAccess::select_layers(window, {*second}, *second);
  QApplication::processEvents();
  CHECK(combo->currentData().toInt() == static_cast<int>(StrokeDashPreset::DashDot));
  CHECK(view->isRowHidden(custom_row));

  // At 1366 px the Rectangle bar keeps the wider combo and the Appearance gear on one row.
  window.resize(1366, 738);
  QApplication::processEvents();
  process_events_for(20);
  auto* options = window.findChild<QWidget*>(QStringLiteral("OptionsContent"));
  auto* appearance = window.findChild<QToolButton*>(QStringLiteral("vectorAppearanceButton"));
  CHECK(options != nullptr && appearance != nullptr && appearance->isVisible());
  if (options != nullptr && appearance != nullptr) {
    const QPoint gear = appearance->mapTo(options, appearance->rect().center());
    const QPoint dashes = combo->mapTo(options, combo->rect().center());
    CHECK(std::abs(gear.y() - dashes.y()) <= 2);
    const QRect strip(0, 0, appearance->mapTo(options, appearance->rect().bottomRight()).x() + 8, options->height());
    save_image_artifact("issue556_rectangle_options_bar_1366", options->grab(strip).toImage());
  }
}

// GitHub #557 follow-up: the Stroke Presets manager lists each preset's dash and
// gap values, and Duplicate copies any row (a built-in included) into a new saved
// preset named "<name> copy" whose name, caps, dashes and offset can be edited
// there; every edit round-trips through the setting, and built-ins stay locked.
void ui_stroke_preset_manager_duplicates_and_edits() {
  using patchy::ui::StrokeStylePreset;
  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  patchy::ui::save_stroke_style_presets({});
  const auto& builtins = patchy::stroke_dash_presets_in_menu_order();
  const int builtin_count = static_cast<int>(builtins.size());
  const auto dashed_row = static_cast<int>(
      std::find(builtins.begin(), builtins.end(), patchy::StrokeDashPreset::Dashed) - builtins.begin());
  CHECK(dashed_row < builtin_count);

  // The list text: dash and gap pairs, the offset when it is not 0, nothing for solid.
  StrokeStylePreset custom;
  custom.name = QStringLiteral("Custom");
  custom.dashes = {6.0, 2.0, 1.0, 2.0};
  custom.dash_offset = 1.5;
  CHECK(patchy::ui::stroke_style_preset_dash_values(custom) == QStringLiteral("6 2 | 1 2   offset 1.5"));
  CHECK(patchy::ui::stroke_style_preset_dash_values(
            patchy::ui::builtin_stroke_style_preset(patchy::StrokeDashPreset::Dashed)) == QStringLiteral("2 2"));
  CHECK(patchy::ui::stroke_style_preset_dash_values(
            patchy::ui::builtin_stroke_style_preset(patchy::StrokeDashPreset::Solid)).isEmpty());
  // Copy names stay unique.
  CHECK(patchy::ui::stroke_preset_copy_name(QStringLiteral("Dashed"), {}) == QStringLiteral("Dashed copy"));
  StrokeStylePreset taken;
  taken.name = QStringLiteral("Dashed copy");
  CHECK(patchy::ui::stroke_preset_copy_name(QStringLiteral("Dashed"), {taken}) == QStringLiteral("Dashed copy 2"));

  const auto stored = [] { return patchy::ui::load_stroke_style_presets(); };
  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("strokePresetManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) return;
    auto* tree = manager->findChild<QTreeWidget*>(QStringLiteral("strokePresetManagerTree"));
    auto* name_edit = manager->findChild<QLineEdit*>(QStringLiteral("strokePresetManagerNameEdit"));
    auto* duplicate = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerDuplicateButton"));
    auto* remove = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerDeleteButton"));
    auto* align = manager->findChild<QComboBox*>(QStringLiteral("strokePresetManagerAlignCombo"));
    auto* caps = manager->findChild<QComboBox*>(QStringLiteral("strokePresetManagerCapsCombo"));
    auto* dashes = manager->findChild<QLineEdit*>(QStringLiteral("strokePresetManagerDashesEdit"));
    auto* offset = manager->findChild<QDoubleSpinBox*>(QStringLiteral("strokePresetManagerOffsetSpin"));
    CHECK(tree != nullptr && name_edit != nullptr && duplicate != nullptr && remove != nullptr && align != nullptr &&
          caps != nullptr && dashes != nullptr && offset != nullptr);
    if (tree == nullptr || name_edit == nullptr || duplicate == nullptr || remove == nullptr || align == nullptr ||
        caps == nullptr || dashes == nullptr || offset == nullptr) {
      manager->reject();
      return;
    }
    // The built-in Dashed row: its values show, it can be duplicated but not edited.
    CHECK(tree->indexOfTopLevelItem(tree->currentItem()) == dashed_row);
    CHECK(tree->topLevelItem(dashed_row)->text(1) == QStringLiteral("2 2"));
    CHECK(duplicate->isEnabled() && !remove->isEnabled() && !name_edit->isEnabled());
    CHECK(!align->isVisibleTo(manager) && !dashes->isVisibleTo(manager));
    patchy::test::ui::save_widget_artifact("issue557_stroke_preset_manager_builtin_values", *manager);

    duplicate->click();
    QApplication::processEvents();
    CHECK(tree->topLevelItemCount() == builtin_count + 1);
    CHECK(tree->indexOfTopLevelItem(tree->currentItem()) == builtin_count);
    CHECK(name_edit->text() == QStringLiteral("Dashed copy") && name_edit->isEnabled());
    CHECK(remove->isEnabled() && align->isVisibleTo(manager) && dashes->isVisibleTo(manager));
    CHECK(dashes->text() == QStringLiteral("2 2") && offset->isEnabled());
    auto saved = stored();
    CHECK(saved.size() == 1 && saved.front().name == QStringLiteral("Dashed copy") &&
          (saved.front().dashes == std::vector<double>{2.0, 2.0}));

    // Edit the copy: name, caps, dashes and offset, each saved at once.
    name_edit->setText(QStringLiteral("Wide dashes"));
    QMetaObject::invokeMethod(name_edit, "editingFinished");
    caps->setCurrentIndex(caps->findData(static_cast<int>(patchy::VectorStrokeCap::Round)));
    dashes->setText(QStringLiteral("4 2"));
    dashes->setModified(true);
    QMetaObject::invokeMethod(dashes, "editingFinished");
    offset->setValue(1.0);
    QApplication::processEvents();
    CHECK(tree->topLevelItem(builtin_count)->text(0) == QStringLiteral("Wide dashes"));
    CHECK(tree->topLevelItem(builtin_count)->text(1) == QStringLiteral("4 2   offset 1"));
    saved = stored();
    CHECK(saved.size() == 1);
    if (saved.size() == 1) {
      CHECK(saved.front().name == QStringLiteral("Wide dashes"));
      CHECK(saved.front().cap == patchy::VectorStrokeCap::Round);
      CHECK((saved.front().dashes == std::vector<double>{4.0, 2.0}));
      CHECK(saved.front().dash_offset == 1.0);
    }
    patchy::test::ui::save_widget_artifact("issue557_stroke_preset_manager_duplicate", *manager);

    // Text that is not a pattern reverts; an empty one makes the preset solid.
    dashes->setText(QStringLiteral("dash"));
    dashes->setModified(true);
    QMetaObject::invokeMethod(dashes, "editingFinished");
    QApplication::processEvents();
    CHECK(dashes->text() == QStringLiteral("4 2"));
    dashes->clear();
    dashes->setModified(true);
    QMetaObject::invokeMethod(dashes, "editingFinished");
    QApplication::processEvents();
    CHECK(stored().front().dashes.empty() && stored().front().dash_offset == 0.0);
    CHECK(!offset->isEnabled() && tree->topLevelItem(builtin_count)->text(1).isEmpty());

    // A saved preset duplicates too, under a free name.
    duplicate->click();
    QApplication::processEvents();
    CHECK(name_edit->text() == QStringLiteral("Wide dashes copy"));
    CHECK(stored().size() == 2);
    checked = true;
    manager->reject();
  }));
  const auto chosen = patchy::ui::request_stroke_preset_manager(nullptr, patchy::ui::stroke_dash_preset_label(
                                                                             patchy::StrokeDashPreset::Dashed));
  CHECK(checked);
  CHECK(!chosen.builtin.has_value() && !chosen.saved.has_value());
}

// GitHub #557 follow-up: the Stroke Presets manager lists the built-in dash presets first,
// locked (usable, never renamed, moved or deleted), then the saved presets, which it renames,
// reorders and deletes straight into the setting; Use returns the chosen one of either kind.
void ui_stroke_preset_manager_edits_round_trip_through_the_setting() {
  using patchy::ui::StrokeStylePreset;
  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  const StrokeStylePreset first{QStringLiteral("Fine dots"), patchy::VectorStrokeAlignment::Center,
                                patchy::VectorStrokeCap::Round, patchy::VectorStrokeJoin::Round,
                                std::vector<double>{0.0, 2.0}, 0.0};
  const StrokeStylePreset second{QStringLiteral("Outside dashes"), patchy::VectorStrokeAlignment::Outside,
                                 patchy::VectorStrokeCap::Butt, patchy::VectorStrokeJoin::Bevel,
                                 std::vector<double>{6.0, 2.0, 1.0, 2.0}, 1.5};
  StrokeStylePreset third;
  third.name = QStringLiteral("Plain");
  patchy::ui::save_stroke_style_presets({first, second, third});
  const auto names = [] {
    QStringList result;
    for (const auto& preset : patchy::ui::load_stroke_style_presets()) result << preset.name;
    return result;
  };
  const auto& builtins = patchy::stroke_dash_presets_in_menu_order();
  const int builtin_count = static_cast<int>(builtins.size());
  CHECK(patchy::ui::stroke_preset_name_is_builtin(QStringLiteral("dashed")));
  CHECK(!patchy::ui::stroke_preset_name_is_builtin(QStringLiteral("Fine dots")));
  // Answers the next message box (a refused name, the Delete question) with its default.
  const auto answer_message_box = [](QMessageBox::StandardButton button) {
    QTimer::singleShot(0, guarded([button] {
      auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      CHECK(box != nullptr);
      if (box != nullptr && box->button(button) != nullptr) box->button(button)->click();
    }));
  };

  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("strokePresetManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) return;
    auto* tree = manager->findChild<QTreeWidget*>(QStringLiteral("strokePresetManagerTree"));
    auto* name_edit = manager->findChild<QLineEdit*>(QStringLiteral("strokePresetManagerNameEdit"));
    auto* dashes = manager->findChild<QLabel*>(QStringLiteral("strokePresetManagerDashesLabel"));
    auto* align = manager->findChild<QLabel*>(QStringLiteral("strokePresetManagerAlignLabel"));
    auto* note = manager->findChild<QLabel*>(QStringLiteral("strokePresetManagerBuiltinNote"));
    auto* preview = manager->findChild<QLabel*>(QStringLiteral("strokePresetManagerPreview"));
    auto* up = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerUpButton"));
    auto* down = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerDownButton"));
    auto* remove = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerDeleteButton"));
    auto* use = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerUseButton"));
    CHECK(tree != nullptr && name_edit != nullptr && dashes != nullptr && align != nullptr && note != nullptr &&
          preview != nullptr && up != nullptr && down != nullptr && remove != nullptr && use != nullptr);
    if (tree == nullptr || name_edit == nullptr || dashes == nullptr || align == nullptr || note == nullptr ||
        preview == nullptr || up == nullptr || down == nullptr || remove == nullptr || use == nullptr) {
      manager->reject();
      return;
    }
    // The built-ins first, marked, then the saved presets.
    CHECK(tree->topLevelItemCount() == builtin_count + 3);
    for (int row = 0; row < builtin_count; ++row) {
      CHECK(tree->topLevelItem(row)->text(0) ==
            patchy::ui::stroke_dash_preset_label(builtins[static_cast<std::size_t>(row)]));
      CHECK(tree->topLevelItem(row)->text(2) == QStringLiteral("Built-in"));
    }
    CHECK(tree->topLevelItem(builtin_count)->text(0) == QStringLiteral("Fine dots"));
    CHECK(tree->topLevelItem(builtin_count)->text(1) == QStringLiteral("0 2"));
    CHECK(tree->topLevelItem(builtin_count)->text(2).isEmpty());
    CHECK(tree->topLevelItem(builtin_count + 1)->text(1) == QStringLiteral("6 2 | 1 2   offset 1.5"));
    CHECK(tree->topLevelItem(builtin_count + 2)->text(1).isEmpty());
    // The initial name preselects its row and shows its settings.
    CHECK(tree->indexOfTopLevelItem(tree->currentItem()) == builtin_count + 1);
    CHECK(name_edit->text() == QStringLiteral("Outside dashes") && name_edit->isEnabled());
    // A saved preset's settings are editors; the read-only values are for built-ins.
    auto* align_combo = manager->findChild<QComboBox*>(QStringLiteral("strokePresetManagerAlignCombo"));
    CHECK(align_combo != nullptr && align_combo->isVisibleTo(manager) && !align->isVisibleTo(manager));
    CHECK(align_combo != nullptr &&
          align_combo->currentData().toInt() == static_cast<int>(patchy::VectorStrokeAlignment::Outside));
    CHECK(dashes->text().contains(QStringLiteral("6")));
    CHECK(preview->pixmap().width() > 0);
    CHECK(note->isHidden());
    CHECK(up->isEnabled() && down->isEnabled() && remove->isEnabled() && use->isEnabled());
    // A built-in can be used, not renamed, moved or deleted.
    tree->setCurrentItem(tree->topLevelItem(1));
    QApplication::processEvents();
    CHECK(name_edit->text() == patchy::ui::stroke_dash_preset_label(builtins[1]) && !name_edit->isEnabled());
    CHECK(!up->isEnabled() && !down->isEnabled() && !remove->isEnabled() && use->isEnabled());
    CHECK(!note->isHidden());
    CHECK(align->text() == QStringLiteral("Unchanged") && align->isVisibleTo(manager));
    CHECK(align_combo != nullptr && !align_combo->isVisibleTo(manager));
    save_widget_artifact("ui_stroke_preset_manager_builtin", *manager);
    // Rename; a built-in's name is refused.
    tree->setCurrentItem(tree->topLevelItem(builtin_count + 1));
    QApplication::processEvents();
    answer_message_box(QMessageBox::Ok);
    name_edit->setText(QStringLiteral("Dashed"));
    QMetaObject::invokeMethod(name_edit, "editingFinished");
    QApplication::processEvents();
    CHECK(names() == (QStringList{QStringLiteral("Fine dots"), QStringLiteral("Outside dashes"), QStringLiteral("Plain")}));
    CHECK(name_edit->text() == QStringLiteral("Outside dashes"));
    name_edit->setText(QStringLiteral("Wide dashes"));
    QMetaObject::invokeMethod(name_edit, "editingFinished");
    QApplication::processEvents();
    CHECK(names() == (QStringList{QStringLiteral("Fine dots"), QStringLiteral("Wide dashes"), QStringLiteral("Plain")}));
    // Reorder; the first saved preset cannot move above the built-ins.
    up->click();
    QApplication::processEvents();
    CHECK(names() == (QStringList{QStringLiteral("Wide dashes"), QStringLiteral("Fine dots"), QStringLiteral("Plain")}));
    CHECK(tree->indexOfTopLevelItem(tree->currentItem()) == builtin_count);
    CHECK(!up->isEnabled() && down->isEnabled());
    save_widget_artifact("ui_stroke_preset_manager_dialog", *manager);
    // Delete Plain after the confirmation.
    tree->setCurrentItem(tree->topLevelItem(builtin_count + 2));
    QApplication::processEvents();
    CHECK(!down->isEnabled());
    answer_message_box(QMessageBox::Yes);
    remove->click();
    QApplication::processEvents();
    CHECK(names() == (QStringList{QStringLiteral("Wide dashes"), QStringLiteral("Fine dots")}));
    CHECK(tree->topLevelItemCount() == builtin_count + 2);
    // Use returns the chosen preset.
    tree->setCurrentItem(tree->topLevelItem(builtin_count));
    QApplication::processEvents();
    use->click();
  }));
  const auto chosen = patchy::ui::request_stroke_preset_manager(nullptr, QStringLiteral("Outside dashes"));
  CHECK(!chosen.builtin.has_value() && chosen.saved.has_value());
  if (chosen.saved.has_value()) {
    CHECK(chosen.saved->name == QStringLiteral("Wide dashes"));
    CHECK(chosen.saved->alignment == patchy::VectorStrokeAlignment::Outside);
    CHECK(chosen.saved->join == patchy::VectorStrokeJoin::Bevel);
    CHECK(chosen.saved->dashes == second.dashes);
    CHECK(chosen.saved->dash_offset == 1.5);
  }
  // The renamed preset kept its settings in the setting.
  const auto stored = patchy::ui::load_stroke_style_presets();
  CHECK(stored.size() == 2 && stored.front().dashes == second.dashes && stored.front().dash_offset == 1.5 &&
        stored.back().cap == patchy::VectorStrokeCap::Round);

  // Use on a built-in returns the built-in.
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("strokePresetManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) return;
    auto* tree = manager->findChild<QTreeWidget*>(QStringLiteral("strokePresetManagerTree"));
    auto* use = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerUseButton"));
    if (tree == nullptr || use == nullptr) {
      manager->reject();
      return;
    }
    // A built-in's name preselects it.
    CHECK(tree->indexOfTopLevelItem(tree->currentItem()) == 4);
    use->click();
  }));
  const auto builtin_choice =
      patchy::ui::request_stroke_preset_manager(nullptr, patchy::ui::stroke_dash_preset_label(builtins[4]));
  CHECK(builtin_choice.builtin == builtins[4] && !builtin_choice.saved.has_value());
}

// GitHub #557 follow-up: the shape options bar's dash combo is the one stroke list: the
// built-ins, the saved stroke presets, Custom and Manage Presets.... A built-in applies as
// before; a saved preset sets Align, Caps, Corners, dashes and offset on the selected shape
// in one undo step and for the next shape; Manage Presets... opens the manager, keeps the
// combo on its entry, and the manager's edits show in the list. The old preset button is gone.
void ui_options_bar_dash_combo_lists_saved_stroke_presets() {
  using patchy::StrokeDashPreset;
  using patchy::ui::MainWindowTestAccess;
  using patchy::ui::StrokeStylePreset;
  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  SettingsValueRestorer saved_style{QStringLiteral("tools/vectorStrokeStyle")};
  patchy::ui::app_settings().remove(QStringLiteral("tools/vectorStrokeStyle"));
  const StrokeStylePreset dots{QStringLiteral("Center dots"), patchy::VectorStrokeAlignment::Center,
                               patchy::VectorStrokeCap::Round, patchy::VectorStrokeJoin::Round,
                               std::vector<double>{0.0, 2.0}, 0.5};
  const StrokeStylePreset dashes{QStringLiteral("Outside dashes"), patchy::VectorStrokeAlignment::Outside,
                                 patchy::VectorStrokeCap::Butt, patchy::VectorStrokeJoin::Bevel,
                                 std::vector<double>{6.0, 2.0, 1.0, 2.0}, 1.5};
  patchy::ui::save_stroke_style_presets({dots, dashes});
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeDashCombo"));
  CHECK(radius_spin != nullptr && stroke_width != nullptr && combo != nullptr);
  if (radius_spin == nullptr || stroke_width == nullptr || combo == nullptr) return;
  CHECK(window.findChild<QWidget*>(QStringLiteral("vectorStrokePresetButton")) == nullptr);
  radius_spin->setValue(0);
  stroke_width->setValue(6.0);
  QApplication::processEvents();
  // The built-ins, a separator, the saved presets, Custom, a separator, Manage Presets....
  const auto& builtins = patchy::stroke_dash_presets_in_menu_order();
  const int saved_row = static_cast<int>(builtins.size()) + 1;
  CHECK(combo->count() == saved_row + 5);
  CHECK(!combo->itemData(saved_row - 1).isValid());
  CHECK(combo->itemText(saved_row) == QStringLiteral("Center dots"));
  CHECK(combo->itemText(saved_row + 1) == QStringLiteral("Outside dashes"));
  CHECK(combo->itemData(saved_row + 2).toInt() == -1 /* Custom */);
  CHECK(combo->itemText(saved_row + 4) == QStringLiteral("Manage Presets..."));
  CHECK(combo->currentData().toInt() == static_cast<int>(StrokeDashPreset::Solid));

  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto first = document.active_layer_id();
  CHECK(first.has_value());
  if (!first.has_value()) return;
  QApplication::processEvents();
  const auto stroke_of = [&](patchy::LayerId id) {
    const auto* layer = std::as_const(document).find_layer(id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    return layer != nullptr && layer->vector_shape() != nullptr ? layer->vector_shape()->stroke
                                                                : patchy::VectorStroke{};
  };
  CHECK(stroke_of(*first).alignment == patchy::VectorStrokeAlignment::Inside);

  // A built-in, as before: Dotted sets Round caps and corners.
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  combo->setCurrentIndex(combo->findData(static_cast<int>(StrokeDashPreset::Dotted)));
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(stroke_of(*first).cap == patchy::VectorStrokeCap::Round);
  CHECK(stroke_of(*first).alignment == patchy::VectorStrokeAlignment::Inside);

  // A saved preset: every line setting, one undo step, width kept.
  combo->setCurrentIndex(saved_row + 1);
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  auto stroke = stroke_of(*first);
  CHECK(stroke.alignment == patchy::VectorStrokeAlignment::Outside);
  CHECK(stroke.cap == patchy::VectorStrokeCap::Butt);
  CHECK(stroke.join == patchy::VectorStrokeJoin::Bevel);
  CHECK(stroke.dashes == dashes.dashes);
  CHECK(stroke.dash_offset == 1.5);
  CHECK(stroke.width == 6.0);
  CHECK(combo->currentText() == QStringLiteral("Outside dashes"));
  // Undo puts the Dotted stroke back, and the combo follows.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(stroke_of(*first).alignment == patchy::VectorStrokeAlignment::Inside);
  CHECK(combo->currentData().toInt() == static_cast<int>(StrokeDashPreset::Dotted));
  combo->setCurrentIndex(saved_row + 1);
  QApplication::processEvents();
  CHECK(combo->currentText() == QStringLiteral("Outside dashes"));
  save_widget_artifact("issue_557_options_bar_dash_combo_saved",
                       *window.findChild<QToolBar*>(QStringLiteral("Options")));
  // The open list under the bar, for the issue thread (test-artifacts/issue_557_dash_combo_list.png).
  combo->showPopup();
  QApplication::processEvents();
  if (auto* popup = combo->view() != nullptr ? combo->view()->window() : nullptr; popup != nullptr) {
    const auto popup_shot = popup->grab();
    const auto combo_rect = QRect(combo->mapTo(&window, QPoint(0, 0)), combo->size());
    const auto bar_rect = QRect(0, combo_rect.top() - 6, combo_rect.right() + 60, combo_rect.height() + 12)
                              .intersected(window.rect());
    QPixmap shot(std::max(bar_rect.width(), combo_rect.left() + popup_shot.width() + 12),
                 bar_rect.height() + popup_shot.height() + 6);
    shot.fill(window.palette().window().color());
    QPainter painter(&shot);
    painter.drawPixmap(0, 0, window.grab(bar_rect));
    painter.drawPixmap(combo_rect.left(), bar_rect.height(), popup_shot);
    painter.end();
    ensure_artifact_dir();
    shot.save(QStringLiteral("test-artifacts/issue_557_dash_combo_list.png"));
  }
  combo->hidePopup();
  QApplication::processEvents();

  // The next shape takes the pick, and the pick is saved with the tool settings.
  shape_drag(*canvas, QPoint(100, 260), QPoint(300, 380));
  const auto second = document.active_layer_id();
  CHECK(second.has_value() && *second != *first);
  if (second.has_value()) {
    CHECK(patchy::ui::stroke_matches_style_preset(stroke_of(*second), dashes));
  }
  QApplication::processEvents();
  MainWindowTestAccess::save_tool_settings(window);
  CHECK(patchy::ui::app_settings().contains(QStringLiteral("tools/vectorStrokeStyle")));

  // Manage Presets... returns the combo to its entry and opens the manager; Use there applies
  // to the selected shape, and a rename made there shows in the list.
  combo->setCurrentIndex(combo->findData(-2 /* Manage Presets... */));
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("strokePresetManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) return;
    CHECK(combo->currentText() == QStringLiteral("Outside dashes"));
    auto* tree = manager->findChild<QTreeWidget*>(QStringLiteral("strokePresetManagerTree"));
    auto* name_edit = manager->findChild<QLineEdit*>(QStringLiteral("strokePresetManagerNameEdit"));
    auto* use = manager->findChild<QPushButton*>(QStringLiteral("strokePresetManagerUseButton"));
    CHECK(tree != nullptr && name_edit != nullptr && use != nullptr);
    if (tree == nullptr || name_edit == nullptr || use == nullptr) {
      manager->reject();
      return;
    }
    // It opens on the preset the shape uses.
    CHECK(name_edit->text() == QStringLiteral("Outside dashes"));
    tree->setCurrentItem(tree->topLevelItem(static_cast<int>(builtins.size())));
    QApplication::processEvents();
    name_edit->setText(QStringLiteral("Round dots"));
    QMetaObject::invokeMethod(name_edit, "editingFinished");
    QApplication::processEvents();
    use->click();
  }));
  process_events_for(50);
  QApplication::processEvents();
  if (second.has_value()) {
    stroke = stroke_of(*second);
    CHECK(stroke.alignment == patchy::VectorStrokeAlignment::Center);
    CHECK(stroke.cap == patchy::VectorStrokeCap::Round);
    CHECK(stroke.dashes == dots.dashes);
    CHECK(stroke.dash_offset == 0.5);
  }
  CHECK(combo->itemText(saved_row) == QStringLiteral("Round dots"));
  CHECK(combo->currentText() == QStringLiteral("Round dots"));
  // The first shape still shows its own entry when selected.
  MainWindowTestAccess::select_layers(window, {*first}, *first);
  QApplication::processEvents();
  CHECK(combo->currentText() == QStringLiteral("Outside dashes"));
}

// Issues 327 and 329: the px fields (UnitSpinBox, a QDoubleSpinBox) drew the
// platform style's dark frame because the application sheet gave its field
// border to QSpinBox only, and the stroke Width field lost its top and bottom
// edge once it went from disabled to enabled. Every field in the dialog draws the sheet's
// field border, in both schemes, disabled and enabled.
void ui_shape_appearance_unit_fields_share_spin_box_border() {
  VectorSettingsGuard settings_guard;
  ColorSchemeRestorer restore_scheme;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));

  // The middle of each edge: corners are left to the style.
  const auto edge_colors = [](QWidget& field) {
    const auto shot = field.grab().toImage();
    const int w = shot.width();
    const int h = shot.height();
    return std::array<QColor, 4>{shot.pixelColor(w / 2, 0), shot.pixelColor(w / 2, h - 1),
                                 shot.pixelColor(0, h / 2), shot.pixelColor(w - 1, h / 2)};
  };
  const auto same_color = [](const QColor& a, const QColor& b) {
    return std::abs(a.red() - b.red()) <= 2 && std::abs(a.green() - b.green()) <= 2 &&
           std::abs(a.blue() - b.blue()) <= 2;
  };
  // Reports every mismatch instead of stopping at the first, and after the
  // captures, so a failing run still leaves the pictures.
  bool borders_match = true;
  const auto check_border = [&](const std::string& label, QWidget& unit_field, QWidget& plain_field,
                                const QColor& expected) {
    const auto unit_edges = edge_colors(unit_field);
    const auto plain_edges = edge_colors(plain_field);
    static constexpr std::array<const char*, 4> kEdges{"top", "bottom", "left", "right"};
    for (std::size_t edge = 0; edge < kEdges.size(); ++edge) {
      const bool unit_ok = same_color(unit_edges[edge], expected);
      const bool plain_ok = same_color(plain_edges[edge], expected);
      if (!unit_ok || !plain_ok) {
        fprintf(stderr, "  %s %s edge: unit field %s, plain field %s, want %s\n", label.c_str(), kEdges[edge],
                qPrintable(unit_edges[edge].name()), qPrintable(plain_edges[edge].name()),
                qPrintable(expected.name()));
        borders_match = false;
      }
    }
  };

  for (const auto preference : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(preference);
    const std::string scheme = preference == patchy::ui::ColorSchemePreference::Light ? "light" : "dark";
    bool sampled = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
      auto* stroke_opacity = dialog->findChild<QSpinBox*>(QStringLiteral("shapeStrokeOpacitySpin"));
      auto* feather = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeFeatherSpin"));
      auto* density = dialog->findChild<QSpinBox*>(QStringLiteral("shapeDensitySpin"));
      CHECK(stroke_width != nullptr && stroke_opacity != nullptr);
      CHECK(feather != nullptr && density != nullptr);
      if (stroke_width == nullptr || stroke_opacity == nullptr || feather == nullptr || density == nullptr) {
        dialog->reject();
        return;
      }
      const auto& palette = patchy::ui::theme();
      // The stroke rows no longer grey out (width 0 is the off switch, #311),
      // but the enabled-after-disabled path is the #329 one, so drive it directly.
      stroke_width->setValue(3.0);
      stroke_width->setEnabled(false);
      stroke_opacity->setEnabled(false);
      QApplication::processEvents();
      check_border(scheme + " stroke (disabled)", *stroke_width, *stroke_opacity, palette.field_border_disabled);
      stroke_width->setEnabled(true);
      stroke_opacity->setEnabled(true);
      QApplication::processEvents();
      if (auto* page = dialog->findChild<QWidget*>(QStringLiteral("shapeAppearancePage")); page != nullptr) {
        capture_widget_artifact("shape_appearance_fields_" + scheme, *page);
      }
      check_border(scheme + " stroke (enabled)", *stroke_width, *stroke_opacity, palette.field_border);
      check_border(scheme + " feather", *feather, *density, palette.field_border);
      sampled = true;
      dialog->reject();
    }));
    patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
    QApplication::processEvents();
    CHECK(sampled);
  }
  CHECK(borders_match);
}

void ui_new_solid_fill_layer_uses_selection_mask() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_primary_color(QColor(200, 40, 40));
  canvas->set_tool(patchy::ui::CanvasTool::Marquee);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(300, 220)));
  QApplication::processEvents();
  const auto selection_rect = canvas->selected_document_rect();
  CHECK(selection_rect.has_value());

  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
    CHECK(dialog != nullptr);
    dialog->accept();
  }));
  auto* action = window.findChild<QAction*>(QStringLiteral("layerNewSolidColorFillAction"));
  CHECK(action != nullptr);
  action->trigger();
  QApplication::processEvents();

  CHECK(document.layers().size() == initial_layers + 1);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Color Fill 1");
  CHECK(patchy::layer_is_vector_shape(*layer));
  CHECK(layer->vector_shape()->path.empty());
  CHECK(layer->vector_shape()->fill.color == (patchy::RgbColor{200, 40, 40}));
  CHECK(layer->mask().has_value());
  CHECK(layer->mask()->bounds.x == selection_rect->x());
  CHECK(layer->mask()->bounds.width == selection_rect->width());
  CHECK(layer->mask()->default_color == 0);
  // Inside the selection the fill shows; outside the mask hides it.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), QColor(200, 40, 40), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(50, 50)), Qt::white, 8));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == initial_layers);
}

// GitHub #583: a Color, Gradient or Pattern fill layer has no path to stroke. With one
// selected, the options bar's stroke width and color set up the next shape and leave the
// fill layer alone (no edit, no undo step); a shape layer still takes them.
void ui_options_bar_stroke_skips_fill_layers() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_primary_color(QColor(40, 90, 200));
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
    CHECK(dialog != nullptr);
    if (dialog != nullptr) dialog->accept();
  }));
  require_action(window, "layerNewSolidColorFillAction")->trigger();
  QApplication::processEvents();
  const auto fill_id = document.active_layer_id();
  CHECK(fill_id.has_value());
  if (!fill_id) return;
  const auto fill_before = *std::as_const(document).find_layer(*fill_id)->vector_shape();
  CHECK(fill_before.path.empty());

  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* stroke_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorStrokeSwatchButton"));
  CHECK(stroke_width != nullptr && stroke_swatch != nullptr);
  if (stroke_width == nullptr || stroke_swatch == nullptr) return;
  // No stroke yet (Fill only): the whole Stroke group is off the Rectangle bar (GitHub issue
  // 716); a width, set here as the Both button would, brings it back.
  CHECK(!stroke_width->isVisible() && !stroke_swatch->isVisible());
  const auto base_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  const auto pick_stroke_color = [&](QColor color) {
    QTimer::singleShot(0, guarded([&, color] {
      auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) return;
      auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
      CHECK(picker != nullptr);
      if (picker != nullptr) picker->setCurrentColor(color);
      QApplication::processEvents();
      dialog->accept();
    }));
    patchy::ui::MainWindowTestAccess::pick_vector_solid_color(window, true);
    QApplication::processEvents();
  };
  const auto fill_layer_unchanged = [&] {
    const auto* layer = std::as_const(document).find_layer(*fill_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    if (layer == nullptr || layer->vector_shape() == nullptr) return;
    const auto& stroke = layer->vector_shape()->stroke;
    CHECK(stroke.enabled == fill_before.stroke.enabled);
    CHECK(stroke.width == fill_before.stroke.width);
    CHECK(stroke.content.kind == fill_before.stroke.content.kind);
    CHECK(stroke.content.color == fill_before.stroke.content.color);
    CHECK(layer->vector_shape()->fill.color == fill_before.fill.color);
    CHECK(!patchy::layer_vector_block_dirty(*layer));
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == base_depth);
  };

  stroke_width->setValue(6.0);
  Q_EMIT stroke_width->editingFinished();  // commits the debounced edit now
  QApplication::processEvents();
  CHECK(stroke_width->isVisible() && stroke_swatch->isVisible());
  pick_stroke_color(QColor(10, 200, 30));
  fill_layer_unchanged();
  // The controls keep the new values (the fill layer's own stroke does not sync back) ...
  CHECK(std::abs(stroke_width->value() - 6.0) < 1e-9);
  const auto next = patchy::ui::MainWindowTestAccess::current_shape_appearance(window);
  CHECK(next.stroke.enabled);
  CHECK(std::abs(next.stroke.width - 6.0) < 1e-9);
  CHECK(next.stroke.content.color == (patchy::RgbColor{10, 200, 30}));
  // ... also after the fill layer is selected again.
  patchy::ui::MainWindowTestAccess::select_layers(window, {*fill_id}, *fill_id);
  QApplication::processEvents();
  CHECK(std::abs(stroke_width->value() - 6.0) < 1e-9);
  fill_layer_unchanged();

  // The next shape gets that stroke.
  shape_drag(*canvas, QPoint(120, 120), QPoint(300, 240));
  const auto shape_id = document.active_layer_id();
  CHECK(shape_id.has_value() && *shape_id != *fill_id);
  if (!shape_id || *shape_id == *fill_id) return;
  {
    const auto* shape = std::as_const(document).find_layer(*shape_id);
    CHECK(shape != nullptr && shape->vector_shape() != nullptr);
    CHECK(shape->vector_shape()->stroke.enabled);
    CHECK(std::abs(shape->vector_shape()->stroke.width - 6.0) < 1e-9);
    CHECK(shape->vector_shape()->stroke.content.color == (patchy::RgbColor{10, 200, 30}));
  }

  // A shape layer with a path still takes stroke edits, one undo step each.
  const auto shape_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  stroke_width->setValue(9.0);
  Q_EMIT stroke_width->editingFinished();
  QApplication::processEvents();
  pick_stroke_color(QColor(200, 20, 120));
  {
    const auto* shape = std::as_const(document).find_layer(*shape_id);
    CHECK(std::abs(shape->vector_shape()->stroke.width - 9.0) < 1e-9);
    CHECK(shape->vector_shape()->stroke.content.color == (patchy::RgbColor{200, 20, 120}));
  }
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == shape_depth + 2);

  // With both selected, the stroke edit reaches the shape only.
  patchy::ui::MainWindowTestAccess::select_layers(window, {*fill_id, *shape_id}, *fill_id);
  QApplication::processEvents();
  stroke_width->setValue(4.0);
  Q_EMIT stroke_width->editingFinished();
  QApplication::processEvents();
  CHECK(std::abs(std::as_const(document).find_layer(*shape_id)->vector_shape()->stroke.width - 4.0) < 1e-9);
  const auto* fill_layer = std::as_const(document).find_layer(*fill_id);
  CHECK(fill_layer->vector_shape()->stroke.enabled == fill_before.stroke.enabled);
  CHECK(fill_layer->vector_shape()->stroke.width == fill_before.stroke.width);
}


void ui_shape_geometry_edits_live_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(120, 140), QPoint(320, 260));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());

  // Edit the live rect's bounds and one corner radius through the dialog.
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    auto* x_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryXSpin"));
    auto* y_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryYSpin"));
    auto* width_spin =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryWidthSpin"));
    auto* height_spin =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryHeightSpin"));
    auto* radius_tl =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryRadiusTopLeftSpin"));
    CHECK(x_spin != nullptr && y_spin != nullptr && width_spin != nullptr &&
          height_spin != nullptr && radius_tl != nullptr);
    CHECK(std::abs(x_spin->value() - 120.0) < 0.6);
    CHECK(std::abs(width_spin->value() - 200.0) < 0.6);
    x_spin->setValue(100.0);
    y_spin->setValue(100.0);
    width_spin->setValue(400.0);
    height_spin->setValue(200.0);
    radius_tl->setValue(30.0);
    QApplication::processEvents();
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();

  const auto* layer = std::as_const(document).find_layer(*layer_id);
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  // The shape stays LIVE with the edited parameters.
  CHECK(content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::RoundedRectangle);
  CHECK(std::abs(content->origination[0].left - 100.0) < 1e-6);
  CHECK(std::abs(content->origination[0].right - 500.0) < 1e-6);
  CHECK(std::abs(content->origination[0].bottom - 300.0) < 1e-6);
  CHECK(std::abs(content->origination[0].corner_radii[0] - 30.0) < 1e-6);
  // The raster followed: inside is the black fill, the rounded top-left
  // corner is cut, and the old area outside the new bounds stays white. The
  // Rectangle tool's resize handle sits on that corner (GitHub issue 690), so
  // the overlays are hidden for the read.
  canvas->set_extras_visible(false);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(300, 200)), Qt::black, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(103, 103)), Qt::white, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(95, 95)), Qt::white, 8));
  canvas->set_extras_visible(true);

  // Undo restores the original drag geometry in one step.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  const auto* restored = std::as_const(document).find_layer(*layer_id);
  CHECK(restored != nullptr);
  CHECK(std::abs(restored->vector_shape()->origination[0].left - 120.0) < 1e-6);
}

void ui_shape_mode_drag_previews_fill_appearance() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);  // Shape mode default
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);

  // Mid-drag the preview shows the ACTUAL fill (default black, full
  // opacity), not the translucent raster-paint preview.
  send_mouse(*canvas, QEvent::MouseButtonPress,
             canvas->widget_position_for_document_point(QPoint(150, 150)), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove,
             canvas->widget_position_for_document_point(QPoint(400, 300)), Qt::NoButton,
             Qt::LeftButton);
  const auto center = canvas_pixel(*canvas, QPoint(275, 225));
  CHECK(color_close(center, Qt::black, 30));
  send_mouse(*canvas, QEvent::MouseButtonRelease,
             canvas->widget_position_for_document_point(QPoint(400, 300)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
}

// GitHub issue 125: the live preview once drew the stroke as a centered band
// with Qt's default bevel join, so a wide stroke jumped inward and its corners
// changed shape on release. The preview now follows the committed inside
// alignment: stroke pixels sit inside the dragged rectangle, none outside it,
// and the corner is filled to the tip.
void ui_shape_mode_drag_previews_stroke_inside_the_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);  // Shape mode default
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  CHECK(radius_spin != nullptr && stroke_width != nullptr);
  if (radius_spin == nullptr || stroke_width == nullptr) {
    return;
  }
  radius_spin->setValue(0);
  stroke_width->setValue(16);
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill = patchy::VectorFill{};
  fill.color = patchy::RgbColor{255, 255, 255};
  auto& stroke = patchy::ui::MainWindowTestAccess::current_vector_stroke_paint(window);
  stroke = patchy::VectorFill{};
  stroke.color = patchy::RgbColor{220, 30, 30};
  QApplication::processEvents();

  const QPoint from(300, 250);
  const QPoint to(600, 450);
  send_mouse(*canvas, QEvent::MouseButtonPress, canvas->widget_position_for_document_point(from),
             Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(to),
             Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  const QColor stroke_color(220, 30, 30);
  // Inside the left edge: stroke. Outside it: the untouched white canvas.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(305, 350)), stroke_color, 30));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(295, 350)), Qt::white, 30));
  // The corner is filled right to the tip (a centered bevel left it hollow).
  CHECK(color_close(canvas_pixel(*canvas, QPoint(303, 253)), stroke_color, 30));
  // Past the stroke depth the fill shows.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(330, 350)), Qt::white, 30));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(450, 350)), Qt::white, 30));
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(to),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  // The committed shape agrees with the preview at the same points. Its resize handle
  // now sits on the corner (GitHub issue 690), so the overlays are hidden for the read.
  canvas->set_extras_visible(false);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(305, 350)), stroke_color, 30));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(295, 350)), Qt::white, 30));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(303, 253)), stroke_color, 30));
}

// Seth, October 25, 2026: a Path-mode drag previewed the Pixels-mode raster
// shape (the foreground color stroked at the brush size, so a big brush drew
// a thick filled band with a hole). It now previews the path outline the
// release commits, with the options-bar radius, whatever the brush size and
// shape stroke are; the committed outline matches it.
void ui_path_mode_drag_previews_path_outline_only() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  CHECK(mode_combo != nullptr && radius_spin != nullptr && stroke_width != nullptr);
  if (mode_combo == nullptr || radius_spin == nullptr || stroke_width == nullptr) {
    return;
  }
  // Settings that must not leak into a path preview: a big brush, a dark
  // foreground, Fill off, a thick shape stroke.
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Rectangle);
  stroke_width->setValue(40);
  mode_combo->setCurrentIndex(1);  // Path
  radius_spin->setValue(30);
  canvas->set_brush_size(150);
  canvas->set_fill_shapes(false);
  canvas->set_primary_color(QColor(140, 30, 30));
  QApplication::processEvents();

  const auto is_white = [](QColor color) { return color_close(color, Qt::white, 12); };
  const auto is_accent = [](QColor color) {
    return color.blue() > color.red() + 60 && color.blue() > color.green() + 20;
  };
  const auto widget_rect_for = [&](QRect document_rect) {
    return QRect(canvas->widget_position_for_document_point(document_rect.topLeft()),
                 canvas->widget_position_for_document_point(document_rect.bottomRight()));
  };

  const QPoint from(150, 150);
  const QPoint to(400, 300);
  send_mouse(*canvas, QEvent::MouseButtonPress, canvas->widget_position_for_document_point(from),
             Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(to),
             Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  save_widget_artifact("ui_path_mode_drag_preview_rectangle", window);
  const auto preview = canvas->grab().toImage();
  // Inside, near the edges and outside: the untouched white canvas.
  CHECK(is_white(canvas_pixel(*canvas, QPoint(275, 225))));
  CHECK(is_white(canvas_pixel(*canvas, QPoint(160, 225))));
  CHECK(is_white(canvas_pixel(*canvas, QPoint(140, 225))));
  CHECK(is_white(canvas_pixel(*canvas, QPoint(275, 162))));
  // The edge is the thin path accent.
  CHECK(is_accent(canvas_pixel(*canvas, QPoint(150, 225))));
  CHECK(is_accent(canvas_pixel(*canvas, QPoint(275, 150))));
  // The 30 px radius cuts the corner: the edges start 30 px in.
  CHECK(is_white(canvas_pixel(*canvas, QPoint(156, 150))));
  CHECK(is_white(canvas_pixel(*canvas, QPoint(150, 156))));
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(to),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  save_widget_artifact("ui_path_mode_drag_committed_rectangle", window);
  // The drawn component is picked and carries the shape tools' box (GitHub issue 716); the
  // outline comparison below is of the path alone.
  CHECK(canvas->shape_resize_box_rect().has_value());
  canvas->clear_path_anchor_selection();
  QApplication::processEvents();
  CHECK(!canvas->shape_resize_box_rect().has_value());

  // The committed work path's outline lands where the preview drew it. The
  // top half only: the drag size readout sits over the bottom edge.
  const auto committed = canvas->grab().toImage();
  const auto compare = widget_rect_for(QRect(QPoint(140, 140), QPoint(410, 225)));
  int preview_accent = 0;
  int mismatched = 0;
  for (int y = compare.top(); y <= compare.bottom(); ++y) {
    for (int x = compare.left(); x <= compare.right(); ++x) {
      const bool before = is_accent(preview.pixelColor(x, y));
      preview_accent += before ? 1 : 0;
      mismatched += before != is_accent(committed.pixelColor(x, y)) ? 1 : 0;
    }
  }
  CHECK(preview_accent > 300);
  CHECK(mismatched <= 12);

  // Ellipse and Line in Path mode: outlines too, never the brush-size paint.
  require_action(window, "toolEllipseAction")->trigger();
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonPress,
             canvas->widget_position_for_document_point(QPoint(150, 350)), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove,
             canvas->widget_position_for_document_point(QPoint(400, 500)), Qt::NoButton,
             Qt::LeftButton);
  QApplication::processEvents();
  CHECK(is_white(canvas_pixel(*canvas, QPoint(275, 425))));
  CHECK(is_white(canvas_pixel(*canvas, QPoint(162, 425))));
  CHECK(is_accent(canvas_pixel(*canvas, QPoint(150, 425))));
  send_mouse(*canvas, QEvent::MouseButtonRelease,
             canvas->widget_position_for_document_point(QPoint(400, 500)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();

  require_action(window, "toolLineAction")->trigger();
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonPress,
             canvas->widget_position_for_document_point(QPoint(450, 150)), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove,
             canvas->widget_position_for_document_point(QPoint(450, 400)), Qt::NoButton,
             Qt::LeftButton);
  QApplication::processEvents();
  CHECK(is_white(canvas_pixel(*canvas, QPoint(465, 275))));
  CHECK(is_white(canvas_pixel(*canvas, QPoint(435, 275))));
  send_mouse(*canvas, QEvent::MouseButtonRelease,
             canvas->widget_position_for_document_point(QPoint(450, 400)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
}

void ui_paths_panel_clipping_path_toggle() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Two saved paths.
  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  window.findChild<QAction*>(QStringLiteral("pathNewAction"))->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(100, 100), QPoint(200, 200));
  window.findChild<QAction*>(QStringLiteral("pathNewAction"))->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(300, 100), QPoint(400, 200));

  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  auto* clipping = window.findChild<QAction*>(QStringLiteral("pathClippingAction"));
  CHECK(paths_list != nullptr && clipping != nullptr);
  CHECK(paths_list->count() == 2);

  paths_list->setCurrentRow(0);
  QApplication::processEvents();
  CHECK(clipping->isEnabled());
  CHECK(!clipping->isChecked());
  clipping->trigger();
  QApplication::processEvents();
  CHECK(document.paths()[0].is_clipping_path());
  CHECK(paths_list->item(0)->font().underline());
  CHECK(!paths_list->item(1)->font().underline());

  // Exclusivity: designating the second path clears the first.
  paths_list->setCurrentRow(1);
  QApplication::processEvents();
  CHECK(!clipping->isChecked());
  clipping->trigger();
  QApplication::processEvents();
  CHECK(!document.paths()[0].is_clipping_path());
  CHECK(document.paths()[1].is_clipping_path());
  CHECK(clipping->isChecked());

  // Toggling again clears it entirely.
  clipping->trigger();
  QApplication::processEvents();
  CHECK(!document.paths()[1].is_clipping_path());
  CHECK(!paths_list->item(1)->font().underline());
}

void ui_path_edits_refresh_panel_thumbnails() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));

  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  CHECK(paths_list->count() == 1);
  const auto before = paths_list->item(0)->icon().pixmap(QSize(42, 30)).toImage();

  // A Direct Select anchor drag mutates the path canvas-side; the panel row
  // thumbnail must follow without any other UI action.
  canvas->set_tool(patchy::ui::CanvasTool::DirectSelect);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(40, 60)));
  QApplication::processEvents();
  CHECK(paths_list->count() == 1);
  const auto after = paths_list->item(0)->icon().pixmap(QSize(42, 30)).toImage();
  CHECK(before != after);
}

void ui_shape_pattern_dropdowns_show_embedded_thumbnails() {
  QTemporaryDir library_dir;
  CHECK(library_dir.isValid());
  patchy::ui::PatternLibrary library(library_dir.path());
  const std::array<QString, 3> ids{QStringLiteral("embedded-only"),
                                 QStringLiteral("shared-pattern-id"),
                                 QStringLiteral("library-only")};
  const std::array<QColor, 3> colors{QColor(220, 40, 60), QColor(30, 180, 70),
                                   QColor(40, 80, 220)};
  const auto tile = [](QColor color) {
    return solid_pixels(8, 8, patchy::PixelFormat::rgba8(), color);
  };
  patchy::PatternStore patterns;
  patterns.adopt({ids[0].toStdString(), "Embedded pattern", tile(colors[0])});
  patterns.adopt({ids[1].toStdString(), "Document version", tile(colors[1])});
  CHECK(!library.add_pattern(QStringLiteral("Library version"), tile(QColor(200, 90, 210)),
                             {}, ids[1]).isEmpty());
  CHECK(!library.add_pattern(QStringLiteral("Library only"), tile(colors[2]), {}, ids[2]).isEmpty());

  patchy::ui::ShapeAppearanceSettings initial;
  initial.fill.kind = patchy::VectorFillKind::Pattern;
  initial.fill.pattern_id = ids[0].toStdString();
  initial.fill.pattern_name = "Embedded pattern";
  initial.stroke.enabled = true;
  initial.stroke.width = 4;
  initial.stroke.content.kind = patchy::VectorFillKind::Pattern;
  initial.stroke.content.pattern_id = ids[1].toStdString();
  initial.stroke.content.pattern_name = "Document version";
  QTimer::singleShot(0, [&] {
    try {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      const std::array<QString, 2> combo_names{QStringLiteral("shapeFillPatternCombo"),
                                             QStringLiteral("shapeStrokePatternCombo")};
      for (std::size_t paint = 0; paint < combo_names.size(); ++paint) {
        auto* combo = dialog->findChild<QComboBox*>(combo_names[paint]);
        CHECK(combo != nullptr);
        CHECK(combo->currentData().toString() == ids[paint]);
        // A shared id appears once, with the document's pixels, even when
        // the library has a different tile under that same id.
        CHECK(combo->count() == 3);
        for (std::size_t pattern = 0; pattern < ids.size(); ++pattern) {
          const auto index = combo->findData(ids[pattern]);
          CHECK(index >= 0);
          const auto icon = combo->itemIcon(index);
          CHECK(!icon.isNull());
          const auto preview = icon.pixmap(combo->iconSize()).toImage();
          CHECK(!preview.isNull());
          CHECK(color_close(preview.pixelColor(preview.width() / 2, preview.height() / 2),
                            colors[pattern], 1));
        }
        combo->showPopup();
        QApplication::processEvents();
        save_widget_artifact(paint == 0 ? "ui_shape_fill_pattern_thumbnails"
                                       : "ui_shape_stroke_pattern_thumbnails",
                             *combo->view()->window());
        combo->hidePopup();
      }
      dialog->accept();
    } catch (...) {
      patchy::ui::unwind_non_modal_dialog_loop(std::current_exception());
    }
  });
  const auto edited = patchy::ui::request_shape_appearance_settings(
      nullptr, {}, initial, {}, nullptr, &library, &patterns, {}, {});
  CHECK(edited.has_value());
  CHECK(edited->fill == initial.fill);
  CHECK(edited->stroke == initial.stroke);
}

// The whole available screen with the dialog and the open list where they sit, so the
// shot shows whether the list fits.
void save_screen_popup_artifact(const std::string& name, QWidget& window, QWidget& popup) {
  ensure_artifact_dir();
  ensure_capture_themed(window);
  ensure_capture_themed(popup);
  const auto screen_area = window.screen()->availableGeometry();
  QImage shot(screen_area.size(), QImage::Format_ARGB32_Premultiplied);
  shot.fill(QColor(96, 96, 104));
  QPainter painter(&shot);
  painter.drawPixmap(window.mapToGlobal(QPoint(0, 0)) - screen_area.topLeft(), window.grab());
  painter.drawPixmap(popup.mapToGlobal(QPoint(0, 0)) - screen_area.topLeft(), popup.grab());
  painter.end();
  CHECK(shot.save(
      QString::fromStdString((std::filesystem::path("test-artifacts") / (name + ".png")).string())));
}

// The checks a long pattern or gradient list must pass once its popup is open (GitHub
// issue 271): the scrolling list form on every style, at most `max_rows` rows,
// inside the screen's available area, the wheel reaching the top and the keyboard
// reaching and picking the first row. `combo` must be scrolled away from row 0 (its
// current row is near the end).
void check_long_list_popup_reaches_first_row(QComboBox& combo, const std::string& artifact,
                                             QWidget& window,
                                             int max_rows = patchy::ui::kLongListPopupRows) {
  combo.showPopup();
  QApplication::processEvents();
  auto* view = combo.view();
  auto* popup = view->window();
  CHECK(popup->isVisible());
  save_screen_popup_artifact(artifact, window, *popup);
  QStyleOptionComboBox option;
  option.initFrom(&combo);
  option.editable = false;
  CHECK(combo.style()->styleHint(QStyle::SH_ComboBox_Popup, &option, &combo) == 0);
  const auto available = combo.screen()->availableGeometry();
  CHECK(available.contains(popup->frameGeometry()));
  const auto row_height = view->sizeHintForRow(0);
  CHECK(row_height > 0);
  CHECK(view->viewport()->height() <= row_height * max_rows);
  auto* scroll_bar = view->verticalScrollBar();
  CHECK(scroll_bar->isVisible());
  CHECK(scroll_bar->value() > 0);
  for (int step = 0; step < 200 && scroll_bar->value() > 0; ++step) {
    const QPointF position(view->viewport()->width() / 2.0, view->viewport()->height() / 2.0);
    QWheelEvent wheel(position, view->viewport()->mapToGlobal(position), QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view->viewport(), &wheel);
  }
  CHECK(scroll_bar->value() == 0);
  QTest::keyClick(view, Qt::Key_End);
  QTest::keyClick(view, Qt::Key_Home);
  const auto first = view->model()->index(0, combo.modelColumn(), view->rootIndex());
  CHECK(view->currentIndex() == first);
  CHECK(view->viewport()->rect().contains(view->visualRect(first)));
  save_screen_popup_artifact(artifact + "_top", window, *popup);
  QTest::keyClick(view, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!popup->isVisible());
  CHECK(combo.currentIndex() == 0);
}

// GitHub issue 271: with a document's embedded patterns ahead of the library, the Shape
// Appearance pattern lists ran taller than the screen. Fusion (the Linux desktop style)
// shows a combo's list as a menu sized to every row and placed so the current row covers
// the box; on Wayland it ran off the top and the first rows could not be reached. The
// first embedded pattern also showed its raw Photoshop localization key.
void ui_shape_pattern_list_popup_fits_the_screen() {
  ColorSchemeRestorer restore_scheme;
  QTemporaryDir library_dir;
  CHECK(library_dir.isValid());
  patchy::ui::PatternLibrary library(library_dir.path());
  const std::string tie_dye_key = "$$$/Presets/Patterns/Patterns_pat/TieDye=Tie Dye";
  const std::string tie_dye_id = "b4b2bb21-0b6a-11d7-9c2f-271issue0001";
  patchy::PatternStore patterns;
  patterns.adopt({tie_dye_id, tie_dye_key,
                  solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(200, 60, 160))});
  // Well over a 1080 px screen of rows ahead of the library's own patterns.
  constexpr int kEmbeddedCount = 80;
  for (int index = 1; index < kEmbeddedCount; ++index) {
    const auto shade = 40 + (index * 2);
    patterns.adopt({"embedded-271-" + std::to_string(index), "Embedded " + std::to_string(index),
                    solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(shade, 120, 255 - shade))});
  }
  const auto last_id = patterns.patterns.back().id;
  std::unique_ptr<QStyle> fusion(QStyleFactory::create(QStringLiteral("Fusion")));
  CHECK(fusion != nullptr);

  for (const auto preference :
       {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(preference);
    const std::string scheme =
        preference == patchy::ui::ColorSchemePreference::Light ? "light" : "dark";
    patchy::ui::ShapeAppearanceSettings initial;
    initial.fill.kind = patchy::VectorFillKind::Pattern;
    initial.fill.pattern_id = last_id;
    initial.fill.pattern_name = patterns.patterns.back().name;
    initial.stroke.enabled = true;
    initial.stroke.width = 4;
    initial.stroke.content.kind = patchy::VectorFillKind::Pattern;
    initial.stroke.content.pattern_id = last_id;
    initial.stroke.content.pattern_name = patterns.patterns.back().name;
    QTimer::singleShot(0, [&] {
      try {
        auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
        CHECK(dialog != nullptr);
        const std::array<QString, 2> combo_names{QStringLiteral("shapeFillPatternCombo"),
                                                 QStringLiteral("shapeStrokePatternCombo")};
        for (const auto& combo_name : combo_names) {
          auto* combo = dialog->findChild<QComboBox*>(combo_name);
          CHECK(combo != nullptr);
          CHECK(combo->count() >= kEmbeddedCount);
          CHECK(combo->currentData().toString() == QString::fromStdString(last_id));
          // Every desktop style: the Linux one (Fusion) here, the platform's own elsewhere.
          for (auto* style : {fusion.get(), static_cast<QStyle*>(nullptr)}) {
            combo->setStyle(style);
            combo->setCurrentIndex(combo->count() - 1);
            check_long_list_popup_reaches_first_row(
                *combo,
                "ui_issue271_" + combo_name.toStdString() + (style != nullptr ? "_fusion_" : "_native_") +
                    scheme,
                *dialog);
          }
          combo->setStyle(nullptr);
          // The Photoshop preset name shows its English default text, not the key.
          CHECK(combo->itemText(0) == QStringLiteral("Tie Dye"));
        }
        dialog->accept();
      } catch (...) {
        patchy::ui::unwind_non_modal_dialog_loop(std::current_exception());
      }
    });
    const auto edited = patchy::ui::request_shape_appearance_settings(
        nullptr, {}, initial, {}, nullptr, &library, &patterns, {}, {});
    CHECK(edited.has_value());
    // Picking the preset keeps Photoshop's own name for the saved file.
    CHECK(edited->fill.pattern_id == tie_dye_id);
    CHECK(edited->fill.pattern_name == tie_dye_key);
    CHECK(edited->stroke.content.pattern_id == tie_dye_id);
    CHECK(edited->stroke.content.pattern_name == tie_dye_key);
  }
}

// GitHub issue 414: at 125% on a small screen the blend mode lists (the Brush bar's Mode,
// the Layers panel's) opened as a menu with the current row over the box, and its top ran
// off the screen. Every blend mode list is now the scrolling list form inside the screen's
// available area, its first row reachable by wheel and keyboard, on every style.
void ui_blend_mode_lists_fit_a_small_screen() {
  // Outlives the window: a combo still carrying it when a CHECK unwinds must not crash.
  std::unique_ptr<QStyle> fusion(QStyleFactory::create(QStringLiteral("Fusion")));
  CHECK(fusion != nullptr);
  auto&& [window, canvas] = ShownWindowFixture{};
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Brush);
  const auto available = window.screen()->availableGeometry();
  for (const auto* name : {"brushModeCombo", "layerBlendModeCombo"}) {
    auto* combo = window.findChild<QComboBox*>(QString::fromLatin1(name));
    CHECK(combo != nullptr);
    CHECK(combo->isVisible());
    CHECK(combo->maxVisibleItems() == patchy::ui::kBlendModeListPopupRows);
    CHECK(combo->count() <= patchy::ui::kBlendModeListPopupRows);
    // Large row text stands in for a large interface scale: the whole list is taller than
    // the space above or below the box, as on a small screen at 125%, so it must be cut to
    // the screen and scroll.
    QFont large_rows = combo->font();
    large_rows.setPixelSize(30);
    for (int row = 0; row < combo->count(); ++row) {
      combo->setItemData(row, large_rows, Qt::FontRole);
    }
    for (auto* style : {fusion.get(), static_cast<QStyle*>(nullptr)}) {
      combo->setStyle(style);
      combo->setCurrentIndex(combo->count() - 1);
      QApplication::processEvents();
      const auto row_height = combo->view()->sizeHintForRow(0);
      const QRect box(combo->mapToGlobal(QPoint(0, 0)), combo->size());
      CHECK(row_height * combo->count() >
            std::max(available.bottom() - box.bottom(), box.top() - available.top()));
      check_long_list_popup_reaches_first_row(
          *combo, std::string("ui_issue414_") + name + (style != nullptr ? "_fusion" : "_native"), window,
          patchy::ui::kBlendModeListPopupRows);
    }
    combo->setStyle(nullptr);
    for (int row = 0; row < combo->count(); ++row) {
      combo->setItemData(row, QVariant(), Qt::FontRole);
    }
  }

  // Review capture at the normal row size: the window moved down until the Brush bar's box
  // sits halfway down the screen, so its list is cut to the screen and scrolls.
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("brushModeCombo"));
  CHECK(combo != nullptr);
  const auto box_center = combo->mapToGlobal(combo->rect().center());
  window.move(window.pos() + QPoint(0, available.center().y() - box_center.y()));
  QApplication::processEvents();
  combo->setCurrentIndex(combo->count() - 1);
  combo->showPopup();
  QApplication::processEvents();
  CHECK(available.contains(combo->view()->window()->frameGeometry()));
  CHECK(combo->view()->verticalScrollBar()->isVisible());
  save_screen_popup_artifact("ui_issue414_brush_mode_list_small_screen", window, *combo->view()->window());
  combo->hidePopup();
  QApplication::processEvents();

  // A list window placed past the available area (Windows fits it to the whole screen,
  // taskbar included) is moved and shortened back inside it.
  combo->showPopup();
  QApplication::processEvents();
  auto* popup = combo->view()->window();
  CHECK(popup->isVisible());
  popup->setGeometry(QRect(available.left() - 30, available.top() - 40, popup->width(), available.height() + 120));
  patchy::ui::fit_combo_popup_to_screen(*combo, *popup);
  CHECK(available.contains(popup->geometry()));
  const QRect box(combo->mapToGlobal(QPoint(0, 0)), combo->size());
  CHECK(!popup->geometry().intersects(box));
  combo->hidePopup();
  QApplication::processEvents();
}

void ui_shape_pattern_fill_uses_custom_library_pattern() {
  // Regression: choosing a CUSTOM library pattern (imported image, auto
  // generated id) in the Shape Appearance dialog rendered an empty fill.
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A shape layer to restyle.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(120, 140), QPoint(320, 260));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());

  // A custom pattern exactly like the Pattern Manager's image import: the
  // pattern id is auto-generated by the library.
  patchy::PixelBuffer tile(8, 8, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      auto* px = tile.pixel(x, y);
      const bool first = ((x / 4) + (y / 4)) % 2 == 0;
      px[0] = first ? 30 : 220;
      px[1] = first ? 180 : 60;
      px[2] = first ? 60 : 200;
      px[3] = 255;
    }
  }
  // A poisoned document-store entry from an earlier failed attempt: same id,
  // EMPTY tile. Adoption must heal it rather than skip (the empty tile would
  // render the fill transparent forever).
  patchy::PatternResource poisoned;
  poisoned.name = "poisoned";
  const auto storage_id = window.pattern_library().add_pattern(
      QStringLiteral("Custom Import Test"), tile, QStringLiteral("Tests"), QString());
  CHECK(!storage_id.isEmpty());
  const auto* entry = window.pattern_library().find_entry(storage_id);
  CHECK(entry != nullptr);
  const auto pattern_id = entry->id;
  CHECK(!pattern_id.isEmpty());
  poisoned.id = pattern_id.toStdString();
  document.metadata().patterns.patterns.push_back(poisoned);

  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    auto* type_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* pattern_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillPatternCombo"));
    CHECK(type_combo != nullptr && pattern_combo != nullptr);
    const auto pattern_type_index = type_combo->findText(QObject::tr("Pattern"));
    CHECK(pattern_type_index >= 0);
    type_combo->setCurrentIndex(pattern_type_index);
    const auto pattern_index = pattern_combo->findData(pattern_id);
    CHECK(pattern_index >= 0);
    pattern_combo->setCurrentIndex(pattern_index);
    // Placement params: angle, offsets, and the align-with-layer anchor.
    auto* angle_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapePatternAngleSpin"));
    auto* offset_x_spin =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapePatternOffsetXSpin"));
    auto* offset_y_spin =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapePatternOffsetYSpin"));
    auto* align_check = dialog->findChild<QCheckBox*>(QStringLiteral("shapePatternAlignCheck"));
    CHECK(angle_spin != nullptr && offset_x_spin != nullptr && offset_y_spin != nullptr &&
          align_check != nullptr);
    CHECK(align_check->isChecked());  // pattern_linked defaults on
    angle_spin->setValue(30.0);
    offset_x_spin->setValue(5.0);
    offset_y_spin->setValue(-2.0);
    align_check->setChecked(false);
    // Pattern STROKE paint: enable the stroke, switch its paint to Pattern.
    auto* paint_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    auto* stroke_pattern_combo =
        dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePatternCombo"));
    auto* stroke_color_button = dialog->findChild<QWidget*>(QStringLiteral("shapeStrokeColorButton"));
    CHECK(paint_combo != nullptr && stroke_pattern_combo != nullptr && stroke_color_button != nullptr);
    CHECK(stroke_color_button->isVisible());  // solid paint shows the color row
    const auto pattern_paint_index =
        paint_combo->findData(static_cast<int>(patchy::VectorFillKind::Pattern));
    CHECK(pattern_paint_index >= 0);
    paint_combo->setCurrentIndex(pattern_paint_index);
    CHECK(!stroke_color_button->isVisible());  // pattern paint swaps the rows
    CHECK(stroke_pattern_combo->isVisible());
    const auto stroke_pattern_index = stroke_pattern_combo->findData(pattern_id);
    CHECK(stroke_pattern_index >= 0);
    stroke_pattern_combo->setCurrentIndex(stroke_pattern_index);
    auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    CHECK(stroke_width != nullptr);
    stroke_width->setValue(6.0);
    QApplication::processEvents();
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();

  const auto* layer = std::as_const(document).find_layer(*layer_id);
  CHECK(layer != nullptr);
  CHECK(layer->vector_shape()->fill.kind == patchy::VectorFillKind::Pattern);
  CHECK(layer->vector_shape()->fill.pattern_id == pattern_id.toStdString());
  CHECK(std::abs(layer->vector_shape()->fill.pattern_angle_degrees - 30.0) < 1e-9);
  CHECK(std::abs(layer->vector_shape()->fill.pattern_phase_x - 5.0) < 1e-9);
  CHECK(std::abs(layer->vector_shape()->fill.pattern_phase_y + 2.0) < 1e-9);
  CHECK(!layer->vector_shape()->fill.pattern_linked);
  CHECK(layer->vector_shape()->stroke.enabled);
  CHECK(layer->vector_shape()->stroke.content.kind == patchy::VectorFillKind::Pattern);
  CHECK(layer->vector_shape()->stroke.content.pattern_id == pattern_id.toStdString());
  // The healthy tile healed the poisoned store entry and the raster shows the
  // checker colors inside the shape.
  const auto* adopted = document.metadata().patterns.find(pattern_id.toStdString());
  CHECK(adopted != nullptr);
  CHECK(!adopted->tile.empty());
  const auto inside = canvas_pixel(*canvas, QPoint(220, 200));
  const bool matches_checker = color_close(inside, QColor(30, 180, 60), 12) ||
                               color_close(inside, QColor(220, 60, 200), 12);
  CHECK(matches_checker);

  CHECK(window.pattern_library().remove_pattern(storage_id));
}

void ui_options_bar_pattern_fill_creates_pattern_shape() {
  // The options-bar Fill picker's backing mirror can hold a pattern; a drawn
  // shape then carries it, the tile is adopted into the document store (the
  // Patt-block hard-refusal rule), and the mirror seeds later documents too.
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  patchy::PixelBuffer tile(8, 8, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      auto* px = tile.pixel(x, y);
      const bool first = ((x / 4) + (y / 4)) % 2 == 0;
      px[0] = first ? 20 : 230;
      px[1] = first ? 160 : 80;
      px[2] = first ? 80 : 190;
      px[3] = 255;
    }
  }
  const auto pattern_id = QStringLiteral("patchy-test-options-bar-pattern");
  if (const auto* stale = window.pattern_library().find_entry_by_pattern_id(pattern_id);
      stale != nullptr) {
    CHECK(window.pattern_library().remove_pattern(stale->storage_id));
  }
  const auto storage_id = window.pattern_library().add_pattern(
      QStringLiteral("Options Bar Pattern"), tile, QStringLiteral("Tests"), pattern_id);
  CHECK(!storage_id.isEmpty());

  // The tool ACTION (not canvas->set_tool) carries the application-level tool
  // state that later documents inherit.
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill.kind = patchy::VectorFillKind::Pattern;
  fill.pattern_id = pattern_id.toStdString();
  fill.pattern_name = "Options Bar Pattern";
  patchy::ui::MainWindowTestAccess::update_vector_swatch_icons(window);

  shape_drag(*canvas, QPoint(120, 140), QPoint(320, 260));
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  const auto* layer = std::as_const(document).find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->vector_shape() != nullptr);
  CHECK(layer->vector_shape()->fill.kind == patchy::VectorFillKind::Pattern);
  CHECK(layer->vector_shape()->fill.pattern_id == pattern_id.toStdString());
  const auto* adopted = document.metadata().patterns.find(pattern_id.toStdString());
  CHECK(adopted != nullptr);
  CHECK(!adopted->tile.empty());
  const auto inside = canvas_pixel(*canvas, QPoint(220, 200));
  CHECK(color_close(inside, QColor(20, 160, 80), 12) || color_close(inside, QColor(230, 80, 190), 12));

  // The mirror is application-wide: a brand-new document's first drag uses it
  // (the current_* mirror rule; the commit pulls, never a per-canvas copy).
  accept_new_document_dialog(320, 240);
  require_action_by_text(window, QStringLiteral("New"))->trigger();
  QApplication::processEvents();
  auto* new_canvas = require_canvas(window);
  CHECK(new_canvas != canvas);
  CHECK(new_canvas->tool() == patchy::ui::CanvasTool::Rectangle);
  shape_drag(*new_canvas, QPoint(40, 40), QPoint(200, 160));
  auto* new_document = patchy::ui::MainWindowTestAccess::document_for_canvas(window, new_canvas);
  CHECK(new_document != nullptr);
  const auto new_active = new_document->active_layer_id();
  CHECK(new_active.has_value());
  const auto* new_layer = std::as_const(*new_document).find_layer(*new_active);
  CHECK(new_layer != nullptr && new_layer->vector_shape() != nullptr);
  CHECK(new_layer->vector_shape()->fill.kind == patchy::VectorFillKind::Pattern);
  CHECK(new_document->metadata().patterns.find(pattern_id.toStdString()) != nullptr);

  CHECK(window.pattern_library().remove_pattern(storage_id));
}

void ui_options_bar_edits_selected_shape_appearance() {
  // Photoshop's live options bar: with a shape layer selected, the appearance
  // controls show for the path-select tools, edit the LAYER (one undo entry
  // per gesture), and stick as the next-shape defaults.
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  QApplication::processEvents();
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  const auto base_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  // The tool ACTION updates the application-level tool the options bar keys
  // its live-edit gating on.
  require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == patchy::ui::CanvasTool::PathSelect);
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* stroke_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorStrokeSwatchButton"));
  auto* stroke_label = window.findChild<QLabel*>(QStringLiteral("vectorStrokeWidthLabel"));
  CHECK(stroke_width != nullptr);
  CHECK(stroke_swatch != nullptr && stroke_label != nullptr);
  // The appearance controls show for the select tool because the active layer
  // is an editable shape. No Stroke checkbox (GitHub issue 311): the strokeless
  // layer reads 0 and the controls stay enabled.
  CHECK(window.findChild<QCheckBox*>(QStringLiteral("vectorStrokeCheck")) == nullptr);
  CHECK(stroke_width->isVisible());
  CHECK(stroke_width->value() == 0.0);  // synced from the strokeless layer
  CHECK(stroke_width->isEnabled() && stroke_swatch->isEnabled() && stroke_label->isEnabled());

  // A width turns the stroke on and applies to the selected shape (debounced,
  // one undo step); wait for it so no queued edit outranks later syncs.
  stroke_width->setValue(8.0);
  CHECK(process_events_until([&] {
    const auto* layer = std::as_const(document).find_layer(*layer_id);
    return layer != nullptr && layer->vector_shape() != nullptr && layer->vector_shape()->stroke.enabled &&
           std::abs(layer->vector_shape()->stroke.width - 8.0) < 1e-9;
  }));
  {
    const auto* layer = std::as_const(document).find_layer(*layer_id);
    CHECK(layer->vector_shape()->stroke.enabled);
    CHECK(std::abs(layer->vector_shape()->stroke.width - 8.0) < 1e-9);
    CHECK(patchy::layer_vector_block_dirty(*layer));
  }
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == base_depth + 1);

  // A fill edit through the mirror (the popup pickers' backing state).
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill.kind = patchy::VectorFillKind::Solid;
  fill.color = patchy::RgbColor{200, 30, 30};
  CHECK(patchy::ui::MainWindowTestAccess::apply_options_bar_appearance(window));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == base_depth + 2);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), QColor(200, 30, 30), 8));
  // Re-applying identical values is a no-op and pushes nothing.
  CHECK(!patchy::ui::MainWindowTestAccess::apply_options_bar_appearance(window));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == base_depth + 2);

  // Sticky: the next drawn shape inherits the edited appearance.
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(400, 300), QPoint(500, 400));
  const auto second_id = document.active_layer_id();
  CHECK(second_id.has_value() && *second_id != *layer_id);
  const auto* second = std::as_const(document).find_layer(*second_id);
  CHECK(second != nullptr && second->vector_shape() != nullptr);
  CHECK(second->vector_shape()->stroke.enabled);
  CHECK(std::abs(second->vector_shape()->stroke.width - 8.0) < 1e-9);
  CHECK(second->vector_shape()->fill.color == (patchy::RgbColor{200, 30, 30}));

  // Undo unwinds the appearance edits one gesture at a time.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // second shape
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // fill color
  QApplication::processEvents();
  {
    const auto* layer = std::as_const(document).find_layer(*layer_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    CHECK(layer->vector_shape()->fill.color == (patchy::RgbColor{0, 0, 0}));
    CHECK(layer->vector_shape()->stroke.enabled);  // stroke gesture still applied
  }
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // the width that turned it on
  QApplication::processEvents();
  CHECK(stroke_width->value() == 0.0);
  // The Rectangle tool is active now: with the stroke off (Fill only) the whole Stroke group
  // is off the bar (GitHub issue 716).
  CHECK(!stroke_width->isVisible() && !stroke_swatch->isVisible() && !stroke_label->isVisible());
  require_action_by_text(window, QStringLiteral("Redo"))->trigger();
  QApplication::processEvents();
  CHECK(std::abs(stroke_width->value() - 8.0) < 1e-9);
}

void ui_shape_options_group_stroke_controls_and_end_with_appearance() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer restore_units(QStringLiteral("view/rulerUnits"));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.resize(1800, 800);
  patchy::ui::MainWindowTestAccess::set_ruler_unit(window, patchy::ui::MeasurementUnit::Pixels);
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* stroke_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorStrokeSwatchButton"));
  auto* stroke_label = window.findChild<QLabel*>(QStringLiteral("vectorStrokeWidthLabel"));
  auto* appearance = window.findChild<QToolButton*>(QStringLiteral("vectorAppearanceButton"));
  auto* options = window.findChild<QWidget*>(QStringLiteral("OptionsContent"));
  CHECK(stroke_width && stroke_swatch && stroke_label && appearance && options);
  CHECK(window.findChild<QCheckBox*>(QStringLiteral("vectorStrokeCheck")) == nullptr);  // issue 311
  CHECK(stroke_label->text() == QStringLiteral("Stroke"));  // no colon on the bar (issue 127)
  CHECK(stroke_width->property(patchy::ui::kScrubHandleInstalledProperty).toBool());
  stroke_width->setValue(3.0);

  for (const char* tool : {"Rect", "Ellipse", "Line", "Polygon", "Custom Shape", "Pen"}) {
    require_action_by_text(window, QString::fromLatin1(tool))->trigger();
    QApplication::processEvents();
    CHECK(appearance->isVisible());
    CHECK(stroke_width->isVisible() && stroke_swatch->isVisible() && stroke_label->isVisible());
    const auto appearance_position = appearance->mapTo(options, QPoint());
    for (int i = 0; i < options->layout()->count(); ++i) {
      auto* widget = options->layout()->itemAt(i)->widget();
      if (widget == nullptr || widget == appearance || !widget->isVisible()) {
        continue;
      }
      const auto position = widget->mapTo(options, QPoint());
      CHECK(position.y() + widget->height() <= appearance_position.y() ||
            (position.y() <= appearance_position.y() + appearance->height() &&
             position.x() + widget->width() <= appearance_position.x()));
    }
    // 0 is no stroke and the last real width is kept for when the stroke comes back. On the
    // tools with the draw-mode buttons (Line's Shape row too, since issue 716 follow-up 3)
    // that is Fill only, which takes the Stroke group off the bar (GitHub issue 716); the
    // Pen keeps it, usable.
    stroke_width->setValue(0.0);
    QApplication::processEvents();
    CHECK(!patchy::ui::MainWindowTestAccess::current_shape_appearance(window).stroke.enabled);
    const bool draw_modes = std::string_view(tool) != "Pen";
    CHECK(stroke_width->isVisible() == !draw_modes && stroke_swatch->isVisible() == !draw_modes &&
          stroke_label->isVisible() == !draw_modes);
    CHECK(stroke_width->isEnabled() && stroke_swatch->isEnabled() && stroke_label->isEnabled());
    stroke_width->setValue(3.0);
    QApplication::processEvents();
    CHECK(patchy::ui::MainWindowTestAccess::current_shape_appearance(window).stroke.enabled);
    CHECK(stroke_width->value() == 3.0);
    CHECK(stroke_width->isVisible() && stroke_swatch->isVisible());
  }
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  QApplication::processEvents();
  stroke_width->setValue(0.0);
  save_widget_artifact("shape-options-stroke-disabled", *options);
  stroke_width->setValue(3.0);
  const auto origin = stroke_label->rect().center();
  const auto destination = origin + QPoint(QApplication::startDragDistance() + 5, 0);
  send_mouse(*stroke_label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*stroke_label, QEvent::MouseMove, destination, Qt::NoButton, Qt::LeftButton);
  send_mouse(*stroke_label, QEvent::MouseButtonRelease, destination, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(stroke_width->value() == 3.0 + (QApplication::startDragDistance() + 5) * stroke_width->singleStep());
  save_widget_artifact("shape-options-stroke-enabled", *options);
}

[[nodiscard]] double swatch_relative_luminance(const QColor& color) {
  const auto channel = [](double value) {
    return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) +
         0.0722 * channel(color.blueF());
}

[[nodiscard]] double swatch_contrast_ratio(const QColor& first, const QColor& second) {
  const double a = swatch_relative_luminance(first);
  const double b = swatch_relative_luminance(second);
  return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

// Renders an options-bar swatch button over the bar color and checks that the
// pixels which read against the bar form a closed box: a chip the same color as
// the bar is found by its outline alone.
void check_swatch_outline_reads_on_bar(QToolButton& button, const char* label) {
  constexpr double kMinimumContrast = 3.0;
  const QColor bar = patchy::ui::theme().toolbar_bg;
  QImage shot(button.size(), QImage::Format_ARGB32_Premultiplied);
  shot.fill(bar);
  button.render(&shot, QPoint(), QRegion(), QWidget::DrawChildren);
  const auto reads = [&](int x, int y) {
    return swatch_contrast_ratio(shot.pixelColor(x, y), bar) >= kMinimumContrast;
  };
  QRect box;
  for (int y = 0; y < shot.height(); ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      if (reads(x, y)) {
        box = box.united(QRect(x, y, 1, 1));
      }
    }
  }
  int top = 0;
  int bottom = 0;
  int left = 0;
  int right = 0;
  for (int x = box.left(); !box.isNull() && x <= box.right(); ++x) {
    top += reads(x, box.top()) ? 1 : 0;
    bottom += reads(x, box.bottom()) ? 1 : 0;
  }
  for (int y = box.top(); !box.isNull() && y <= box.bottom(); ++y) {
    left += reads(box.left(), y) ? 1 : 0;
    right += reads(box.right(), y) ? 1 : 0;
  }
  // The rounded corners are antialiased below the floor, so each side is asked
  // for its straight run only.
  const bool closed = box.width() >= 14 && box.height() >= 9 && top * 2 >= box.width() &&
                      bottom * 2 >= box.width() && left * 5 >= box.height() * 2 &&
                      right * 5 >= box.height() * 2;
  if (!closed) {
    double strongest = 1.0;
    for (int y = 0; y < shot.height(); ++y) {
      for (int x = 0; x < shot.width(); ++x) {
        strongest = std::max(strongest, swatch_contrast_ratio(shot.pixelColor(x, y), bar));
      }
    }
    std::fprintf(stderr,
                 "  %s: outline box %dx%d, sides top %d bottom %d left %d right %d, strongest contrast %.2f\n",
                 label, box.width(), box.height(), top, bottom, left, right, strongest);
    shot.save(QStringLiteral("test-artifacts/shape-swatch-outline-failure.png"));
  }
  CHECK(closed);
}

// GitHub issue 89: a black stroke swatch had no edge on Dark's options bar, and
// a white one barely had one on Light's.
// GitHub issue 311 follow-up: there is no Stroke checkbox, the width is the switch. 0 draws no
// stroke and keeps the last real width in the model, so no PSD ever stores a zero width; a PSD
// layer whose stroke is off reads 0 in the bar; typing a width again brings the stroke back in
// the stroke paint it had.
void ui_shape_stroke_width_zero_means_no_stroke() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_zoom(1.0);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  QApplication::processEvents();
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  CHECK(radius_spin != nullptr && stroke_width != nullptr);
  if (radius_spin == nullptr || stroke_width == nullptr) {
    return;
  }
  CHECK(stroke_width->minimum() == 0.0);
  radius_spin->setValue(0);
  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  fill = patchy::VectorFill{};
  fill.color = patchy::RgbColor{255, 255, 255};
  auto& stroke = patchy::ui::MainWindowTestAccess::current_vector_stroke_paint(window);
  stroke = patchy::VectorFill{};
  stroke.color = patchy::RgbColor{220, 30, 30};

  // 10 px: an inside stroke along the left edge (read off the edge's midpoint, where the
  // Rectangle tool's resize handle sits, GitHub issue 690).
  stroke_width->setValue(10.0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto stroked_id = document.active_layer_id();
  CHECK(stroked_id.has_value());
  CHECK(color_close(canvas_pixel(*canvas, QPoint(103, 140)), QColor(220, 30, 30), 12));

  // 0: no stroke; the fill reaches the edge, the model keeps the 10 px width. The Background is
  // made active first, or the bar would live-edit the stroked shape (Photoshop's rule).
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Background")));
  QApplication::processEvents();
  stroke_width->setValue(0.0);
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(400, 100), QPoint(600, 220));
  const auto plain_id = document.active_layer_id();
  CHECK(plain_id.has_value() && plain_id != stroked_id);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(403, 140)), QColor(255, 255, 255), 12));
  if (!stroked_id || !plain_id) {
    return;
  }
  {
    const auto* plain = std::as_const(document).find_layer(*plain_id);
    CHECK(plain != nullptr && plain->vector_shape() != nullptr);
    CHECK(!plain->vector_shape()->stroke.enabled);
    CHECK(std::abs(plain->vector_shape()->stroke.width - 10.0) < 1e-9);
  }

  // The strokeless layer reads 0 in the bar; a width brings its stroke back in the paint it had.
  require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
  QApplication::processEvents();
  CHECK(stroke_width->value() == 0.0);
  CHECK(stroke_width->isEnabled());
  stroke_width->setValue(6.0);
  CHECK(process_events_until([&] {
    const auto* layer = std::as_const(document).find_layer(*plain_id);
    return layer != nullptr && layer->vector_shape() != nullptr && layer->vector_shape()->stroke.enabled &&
           std::abs(layer->vector_shape()->stroke.width - 6.0) < 1e-9;
  }));
  {
    const auto* restroked = std::as_const(document).find_layer(*plain_id);
    CHECK(restroked != nullptr && restroked->vector_shape() != nullptr &&
          restroked->vector_shape()->stroke.content.color == (patchy::RgbColor{220, 30, 30}));
  }
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(!std::as_const(document).find_layer(*plain_id)->vector_shape()->stroke.enabled);
  CHECK(stroke_width->value() == 0.0);

  // PSD round trip: the stroked layer keeps its 10 px stroke; the strokeless one writes no
  // vstk (as Photoshop does for a filled shape without a stroke), so no zero width is ever
  // stored, and it reads back off with a real default width.
  ensure_artifact_dir();
  const auto path = QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(
                                  QStringLiteral("issue_311_zero_width_stroke.psd")))
                        .absoluteFilePath();
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(path));
  const auto reread = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(path));
  int disabled = 0;
  int enabled = 0;
  for (const auto& layer : reread.layers()) {
    const auto* shape = std::as_const(layer).vector_shape();
    if (shape == nullptr) continue;
    std::printf("  reread %s: stroke %s, width %.2f\n", layer.name().c_str(), shape->stroke.enabled ? "on" : "off",
                shape->stroke.width);
    CHECK(shape->stroke.width > 0.0);
    if (shape->stroke.enabled) {
      CHECK(std::abs(shape->stroke.width - 10.0) < 1e-6);
      ++enabled;
    } else {
      ++disabled;
    }
  }
  CHECK(disabled == 1 && enabled == 1);

  // Opened, the strokeless layer reads 0 in the bar and the stroked one its width.
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
  QApplication::processEvents();
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Rectangle 1")));
  QApplication::processEvents();
  CHECK(std::abs(stroke_width->value() - 10.0) < 1e-9);
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Rectangle 2")));
  QApplication::processEvents();
  auto& opened = patchy::ui::MainWindowTestAccess::document(window);
  const auto active = opened.active_layer_id();
  CHECK(active.has_value());
  if (!active) {
    return;
  }
  const auto* active_layer = std::as_const(opened).find_layer(*active);
  CHECK(active_layer != nullptr && active_layer->vector_shape() != nullptr &&
        !active_layer->vector_shape()->stroke.enabled);
  CHECK(stroke_width->value() == 0.0);
}

void ui_shape_swatches_outline_contrasts_with_options_bar() {
  VectorSettingsGuard settings_guard;
  ColorSchemeRestorer restore_scheme(patchy::ui::ColorSchemePreference::Dark);
  auto&& [window, canvas] = ShownWindowFixture{};
  window.resize(1800, 800);
  require_action_by_text(window, QStringLiteral("Rect"))->trigger();
  QApplication::processEvents();
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* fill_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorFillSwatchButton"));
  auto* stroke_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorStrokeSwatchButton"));
  CHECK(stroke_width != nullptr && fill_swatch != nullptr && stroke_swatch != nullptr);
  if (stroke_width == nullptr || fill_swatch == nullptr || stroke_swatch == nullptr) {
    return;
  }
  stroke_width->setValue(3.0);
  QApplication::processEvents();
  CHECK(fill_swatch->isVisible() && stroke_swatch->isVisible() && stroke_swatch->isEnabled());

  auto& fill = patchy::ui::MainWindowTestAccess::current_vector_fill(window);
  auto& stroke = patchy::ui::MainWindowTestAccess::current_vector_stroke_paint(window);
  const auto set_paints = [&](std::uint8_t value) {
    fill = patchy::VectorFill{};
    fill.kind = patchy::VectorFillKind::Solid;
    fill.color = patchy::RgbColor{value, value, value};
    stroke = fill;
  };

  set_paints(0);
  patchy::ui::MainWindowTestAccess::update_vector_swatch_icons(window);
  QApplication::processEvents();
  const auto fill_size = fill_swatch->size();
  const auto stroke_size = stroke_swatch->size();
  check_swatch_outline_reads_on_bar(*fill_swatch, "dark, black fill");
  check_swatch_outline_reads_on_bar(*stroke_swatch, "dark, black stroke");
  save_widget_artifact("shape-swatch-black-on-dark", *stroke_swatch->parentWidget());

  // No refresh call here: the scheme change itself has to redraw the outline in
  // the new scheme's color.
  set_paints(255);
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Light);
  check_swatch_outline_reads_on_bar(*fill_swatch, "light, white fill");
  check_swatch_outline_reads_on_bar(*stroke_swatch, "light, white stroke");
  save_widget_artifact("shape-swatch-white-on-light", *stroke_swatch->parentWidget());
  CHECK(fill_swatch->size() == fill_size);
  CHECK(stroke_swatch->size() == stroke_size);
}

void ui_new_fill_layer_clips_to_targeted_path() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A Path-mode rect drag creates AND targets the work path.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(200, 200), QPoint(400, 320));
  CHECK(canvas->panel_path_targeted());

  canvas->set_primary_color(QColor(40, 90, 200));
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
    CHECK(dialog != nullptr);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("layerNewSolidColorFillAction"))->trigger();
  QApplication::processEvents();

  // Photoshop's "current path" rule: the new fill layer's shape path IS the
  // targeted path, so the fill clips to it.
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  const auto* layer = std::as_const(document).find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(patchy::layer_is_vector_shape(*layer));
  CHECK(layer->vector_shape()->path.subpaths.size() == 1);
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 4);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(300, 260)), QColor(40, 90, 200), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(100, 100)), Qt::white, 8));
}

// New Fill Layer > Gradient... and Pattern... make the layer at once and open the stay-open
// Fill Layer Settings window on it (GitHub #714 follow-up; docs/vector-tools-appearance-window.md).
// The tests here look at the rows of the modal dialog: this closes the window and opens that
// dialog on the new layer, for the driver armed before the command.
void open_new_fill_layer_dialog(patchy::ui::MainWindow& window) {
  auto* panel = window.findChild<QDialog*>(QStringLiteral("shapeAppearanceWindow"));
  CHECK(panel != nullptr && panel->isVisible());
  if (panel != nullptr) {
    panel->close();
  }
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
}

void ui_new_gradient_fill_layer_spans_canvas() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_primary_color(Qt::black);
  canvas->set_secondary_color(Qt::white);
  // The gradient flow opens the appearance dialog right after creating the
  // layer; accept it unchanged.
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    dialog->accept();
  }));
  auto* action = window.findChild<QAction*>(QStringLiteral("layerNewGradientFillAction"));
  CHECK(action != nullptr);
  action->trigger();
  // The layer is there at once, under the Gradient tool, whose handles edit it.
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Gradient);
  open_new_fill_layer_dialog(window);
  QApplication::processEvents();

  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Gradient Fill 1");
  CHECK(layer->vector_shape()->fill.kind == patchy::VectorFillKind::Gradient);
  // Photoshop's 90-degree linear gradient points up: stop 0 (foreground
  // black) fills the bottom, the background white the top.
  const auto top = canvas_pixel(*canvas, QPoint(512, 8));
  const auto bottom = canvas_pixel(*canvas, QPoint(512, 760));
  CHECK(bottom.red() + 60 < top.red());
}

struct NewFillCase {
  const char* action;
  const char* dialog;
  const char* layer_name;
  patchy::VectorFillKind kind;
  const char* artifact;  // null: no capture
};

const NewFillCase kNewFillCases[] = {
    {"layerNewGradientFillAction", "shapeAppearanceDialog", "Gradient Fill 1", patchy::VectorFillKind::Gradient,
     "issue710_gradient_fill"},
    {"layerNewPatternFillAction", "shapeAppearanceDialog", "Pattern Fill 1", patchy::VectorFillKind::Pattern,
     "issue710_pattern_fill"},
    {"layerNewSolidColorFillAction", "patchyColorDialog", "Color Fill 1", patchy::VectorFillKind::Solid, nullptr},
};

// GitHub #710: the Paths panel auto-targets the active shape layer's own path row, and New
// Fill Layer took any targeted row as the new layer's path. With a rectangle shape layer
// active and the Rectangle tool still on, Gradient... opened Shape Appearance on a copy of
// the rectangle instead of Fill Layer Settings. Only a targeted work path or saved path
// clips a new fill layer; the active layer's own path never does.
void ui_new_fill_layer_spans_canvas_with_shape_layer_active() {
  for (const auto& fill_case : kNewFillCases) {
    VectorSettingsGuard settings_guard;
    auto&& [window, canvas] = ShownWindowFixture{};
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    // Earlier ordered tests can empty the user's pattern library.
    document.metadata().patterns.adopt(
        patchy::builtin_pattern_resource(patchy::builtin_pattern_presets().front().id));
    canvas->set_primary_color(QColor(200, 30, 40));
    canvas->set_secondary_color(QColor(20, 60, 210));
    const auto shape_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
    CHECK(canvas->tool() == patchy::ui::CanvasTool::Rectangle);
    CHECK(canvas->panel_path_targeted());  // the rectangle's own path row
    const auto shape_before = *std::as_const(document).find_layer(shape_id)->vector_shape();
    const auto layers_before = std::as_const(document).layers().size();
    const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
    const auto outside_before = canvas_pixel(*canvas, QPoint(700, 360));

    const bool appearance_dialog = fill_case.artifact != nullptr;
    QString title;
    bool fill_only = false;
    when_dialog_visible(QString::fromLatin1(fill_case.dialog), [&](QDialog& dialog) {
      if (appearance_dialog) {
        save_widget_artifact(std::string(fill_case.artifact) + "_dialog", dialog);
        title = dialog.windowTitle();
        auto* stroke_width = dialog.findChild<QWidget*>(QStringLiteral("shapeStrokeWidthSpin"));
        fill_only = stroke_width != nullptr && !stroke_width->isVisibleTo(&dialog);
      }
      dialog.accept();
    });
    auto* action = window.findChild<QAction*>(QString::fromLatin1(fill_case.action));
    CHECK(action != nullptr);
    action->trigger();
    // One undo step, made by the command itself (the color picker's OK for Solid Color).
    if (appearance_dialog) {
      CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
      open_new_fill_layer_dialog(window);
    }
    QApplication::processEvents();
    if (appearance_dialog) {
      save_widget_artifact(std::string(fill_case.artifact) + "_added", window);
      CHECK(title == QStringLiteral("Fill Layer Settings"));
      CHECK(fill_only);
    }

    const auto& layers = std::as_const(document).layers();
    CHECK(layers.size() == layers_before + 1);
    const auto active = document.active_layer_id();
    CHECK(active.has_value() && *active != shape_id);
    const auto* layer = std::as_const(document).find_layer(*active);
    CHECK(layer != nullptr);
    CHECK(layer->name() == fill_case.layer_name);
    CHECK(patchy::layer_is_fill_layer(*layer));
    CHECK(layer->vector_shape()->path.empty());
    CHECK(layer->vector_shape()->fill.kind == fill_case.kind);
    const auto index_of = [&layers](patchy::LayerId id) {
      return std::find_if(layers.begin(), layers.end(), [id](const patchy::Layer& item) { return item.id() == id; }) -
             layers.begin();
    };
    CHECK(index_of(*active) > index_of(shape_id));  // above the shape
    // The fill covers the canvas, not only the rectangle (the pattern may be pale there).
    if (fill_case.kind != patchy::VectorFillKind::Pattern) {
      CHECK(!color_close(canvas_pixel(*canvas, QPoint(700, 360)), outside_before, 8));
    }
    const auto* shape_after = std::as_const(document).find_layer(shape_id)->vector_shape();
    CHECK(shape_after->path == shape_before.path);
    CHECK(shape_after->fill == shape_before.fill);
    CHECK(shape_after->stroke == shape_before.stroke);
    if (!appearance_dialog) {
      CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
    }
  }
}

// GitHub #710: backing out of a new fill layer with a shape layer active leaves the document
// as it was, the rectangle's own fill included: Cancel in the color picker for Solid Color,
// Undo for Gradient and Pattern, whose layer is made at once (GitHub #714 follow-up).
void ui_new_fill_cancel_with_shape_layer_active_restores_document() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  document.metadata().patterns.adopt(
      patchy::builtin_pattern_resource(patchy::builtin_pattern_presets().front().id));
  canvas->set_primary_color(QColor(200, 30, 40));
  canvas->set_secondary_color(QColor(20, 60, 210));
  const auto shape_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
  const auto shape_before = *std::as_const(document).find_layer(shape_id)->vector_shape();
  const auto layers_before = std::as_const(document).layers().size();
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto inside_before = canvas_pixel(*canvas, QPoint(200, 160));
  const auto outside_before = canvas_pixel(*canvas, QPoint(700, 360));
  for (const auto& fill_case : kNewFillCases) {
    bool cancelled = false;
    when_dialog_visible(QString::fromLatin1(fill_case.dialog), [&](QDialog& dialog) {
      cancelled = true;
      dialog.reject();
    });
    auto* action = window.findChild<QAction*>(QString::fromLatin1(fill_case.action));
    CHECK(action != nullptr);
    action->trigger();
    if (fill_case.artifact != nullptr) {
      CHECK(std::as_const(document).layers().size() == layers_before + 1);
      open_new_fill_layer_dialog(window);  // the armed driver rejects it: the layer stays as made
      QApplication::processEvents();
      CHECK(std::as_const(document).layers().size() == layers_before + 1);
      patchy::ui::MainWindowTestAccess::undo(window);
    }
    QApplication::processEvents();
    CHECK(cancelled);
    CHECK(std::as_const(document).layers().size() == layers_before);
    CHECK(document.active_layer_id() == shape_id);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before);
    const auto* shape_after = std::as_const(document).find_layer(shape_id)->vector_shape();
    CHECK(shape_after->path == shape_before.path);
    CHECK(shape_after->fill == shape_before.fill);
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), inside_before, 2));
    CHECK(color_close(canvas_pixel(*canvas, QPoint(700, 360)), outside_before, 2));
  }
}

// GitHub #710: the Gradient tool's Fill Layer mode builds its layer the same way. A drag
// with a solid shape layer active adds a Gradient Fill layer over the whole canvas.
void ui_gradient_tool_fill_layer_drag_spans_canvas_with_shape_layer_active() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto shape_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
  CHECK(std::as_const(document).find_layer(shape_id)->vector_shape()->fill.kind == patchy::VectorFillKind::Solid);
  const auto layers_before = std::as_const(document).layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Gradient);
  canvas->set_gradient_tool_mode(patchy::ui::GradientToolMode::FillLayer);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(350, 300)),
       canvas->widget_position_for_document_point(QPoint(650, 300)));
  QApplication::processEvents();

  CHECK(std::as_const(document).layers().size() == layers_before + 1);
  const auto active = document.active_layer_id();
  CHECK(active.has_value() && *active != shape_id);
  const auto* layer = std::as_const(document).find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(patchy::layer_is_fill_layer(*layer));
  CHECK(layer->vector_shape()->path.empty());
  CHECK(layer->vector_shape()->fill.kind == patchy::VectorFillKind::Gradient);
}

// A work path targeted in the Paths panel still clips a new Gradient Fill layer, also
// while a shape layer is the active layer: the fill takes the work path, not the shape's.
void ui_new_gradient_fill_layer_clips_to_targeted_work_path() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_primary_color(QColor(200, 30, 40));
  canvas->set_secondary_color(QColor(20, 60, 210));
  const auto shape_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)

  // A Path-mode rect drag creates AND targets the work path.
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  shape_drag(*canvas, QPoint(400, 300), QPoint(600, 420));
  CHECK(document.active_layer_id() == shape_id);
  CHECK(canvas->active_document_path().has_value());
  CHECK(canvas->panel_path_targeted());

  QString title;
  when_dialog_visible(QStringLiteral("shapeAppearanceDialog"), [&](QDialog& dialog) {
    title = dialog.windowTitle();
    dialog.accept();
  });
  window.findChild<QAction*>(QStringLiteral("layerNewGradientFillAction"))->trigger();
  open_new_fill_layer_dialog(window);
  QApplication::processEvents();

  CHECK(title == QStringLiteral("Shape Appearance"));
  const auto active = document.active_layer_id();
  CHECK(active.has_value() && *active != shape_id);
  const auto* layer = std::as_const(document).find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Gradient Fill 1");
  CHECK(!patchy::layer_is_fill_layer(*layer));
  const auto& path = layer->vector_shape()->path;
  CHECK(path.subpaths.size() == 1);
  CHECK(path.subpaths[0].anchors.size() == 4);
  CHECK(std::abs(path.subpaths[0].anchors[0].anchor_x - 400.0) <= 0.5);
  // Clipped to the work path: paint inside it, the white Background beside it.
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(500, 360)), Qt::white, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(700, 360)), Qt::white, 8));
}

// Built-in gradient preset ids (src/core/gradient_presets.cpp, persisted).
const QString kForegroundToBackgroundId = QStringLiteral("6b31e700-0001-4f15-9d31-200000000001");
const QString kForegroundToTransparentId = QStringLiteral("6b31e700-0002-4f15-9d31-200000000002");
const QString kBlackToWhiteId = QStringLiteral("6b31e700-0003-4f15-9d31-200000000003");

// GitHub #578 and #582: Layer > New Fill Layer > Gradient opens Shape Appearance on
// the new layer's Foreground to Background gradient with that preset selected, even on
// the default black and white where Black to White draws the same, and on any other
// pair. A fill layer without a path shows only its Fill section, sized to fit, and its
// type switches between Solid Color, Gradient and Pattern but not to No Fill. A shape
// layer keeps every section.
void ui_new_gradient_fill_layer_selects_its_preset_and_shows_only_fill() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  int fill_only_width = 0;
  int fill_dialogs = 0;
  const auto check_fill_dialog = [&](const char* artifact) {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillGradientCombo"));
    auto* kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    CHECK(combo != nullptr && kind != nullptr);
    if (combo == nullptr || kind == nullptr) return;
    CHECK(combo->currentData().toString() == kForegroundToBackgroundId);
    CHECK(combo->findData(QString()) < 0);  // no Custom row
    CHECK(combo->isVisibleTo(dialog) && kind->isVisibleTo(dialog));
    CHECK(kind->count() == 3);
    CHECK(kind->findData(static_cast<int>(patchy::VectorFillKind::None)) < 0);
    for (const char* hidden : {"shapeStrokeWidthSpin", "shapeFeatherSpin", "shapeDensitySpin",
                               "shapeAppearanceRightColumn"}) {
      auto* widget = dialog->findChild<QWidget*>(QLatin1String(hidden));
      CHECK(widget != nullptr && !widget->isVisibleTo(dialog));
    }
    auto* scroll = dialog->findChild<QScrollArea*>(QStringLiteral("shapeAppearanceScroll"));
    CHECK(scroll != nullptr && !scroll->verticalScrollBar()->isVisible());
    fill_only_width = dialog->width();
    save_widget_artifact(artifact, *dialog);
    ++fill_dialogs;
    dialog->accept();
  };
  for (const auto& [foreground, background] :
       {std::pair{QColor(Qt::black), QColor(Qt::white)}, std::pair{QColor(200, 30, 40), QColor(20, 60, 210)}}) {
    canvas->set_primary_color(foreground);
    canvas->set_secondary_color(background);
    const bool defaults = foreground == QColor(Qt::black);
    QTimer::singleShot(0, [&, defaults] {
      check_fill_dialog(defaults ? "issue578_new_gradient_fill_default_colors" : "issue578_new_gradient_fill");
    });
    window.findChild<QAction*>(QStringLiteral("layerNewGradientFillAction"))->trigger();
    open_new_fill_layer_dialog(window);
    QApplication::processEvents();
  }
  // Editing the layer later shows the same preset.
  QTimer::singleShot(0, [&] { check_fill_dialog("issue582_gradient_fill_layer_appearance"); });
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(fill_dialogs == 3);

  make_rect_shape_layer(window, *canvas);
  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) return;
    auto* kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    CHECK(kind != nullptr && kind->findData(static_cast<int>(patchy::VectorFillKind::None)) >= 0);
    for (const char* shown : {"shapeStrokeWidthSpin", "shapeFeatherSpin", "shapeAppearanceLeftColumn",
                              "shapeAppearanceRightColumn"}) {
      auto* widget = dialog->findChild<QWidget*>(QLatin1String(shown));
      CHECK(widget != nullptr && widget->isVisibleTo(dialog));
    }
    CHECK(dialog->width() > fill_only_width);
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

// GitHub #579: Shape Appearance opens with the fill and stroke Gradient lists on the
// preset the layer's gradient came from (a built-in, a user preset, a Foreground/
// Background preset resolved in the current colors) or, when it matches none, on a
// Custom row that holds the layer's own gradient and restores it after trying presets.
// The rows draw Foreground/Background stops in the current colors (#581).
void ui_shape_appearance_gradient_lists_select_the_matching_preset() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::GradientLibrary library(directory.filePath(QStringLiteral("gradients")));
  CHECK(library.restore_default_gradients() > 0);
  patchy::GradientDefinition user;
  user.color_stops = {patchy::GradientColorStop{0.0F, {20, 160, 60}, 0.5F},
                      patchy::GradientColorStop{1.0F, {240, 220, 20}, 0.5F}};
  user.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F}, patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  const auto user_id = library.add_gradient(QStringLiteral("My Ramp"), user);
  CHECK(!user_id.isEmpty());
  const patchy::RgbColor foreground{200, 30, 40};
  const patchy::RgbColor background{20, 60, 210};
  const auto preset = [&](const QString& id) {
    const auto* entry = library.find_entry(id);
    CHECK(entry != nullptr);
    return entry != nullptr ? patchy::ui::resolve_gradient_definition(entry->definition, foreground, background)
                            : patchy::GradientDefinition{};
  };
  patchy::GradientDefinition custom;
  custom.color_stops = {patchy::GradientColorStop{0.0F, {10, 10, 10}, 0.5F},
                        patchy::GradientColorStop{0.4F, {250, 120, 0}, 0.5F},
                        patchy::GradientColorStop{1.0F, {255, 255, 255}, 0.5F}};
  custom.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F}, patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  struct Case {
    patchy::GradientDefinition fill;
    patchy::GradientDefinition stroke;
    QString fill_id;  // empty: the Custom row
    QString stroke_id;
  };
  // A PSD round trip moves locations by 4096ths and keeps its own name; that still matches.
  auto imported_user = user;
  imported_user.name = "Imported";
  imported_user.color_stops.back().location = 4095.0F / 4096.0F + 1.0F / 8192.0F;
  const std::vector<Case> cases{
      {preset(kBlackToWhiteId), preset(user_id), kBlackToWhiteId, user_id},
      {custom, preset(kForegroundToTransparentId), QString(), kForegroundToTransparentId},
      {preset(kForegroundToBackgroundId), custom, kForegroundToBackgroundId, QString()},
      {imported_user, imported_user, user_id, user_id},
  };
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto& item = cases[index];
    patchy::ui::ShapeAppearanceSettings initial;
    initial.fill.kind = patchy::VectorFillKind::Gradient;
    static_cast<patchy::GradientDefinition&>(initial.fill.gradient) = item.fill;
    initial.stroke.enabled = true;
    initial.stroke.width = 4;
    initial.stroke.content.kind = patchy::VectorFillKind::Gradient;
    static_cast<patchy::GradientDefinition&>(initial.stroke.content.gradient) = item.stroke;
    bool checked = false;
    QTimer::singleShot(0, [&] {
      try {
        auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
        CHECK(dialog != nullptr);
        if (dialog == nullptr) return;
        auto* fill_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillGradientCombo"));
        auto* stroke_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeGradientCombo"));
        CHECK(fill_combo != nullptr && stroke_combo != nullptr);
        if (fill_combo == nullptr || stroke_combo == nullptr) return;
        for (const auto& [combo, id] :
             {std::pair{fill_combo, item.fill_id}, std::pair{stroke_combo, item.stroke_id}}) {
          CHECK(combo->currentData().toString() == id);
          if (id.isEmpty()) {
            CHECK(combo->currentIndex() == 0);
            CHECK(combo->currentText() == QObject::tr("Custom"));
          } else {
            CHECK(combo->findData(QString()) < 0);
          }
        }
        if (index == 1) {
          // The Foreground to Background row shows the current colors.
          const auto row = fill_combo->findData(kForegroundToBackgroundId);
          const auto icon = fill_combo->itemIcon(row).pixmap(QSize(112, 28)).toImage();
          CHECK(color_close(icon.pixelColor(1, icon.height() / 2), QColor(200, 30, 40), 12));
          CHECK(color_close(icon.pixelColor(icon.width() - 2, icon.height() / 2), QColor(20, 60, 210), 12));
          fill_combo->showPopup();
          QApplication::processEvents();
          save_widget_artifact("issue581_shape_appearance_gradient_list", *fill_combo->view()->window());
          fill_combo->hidePopup();
          // Trying a preset, then Custom again, restores the layer's gradient.
          fill_combo->setCurrentIndex(fill_combo->findData(kBlackToWhiteId));
          fill_combo->setCurrentIndex(0);
        }
        checked = true;
        dialog->accept();
      } catch (...) {
        patchy::ui::unwind_non_modal_dialog_loop(std::current_exception());
      }
    });
    const auto edited = patchy::ui::request_shape_appearance_settings(nullptr, {}, initial, {}, &library, nullptr,
                                                                      nullptr, foreground, background);
    CHECK(checked);
    CHECK(edited.has_value());
    if (edited.has_value()) {
      CHECK(edited->fill.gradient.color_stops == initial.fill.gradient.color_stops);
      CHECK(edited->stroke.content.gradient.color_stops == initial.stroke.content.gradient.color_stops);
    }
  }
}

// GitHub #552 follow-up: the fill and stroke Gradient rows have a Manage... button
// beside the list that opens the Gradient Manager on the current gradient (so New
// from Current can save it). Afterwards the list is rebuilt: a preset added there
// appears and is selected when it matches the paint, and Use Gradient picks a
// preset like the list does.
void ui_shape_appearance_gradient_manage_buttons_open_the_manager() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::GradientLibrary library(directory.filePath(QStringLiteral("gradients")));
  CHECK(library.restore_default_gradients() > 0);
  patchy::GradientDefinition user;
  user.color_stops = {patchy::GradientColorStop{0.0F, {20, 160, 60}, 0.5F},
                      patchy::GradientColorStop{1.0F, {240, 220, 20}, 0.5F}};
  user.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F}, patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  const auto user_id = library.add_gradient(QStringLiteral("My Ramp"), user);
  CHECK(!user_id.isEmpty());
  patchy::GradientDefinition custom;
  custom.color_stops = {patchy::GradientColorStop{0.0F, {10, 10, 10}, 0.5F},
                        patchy::GradientColorStop{0.4F, {250, 120, 0}, 0.5F},
                        patchy::GradientColorStop{1.0F, {255, 255, 255}, 0.5F}};
  custom.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F}, patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  const patchy::RgbColor foreground{200, 30, 40};
  const patchy::RgbColor background{20, 60, 210};
  const auto* black_white = library.find_entry(kBlackToWhiteId);
  CHECK(black_white != nullptr);
  if (black_white == nullptr) return;
  patchy::ui::ShapeAppearanceSettings initial;
  initial.fill.kind = patchy::VectorFillKind::Gradient;
  static_cast<patchy::GradientDefinition&>(initial.fill.gradient) = custom;
  initial.stroke.enabled = true;
  initial.stroke.width = 6;
  initial.stroke.content.kind = patchy::VectorFillKind::Gradient;
  static_cast<patchy::GradientDefinition&>(initial.stroke.content.gradient) =
      patchy::ui::resolve_gradient_definition(black_white->definition, foreground, background);
  QString saved_id;
  int managers = 0;
  bool checked = false;
  QTimer::singleShot(0, [&] {
    try {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) return;
      auto* fill_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillGradientCombo"));
      auto* stroke_combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeGradientCombo"));
      auto* fill_manage = dialog->findChild<QPushButton*>(QStringLiteral("shapeFillGradientManageButton"));
      auto* stroke_manage = dialog->findChild<QPushButton*>(QStringLiteral("shapeStrokeGradientManageButton"));
      CHECK(fill_combo != nullptr && stroke_combo != nullptr && fill_manage != nullptr && stroke_manage != nullptr);
      if (fill_combo == nullptr || stroke_combo == nullptr || fill_manage == nullptr || stroke_manage == nullptr) {
        return;
      }
      // Each button sits right of its list on the same row, labeled and enabled.
      for (const auto& [combo, manage] :
           {std::pair{fill_combo, fill_manage}, std::pair{stroke_combo, stroke_manage}}) {
        CHECK(manage->isVisibleTo(dialog) && manage->isEnabled());
        CHECK(!manage->toolTip().isEmpty() && !manage->accessibleName().isEmpty());
        CHECK(combo->parentWidget() == manage->parentWidget());
        const QRect combo_rect(combo->mapTo(dialog, QPoint(0, 0)), combo->size());
        const QRect manage_rect(manage->mapTo(dialog, QPoint(0, 0)), manage->size());
        CHECK(manage_rect.left() >= combo_rect.right());
        CHECK(manage_rect.center().y() >= combo_rect.top() && manage_rect.center().y() <= combo_rect.bottom());
      }
      CHECK(fill_combo->currentData().toString().isEmpty());  // Custom
      CHECK(stroke_combo->currentData().toString() == kBlackToWhiteId);
      save_widget_artifact("issue552_shape_appearance_gradient_manage", *dialog);

      // Fill: the manager opens on the custom gradient; a preset saved from it
      // shows in the list afterwards and is the one selected.
      QTimer::singleShot(0, guarded([&] {
        auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("gradientManagerDialog")));
        CHECK(manager != nullptr);
        if (manager == nullptr) return;
        ++managers;
        auto* new_current = manager->findChild<QPushButton*>(QStringLiteral("gradientManagerNewButton"));
        CHECK(new_current != nullptr && new_current->isEnabled());
        saved_id = library.add_gradient(QStringLiteral("Saved Ramp"), custom);
        manager->reject();
      }));
      fill_manage->click();
      QApplication::processEvents();
      CHECK(!saved_id.isEmpty());
      CHECK(fill_combo->findData(saved_id) >= 0);
      CHECK(fill_combo->currentData().toString() == saved_id);
      CHECK(stroke_combo->findData(saved_id) < 0);  // the other list refreshes on its own Manage

      // Stroke: Use Gradient picks My Ramp; the list shows it and the stroke takes it.
      QTimer::singleShot(0, guarded([&] {
        auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("gradientManagerDialog")));
        CHECK(manager != nullptr);
        if (manager == nullptr) return;
        ++managers;
        auto* tree = manager->findChild<QTreeWidget*>(QStringLiteral("gradientManagerTree"));
        auto* use = manager->findChild<QPushButton*>(QStringLiteral("gradientManagerUseButton"));
        CHECK(tree != nullptr && use != nullptr);
        if (tree == nullptr || use == nullptr) return;
        QTreeWidgetItem* found = nullptr;
        std::function<void(QTreeWidgetItem*)> visit = [&](QTreeWidgetItem* item) {
          if (item->data(0, Qt::UserRole).toString() == user_id) found = item;
          for (int child = 0; child < item->childCount(); ++child) visit(item->child(child));
        };
        for (int top = 0; top < tree->topLevelItemCount(); ++top) visit(tree->topLevelItem(top));
        CHECK(found != nullptr);
        if (found != nullptr) tree->setCurrentItem(found);
        use->click();
      }));
      stroke_manage->click();
      QApplication::processEvents();
      CHECK(stroke_combo->currentData().toString() == user_id);
      CHECK(stroke_combo->findData(saved_id) >= 0);
      checked = true;
      dialog->accept();
    } catch (...) {
      patchy::ui::unwind_non_modal_dialog_loop(std::current_exception());
    }
  });
  const auto edited = patchy::ui::request_shape_appearance_settings(nullptr, {}, initial, {}, &library, nullptr,
                                                                    nullptr, foreground, background);
  CHECK(checked);
  CHECK(managers == 2);
  CHECK(edited.has_value());
  if (edited.has_value()) {
    CHECK(edited->fill.gradient.color_stops == custom.color_stops);
    CHECK(edited->stroke.content.gradient.color_stops == user.color_stops);
  }
}

// GitHub #581: gradient preset previews draw Foreground/Background stops in the
// current colors and alpha over the transparency checkerboard, and follow a color
// change; previews without such stops are not redrawn.
void ui_gradient_preset_thumbnails_follow_the_current_colors() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::GradientLibrary library(directory.filePath(QStringLiteral("gradients")));
  CHECK(library.restore_default_gradients() > 0);
  const auto* to_transparent = library.find_entry(kForegroundToTransparentId);
  const auto* black_white = library.find_entry(kBlackToWhiteId);
  CHECK(to_transparent != nullptr && black_white != nullptr);
  if (to_transparent == nullptr || black_white == nullptr) return;
  const auto black_white_key = black_white->thumbnail.cacheKey();
  const auto check_thumbnail = [&](QColor foreground) {
    const auto image = to_transparent->thumbnail.toImage();
    CHECK(color_close(image.pixelColor(0, image.height() / 2), foreground, 4));
    // The transparent end is the checkerboard: both its squares, no paint.
    const int x = image.width() - 1;
    QSet<QRgb> squares;
    for (int y = 0; y < image.height(); ++y) squares.insert(image.pixel(x, y) & 0xffffffU);
    CHECK(squares.size() == 2);
    CHECK(squares.contains(patchy::ui::checkerboard_dark_square().rgb() & 0xffffffU));
    CHECK(squares.contains(patchy::ui::checkerboard_light_square().rgb() & 0xffffffU));
  };
  library.set_preview_colors({{200, 30, 40}, {20, 60, 210}});
  check_thumbnail(QColor(200, 30, 40));
  library.set_preview_colors({{30, 170, 60}, {20, 60, 210}});
  check_thumbnail(QColor(30, 170, 60));
  CHECK(black_white->thumbnail.cacheKey() == black_white_key);

  // The Gradient Manager's list and its large preview use them too.
  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("gradientManagerDialog")));
    CHECK(manager != nullptr);
    if (manager == nullptr) return;
    auto* preview = manager->findChild<QLabel*>(QStringLiteral("gradientManagerPreview"));
    CHECK(preview != nullptr);
    if (preview != nullptr) {
      const auto image = preview->pixmap().toImage();
      CHECK(color_close(image.pixelColor(0, image.height() / 2), QColor(30, 170, 60), 4));
    }
    save_widget_artifact("issue581_gradient_manager_previews", *manager);
    checked = true;
    manager->reject();
  }));
  (void)patchy::ui::request_gradient_manager(nullptr, library, kForegroundToTransparentId);
  CHECK(checked);
}

void ui_pen_hover_shows_context_cursor_badges() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);

  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  canvas->setFocus();
  // Cursor state is driven by hover moves carrying the event's own modifiers
  // (the offscreen platform never clears the global keyboard state).
  const auto hover = [&](QPoint document_point, Qt::KeyboardModifiers modifiers) {
    send_mouse(*canvas, QEvent::MouseMove,
               canvas->widget_position_for_document_point(document_point), Qt::NoButton,
               Qt::NoButton, modifiers);
    return canvas->cursor();
  };

  const auto plain = hover(QPoint(500, 400), Qt::NoModifier);
  CHECK(plain.shape() == Qt::BitmapCursor);
  CHECK(plain.hotSpot() == QPoint(10, 10));
  const auto plain_image = plain.pixmap().toImage();

  const auto add = hover(QPoint(200, 100), Qt::NoModifier);  // top-edge segment
  CHECK(add.shape() == Qt::BitmapCursor);
  const auto add_image = add.pixmap().toImage();
  CHECK(add_image != plain_image);

  const auto del = hover(QPoint(100, 100), Qt::NoModifier);  // anchor
  const auto delete_image = del.pixmap().toImage();
  CHECK(delete_image != plain_image);
  CHECK(delete_image != add_image);

  const auto convert = hover(QPoint(100, 100), Qt::AltModifier);  // Alt over anchor
  const auto convert_image = convert.pixmap().toImage();
  CHECK(convert_image != delete_image);
  CHECK(convert_image != plain_image);

  // Ctrl with a stationary pointer flips to the temporary Direct Select arrow
  // and back on release (the folded-modifier filter path).
  hover(QPoint(500, 400), Qt::NoModifier);
  send_key_press(*canvas, Qt::Key_Control, Qt::NoModifier);
  CHECK(canvas->cursor().pixmap().toImage() == patchy::ui::direct_select_cursor().pixmap().toImage());
  send_key_release(*canvas, Qt::Key_Control, Qt::ControlModifier);
  CHECK(canvas->cursor().shape() == Qt::BitmapCursor);

  // Mid-session, hovering the first anchor advertises the close action.
  pen_click(*canvas, QPoint(500, 300));
  pen_click(*canvas, QPoint(650, 300));
  pen_click(*canvas, QPoint(575, 420));
  CHECK(canvas->pen_session_active());
  const auto close = hover(QPoint(500, 300), Qt::NoModifier);
  const auto close_image = close.pixmap().toImage();
  CHECK(close_image != plain_image);
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_pen_ctrl_drag_direct_selects_committed_anchor_then_draws() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  // Ctrl+click on an anchor selects it - it must never delete (the plain-click
  // pen behavior) or start a session.
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(100, 100)), Qt::ControlModifier);
  QApplication::processEvents();
  auto* layer = document.find_layer(layer_id);
  CHECK(layer->vector_shape()->path.subpaths[0].anchors.size() == 4);
  CHECK(canvas->path_edit_has_selection());
  CHECK(!canvas->pen_session_active());

  // Ctrl+drag moves the anchor with Direct Select semantics.
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(60, 70)), Qt::ControlModifier);
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  const auto* content = layer->vector_shape();
  CHECK(content->path.subpaths[0].anchors.size() == 4);
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_x - 60.0) < 1.0);
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_y - 70.0) < 1.0);
  CHECK(content->origination.empty());
  CHECK(!canvas->pen_session_active());

  // Releasing Ctrl leaves the Pen drawing as usual.
  pen_click(*canvas, QPoint(600, 80));
  CHECK(canvas->pen_session_active());
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();

  // The whole Ctrl-drag is one history entry.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  CHECK(std::abs(layer->vector_shape()->path.subpaths[0].anchors[0].anchor_x - 100.0) < 0.5);
  CHECK(layer->vector_shape()->origination.size() == 1);
}

void ui_pen_ctrl_drag_moves_in_progress_session_anchor() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path

  pen_click(*canvas, QPoint(100, 100));
  pen_click(*canvas, QPoint(300, 100));
  pen_click(*canvas, QPoint(200, 250));
  CHECK(canvas->pen_session_active());

  // Ctrl+drag the middle anchor of the in-progress path; the session survives
  // and no anchor is added.
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(300, 100)),
       canvas->widget_position_for_document_point(QPoint(340, 140)), Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(canvas->pen_session_active());

  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->pen_session_active());
  const auto* work = document.work_path();
  CHECK(work != nullptr);
  CHECK(work->path().subpaths.size() == 1);
  const auto& anchors = work->path().subpaths[0].anchors;
  CHECK(anchors.size() == 3);
  CHECK(std::abs(anchors[1].anchor_x - 340.0) < 1.5);
  CHECK(std::abs(anchors[1].anchor_y - 140.0) < 1.5);
  // The handles rode along with the anchor.
  CHECK(std::abs(anchors[1].in_x - 340.0) < 1.5);
  CHECK(std::abs(anchors[1].out_x - 340.0) < 1.5);
}

// Ctrl with a shape tool is a temporary Path Select (GitHub issue 312): the arrow
// cursor, click or marquee selects and deselects whole shapes, a drag moves the
// selected shape as one undo step, and the next plain drag draws again.
void ui_shape_tool_ctrl_acts_as_path_select() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto first_id = make_rect_shape_layer(window, *canvas);  // 100,100 - 300,220
  shape_drag(*canvas, QPoint(400, 300), QPoint(500, 380));
  const auto second_id = document.active_layer_id();
  CHECK(second_id.has_value() && *second_id != first_id);
  const auto layer_count = document.layers().size();
  canvas->setFocus();

  const auto widget = [&](QPoint document_point) {
    return canvas->widget_position_for_document_point(document_point);
  };
  const auto ctrl_drag = [&](QPoint from, QPoint to) {
    drag(*canvas, widget(from), widget(to), Qt::ControlModifier);
    QApplication::processEvents();
  };
  const auto path_select_image = patchy::ui::path_select_cursor().pixmap().toImage();

  // Ctrl with a stationary pointer shows the Path Select arrow, and releasing it
  // gives the drawing cursor back.
  send_mouse(*canvas, QEvent::MouseMove, widget(QPoint(600, 450)), Qt::NoButton, Qt::NoButton,
             Qt::NoModifier);
  const auto drawing_image = canvas->cursor().pixmap().toImage();
  CHECK(drawing_image != path_select_image);
  send_key_press(*canvas, Qt::Key_Control, Qt::NoModifier);
  CHECK(canvas->cursor().pixmap().toImage() == path_select_image);
  send_key_release(*canvas, Qt::Key_Control, Qt::ControlModifier);
  CHECK(canvas->cursor().pixmap().toImage() == drawing_image);
  // A hover move carrying Ctrl shows it too.
  send_mouse(*canvas, QEvent::MouseMove, widget(QPoint(610, 450)), Qt::NoButton, Qt::NoButton,
             Qt::ControlModifier);
  CHECK(canvas->cursor().pixmap().toImage() == path_select_image);
  send_mouse(*canvas, QEvent::MouseMove, widget(QPoint(600, 450)), Qt::NoButton, Qt::NoButton,
             Qt::NoModifier);

  // Ctrl+click inside the other shape picks its layer and selects the shape; nothing is drawn.
  ctrl_drag(QPoint(200, 160), QPoint(200, 160));
  CHECK(document.active_layer_id() == first_id);
  CHECK(canvas->path_edit_has_selection());
  CHECK(document.layers().size() == layer_count);
  CHECK(document.find_layer(first_id)->vector_shape()->path.subpaths.size() == 1);
  save_widget_artifact("ui_shape_tool_ctrl_acts_as_path_select", window);

  // Ctrl+click on empty canvas deselects.
  ctrl_drag(QPoint(650, 80), QPoint(650, 80));
  CHECK(!canvas->path_edit_has_selection());

  // A Ctrl marquee touching the shape selects it.
  ctrl_drag(QPoint(50, 50), QPoint(150, 150));
  CHECK(canvas->path_edit_has_selection());
  ctrl_drag(QPoint(650, 80), QPoint(650, 80));
  CHECK(!canvas->path_edit_has_selection());

  // Ctrl+drag on the shape moves it by (50, 30).
  ctrl_drag(QPoint(200, 160), QPoint(250, 190));
  const auto* content = document.find_layer(first_id)->vector_shape();
  CHECK(content->path.subpaths.size() == 1);
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_x - 150.0) < 1.0);
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_y - 130.0) < 1.0);
  CHECK(document.layers().size() == layer_count);

  // The move is one history entry.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  content = document.find_layer(first_id)->vector_shape();
  CHECK(std::abs(content->path.subpaths[0].anchors[0].anchor_x - 100.0) < 0.5);
  CHECK(document.layers().size() == layer_count);

  // Without Ctrl the tool draws a new shape layer again.
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(420, 60), QPoint(520, 140));
  CHECK(document.layers().size() == layer_count + 1);
}

// Ctrl+Alt-drag with a shape tool duplicates the shape like Path Select's Alt-drag
// (GitHub issue 312): the copy joins the same shape layer, paints with its fill and
// stroke like the original, and one Undo removes it.
void ui_shape_tool_ctrl_alt_drag_duplicates_a_filled_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_view_zoom_centered(1.0);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  shape_drag(*canvas, QPoint(420, 300), QPoint(520, 380));  // another layer is active
  const auto second_id = document.active_layer_id();
  CHECK(second_id.has_value());
  const auto layer_count = document.layers().size();
  patchy::LayerId first_id{};
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.vector_shape() != nullptr && layer.id() != *second_id) {
      first_id = layer.id();
    }
  }
  const auto alpha_at = [&](QPoint point) {
    const auto* layer = std::as_const(document).find_layer(first_id);
    CHECK(layer != nullptr);
    const auto bounds = layer->bounds();
    const QPoint local(point.x() - bounds.x, point.y() - bounds.y);
    const auto& pixels = layer->pixels();
    if (local.x() < 0 || local.y() < 0 || local.x() >= pixels.width() || local.y() >= pixels.height() ||
        pixels.format().channels < 4) {
      return 0;
    }
    return static_cast<int>(pixels.pixel(local.x(), local.y())[3]);
  };
  const auto canvas_color_at = [&](QPoint point) {
    return canvas->grab().toImage().pixelColor(canvas->widget_position_for_document_point(point));
  };
  const auto original_color = canvas_color_at(QPoint(200, 160));
  const auto background_color = canvas_color_at(QPoint(340, 290));
  CHECK(original_color != background_color);
  canvas->setFocus();

  // Ctrl+Alt-drag from inside the first rectangle by (60, 80).
  const auto start = canvas->widget_position_for_document_point(QPoint(200, 160));
  const auto end = canvas->widget_position_for_document_point(QPoint(260, 240));
  const auto modifiers = Qt::ControlModifier | Qt::AltModifier;
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, modifiers);
  send_mouse(*canvas, QEvent::MouseMove, (start + end) / 2, Qt::NoButton, Qt::LeftButton, modifiers);
  send_mouse(*canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, modifiers);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, modifiers);
  QApplication::processEvents();
  save_widget_artifact("ui_shape_tool_ctrl_alt_drag_duplicates_a_filled_shape", window);

  CHECK(document.layers().size() == layer_count);
  CHECK(document.active_layer_id() == first_id);
  const auto* content = std::as_const(document).find_layer(first_id)->vector_shape();
  CHECK(content != nullptr && content->path.subpaths.size() == 2);
  if (content == nullptr || content->path.subpaths.size() != 2) {
    return;
  }
  CHECK(content->path.subpaths[0].shape_group != content->path.subpaths[1].shape_group);
  CHECK(content->path.subpaths[1].op == content->path.subpaths[0].op);
  // The copy sits the drag (60, 80) away from the original. Measured from the original, not from fixed
  // coordinates: after earlier tests in the full suite the drawn rectangle can land a pixel or two off (100,100).
  const auto& original_anchor = content->path.subpaths[0].anchors[0];
  CHECK(std::abs(content->path.subpaths[1].anchors[0].anchor_x - (original_anchor.anchor_x + 60.0)) < 1.0);
  CHECK(std::abs(content->path.subpaths[1].anchors[0].anchor_y - (original_anchor.anchor_y + 80.0)) < 1.0);
  CHECK(document.work_path() == nullptr || document.work_path()->path().subpaths.empty());
  // The copy (160,180)-(360,300) paints like the original, in the layer and on the canvas.
  CHECK(alpha_at(QPoint(340, 290)) > 200);
  CHECK(alpha_at(QPoint(200, 160)) > 200);
  CHECK(canvas_color_at(QPoint(340, 290)) == original_color);

  // One Undo removes the copy.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(std::as_const(document).find_layer(first_id)->vector_shape()->path.subpaths.size() == 1);
  CHECK(alpha_at(QPoint(340, 290)) == 0);
  CHECK(canvas_color_at(QPoint(340, 290)) == background_color);
  CHECK(document.layers().size() == layer_count);
}

// Shift held at a shape tool's press adds that one shape to the targeted shape layer, even
// a different kind of shape (GitHub issue 313); the drag still constrains, the options-bar
// Combine setting stays New Layer, and the add is one undo step.
void ui_shape_tool_shift_press_adds_to_shape_layer() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* combine_combo = window.findChild<QComboBox*>(QStringLiteral("vectorCombineCombo"));
  CHECK(combine_combo != nullptr);
  const auto layers_at_start = document.layers().size();
  const auto bounds_of = [](const patchy::PathSubpath& subpath) {
    double left = 1e9;
    double top = 1e9;
    double right = -1e9;
    double bottom = -1e9;
    for (const auto& anchor : subpath.anchors) {
      left = std::min(left, anchor.anchor_x);
      top = std::min(top, anchor.anchor_y);
      right = std::max(right, anchor.anchor_x);
      bottom = std::max(bottom, anchor.anchor_y);
    }
    return QRectF(QPointF(left, top), QPointF(right, bottom));
  };

  // No shape layer targeted: Shift at the press makes a new layer as before, constrained.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(300, 220)), Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_at_start + 1);
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  {
    const auto& path = document.find_layer(*layer_id)->vector_shape()->path;
    CHECK(path.subpaths.size() == 1);
    const auto square = bounds_of(path.subpaths[0]);
    CHECK(square.width() > 50.0);
    CHECK(std::abs(square.width() - square.height()) < 1.0);
  }

  // The shape layer is targeted: Shift at an Ellipse press adds a circle to it.
  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  CHECK(combine_combo->currentIndex() == 0);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(400, 250)),
       canvas->widget_position_for_document_point(QPoint(520, 320)), Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_at_start + 1);
  CHECK(document.active_layer_id() == layer_id);
  {
    const auto* content = document.find_layer(*layer_id)->vector_shape();
    CHECK(content->path.subpaths.size() == 2);
    CHECK(content->path.subpaths[1].op == patchy::PathCombineOp::Add);
    CHECK(content->path.subpaths[1].shape_group != content->path.subpaths[0].shape_group);
    const auto circle = bounds_of(content->path.subpaths[1]);
    CHECK(circle.left() >= 399.0);
    CHECK(std::abs(circle.width() - circle.height()) < 1.0);
    CHECK(content->origination.size() == 2);
    CHECK(content->origination[1].kind == patchy::LiveShapeKind::Ellipse);
  }
  CHECK(combine_combo->currentIndex() == 0);
  save_widget_artifact("ui_shape_tool_shift_press_adds_to_shape_layer", window);

  // One undo step takes the added shape back off the layer.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_at_start + 1);
  CHECK(document.find_layer(*layer_id)->vector_shape()->path.subpaths.size() == 1);

  // The Combine setting never changed: a plain drag still makes a new layer.
  shape_drag(*canvas, QPoint(400, 250), QPoint(520, 320));
  CHECK(document.layers().size() == layers_at_start + 2);
  CHECK(document.find_layer(*layer_id)->vector_shape()->path.subpaths.size() == 1);
}

void ui_pen_session_start_shows_hint_message() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto hint = patchy::ui::resolve_modifier_names(QStringLiteral(
      "Click to add points, drag for curves; Shift keeps 45 degrees. Click the first point to close; "
      "Enter or %CTRL%+click away ends an open path; Esc cancels."));

  make_rect_shape_layer(window, *canvas);
  canvas->set_tool(patchy::ui::CanvasTool::Pen);
  // Editing the existing path (add anchor on the top edge) is not a session:
  // no hint appears.
  pen_click(*canvas, QPoint(200, 100));
  CHECK(!canvas->pen_session_active());
  CHECK(window.statusBar()->currentMessage() != hint);

  // The first anchor of a new path shows the hint once.
  pen_click(*canvas, QPoint(600, 400));
  CHECK(canvas->pen_session_active());
  CHECK(window.statusBar()->currentMessage() == hint);
  pen_click(*canvas, QPoint(700, 400));
  CHECK(window.statusBar()->currentMessage() == hint);
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_vector_mode_combo_disables_pixels_for_vector_only_tools() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  auto* model = qobject_cast<QStandardItemModel*>(mode_combo->model());
  CHECK(model != nullptr);

  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  mode_combo->setCurrentIndex(2);  // Pixels, the app-wide persisted mode
  QApplication::processEvents();
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Pixels);

  // The Pen never rasterizes: Pixels greys out and the combo displays the
  // effective mode (Path) without rewriting the setting.
  require_action(window, "toolPenAction")->trigger();
  QApplication::processEvents();
  CHECK(mode_combo->currentIndex() == 1);
  CHECK(!model->item(2)->isEnabled());
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Pixels);

  // Pen commits land on the work path, matching the displayed mode.
  pen_click(*canvas, QPoint(100, 100));
  pen_click(*canvas, QPoint(300, 100));
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  const auto* work = document.work_path();
  CHECK(work != nullptr);
  CHECK(work->path().subpaths.size() == 1);

  // A raster-capable shape tool shows the real setting again.
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  CHECK(mode_combo->currentIndex() == 2);
  CHECK(model->item(2)->isEnabled());
}

void ui_layer_context_menu_offers_shape_appearance_for_shape_layers() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() > 0);

  // Open the context menu on the active (shape) layer and record its actions.
  const auto collect_menu_actions = [&](QStringList& names) {
    bool saw_menu = false;
    int poll_attempts = 0;
    QTimer poller;
    QObject::connect(&poller, &QTimer::timeout, [&] {
      if (++poll_attempts > 500) {
        poller.stop();
        return;
      }
      for (auto* widget : QApplication::topLevelWidgets()) {
        auto* menu = qobject_cast<QMenu*>(widget);
        if (menu != nullptr && menu->objectName() == QStringLiteral("layerContextMenu") &&
            menu->isVisible()) {
          saw_menu = true;
          for (auto* action : menu->actions()) {
            names << action->objectName();
          }
          menu->close();
          poller.stop();
          return;
        }
      }
    });
    poller.start(10);
    QMetaObject::invokeMethod(
        &window,
        [&window, layer_list] {
          patchy::ui::MainWindowTestAccess::show_layer_context_menu(
              window, layer_list->visualItemRect(layer_list->item(0)).center());
        },
        Qt::QueuedConnection);
    QApplication::processEvents();
    for (int i = 0; i < 200 && !saw_menu && poll_attempts <= 500; ++i) {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    poller.stop();
    return saw_menu;
  };

  QStringList shape_layer_actions;
  CHECK(collect_menu_actions(shape_layer_actions));
  // Edit Layer Styles... stays first; the appearance editor rides second.
  CHECK(shape_layer_actions.indexOf(QStringLiteral("layerContextEditShapeAppearanceAction")) == 1);

  // A plain pixel layer (after undoing the shape) offers no appearance entry.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  QStringList pixel_layer_actions;
  CHECK(collect_menu_actions(pixel_layer_actions));
  CHECK(!pixel_layer_actions.contains(QStringLiteral("layerContextEditShapeAppearanceAction")));
}

void ui_paths_panel_actions_follow_row_selection() {
  // A real mouse click updates the list's CURRENT item before committing the
  // selection, so the panel must refresh its action states on selectionChanged
  // too; clicking a row used to leave Fill/Stroke/Make Selection/Delete stuck
  // disabled (and the post-open blanket enable left them wrongly enabled).
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));

  auto* list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  auto* new_action = window.findChild<QAction*>(QStringLiteral("pathNewAction"));
  auto* fill = window.findChild<QAction*>(QStringLiteral("pathFillAction"));
  auto* stroke = window.findChild<QAction*>(QStringLiteral("pathStrokeAction"));
  auto* make_selection = window.findChild<QAction*>(QStringLiteral("pathMakeSelectionAction"));
  auto* delete_action = window.findChild<QAction*>(QStringLiteral("pathDeleteAction"));
  CHECK(list != nullptr && new_action != nullptr && fill != nullptr && stroke != nullptr &&
        make_selection != nullptr && delete_action != nullptr);
  CHECK(list->count() == 1);  // the work path

  // Drawing auto-targets the work path row (Photoshop highlights it as soon
  // as you draw), so the row commands start enabled.
  CHECK(canvas->active_document_path().has_value());
  CHECK(new_action->isEnabled());
  CHECK(fill->isEnabled());
  CHECK(stroke->isEnabled());
  CHECK(make_selection->isEnabled());
  CHECK(delete_action->isEnabled());

  // Clicking the empty area below the rows deselects and disables them.
  send_mouse(*list->viewport(), QEvent::MouseButtonPress,
             QPoint(list->viewport()->width() / 2, list->viewport()->height() - 4), Qt::LeftButton,
             Qt::LeftButton);
  QApplication::processEvents();
  CHECK(!canvas->active_document_path().has_value());
  CHECK(new_action->isEnabled());
  CHECK(!fill->isEnabled());
  CHECK(!stroke->isEnabled());
  CHECK(!make_selection->isEnabled());
  CHECK(!delete_action->isEnabled());

  // A real mouse click on the row (press + release) re-enables the row
  // commands: the panel must refresh action states on selectionChanged, not
  // just currentItemChanged (the click updates the current item first).
  const auto row_rect = list->visualItemRect(list->item(0));
  send_mouse(*list->viewport(), QEvent::MouseButtonPress, row_rect.center(), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*list->viewport(), QEvent::MouseButtonRelease, row_rect.center(), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->active_document_path().has_value());
  CHECK(fill->isEnabled());
  CHECK(stroke->isEnabled());
  CHECK(make_selection->isEnabled());
  CHECK(delete_action->isEnabled());
}

// True when a pixel near the document point reads as the path-overlay accent
// (116, 192, 255) in a canvas grab: distinctly blue-leaning against the
// white/black canvas content these tests use.
bool accent_overlay_near(patchy::ui::CanvasWidget& canvas, QPoint document_point) {
  const auto image = canvas.grab().toImage();
  const auto center = canvas.widget_position_for_document_point(document_point);
  for (int dy = -3; dy <= 3; ++dy) {
    for (int dx = -3; dx <= 3; ++dx) {
      const QPoint probe(center.x() + dx, center.y() + dy);
      if (!image.rect().contains(probe)) {
        continue;
      }
      const auto color = image.pixelColor(probe);
      if (color.blue() >= 200 && color.blue() - color.red() >= 60 &&
          color.green() > color.red()) {
        return true;
      }
    }
  }
  return false;
}

// Whether accent ink runs unbroken along a vertical or horizontal document segment: every
// widget pixel of it has some within 3 px to the side.
bool accent_line_solid(patchy::ui::CanvasWidget& canvas, QPoint document_from, QPoint document_to) {
  const auto image = canvas.grab().toImage();
  const auto from = canvas.widget_position_for_document_point(document_from);
  const auto to = canvas.widget_position_for_document_point(document_to);
  const bool vertical = from.x() == to.x();
  const auto is_accent = [&image](QPoint probe) {
    if (!image.rect().contains(probe)) {
      return false;
    }
    const auto color = image.pixelColor(probe);
    return color.blue() >= 200 && color.blue() - color.red() >= 60 && color.green() > color.red();
  };
  const int first = vertical ? std::min(from.y(), to.y()) : std::min(from.x(), to.x());
  const int last = vertical ? std::max(from.y(), to.y()) : std::max(from.x(), to.x());
  if (last - first < 8) {
    return false;  // too short to tell a dash from a line
  }
  for (int along = first; along <= last; ++along) {
    bool found = false;
    for (int aside = -3; aside <= 3 && !found; ++aside) {
      found = is_accent(vertical ? QPoint(from.x() + aside, along) : QPoint(along, from.y() + aside));
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

void ui_paths_panel_target_shows_overlay_with_any_tool() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  // A Path-mode drag creates the work path AND targets its row (Photoshop
  // highlights Work Path as soon as you draw).
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  CHECK(canvas->active_document_path().has_value());
  CHECK(canvas->panel_path_targeted());

  // The outline stays visible with ANY tool (the Photoshop target-path rule).
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(100, 160)));  // left edge midpoint

  // Clicking empty panel space hides it.
  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  send_mouse(*paths_list->viewport(), QEvent::MouseButtonPress,
             QPoint(paths_list->viewport()->width() / 2, paths_list->viewport()->height() - 4),
             Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(!canvas->panel_path_targeted());
  CHECK(!accent_overlay_near(*canvas, QPoint(100, 160)));

  // Re-selecting the row shows it again; Escape under a path tool (with no
  // anchor selection to clear first) dismisses the panel targeting. A path
  // tool still displays its edit-target fallback (it would edit the work
  // path), so switch to Move to see the outline actually gone.
  paths_list->setCurrentRow(0);
  QApplication::processEvents();
  CHECK(canvas->panel_path_targeted());
  CHECK(accent_overlay_near(*canvas, QPoint(100, 160)));
  canvas->set_tool(patchy::ui::CanvasTool::DirectSelect);
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->panel_path_targeted());
  CHECK(paths_list->selectedItems().isEmpty());
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  QApplication::processEvents();
  CHECK(!accent_overlay_near(*canvas, QPoint(100, 160)));

  // View > Show > Target Path (Ctrl+Shift+H) hides the overlay without
  // touching the targeting, and re-shows it on toggle-back.
  paths_list->setCurrentRow(0);
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(100, 160)));
  auto* toggle = window.findChild<QAction*>(QStringLiteral("viewToggleTargetPathAction"));
  CHECK(toggle != nullptr);
  toggle->trigger();
  QApplication::processEvents();
  CHECK(!accent_overlay_near(*canvas, QPoint(100, 160)));
  CHECK(canvas->panel_path_targeted());
  toggle->trigger();
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(100, 160)));
}

void ui_shape_layer_auto_targets_path_row_until_dismissed() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A Shape-mode drag creates a shape layer; its transient row auto-targets
  // so the outline shows on canvas under the path and shape tools.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(120, 140), QPoint(320, 260));
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  CHECK(patchy::layer_is_vector_shape(*document.find_layer(*active)));
  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  CHECK(paths_list->count() == 1);  // the transient layer row
  CHECK(!paths_list->selectedItems().isEmpty());
  CHECK(canvas->panel_path_targeted());
  QApplication::processEvents();
  // The shape's left edge, off its midpoint: the Rectangle tool's resize handle sits there.
  CHECK(accent_overlay_near(*canvas, QPoint(120, 170)));

  // Dismissing hides it, and a panel refresh must NOT resurrect it while the
  // same layer stays active.
  send_mouse(*paths_list->viewport(), QEvent::MouseButtonPress,
             QPoint(paths_list->viewport()->width() / 2, paths_list->viewport()->height() - 4),
             Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(!canvas->panel_path_targeted());
  patchy::ui::MainWindowTestAccess::refresh_paths_panel(window);
  QApplication::processEvents();
  CHECK(!canvas->panel_path_targeted());
  CHECK(paths_list->selectedItems().isEmpty());

  // An explicit row click re-shows it (and clears the dismissal).
  paths_list->setCurrentRow(0);
  QApplication::processEvents();
  CHECK(canvas->panel_path_targeted());
  patchy::ui::MainWindowTestAccess::refresh_paths_panel(window);
  QApplication::processEvents();
  CHECK(canvas->panel_path_targeted());
  CHECK(!paths_list->selectedItems().isEmpty());
}

void ui_shape_layer_row_shows_vector_badge() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(120, 140), QPoint(320, 260));

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* shape_item = require_layer_item(*layer_list, QStringLiteral("Rectangle 1"));
  auto* shape_row = layer_list->itemWidget(shape_item);
  CHECK(shape_row != nullptr);
  auto* badge = shape_row->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton"));
  CHECK(badge != nullptr);
  CHECK(!badge->icon().isNull());

  // Plain raster layers carry no vector badge.
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  auto* background_row = layer_list->itemWidget(background_item);
  CHECK(background_row != nullptr);
  CHECK(background_row->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton")) ==
        nullptr);

  // Clicking the badge opens the stay-open Shape Appearance window (GitHub issue 694), one
  // timer tick after the click.
  badge->click();
  const bool window_seen = process_events_until([&] {
    auto* shown = window.findChild<QDialog*>(QStringLiteral("shapeAppearanceWindow"));
    return shown != nullptr && shown->isVisible();
  }, 2000);
  CHECK(window_seen);
  CHECK(find_top_level_dialog(QStringLiteral("shapeAppearanceDialog")) == nullptr);
}

void ui_paths_panel_ctrl_click_loads_selection() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(200, 200), QPoint(400, 320));
  CHECK(!canvas->has_selection());

  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  CHECK(paths_list->count() == 1);
  const auto row_rect = paths_list->visualItemRect(paths_list->item(0));
  send_mouse(*paths_list->viewport(), QEvent::MouseButtonPress, row_rect.center(), Qt::LeftButton,
             Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*paths_list->viewport(), QEvent::MouseButtonRelease, row_rect.center(), Qt::LeftButton,
             Qt::NoButton, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(canvas->has_selection());
  const auto selection = canvas->selected_document_rect();
  CHECK(selection.has_value());
  CHECK(std::abs(selection->x() - 200) <= 1);
  CHECK(std::abs(selection->y() - 200) <= 1);
  CHECK(std::abs(selection->width() - 200) <= 2);
  CHECK(std::abs(selection->height() - 120) <= 2);

  // Ctrl+Enter on the canvas loads the targeted row too (the PS staple).
  canvas->clear_selection();
  CHECK(!canvas->has_selection());
  paths_list->setCurrentRow(0);
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Return, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(canvas->has_selection());
}

void ui_paths_panel_duplicate_and_reorder() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Two saved paths via New Path + Path-mode drags (each drag lands in the
  // targeted saved path).
  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  window.findChild<QAction*>(QStringLiteral("pathNewAction"))->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(100, 100), QPoint(200, 200));
  window.findChild<QAction*>(QStringLiteral("pathNewAction"))->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(300, 100), QPoint(400, 200));
  CHECK(document.paths().size() == 2);

  // Duplicate Path copies the selected row under "<name> copy" and targets it.
  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  CHECK(paths_list->count() == 2);
  paths_list->setCurrentRow(0);  // "Path 1"
  QApplication::processEvents();
  window.findChild<QAction*>(QStringLiteral("pathDuplicateAction"))->trigger();
  QApplication::processEvents();
  CHECK(document.paths().size() == 3);
  CHECK(document.paths().back().name() == "Path 1 copy");
  CHECK(document.paths().back().path().subpaths.size() == 1);
  CHECK(canvas->active_document_path().has_value());
  CHECK(*canvas->active_document_path() == document.paths().back().id());

  // Undo removes the copy.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.paths().size() == 2);

  // Drag-reorder (via the model, like the channel panel test): move "Path 2"
  // above "Path 1" and check the document order followed.
  CHECK(paths_list->model()->moveRow(QModelIndex(), 1, QModelIndex(), 0));
  QApplication::processEvents();
  QApplication::processEvents();  // the reorder commit is deferred one tick
  CHECK(document.paths().size() == 2);
  CHECK(document.paths()[0].name() == "Path 2");
  CHECK(document.paths()[1].name() == "Path 1");

  // Undo restores the original order.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.paths()[0].name() == "Path 1");
  CHECK(document.paths()[1].name() == "Path 2");
}

void ui_fill_path_supports_patterns() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(200, 200), QPoint(400, 320));

  // Install a deterministic two-color checker pattern (the test settings
  // sandbox leaves the library unpopulated, so bundled entries are not
  // guaranteed here).
  patchy::PixelBuffer tile(8, 8, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      auto* px = tile.pixel(x, y);
      const bool first = ((x / 4) + (y / 4)) % 2 == 0;
      px[0] = first ? 10 : 240;
      px[1] = first ? 200 : 40;
      px[2] = first ? 30 : 220;
      px[3] = 255;
    }
  }
  const auto pattern_id = QStringLiteral("patchy-test-fill-path-pattern");
  if (const auto* stale = window.pattern_library().find_entry_by_pattern_id(pattern_id);
      stale != nullptr) {
    CHECK(window.pattern_library().remove_pattern(stale->storage_id));
  }
  const auto storage_id = window.pattern_library().add_pattern(
      QStringLiteral("Fill Path Test"), tile, QStringLiteral("Tests"), pattern_id);
  CHECK(!storage_id.isEmpty());

  // A deliberately absurd foreground proves the pattern pixels were used.
  canvas->set_primary_color(QColor(255, 0, 255));
  bool pattern_selected = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("fillPathDialog"));
    CHECK(dialog != nullptr);
    auto* contents = dialog->findChild<QComboBox*>(QStringLiteral("fillPathContentsCombo"));
    auto* pattern = dialog->findChild<QComboBox*>(QStringLiteral("fillPathPatternCombo"));
    CHECK(contents != nullptr && pattern != nullptr);
    // The pattern row greys out unless Pattern contents are selected.
    contents->setCurrentIndex(0);
    CHECK(!pattern->isEnabled());
    contents->setCurrentIndex(2);  // Pattern
    CHECK(pattern->isEnabled());
    const auto index = pattern->findData(pattern_id);
    pattern_selected = index >= 0;
    if (pattern_selected) {
      pattern->setCurrentIndex(index);
    }
    dialog->findChild<QSpinBox*>(QStringLiteral("fillPathOpacitySpin"))->setValue(100);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathFillAction"))->trigger();
  QApplication::processEvents();
  CHECK(pattern_selected);

  // The active Paint Layer gained checker pixels inside the path (never the
  // magenta foreground); outside stays untouched. Document-origin tiling makes
  // the expected color at (304, 260) exact: tile (0, 4) = the second color.
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  const auto* paint_layer = std::as_const(document).find_layer(*active);
  CHECK(paint_layer != nullptr);
  {
    const auto& pixels = paint_layer->pixels();
    CHECK(pixels.format().channels == 4);
    const auto* inside = pixels.pixel(304, 260);
    CHECK(inside[3] == 255U);
    CHECK(inside[0] == 240U && inside[1] == 40U && inside[2] == 220U);
    const auto* outside = pixels.pixel(150, 260);
    CHECK(outside[3] == 0U);
  }

  // Undo the fill, then fill again with a 4 px X offset: the tile grid
  // shifts so the same document pixel lands on the OTHER checker cell.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  if (auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
      paths_list != nullptr && paths_list->count() > 0) {
    paths_list->setCurrentRow(0);  // keep the work path targeted for the refill
    QApplication::processEvents();
  }
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("fillPathDialog"));
    CHECK(dialog != nullptr);
    auto* contents = dialog->findChild<QComboBox*>(QStringLiteral("fillPathContentsCombo"));
    auto* offset_x = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("fillPathPatternOffsetXSpin"));
    auto* angle = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("fillPathPatternAngleSpin"));
    CHECK(contents != nullptr && offset_x != nullptr && angle != nullptr);
    // The placement rows grey out with non-pattern contents, like the combo.
    contents->setCurrentIndex(0);
    CHECK(!offset_x->isEnabled());
    contents->setCurrentIndex(2);
    CHECK(offset_x->isEnabled());
    CHECK(angle->isEnabled());
    offset_x->setValue(4.0);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathFillAction"))->trigger();
  QApplication::processEvents();
  {
    const auto* refetched = std::as_const(document).find_layer(*active);
    CHECK(refetched != nullptr);
    const auto& pixels = refetched->pixels();
    const auto* inside = pixels.pixel(304, 260);
    CHECK(inside[3] == 255U);
    CHECK(inside[0] == 10U && inside[1] == 200U && inside[2] == 30U);
  }

  CHECK(window.pattern_library().remove_pattern(storage_id));
}

void ui_stroke_path_simulate_pressure_tapers() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Pin the pen-input mapping the taper rides (the user's preferences could
  // disable pressure->size).
  auto pen_settings = canvas->pen_input_settings();
  pen_settings.pressure_size = true;
  pen_settings.pressure_size_min_percent = 20;
  pen_settings.pressure_opacity = false;
  canvas->set_pen_input_settings(pen_settings);

  // An open horizontal line as the work path (document API: no implied chord).
  patchy::PathAnchor start;
  start.anchor_x = start.in_x = start.out_x = 150.0;
  start.anchor_y = start.in_y = start.out_y = 300.0;
  auto end = start;
  end.anchor_x = end.in_x = end.out_x = 450.0;
  patchy::PathSubpath line;
  line.closed = false;
  line.anchors = {start, end};
  patchy::VectorPath path;
  path.subpaths.push_back(line);
  patchy::DocumentPath work(document.allocate_path_id(), "Work Path",
                            patchy::DocumentPathKind::Work, std::move(path));
  work.mark_dirty();
  document.add_path(std::move(work));
  patchy::ui::MainWindowTestAccess::refresh_paths_panel(window);
  auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
  CHECK(paths_list != nullptr);
  paths_list->setCurrentRow(0);
  QApplication::processEvents();

  canvas->set_primary_color(QColor(20, 20, 20));
  canvas->set_brush_size(20);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("strokePathDialog"));
    CHECK(dialog != nullptr);
    dialog->findChild<QCheckBox*>(QStringLiteral("strokePathSimulatePressureCheck"))
        ->setChecked(true);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathStrokeAction"))->trigger();
  QApplication::processEvents();

  // The taper: thin near the ends, full brush width in the middle. The
  // startup document paints onto the transparent "Paint Layer" (the active
  // layer), so measure painted alpha there, not on the Background.
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  const auto* paint_layer = std::as_const(document).find_layer(*active);
  CHECK(paint_layer != nullptr);
  const auto& pixels = paint_layer->pixels();
  CHECK(pixels.format().channels == 4);
  const auto thickness_at = [&pixels](int x) {
    int count = 0;
    for (int y = 250; y <= 350; ++y) {
      if (pixels.pixel(x, y)[3] > 0U) {
        ++count;
      }
    }
    return count;
  };
  const int start_thickness = thickness_at(160);
  const int mid_thickness = thickness_at(300);
  CHECK(mid_thickness >= 15);
  CHECK(start_thickness >= 1);
  CHECK(start_thickness <= mid_thickness / 2);
}

void ui_path_free_transform_moves_scales_and_undoes() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A rect work path, auto-targeted by the drag.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  mode_combo->setCurrentIndex(1);  // Path
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));

  // Ctrl+T under a path tool starts the PATH session, not the layer one.
  canvas->set_tool(patchy::ui::CanvasTool::PathSelect);
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->path_transform_active());
  CHECK(!canvas->free_transform_active());

  // Arrows nudge the pending box; Enter commits ONE undo entry.
  send_key(*canvas, Qt::Key_Right);
  send_key(*canvas, Qt::Key_Right);
  send_key(*canvas, Qt::Key_Down, Qt::ShiftModifier);  // +10
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->path_transform_active());
  const auto* work = document.work_path();
  CHECK(work != nullptr);
  const auto bounds_of_work = [&document] {
    std::array<double, 4> bounds{1e9, 1e9, -1e9, -1e9};
    for (const auto& anchor : document.work_path()->path().subpaths[0].anchors) {
      bounds[0] = std::min(bounds[0], anchor.anchor_x);
      bounds[1] = std::min(bounds[1], anchor.anchor_y);
      bounds[2] = std::max(bounds[2], anchor.anchor_x);
      bounds[3] = std::max(bounds[3], anchor.anchor_y);
    }
    return bounds;
  };
  auto bounds = bounds_of_work();
  CHECK(std::abs(bounds[0] - 102.0) < 1e-6);
  CHECK(std::abs(bounds[1] - 110.0) < 1e-6);

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  bounds = bounds_of_work();
  CHECK(std::abs(bounds[0] - 100.0) < 1e-6);

  // A corner-handle drag scales; the bottom-right anchor follows the handle.
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->path_transform_active());
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(300, 220)),
       canvas->widget_position_for_document_point(QPoint(400, 280)));
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  bounds = bounds_of_work();
  CHECK(std::abs(bounds[2] - 400.0) < 1.5);
  CHECK(std::abs(bounds[3] - 280.0) < 1.5);

  // Escape cancels a pending transform without touching the path.
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  send_key(*canvas, Qt::Key_Right);
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->path_transform_active());
  bounds = bounds_of_work();
  CHECK(std::abs(bounds[2] - 400.0) < 1.5);
}

void ui_make_work_path_from_selection_traces_selection() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A donut selection: outer rect with a rectangular hole.
  patchy::PixelBuffer coverage(document.width(), document.height(),
                               patchy::PixelFormat::gray8());
  for (int y = 0; y < coverage.height(); ++y) {
    for (int x = 0; x < coverage.width(); ++x) {
      const bool outer = x >= 100 && x < 300 && y >= 100 && y < 260;
      const bool hole = x >= 160 && x < 240 && y >= 140 && y < 220;
      *coverage.pixel(x, y) = outer && !hole ? 255 : 0;
    }
  }
  canvas->replace_selection_from_grayscale(coverage, QStringLiteral("test selection"));
  CHECK(canvas->has_selection());

  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("makeWorkPathDialog"));
    CHECK(dialog != nullptr);
    dialog->accept();
  }));
  window.findChild<QAction*>(QStringLiteral("pathFromSelectionAction"))->trigger();
  QApplication::processEvents();

  const auto* work = document.work_path();
  CHECK(work != nullptr);
  CHECK(work->path().subpaths.size() == 2);
  const auto& outer_subpath = work->path().subpaths[0];
  const auto& hole_subpath = work->path().subpaths[1];
  CHECK(outer_subpath.op == patchy::PathCombineOp::Add);
  CHECK(hole_subpath.op == patchy::PathCombineOp::Subtract);
  CHECK(outer_subpath.anchors.size() == 4);
  CHECK(hole_subpath.anchors.size() == 4);
  const auto bounds_of = [](const patchy::PathSubpath& subpath) {
    double min_x = 1e9;
    double min_y = 1e9;
    double max_x = -1e9;
    double max_y = -1e9;
    for (const auto& anchor : subpath.anchors) {
      min_x = std::min(min_x, anchor.anchor_x);
      min_y = std::min(min_y, anchor.anchor_y);
      max_x = std::max(max_x, anchor.anchor_x);
      max_y = std::max(max_y, anchor.anchor_y);
    }
    return std::array<double, 4>{min_x, min_y, max_x, max_y};
  };
  const auto outer_bounds = bounds_of(outer_subpath);
  CHECK(std::abs(outer_bounds[0] - 100.0) <= 0.5);
  CHECK(std::abs(outer_bounds[1] - 100.0) <= 0.5);
  CHECK(std::abs(outer_bounds[2] - 300.0) <= 0.5);
  CHECK(std::abs(outer_bounds[3] - 260.0) <= 0.5);
  const auto hole_bounds = bounds_of(hole_subpath);
  CHECK(std::abs(hole_bounds[0] - 160.0) <= 0.5);
  CHECK(std::abs(hole_bounds[1] - 140.0) <= 0.5);
  CHECK(std::abs(hole_bounds[2] - 240.0) <= 0.5);
  CHECK(std::abs(hole_bounds[3] - 220.0) <= 0.5);

  // The work path row is targeted (its outline shows immediately).
  CHECK(canvas->active_document_path().has_value());
  CHECK(*canvas->active_document_path() == work->id());
  CHECK(canvas->panel_path_targeted());
}

}  // namespace


void ui_new_fill_cancel_preserves_document_and_history() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  // Earlier ordered tests can empty the user's pattern library. Supply this
  // document's own pattern so the Pattern command can open its dialog.
  document.metadata().patterns.adopt(
      patchy::builtin_pattern_resource(patchy::builtin_pattern_presets().front().id));
  const auto layers = std::as_const(document).layers().size();
  const auto active = document.active_layer_id();
  const auto undo = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  for (const auto* name : {"layerNewGradientFillAction", "layerNewPatternFillAction"}) {
    bool cancelled = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      cancelled = true;
      dialog->reject();
    }));
    auto* action = window.findChild<QAction*>(QString::fromLatin1(name));
    CHECK(action != nullptr);
    action->trigger();
    // The layer is made at once, as one undo step (GitHub #714 follow-up); Cancel in the
    // modal dialog opened on it changes nothing more, and Undo takes the layer away again.
    CHECK(std::as_const(document).layers().size() == layers + 1);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo + 1);
    open_new_fill_layer_dialog(window);
    QApplication::processEvents();
    CHECK(cancelled);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo + 1);
    patchy::ui::MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    CHECK(std::as_const(document).layers().size() == layers);
    CHECK(document.active_layer_id() == active);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_redo_depth(window) == 1);
    CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  }
}


void ui_path_transform_is_cancelled_on_layer_target_change() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto first = *document.active_layer_id();
  canvas->set_tool(patchy::ui::CanvasTool::PathSelect);
  CHECK(canvas->begin_path_transform());
  CHECK(canvas->path_transform_active());
  auto& other = document.add_layer(patchy::Layer(document.allocate_layer_id(), "Other",
                                               patchy::PixelBuffer(2,2,patchy::PixelFormat::rgba8())));
  const auto id = other.id();
  canvas->set_selected_layer_ids({id});
  CHECK(!canvas->path_transform_active());
  canvas->commit_path_transform();
  CHECK(std::as_const(document).find_layer(first)->vector_shape() != nullptr);
  CHECK(std::as_const(document).find_layer(id)->vector_shape() == nullptr);
}


// A tap (press + release without dragging) at a document point. on_release
// is armed as a 0 ms timer right before the release goes out: send_mouse
// pumps the event loop after every event, so a timer armed before the press
// would fire before the modal Create dialog exists.
void shape_tap(patchy::ui::CanvasWidget& canvas, QPoint document_point,
               std::function<void()> on_release = {}) {
  const auto widget_point = canvas.widget_position_for_document_point(document_point);
  send_mouse(canvas, QEvent::MouseButtonPress, widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, widget_point, Qt::NoButton, Qt::LeftButton);
  if (on_release) {
    QTimer::singleShot(0, std::move(on_release));
  }
  QMouseEvent release(QEvent::MouseButtonRelease, widget_point, canvas.mapToGlobal(widget_point),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(&canvas, &release);
  QApplication::processEvents();
}

// Answers the Create <Shape> dialog (pass to shape_tap); from_center < 0
// leaves the checkbox alone, radius < 0 leaves the rect radii alone.
std::function<void()> shape_create_dialog_answer(bool& seen, double width, double height,
                                                 int from_center, double radius, bool accept) {
  return [&seen, width, height, from_center, radius, accept] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    seen = true;
    auto* width_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateWidthSpin"));
    auto* height_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateHeightSpin"));
    auto* center_check = dialog->findChild<QCheckBox*>(QStringLiteral("shapeCreateFromCenterCheck"));
    CHECK(width_spin != nullptr && height_spin != nullptr && center_check != nullptr);
    width_spin->setValue(width);
    height_spin->setValue(height);
    if (from_center >= 0) {
      center_check->setChecked(from_center != 0);
    }
    if (radius >= 0.0) {
      for (const auto* name : {"shapeCreateRadiusSpin", "shapeCreateRadiusTopLeftSpin",
                               "shapeCreateRadiusTopRightSpin",
                               "shapeCreateRadiusBottomRightSpin", "shapeCreateRadiusBottomLeftSpin"}) {
        if (auto* spin = dialog->findChild<QDoubleSpinBox*>(QLatin1String(name)); spin != nullptr) {
          spin->setValue(radius);
        }
      }
    }
    if (accept) {
      dialog->accept();
    } else {
      dialog->reject();
    }
  };
}

void ui_shape_tap_opens_create_dialog_and_places_rectangle() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Shape);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(0);

  // Top-left at the click, with one rounded corner from the dialog.
  bool seen = false;
  shape_tap(*canvas, QPoint(120, 140), [&seen] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    seen = true;
    auto* width_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateWidthSpin"));
    auto* height_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateHeightSpin"));
    auto* center_check = dialog->findChild<QCheckBox*>(QStringLiteral("shapeCreateFromCenterCheck"));
    auto* top_left = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusTopLeftSpin"));
    auto* link = dialog->findChild<QToolButton*>(QStringLiteral("shapeCreateRadiusLinkButton"));
    CHECK(width_spin != nullptr && height_spin != nullptr && center_check != nullptr &&
          top_left != nullptr && link != nullptr);
    CHECK(!center_check->isChecked());
    // The radii prefill from the options-bar Radius (0 here), linked.
    CHECK(std::abs(top_left->value()) < 1e-9);
    CHECK(link->isChecked());
    link->click();  // unlink to round one corner only
    width_spin->setValue(150.0);
    height_spin->setValue(80.0);
    top_left->setValue(10.0);
    dialog->accept();
  });
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 1);
  auto active = document.active_layer_id();
  CHECK(active.has_value());
  auto* layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Rectangle 1");
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::RoundedRectangle);
  CHECK(std::abs(content->origination[0].left - 120.0) < 1e-6);
  CHECK(std::abs(content->origination[0].top - 140.0) < 1e-6);
  CHECK(std::abs(content->origination[0].right - 270.0) < 1e-6);
  CHECK(std::abs(content->origination[0].bottom - 220.0) < 1e-6);
  CHECK(std::abs(content->origination[0].corner_radii[0] - 10.0) < 1e-9);
  CHECK(std::abs(content->origination[0].corner_radii[1]) < 1e-9);
  CHECK(layer->bounds().width == 150);
  CHECK(layer->bounds().height == 80);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(195, 180)), Qt::black, 8));

  // From Center centers the shape on the click.
  seen = false;
  shape_tap(*canvas, QPoint(400, 300), shape_create_dialog_answer(seen, 100.0, 60.0, 1, 0.0, true));
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 2);
  active = document.active_layer_id();
  layer = document.find_layer(*active);
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Rectangle 2");
  content = layer->vector_shape();
  CHECK(content != nullptr && content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::Rectangle);
  CHECK(std::abs(content->origination[0].left - 350.0) < 1e-6);
  CHECK(std::abs(content->origination[0].top - 270.0) < 1e-6);
  CHECK(std::abs(content->origination[0].right - 450.0) < 1e-6);
  CHECK(std::abs(content->origination[0].bottom - 330.0) < 1e-6);

  // The dialog remembers the last accepted values; Cancel creates nothing.
  bool remembered = false;
  shape_tap(*canvas, QPoint(500, 500), [&remembered] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* width_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateWidthSpin"));
    auto* height_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateHeightSpin"));
    auto* center_check = dialog->findChild<QCheckBox*>(QStringLiteral("shapeCreateFromCenterCheck"));
    CHECK(width_spin != nullptr && height_spin != nullptr && center_check != nullptr);
    remembered = std::abs(width_spin->value() - 100.0) < 1e-9 &&
                 std::abs(height_spin->value() - 60.0) < 1e-9 && center_check->isChecked();
    dialog->reject();
  });
  CHECK(remembered);
  CHECK(document.layers().size() == initial_layers + 2);
  CHECK(document.work_path() == nullptr);

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == initial_layers + 1);
}

// Only a release on the press's own document pixel is a click: a drag that is
// tiny on screen (under the platform drag distance) still commits its shape
// and never opens the Create <Shape> dialog.
void ui_shape_tiny_drag_commits_without_create_dialog() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  const QPoint from(300, 300);
  const QPoint to(304, 303);
  // The drag must sit under the drag distance for this to pin the rule.
  CHECK(4.0 * canvas->zoom() < static_cast<double>(QApplication::startDragDistance()));

  const auto press_point = canvas->widget_position_for_document_point(from);
  const auto release_point = canvas->widget_position_for_document_point(to);
  send_mouse(*canvas, QEvent::MouseButtonPress, press_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, release_point, Qt::NoButton, Qt::LeftButton);
  // Hang guard: a regression that opens the modal dialog gets it dismissed.
  bool dialog_opened = false;
  QTimer::singleShot(0, [&dialog_opened] {
    if (auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
        dialog != nullptr) {
      dialog_opened = true;
      dialog->reject();
    }
  });
  QMouseEvent release(QEvent::MouseButtonRelease, release_point, canvas->mapToGlobal(release_point),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(canvas, &release);
  QApplication::processEvents();

  CHECK(!dialog_opened);
  CHECK(document.layers().size() == initial_layers + 1);
  auto* layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  const auto* content = layer != nullptr ? layer->vector_shape() : nullptr;
  CHECK(content != nullptr && content->origination.size() == 1);
  if (content != nullptr && content->origination.size() == 1) {
    CHECK(content->origination[0].kind == patchy::LiveShapeKind::Ellipse);
    const auto width = content->origination[0].right - content->origination[0].left;
    const auto height = content->origination[0].bottom - content->origination[0].top;
    CHECK(width >= 3.0 && width <= 5.0);
    CHECK(height >= 2.0 && height <= 4.0);
  }
}

void ui_shape_click_off_canvas_deselects_instead_of_asking_for_a_size() {
  // Seth, October 28, 2026 (GitHub issue 486 follow-up): a bare click on the pasteboard with
  // a shape tool deselects (one undo step) instead of opening Create <Shape>; on the canvas
  // the dialog still opens.
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  canvas->set_zoom_centered(0.25);
  QApplication::processEvents();
  const QPoint off_canvas(-40, -40);
  CHECK(canvas->rect().contains(canvas->widget_position_for_document_point(off_canvas)));
  for (const auto tool : {patchy::ui::CanvasTool::Rectangle, patchy::ui::CanvasTool::Ellipse,
                          patchy::ui::CanvasTool::Polygon, patchy::ui::CanvasTool::CustomShape}) {
    canvas->set_tool(tool);
    QApplication::processEvents();
    canvas->run_selection_command(QStringLiteral("Select All"), [canvas = canvas] { canvas->select_all(); });
    CHECK(canvas->has_selection());
    const auto layers = document.layers().size();
    bool dialog_seen = false;
    shape_tap(*canvas, off_canvas, [&dialog_seen] {
      if (auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
          dialog != nullptr) {
        dialog_seen = true;
        dialog->reject();
      }
    });
    CHECK(!dialog_seen);
    CHECK(!canvas->has_selection());
    CHECK(document.layers().size() == layers);
    // One undo step brings the selection back.
    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
    CHECK(canvas->has_selection());
  }
  // With nothing selected the click does nothing at all.
  canvas->run_selection_command(QStringLiteral("Deselect"), [canvas = canvas] { canvas->clear_selection(); });
  bool dialog_seen = false;
  shape_tap(*canvas, off_canvas, [&dialog_seen] {
    dialog_seen = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog")) != nullptr;
  });
  CHECK(!dialog_seen);
  // On the canvas the dialog still opens.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  bool seen = false;
  shape_tap(*canvas, QPoint(100, 100), [&seen] {
    if (auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
        dialog != nullptr) {
      seen = true;
      dialog->reject();
    }
  });
  CHECK(seen);
}

void ui_shape_tap_creates_ellipse_polygon_and_custom_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
  bool seen = false;
  shape_tap(*canvas, QPoint(200, 200), shape_create_dialog_answer(seen, 100.0, 50.0, 0, -1.0, true));
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 1);
  auto* layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Ellipse 1");
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr && content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::Ellipse);
  CHECK(std::abs(content->origination[0].right - 300.0) < 1e-6);
  CHECK(std::abs(content->origination[0].bottom - 250.0) < 1e-6);

  // Polygon: a unit pentagon (first vertex up) scaled into the W x H box.
  canvas->set_tool(patchy::ui::CanvasTool::Polygon);
  auto* sides_spin = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
  CHECK(sides_spin != nullptr);
  sides_spin->setValue(5);
  auto* inset_spin = window.findChild<QSpinBox*>(QStringLiteral("polygonStarInsetSpin"));
  CHECK(inset_spin != nullptr);
  inset_spin->setValue(0);
  seen = false;
  shape_tap(*canvas, QPoint(400, 400), shape_create_dialog_answer(seen, 100.0, 100.0, 0, -1.0, true));
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 2);
  layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Polygon 1");
  content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->path.subpaths.size() == 1);
  CHECK(content->path.subpaths[0].anchors.size() == 5);
  const auto polygon_layer_id = *document.active_layer_id();
  const auto polygon_bounds = content->path.bounds();
  CHECK(polygon_bounds.has_value());
  CHECK(std::abs(polygon_bounds->top - 400.0) < 0.5);           // apex touches the box top
  CHECK(polygon_bounds->left > 400.0 && polygon_bounds->left < 405.0);
  CHECK(polygon_bounds->right > 495.0 && polygon_bounds->right < 500.0);
  CHECK(polygon_bounds->bottom > 488.0 && polygon_bounds->bottom < 493.0);

  // The dialog's Sides field starts at the bar's count; a new count makes the
  // polygon and becomes the tool's (GitHub issue 309).
  seen = false;
  // Placed clear of the custom shape below: a click snaps to nearby shape edges.
  shape_tap(*canvas, QPoint(600, 250), [&seen] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* sides = dialog->findChild<QSpinBox*>(QStringLiteral("shapeCreateSidesSpin"));
    CHECK(sides != nullptr);
    if (sides == nullptr) {
      dialog->reject();
      return;
    }
    seen = true;
    CHECK(sides->value() == 5);
    sides->setValue(7);
    dialog->accept();
  });
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 3);
  CHECK(*document.active_layer_id() != polygon_layer_id);
  layer = document.find_layer(*document.active_layer_id());
  content = layer != nullptr ? layer->vector_shape() : nullptr;
  CHECK(content != nullptr && content->path.subpaths.size() == 1);
  if (content != nullptr && content->path.subpaths.size() == 1) {
    CHECK(content->path.subpaths[0].anchors.size() == 7);
  }
  CHECK(sides_spin->value() == 7);
  CHECK(canvas->polygon_sides() == 7);
  // The pentagon that was selected when the dialog changed Sides keeps its own count:
  // the bar's Sides handler reshapes the selected live polygon (GitHub #521).
  const auto* pentagon = document.find_layer(polygon_layer_id);
  const auto* pentagon_content = pentagon != nullptr ? pentagon->vector_shape() : nullptr;
  CHECK(pentagon_content != nullptr && pentagon_content->path.subpaths.size() == 1);
  if (pentagon_content != nullptr && pentagon_content->path.subpaths.size() == 1) {
    CHECK(pentagon_content->path.subpaths[0].anchors.size() == 5);
  }

  // Custom Shape: the library shape stamped into the box.
  canvas->set_tool(patchy::ui::CanvasTool::CustomShape);
  seen = false;
  shape_tap(*canvas, QPoint(100, 500), shape_create_dialog_answer(seen, 80.0, 40.0, 0, -1.0, true));
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 4);
  layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  CHECK(layer->name() == "Custom Shape 1");
  content = layer->vector_shape();
  CHECK(content != nullptr);
  const auto custom_bounds = content->path.bounds();
  CHECK(custom_bounds.has_value());
  CHECK(custom_bounds->left >= 99.5 && custom_bounds->right <= 180.5);
  CHECK(custom_bounds->top >= 499.5 && custom_bounds->bottom <= 540.5);
  CHECK(custom_bounds->right - custom_bounds->left > 40.0);

  // The dialog's Shape picker lists the bar's shapes, starts on the bar's
  // shape, and the one picked is created and becomes the tool's (issue 309).
  auto* bar_combo = window.findChild<QComboBox*>(QStringLiteral("customShapeCombo"));
  CHECK(bar_combo != nullptr && bar_combo->count() > 1);
  if (bar_combo == nullptr || bar_combo->count() < 2) {
    return;
  }
  const int picked_index = bar_combo->currentIndex() == 0 ? 1 : 0;
  const auto picked_id = bar_combo->itemData(picked_index).toString();
  seen = false;
  shape_tap(*canvas, QPoint(300, 500), [&seen, bar_combo, picked_index] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("shapeCreateCustomShapeCombo"));
    CHECK(combo != nullptr);
    if (combo == nullptr) {
      dialog->reject();
      return;
    }
    seen = true;
    CHECK(combo->count() == bar_combo->count());
    CHECK(combo->currentData() == bar_combo->currentData());
    CHECK(combo->itemText(picked_index) == bar_combo->itemText(picked_index));
    combo->setCurrentIndex(picked_index);
    dialog->accept();
  });
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 5);
  CHECK(bar_combo->currentData().toString() == picked_id);
  const auto* tool_shape = canvas->custom_shape_path();
  layer = document.find_layer(*document.active_layer_id());
  content = layer != nullptr ? layer->vector_shape() : nullptr;
  CHECK(tool_shape != nullptr && content != nullptr);
  if (tool_shape != nullptr && content != nullptr) {
    CHECK(content->path.subpaths.size() == tool_shape->subpaths.size());
    for (std::size_t i = 0; i < std::min(content->path.subpaths.size(), tool_shape->subpaths.size()); ++i) {
      CHECK(content->path.subpaths[i].anchors.size() == tool_shape->subpaths[i].anchors.size());
    }
  }
}

// Layout of the four Create <Shape> dialogs (GitHub issue 309): wide enough
// for the title, Width and Height on one row with From Center below, and per
// tool only its own extra field.
void ui_shape_create_dialog_layout() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto visible_child = [](QDialog* dialog, const char* name) {
    auto* widget = dialog->findChild<QWidget*>(QLatin1String(name));
    return widget != nullptr && widget->isVisible();
  };
  const std::pair<patchy::ui::CanvasTool, const char*> tools[] = {
      {patchy::ui::CanvasTool::Rectangle, "shapeCreateRadiusLinkButton"},
      {patchy::ui::CanvasTool::Ellipse, nullptr},
      {patchy::ui::CanvasTool::Polygon, "shapeCreateSidesSpin"},
      {patchy::ui::CanvasTool::CustomShape, "shapeCreateCustomShapeCombo"},
  };
  for (const auto& [tool, own_field] : tools) {
    canvas->set_tool(tool);
    bool seen = false;
    shape_tap(*canvas, QPoint(200, 200), [&seen, &visible_child, own = own_field] {
      auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      QApplication::processEvents();
      auto* width_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateWidthSpin"));
      auto* height_spin = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateHeightSpin"));
      auto* center = dialog->findChild<QCheckBox*>(QStringLiteral("shapeCreateFromCenterCheck"));
      CHECK(width_spin != nullptr && height_spin != nullptr && center != nullptr);
      if (width_spin == nullptr || height_spin == nullptr || center == nullptr) {
        dialog->reject();
        return;
      }
      seen = true;
      const auto width_box = QRect(width_spin->mapTo(dialog, QPoint()), width_spin->size());
      const auto height_box = QRect(height_spin->mapTo(dialog, QPoint()), height_spin->size());
      const auto center_box = QRect(center->mapTo(dialog, QPoint()), center->size());
      CHECK(std::abs(width_box.center().y() - height_box.center().y()) <= 1);
      CHECK(height_box.left() > width_box.right());
      CHECK(center_box.top() > width_box.bottom());
      QFont title_font = dialog->font();
      title_font.setBold(true);
      CHECK(dialog->width() >=
            QFontMetrics(title_font).horizontalAdvance(dialog->windowTitle()) + 200);
      for (const auto* field : {"shapeCreateRadiusLinkButton", "shapeCreateSidesSpin",
                                "shapeCreateCustomShapeCombo"}) {
        const bool expected = own != nullptr && std::string_view(own) == field;
        CHECK(visible_child(dialog, field) == expected);
      }
      dialog->reject();
    });
    CHECK(seen);
  }
}

// Create Rectangle's Radius (GitHub issue 310): linked by default, one value
// sets all four corners; unlinking shows the four, unequal radii reopen
// unlinked, and a new options-bar Radius replaces the remembered corners.
void ui_shape_create_rectangle_radius_link() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* bar_radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(bar_radius != nullptr);
  if (bar_radius == nullptr) {
    return;
  }
  const auto visible_child = [](QDialog* dialog, const char* name) {
    auto* widget = dialog->findChild<QWidget*>(QLatin1String(name));
    return widget != nullptr && widget->isVisible();
  };

  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  bar_radius->setValue(6);
  const auto initial_layers = document.layers().size();
  bool seen = false;
  shape_tap(*canvas, QPoint(100, 100), [&seen, &visible_child] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    QApplication::processEvents();
    auto* link = dialog->findChild<QToolButton*>(QStringLiteral("shapeCreateRadiusLinkButton"));
    auto* radius = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusSpin"));
    auto* top_left = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusTopLeftSpin"));
    auto* top_right = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusTopRightSpin"));
    auto* bottom_right =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusBottomRightSpin"));
    CHECK(link != nullptr && radius != nullptr && top_left != nullptr && top_right != nullptr &&
          bottom_right != nullptr);
    if (link == nullptr || radius == nullptr || top_left == nullptr || top_right == nullptr ||
        bottom_right == nullptr) {
      dialog->reject();
      return;
    }
    seen = true;
    CHECK(link->isChecked());
    CHECK(radius->isVisible());
    // The framed 24 px chain button of Shape Appearance, level with the field (GitHub issue
    // 723): it used to take the app's tool button look, a 34 px box taller than the field.
    CHECK(link->size() == QSize(24, 24));
    CHECK(std::abs(link->geometry().center().y() - radius->geometry().center().y()) <= 1);
    CHECK(!visible_child(dialog, "shapeCreateRadiusTopLeftSpin"));
    CHECK(std::abs(radius->value() - 6.0) < 1e-9);
    radius->setValue(9.0);
    CHECK(std::abs(bottom_right->value() - 9.0) < 1e-9);
    // Unlinking shows the four corners at the shared radius.
    link->click();
    QApplication::processEvents();
    CHECK(!link->isChecked());
    CHECK(!radius->isVisible());
    CHECK(top_left->isVisible() && bottom_right->isVisible());
    CHECK(std::abs(top_left->value() - 9.0) < 1e-9);
    top_left->setValue(12.0);
    top_right->setValue(4.0);
    dialog->accept();
  });
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 1);
  auto* layer = document.find_layer(*document.active_layer_id());
  const auto* content = layer != nullptr ? layer->vector_shape() : nullptr;
  CHECK(content != nullptr && content->origination.size() == 1);
  if (content != nullptr && content->origination.size() == 1) {
    const auto& radii = content->origination[0].corner_radii;
    CHECK(std::abs(radii[0] - 12.0) < 1e-9);
    CHECK(std::abs(radii[1] - 4.0) < 1e-9);
    CHECK(std::abs(radii[2] - 9.0) < 1e-9);
    CHECK(std::abs(radii[3] - 9.0) < 1e-9);
  }

  // Unequal radii reopen unlinked with every corner kept.
  seen = false;
  shape_tap(*canvas, QPoint(300, 100), [&seen] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    QApplication::processEvents();
    auto* link = dialog->findChild<QToolButton*>(QStringLiteral("shapeCreateRadiusLinkButton"));
    auto* top_left = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusTopLeftSpin"));
    auto* top_right = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusTopRightSpin"));
    CHECK(link != nullptr && top_left != nullptr && top_right != nullptr);
    if (link == nullptr || top_left == nullptr || top_right == nullptr) {
      dialog->reject();
      return;
    }
    seen = true;
    CHECK(!link->isChecked());
    CHECK(top_left->isVisible());
    CHECK(std::abs(top_left->value() - 12.0) < 1e-9);
    CHECK(std::abs(top_right->value() - 4.0) < 1e-9);
    // Relinking takes the top-left radius for all four.
    link->click();
    QApplication::processEvents();
    auto* radius = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusSpin"));
    CHECK(radius != nullptr && radius->isVisible() && std::abs(radius->value() - 12.0) < 1e-9);
    CHECK(std::abs(top_right->value() - 12.0) < 1e-9);
    dialog->reject();
  });
  CHECK(seen);

  // A new options-bar Radius replaces the remembered corners.
  bar_radius->setValue(3);
  seen = false;
  shape_tap(*canvas, QPoint(300, 100), [&seen] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* link = dialog->findChild<QToolButton*>(QStringLiteral("shapeCreateRadiusLinkButton"));
    auto* radius = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeCreateRadiusSpin"));
    CHECK(link != nullptr && radius != nullptr);
    if (link != nullptr && radius != nullptr) {
      seen = true;
      CHECK(link->isChecked());
      CHECK(std::abs(radius->value() - 3.0) < 1e-9);
    }
    dialog->reject();
  });
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 1);
}

void ui_shape_tap_line_fixed_size_and_path_mode() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto initial_layers = document.layers().size();

  // Line has no Create dialog (Photoshop); a tap does nothing.
  canvas->set_tool(patchy::ui::CanvasTool::Line);
  bool dialog_seen = false;
  shape_tap(*canvas, QPoint(200, 200), [&dialog_seen] {
    dialog_seen = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog")) != nullptr;
  });
  QApplication::processEvents();
  CHECK(!dialog_seen);
  CHECK(document.layers().size() == initial_layers);

  // Fixed Size keeps its click behavior: the exact W x H lands without a dialog.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  radius_spin->setValue(0);
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("shapeStyleCombo"));
  auto* fixed_width = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedWidthSpin"));
  auto* fixed_height = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedHeightSpin"));
  CHECK(style_combo != nullptr && fixed_width != nullptr && fixed_height != nullptr);
  style_combo->setCurrentIndex(2);  // Fixed Size
  fixed_width->setValue(120);
  fixed_height->setValue(90);
  dialog_seen = false;
  shape_tap(*canvas, QPoint(50, 50), [&dialog_seen] {
    dialog_seen = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog")) != nullptr;
  });
  QApplication::processEvents();
  CHECK(!dialog_seen);
  CHECK(document.layers().size() == initial_layers + 1);
  auto* layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  CHECK(std::abs(layer->bounds().width - 120) <= 1);
  CHECK(std::abs(layer->bounds().height - 90) <= 1);
  style_combo->setCurrentIndex(0);

  // Path mode: the accepted shape lands on the work path, not a layer.
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode_combo != nullptr);
  mode_combo->setCurrentIndex(1);  // Path
  bool seen = false;
  shape_tap(*canvas, QPoint(300, 300), shape_create_dialog_answer(seen, 100.0, 100.0, 0, 0.0, true));
  CHECK(seen);
  CHECK(document.layers().size() == initial_layers + 1);
  CHECK(document.work_path() != nullptr);
  CHECK(document.work_path()->path().subpaths.size() == 1);
  const auto work_bounds = document.work_path()->path().bounds();
  CHECK(work_bounds.has_value());
  CHECK(std::abs(work_bounds->left - 300.0) < 1e-6);
  CHECK(std::abs(work_bounds->right - 400.0) < 1e-6);
}

// Captures each Create <Shape> dialog as opened by a tap, Rectangle also
// unlinked (issue shots for GitHub issues 309 and 310); nothing is created.
void ui_shape_create_dialog_captures() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  const std::pair<patchy::ui::CanvasTool, const char*> tools[] = {
      {patchy::ui::CanvasTool::Rectangle, "shape_create_dialog_rectangle"},
      {patchy::ui::CanvasTool::Ellipse, "shape_create_dialog_ellipse"},
      {patchy::ui::CanvasTool::Polygon, "shape_create_dialog_polygon"},
      {patchy::ui::CanvasTool::CustomShape, "shape_create_dialog_custom_shape"},
  };
  for (const auto& [tool, artifact] : tools) {
    canvas->set_tool(tool);
    bool seen = false;
    const std::string name = artifact;
    shape_tap(*canvas, QPoint(200, 200), [&seen, name] {
      auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeCreateDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      seen = true;
      QApplication::processEvents();
      save_widget_artifact(name, *dialog);
      // Rectangle again with the corners unlinked.
      if (auto* link = dialog->findChild<QToolButton*>(QStringLiteral("shapeCreateRadiusLinkButton"));
          link != nullptr) {
        link->click();
        QApplication::processEvents();
        save_widget_artifact(name + "_unlinked", *dialog);
      }
      dialog->reject();
    });
    CHECK(seen);
  }
}

void ui_shape_size_spins_reflect_and_resize_active_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  auto* width_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorShapeWidthSpin"));
  auto* height_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorShapeHeightSpin"));
  auto* link_button = window.findChild<QPushButton*>(QStringLiteral("vectorShapeLinkSizeButton"));
  CHECK(width_spin != nullptr && height_spin != nullptr && link_button != nullptr);

  require_action(window, "toolEllipseAction")->trigger();
  QApplication::processEvents();
  // These fields are the size behind the Ellipse bar's Style row pair (GitHub issue 716):
  // they no longer show on this bar, and still carry the edit.
  CHECK(!width_spin->isVisible());
  CHECK(!width_spin->isEnabled());  // no shape layer yet
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = *document.active_layer_id();
  CHECK(width_spin->isEnabled());
  CHECK(std::abs(width_spin->value() - 200.0) < 0.5);
  CHECK(std::abs(height_spin->value() - 120.0) < 0.5);

  // Width edit: top-left anchored, the ellipse stays a live shape.
  width_spin->setValue(400.0);
  process_events_for(450);
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->origination.size() == 1);
  CHECK(content->origination[0].kind == patchy::LiveShapeKind::Ellipse);
  CHECK(std::abs(content->origination[0].left - 100.0) < 0.5);
  CHECK(std::abs(content->origination[0].right - 500.0) < 0.5);
  CHECK(std::abs(content->origination[0].bottom - 220.0) < 0.5);
  CHECK(std::abs(width_spin->value() - 400.0) < 0.5);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(480, 160)), Qt::black, 8));

  // Linked: a height edit scales the width in proportion (400:120).
  link_button->setChecked(true);
  height_spin->setValue(60.0);
  CHECK(std::abs(width_spin->value() - 200.0) < 0.5);
  process_events_for(450);
  content = document.find_layer(layer_id)->vector_shape();
  CHECK(std::abs(content->origination[0].right - 300.0) < 0.5);
  CHECK(std::abs(content->origination[0].bottom - 160.0) < 0.5);
  link_button->setChecked(false);

  // One undo entry per edit.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  content = document.find_layer(layer_id)->vector_shape();
  CHECK(std::abs(content->origination[0].right - 500.0) < 0.5);
  CHECK(std::abs(content->origination[0].bottom - 220.0) < 0.5);
  CHECK(std::abs(width_spin->value() - 400.0) < 0.5);
  CHECK(std::abs(height_spin->value() - 120.0) < 0.5);

  // A non-live shape (custom stamp) scales its path instead.
  require_action(window, "toolCustomShapeAction")->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(400, 400), QPoint(500, 500));
  const auto custom_id = *document.active_layer_id();
  CHECK(custom_id != layer_id);
  const auto before = document.find_layer(custom_id)->vector_shape()->path.bounds();
  CHECK(before.has_value());
  const auto before_width = before->right - before->left;
  CHECK(std::abs(width_spin->value() - before_width) < 0.5);
  width_spin->setValue(before_width * 2.0);
  process_events_for(450);
  const auto after = document.find_layer(custom_id)->vector_shape()->path.bounds();
  CHECK(after.has_value());
  CHECK(std::abs((after->right - after->left) - before_width * 2.0) < 0.5);
  CHECK(std::abs(after->left - before->left) < 0.5);
  CHECK(std::abs((after->bottom - after->top) - (before->bottom - before->top)) < 0.5);

  // Path Select shows the readouts for the active shape; without one they
  // disable (Undo drops the custom shape layer and reactivates the ellipse
  // first, then the ellipse layer itself).
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  CHECK(width_spin->isVisible());
  CHECK(width_spin->isEnabled());
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // shape size
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // custom shape layer
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // shape size
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();  // ellipse layer
  QApplication::processEvents();
  CHECK(document.find_layer(layer_id) == nullptr);
  CHECK(!width_spin->isEnabled());
}

void ui_shape_size_controls_follow_move_and_properties_selection() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  canvas->setFocus(Qt::MouseFocusReason);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = *document.active_layer_id();

  require_action(window, "toolMoveAction")->trigger();
  QApplication::processEvents();
  auto* options_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorShapeWidthSpin"));
  auto* options_height = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorShapeHeightSpin"));
  auto* properties_panel = window.findChild<QWidget*>(QStringLiteral("propertiesShapeSizePanel"));
  auto* properties_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesShapeWidthSpin"));
  auto* properties_height = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesShapeHeightSpin"));
  CHECK(options_width != nullptr && options_height != nullptr);
  CHECK(properties_panel != nullptr && properties_width != nullptr && properties_height != nullptr);
  // GitHub issue 350: the Move bar has no W/H fields, with a shape layer active or not, so
  // the row stays put when the selection moves between a shape and another layer. The
  // Properties panel keeps the shape's size; the hidden fields still follow it.
  CHECK(!options_width->isVisible() && !options_height->isVisible());
  CHECK(!properties_panel->isHidden() && properties_panel->isEnabled());
  const auto move_row = [&window] {
    QStringList row;
    if (auto* options = window.findChild<QWidget*>(QStringLiteral("OptionsContent")); options != nullptr) {
      for (auto* child : options->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
        if (child->isVisible()) {
          row << QStringLiteral("%1@%2").arg(child->objectName()).arg(child->x());
        }
      }
    }
    row.sort();
    return row;
  };
  const auto shape_row = move_row();
  for (const char* name : {"vectorShapeWidthSpin", "vectorShapeHeightSpin", "vectorShapeLinkSizeButton",
                           "vectorShapeHeightLabel"}) {
    CHECK(!shape_row.join(QLatin1Char(' ')).contains(QLatin1String(name)));
  }
  std::optional<patchy::LayerId> other_layer;
  for (const auto& candidate : std::as_const(document).layers()) {
    if (candidate.id() != layer_id) {
      other_layer = candidate.id();
    }
  }
  CHECK(other_layer.has_value());
  if (other_layer.has_value()) {
    patchy::ui::MainWindowTestAccess::select_layers(window, {*other_layer}, *other_layer);
    QApplication::processEvents();
    CHECK(move_row() == shape_row);
    patchy::ui::MainWindowTestAccess::select_layers(window, {layer_id}, layer_id);
    QApplication::processEvents();
    CHECK(move_row() == shape_row);
  }
  CHECK(std::abs(options_width->value() - 200.0) < 0.5);
  CHECK(std::abs(properties_width->value() - 200.0) < 0.5);
  CHECK(std::abs(properties_height->value() - 120.0) < 0.5);
  // The row must read at the dock's default width: the spins are fixed-width,
  // so the values stay inside the visible panel (the first draft stretched
  // them past the dock edge). Artifact: properties-shape-size-row.png.
  if (auto* toggle = window.findChild<QToolButton*>(QStringLiteral("propertiesDockCollapseButton"));
      toggle != nullptr && !toggle->isChecked()) {
    toggle->click();
  }
  process_events_for(200);
  CHECK(properties_width->width() <= 110);
  if (auto* panel = window.findChild<QWidget*>(QStringLiteral("propertiesPanel"))) {
    CHECK(properties_width->mapTo(panel, properties_width->rect().bottomRight()).x() <= panel->width());
    save_widget_artifact("properties-shape-size-row", *panel);
  }

  properties_width->setValue(360.0);
  process_events_for(450);
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  CHECK(std::abs(layer->bounds().width - 360.0) <= 1.0);
  CHECK(std::abs(options_width->value() - 360.0) < 0.5);
  CHECK(std::abs(properties_width->value() - 360.0) < 0.5);

  options_height->setValue(60.0);
  process_events_for(450);
  layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  CHECK(std::abs(layer->bounds().height - 60.0) <= 1.0);
  CHECK(std::abs(properties_height->value() - 60.0) < 0.5);
}

// The Style list with its size pair ends the Rectangle, Ellipse and Custom Shape bars in every
// mode (GitHub issue 716): Normal shows no size fields (it greyed them once), Fixed Ratio a
// ratio pair of its own and Fixed Size the pixel pair, the same saved values in Shape, Path
// and Pixels modes. With a shape selected the pixel pair also shows and edits its size, so
// the vector modes have no W / H group of their own on these bars.
void ui_shape_style_row_shows_in_every_mode_and_hides_size_at_normal() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("shapeStyleCombo"));
  auto* fixed_width = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedWidthSpin"));
  auto* fixed_height = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedHeightSpin"));
  auto* size_swap = window.findChild<QToolButton*>(QStringLiteral("shapeFixedSizeSwapButton"));
  auto* ratio_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("shapeRatioWidthSpin"));
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  auto* old_width = window.findChild<QWidget*>(QStringLiteral("vectorShapeWidthSpin"));
  auto* old_link = window.findChild<QWidget*>(QStringLiteral("vectorShapeLinkSizeButton"));
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(style_combo != nullptr && fixed_width != nullptr && fixed_height != nullptr && size_swap != nullptr);
  CHECK(ratio_width != nullptr && mode_combo != nullptr && old_width != nullptr && old_link != nullptr);
  CHECK(radius != nullptr);
  if (style_combo == nullptr || fixed_width == nullptr || fixed_height == nullptr || size_swap == nullptr ||
      ratio_width == nullptr || mode_combo == nullptr || old_width == nullptr || old_link == nullptr ||
      radius == nullptr) {
    return;
  }
  canvas->set_snap_enabled(false);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  radius->setValue(0);
  CHECK(mode_combo->currentIndex() == 0);  // Shape
  for (const int mode : {0, 1, 2}) {
    mode_combo->setCurrentIndex(mode);
    QApplication::processEvents();
    CHECK(style_combo->isVisible());
    CHECK(style_combo->currentIndex() == 0);  // Normal
    CHECK(!fixed_width->isVisible() && !fixed_height->isVisible() && !ratio_width->isVisible());
    CHECK(!old_width->isVisible() && !old_link->isVisible());  // the W [link] H group left these bars
    style_combo->setCurrentIndex(2);  // Fixed Size
    QApplication::processEvents();
    CHECK(fixed_width->isVisible() && fixed_width->isEnabled());
    CHECK(fixed_height->isVisible() && fixed_height->isEnabled());
    CHECK(size_swap->isVisible());
    CHECK(!ratio_width->isVisible());
    style_combo->setCurrentIndex(1);  // Fixed Ratio
    QApplication::processEvents();
    CHECK(!fixed_width->isVisible());
    CHECK(ratio_width->isVisible() && ratio_width->isEnabled());
    // One Style for every mode: the next mode opens on Fixed Ratio.
    const int next_mode = (mode + 1) % 3;
    mode_combo->setCurrentIndex(next_mode);
    QApplication::processEvents();
    CHECK(style_combo->currentIndex() == 1 && ratio_width->isVisible());
    mode_combo->setCurrentIndex(mode);
    style_combo->setCurrentIndex(0);
    QApplication::processEvents();
    CHECK(!fixed_width->isVisible() && !ratio_width->isVisible());
  }
  // Ellipse and Custom Shape have the Style list; the Polygon (its drag is not a box), Line
  // and the Pen do not.
  mode_combo->setCurrentIndex(0);
  for (const char* tool : {"toolEllipseAction", "toolCustomShapeAction"}) {
    require_action(window, tool)->trigger();
    QApplication::processEvents();
    CHECK(style_combo->isVisible());
  }
  for (const char* tool : {"toolPolygonAction", "toolLineAction", "toolPenAction"}) {
    require_action(window, tool)->trigger();
    QApplication::processEvents();
    CHECK(!style_combo->isVisible() && !fixed_width->isVisible());
  }

  // Shape mode, Fixed Size: a click places a W x H shape layer.
  require_action(window, "toolRectAction")->trigger();
  style_combo->setCurrentIndex(2);
  fixed_width->setValue(80);
  fixed_height->setValue(50);
  QApplication::processEvents();
  const auto layers_before = document.layers().size();
  const auto click = canvas->widget_position_for_document_point(QPoint(100, 100));
  drag(*canvas, click, click);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before + 1);
  const auto first = document.active_layer_id();
  CHECK(first.has_value());
  if (!first.has_value()) {
    return;
  }
  const auto size_of = [&](patchy::LayerId id) {
    const auto* layer = std::as_const(document).find_layer(id);
    const auto bounds = layer != nullptr && layer->vector_shape() != nullptr ? layer->vector_shape()->path.bounds()
                                                                              : std::nullopt;
    CHECK(bounds.has_value());
    return bounds.has_value() ? QSizeF(bounds->right - bounds->left, bounds->bottom - bounds->top) : QSizeF();
  };
  CHECK(size_of(*first) == QSizeF(80.0, 50.0));
  // The pair now shows the selected shape's size, and a typed size resizes it (one undo step).
  CHECK(fixed_width->isVisible() && fixed_width->value() == 80 && fixed_height->value() == 50);
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  fixed_width->setValue(120);
  CHECK(process_events_until([&] { return size_of(*first) == QSizeF(120.0, 50.0); }));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  // The swap button trades the shape's width and height.
  size_swap->click();
  CHECK(process_events_until([&] { return size_of(*first) == QSizeF(50.0, 120.0); }));
  CHECK(fixed_width->value() == 50 && fixed_height->value() == 120);

  // Style Normal: the pair shows only while a shape is selected, with that shape's size.
  style_combo->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(fixed_width->isVisible() && fixed_width->value() == 50 && fixed_height->value() == 120);
  fixed_height->setValue(90);
  CHECK(process_events_until([&] { return size_of(*first) == QSizeF(50.0, 90.0); }));
  // Another layer selected: nothing to size, so Normal shows no fields.
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.id() != *first && !patchy::layer_is_vector_shape(layer)) {
      MainWindowTestAccess::select_layers(window, {layer.id()}, layer.id());
      break;
    }
  }
  QApplication::processEvents();
  CHECK(!fixed_width->isVisible() && !fixed_height->isVisible());
  // A drag in Shape mode with Fixed Ratio 2 : 1 makes a shape of that ratio.
  style_combo->setCurrentIndex(1);
  ratio_width->setValue(2.0);
  QApplication::processEvents();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(300, 300)),
       canvas->widget_position_for_document_point(QPoint(460, 420)));
  QApplication::processEvents();
  const auto second = document.active_layer_id();
  CHECK(second.has_value() && *second != *first);
  if (second.has_value() && *second != *first) {
    const auto size = size_of(*second);
    CHECK(size.height() > 0.0 && std::abs((size.width() / size.height()) - 2.0) < 0.05);
  }
  style_combo->setCurrentIndex(0);
  mode_combo->setCurrentIndex(0);

  // The marquee's twin row does the same (GitHub issue 602).
  auto* marquee_style = window.findChild<QComboBox*>(QStringLiteral("selectionStyleCombo"));
  auto* marquee_width = window.findChild<QSpinBox*>(QStringLiteral("selectionFixedWidthSpin"));
  CHECK(marquee_style != nullptr && marquee_width != nullptr);
  require_action(window, "toolMarqueeAction")->trigger();
  QApplication::processEvents();
  CHECK(!marquee_width->isVisible());
  marquee_style->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(marquee_width->isVisible() && marquee_width->isEnabled());
  marquee_style->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(!marquee_width->isVisible());
}

// --- GitHub issue 716: one Fill / Stroke row for the shape tools in Shape and Pixels modes ---

namespace {

// The tools/* keys the shared row's tests set beside the vector keys VectorSettingsGuard pins,
// cleared for the test and restored afterwards.
std::list<SettingsValueRestorer> clear_shared_shape_row_settings() {
  std::list<SettingsValueRestorer> restorers;
  auto settings = patchy::ui::app_settings();
  for (const char* key : {"tools/shapeCornerRadius", "tools/brushSize", "tools/brushOpacity", "tools/brushSoftness",
                          "tools/customShapeId", "tools/polygonSides", "tools/polygonStarInset",
                          "tools/foregroundColor", "tools/backgroundColor"}) {
    restorers.emplace_back(QString::fromLatin1(key));
    settings.remove(QLatin1String(key));
  }
  settings.sync();
  return restorers;
}

// A fill and a stroke with colors of their own (not Foreground Color) for the next window.
void store_own_shape_paints(QColor fill, QColor stroke, double stroke_width, bool stroke_on) {
  auto settings = patchy::ui::app_settings();
  settings.setValue(QStringLiteral("tools/vectorFillColor"), fill.name(QColor::HexRgb));
  settings.setValue(QStringLiteral("tools/vectorStrokeColor"), stroke.name(QColor::HexRgb));
  settings.setValue(QStringLiteral("tools/vectorStrokeEnabled"), stroke_on);
  settings.setValue(QStringLiteral("tools/vectorStrokeWidth"), stroke_width);
  settings.setValue(QStringLiteral("tools/vectorFillFollowsForeground"), false);
  settings.setValue(QStringLiteral("tools/vectorStrokeFollowsForeground"), false);
  settings.sync();
}

// Opens a paint swatch's menu and picks the entry named `action_name`.
void pick_paint_menu_entry(patchy::ui::MainWindow& window, bool for_stroke, const char* action_name) {
  auto* button = window.findChild<QToolButton*>(for_stroke ? QStringLiteral("vectorStrokeSwatchButton")
                                                           : QStringLiteral("vectorFillSwatchButton"));
  CHECK(button != nullptr);
  if (button == nullptr) {
    return;
  }
  bool picked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* menu = window.findChild<QMenu*>(for_stroke ? QStringLiteral("vectorStrokePaintMenu")
                                                     : QStringLiteral("vectorFillPaintMenu"));
    CHECK(menu != nullptr);
    if (menu == nullptr) {
      return;
    }
    if (auto* action = menu->findChild<QAction*>(QLatin1String(action_name)); action != nullptr) {
      picked = true;
      action->trigger();
    }
    menu->close();
  }));
  button->click();
  QApplication::processEvents();
  CHECK(picked);
}

// Opens a paint swatch's menu and returns its entries' object names in menu order; `shot`
// names an issue shot of the open menu.
QStringList paint_menu_entry_names(patchy::ui::MainWindow& window, bool for_stroke, const char* shot = nullptr) {
  QStringList names;
  auto* button = window.findChild<QToolButton*>(for_stroke ? QStringLiteral("vectorStrokeSwatchButton")
                                                           : QStringLiteral("vectorFillSwatchButton"));
  CHECK(button != nullptr);
  if (button == nullptr) {
    return names;
  }
  QTimer::singleShot(0, guarded([&] {
    auto* menu = window.findChild<QMenu*>(for_stroke ? QStringLiteral("vectorStrokePaintMenu")
                                                     : QStringLiteral("vectorFillPaintMenu"));
    CHECK(menu != nullptr);
    if (menu == nullptr) {
      return;
    }
    for (const auto* action : menu->actions()) {
      names.push_back(action->objectName());
    }
    if (shot != nullptr) {
      save_window_popup_artifact(shot, window, *button, *menu);
    }
    menu->close();
  }));
  button->click();
  QApplication::processEvents();
  return names;
}

patchy::VectorShapeContent shape_content_of(const patchy::Document& document, patchy::LayerId id) {
  const auto* layer = document.find_layer(id);
  CHECK(layer != nullptr && layer->vector_shape() != nullptr);
  return layer != nullptr && layer->vector_shape() != nullptr ? *layer->vector_shape() : patchy::VectorShapeContent{};
}

void select_pixels_mode(patchy::ui::MainWindow& window, const char* tool_action) {
  require_action(window, tool_action)->trigger();
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode != nullptr);
  if (mode != nullptr) {
    mode->setCurrentIndex(2);
  }
  QApplication::processEvents();
}

}  // namespace

// GitHub #858: a shape tool's bar shows and edits a selected shape only when that tool draws
// shapes of its kind. With a line selected, Polygon's, Custom Shape's and the Pen's bars set
// up the next shape and leave the line alone; the Line tool's bar still edits it.
void ui_options_bar_leaves_shapes_of_another_kind_alone() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  store_own_shape_paints(QColor(0x20, 0x20, 0x20), QColor(0x1e, 0xb4, 0x3c), 4.0, true);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  require_action(window, "toolLineAction")->trigger();
  QApplication::processEvents();
  auto* fill_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawFillButton"));
  auto* stroke_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawStrokeButton"));
  auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
  auto* width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* weight = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorLineWeightSpin"));
  auto* dashes = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeDashCombo"));
  auto* align = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeAlignCombo"));
  CHECK(fill_only != nullptr && stroke_only != nullptr && both != nullptr && width != nullptr && weight != nullptr &&
        dashes != nullptr && align != nullptr);
  if (fill_only == nullptr || stroke_only == nullptr || both == nullptr || width == nullptr || weight == nullptr ||
      dashes == nullptr || align == nullptr) {
    return;
  }
  stroke_only->click();
  weight->setValue(28.0);
  Q_EMIT weight->editingFinished();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(120, 320), QPoint(420, 120));
  const auto line_id = document.active_layer_id();
  CHECK(line_id.has_value());
  if (!line_id.has_value()) {
    return;
  }
  const auto drawn = shape_content_of(document, *line_id);
  CHECK(drawn.fill.kind == patchy::VectorFillKind::None);
  CHECK(drawn.stroke.enabled && drawn.stroke.width == 4.0);
  auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto line_untouched = [&](const patchy::VectorShapeContent& before) {
    const auto now = shape_content_of(document, *line_id);
    CHECK(now.fill.kind == before.fill.kind && now.fill.color == before.fill.color);
    CHECK(now.stroke.enabled == before.stroke.enabled && now.stroke.width == before.stroke.width);
    CHECK(now.stroke.content.color == before.stroke.content.color);
    CHECK(now.stroke.dashes == before.stroke.dashes && now.stroke.alignment == before.stroke.alignment);
    CHECK(now.path == before.path);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  };
  const auto select_line = [&] {
    MainWindowTestAccess::select_layers(window, {*line_id}, *line_id);
    QApplication::processEvents();
  };
  const auto rgb = [](QColor color) {
    return patchy::RgbColor{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                            static_cast<std::uint8_t>(color.blue())};
  };
  const auto pick_foreground = [&](bool for_stroke, QColor color) {
    canvas->set_primary_color(color);
    QApplication::processEvents();
    pick_paint_menu_entry(window, for_stroke,
                          for_stroke ? "vectorStrokeForegroundAction" : "vectorFillForegroundAction");
    QApplication::processEvents();
  };

  require_action(window, "toolPolygonAction")->trigger();
  QApplication::processEvents();
  both->click();
  QApplication::processEvents();
  // The reporter's case: the line filled here.
  save_widget_artifact("issue_858_polygon_bar_line_selected", window);
  line_untouched(drawn);
  fill_only->click();
  QApplication::processEvents();
  line_untouched(drawn);

  for (const char* tool : {"toolPolygonAction", "toolCustomShapeAction"}) {
    select_line();
    require_action(window, tool)->trigger();
    QApplication::processEvents();
    const bool polygon = std::string_view(tool) == "toolPolygonAction";
    const QColor fill = polygon ? QColor(210, 40, 30) : QColor(30, 90, 220);
    const QColor stroke = polygon ? QColor(250, 200, 10) : QColor(140, 20, 160);
    const double stroke_width = polygon ? 7.0 : 9.0;
    both->click();
    QApplication::processEvents();
    pick_foreground(false, fill);
    pick_foreground(true, stroke);
    width->setValue(stroke_width);
    Q_EMIT width->editingFinished();
    dashes->setCurrentIndex(dashes->findData(static_cast<int>(patchy::StrokeDashPreset::Dashed)));
    align->setCurrentIndex(align->findData(static_cast<int>(patchy::VectorStrokeAlignment::Outside)));
    QApplication::processEvents();
    line_untouched(drawn);
    // The bar keeps what was set, also when the line is selected again.
    select_line();
    CHECK(both->isChecked());
    CHECK(width->value() == stroke_width);
    CHECK(align->currentData().toInt() == static_cast<int>(patchy::VectorStrokeAlignment::Outside));
    // The next shape is drawn with it.
    shape_drag(*canvas, QPoint(460, 120), QPoint(560, 220));
    const auto next_id = document.active_layer_id();
    CHECK(next_id.has_value() && *next_id != *line_id);
    if (!next_id.has_value() || *next_id == *line_id) {
      return;
    }
    const auto next = shape_content_of(document, *next_id);
    CHECK(next.fill.kind == patchy::VectorFillKind::Solid);
    CHECK(next.fill.color == rgb(fill));
    CHECK(next.stroke.enabled && next.stroke.width == stroke_width);
    CHECK(next.stroke.content.color == rgb(stroke));
    CHECK(!next.stroke.dashes.empty());
    CHECK(next.stroke.alignment == patchy::VectorStrokeAlignment::Outside);
    // A shape of the tool's own kind takes the bar's edits.
    fill_only->click();
    QApplication::processEvents();
    CHECK(!shape_content_of(document, *next_id).stroke.enabled);
    depth = MainWindowTestAccess::active_session_undo_depth(window);
    line_untouched(drawn);
  }

  // The Pen's bar too, with its width and height fields.
  select_line();
  require_action(window, "toolPenAction")->trigger();
  QApplication::processEvents();
  auto* bar_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorShapeWidthSpin"));
  auto* properties_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesShapeWidthSpin"));
  auto* properties_height = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesShapeHeightSpin"));
  CHECK(bar_width != nullptr && properties_width != nullptr && properties_height != nullptr);
  if (bar_width == nullptr || properties_width == nullptr || properties_height == nullptr) {
    return;
  }
  pick_foreground(false, QColor(5, 6, 7));
  width->setValue(3.0);
  Q_EMIT width->editingFinished();
  QApplication::processEvents();
  line_untouched(drawn);
  CHECK(!bar_width->isEnabled() && bar_width->value() == 0.0);
  // The Properties panel still sizes it, and keeps the other side.
  const double shown_height = properties_height->value();
  CHECK(properties_width->isEnabled() && properties_width->value() > 100.0 && shown_height > 100.0);
  properties_width->setValue(200.0);
  Q_EMIT properties_width->editingFinished();
  QApplication::processEvents();
  const auto bounds = shape_content_of(document, *line_id).path.bounds();
  CHECK(bounds.has_value());
  if (bounds.has_value()) {
    CHECK(std::abs(bounds->right - bounds->left - 200.0) < 0.6);
    CHECK(std::abs(bounds->bottom - bounds->top - shown_height) < 0.6);
  }
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();

  // Line's bar shows the line and edits it.
  require_action(window, "toolLineAction")->trigger();
  QApplication::processEvents();
  select_line();
  CHECK(stroke_only->isChecked() && width->value() == 4.0);
  depth = MainWindowTestAccess::active_session_undo_depth(window);
  both->click();
  QApplication::processEvents();
  CHECK(shape_content_of(document, *line_id).fill.kind != patchy::VectorFillKind::None);
  width->setValue(6.0);
  Q_EMIT width->editingFinished();
  weight->setValue(20.0);
  Q_EMIT weight->editingFinished();
  QApplication::processEvents();
  const auto edited = shape_content_of(document, *line_id);
  CHECK(edited.stroke.width == 6.0);
  CHECK(edited.origination.size() == 1 && edited.origination.front().line_weight == 20.0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 3);
}

// Which tool's bar a shape belongs to (GitHub #858): a rounded rectangle is the Rectangle
// tool's, also after a turn that ends its live corner radius; a layer of two kinds belongs to
// both their tools and the Pen; a Pen path only to the Pen; and Path Select edits every one.
void ui_options_bar_edits_shapes_of_its_own_kind() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  store_own_shape_paints(QColor(0xdc, 0x1e, 0x1e), QColor(0x1e, 0x3c, 0xdc), 3.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  CHECK(radius != nullptr && width != nullptr);
  if (radius == nullptr || width == nullptr) {
    return;
  }
  radius->setValue(20);
  Q_EMIT radius->editingFinished();
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto id = document.active_layer_id();
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  CHECK(shape_content_of(document, *id).origination.front().kind == patchy::LiveShapeKind::RoundedRectangle);
  double next_width = 5.0;
  // Sets a new stroke width on `tool`'s bar and says whether the layer took it.
  const auto tool_edits = [&](const QString& tool, patchy::LayerId layer) {
    require_action_by_text(window, tool)->trigger();
    MainWindowTestAccess::select_layers(window, {layer}, layer);
    QApplication::processEvents();
    next_width += 1.0;
    width->setValue(next_width);
    Q_EMIT width->editingFinished();
    QApplication::processEvents();
    return shape_content_of(document, layer).stroke.width == next_width;
  };
  const auto rect = QStringLiteral("Rect");
  const auto ellipse = QStringLiteral("Ellipse");
  const auto pen = QStringLiteral("Pen");
  const auto path_select = QStringLiteral("Path Select");
  CHECK(tool_edits(rect, *id));
  CHECK(!tool_edits(ellipse, *id));
  CHECK(!tool_edits(pen, *id));
  CHECK(tool_edits(path_select, *id));
  require_action_by_text(window, rect)->trigger();
  QApplication::processEvents();
  radius->setValue(30);
  Q_EMIT radius->editingFinished();
  QApplication::processEvents();
  CHECK(shape_content_of(document, *id).origination.front().corner_radii.front() == 30.0);

  // Turned by a free angle it is a plain path, and still the Rectangle tool's.
  const auto angle = 0.5;
  patchy::transform_layer_vector_data(document, *document.find_layer(*id),
                                      {std::cos(angle), std::sin(angle), -std::sin(angle), std::cos(angle), 150.0, -40.0},
                                      patchy::Rect::from_size(document.width(), document.height()));
  canvas->document_changed();
  CHECK(shape_content_of(document, *id).origination.empty());
  CHECK(tool_edits(rect, *id));
  CHECK(!tool_edits(ellipse, *id));
  CHECK(!tool_edits(pen, *id));

  // An ellipse added to the layer: both tools, and the Pen.
  require_action_by_text(window, ellipse)->trigger();
  MainWindowTestAccess::select_layers(window, {*id}, *id);
  QApplication::processEvents();
  const auto from = canvas->widget_position_for_document_point(QPoint(330, 260));
  const auto to = canvas->widget_position_for_document_point(QPoint(430, 340));
  drag(*canvas, from, to, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(document.active_layer_id() == id);
  CHECK(shape_content_of(document, *id).origination.size() == 1);
  CHECK(tool_edits(ellipse, *id));
  CHECK(tool_edits(rect, *id));
  CHECK(tool_edits(pen, *id));
  CHECK(!tool_edits(QStringLiteral("Line"), *id));

  // A plain path is the Pen's.
  auto content = shape_content_of(document, *id);
  content.origination.clear();
  content.drawn_kinds.clear();
  document.find_layer(*id)->set_vector_shape(std::move(content));
  CHECK(tool_edits(pen, *id));
  CHECK(!tool_edits(rect, *id));
  CHECK(!tool_edits(QStringLiteral("Custom Shape"), *id));
  CHECK(tool_edits(path_select, *id));
}

// Shape mode has the Fill only, Stroke only and Both buttons too. They show what the selected
// shape draws and change it as one undo step each: Stroke only sets its fill to none, Fill only
// turns its stroke off and keeps the width, Both brings both back, and the group of a part
// that is not drawn leaves the bar. Shape Appearance's No Fill and a width of 0 do the same, and the
// buttons follow. A new shape starts as the buttons say.
void ui_shape_mode_draw_buttons_edit_selected_shapes() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  store_own_shape_paints(QColor(0xdc, 0x1e, 0x1e), QColor(0x1e, 0x3c, 0xdc), 3.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* fill = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawFillButton"));
  auto* stroke = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawStrokeButton"));
  auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
  auto* fill_swatch = window.findChild<QWidget*>(QStringLiteral("vectorFillSwatchButton"));
  auto* stroke_swatch = window.findChild<QWidget*>(QStringLiteral("vectorStrokeSwatchButton"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  CHECK(fill != nullptr && stroke != nullptr && both != nullptr);
  CHECK(fill_swatch != nullptr && stroke_swatch != nullptr && stroke_width != nullptr);
  if (fill == nullptr || stroke == nullptr || both == nullptr || fill_swatch == nullptr || stroke_swatch == nullptr ||
      stroke_width == nullptr) {
    return;
  }
  CHECK(fill->isVisible() && stroke->isVisible() && both->isVisible());
  CHECK(fill->isChecked());

  const auto first = make_rect_shape_layer(window, *canvas);
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).fill.kind == patchy::VectorFillKind::Solid);
  CHECK(!shape_content_of(document, first).stroke.enabled);
  CHECK(fill->isChecked());
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);

  // Both: the stroke comes on at the kept width, one undo step.
  both->click();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  auto content = shape_content_of(document, first);
  CHECK(content.fill.kind == patchy::VectorFillKind::Solid);
  CHECK(content.stroke.enabled && content.stroke.width == 3.0);
  CHECK(stroke_width->value() == 3.0);
  CHECK(stroke_width->isVisible() && stroke_swatch->isVisible());
  // (Read off the edge's midpoint, where the Rectangle tool's resize handle sits.)
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 140)), QColor(0xdc, 0x1e, 0x1e), 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(101, 140)), QColor(0x1e, 0x3c, 0xdc), 12));

  // Stroke only: the fill is none, the stroke stays.
  stroke->click();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  content = shape_content_of(document, first);
  CHECK(content.fill.kind == patchy::VectorFillKind::None);
  CHECK(content.stroke.enabled);
  CHECK(!fill_swatch->isVisible() && stroke_swatch->isVisible());  // the Fill group left the bar
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 140)), Qt::white, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(101, 140)), QColor(0x1e, 0x3c, 0xdc), 12));

  // Undo brings the fill back, and the buttons follow the shape.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).fill.kind == patchy::VectorFillKind::Solid);
  CHECK(both->isChecked());
  CHECK(fill_swatch->isVisible());

  // Fill only: the stroke goes off and keeps its width; the field reads 0.
  fill->click();
  QApplication::processEvents();
  content = shape_content_of(document, first);
  CHECK(content.fill.kind == patchy::VectorFillKind::Solid);
  CHECK(!content.stroke.enabled && content.stroke.width == 3.0);
  CHECK(stroke_width->value() == 0.0);
  CHECK(!stroke_swatch->isVisible() && !stroke_width->isVisible());  // and so did the Stroke group

  // A shape with no fill and no stroke (No Fill is off this bar's menu; Path Select's Fill
  // menu and Shape Appearance still have it) checks no button. Both then brings back the
  // solid fill and the stroke.
  require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
  QApplication::processEvents();
  pick_paint_menu_entry(window, false, "vectorFillNoneAction");
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).fill.kind == patchy::VectorFillKind::None);
  CHECK(!fill->isChecked() && !stroke->isChecked() && !both->isChecked());
  both->click();
  QApplication::processEvents();
  content = shape_content_of(document, first);
  CHECK(content.fill.kind == patchy::VectorFillKind::Solid && content.stroke.enabled);
  CHECK(content.fill.color == (patchy::RgbColor{0xdc, 0x1e, 0x1e}));

  // A new shape starts as the buttons say: Stroke only makes an unfilled, stroked shape.
  stroke->click();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(100, 300), QPoint(300, 420));
  const auto second = document.active_layer_id();
  CHECK(second.has_value() && *second != first);
  if (second.has_value()) {
    content = shape_content_of(document, *second);
    CHECK(content.fill.kind == patchy::VectorFillKind::None);
    CHECK(content.stroke.enabled && content.stroke.width == 3.0);
    CHECK(stroke->isChecked());
  }
  // Selecting the first shape again shows its own state... it was left Stroke only too, so
  // give it a fill and check the buttons read each shape.
  MainWindowTestAccess::select_layers(window, {first}, first);
  QApplication::processEvents();
  CHECK(stroke->isChecked());
  both->click();
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).fill.kind == patchy::VectorFillKind::Solid);
  if (second.has_value()) {
    CHECK(shape_content_of(document, *second).fill.kind == patchy::VectorFillKind::None);  // untouched
    MainWindowTestAccess::select_layers(window, {*second}, *second);
    QApplication::processEvents();
    CHECK(stroke->isChecked() && !both->isChecked());
    MainWindowTestAccess::select_layers(window, {first}, first);
    QApplication::processEvents();
    CHECK(both->isChecked());
  }
  // The choice is saved with the tool settings in the keys it always had.
  MainWindowTestAccess::save_tool_settings(window);
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("tools/vectorStrokeEnabled")).toBool());
  CHECK(settings.value(QStringLiteral("tools/shapeFill")).toBool());
}

// The stroke's alignment is on the bar (Inside, Center, Outside): it shows and edits the
// selected shape's alignment, one undo step, as Shape Appearance's Align does; new shapes take
// it (Inside until it is changed); Pixels mode paints with the same value; it is saved.
void ui_shape_mode_alignment_list_edits_and_seeds() {
  using patchy::ui::MainWindowTestAccess;
  using Align = patchy::VectorStrokeAlignment;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  store_own_shape_paints(QColor(0xdc, 0x1e, 0x1e), QColor(0x1e, 0x3c, 0xdc), 8.0, true);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* align = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeAlignCombo"));
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(align != nullptr && mode != nullptr);
  if (align == nullptr || mode == nullptr) {
    return;
  }
  const auto shown = [&] { return static_cast<Align>(align->currentData().toInt()); };
  CHECK(align->isVisible() && align->isEnabled());
  CHECK(align->count() == 3);
  CHECK(shown() == Align::Inside);

  const auto first = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).stroke.alignment == Align::Inside);
  // (Read off the edge's midpoint, where the Rectangle tool's resize handle sits.)
  CHECK(color_close(canvas_pixel(*canvas, QPoint(104, 140)), QColor(0x1e, 0x3c, 0xdc), 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(94, 140)), Qt::white, 12));

  // Outside: the selected shape's stroke moves outside its outline, one undo step.
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  align->setCurrentIndex(align->findData(static_cast<int>(Align::Outside)));
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(shape_content_of(document, first).stroke.alignment == Align::Outside);
  CHECK(shape_content_of(document, first).stroke.width == 8.0);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(96, 140)), QColor(0x1e, 0x3c, 0xdc), 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(104, 140)), QColor(0xdc, 0x1e, 0x1e), 12));
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).stroke.alignment == Align::Inside);
  CHECK(shown() == Align::Inside);

  // Center, then a new shape: it takes the list's value.
  align->setCurrentIndex(align->findData(static_cast<int>(Align::Center)));
  QApplication::processEvents();
  CHECK(shape_content_of(document, first).stroke.alignment == Align::Center);
  shape_drag(*canvas, QPoint(100, 300), QPoint(300, 420));
  const auto second = document.active_layer_id();
  CHECK(second.has_value() && *second != first);
  if (!second.has_value()) {
    return;
  }
  CHECK(shape_content_of(document, *second).stroke.alignment == Align::Center);

  // The list shows the selected shape's own alignment.
  align->setCurrentIndex(align->findData(static_cast<int>(Align::Outside)));
  QApplication::processEvents();
  CHECK(shape_content_of(document, *second).stroke.alignment == Align::Outside);
  CHECK(shape_content_of(document, first).stroke.alignment == Align::Center);
  MainWindowTestAccess::select_layers(window, {first}, first);
  QApplication::processEvents();
  CHECK(shown() == Align::Center);
  MainWindowTestAccess::select_layers(window, {*second}, *second);
  QApplication::processEvents();
  CHECK(shown() == Align::Outside);

  // Shape Appearance's Align and the list are one value.
  bool drove_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* dialog_align = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokeAlignCombo"));
    CHECK(dialog_align != nullptr);
    if (dialog_align != nullptr) {
      CHECK(static_cast<Align>(dialog_align->currentData().toInt()) == Align::Outside);
      dialog_align->setCurrentIndex(dialog_align->findData(static_cast<int>(Align::Inside)));
      drove_dialog = true;
    }
    dialog->accept();
  }));
  MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(drove_dialog);
  CHECK(shape_content_of(document, *second).stroke.alignment == Align::Inside);
  CHECK(shown() == Align::Inside);

  // Pixels mode paints with the same list and the same value.
  align->setCurrentIndex(align->findData(static_cast<int>(Align::Outside)));
  mode->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(align->isVisible() && shown() == Align::Outside);
  CHECK(canvas->shape_pixel_style().line.has_value());
  CHECK(canvas->shape_pixel_style().line.has_value() &&
        canvas->shape_pixel_style().line->alignment == Align::Outside);
  align->setCurrentIndex(align->findData(static_cast<int>(Align::Center)));
  QApplication::processEvents();
  CHECK(canvas->shape_pixel_style().line.has_value() &&
        canvas->shape_pixel_style().line->alignment == Align::Center);
  // In Pixels mode the list does not touch the shape layers.
  CHECK(shape_content_of(document, *second).stroke.alignment == Align::Outside);

  // Saved, and read back by the next window.
  MainWindowTestAccess::save_tool_settings(window);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("tools/vectorStrokeAlign")).toString() ==
        QStringLiteral("center"));
  // The Line bar has the list too, with a value of its own
  // (ui_line_bar_draw_mode_buttons_and_alignment_list).
  require_action(window, "toolLineAction")->trigger();
  mode->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(align->isVisible());
}

// One dash list everywhere: in Pixels mode it is the full list, and a saved stroke preset
// picked there paints its alignment, caps, corners, dashes and offset as pixels.
void ui_shape_pixels_mode_paints_a_saved_stroke_preset() {
  using patchy::ui::MainWindowTestAccess;
  using patchy::ui::StrokeStylePreset;
  SettingsValueRestorer saved_presets{QString::fromLatin1(patchy::ui::kStrokeStylePresetsKey)};
  const StrokeStylePreset outside_dashes{QStringLiteral("Outside dashes"), patchy::VectorStrokeAlignment::Outside,
                                         patchy::VectorStrokeCap::Butt, patchy::VectorStrokeJoin::Bevel,
                                         std::vector<double>{3.0, 2.0}, 0.0};
  patchy::ui::save_stroke_style_presets({outside_dashes});
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  const QColor blue(0x1e, 0x3c, 0xdc);
  store_own_shape_paints(red, blue, 6.0, true);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  select_pixels_mode(window, "toolRectAction");
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeDashCombo"));
  auto* align = window.findChild<QComboBox*>(QStringLiteral("vectorStrokeAlignCombo"));
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(combo != nullptr && align != nullptr && radius != nullptr);
  if (combo == nullptr || align == nullptr || radius == nullptr) {
    return;
  }
  radius->setValue(0);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  // The full list: the built-ins, the saved presets, Custom, Manage Presets....
  CHECK(combo->isVisible() && combo->isEnabled());
  const int saved_row = combo->findText(QStringLiteral("Outside dashes"));
  CHECK(saved_row >= 0);
  CHECK(combo->findText(QStringLiteral("Manage Presets...")) >= 0);
  CHECK(window.findChild<QWidget*>(QStringLiteral("shapePixelStrokeDashCombo")) == nullptr);
  combo->setCurrentIndex(saved_row);
  QApplication::processEvents();
  CHECK(combo->currentText() == QStringLiteral("Outside dashes"));
  // The preset's alignment shows in the list beside it, and the canvas has every line setting.
  CHECK(static_cast<patchy::VectorStrokeAlignment>(align->currentData().toInt()) ==
        patchy::VectorStrokeAlignment::Outside);
  const auto style = canvas->shape_pixel_style();
  CHECK(style.line.has_value());
  if (style.line.has_value()) {
    CHECK(patchy::ui::stroke_matches_style_preset(*style.line, outside_dashes));
    CHECK(style.line->width == 6.0);
  }
  const auto layer_count = document.layers().size();
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  shape_drag(*canvas, QPoint(100, 100), QPoint(299, 219));
  CHECK(document.layers().size() == layer_count);  // pixels, no shape layer
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  // The fill, and outside it the 6 px stroke in dashes of 18 px with gaps of 12 px.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 160)), red, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(103, 160)), red, 12));  // nothing inside the outline
  int dashes = 0;
  int gaps = 0;
  bool in_dash = false;
  const CanvasGrab dash_row(*canvas);
  for (int x = 110; x < 290; ++x) {
    const QColor pixel = dash_row.pixel(QPoint(x, 97));
    const bool dash = color_close(pixel, blue, 12);
    const bool gap = color_close(pixel, Qt::white, 12);
    if (dash && !in_dash) {
      ++dashes;
    } else if (gap && in_dash) {
      ++gaps;
    }
    in_dash = dash ? true : gap ? false : in_dash;
  }
  CHECK(dashes >= 4);
  CHECK(gaps >= 4);
  save_widget_artifact("issue_716_pixels_saved_stroke_preset", *canvas);
  // A built-in pick still works, and keeps the alignment the preset set.
  combo->setCurrentIndex(combo->findData(static_cast<int>(patchy::StrokeDashPreset::Solid)));
  QApplication::processEvents();
  const auto solid_style = canvas->shape_pixel_style();
  CHECK(solid_style.line.has_value() && solid_style.line->dashes.empty());
  CHECK(solid_style.line.has_value() && solid_style.line->alignment == patchy::VectorStrokeAlignment::Outside);
}

// One paint picker and one remembered paint everywhere: Pixels mode paints the bar's gradient
// and pattern, as a fill and as a stroke, through the shape layer's own rendering over the
// shape's box. Foreground Color in the menus is a one-time pick in both modes.
void ui_shape_pixels_mode_paints_gradient_pattern_and_foreground() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  store_own_shape_paints(QColor(0xdc, 0x1e, 0x1e), QColor(0x14, 0x14, 0x14), 10.0, true);
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/vectorStrokeAlign"), QStringLiteral("inside"));
    settings.sync();
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  select_pixels_mode(window, "toolRectAction");
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(radius != nullptr && both != nullptr && mode != nullptr);
  if (radius == nullptr || both == nullptr || mode == nullptr) {
    return;
  }
  radius->setValue(0);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  CHECK(both->isChecked());
  const auto layer_count = document.layers().size();

  patchy::VectorFill gradient;
  gradient.kind = patchy::VectorFillKind::Gradient;
  gradient.gradient.color_stops = {patchy::GradientColorStop{0.0F, patchy::RgbColor{220, 30, 30}, 0.5F},
                                   patchy::GradientColorStop{1.0F, patchy::RgbColor{30, 60, 220}, 0.5F}};
  gradient.gradient.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F},
                                   patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
  gradient.gradient.type = patchy::LayerStyleGradientType::Linear;
  gradient.gradient.angle_degrees = 0.0F;
  gradient.gradient.scale = 1.0F;

  // A pattern of 8 px green and yellow columns, in the document's pattern store.
  patchy::PatternResource columns;
  columns.id = "ui-shared-shape-row-columns";
  columns.name = "Columns";
  columns.tile = patchy::PixelBuffer(16, 16, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < 16; ++x) {
      auto* px = columns.tile.pixel(x, y);
      px[0] = x < 8 ? 20 : 240;
      px[1] = x < 8 ? 200 : 220;
      px[2] = x < 8 ? 40 : 30;
      px[3] = 255;
    }
  }
  document.metadata().patterns.adopt(columns);
  patchy::VectorFill pattern;
  pattern.kind = patchy::VectorFillKind::Pattern;
  pattern.pattern_id = columns.id;
  pattern.pattern_linked = false;
  const QColor green(20, 200, 40);
  const QColor yellow(240, 220, 30);

  // A gradient fill with a solid stroke inside it: red at the box's left, blue at its right.
  MainWindowTestAccess::current_vector_fill(window) = gradient;
  MainWindowTestAccess::update_vector_swatch_icons(window);
  QApplication::processEvents();
  CHECK(canvas->shape_pixel_style().fill_paint.has_value() &&
        canvas->shape_pixel_style().fill_paint->kind == patchy::VectorFillKind::Gradient);
  auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  shape_drag(*canvas, QPoint(40, 40), QPoint(239, 139));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(document.layers().size() == layer_count);
  QColor left = canvas_pixel(*canvas, QPoint(54, 90));
  QColor right = canvas_pixel(*canvas, QPoint(226, 90));
  CHECK(left.red() > 180 && left.blue() < 80);
  CHECK(right.blue() > 180 && right.red() < 80);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(44, 90)), QColor(0x14, 0x14, 0x14), 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(36, 90)), Qt::white, 12));

  // A pattern fill with a gradient stroke: the tile's columns inside, the stroke red at the
  // left edge and blue at the right one.
  MainWindowTestAccess::current_vector_fill(window) = pattern;
  MainWindowTestAccess::current_vector_stroke_paint(window) = gradient;
  MainWindowTestAccess::update_vector_swatch_icons(window);
  QApplication::processEvents();
  CHECK(canvas->shape_pixel_style().patterns != nullptr);
  depth = MainWindowTestAccess::active_session_undo_depth(window);
  shape_drag(*canvas, QPoint(40, 200), QPoint(239, 299));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  int green_pixels = 0;
  int yellow_pixels = 0;
  const CanvasGrab fill_row(*canvas);
  for (int x = 60; x < 220; ++x) {
    const QColor pixel = fill_row.pixel(QPoint(x, 250));
    green_pixels += color_close(pixel, green, 12) ? 1 : 0;
    yellow_pixels += color_close(pixel, yellow, 12) ? 1 : 0;
  }
  CHECK(green_pixels >= 70 && yellow_pixels >= 70);
  left = canvas_pixel(*canvas, QPoint(44, 250));
  right = canvas_pixel(*canvas, QPoint(235, 250));
  CHECK(left.red() > 180 && left.blue() < 90);
  CHECK(right.blue() > 180 && right.red() < 90);

  // A pattern stroke over a gradient fill, on an ellipse.
  require_action(window, "toolEllipseAction")->trigger();
  MainWindowTestAccess::current_vector_fill(window) = gradient;
  MainWindowTestAccess::current_vector_stroke_paint(window) = pattern;
  MainWindowTestAccess::update_vector_swatch_icons(window);
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(300, 40), QPoint(499, 139));
  const QColor ring = canvas_pixel(*canvas, QPoint(304, 90));
  CHECK(color_close(ring, green, 12) || color_close(ring, yellow, 12));
  const QColor middle = canvas_pixel(*canvas, QPoint(400, 90));
  CHECK(middle.red() > 60 && middle.blue() > 60 && middle.green() < 90);  // mid-gradient
  CHECK(color_close(canvas_pixel(*canvas, QPoint(304, 44)), Qt::white, 12));  // outside the ellipse
  save_widget_artifact("issue_716_pixels_gradient_and_pattern", *canvas);

  // Foreground Color in the Fill menu is a one-time pick, in both modes: the fill becomes the
  // foreground color as it is now, one paint for Shape and Pixels modes.
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* fill_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorFillSwatchButton"));
  CHECK(fill_swatch != nullptr);
  if (fill_swatch == nullptr) {
    return;
  }
  const auto swatch_color = [&] {
    const QImage icon = fill_swatch->icon().pixmap(fill_swatch->iconSize()).toImage();
    return icon.pixelColor(icon.width() / 2, icon.height() / 2);
  };
  const QColor teal(20, 150, 140);
  canvas->set_secondary_color(teal);
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->primary_color() == teal);
  // The foreground color alone changes nothing: the fill is still the gradient.
  CHECK(MainWindowTestAccess::current_shape_appearance(window).fill.kind == patchy::VectorFillKind::Gradient);
  pick_paint_menu_entry(window, false, "vectorFillForegroundAction");
  CHECK(MainWindowTestAccess::current_shape_appearance(window).fill.kind == patchy::VectorFillKind::Solid);
  CHECK(MainWindowTestAccess::current_shape_appearance(window).fill.color == (patchy::RgbColor{20, 150, 140}));
  CHECK(canvas->shape_pixel_style().fill_paint.has_value() &&
        canvas->shape_pixel_style().fill_paint->color == (patchy::RgbColor{20, 150, 140}));
  CHECK(color_close(swatch_color(), teal, 12));
  shape_drag(*canvas, QPoint(300, 200), QPoint(499, 299));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(400, 250)), teal, 12));
  // It does not follow the foreground color afterwards.
  const QColor orange(200, 120, 20);
  canvas->set_secondary_color(orange);
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->primary_color() == orange);
  CHECK(MainWindowTestAccess::current_shape_appearance(window).fill.color == (patchy::RgbColor{20, 150, 140}));
  CHECK(color_close(swatch_color(), teal, 12));
  // Shape mode shows the same paint and the same menu entry, and a new shape layer takes it.
  mode->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(color_close(swatch_color(), teal, 12));
  shape_drag(*canvas, QPoint(560, 200), QPoint(700, 299));
  const auto shape = document.active_layer_id();
  CHECK(document.layers().size() == layer_count + 1);
  if (!shape.has_value() || document.layers().size() != layer_count + 1) {
    return;
  }
  CHECK(shape_content_of(document, *shape).fill.color == (patchy::RgbColor{20, 150, 140}));
  // Picked with the shape selected, the entry recolors it (one undo step) and sets the bar.
  const auto depth_before_pick = MainWindowTestAccess::active_session_undo_depth(window);
  pick_paint_menu_entry(window, false, "vectorFillForegroundAction");
  CHECK(shape_content_of(document, *shape).fill.color == (patchy::RgbColor{200, 120, 20}));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth_before_pick + 1);
  CHECK(color_close(swatch_color(), orange, 12));
  // Pixels mode paints with that same paint.
  mode->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(canvas->shape_pixel_style().fill_paint.has_value() &&
        canvas->shape_pixel_style().fill_paint->color == (patchy::RgbColor{200, 120, 20}));
  CHECK(color_close(swatch_color(), orange, 12));
  // The paints are saved in the keys they always had.
  MainWindowTestAccess::save_tool_settings(window);
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("tools/vectorFillColor")).toString() == orange.name(QColor::HexRgb));
  CHECK(!settings.value(QStringLiteral("tools/vectorFillFollowsForeground")).toBool());
}

// Polygon and Custom Shape have Pixels mode: they paint the bar's fill and stroke onto the
// layer, one undo step, with no shape layer and no path. A layer mask takes the same shapes
// as grays, and the Pen stays vector only (its bar shows Path for a stored Pixels mode).
void ui_polygon_and_custom_shape_paint_pixels() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  const QColor blue(0x1e, 0x3c, 0xdc);
  store_own_shape_paints(red, blue, 6.0, true);
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/vectorStrokeAlign"), QStringLiteral("outside"));
    settings.sync();
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto& document = MainWindowTestAccess::document(window);
    select_pixels_mode(window, "toolPolygonAction");
    auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
    auto* sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
    auto* opacity = window.findChild<QSpinBox*>(QStringLiteral("shapePixelOpacitySpin"));
    auto* softness = window.findChild<QSpinBox*>(QStringLiteral("shapePixelSoftSpin"));
    auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
    CHECK(mode != nullptr && sides != nullptr && opacity != nullptr && softness != nullptr && both != nullptr);
    if (mode == nullptr || sides == nullptr || opacity == nullptr || softness == nullptr || both == nullptr) {
      return;
    }
    // Pixels is a real choice on these tools now.
    CHECK(mode->currentIndex() == 2);
    CHECK(canvas->vector_tool_mode() == patchy::ui::VectorToolMode::Pixels);
    CHECK(both->isVisible() && both->isChecked());
    CHECK(sides->isVisible() && opacity->isVisible() && softness->isVisible());
    sides->setValue(5);
    opacity->setValue(100);
    softness->setValue(0);
    QApplication::processEvents();
    const auto layer_count = document.layers().size();
    auto depth = MainWindowTestAccess::active_session_undo_depth(window);
    // A pentagon about (200, 200) with its first vertex straight up at (200, 110).
    shape_drag(*canvas, QPoint(200, 200), QPoint(200, 110));
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
    CHECK(document.layers().size() == layer_count);
    CHECK(std::as_const(document).paths().empty());
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 200)), red, 12));
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 125)), red, 12));
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 107)), blue, 12));   // the stroke outside the vertex
    CHECK(color_close(canvas_pixel(*canvas, QPoint(120, 120)), Qt::white, 12));  // outside the pentagon
    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 200)), Qt::white, 12));
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 107)), Qt::white, 12));
    // At 50% Opacity the fill and the stroke are one coat.
    opacity->setValue(50);
    QApplication::processEvents();
    shape_drag(*canvas, QPoint(200, 200), QPoint(200, 110));
    const QColor half_red((red.red() + 255) / 2, (red.green() + 255) / 2, (red.blue() + 255) / 2);
    CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 200)), half_red, 8));
    opacity->setValue(100);

    // Custom Shape: the picked shape stamped as pixels inside the dragged box.
    require_action(window, "toolCustomShapeAction")->trigger();
    QApplication::processEvents();
    CHECK(mode->currentIndex() == 2);
    CHECK(both->isVisible());
    depth = MainWindowTestAccess::active_session_undo_depth(window);
    shape_drag(*canvas, QPoint(420, 100), QPoint(620, 300));
    process_events_for(30);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
    CHECK(document.layers().size() == layer_count);
    CHECK(std::as_const(document).paths().empty());
    int red_pixels = 0;
    int blue_pixels = 0;
    // One grab sampled 4,900 times (canvas_pixel grabs the whole canvas on every call).
    const QImage frame = canvas->grab().toImage();
    for (int y = 96; y < 306; y += 3) {
      for (int x = 416; x < 626; x += 3) {
        const QColor pixel = frame.pixelColor(canvas->widget_position_for_document_point(QPoint(x, y)));
        red_pixels += color_close(pixel, red, 12) ? 1 : 0;
        blue_pixels += color_close(pixel, blue, 12) ? 1 : 0;
      }
    }
    CHECK(red_pixels > 200);
    CHECK(blue_pixels > 20);
    save_widget_artifact("issue_716_polygon_and_custom_shape_pixels", *canvas);
    // A click without a drag paints nothing and opens no Create dialog (that is Shape mode's).
    const auto point = canvas->widget_position_for_document_point(QPoint(700, 500));
    drag(*canvas, point, point);
    QApplication::processEvents();
    CHECK(QApplication::activeModalWidget() == nullptr);
    CHECK(document.layers().size() == layer_count);
    for (const QPoint probe : {QPoint(700, 500), QPoint(690, 500), QPoint(700, 510)}) {
      CHECK(color_close(canvas_pixel(*canvas, probe), Qt::white, 12));
    }

    // The Pen has no Pixels mode: Path shows, and the stored mode stays Pixels for the others.
    require_action(window, "toolPenAction")->trigger();
    QApplication::processEvents();
    CHECK(mode->currentIndex() == 1);
    CHECK(!both->isVisible());
    require_action(window, "toolPolygonAction")->trigger();
    QApplication::processEvents();
    CHECK(mode->currentIndex() == 2);
  }
  {
    // A layer mask takes a polygon and a custom shape: the fill's white reveals the layer.
    patchy::Document document(260, 200, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_pixels(260, 200, patchy::PixelFormat::rgb8(), Qt::white));
    auto& covered =
        document.add_pixel_layer("Red Fill", solid_pixels(260, 200, patchy::PixelFormat::rgb8(), QColor(220, 30, 30)));
    const auto covered_id = covered.id();
    patchy::PixelBuffer mask_pixels(260, 200, patchy::PixelFormat::gray8());
    mask_pixels.clear(0);
    covered.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 260, 200}, std::move(mask_pixels), 0, false});
    {
      auto settings = patchy::ui::app_settings();
      settings.setValue(QStringLiteral("tools/vectorFillColor"), QStringLiteral("#ffffff"));
      settings.setValue(QStringLiteral("tools/vectorStrokeEnabled"), false);
      settings.sync();
    }
    patchy::ui::MainWindow window;
    window.add_document_session(std::move(document), QStringLiteral("Mask Shapes"));
    show_window(window);
    auto* canvas = require_canvas(window);
    auto& doc = MainWindowTestAccess::document(window);
    canvas->set_layer_edit_target(patchy::ui::CanvasWidget::LayerEditTarget::Mask);
    select_pixels_mode(window, "toolPolygonAction");
    auto* sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
    CHECK(sides != nullptr);
    if (sides == nullptr) {
      return;
    }
    sides->setValue(5);
    canvas->set_brush_opacity(100);
    canvas->set_brush_softness(0);
    QApplication::processEvents();
    const auto layer_count = doc.layers().size();
    const auto mask_value = [&](int x, int y) {
      const auto* layer = std::as_const(doc).find_layer(covered_id);
      const auto* mask = layer != nullptr && layer->mask().has_value() ? &*layer->mask() : nullptr;
      CHECK(mask != nullptr);
      return mask != nullptr ? static_cast<int>(mask->pixels.pixel(x - mask->bounds.x, y - mask->bounds.y)[0]) : -1;
    };
    CHECK(mask_value(70, 100) == 0);
    shape_drag(*canvas, QPoint(70, 100), QPoint(70, 50));
    CHECK(doc.layers().size() == layer_count);
    CHECK(mask_value(70, 100) >= 250);  // inside the pentagon
    CHECK(mask_value(70, 60) >= 250);
    CHECK(mask_value(25, 55) == 0);     // outside it
    CHECK(color_close(canvas_pixel(*canvas, QPoint(70, 100)), QColor(220, 30, 30), 12));
    CHECK(color_close(canvas_pixel(*canvas, QPoint(25, 55)), Qt::white, 12));

    require_action(window, "toolCustomShapeAction")->trigger();
    QApplication::processEvents();
    shape_drag(*canvas, QPoint(140, 40), QPoint(240, 160));
    process_events_for(30);
    CHECK(doc.layers().size() == layer_count);
    int revealed = 0;
    for (int y = 40; y < 160; y += 2) {
      for (int x = 140; x < 240; x += 2) {
        revealed += mask_value(x, y) >= 250 ? 1 : 0;
      }
    }
    CHECK(revealed > 300);
    // One undo step for the stamp.
    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
    revealed = 0;
    for (int y = 40; y < 160; y += 2) {
      for (int x = 140; x < 240; x += 2) {
        revealed += mask_value(x, y) >= 250 ? 1 : 0;
      }
    }
    CHECK(revealed == 0);
    CHECK(mask_value(70, 100) >= 250);  // the polygon stays
  }
}

// GitHub #754: a Color, Gradient or Pattern fill layer is not a shape the options bar shows.
// With one selected (New Fill Layer leaves it selected) the bar's Fill stays the next shape's
// fill, the next shape is drawn with it, and a Fill edit in the bar sets the next shape's
// fill without repainting the fill layer (Fill Layer Settings edits that). A shape layer
// still shows its fill in the bar, and in a mixed selection the shape drives the bar.
void ui_options_bar_fill_skips_fill_layers() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  const patchy::RgbColor red_rgb{0xdc, 0x1e, 0x1e};
  store_own_shape_paints(red, QColor(0x1e, 0x3c, 0xdc), 3.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  canvas->set_primary_color(Qt::black);
  canvas->set_secondary_color(Qt::white);
  canvas->set_snap_enabled(false);

  // Layer > New Fill Layer > Gradient...: the layer is made and stays selected.
  require_action(window, "layerNewGradientFillAction")->trigger();
  QApplication::processEvents();
  if (auto* panel = window.findChild<QDialog*>(QStringLiteral("shapeAppearanceWindow")); panel != nullptr) {
    panel->close();
  }
  QApplication::processEvents();
  const auto fill_id = document.active_layer_id();
  CHECK(fill_id.has_value());
  if (!fill_id.has_value()) {
    return;
  }
  const auto fill_before = shape_content_of(document, *fill_id);
  CHECK(fill_before.path.empty() && fill_before.fill.kind == patchy::VectorFillKind::Gradient);
  const auto base_depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto bar_fill = [&] { return MainWindowTestAccess::current_shape_appearance(window).fill; };
  const auto fill_layer_unchanged = [&] {
    const auto* layer = std::as_const(document).find_layer(*fill_id);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr);
    if (layer == nullptr || layer->vector_shape() == nullptr) {
      return;
    }
    CHECK(layer->vector_shape()->fill == fill_before.fill);
    CHECK(layer->vector_shape()->path.empty());
  };

  // The Polygon tool: the bar keeps its own red fill, in the model and on the swatch.
  require_action(window, "toolPolygonAction")->trigger();
  QApplication::processEvents();
  auto* fill_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorFillSwatchButton"));
  auto* sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
  auto* inset = window.findChild<QSpinBox*>(QStringLiteral("polygonStarInsetSpin"));
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(fill_swatch != nullptr && sides != nullptr && inset != nullptr && mode != nullptr);
  if (fill_swatch == nullptr || sides == nullptr || inset == nullptr || mode == nullptr) {
    return;
  }
  sides->setValue(3);
  inset->setValue(0);
  QApplication::processEvents();
  const auto swatch_color = [&] {
    const QImage icon = fill_swatch->icon().pixmap(fill_swatch->iconSize()).toImage();
    return icon.pixelColor(icon.width() / 2, icon.height() / 2);
  };
  CHECK(document.active_layer_id() == fill_id);
  save_widget_artifact("issue_754_fill_layer_selected_polygon_bar", window);
  const auto bar_with_fill_layer = bar_fill();
  const QColor swatch_with_fill_layer = swatch_color();
  const bool swatch_marked_mixed = fill_swatch->property("appearanceMixed").toBool();
  const auto depth_with_fill_layer = MainWindowTestAccess::active_session_undo_depth(window);

  // A triangle is drawn next. Shift, pressed after the press, makes it upright (the report's
  // second half). Both shots are taken before anything is checked, so a run on code without
  // the fix still saves them.
  const auto widget = [&canvas](int x, int y) { return canvas->widget_position_for_document_point(QPoint(x, y)); };
  send_mouse(*canvas, QEvent::MouseButtonPress, widget(400, 420), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, widget(415, 250), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget(415, 250), Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();
  save_widget_artifact("issue_754_triangle_drawn_over_gradient_fill_layer", window);

  // With the fill layer selected the bar kept its own red fill, in the model and on the swatch.
  CHECK(bar_with_fill_layer.kind == patchy::VectorFillKind::Solid && bar_with_fill_layer.color == red_rgb);
  CHECK(fill_swatch->isVisible() && color_close(swatch_with_fill_layer, red, 12));
  CHECK(!swatch_marked_mixed);
  CHECK(depth_with_fill_layer == base_depth);
  // The triangle is red, on its own layer, and upright; the fill layer keeps its gradient.
  const auto triangle_id = document.active_layer_id();
  CHECK(triangle_id.has_value() && triangle_id != fill_id);
  if (!triangle_id.has_value() || triangle_id == fill_id) {
    return;
  }
  {
    const auto triangle = shape_content_of(document, *triangle_id);
    CHECK(triangle.fill.kind == patchy::VectorFillKind::Solid && triangle.fill.color == red_rgb);
    CHECK(triangle.path.subpaths.size() == 1 && triangle.path.subpaths.front().anchors.size() == 3);
    if (triangle.path.subpaths.size() == 1 && triangle.path.subpaths.front().anchors.size() == 3) {
      const auto& anchors = triangle.path.subpaths.front().anchors;
      CHECK(std::abs(anchors[0].anchor_x - 400.0) < 1e-9);                // straight above the center
      CHECK(std::abs(anchors[1].anchor_y - anchors[2].anchor_y) < 1e-9);  // a level base
    }
    // Beside the center, which carries the polygon's center point.
    CHECK(color_close(canvas_pixel(*canvas, QPoint(400, 380)), red, 12));
  }
  fill_layer_unchanged();

  // Every shape tool, and the Pen, reads the same bar with the fill layer selected again.
  MainWindowTestAccess::select_layers(window, {*fill_id}, *fill_id);
  QApplication::processEvents();
  for (const char* tool : {"toolRectAction", "toolEllipseAction", "toolLineAction", "toolCustomShapeAction",
                           "toolPenAction", "toolPolygonAction"}) {
    require_action(window, tool)->trigger();
    QApplication::processEvents();
    CHECK(document.active_layer_id() == fill_id);
    CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == red_rgb);
  }
  // Pixels mode paints with the bar's fill too.
  mode->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(canvas->shape_pixel_style().fill_paint.has_value() &&
        canvas->shape_pixel_style().fill_paint->kind == patchy::VectorFillKind::Solid &&
        canvas->shape_pixel_style().fill_paint->color == red_rgb);
  mode->setCurrentIndex(0);
  QApplication::processEvents();
  fill_layer_unchanged();

  // A Fill edit in the bar with the fill layer selected: the next shape's fill only.
  MainWindowTestAccess::select_layers(window, {*fill_id}, *fill_id);
  QApplication::processEvents();
  CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == red_rgb);
  auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const QColor teal(20, 150, 140);
  const patchy::RgbColor teal_rgb{20, 150, 140};
  canvas->set_primary_color(teal);
  pick_paint_menu_entry(window, false, "vectorFillForegroundAction");
  CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == teal_rgb);
  CHECK(color_close(swatch_color(), teal, 12));
  fill_layer_unchanged();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(!patchy::layer_vector_block_dirty(*std::as_const(document).find_layer(*fill_id)));
  // Stroke only and Both, the bar's fill switch, leave it alone as well.
  auto* stroke_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawStrokeButton"));
  auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
  auto* fill_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawFillButton"));
  CHECK(stroke_only != nullptr && both != nullptr && fill_only != nullptr);
  if (stroke_only == nullptr || both == nullptr || fill_only == nullptr) {
    return;
  }
  stroke_only->click();
  QApplication::processEvents();
  CHECK(bar_fill().kind == patchy::VectorFillKind::None);
  fill_layer_unchanged();
  both->click();
  QApplication::processEvents();
  fill_only->click();
  QApplication::processEvents();
  CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == teal_rgb);
  fill_layer_unchanged();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  // The canvas still shows the gradient fill layer under the triangle, not a teal canvas.
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(60, 60)), teal, 24));

  // A shape layer still shows its fill in the bar ...
  MainWindowTestAccess::select_layers(window, {*triangle_id}, *triangle_id);
  QApplication::processEvents();
  CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == red_rgb);
  CHECK(color_close(swatch_color(), red, 12));
  // ... and takes the bar's edits, one undo step.
  depth = MainWindowTestAccess::active_session_undo_depth(window);
  pick_paint_menu_entry(window, false, "vectorFillForegroundAction");
  CHECK(shape_content_of(document, *triangle_id).fill.color == teal_rgb);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);

  // Both selected, the fill layer the active one: the shape's fill is the bar's, and the
  // edit reaches the shape only.
  const QColor orange(200, 120, 20);
  const patchy::RgbColor orange_rgb{200, 120, 20};
  MainWindowTestAccess::select_layers(window, {*fill_id, *triangle_id}, *fill_id);
  QApplication::processEvents();
  CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == teal_rgb);
  CHECK(fill_swatch->property("appearanceMixed").toBool() == false);
  canvas->set_primary_color(orange);
  depth = MainWindowTestAccess::active_session_undo_depth(window);
  pick_paint_menu_entry(window, false, "vectorFillForegroundAction");
  CHECK(shape_content_of(document, *triangle_id).fill.color == orange_rgb);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  fill_layer_unchanged();

  // Back on the fill layer alone the bar keeps what it last showed, the next shape's fill.
  MainWindowTestAccess::select_layers(window, {*fill_id}, *fill_id);
  QApplication::processEvents();
  CHECK(bar_fill().kind == patchy::VectorFillKind::Solid && bar_fill().color == orange_rgb);
  CHECK(color_close(swatch_color(), orange, 12));
  fill_layer_unchanged();
}

// Shape and Pixels modes share one saved fill paint and one stroke paint. Settings written
// before that keep the look of the mode the tools were left in: a profile left in Pixels mode
// gets the Pixels look moved into the shared values (the Fill checkbox or the draw mode, the
// foreground color taken once or a color of its own, the brush size as the stroke's width, the
// dashes and the alignment); a profile left in Shape mode keeps its shape paints.
void ui_shape_fill_and_stroke_settings_migrate() {
  using patchy::ui::MainWindowTestAccess;
  using Align = patchy::VectorStrokeAlignment;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const auto clear_shape_keys = [] {
    auto settings = patchy::ui::app_settings();
    for (const char* key :
         {"tools/vectorToolMode", "tools/vectorFillColor", "tools/vectorStrokeColor", "tools/vectorStrokeEnabled",
          "tools/vectorStrokeWidth", "tools/vectorFillKind", "tools/vectorStrokePaintKind",
          "tools/vectorStrokeDashes", "tools/vectorStrokeStyle", "tools/vectorFillFollowsForeground",
          "tools/vectorStrokeFollowsForeground", "tools/vectorStrokeAlign", "tools/shapeFill",
          "tools/shapeDrawMode", "tools/shapePixelFillColor", "tools/shapePixelStrokeColor",
          "tools/shapePixelStrokeDashes", "tools/shapePixelStrokeAlign", "tools/brushSize",
          "tools/foregroundColor", "tools/activeTool"}) {
      settings.remove(QLatin1String(key));
    }
    settings.sync();
  };
  const auto set = [](const char* key, const QVariant& value) {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QLatin1String(key), value);
    settings.sync();
  };
  struct Seen {
    bool fill{false};
    bool stroke{false};
    patchy::RgbColor fill_color{};
    patchy::RgbColor stroke_color{};
    patchy::RgbColor pixel_fill_color{};  // what a pixel shape's fill paints with
    double width{0.0};
    Align alignment{Align::Inside};
    bool dashed{false};
    bool fill_only{false};
    bool stroke_only{false};
    bool both{false};
  };
  const auto open = [](bool save_after = false) {
    Seen seen;
    auto&& [window, canvas] = ShownWindowFixture{};
    require_action(window, "toolRectAction")->trigger();
    QApplication::processEvents();
    const auto style = canvas->shape_pixel_style();
    seen.fill = style.fill;
    seen.stroke = style.stroke;
    const auto next = MainWindowTestAccess::current_shape_appearance(window);
    seen.fill_color = next.fill.color;
    seen.stroke_color = next.stroke.content.color;
    if (style.fill_paint.has_value()) {
      seen.pixel_fill_color = style.fill_paint->color;
    }
    if (style.line.has_value()) {
      seen.width = style.line->width;
      seen.alignment = style.line->alignment;
      seen.dashed = !style.line->dashes.empty();
    }
    const auto checked = [&](const char* name) {
      auto* button = window.findChild<QAbstractButton*>(QLatin1String(name));
      return button != nullptr && button->isChecked();
    };
    seen.fill_only = checked("shapeDrawFillButton");
    seen.stroke_only = checked("shapeDrawStrokeButton");
    seen.both = checked("shapeDrawBothButton");
    if (save_after) {
      MainWindowTestAccess::save_tool_settings(window);
    }
    return seen;
  };

  // A new profile: a fill, no stroke, Inside for when there is one. The fill is the bar's
  // default paint in both modes; the foreground color has no say.
  clear_shape_keys();
  set("tools/foregroundColor", QStringLiteral("#22aa44"));
  auto seen = open();
  CHECK(seen.fill && !seen.stroke && seen.fill_only);
  CHECK(seen.fill_color == (patchy::RgbColor{0, 0, 0}));
  CHECK(seen.pixel_fill_color == seen.fill_color);
  CHECK(seen.alignment == Align::Inside);

  // 1.34, left in Pixels mode with Fill unchecked: an outline as wide as the brush, centered,
  // in the foreground color, which is the stroke's paint from here on.
  clear_shape_keys();
  set("tools/vectorToolMode", QStringLiteral("pixels"));
  set("tools/shapeFill", false);
  set("tools/brushSize", 9);
  set("tools/vectorFillColor", QStringLiteral("#102030"));
  set("tools/vectorStrokeColor", QStringLiteral("#405060"));
  set("tools/vectorStrokeEnabled", false);
  set("tools/foregroundColor", QStringLiteral("#22aa44"));
  seen = open();
  CHECK(!seen.fill && seen.stroke && seen.stroke_only);
  CHECK(seen.stroke_color == (patchy::RgbColor{0x22, 0xaa, 0x44}));
  CHECK(seen.width == 9.0);
  CHECK(seen.alignment == Align::Center);
  CHECK(!seen.dashed);

  // 1.34, Pixels mode with Fill checked: a fill in the foreground color.
  clear_shape_keys();
  set("tools/vectorToolMode", QStringLiteral("pixels"));
  set("tools/shapeFill", true);
  set("tools/vectorFillColor", QStringLiteral("#102030"));
  set("tools/foregroundColor", QStringLiteral("#22aa44"));
  seen = open();
  CHECK(seen.fill && !seen.stroke && seen.fill_only);
  CHECK(seen.fill_color == (patchy::RgbColor{0x22, 0xaa, 0x44}));
  CHECK(seen.pixel_fill_color == seen.fill_color);

  // The first Pixels row's own keys (the draw-mode buttons with colors of their own): Both,
  // its colors, dashes, Outside. Saving then writes the shared keys, so the next start reads
  // those.
  clear_shape_keys();
  set("tools/vectorToolMode", QStringLiteral("pixels"));
  set("tools/shapeFill", false);
  set("tools/shapeDrawMode", QStringLiteral("both"));
  set("tools/shapePixelFillColor", QStringLiteral("#dc1e1e"));
  set("tools/shapePixelStrokeColor", QStringLiteral("#1e3cdc"));
  set("tools/shapePixelStrokeDashes", QString::fromLatin1(patchy::stroke_dash_preset_token(
                                           patchy::StrokeDashPreset::Dashed)));
  set("tools/shapePixelStrokeAlign", QStringLiteral("outside"));
  set("tools/brushSize", 7);
  seen = open(true);
  CHECK(seen.fill && seen.stroke && seen.both);
  CHECK(seen.fill_color == (patchy::RgbColor{0xdc, 0x1e, 0x1e}));
  CHECK(seen.stroke_color == (patchy::RgbColor{0x1e, 0x3c, 0xdc}));
  CHECK(seen.width == 7.0);
  CHECK(seen.alignment == Align::Outside);
  CHECK(seen.dashed);
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.contains(QStringLiteral("tools/vectorFillFollowsForeground")));
    CHECK(!settings.value(QStringLiteral("tools/vectorFillFollowsForeground")).toBool());
    CHECK(settings.value(QStringLiteral("tools/vectorStrokeAlign")).toString() == QStringLiteral("outside"));
    CHECK(settings.value(QStringLiteral("tools/vectorFillColor")).toString() == QStringLiteral("#dc1e1e"));
    CHECK(settings.value(QStringLiteral("tools/vectorStrokeEnabled")).toBool());
    // The old keys change nothing once the shared ones exist.
    settings.setValue(QStringLiteral("tools/shapeDrawMode"), QStringLiteral("stroke"));
    settings.setValue(QStringLiteral("tools/shapePixelFillColor"), QStringLiteral("#00ff00"));
    settings.setValue(QStringLiteral("tools/brushSize"), 40);
    settings.sync();
  }
  seen = open();
  CHECK(seen.fill && seen.stroke && seen.both);
  CHECK(seen.fill_color == (patchy::RgbColor{0xdc, 0x1e, 0x1e}));
  CHECK(seen.width == 7.0);
  CHECK(seen.alignment == Align::Outside);
  CHECK(seen.dashed);

  // The build where Pixels mode could paint a part in the foreground color whatever the bar's
  // paint was: left in Pixels mode, that part becomes the foreground color, once.
  clear_shape_keys();
  set("tools/vectorToolMode", QStringLiteral("pixels"));
  set("tools/vectorFillColor", QStringLiteral("#102030"));
  set("tools/vectorStrokeColor", QStringLiteral("#405060"));
  set("tools/vectorStrokeEnabled", true);
  set("tools/vectorStrokeWidth", 4.0);
  set("tools/vectorFillFollowsForeground", true);
  set("tools/vectorStrokeFollowsForeground", false);
  set("tools/foregroundColor", QStringLiteral("#22aa44"));
  seen = open(true);
  CHECK(seen.fill && seen.stroke && seen.both);
  CHECK(seen.fill_color == (patchy::RgbColor{0x22, 0xaa, 0x44}));
  CHECK(seen.stroke_color == (patchy::RgbColor{0x40, 0x50, 0x60}));
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("tools/vectorFillFollowsForeground")).toBool());
  // The saved color is the bar's paint now: a later foreground color changes nothing.
  set("tools/foregroundColor", QStringLiteral("#0000ff"));
  seen = open();
  CHECK(seen.fill_color == (patchy::RgbColor{0x22, 0xaa, 0x44}));
  // The same build left in Shape mode keeps its shape paints.
  clear_shape_keys();
  set("tools/vectorToolMode", QStringLiteral("shape"));
  set("tools/vectorFillColor", QStringLiteral("#102030"));
  set("tools/vectorFillFollowsForeground", true);
  set("tools/foregroundColor", QStringLiteral("#22aa44"));
  seen = open();
  CHECK(seen.fill_color == (patchy::RgbColor{0x10, 0x20, 0x30}));
  CHECK(seen.pixel_fill_color == seen.fill_color);

  // 1.34 left in Shape mode: the shape paints stay as they were, with their stroke and
  // alignment, and pixel shapes paint with them.
  clear_shape_keys();
  set("tools/vectorToolMode", QStringLiteral("shape"));
  set("tools/shapeFill", false);  // the Pixels checkbox, unused in Shape mode
  set("tools/vectorFillColor", QStringLiteral("#102030"));
  set("tools/vectorStrokeColor", QStringLiteral("#405060"));
  set("tools/vectorStrokeEnabled", true);
  set("tools/vectorStrokeWidth", 4.0);
  set("tools/foregroundColor", QStringLiteral("#22aa44"));
  seen = open();
  CHECK(seen.fill && seen.stroke && seen.both);
  CHECK(seen.fill_color == (patchy::RgbColor{0x10, 0x20, 0x30}));
  CHECK(seen.stroke_color == (patchy::RgbColor{0x40, 0x50, 0x60}));
  CHECK(seen.pixel_fill_color == seen.fill_color);
  CHECK(seen.width == 4.0);
  CHECK(seen.alignment == Align::Inside);
  clear_shape_keys();
}

// The bars with the Fill only / Stroke only / Both buttons (Rectangle, Ellipse, Polygon, Custom
// Shape, and Line) have no No Fill in the Fill swatch's menu (Seth, November 13, 2026: picked with the
// stroke off it left a shape that draws nothing and no button checked): the menu starts with
// Foreground Color, in Shape and Pixels modes, and the Stroke menu is as it was. The Pen has
// no such buttons, so its Fill menu still leads with No Fill. A shape that already has no
// fill shows Stroke only with the Fill group off the bar, and Both brings its fill back.
void ui_shape_fill_menu_has_no_fill_only_without_draw_mode_buttons() {
  using patchy::ui::MainWindowTestAccess;
  const QStringList paints{QStringLiteral("vectorFillForegroundAction"), QStringLiteral("vectorFillSolidAction"),
                           QStringLiteral("vectorFillGradientAction"), QStringLiteral("vectorFillPatternAction")};
  QStringList pen_order{QStringLiteral("vectorFillNoneAction")};
  pen_order += paints;
  const QStringList stroke_order{QStringLiteral("vectorStrokeForegroundAction"),
                                 QStringLiteral("vectorStrokeSolidAction"),
                                 QStringLiteral("vectorStrokeGradientAction"),
                                 QStringLiteral("vectorStrokePatternAction")};
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restore_scheme(scheme);
    const bool light = scheme == patchy::ui::ColorSchemePreference::Light;
    VectorSettingsGuard settings_guard;
    const auto restorers = clear_shared_shape_row_settings();
    store_own_shape_paints(QColor(0xdc, 0x1e, 0x1e), QColor(0x1e, 0x3c, 0xdc), 4.0, true);
    auto&& [window, canvas] = ShownWindowFixture{};
    auto& document = MainWindowTestAccess::document(window);
    require_action(window, "toolRectAction")->trigger();
    QApplication::processEvents();
    CHECK(paint_menu_entry_names(window, false, light ? "issue_716_fill_menu_light" : "issue_716_fill_menu_dark") ==
          paints);
    CHECK(paint_menu_entry_names(window, true) == stroke_order);
    for (const char* tool : {"toolEllipseAction", "toolPolygonAction", "toolCustomShapeAction", "toolLineAction"}) {
      require_action(window, tool)->trigger();
      QApplication::processEvents();
      CHECK(paint_menu_entry_names(window, false) == paints);
    }
    select_pixels_mode(window, "toolRectAction");
    CHECK(paint_menu_entry_names(window, false) == paints);
    CHECK(paint_menu_entry_names(window, true) == stroke_order);
    auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
    CHECK(mode != nullptr);
    if (mode == nullptr) {
      continue;
    }
    mode->setCurrentIndex(0);  // Shape
    QApplication::processEvents();

    // A drawn shape, then No Fill from Path Select's menu, which still leads with it, as the
    // Pen's does (the Pen's sets the next shape: a rectangle is not the Pen's, GitHub #858).
    shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
    const auto layer_id = document.active_layer_id();
    CHECK(layer_id.has_value());
    if (!layer_id.has_value()) {
      continue;
    }
    CHECK(shape_content_of(document, *layer_id).fill.kind == patchy::VectorFillKind::Solid);
    require_action(window, "toolPenAction")->trigger();
    QApplication::processEvents();
    CHECK(paint_menu_entry_names(window, false) == pen_order);
    require_action_by_text(window, QStringLiteral("Path Select"))->trigger();
    QApplication::processEvents();
    CHECK(paint_menu_entry_names(window, false) == pen_order);
    pick_paint_menu_entry(window, false, "vectorFillNoneAction");
    CHECK(shape_content_of(document, *layer_id).fill.kind == patchy::VectorFillKind::None);
    CHECK(MainWindowTestAccess::current_shape_appearance(window).fill.kind == patchy::VectorFillKind::None);

    // Back on the Rectangle bar the shape reads Stroke only: the Fill group is off the bar
    // and the Stroke group shows. Both brings the solid fill back, on the bar and in the shape.
    require_action(window, "toolRectAction")->trigger();
    QApplication::processEvents();
    auto* fill_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawFillButton"));
    auto* stroke_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawStrokeButton"));
    auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
    auto* fill_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorFillSwatchButton"));
    auto* stroke_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorStrokeSwatchButton"));
    CHECK(fill_only != nullptr && stroke_only != nullptr && both != nullptr && fill_swatch != nullptr &&
          stroke_swatch != nullptr);
    if (fill_only == nullptr || stroke_only == nullptr || both == nullptr || fill_swatch == nullptr ||
        stroke_swatch == nullptr) {
      continue;
    }
    CHECK(stroke_only->isChecked() && !fill_only->isChecked() && !both->isChecked());
    CHECK(!fill_swatch->isVisible() && stroke_swatch->isVisible());
    both->click();
    QApplication::processEvents();
    CHECK(both->isChecked());
    CHECK(fill_swatch->isVisible());
    CHECK(shape_content_of(document, *layer_id).fill.kind == patchy::VectorFillKind::Solid);
    CHECK(shape_content_of(document, *layer_id).fill.color == (patchy::RgbColor{0xdc, 0x1e, 0x1e}));
    // Fill only does it too, from Stroke only.
    stroke_only->click();
    QApplication::processEvents();
    CHECK(shape_content_of(document, *layer_id).fill.kind == patchy::VectorFillKind::None);
    fill_only->click();
    QApplication::processEvents();
    CHECK(shape_content_of(document, *layer_id).fill.kind == patchy::VectorFillKind::Solid);
    CHECK(!shape_content_of(document, *layer_id).stroke.enabled);
  }
}

// --- GitHub issue 716: pending pixel shapes ------------------------------------------------

namespace {

// The alpha of the layer's pixel at a document point: 0 where nothing is painted.
int layer_alpha_at(const patchy::Document& document, patchy::LayerId id, QPoint point) {
  const auto* layer = document.find_layer(id);
  if (layer == nullptr) {
    return -1;
  }
  const auto bounds = layer->bounds();
  const auto& pixels = layer->pixels();
  if (pixels.empty() || point.x() < bounds.x || point.y() < bounds.y || point.x() >= bounds.x + bounds.width ||
      point.y() >= bounds.y + bounds.height) {
    return 0;
  }
  const auto* px = pixels.pixel(point.x() - bounds.x, point.y() - bounds.y);
  return pixels.format().channels >= 4 ? static_cast<int>(px[3]) : 255;
}

// A drag that leaves the shape as the tool leaves it (shape_drag commits a pending one).
void raw_shape_drag(patchy::ui::CanvasWidget& canvas, QPoint document_from, QPoint document_to) {
  drag(canvas, canvas.widget_position_for_document_point(document_from),
       canvas.widget_position_for_document_point(document_to));
  QApplication::processEvents();
}

// A window shot with the canvas's current cursor painted where the pointer is: a grab shows
// no pointer, and these shots are about the rotate cursor.
void save_window_shot_with_cursor(const std::string& name, QWidget& window, patchy::ui::CanvasWidget& canvas,
                                  QPoint canvas_point) {
  auto image = capture_widget_artifact(name, window);
  const auto cursor = canvas.cursor();
  const auto pixmap = cursor.pixmap();
  if (image.isNull() || pixmap.isNull()) {
    return;
  }
  QPainter painter(&image);
  painter.drawPixmap(canvas.mapTo(&window, canvas_point) - cursor.hotSpot(), pixmap);
  painter.end();
  save_image_artifact(name, image);
}

// Where a rotate drag of `box` presses (10 px outside its bottom right corner as the box is
// turned by `angle` now) and where the pointer is after `degrees` more about its center.
struct BoxTurnDrag {
  QPoint press;
  QPoint target;
};
BoxTurnDrag box_turn_drag(patchy::ui::CanvasWidget& canvas, QRectF box, double angle, double degrees) {
  const auto turned = [](QPointF offset, double by) {
    const double radians = by * 3.14159265358979323846 / 180.0;
    return QPointF((offset.x() * std::cos(radians)) - (offset.y() * std::sin(radians)),
                   (offset.x() * std::sin(radians)) + (offset.y() * std::cos(radians)));
  };
  const QPointF center(canvas.widget_position_for_document_point(box.center().toPoint()));
  const QPointF corner(canvas.widget_position_for_document_point(box.bottomRight().toPoint()));
  const QPointF press = center + turned((corner - center) + QPointF(10.0, 10.0), angle);
  const QPointF target = center + turned(press - center, degrees);
  return {press.toPoint(), target.toPoint()};
}

}  // namespace

// In Pixels mode a drawn shape stays a pending pixel shape: nothing is in the document yet,
// the canvas shows the pixels it would paint, and the bar keeps editing it (draw mode, paints,
// stroke width, Radius, Opacity, the size pair). Enter paints it as one undo step.
void ui_pending_pixel_shape_is_edited_from_the_bar_and_committed() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  const QColor blue(0x1e, 0x3c, 0xdc);
  store_own_shape_paints(red, blue, 6.0, true);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  window.resize(1500, 820);  // the bar with the size pair on one row, for the issue shot
  select_pixels_mode(window, "toolRectAction");
  canvas->set_snap_enabled(false);
  auto* stroke_only = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawStrokeButton"));
  auto* both = window.findChild<QAbstractButton*>(QStringLiteral("shapeDrawBothButton"));
  auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* opacity = window.findChild<QSpinBox*>(QStringLiteral("shapePixelOpacitySpin"));
  auto* softness = window.findChild<QSpinBox*>(QStringLiteral("shapePixelSoftSpin"));
  auto* size_width = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedWidthSpin"));
  auto* size_height = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedHeightSpin"));
  auto* undo = require_action_by_text(window, QStringLiteral("Undo"));
  CHECK(stroke_only != nullptr && both != nullptr && stroke_width != nullptr && radius != nullptr);
  CHECK(opacity != nullptr && softness != nullptr && size_width != nullptr && size_height != nullptr);
  if (stroke_only == nullptr || both == nullptr || stroke_width == nullptr || radius == nullptr ||
      opacity == nullptr || softness == nullptr || size_width == nullptr || size_height == nullptr) {
    return;
  }
  radius->setValue(0);
  opacity->setValue(100);
  softness->setValue(0);
  QApplication::processEvents();
  CHECK(canvas->pixel_shapes_stay_pending());
  CHECK(!size_width->isVisible());  // Style Normal and nothing to size
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  if (!layer_id.has_value()) {
    return;
  }
  const auto layer_count = document.layers().size();
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);

  raw_shape_drag(*canvas, QPoint(100, 100), QPoint(299, 219));
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(canvas->pending_pixel_shape_box() == std::optional<QRectF>(QRectF(100.0, 100.0, 200.0, 120.0)));
  // Nothing is in the document: no history entry, no pixels.
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(200, 160)) == 0);
  CHECK(document.layers().size() == layer_count);
  // The canvas shows what a commit would paint (read off the handles at the edges' middles).
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 150)), red, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(102, 140)), blue, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(90, 140)), Qt::white, 12));
  CHECK(undo->isEnabled());
  // The size pair shows its size while it is pending.
  CHECK(size_width->isVisible() && size_height->isVisible());
  CHECK(size_width->value() == 200 && size_height->value() == 120);
  save_widget_artifact("issue_716_pending_pixel_shape", window);

  // The bar edits it: the draw mode, the stroke's width, Radius, Opacity.
  stroke_only->click();
  QApplication::processEvents();
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 150)), Qt::white, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(102, 140)), blue, 12));
  both->click();
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 150)), red, 12));
  stroke_width->setValue(14.0);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(111, 140)), blue, 12));
  radius->setValue(40);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(103, 103)), Qt::white, 12));  // the corner is round now
  radius->setValue(0);
  opacity->setValue(50);
  QApplication::processEvents();
  const QColor half_red((red.red() + 255) / 2, (red.green() + 255) / 2, (red.blue() + 255) / 2);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 150)), half_red, 10));
  opacity->setValue(100);
  // A gradient picked for the fill shows at once.
  {
    auto& fill = MainWindowTestAccess::current_vector_fill(window);
    fill.kind = patchy::VectorFillKind::Gradient;
    fill.gradient.color_stops = {patchy::GradientColorStop{0.0F, patchy::RgbColor{220, 30, 30}, 0.5F},
                                 patchy::GradientColorStop{1.0F, patchy::RgbColor{30, 200, 60}, 0.5F}};
    fill.gradient.alpha_stops = {patchy::GradientAlphaStop{0.0F, 1.0F, 0.5F},
                                 patchy::GradientAlphaStop{1.0F, 1.0F, 0.5F}};
    fill.gradient.type = patchy::LayerStyleGradientType::Linear;
    fill.gradient.angle_degrees = 0.0F;
    fill.gradient.scale = 1.0F;
    MainWindowTestAccess::update_vector_swatch_icons(window);
    QApplication::processEvents();
  }
  const QColor left = canvas_pixel(*canvas, QPoint(125, 150));
  const QColor right = canvas_pixel(*canvas, QPoint(275, 150));
  CHECK(left.red() > 170 && left.green() < 90);
  CHECK(right.green() > 150 && right.red() < 90);
  // The size pair resizes it, its top left corner staying put.
  size_width->setValue(260);
  QApplication::processEvents();
  CHECK(canvas->pending_pixel_shape_box() == std::optional<QRectF>(QRectF(100.0, 100.0, 260.0, 120.0)));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(200, 160)) == 0);

  // Enter paints it: one undo step, and the pixels are the ones the preview showed.
  const QColor previewed_fill = canvas_pixel(*canvas, QPoint(200, 150));
  const QColor previewed_stroke = canvas_pixel(*canvas, QPoint(105, 140));
  send_key(*canvas, Qt::Key_Return);
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(200, 160)) == 255);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 150)), previewed_fill, 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(105, 140)), previewed_stroke, 8));
  CHECK(document.layers().size() == layer_count);
  CHECK(!size_width->isVisible());  // nothing to size any more
  undo->trigger();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(200, 160)) == 0);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 150)), Qt::white, 12));
}

// A pending pixel shape turns by a drag that starts just outside a corner of its box (the
// rotate cursor shows there): about the box's center, in steps of 15 degrees with Shift, with
// no history entry, and Esc mid-drag puts the angle back. Its box and handles stay on the
// turned shape, so a handle then resizes it along its own sides and a press inside moves it.
// Enter paints the turned shape as one undo step.
void ui_pending_pixel_shape_turns_by_the_band_outside_a_corner() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  store_own_shape_paints(red, QColor(0x1e, 0x3c, 0xdc), 6.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  window.resize(1500, 820);
  select_pixels_mode(window, "toolRectAction");
  canvas->set_snap_enabled(false);
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* size_width = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedWidthSpin"));
  auto* size_height = window.findChild<QSpinBox*>(QStringLiteral("shapeFixedHeightSpin"));
  CHECK(radius != nullptr && size_width != nullptr && size_height != nullptr);
  if (radius == nullptr || size_width == nullptr || size_height == nullptr) {
    return;
  }
  radius->setValue(0);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  QApplication::processEvents();
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  if (!layer_id.has_value()) {
    return;
  }
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto box = [&] { return canvas->pending_pixel_shape_box().value_or(QRectF()); };
  const auto at = [&](QPoint document_point) { return canvas->widget_position_for_document_point(document_point); };
  const auto near_rect = [](QRectF have, QRectF want) {
    return std::abs(have.left() - want.left()) <= 1.01 && std::abs(have.top() - want.top()) <= 1.01 &&
           std::abs(have.right() - want.right()) <= 1.01 && std::abs(have.bottom() - want.bottom()) <= 1.01;
  };

  raw_shape_drag(*canvas, QPoint(100, 100), QPoint(299, 219));
  const QRectF drawn(100.0, 100.0, 200.0, 120.0);
  CHECK(box() == drawn);
  CHECK(canvas->pending_pixel_shape_angle() == 0.0);

  // Just outside a corner the cursor is the rotate cursor; on the handle, a resize cursor;
  // well away from the box, the tool's own.
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(300, 220)) + QPoint(90, 80), Qt::NoButton, Qt::NoButton);
  const auto idle_shape = canvas->cursor().shape();
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(300, 220)) + QPoint(10, 10), Qt::NoButton, Qt::NoButton);
  CHECK(canvas->cursor().shape() == Qt::BitmapCursor);
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(300, 220)), Qt::NoButton, Qt::NoButton);
  CHECK(canvas->cursor().shape() == Qt::SizeFDiagCursor);
  CHECK(idle_shape != Qt::SizeFDiagCursor);

  // A quarter turn with Shift, read in the middle of the drag: the shape and its preview
  // turn, the box keeps its size, and nothing is in the document.
  auto turn = box_turn_drag(*canvas, drawn, 0.0, 90.0);
  send_mouse(*canvas, QEvent::MouseButtonPress, turn.press, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseMove, turn.target, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(canvas->pending_pixel_shape_angle() == 90.0);
  CHECK(canvas->shape_resize_box_angle() == 90.0);
  CHECK(box() == drawn);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  // The turned rectangle is 120 wide and 200 tall about (200, 160).
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 80)), red, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(120, 160)), Qt::white, 12));
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(200, 80)) == 0);
  // Esc in the middle of the turn puts the angle back and keeps the shape.
  send_key(*canvas, Qt::Key_Escape);
  send_mouse(*canvas, QEvent::MouseButtonRelease, turn.target, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(canvas->pending_pixel_shape_angle() == 0.0);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(120, 160)), red, 12));

  // The whole drag: the shape stays turned and pending, the size pair keeps its size.
  drag(*canvas, turn.press, turn.target, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(canvas->pending_pixel_shape_angle() == 90.0);
  CHECK(box() == drawn);
  CHECK(size_width->value() == 200 && size_height->value() == 120);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  // A free turn of 30 more degrees, then Shift back onto the 15 degree steps.
  turn = box_turn_drag(*canvas, drawn, 90.0, 30.0);
  drag(*canvas, turn.press, turn.target);
  QApplication::processEvents();
  CHECK(std::abs(canvas->pending_pixel_shape_angle() - 120.0) < 2.0);
  turn = box_turn_drag(*canvas, drawn, canvas->pending_pixel_shape_angle(), -30.0);
  drag(*canvas, turn.press, turn.target, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->pending_pixel_shape_angle() == 90.0);
  save_widget_artifact("issue_716_rotated_pending_shape", window);

  // Its handles sit on the turned box: the box's right side is now at the bottom, and
  // dragging that handle down widens the shape along its own axis; the opposite side stays.
  raw_shape_drag(*canvas, QPoint(200, 260), QPoint(200, 300));
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(canvas->pending_pixel_shape_angle() == 90.0);
  CHECK(near_rect(box(), QRectF(80.0, 120.0, 240.0, 120.0)));
  CHECK(std::abs(size_width->value() - 240) <= 1 && size_height->value() == 120);
  // The far side (the box's left, at the top) did not move: still red just under y = 60.
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 70)), red, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(200, 290)), red, 12));
  // A press inside the turned shape moves it.
  const auto before_move = box();
  raw_shape_drag(*canvas, QPoint(200, 180), QPoint(230, 200));
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(near_rect(box(), before_move.translated(30.0, 20.0)));
  CHECK(canvas->pending_pixel_shape_angle() == 90.0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);

  // Enter paints the turned shape: one undo step, pixels where the turned rectangle is.
  const auto center = box().center().toPoint();
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, center) == 255);
  // 100 px above the center: inside the turned shape (240 tall), outside the upright box.
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, center + QPoint(0, -100)) == 255);
  // 100 px to the right: inside the upright box only.
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, center + QPoint(100, 0)) == 0);
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, center) == 0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
}

// The pixels a turned pending shape paints are the shape layer's own rasterization: a pixel
// rectangle turned 30 degrees and a shape layer's rectangle of the same box turned the same
// way cover the same pixels, and the preview showed them before the commit.
void ui_pending_pixel_shape_turned_pixels_match_a_turned_shape_layer() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  store_own_shape_paints(red, QColor(0x1e, 0x3c, 0xdc), 6.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  window.resize(1500, 820);  // the bar on one row, for the issue shots
  select_pixels_mode(window, "toolRectAction");
  canvas->set_snap_enabled(false);
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(radius != nullptr && mode != nullptr);
  if (radius == nullptr || mode == nullptr) {
    return;
  }
  radius->setValue(0);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  QApplication::processEvents();
  const auto pixel_layer = document.active_layer_id();
  CHECK(pixel_layer.has_value());
  if (!pixel_layer.has_value()) {
    return;
  }
  const QRectF box(100.0, 100.0, 200.0, 120.0);
  raw_shape_drag(*canvas, QPoint(100, 100), QPoint(299, 219));
  CHECK(canvas->pending_pixel_shape_box() == std::optional<QRectF>(box));
  auto turn = box_turn_drag(*canvas, box, 0.0, 30.0);
  send_mouse(*canvas, QEvent::MouseButtonPress, turn.press, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseMove, turn.target, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->cursor().shape() == Qt::BitmapCursor);
  save_window_shot_with_cursor("issue_716_rotate_pending_mid_drag", window, *canvas, turn.target);
  send_mouse(*canvas, QEvent::MouseButtonRelease, turn.target, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(canvas->pending_pixel_shape_angle() == 30.0);
  // The preview, read before the commit along the shape's middle row and column.
  std::vector<QColor> preview;
  {
    const CanvasGrab shown(*canvas);
    for (int x = 70; x <= 330; x += 4) {
      preview.push_back(shown.pixel(QPoint(x, 160)));
    }
  }
  send_key(*canvas, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(layer_alpha_at(std::as_const(document), *pixel_layer, QPoint(200, 160)) == 255);
  CHECK(layer_alpha_at(std::as_const(document), *pixel_layer, QPoint(104, 104)) == 0);  // the upright corner
  // What was shown is what was painted (the antialiased edge samples aside).
  std::size_t index = 0;
  int solid_samples = 0;
  const CanvasGrab painted(*canvas);
  for (int x = 70; x <= 330; x += 4, ++index) {
    const bool solid = color_close(preview[index], red, 6) || color_close(preview[index], Qt::white, 6);
    if (solid) {
      ++solid_samples;
      CHECK(color_close(painted.pixel(QPoint(x, 160)), preview[index], 6));
    }
  }
  CHECK(solid_samples > 55);

  // The same rectangle as a shape layer, turned by the same drag.
  mode->setCurrentIndex(0);
  QApplication::processEvents();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(300, 220)));
  QApplication::processEvents();
  const auto shape_layer = document.active_layer_id();
  CHECK(shape_layer.has_value() && shape_layer != pixel_layer);
  if (!shape_layer.has_value() || shape_layer == pixel_layer) {
    return;
  }
  CHECK(canvas->shape_resize_box_rect() == std::optional<QRectF>(box));
  drag(*canvas, turn.press, turn.target, Qt::ShiftModifier);
  QApplication::processEvents();
  {
    const auto* layer = std::as_const(document).find_layer(*shape_layer);
    CHECK(layer != nullptr && layer->vector_shape() != nullptr && layer->vector_shape()->origination.empty());
  }
  int compared = 0;
  int covered = 0;
  int worst = 0;
  for (int y = 40; y <= 280; y += 2) {
    for (int x = 60; x <= 340; x += 2) {
      const int pixel = layer_alpha_at(std::as_const(document), *pixel_layer, QPoint(x, y));
      const int shape = layer_alpha_at(std::as_const(document), *shape_layer, QPoint(x, y));
      worst = std::max(worst, std::abs(pixel - shape));
      covered += pixel == 255 ? 1 : 0;
      ++compared;
    }
  }
  if (worst > 2) {
    std::fprintf(stderr, "  turned pixel shape differs from the shape layer by %d alpha levels\n", worst);
  }
  CHECK(worst <= 2);
  CHECK(compared > 10000 && covered > 5000 && covered < 7000);  // a 200 x 120 rectangle, every fourth pixel
}

// A pending pixel shape moves by a drag inside its box and resizes by its handles (Shift and
// Alt as on a shape layer's box, Esc mid-drag puts the box back). A press off it paints it,
// and that press's drag draws the next shape. Esc and Undo drop it with no history entry.
void ui_pending_pixel_shape_moves_resizes_commits_and_cancels() {
  using patchy::ui::CanvasWidget;
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  store_own_shape_paints(red, QColor(0x1e, 0x3c, 0xdc), 6.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  select_pixels_mode(window, "toolRectAction");
  canvas->set_snap_enabled(false);
  auto* radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  auto* undo = require_action_by_text(window, QStringLiteral("Undo"));
  CHECK(radius != nullptr);
  if (radius == nullptr) {
    return;
  }
  radius->setValue(0);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  if (!layer_id.has_value()) {
    return;
  }
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto box = [&] { return canvas->pending_pixel_shape_box().value_or(QRectF()); };
  const auto at = [&](QPoint document_point) { return canvas->widget_position_for_document_point(document_point); };

  raw_shape_drag(*canvas, QPoint(100, 100), QPoint(299, 219));
  CHECK(box() == QRectF(100.0, 100.0, 200.0, 120.0));
  // A drag inside the box moves it.
  raw_shape_drag(*canvas, QPoint(200, 160), QPoint(260, 200));
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(box() == QRectF(160.0, 140.0, 200.0, 120.0));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(330, 240)), red, 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(120, 120)), Qt::white, 12));
  // The bottom right handle resizes it; the opposite corner stays.
  raw_shape_drag(*canvas, QPoint(360, 260), QPoint(400, 300));
  CHECK(box() == QRectF(160.0, 140.0, 240.0, 160.0));
  // Esc in the middle of a handle drag puts the box back and keeps the shape.
  send_mouse(*canvas, QEvent::MouseButtonPress, at(QPoint(400, 300)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(460, 340)), Qt::NoButton, Qt::LeftButton);
  CHECK(box() == QRectF(160.0, 140.0, 300.0, 200.0));
  send_key(*canvas, Qt::Key_Escape);
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(QPoint(460, 340)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(box() == QRectF(160.0, 140.0, 240.0, 160.0));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);

  // Queued moves coalesce (Wayland delivers every one): 30 posted, 29 skipped, the box at the last.
  {
    canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::AllMoves);
    const auto coalesced = [&] { return canvas->render_cache_diagnostics().drag_moves_coalesced; };
    const QPoint start = at(QPoint(400, 300));
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    const auto before = coalesced();
    for (int move = 1; move <= 30; ++move) {
      const auto position = start + QPoint(move, move);
      QApplication::postEvent(canvas, new QMouseEvent(QEvent::MouseMove, QPointF(position),
                                                      QPointF(canvas->mapToGlobal(position)), Qt::NoButton,
                                                      Qt::LeftButton, Qt::NoModifier));
    }
    QApplication::processEvents();
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(coalesced() - before == 29);
    CHECK(box() == QRectF(160.0, 140.0, 270.0, 190.0));
    send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(30, 30), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    canvas->set_drag_move_coalescing_for_testing(CanvasWidget::DragMoveCoalescing::Default);
    CHECK(box() == QRectF(160.0, 140.0, 270.0, 190.0));
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  }

  // A click off the shape paints it (one undo step) and starts nothing.
  const auto away = at(QPoint(700, 560));
  drag(*canvas, away, away);
  QApplication::processEvents();
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(300, 250)) == 255);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(700, 560)) == 0);

  // Esc drops a pending shape: no history entry, no pixels.
  raw_shape_drag(*canvas, QPoint(500, 100), QPoint(599, 199));
  CHECK(canvas->has_pending_pixel_shape());
  send_key(*canvas, Qt::Key_Escape);
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(550, 150)) == 0);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(550, 150)), Qt::white, 12));
  // So does Undo, and the shape painted before stays.
  raw_shape_drag(*canvas, QPoint(500, 100), QPoint(599, 199));
  CHECK(canvas->has_pending_pixel_shape());
  undo->trigger();
  QApplication::processEvents();
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(300, 250)) == 255);

  // A drag that starts off a pending shape paints it and draws the next one.
  raw_shape_drag(*canvas, QPoint(500, 100), QPoint(599, 199));
  raw_shape_drag(*canvas, QPoint(500, 400), QPoint(599, 459));
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(550, 150)) == 255);
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(box() == QRectF(500.0, 400.0, 100.0, 60.0));
  CHECK(layer_alpha_at(std::as_const(document), *layer_id, QPoint(550, 430)) == 0);
  send_key(*canvas, Qt::Key_Escape);
}

// A pending pixel shape is painted before anything else changes the document or what it would
// be painted on: a tool change, a layer change, a mode change, a command, a history jump.
void ui_pending_pixel_shape_commits_before_other_changes() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  const QColor red(0xdc, 0x1e, 0x1e);
  store_own_shape_paints(red, QColor(0x1e, 0x3c, 0xdc), 6.0, false);
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = MainWindowTestAccess::document(window);
  select_pixels_mode(window, "toolRectAction");
  canvas->set_snap_enabled(false);
  auto* mode = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode != nullptr);
  if (mode == nullptr) {
    return;
  }
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  if (!layer_id.has_value()) {
    return;
  }
  patchy::LayerId other_id = *layer_id;
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.id() != *layer_id) {
      other_id = layer.id();
    }
  }
  CHECK(other_id != *layer_id);
  auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  int column = 0;
  // Draws a pending 60 x 60 square in the next free column and returns a point inside it.
  const auto draw_pending = [&] {
    const int left = 60 + (column * 90);
    ++column;
    raw_shape_drag(*canvas, QPoint(left, 60), QPoint(left + 59, 119));
    CHECK(canvas->has_pending_pixel_shape());
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
    return QPoint(left + 30, 90);
  };
  const auto painted = [&](QPoint inside, const char* after) {
    if (canvas->has_pending_pixel_shape()) {
      std::fprintf(stderr, "  still pending after %s\n", after);
    }
    CHECK(!canvas->has_pending_pixel_shape());
    CHECK(layer_alpha_at(std::as_const(document), *layer_id, inside) == 255);
  };

  // A tool change.
  auto inside = draw_pending();
  require_action(window, "toolBrushAction")->trigger();
  QApplication::processEvents();
  painted(inside, "a tool change");
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  depth += 1;
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  CHECK(mode->currentIndex() == 2);

  // A layer change: it goes into the layer it was drawn on.
  inside = draw_pending();
  MainWindowTestAccess::select_layers(window, {other_id}, other_id);
  QApplication::processEvents();
  painted(inside, "a layer change");
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  depth += 1;
  MainWindowTestAccess::select_layers(window, {*layer_id}, *layer_id);
  QApplication::processEvents();

  // A mode change.
  inside = draw_pending();
  mode->setCurrentIndex(0);
  QApplication::processEvents();
  painted(inside, "a mode change");
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  depth += 1;
  mode->setCurrentIndex(2);
  QApplication::processEvents();

  // A command that needs the pixels (Select All, then a new history entry of its own).
  inside = draw_pending();
  require_action(window, "imageFlattenAction")->trigger();
  QApplication::processEvents();
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);  // the shape, then the command
  CHECK(color_close(canvas_pixel(*canvas, inside), red, 12));
  // Undo takes the command back and leaves the shape painted.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(color_close(canvas_pixel(*canvas, inside), red, 12));
}

// A layer mask takes a pending Polygon as the grays of its paints, with Sides still editing
// it, and a pending Custom Shape; each is one undo step when painted.
void ui_pending_pixel_shape_on_a_layer_mask() {
  using patchy::ui::MainWindowTestAccess;
  VectorSettingsGuard settings_guard;
  const auto restorers = clear_shared_shape_row_settings();
  store_own_shape_paints(Qt::white, Qt::black, 4.0, false);
  patchy::Document document(260, 200, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(260, 200, patchy::PixelFormat::rgb8(), Qt::white));
  auto& covered =
      document.add_pixel_layer("Red Fill", solid_pixels(260, 200, patchy::PixelFormat::rgb8(), QColor(220, 30, 30)));
  const auto covered_id = covered.id();
  patchy::PixelBuffer mask_pixels(260, 200, patchy::PixelFormat::gray8());
  mask_pixels.clear(0);
  covered.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 260, 200}, std::move(mask_pixels), 0, false});
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Pending Mask Shapes"));
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& doc = MainWindowTestAccess::document(window);
  canvas->set_layer_edit_target(patchy::ui::CanvasWidget::LayerEditTarget::Mask);
  select_pixels_mode(window, "toolPolygonAction");
  canvas->set_snap_enabled(false);
  auto* sides = window.findChild<QSpinBox*>(QStringLiteral("polygonSidesSpin"));
  CHECK(sides != nullptr);
  if (sides == nullptr) {
    return;
  }
  sides->setValue(5);
  canvas->set_brush_opacity(100);
  canvas->set_brush_softness(0);
  QApplication::processEvents();
  const auto mask_value = [&](int x, int y) {
    const auto* layer = std::as_const(doc).find_layer(covered_id);
    const auto* mask = layer != nullptr && layer->mask().has_value() ? &*layer->mask() : nullptr;
    CHECK(mask != nullptr);
    return mask != nullptr ? static_cast<int>(mask->pixels.pixel(x - mask->bounds.x, y - mask->bounds.y)[0]) : -1;
  };
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  // A pentagon about (130, 100) with its first vertex straight up.
  raw_shape_drag(*canvas, QPoint(130, 100), QPoint(130, 40));
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(canvas->pending_pixel_shape_box() == std::optional<QRectF>(QRectF(70.0, 40.0, 120.0, 120.0)));
  CHECK(mask_value(130, 100) == 0);  // the mask is untouched
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  // Sides still edits it: a triangle leaves the pentagon's shoulder outside.
  sides->setValue(3);
  QApplication::processEvents();
  CHECK(canvas->has_pending_pixel_shape());
  send_key(*canvas, Qt::Key_Return);
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(mask_value(130, 100) >= 250);  // inside the triangle
  CHECK(mask_value(130, 50) >= 250);
  CHECK(mask_value(182, 75) == 0);     // inside the pentagon, outside the triangle
  CHECK(color_close(canvas_pixel(*canvas, QPoint(130, 100)), QColor(220, 30, 30), 12));
  // A custom shape, painted by a tool change.
  require_action(window, "toolCustomShapeAction")->trigger();
  QApplication::processEvents();
  raw_shape_drag(*canvas, QPoint(10, 20), QPoint(60, 80));
  CHECK(canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  require_action(window, "toolBrushAction")->trigger();
  QApplication::processEvents();
  CHECK(!canvas->has_pending_pixel_shape());
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 2);
  int revealed = 0;
  for (int y = 20; y < 80; y += 2) {
    for (int x = 10; x < 60; x += 2) {
      revealed += mask_value(x, y) >= 250 ? 1 : 0;
    }
  }
  CHECK(revealed > 60);
}

class ShowToParentCounter final : public QObject {
public:
  int shows{0};

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::ShowToParent) {
      ++shows;
    }
    return QObject::eventFilter(watched, event);
  }
};

class HeightRecorder final : public QObject {
public:
  int max_height{0};

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Resize) {
      if (auto* widget = qobject_cast<QWidget*>(watched); widget != nullptr) {
        max_height = std::max(max_height, widget->height());
      }
    }
    return QObject::eventFilter(watched, event);
  }
};

void ui_options_bar_never_shows_pixel_widgets_in_shape_mode() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
  // Opacity stands for the Pixels-only fields (the draw-mode buttons show in Shape mode too).
  auto* fill_check = window.findChild<QWidget*>(QStringLiteral("shapePixelOpacitySpin"));
  auto* style_combo = window.findChild<QWidget*>(QStringLiteral("shapePixelSoftSpin"));
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(options_bar != nullptr && fill_check != nullptr && style_combo != nullptr &&
        mode_combo != nullptr);
  QApplication::processEvents();

  // Brush -> Rectangle in Shape mode: the raster-only controls must never
  // be shown and then hidden (that show activates the layouts synchronously
  // and painted a two-row bar for one frame).
  ShowToParentCounter counter;
  fill_check->installEventFilter(&counter);
  style_combo->installEventFilter(&counter);
  HeightRecorder recorder;
  options_bar->installEventFilter(&recorder);
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  CHECK(mode_combo->isVisible());
  CHECK(!fill_check->isVisible());
  CHECK(!style_combo->isVisible());
  CHECK(counter.shows == 0);
  CHECK(recorder.max_height <= options_bar->height());

  // Switching to Pixels shows them (the row is allowed to grow then).
  mode_combo->setCurrentIndex(2);
  QApplication::processEvents();
  CHECK(fill_check->isVisible());
  CHECK(style_combo->isVisible());
  fill_check->removeEventFilter(&counter);
  style_combo->removeEventFilter(&counter);
  options_bar->removeEventFilter(&recorder);
}

// Presses at `from` and drags to `to` (document points) with the left button held.
void drag_held(patchy::ui::CanvasWidget& canvas, QPoint from, QPoint to) {
  const auto press = canvas.widget_position_for_document_point(from);
  const auto end = canvas.widget_position_for_document_point(to);
  send_mouse(canvas, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, (press + end) / 2, Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
}

void ui_path_overlay_follows_move_drag() {
  VectorSettingsGuard settings_guard;
  {
    // A shape layer shows no path outline under Move (GitHub issue 238), before,
    // during or after a drag. An ellipse, probed where its curve runs inside the
    // bounds: the Move tool's own layer box draws on the bounds edges.
    auto&& [window, canvas] = ShownWindowFixture{};
    canvas->set_tool(patchy::ui::CanvasTool::Ellipse);
    shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));  // center (200,160), radii 100 x 60
    CHECK(canvas->panel_path_targeted());
    const QPoint on_curve(271, 118);  // 45 degrees up and right
    CHECK(accent_overlay_near(*canvas, on_curve));  // drawn under the Ellipse tool
    canvas->set_tool(patchy::ui::CanvasTool::Move);
    QApplication::processEvents();
    CHECK(!accent_overlay_near(*canvas, on_curve));
    drag_held(*canvas, QPoint(200, 160), QPoint(300, 160));
    CHECK(!accent_overlay_near(*canvas, on_curve + QPoint(100, 0)));
    send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(QPoint(300, 160)),
               Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(!accent_overlay_near(*canvas, on_curve + QPoint(100, 0)));
  }

  // A vector mask's outline draws with any tool and rides its layer's Move drag.
  patchy::Document base(400, 300, patchy::PixelFormat::rgb8());
  base.add_pixel_layer("Red", solid_pixels(400, 300, patchy::PixelFormat::rgb8(), QColor(200, 30, 30)));
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(base), QStringLiteral("Masked Move"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"))->setCurrentIndex(1);  // Path
  window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"))->setValue(0);
  shape_drag(*canvas, QPoint(40, 60), QPoint(200, 240));
  window.findChild<QAction*>(QStringLiteral("layerVectorMaskCurrentPathAction"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->layer_edit_target() == patchy::ui::CanvasWidget::LayerEditTarget::VectorMask);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(200, 150)));  // the mask's right edge
  // Drag 100 px right without releasing: the right edge previews at x=300, and
  // the old edge lies inside the moved red area (no accent there).
  drag_held(*canvas, QPoint(120, 150), QPoint(220, 150));
  CHECK(accent_overlay_near(*canvas, QPoint(300, 150)));
  CHECK(!accent_overlay_near(*canvas, QPoint(200, 150)));
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(QPoint(220, 150)),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(300, 150)));
}

// GitHub issue 238: a selected shape layer's path outline draws only under the
// path and shape tools, as in Photoshop; under Brush or Move it read as part of
// the artwork. View > Show > Target Path still hides it under a path tool.
void ui_shape_layer_outline_shows_only_under_path_and_shape_tools() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220); its path row auto-targets
  CHECK(canvas->panel_path_targeted());
  const auto outline_shown = [&](patchy::ui::CanvasTool tool) {
    canvas->set_tool(tool);
    QApplication::processEvents();
    // A stretch of the left and of the top edge, away from the corner anchors and from the
    // midpoints, where the shape tools draw their resize handles (GitHub issue 690). The
    // outline is a solid line; the Move tool's transform box runs along the same edges but
    // is dashed, so it never reads as the outline.
    return accent_line_solid(*canvas, QPoint(100, 120), QPoint(100, 140)) &&
           accent_line_solid(*canvas, QPoint(140, 100), QPoint(160, 100));
  };
  using patchy::ui::CanvasTool;
  for (const auto tool : {CanvasTool::Brush, CanvasTool::Move, CanvasTool::Eraser, CanvasTool::Marquee,
                          CanvasTool::Text, CanvasTool::Eyedropper}) {
    CHECK(!outline_shown(tool));
  }
  for (const auto tool : {CanvasTool::PathSelect, CanvasTool::DirectSelect, CanvasTool::Pen,
                          CanvasTool::ConvertPoint, CanvasTool::Rectangle, CanvasTool::Ellipse,
                          CanvasTool::Polygon, CanvasTool::Line, CanvasTool::CustomShape}) {
    CHECK(outline_shown(tool));
  }
  CHECK(canvas->panel_path_targeted());  // switching tools never touched the targeting

  auto* toggle = window.findChild<QAction*>(QStringLiteral("viewToggleTargetPathAction"));
  CHECK(toggle != nullptr);
  CHECK(outline_shown(CanvasTool::PathSelect));
  toggle->trigger();
  QApplication::processEvents();
  CHECK(!accent_overlay_near(*canvas, QPoint(100, 160)));
  toggle->trigger();
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(100, 160)));
}

void ui_path_overlay_follows_free_transform() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
  CHECK(canvas->panel_path_targeted());
  // The Rectangle tool stays active, so the shape layer's outline draws (GitHub issue 238).
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Rectangle);

  auto* free_transform_action = window.findChild<QAction*>(QStringLiteral("editFreeTransformAction"));
  CHECK(free_transform_action != nullptr);
  free_transform_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  // Drag the bottom-right handle to (500,340) and hold: the outline's right
  // edge previews at x=500 while the old edge is inside the scaled fill.
  const auto press = canvas->widget_position_for_document_point(QPoint(300, 220));
  const auto to = canvas->widget_position_for_document_point(QPoint(500, 340));
  send_mouse(*canvas, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, (press + to) / 2, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(500, 220)));
  CHECK(!accent_overlay_near(*canvas, QPoint(300, 160)));
  send_mouse(*canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(accent_overlay_near(*canvas, QPoint(500, 220)));
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  // Off the edge's midpoint, where the shape tool's resize handle is back.
  CHECK(accent_overlay_near(*canvas, QPoint(300, 130)));
}

void ui_layer_dialogs_refuse_during_transform() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);

  auto* free_transform_action = window.findChild<QAction*>(QStringLiteral("editFreeTransformAction"));
  CHECK(free_transform_action != nullptr);
  free_transform_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());

  // Shape Appearance refuses with a status hint and opens nothing; the layer
  // is untouched and the session survives.
  bool appearance_seen = false;
  QTimer::singleShot(0, [&appearance_seen] {
    appearance_seen =
        patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog")) != nullptr;
  });
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(!appearance_seen);
  CHECK(canvas->free_transform_active());
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("transform")));
  CHECK(!document.find_layer(layer_id)->vector_shape()->stroke.enabled);

  // Layer Style (Blending Options) refuses the same way.
  bool style_seen = false;
  QTimer::singleShot(0, [&style_seen] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (qobject_cast<QDialog*>(widget) != nullptr && widget->isVisible() &&
          widget->windowTitle().contains(QStringLiteral("Layer Style"))) {
        style_seen = true;
      }
    }
  });
  require_action(window, "layerBlendingOptionsAction")->trigger();
  QApplication::processEvents();
  CHECK(!style_seen);
  CHECK(canvas->free_transform_active());

  // After the session ends, the dialog opens again (and cancels cleanly).
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());
  appearance_seen = false;
  QTimer::singleShot(0, [&appearance_seen] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    appearance_seen = dialog != nullptr;
    if (dialog != nullptr) {
      dialog->reject();
    }
  });
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(appearance_seen);
}

// Feather, Density and the stroke's own opacity are edited here. The layer's Opacity and Fill
// Opacity are not (GitHub #565: the Layer section is gone; the Layers panel and Layer Style's
// Blending Options set them): the dialog has no field for them, and neither OK, Reset nor
// Cancel changes them.
void ui_shape_appearance_dialog_edits_feather_density_and_stroke_opacity() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
  document.find_layer(layer_id)->set_opacity(0.5F);
  document.find_layer(layer_id)->set_fill_opacity(0.4F);
  const auto history_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    for (const char* gone : {"shapeLayerOpacitySpin", "shapeLayerOpacitySlider", "shapeLayerFillOpacitySpin",
                             "shapeLayerFillOpacitySlider"}) {
      CHECK(dialog->findChild<QWidget*>(QLatin1String(gone)) == nullptr);
    }
    for (const auto* group : dialog->findChildren<QGroupBox*>()) {
      CHECK(group->title() != QStringLiteral("Layer"));
    }
    auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* stroke_opacity = dialog->findChild<QSpinBox*>(QStringLiteral("shapeStrokeOpacitySpin"));
    auto* feather = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeFeatherSpin"));
    auto* density = dialog->findChild<QSpinBox*>(QStringLiteral("shapeDensitySpin"));
    auto* reset = dialog->findChild<QPushButton*>(QStringLiteral("shapeAppearanceResetButton"));
    CHECK(stroke_width != nullptr && stroke_opacity != nullptr && feather != nullptr && density != nullptr &&
          reset != nullptr);
    if (stroke_width == nullptr || stroke_opacity == nullptr || feather == nullptr || density == nullptr ||
        reset == nullptr) {
      return;
    }
    CHECK(density->value() == 100);
    CHECK(stroke_opacity->isEnabled());  // the stroke rows stay enabled (issue 311)
    reset->click();  // the factory appearance: the layer's opacity is not part of it
    stroke_width->setValue(3.0);
    stroke_opacity->setValue(30);
    feather->setValue(4.0);
    density->setValue(60);
    QApplication::processEvents();
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  CHECK(std::abs(layer->opacity() - 0.5F) < 0.01F);
  CHECK(std::abs(layer->fill_opacity() - 0.4F) < 0.01F);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->stroke.enabled);
  CHECK(std::abs(content->stroke.opacity - 0.3) < 1e-6);
  CHECK(std::abs(content->feather - 4.0) < 1e-9);
  CHECK(content->density == 153);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == history_before + 1);
  // The edge is soft: partial alpha on the path edge, and the Density wash far from the
  // shape. The shape has a stroke, so the wash is the stroke's paint
  // (docs/vector-tools-appearance.md, "Density with a stroke"): 40% of the stroke's own 30%
  // far away, and 60% of the feathered edge plus that wash on the path.
  const auto bounds = layer->bounds();
  CHECK(bounds.x == 0 && bounds.width == document.width());  // the wash covers the whole canvas
  const auto far_pixel = layer->pixels().pixel(20 - bounds.x, 20 - bounds.y);
  const auto far_alpha = static_cast<int>(far_pixel[3]);
  CHECK(far_alpha >= 28 && far_alpha <= 34);
  const auto& stroke_color = content->stroke.content.color;
  CHECK(far_pixel[0] == stroke_color.red && far_pixel[1] == stroke_color.green && far_pixel[2] == stroke_color.blue);
  const auto edge_alpha = static_cast<int>(layer->pixels().pixel(100 - bounds.x, 160 - bounds.y)[3]);
  CHECK(edge_alpha > far_alpha + 40 && edge_alpha < 160);

  // Cancel restores the appearance.
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeFeatherSpin"))->setValue(20.0);
    QApplication::processEvents();
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  CHECK(std::abs(layer->opacity() - 0.5F) < 0.01F);
  CHECK(std::abs(layer->fill_opacity() - 0.4F) < 0.01F);
  CHECK(std::abs(layer->vector_shape()->feather - 4.0) < 1e-9);

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  layer = document.find_layer(layer_id);
  CHECK(std::abs(layer->opacity() - 0.5F) < 0.01F);
  CHECK(std::abs(layer->fill_opacity() - 0.4F) < 0.01F);
  CHECK(std::abs(layer->vector_shape()->feather) < 1e-9);
  CHECK(layer->vector_shape()->density == 255);
}

void ui_shape_geometry_link_keeps_aspect() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);  // 200 x 120

  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* link = dialog->findChild<QToolButton*>(QStringLiteral("shapeGeometryLinkButton"));
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryWidthSpin"));
    auto* height = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryHeightSpin"));
    CHECK(link != nullptr && width != nullptr && height != nullptr);
    CHECK(!link->isChecked());
    // Unlinked: height stays put.
    width->setValue(300.0);
    CHECK(std::abs(height->value() - 120.0) < 1e-9);
    width->setValue(200.0);
    link->setChecked(true);  // ratio 200:120 captured here
    width->setValue(400.0);
    CHECK(std::abs(height->value() - 240.0) < 0.05);
    height->setValue(60.0);
    CHECK(std::abs(width->value() - 100.0) < 0.05);
    width->setValue(400.0);
    QApplication::processEvents();
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  const auto* content = document.find_layer(layer_id)->vector_shape();
  CHECK(content != nullptr && content->origination.size() == 1);
  CHECK(std::abs(content->origination[0].right - 500.0) < 0.5);
  CHECK(std::abs(content->origination[0].bottom - 340.0) < 0.5);
}

void ui_shape_geometry_radius_link_edits_all_corners() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* tool_radius = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(tool_radius != nullptr);
  tool_radius->setValue(20);  // every corner 20: the dialog opens linked
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());

  const auto find_corners = [](QDialog& dialog) {
    return std::array<QDoubleSpinBox*, 4>{
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryRadiusTopLeftSpin")),
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryRadiusTopRightSpin")),
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryRadiusBottomRightSpin")),
        dialog.findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryRadiusBottomLeftSpin"))};
  };
  bool first_open_checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* radius_link = dialog->findChild<QToolButton*>(QStringLiteral("shapeGeometryRadiusLinkButton"));
    const auto corners = find_corners(*dialog);
    CHECK(radius_link != nullptr && corners[0] != nullptr && corners[1] != nullptr &&
          corners[2] != nullptr && corners[3] != nullptr);
    if (radius_link == nullptr || corners[3] == nullptr) {
      dialog->reject();
      return;
    }
    // Equal corners at open: linked by default, and one edit moves all four.
    CHECK(radius_link->isChecked());
    corners[0]->setValue(30.0);
    for (const auto* corner : corners) {
      CHECK(std::abs(corner->value() - 30.0) < 1e-9);
    }
    // Unlinked: a corner edits alone.
    radius_link->setChecked(false);
    corners[1]->setValue(5.0);
    CHECK(std::abs(corners[0]->value() - 30.0) < 1e-9);
    CHECK(std::abs(corners[2]->value() - 30.0) < 1e-9);
    CHECK(std::abs(corners[3]->value() - 30.0) < 1e-9);
    // Relinking copies nothing by itself; the next edit brings them together.
    radius_link->setChecked(true);
    CHECK(std::abs(corners[1]->value() - 5.0) < 1e-9);
    corners[3]->setValue(12.0);
    for (const auto* corner : corners) {
      CHECK(std::abs(corner->value() - 12.0) < 1e-9);
    }
    // Captured linked: the radius chain lit, the W / H chain off.
    save_widget_artifact("shape-appearance-dialog-geometry-links", *dialog);
    radius_link->setChecked(false);
    corners[1]->setValue(5.0);
    // Layout: each link is a normal small button centered between the rows
    // it ties, sitting on a bracket widget that spans those rows, after the
    // fields and their steppers (GitHub #723; before, between the labels and
    // the fields).
    auto* size_link = dialog->findChild<QToolButton*>(QStringLiteral("shapeGeometryLinkButton"));
    auto* size_bracket = dialog->findChild<QWidget*>(QStringLiteral("shapeGeometryLinkBracket"));
    auto* radius_bracket = dialog->findChild<QWidget*>(QStringLiteral("shapeGeometryRadiusLinkBracket"));
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryWidthSpin"));
    auto* height = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryHeightSpin"));
    CHECK(size_link != nullptr && size_bracket != nullptr && radius_bracket != nullptr &&
          width != nullptr && height != nullptr);
    if (size_link != nullptr && size_bracket != nullptr && radius_bracket != nullptr &&
        width != nullptr && height != nullptr) {
      const auto rect_in_dialog = [dialog](const QWidget& widget) {
        return QRect(widget.mapTo(dialog, QPoint(0, 0)), widget.size());
      };
      const auto link_rect = rect_in_dialog(*size_link);
      const auto bracket_rect = rect_in_dialog(*size_bracket);
      const int width_top = width->mapTo(dialog, QPoint(0, 0)).y();
      const int height_bottom = height->mapTo(dialog, QPoint(0, height->height())).y();
      CHECK(link_rect.size() == QSize(24, 24));
      CHECK(bracket_rect.contains(link_rect));  // the bracket cuts nothing off (GitHub issue 723)
      CHECK(bracket_rect.top() <= width_top && bracket_rect.bottom() + 1 >= height_bottom);
      CHECK(link_rect.top() > width_top && link_rect.bottom() < height_bottom);
      CHECK(link_rect.left() > rect_in_dialog(*width->parentWidget()).right());
      CHECK(link_rect.left() > rect_in_dialog(*height->parentWidget()).right());
      CHECK(bracket_rect.right() <= rect_in_dialog(*size_bracket->parentWidget()).right());
      // The rows without a link end where the linked ones do: one stepper column.
      if (auto* x_field = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryXSpin")); x_field != nullptr) {
        CHECK(rect_in_dialog(*x_field->parentWidget()).right() == rect_in_dialog(*width->parentWidget()).right());
      }
      const auto radius_rect = rect_in_dialog(*radius_link);
      const auto radius_bracket_rect = rect_in_dialog(*radius_bracket);
      const int corners_top = corners[0]->mapTo(dialog, QPoint(0, 0)).y();
      const int corners_bottom = corners[3]->mapTo(dialog, QPoint(0, corners[3]->height())).y();
      CHECK(radius_rect.size() == QSize(24, 24));
      CHECK(radius_bracket_rect.contains(radius_rect));
      CHECK(radius_bracket_rect.top() <= corners_top && radius_bracket_rect.bottom() + 1 >= corners_bottom);
      CHECK(radius_rect.top() > corners_top && radius_rect.bottom() < corners_bottom);
      for (const auto* corner : corners) {
        CHECK(radius_rect.left() > rect_in_dialog(*corner->parentWidget()).right());
      }
      CHECK(radius_rect.left() == link_rect.left());
      CHECK(radius_rect.top() > link_rect.bottom());
    }
    first_open_checked = true;
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(first_open_checked);
  const auto* content = document.find_layer(*layer_id)->vector_shape();
  CHECK(content != nullptr && content->origination.size() == 1);
  if (content != nullptr && content->origination.size() == 1) {
    // Three corners from the linked edit, one from the lone edit.
    const auto& radii = content->origination[0].corner_radii;
    CHECK(std::abs(radii[0] - 12.0) < 1e-6);
    CHECK(std::abs(radii[1] - 5.0) < 1e-6);
    CHECK(std::abs(radii[2] - 12.0) < 1e-6);
    CHECK(std::abs(radii[3] - 12.0) < 1e-6);
  }

  // Distinct corners: the dialog reopens unlinked, so one edit cannot flatten
  // them by accident.
  bool reopened = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* radius_link = dialog->findChild<QToolButton*>(QStringLiteral("shapeGeometryRadiusLinkButton"));
    const auto corners = find_corners(*dialog);
    CHECK(radius_link != nullptr && !radius_link->isChecked());
    CHECK(corners[1] != nullptr && std::abs(corners[1]->value() - 5.0) < 1e-6);
    reopened = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(reopened);
}

void ui_shape_appearance_dialog_fits_1080p_and_has_two_columns() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* radius_spin = window.findChild<QSpinBox*>(QStringLiteral("shapeCornerRadiusSpin"));
  CHECK(radius_spin != nullptr);
  radius_spin->setValue(12);  // rounded rect: the tallest Geometry group
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));

  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    // At open (solid fill, stroke off) the dialog hugs its visible rows.
    {
      auto* opened_page = dialog->findChild<QWidget*>(QStringLiteral("shapeAppearancePage"));
      CHECK(opened_page != nullptr);
      if (opened_page != nullptr) {
        CHECK(dialog->height() <= opened_page->sizeHint().height() + 80);
      }
      // Solid fill + stroke off: the left column's 11 rows set the height,
      // well under the all-rows-visible measurement (about 900 px).
      CHECK(dialog->height() <= 720);
      // ...and not one row short: unless the screen cap applied, the whole
      // page is in view at open, no scrollbar (the Preview row under the
      // scroll area used to go uncounted; Seth, October 2026).
      auto* opened_scroll = dialog->findChild<QScrollArea*>(QStringLiteral("shapeAppearanceScroll"));
      CHECK(opened_scroll != nullptr);
      if (opened_page != nullptr && opened_scroll != nullptr && dialog->screen() != nullptr &&
          dialog->height() < dialog->screen()->availableGeometry().height() - 40) {
        CHECK(opened_scroll->viewport()->height() >= opened_page->sizeHint().height());
        // (The bar's visibility lags a layout pass; its range is current.)
        CHECK(opened_scroll->verticalScrollBar()->maximum() == 0);
      }
    }
    // Worst case: pattern fill rows plus a gradient stroke.
    auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* stroke_paint = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    CHECK(fill_kind != nullptr && stroke_paint != nullptr);
    fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::Pattern)));
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    QApplication::processEvents();
    // Fits a 1080p screen (about 1040 px usable) even in the worst case, and
    // never grows past the screen it is on.
    CHECK(dialog->height() <= 1000);
    // Fill and Stroke sit side by side since GitHub #565, and each needs about 450 px for
    // its gradient and pattern rows (856 px wide before, about 940 now).
    CHECK(dialog->width() <= 1000);
    // Sized to the VISIBLE rows at open (solid fill, stroke off): no empty band
    // from rows hidden after the width measurement.
    auto* page = dialog->findChild<QWidget*>(QStringLiteral("shapeAppearancePage"));
    CHECK(page != nullptr);
    if (const auto* screen = dialog->screen(); screen != nullptr) {
      CHECK(dialog->height() <= screen->availableGeometry().height());
    }
    CHECK(dialog->findChild<QScrollArea*>(QStringLiteral("shapeAppearanceScroll")) != nullptr);
    // Two columns: Fill / Geometry / Edge left, Stroke right (GitHub #565).
    auto* feather = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeFeatherSpin"));
    auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* geometry_x = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryXSpin"));
    CHECK(feather != nullptr && stroke_width != nullptr && geometry_x != nullptr);
    CHECK(feather->mapTo(dialog, QPoint(0, 0)).x() < stroke_width->mapTo(dialog, QPoint(0, 0)).x());
    CHECK(fill_kind->mapTo(dialog, QPoint(0, 0)).x() < stroke_width->mapTo(dialog, QPoint(0, 0)).x());
    CHECK(fill_kind->mapTo(dialog, QPoint(0, 0)).y() < geometry_x->mapTo(dialog, QPoint(0, 0)).y());
    // The right column's steppers stay inside the viewport after the paint
    // kinds switched (the width was measured with every row visible).
    auto* scroll = dialog->findChild<QScrollArea*>(QStringLiteral("shapeAppearanceScroll"));
    auto* angle_increase =
        dialog->findChild<QPushButton*>(QStringLiteral("shapeStrokeGradientAngleSpinIncreaseButton"));
    CHECK(scroll != nullptr && angle_increase != nullptr && angle_increase->isVisible());
    const auto right_edge = angle_increase->mapTo(scroll->viewport(), QPoint(angle_increase->width(), 0)).x();
    CHECK(right_edge <= scroll->viewport()->width());
    // The buttons sit under the scroll area and stay visible.
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    CHECK(buttons != nullptr && buttons->isVisible());
    CHECK(buttons->mapTo(dialog, QPoint(0, 0)).y() + buttons->height() <= dialog->height());
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

void ui_shape_appearance_grows_to_fit_gradient_stroke() {
  // GitHub issue 552: switching Stroke Paint to Gradient added five rows but
  // left the dialog at its opening size, so a scroll bar appeared and the
  // right column's wider gradient combo squeezed the left column until the
  // Opacity and Fill Opacity sliders collapsed to a box.
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);

  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* stroke_paint = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* scroll = dialog->findChild<QScrollArea*>(QStringLiteral("shapeAppearanceScroll"));
    auto* page = dialog->findChild<QWidget*>(QStringLiteral("shapeAppearancePage"));
    // Density's and the stroke's Opacity sliders (the Layer section's two until GitHub #565).
    auto* density_slider = dialog->findChild<QSlider*>(QStringLiteral("shapeDensitySlider"));
    auto* stroke_opacity_slider = dialog->findChild<QSlider*>(QStringLiteral("shapeStrokeOpacitySlider"));
    CHECK(stroke_paint != nullptr && fill_kind != nullptr && scroll != nullptr && page != nullptr &&
          density_slider != nullptr && stroke_opacity_slider != nullptr);
    if (stroke_paint == nullptr || fill_kind == nullptr || scroll == nullptr || page == nullptr ||
        density_slider == nullptr || stroke_opacity_slider == nullptr) {
      return;
    }
    const int opened_height = dialog->height();
    const int opened_slider_width = density_slider->width();
    const auto* screen = dialog->screen();
    CHECK(screen != nullptr);
    const int max_height = screen != nullptr ? screen->availableGeometry().height() - 40
                                             : std::numeric_limits<int>::max();
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    QApplication::processEvents();
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("issue552_shape_appearance_gradient_stroke", *dialog);
    // A rectangle's left column, with the room its Density note holds (local-051), is the
    // taller one at opening, so the stroke's rows may fit as it is: no scroll bar either way.
    CHECK(dialog->height() >= opened_height);
    if (dialog->height() < max_height) {
      CHECK(scroll->verticalScrollBar()->maximum() == 0);
    }
    // A gradient fill above it needs more than that.
    fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    QApplication::processEvents();
    QApplication::processEvents();
    patchy::test::ui::save_widget_artifact("issue552_shape_appearance_gradient_fill_and_stroke", *dialog);
    // The dialog grew for the new rows, up to the screen's height...
    CHECK(dialog->height() > opened_height || dialog->height() >= max_height);
    // ...so the scroll bar stays away unless the screen cap applied.
    if (dialog->height() < max_height) {
      CHECK(scroll->verticalScrollBar()->maximum() == 0);
    }
    // Scroll bar or not, the columns keep their preferred width: nothing is squeezed.
    CHECK(page->width() >= page->sizeHint().width());
    // The sliders never collapse: a floor of their own, and still their opening width.
    for (auto* slider : {density_slider, stroke_opacity_slider}) {
      CHECK(slider->minimumWidth() >= 72);
      CHECK(slider->width() >= slider->minimumWidth());
      CHECK(slider->width() >= std::min(opened_slider_width, 72));
    }
    checked = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(checked);
}

void ui_shape_appearance_spins_have_step_buttons() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)

  int spins_checked = 0;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    const auto check_buttons = [&](const QString& name) {
      auto* decrease = dialog->findChild<QPushButton*>(name + QStringLiteral("DecreaseButton"));
      auto* increase = dialog->findChild<QPushButton*>(name + QStringLiteral("IncreaseButton"));
      CHECK(decrease != nullptr && increase != nullptr);
      if (decrease == nullptr || increase == nullptr) {
        return;
      }
      CHECK(!decrease->icon().isNull() && !increase->icon().isNull());
      CHECK(decrease->autoRepeat() && increase->autoRepeat());
      ++spins_checked;
    };
    for (const auto* spin : dialog->findChildren<QSpinBox*>()) {
      check_buttons(spin->objectName());
    }
    for (const auto* spin : dialog->findChildren<QDoubleSpinBox*>()) {
      check_buttons(spin->objectName());
    }
    // A hidden pattern row hides its buttons with it (fill is Solid here).
    auto* pattern_scale = dialog->findChild<QSpinBox*>(QStringLiteral("shapePatternScaleSpin"));
    auto* pattern_scale_increase =
        dialog->findChild<QPushButton*>(QStringLiteral("shapePatternScaleSpinIncreaseButton"));
    CHECK(pattern_scale != nullptr && !pattern_scale->isVisible());
    CHECK(pattern_scale_increase != nullptr && !pattern_scale_increase->isVisible());
    // The stroke width stays usable with the stroke off: it is the switch (issue 311).
    auto* stroke_width_increase =
        dialog->findChild<QPushButton*>(QStringLiteral("shapeStrokeWidthSpinIncreaseButton"));
    CHECK(stroke_width_increase != nullptr && stroke_width_increase->isEnabled());
    // Stepping the width by one grows the live rect by one pixel.
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryWidthSpin"));
    auto* width_increase = dialog->findChild<QPushButton*>(QStringLiteral("shapeGeometryWidthSpinIncreaseButton"));
    CHECK(width != nullptr && width_increase != nullptr);
    const auto before = width->value();
    width_increase->click();
    CHECK(std::abs(width->value() - (before + 1.0)) < 1e-9);
    QApplication::processEvents();
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(spins_checked >= 17);
  const auto* content = document.find_layer(layer_id)->vector_shape();
  CHECK(content != nullptr && content->origination.size() == 1);
  CHECK(std::abs(content->origination[0].right - 301.0) < 0.5);
}

void ui_shape_appearance_reset_restores_factory_defaults() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  require_action(window, "toolRectAction")->trigger();  // the options-bar mirrors need the real tool
  QApplication::processEvents();
  const auto layer_id = make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)
  canvas->set_primary_color(Qt::red);
  document.find_layer(layer_id)->set_opacity(0.5F);  // not part of the appearance (GitHub #565)

  bool reset_seen = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* fill_kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
    auto* stroke_paint = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePaintCombo"));
    auto* stroke_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    auto* stroke_opacity = dialog->findChild<QSpinBox*>(QStringLiteral("shapeStrokeOpacitySpin"));
    auto* feather = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeFeatherSpin"));
    auto* density = dialog->findChild<QSpinBox*>(QStringLiteral("shapeDensitySpin"));
    auto* width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("shapeGeometryWidthSpin"));
    auto* reset = dialog->findChild<QPushButton*>(QStringLiteral("shapeAppearanceResetButton"));
    CHECK(fill_kind != nullptr && stroke_paint != nullptr &&
          stroke_width != nullptr && stroke_opacity != nullptr && feather != nullptr &&
          density != nullptr && width != nullptr && reset != nullptr);
    fill_kind->setCurrentIndex(fill_kind->findData(static_cast<int>(patchy::VectorFillKind::Pattern)));
    stroke_paint->setCurrentIndex(stroke_paint->findData(static_cast<int>(patchy::VectorFillKind::Gradient)));
    stroke_width->setValue(12.0);
    stroke_opacity->setValue(40);
    feather->setValue(4.0);
    density->setValue(60);
    width->setValue(400.0);
    QApplication::processEvents();
    reset->click();
    QApplication::processEvents();
    reset_seen = true;
    CHECK(fill_kind->currentData().toInt() == static_cast<int>(patchy::VectorFillKind::Solid));
    CHECK(stroke_paint->currentData().toInt() == static_cast<int>(patchy::VectorFillKind::Solid));
    CHECK(stroke_width->value() == 0.0);  // the default stroke is off, which reads 0 (issue 311)
    CHECK(stroke_opacity->value() == 100);
    CHECK(std::abs(feather->value()) < 1e-9);
    CHECK(density->value() == 100);
    CHECK(std::abs(width->value() - 400.0) < 1e-9);  // geometry survives the reset
    dialog->accept();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(reset_seen);
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  const auto* content = layer->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->fill.kind == patchy::VectorFillKind::Solid);
  CHECK(content->fill.color.red == 255 && content->fill.color.green == 0 && content->fill.color.blue == 0);
  CHECK(!content->stroke.enabled);
  CHECK(std::abs(content->stroke.width - 3.0) < 1e-9);
  CHECK(content->stroke.alignment == patchy::VectorStrokeAlignment::Inside);
  CHECK(std::abs(content->feather) < 1e-9);
  CHECK(content->density == 255);
  CHECK(std::abs(layer->opacity() - 0.5F) < 1e-6F);  // the layer's own opacity stays
  CHECK(content->origination.size() == 1 && std::abs(content->origination[0].right - 500.0) < 0.5);
  // The options-bar defaults synced from the reset layer: the next shape is red.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  shape_drag(*canvas, QPoint(700, 360), QPoint(700, 600));
  const auto* next = document.find_layer(*document.active_layer_id())->vector_shape();
  CHECK(next != nullptr && next->fill.kind == patchy::VectorFillKind::Solid && next->fill.color.red == 255 &&
        next->fill.color.green == 0);
}

void ui_options_bar_mode_combo_stays_first_for_shape_tools() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  // The Pixels row's Opacity (GitHub issue 716; the brush's own field before).
  auto* brush_opacity = window.findChild<QSpinBox*>(QStringLiteral("shapePixelOpacitySpin"));
  auto* fill_swatch = window.findChild<QToolButton*>(QStringLiteral("vectorFillSwatchButton"));
  CHECK(mode_combo != nullptr && brush_opacity != nullptr && fill_swatch != nullptr);
  const auto shape_position = mode_combo->mapTo(&window, QPoint(0, 0));
  CHECK(!brush_opacity->isVisible());
  CHECK(shape_position.x() < fill_swatch->mapTo(&window, QPoint(0, 0)).x());

  mode_combo->setCurrentIndex(2);  // Pixels: its row appears AFTER Mode
  QApplication::processEvents();
  CHECK(brush_opacity->isVisible());
  CHECK(mode_combo->mapTo(&window, QPoint(0, 0)) == shape_position);
  CHECK(shape_position.x() < brush_opacity->mapTo(&window, QPoint(0, 0)).x());

  mode_combo->setCurrentIndex(0);
  QApplication::processEvents();
  CHECK(mode_combo->mapTo(&window, QPoint(0, 0)) == shape_position);
}

void ui_shape_appearance_entry_points_open_the_dialog() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);  // (100,100)-(300,220)

  // Each opens the stay-open Shape Appearance window (GitHub issue 694) and returns at once:
  // no dialog loop. The window is closed again between entry points.
  const auto opens_dialog = [&](const std::function<void()>& trigger) {
    trigger();
    QApplication::processEvents();
    auto* shown = window.findChild<QDialog*>(QStringLiteral("shapeAppearanceWindow"));
    const bool seen = shown != nullptr && shown->isVisible();
    CHECK(patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog")) == nullptr);
    if (seen) {
      shown->reject();
    }
    QApplication::processEvents();
    return seen;
  };

  // (a) Options-bar button in Shape mode.
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  auto* appearance_button = window.findChild<QToolButton*>(QStringLiteral("vectorAppearanceButton"));
  CHECK(appearance_button != nullptr && appearance_button->isVisible() && appearance_button->isEnabled());
  CHECK(opens_dialog([&] { appearance_button->click(); }));

  // (b) Layer > Shape > Shape Appearance...
  auto* menu_action = require_action(window, "layerShapeAppearanceAction");
  CHECK(menu_action->isEnabled());
  CHECK(opens_dialog([&] { menu_action->trigger(); }));

  // (c) Properties panel button.
  auto* properties_button = window.findChild<QPushButton*>(QStringLiteral("propertiesEditAppearanceButton"));
  CHECK(properties_button != nullptr && !properties_button->isHidden());
  auto* shape_label = window.findChild<QLabel*>(QStringLiteral("activeLayerShapeLabel"));
  CHECK(shape_label != nullptr && shape_label->text().contains(QStringLiteral("Stroke off")));
  CHECK(opens_dialog([&] { properties_button->click(); }));

  // (d) Path Select double-click on the shape; empty canvas does nothing.
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  CHECK(appearance_button->isVisible() && appearance_button->isEnabled());
  CHECK(opens_dialog([&] {
    send_double_click(*canvas, canvas->widget_position_for_document_point(QPoint(200, 160)));
  }));
  CHECK(!opens_dialog([&] {
    send_double_click(*canvas, canvas->widget_position_for_document_point(QPoint(700, 600)));
  }));

  // Without a shape layer the entry points go quiet (a fresh pixel layer
  // becomes active).
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  CHECK(!appearance_button->isEnabled());
  CHECK(!menu_action->isEnabled());
  CHECK(properties_button->isHidden());
}

// GitHub issue 273: the Properties panel's Edit Appearance button stayed up after the shape
// layer was deselected (a blank click in the Layers panel, Select > Deselect Layers).
void ui_properties_edit_appearance_hides_when_layers_are_deselected() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  make_rect_shape_layer(window, *canvas);
  patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("propertiesDock"));
  QApplication::processEvents();
  auto* properties_button = window.findChild<QPushButton*>(QStringLiteral("propertiesEditAppearanceButton"));
  auto* properties = window.findChild<QWidget*>(QStringLiteral("propertiesScrollArea"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(properties_button != nullptr && properties != nullptr && layer_list != nullptr);
  CHECK(!properties_button->isHidden());
  save_widget_artifact("issue273_properties_shape_selected", *properties);

  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto shape_id = doc.active_layer_id();
  CHECK(shape_id.has_value());
  require_action(window, "selectDeselectLayersAction")->trigger();
  QApplication::processEvents();
  CHECK(!doc.active_layer_id().has_value());
  save_widget_artifact("issue273_properties_after_deselect", *properties);
  CHECK(properties_button->isHidden());

  // Selecting the shape again brings the button back; a click on the Layers panel's blank
  // area (Properties collapsed, so the list has room below its rows) hides it again.
  patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("propertiesDock"), false);
  QApplication::processEvents();
  for (int row = 0; row < layer_list->count(); ++row) {
    if (static_cast<patchy::LayerId>(layer_list->item(row)->data(Qt::UserRole).toULongLong()) == *shape_id) {
      layer_list->setCurrentRow(row);
    }
  }
  QApplication::processEvents();
  CHECK(doc.active_layer_id() == shape_id);
  CHECK(!properties_button->isHidden());
  auto* viewport = layer_list->viewport();
  const auto last_row = layer_list->visualItemRect(layer_list->item(layer_list->count() - 1));
  const QPoint blank(viewport->width() / 2, std::min(viewport->height() - 4, last_row.bottom() + 30));
  CHECK(layer_list->itemAt(blank) == nullptr);
  send_mouse(*viewport, QEvent::MouseButtonPress, blank, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*viewport, QEvent::MouseButtonRelease, blank, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!doc.active_layer_id().has_value());
  CHECK(properties_button->isHidden());
}


// Local issue 025: the divider above Properties drags freely. Dragged up it grows Properties
// and shrinks the Layers group until a shape layer's rows fit with no scroll bar; dragged
// back down it returns the height. At the opening column width the info rows wrap instead
// of scrolling sideways.
void ui_properties_divider_grows_panel_without_scroll_bars() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* column = patchy::ui::MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  // The reported column: Color collapsed, Layers and Properties open.
  window.resize(window.width(), 1000);
  column->set_panel_expanded(QStringLiteral("colorDock"), false);
  QApplication::processEvents();
  make_rect_shape_layer(window, *canvas);
  patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("propertiesDock"));
  QApplication::processEvents();
  QApplication::processEvents();
  auto* layers = patchy::ui::MainWindowTestAccess::panel_section(window, QStringLiteral("layersDock"));
  auto* properties = patchy::ui::MainWindowTestAccess::panel_section(window, QStringLiteral("propertiesDock"));
  auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("propertiesScrollArea"));
  CHECK(layers != nullptr && properties != nullptr && scroll != nullptr && scroll->widget() != nullptr);
  if (layers == nullptr || properties == nullptr || scroll == nullptr || scroll->widget() == nullptr) {
    return;
  }
  save_widget_artifact("local025_properties_before_drag", *column);
  // No sideways scroll bar at the opening width: the rows wrap within the viewport.
  CHECK(!scroll->horizontalScrollBar()->isVisible());
  CHECK(scroll->widget()->width() <= scroll->viewport()->width());

  auto* splitter = column->splitter();
  auto* divider = splitter->handle(splitter->indexOf(properties));
  CHECK(divider != nullptr);
  if (divider == nullptr) {
    return;
  }
  const auto content_height = [scroll] {
    auto* panel = scroll->widget();
    const int width = scroll->viewport()->width();
    return panel->hasHeightForWidth() ? panel->heightForWidth(width) : panel->sizeHint().height();
  };
  const int layers_before = layers->height();
  const int properties_before = properties->height();
  // Enough to fit the shape rows, and at least what the old 230 px cap stopped.
  const int lift = std::max(120, content_height() - scroll->viewport()->height() + 24);
  const int layers_room = layers_before - layers->minimumHeight();
  std::printf("local025: layers %d (floor %d), properties %d, viewport %d, content %d, lift %d\n", layers_before,
              layers->minimumHeight(), properties_before, scroll->viewport()->height(), content_height(), lift);
  CHECK(layers_room >= lift);
  const auto drag_divider = [divider](int dy) {
    const auto start = divider->rect().center();
    QTest::mousePress(divider, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(divider, start + QPoint(0, dy));
    QTest::mouseRelease(divider, Qt::LeftButton, Qt::NoModifier, start + QPoint(0, dy));
    QApplication::processEvents();
    QApplication::processEvents();
  };
  drag_divider(-lift);
  std::printf("local025: after drag layers %d, properties %d, viewport %d, content %d\n", layers->height(),
              properties->height(), scroll->viewport()->height(), content_height());
  CHECK(properties->height() >= properties_before + lift - 2);
  CHECK(layers->height() <= layers_before - lift + 2);
  CHECK(!scroll->verticalScrollBar()->isVisible());
  CHECK(!scroll->horizontalScrollBar()->isVisible());
  save_widget_artifact("local025_properties_after_drag", *column);

  // And back down: Layers gets its height back.
  drag_divider(lift);
  CHECK(std::abs(properties->height() - properties_before) <= 2);
  CHECK(std::abs(layers->height() - layers_before) <= 2);
}

// GitHub issue 273 follow-up (the reporter): a click on Edit Appearance with no shape layer
// selected crashed. The entry is safe on its own: forced visible and clicked with a pixel
// layer active, with no active layer and with no document, it reports the usual status
// message, opens nothing and changes nothing; the Properties W and H fields stay inert too.
void ui_properties_shape_controls_are_safe_without_a_shape() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::show_panel(window, QStringLiteral("propertiesDock"));
  QApplication::processEvents();
  auto* button = window.findChild<QPushButton*>(QStringLiteral("propertiesEditAppearanceButton"));
  auto* width = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesShapeWidthSpin"));
  auto* height = window.findChild<QDoubleSpinBox*>(QStringLiteral("propertiesShapeHeightSpin"));
  CHECK(button != nullptr && width != nullptr && height != nullptr);
  if (button == nullptr || width == nullptr || height == nullptr) {
    return;
  }
  const auto expected = QStringLiteral("Select an unlocked, editable shape layer");
  const auto click_forced = [&] {
    bool dialog_opened = false;
    QTimer::singleShot(0, [&dialog_opened] {
      if (auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
          dialog != nullptr) {
        dialog_opened = true;
        dialog->reject();
      }
    });
    window.statusBar()->clearMessage();
    button->setVisible(true);
    button->setEnabled(true);
    button->click();
    QApplication::processEvents();
    CHECK(!dialog_opened);
    return window.statusBar()->currentMessage();
  };
  const auto type_sizes = [&] {
    for (auto* spin : {width, height}) {
      spin->setEnabled(true);
      spin->setValue(spin->value() + 17.0);
    }
    QApplication::processEvents();
  };

  // The default document's Paint Layer: a pixel layer.
  const auto undo_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  CHECK(click_forced().contains(expected));
  type_sizes();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth);

  // No active layer.
  require_action(window, "selectDeselectLayersAction")->trigger();
  QApplication::processEvents();
  CHECK(!patchy::ui::MainWindowTestAccess::document(window).active_layer_id().has_value());
  CHECK(click_forced().contains(expected));
  type_sizes();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth);

  // No document at all.
  require_action(window, "fileCloseAllAction")->trigger();
  QApplication::processEvents();
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr && tabs->count() == 0);
  // Before the fix the size fields reached document() here, which throws with no document
  // (a crash from inside a Qt slot), and the button returned without a word.
  type_sizes();
  CHECK(click_forced().contains(expected));
}

// The active-shape W / H readouts belong to Shape mode: Path and Pixels have
// no shape layer to size, and Pixels already carries the fixed-size Width /
// Height row (two width/height pairs on one bar was the September 2026 bug).
// The W [link] H group of the active shape: Line, the Pen and the path selection tools. The
// Rectangle, Ellipse, Polygon and Custom Shape bars show that size in their Style row's pair
// instead (GitHub issue 716).
void ui_shape_size_row_shows_in_shape_mode_only() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* mode_combo = window.findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  auto* width_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("vectorShapeWidthSpin"));
  auto* link_button = window.findChild<QPushButton*>(QStringLiteral("vectorShapeLinkSizeButton"));
  CHECK(mode_combo != nullptr && width_spin != nullptr && link_button != nullptr);
  require_action(window, "toolLineAction")->trigger();
  QApplication::processEvents();
  mode_combo->setCurrentIndex(0);  // Shape
  QApplication::processEvents();
  CHECK(width_spin->isVisible());
  CHECK(!width_spin->isEnabled());  // no shape layer yet: a disabled readout
  mode_combo->setCurrentIndex(1);  // Path
  QApplication::processEvents();
  CHECK(!width_spin->isVisible());
  CHECK(!link_button->isVisible());
  mode_combo->setCurrentIndex(2);  // Pixels
  QApplication::processEvents();
  CHECK(!width_spin->isVisible());
  mode_combo->setCurrentIndex(0);  // Shape
  QApplication::processEvents();
  CHECK(width_spin->isVisible());
  for (const char* tool : {"toolRectAction", "toolEllipseAction", "toolPolygonAction", "toolCustomShapeAction"}) {
    require_action(window, tool)->trigger();
    QApplication::processEvents();
    CHECK(!width_spin->isVisible() && !link_button->isVisible());
  }
  // The path selection tools and Move show the row only with an editable
  // shape layer.
  require_action(window, "toolPathSelectAction")->trigger();
  QApplication::processEvents();
  CHECK(!width_spin->isVisible());
  require_action(window, "toolMoveAction")->trigger();
  QApplication::processEvents();
  CHECK(!width_spin->isVisible());
}

// A right-click on the active shape layer adds the shape commands to the
// canvas menu (docs/tools.md, "Canvas right-click menu").
void ui_shape_context_menu_offers_shape_commands() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  require_action(window, "toolRectAction")->trigger();
  QApplication::processEvents();
  canvas->setFocus(Qt::MouseFocusReason);
  shape_drag(*canvas, QPoint(100, 100), QPoint(300, 220));
  require_action(window, "toolMoveAction")->trigger();
  QApplication::processEvents();

  const auto visible_menu = [canvas]() -> QMenu* {
    for (auto* menu : canvas->findChildren<QMenu*>(QStringLiteral("canvasContextMenu"))) {
      if (menu->isVisible()) {
        return menu;
      }
    }
    return nullptr;
  };
  const auto right_click = [&](QPoint document_point) {
    const auto point = canvas->widget_position_for_document_point(document_point);
    send_mouse(*canvas, QEvent::MouseButtonPress, point, Qt::RightButton, Qt::RightButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, point, Qt::RightButton, Qt::NoButton);
    QApplication::processEvents();
    return visible_menu();
  };
  const auto find_action = [](QMenu& menu, const char* object_name) -> QAction* {
    for (auto* action : menu.actions()) {
      if (action->objectName() == QLatin1String(object_name)) {
        return action;
      }
    }
    return nullptr;
  };

  auto* menu = right_click(QPoint(200, 160));
  CHECK(menu != nullptr);
  if (menu != nullptr) {
    auto* appearance = find_action(*menu, "layerShapeAppearanceAction");
    CHECK(appearance != nullptr);
    CHECK(appearance != nullptr && appearance->isEnabled());
    CHECK(find_action(*menu, "editFreeTransformAction") != nullptr);
    CHECK(find_action(*menu, "pathSimplifyAction") != nullptr);
    CHECK(find_action(*menu, "editDefineCustomShapeAction") != nullptr);
    // GitHub #842: Shape Appearance, a separator, Free Transform with the Edit > Transform and
    // Layer > Rotate & Flip submenus, a separator, Simplify Path, a separator, Define Custom
    // Shape and Rasterize; a separator, Duplicate Layer and Convert to Smart Object (desk card
    // local-101); then a separator, Select All Layers Here and the layers under the
    // pointer (the shape first, checked) close the menu.
    auto* canvas_transform = window.findChild<QMenu*>(QStringLiteral("canvasTransformMenu"));
    auto* canvas_rotate_flip = window.findChild<QMenu*>(QStringLiteral("canvasRotateFlipMenu"));
    CHECK(canvas_transform != nullptr && canvas_rotate_flip != nullptr);
    const auto actions = menu->actions();
    CHECK(actions.size() >= 17);
    if (canvas_transform != nullptr && canvas_rotate_flip != nullptr && actions.size() >= 17) {
      CHECK(actions[0] == appearance);
      CHECK(actions[1]->isSeparator());
      CHECK(actions[2]->objectName() == QStringLiteral("editFreeTransformAction"));
      CHECK(actions[3] == canvas_transform->menuAction());
      CHECK(actions[4] == canvas_rotate_flip->menuAction());
      CHECK(actions[5]->isSeparator());
      CHECK(actions[6]->objectName() == QStringLiteral("pathSimplifyAction"));
      CHECK(actions[7]->isSeparator());
      CHECK(actions[8]->objectName() == QStringLiteral("editDefineCustomShapeAction"));
      CHECK(!actions[9]->isSeparator() && actions[9]->data().toULongLong() == 0);
      CHECK(actions[10]->isSeparator());
      CHECK(actions[11]->objectName() == QStringLiteral("layerDuplicateAction"));
      CHECK(actions[12]->objectName() == QStringLiteral("layerConvertSmartObjectAction"));
      CHECK(actions[13]->isSeparator());
      CHECK(actions[14]->objectName() == QStringLiteral("moveMenuSelectAllLayersAction"));
      CHECK(std::as_const(patchy::ui::MainWindowTestAccess::document(window)).active_layer_id() ==
            std::optional<patchy::LayerId>(actions[15]->data().toULongLong()));
      CHECK(actions[15]->isChecked());
      for (qsizetype i = 15; i < actions.size(); ++i) {
        CHECK(actions[i]->data().toULongLong() != 0);
      }
    }
    save_widget_artifact("shape-context-menu", *menu);
    menu->close();
    QApplication::processEvents();
  }

  // Off the shape: no shape section.
  menu = right_click(QPoint(700, 360));
  CHECK(menu == nullptr || find_action(*menu, "layerShapeAppearanceAction") == nullptr);
  if (menu != nullptr) {
    menu->close();
    QApplication::processEvents();
  }
}

// Issue 53: the shape W/H readouts (options bar and Properties panel), the
// transform X/Y fields, stroke width and line weight present themselves in the
// ruler unit through the document PPI. value() stays document pixels, a typed
// plain number is read in the shown unit, arrow steps move one shown unit, and
// a ruler unit change re-renders every field.
void ui_shape_size_fields_follow_ruler_unit() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer restore_units(QStringLiteral("view/rulerUnits"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  document.print_settings().horizontal_ppi = 300.0;
  document.print_settings().vertical_ppi = 300.0;
  patchy::ui::MainWindowTestAccess::set_ruler_unit(window, patchy::ui::MeasurementUnit::Pixels);

  auto* width_spin = window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("vectorShapeWidthSpin"));
  auto* height_spin = window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("vectorShapeHeightSpin"));
  auto* properties_width =
      window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("propertiesShapeWidthSpin"));
  auto* stroke_width = window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("vectorStrokeWidthSpin"));
  auto* line_weight = window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("vectorLineWeightSpin"));
  auto* transform_x = window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("freeTransformXSpin"));
  const std::array<patchy::ui::UnitSpinBox*, 6> fields{width_spin,   height_spin, properties_width,
                                                        stroke_width, line_weight, transform_x};
  for (auto* spin : fields) {
    CHECK(spin != nullptr);
    CHECK(spin->display_unit() == patchy::ui::SpinUnit::Pixels);
    CHECK(spin->display_unit_switchable());
  }
  const auto mm_suffix =
      QStringLiteral(" ") + patchy::ui::measurement_unit_suffix(patchy::ui::MeasurementUnit::Millimeters);
  const auto commit_text = [](QDoubleSpinBox& spin, const QString& text) {
    auto* editor = spin.findChild<QLineEdit*>();
    CHECK(editor != nullptr);
    editor->setText(text);
    send_key(spin, Qt::Key_Return);
    QApplication::processEvents();
  };

  require_action(window, "toolEllipseAction")->trigger();
  QApplication::processEvents();
  shape_drag(*canvas, QPoint(100, 100), QPoint(400, 250));  // 300 x 150 px
  const auto layer_id = *document.active_layer_id();
  CHECK(std::abs(width_spin->value() - 300.0) < 0.5);
  stroke_width->setValue(6.0);
  line_weight->setValue(3.0);

  // Millimeters: every field re-renders; the values stay pixels.
  patchy::ui::MainWindowTestAccess::set_ruler_unit(window, patchy::ui::MeasurementUnit::Millimeters);
  for (auto* spin : fields) {
    CHECK(spin->display_unit() == patchy::ui::SpinUnit::Millimeters);
    CHECK(spin->suffix() == mm_suffix);
  }
  CHECK(std::abs(width_spin->value() - 300.0) < 0.5);
  CHECK(width_spin->text() == QStringLiteral("25.4") + mm_suffix);
  CHECK(properties_width->text() == QStringLiteral("25.4") + mm_suffix);
  CHECK(height_spin->text() == QStringLiteral("12.7") + mm_suffix);
  CHECK(std::abs(stroke_width->value() - 6.0) < 1e-9);
  CHECK(stroke_width->text() == QStringLiteral("0.5") + mm_suffix);
  CHECK(std::abs(width_spin->singleStep() - 300.0 / 25.4) < 1e-6);  // one arrow press = 1 mm
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("view/rulerUnits")).toString() == QStringLiteral("mm"));
  }

  // A plain number typed now means millimeters: 50.8 mm is 600 px, and the
  // shape resizes to it.
  commit_text(*width_spin, QStringLiteral("50.8"));
  CHECK(std::abs(width_spin->value() - 600.0) < 0.5);
  process_events_for(450);
  const auto* content = document.find_layer(layer_id)->vector_shape();
  CHECK(content != nullptr);
  CHECK(content->origination.size() == 1);
  CHECK(std::abs(content->origination[0].right - 700.0) < 0.5);
  CHECK(properties_width->text() == QStringLiteral("50.8") + mm_suffix);

  // A unit picked from a field's menu is Photoshop's Units & Rulers change: the
  // preference, the rulers and every enrolled field follow.
  height_spin->pick_display_unit(patchy::ui::SpinUnit::Centimeters);
  CHECK(patchy::ui::MainWindowTestAccess::ruler_unit(window) == patchy::ui::MeasurementUnit::Centimeters);
  CHECK(canvas->ruler_unit() == patchy::ui::MeasurementUnit::Centimeters);
  for (auto* spin : fields) {
    CHECK(spin->display_unit() == patchy::ui::SpinUnit::Centimeters);
  }
  const auto cm_suffix =
      QStringLiteral(" ") + patchy::ui::measurement_unit_suffix(patchy::ui::MeasurementUnit::Centimeters);
  CHECK(height_spin->text() == QStringLiteral("1.27") + cm_suffix);
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("view/rulerUnits")).toString() == QStringLiteral("cm"));
  }

  // A typed unit token is the field's own choice: the preference and the other
  // fields stay in centimeters.
  commit_text(*height_spin, QStringLiteral("0.5 in"));
  CHECK(std::abs(height_spin->value() - 150.0) < 0.5);
  CHECK(height_spin->display_unit() == patchy::ui::SpinUnit::Inches);
  CHECK(height_spin->text() == QStringLiteral("0.500") + patchy::ui::inch_suffix());
  CHECK(patchy::ui::MainWindowTestAccess::ruler_unit(window) == patchy::ui::MeasurementUnit::Centimeters);
  CHECK(width_spin->display_unit() == patchy::ui::SpinUnit::Centimeters);

  // A new preference overrides it and lands everywhere.
  patchy::ui::MainWindowTestAccess::set_ruler_unit(window, patchy::ui::MeasurementUnit::Inches);
  for (auto* spin : fields) {
    CHECK(spin->display_unit() == patchy::ui::SpinUnit::Inches);
  }
  CHECK(width_spin->text() == QStringLiteral("2.000") + patchy::ui::inch_suffix());
  CHECK(line_weight->text() == QStringLiteral("0.010") + patchy::ui::inch_suffix());

  // Back to pixels restores the construction presentation.
  patchy::ui::MainWindowTestAccess::set_ruler_unit(window, patchy::ui::MeasurementUnit::Pixels);
  for (auto* spin : fields) {
    CHECK(spin->display_unit() == patchy::ui::SpinUnit::Pixels);
  }
  CHECK(width_spin->text() == QStringLiteral("600.0") + patchy::ui::pixel_suffix());
  CHECK(std::abs(width_spin->singleStep() - 1.0) < 1e-9);
  CHECK(width_spin->decimals() == 1);
  CHECK(line_weight->text() == QStringLiteral("3.0") + patchy::ui::pixel_suffix());
}

// A unit picked on a modal dialog's field is the same Units & Rulers change as on a
// live field: the preference, the options-bar readouts and the dialog's other
// dimension fields all follow while the dialog is still open.
void ui_shape_appearance_unit_pick_sets_ruler_unit() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer restore_units(QStringLiteral("view/rulerUnits"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  document.print_settings().horizontal_ppi = 300.0;
  document.print_settings().vertical_ppi = 300.0;
  patchy::ui::MainWindowTestAccess::set_ruler_unit(window, patchy::ui::MeasurementUnit::Pixels);
  make_rect_shape_layer(window, *canvas);  // 200 x 120 px
  auto* options_width = window.findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("vectorShapeWidthSpin"));
  CHECK(options_width != nullptr);

  bool drove_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = patchy::test::ui::find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* width = dialog->findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("shapeGeometryWidthSpin"));
    auto* height = dialog->findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("shapeGeometryHeightSpin"));
    auto* stroke = dialog->findChild<patchy::ui::UnitSpinBox*>(QStringLiteral("shapeStrokeWidthSpin"));
    CHECK(width != nullptr && height != nullptr && stroke != nullptr);
    CHECK(width->display_unit() == patchy::ui::SpinUnit::Pixels);
    height->pick_display_unit(patchy::ui::SpinUnit::Inches);
    QApplication::processEvents();
    CHECK(width->display_unit() == patchy::ui::SpinUnit::Inches);
    CHECK(stroke->display_unit() == patchy::ui::SpinUnit::Inches);
    CHECK(std::abs(width->value() - 200.0) < 1e-6);  // the value stays pixels
    CHECK(width->text() == QStringLiteral("0.667") + patchy::ui::inch_suffix());
    CHECK(patchy::ui::MainWindowTestAccess::ruler_unit(window) == patchy::ui::MeasurementUnit::Inches);
    CHECK(options_width->display_unit() == patchy::ui::SpinUnit::Inches);
    drove_dialog = true;
    dialog->reject();
  }));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(drove_dialog);
  CHECK(canvas->ruler_unit() == patchy::ui::MeasurementUnit::Inches);
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("view/rulerUnits")).toString() == QStringLiteral("in"));
  }
}

std::vector<patchy::test::TestCase> vector_shape_tool_tests() {
  return {
      {"ui_shape_and_text_drags_start_off_canvas", ui_shape_and_text_drags_start_off_canvas},
      {"ui_shape_size_fields_follow_ruler_unit", ui_shape_size_fields_follow_ruler_unit},
      {"ui_shape_appearance_unit_pick_sets_ruler_unit", ui_shape_appearance_unit_pick_sets_ruler_unit},
      {"ui_shape_tool_creates_shape_layer_and_undoes", ui_shape_tool_creates_shape_layer_and_undoes},
      {"ui_shape_tool_combine_extends_active_shape_layer",
       ui_shape_tool_combine_extends_active_shape_layer},
      {"ui_shape_tool_path_mode_populates_work_path", ui_shape_tool_path_mode_populates_work_path},
      {"ui_palette_swatch_click_recolors_selected_shape", ui_palette_swatch_click_recolors_selected_shape},
      {"ui_eyedropper_pick_recolors_selected_shape", ui_eyedropper_pick_recolors_selected_shape},
      {"ui_foreground_panel_color_recolors_selected_shape", ui_foreground_panel_color_recolors_selected_shape},
      {"ui_shape_tool_pixels_mode_keeps_raster_commit", ui_shape_tool_pixels_mode_keeps_raster_commit},
      {"ui_line_shape_layer_uses_weight_and_stroke_settings",
       ui_line_shape_layer_uses_weight_and_stroke_settings},
      {"ui_pen_tool_click_and_close_creates_shape_layer",
       ui_pen_tool_click_and_close_creates_shape_layer},
      {"ui_pen_tool_path_mode_keys_and_handles", ui_pen_tool_path_mode_keys_and_handles},
      {"ui_direct_select_drags_anchor_with_single_undo",
       ui_direct_select_drags_anchor_with_single_undo},
      {"ui_path_select_drags_whole_shape_group", ui_path_select_drags_whole_shape_group},
      {"ui_pen_adds_deletes_and_converts_anchors", ui_pen_adds_deletes_and_converts_anchors},
      {"ui_pen_hover_shows_context_cursor_badges", ui_pen_hover_shows_context_cursor_badges},
      {"ui_pen_ctrl_drag_direct_selects_committed_anchor_then_draws",
       ui_pen_ctrl_drag_direct_selects_committed_anchor_then_draws},
      {"ui_pen_ctrl_drag_moves_in_progress_session_anchor",
       ui_pen_ctrl_drag_moves_in_progress_session_anchor},
      {"ui_shape_tool_ctrl_acts_as_path_select", ui_shape_tool_ctrl_acts_as_path_select},
      {"ui_shape_tool_ctrl_alt_drag_duplicates_a_filled_shape", ui_shape_tool_ctrl_alt_drag_duplicates_a_filled_shape},
      {"ui_shape_tool_shift_press_adds_to_shape_layer",
       ui_shape_tool_shift_press_adds_to_shape_layer},
      {"ui_pen_session_start_shows_hint_message", ui_pen_session_start_shows_hint_message},
      {"ui_vector_mode_combo_disables_pixels_for_vector_only_tools",
       ui_vector_mode_combo_disables_pixels_for_vector_only_tools},
      {"ui_layer_context_menu_offers_shape_appearance_for_shape_layers",
       ui_layer_context_menu_offers_shape_appearance_for_shape_layers},
      {"ui_path_select_combine_op_edit_applies", ui_path_select_combine_op_edit_applies},
      {"ui_vector_mask_from_current_path_masks_layer", ui_vector_mask_from_current_path_masks_layer},
      {"ui_vector_mask_shift_click_disable_and_rasterize",
       ui_vector_mask_shift_click_disable_and_rasterize},
      {"ui_paths_panel_lists_saves_and_targets_paths", ui_paths_panel_lists_saves_and_targets_paths},
      {"ui_paths_panel_fill_stroke_and_make_selection",
       ui_paths_panel_fill_stroke_and_make_selection},
      {"ui_free_transform_scales_shape_layer_crisply",
       ui_free_transform_scales_shape_layer_crisply},
      {"ui_shape_moved_off_canvas_by_free_transform_moves_back",
       ui_shape_moved_off_canvas_by_free_transform_moves_back},
      {"ui_free_transform_shape_with_outside_stroke_lands_on_box",
       ui_free_transform_shape_with_outside_stroke_lands_on_box},
      {"ui_polygon_tool_creates_polygons_and_stars", ui_polygon_tool_creates_polygons_and_stars},
      {"ui_custom_shape_stamps_and_defines", ui_custom_shape_stamps_and_defines},
      {"ui_custom_shape_shift_and_link_keep_proportions", ui_custom_shape_shift_and_link_keep_proportions},
      {"ui_custom_shape_builtin_geometry_refreshes", ui_custom_shape_builtin_geometry_refreshes},
      {"ui_custom_shape_library_folders_duplicates_and_keeps_deleted_defaults",
       ui_custom_shape_library_folders_duplicates_and_keeps_deleted_defaults},
      {"ui_custom_shape_manager_edits_reach_the_shape_picker", ui_custom_shape_manager_edits_reach_the_shape_picker},
      {"ui_edit_presets_menu_lists_the_managers_in_order", ui_edit_presets_menu_lists_the_managers_in_order},
      {"ui_custom_shape_picker_groups_folders_and_opens_the_manager",
       ui_custom_shape_picker_groups_folders_and_opens_the_manager},
      {"ui_custom_shape_manager_moves_and_renames_folders", ui_custom_shape_manager_moves_and_renames_folders},
      {"ui_custom_shape_manager_grid_view_toggles_and_organizes",
       ui_custom_shape_manager_grid_view_toggles_and_organizes},
      {"ui_custom_shape_picker_grid_view_picks_and_folds", ui_custom_shape_picker_grid_view_picks_and_folds},
      {"ui_custom_shape_picker_resizes_and_remembers_its_size", ui_custom_shape_picker_resizes_and_remembers_its_size},
      {"ui_custom_shape_bundled_pack_loads_on_request", ui_custom_shape_bundled_pack_loads_on_request},
      {"ui_custom_shape_picker_opens_with_the_bundled_pack", ui_custom_shape_picker_opens_with_the_bundled_pack},
      {"ui_edit_define_menu_holds_the_define_commands", ui_edit_define_menu_holds_the_define_commands},
      {"ui_custom_shape_csh_import_reads_unicode_paths_and_stamps_holes",
       ui_custom_shape_csh_import_reads_unicode_paths_and_stamps_holes},
      {"ui_line_arrowheads_extend_the_shape", ui_line_arrowheads_extend_the_shape},
      {"ui_shape_appearance_dialog_commits_and_cancels",
       ui_shape_appearance_dialog_commits_and_cancels},
      {"ui_shape_appearance_unit_fields_share_spin_box_border",
       ui_shape_appearance_unit_fields_share_spin_box_border},
      {"ui_shape_appearance_custom_dash_pattern_edits_stroke",
       ui_shape_appearance_custom_dash_pattern_edits_stroke},
      {"ui_shape_appearance_dotted_draws_on_butt_caps", ui_shape_appearance_dotted_draws_on_butt_caps},
      {"ui_shape_appearance_dash_presets_set_patterns", ui_shape_appearance_dash_presets_set_patterns},
      {"ui_shape_appearance_dash_offset_and_stroke_presets", ui_shape_appearance_dash_offset_and_stroke_presets},
      {"ui_shape_appearance_gradient_rows_indent", ui_shape_appearance_gradient_rows_indent},
      {"ui_shape_appearance_angle_rows_put_the_dial_before_the_field",
       ui_shape_appearance_angle_rows_put_the_dial_before_the_field},
      {"ui_shape_appearance_pattern_rows_indent", ui_shape_appearance_pattern_rows_indent},
      {"ui_options_bar_dash_combo_applies_presets", ui_options_bar_dash_combo_applies_presets},
      {"ui_stroke_preset_manager_duplicates_and_edits", ui_stroke_preset_manager_duplicates_and_edits},
      {"ui_stroke_preset_manager_edits_round_trip_through_the_setting",
       ui_stroke_preset_manager_edits_round_trip_through_the_setting},
      {"ui_options_bar_dash_combo_lists_saved_stroke_presets",
       ui_options_bar_dash_combo_lists_saved_stroke_presets},
      {"ui_new_solid_fill_layer_uses_selection_mask", ui_new_solid_fill_layer_uses_selection_mask},
      {"ui_options_bar_stroke_skips_fill_layers", ui_options_bar_stroke_skips_fill_layers},
      {"ui_options_bar_fill_skips_fill_layers", ui_options_bar_fill_skips_fill_layers},
      {"ui_new_fill_layer_clips_to_targeted_path", ui_new_fill_layer_clips_to_targeted_path},
      {"ui_shape_pattern_fill_uses_custom_library_pattern",
       ui_shape_pattern_fill_uses_custom_library_pattern},
      {"ui_shape_pattern_dropdowns_show_embedded_thumbnails",
       ui_shape_pattern_dropdowns_show_embedded_thumbnails},
      {"ui_shape_pattern_list_popup_fits_the_screen", ui_shape_pattern_list_popup_fits_the_screen},
      {"ui_blend_mode_lists_fit_a_small_screen", ui_blend_mode_lists_fit_a_small_screen},
      {"ui_options_bar_pattern_fill_creates_pattern_shape",
       ui_options_bar_pattern_fill_creates_pattern_shape},
      {"ui_options_bar_edits_selected_shape_appearance",
       ui_options_bar_edits_selected_shape_appearance},
      {"ui_shape_options_group_stroke_controls_and_end_with_appearance",
       ui_shape_options_group_stroke_controls_and_end_with_appearance},
      {"ui_shape_stroke_width_zero_means_no_stroke", ui_shape_stroke_width_zero_means_no_stroke},
      {"ui_shape_swatches_outline_contrasts_with_options_bar",
       ui_shape_swatches_outline_contrasts_with_options_bar},
      {"ui_path_edits_refresh_panel_thumbnails", ui_path_edits_refresh_panel_thumbnails},
      {"ui_paths_panel_clipping_path_toggle", ui_paths_panel_clipping_path_toggle},
      {"ui_shape_mode_drag_previews_fill_appearance",
       ui_shape_mode_drag_previews_fill_appearance},
      {"ui_shape_mode_drag_previews_stroke_inside_the_shape",
       ui_shape_mode_drag_previews_stroke_inside_the_shape},
      {"ui_path_mode_drag_previews_path_outline_only",
       ui_path_mode_drag_previews_path_outline_only},
      {"ui_shape_geometry_edits_live_shape", ui_shape_geometry_edits_live_shape},
      {"ui_new_gradient_fill_layer_spans_canvas", ui_new_gradient_fill_layer_spans_canvas},
      {"ui_new_fill_layer_spans_canvas_with_shape_layer_active",
       ui_new_fill_layer_spans_canvas_with_shape_layer_active},
      {"ui_new_fill_cancel_with_shape_layer_active_restores_document",
       ui_new_fill_cancel_with_shape_layer_active_restores_document},
      {"ui_gradient_tool_fill_layer_drag_spans_canvas_with_shape_layer_active",
       ui_gradient_tool_fill_layer_drag_spans_canvas_with_shape_layer_active},
      {"ui_new_gradient_fill_layer_clips_to_targeted_work_path",
       ui_new_gradient_fill_layer_clips_to_targeted_work_path},
      {"ui_new_gradient_fill_layer_selects_its_preset_and_shows_only_fill",
       ui_new_gradient_fill_layer_selects_its_preset_and_shows_only_fill},
      {"ui_shape_appearance_gradient_lists_select_the_matching_preset",
       ui_shape_appearance_gradient_lists_select_the_matching_preset},
      {"ui_shape_appearance_gradient_manage_buttons_open_the_manager",
       ui_shape_appearance_gradient_manage_buttons_open_the_manager},
      {"ui_gradient_preset_thumbnails_follow_the_current_colors",
       ui_gradient_preset_thumbnails_follow_the_current_colors},
      {"ui_paths_panel_actions_follow_row_selection", ui_paths_panel_actions_follow_row_selection},
      {"ui_paths_panel_target_shows_overlay_with_any_tool",
       ui_paths_panel_target_shows_overlay_with_any_tool},
      {"ui_shape_layer_auto_targets_path_row_until_dismissed",
       ui_shape_layer_auto_targets_path_row_until_dismissed},
      {"ui_shape_layer_row_shows_vector_badge", ui_shape_layer_row_shows_vector_badge},
      {"ui_paths_panel_ctrl_click_loads_selection", ui_paths_panel_ctrl_click_loads_selection},
      {"ui_paths_panel_duplicate_and_reorder", ui_paths_panel_duplicate_and_reorder},
      {"ui_path_free_transform_moves_scales_and_undoes",
       ui_path_free_transform_moves_scales_and_undoes},
      {"ui_stroke_path_simulate_pressure_tapers", ui_stroke_path_simulate_pressure_tapers},
      {"ui_fill_path_supports_patterns", ui_fill_path_supports_patterns},
      {"ui_make_work_path_from_selection_traces_selection",
       ui_make_work_path_from_selection_traces_selection},
      {"ui_new_fill_cancel_preserves_document_and_history", ui_new_fill_cancel_preserves_document_and_history},
      {"ui_path_transform_is_cancelled_on_layer_target_change", ui_path_transform_is_cancelled_on_layer_target_change},
      {"ui_shape_tap_opens_create_dialog_and_places_rectangle",
       ui_shape_tap_opens_create_dialog_and_places_rectangle},
      {"ui_shape_tiny_drag_commits_without_create_dialog",
       ui_shape_tiny_drag_commits_without_create_dialog},
      {"ui_shape_tap_creates_ellipse_polygon_and_custom_shape",
       ui_shape_tap_creates_ellipse_polygon_and_custom_shape},
      {"ui_shape_tap_line_fixed_size_and_path_mode", ui_shape_tap_line_fixed_size_and_path_mode},
      {"ui_shape_create_dialog_captures", ui_shape_create_dialog_captures},
      {"ui_shape_create_dialog_layout", ui_shape_create_dialog_layout},
      {"ui_shape_click_off_canvas_deselects_instead_of_asking_for_a_size",
       ui_shape_click_off_canvas_deselects_instead_of_asking_for_a_size},
      {"ui_shape_create_rectangle_radius_link", ui_shape_create_rectangle_radius_link},
      {"ui_shape_size_spins_reflect_and_resize_active_shape",
       ui_shape_size_spins_reflect_and_resize_active_shape},
      {"ui_shape_size_controls_follow_move_and_properties_selection",
       ui_shape_size_controls_follow_move_and_properties_selection},
      {"ui_shape_size_row_shows_in_shape_mode_only", ui_shape_size_row_shows_in_shape_mode_only},
      {"ui_shape_context_menu_offers_shape_commands", ui_shape_context_menu_offers_shape_commands},
      {"ui_shape_style_row_shows_in_every_mode_and_hides_size_at_normal",
       ui_shape_style_row_shows_in_every_mode_and_hides_size_at_normal},
      {"ui_options_bar_never_shows_pixel_widgets_in_shape_mode",
       ui_options_bar_never_shows_pixel_widgets_in_shape_mode},
      {"ui_options_bar_leaves_shapes_of_another_kind_alone", ui_options_bar_leaves_shapes_of_another_kind_alone},
      {"ui_options_bar_edits_shapes_of_its_own_kind", ui_options_bar_edits_shapes_of_its_own_kind},
      {"ui_shape_mode_draw_buttons_edit_selected_shapes", ui_shape_mode_draw_buttons_edit_selected_shapes},
      {"ui_shape_mode_alignment_list_edits_and_seeds", ui_shape_mode_alignment_list_edits_and_seeds},
      {"ui_shape_pixels_mode_paints_a_saved_stroke_preset", ui_shape_pixels_mode_paints_a_saved_stroke_preset},
      {"ui_shape_pixels_mode_paints_gradient_pattern_and_foreground",
       ui_shape_pixels_mode_paints_gradient_pattern_and_foreground},
      {"ui_polygon_and_custom_shape_paint_pixels", ui_polygon_and_custom_shape_paint_pixels},
      {"ui_shape_fill_and_stroke_settings_migrate", ui_shape_fill_and_stroke_settings_migrate},
      {"ui_pending_pixel_shape_is_edited_from_the_bar_and_committed",
       ui_pending_pixel_shape_is_edited_from_the_bar_and_committed},
      {"ui_pending_pixel_shape_moves_resizes_commits_and_cancels",
       ui_pending_pixel_shape_moves_resizes_commits_and_cancels},
      {"ui_pending_pixel_shape_turns_by_the_band_outside_a_corner",
       ui_pending_pixel_shape_turns_by_the_band_outside_a_corner},
      {"ui_pending_pixel_shape_turned_pixels_match_a_turned_shape_layer",
       ui_pending_pixel_shape_turned_pixels_match_a_turned_shape_layer},
      {"ui_shape_fill_menu_has_no_fill_only_without_draw_mode_buttons",
       ui_shape_fill_menu_has_no_fill_only_without_draw_mode_buttons},
      {"ui_pending_pixel_shape_commits_before_other_changes", ui_pending_pixel_shape_commits_before_other_changes},
      {"ui_pending_pixel_shape_on_a_layer_mask", ui_pending_pixel_shape_on_a_layer_mask},
      {"ui_path_overlay_follows_move_drag", ui_path_overlay_follows_move_drag},
      {"ui_shape_layer_outline_shows_only_under_path_and_shape_tools",
       ui_shape_layer_outline_shows_only_under_path_and_shape_tools},
      {"ui_path_overlay_follows_free_transform", ui_path_overlay_follows_free_transform},
      {"ui_layer_dialogs_refuse_during_transform", ui_layer_dialogs_refuse_during_transform},
      {"ui_shape_appearance_dialog_edits_feather_density_and_stroke_opacity",
       ui_shape_appearance_dialog_edits_feather_density_and_stroke_opacity},
      {"ui_shape_geometry_link_keeps_aspect", ui_shape_geometry_link_keeps_aspect},
      {"ui_shape_geometry_radius_link_edits_all_corners",
       ui_shape_geometry_radius_link_edits_all_corners},
      {"ui_shape_appearance_dialog_fits_1080p_and_has_two_columns",
       ui_shape_appearance_dialog_fits_1080p_and_has_two_columns},
      {"ui_shape_appearance_grows_to_fit_gradient_stroke", ui_shape_appearance_grows_to_fit_gradient_stroke},
      {"ui_shape_appearance_spins_have_step_buttons", ui_shape_appearance_spins_have_step_buttons},
      {"ui_shape_appearance_reset_restores_factory_defaults",
       ui_shape_appearance_reset_restores_factory_defaults},
      {"ui_options_bar_mode_combo_stays_first_for_shape_tools",
       ui_options_bar_mode_combo_stays_first_for_shape_tools},
      {"ui_shape_appearance_entry_points_open_the_dialog",
       ui_shape_appearance_entry_points_open_the_dialog},
      {"ui_properties_edit_appearance_hides_when_layers_are_deselected",
       ui_properties_edit_appearance_hides_when_layers_are_deselected},
      {"ui_properties_shape_controls_are_safe_without_a_shape", ui_properties_shape_controls_are_safe_without_a_shape},
      {"ui_properties_divider_grows_panel_without_scroll_bars", ui_properties_divider_grows_panel_without_scroll_bars},
  };
}
