#include <QAbstractTextDocumentLayout>
#include <QTextBlock>
#include "ui/canvas_widget.hpp"
#include "ui/theme_palette.hpp"
#include "ui/modifier_names.hpp"
#include <QFocusEvent>
#include "core/document_depth.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_depth.hpp"
#include "core/layer_tree.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/app_settings.hpp"
#include "ui/zoom_status_bar.hpp"
#include "psd/psd_document_io.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QDir>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFont>
#include <QImage>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QThread>
#include <QPainter>
#include <QPaintEvent>
#include <QScopeGuard>
#include <QTabWidget>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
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

struct ScopedSingleThreadedRender {
  ScopedSingleThreadedRender() {
#ifdef _WIN32
    _putenv_s("PATCHY_RENDER_SINGLE_THREADED", "1");
#else
    setenv("PATCHY_RENDER_SINGLE_THREADED", "1", 1);
#endif
  }
  ~ScopedSingleThreadedRender() {
#ifdef _WIN32
    _putenv_s("PATCHY_RENDER_SINGLE_THREADED", "");
#else
    unsetenv("PATCHY_RENDER_SINGLE_THREADED");
#endif
  }
};

void ui_move_preview_preserves_layer_order() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(230, 20, 30));
  canvas->set_brush_size(30);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(120, 110)),
       canvas->widget_position_for_document_point(QPoint(121, 110)));
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(120, 110)), QColor(230, 20, 30), 55));

  auto* background = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(background);
  background->setSelected(true);
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(40, 40));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(70, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(120, 110)), QColor(230, 20, 30), 55));
  save_widget_artifact("ui_move_preview_layer_order", window);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(70, 0), Qt::LeftButton, Qt::NoButton);
}

void ui_move_tool_moves_selected_layers_together() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_brush_size(12);
  canvas->set_primary_color(QColor(230, 30, 30));
  auto* paint_layer = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(paint_layer);
  paint_layer->setSelected(true);
  QApplication::processEvents();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(70, 70)),
       canvas->widget_position_for_document_point(QPoint(71, 70)));
  QApplication::processEvents();

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  canvas->set_primary_color(QColor(20, 90, 240));
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(140, 70)),
       canvas->widget_position_for_document_point(QPoint(141, 70)));
  QApplication::processEvents();

  auto* blue_layer = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  paint_layer = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_layer);
  blue_layer->setSelected(true);
  paint_layer->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(100, 100));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(30, 20), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(30, 20), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(*canvas, QPoint(100, 90)), QColor(230, 30, 30), 70));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(170, 90)), QColor(20, 90, 240), 70));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(70, 70)), QColor(230, 30, 30), 70));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(140, 70)), QColor(20, 90, 240), 70));
  CHECK(layer_list->selectedItems().size() == 2);
  CHECK(blue_layer->isSelected());
  CHECK(paint_layer->isSelected());
  save_widget_artifact("ui_move_selected_layers", window);
}

void ui_move_auto_select_hover_outlines_with_multi_selection() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());

  patchy::Layer red(document.allocate_layer_id(), "Selected Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  document.add_layer(std::move(red));

  patchy::Layer blue(document.allocate_layer_id(), "Selected Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  document.add_layer(std::move(blue));

  patchy::Layer target(document.allocate_layer_id(), "Hover Target",
                       solid_pixels(16, 14, patchy::PixelFormat::rgba8(), QColor(40, 180, 90, 255)));
  target.set_bounds(patchy::Rect{80, 50, 16, 14});
  document.add_layer(std::move(target));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Multi Auto Select Hover"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  auto* target_item = require_layer_item(*layer_list, QStringLiteral("Hover Target"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_item);
  blue_item->setSelected(true);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);
  CHECK(!target_item->isSelected());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(QPoint(88, 57)), Qt::NoButton,
             Qt::NoButton);
  QApplication::processEvents();

  const auto image = canvas->grab().toImage();
  const QColor outline_color(95, 170, 255);
  const QRect expected_outline(canvas->widget_position_for_document_point(QPoint(80, 50)),
                               canvas->widget_position_for_document_point(QPoint(96, 64)));
  CHECK(count_pixels_close(image, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) > 20);
  CHECK(layer_list->selectedItems().size() == 2);
  CHECK(red_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(!target_item->isSelected());
  save_widget_artifact("ui_move_auto_select_multi_hover", window);

  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(QPoint(24, 24)), Qt::NoButton,
             Qt::NoButton);
  QApplication::processEvents();
  const auto selected_member_hover = canvas->grab().toImage();
  const QRect selected_member_outline(canvas->widget_position_for_document_point(QPoint(18, 18)),
                                      canvas->widget_position_for_document_point(QPoint(30, 30)));
  CHECK(count_pixels_close(selected_member_hover, selected_member_outline.normalized().adjusted(-2, -2, 2, 2),
                           outline_color, 18) > 12);
}

void ui_move_auto_select_drag_replaces_multi_selection() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());

  patchy::Layer red(document.allocate_layer_id(), "Selected Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  document.add_layer(std::move(red));

  patchy::Layer blue(document.allocate_layer_id(), "Selected Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  document.add_layer(std::move(blue));

  patchy::Layer target(document.allocate_layer_id(), "Auto Target",
                       solid_pixels(16, 14, patchy::PixelFormat::rgba8(), QColor(40, 180, 90, 255)));
  target.set_bounds(patchy::Rect{80, 50, 16, 14});
  document.add_layer(std::move(target));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Multi Auto Select Drag"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_item);
  blue_item->setSelected(true);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(88, 57));
  const auto end = canvas->widget_position_for_document_point(QPoint(108, 67));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(40, 90, 220), 40));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(88, 57)), QColor(40, 180, 90), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(108, 67)), QColor(40, 180, 90), 40));

  red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  auto* target_item = require_layer_item(*layer_list, QStringLiteral("Auto Target"));
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(!red_item->isSelected());
  CHECK(!blue_item->isSelected());
  CHECK(target_item->isSelected());
  CHECK(layer_list->currentItem() == target_item);
  save_widget_artifact("ui_move_auto_select_multi_drag", window);
}

void ui_move_auto_select_selected_member_drag_keeps_multi_selection() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());

  patchy::Layer red(document.allocate_layer_id(), "Selected Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  document.add_layer(std::move(red));

  patchy::Layer blue(document.allocate_layer_id(), "Selected Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  document.add_layer(std::move(blue));

  patchy::Layer target(document.allocate_layer_id(), "Unselected Target",
                       solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 180, 90, 255)));
  target.set_bounds(patchy::Rect{82, 18, 12, 12});
  document.add_layer(std::move(target));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Multi Auto Select Selected Member"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  auto* target_item = require_layer_item(*layer_list, QStringLiteral("Unselected Target"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_item);
  blue_item->setSelected(true);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(24, 24));
  const auto end = canvas->widget_position_for_document_point(QPoint(44, 34));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(!color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(40, 90, 220), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(44, 34)), QColor(220, 40, 40), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(74, 34)), QColor(40, 90, 220), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(88, 24)), QColor(40, 180, 90), 40));

  red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  target_item = require_layer_item(*layer_list, QStringLiteral("Unselected Target"));
  CHECK(layer_list->selectedItems().size() == 2);
  CHECK(red_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(!target_item->isSelected());
  save_widget_artifact("ui_move_auto_select_selected_member_drag", window);
}

void ui_move_auto_select_blank_drag_deselects_multi_selection() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());

  patchy::Layer red(document.allocate_layer_id(), "Selected Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  document.add_layer(std::move(red));

  patchy::Layer blue(document.allocate_layer_id(), "Selected Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  document.add_layer(std::move(blue));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Multi Auto Select Blank"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_item);
  blue_item->setSelected(true);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(100, 70));
  const auto end = canvas->widget_position_for_document_point(QPoint(112, 82));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(40, 90, 220), 40));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(36, 36)), QColor(220, 40, 40), 40));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(66, 36)), QColor(40, 90, 220), 40));

  // A plain rectangle that catches nothing deselects every layer (nothing
  // moved, nothing in history) and clears the active layer with it.
  CHECK(layer_list->selectedItems().isEmpty());
  CHECK(layer_list->currentItem() == nullptr);
  CHECK(!patchy::ui::MainWindowTestAccess::document(window).active_layer_id().has_value());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("0 layers selected"));
}

void ui_move_ctrl_click_selects_only_the_clicked_layer() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());

  patchy::Layer red(document.allocate_layer_id(), "Selected Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  document.add_layer(std::move(red));

  patchy::Layer blue(document.allocate_layer_id(), "Selected Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  document.add_layer(std::move(blue));

  patchy::Layer target(document.allocate_layer_id(), "Toggle Target",
                       solid_pixels(16, 14, patchy::PixelFormat::rgba8(), QColor(40, 180, 90, 255)));
  target.set_bounds(patchy::Rect{80, 50, 16, 14});
  document.add_layer(std::move(target));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Toggle Selection"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_item);
  blue_item->setSelected(true);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);

  // Ctrl+click on an unselected layer selects just that layer (GitHub issue 73,
  // Photoshop's rule) without moving any pixels.
  const auto target_point = canvas->widget_position_for_document_point(QPoint(88, 57));
  send_mouse(*canvas, QEvent::MouseButtonPress, target_point, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  CHECK(layer_list->selectedItems().size() == 2);  // commits on release
  send_mouse(*canvas, QEvent::MouseButtonRelease, target_point, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  QApplication::processEvents();
  red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  auto* target_item = require_layer_item(*layer_list, QStringLiteral("Toggle Target"));
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(!red_item->isSelected());
  CHECK(!blue_item->isSelected());
  CHECK(target_item->isSelected());
  CHECK(layer_list->currentItem() == target_item);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(88, 57)), QColor(40, 180, 90), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));

  // Ctrl+Shift+click toggles: it adds Red, then removes it again, on release.
  const auto red_toggle_point = canvas->widget_position_for_document_point(QPoint(24, 24));
  send_mouse(*canvas, QEvent::MouseButtonPress, red_toggle_point, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, red_toggle_point, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  QApplication::processEvents();
  red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  target_item = require_layer_item(*layer_list, QStringLiteral("Toggle Target"));
  CHECK(layer_list->selectedItems().size() == 2);
  CHECK(red_item->isSelected());
  CHECK(target_item->isSelected());
  CHECK(layer_list->currentItem() == red_item);
  send_mouse(*canvas, QEvent::MouseButtonPress, red_toggle_point, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  CHECK(layer_list->selectedItems().size() == 2);
  send_mouse(*canvas, QEvent::MouseButtonRelease, red_toggle_point, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  QApplication::processEvents();
  red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  target_item = require_layer_item(*layer_list, QStringLiteral("Toggle Target"));
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(!red_item->isSelected());
  CHECK(target_item->isSelected());
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));

  // Ctrl+click that hits no layer deselects every layer (no error message).
  window.statusBar()->clearMessage();
  const auto blank_point = canvas->widget_position_for_document_point(QPoint(120, 90));
  send_mouse(*canvas, QEvent::MouseButtonPress, blank_point, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, blank_point, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().isEmpty());
  CHECK(layer_list->currentItem() == nullptr);
  CHECK(!patchy::ui::MainWindowTestAccess::document(window).active_layer_id().has_value());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("0 layers selected"));

  // Ctrl+click on the only selected layer keeps it selected.
  layer_list->clearSelection();
  auto* red_row = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  layer_list->setCurrentItem(red_row);
  red_row->setSelected(true);
  QApplication::processEvents();
  const auto red_point = canvas->widget_position_for_document_point(QPoint(24, 24));
  send_mouse(*canvas, QEvent::MouseButtonPress, red_point, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, red_point, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  QApplication::processEvents();
  red_row = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(red_row->isSelected());

  // The gesture is explicit: with Auto-Select off, Ctrl+click still selects
  // the clicked layer in place of the current selection.
  canvas->set_auto_select_layer(false);
  const auto blue_point = canvas->widget_position_for_document_point(QPoint(54, 24));
  send_mouse(*canvas, QEvent::MouseButtonPress, blue_point, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, blue_point, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  QApplication::processEvents();
  red_row = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_row = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(!red_row->isSelected());
  CHECK(blue_row->isSelected());
  CHECK(layer_list->currentItem() == blue_row);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(40, 90, 220), 40));
  save_widget_artifact("ui_move_ctrl_click_selects_only_clicked", window);
}

// GitHub issue 69: Alt-drag with the Move tool leaves the original in place and
// drags a copy of the layer (a "Duplicate layer" step, then the move). A bare
// Alt+click, below the drag threshold, copies nothing.
void ui_move_alt_drag_duplicates_layer() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(140, 100, patchy::PixelFormat::rgba8(), QColor(245, 245, 245, 255)));
  patchy::Layer red(document.allocate_layer_id(), "Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  const auto red_id = red.id();
  document.add_layer(std::move(red));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Alt Drag Duplicate"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->count() == 2);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);
  auto& live = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_count = [&] { return patchy::layer_tree_count(std::as_const(live).layers()); };
  CHECK(layer_count() == 2);

  // Alt+click without a drag: nothing is duplicated and no undo step is recorded.
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto start = canvas->widget_position_for_document_point(QPoint(24, 24));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(layer_count() == 2);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before);

  // Alt-drag: the copy moves, the original stays.
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  CHECK(layer_count() == 2);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(15, 10), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(layer_count() == 3);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(30, 20), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(30, 20), Qt::LeftButton, Qt::NoButton,
             Qt::AltModifier);
  QApplication::processEvents();
  process_events_for(100);
  CHECK(layer_count() == 3);
  const auto* original = std::as_const(live).find_layer(red_id);
  CHECK(original != nullptr);
  if (original != nullptr) {
    CHECK(original->bounds().x == 18);
    CHECK(original->bounds().y == 18);
  }
  const auto active_id = live.active_layer_id();
  CHECK(active_id.has_value() && *active_id != red_id);
  const auto* copy = active_id.has_value() ? std::as_const(live).find_layer(*active_id) : nullptr;
  CHECK(copy != nullptr);
  if (copy != nullptr) {
    CHECK(copy->bounds().x == 48);
    CHECK(copy->bounds().y == 38);
    CHECK(copy->bounds().width == 12);
  }
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 44)), QColor(220, 40, 40), 40));
  CHECK(layer_list->count() == 3);
  CHECK(layer_list->selectedItems().size() == 1);

  // One undo step (GitHub issue 865 follow-up): the duplicate and the move are a single
  // History entry, so one undo brings back the single Red where it was, and redo puts the
  // copy back at the drop.
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1U);
  auto* undo_action = require_action_by_text(window, QStringLiteral("Undo"));
  auto* redo_action = require_action_by_text(window, QStringLiteral("Redo"));
  CHECK(undo_action != nullptr && redo_action != nullptr);
  if (undo_action == nullptr || redo_action == nullptr) {
    return;
  }
  undo_action->trigger();
  QApplication::processEvents();
  CHECK(layer_count() == 2);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before);
  const auto* restored = std::as_const(live).find_layer(red_id);
  CHECK(restored != nullptr && restored->bounds().x == 18 && restored->bounds().y == 18);
  redo_action->trigger();
  QApplication::processEvents();
  CHECK(layer_count() == 3);
  const auto redone_id = live.active_layer_id();
  const auto* redone = redone_id.has_value() ? std::as_const(live).find_layer(*redone_id) : nullptr;
  CHECK(redone != nullptr && *redone_id != red_id && redone->bounds().x == 48 && redone->bounds().y == 38);
  const auto* original_after_redo = std::as_const(live).find_layer(red_id);
  CHECK(original_after_redo != nullptr && original_after_redo->bounds().x == 18);

  // A plain move after it is its own step: the run ended with the copy drag's release.
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(5, 0), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(10, 0), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(10, 0), Qt::LeftButton, Qt::NoButton,
             Qt::NoModifier);
  QApplication::processEvents();
  process_events_for(100);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 2U);
}

// GitHub issue 73: the Move tool's Auto-Select checkbox is remembered across
// runs (`tools/moveAutoSelect`), like Show Transform Controls.
void ui_move_auto_select_persists_across_windows() {
  SettingsValueRestorer saved(QStringLiteral("tools/moveAutoSelect"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/moveAutoSelect"), false);
    settings.sync();
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto* check = window.findChild<QCheckBox*>(QStringLiteral("moveAutoSelectCheck"));
    CHECK(check != nullptr);
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    CHECK(!canvas->auto_select_layer());
    CHECK(check != nullptr && !check->isChecked());
    if (check != nullptr) {
      check->setChecked(true);
    }
    QApplication::processEvents();
    CHECK(canvas->auto_select_layer());
    // The debounced save flushes on close, like a real quit.
    window.close();
    QApplication::processEvents();
  }
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/moveAutoSelect")).toBool());
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->auto_select_layer());
  auto* check = window.findChild<QCheckBox*>(QStringLiteral("moveAutoSelectCheck"));
  CHECK(check != nullptr && check->isChecked());
}

// The Move tool's Transform Controls checkbox is one setting
// (`tools/showTransformControls`), written by the checkbox itself: a click made with
// the start panel up survives the first New Document, and a restart keeps it.
void ui_move_transform_controls_persist_across_windows() {
  SettingsValueRestorer saved(QStringLiteral("tools/showTransformControls"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/showTransformControls"), true);
    settings.sync();
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    auto* check = window.findChild<QCheckBox*>(QStringLiteral("moveShowTransformControlsCheck"));
    CHECK(check != nullptr && check->isChecked());
    CHECK(canvas->show_transform_controls());
    if (check != nullptr) {
      check->setChecked(false);
    }
    QApplication::processEvents();
    CHECK(!canvas->show_transform_controls());
    window.close();
    QApplication::processEvents();
  }
  {
    auto settings = patchy::ui::app_settings();
    CHECK(!settings.value(QStringLiteral("tools/showTransformControls"), true).toBool());
  }
  // A canvas flag set directly (tests, the stress harness) is not the user's
  // choice and never reaches the setting.
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto* check = window.findChild<QCheckBox*>(QStringLiteral("moveShowTransformControlsCheck"));
    CHECK(check != nullptr && !check->isChecked());
    CHECK(!canvas->show_transform_controls());
    canvas->set_show_transform_controls(true);
    window.close();
    QApplication::processEvents();
  }
  auto settings = patchy::ui::app_settings();
  CHECK(!settings.value(QStringLiteral("tools/showTransformControls"), true).toBool());
}

// Seth's case (follow-up to GitHub issue 351): the box checked with no document
// open stays checked through New Document, and the new canvas shows the controls;
// with documents open the checkbox applies to every one, so a tab switch keeps it.
void ui_move_transform_controls_survive_new_document() {
  SettingsValueRestorer saved(QStringLiteral("tools/showTransformControls"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/showTransformControls"), false);
    settings.sync();
  }
  {
    patchy::ui::MainWindow window;
    show_window_empty(window);
    auto* check = window.findChild<QCheckBox*>(QStringLiteral("moveShowTransformControlsCheck"));
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
    CHECK(check != nullptr && tabs != nullptr);
    if (check == nullptr || tabs == nullptr) {
      return;
    }
    CHECK(tabs->count() == 0);
    // The start panel shows the stored state before any canvas exists.
    CHECK(!check->isChecked());
    check->setChecked(true);
    QApplication::processEvents();

    accept_new_document_dialog(200, 150);
    require_action(window, "fileNewAction")->trigger();
    QApplication::processEvents();
    CHECK(tabs->count() == 1);
    auto* first = require_canvas(window);
    CHECK(check->isChecked());
    CHECK(first->show_transform_controls());

    // With a document open: unchecked, then a second New Document.
    check->setChecked(false);
    QApplication::processEvents();
    CHECK(!first->show_transform_controls());
    accept_new_document_dialog(200, 150);
    require_action(window, "fileNewAction")->trigger();
    QApplication::processEvents();
    CHECK(tabs->count() == 2);
    auto* second = require_canvas(window);
    CHECK(second != first);
    CHECK(!check->isChecked());
    CHECK(!second->show_transform_controls());

    // Checked on the second document: the first follows, so switching back keeps it.
    check->setChecked(true);
    QApplication::processEvents();
    tabs->setCurrentIndex(0);
    QApplication::processEvents();
    CHECK(require_canvas(window) == first);
    CHECK(check->isChecked());
    CHECK(first->show_transform_controls());
    window.close();
    QApplication::processEvents();
  }
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("tools/showTransformControls"), false).toBool());
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* check = window.findChild<QCheckBox*>(QStringLiteral("moveShowTransformControlsCheck"));
  CHECK(check != nullptr && check->isChecked());
}

void ui_move_ctrl_drag_selects_rectangle_without_moving() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());

  patchy::Layer red(document.allocate_layer_id(), "Selected Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  document.add_layer(std::move(red));

  patchy::Layer blue(document.allocate_layer_id(), "Selected Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  document.add_layer(std::move(blue));

  patchy::Layer target(document.allocate_layer_id(), "Drag Target",
                       solid_pixels(16, 14, patchy::PixelFormat::rgba8(), QColor(40, 180, 90, 255)));
  target.set_bounds(patchy::Rect{80, 50, 16, 14});
  document.add_layer(std::move(target));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Toggle Drag"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(blue_item);
  blue_item->setSelected(true);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);

  // Ctrl-drag replaces the selection with the intersecting target; no layer moves.
  const auto start = canvas->widget_position_for_document_point(QPoint(88, 57));
  const auto end = canvas->widget_position_for_document_point(QPoint(108, 67));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(220, 40, 40), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(40, 90, 220), 40));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(88, 57)), QColor(40, 180, 90), 40));
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(108, 67)), QColor(40, 180, 90), 40));

  red_item = require_layer_item(*layer_list, QStringLiteral("Selected Red"));
  blue_item = require_layer_item(*layer_list, QStringLiteral("Selected Blue"));
  auto* target_item = require_layer_item(*layer_list, QStringLiteral("Drag Target"));
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(!red_item->isSelected());
  CHECK(!blue_item->isSelected());
  CHECK(target_item->isSelected());
  CHECK(layer_list->currentItem() == target_item);
  save_widget_artifact("ui_move_ctrl_rectangle", window);
}

void ui_move_ctrl_click_selects_layer_inside_collapsed_folder() {
  patchy::Document document(96, 72, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(96, 72, patchy::PixelFormat::rgba8(), QColor(245, 245, 245, 255)));
  patchy::Layer group(document.allocate_layer_id(), "Collapsed Folder", patchy::LayerKind::Group);
  group.metadata()[patchy::kLayerMetadataGroupExpanded] = "false";
  auto child = patchy::Layer(document.allocate_layer_id(), "Hidden Child",
                             solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 80, 220, 255)));
  child.set_bounds(patchy::Rect{12, 12, 12, 12});
  group.add_child(std::move(child));
  document.add_layer(std::move(group));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Toggle Collapsed"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Hidden Child")) == nullptr);
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(background_item);
  background_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  const auto click = canvas->widget_position_for_document_point(QPoint(16, 16));
  send_mouse(*canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
  QApplication::processEvents();
  QApplication::processEvents();

  // Ctrl+click selects just the clicked layer (GitHub issue 73), so the
  // Background drops out; the collapsed folder expands to show the child's row.
  background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  auto* child_item = require_layer_item(*layer_list, QStringLiteral("Hidden Child"));
  CHECK(!background_item->isSelected());
  CHECK(child_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(layer_list->currentItem() == child_item);
}

struct MoveSelectionScene {
  patchy::Document document{160, 120, patchy::PixelFormat::rgba8()};
  patchy::ui::CanvasWidget canvas;
  patchy::LayerId red{}, blue{}, green{};
  std::vector<patchy::LayerId> selected;
  int content_edits{0};
  int selection_edits{0};

  MoveSelectionScene() {
    auto& background = document.add_pixel_layer("Background",
        solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    patchy::set_layer_locks_position(background, true);
    red = add("Red", QRect(20, 20, 18, 18), QColor(220, 40, 40));
    blue = add("Blue", QRect(65, 20, 18, 18), QColor(40, 90, 220));
    green = add("Green", QRect(110, 70, 18, 18), QColor(40, 180, 90));
    canvas.resize(560, 420);
    canvas.set_document(&document);
    canvas.set_zoom(2.0);
    canvas.set_tool(patchy::ui::CanvasTool::Move);
    canvas.set_auto_select_layer(true);
    canvas.set_show_transform_controls(false);
    canvas.set_snap_enabled(false);
    canvas.set_rulers_visible(false);
    canvas.set_layer_selection_requested_callback([this](std::vector<patchy::LayerId> ids, patchy::LayerId active) {
      select(std::move(ids), active);
    });
    canvas.set_before_edit_callback([this](QString) { ++content_edits; });
    canvas.set_selection_history_callback(
        [this](QString, patchy::ui::CanvasWidget::SelectionSnapshot, bool) { ++selection_edits; });
    select({green}, green);
    canvas.show();
    QApplication::processEvents();
  }

  patchy::LayerId add(const char* name, QRect bounds, QColor color) {
    patchy::Layer layer(document.allocate_layer_id(), name,
        solid_pixels(bounds.width(), bounds.height(), patchy::PixelFormat::rgba8(), color));
    const auto id = layer.id();
    layer.set_bounds({bounds.x(), bounds.y(), bounds.width(), bounds.height()});
    document.add_layer(std::move(layer));
    return id;
  }

  void select(std::vector<patchy::LayerId> ids, patchy::LayerId active) {
    selected = std::move(ids);
    if (selected.empty()) {
      document.clear_active_layer();  // the host's deselect-all contract
    } else {
      document.set_active_layer(active);
    }
    canvas.set_selected_layer_ids(selected);
  }

  void expect(std::vector<patchy::LayerId> ids) const {
    auto actual = selected;
    std::sort(ids.begin(), ids.end());
    std::sort(actual.begin(), actual.end());
    CHECK(actual == ids);
  }

  QPoint point(QPoint document_point) const {
    return canvas.widget_position_for_document_point(document_point);
  }

  void click(QPoint document_point, Qt::KeyboardModifiers modifiers) {
    const auto pos = point(document_point);
    send_mouse(canvas, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(canvas, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton, modifiers);
  }

  void box(QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    drag(canvas, point(from), point(to), modifiers);
  }
};

void ui_move_plain_click_selects_only_hit_layer_and_reports_count() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());
  const std::array<QPoint, 3> positions{QPoint(18, 18), QPoint(48, 18), QPoint(80, 50)};
  const std::array<const char*, 3> names{"Red", "Blue", "Green"};
  std::vector<patchy::LayerId> ids;
  for (std::size_t i = 0; i < positions.size(); ++i) {
    patchy::Layer layer(document.allocate_layer_id(), names[i],
        solid_pixels(16, 14, patchy::PixelFormat::rgba8(), QColor(40 + static_cast<int>(i) * 70, 80, 180)));
    layer.set_bounds({positions[i].x(), positions[i].y(), 16, 14});
    ids.push_back(layer.id());
    document.add_layer(std::move(layer));
  }
  document.set_active_layer(ids.back());
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Move Selection Count"));
  auto* canvas = require_canvas(window);
  auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* history = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(list != nullptr && history != nullptr);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  const auto history_count = history->count();
  const auto click = [&](std::size_t index, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const auto point = canvas->widget_position_for_document_point(positions[index] + QPoint(6, 6));
    send_mouse(*canvas, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*canvas, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, modifiers);
  };
  const auto expect_single = [&](const QString& name) {
    CHECK(list->selectedItems().size() == 1);
    CHECK(require_layer_item(*list, name)->isSelected());
    CHECK(list->currentItem() == require_layer_item(*list, name));
    CHECK(window.statusBar()->currentMessage() == QStringLiteral("1 layer selected"));
  };
  // Ctrl+Shift and Shift add to the selection (a bare Ctrl+click replaces it,
  // GitHub issue 73).
  click(0, Qt::ControlModifier | Qt::ShiftModifier);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("2 layers selected"));
  click(1, Qt::ShiftModifier);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("3 layers selected"));

  // Even clicking the active member collapses the set, but only on release.
  const auto blue_point = canvas->widget_position_for_document_point(positions[1] + QPoint(6, 6));
  send_mouse(*canvas, QEvent::MouseButtonPress, blue_point, Qt::LeftButton, Qt::LeftButton);
  CHECK(list->selectedItems().size() == 3);
  send_mouse(*canvas, QEvent::MouseButtonRelease, blue_point + QPoint(1, 0), Qt::LeftButton, Qt::NoButton);
  expect_single(QStringLiteral("Blue"));

  click(0, Qt::ShiftModifier);
  click(2); // A new, unselected target also replaces the selection.
  expect_single(QStringLiteral("Green"));
  click(0, Qt::ControlModifier | Qt::ShiftModifier);
  click(1, Qt::ShiftModifier);
  click(0); // A selected member that was not active also replaces the set.
  expect_single(QStringLiteral("Red"));

  // Panel changes with the same active layer update the count too.
  require_layer_item(*list, QStringLiteral("Blue"))->setSelected(true);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("2 layers selected"));
  save_widget_artifact("ui_move_selection_count", window);
  require_layer_item(*list, QStringLiteral("Blue"))->setSelected(false);
  expect_single(QStringLiteral("Red"));
  CHECK(history->count() == history_count);
  const auto& final_document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  for (std::size_t i = 0; i < ids.size(); ++i) {
    CHECK(final_document.find_layer(ids[i])->bounds().x == positions[i].x());
    CHECK(final_document.find_layer(ids[i])->bounds().y == positions[i].y());
  }
}

void ui_move_plain_click_folder_child_collapses_but_drag_keeps_folder() {
  MoveSelectionScene scene;
  patchy::Layer group(scene.document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
  const auto group_id = group.id();
  std::vector<patchy::LayerId> children;
  for (int i = 0; i < 2; ++i) {
    patchy::Layer child(scene.document.allocate_layer_id(), "Child",
        solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(Qt::black)));
    children.push_back(child.id());
    child.set_bounds({90 + i * 20, 5, 10, 10});
    group.add_child(std::move(child));
  }
  scene.document.add_layer(std::move(group));
  scene.select({group_id}, group_id);
  scene.box(QPoint(94, 9), QPoint(114, 19));
  scene.expect({group_id});
  CHECK(scene.document.find_layer(children[0])->bounds().x == 110);
  CHECK(scene.document.find_layer(children[1])->bounds().x == 130);
  scene.click(QPoint(114, 19), Qt::NoModifier);
  scene.expect({children[0]});
}

void ui_move_modifier_clicks_defer_toggles_and_shift_drag_keeps_selection() {
  for (const auto modifiers : {Qt::KeyboardModifiers(Qt::ShiftModifier),
                               Qt::KeyboardModifiers(Qt::ControlModifier),
                               Qt::KeyboardModifiers(Qt::ControlModifier | Qt::ShiftModifier)}) {
    // Shift (with or without Ctrl) toggles; a bare Ctrl+click selects only the
    // clicked layer (GitHub issue 73). Both commit on release.
    const bool replaces = modifiers == Qt::KeyboardModifiers(Qt::ControlModifier);
    MoveSelectionScene scene;
    scene.canvas.set_auto_select_layer(false);
    const auto start = scene.point(QPoint(25, 25));
    const auto jitter = start + QPoint(1, 0);
    send_mouse(scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, modifiers);
    scene.expect({scene.green});
    CHECK(scene.canvas.pointer_gesture_active());
    send_mouse(scene.canvas, QEvent::MouseMove, jitter, Qt::NoButton, Qt::LeftButton, modifiers);
    scene.expect({scene.green});
    send_mouse(scene.canvas, QEvent::MouseButtonRelease, jitter, Qt::LeftButton, Qt::NoButton, modifiers);
    if (replaces) {
      scene.expect({scene.red});
    } else {
      scene.expect({scene.red, scene.green});
    }
    CHECK(!scene.canvas.pointer_gesture_active());
    scene.click(QPoint(25, 25), modifiers);
    if (replaces) {
      scene.expect({scene.red});
    } else {
      scene.expect({scene.green});
    }
    scene.click(QPoint(115, 75), modifiers);
    scene.expect({scene.green});
    CHECK(scene.content_edits == 0);
    CHECK(scene.selection_edits == 0);
  }

  MoveSelectionScene scene;
  scene.select({scene.red, scene.blue}, scene.blue);
  scene.box(QPoint(25, 25), QPoint(45, 32), Qt::ShiftModifier);
  scene.expect({scene.red, scene.blue});
  CHECK(scene.document.find_layer(scene.red)->bounds().x == 40);
  CHECK(scene.document.find_layer(scene.blue)->bounds().x == 85);
  CHECK(scene.document.find_layer(scene.red)->bounds().y == 20);
  scene.box(QPoint(115, 75), QPoint(125, 80), Qt::ShiftModifier);
  scene.expect({scene.red, scene.blue, scene.green});
  CHECK(scene.document.find_layer(scene.green)->bounds().x == 120);
  CHECK(scene.document.find_layer(scene.green)->bounds().y == 70);

  MoveSelectionScene latched;
  const auto start = latched.point(QPoint(115, 75));
  const auto end = latched.point(QPoint(130, 85));
  send_mouse(latched.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(latched.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
  send_mouse(latched.canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
  CHECK(latched.document.find_layer(latched.green)->bounds().x == 125);
  CHECK(latched.document.find_layer(latched.green)->bounds().y == 80);
}

void ui_move_rectangle_matches_overlap_and_latches_modifiers() {
  MoveSelectionScene scene;
  // Drag over a locked Background from the pasteboard, at a zoomed and panned view.
  scene.canvas.set_zoom(1.5);
  const auto pan_start = scene.point(QPoint(80, 60));
  send_mouse(scene.canvas, QEvent::MouseButtonPress, pan_start, Qt::MiddleButton, Qt::MiddleButton);
  send_mouse(scene.canvas, QEvent::MouseMove, pan_start + QPoint(27, 19), Qt::NoButton, Qt::MiddleButton);
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, pan_start + QPoint(27, 19), Qt::MiddleButton, Qt::NoButton);
  scene.box(QPoint(-12, -10), QPoint(70, 30));
  scene.expect({scene.red, scene.blue});
  CHECK(scene.document.active_layer_id() == scene.blue);
  scene.select({scene.green}, scene.green);
  // Shift and Ctrl are press-time intent; releasing both mid-box cannot change it.
  const auto start = scene.point(QPoint(75, 30));
  const auto end = scene.point(QPoint(25, 25));
  send_mouse(scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  send_mouse(scene.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  scene.expect({scene.green});
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  scene.expect({scene.red, scene.blue, scene.green});
  CHECK(scene.document.active_layer_id() == scene.green);
  // A rectangle may include just a sliver of a layer.
  scene.box(QPoint(38, 18), QPoint(36, 25));
  scene.expect({scene.red});
  // An in-document rectangle that catches nothing deselects every layer; a
  // rectangle entirely on the pasteboard (clipped away) keeps the selection.
  scene.box(QPoint(2, 95), QPoint(10, 110));
  scene.expect({});
  CHECK(!scene.document.active_layer_id().has_value());
  scene.select({scene.red}, scene.red);
  scene.box(QPoint(-20, -20), QPoint(-5, 80), Qt::ControlModifier);
  scene.expect({scene.red});
  scene.canvas.set_auto_select_layer(false);
  scene.box(QPoint(70, 25), QPoint(120, 80), Qt::ControlModifier);
  scene.expect({scene.blue, scene.green});
  CHECK(scene.document.find_layer(scene.red)->bounds().x == 20);
  CHECK(scene.document.find_layer(scene.blue)->bounds().x == 65);
  CHECK(scene.content_edits == 0);
  CHECK(scene.selection_edits == 0);
}

void ui_move_rectangle_uses_content_bounds_and_inherited_eligibility() {
  MoveSelectionScene scene;
  auto padding_pixels = solid_pixels(100, 100, patchy::PixelFormat::rgba8(), QColor(Qt::transparent));
  fill_pixel_rect(padding_pixels, QRect(42, 45, 5, 5), QColor(Qt::black));
  patchy::Layer padded(scene.document.allocate_layer_id(), "Padded", std::move(padding_pixels));
  const auto padded_id = padded.id();
  scene.document.add_layer(std::move(padded));
  auto text_pixels = solid_pixels(25, 15, patchy::PixelFormat::rgba8(), QColor(Qt::transparent));
  fill_pixel_rect(text_pixels, QRect(0, 0, 2, 2), QColor(Qt::black));
  patchy::Layer text(scene.document.allocate_layer_id(), "Text", std::move(text_pixels));
  const auto text_id = text.id();
  text.set_bounds({90, 45, 25, 15});
  text.metadata()[patchy::kLayerMetadataText] = "Wide";
  scene.document.add_layer(std::move(text));
  const auto hidden = scene.add("Hidden", QRect(5, 5, 100, 80), QColor(Qt::black));
  scene.document.find_layer(hidden)->set_visible(false);
  const auto transparent = scene.add("Invisible", QRect(5, 5, 100, 80), QColor(Qt::black));
  scene.document.find_layer(transparent)->set_opacity(0.0F);
  const auto locked = scene.add("Locked", QRect(5, 5, 100, 80), QColor(Qt::black));
  patchy::set_layer_locks_position(*scene.document.find_layer(locked), true);
  scene.add("Empty", QRect(5, 5, 100, 80), QColor(Qt::transparent));
  // Opaque overlap selects both leaves even when only the upper one can be clicked.
  const auto covered = scene.add("Covered", QRect(20, 20, 18, 18), QColor(Qt::black));
  for (int restriction = 0; restriction < 3; ++restriction) {
    patchy::Layer group(scene.document.allocate_layer_id(), "Restricted", patchy::LayerKind::Group);
    patchy::Layer child(scene.document.allocate_layer_id(), "Child",
                       solid_pixels(100, 100, patchy::PixelFormat::rgba8(), QColor(Qt::black)));
    group.add_child(std::move(child));
    if (restriction == 0) { group.set_visible(false); }
    if (restriction == 1) { group.set_opacity(0.0F); }
    if (restriction == 2) { patchy::set_layer_locks_position(group, true); }
    scene.document.add_layer(std::move(group));
  }
  scene.canvas.force_refresh();
  const auto revision = std::as_const(scene.document).find_layer(padded_id)->pixel_revision();
  scene.box(QPoint(5, 5), QPoint(80, 40), Qt::ControlModifier);
  scene.expect({scene.red, scene.blue, covered});
  scene.box(QPoint(40, 44), QPoint(44, 48), Qt::ControlModifier);
  scene.expect({padded_id});
  scene.box(QPoint(105, 48), QPoint(113, 58), Qt::ControlModifier);
  scene.expect({text_id});
  CHECK(std::as_const(scene.document).find_layer(padded_id)->pixel_revision() == revision);
  CHECK(scene.content_edits == 0);
}

void ui_move_rectangle_cancellation_preserves_pixels_selection_and_history() {
  for (int cancel = 0; cancel < 6; ++cancel) {
    MoveSelectionScene scene;
    scene.canvas.set_tool(patchy::ui::CanvasTool::Marquee);
    scene.box(QPoint(90, 95), QPoint(130, 110));
    const auto pixel_selection = scene.canvas.selected_document_rect();
    scene.canvas.set_tool(patchy::ui::CanvasTool::Move);
    scene.selection_edits = 0;
    const auto start = scene.point(QPoint(10, 10));
    const auto end = scene.point(QPoint(80, 40));
    send_mouse(scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(scene.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    CHECK(scene.canvas.pointer_gesture_active());
    scene.expect({scene.green});
    if (cancel == 0) { send_key(scene.canvas, Qt::Key_Escape); }
    if (cancel == 1) {
      QFocusEvent event(QEvent::FocusOut);
      QApplication::sendEvent(&scene.canvas, &event);
    }
    if (cancel == 2) { scene.canvas.set_tool(patchy::ui::CanvasTool::Brush); }
    if (cancel == 3) { scene.canvas.set_edit_locked(true); }
    if (cancel == 4) { scene.canvas.set_document(nullptr); }
    if (cancel == 5) {
      send_mouse(scene.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::NoButton);
    }
    CHECK(!scene.canvas.pointer_gesture_active());
    send_mouse(scene.canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    scene.expect({scene.green});
    if (cancel != 4) { CHECK(scene.canvas.selected_document_rect() == pixel_selection); }
    CHECK(scene.document.find_layer(scene.red)->bounds().x == 20);
    CHECK(scene.content_edits == 0);
    CHECK(scene.selection_edits == 0);
  }
  MoveSelectionScene scene;
  scene.canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  scene.box(QPoint(90, 95), QPoint(130, 110));
  const auto selection = scene.canvas.selected_document_rect();
  scene.canvas.set_tool(patchy::ui::CanvasTool::Move);
  scene.selection_edits = 0;
  scene.box(QPoint(10, 10), QPoint(80, 40));
  scene.expect({scene.red, scene.blue});
  CHECK(scene.canvas.selected_document_rect() == selection);
  CHECK(scene.content_edits == 0);
  CHECK(scene.selection_edits == 0);
}

// The Ctrl rectangle draws in the scheme's layer-selection colors, and Ctrl beside the
// passive transform box (clear of its handles) still starts one. Ctrl on a corner or side
// distorts instead (GitHub issue 351; free_transform_distort_tests.cpp).
void ui_move_rectangle_theme_and_ctrl_beside_passive_box() {
  const auto saved_scheme = patchy::ui::active_color_scheme();
  const auto restore = qScopeGuard([saved_scheme] { patchy::ui::set_active_color_scheme(saved_scheme); });
  for (const auto scheme : {patchy::ui::ColorScheme::Dark, patchy::ui::ColorScheme::Light}) {
    patchy::ui::set_active_color_scheme(scheme);
    MoveSelectionScene scene;
    scene.canvas.set_show_transform_controls(true);
    scene.select({scene.red}, scene.red);
    const auto start = scene.point(QPoint(12, 12)); // Up-left of the box's corner handle.
    const auto end = scene.point(QPoint(90, 55));
    send_mouse(scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
    send_mouse(scene.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
    const auto preview = scene.canvas.grab().toImage();
    const QRect edge(QPoint(start.x() + 30, start.y() - 2), QSize(60, 5));
    CHECK(count_pixels_close(preview, edge, patchy::ui::theme().canvas_layer_selection_border, 12) > 30);
    const auto artifact = scheme == patchy::ui::ColorScheme::Dark ? "ui_move_rectangle_dark" : "ui_move_rectangle_light";
    save_widget_artifact(artifact, scene.canvas);
    send_mouse(scene.canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
    scene.expect({scene.red, scene.blue});
    CHECK(scene.document.find_layer(scene.red)->bounds().width == 18);
    CHECK(scene.content_edits == 0);
  }
}

void ui_move_pending_click_cancel_and_empty_document_are_safe() {
  MoveSelectionScene scene;
  const auto pos = scene.point(QPoint(25, 25));
  send_mouse(scene.canvas, QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
  send_key(scene.canvas, Qt::Key_Escape);
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  scene.expect({scene.green});
  CHECK(!scene.canvas.pointer_gesture_active());
  scene.canvas.set_document(nullptr);
  scene.click(QPoint(25, 25), Qt::ControlModifier);
  CHECK(!scene.canvas.pointer_gesture_active());
}

void ui_move_escape_deselects_layers_without_gesture() {
  MoveSelectionScene scene;
  scene.select({scene.red, scene.green}, scene.green);
  send_key(scene.canvas, Qt::Key_Escape);
  scene.expect({});
  CHECK(!scene.document.active_layer_id().has_value());
  CHECK(!scene.canvas.pointer_gesture_active());
  // With nothing selected a second Escape is harmless.
  send_key(scene.canvas, Qt::Key_Escape);
  scene.expect({});

  // A live selection rectangle: Escape only cancels the gesture.
  scene.select({scene.green}, scene.green);
  const auto start = scene.point(QPoint(10, 10));
  const auto end = scene.point(QPoint(80, 40));
  send_mouse(scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(scene.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  CHECK(scene.canvas.pointer_gesture_active());
  send_key(scene.canvas, Qt::Key_Escape);
  CHECK(!scene.canvas.pointer_gesture_active());
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  scene.expect({scene.green});
  CHECK(scene.document.active_layer_id() == scene.green);

  CHECK(scene.selection_edits == 0);

  // A live marquee drag (no Escape branch of its own) keeps the selection.
  scene.canvas.set_tool(patchy::ui::CanvasTool::Marquee);
  send_mouse(scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(scene.canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  CHECK(scene.canvas.pointer_gesture_active());
  send_key(scene.canvas, Qt::Key_Escape);
  scene.expect({scene.green});
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  scene.expect({scene.green});
  scene.canvas.set_tool(patchy::ui::CanvasTool::Move);

  // Free Transform: the first Escape cancels the transform and keeps the
  // selection; the next one, with nothing left to cancel, deselects.
  scene.select({scene.red}, scene.red);
  CHECK(scene.canvas.begin_free_transform());
  CHECK(scene.canvas.free_transform_active());
  send_key(scene.canvas, Qt::Key_Escape);
  CHECK(!scene.canvas.free_transform_active());
  scene.expect({scene.red});
  CHECK(scene.document.active_layer_id() == scene.red);
  send_key(scene.canvas, Qt::Key_Escape);
  scene.expect({});

  // Only a bare Escape deselects.
  scene.select({scene.green}, scene.green);
  send_key(scene.canvas, Qt::Key_Escape, Qt::ShiftModifier);
  scene.expect({scene.green});
  CHECK(scene.document.find_layer(scene.red)->bounds().x == 20);
}

void ui_move_empty_click_and_rectangle_deselect_layers() {
  MoveSelectionScene scene;
  // A plain click on empty space (the position-locked Background counts).
  scene.click(QPoint(60, 60), Qt::NoModifier);
  scene.expect({});
  CHECK(!scene.document.active_layer_id().has_value());
  // A click on the pasteboard outside the document.
  scene.select({scene.red, scene.blue}, scene.blue);
  scene.click(QPoint(-30, -30), Qt::NoModifier);
  scene.expect({});
  // Ctrl (temporary Auto-Select) on empty space deselects too.
  scene.select({scene.green}, scene.green);
  scene.click(QPoint(60, 60), Qt::ControlModifier);
  scene.expect({});
  // An in-document rectangle that catches nothing deselects; one drawn
  // entirely on the pasteboard keeps the selection (it may enclose off-canvas
  // artwork the document-clipped matcher cannot see).
  scene.select({scene.green}, scene.green);
  scene.box(QPoint(45, 45), QPoint(60, 60));
  scene.expect({});
  scene.select({scene.green}, scene.green);
  scene.box(QPoint(-40, -40), QPoint(-10, -10));
  scene.expect({scene.green});
  // Shift (additive) empty clicks and rectangles keep the selection.
  scene.select({scene.green}, scene.green);
  scene.click(QPoint(60, 60), Qt::ShiftModifier);
  scene.expect({scene.green});
  scene.box(QPoint(45, 45), QPoint(60, 60), Qt::ShiftModifier);
  scene.expect({scene.green});
  scene.box(QPoint(-40, -40), QPoint(-10, -10), Qt::ShiftModifier);
  scene.expect({scene.green});
  CHECK(scene.document.active_layer_id() == scene.green);
  // With Auto-Select off a blank click is a zero-length move of the selected
  // layers, never a deselect.
  scene.canvas.set_auto_select_layer(false);
  scene.click(QPoint(60, 60), Qt::NoModifier);
  scene.expect({scene.green});
  scene.click(QPoint(-30, -30), Qt::NoModifier);
  scene.expect({scene.green});
  // A blank click with nothing selected is harmless.
  scene.canvas.set_auto_select_layer(true);
  scene.select({}, patchy::LayerId{});
  scene.click(QPoint(60, 60), Qt::NoModifier);
  scene.expect({});
  CHECK(!scene.canvas.pointer_gesture_active());
  CHECK(scene.document.find_layer(scene.red)->bounds().x == 20);
  CHECK(scene.document.find_layer(scene.green)->bounds().x == 110);
  CHECK(scene.content_edits == 0);
  CHECK(scene.selection_edits == 0);
}

void ui_layer_panel_blank_click_deselects_and_hides_transform_box() {
  // Clicking the Layers panel below the last row deselects every layer; the Move
  // tool's transform box must go with the selection instead of staying on the
  // layer that used to be active (Seth, October 2026).
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer red(document.allocate_layer_id(), "Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  const auto red_id = red.id();
  document.add_layer(std::move(red));
  document.set_active_layer(red_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Blank click"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  CHECK(doc.active_layer_id() == red_id);
  // The box is observed through its handles: hovering its bottom-right corner
  // shows a resize cursor only while the box is up (on a 12 px box at 100% the
  // edge and corner handles overlap, so any resize shape counts).
  const auto corner = canvas->widget_position_for_document_point(QPoint(30, 30));
  const auto box_shown = [&] {
    send_mouse(*canvas, QEvent::MouseMove, corner, Qt::NoButton, Qt::NoButton);
    QApplication::processEvents();
    // (Not SizeAll: that is the Move tool's cursor over pickable artwork,
    // box or no box.)
    const auto shape = canvas->cursor().shape();
    return shape == Qt::SizeFDiagCursor || shape == Qt::SizeBDiagCursor || shape == Qt::SizeVerCursor ||
           shape == Qt::SizeHorCursor;
  };
  CHECK(box_shown());

  // A press on the viewport below the rows: Qt empties the selection and keeps
  // the current row.
  auto* viewport = layer_list->viewport();
  const auto last_row = layer_list->visualItemRect(layer_list->item(layer_list->count() - 1));
  const QPoint blank(viewport->width() / 2, std::min(viewport->height() - 4, last_row.bottom() + 30));
  CHECK(layer_list->itemAt(blank) == nullptr);
  send_mouse(*viewport, QEvent::MouseButtonPress, blank, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*viewport, QEvent::MouseButtonRelease, blank, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().isEmpty());
  CHECK(!doc.active_layer_id().has_value());
  CHECK(!box_shown());

  // Selecting a row again brings the box back.
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Red"));
  layer_list->setCurrentItem(red_item);
  red_item->setSelected(true);
  QApplication::processEvents();
  CHECK(doc.active_layer_id() == red_id);
  CHECK(box_shown());
}

void ui_move_deselect_layers_clears_panel_rows_and_active_layer() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  auto& background = document.add_pixel_layer("Background",
      solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::set_layer_locks_position(background, true);
  patchy::Layer red(document.allocate_layer_id(), "Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  const auto red_id = red.id();
  document.add_layer(std::move(red));
  patchy::Layer blue(document.allocate_layer_id(), "Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  const auto blue_id = blue.id();
  document.add_layer(std::move(blue));
  document.set_active_layer(blue_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Deselect Layers"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* history = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(layer_list != nullptr && history != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto history_count = history->count();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);

  const auto select_both = [&] {
    layer_list->clearSelection();
    auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Blue"));
    layer_list->setCurrentItem(blue_item);
    blue_item->setSelected(true);
    require_layer_item(*layer_list, QStringLiteral("Red"))->setSelected(true);
    QApplication::processEvents();
    CHECK(layer_list->selectedItems().size() == 2);
    CHECK(doc.active_layer_id() == blue_id);
  };
  const auto expect_deselected = [&] {
    QApplication::processEvents();
    CHECK(layer_list->selectedItems().isEmpty());
    CHECK(layer_list->currentItem() == nullptr);
    CHECK(!doc.active_layer_id().has_value());
    CHECK(window.statusBar()->currentMessage() == QStringLiteral("0 layers selected"));
  };

  // Escape on the canvas.
  select_both();
  send_key(*canvas, Qt::Key_Escape);
  expect_deselected();
  // The empty state survives a panel rebuild (a null active layer selects no row).
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  expect_deselected();

  // Painting with nothing selected is refused with a status error, not a crash.
  canvas->set_tool(patchy::ui::CanvasTool::Brush);
  const auto brush_point = canvas->widget_position_for_document_point(QPoint(60, 60));
  send_mouse(*canvas, QEvent::MouseButtonPress, brush_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, brush_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* status_bar = qobject_cast<patchy::ui::ZoomStatusBar*>(window.statusBar());
  CHECK(status_bar != nullptr && status_bar->error_message_active());
  CHECK(color_close(canvas_pixel(*canvas, QPoint(60, 60)), QColor(Qt::white), 8));
  CHECK(history->count() == history_count);

  // A Move-tool empty click, the menu command, and Escape in the layer list
  // all reach the same state.
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  select_both();
  const auto empty = canvas->widget_position_for_document_point(QPoint(90, 70));
  send_mouse(*canvas, QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, empty, Qt::LeftButton, Qt::NoButton);
  expect_deselected();
  select_both();
  auto* deselect_action = require_hotkey_action(window, QStringLiteral("select.deselect_layers"));
  CHECK(deselect_action->isEnabled());
  deselect_action->trigger();
  expect_deselected();
  select_both();
  send_key(*layer_list, Qt::Key_Escape);
  expect_deselected();

  // Selecting a row again restores a normal active layer.
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Red")),
                             QItemSelectionModel::ClearAndSelect);
  QApplication::processEvents();
  CHECK(doc.active_layer_id() == red_id);
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("1 layer selected"));
  CHECK(doc.find_layer(red_id)->bounds().x == 18);
  CHECK(doc.find_layer(blue_id)->bounds().x == 48);
  CHECK(history->count() == history_count);
}

// GitHub issue 479: Select > All Layers (Ctrl+Alt+A), above Deselect Layers, selects every
// Layers panel row but the Background (Photoshop) and keeps the active layer. No history entry.
void ui_select_all_layers_selects_every_row_but_the_background() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgb8());
  auto& background = document.add_pixel_layer("Background",
      solid_pixels(120, 90, patchy::PixelFormat::rgb8(), QColor(Qt::white)));
  patchy::set_layer_locks_position(background, true);
  const auto background_id = background.id();
  patchy::Layer red(document.allocate_layer_id(), "Red",
                    solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  red.set_bounds(patchy::Rect{18, 18, 12, 12});
  const auto red_id = document.add_layer(std::move(red)).id();
  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  patchy::Layer inside(document.allocate_layer_id(), "Inside",
                       solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 200, 40, 255)));
  inside.set_bounds(patchy::Rect{30, 40, 12, 12});
  folder.add_child(std::move(inside));
  document.add_layer(std::move(folder));
  patchy::Layer blue(document.allocate_layer_id(), "Blue",
                     solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  blue.set_bounds(patchy::Rect{48, 18, 12, 12});
  const auto blue_id = document.add_layer(std::move(blue)).id();
  document.set_active_layer(red_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Select All Layers"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* history = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(layer_list != nullptr && history != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  auto* action = require_hotkey_action(window, QStringLiteral("select.all_layers"));
  CHECK(action->objectName() == QStringLiteral("selectAllLayersAction"));
  CHECK(action->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A));
  auto* deselect_action = require_hotkey_action(window, QStringLiteral("select.deselect_layers"));
  QMenu* select_menu = nullptr;
  for (auto* entry : window.menuBar()->actions()) {
    if (entry->menu() != nullptr && entry->menu()->actions().contains(deselect_action)) {
      select_menu = entry->menu();
    }
  }
  CHECK(select_menu != nullptr);
  if (select_menu != nullptr) {
    CHECK(select_menu->actions().indexOf(action) + 1 == select_menu->actions().indexOf(deselect_action));
  }
  const auto history_count = history->count();

  action->trigger();
  QApplication::processEvents();
  const auto selected = patchy::ui::MainWindowTestAccess::selected_layer_ids(window);
  const auto has = [&selected](patchy::LayerId id) {
    return std::find(selected.begin(), selected.end(), id) != selected.end();
  };
  CHECK(has(red_id) && has(folder_id) && has(blue_id));
  CHECK(!has(background_id));
  CHECK(static_cast<int>(selected.size()) == layer_list->count() - 1);
  CHECK(doc.active_layer_id() == red_id);
  CHECK(history->count() == history_count);

  // Deselect Layers undoes it; with nothing active the topmost row becomes active.
  deselect_action->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::selected_layer_ids(window).empty());
  action->trigger();
  QApplication::processEvents();
  CHECK(static_cast<int>(patchy::ui::MainWindowTestAccess::selected_layer_ids(window).size()) ==
        layer_list->count() - 1);
  CHECK(doc.active_layer_id() == blue_id);
}

// A one-layer document leaves a layer command only one possible target, so a
// tool or command that needs a layer selects it instead of refusing.
void ui_move_deselected_only_layer_is_selected_on_demand() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  const auto layer_id = document
                            .add_pixel_layer("Layer 1", solid_pixels(120, 90, patchy::PixelFormat::rgba8(),
                                                                     QColor(Qt::white)))
                            .id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Only Layer"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* history = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  auto* status_bar = qobject_cast<patchy::ui::ZoomStatusBar*>(window.statusBar());
  CHECK(layer_list != nullptr && history != nullptr && status_bar != nullptr);
  auto* deselect_action = require_hotkey_action(window, QStringLiteral("select.deselect_layers"));
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);

  const auto deselect = [&] {
    deselect_action->trigger();
    QApplication::processEvents();
    CHECK(!patchy::ui::MainWindowTestAccess::document(window).active_layer_id().has_value());
    CHECK(layer_list->selectedItems().isEmpty());
  };
  const auto expect_only_layer_selected = [&] {
    QApplication::processEvents();
    CHECK(patchy::ui::MainWindowTestAccess::document(window).active_layer_id() == layer_id);
    CHECK(layer_list->selectedItems().size() == 1);
    CHECK(!status_bar->error_message_active());
  };

  // A paint tool: the press selects the layer and the stroke lands.
  canvas->set_tool(patchy::ui::CanvasTool::Brush);
  deselect();
  auto history_count = history->count();
  const auto brush_point = canvas->widget_position_for_document_point(QPoint(60, 60));
  send_mouse(*canvas, QEvent::MouseButtonPress, brush_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, brush_point, Qt::LeftButton, Qt::NoButton);
  expect_only_layer_selected();
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(60, 60)), QColor(Qt::white), 8));
  CHECK(history->count() == history_count + 1);

  // A menu command: Fill used to return without doing anything.
  deselect();
  canvas->set_primary_color(QColor(40, 90, 220));
  history_count = history->count();
  require_hotkey_action(window, QStringLiteral("layer.fill"))->trigger();
  expect_only_layer_selected();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(10, 10)), QColor(40, 90, 220), 8));
  CHECK(history->count() == history_count + 1);

  // The Move tool with Auto-Select off drags the selection, so it needs one.
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  deselect();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(30, 30)),
       canvas->widget_position_for_document_point(QPoint(50, 40)));
  expect_only_layer_selected();
  CHECK(canvas->active_layer_document_rect() == QRect(20, 10, 120, 90));

  // With Auto-Select on, an empty click still deselects the only layer: the
  // deselected state stays reachable, it just no longer blocks the next command.
  canvas->set_auto_select_layer(true);
  const auto empty = canvas->widget_position_for_document_point(QPoint(5, 5));
  send_mouse(*canvas, QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, empty, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!patchy::ui::MainWindowTestAccess::document(window).active_layer_id().has_value());

  // Two layers leave the target ambiguous: nothing is selected for the user.
  patchy::Document two(120, 90, patchy::PixelFormat::rgba8());
  two.add_pixel_layer("Lower", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer upper(two.allocate_layer_id(), "Upper",
                      solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(Qt::red)));
  upper.set_bounds(patchy::Rect{10, 10, 20, 20});
  two.add_layer(std::move(upper));
  window.add_document_session(std::move(two), QStringLiteral("Two Layers"));
  QApplication::processEvents();
  canvas = require_canvas(window);
  layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  history = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(layer_list != nullptr && history != nullptr);
  deselect();
  history_count = history->count();
  require_hotkey_action(window, QStringLiteral("layer.fill"))->trigger();
  QApplication::processEvents();
  CHECK(!patchy::ui::MainWindowTestAccess::document(window).active_layer_id().has_value());
  CHECK(layer_list->selectedItems().isEmpty());
  CHECK(history->count() == history_count);
}

void ui_move_rectangle_reveals_collapsed_and_filtered_layers() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  auto& background = document.add_pixel_layer("Background",
      solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::set_layer_locks_position(background, true);
  const auto background_id = background.id();
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.metadata()[patchy::kLayerMetadataGroupExpanded] = "false";
  for (int i = 0; i < 2; ++i) {
    patchy::Layer child(document.allocate_layer_id(), i == 0 ? "Red" : "Blue",
        solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(Qt::red)));
    child.set_bounds({15 + i * 30, 15, 12, 12});
    group.add_child(std::move(child));
  }
  document.add_layer(std::move(group));
  document.set_active_layer(background_id);
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Rectangle Layers"));
  auto* canvas = require_canvas(window);
  auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  auto* history = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(list != nullptr && filter != nullptr && history != nullptr);
  CHECK(find_layer_item(*list, QStringLiteral("Red")) == nullptr);
  filter->setText(QStringLiteral("Background"));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  const auto history_count = history->count();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(5, 5)),
       canvas->widget_position_for_document_point(QPoint(65, 35)));
  CHECK(filter->text().isEmpty());
  CHECK(list->selectedItems().size() == 2);
  CHECK(require_layer_item(*list, QStringLiteral("Red"))->isSelected());
  CHECK(require_layer_item(*list, QStringLiteral("Blue"))->isSelected());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("2 layers selected"));
  CHECK(list->currentItem() == require_layer_item(*list, QStringLiteral("Blue")));
  CHECK(history->count() == history_count);
  CHECK(require_action_by_text(window, QStringLiteral("Move"))->toolTip().contains(
      patchy::ui::resolve_modifier_names(QStringLiteral("%CTRL%+drag"))));
}

void ui_shift_constrains_move_tool_drag_to_axis() {
  patchy::Document document(120, 100, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 100, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Move Target",
                      solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{20, 20, 10, 10});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(480, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  auto* moved = document.find_layer(layer_id);
  CHECK(moved != nullptr);

  const auto first_start = canvas.widget_position_for_document_point(QPoint(24, 24));
  const auto first_end = canvas.widget_position_for_document_point(QPoint(59, 42));
  drag(canvas, first_start, first_end, Qt::ShiftModifier);
  QApplication::processEvents();
  CHECK(moved->bounds().x == 55);
  CHECK(moved->bounds().y == 20);
  CHECK(color_close(canvas_pixel(canvas, QPoint(59, 24)), QColor(20, 90, 235), 35));
  CHECK(color_close(canvas_pixel(canvas, QPoint(59, 42)), QColor(Qt::white), 12));

  const auto second_start = canvas.widget_position_for_document_point(QPoint(59, 24));
  send_mouse(canvas, QEvent::MouseButtonPress, second_start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(69, 28)), Qt::NoButton,
             Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(71, 54)), Qt::NoButton,
             Qt::LeftButton, Qt::ShiftModifier);
  send_mouse(canvas, QEvent::MouseButtonRelease, canvas.widget_position_for_document_point(QPoint(71, 54)),
             Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
  QApplication::processEvents();

  CHECK(moved->bounds().x == 55);
  CHECK(moved->bounds().y == 50);
  CHECK(color_close(canvas_pixel(canvas, QPoint(59, 54)), QColor(20, 90, 235), 35));
  CHECK(color_close(canvas_pixel(canvas, QPoint(71, 54)), QColor(Qt::white), 12));
}

void ui_move_tool_uses_opaque_bounds_for_transparent_layer() {
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  auto pixels = solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(72, 42, 18, 12), QColor(20, 20, 20, 255));
  patchy::Layer small_layer(document.allocate_layer_id(), "Small Opaque", std::move(pixels));
  const auto small_layer_id = small_layer.id();
  small_layer.set_bounds(patchy::Rect{0, 0, 180, 120});
  document.add_layer(std::move(small_layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({small_layer_id});
  canvas.show();
  QApplication::processEvents();

  const QPoint document_delta(12, 8);
  const auto start = canvas.widget_position_for_document_point(QPoint(20, 20));
  const auto end = canvas.widget_position_for_document_point(QPoint(20, 20) + document_delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  const auto image = canvas.grab().toImage();
  const QColor outline_color(95, 170, 255);
  const QRect expected_outline(
      canvas.widget_position_for_document_point(QPoint(72, 42) + document_delta),
      canvas.widget_position_for_document_point(QPoint(72 + 18, 42 + 12) + document_delta));
  CHECK(count_pixels_close(image, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) > 18);

  const QRect full_layer_top_edge(
      canvas.widget_position_for_document_point(QPoint(0, 0) + document_delta),
      canvas.widget_position_for_document_point(QPoint(180, 0) + document_delta));
  CHECK(count_pixels_close(image, full_layer_top_edge.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) < 6);

  save_widget_artifact("ui_move_opaque_bounds", canvas);
  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

void ui_move_preview_keeps_underlying_layers_steady_when_zoomed_out() {
  // Regression: at zoomed-out (mip-rendered) zoom levels the move-drag
  // preview drew its base image and dirty-rect patches with plain bilinear
  // scaling while the steady-state canvas renders from box-filtered mips, so
  // the artwork under the moving layer appeared to shift a pixel or two
  // inside every repainted dirty rect until the drag ended.
  patchy::Document document(512, 384, patchy::PixelFormat::rgba8());
  auto background = solid_pixels(512, 384, patchy::PixelFormat::rgba8(), QColor(Qt::white));
  // High-contrast single-pixel noise so any resampling phase difference is
  // far larger than the comparison tolerance.
  for (int y = 0; y < 384; ++y) {
    for (int x = 0; x < 512; ++x) {
      if ((x * 7 + y * 13) % 5 < 2) {
        fill_pixel_rect(background, QRect(x, y, 1, 1), QColor(20, 40, 60));
      }
    }
  }
  document.add_pixel_layer("Noisy Background", std::move(background));

  patchy::Layer layer(document.allocate_layer_id(), "Move Target",
                      solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(220, 60, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{64, 64, 32, 32});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(240, 200);
  canvas.set_document(&document);
  canvas.set_zoom(0.25);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  // The whole-canvas comparison below must see only the preview pixels; the
  // drag readout beside the pointer is a deliberate difference, so hide it.
  canvas.set_show_transform_drag_values(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const auto before = render_widget_image(canvas);

  const QPoint document_delta(60, 40);
  const auto start = canvas.widget_position_for_document_point(QPoint(80, 80));
  const auto end = canvas.widget_position_for_document_point(QPoint(80, 80) + document_delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  const auto during = render_widget_image(canvas);
  save_widget_artifact("ui_move_preview_zoomed_out_steady", canvas);

  // Compare the background between the steady view and the live drag preview
  // everywhere except around the layer's old and new positions (padded for
  // mip-block alignment and the dashed move outline).
  const QRect old_doc_rect(64, 64, 32, 32);
  const QRect new_doc_rect = old_doc_rect.translated(document_delta);
  const auto excluded_widget_rect = [&canvas](QRect document_rect) {
    const auto padded = document_rect.adjusted(-10, -10, 10, 10);
    return QRect(canvas.widget_position_for_document_point(padded.topLeft()),
                 canvas.widget_position_for_document_point(padded.bottomRight() + QPoint(1, 1)))
        .adjusted(-2, -2, 2, 2);
  };
  const auto compare_outside_moved_rects = [&](const QImage& reference, const QImage& actual) {
    const QRect canvas_widget_rect(canvas.widget_position_for_document_point(QPoint(0, 0)),
                                   canvas.widget_position_for_document_point(QPoint(512, 384)));
    const auto old_excluded = excluded_widget_rect(old_doc_rect);
    const auto new_excluded = excluded_widget_rect(new_doc_rect);
    int mismatches = 0;
    for (int y = canvas_widget_rect.top(); y < canvas_widget_rect.bottom(); ++y) {
      for (int x = canvas_widget_rect.left(); x < canvas_widget_rect.right(); ++x) {
        const QPoint point(x, y);
        if (old_excluded.contains(point) || new_excluded.contains(point) || !reference.rect().contains(point)) {
          continue;
        }
        if (!color_close(reference.pixelColor(point), actual.pixelColor(point), 3)) {
          ++mismatches;
        }
      }
    }
    return mismatches;
  };
  CHECK(compare_outside_moved_rects(before, during) == 0);

  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto after = render_widget_image(canvas);
  CHECK(compare_outside_moved_rects(before, after) == 0);
}

// With Auto-Select off, a held Ctrl previews the layer a Ctrl+click would select
// (GitHub issue 73): the hover outline appears with Ctrl, also when Ctrl is pressed
// over a stationary pointer, and goes away when Ctrl is released.
void ui_move_tool_outlines_and_moves_off_canvas_layer() {
  // A layer lying entirely outside the canvas (on the pasteboard) is still
  // outlined on hover and grabbed by a press there, exactly like one on the
  // canvas: the canvas clips the painting, not the picking (Seth, October 2026).
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer outside(document.allocate_layer_id(), "Outside",
                        solid_pixels(30, 20, patchy::PixelFormat::rgba8(), QColor(25, 25, 25, 255)));
  outside.set_bounds(patchy::Rect{-60, 40, 30, 20});
  const auto outside_id = outside.id();
  document.add_layer(std::move(outside));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(620, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(true);
  canvas.set_show_transform_controls(false);
  canvas.show();
  QApplication::processEvents();
  // Pan (middle button) so the pasteboard left of the canvas is in view.
  const auto pan_start = canvas.widget_position_for_document_point(QPoint(20, 60));
  send_mouse(canvas, QEvent::MouseButtonPress, pan_start, Qt::MiddleButton, Qt::MiddleButton);
  send_mouse(canvas, QEvent::MouseMove, pan_start + QPoint(200, 0), Qt::NoButton, Qt::MiddleButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, pan_start + QPoint(200, 0), Qt::MiddleButton, Qt::NoButton);
  QApplication::processEvents();

  const auto hover = canvas.widget_position_for_document_point(QPoint(-45, 50));
  CHECK(canvas.rect().contains(hover));
  send_mouse(canvas, QEvent::MouseMove, hover, Qt::NoButton, Qt::NoButton);
  const auto image = canvas.grab().toImage();
  const QColor outline_color(95, 170, 255);
  const QRect expected_outline(canvas.widget_position_for_document_point(QPoint(-60, 40)),
                               canvas.widget_position_for_document_point(QPoint(-30, 60)));
  CHECK(count_pixels_close(image, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) > 20);
  save_widget_artifact("ui_move_hover_off_canvas", canvas);

  send_mouse(canvas, QEvent::MouseButtonPress, hover, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, hover + QPoint(80, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, hover + QPoint(80, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto* moved = std::as_const(document).find_layer(outside_id);
  CHECK(moved != nullptr);
  if (moved != nullptr) {
    CHECK(moved->bounds().x == -20);
    CHECK(moved->bounds().y == 40);
  }
  CHECK(document.active_layer_id().has_value() && moved != nullptr && *document.active_layer_id() == moved->id());
}

void ui_move_ctrl_hover_outlines_layer_with_auto_select_off() {
  patchy::Document document(140, 100, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(140, 100, patchy::PixelFormat::rgba8(), QColor(245, 245, 245, 255)));
  patchy::Layer target(document.allocate_layer_id(), "Hover Target",
                       solid_pixels(16, 14, patchy::PixelFormat::rgba8(), QColor(40, 180, 90, 255)));
  target.set_bounds(patchy::Rect{80, 50, 16, 14});
  document.add_layer(std::move(target));
  patchy::Layer selected(document.allocate_layer_id(), "Selected Blue",
                         solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 90, 220, 255)));
  selected.set_bounds(patchy::Rect{18, 18, 12, 12});
  const auto selected_id = selected.id();
  document.add_layer(std::move(selected));
  document.set_active_layer(selected_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Hover"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_show_transform_controls(false);
  canvas->setFocus();
  QApplication::processEvents();

  const QColor outline_color(95, 170, 255);
  const QRect outline_probe = QRect(canvas->widget_position_for_document_point(QPoint(80, 50)),
                                    canvas->widget_position_for_document_point(QPoint(96, 64)))
                                  .normalized()
                                  .adjusted(-2, -2, 2, 2);
  const auto outline_pixels = [&] { return count_pixels_close(canvas->grab().toImage(), outline_probe, outline_color, 18); };
  const auto over_target = canvas->widget_position_for_document_point(QPoint(88, 57));

  // Plain hover over an unselected layer: nothing (Auto-Select is off).
  send_mouse(*canvas, QEvent::MouseMove, over_target, Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(outline_pixels() == 0);

  // Moving with Ctrl held shows the outline; releasing Ctrl (via a key event
  // with the pointer still) hides it again; pressing Ctrl brings it back.
  send_mouse(*canvas, QEvent::MouseMove, over_target, Qt::NoButton, Qt::NoButton, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(outline_pixels() > 20);
  send_key_release(*canvas, Qt::Key_Control, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(outline_pixels() == 0);
  send_key_press(*canvas, Qt::Key_Control, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(outline_pixels() > 20);
  send_key_release(*canvas, Qt::Key_Control, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(outline_pixels() == 0);
}

// Hover-outline pixels in a 5 px band along a document rect's top edge (the
// dashed outline sits there; the layer fills never match its color).
int move_outline_top_edge_pixels(const QImage& image, const patchy::ui::CanvasWidget& canvas, QRect document_rect) {
  const QRect widget(canvas.widget_position_for_document_point(document_rect.topLeft()),
                     canvas.widget_position_for_document_point(document_rect.topRight() + QPoint(1, 0)));
  return count_pixels_close(image, QRect(widget.left(), widget.top() - 2, widget.width(), 5), patchy::ui::theme().canvas_layer_selection_border,
                            18);
}

std::vector<patchy::LayerId> sorted_ids(std::vector<patchy::LayerId> ids) {
  std::sort(ids.begin(), ids.end());
  return ids;
}

// GitHub issue 171: while a Move-tool selection rectangle is dragged, the layers
// releasing it would select carry the hover outline (the release's own rule: Move
// rects meeting the document-clipped box). The selection changes only on release.
void ui_move_rectangle_outlines_layers_before_release() {
  MoveSelectionScene scene;
  const QRect red_rect(20, 20, 18, 18);
  const QRect blue_rect(65, 20, 18, 18);
  const QRect green_rect(110, 70, 18, 18);
  send_mouse(scene.canvas, QEvent::MouseButtonPress, scene.point(QPoint(5, 5)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(70, 30)), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(sorted_ids(scene.canvas.move_layer_selection_preview_ids()) == sorted_ids({scene.red, scene.blue}));
  scene.expect({scene.green});
  auto image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, red_rect) > 10);
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, blue_rect) > 10);
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, green_rect) < 4);
  save_widget_artifact("ui_move_rectangle_preselection", scene.canvas);

  // Shrinking the box drops Blue's outline; growing it over Green adds Green.
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(40, 40)), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(scene.canvas.move_layer_selection_preview_ids() == std::vector<patchy::LayerId>{scene.red});
  image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, red_rect) > 10);
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, blue_rect) < 4);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(130, 100)), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(sorted_ids(scene.canvas.move_layer_selection_preview_ids()) ==
        sorted_ids({scene.red, scene.blue, scene.green}));
  scene.expect({scene.green});

  // Release selects exactly the outlined set and the outlines go with the box.
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, scene.point(QPoint(130, 100)), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  scene.expect({scene.red, scene.blue, scene.green});
  CHECK(scene.canvas.move_layer_selection_preview_ids().empty());

  // Escape cancels the box: no outlines left behind, the selection unchanged.
  scene.select({scene.green}, scene.green);
  send_mouse(scene.canvas, QEvent::MouseButtonPress, scene.point(QPoint(5, 5)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(70, 30)), Qt::NoButton, Qt::LeftButton);
  CHECK(scene.canvas.move_layer_selection_preview_ids().size() == 2U);
  send_key(scene.canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(scene.canvas.move_layer_selection_preview_ids().empty());
  image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, red_rect) < 4);
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, blue_rect) < 4);
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, scene.point(QPoint(70, 30)), Qt::LeftButton, Qt::NoButton);
  scene.expect({scene.green});
  CHECK(scene.content_edits == 0);
}

// GitHub issue 168: Auto-Select Group picks the outermost group holding the
// artwork (inside an artboard, the outermost group within it) for clicks, the
// hover outline, the selection rectangle and a drag; Layer picks the leaf.
void ui_move_auto_select_group_picks_outermost_group() {
  MoveSelectionScene scene;
  const auto leaf = [&](const char* name, QRect bounds, QColor color) {
    patchy::Layer layer(scene.document.allocate_layer_id(), name,
                        solid_pixels(bounds.width(), bounds.height(), patchy::PixelFormat::rgba8(), color));
    layer.set_bounds({bounds.x(), bounds.y(), bounds.width(), bounds.height()});
    return layer;
  };
  patchy::Layer outer(scene.document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  patchy::Layer inner(scene.document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  auto nested = leaf("Nested", QRect(20, 70, 14, 14), QColor(200, 120, 20));
  auto sibling = leaf("Sibling", QRect(60, 70, 14, 14), QColor(120, 20, 200));
  const auto outer_id = outer.id();
  const auto nested_id = nested.id();
  const auto sibling_id = sibling.id();
  inner.add_child(std::move(nested));
  outer.add_child(std::move(inner));
  outer.add_child(std::move(sibling));
  scene.document.add_layer(std::move(outer));
  patchy::Layer board(scene.document.allocate_layer_id(), "Board", patchy::LayerKind::Group);
  patchy::LayerArtboard board_frame;
  board_frame.rect = patchy::Rect{100, 0, 60, 60};
  board.set_artboard(board_frame);
  patchy::Layer card(scene.document.allocate_layer_id(), "Card", patchy::LayerKind::Group);
  auto card_leaf = leaf("Card Leaf", QRect(130, 10, 10, 10), QColor(20, 160, 160));
  auto loose = leaf("Loose", QRect(130, 40, 10, 10), QColor(160, 160, 20));
  const auto card_id = card.id();
  const auto loose_id = loose.id();
  card.add_child(std::move(card_leaf));
  board.add_child(std::move(card));
  board.add_child(std::move(loose));
  scene.document.add_layer(std::move(board));
  scene.canvas.force_refresh();
  QApplication::processEvents();

  scene.canvas.set_auto_select_target(patchy::ui::MoveAutoSelectTarget::Group);
  CHECK(scene.canvas.auto_select_target() == patchy::ui::MoveAutoSelectTarget::Group);
  scene.click(QPoint(26, 76), Qt::ControlModifier);
  scene.expect({outer_id});
  scene.click(QPoint(66, 76), Qt::ControlModifier);
  scene.expect({outer_id});
  scene.click(QPoint(26, 26), Qt::ControlModifier);  // a top-level leaf is its own target
  scene.expect({scene.red});
  scene.click(QPoint(134, 14), Qt::ControlModifier);  // the artboard is skipped
  scene.expect({card_id});
  scene.click(QPoint(134, 44), Qt::ControlModifier);
  scene.expect({loose_id});

  // The hover outline frames the whole group the click would pick.
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(26, 76)), Qt::NoButton, Qt::NoButton);
  auto image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(40, 70, 16, 1)) > 6);
  save_widget_artifact("ui_move_auto_select_group_hover", scene.canvas);

  // A rectangle over one nested leaf pre-selects and selects the outer group.
  send_mouse(scene.canvas, QEvent::MouseButtonPress, scene.point(QPoint(15, 92)), Qt::LeftButton, Qt::LeftButton);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(28, 60)), Qt::NoButton, Qt::LeftButton);
  CHECK(scene.canvas.move_layer_selection_preview_ids() == std::vector<patchy::LayerId>{outer_id});
  image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(40, 70, 16, 1)) > 6);
  send_mouse(scene.canvas, QEvent::MouseButtonRelease, scene.point(QPoint(28, 60)), Qt::LeftButton, Qt::NoButton);
  scene.expect({outer_id});

  // A plain drag on an unselected group's artwork activates the group and moves all of it.
  scene.select({scene.red}, scene.red);
  drag(scene.canvas, scene.point(QPoint(26, 76)), scene.point(QPoint(36, 76)));
  QApplication::processEvents();
  CHECK(scene.document.active_layer_id() == outer_id);
  CHECK(std::as_const(scene.document).find_layer(nested_id)->bounds().x == 30);
  CHECK(std::as_const(scene.document).find_layer(sibling_id)->bounds().x == 70);
  CHECK(std::as_const(scene.document).find_layer(scene.red)->bounds().x == 20);

  // Layer picks the leaf again.
  scene.canvas.set_auto_select_target(patchy::ui::MoveAutoSelectTarget::Layer);
  scene.click(QPoint(36, 76), Qt::ControlModifier);
  scene.expect({nested_id});
}

// GitHub issue 703: with Auto-Select Group, a layer the user selected in the
// Layers panel moves on its own when a plain press lands on it (a deliberate
// difference from Photoshop); an unselected layer still picks its outermost
// group, a selected group still beats its selected child, and Ctrl+click
// still picks the group.
void ui_move_auto_select_group_moves_selected_child_alone() {
  MoveSelectionScene scene;
  const auto leaf = [&](const char* name, QRect bounds, QColor color) {
    patchy::Layer layer(scene.document.allocate_layer_id(), name,
                        solid_pixels(bounds.width(), bounds.height(), patchy::PixelFormat::rgba8(), color));
    layer.set_bounds({bounds.x(), bounds.y(), bounds.width(), bounds.height()});
    return layer;
  };
  patchy::Layer outer(scene.document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  patchy::Layer inner(scene.document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  auto deep = leaf("Deep", QRect(20, 95, 14, 14), QColor(200, 120, 20));
  auto first = leaf("First", QRect(50, 95, 14, 14), QColor(120, 20, 200));
  auto second = leaf("Second", QRect(90, 95, 14, 14), QColor(20, 160, 160));
  const auto outer_id = outer.id();
  const auto deep_id = deep.id();
  const auto first_id = first.id();
  const auto second_id = second.id();
  inner.add_child(std::move(deep));
  outer.add_child(std::move(inner));
  outer.add_child(std::move(first));
  outer.add_child(std::move(second));
  scene.document.add_layer(std::move(outer));
  scene.canvas.set_auto_select_target(patchy::ui::MoveAutoSelectTarget::Group);
  scene.canvas.force_refresh();
  QApplication::processEvents();
  const auto x_of = [&](patchy::LayerId id) { return std::as_const(scene.document).find_layer(id)->bounds().x; };
  const auto drag_on = [&](QPoint from, QPoint to) {
    drag(scene.canvas, scene.point(from), scene.point(to));
    QApplication::processEvents();
  };

  // The hover outline frames the selected child alone, and the group for an unselected one.
  scene.select({first_id}, first_id);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(56, 101)), Qt::NoButton, Qt::NoButton);
  auto image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(50, 95, 14, 1)) > 6);
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(70, 95, 14, 1)) < 3);
  save_widget_artifact("ui_issue_703_selected_child_hover", scene.canvas);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(QPoint(96, 101)), Qt::NoButton, Qt::NoButton);
  image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(70, 95, 14, 1)) > 6);

  // A selected child moves alone and stays the selection.
  drag_on(QPoint(56, 101), QPoint(61, 101));
  CHECK(x_of(first_id) == 55);
  CHECK(x_of(second_id) == 90);
  CHECK(x_of(deep_id) == 20);
  scene.expect({first_id});
  CHECK(scene.document.active_layer_id() == first_id);

  // An unselected sibling still activates and drags the whole group (the host turns
  // the activation into the selection; this scene does not wire that callback).
  drag_on(QPoint(96, 101), QPoint(101, 101));
  CHECK(scene.document.active_layer_id() == outer_id);
  CHECK(x_of(first_id) == 60);
  CHECK(x_of(second_id) == 95);
  CHECK(x_of(deep_id) == 25);

  // Two selected children of the group drag as the selection.
  scene.select({first_id, second_id}, first_id);
  drag_on(QPoint(66, 101), QPoint(71, 101));
  CHECK(x_of(first_id) == 65);
  CHECK(x_of(second_id) == 100);
  CHECK(x_of(deep_id) == 25);
  scene.expect({first_id, second_id});

  // A selected layer two groups deep moves alone.
  scene.select({deep_id}, deep_id);
  drag_on(QPoint(31, 101), QPoint(36, 101));
  CHECK(x_of(deep_id) == 30);
  CHECK(x_of(first_id) == 65);
  CHECK(x_of(second_id) == 100);

  // With the group selected too, the press keeps the group: the drag moves all of it
  // and a plain click collapses the selection to the group, not the child.
  scene.select({outer_id, first_id}, first_id);
  drag_on(QPoint(71, 101), QPoint(76, 101));
  CHECK(x_of(deep_id) == 35);
  CHECK(x_of(first_id) == 70);
  CHECK(x_of(second_id) == 105);
  scene.click(QPoint(76, 101), Qt::NoModifier);
  scene.expect({outer_id});

  // Ctrl+click on a selected child still picks the group.
  scene.select({first_id}, first_id);
  scene.click(QPoint(76, 101), Qt::ControlModifier);
  scene.expect({outer_id});
}

// GitHub issue 782: a clipped layer shows only on its clipping base, so the Move
// tool hits it only there (press, hover outline), and a plain press on it grabs
// the base when the base is the selected layer, as issue 703 does for a selected
// child of a group. Ctrl+click still picks exactly the clicked layer.
void ui_move_auto_select_respects_clipping_sets() {
  MoveSelectionScene scene;
  const auto striped = [](int width, int height, QColor first, QColor second, int period) {
    auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), first);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        if (((x + y) / period) % 2 == 1) {
          auto* pixel = pixels.pixel(x, y);
          pixel[0] = static_cast<std::uint8_t>(second.red());
          pixel[1] = static_cast<std::uint8_t>(second.green());
          pixel[2] = static_cast<std::uint8_t>(second.blue());
        }
      }
    }
    return pixels;
  };
  // "Blurry" under the set, the round "Mask" base, and "Sharp" clipped to it: opaque
  // over the whole canvas, visible only inside the circle.
  patchy::Layer blurry_layer(scene.document.allocate_layer_id(), "Blurry",
                             striped(120, 60, QColor(205, 205, 215), QColor(170, 170, 185), 6));
  blurry_layer.set_bounds({10, 50, 120, 60});
  const auto blurry = blurry_layer.id();
  scene.document.add_layer(std::move(blurry_layer));
  auto circle = solid_pixels(30, 30, patchy::PixelFormat::rgba8(), QColor(30, 30, 30));
  for (int y = 0; y < 30; ++y) {
    for (int x = 0; x < 30; ++x) {
      const auto dx = x - 14.5;
      const auto dy = y - 14.5;
      if (dx * dx + dy * dy > 15.0 * 15.0) {
        circle.pixel(x, y)[3] = 0;
      }
    }
  }
  patchy::Layer mask_layer(scene.document.allocate_layer_id(), "Mask", std::move(circle));
  mask_layer.set_bounds({35, 65, 30, 30});
  const auto mask = mask_layer.id();
  scene.document.add_layer(std::move(mask_layer));
  patchy::Layer sharp_layer(scene.document.allocate_layer_id(), "Sharp",
                            striped(160, 120, QColor(250, 235, 120), QColor(20, 20, 20), 3));
  sharp_layer.set_clipped(true);
  const auto sharp = sharp_layer.id();
  scene.document.add_layer(std::move(sharp_layer));
  scene.select({scene.red}, scene.red);
  scene.canvas.force_refresh();
  QApplication::processEvents();
  const auto x_of = [&](patchy::LayerId id) { return std::as_const(scene.document).find_layer(id)->bounds().x; };
  const auto drag_on = [&](QPoint from, QPoint to) {
    drag(scene.canvas, scene.point(from), scene.point(to));
    QApplication::processEvents();
  };
  const QPoint outside(20, 100);  // on Blurry, away from the circle
  QPoint inside(50, 80);          // the circle's center

  // Outside the circle Sharp is not there to pick: the press takes the layer that shows.
  scene.click(outside, Qt::ControlModifier);
  scene.expect({blurry});
  scene.click(QPoint(36, 66), Qt::ControlModifier);  // inside Mask's rect, off its pixels
  scene.expect({blurry});
  scene.select({scene.red}, scene.red);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(outside), Qt::NoButton, Qt::NoButton);
  auto image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(10, 50, 120, 1)) > 6);
  save_widget_artifact("ui_issue_782_hover_outside_circle", scene.canvas);
  // Where only the hidden part of Sharp lies, a drag moves nothing.
  drag_on(QPoint(5, 5), QPoint(9, 9));
  CHECK(x_of(sharp) == 0);

  // Inside the circle, with nothing of the set selected, the clipped layer is picked.
  scene.select({scene.red}, scene.red);
  drag_on(inside, inside + QPoint(5, 0));
  CHECK(scene.document.active_layer_id() == sharp);
  CHECK(x_of(sharp) == 5);
  CHECK(x_of(mask) == 35);

  // With the base selected the same press grabs the base: the circle moves and Sharp stays.
  scene.select({mask}, mask);
  send_mouse(scene.canvas, QEvent::MouseMove, scene.point(inside), Qt::NoButton, Qt::NoButton);
  image = scene.canvas.grab().toImage();
  CHECK(move_outline_top_edge_pixels(image, scene.canvas, QRect(35, 65, 30, 1)) > 6);
  drag_on(inside, inside + QPoint(40, 0));
  inside += QPoint(40, 0);
  CHECK(x_of(mask) == 75);
  CHECK(x_of(sharp) == 5);
  CHECK(scene.document.active_layer_id() == mask);
  scene.expect({mask});
  save_widget_artifact("ui_issue_782_selected_base_drag", scene.canvas);

  // Ctrl+click selects exactly the clicked layer, the selected base or not.
  scene.click(inside, Qt::ControlModifier);
  scene.expect({sharp});

  // A selected clipped layer keeps moving alone, and with its base when both are selected.
  drag_on(inside, inside + QPoint(5, 0));
  CHECK(x_of(sharp) == 10);
  CHECK(x_of(mask) == 75);
  scene.select({mask, sharp}, mask);
  drag_on(inside, inside + QPoint(5, 0));
  inside += QPoint(5, 0);
  CHECK(x_of(sharp) == 15);
  CHECK(x_of(mask) == 80);
  scene.expect({mask, sharp});

  // Auto-Select Group follows the same rule for a top-level clipping set.
  scene.canvas.set_auto_select_target(patchy::ui::MoveAutoSelectTarget::Group);
  scene.select({mask}, mask);
  drag_on(inside, inside + QPoint(5, 0));
  inside += QPoint(5, 0);
  CHECK(x_of(mask) == 85);
  CHECK(x_of(sharp) == 15);
  scene.canvas.set_auto_select_target(patchy::ui::MoveAutoSelectTarget::Layer);

  // A selected base that cannot move leaves the pick on the clipped layer.
  patchy::set_layer_locks_position(*scene.document.find_layer(mask), true);
  drag_on(inside, inside + QPoint(5, 0));
  CHECK(x_of(mask) == 85);
  CHECK(x_of(sharp) == 20);
  patchy::set_layer_locks_position(*scene.document.find_layer(mask), false);

  // A hidden base hides its clipped layers, so the press goes to what is under them.
  scene.document.find_layer(mask)->set_visible(false);
  scene.canvas.force_refresh();
  QApplication::processEvents();
  scene.click(inside, Qt::ControlModifier);
  scene.expect({blurry});
}

// The Layer/Group choice is a combo on the Move options bar, remembered across
// runs as tools/moveAutoSelectTarget ("layer" or "group", permanent tokens).
void ui_move_auto_select_target_persists_across_windows() {
  SettingsValueRestorer saved(QStringLiteral("tools/moveAutoSelectTarget"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/moveAutoSelectTarget"), QStringLiteral("group"));
    settings.sync();
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    auto* combo = window.findChild<QComboBox*>(QStringLiteral("moveAutoSelectTargetCombo"));
    CHECK(combo != nullptr && combo->isVisible() && combo->count() == 2);
    CHECK(canvas->auto_select_target() == patchy::ui::MoveAutoSelectTarget::Group);
    CHECK(combo != nullptr && combo->currentIndex() == 1 && combo->currentText() == QStringLiteral("Group"));
    if (combo != nullptr) {
      combo->setCurrentIndex(0);
    }
    QApplication::processEvents();
    CHECK(canvas->auto_select_target() == patchy::ui::MoveAutoSelectTarget::Layer);
    // A new document picks up the bar's choice.
    patchy::ui::MainWindowTestAccess::create_default_document(window);
    QApplication::processEvents();
    CHECK(require_canvas(window)->auto_select_target() == patchy::ui::MoveAutoSelectTarget::Layer);
    window.close();
    QApplication::processEvents();
  }
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/moveAutoSelectTarget")).toString() == QStringLiteral("layer"));
  }
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(require_canvas(window)->auto_select_target() == patchy::ui::MoveAutoSelectTarget::Layer);
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("moveAutoSelectTargetCombo"));
  CHECK(combo != nullptr && combo->currentIndex() == 0);
}

void ui_move_tool_hover_outlines_opaque_bounds() {
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  auto pixels = solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(70, 40, 20, 14), QColor(25, 25, 25, 255));
  patchy::Layer hover_layer(document.allocate_layer_id(), "Hover Target", std::move(pixels));
  hover_layer.set_bounds(patchy::Rect{0, 0, 180, 120});
  document.add_layer(std::move(hover_layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(true);
  canvas.set_show_transform_controls(false);
  canvas.show();
  QApplication::processEvents();

  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(75, 45)), Qt::NoButton,
             Qt::NoButton);
  const auto image = canvas.grab().toImage();
  const QColor outline_color(95, 170, 255);
  const QRect expected_outline(canvas.widget_position_for_document_point(QPoint(70, 40)),
                               canvas.widget_position_for_document_point(QPoint(90, 54)));
  CHECK(count_pixels_close(image, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) > 20);

  const QRect full_layer_top_edge(canvas.widget_position_for_document_point(QPoint(0, 0)),
                                  canvas.widget_position_for_document_point(QPoint(180, 0)));
  CHECK(count_pixels_close(image, full_layer_top_edge.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) < 6);
  save_widget_artifact("ui_move_hover_opaque_bounds", canvas);

  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(20, 20)), Qt::NoButton,
             Qt::NoButton);
  const auto cleared = canvas.grab().toImage();
  CHECK(count_pixels_close(cleared, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) < 6);
}

// The Move tool's layer outline is light-blue dashes over a solid dark line on
// the first pixels outside the layer, so every side keeps an edge on a light
// background at every zoom and the layer's own pixels stay uncovered.
void ui_move_layer_outline_reads_on_every_side_at_every_zoom() {
  const QColor background_color(232, 232, 232);
  const QColor layer_color(230, 120, 40);
  patchy::Document document(160, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), background_color));
  const QRect layer_rect(53, 37, 41, 27);
  patchy::Layer target(document.allocate_layer_id(), "Outline Target",
                       solid_pixels(layer_rect.width(), layer_rect.height(), patchy::PixelFormat::rgba8(), layer_color));
  target.set_bounds(patchy::Rect{layer_rect.x(), layer_rect.y(), layer_rect.width(), layer_rect.height()});
  document.add_layer(std::move(target));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(640, 480);
  canvas.set_document(&document);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(true);
  canvas.set_show_transform_controls(false);
  canvas.show();
  QApplication::processEvents();

  const QColor dark(18, 20, 24);
  const QColor blue = patchy::ui::theme().canvas_layer_selection_border;
  QList<QImage> strips;
  for (const double zoom : {1.0 / 3.0, 2.0 / 3.0, 1.0, 1.5, 3.0}) {
    canvas.set_zoom_centered(zoom);
    QApplication::processEvents();
    send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(layer_rect.center()),
               Qt::NoButton, Qt::NoButton);
    const auto image = canvas.grab().toImage();
    const auto top_left = canvas.widget_position_for_document_point(layer_rect.topLeft());
    const auto end = canvas.widget_position_for_document_point(layer_rect.bottomRight() + QPoint(1, 1));
    // The ring: column top_left.x - 1 and end.x, row top_left.y - 1 and end.y.
    const std::array<std::pair<const char*, QRect>, 4> sides = {{
        {"top", QRect(QPoint(top_left.x() - 1, top_left.y() - 1), QPoint(end.x(), top_left.y() - 1))},
        {"bottom", QRect(QPoint(top_left.x() - 1, end.y()), QPoint(end.x(), end.y()))},
        {"left", QRect(QPoint(top_left.x() - 1, top_left.y() - 1), QPoint(top_left.x() - 1, end.y()))},
        {"right", QRect(QPoint(end.x(), top_left.y() - 1), QPoint(end.x(), end.y()))},
    }};
    for (const auto& [side, line] : sides) {
      const int length = line.width() * line.height();
      const int dark_pixels = count_pixels_close(image, line, dark, 24);
      const int blue_pixels = count_pixels_close(image, line, blue, 24);
      if (dark_pixels + blue_pixels != length || dark_pixels < length / 4 || blue_pixels < length / 4) {
        std::cerr << "ui_move_layer_outline zoom " << zoom << ' ' << side << ": " << dark_pixels << " dark + "
                  << blue_pixels << " blue of " << length << '\n';
      }
      // Every pixel on the line is the outline (no background shows through a
      // gap), and the dark line is there to contrast with the light grey.
      CHECK(dark_pixels + blue_pixels == length);
      CHECK(dark_pixels >= length / 4);
      CHECK(blue_pixels >= length / 4);
    }
    // The layer's own edge pixels stay uncovered.
    const QRect inner(top_left, end - QPoint(1, 1));
    for (const auto& edge : {QRect(inner.left(), inner.top(), inner.width(), 1),
                             QRect(inner.left(), inner.bottom(), inner.width(), 1),
                             QRect(inner.left(), inner.top(), 1, inner.height()),
                             QRect(inner.right(), inner.top(), 1, inner.height())}) {
      CHECK(count_pixels_close(image, edge, dark, 24) == 0);
      CHECK(count_pixels_close(image, edge, blue, 24) == 0);
    }

    // A 4x close-up of the layer and its ring for the artifact sheet.
    const auto crop = image.copy(QRect(top_left - QPoint(8, 8), end + QPoint(8, 8)));
    strips.push_back(crop.scaled(crop.size() * 4, Qt::IgnoreAspectRatio, Qt::FastTransformation));
  }
  save_stacked_artifact("ui_move_layer_outline_zooms", strips);
}

// A layer whose Move rect (opaque extent) has a transparent middle: two
// opaque squares at the rect's opposite corners.
patchy::LayerId add_hollow_layer(patchy::Document& document, const char* name, QRect first_square,
                                 QRect second_square) {
  auto pixels = solid_pixels(document.width(), document.height(), patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, first_square, QColor(20, 20, 20, 255));
  fill_pixel_rect(pixels, second_square, QColor(20, 20, 20, 255));
  patchy::Layer layer(document.allocate_layer_id(), name, std::move(pixels));
  const auto id = layer.id();
  layer.set_bounds(patchy::Rect{0, 0, document.width(), document.height()});
  document.add_layer(std::move(layer));
  return id;
}

void ui_move_tool_grabs_transparent_pixel_inside_layer_rect() {
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
  auto& background =
      document.add_pixel_layer("Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::set_layer_locks_position(background, true);  // counts as empty space
  const auto background_id = background.id();
  // Move rect (60,30)-(120,80); its middle is transparent.
  const auto sprite_id = add_hollow_layer(document, "Sprite", QRect(60, 30, 10, 10), QRect(110, 70, 10, 10));
  document.set_active_layer(background_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(true);
  canvas.set_show_transform_controls(false);
  canvas.set_snap_enabled(false);
  std::vector<patchy::LayerId> selected{background_id};
  canvas.set_selected_layer_ids(selected);
  canvas.set_layer_selection_requested_callback([&](std::vector<patchy::LayerId> ids, patchy::LayerId active) {
    selected = std::move(ids);
    if (selected.empty()) {
      document.clear_active_layer();
    } else {
      document.set_active_layer(active);
    }
    canvas.set_selected_layer_ids(selected);
  });
  int content_edits = 0;
  canvas.set_before_edit_callback([&](QString) { ++content_edits; });
  canvas.show();
  QApplication::processEvents();

  const QPoint transparent_inside(90, 55);
  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(transparent_inside), Qt::NoButton,
             Qt::NoButton);
  const auto hover = canvas.grab().toImage();
  const QColor outline_color(95, 170, 255);
  const QRect expected_outline(canvas.widget_position_for_document_point(QPoint(60, 30)),
                               canvas.widget_position_for_document_point(QPoint(120, 80)));
  CHECK(count_pixels_close(hover, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) > 20);

  const QPoint delta(12, 8);
  const auto start = canvas.widget_position_for_document_point(transparent_inside);
  const auto end = canvas.widget_position_for_document_point(transparent_inside + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(document.find_layer(sprite_id)->bounds().x == delta.x());
  CHECK(document.find_layer(sprite_id)->bounds().y == delta.y());
  CHECK(document.active_layer_id() == sprite_id);
  CHECK(content_edits == 1);

  // Outside every layer's rect a drag still draws the layer-selection
  // rectangle and moves nothing; catching nothing, it deselects.
  const auto blank_start = canvas.widget_position_for_document_point(QPoint(20, 100));
  const auto blank_end = canvas.widget_position_for_document_point(QPoint(30, 110));
  send_mouse(canvas, QEvent::MouseButtonPress, blank_start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, blank_end, Qt::NoButton, Qt::LeftButton);
  CHECK(canvas.pointer_gesture_active());
  send_mouse(canvas, QEvent::MouseButtonRelease, blank_end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(selected.empty());
  CHECK(!document.active_layer_id().has_value());
  CHECK(document.find_layer(sprite_id)->bounds().x == delta.x());
  CHECK(document.find_layer(sprite_id)->bounds().y == delta.y());
  CHECK(content_edits == 1);
}

void ui_move_tool_prefers_selected_layer_rect_over_topmost_rect() {
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
  auto& background =
      document.add_pixel_layer("Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::set_layer_locks_position(background, true);
  // Lower rect (40,30)-(110,90) sits entirely inside the upper rect (30,20)-(130,110).
  const auto lower_id = add_hollow_layer(document, "Lower", QRect(40, 30, 10, 10), QRect(100, 80, 10, 10));
  const auto upper_id = add_hollow_layer(document, "Upper", QRect(30, 20, 10, 10), QRect(120, 100, 10, 10));
  document.set_active_layer(lower_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(true);
  canvas.set_show_transform_controls(false);
  canvas.set_snap_enabled(false);
  std::vector<patchy::LayerId> selected{lower_id};
  // Build the argument in place. Copying `selected` into the by-value parameter
  // trips a GCC 13 -Warray-bounds false positive on the inlined vector copy.
  canvas.set_selected_layer_ids({lower_id});
  canvas.set_layer_selection_requested_callback([&](std::vector<patchy::LayerId> ids, patchy::LayerId active) {
    selected = std::move(ids);
    document.set_active_layer(active);
    canvas.set_selected_layer_ids(selected);
  });
  canvas.show();
  QApplication::processEvents();

  // Transparent in both layers, inside both rects: the selected layer wins.
  const QPoint overlap(75, 60);
  const QPoint delta(10, 6);
  const auto start = canvas.widget_position_for_document_point(overlap);
  const auto end = canvas.widget_position_for_document_point(overlap + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(document.find_layer(lower_id)->bounds().x == delta.x());
  CHECK(document.find_layer(lower_id)->bounds().y == delta.y());
  CHECK(document.find_layer(upper_id)->bounds().x == 0);
  CHECK(document.find_layer(upper_id)->bounds().y == 0);
  CHECK(selected == std::vector<patchy::LayerId>{lower_id});
}

void ui_move_tool_uses_text_rect_for_hit_and_hover() {
  patchy::Document document(220, 140, patchy::PixelFormat::rgba8());
  auto& background =
      document.add_pixel_layer("Background", solid_pixels(220, 140, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto background_id = background.id();

  auto pixels = solid_pixels(120, 48, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 32, 18), QColor(25, 25, 25, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Wide Label", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 36, 120, 48});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Wide Label";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  document.add_layer(std::move(text_layer));
  document.set_active_layer(background_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Move Text Rect"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  auto* text_item = require_layer_item(*layer_list, QStringLiteral("Text: Wide Label"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(background_item);
  background_item->setSelected(true);
  QApplication::processEvents();
  CHECK(background_item->isSelected());
  CHECK(!text_item->isSelected());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);

  const QPoint transparent_text_rect_point(138, 70);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(transparent_text_rect_point),
             Qt::NoButton, Qt::NoButton);
  QApplication::processEvents();

  const auto hover_image = canvas->grab().toImage();
  const QColor outline_color(95, 170, 255);
  const QRect expected_text_outline(canvas->widget_position_for_document_point(QPoint(40, 36)),
                                    canvas->widget_position_for_document_point(QPoint(160, 84)));
  CHECK(count_pixels_close(hover_image, expected_text_outline.normalized().adjusted(-2, -2, 2, 2), outline_color,
                           18) > 30);
  const QRect background_top_edge(canvas->widget_position_for_document_point(QPoint(0, 0)),
                                  canvas->widget_position_for_document_point(QPoint(220, 0)));
  CHECK(count_pixels_close(hover_image, background_top_edge.normalized().adjusted(-2, -2, 2, 2), outline_color,
                           18) < 6);

  const QPoint delta(14, 9);
  drag(*canvas, canvas->widget_position_for_document_point(transparent_text_rect_point),
       canvas->widget_position_for_document_point(transparent_text_rect_point + delta));
  QApplication::processEvents();

  text_item = require_layer_item(*layer_list, QStringLiteral("Text: Wide Label"));
  background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  CHECK(text_item->isSelected());
  CHECK(!background_item->isSelected());
  const auto moved_text = canvas->active_layer_document_rect();
  CHECK(moved_text.has_value());
  CHECK(moved_text->topLeft() == QPoint(40, 36) + delta);
  CHECK(moved_text->size() == QSize(120, 48));
  save_widget_artifact("ui_move_text_rect_hit_hover", window);
}

void ui_move_transform_controls_do_not_block_auto_select_hover() {
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());
  auto& background =
      document.add_pixel_layer("Background", solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto background_id = background.id();

  auto pixels = solid_pixels(180, 120, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(70, 40, 20, 14), QColor(25, 25, 25, 255));
  patchy::Layer hover_layer(document.allocate_layer_id(), "Hover Target", std::move(pixels));
  hover_layer.set_bounds(patchy::Rect{0, 0, 180, 120});
  document.add_layer(std::move(hover_layer));
  document.set_active_layer(background_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 360);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_auto_select_layer(true);
  canvas.set_show_transform_controls(true);
  canvas.show();
  QApplication::processEvents();

  const QColor outline_color(95, 170, 255);
  const QRect expected_outline(canvas.widget_position_for_document_point(QPoint(70, 40)),
                               canvas.widget_position_for_document_point(QPoint(90, 54)));
  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(75, 45)), Qt::NoButton,
             Qt::NoButton);
  const auto highlighted = canvas.grab().toImage();
  CHECK(count_pixels_close(highlighted, expected_outline.normalized().adjusted(-2, -2, 2, 2), outline_color, 18) >
        20);

  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(20, 20)), Qt::NoButton,
             Qt::NoButton);
  const auto active_background_hover = canvas.grab().toImage();
  CHECK(count_pixels_close(active_background_hover, expected_outline.normalized().adjusted(-2, -2, 2, 2),
                           outline_color, 18) < 6);

  canvas.set_auto_select_layer(false);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(QPoint(75, 45)), Qt::NoButton,
             Qt::NoButton);
  const auto auto_select_disabled = canvas.grab().toImage();
  CHECK(count_pixels_close(auto_select_disabled, expected_outline.normalized().adjusted(-2, -2, 2, 2),
                           outline_color, 18) < 6);
}

void ui_move_transform_handles_drag_past_canvas_edge() {
  // A layer larger than the document leaves its Move-tool transform handles
  // hanging outside the canvas. Pressing such an off-canvas handle must still
  // begin a transform drag. Previously the document-bounds guard in the press
  // handler discarded the event, so the handles showed the resize cursor on
  // hover but could not actually be grabbed once they passed the canvas edge.
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer oversized(document.allocate_layer_id(), "Oversized",
                          solid_pixels(200, 160, patchy::PixelFormat::rgba8(), QColor(40, 120, 220)));
  oversized.set_bounds(patchy::Rect{-40, -30, 200, 160});  // extends past every canvas edge
  const auto oversized_id = oversized.id();
  document.add_layer(std::move(oversized));
  document.set_active_layer(oversized_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(640, 480);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(true);
  canvas.set_selected_layer_ids({oversized_id});
  canvas.show();
  QApplication::processEvents();

  // Bottom-right resize handle lives at document (160, 130) — past the 120x90
  // canvas on both axes.
  const auto handle_point = canvas.widget_position_for_document_point(QPoint(160, 130));

  // Hovering an off-canvas handle still shows the resize cursor.
  send_mouse(canvas, QEvent::MouseMove, handle_point, Qt::NoButton, Qt::NoButton);
  CHECK(canvas.cursor().shape() == Qt::SizeFDiagCursor);

  // Pressing it must start a transform drag rather than being discarded.
  CHECK(!canvas.free_transform_active());
  send_mouse(canvas, QEvent::MouseButtonPress, handle_point, Qt::LeftButton, Qt::LeftButton);
  CHECK(canvas.free_transform_active());

  send_mouse(canvas, QEvent::MouseButtonRelease, handle_point, Qt::LeftButton, Qt::NoButton);
}

void ui_move_tool_moves_selected_folder_tree() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Move Folder", patchy::LayerKind::Group);
  auto red = patchy::Layer(document.allocate_layer_id(), "Red Child",
                              solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  red.set_bounds(patchy::Rect{20, 20, 10, 10});
  folder.add_child(std::move(red));

  patchy::Layer nested_folder(document.allocate_layer_id(), "Nested Move Folder", patchy::LayerKind::Group);
  auto blue = patchy::Layer(document.allocate_layer_id(), "Blue Grandchild",
                               solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  blue.set_bounds(patchy::Rect{50, 20, 10, 10});
  nested_folder.add_child(std::move(blue));
  folder.add_child(std::move(nested_folder));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Move Folder Tree"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(230, 30, 30), 20));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(20, 90, 240), 20));

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Move Folder"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(folder_item);
  folder_item->setSelected(true);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() == 1);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  // The moved tree passes within 8 px of the document center; this test is
  // about folder movement, not snapping (docs/alignment.md).
  canvas->set_snap_enabled(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(80, 60));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(18, 12), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(18, 12), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(*canvas, QPoint(42, 36)), QColor(230, 30, 30), 35));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(72, 36)), QColor(20, 90, 240), 35));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(Qt::white), 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(Qt::white), 12));
  CHECK(folder_item->isSelected());
  save_widget_artifact("ui_move_selected_folder_tree", window);
}

void ui_move_tool_moves_selected_masked_folder_tree() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Masked Folder", patchy::LayerKind::Group);
  auto red = patchy::Layer(document.allocate_layer_id(), "Masked Red",
                           solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  red.set_bounds(patchy::Rect{20, 20, 10, 10});
  patchy::PixelBuffer red_mask(10, 10, patchy::PixelFormat::gray8());
  red_mask.clear(255);
  red.set_mask(patchy::LayerMask{patchy::Rect{20, 20, 10, 10}, std::move(red_mask), 0, false});
  folder.add_child(std::move(red));

  patchy::Layer nested_folder(document.allocate_layer_id(), "Nested Masked Folder", patchy::LayerKind::Group);
  auto blue = patchy::Layer(document.allocate_layer_id(), "Masked Blue",
                            solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(20, 90, 240)));
  blue.set_bounds(patchy::Rect{50, 20, 10, 10});
  patchy::PixelBuffer blue_mask(10, 10, patchy::PixelFormat::gray8());
  blue_mask.clear(255);
  blue.set_mask(patchy::LayerMask{patchy::Rect{50, 20, 10, 10}, std::move(blue_mask), 0, false});
  nested_folder.add_child(std::move(blue));
  folder.add_child(std::move(nested_folder));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Move Masked Folder Tree"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Masked Folder"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(folder_item);
  folder_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  // The moved tree passes within 8 px of the document center; this test is
  // about folder movement, not snapping (docs/alignment.md).
  canvas->set_snap_enabled(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(80, 60));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(18, 12), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(18, 12), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(color_close(canvas_pixel(*canvas, QPoint(42, 36)), QColor(230, 30, 30), 35));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(72, 36)), QColor(20, 90, 240), 35));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 24)), QColor(Qt::white), 12));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(54, 24)), QColor(Qt::white), 12));
  save_widget_artifact("ui_move_selected_masked_folder_tree", window);
}

void ui_move_preview_clears_transparent_trails_and_keeps_layer_styles() {
  patchy::Document document(180, 120, patchy::PixelFormat::rgba8());

  patchy::PixelBuffer gradient_pixels(16, 16, patchy::PixelFormat::rgba8());
  gradient_pixels.clear(0);
  for (std::int32_t y = 0; y < gradient_pixels.height(); ++y) {
    for (std::int32_t x = 0; x < gradient_pixels.width(); ++x) {
      auto* px = gradient_pixels.pixel(x, y);
      px[0] = 210;
      px[1] = 20;
      px[2] = 20;
      px[3] = 255;
    }
  }
  patchy::Layer gradient_layer(document.allocate_layer_id(), "Gradient Move", std::move(gradient_pixels));
  gradient_layer.set_bounds(patchy::Rect{20, 30, 16, 16});
  patchy::LayerGradientFill gradient_fill;
  gradient_fill.enabled = true;
  gradient_fill.blend_mode = patchy::BlendMode::Normal;
  gradient_fill.opacity = 1.0F;
  gradient_fill.gradient.color_stops.push_back(patchy::GradientColorStop{0.0F, patchy::RgbColor{30, 210, 80}});
  gradient_fill.gradient.color_stops.push_back(patchy::GradientColorStop{1.0F, patchy::RgbColor{30, 210, 80}});
  gradient_layer.layer_style().gradient_fills.push_back(gradient_fill);
  document.add_layer(std::move(gradient_layer));

  patchy::PixelBuffer color_pixels(16, 16, patchy::PixelFormat::rgba8());
  color_pixels.clear(0);
  for (std::int32_t y = 0; y < color_pixels.height(); ++y) {
    for (std::int32_t x = 0; x < color_pixels.width(); ++x) {
      auto* px = color_pixels.pixel(x, y);
      px[0] = 210;
      px[1] = 20;
      px[2] = 20;
      px[3] = 255;
    }
  }
  patchy::Layer color_layer(document.allocate_layer_id(), "Color Move", std::move(color_pixels));
  color_layer.set_bounds(patchy::Rect{20, 60, 16, 16});
  patchy::LayerColorOverlay overlay;
  overlay.enabled = true;
  overlay.blend_mode = patchy::BlendMode::Normal;
  overlay.color = patchy::RgbColor{40, 90, 235};
  overlay.opacity = 1.0F;
  color_layer.layer_style().color_overlays.push_back(overlay);
  document.add_layer(std::move(color_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Move Style Cache"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* gradient_item = require_layer_item(*layer_list, QStringLiteral("Gradient Move"));
  auto* color_item = require_layer_item(*layer_list, QStringLiteral("Color Move"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(color_item);
  color_item->setSelected(true);
  gradient_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  const auto start = canvas->widget_position_for_document_point(QPoint(24, 34));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(60, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  CHECK(!color_close(canvas_pixel(*canvas, QPoint(54, 34)), QColor(30, 210, 80), 45));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(84, 34)), QColor(30, 210, 80), 45));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(84, 64)), QColor(40, 90, 235), 45));

  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(60, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(!color_close(canvas_pixel(*canvas, QPoint(24, 34)), QColor(210, 20, 20), 35));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(84, 34)), QColor(30, 210, 80), 45));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(84, 64)), QColor(40, 90, 235), 45));
  save_widget_artifact("ui_move_preview_style_cache", window);
}

void ui_move_preview_leaves_no_trail_when_zoomed_out() {
  patchy::Document document(240, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(240, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Zoomed Move",
                      solid_pixels(60, 60, patchy::PixelFormat::rgba8(), QColor(255, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{40, 50, 60, 60});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  // Zoom < 1.0 exercises the smooth-downscaled display path, where the moving
  // layer would otherwise bleed past its bounds in the base image and leave a
  // residual outline at the drag-start position.
  canvas.set_zoom(0.37);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  // Drag the layer far enough that its original footprint no longer overlaps
  // its destination. Once the layer has moved away, its original location must
  // show only the (white) background: no residual layer pixels and no faint
  // rectangular seam where the original bounds used to be.
  const QPoint origin(70, 80);
  const QPoint move_delta(90, 60);
  const auto start = canvas.widget_position_for_document_point(origin);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(origin + move_delta), Qt::NoButton,
             Qt::LeftButton);
  QApplication::processEvents();

  const auto preview = canvas.grab().toImage();
  // grab() honours the device pixel ratio, so convert logical widget points to
  // device pixels before sampling (otherwise HiDPI runs sample the wrong spot).
  const auto dpr = preview.devicePixelRatio();
  const auto device_point = [dpr](QPoint widget_point) {
    return QPoint(static_cast<int>(std::lround(widget_point.x() * dpr)),
                  static_cast<int>(std::lround(widget_point.y() * dpr)));
  };
  int trail_pixels = 0;
  const QRect original_region(40 - 3, 50 - 3, 60 + 6, 60 + 6);
  for (int y = original_region.top(); y <= original_region.bottom(); ++y) {
    for (int x = original_region.left(); x <= original_region.right(); ++x) {
      const auto sample = device_point(canvas.widget_position_for_document_point(QPoint(x, y)));
      if (!preview.rect().contains(sample)) {
        continue;
      }
      if (!color_close(preview.pixelColor(sample), QColor(Qt::white), 24)) {
        ++trail_pixels;
      }
    }
  }
  if (trail_pixels != 0) {
    ensure_artifact_dir();
    CHECK(preview.save(QStringLiteral("test-artifacts/ui_move_preview_zoomed_ghost.png")));
    std::cerr << "ui_move_preview_leaves_no_trail_when_zoomed_out trail_pixels=" << trail_pixels << '\n';
  }
  CHECK(trail_pixels == 0);

  // The moved layer should still be visible at its destination.
  const auto destination_sample = device_point(canvas.widget_position_for_document_point(origin + move_delta));
  CHECK(color_close(preview.pixelColor(destination_sample), QColor(255, 40, 40), 60));

  send_mouse(canvas, QEvent::MouseButtonRelease, canvas.widget_position_for_document_point(origin + move_delta),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

void ui_move_preview_mid_drag_partial_repaint_matches_full_preview() {
  patchy::Document document(220, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(220, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::PixelBuffer pixels(64, 46, patchy::PixelFormat::rgba8());
  pixels.clear(0);
  fill_pixel_rect(pixels, QRect(10, 8, 42, 27), QColor(35, 105, 225, 235));
  fill_pixel_rect(pixels, QRect(20, 17, 18, 10), QColor(240, 80, 45, 230));
  patchy::Layer layer(document.allocate_layer_id(), "Mid Drag Preview", std::move(pixels));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{54, 45, 64, 46});
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.distance = 8.0F;
  shadow.size = 5.0F;
  shadow.opacity = 0.5F;
  shadow.color = patchy::RgbColor{0, 0, 0};
  layer.layer_style().drop_shadows.push_back(shadow);
  patchy::LayerOuterGlow glow;
  glow.enabled = true;
  glow.size = 5.0F;
  glow.opacity = 0.35F;
  glow.color = patchy::RgbColor{255, 225, 80};
  layer.layer_style().outer_glows.push_back(glow);
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(500, 360);
  canvas.set_document(&document);
  canvas.set_zoom(1.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  PaintRegionRecorder recorder(&canvas);
  canvas.installEventFilter(&recorder);
  auto render_without_recording = [&]() {
    recorder.set_recording(false);
    auto image = render_widget_image(canvas);
    recorder.set_recording(true);
    return image;
  };

  const auto start = canvas.widget_position_for_document_point(QPoint(76, 62));
  const QPoint first_delta(34, 16);
  const QPoint second_delta(62, 31);

  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  recorder.reset();
  send_mouse(canvas, QEvent::MouseMove,
             canvas.widget_position_for_document_point(QPoint(76, 62) + first_delta), Qt::NoButton, Qt::LeftButton);
  auto first_region = recorder.region();
  CHECK(!first_region.isEmpty());

  recorder.reset();
  send_mouse(canvas, QEvent::MouseMove,
             canvas.widget_position_for_document_point(QPoint(76, 62) + second_delta), Qt::NoButton, Qt::LeftButton);
  auto second_region = recorder.region();
  CHECK(!second_region.isEmpty());
  const auto original_probe = canvas.widget_position_for_document_point(QPoint(54, 45));
  CHECK(second_region.contains(original_probe));
  const auto backing = grab_widget_window_image(canvas);
  const auto full_mid_drag = render_without_recording();
  const auto matches_full_mid_drag = images_equal_rgba(backing, full_mid_drag);
  if (!matches_full_mid_drag) {
    ensure_artifact_dir();
    CHECK(backing.save(QStringLiteral("test-artifacts/ui_move_preview_mid_drag_partial_backing.png")));
    CHECK(full_mid_drag.save(QStringLiteral("test-artifacts/ui_move_preview_mid_drag_partial_full.png")));
    if (const auto mismatch = image_mismatch_bounds_rgba(backing, full_mid_drag); mismatch.has_value()) {
      std::cerr << "ui_move_preview_mid_drag_partial_repaint mismatch bounds "
                << mismatch->x() << "," << mismatch->y() << "," << mismatch->width() << ","
                << mismatch->height() << '\n';
    }
  }
  CHECK(matches_full_mid_drag);

  send_mouse(canvas, QEvent::MouseButtonRelease,
             canvas.widget_position_for_document_point(QPoint(76, 62) + second_delta), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  ensure_artifact_dir();
  CHECK(backing.save(QStringLiteral("test-artifacts/ui_move_preview_mid_drag_partial_repaint.png")));
}

void ui_dirty_region_move_preview_matches_force_refresh() {
  patchy::Document document(180, 130, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(180, 130, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::PixelBuffer pixels(44, 34, patchy::PixelFormat::rgba8());
  pixels.clear(0);
  fill_pixel_rect(pixels, QRect(8, 7, 25, 18), QColor(20, 90, 235, 230));
  patchy::Layer layer(document.allocate_layer_id(), "Styled Transparent Move", std::move(pixels));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{42, 38, 44, 34});
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.distance = 7.0F;
  shadow.size = 5.0F;
  shadow.opacity = 0.55F;
  shadow.color = patchy::RgbColor{0, 0, 0};
  layer.layer_style().drop_shadows.push_back(shadow);
  patchy::LayerOuterGlow glow;
  glow.enabled = true;
  glow.size = 6.0F;
  glow.opacity = 0.45F;
  glow.color = patchy::RgbColor{255, 220, 80};
  layer.layer_style().outer_glows.push_back(glow);
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.size = 3.0F;
  stroke.opacity = 1.0F;
  stroke.color = patchy::RgbColor{30, 30, 35};
  layer.layer_style().strokes.push_back(stroke);
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 390);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const QPoint delta(24, 10);
  const auto start = canvas.widget_position_for_document_point(QPoint(55, 50));
  const auto end = canvas.widget_position_for_document_point(QPoint(55, 50) + delta);
  const auto before = canvas.render_cache_diagnostics();
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto after_move = canvas.render_cache_diagnostics();
  CHECK(after_move.full_refreshes == before.full_refreshes);
  CHECK(after_move.move_precommit_patches == before.move_precommit_patches + 1);
  CHECK(after_move.move_preview_patch_reuses == before.move_preview_patch_reuses + 1);

  const auto dirty_rendered = canvas.grab().toImage();
  canvas.force_refresh();
  QApplication::processEvents();
  const auto forced = canvas.grab().toImage();
  CHECK(images_equal_rgba(dirty_rendered, forced));
  CHECK(color_close(canvas_pixel(canvas, QPoint(55, 50)), QColor(Qt::white), 12));
  CHECK(!color_close(canvas_pixel(canvas, QPoint(55, 50) + delta), QColor(Qt::white), 20));
  save_widget_artifact("ui_dirty_region_move_preview_force_refresh", canvas);
}

void ui_processing_overlay_animates_for_slow_dirty_render() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Nudge Me",
                      solid_pixels(24, 22, patchy::PixelFormat::rgba8(), QColor(230, 40, 35, 255)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{30, 28, 24, 22});
  document.add_layer(std::move(layer));
  document.set_active_layer(layer_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(360, 260);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();
  canvas.force_refresh();
  QApplication::processEvents();

  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  EnvironmentVariableRestorer restore_min_pixels("PATCHY_PROCESSING_OVERLAY_MIN_PIXELS");
  EnvironmentVariableRestorer restore_test_delay("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("260"));

  const auto before = canvas.render_cache_diagnostics();
  send_key(canvas, Qt::Key_Right);
  const auto after = canvas.render_cache_diagnostics();

  CHECK(after.processing_overlays_shown == before.processing_overlays_shown + 1);
  CHECK(after.processing_overlay_frames > before.processing_overlay_frames);
  CHECK(!canvas.processing_overlay_visible());
  CHECK(color_close(canvas_pixel(canvas, QPoint(31, 39)), QColor(230, 40, 35), 3));
  CHECK(color_close(canvas_pixel(canvas, QPoint(30, 39)), QColor(Qt::white), 3));
}

void ui_processing_overlay_stays_top_aligned_without_dimming_canvas() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgba8(),
                                                      QColor(88, 196, 128)));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(420, 320);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.show();
  QApplication::processEvents();
  canvas.force_refresh();
  QApplication::processEvents();

  const auto baseline = canvas.grab().toImage();
  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));

  canvas.begin_processing_operation();
  canvas.tick_processing_operation();
  QApplication::processEvents();

  CHECK(canvas.processing_overlay_visible());
  const auto with_overlay = canvas.grab().toImage();
  const auto mismatch = image_mismatch_bounds_rgba(baseline, with_overlay);
  CHECK(mismatch.has_value());
  CHECK(mismatch->top() <= 24);
  CHECK(mismatch->bottom() < 100);

  const auto lower_document_sample = canvas.widget_position_for_document_point(QPoint(80, 100));
  CHECK(with_overlay.rect().contains(lower_document_sample));
  CHECK(color_close(with_overlay.pixelColor(lower_document_sample),
                    baseline.pixelColor(lower_document_sample), 0));

  canvas.end_processing_operation();
  QApplication::processEvents();
  CHECK(!canvas.processing_overlay_visible());
}

void ui_brush_family_strokes_do_not_trigger_processing_overlay() {
  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));

  const auto exercise_tool = [](patchy::ui::CanvasTool tool) {
    patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
    auto& layer = document.add_pixel_layer("Paint", solid_pixels(120, 90, patchy::PixelFormat::rgba8(),
                                                                 QColor(Qt::white)));
    document.set_active_layer(layer.id());

    patchy::ui::CanvasWidget canvas;
    canvas.resize(360, 260);
    canvas.set_document(&document);
    canvas.set_zoom(2.0);
    canvas.set_tool(tool);
    canvas.set_primary_color(QColor(20, 20, 20));
    canvas.set_brush_size(12);
    canvas.set_brush_opacity(100);
    canvas.set_brush_softness(20);
    canvas.show();
    QApplication::processEvents();
    canvas.force_refresh();
    QApplication::processEvents();

    if (tool == patchy::ui::CanvasTool::Clone) {
      const auto source = canvas.widget_position_for_document_point(QPoint(28, 28));
      send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
      send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
      QApplication::processEvents();
    }

    const auto before = canvas.render_cache_diagnostics();
    const auto start = canvas.widget_position_for_document_point(QPoint(40, 44));
    const auto end = canvas.widget_position_for_document_point(QPoint(76, 44));
    send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    CHECK(!canvas.processing_operation_active());
    CHECK(!canvas.processing_overlay_visible());

    send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    CHECK(!canvas.processing_operation_active());
    CHECK(!canvas.processing_overlay_visible());

    send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    const auto after = canvas.render_cache_diagnostics();
    CHECK(after.processing_overlays_shown == before.processing_overlays_shown);
    CHECK(!canvas.processing_overlay_visible());
  };

  exercise_tool(patchy::ui::CanvasTool::Brush);
  exercise_tool(patchy::ui::CanvasTool::Eraser);
  exercise_tool(patchy::ui::CanvasTool::Smudge);
  exercise_tool(patchy::ui::CanvasTool::Clone);
}

void ui_processing_overlay_animates_for_slow_nudge_undo_snapshot() {
  patchy::Document document(96, 72, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(96, 72, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Nudge Snapshot",
                      solid_pixels(18, 16, patchy::PixelFormat::rgba8(), QColor(35, 185, 90, 255)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{24, 22, 18, 16});
  document.add_layer(std::move(layer));
  document.set_active_layer(layer_id);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Nudge Snapshot Processing"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  canvas->set_show_transform_controls(false);
  canvas->force_refresh();
  QApplication::processEvents();

  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  EnvironmentVariableRestorer restore_undo_delay("PATCHY_UNDO_SNAPSHOT_TEST_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));
  qputenv("PATCHY_UNDO_SNAPSHOT_TEST_DELAY_MS", QByteArray("240"));

  const auto before = canvas->render_cache_diagnostics();
  send_key(*canvas, Qt::Key_Right);
  const auto after = canvas->render_cache_diagnostics();

  CHECK(after.processing_overlays_shown == before.processing_overlays_shown + 1);
  CHECK(after.processing_overlay_frames > before.processing_overlay_frames);
  CHECK(!canvas->processing_overlay_visible());
  CHECK(color_close(canvas_pixel(*canvas, QPoint(25, 30)), QColor(35, 185, 90), 3));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(24, 30)), QColor(Qt::white), 3));
}

void ui_processing_overlay_is_visible_before_slow_move_commit_callback() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Commit Wait",
                      solid_pixels(28, 24, patchy::PixelFormat::rgba8(), QColor(45, 130, 230, 255)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{32, 30, 28, 24});
  document.add_layer(std::move(layer));
  document.set_active_layer(layer_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(360, 260);
  canvas.set_document(&document);
  canvas.set_zoom(2.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();
  canvas.force_refresh();
  QApplication::processEvents();

  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  EnvironmentVariableRestorer restore_min_pixels("PATCHY_PROCESSING_OVERLAY_MIN_PIXELS");
  qputenv("PATCHY_PROCESSING_OVERLAY_MIN_PIXELS", QByteArray("0"));
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));

  bool saw_processing_during_commit_callback = false;
  canvas.set_before_edit_callback([&](QString) {
    saw_processing_during_commit_callback = canvas.processing_overlay_visible();
  });

  const auto before = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(40, 38));
  const auto end = canvas.widget_position_for_document_point(QPoint(46, 38));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto after = canvas.render_cache_diagnostics();

  CHECK(saw_processing_during_commit_callback);
  CHECK(after.processing_overlays_shown == before.processing_overlays_shown + 1);
  CHECK(!canvas.processing_overlay_visible());
  CHECK(color_close(canvas_pixel(canvas, QPoint(64, 38)), QColor(45, 130, 230), 3));
  CHECK(color_close(canvas_pixel(canvas, QPoint(34, 38)), QColor(Qt::white), 3));
}

void ui_processing_overlay_ticks_during_filter_apply() {
  auto&& [window, canvas] = ShownWindowFixture{};

  canvas->set_primary_color(QColor(30, 120, 220));
  require_action(window, "layerFillForegroundAction")->trigger();
  QApplication::processEvents();
  canvas->force_refresh();
  QApplication::processEvents();

  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));

  const auto before = canvas->render_cache_diagnostics();
  accept_filter_dialog({{QStringLiteral("filterStrengthSpin"), 150}});
  require_action(window, "filterAction_patchy_filters_edge_detect")->trigger();
  QApplication::processEvents();
  const auto after = canvas->render_cache_diagnostics();

  CHECK(after.processing_overlays_shown > before.processing_overlays_shown);
  CHECK(!canvas->processing_overlay_visible());
  CHECK(!color_close(canvas_pixel(*canvas, QPoint(40, 40)), QColor(30, 120, 220), 8));
}

void ui_processing_overlay_ticks_during_fill_tool_loop() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgba8());
  patchy::Layer layer(document.allocate_layer_id(), "Fill Target",
                      solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto layer_id = layer.id();
  document.add_layer(std::move(layer));
  document.set_active_layer(layer_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(380, 300);
  canvas.set_document(&document);
  canvas.set_zoom(1.5);
  canvas.set_tool(patchy::ui::CanvasTool::Fill);
  canvas.set_primary_color(QColor(210, 45, 80));
  canvas.show();
  QApplication::processEvents();
  canvas.force_refresh();
  QApplication::processEvents();

  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));

  const auto before = canvas.render_cache_diagnostics();
  const auto click = canvas.widget_position_for_document_point(QPoint(40, 40));
  send_mouse(canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto after = canvas.render_cache_diagnostics();

  CHECK(after.processing_overlays_shown > before.processing_overlays_shown);
  CHECK(!canvas.processing_overlay_visible());
  CHECK(color_close(canvas_pixel(canvas, QPoint(40, 40)), QColor(210, 45, 80), 3));
}

void ui_layer_style_cache_invalidates_after_pixel_mutation() {
  patchy::Document document(80, 60, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(80, 60, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Cached Stroke",
                      solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{20, 15, 20, 20});
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.blend_mode = patchy::BlendMode::Normal;
  stroke.color = patchy::RgbColor{40, 180, 80};
  stroke.opacity = 1.0F;
  stroke.size = 2.0F;
  layer.layer_style().strokes.push_back(stroke);
  document.add_layer(std::move(layer));

  const auto first = patchy::ui::qimage_from_document(document, true);
  CHECK(color_close(first.pixelColor(30, 25), QColor(220, 40, 40), 2));
  const auto cached = patchy::ui::qimage_from_document(document, true);
  CHECK(color_close(cached.pixelColor(30, 25), QColor(220, 40, 40), 2));

  auto* editable_layer = document.find_layer(layer_id);
  CHECK(editable_layer != nullptr);
  auto* center = editable_layer->pixels().pixel(10, 10);
  center[0] = 35;
  center[1] = 95;
  center[2] = 235;
  center[3] = 255;

  const auto updated = patchy::ui::qimage_from_document(document, true);
  CHECK(color_close(updated.pixelColor(30, 25), QColor(35, 95, 235), 2));
  CHECK(color_close(updated.pixelColor(18, 15), QColor(40, 180, 80), 2));
}

void ui_move_expensive_styled_layer_uses_proxy_until_release() {
  patchy::Document document(1500, 1300, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1500, 1300, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Large Styled Move",
                      solid_pixels(1000, 1000, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{100, 100, 1000, 1000});
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.blend_mode = patchy::BlendMode::Normal;
  stroke.color = patchy::RgbColor{40, 180, 80};
  stroke.opacity = 1.0F;
  stroke.size = 2.0F;
  layer.layer_style().strokes.push_back(stroke);
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(900, 720);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const QPoint delta(300, 0);
  const QPoint old_only_point(150, 500);
  const QPoint moved_only_point(1250, 500);
  CHECK(color_close(canvas_pixel(canvas, old_only_point), QColor(20, 90, 235), 45));
  const auto before_release_stats = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(150, 150));
  const auto end = canvas.widget_position_for_document_point(QPoint(150, 150) + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  // The proxy latch shows the actual content translating: the vacated area
  // reads from the base cache (white) and the new position blits the snapshot.
  const auto mid_drag_stats = canvas.render_cache_diagnostics();
  CHECK(mid_drag_stats.move_proxy_previews == before_release_stats.move_proxy_previews + 1);
  CHECK(mid_drag_stats.move_outline_previews == before_release_stats.move_outline_previews);
  CHECK(color_close(canvas_pixel(canvas, old_only_point), QColor(Qt::white), 45));
  CHECK(color_close(canvas_pixel(canvas, moved_only_point), QColor(20, 90, 235), 45));

  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  // A styled release defers its accurate patches behind the held preview
  // frame (September 2026): the moved content is already in place on screen,
  // and the precommit-patch counter lands with the worker's result.
  const auto released_stats = canvas.render_cache_diagnostics();
  CHECK(released_stats.move_deferred_commits == before_release_stats.move_deferred_commits + 1);
  CHECK(color_close(canvas_pixel(canvas, moved_only_point), QColor(20, 90, 235), 45));
  CHECK(color_close(canvas_pixel(canvas, old_only_point), QColor(Qt::white), 45));
  const auto settle_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (!canvas.render_settled() && std::chrono::steady_clock::now() < settle_deadline) {
    QApplication::processEvents();
  }
  CHECK(canvas.render_settled());
  const auto after_release_stats = canvas.render_cache_diagnostics();
  CHECK(after_release_stats.full_refreshes == before_release_stats.full_refreshes);
  CHECK(after_release_stats.move_precommit_patches == before_release_stats.move_precommit_patches + 1);
  CHECK(after_release_stats.move_preview_patch_reuses == before_release_stats.move_preview_patch_reuses);
  CHECK(color_close(canvas_pixel(canvas, moved_only_point), QColor(20, 90, 235), 45));
  CHECK(color_close(canvas_pixel(canvas, old_only_point), QColor(Qt::white), 45));
  save_widget_artifact("ui_move_expensive_style_proxy", canvas);
}

// A style on the dragged FOLDER (not on any leaf) must count as expensive:
// the folder's silhouette and exterior effects re-render for every preview
// patch, so the styled proxy threshold has to see it even though the move
// machinery flattens the folder to its leaves.
void ui_move_styled_folder_drag_uses_proxy_preview() {
  patchy::Document document(1500, 1300, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1500, 1300, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Styled Folder", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.opacity = 1.0F;
  shadow.distance = 0.0F;
  shadow.size = 8.0F;
  folder.layer_style().drop_shadows.push_back(shadow);
  patchy::Layer child(document.allocate_layer_id(), "Plain Child",
                      solid_pixels(1000, 1000, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  child.set_bounds(patchy::Rect{100, 100, 1000, 1000});
  folder.add_child(std::move(child));
  document.add_layer(std::move(folder));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(900, 720);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({folder_id});
  canvas.show();
  QApplication::processEvents();

  const QPoint delta(300, 0);
  const QPoint old_only_point(150, 500);
  const QPoint moved_only_point(1250, 500);
  const auto before_stats = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(150, 150));
  const auto end = canvas.widget_position_for_document_point(QPoint(150, 150) + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  // Latching proves the ancestor detection; the blit shows the moved content.
  const auto mid_drag_stats = canvas.render_cache_diagnostics();
  CHECK(mid_drag_stats.move_proxy_previews == before_stats.move_proxy_previews + 1);
  CHECK(mid_drag_stats.move_outline_previews == before_stats.move_outline_previews);
  CHECK(color_close(canvas_pixel(canvas, moved_only_point), QColor(20, 90, 235), 45));
  CHECK(color_close(canvas_pixel(canvas, old_only_point), QColor(Qt::white), 45));

  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, moved_only_point), QColor(20, 90, 235), 45));
  CHECK(color_close(canvas_pixel(canvas, old_only_point), QColor(Qt::white), 45));
  save_widget_artifact("ui_move_styled_folder_proxy", canvas);
}

// Dragging a stack of overlapping layers costs one composite per layer per
// preview patch, so the proxy threshold sums the per-layer areas instead of
// taking their (small) shared bounding box.
void ui_move_overlapping_stack_drag_uses_proxy_preview() {
  patchy::Document document(1300, 950, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1300, 950, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  std::vector<patchy::LayerId> stack_ids;
  for (int index = 0; index < 6; ++index) {
    patchy::Layer layer(document.allocate_layer_id(), "Stack Layer",
                        solid_pixels(900, 800, patchy::PixelFormat::rgba8(), QColor(200, 60, 40)));
    layer.set_bounds(patchy::Rect{150, 80, 900, 800});
    stack_ids.push_back(layer.id());
    document.add_layer(std::move(layer));
  }

  patchy::ui::CanvasWidget canvas;
  canvas.resize(900, 720);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids(stack_ids);
  canvas.show();
  QApplication::processEvents();

  const QPoint delta(220, 0);
  const auto before_stats = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(200, 200));
  const auto end = canvas.widget_position_for_document_point(QPoint(200, 200) + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  const auto mid_drag_stats = canvas.render_cache_diagnostics();
  CHECK(mid_drag_stats.move_proxy_previews == before_stats.move_proxy_previews + 1);
  CHECK(mid_drag_stats.move_outline_previews == before_stats.move_outline_previews);
  CHECK(color_close(canvas_pixel(canvas, QPoint(1200, 400)), QColor(200, 60, 40), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(200, 400)), QColor(Qt::white), 45));

  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, QPoint(1200, 400)), QColor(200, 60, 40), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(200, 400)), QColor(Qt::white), 45));
  save_widget_artifact("ui_move_overlapping_stack_proxy", canvas);
}

// A live (sub-threshold) drag of a styled folder must repaint the folder's
// shadow spill around the vacated position: the preview/commit patch regions
// pad each leaf by its styled ancestors' SUMMED padding (the outer group's
// shadow blurs the inner group's already-shadowed silhouette, so the spill
// reaches farther than either style alone).
void ui_move_styled_folder_live_preview_clears_shadow_trail() {
  patchy::Document document(220, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(220, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer outer(document.allocate_layer_id(), "Outer Styled Folder", patchy::LayerKind::Group);
  const auto outer_id = outer.id();
  patchy::LayerDropShadow outer_shadow;
  outer_shadow.enabled = true;
  outer_shadow.opacity = 1.0F;
  outer_shadow.distance = 0.0F;
  outer_shadow.spread = 0.8F;
  outer_shadow.size = 12.0F;
  outer.layer_style().drop_shadows.push_back(outer_shadow);

  patchy::Layer inner(document.allocate_layer_id(), "Inner Styled Folder", patchy::LayerKind::Group);
  patchy::LayerDropShadow inner_shadow;
  inner_shadow.enabled = true;
  inner_shadow.opacity = 1.0F;
  inner_shadow.angle_degrees = 180.0F;  // hard offset straight to the +x side
  inner_shadow.distance = 10.0F;
  inner_shadow.spread = 0.8F;
  inner_shadow.size = 2.0F;
  inner.layer_style().drop_shadows.push_back(inner_shadow);

  patchy::Layer child(document.allocate_layer_id(), "Shadowed Child",
                      solid_pixels(24, 24, patchy::PixelFormat::rgba8(), QColor(230, 30, 30)));
  child.set_bounds(patchy::Rect{60, 70, 24, 24});
  inner.add_child(std::move(child));
  outer.add_child(std::move(inner));
  document.add_layer(std::move(outer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(1.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({outer_id});
  canvas.show();
  QApplication::processEvents();

  // Old child right edge is x=84: the inner folder's hard offset shadow covers
  // roughly x=70..96 there, well outside the child's own (style-less) bounds,
  // so both probes start dark and turn stale if the patch region ignores the
  // styled ancestors' padding.
  const QPoint near_trail_point(92, 82);
  const QPoint far_trail_point(95, 82);
  CHECK(!color_close(canvas_pixel(canvas, near_trail_point), QColor(Qt::white), 40));
  CHECK(!color_close(canvas_pixel(canvas, far_trail_point), QColor(Qt::white), 40));

  const QPoint delta(80, 0);
  const auto start = canvas.widget_position_for_document_point(QPoint(70, 80));
  const auto end = canvas.widget_position_for_document_point(QPoint(70, 80) + delta);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  const auto mid_drag_stats = canvas.render_cache_diagnostics();
  CHECK(mid_drag_stats.move_outline_previews == 0);
  CHECK(mid_drag_stats.move_proxy_previews == 0);
  CHECK(color_close(canvas_pixel(canvas, near_trail_point), QColor(Qt::white), 20));
  CHECK(color_close(canvas_pixel(canvas, far_trail_point), QColor(Qt::white), 20));

  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, near_trail_point), QColor(Qt::white), 20));
  CHECK(color_close(canvas_pixel(canvas, far_trail_point), QColor(Qt::white), 20));
  // The shadow travelled with the folder: probe the same offset from the new
  // child right edge (x=164).
  CHECK(!color_close(canvas_pixel(canvas, QPoint(172, 82)), QColor(Qt::white), 40));
  save_widget_artifact("ui_move_styled_folder_shadow_trail", canvas);
}

// The area gate only prices the moving layers, so a cheap layer dragged
// across an expensive stack stays live no matter how slow the frames are; the
// time escape hatch latches the proxy after a slow live frame. The env
// override (0) makes any live frame count as slow so the test is
// deterministic on every machine.
void ui_move_slow_live_frame_latches_proxy() {
  EnvironmentVariableRestorer restore_latch("PATCHY_MOVE_LIVE_LATCH_MS");
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("0"));

  patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(300, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Slow Frame Move",
                      solid_pixels(40, 40, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{30, 40, 40, 40});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(1.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const auto before_stats = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(50, 60));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  // First move renders a live frame (which the zero threshold marks slow);
  // the second move must latch the proxy.
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(80, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews + 1);
  CHECK(canvas.render_cache_diagnostics().move_outline_previews == before_stats.move_outline_previews);

  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(80, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, QPoint(120, 60)), QColor(220, 40, 40), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(40, 60)), QColor(Qt::white), 20));
}

// The compositor clips every render to the canvas, so the proxy snapshot of a
// layer on the pasteboard used to come out empty (the drag kept the dashed
// outline even once it reached the canvas) and a layer hanging off the edge
// lost its off-canvas part. The snapshot now renders shifted onto the canvas.
void ui_move_proxy_snapshots_offcanvas_layer_content() {
  EnvironmentVariableRestorer restore_latch("PATCHY_MOVE_LIVE_LATCH_MS");
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("0"));

  struct Case {
    int canvas_width;
    int canvas_height;
    double zoom;
    int layer_x;
    int layer_size;
  };
  // Fully on the pasteboard, hanging off the left edge, and the preview-scaled
  // route (zoom 50%, odd offset so the shift has to round to the mip grid).
  for (const auto& test_case : {Case{300, 200, 1.0, -80, 40}, Case{300, 200, 1.0, -20, 40},
                                Case{800, 600, 0.5, -101, 120}}) {
    patchy::Document document(test_case.canvas_width, test_case.canvas_height, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Background", solid_pixels(test_case.canvas_width, test_case.canvas_height,
                                                         patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    patchy::Layer layer(document.allocate_layer_id(), "Pasteboard Move",
                        solid_pixels(test_case.layer_size, test_case.layer_size, patchy::PixelFormat::rgba8(),
                                     QColor(220, 40, 40)));
    const auto layer_id = layer.id();
    layer.set_bounds(patchy::Rect{test_case.layer_x, 40, test_case.layer_size, test_case.layer_size});
    document.add_layer(std::move(layer));

    patchy::ui::CanvasWidget canvas;
    canvas.resize(520, 380);
    canvas.set_document(&document);
    canvas.set_zoom(test_case.zoom);
    canvas.set_tool(patchy::ui::CanvasTool::Move);
    canvas.set_show_transform_controls(false);
    canvas.set_auto_select_layer(false);
    canvas.set_snap_enabled(false);
    canvas.set_selected_layer_ids({layer_id});
    canvas.show();
    QApplication::processEvents();

    const auto before_stats = canvas.render_cache_diagnostics();
    const auto widget_delta = [&](int document_delta) {
      return QPoint(static_cast<int>(std::lround(document_delta * test_case.zoom)), 0);
    };
    const auto start = canvas.widget_position_for_document_point(QPoint(test_case.layer_x + 10, 60));
    send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    // The first on-canvas move renders a live frame (marked slow by the zero
    // threshold); the next move latches the proxy from the press-time position.
    const auto first_delta = -test_case.layer_x + 20;
    const auto second_delta = first_delta + 40;
    send_mouse(canvas, QEvent::MouseMove, start + widget_delta(first_delta), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    send_mouse(canvas, QEvent::MouseMove, start + widget_delta(second_delta), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();

    const auto mid_drag_stats = canvas.render_cache_diagnostics();
    CHECK(mid_drag_stats.move_proxy_previews == before_stats.move_proxy_previews + 1);
    CHECK(mid_drag_stats.move_outline_previews == before_stats.move_outline_previews);
    // The layer now spans x = 60 .. 60 + size; its left part started off-canvas.
    const auto inset = test_case.layer_size / 8;
    CHECK(color_close(canvas_pixel(canvas, QPoint(60 + inset, 60)), QColor(220, 40, 40), 45));
    CHECK(color_close(canvas_pixel(canvas, QPoint(60 + test_case.layer_size - inset, 60)), QColor(220, 40, 40), 45));
    CHECK(color_close(canvas_pixel(canvas, QPoint(60 + test_case.layer_size + 3 * inset, 60)), QColor(Qt::white), 30));

    send_mouse(canvas, QEvent::MouseButtonRelease, start + widget_delta(second_delta), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(color_close(canvas_pixel(canvas, QPoint(60 + inset, 60)), QColor(220, 40, 40), 45));
  }
}

// The dashed move outline is drawn on the pasteboard too, but every drag
// repaint used to be clipped to the canvas, so a layer dragged across the
// pasteboard showed nothing moving until it reached the canvas.
void ui_move_outline_repaints_on_pasteboard() {
  struct PaintRegionRecorder : QObject {
    QRegion region;
    bool eventFilter(QObject* watched, QEvent* event) override {
      if (event->type() == QEvent::Paint) {
        region += static_cast<QPaintEvent*>(event)->region();
      }
      return QObject::eventFilter(watched, event);
    }
  };

  patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(300, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Pasteboard Outline",
                      solid_pixels(40, 40, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{-90, 40, 40, 40});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(1.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();
  // Center the 300x200 document so the layer sits on visible pasteboard.
  canvas.center_document_in_view();
  QApplication::processEvents();

  const auto start = canvas.widget_position_for_document_point(QPoint(-70, 60));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(10, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  // Still entirely on the pasteboard after this move (x = -70 .. -30).
  PaintRegionRecorder recorder;
  canvas.installEventFilter(&recorder);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  const QRect outline_widget_rect(canvas.widget_position_for_document_point(QPoint(-70, 40)),
                                  canvas.widget_position_for_document_point(QPoint(-30, 80)));
  CHECK(canvas.rect().contains(outline_widget_rect));
  CHECK(QRegion(outline_widget_rect).subtracted(recorder.region).isEmpty());

  // Release erases the outline where it ended up, off the canvas.
  recorder.region = QRegion();
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(20, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  canvas.removeEventFilter(&recorder);
  CHECK(QRegion(outline_widget_rect).subtracted(recorder.region).isEmpty());
}

// GitHub issue 789: an arrow-key nudge repainted only the layer's old and new bounds,
// clipped to the canvas, so the Move box's handles and Rotate stem (drawn in screen pixels
// outside those bounds) stayed on screen at every old position. The test keeps its own
// copy of the screen, copies in only what each repaint covered, and compares it with a
// full repaint after every nudge (and an Align, which moves layers the same way).
void ui_move_nudge_repaints_transform_box_without_trails() {
  patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(300, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Nudged",
                      solid_pixels(30, 30, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{20, 60, 30, 30});
  document.add_layer(std::move(layer));
  document.set_active_layer(layer_id);

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(1.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(true);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();
  canvas.center_document_in_view();
  QApplication::processEvents();

  PaintRegionRecorder recorder;
  canvas.installEventFilter(&recorder);
  const auto full_frame = [&canvas, &recorder] {
    recorder.set_recording(false);
    auto image = canvas.grab().toImage().convertToFormat(QImage::Format_ARGB32);
    recorder.set_recording(true);
    return image;
  };
  // What the window shows: a stale pixel stays until a later repaint covers it.
  auto screen = full_frame();
  int stale_steps = 0;
  const auto ratio = screen.devicePixelRatio();
  const auto settle_and_compare = [&](const char* step) {
    QApplication::processEvents();
    const auto full = full_frame();
    QPainter painter(&screen);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    for (const auto& rect : recorder.region()) {
      const QRectF device_rect(rect.x() * ratio, rect.y() * ratio, rect.width() * ratio, rect.height() * ratio);
      const auto source = device_rect.toAlignedRect().intersected(full.rect());
      painter.drawImage(source.topLeft(), full, source);
    }
    painter.end();
    recorder.reset();
    int stale = 0;
    for (int y = 0; y < full.height(); ++y) {
      const auto* left = reinterpret_cast<const QRgb*>(screen.constScanLine(y));
      const auto* right = reinterpret_cast<const QRgb*>(full.constScanLine(y));
      for (int x = 0; x < full.width(); ++x) {
        stale += left[x] != right[x] ? 1 : 0;
      }
    }
    if (stale != 0) {
      ++stale_steps;
      std::cerr << "  " << step << ": " << stale << " stale pixels after the partial repaints\n";
    }
  };
  const auto nudge = [&](int key, Qt::KeyboardModifiers modifiers, const char* step) {
    send_key_press(canvas, key, modifiers);
    send_key_release(canvas, key, modifiers);
    settle_and_compare(step);
  };

  // The passive box shows: its reference point follows the layer.
  const auto box_before = canvas.transform_controls_state();
  CHECK(box_before.has_value() && !box_before->active);
  nudge(Qt::Key_Right, Qt::NoModifier, "right");
  nudge(Qt::Key_Down, Qt::NoModifier, "down");
  const auto box_after = canvas.transform_controls_state();
  CHECK(box_before.has_value() && box_after.has_value() &&
        box_after->reference_position == box_before->reference_position + QPointF(1.0, 1.0));
  // Shift+Left and Shift+Up carry the box over the canvas edge, Rotate stem and all, onto
  // the pasteboard.
  for (int i = 0; i < 4; ++i) {
    nudge(Qt::Key_Left, Qt::ShiftModifier, "shift+left");
  }
  for (int i = 0; i < 7; ++i) {
    nudge(Qt::Key_Up, Qt::ShiftModifier, "shift+up");
  }
  const auto bounds = std::as_const(document).find_layer(layer_id)->bounds();
  CHECK(bounds.x == -19);
  CHECK(bounds.y == -9);
  // Align moves the layer through the same offset (one unit aligns to the canvas).
  const auto aligned = canvas.align_layers(patchy::AlignEdge::Right, false, {}, false);
  CHECK(aligned.moved_layers == 1);
  canvas.document_changed_effect_bounds(aligned.dirty);
  settle_and_compare("align right");
  canvas.removeEventFilter(&recorder);
  ensure_artifact_dir();
  CHECK(screen.save(QStringLiteral("test-artifacts/ui_move_nudge_transform_box_screen.png")));
  CHECK(stale_steps == 0);
}

// At zoom <= 50% the live move preview composites from the preview-scaled
// document (display-resolution compositing): the counter latches once per
// drag, the preview shows the moved content, and the release renders full-res
// with no trail.
void ui_move_scaled_preview_composites_at_display_resolution() {
  patchy::Document document(800, 600, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(800, 600, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Scaled Move",
                      solid_pixels(120, 100, patchy::PixelFormat::rgba8(), QColor(210, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{100, 80, 120, 100});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const auto before_stats = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(160, 130));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(50, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();

  // (widget +50 at zoom 0.5 = +100 document px.)
  const auto mid_drag_stats = canvas.render_cache_diagnostics();
  CHECK(mid_drag_stats.move_scaled_previews == before_stats.move_scaled_previews + 1);
  CHECK(mid_drag_stats.move_proxy_previews == before_stats.move_proxy_previews);
  CHECK(mid_drag_stats.move_outline_previews == before_stats.move_outline_previews);
  CHECK(color_close(canvas_pixel(canvas, QPoint(280, 130)), QColor(210, 40, 40), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(140, 130)), QColor(Qt::white), 30));

  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto after_stats = canvas.render_cache_diagnostics();
  CHECK(after_stats.move_scaled_previews == before_stats.move_scaled_previews + 1);
  // Release is full-res accurate: moved content present, vacated area clean.
  CHECK(color_close(canvas_pixel(canvas, QPoint(280, 130)), QColor(210, 40, 40), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(140, 130)), QColor(Qt::white), 15));
  save_widget_artifact("ui_move_scaled_preview", canvas);
}

// At zoom <= 50% the live move preview composites from the box-downscaled preview
// document. Its halving walked deep pixels at one byte per channel, so on 16 and 32-bit
// documents a dragged layer (a pasted selection on an HDR chart) showed shifted copies, a
// black block and stripes until release. The mid-drag canvas must match the settled
// full-resolution render after release at every depth.
void ui_move_scaled_preview_matches_settled_render_at_every_depth() {
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    // A gradient background, so a shifted or squeezed base cannot match by accident.
    patchy::PixelBuffer background(800, 600, patchy::PixelFormat::rgba8());
    for (std::int32_t y = 0; y < 600; ++y) {
      auto row = background.row(y);
      for (std::int32_t x = 0; x < 800; ++x) {
        auto* px = row.data() + static_cast<std::size_t>(x) * 4U;
        px[0] = static_cast<std::uint8_t>(x * 255 / 799);
        px[1] = static_cast<std::uint8_t>(y * 255 / 599);
        px[2] = 128;
        px[3] = 255;
      }
    }
    patchy::Document document(800, 600, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Background", std::move(background));
    patchy::Layer layer(document.allocate_layer_id(), "Pasted Layer",
                        solid_pixels(120, 100, patchy::PixelFormat::rgba8(), QColor(210, 40, 40)));
    const auto layer_id = layer.id();
    layer.set_bounds(patchy::Rect{100, 80, 120, 100});
    document.add_layer(std::move(layer));
    patchy::convert_document_depth(document, depth);

    patchy::ui::CanvasWidget canvas;
    canvas.resize(520, 380);
    canvas.set_document(&document);
    canvas.set_zoom(0.5);
    canvas.set_tool(patchy::ui::CanvasTool::Move);
    canvas.set_show_transform_controls(false);
    canvas.set_auto_select_layer(false);
    canvas.set_snap_enabled(false);
    canvas.set_selected_layer_ids({layer_id});
    canvas.show();
    QApplication::processEvents();

    // Drag +100 document px (widget +50 at 50%): the layer ends at 200..320 x 80..180.
    const auto start = canvas.widget_position_for_document_point(QPoint(160, 130));
    send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, start + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    send_mouse(canvas, QEvent::MouseMove, start + QPoint(50, 0), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    CHECK(canvas.render_cache_diagnostics().move_scaled_previews > 0);

    // Sample the visible part of the document on a grid, away from the layer's old and new
    // edges (the preview's 2x2 box phase differs there by design).
    const auto near_edge = [](int value, std::initializer_list<int> edges) {
      for (const int edge : edges) {
        if (std::abs(value - edge) <= 6) {
          return true;
        }
      }
      return false;
    };
    std::vector<QPoint> points;
    for (int y = 10; y < 600; y += 30) {
      for (int x = 10; x < 800; x += 30) {
        const QPoint point(x, y);
        if (!canvas.rect().contains(canvas.widget_position_for_document_point(point)) ||
            near_edge(x, {100, 200, 220, 320}) || near_edge(y, {80, 180})) {
          continue;
        }
        points.push_back(point);
      }
    }
    CHECK(points.size() > 50);
    // The drag readout panel beside the pointer covers part of the canvas mid-drag.
    const auto readout = canvas.drag_readout_widget_rect().adjusted(-2, -2, 2, 2);
    std::erase_if(points, [&](const QPoint& point) {
      return readout.contains(canvas.widget_position_for_document_point(point));
    });
    std::vector<QColor> mid_drag;
    mid_drag.reserve(points.size());
    for (const auto& point : points) {
      mid_drag.push_back(canvas_pixel(canvas, point));
    }
    const auto depth_name = std::to_string(static_cast<int>(depth));
    save_widget_artifact("ui_move_scaled_preview_mid_drag_" + depth_name, canvas);

    send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    const auto settle_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!canvas.render_settled() && std::chrono::steady_clock::now() < settle_deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas.render_settled());
    CHECK(color_close(canvas_pixel(canvas, QPoint(260, 130)), QColor(210, 40, 40), 30));

    int mismatches = 0;
    for (std::size_t i = 0; i < points.size(); ++i) {
      const auto settled = canvas_pixel(canvas, points[i]);
      if (!color_close(mid_drag[i], settled, 24)) {
        if (mismatches < 3) {
          std::cout << "  depth " << static_cast<int>(depth) << " at (" << points[i].x() << "," << points[i].y()
                    << ") mid-drag " << mid_drag[i].name().toStdString() << " settled "
                    << settled.name().toStdString() << '\n';
        }
        ++mismatches;
      }
    }
    if (mismatches != 0) {
      std::cout << "  depth " << static_cast<int>(depth) << ": " << mismatches << " of " << points.size()
                << " samples differ\n";
    }
    CHECK(mismatches == 0);
    save_widget_artifact("ui_move_scaled_preview_settled_" + depth_name, canvas);
  }
}

// A committed move whose release patches the render cache keeps the
// preview-scaled document alive. Its copies of the moved layers must be
// refitted to the committed positions: the next drag's proxy snapshot renders
// them WITHOUT bounds overrides, so stale positions made the moving content
// vanish (the snapshot rect derives from the real document's new positions
// while the stale copy still sat at the old ones).
void ui_move_scaled_proxy_after_commit_shows_moved_content() {
  EnvironmentVariableRestorer restore_latch("PATCHY_MOVE_LIVE_LATCH_MS");
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("0"));

  patchy::Document document(800, 600, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(800, 600, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Committed Proxy Move",
                      solid_pixels(120, 100, patchy::PixelFormat::rgba8(), QColor(210, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{100, 80, 120, 100});
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  // Drag 1: the zero latch threshold marks the first live frame slow, the
  // second move latches the proxy, and the release patches the cache
  // (keeping the scaled document). Commit +100 document px: layer 200..320.
  const auto start = canvas.widget_position_for_document_point(QPoint(160, 130));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(50, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, QPoint(260, 130)), QColor(210, 40, 40), 45));

  // Drag 2 of the same layer, another +100 document px: the proxy frame must
  // show the moving content at its dragged position (300..420 mid-drag).
  const auto before_stats = canvas.render_cache_diagnostics();
  const auto start2 = canvas.widget_position_for_document_point(QPoint(260, 130));
  send_mouse(canvas, QEvent::MouseButtonPress, start2, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start2 + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseMove, start2 + QPoint(50, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews + 1);
  CHECK(color_close(canvas_pixel(canvas, QPoint(360, 130)), QColor(210, 40, 40), 45));
  // Vacated origin repaints from the base, not a stale copy.
  CHECK(color_close(canvas_pixel(canvas, QPoint(220, 130)), QColor(Qt::white), 30));

  send_mouse(canvas, QEvent::MouseButtonRelease, start2 + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, QPoint(360, 130)), QColor(210, 40, 40), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(220, 130)), QColor(Qt::white), 15));
}

// Starting a move drag with a dirty render cache must not synchronously
// recomposite the whole document inside the mouse handler (that was a
// multi-second stall on heavy PSDs whose commit invalidated the cache): the
// proxy latch builds its base from the preview machinery instead, and the
// full refresh runs after release.
void ui_move_drag_with_dirty_render_cache_skips_sync_composite() {
  patchy::Document document(1500, 1300, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1500, 1300, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Dirty Cache Move",
                      solid_pixels(1000, 1000, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{100, 100, 1000, 1000});
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.blend_mode = patchy::BlendMode::Normal;
  stroke.color = patchy::RgbColor{40, 180, 80};
  stroke.opacity = 1.0F;
  stroke.size = 2.0F;
  layer.layer_style().strokes.push_back(stroke);
  document.add_layer(std::move(layer));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(900, 720);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  // Dirty the cache the way a fallback move commit does, then drag WITHOUT
  // pumping events (raw sendEvent, not the send_mouse helper): a paint would
  // refresh this small document synchronously and mask the drag-path behavior
  // (the old bug lived inside mouseMoveEvent itself).
  canvas.document_changed();
  const auto before_stats = canvas.render_cache_diagnostics();
  const auto start = canvas.widget_position_for_document_point(QPoint(150, 150));
  const auto end = canvas.widget_position_for_document_point(QPoint(450, 150));
  {
    QMouseEvent press(QEvent::MouseButtonPress, start, canvas.mapToGlobal(start), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(&canvas, &press);
    QMouseEvent move(QEvent::MouseMove, end, canvas.mapToGlobal(end), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&canvas, &move);
  }

  // The styled area gate latches the proxy on the first move; no synchronous
  // full recomposite may have run inside the drag.
  const auto mid_drag_stats = canvas.render_cache_diagnostics();
  CHECK(mid_drag_stats.full_refreshes == before_stats.full_refreshes);
  CHECK(mid_drag_stats.move_proxy_previews == before_stats.move_proxy_previews + 1);
  CHECK(mid_drag_stats.move_outline_previews == before_stats.move_outline_previews);

  send_mouse(canvas, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto settle_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!canvas.render_settled() && std::chrono::steady_clock::now() < settle_deadline) {
    QApplication::processEvents();
  }
  CHECK(canvas.render_settled());
  // The full refresh ran after release (paint-owned), and the commit landed.
  CHECK(canvas.render_cache_diagnostics().full_refreshes > before_stats.full_refreshes);
  CHECK(color_close(canvas_pixel(canvas, QPoint(1250, 500)), QColor(20, 90, 235), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(150, 500)), QColor(Qt::white), 45));
}

// Consecutive drags of the SAME selection reuse the retained base cache and
// proxy snapshot from the previous commit (the proxy rect translated by the
// committed delta): the second press skips both rebuilds and the proxy still
// blits the content at its dragged position. A click that never becomes a
// drag keeps the retention; an external document change or a different
// selection drops it.
void ui_move_repeat_drag_reuses_retained_caches() {
  patchy::Document document(1500, 1300, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1500, 1300, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer layer(document.allocate_layer_id(), "Retained Move",
                      solid_pixels(1000, 1000, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{100, 100, 1000, 1000});
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.blend_mode = patchy::BlendMode::Normal;
  stroke.color = patchy::RgbColor{40, 180, 80};
  stroke.opacity = 1.0F;
  stroke.size = 2.0F;
  layer.layer_style().strokes.push_back(stroke);
  document.add_layer(std::move(layer));
  const auto background_id = std::as_const(document).layers().front().id();

  patchy::ui::CanvasWidget canvas;
  canvas.resize(900, 720);
  canvas.set_document(&document);
  canvas.set_zoom(0.5);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const auto before = canvas.render_cache_diagnostics();
  // Drag 1: the styled area gate latches the proxy on the first move; the
  // release patches the cache and retains base+proxy. Layer moves to 400..1400.
  auto start = canvas.widget_position_for_document_point(QPoint(150, 150));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(150, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(150, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before.move_proxy_previews + 1);
  CHECK(canvas.render_cache_diagnostics().move_preview_cache_reuses == before.move_preview_cache_reuses);

  // A click that never becomes a drag keeps the retained caches.
  start = canvas.widget_position_for_document_point(QPoint(450, 150));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // Drag 2 of the same selection: the press reuses the retained caches and
  // the proxy latches on the first move. Layer moves to 460..1460.
  QFocusEvent focus_out(QEvent::FocusOut, Qt::MouseFocusReason);
  QApplication::sendEvent(&canvas, &focus_out);
  QFocusEvent focus_in(QEvent::FocusIn, Qt::MouseFocusReason);
  QApplication::sendEvent(&canvas, &focus_in);
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_preview_cache_reuses == before.move_preview_cache_reuses + 1);
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before.move_proxy_previews + 2);
  CHECK(color_close(canvas_pixel(canvas, QPoint(430, 150)), QColor(Qt::white), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(520, 150)), QColor(20, 90, 235), 45));
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(30, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(color_close(canvas_pixel(canvas, QPoint(520, 150)), QColor(20, 90, 235), 45));
  CHECK(color_close(canvas_pixel(canvas, QPoint(430, 150)), QColor(Qt::white), 45));

  // An external document change drops the retention: the next press rebuilds.
  canvas.document_changed();
  QApplication::processEvents();
  start = canvas.widget_position_for_document_point(QPoint(510, 150));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(-30, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_preview_cache_reuses == before.move_preview_cache_reuses + 1);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(-30, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // A different selection never reuses the retained caches.
  canvas.set_selected_layer_ids({background_id});
  start = canvas.widget_position_for_document_point(QPoint(50, 650));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_preview_cache_reuses == before.move_preview_cache_reuses + 1);
  send_mouse(canvas, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  const auto settle_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!canvas.render_settled() && std::chrono::steady_clock::now() < settle_deadline) {
    QApplication::processEvents();
  }
  CHECK(canvas.render_settled());
  // Layer ended at 400..1400 after the third drag.
  CHECK(color_close(canvas_pixel(canvas, QPoint(450, 150)), QColor(20, 90, 235), 45));
}

// Desktop simulation of the wasm move-commit re-entrancy bug: Qt's wasm
// platform delivers DOM input synchronously into the nested wait loops the
// release commit runs (undo snapshot + accurate patch render), which used to
// keep driving the drag after release, commit with a different delta than
// the cache patches were rendered for, and push ghost undo entries. The
// canvas handlers now drop (releases: park-and-replay) input while
// processing_render_wait_active_. This drives a commit with slowed waits and
// injects input mid-wait from timers, exactly the way wasm delivers it.
void ui_move_commit_ignores_reentrant_input_during_processing_wait() {
  patchy::Document document(400, 300, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(400, 300, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Reentrant Move",
                      solid_pixels(60, 60, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{40, 40, 60, 60});
  document.add_layer(std::move(layer));
  document.set_active_layer(layer_id);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Reentrant Move"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  canvas->set_snap_enabled(false);
  canvas->set_zoom(1.0);
  canvas->set_selected_layer_ids({layer_id});
  QApplication::processEvents();
  canvas->force_refresh();
  QApplication::processEvents();
  const auto settle = [&] {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas->render_settled());
  };
  settle();

  EnvironmentVariableRestorer restore_delay("PATCHY_PROCESSING_OVERLAY_DELAY_MS");
  EnvironmentVariableRestorer restore_min_pixels("PATCHY_PROCESSING_OVERLAY_MIN_PIXELS");
  EnvironmentVariableRestorer restore_render_delay("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS");
  EnvironmentVariableRestorer restore_undo_delay("PATCHY_UNDO_SNAPSHOT_TEST_DELAY_MS");
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));
  qputenv("PATCHY_PROCESSING_OVERLAY_MIN_PIXELS", QByteArray("0"));
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("250"));
  qputenv("PATCHY_UNDO_SNAPSHOT_TEST_DELAY_MS", QByteArray("250"));

  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto start = canvas->widget_position_for_document_point(QPoint(70, 70));
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);

  // The desktop wait loops pump timers once the overlay shows (delay 0 shows
  // it on the first tick), so these fire inside the undo-snapshot wait
  // (~60 ms into a 250 ms sleep) and the patch-render wait (~300 ms): a
  // buttonless drift move plus a full press/move/release triplet, the shape
  // that used to drift the commit and push a ghost undo entry.
  int injections_during_wait = 0;
  const auto inject = [&] {
    if (!canvas->processing_overlay_visible()) {
      return;
    }
    ++injections_during_wait;
    const auto drift = start + QPoint(160, 40);
    QMouseEvent drift_move(QEvent::MouseMove, drift, canvas->mapToGlobal(drift), Qt::NoButton, Qt::NoButton,
                           Qt::NoModifier);
    QApplication::sendEvent(canvas, &drift_move);
    const auto ghost = start + QPoint(120, 80);
    QMouseEvent ghost_press(QEvent::MouseButtonPress, ghost, canvas->mapToGlobal(ghost), Qt::LeftButton,
                            Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &ghost_press);
    const auto ghost_end = ghost + QPoint(30, 30);
    QMouseEvent ghost_move(QEvent::MouseMove, ghost_end, canvas->mapToGlobal(ghost_end), Qt::NoButton,
                           Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &ghost_move);
    QMouseEvent ghost_release(QEvent::MouseButtonRelease, ghost_end, canvas->mapToGlobal(ghost_end), Qt::LeftButton,
                              Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &ghost_release);
  };
  QTimer::singleShot(60, canvas, inject);
  QTimer::singleShot(300, canvas, inject);

  // Release at a position past the last live move so the commit renders
  // fresh patches instead of reusing the live ones. Without a proxy and with
  // the patches rendered at another delta the commit cannot hold a preview
  // frame, so this stays the synchronous route (the second wait).
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(injections_during_wait >= 1);

  // The commit landed exactly at the release delta (+50, 0), unmoved by the
  // injected input; exactly one undo state was pushed.
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto* moved = std::as_const(doc).find_layer(layer_id);
  CHECK(moved != nullptr);
  if (moved != nullptr) {
    CHECK(moved->bounds().x == 90);
    CHECK(moved->bounds().y == 40);
  }
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);

  // Speed the tail up before settling (the delays also slow the async
  // refresh the release scheduled).
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
  qputenv("PATCHY_UNDO_SNAPSHOT_TEST_DELAY_MS", QByteArray("0"));
  settle();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  CHECK(color_close(canvas_pixel(*canvas, QPoint(140, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(45, 70)), QColor(Qt::white), 8));

  // The committed pixels match a from-scratch composite (no stale or
  // misaligned patch survived in the render cache).
  const auto committed = render_widget_image(*canvas);
  canvas->force_refresh();
  settle();
  const auto reference = render_widget_image(*canvas);
  CHECK(images_equal_rgba(committed, reference));

  // Undo restores the original position, and a subsequent normal drag still
  // commits (the guard did not latch).
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  settle();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(45, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(140, 70)), QColor(Qt::white), 8));
  const auto redo_start = canvas->widget_position_for_document_point(QPoint(70, 70));
  send_mouse(*canvas, QEvent::MouseButtonPress, redo_start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, redo_start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, redo_start + QPoint(20, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  settle();
  const auto* redragged = std::as_const(doc).find_layer(layer_id);
  CHECK(redragged != nullptr);
  if (redragged != nullptr) {
    CHECK(redragged->bounds().x == 60);
  }
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
}

// Real-file regression for the pinball poster report: with the "ARCADE" and
// "3D" folders selected (autoselect off), the SECOND drag used to stall
// ~1.5 s paying a synchronous full-resolution composite inside its first
// mouse-move before the fast proxy path engaged. Drives the exact flow on
// the real PSD when the local fixture is present.
void ui_move_pinball_poster_second_folder_drag_has_no_sync_composite_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("pinball_retronight_poster_a3.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId arcade_id = 0;
  patchy::LayerId three_d_id = 0;
  // The folders are not necessarily top-level; match anywhere in the tree.
  const std::function<void(const patchy::Layer&)> find_folders = [&](const patchy::Layer& layer) {
    if (layer.kind() == patchy::LayerKind::Group) {
      const auto name = QString::fromStdString(layer.name());
      if (name.compare(QStringLiteral("ARCADE"), Qt::CaseInsensitive) == 0) {
        arcade_id = layer.id();
      } else if (name.compare(QStringLiteral("3D"), Qt::CaseInsensitive) == 0) {
        three_d_id = layer.id();
      }
      for (const auto& child : layer.children()) {
        find_folders(child);
      }
    }
  };
  for (const auto& layer : std::as_const(document).layers()) {
    find_folders(layer);
  }
  CHECK(arcade_id != 0);
  CHECK(three_d_id != 0);
  if (arcade_id == 0 || three_d_id == 0) {
    return;
  }
  const QPoint doc_center(document.width() / 2, document.height() / 2);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Pinball Poster"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  canvas->set_snap_enabled(false);
  canvas->set_zoom(0.25);
  canvas->set_selected_layer_ids({arcade_id, three_d_id});
  QApplication::processEvents();
  const auto settle = [&] {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas->render_settled());
  };
  settle();

  // Drag 1 (the fast one right after open), then commit.
  const auto before = canvas->render_cache_diagnostics();
  const auto start = canvas->widget_position_for_document_point(doc_center);
  send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(40, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto after_first = canvas->render_cache_diagnostics();
  const auto first_release_patched =
      after_first.move_precommit_patches == before.move_precommit_patches + 1;

  // Drag 2 of the same selection, delivered WITHOUT pumping events so nothing
  // but the mouse handlers themselves can run: the old bug composited the
  // full document synchronously right here.
  {
    QMouseEvent press(QEvent::MouseButtonPress, start, canvas->mapToGlobal(start), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(canvas, &press);
    const auto target = start + QPoint(40, 0);
    QMouseEvent move(QEvent::MouseMove, target, canvas->mapToGlobal(target), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(canvas, &move);
  }
  const auto mid_second = canvas->render_cache_diagnostics();
  CHECK(mid_second.full_refreshes == after_first.full_refreshes);
  if (first_release_patched) {
    // The patch-success release retains base+proxy, so the re-drag reused them.
    CHECK(mid_second.move_preview_cache_reuses == after_first.move_preview_cache_reuses + 1);
  }
  send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(40, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  settle();

  // The committed canvas must match a from-scratch composite: a stale or
  // misaligned release patch (the corruption half of the pinball report)
  // shows up as a mismatch here.
  const auto committed = render_widget_image(*canvas);
  canvas->force_refresh();
  settle();
  const auto reference = render_widget_image(*canvas);
  CHECK(images_equal_rgba(committed, reference));
}

// The slow-live-frame latch persists across drags of the same selection: a
// re-drag latches the proxy on its FIRST move instead of re-paying a slow
// live frame, while dragging a different layer re-prices from a live frame.
void ui_move_live_slow_latch_persists_across_drags() {
  EnvironmentVariableRestorer restore_latch("PATCHY_MOVE_LIVE_LATCH_MS");
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("0"));

  patchy::Document document(300, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(300, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Persistent Latch Move",
                      solid_pixels(40, 40, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  const auto layer_id = layer.id();
  layer.set_bounds(patchy::Rect{30, 40, 40, 40});
  document.add_layer(std::move(layer));
  patchy::Layer other(document.allocate_layer_id(), "Other Latch Move",
                      solid_pixels(30, 30, patchy::PixelFormat::rgba8(), QColor(40, 60, 220)));
  const auto other_id = other.id();
  other.set_bounds(patchy::Rect{200, 140, 30, 30});
  document.add_layer(std::move(other));

  patchy::ui::CanvasWidget canvas;
  canvas.resize(520, 380);
  canvas.set_document(&document);
  canvas.set_zoom(1.0);
  canvas.set_tool(patchy::ui::CanvasTool::Move);
  canvas.set_show_transform_controls(false);
  canvas.set_auto_select_layer(false);
  canvas.set_snap_enabled(false);
  canvas.set_selected_layer_ids({layer_id});
  canvas.show();
  QApplication::processEvents();

  const auto before_stats = canvas.render_cache_diagnostics();
  // Drag 1: first move live (zero threshold marks it slow), second latches.
  auto start = canvas.widget_position_for_document_point(QPoint(50, 60));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(60, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews + 1);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(60, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // Drag 2 of the same layer: the latch persisted, so the FIRST move already
  // blits the proxy (no slow live frame).
  start = canvas.widget_position_for_document_point(QPoint(110, 60));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews + 2);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(40, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  // Drag 3 of a DIFFERENT layer: the key mismatch re-prices, so the first
  // move renders live again and only the second latches.
  canvas.set_selected_layer_ids({other_id});
  start = canvas.widget_position_for_document_point(QPoint(215, 155));
  send_mouse(canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(-40, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews + 2);
  send_mouse(canvas, QEvent::MouseMove, start + QPoint(-60, 0), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  CHECK(canvas.render_cache_diagnostics().move_proxy_previews == before_stats.move_proxy_previews + 3);
  send_mouse(canvas, QEvent::MouseButtonRelease, start + QPoint(-60, 0), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

// Multi-rect region renders fan out across workers; every rect is the same
// render_document_rect call either way, so the patch bytes must match the
// PATCHY_RENDER_SINGLE_THREADED sequential loop exactly.
void ui_parallel_region_patches_match_single_threaded() {
  patchy::Document document(1400, 1000, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1400, 1000, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer styled(document.allocate_layer_id(), "Styled Region Layer",
                       solid_pixels(600, 500, patchy::PixelFormat::rgba8(), QColor(30, 120, 220)));
  styled.set_bounds(patchy::Rect{120, 90, 600, 500});
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.opacity = 1.0F;
  shadow.distance = 6.0F;
  shadow.size = 9.0F;
  styled.layer_style().drop_shadows.push_back(shadow);
  document.add_layer(std::move(styled));

  patchy::Layer overlay_layer(document.allocate_layer_id(), "Multiply Region Layer",
                              solid_pixels(700, 600, patchy::PixelFormat::rgba8(), QColor(240, 200, 60)));
  overlay_layer.set_bounds(patchy::Rect{600, 350, 700, 600});
  overlay_layer.set_blend_mode(patchy::BlendMode::Multiply);
  document.add_layer(std::move(overlay_layer));

  QRegion region;
  region += QRect(0, 0, 700, 520);
  region += QRect(680, 400, 700, 560);
  region += QRect(200, 640, 420, 300);

  const auto parallel_patches =
      patchy::ui::qimage_patches_from_document_region_with_layer_bounds(document, region, true, {});
  std::vector<patchy::ui::RenderedDocumentPatch> sequential_patches;
  {
    ScopedSingleThreadedRender single_threaded;
    sequential_patches = patchy::ui::qimage_patches_from_document_region_with_layer_bounds(document, region, true, {});
  }

  CHECK(!parallel_patches.empty());
  CHECK(parallel_patches.size() == sequential_patches.size());
  for (std::size_t index = 0; index < parallel_patches.size() && index < sequential_patches.size(); ++index) {
    CHECK(parallel_patches[index].document_rect == sequential_patches[index].document_rect);
    CHECK(parallel_patches[index].image == sequential_patches[index].image);
  }
}

void ui_layer_move_repaints_only_active_document_tab() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);

  accept_new_document_dialog(420, 260);
  require_action_by_text(window, QStringLiteral("New"))->trigger();
  QApplication::processEvents();
  accept_new_document_dialog(420, 260);
  require_action_by_text(window, QStringLiteral("New"))->trigger();
  QApplication::processEvents();
  CHECK(tabs->count() == 3);

  std::vector<patchy::ui::CanvasWidget*> canvases;
  std::vector<std::unique_ptr<PaintCounterFilter>> counters;
  for (int index = 0; index < tabs->count(); ++index) {
    auto* canvas = dynamic_cast<patchy::ui::CanvasWidget*>(tabs->widget(index));
    CHECK(canvas != nullptr);
    canvases.push_back(canvas);
    auto counter = std::make_unique<PaintCounterFilter>();
    canvas->installEventFilter(counter.get());
    counters.push_back(std::move(counter));
  }

  tabs->setCurrentIndex(2);
  QApplication::processEvents();
  auto* active_canvas = canvases[2];
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  active_canvas->set_primary_color(QColor(20, 150, 240));
  require_action(window, "layerFillForegroundAction")->trigger();
  QApplication::processEvents();

  for (auto& counter : counters) {
    counter->paint_events = 0;
  }

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  active_canvas->set_show_transform_controls(false);
  active_canvas->set_auto_select_layer(false);
  const auto start = active_canvas->widget_position_for_document_point(QPoint(40, 40));
  send_mouse(*active_canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  for (int step = 1; step <= 8; ++step) {
    send_mouse(*active_canvas, QEvent::MouseMove, start + QPoint(step * 12, step * 3), Qt::NoButton, Qt::LeftButton);
  }
  send_mouse(*active_canvas, QEvent::MouseButtonRelease, start + QPoint(96, 24), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(counters[2]->paint_events > 0);
  CHECK(counters[0]->paint_events == 0);
  CHECK(counters[1]->paint_events == 0);
  save_widget_artifact("ui_move_active_tab_only", window);
}

void ui_arduboy_psd_render_path_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Arduboy.psd");
  patchy::test::skip_unless_exists(path);

  const auto document = patchy::psd::DocumentIo::read_file(path);
  const auto image = patchy::ui::qimage_from_document(document, true);
  CHECK(!image.isNull());

  std::size_t non_white_pixels = 0;
  for (int y = 0; y < image.height(); y += 16) {
    for (int x = 0; x < image.width(); x += 16) {
      const auto color = image.pixelColor(x, y);
      if (color.alpha() != 0 && (color.red() < 245 || color.green() < 245 || color.blue() < 245)) {
        ++non_white_pixels;
      }
    }
  }
  CHECK(non_white_pixels > 1000);

  ensure_artifact_dir();
  const auto preview = image.scaled(QSize(360, 480), Qt::KeepAspectRatio, Qt::SmoothTransformation);
  CHECK(preview.save(QStringLiteral("test-artifacts/ui_arduboy_psd_render.png")));
}

void ui_duke_psd_text_edit_stays_responsive_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Duke nukem mobile.psd");
  patchy::test::skip_unless_exists(path);

  QElapsedTimer timer;
  timer.start();
  auto document = patchy::psd::DocumentIo::read_file(path);
  const auto load_elapsed_ms = timer.elapsed();
  CHECK(load_elapsed_ms < patchy::test::time_budget_ms(10000));

  struct TextTarget {
    QRect bounds;
  };
  std::optional<TextTarget> target;
  std::function<void(const std::vector<patchy::Layer>&)> find_target;
  find_target = [&](const std::vector<patchy::Layer>& layers) {
    for (auto it = layers.rbegin(); it != layers.rend() && !target.has_value(); ++it) {
      const auto& layer = *it;
      if (layer.kind() == patchy::LayerKind::Group) {
        find_target(layer.children());
        continue;
      }
      const auto text = layer.metadata().find(patchy::kLayerMetadataText);
      const auto name = QString::fromStdString(layer.name());
      const auto metadata_text = text != layer.metadata().end() ? QString::fromStdString(text->second) : QString();
      if (!name.contains(QStringLiteral("Duke Nukem Mobile"), Qt::CaseInsensitive) &&
          !metadata_text.contains(QStringLiteral("Duke Nukem Mobile"), Qt::CaseInsensitive)) {
        continue;
      }
      const auto bounds = layer.bounds();
      target = TextTarget{QRect(bounds.x, bounds.y, bounds.width, bounds.height)};
    }
  };
  find_target(document.layers());
  CHECK(target.has_value());
  CHECK(!target->bounds.isEmpty());

  timer.restart();
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Duke Nukem Mobile"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->fit_to_view();
  QApplication::processEvents();
  const auto display_elapsed_ms = timer.elapsed();
  CHECK(display_elapsed_ms < patchy::test::time_budget_ms(5000));

  const auto hit_document_point = target->bounds.center();
  const auto hit_widget_point = canvas->widget_position_for_document_point(hit_document_point);
  CHECK(canvas->rect().contains(hit_widget_point));

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  timer.restart();
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  process_events_for(320);
  // The session renders live from entry (no source-raster phase) so caret/selection geometry and
  // the on-screen glyphs share one layout.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  CHECK(editor->property("patchy.textPreviewLayerId").isValid());
  const auto editor_block_tops = [](const QTextEdit& text_editor) {
    std::vector<int> tops;
    const auto* layout = text_editor.document()->documentLayout();
    for (auto block = text_editor.document()->begin(); block.isValid(); block = block.next()) {
      tops.push_back(static_cast<int>(std::round(layout->blockBoundingRect(block).top())));
    }
    return tops;
  };
  const auto block_tops_close = [](const std::vector<int>& expected, const std::vector<int>& actual) {
    if (actual.size() != expected.size()) {
      return false;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
      if (std::abs(actual[index] - expected[index]) > 2) {
        return false;
      }
    }
    return true;
  };
  const auto initial_block_tops = editor_block_tops(*editor);
  CHECK(initial_block_tops.size() >= 5U);
  const auto plain_text = editor->toPlainText();
  const auto selection_end = plain_text.indexOf(QStringLiteral("Ever heard"));
  CHECK(selection_end > 0);
  QTextCursor selection_cursor(editor->document());
  selection_cursor.setPosition(0);
  selection_cursor.setPosition(selection_end, QTextCursor::KeepAnchor);
  editor->setTextCursor(selection_cursor);
  QApplication::processEvents();
  CHECK(editor->textCursor().hasSelection());
  const auto edit_elapsed_ms = timer.elapsed();
  CHECK(edit_elapsed_ms < patchy::test::time_budget_ms(3000));
  QTextCursor end_cursor(editor->document());
  end_cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(end_cursor);
  QApplication::processEvents();
  CHECK(!editor->textCursor().hasSelection());

  timer.restart();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  CHECK(timer.elapsed() < patchy::test::time_budget_ms(4000));

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  process_events_for(80);
  const auto reedit_block_tops = editor_block_tops(*editor);
  if (!block_tops_close(initial_block_tops, reedit_block_tops)) {
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
  }
  CHECK(block_tops_close(initial_block_tops, reedit_block_tops));
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_duke_psd_seth_text_edit_preview_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Duke nukem mobile.psd");
  patchy::test::skip_unless_exists(path);

  auto document = patchy::psd::DocumentIo::read_file(path);
  struct TextTarget {
    patchy::LayerId id{};
    QRect bounds;
  };
  std::optional<TextTarget> target;
  const std::function<void(const std::vector<patchy::Layer>&)> find_target =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (target.has_value()) {
            return;
          }
          if (layer.kind() == patchy::LayerKind::Group) {
            find_target(layer.children());
            continue;
          }
          const auto text = layer.metadata().find(patchy::kLayerMetadataText);
          if (text == layer.metadata().end() ||
              !QString::fromStdString(text->second).contains(QStringLiteral("I did all the programming"),
                                                             Qt::CaseInsensitive)) {
            continue;
          }
          const auto bounds = layer.bounds();
          target = TextTarget{layer.id(), QRect(bounds.x, bounds.y, bounds.width, bounds.height)};
        }
      };
  find_target(document.layers());
  CHECK(target.has_value());
  CHECK(!target->bounds.isEmpty());
  document.set_active_layer(target->id);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Duke Nukem Mobile Seth"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->zoom_to_document_rect(target->bounds.adjusted(-280, -220, 280, 220));
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_show_transform_controls(false);
  const QPoint move_delta(26, -14);
  const auto move_start = canvas->widget_position_for_document_point(target->bounds.center());
  const auto move_end = canvas->widget_position_for_document_point(target->bounds.center() + move_delta);
  drag(*canvas, move_start, move_end);
  target->bounds.translate(move_delta);
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_widget_point = canvas->widget_position_for_document_point(target->bounds.center());
  // The layer keeps Photoshop's raster since import no longer regenerates big-effect
  // text, so entering the editor may warn about the fixture's missing font.
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  process_events_for(420);
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  CHECK(editor->property("patchy.textPreviewLayerId").isValid());
  save_widget_artifact("ui_duke_seth_text_edit_preview", *canvas);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

// The fixture's point-text layers store a small base point size scaled up ~3.7x by the text
// transform.  The live edit preview used to resample the base-size raster through the transform,
// so the text went blurry for the whole session and only snapped sharp on commit; the preview must
// come from the same crisp render-through-transform path the commit uses.  Committing twice with
// no text change must also be stable: same pixels, same stored point size (no "reflow" between
// sessions).
void ui_audio_splitter_scaled_psd_text_edit_preview_stays_crisp_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("AudioSplitterProject.psd");
  patchy::test::skip_unless_exists(path);
  // The fixture's text face (Century Gothic); offscreen does not enumerate installed fonts.
  register_test_fonts(TestFontRole::CenturyGothic);

  auto document = patchy::psd::DocumentIo::read_file(path);
  struct TextTarget {
    patchy::LayerId id{};
    QRect bounds;
  };
  std::optional<TextTarget> target;
  for (const auto& layer : document.layers()) {
    const auto text = layer.metadata().find(patchy::kLayerMetadataText);
    if (text != layer.metadata().end() &&
        QString::fromStdString(text->second).contains(QStringLiteral("Dual TRRS Female"), Qt::CaseInsensitive)) {
      const auto bounds = layer.bounds();
      target = TextTarget{layer.id(), QRect(bounds.x, bounds.y, bounds.width, bounds.height)};
    }
  }
  CHECK(target.has_value());
  CHECK(!target->bounds.isEmpty());

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Audio Splitter"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->zoom_to_document_rect(target->bounds.adjusted(-160, -160, 160, 160));
  QApplication::processEvents();

  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto run_noop_edit_session = [&](QPoint document_hit, patchy::PixelBuffer& preview_pixels,
                                         patchy::Rect& preview_bounds) -> bool {
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    QApplication::processEvents();
    accept_missing_psd_text_font_warning_if_present();
    const auto hit = canvas->widget_position_for_document_point(document_hit);
    send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    if (editor == nullptr) {
      return false;
    }
    process_events_for(380);
    if (editor->property("patchy.textPreviewLayerId").isValid()) {
      const auto preview_id =
          static_cast<patchy::LayerId>(editor->property("patchy.textPreviewLayerId").toULongLong());
      if (auto* preview_layer = doc.find_layer(preview_id); preview_layer != nullptr) {
        preview_pixels = preview_layer->pixels();
        preview_bounds = preview_layer->bounds();
      }
    }
    // Commit with no text change (apply keeps what you saw on screen).
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr;
  };
  const auto mean_alpha_difference = [](const patchy::PixelBuffer& a, const patchy::PixelBuffer& b) -> double {
    if (a.empty() || b.empty() || a.width() != b.width() || a.height() != b.height()) {
      return 255.0;
    }
    double total = 0.0;
    for (std::int32_t y = 0; y < a.height(); ++y) {
      for (std::int32_t x = 0; x < a.width(); ++x) {
        total += std::abs(static_cast<int>(a.pixel(x, y)[3]) - static_cast<int>(b.pixel(x, y)[3]));
      }
    }
    return total / (static_cast<double>(a.width()) * static_cast<double>(a.height()));
  };
  const auto layer_text_size = [&]() -> std::string {
    const auto* layer = doc.find_layer(target->id);
    if (layer == nullptr) {
      return std::string();
    }
    const auto found = layer->metadata().find(patchy::kLayerMetadataTextSize);
    return found == layer->metadata().end() ? std::string() : found->second;
  };

  patchy::PixelBuffer first_preview_pixels;
  patchy::Rect first_preview_bounds{};
  const bool first_session_ok = run_noop_edit_session(target->bounds.center(), first_preview_pixels,
                                                      first_preview_bounds);
  CHECK(first_session_ok);
  CHECK(!first_preview_pixels.empty());
  auto* committed_layer = doc.find_layer(target->id);
  CHECK(committed_layer != nullptr);
  const auto first_commit_pixels = committed_layer->pixels();
  const auto first_commit_bounds = committed_layer->bounds();
  const auto first_commit_size = layer_text_size();
  CHECK(!first_commit_size.empty());

  ensure_artifact_dir();
  CHECK(flattened_on_white(first_preview_pixels)
            .save(QStringLiteral("test-artifacts/ui_audio_splitter_text_edit_preview.png")));
  CHECK(flattened_on_white(first_commit_pixels)
            .save(QStringLiteral("test-artifacts/ui_audio_splitter_text_first_commit.png")));

  // The on-screen edit preview must be the same crisp pixels the commit produces.
  CHECK(first_preview_bounds.x == first_commit_bounds.x);
  CHECK(first_preview_bounds.y == first_commit_bounds.y);
  CHECK(first_preview_bounds.width == first_commit_bounds.width);
  CHECK(first_preview_bounds.height == first_commit_bounds.height);
  CHECK(mean_alpha_difference(first_preview_pixels, first_commit_pixels) < 1.5);

  // A second no-op session must not change the raster or the stored point size.
  const auto second_hit = QPoint(first_commit_bounds.x + first_commit_bounds.width / 2,
                                 first_commit_bounds.y + first_commit_bounds.height / 2);
  patchy::PixelBuffer second_preview_pixels;
  patchy::Rect second_preview_bounds{};
  const bool second_session_ok = run_noop_edit_session(second_hit, second_preview_pixels, second_preview_bounds);
  CHECK(second_session_ok);
  CHECK(!second_preview_pixels.empty());
  committed_layer = doc.find_layer(target->id);
  CHECK(committed_layer != nullptr);
  const auto second_commit_pixels = committed_layer->pixels();
  const auto second_commit_bounds = committed_layer->bounds();
  CHECK(flattened_on_white(second_commit_pixels)
            .save(QStringLiteral("test-artifacts/ui_audio_splitter_text_second_commit.png")));
  CHECK(layer_text_size() == first_commit_size);
  CHECK(second_commit_bounds.x == first_commit_bounds.x);
  CHECK(second_commit_bounds.y == first_commit_bounds.y);
  CHECK(second_commit_bounds.width == first_commit_bounds.width);
  CHECK(second_commit_bounds.height == first_commit_bounds.height);
  CHECK(mean_alpha_difference(first_commit_pixels, second_commit_pixels) < 1.5);
}

void ui_text_reedit_preserves_rich_text_spacing() {
  patchy::Document document(900, 700, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(900, 700, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Text Stability"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.75);
  QApplication::processEvents();

  auto* text_size = window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(text_size != nullptr);
  CHECK(style_combo != nullptr);
  // Directly-constructed Document: core default 300 ppi, not the startup doc's 72.
  text_size->setValue(text_points_for_pixels(72, 300.0));
  // New text seeds from the style picker now that the bar has no B button.
  const auto bold_row = style_combo->findData(QStringLiteral("Bold"));
  CHECK(bold_row > 0);
  style_combo->setCurrentIndex(bold_row);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(80, 80)),
       canvas->widget_position_for_document_point(QPoint(820, 620)));
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  const auto title_size = std::max(8, static_cast<int>(std::round(72.0 * canvas->zoom())));
  const auto body_size = std::max(8, static_cast<int>(std::round(36.0 * canvas->zoom())));
  QFont title_font = editor->font();
  title_font.setPixelSize(title_size);
  title_font.setBold(true);
  QFont body_font = editor->font();
  body_font.setPixelSize(body_size);
  body_font.setBold(true);
  QTextCharFormat title_format;
  title_format.setFont(title_font);
  title_format.setForeground(QBrush(QColor(35, 30, 59)));
  QTextCharFormat body_format;
  body_format.setFont(body_font);
  body_format.setForeground(QBrush(QColor(35, 30, 59)));
  QTextCursor rich_cursor(editor->document());
  rich_cursor.select(QTextCursor::Document);
  rich_cursor.removeSelectedText();
  rich_cursor.insertText(QStringLiteral("Duke Nukem Mobile\n\n"), title_format);
  rich_cursor.insertText(QStringLiteral("(for the Tapwave Zodiac released by Machineworks Northwest, 2004)\n\n"),
                         body_format);
  rich_cursor.insertText(
      QStringLiteral("Ever heard of the the Tapwave Zodiac?  It's a failed handheld that was released in 2003.\n\n"),
      body_format);
  rich_cursor.insertText(QStringLiteral(
                             "All the Zodiacs today have gross ass disintegrated left and right shoulder buttons due "
                             "to the poor choice of materials."),
                         body_format);
  editor->setTextCursor(rich_cursor);
  QApplication::processEvents();
  const auto editor_block_tops = [](const QTextEdit& text_editor) {
    std::vector<int> tops;
    const auto* layout = text_editor.document()->documentLayout();
    for (auto block = text_editor.document()->begin(); block.isValid(); block = block.next()) {
      tops.push_back(static_cast<int>(std::round(layout->blockBoundingRect(block).top())));
    }
    return tops;
  };
  const auto block_tops_close = [](const std::vector<int>& expected, const std::vector<int>& actual) {
    if (actual.size() != expected.size()) {
      return false;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
      if (std::abs(actual[index] - expected[index]) > 2) {
        return false;
      }
    }
    return true;
  };
  const auto initial_block_tops = editor_block_tops(*editor);
  CHECK(initial_block_tops.size() >= 6U);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonDblClick, canvas->widget_position_for_document_point(QPoint(100, 100)),
             Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  process_events_for(80);
  // Whether the re-edit arms the extended-box preview depends on whether the last line that
  // fits the frame hangs descenders past it (docs/area-text.md, "Box text overflow"); the
  // block positions must hold either way.
  const auto first_reedit_tops = editor_block_tops(*editor);
  if (!block_tops_close(initial_block_tops, first_reedit_tops)) {
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
  }
  CHECK(block_tops_close(initial_block_tops, first_reedit_tops));

  const auto plain_text = editor->toPlainText();
  const auto selection_end = plain_text.indexOf(QStringLiteral("All the Zodiacs"));
  CHECK(selection_end > 0);
  QTextCursor selection_cursor(editor->document());
  selection_cursor.setPosition(0);
  selection_cursor.setPosition(selection_end, QTextCursor::KeepAnchor);
  editor->setTextCursor(selection_cursor);
  QApplication::processEvents();
  CHECK(editor->textCursor().hasSelection());
  QTextCursor end_cursor(editor->document());
  end_cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(end_cursor);
  QApplication::processEvents();
  CHECK(!editor->textCursor().hasSelection());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonDblClick, canvas->widget_position_for_document_point(QPoint(100, 100)),
             Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  process_events_for(80);
  const auto second_reedit_tops = editor_block_tops(*editor);
  if (!block_tops_close(initial_block_tops, second_reedit_tops)) {
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
  }
  CHECK(block_tops_close(initial_block_tops, second_reedit_tops));
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

// Deferred Move commit fixture: a blue 60x60 layer on white at zoom 1, the
// proxy preview latched on the first live frame (PATCHY_MOVE_LIVE_LATCH_MS=0)
// so the release takes the accurate-patch route, and a kDeferredMoveRenderDelayMs
// worker delay so the job is observably pending after the release returns. A step that
// waited for the worker would take the whole delay, so "did not wait" is elapsed below
// half of it: far above the step's own cost on a loaded host.
constexpr int kDeferredMoveRenderDelayMs = 4000;
// Tests that never compare an elapsed time with the delay only need the job to stay
// pending across a few event passes (the badge test's 300 ms window is the longest),
// so they run with this shorter delay; each settle then waits 1 s, not 4.
constexpr int kDeferredMovePendingOnlyDelayMs = 1000;

struct DeferredMoveScene {
  patchy::ui::MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};
  patchy::LayerId layer_id{};
  EnvironmentVariableRestorer restore_render_delay{"PATCHY_PROCESSING_RENDER_TEST_DELAY_MS"};
  EnvironmentVariableRestorer restore_latch{"PATCHY_MOVE_LIVE_LATCH_MS"};

  explicit DeferredMoveScene(int render_delay_ms = kDeferredMoveRenderDelayMs) {
    patchy::Document document(400, 300, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Background",
                             solid_pixels(400, 300, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
    patchy::Layer layer(document.allocate_layer_id(), "Deferred Move",
                        solid_pixels(60, 60, patchy::PixelFormat::rgba8(), QColor(20, 90, 235)));
    layer_id = layer.id();
    layer.set_bounds(patchy::Rect{40, 40, 60, 60});
    document.add_layer(std::move(layer));
    document.set_active_layer(layer_id);
    window.add_document_session(std::move(document), QStringLiteral("Deferred Move"));
    show_window(window);
    canvas = require_canvas(window);
    canvas->set_tool(patchy::ui::CanvasTool::Move);
    canvas->set_show_transform_controls(false);
    canvas->set_auto_select_layer(false);
    canvas->set_snap_enabled(false);
    canvas->set_zoom(1.0);
    canvas->set_selected_layer_ids({layer_id});
    QApplication::processEvents();
    canvas->force_refresh();
    QApplication::processEvents();
    settle();
    qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("0"));
    qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(render_delay_ms));
  }

  void settle() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas->render_settled());
  }

  // Press at `from` (document space), two moves (the second one on the proxy),
  // release 50 px right of the press; returns the release's elapsed ms.
  double drag_right(QPoint from) {
    const auto start = canvas->widget_position_for_document_point(from);
    send_mouse(*canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    const auto released = std::chrono::steady_clock::now();
    send_mouse(*canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - released).count();
  }

  int layer_x() {
    const auto* layer = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(layer_id);
    return layer != nullptr ? layer->bounds().x : -1;
  }

  QImage reference_image() {
    qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
    canvas->force_refresh();
    settle();
    return render_widget_image(*canvas);
  }
};

// A Move release that would block behind the processing overlay mutates the
// document at once, keeps the preview frame on screen, and lands the accurate
// patches from a worker (a 4000x2781 styled poster paid 9-19 s per release).
void ui_move_release_defers_accurate_patches_behind_a_hold() {
  DeferredMoveScene scene;
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(scene.window);
  const auto before = scene.canvas->render_cache_diagnostics();
  const auto release_ms = scene.drag_right(QPoint(70, 70));
  CHECK(release_ms < kDeferredMoveRenderDelayMs / 2);
  CHECK(scene.canvas->move_commit_job_pending());
  CHECK(!scene.canvas->render_settled());
  CHECK(scene.canvas->render_cache_diagnostics().move_deferred_commits == before.move_deferred_commits + 1);
  CHECK(scene.layer_x() == 90);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(scene.window) == undo_before + 1);
  // The hold already shows the layer at its committed place.
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), QColor(Qt::white), 8));

  scene.settle();
  CHECK(!scene.canvas->move_commit_job_pending());
  CHECK(scene.canvas->render_cache_diagnostics().move_precommit_patches == before.move_precommit_patches + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), QColor(Qt::white), 8));
  const auto committed = render_widget_image(*scene.canvas);
  CHECK(images_equal_rgba(committed, scene.reference_image()));
}

// While the deferred commit's accurate render is still running, the canvas
// shows the held preview frame: past the standard overlay delay the
// "Processing..." badge says so (a 4000x2781 styled poster takes 2-10 s per
// Move, Undo, or Redo to catch up, and the frozen frame read as broken).
void ui_move_deferred_commit_shows_processing_badge_after_delay() {
  EnvironmentVariableRestorer restore_overlay_delay{"PATCHY_PROCESSING_OVERLAY_DELAY_MS"};
  DeferredMoveScene scene(kDeferredMovePendingOnlyDelayMs);
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("100"));
  scene.drag_right(QPoint(70, 70));
  CHECK(scene.canvas->move_commit_job_pending());
  // Inside the delay: nothing yet.
  CHECK(!scene.canvas->background_refresh_overlay_visible());
  const auto frames_before = scene.canvas->render_cache_diagnostics().processing_overlay_frames;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  while (std::chrono::steady_clock::now() < deadline && scene.canvas->move_commit_job_pending()) {
    QApplication::processEvents();
    QThread::msleep(10);
  }
  CHECK(scene.canvas->move_commit_job_pending());
  CHECK(scene.canvas->background_refresh_overlay_visible());
  // The animation timer kept itself alive to paint it.
  CHECK(scene.canvas->render_cache_diagnostics().processing_overlay_frames > frames_before);
  scene.settle();
  CHECK(!scene.canvas->move_commit_job_pending());
  CHECK(!scene.canvas->background_refresh_overlay_visible());
}

// A document change while the job is pending (Undo here) drops the job and
// refreshes the stale region itself.
void ui_move_deferred_commit_yields_to_undo() {
  DeferredMoveScene scene(kDeferredMovePendingOnlyDelayMs);
  scene.drag_right(QPoint(70, 70));
  CHECK(scene.canvas->move_commit_job_pending());
  patchy::ui::MainWindowTestAccess::undo(scene.window);
  QApplication::processEvents();
  CHECK(!scene.canvas->move_commit_job_pending());
  CHECK(scene.layer_x() == 40);
  scene.settle();
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), QColor(Qt::white), 8));
  const auto restored = render_widget_image(*scene.canvas);
  CHECK(images_equal_rgba(restored, scene.reference_image()));
}

// An arrow-key nudge whose patch would hold the key handler (here a layer with effects
// over more than a megapixel) moves the layer at once and renders the patch on the Move
// commit worker. A held key replaces the request before its render ends; the render in
// flight still lands, so the canvas keeps showing frames (before, a nudge of this layer
// took 300 ms in the handler on 32 threads, and a full-canvas layer showed no frame until
// the key came up). The settled canvas is a fresh render's pixels, and Undo drops the job.
void ui_arrow_nudge_defers_slow_patches_and_lands_frames_while_held() {
  EnvironmentVariableRestorer restore_render_delay{"PATCHY_PROCESSING_RENDER_TEST_DELAY_MS"};
  // The "Processing..." badge would be drawn over the pixels this test reads.
  EnvironmentVariableRestorer restore_overlay_delay{"PATCHY_PROCESSING_OVERLAY_DELAY_MS"};
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("600000"));
  constexpr int kWidth = 2000;
  constexpr int kHeight = 1400;
  const QColor ink(20, 90, 235);
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer chip(document.allocate_layer_id(), "Chip",
                     solid_pixels(80, 80, patchy::PixelFormat::rgba8(), QColor(200, 60, 40)));
  const auto chip_id = chip.id();
  chip.set_bounds(patchy::Rect{40, 40, 80, 80});
  document.add_layer(std::move(chip));
  patchy::Layer styled(document.allocate_layer_id(), "Styled", solid_pixels(1300, 850, patchy::PixelFormat::rgba8(), ink));
  const auto styled_id = styled.id();
  styled.set_bounds(patchy::Rect{300, 250, 1300, 850});
  {
    auto& shadow = styled.layer_style().drop_shadows.emplace_back();
    shadow.enabled = true;
    shadow.distance = 12.0F;
    shadow.size = 10.0F;
    auto& glow = styled.layer_style().outer_glows.emplace_back();
    glow.enabled = true;
    glow.size = 14.0F;
  }
  document.add_layer(std::move(styled));
  document.set_active_layer(styled_id);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Deferred Nudge"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  canvas->set_show_transform_controls(false);
  canvas->set_auto_select_layer(false);
  canvas->set_snap_enabled(false);
  canvas->set_selected_layer_ids({styled_id});
  // The layer's right edge, where each nudge turns one more column into the layer's color.
  canvas->zoom_to_document_rect(QRect(1480, 560, 240, 160));
  canvas->setFocus();
  QApplication::processEvents();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto settle = [canvas] {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
    }
    CHECK(canvas->render_settled());
  };
  const auto reference = [&] {
    qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
    canvas->force_refresh();
    settle();
    return render_widget_image(*canvas);
  };
  const auto layer_x = [&doc](patchy::LayerId id) { return std::as_const(doc).find_layer(id)->bounds().x; };
  canvas->force_refresh();
  settle();
  constexpr int kRenderDelayMs = 1500;
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kRenderDelayMs));

  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto before = canvas->render_cache_diagnostics();
  const auto pressed = std::chrono::steady_clock::now();
  send_key(*canvas, Qt::Key_Right);
  send_key(*canvas, Qt::Key_Right);
  const auto keys_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pressed).count();
  // Neither key waited for a render, and both moved the layer and recorded history.
  CHECK(keys_ms < kRenderDelayMs / 2);
  CHECK(canvas->move_commit_job_pending());
  CHECK(!canvas->render_settled());
  CHECK(layer_x(styled_id) == 302);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 2);
  auto diagnostics = canvas->render_cache_diagnostics();
  CHECK(diagnostics.move_deferred_commits == before.move_deferred_commits + 2);
  CHECK(diagnostics.partial_patches == before.partial_patches);
  CHECK(diagnostics.full_refreshes == before.full_refreshes);

  // The first key's render lands while the second key's is still owed: the frame shows
  // the layer one pixel along.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
  while (canvas->render_cache_diagnostics().move_intermediate_patches == before.move_intermediate_patches &&
         std::chrono::steady_clock::now() < deadline) {
    QApplication::processEvents();
  }
  CHECK(canvas->render_cache_diagnostics().move_intermediate_patches == before.move_intermediate_patches + 1);
  CHECK(canvas->move_commit_job_pending());
  CHECK(color_close(canvas_pixel_center(*canvas, QPoint(1600, 640)), ink, 4));
  CHECK(!color_close(canvas_pixel_center(*canvas, QPoint(1601, 640)), ink, 4));

  settle();
  CHECK(!canvas->move_commit_job_pending());
  CHECK(canvas->render_cache_diagnostics().move_precommit_patches == before.move_precommit_patches + 1);
  CHECK(color_close(canvas_pixel_center(*canvas, QPoint(1601, 640)), ink, 4));
  CHECK(!color_close(canvas_pixel_center(*canvas, QPoint(1602, 640)), ink, 4));
  {
    const auto landed = render_widget_image(*canvas);
    CHECK(images_equal_rgba(landed, reference()));
  }

  // Undo while a nudge's render is pending drops the job and shows the earlier state.
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kRenderDelayMs));
  send_key(*canvas, Qt::Key_Right);
  CHECK(canvas->move_commit_job_pending());
  CHECK(layer_x(styled_id) == 303);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(!canvas->move_commit_job_pending());
  CHECK(layer_x(styled_id) == 302);
  settle();
  CHECK(color_close(canvas_pixel_center(*canvas, QPoint(1601, 640)), ink, 4));
  CHECK(!color_close(canvas_pixel_center(*canvas, QPoint(1602, 640)), ink, 4));
  {
    const auto restored = render_widget_image(*canvas);
    CHECK(images_equal_rgba(restored, reference()));
  }

  // A small plain layer still patches in the key handler.
  doc.set_active_layer(chip_id);
  canvas->set_selected_layer_ids({chip_id});
  QApplication::processEvents();
  settle();
  const auto before_chip = canvas->render_cache_diagnostics();
  send_key(*canvas, Qt::Key_Right);
  CHECK(layer_x(chip_id) == 41);
  CHECK(!canvas->move_commit_job_pending());
  diagnostics = canvas->render_cache_diagnostics();
  CHECK(diagnostics.move_deferred_commits == before_chip.move_deferred_commits);
  CHECK(diagnostics.partial_patches == before_chip.partial_patches + 1);
  settle();
  {
    const auto patched = render_widget_image(*canvas);
    CHECK(images_equal_rgba(patched, reference()));
  }
}

// A full background refresh that outlives the badge delay must still land.
// The badge animation repaints the canvas every 80 ms, and each repaint used
// to mark the in-flight refresh pending, so every completion discarded its
// frame and restarted: Undo after a filter on a 16-bit photo (a recomposite
// slower than the 1 s badge delay) spun "Processing..." forever.
void ui_background_refresh_lands_while_processing_badge_animates() {
  patchy::Document document(96, 96, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(96, 96, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  // Enough layers for the deferred full-refresh route (kDeferFullRefreshMinLayers).
  for (int index = 0; index < 200; ++index) {
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Layer " + std::to_string(index),
                                    solid_pixels(1, 1, patchy::PixelFormat::rgba8(), QColor(80, 140, 210))));
  }
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Badge Refresh"));
  show_window(window);
  auto* canvas = require_canvas(window);
  const auto settle = [canvas](std::chrono::milliseconds budget) {
    const auto deadline = std::chrono::steady_clock::now() + budget;
    while (!canvas->render_settled() && std::chrono::steady_clock::now() < deadline) {
      QApplication::processEvents();
      QThread::msleep(5);
    }
    return canvas->render_settled();
  };
  QApplication::processEvents();
  canvas->force_refresh();
  CHECK(settle(std::chrono::seconds(30)));

  EnvironmentVariableRestorer restore_overlay_delay{"PATCHY_PROCESSING_OVERLAY_DELAY_MS"};
  EnvironmentVariableRestorer restore_render_delay{"PATCHY_PROCESSING_RENDER_TEST_DELAY_MS"};
  qputenv("PATCHY_PROCESSING_OVERLAY_DELAY_MS", QByteArray("0"));
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("300"));

  const auto before = canvas->render_cache_diagnostics();
  canvas->document_changed();  // the full invalidation an Undo issues
  QApplication::processEvents();
  CHECK(!canvas->render_settled());
  // Room for several worker passes: the refresh lands once while the badge
  // keeps animating (and repainting) over it.
  CHECK(settle(std::chrono::milliseconds(1500)));
  const auto after = canvas->render_cache_diagnostics();
  CHECK(after.full_refreshes == before.full_refreshes + 1);
  CHECK(after.processing_overlay_frames > before.processing_overlay_frames);
  CHECK(!canvas->background_refresh_overlay_visible());
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
}

// Readers that need exact pixels (the Magic Wand with Sample All Layers reads
// the composite) wait for the pending job instead of sampling the stale region.
void ui_move_deferred_commit_serves_exact_pixels_to_readers() {
  DeferredMoveScene scene(kDeferredMovePendingOnlyDelayMs);
  scene.drag_right(QPoint(70, 70));
  CHECK(scene.canvas->move_commit_job_pending());
  scene.canvas->set_tool(patchy::ui::CanvasTool::MagicWand);
  scene.canvas->set_wand_sample_all_layers(true);
  const auto click = scene.canvas->widget_position_for_document_point(QPoint(140, 70));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!scene.canvas->move_commit_job_pending());
  CHECK(scene.canvas->selected_document_rect() == QRect(90, 40, 60, 60));
}

// A second drag of the same layer while the first job is pending restarts one
// job over both regions; the cache ends exact and both moves are undoable.
void ui_move_second_drag_while_commit_pending_merges_jobs() {
  DeferredMoveScene scene(kDeferredMovePendingOnlyDelayMs);
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(scene.window);
  const auto before = scene.canvas->render_cache_diagnostics();
  scene.drag_right(QPoint(70, 70));
  CHECK(scene.canvas->move_commit_job_pending());
  scene.drag_right(QPoint(120, 70));
  CHECK(scene.canvas->move_commit_job_pending());
  CHECK(scene.canvas->render_cache_diagnostics().move_deferred_commits == before.move_deferred_commits + 2);
  CHECK(scene.layer_x() == 140);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(scene.window) == undo_before + 2);
  scene.settle();
  CHECK(!scene.canvas->move_commit_job_pending());
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(190, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(100, 70)), QColor(Qt::white), 8));
  const auto committed = render_widget_image(*scene.canvas);
  CHECK(images_equal_rgba(committed, scene.reference_image()));
  patchy::ui::MainWindowTestAccess::undo(scene.window);
  patchy::ui::MainWindowTestAccess::undo(scene.window);
  QApplication::processEvents();
  scene.settle();
  CHECK(scene.layer_x() == 40);
}

void ui_move_cold_preview_is_async_and_uses_latest_delta() {
  DeferredMoveScene scene;
  // Only the steps that compare an elapsed time with kDeferredMoveRenderDelayMs, and the
  // Undo racing those workers, run with the long delay. Plain settles run without one and
  // the untimed cancel and commit with this shorter delay, which still keeps their work
  // pending across the checks made right after the input.
  constexpr int kUntimedDelayMs = 1000;
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
  auto& doc = patchy::ui::MainWindowTestAccess::document(scene.window);
  // Deep but small: exercises the production async threshold without a large
  // fixture or a timing dependency on the compositor's natural speed.
  for (int i = 0; i < 200; ++i) {
    doc.add_layer(patchy::Layer(doc.allocate_layer_id(), "Empty", patchy::PixelBuffer()));
  }
  doc.set_active_layer(scene.layer_id);
  scene.canvas->document_changed();
  scene.settle();
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  scene.canvas->set_rulers_visible(false);
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kDeferredMoveRenderDelayMs));
  // The band ends above the drag outline, which sits on the row just outside
  // the layer's top edge.
  const int layer_top = scene.canvas->widget_position_for_document_point(QPoint(40, 40)).y();
  const QRect badge_area(0, 0, scene.canvas->width(), std::min(80, layer_top - 1));
  const auto no_badge = render_widget_image(*scene.canvas).copy(badge_area);
  const auto before = scene.canvas->render_cache_diagnostics();
  const auto start = scene.canvas->widget_position_for_document_point(QPoint(70, 70));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  const auto began = std::chrono::steady_clock::now();
  send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(50, 0), Qt::NoButton, Qt::LeftButton);
  const auto first_feedback_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
  CHECK(first_feedback_ms < kDeferredMoveRenderDelayMs / 2);
  CHECK(scene.canvas->render_cache_diagnostics().move_proxy_previews == before.move_proxy_previews);
  CHECK(!scene.canvas->processing_overlay_visible());
  const auto first_badge = render_widget_image(*scene.canvas).copy(badge_area);
  CHECK(!images_equal_rgba(no_badge, first_badge));
  save_widget_artifact("ui_move_cold_preview_building", *scene.canvas);
  const auto first_frame = scene.canvas->render_cache_diagnostics().processing_overlay_frames;
  // No more pointer events: the spinner must keep animating on its own.
  CHECK(process_events_until([&] {
    return scene.canvas->render_cache_diagnostics().processing_overlay_frames > first_frame;
  }, kDeferredMoveRenderDelayMs / 2));
  CHECK(scene.canvas->render_cache_diagnostics().move_proxy_previews == before.move_proxy_previews);
  CHECK(!images_equal_rgba(first_badge, render_widget_image(*scene.canvas).copy(badge_area)));
  // The running preview worker keeps its 4 s; only work launched from here on is shorter.
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kUntimedDelayMs));
  scene.settle();
  CHECK(scene.canvas->render_cache_diagnostics().move_proxy_previews == before.move_proxy_previews + 1);
  CHECK(images_equal_rgba(no_badge, render_widget_image(*scene.canvas).copy(badge_area)));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), QColor(20, 90, 235), 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), QColor(Qt::white), 8));
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  scene.settle();
  const auto committed = render_widget_image(*scene.canvas);
  CHECK(images_equal_rgba(committed, scene.reference_image()));

  // Release before preparation finishes, then Undo while both workers may be
  // alive. Neither completion may install the abandoned preview/document.
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
  scene.canvas->document_changed();
  scene.settle();
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kDeferredMoveRenderDelayMs));
  CHECK(scene.drag_right(QPoint(120, 70)) < kDeferredMoveRenderDelayMs / 2);
  CHECK(scene.layer_x() == 140);
  // A released drag must not keep claiming that it is building a drag preview.
  CHECK(images_equal_rgba(no_badge, render_widget_image(*scene.canvas).copy(badge_area)));
  patchy::ui::MainWindowTestAccess::undo(scene.window);
  scene.settle();
  CHECK(scene.layer_x() == 90);
  const auto restored = render_widget_image(*scene.canvas);
  CHECK(images_equal_rgba(restored, scene.reference_image()));

  scene.canvas->document_changed();
  scene.settle();
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kUntimedDelayMs));
  const auto cancel_start = scene.canvas->widget_position_for_document_point(QPoint(120, 70));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, cancel_start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseMove, cancel_start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(!images_equal_rgba(no_badge, render_widget_image(*scene.canvas).copy(badge_area)));
  QFocusEvent focus_out(QEvent::FocusOut, Qt::OtherFocusReason);
  QApplication::sendEvent(scene.canvas, &focus_out);
  CHECK(images_equal_rgba(no_badge, render_widget_image(*scene.canvas).copy(badge_area)));
  scene.settle();
  CHECK(images_equal_rgba(no_badge, render_widget_image(*scene.canvas).copy(badge_area)));
}

// A drag released before its background preview finished used to throw that work away, so
// on a large document quick drags of a layer never got past the dashed outline, however
// often it was dragged (November 2026, the 4000x2781 pinball poster: 0.9 to 1.2 s of
// preparation discarded at every release). The worker now finishes for the selection's
// next drag, which starts on the proxy at once.
void ui_move_short_drag_keeps_its_background_preview_for_the_next_drag() {
  DeferredMoveScene scene;
  auto& doc = patchy::ui::MainWindowTestAccess::document(scene.window);
  // Deep but small: the production threshold for background preparation.
  for (int i = 0; i < 200; ++i) {
    doc.add_layer(patchy::Layer(doc.allocate_layer_id(), "Empty", patchy::PixelBuffer()));
  }
  doc.set_active_layer(scene.layer_id);
  scene.canvas->document_changed();
  scene.settle();
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  scene.canvas->set_rulers_visible(false);
  constexpr int kShortDelayMs = 400;
  const QColor ink(20, 90, 235);
  const auto diagnostics = [&] { return scene.canvas->render_cache_diagnostics(); };
  // Press at `from` and move 20 px right with the button still down.
  const auto press_and_move = [&](QPoint from) {
    const auto start = scene.canvas->widget_position_for_document_point(from);
    send_mouse(*scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
    return start;
  };

  // 1. One short drag (layer 40 -> 90): no preview while it lasted, the worker lands after.
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kShortDelayMs));
  const auto before = diagnostics();
  scene.drag_right(QPoint(70, 70));
  CHECK(scene.layer_x() == 90);
  CHECK(diagnostics().move_proxy_previews == before.move_proxy_previews);
  CHECK(diagnostics().move_preview_adoptions == before.move_preview_adoptions);
  scene.settle();
  CHECK(diagnostics().move_preview_adoptions == before.move_preview_adoptions + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), QColor(Qt::white), 8));

  // 2. The next drag of that layer is on the proxy from its first move. A worker started
  //    now would take four seconds, so the proxy on screen can only be the kept one.
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kDeferredMoveRenderDelayMs));
  auto start = press_and_move(QPoint(120, 70));
  CHECK(diagnostics().move_preview_cache_reuses == before.move_preview_cache_reuses + 1);
  CHECK(diagnostics().move_proxy_previews == before.move_proxy_previews + 1);
  // The layer (90..150) shows 20 px right of where the first drag left it.
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(165, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(100, 70)), QColor(Qt::white), 8));
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  CHECK(scene.layer_x() == 140);
  scene.settle();
  CHECK(images_equal_rgba(render_widget_image(*scene.canvas), scene.reference_image()));

  // 3. Two short drags in a row share one worker: its picture is from before both releases
  //    and must land where both of them left the layer (140 -> 190 -> 240).
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kShortDelayMs));
  const auto before_chain = diagnostics();
  scene.drag_right(QPoint(170, 70));
  scene.drag_right(QPoint(220, 70));
  CHECK(scene.layer_x() == 240);
  CHECK(diagnostics().move_proxy_previews == before_chain.move_proxy_previews);
  scene.settle();
  CHECK(diagnostics().move_preview_adoptions == before_chain.move_preview_adoptions + 1);
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kDeferredMoveRenderDelayMs));
  start = press_and_move(QPoint(270, 70));
  CHECK(diagnostics().move_proxy_previews == before_chain.move_proxy_previews + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(315, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(250, 70)), QColor(Qt::white), 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(200, 70)), QColor(Qt::white), 8));
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  CHECK(scene.layer_x() == 290);
  scene.settle();
  CHECK(images_equal_rgba(render_widget_image(*scene.canvas), scene.reference_image()));

  // 4. Anything else that changes the document drops the worker's picture: after Undo the
  //    layer is elsewhere and the backdrop may differ.
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kShortDelayMs));
  const auto before_undo = diagnostics();
  scene.drag_right(QPoint(320, 70));
  CHECK(scene.layer_x() == 340);
  patchy::ui::MainWindowTestAccess::undo(scene.window);
  scene.settle();
  CHECK(scene.layer_x() == 290);
  CHECK(diagnostics().move_preview_adoptions == before_undo.move_preview_adoptions);
  CHECK(images_equal_rgba(render_widget_image(*scene.canvas), scene.reference_image()));
}

// Free Transform on a large document keeps its two slow renders off the UI thread
// (November 2026, the 4000x2781 pinball poster: the first grab of a handle froze 2.5 s for
// the session base, and every release blocked 1.3 s for the exact patches). The base is
// requested when the session opens; the canvas keeps the document as it is until it lands.
// A release leaves the drag's last frame up while a worker renders the exact one.
void ui_free_transform_large_document_renders_in_the_background() {
  DeferredMoveScene scene;
  auto& doc = patchy::ui::MainWindowTestAccess::document(scene.window);
  // Content above the layer makes its preview a composite, and 200 layers is the
  // production threshold for background work.
  patchy::Layer above(doc.allocate_layer_id(), "Above",
                      solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  above.set_bounds(patchy::Rect{340, 20, 20, 20});
  doc.add_layer(std::move(above));
  for (int i = 0; i < 200; ++i) {
    doc.add_layer(patchy::Layer(doc.allocate_layer_id(), "Empty", patchy::PixelBuffer()));
  }
  doc.set_active_layer(scene.layer_id);
  scene.canvas->document_changed();
  scene.settle();
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  scene.canvas->set_rulers_visible(false);
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(scene.window);
  constexpr int kWorkerDelayMs = 700;
  const QColor ink(20, 90, 235);
  const auto diagnostics = [&] { return scene.canvas->render_cache_diagnostics(); };
  const auto elapsed_ms = [](auto&& step) {
    const auto started = std::chrono::steady_clock::now();
    step();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  };
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kWorkerDelayMs));
  const auto before = diagnostics();

  // 1. Opening the session and grabbing the box return at once; the base is still rendering.
  auto* transform_action = require_action(scene.window, "editFreeTransformAction");
  const auto open_ms = elapsed_ms([&] {
    transform_action->trigger();
    QApplication::processEvents();
  });
  CHECK(scene.canvas->free_transform_active());
  CHECK(open_ms < kWorkerDelayMs / 2.0);
  CHECK(!scene.canvas->render_settled());
  const auto start = scene.canvas->widget_position_for_document_point(QPoint(70, 70));
  const auto grab_ms = elapsed_ms([&] {
    send_mouse(*scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  });
  CHECK(grab_ms < kWorkerDelayMs / 2.0);
  CHECK(diagnostics().transform_background_bases == before.transform_background_bases);
  CHECK(diagnostics().awaited_renders == before.awaited_renders);
  // No base yet: the canvas still shows the document, the layer where it was.
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), ink, 8));

  // 2. The base lands with the button still down and the layer follows the pointer.
  scene.settle();
  CHECK(diagnostics().transform_background_bases == before.transform_background_bases + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(110, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(45, 70)), QColor(Qt::white), 8));
  send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(diagnostics().transform_proxy_previews == before.transform_proxy_previews + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(130, 70)), ink, 8));

  // 3. The release does not wait for the exact patches; the proxy stays up meanwhile.
  const auto release_ms = elapsed_ms([&] {
    send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  });
  CHECK(release_ms < kWorkerDelayMs / 2.0);
  CHECK(!scene.canvas->render_settled());
  CHECK(diagnostics().awaited_renders == before.awaited_renders);
  CHECK(diagnostics().transform_background_rest_renders == before.transform_background_rest_renders);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(60, 70)), QColor(Qt::white), 8));
  scene.settle();
  CHECK(diagnostics().transform_background_rest_renders == before.transform_background_rest_renders + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(140, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(60, 70)), QColor(Qt::white), 8));

  // 4. A second drag started while a release render is in flight drops that render and
  //    keeps the proxy on screen; its own release renders the frame that counts.
  auto again = scene.canvas->widget_position_for_document_point(QPoint(120, 70));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, again, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseMove, again + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseMove, again + QPoint(40, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, again + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  CHECK(!scene.canvas->render_settled());
  again = scene.canvas->widget_position_for_document_point(QPoint(170, 70));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, again, Qt::LeftButton, Qt::LeftButton);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(190, 70)), ink, 8));
  send_mouse(*scene.canvas, QEvent::MouseMove, again + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, again + QPoint(50, 0), Qt::LeftButton, Qt::NoButton);
  const auto rest_renders = diagnostics().transform_background_rest_renders;
  scene.settle();
  CHECK(diagnostics().transform_background_rest_renders == rest_renders + 1);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(240, 70)), ink, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(160, 70)), QColor(Qt::white), 8));

  // 5. Enter commits what the preview showed: 40 -> 90 -> 140 -> 190, exact pixels.
  send_key(*scene.canvas, Qt::Key_Return);
  scene.settle();
  CHECK(!scene.canvas->free_transform_active());
  CHECK(scene.layer_x() == 190);
  CHECK(images_equal_rgba(render_widget_image(*scene.canvas), scene.reference_image()));

  // 6. Escape while the base is still rendering leaves nothing behind.
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray::number(kWorkerDelayMs));
  const auto before_cancel = diagnostics();
  transform_action->trigger();
  QApplication::processEvents();
  CHECK(scene.canvas->free_transform_active());
  CHECK(!scene.canvas->render_settled());
  send_key(*scene.canvas, Qt::Key_Escape);
  CHECK(!scene.canvas->free_transform_active());
  scene.settle();
  CHECK(diagnostics().transform_background_bases == before_cancel.transform_background_bases);
  CHECK(scene.layer_x() == 190);
  CHECK(images_equal_rgba(render_widget_image(*scene.canvas), scene.reference_image()));
}

// An untouched session's first preview is the canvas's own pixels (no render of the layer's
// whole area at the first grab): a grab that does not move must leave the composite as it
// was, blend mode included.
void ui_free_transform_untouched_grab_keeps_the_composite() {
  DeferredMoveScene scene;
  auto& doc = patchy::ui::MainWindowTestAccess::document(scene.window);
  doc.find_layer(scene.layer_id)->set_blend_mode(patchy::BlendMode::Multiply);
  patchy::Layer below(doc.allocate_layer_id(), "Below",
                      solid_pixels(400, 300, patchy::PixelFormat::rgba8(), QColor(255, 200, 100)));
  const auto below_id = below.id();
  doc.add_layer(std::move(below));
  // Under the blue layer, over the white background.
  auto& layers = doc.layers();
  const auto found = std::find_if(layers.begin(), layers.end(), [&](const patchy::Layer& layer) { return layer.id() == below_id; });
  std::rotate(layers.begin() + 1, found, found + 1);
  doc.set_active_layer(scene.layer_id);
  scene.canvas->document_changed();
  scene.settle();
  scene.canvas->set_selected_layer_ids({scene.layer_id});
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(scene.window);
  qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
  // Live frames, not the scene's instant proxy latch: the drag below must show the blend.
  qputenv("PATCHY_MOVE_LIVE_LATCH_MS", QByteArray("100000"));
  // Off the box's center mark, which the session draws over the layer.
  const auto multiplied = canvas_pixel(*scene.canvas, QPoint(55, 58));
  CHECK(color_close(multiplied, QColor(20, 71, 92), 8));

  require_action(scene.window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(scene.canvas->free_transform_active());
  const auto start = scene.canvas->widget_position_for_document_point(QPoint(70, 70));
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  CHECK(canvas_pixel(*scene.canvas, QPoint(55, 58)) == multiplied);
  CHECK(canvas_pixel(*scene.canvas, QPoint(60, 85)) == multiplied);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(200, 150)), QColor(255, 200, 100), 8));
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
  CHECK(canvas_pixel(*scene.canvas, QPoint(55, 58)) == multiplied);
  // The first move renders the real preview, still multiplied.
  send_mouse(*scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(100, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(155, 58)), multiplied, 8));
  CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(55, 58)), QColor(255, 200, 100), 8));
  send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start + QPoint(100, 0), Qt::LeftButton, Qt::NoButton);
  send_key(*scene.canvas, Qt::Key_Escape);
  scene.settle();
  CHECK(!scene.canvas->free_transform_active());
}

// A latched Free Transform drag draws a styled layer with its effects (November 2026: the
// plain proxy showed the bare pixels inside the canvas while View > Show > Content Outside
// Canvas drew the same layer with its effects beyond the edge). Checked with that view
// option off and on, with the snapshot built inline and, on a large document, on a worker.
void ui_free_transform_latched_drag_draws_layer_effects() {
  const QColor ink(20, 90, 235);
  const QColor stroke_color(230, 35, 45);
  for (const bool large : {false, true}) {
    for (const bool outside : {false, true}) {
      DeferredMoveScene scene;
      auto& doc = patchy::ui::MainWindowTestAccess::document(scene.window);
      auto* layer = doc.find_layer(scene.layer_id);
      CHECK(layer != nullptr);
      if (layer == nullptr) {
        return;
      }
      layer->set_bounds(patchy::Rect{320, 40, 60, 60});
      patchy::LayerStroke stroke;
      stroke.enabled = true;
      stroke.blend_mode = patchy::BlendMode::Normal;
      stroke.color = patchy::RgbColor{230, 35, 45};
      stroke.opacity = 1.0F;
      stroke.size = 8.0F;
      stroke.position = patchy::LayerStrokePosition::Outside;
      layer->layer_style().strokes.push_back(stroke);
      if (large) {
        for (int i = 0; i < 200; ++i) {
          doc.add_layer(patchy::Layer(doc.allocate_layer_id(), "Empty", patchy::PixelBuffer()));
        }
      }
      doc.set_active_layer(scene.layer_id);
      qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
      scene.canvas->set_show_outside_canvas(outside);
      scene.canvas->document_changed();
      scene.settle();
      scene.canvas->set_selected_layer_ids({scene.layer_id});
      scene.canvas->set_rulers_visible(false);
      patchy::ui::MainWindowTestAccess::refresh_layer_ui(scene.window);
      const auto diagnostics = [&] { return scene.canvas->render_cache_diagnostics(); };
      const auto before = diagnostics();

      require_action(scene.window, "editFreeTransformAction")->trigger();
      QApplication::processEvents();
      scene.settle();
      CHECK(scene.canvas->free_transform_active());
      const auto start = scene.canvas->widget_position_for_document_point(QPoint(350, 70));
      send_mouse(*scene.canvas, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(10, 0), Qt::NoButton, Qt::LeftButton);
      scene.settle();
      send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
      // The layer now spans 380 to 440: 20 px on the 400 px canvas, the rest beyond it.
      send_mouse(*scene.canvas, QEvent::MouseMove, start + QPoint(60, 0), Qt::NoButton, Qt::LeftButton);
      scene.settle();
      CHECK(diagnostics().transform_proxy_previews == before.transform_proxy_previews + 1);
      CHECK(diagnostics().transform_styled_proxies == before.transform_styled_proxies + 1);
      CHECK((diagnostics().awaited_renders == before.awaited_renders) || !large);

      const auto frame = scene.canvas->grab().toImage();
      QDir().mkpath(QStringLiteral("test-artifacts"));
      frame.save(QStringLiteral("test-artifacts/free-transform-styled-drag-%1-%2.png")
                     .arg(large ? QStringLiteral("worker") : QStringLiteral("inline"),
                          outside ? QStringLiteral("outside-on") : QStringLiteral("outside-off")));
      const auto sample = [&](QPoint document_point) {
        const auto point = scene.canvas->widget_position_for_document_point(document_point);
        CHECK(frame.rect().contains(point));
        return frame.rect().contains(point) ? frame.pixelColor(point) : QColor();
      };
      // On the canvas: the layer, and its stroke where the bare pixels would leave white.
      CHECK(color_close(sample(QPoint(390, 60)), ink, 12));
      CHECK(color_close(sample(QPoint(375, 60)), stroke_color, 12));
      CHECK(color_close(sample(QPoint(390, 35)), stroke_color, 12));
      CHECK(color_close(sample(QPoint(365, 60)), QColor(Qt::white), 12));
      if (outside) {
        // Beyond the edge the dimmed pasteboard view draws the layer, never the full-strength blit.
        CHECK(!color_close(sample(QPoint(420, 60)), ink, 12));
        CHECK(!color_close(sample(QPoint(444, 60)), stroke_color, 12));
      } else {
        // With that view off the drag's own picture runs past the edge, effects included.
        CHECK(color_close(sample(QPoint(420, 60)), ink, 12));
        CHECK(color_close(sample(QPoint(444, 60)), stroke_color, 12));
      }

      // The release's exact frame agrees with what the drag showed on the canvas.
      send_mouse(*scene.canvas, QEvent::MouseButtonRelease, start + QPoint(60, 0), Qt::LeftButton, Qt::NoButton);
      scene.settle();
      CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(390, 60)), ink, 12));
      CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(375, 60)), stroke_color, 12));
      CHECK(color_close(canvas_pixel(*scene.canvas, QPoint(365, 60)), QColor(Qt::white), 12));
      send_key(*scene.canvas, Qt::Key_Escape);
      scene.settle();
      CHECK(!scene.canvas->free_transform_active());
    }
  }
}

void ui_move_rapid_commits_keep_latest_region_and_exact_pixels() {
  DeferredMoveScene scene;
  for (int i = 0; i < 5; ++i) {
    CHECK(scene.drag_right(QPoint(70 + i * 50, 70)) < kDeferredMoveRenderDelayMs / 2);
  }
  CHECK(scene.layer_x() == 290);
  CHECK(scene.canvas->move_commit_job_pending());
  scene.settle();
  const auto committed = render_widget_image(*scene.canvas);
  CHECK(images_equal_rgba(committed, scene.reference_image()));
}

}  // namespace

std::vector<patchy::test::TestCase> move_tool_processing_overlay_tests() {
  return {
      {"ui_move_cold_preview_is_async_and_uses_latest_delta", ui_move_cold_preview_is_async_and_uses_latest_delta},
      {"ui_move_rapid_commits_keep_latest_region_and_exact_pixels", ui_move_rapid_commits_keep_latest_region_and_exact_pixels},
      {"ui_move_short_drag_keeps_its_background_preview_for_the_next_drag",
       ui_move_short_drag_keeps_its_background_preview_for_the_next_drag},
      {"ui_free_transform_large_document_renders_in_the_background",
       ui_free_transform_large_document_renders_in_the_background},
      {"ui_free_transform_untouched_grab_keeps_the_composite", ui_free_transform_untouched_grab_keeps_the_composite},
      {"ui_free_transform_latched_drag_draws_layer_effects", ui_free_transform_latched_drag_draws_layer_effects},
      {"ui_move_preview_preserves_layer_order", ui_move_preview_preserves_layer_order},
      {"ui_move_tool_moves_selected_layers_together", ui_move_tool_moves_selected_layers_together},
      {"ui_move_auto_select_hover_outlines_with_multi_selection",
       ui_move_auto_select_hover_outlines_with_multi_selection},
      {"ui_move_auto_select_drag_replaces_multi_selection", ui_move_auto_select_drag_replaces_multi_selection},
      {"ui_move_auto_select_selected_member_drag_keeps_multi_selection",
       ui_move_auto_select_selected_member_drag_keeps_multi_selection},
      {"ui_move_auto_select_blank_drag_deselects_multi_selection",
       ui_move_auto_select_blank_drag_deselects_multi_selection},
      {"ui_move_tool_grabs_transparent_pixel_inside_layer_rect",
       ui_move_tool_grabs_transparent_pixel_inside_layer_rect},
      {"ui_move_tool_prefers_selected_layer_rect_over_topmost_rect",
       ui_move_tool_prefers_selected_layer_rect_over_topmost_rect},
      {"ui_move_ctrl_click_selects_only_the_clicked_layer", ui_move_ctrl_click_selects_only_the_clicked_layer},
      {"ui_move_alt_drag_duplicates_layer", ui_move_alt_drag_duplicates_layer},
      {"ui_move_auto_select_persists_across_windows", ui_move_auto_select_persists_across_windows},
      {"ui_move_transform_controls_persist_across_windows", ui_move_transform_controls_persist_across_windows},
      {"ui_move_transform_controls_survive_new_document", ui_move_transform_controls_survive_new_document},
      {"ui_move_auto_select_target_persists_across_windows", ui_move_auto_select_target_persists_across_windows},
      {"ui_move_auto_select_group_picks_outermost_group", ui_move_auto_select_group_picks_outermost_group},
      {"ui_move_auto_select_group_moves_selected_child_alone", ui_move_auto_select_group_moves_selected_child_alone},
      {"ui_move_auto_select_respects_clipping_sets", ui_move_auto_select_respects_clipping_sets},
      {"ui_move_rectangle_outlines_layers_before_release", ui_move_rectangle_outlines_layers_before_release},
      {"ui_move_ctrl_drag_selects_rectangle_without_moving", ui_move_ctrl_drag_selects_rectangle_without_moving},
      {"ui_move_ctrl_click_selects_layer_inside_collapsed_folder",
       ui_move_ctrl_click_selects_layer_inside_collapsed_folder},
      {"ui_shift_constrains_move_tool_drag_to_axis", ui_shift_constrains_move_tool_drag_to_axis},
      {"ui_move_modifier_clicks_defer_toggles_and_shift_drag_keeps_selection",
       ui_move_modifier_clicks_defer_toggles_and_shift_drag_keeps_selection},
      {"ui_move_plain_click_selects_only_hit_layer_and_reports_count",
       ui_move_plain_click_selects_only_hit_layer_and_reports_count},
      {"ui_move_plain_click_folder_child_collapses_but_drag_keeps_folder",
       ui_move_plain_click_folder_child_collapses_but_drag_keeps_folder},
      {"ui_move_rectangle_matches_overlap_and_latches_modifiers", ui_move_rectangle_matches_overlap_and_latches_modifiers},
      {"ui_move_rectangle_uses_content_bounds_and_inherited_eligibility",
       ui_move_rectangle_uses_content_bounds_and_inherited_eligibility},
      {"ui_move_rectangle_cancellation_preserves_pixels_selection_and_history",
       ui_move_rectangle_cancellation_preserves_pixels_selection_and_history},
      {"ui_move_rectangle_theme_and_ctrl_beside_passive_box", ui_move_rectangle_theme_and_ctrl_beside_passive_box},
      {"ui_move_pending_click_cancel_and_empty_document_are_safe", ui_move_pending_click_cancel_and_empty_document_are_safe},
      {"ui_move_escape_deselects_layers_without_gesture", ui_move_escape_deselects_layers_without_gesture},
      {"ui_move_empty_click_and_rectangle_deselect_layers", ui_move_empty_click_and_rectangle_deselect_layers},
      {"ui_layer_panel_blank_click_deselects_and_hides_transform_box",
       ui_layer_panel_blank_click_deselects_and_hides_transform_box},
      {"ui_move_deselect_layers_clears_panel_rows_and_active_layer",
       ui_move_deselect_layers_clears_panel_rows_and_active_layer},
      {"ui_select_all_layers_selects_every_row_but_the_background",
       ui_select_all_layers_selects_every_row_but_the_background},
      {"ui_move_deselected_only_layer_is_selected_on_demand",
       ui_move_deselected_only_layer_is_selected_on_demand},
      {"ui_move_rectangle_reveals_collapsed_and_filtered_layers", ui_move_rectangle_reveals_collapsed_and_filtered_layers},
      {"ui_move_tool_uses_opaque_bounds_for_transparent_layer",
       ui_move_tool_uses_opaque_bounds_for_transparent_layer},
      {"ui_move_preview_keeps_underlying_layers_steady_when_zoomed_out",
       ui_move_preview_keeps_underlying_layers_steady_when_zoomed_out},
      {"ui_move_tool_hover_outlines_opaque_bounds", ui_move_tool_hover_outlines_opaque_bounds},
      {"ui_move_layer_outline_reads_on_every_side_at_every_zoom",
       ui_move_layer_outline_reads_on_every_side_at_every_zoom},
      {"ui_move_ctrl_hover_outlines_layer_with_auto_select_off", ui_move_ctrl_hover_outlines_layer_with_auto_select_off},
      {"ui_move_tool_outlines_and_moves_off_canvas_layer", ui_move_tool_outlines_and_moves_off_canvas_layer},
      {"ui_move_tool_uses_text_rect_for_hit_and_hover",
       ui_move_tool_uses_text_rect_for_hit_and_hover},
      {"ui_move_transform_controls_do_not_block_auto_select_hover",
       ui_move_transform_controls_do_not_block_auto_select_hover},
      {"ui_move_transform_handles_drag_past_canvas_edge",
       ui_move_transform_handles_drag_past_canvas_edge},
      {"ui_move_tool_moves_selected_folder_tree", ui_move_tool_moves_selected_folder_tree},
      {"ui_move_tool_moves_selected_masked_folder_tree", ui_move_tool_moves_selected_masked_folder_tree},
      {"ui_move_preview_clears_transparent_trails_and_keeps_layer_styles",
       ui_move_preview_clears_transparent_trails_and_keeps_layer_styles},
      {"ui_move_preview_leaves_no_trail_when_zoomed_out", ui_move_preview_leaves_no_trail_when_zoomed_out},
      {"ui_move_preview_mid_drag_partial_repaint_matches_full_preview",
       ui_move_preview_mid_drag_partial_repaint_matches_full_preview},
      {"ui_dirty_region_move_preview_matches_force_refresh",
       ui_dirty_region_move_preview_matches_force_refresh},
      {"ui_processing_overlay_animates_for_slow_dirty_render",
       ui_processing_overlay_animates_for_slow_dirty_render},
      {"ui_processing_overlay_stays_top_aligned_without_dimming_canvas",
       ui_processing_overlay_stays_top_aligned_without_dimming_canvas},
      {"ui_brush_family_strokes_do_not_trigger_processing_overlay",
       ui_brush_family_strokes_do_not_trigger_processing_overlay},
      {"ui_processing_overlay_animates_for_slow_nudge_undo_snapshot",
       ui_processing_overlay_animates_for_slow_nudge_undo_snapshot},
      {"ui_processing_overlay_is_visible_before_slow_move_commit_callback",
       ui_processing_overlay_is_visible_before_slow_move_commit_callback},
      {"ui_processing_overlay_ticks_during_filter_apply",
       ui_processing_overlay_ticks_during_filter_apply},
      {"ui_processing_overlay_ticks_during_fill_tool_loop",
       ui_processing_overlay_ticks_during_fill_tool_loop},
      {"ui_layer_style_cache_invalidates_after_pixel_mutation",
       ui_layer_style_cache_invalidates_after_pixel_mutation},
      {"ui_move_expensive_styled_layer_uses_proxy_until_release",
       ui_move_expensive_styled_layer_uses_proxy_until_release},
      {"ui_move_styled_folder_drag_uses_proxy_preview", ui_move_styled_folder_drag_uses_proxy_preview},
      {"ui_move_overlapping_stack_drag_uses_proxy_preview",
       ui_move_overlapping_stack_drag_uses_proxy_preview},
      {"ui_move_styled_folder_live_preview_clears_shadow_trail",
       ui_move_styled_folder_live_preview_clears_shadow_trail},
      {"ui_move_slow_live_frame_latches_proxy", ui_move_slow_live_frame_latches_proxy},
      {"ui_move_proxy_snapshots_offcanvas_layer_content", ui_move_proxy_snapshots_offcanvas_layer_content},
      {"ui_move_outline_repaints_on_pasteboard", ui_move_outline_repaints_on_pasteboard},
      {"ui_move_nudge_repaints_transform_box_without_trails", ui_move_nudge_repaints_transform_box_without_trails},
      {"ui_move_scaled_preview_composites_at_display_resolution",
       ui_move_scaled_preview_composites_at_display_resolution},
      {"ui_move_scaled_preview_matches_settled_render_at_every_depth",
       ui_move_scaled_preview_matches_settled_render_at_every_depth},
      {"ui_move_scaled_proxy_after_commit_shows_moved_content",
       ui_move_scaled_proxy_after_commit_shows_moved_content},
      {"ui_move_drag_with_dirty_render_cache_skips_sync_composite",
       ui_move_drag_with_dirty_render_cache_skips_sync_composite},
      {"ui_move_repeat_drag_reuses_retained_caches", ui_move_repeat_drag_reuses_retained_caches},
      {"ui_move_commit_ignores_reentrant_input_during_processing_wait",
       ui_move_commit_ignores_reentrant_input_during_processing_wait},
      {"ui_move_release_defers_accurate_patches_behind_a_hold",
       ui_move_release_defers_accurate_patches_behind_a_hold},
      {"ui_move_deferred_commit_shows_processing_badge_after_delay",
       ui_move_deferred_commit_shows_processing_badge_after_delay},
      {"ui_move_deferred_commit_yields_to_undo", ui_move_deferred_commit_yields_to_undo},
      {"ui_arrow_nudge_defers_slow_patches_and_lands_frames_while_held",
       ui_arrow_nudge_defers_slow_patches_and_lands_frames_while_held},
      {"ui_background_refresh_lands_while_processing_badge_animates",
       ui_background_refresh_lands_while_processing_badge_animates},
      {"ui_move_deferred_commit_serves_exact_pixels_to_readers",
       ui_move_deferred_commit_serves_exact_pixels_to_readers},
      {"ui_move_second_drag_while_commit_pending_merges_jobs",
       ui_move_second_drag_while_commit_pending_merges_jobs},
      {"ui_move_pinball_poster_second_folder_drag_has_no_sync_composite_if_available",
       ui_move_pinball_poster_second_folder_drag_has_no_sync_composite_if_available},
      {"ui_move_live_slow_latch_persists_across_drags",
       ui_move_live_slow_latch_persists_across_drags},
      {"ui_parallel_region_patches_match_single_threaded", ui_parallel_region_patches_match_single_threaded},
      {"ui_layer_move_repaints_only_active_document_tab", ui_layer_move_repaints_only_active_document_tab},
      {"ui_arduboy_psd_render_path_if_available", ui_arduboy_psd_render_path_if_available},
      {"ui_duke_psd_text_edit_stays_responsive_if_available",
       ui_duke_psd_text_edit_stays_responsive_if_available},
      {"ui_duke_psd_seth_text_edit_preview_if_available",
       ui_duke_psd_seth_text_edit_preview_if_available},
      {"ui_audio_splitter_scaled_psd_text_edit_preview_stays_crisp_if_available",
       ui_audio_splitter_scaled_psd_text_edit_preview_stays_crisp_if_available},
      {"ui_text_reedit_preserves_rich_text_spacing",
       ui_text_reedit_preserves_rich_text_spacing},
  };
}
