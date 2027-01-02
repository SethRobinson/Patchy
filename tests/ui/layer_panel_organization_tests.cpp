#include <QClipboard>
#include <QDialog>
#include <QScrollBar>
#include <QStatusBar>

#include "ui/canvas_widget.hpp"
#include <QKeySequence>
#include "ui/ui_test_access.hpp"
#include "core/adjustment_layer.hpp"
#include "core/vector_shape.hpp"
#include "ui/modifier_names.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "core/pixel_depth.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/action_icons.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/layer_thumbnail_size.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/app_settings.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tool_cursors.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <QAbstractItemView>
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QImage>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLayoutItem>
#include <QLineEdit>
#include <QToolButton>
#include <QListWidget>
#include <QContextMenuEvent>
#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QPainter>
#include <QStackedWidget>
#include <QTest>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QStyle>
#include <QStyleOption>
#include <QScrollArea>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QHelpEvent>
#include <QWidget>
#include <algorithm>
#include <map>
#include <atomic>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

void ui_tab_switch_layers_follow_the_canvas_after_tab_reorder() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(tabs != nullptr);
  CHECK(layer_list != nullptr);

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  auto* first_canvas = tabs->currentWidget();
  CHECK(!top_level_widget_exists(QStringLiteral("patchyNewLayerDialog")));
  CHECK(layer_list->count() == 3);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 3")) != nullptr);

  accept_new_document_dialog(360, 240);
  require_action_by_text(window, QStringLiteral("New"))->trigger();
  QApplication::processEvents();
  auto* second_canvas = tabs->currentWidget();
  CHECK(layer_list->count() == 2);

  auto* tab_bar = tabs->findChild<QTabBar*>();
  CHECK(tab_bar != nullptr);
  tab_bar->moveTab(tabs->indexOf(first_canvas), tabs->count() - 1);
  QApplication::processEvents();

  tabs->setCurrentWidget(first_canvas);
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 3")) != nullptr);

  tabs->setCurrentWidget(second_canvas);
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);
  save_widget_artifact("ui_tab_session_layers", window);
}

// A switch back to a document with many layers builds the widgets of the rows in and near
// the view before the tab shows and the rest on the next event-loop turns, so the return does
// not wait for rows nobody sees (GitHub issue 853). Every row has its widget once the event
// loop has run, and a switch away while rows still wait leaves nothing behind.
void ui_tab_switch_builds_layer_rows_in_view_first() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(tabs != nullptr);
  CHECK(layer_list != nullptr);
  if (tabs == nullptr || layer_list == nullptr) {
    return;
  }
  for (int layer = 0; layer < 60; ++layer) {
    require_action(window, "layerNewAction")->trigger();
  }
  QApplication::processEvents();
  auto* layered_canvas = tabs->currentWidget();
  const auto row_count = layer_list->count();
  CHECK(row_count == 62);

  const auto rows_with_widgets = [layer_list] {
    int built = 0;
    for (int row = 0; row < layer_list->count(); ++row) {
      built += layer_list->itemWidget(layer_list->item(row)) != nullptr ? 1 : 0;
    }
    return built;
  };
  const auto rows_in_view_have_widgets = [layer_list] {
    const auto view = layer_list->viewport()->rect();
    int in_view = 0;
    for (int row = 0; row < layer_list->count(); ++row) {
      auto* item = layer_list->item(row);
      if (!layer_list->visualItemRect(item).intersects(view)) {
        continue;
      }
      ++in_view;
      if (layer_list->itemWidget(item) == nullptr) {
        return false;
      }
    }
    return in_view > 0;
  };
  CHECK(rows_with_widgets() == row_count);

  accept_new_document_dialog(360, 240);
  require_action(window, "fileNewAction")->trigger();
  QApplication::processEvents();
  auto* small_canvas = tabs->currentWidget();
  const auto small_rows = layer_list->count();
  CHECK(small_rows >= 1 && small_rows <= 2);

  // The switch itself: the rows in view are there, most of the others are not yet.
  tabs->setCurrentWidget(layered_canvas);
  CHECK(layer_list->count() == row_count);
  CHECK(rows_in_view_have_widgets());
  const auto built_at_switch = rows_with_widgets();
  CHECK(built_at_switch < row_count);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 62")) != nullptr);
  CHECK(process_events_until([&] { return rows_with_widgets() == row_count; }));
  save_widget_artifact("ui_tab_switch_layer_rows_built", window);

  // A switch away and back while rows wait: the new rebuild drops the old waiting rows.
  tabs->setCurrentWidget(small_canvas);
  tabs->setCurrentWidget(layered_canvas);
  tabs->setCurrentWidget(small_canvas);
  CHECK(layer_list->count() == small_rows);
  CHECK(rows_with_widgets() == small_rows);
  for (int turn = 0; turn < 10; ++turn) {
    QApplication::processEvents();
  }
  CHECK(layer_list->count() == small_rows);
  CHECK(rows_with_widgets() == small_rows);
  tabs->setCurrentWidget(layered_canvas);
  CHECK(process_events_until([&] { return rows_with_widgets() == row_count; }));
  CHECK(rows_in_view_have_widgets());
}

void ui_new_layer_defaults_and_multiselect_layers_work() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->selectionMode() == QAbstractItemView::ExtendedSelection);

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(!top_level_widget_exists(QStringLiteral("patchyNewLayerDialog")));
  CHECK(layer_list->count() == 3);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Layer 3"));
  save_widget_artifact("ui_new_layer_result", window);

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 4);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Layer 4"));

  layer_list->clearSelection();
  layer_list->item(0)->setSelected(true);
  layer_list->item(1)->setSelected(true);
  CHECK(layer_list->selectedItems().size() == 2);
  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Layer 3"));
  save_widget_artifact("ui_multiselect_merge_down", window);

  layer_list->clearSelection();
  layer_list->item(0)->setSelected(true);
  layer_list->item(1)->setSelected(true);
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 5);

  layer_list->clearSelection();
  layer_list->item(0)->setSelected(true);
  layer_list->item(1)->setSelected(true);
  require_action(window, "layerDeleteAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  save_widget_artifact("ui_multiselect_duplicate_delete", window);
}

void ui_ungroup_layers_releases_children_in_order_and_undoes() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  QStringList before;
  for (int row = 0; row < layer_list->count(); ++row) {
    before << layer_list->item(row)->text();
  }
  CHECK(before.size() >= 3);

  layer_list->clearSelection();
  layer_list->item(0)->setSelected(true);
  layer_list->item(1)->setSelected(true);
  require_action(window, "layerNewFolderAction")->trigger();
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto folder_id = document.active_layer_id();
  CHECK(folder_id.has_value());
  CHECK(std::as_const(document).find_layer(*folder_id)->kind() == patchy::LayerKind::Group);
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  auto* ungroup = require_hotkey_action(window, QStringLiteral("layer.ungroup"));
  CHECK(ungroup != nullptr);
  CHECK(ungroup->shortcut() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G));
  CHECK(require_hotkey_action(window, QStringLiteral("layer.new_folder"))->shortcut() ==
        QKeySequence(Qt::CTRL | Qt::Key_G));
  ungroup->trigger();
  QApplication::processEvents();
  QStringList after;
  for (int row = 0; row < layer_list->count(); ++row) {
    after << layer_list->item(row)->text();
  }
  CHECK(after == before);
  CHECK(std::as_const(document).find_layer(*folder_id) == nullptr);
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  CHECK(QString::fromStdString(std::as_const(document).find_layer(*active)->name()) == before.front());
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Ungrouped 1 folder")));

  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(std::as_const(document).find_layer(*folder_id) != nullptr);

  // A folder's layer style is dropped like its opacity, blend mode and masks, and the
  // status line says so.
  if (auto* folder = document.find_layer(*folder_id); folder != nullptr) {
    patchy::LayerColorOverlay overlay;
    overlay.enabled = true;
    folder->layer_style().color_overlays.push_back(overlay);
    CHECK(!std::as_const(*folder).layer_style().empty());
    CHECK(folder->opacity() >= 1.0F && folder->blend_mode() == patchy::BlendMode::PassThrough);
    layer_list->clearSelection();
    document.set_active_layer(*folder_id);
    ungroup->trigger();
    QApplication::processEvents();
    CHECK(std::as_const(document).find_layer(*folder_id) == nullptr);
    CHECK(window.statusBar()->currentMessage() ==
          QStringLiteral("Ungrouped the folder; its opacity, blend mode, mask, or style was discarded"));
    patchy::ui::MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    CHECK(std::as_const(document).find_layer(*folder_id) != nullptr);
  }

  // Nothing grouped: a plain layer refuses.
  layer_list->clearSelection();
  document.set_active_layer(*active);
  require_action(window, "layerUngroupAction")->trigger();
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Select a folder to ungroup")));
}

void ui_merge_down_repeatedly_collapses_to_one_layer() {
  patchy::Document document(48, 36, patchy::PixelFormat::rgba8());
  auto bottom_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(bottom_pixels, QRect(4, 4, 12, 12), QColor(40, 90, 220, 255));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Bottom", std::move(bottom_pixels)));

  auto middle_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(middle_pixels, QRect(16, 8, 12, 12), QColor(40, 180, 80, 192));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Middle", std::move(middle_pixels)));

  auto top_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(top_pixels, QRect(28, 12, 12, 12), QColor(230, 50, 50, 160));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Top", std::move(top_pixels)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Merge Down Repeated"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->count() == 3);

  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Middle"));

  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 1);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Bottom"));
}

void ui_merge_down_preserves_transparent_pixels() {
  patchy::Document document(32, 24, patchy::PixelFormat::rgba8());
  auto lower_pixels = solid_pixels(32, 24, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(lower_pixels, QRect(6, 6, 8, 8), QColor(40, 90, 220, 128));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Lower", std::move(lower_pixels)));

  auto upper_pixels = solid_pixels(32, 24, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(upper_pixels, QRect(12, 8, 8, 8), QColor(230, 40, 40, 128));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Upper", std::move(upper_pixels)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Merge Down Alpha"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 1);

  QApplication::clipboard()->clear();
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(!copied.isNull());
  CHECK(copied.pixelColor(0, 0).alpha() == 0);
  CHECK(copied.pixelColor(8, 8).alpha() > 0);
  CHECK(copied.pixelColor(14, 10).alpha() > 0);
}

void ui_merge_down_rasterizes_text_target() {
  patchy::Document document(160, 96, patchy::PixelFormat::rgba8());
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Lower", patchy::LayerKind::Text);
  text_layer.set_bounds(patchy::Rect{18, 22, 120, 42});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Lower";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "30";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#2040ff";
  document.add_layer(std::move(text_layer));

  auto paint_pixels = solid_pixels(160, 96, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(paint_pixels, QRect(52, 44, 40, 18), QColor(230, 40, 40, 160));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Paint", std::move(paint_pixels)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Merge Down Text"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->count() == 1);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Text: Lower"));

  auto* row = layer_list->itemWidget(layer_list->item(0));
  CHECK(row != nullptr);
  auto* thumbnail = row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  CHECK(thumbnail != nullptr);
  CHECK(thumbnail->toolTip() == QStringLiteral("Layer thumbnail"));

  auto* layer_info = window.findChild<QLabel*>(QStringLiteral("activeLayerInfoLabel"));
  auto* text_info = window.findChild<QLabel*>(QStringLiteral("activeLayerTextLabel"));
  CHECK(layer_info != nullptr);
  CHECK(text_info != nullptr);
  CHECK(layer_info->text().contains(QStringLiteral("Pixel Layer")));
  CHECK(text_info->isHidden() || text_info->text().isEmpty());
}

void ui_merge_down_flattens_single_folder_in_place() {
  patchy::Document document(48, 36, patchy::PixelFormat::rgba8());

  auto base_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(base_pixels, QRect(2, 2, 10, 10), QColor(210, 40, 40, 255));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Base", std::move(base_pixels)));

  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  auto child_one = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(child_one, QRect(20, 4, 10, 10), QColor(40, 200, 40, 255));
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Folder Paint A", std::move(child_one)));
  auto child_two = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(child_two, QRect(34, 20, 10, 10), QColor(40, 40, 200, 255));
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Folder Paint B", std::move(child_two)));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Flatten Folder"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(folder_item);
  folder_item->setSelected(true);
  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();

  // A single folder flattens in place (Photoshop "Merge Group"); the layer below is untouched.
  CHECK(layer_list->count() == 2);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Folder")) != nullptr);          // kept, now a pixel layer
  CHECK(find_layer_item(*layer_list, QStringLiteral("Folder Paint A")) == nullptr);  // children flattened away
  CHECK(find_layer_item(*layer_list, QStringLiteral("Base")) != nullptr);

  QApplication::clipboard()->clear();
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  // Copy yields the active layer -- the flattened folder -- which now holds both former children.
  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(!copied.isNull());
  CHECK(copied.pixelColor(24, 8).alpha() > 0);   // folder child A
  CHECK(copied.pixelColor(38, 24).alpha() > 0);  // folder child B
}

void ui_merge_down_discards_hidden_layers() {
  patchy::Document document(48, 36, patchy::PixelFormat::rgba8());

  auto bottom_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(bottom_pixels, QRect(2, 2, 10, 10), QColor(210, 40, 40, 255));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Bottom", std::move(bottom_pixels)));

  auto middle_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(middle_pixels, QRect(20, 4, 10, 10), QColor(40, 200, 40, 255));
  patchy::Layer middle(document.allocate_layer_id(), "Middle", std::move(middle_pixels));
  middle.set_visible(false);
  document.add_layer(std::move(middle));

  auto top_pixels = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(top_pixels, QRect(34, 20, 10, 10), QColor(40, 40, 200, 255));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Top", std::move(top_pixels)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Merge Hidden"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->count() == 3);

  layer_list->clearSelection();
  for (int i = 0; i < layer_list->count(); ++i) {
    layer_list->item(i)->setSelected(true);
  }
  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();

  // The hidden middle layer is erased (not blocking the merge); the visible layers flatten into one.
  CHECK(layer_list->count() == 1);

  QApplication::clipboard()->clear();
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(!copied.isNull());
  CHECK(copied.pixelColor(6, 6).alpha() > 0);    // bottom rect kept
  CHECK(copied.pixelColor(38, 24).alpha() > 0);  // top rect kept
  CHECK(copied.pixelColor(24, 8).alpha() == 0);  // hidden middle rect erased
}

void ui_merge_down_flattens_entire_psd_to_single_layer() {
  const auto path = patchy::test::local_psd_fixture_path("ipad_main_v04.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("iPad Flatten All"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->count() > 1);

  // Select everything in the panel (folders and their contents) and merge -- this is the reported
  // scenario, including hidden layers that previously aborted the operation.
  layer_list->selectAll();
  QApplication::processEvents();
  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();

  // It all collapses to a single flat pixel layer with no folders left.
  auto& merged = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(merged.layers().size() == 1);
  CHECK(merged.layers().front().kind() == patchy::LayerKind::Pixel);
  CHECK(merged.layers().front().children().empty());
  CHECK(layer_list->count() == 1);
}

void ui_merge_down_merges_multiple_folders() {
  patchy::Document document(48, 36, patchy::PixelFormat::rgba8());

  patchy::Layer folder_a(document.allocate_layer_id(), "Folder A", patchy::LayerKind::Group);
  auto child_a = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(child_a, QRect(2, 2, 10, 10), QColor(210, 40, 40, 255));
  folder_a.add_child(patchy::Layer(document.allocate_layer_id(), "Child A", std::move(child_a)));
  document.add_layer(std::move(folder_a));

  patchy::Layer folder_b(document.allocate_layer_id(), "Folder B", patchy::LayerKind::Group);
  auto child_b = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(child_b, QRect(30, 20, 10, 10), QColor(40, 40, 210, 255));
  folder_b.add_child(patchy::Layer(document.allocate_layer_id(), "Child B", std::move(child_b)));
  document.add_layer(std::move(folder_b));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Merge Folders"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  auto* folder_a_item = require_layer_item(*layer_list, QStringLiteral("Folder A"));
  auto* folder_b_item = require_layer_item(*layer_list, QStringLiteral("Folder B"));
  layer_list->clearSelection();
  folder_a_item->setSelected(true);
  folder_b_item->setSelected(true);
  CHECK(layer_list->selectedItems().size() == 2);
  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();

  // Both folders collapse together into one pixel layer.
  CHECK(layer_list->count() == 1);

  QApplication::clipboard()->clear();
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(!copied.isNull());
  CHECK(copied.pixelColor(6, 6).alpha() > 0);     // Folder A child
  CHECK(copied.pixelColor(34, 24).alpha() > 0);   // Folder B child
  CHECK(copied.pixelColor(20, 33).alpha() == 0);  // untouched
}

void ui_merge_down_merges_layers_across_folders() {
  patchy::Document document(48, 36, patchy::PixelFormat::rgba8());

  patchy::Layer folder_a(document.allocate_layer_id(), "Folder A", patchy::LayerKind::Group);
  auto child_a = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(child_a, QRect(2, 2, 10, 10), QColor(210, 40, 40, 255));
  folder_a.add_child(patchy::Layer(document.allocate_layer_id(), "Child A", std::move(child_a)));
  document.add_layer(std::move(folder_a));

  patchy::Layer folder_b(document.allocate_layer_id(), "Folder B", patchy::LayerKind::Group);
  auto child_b = solid_pixels(48, 36, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(child_b, QRect(30, 20, 10, 10), QColor(40, 40, 210, 255));
  folder_b.add_child(patchy::Layer(document.allocate_layer_id(), "Child B", std::move(child_b)));
  document.add_layer(std::move(folder_b));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Merge Across Folders"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->count() == 4);

  auto* child_a_item = require_layer_item(*layer_list, QStringLiteral("Child A"));
  auto* child_b_item = require_layer_item(*layer_list, QStringLiteral("Child B"));
  layer_list->clearSelection();
  child_a_item->setSelected(true);
  child_b_item->setSelected(true);
  require_action(window, "layerMergeDownAction")->trigger();
  QApplication::processEvents();

  // Child B (in Folder B) merges into Child A (the lower of the two); Folder B is left empty.
  CHECK(find_layer_item(*layer_list, QStringLiteral("Child B")) == nullptr);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Child A")) != nullptr);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Folder B")) != nullptr);
  CHECK(layer_list->count() == 3);

  QApplication::clipboard()->clear();
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  const auto copied = QApplication::clipboard()->image().convertToFormat(QImage::Format_RGBA8888);
  CHECK(!copied.isNull());
  CHECK(copied.pixelColor(6, 6).alpha() > 0);    // Child A rect
  CHECK(copied.pixelColor(34, 24).alpha() > 0);  // Child B rect, now part of Child A
}

void ui_new_layer_button_inserts_above_selected_layer() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* new_button = window.findChild<QPushButton*>(QStringLiteral("layerNewButton"));
  CHECK(layer_list != nullptr);
  CHECK(new_button != nullptr);

  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->setCurrentItem(background_item, QItemSelectionModel::ClearAndSelect);
  new_button->click();
  QApplication::processEvents();

  CHECK(layer_list->count() == 3);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Paint Layer"));
  CHECK(layer_list->item(1)->text() == QStringLiteral("Layer 3"));
  CHECK(layer_list->item(2)->text() == QStringLiteral("Background"));

  auto* paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->setCurrentItem(background_item, QItemSelectionModel::ClearAndSelect);
  paint_item->setSelected(true);
  CHECK(layer_list->selectedItems().size() == 2);
  new_button->click();
  QApplication::processEvents();

  CHECK(layer_list->count() == 4);
  CHECK(layer_list->item(0)->text() == QStringLiteral("Layer 4"));
  CHECK(layer_list->item(1)->text() == QStringLiteral("Paint Layer"));
  CHECK(layer_list->item(2)->text() == QStringLiteral("Layer 3"));
  CHECK(layer_list->item(3)->text() == QStringLiteral("Background"));
}

void ui_document_default_layer_selection_skips_folder() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer folder(document.allocate_layer_id(), "All Layers", patchy::LayerKind::Group);
  const auto folder_id = folder.id();
  patchy::Layer child(document.allocate_layer_id(), "Paint",
                      solid_pixels(24, 24, patchy::PixelFormat::rgba8(), QColor(40, 120, 220)));
  const auto child_id = child.id();
  folder.add_child(std::move(child));
  document.add_layer(std::move(folder));
  CHECK(document.active_layer_id().value() == folder_id);
  const auto default_layer_id = patchy::default_non_group_layer_id(document.layers());
  CHECK(default_layer_id.has_value());
  CHECK(*default_layer_id == child_id);
  document.set_active_layer(*default_layer_id);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Opened With Default Selection"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* active_layer_info = window.findChild<QLabel*>(QStringLiteral("activeLayerInfoLabel"));
  CHECK(layer_list != nullptr);
  CHECK(active_layer_info != nullptr);
  CHECK(layer_list->count() == 3);
  auto* child_item = require_layer_item(*layer_list, QStringLiteral("Paint"));
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("All Layers"));
  CHECK(layer_list->currentItem() == child_item);
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(child_item->isSelected());
  CHECK(!folder_item->isSelected());
  CHECK(static_cast<patchy::LayerId>(child_item->data(patchy::ui::kLayerIdRole).toULongLong()) == child_id);
  CHECK(active_layer_info->text().contains(QStringLiteral("Paint")));
  CHECK(!active_layer_info->text().contains(QStringLiteral("All Layers")));
}

void ui_document_with_only_folders_opens_with_no_layer_selected() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  patchy::Layer folder(document.allocate_layer_id(), "All Layers", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Nested Folder", patchy::LayerKind::Group));
  document.add_layer(std::move(folder));
  CHECK(!patchy::default_non_group_layer_id(document.layers()).has_value());
  document.clear_active_layer();

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Opened Without Selection"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* active_layer_info = window.findChild<QLabel*>(QStringLiteral("activeLayerInfoLabel"));
  CHECK(layer_list != nullptr);
  CHECK(active_layer_info != nullptr);
  CHECK(layer_list->count() == 2);
  CHECK(layer_list->currentItem() == nullptr);
  CHECK(layer_list->selectedItems().empty());
  CHECK(active_layer_info->text().contains(QStringLiteral("No active layer")));
}

void ui_duplicate_layer_copies_text_and_folder_trees() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Title", patchy::LayerKind::Text);
  text_layer.metadata()[patchy::kLayerMetadataText] = "Title";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  document.add_layer(std::move(text_layer));

  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Nested Paint",
                                    solid_pixels(16, 16, patchy::PixelFormat::rgba8(), QColor(20, 100, 220))));
  patchy::Layer nested_folder(document.allocate_layer_id(), "Nested Folder", patchy::LayerKind::Group);
  nested_folder.add_child(patchy::Layer(document.allocate_layer_id(), "Deep Paint",
                                           solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 80, 30))));
  folder.add_child(std::move(nested_folder));
  document.add_layer(std::move(folder));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Duplicate Trees"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  auto* text_item = require_layer_item(*layer_list, QStringLiteral("Text: Title"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();
  CHECK(require_layer_item(*layer_list, QStringLiteral("Text: Title copy")) != nullptr);

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(folder_item);
  folder_item->setSelected(true);
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();

  auto* folder_copy = require_layer_item(*layer_list, QStringLiteral("Folder copy"));
  const auto copy_row = layer_list->row(folder_copy);
  CHECK(copy_row == 0);
  CHECK(folder_copy->data(Qt::UserRole + 2).toBool());
  CHECK(layer_list->item(copy_row + 1)->text() == QStringLiteral("Nested Folder"));
  CHECK(layer_list->item(copy_row + 1)->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(layer_list->item(copy_row + 2)->text() == QStringLiteral("Deep Paint"));
  CHECK(layer_list->item(copy_row + 2)->data(Qt::UserRole + 1).toInt() == 2);
  CHECK(layer_list->item(copy_row + 3)->text() == QStringLiteral("Nested Paint"));
  CHECK(layer_list->item(copy_row + 3)->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(layer_list->count() == 11);
  save_widget_artifact("ui_duplicate_text_folder_tree", window);
}

// GitHub issue 38: Duplicate Layer stacks the copies as one block directly above
// the topmost selected layer, inside its parent and in source order, and the
// copies become the selection. The old behavior appended them to the top.
// After a delete the layer below becomes active, in the same group (GitHub issue 249): the
// one above when the deleted layer was the bottom one, the group when nothing is left in it,
// the layer below the lowest one for a multi-selection. Layer > Delete Layer, the panel's
// delete button and the Delete key share the path; undo brings the deleted layer back active.
void ui_delete_layer_activates_the_layer_below() {
  const auto format = patchy::PixelFormat::rgba8();
  patchy::Document document(64, 48, format);
  document.add_pixel_layer("Bottom", solid_pixels(64, 48, format, QColor(Qt::white)));
  document.add_pixel_layer("Middle", solid_pixels(64, 48, format, QColor(Qt::red)));
  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Inner Low", solid_pixels(8, 8, format, QColor(Qt::blue))));
  // A text layer: the Delete key removes text, smart object and shape layers (it clears pixel layers).
  patchy::Layer inner_mid(document.allocate_layer_id(), "Inner Mid", patchy::LayerKind::Text);
  inner_mid.set_bounds(patchy::Rect{4, 4, 30, 16});
  inner_mid.metadata()[patchy::kLayerMetadataText] = "Mid";
  inner_mid.metadata()[patchy::kLayerMetadataTextSize] = "12";
  inner_mid.metadata()[patchy::kLayerMetadataTextColor] = "#2040ff";
  folder.add_child(std::move(inner_mid));
  folder.add_child(
      patchy::Layer(document.allocate_layer_id(), "Inner High", solid_pixels(8, 8, format, QColor(Qt::green))));
  document.add_layer(std::move(folder));
  patchy::Layer solo(document.allocate_layer_id(), "Solo", patchy::LayerKind::Group);
  solo.add_child(patchy::Layer(document.allocate_layer_id(), "Only", solid_pixels(8, 8, format, QColor(Qt::magenta))));
  document.add_layer(std::move(solo));
  document.add_pixel_layer("Top", solid_pixels(64, 48, format, QColor(Qt::black)));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Delete Selection"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* delete_button = window.findChild<QPushButton*>(QStringLiteral("layerDeleteButton"));
  CHECK(layer_list != nullptr && delete_button != nullptr);
  if (layer_list == nullptr || delete_button == nullptr) {
    return;
  }
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  const auto rows = [layer_list] {
    QStringList out;
    for (int row = 0; row < layer_list->count(); ++row) {
      out << layer_list->item(row)->text();
    }
    return out;
  };
  const auto selected_rows = [layer_list] {
    QStringList out;
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->isSelected()) {
        out << layer_list->item(row)->text();
      }
    }
    return out;
  };
  const auto active_name = [&doc] {
    const auto id = doc.active_layer_id();
    const auto* layer = id.has_value() ? std::as_const(doc).find_layer(*id) : nullptr;
    return layer != nullptr ? QString::fromStdString(layer->name()) : QString();
  };
  const auto select = [layer_list](std::initializer_list<const char*> names) {
    layer_list->clearSelection();
    for (const auto* name : names) {
      auto* item = require_layer_item(*layer_list, QLatin1String(name));
      layer_list->setCurrentItem(item);
      item->setSelected(true);
    }
    QApplication::processEvents();
  };
  const auto undo = [&window] {
    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
  };
  const QStringList all = {QStringLiteral("Top"),        QStringLiteral("Solo"),       QStringLiteral("Only"),
                           QStringLiteral("Folder"),     QStringLiteral("Inner High"), QStringLiteral("Inner Mid"),
                           QStringLiteral("Inner Low"),  QStringLiteral("Middle"),     QStringLiteral("Bottom")};
  CHECK(rows() == all);

  // A middle layer, through Layer > Delete Layer: the one below takes over.
  select({"Middle"});
  save_widget_artifact("issue_249_before_delete", *layer_list);
  require_action(window, "layerDeleteAction")->trigger();
  QApplication::processEvents();
  save_widget_artifact("issue_249_after_delete", *layer_list);
  CHECK(!rows().contains(QStringLiteral("Middle")));
  CHECK(active_name() == QStringLiteral("Bottom"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Bottom")}));
  undo();
  CHECK(rows() == all);
  CHECK(active_name() == QStringLiteral("Middle"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Middle")}));

  // The bottom layer, through the panel's delete button: the one above takes over.
  select({"Bottom"});
  delete_button->click();
  QApplication::processEvents();
  CHECK(active_name() == QStringLiteral("Middle"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Middle")}));
  undo();
  CHECK(rows() == all);

  // Inside a group, through the Delete key (Clear with no pixel selection, which removes a
  // text layer): the layer below in the same group.
  select({"Inner Mid"});
  require_action(window, "layerClearAction")->trigger();
  QApplication::processEvents();
  CHECK(active_name() == QStringLiteral("Inner Low"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Inner Low")}));
  undo();
  CHECK(rows() == all);

  // The bottom layer of a group: the one above it in the group, not the layer below the group.
  select({"Inner Low"});
  require_action(window, "layerDeleteAction")->trigger();
  QApplication::processEvents();
  CHECK(active_name() == QStringLiteral("Inner Mid"));
  undo();

  // The only layer in a group: the group itself.
  select({"Only"});
  require_action(window, "layerDeleteAction")->trigger();
  QApplication::processEvents();
  CHECK(active_name() == QStringLiteral("Solo"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Solo")}));
  undo();
  CHECK(rows() == all);

  // Several layers: the layer below the lowest one deleted.
  select({"Top", "Inner High"});
  require_action(window, "layerDeleteAction")->trigger();
  QApplication::processEvents();
  CHECK(!rows().contains(QStringLiteral("Top")));
  CHECK(!rows().contains(QStringLiteral("Inner High")));
  CHECK(active_name() == QStringLiteral("Inner Mid"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Inner Mid")}));
  undo();
  CHECK(rows() == all);
  CHECK(active_name() == QStringLiteral("Inner High"));
}

void ui_duplicate_layer_inserts_copies_above_source() {
  const auto format = patchy::PixelFormat::rgba8();
  patchy::Document document(64, 48, format);
  document.add_pixel_layer("Background", solid_pixels(64, 48, format, QColor(Qt::white)));
  document.add_pixel_layer("Middle", solid_pixels(64, 48, format, QColor(Qt::red)));
  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Inner Low", solid_pixels(8, 8, format, QColor(Qt::blue))));
  folder.add_child(
      patchy::Layer(document.allocate_layer_id(), "Inner High", solid_pixels(8, 8, format, QColor(Qt::green))));
  document.add_layer(std::move(folder));
  document.add_pixel_layer("Top", solid_pixels(64, 48, format, QColor(Qt::black)));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Duplicate Placement"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  const auto rows = [layer_list] {
    QStringList out;
    for (int row = 0; row < layer_list->count(); ++row) {
      out << layer_list->item(row)->text();
    }
    return out;
  };
  const auto selected_rows = [layer_list] {
    QStringList out;
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->isSelected()) {
        out << layer_list->item(row)->text();
      }
    }
    return out;
  };
  const auto active_name = [&doc] {
    const auto id = doc.active_layer_id();
    const auto* layer = id.has_value() ? std::as_const(doc).find_layer(*id) : nullptr;
    return layer != nullptr ? QString::fromStdString(layer->name()) : QString();
  };
  const auto select_only = [layer_list](QListWidgetItem* item) {
    layer_list->clearSelection();
    layer_list->setCurrentItem(item);
    item->setSelected(true);
  };

  CHECK((rows() == QStringList{QStringLiteral("Top"), QStringLiteral("Folder"), QStringLiteral("Inner High"),
                              QStringLiteral("Inner Low"), QStringLiteral("Middle"), QStringLiteral("Background")}));

  // A single layer in the middle of the stack: the copy sits directly above it.
  select_only(require_layer_item(*layer_list, QStringLiteral("Middle")));
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();
  CHECK((rows() == QStringList{QStringLiteral("Top"), QStringLiteral("Folder"), QStringLiteral("Inner High"),
                              QStringLiteral("Inner Low"), QStringLiteral("Middle copy"), QStringLiteral("Middle"),
                              QStringLiteral("Background")}));
  CHECK(active_name() == QStringLiteral("Middle copy"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Middle copy")}));

  // A child of a folder: the copy stays inside the folder, above its source.
  select_only(require_layer_item(*layer_list, QStringLiteral("Inner Low")));
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();
  CHECK((rows() == QStringList{QStringLiteral("Top"), QStringLiteral("Folder"), QStringLiteral("Inner High"),
                              QStringLiteral("Inner Low copy"), QStringLiteral("Inner Low"),
                              QStringLiteral("Middle copy"), QStringLiteral("Middle"), QStringLiteral("Background")}));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Inner Low copy"))->data(patchy::ui::kLayerDepthRole).toInt() ==
        1);
  CHECK(active_name() == QStringLiteral("Inner Low copy"));

  // A non-contiguous multi-selection: one block above the topmost selected
  // layer, in source order, and the copies are the new selection.
  const auto before_multi = rows();
  layer_list->clearSelection();
  require_layer_item(*layer_list, QStringLiteral("Top"))->setSelected(true);
  require_layer_item(*layer_list, QStringLiteral("Background"))->setSelected(true);
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();
  CHECK((rows() == QStringList{QStringLiteral("Top copy"), QStringLiteral("Background copy"), QStringLiteral("Top"),
                              QStringLiteral("Folder"), QStringLiteral("Inner High"), QStringLiteral("Inner Low copy"),
                              QStringLiteral("Inner Low"), QStringLiteral("Middle copy"), QStringLiteral("Middle"),
                              QStringLiteral("Background")}));
  CHECK(active_name() == QStringLiteral("Top copy"));
  CHECK((selected_rows() == QStringList{QStringLiteral("Top copy"), QStringLiteral("Background copy")}));

  // One undo entry removes the whole block.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(rows() == before_multi);
  save_widget_artifact("ui_duplicate_layer_inserts_copies_above_source", window);
}

// GitHub issue 402: Duplicate Layer adds the copy's row without rebuilding the others,
// the panel then matches a full rebuild, and the canvas repaints only where the copy
// renders. A copy under a clipped layer still takes the full rebuild.
void ui_duplicate_layer_adds_rows_without_rebuilding_the_panel() {
  const auto format = patchy::PixelFormat::rgba8();
  patchy::Document document(96, 64, format);
  document.add_pixel_layer("Background", solid_pixels(96, 64, format, QColor(Qt::white)));
  patchy::Layer sprite(document.allocate_layer_id(), "Sprite", solid_pixels(12, 10, format, QColor(255, 0, 0, 128)));
  sprite.set_bounds(patchy::Rect{20, 14, 12, 10});
  document.add_layer(std::move(sprite));
  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Inner", solid_pixels(8, 8, format, QColor(Qt::blue))));
  document.add_layer(std::move(folder));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Base", solid_pixels(40, 30, format, QColor(0, 128, 0, 200))));
  patchy::Layer clipped(document.allocate_layer_id(), "Clipped", solid_pixels(96, 64, format, QColor(Qt::yellow)));
  clipped.set_clipped(true);
  document.add_layer(std::move(clipped));

  auto&& [window, initial_canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Duplicate Rows"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(canvas != nullptr);
  if (layer_list == nullptr || canvas == nullptr) {
    return;
  }

  struct RowState {
    QString text;
    int depth{0};
    QString tooltip;
    bool bold{false};
    int check{0};
    int height{0};
    bool selected{false};
    bool current{false};
    bool operator==(const RowState&) const = default;
  };
  const auto row_states = [layer_list] {
    std::vector<RowState> out;
    for (int row = 0; row < layer_list->count(); ++row) {
      const auto* item = layer_list->item(row);
      out.push_back(RowState{item->text(), item->data(patchy::ui::kLayerDepthRole).toInt(), item->toolTip(),
                             item->font().bold(), static_cast<int>(item->checkState()), item->sizeHint().height(),
                             item->isSelected(), item == layer_list->currentItem()});
    }
    return out;
  };
  const auto row_names = [layer_list] {
    QStringList out;
    for (int row = 0; row < layer_list->count(); ++row) {
      out << layer_list->item(row)->text();
    }
    return out;
  };
  const auto row_widgets = [layer_list] {
    std::map<QString, QPointer<QWidget>> out;
    for (int row = 0; row < layer_list->count(); ++row) {
      out[layer_list->item(row)->text()] = layer_list->itemWidget(layer_list->item(row));
    }
    return out;
  };
  const auto settle = [canvas] {
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    canvas->repaint();
    QApplication::processEvents();
  };
  const auto duplicate = [&](const QString& name) {
    auto* item = require_layer_item(*layer_list, name);
    layer_list->clearSelection();
    layer_list->setCurrentItem(item);
    item->setSelected(true);
    settle();
    require_action(window, "layerDuplicateAction")->trigger();
    settle();
  };
  const auto canvas_matches_full_render = [&] {
    const auto patched = canvas->grab().toImage();
    canvas->force_refresh();
    settle();
    return patched == canvas->grab().toImage();
  };
  const auto matches_rebuild = [&] {
    const auto incremental = row_states();
    patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
    settle();
    return incremental == row_states();
  };
  const auto kept_rows = [&](const std::map<QString, QPointer<QWidget>>& before) {
    const auto after = row_widgets();
    return std::all_of(before.begin(), before.end(), [&after](const auto& entry) {
      const auto found = after.find(entry.first);
      return entry.second != nullptr && found != after.end() && found->second == entry.second;
    });
  };
  settle();

  // Placing the copy reads the tree: no other layer's revision may move, or every
  // revision-keyed thumbnail and canvas cache is rebuilt on each duplicate.
  const auto revisions = [&window] {
    std::map<patchy::LayerId, std::uint64_t> out;
    const auto collect = [&out](const auto& self, const std::vector<patchy::Layer>& layers) -> void {
      for (const auto& layer : layers) {
        out[layer.id()] = layer.render_revision();
        self(self, layer.children());
      }
    };
    collect(collect, std::as_const(patchy::ui::MainWindowTestAccess::document(window)).layers());
    return out;
  };

  // A loose layer: one new row, every other row widget kept, and a partial canvas patch.
  auto before = row_widgets();
  const auto revisions_before = revisions();
  auto diagnostics = canvas->render_cache_diagnostics();
  duplicate(QStringLiteral("Sprite"));
  const auto revisions_after = revisions();
  CHECK(std::all_of(revisions_before.begin(), revisions_before.end(), [&revisions_after](const auto& entry) {
    const auto found = revisions_after.find(entry.first);
    return found != revisions_after.end() && found->second == entry.second;
  }));
  CHECK((row_names() == QStringList{QStringLiteral("Clipped"), QStringLiteral("Base"), QStringLiteral("Folder"),
                                   QStringLiteral("Inner"), QStringLiteral("Sprite copy"), QStringLiteral("Sprite"),
                                   QStringLiteral("Background")}));
  CHECK(kept_rows(before));
  CHECK(canvas->render_cache_diagnostics().full_refreshes == diagnostics.full_refreshes);
  CHECK(canvas->render_cache_diagnostics().dirty_region_batches > diagnostics.dirty_region_batches);
  CHECK(canvas_matches_full_render());
  CHECK(layer_list->currentItem() != nullptr && layer_list->currentItem()->text() == QStringLiteral("Sprite copy"));
  const auto framed_targets = [layer_list](const QString& name) {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, name));
    const auto children = row != nullptr ? row->findChildren<QWidget*>() : QList<QWidget*>{};
    return std::count_if(children.begin(), children.end(),
                         [](const QWidget* child) { return child->property("layerTargetActive").toBool(); });
  };
  CHECK(framed_targets(QStringLiteral("Sprite")) == 0);
  CHECK(framed_targets(QStringLiteral("Sprite copy")) > 0);
  CHECK(matches_rebuild());

  // Inside a folder: the copy keeps the depth and the folder's tooltip counts it.
  before = row_widgets();
  duplicate(QStringLiteral("Inner"));
  CHECK(kept_rows(before));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Inner copy"))->data(patchy::ui::kLayerDepthRole).toInt() == 1);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Folder"))->toolTip().contains(QStringLiteral("2 layers")));
  CHECK(canvas_matches_full_render());
  CHECK(matches_rebuild());

  // A clipped layer above the source: the clipping run reattaches, so the panel rebuilds.
  before = row_widgets();
  duplicate(QStringLiteral("Base"));
  CHECK(!kept_rows(before));
  CHECK((row_names().mid(0, 3) ==
         QStringList{QStringLiteral("Clipped"), QStringLiteral("Base copy"), QStringLiteral("Base")}));
  CHECK(canvas_matches_full_render());
  CHECK(matches_rebuild());

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  settle();
  CHECK(!row_names().contains(QStringLiteral("Base copy")));
  CHECK(canvas_matches_full_render());
}

void ui_copy_paste_layer_panel_copies_layers_and_folder_trees() {
  patchy::Document document(120, 90, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Title", patchy::LayerKind::Text);
  text_layer.metadata()[patchy::kLayerMetadataText] = "Title";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  document.add_layer(std::move(text_layer));

  patchy::Layer folder(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Nested Paint",
                                    solid_pixels(16, 16, patchy::PixelFormat::rgba8(), QColor(20, 100, 220))));
  patchy::Layer nested_folder(document.allocate_layer_id(), "Nested Folder", patchy::LayerKind::Group);
  nested_folder.add_child(patchy::Layer(document.allocate_layer_id(), "Deep Paint",
                                           solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 80, 30))));
  folder.add_child(std::move(nested_folder));
  document.add_layer(std::move(folder));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Copy Paste Trees"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  require_action(window, "editSelectAllAction")->trigger();
  QApplication::processEvents();

  auto* text_item = require_layer_item(*layer_list, QStringLiteral("Text: Title"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  require_action(window, "editCopyAction")->trigger();
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->row(require_layer_item(*layer_list, QStringLiteral("Text: Title copy"))) + 1 ==
        layer_list->row(require_layer_item(*layer_list, QStringLiteral("Text: Title"))));

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(folder_item);
  folder_item->setSelected(true);
  require_action(window, "editCopyAction")->trigger();
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();

  auto* folder_copy = require_layer_item(*layer_list, QStringLiteral("Folder copy"));
  const auto copy_row = layer_list->row(folder_copy);
  CHECK(copy_row == 0);
  CHECK(layer_list->item(copy_row + 1)->text() == QStringLiteral("Nested Folder"));
  CHECK(layer_list->item(copy_row + 1)->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(layer_list->item(copy_row + 2)->text() == QStringLiteral("Deep Paint"));
  CHECK(layer_list->item(copy_row + 2)->data(Qt::UserRole + 1).toInt() == 2);
  CHECK(layer_list->item(copy_row + 3)->text() == QStringLiteral("Nested Paint"));
  CHECK(layer_list->item(copy_row + 3)->data(Qt::UserRole + 1).toInt() == 1);

  require_action(window, "editDeselectAction")->trigger();
  QApplication::processEvents();
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(background_item);
  background_item->setSelected(true);
  require_action(window, "editCopyAction")->trigger();
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->row(require_layer_item(*layer_list, QStringLiteral("Background copy"))) + 1 ==
        layer_list->row(require_layer_item(*layer_list, QStringLiteral("Background"))));
  CHECK(layer_list->count() == 12);
  save_widget_artifact("ui_copy_paste_layer_panel_tree", window);
}

void ui_layer_rows_toggle_visibility_and_drag_reorder() {
  auto&& [window, canvas] = ShownWindowFixture{};
  const auto settle_visibility = [canvas] {
    CHECK(process_events_until([canvas] { return canvas->render_settled(); }, 10000));
  };
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->dragDropMode() == QAbstractItemView::InternalMove);
  CHECK(!layer_list->dragDropOverwriteMode());
  CHECK(layer_list->item(0)->checkState() == Qt::Checked);

  canvas->set_primary_color(QColor(240, 30, 30));
  require_action(window, "layerFillForegroundAction")->trigger();
  QApplication::processEvents();

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  canvas->set_primary_color(QColor(20, 100, 255));
  require_action(window, "layerFillForegroundAction")->trigger();
  QApplication::processEvents();
  CHECK(layer_list->item(0)->text() == QStringLiteral("Layer 3"));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(80, 80)), QColor(20, 100, 255), 40));

  auto* blue_visibility = layer_list->itemWidget(layer_list->item(0))->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(blue_visibility != nullptr);
  CHECK(blue_visibility->text().isEmpty());
  CHECK(!blue_visibility->icon().isNull());
  blue_visibility->click();
  QApplication::processEvents();
  CHECK(layer_list->item(0)->checkState() == Qt::Unchecked);
  CHECK(blue_visibility->text().isEmpty());
  CHECK(!blue_visibility->icon().isNull());
  settle_visibility();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(80, 80)), QColor(240, 30, 30), 40));

  blue_visibility = layer_list->itemWidget(layer_list->item(0))->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(blue_visibility != nullptr);
  blue_visibility->click();
  QApplication::processEvents();
  CHECK(layer_list->item(0)->checkState() == Qt::Checked);
  CHECK(blue_visibility->text().isEmpty());
  CHECK(!blue_visibility->icon().isNull());
  settle_visibility();
  CHECK(color_close(canvas_pixel(*canvas, QPoint(80, 80)), QColor(20, 100, 255), 40));

  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(background_item);
  background_item->setSelected(true);
  QApplication::processEvents();
  auto* blue_name = layer_list->itemWidget(blue_item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(blue_name != nullptr);
  send_mouse(*blue_name, QEvent::MouseButtonPress, blue_name->rect().center(), Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier);
  send_mouse(*blue_name, QEvent::MouseButtonRelease, blue_name->rect().center(), Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier);
  CHECK(background_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 2);
  CHECK(!canvas->has_selection());

  send_mouse(*blue_name, QEvent::MouseButtonPress, blue_name->rect().center(), Qt::LeftButton, Qt::LeftButton);
  CHECK(background_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 2);
  send_mouse(*blue_name, QEvent::MouseButtonRelease, blue_name->rect().center(), Qt::LeftButton, Qt::NoButton);
  CHECK(!background_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 1);

  auto* paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  auto* background_name = layer_list->itemWidget(background_item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(background_name != nullptr);
  send_mouse(*background_name, QEvent::MouseButtonPress, background_name->rect().center(), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*background_name, QEvent::MouseButtonRelease, background_name->rect().center(), Qt::LeftButton,
             Qt::NoButton);
  CHECK(background_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 1);

  send_mouse(*blue_name, QEvent::MouseButtonPress, blue_name->rect().center(), Qt::LeftButton, Qt::LeftButton,
             Qt::ShiftModifier);
  send_mouse(*blue_name, QEvent::MouseButtonRelease, blue_name->rect().center(), Qt::LeftButton, Qt::NoButton,
             Qt::ShiftModifier);
  CHECK(background_item->isSelected());
  CHECK(paint_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 3);
  CHECK(layer_list->currentItem() == blue_item);

  // Ctrl+Shift+click adds the anchor..target range to the selection: the
  // clicked row is not toggled off (plain Ctrl would remove Paint) and rows
  // outside the range stay selected (plain Shift would drop Background).
  auto* paint_name = layer_list->itemWidget(paint_item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(paint_name != nullptr);
  send_mouse(*paint_name, QEvent::MouseButtonPress, paint_name->rect().center(), Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  send_mouse(*paint_name, QEvent::MouseButtonRelease, paint_name->rect().center(), Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  CHECK(background_item->isSelected());
  CHECK(paint_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 3);
  CHECK(layer_list->currentItem() == paint_item);

  // The bare-viewport path applies the same additive range with the same
  // anchor semantics.
  layer_list->clearSelection();
  layer_list->setCurrentItem(background_item);
  background_item->setSelected(true);
  QApplication::processEvents();
  const auto blue_row_center = layer_list->visualItemRect(blue_item).center();
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonPress, blue_row_center, Qt::LeftButton, Qt::LeftButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonRelease, blue_row_center, Qt::LeftButton, Qt::NoButton,
             Qt::ControlModifier | Qt::ShiftModifier);
  CHECK(background_item->isSelected());
  CHECK(paint_item->isSelected());
  CHECK(blue_item->isSelected());
  CHECK(layer_list->selectedItems().size() == 3);
  CHECK(layer_list->currentItem() == blue_item);

  canvas->clear_selection();
  const auto blue_was_checked = blue_item->checkState();
  blue_visibility = layer_list->itemWidget(blue_item)->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(blue_visibility != nullptr);
  send_mouse(*blue_visibility, QEvent::MouseButtonPress, blue_visibility->rect().center(), Qt::LeftButton,
             Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*blue_visibility, QEvent::MouseButtonRelease, blue_visibility->rect().center(), Qt::LeftButton,
             Qt::NoButton, Qt::ControlModifier);
  CHECK(!canvas->has_selection());
  CHECK(blue_item->checkState() == blue_was_checked);

  auto* blue_thumbnail = layer_list->itemWidget(blue_item)->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  CHECK(blue_thumbnail != nullptr);
  send_mouse(*blue_thumbnail, QEvent::MouseButtonPress, blue_thumbnail->rect().center(), Qt::LeftButton,
             Qt::LeftButton, Qt::ControlModifier);
  send_mouse(*blue_thumbnail, QEvent::MouseButtonRelease, blue_thumbnail->rect().center(), Qt::LeftButton,
             Qt::NoButton, Qt::ControlModifier);
  CHECK(canvas->has_selection());
  CHECK(blue_item->checkState() == blue_was_checked);

  // Shift does not change thumbnail Ctrl-click semantics: it still loads the
  // pixels as a selection and leaves the row selection alone.
  canvas->clear_selection();
  const auto selected_rows_before_thumbnail = layer_list->selectedItems().size();
  send_mouse(*blue_thumbnail, QEvent::MouseButtonPress, blue_thumbnail->rect().center(), Qt::LeftButton,
             Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier);
  send_mouse(*blue_thumbnail, QEvent::MouseButtonRelease, blue_thumbnail->rect().center(), Qt::LeftButton,
             Qt::NoButton, Qt::ControlModifier | Qt::ShiftModifier);
  CHECK(canvas->has_selection());
  CHECK(layer_list->selectedItems().size() == selected_rows_before_thumbnail);

  // Dragged down to just above the Background, which keeps the bottom (GitHub issue 274).
  CHECK(layer_list->model()->moveRow(QModelIndex(), 0, QModelIndex(), layer_list->count() - 1));
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  CHECK(layer_list->item(layer_list->count() - 2)->text() == QStringLiteral("Layer 3"));
  CHECK(layer_list->item(layer_list->count() - 1)->text() == QStringLiteral("Background"));
  QStringList names_after_drop;
  for (int row = 0; row < layer_list->count(); ++row) {
    names_after_drop << layer_list->item(row)->text();
  }
  CHECK(names_after_drop.contains(QStringLiteral("Background")));
  CHECK(names_after_drop.contains(QStringLiteral("Paint Layer")));
  CHECK(names_after_drop.contains(QStringLiteral("Layer 3")));
  CHECK(color_close(canvas_pixel(*canvas, QPoint(80, 80)), QColor(240, 30, 30), 40));
  save_widget_artifact("ui_layer_visibility_drag_reorder", window);
}

void ui_layer_folders_create_with_drag_drop_affordances() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(require_action(window, "layerNewFolderAction") != nullptr);
  CHECK(window.findChild<QPushButton*>(QStringLiteral("layerNewFolderButton")) != nullptr);

  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  auto* selected_blue_item = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  auto* selected_paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(selected_blue_item);
  selected_blue_item->setSelected(true);
  selected_paint_item->setSelected(true);
  require_action(window, "layerNewFolderAction")->trigger();
  QApplication::processEvents();

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  auto* blue_item = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  auto* paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  const auto folder_row = layer_list->row(folder_item);
  CHECK(folder_row == 0);
  CHECK(folder_item->data(Qt::UserRole + 1).toInt() == 0);
  CHECK(folder_item->data(Qt::UserRole + 2).toBool());
  auto* folder_widget = layer_list->itemWidget(folder_item);
  CHECK(folder_widget != nullptr);
  auto* folder_thumbnail = folder_widget->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  CHECK(folder_thumbnail != nullptr);
  CHECK(folder_thumbnail->toolTip() == QStringLiteral("Folder layer"));
  CHECK(!folder_thumbnail->pixmap(Qt::ReturnByValue).isNull());
  const auto folder_thumbnail_image = folder_thumbnail->pixmap(Qt::ReturnByValue).toImage();
  int bright_folder_outline_pixels = 0;
  int dark_folder_detail_pixels = 0;
  for (int y = 3; y < folder_thumbnail_image.height() - 3; ++y) {
    for (int x = 3; x < folder_thumbnail_image.width() - 3; ++x) {
      const auto color = folder_thumbnail_image.pixelColor(x, y);
      if (color.red() > 185 && color.green() > 135 && color.blue() < 135) {
        ++bright_folder_outline_pixels;
      }
      if (color.red() < 125 && color.green() < 105 && color.blue() < 95) {
        ++dark_folder_detail_pixels;
      }
    }
  }
  CHECK(bright_folder_outline_pixels > 40);
  CHECK(dark_folder_detail_pixels > 90);
  auto* blue_widget = layer_list->itemWidget(blue_item);
  auto* paint_widget = layer_list->itemWidget(paint_item);
  auto* background_widget = layer_list->itemWidget(background_item);
  CHECK(blue_widget != nullptr);
  CHECK(paint_widget != nullptr);
  CHECK(background_widget != nullptr);
  auto* blue_thumbnail = blue_widget->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  auto* paint_thumbnail = paint_widget->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  auto* background_thumbnail = background_widget->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  CHECK(blue_thumbnail != nullptr);
  CHECK(paint_thumbnail != nullptr);
  CHECK(background_thumbnail != nullptr);
  auto thumbnail_viewport_left = [viewport = layer_list->viewport()](QWidget* widget) {
    return widget->mapTo(viewport, QPoint()).x();
  };
  const auto folder_thumbnail_left = thumbnail_viewport_left(folder_thumbnail);
  CHECK(thumbnail_viewport_left(blue_thumbnail) >= folder_thumbnail_left + 8);
  CHECK(thumbnail_viewport_left(paint_thumbnail) >= folder_thumbnail_left + 8);
  CHECK(thumbnail_viewport_left(background_thumbnail) < thumbnail_viewport_left(blue_thumbnail));
  CHECK(blue_item->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(paint_item->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(background_item->data(Qt::UserRole + 1).toInt() == 0);
  CHECK(layer_list->item(folder_row + 1)->text() == QStringLiteral("Layer 3"));
  CHECK(layer_list->item(folder_row + 2)->text() == QStringLiteral("Paint Layer"));
  CHECK((folder_item->flags() & Qt::ItemIsDropEnabled) != 0);
  CHECK((blue_item->flags() & Qt::ItemIsDragEnabled) != 0);
  CHECK(layer_list->dragDropMode() == QAbstractItemView::InternalMove);
  CHECK(layer_list->defaultDropAction() == Qt::MoveAction);
  save_widget_artifact("ui_layer_folder_drag_drop", window);
}

void ui_layer_panel_mixed_folder_visual_cleanup() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));

  patchy::Layer folder(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Pixel Child",
                                 solid_pixels(18, 18, patchy::PixelFormat::rgba8(), QColor(220, 40, 40, 255))));

  patchy::Layer text(document.allocate_layer_id(), "Text Child", patchy::LayerKind::Text);
  text.metadata()[patchy::kLayerMetadataText] = "Title";
  text.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text.metadata()[patchy::kLayerMetadataTextColor] = "#f2f6fb";
  folder.add_child(std::move(text));

  patchy::Layer adjustment(document.allocate_layer_id(), "Hue/Saturation", patchy::LayerKind::Adjustment);
  patchy::AdjustmentSettings adjustment_settings;
  adjustment_settings.kind = patchy::AdjustmentKind::HueSaturation;
  adjustment_settings.hue_saturation = patchy::HueSaturationAdjustment{18, 22, 0};
  patchy::configure_adjustment_layer(adjustment, adjustment_settings);
  folder.add_child(std::move(adjustment));

  patchy::Layer styled(document.allocate_layer_id(), "Masked Styled",
                       solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 110, 230, 255)));
  const auto styled_id = styled.id();
  patchy::PixelBuffer mask_pixels(20, 20, patchy::PixelFormat::gray8());
  mask_pixels.clear(255);
  styled.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 20, 20}, std::move(mask_pixels), 0, true});
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.opacity = 0.75F;
  shadow.distance = 4.0F;
  shadow.size = 3.0F;
  styled.layer_style().drop_shadows.push_back(shadow);
  folder.add_child(std::move(styled));

  document.add_layer(std::move(folder));
  document.set_active_layer(styled_id);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Panel Visual Cleanup"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Assets"));
  auto* background_item = require_layer_item(*layer_list, QStringLiteral("Background"));
  auto* styled_item = require_layer_item(*layer_list, QStringLiteral("Masked Styled"));
  CHECK(folder_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
  CHECK(styled_item->data(patchy::ui::kLayerDepthRole).toInt() == 1);

  auto* folder_row = layer_list->itemWidget(folder_item);
  auto* background_row = layer_list->itemWidget(background_item);
  auto* styled_row = layer_list->itemWidget(styled_item);
  CHECK(folder_row != nullptr);
  CHECK(background_row != nullptr);
  CHECK(styled_row != nullptr);
  auto* folder_name = folder_row->findChild<QLabel*>(QStringLiteral("layerRowName"));
  auto* styled_details = styled_row->findChild<QLabel*>(QStringLiteral("layerRowDetails"));
  CHECK(folder_name != nullptr);
  CHECK(styled_details != nullptr);
  CHECK(folder_name->text() == QStringLiteral("Assets"));
  CHECK(styled_row->findChild<QToolButton*>(QStringLiteral("layerFxBadgeButton")) != nullptr);
  CHECK(styled_details->text().contains(QStringLiteral("mask")));

  auto* folder_visibility = folder_row->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  auto* styled_visibility = styled_row->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  auto* folder_thumbnail = folder_row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  auto* styled_thumbnail = styled_row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  auto* background_thumbnail = background_row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  CHECK(folder_visibility != nullptr);
  CHECK(styled_visibility != nullptr);
  CHECK(folder_thumbnail != nullptr);
  CHECK(styled_thumbnail != nullptr);
  CHECK(background_thumbnail != nullptr);

  auto widget_left = [viewport = layer_list->viewport()](QWidget* widget) {
    return widget->mapTo(viewport, QPoint()).x();
  };
  CHECK(std::abs(widget_left(folder_visibility) - widget_left(styled_visibility)) <= 1);
  CHECK(widget_left(styled_thumbnail) >= widget_left(folder_thumbnail) + 8);
  CHECK(widget_left(background_thumbnail) < widget_left(styled_thumbnail));
  save_widget_artifact("ui_layer_panel_mixed_folder_visual_cleanup", window);
}

void ui_layer_thumbnails_preview_the_whole_document() {
  // Document-mapped previews are the non-default mode now that zoomed
  // thumbnails ship on, so pin the preference off for this test.
  SettingsValueRestorer restore_zoom(QStringLiteral("view/zoomLayerThumbnailsToContent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("view/zoomLayerThumbnailsToContent"), false);
    settings.sync();
  }

  // 4:1. A square tile would wrap this in checkerboard bars, which claim the
  // opaque layer has transparency it does not have.
  constexpr std::int32_t kWideWidth = 160;
  constexpr std::int32_t kWideHeight = 40;
  const QColor fill(210, 60, 40, 255);
  const QColor badge_fill(40, 190, 90, 255);

  patchy::Document document(kWideWidth, kWideHeight, patchy::PixelFormat::rgba8());
  patchy::Layer banner(document.allocate_layer_id(), "Banner",
                       solid_pixels(kWideWidth, kWideHeight, patchy::PixelFormat::rgba8(), fill));
  patchy::PixelBuffer mask_pixels(kWideWidth, kWideHeight, patchy::PixelFormat::gray8());
  mask_pixels.clear(255);
  banner.set_mask(patchy::LayerMask{patchy::Rect{0, 0, kWideWidth, kWideHeight}, std::move(mask_pixels), 255, false});
  document.add_layer(std::move(banner));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group));

  // A small layer parked on the right. Its thumbnail must still be the whole
  // document, with the content where the layer actually sits. set_bounds comes
  // after the pixels: set_pixels resets bounds to the buffer size.
  patchy::Layer badge(document.allocate_layer_id(), "Badge",
                      solid_pixels(40, 30, patchy::PixelFormat::rgba8(), badge_fill));
  badge.set_bounds(patchy::Rect{100, 5, 40, 30});
  document.add_layer(std::move(badge));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Wide Banner"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto thumbnail_pixmap = [layer_list](const QString& layer_name, const QString& thumbnail_name) {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, layer_name));
    CHECK(row != nullptr);
    auto* label = row->findChild<QLabel*>(thumbnail_name);
    CHECK(label != nullptr);
    return label->pixmap(Qt::ReturnByValue);
  };

  const auto content = thumbnail_pixmap(QStringLiteral("Banner"), QStringLiteral("layerContentThumbnail"));
  CHECK(content.size() == QSize(28, 7));
  CHECK(thumbnail_pixmap(QStringLiteral("Banner"), QStringLiteral("layerMaskThumbnail")).size() == QSize(28, 7));
  // Glyph thumbnails stay square: they are icons, not document previews.
  CHECK(thumbnail_pixmap(QStringLiteral("Assets"), QStringLiteral("layerContentThumbnail")).size() == QSize(28, 28));

  // Inside the frame the opaque layer must be nothing but its own color; a
  // single checkerboard pixel means a letterbox margin came back.
  const auto content_image = content.toImage();
  int fill_pixels = 0;
  int checkerboard_pixels = 0;
  for (int y = 1; y + 1 < content_image.height(); ++y) {
    for (int x = 1; x + 1 < content_image.width(); ++x) {
      const auto color = content_image.pixelColor(x, y);
      if (color == QColor(fill.red(), fill.green(), fill.blue())) {
        ++fill_pixels;
      }
      if (color == QColor(204, 204, 204) || color == QColor(255, 255, 255)) {
        ++checkerboard_pixels;
      }
    }
  }
  CHECK(fill_pixels == (content_image.width() - 2) * (content_image.height() - 2));
  CHECK(checkerboard_pixels == 0);

  // The 40x30 badge at (100, 5) is a third of the document wide, so its tile is
  // the document's shape, not its own 4:3, and the content sits on the right.
  const auto badge_thumbnail = thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerContentThumbnail"));
  CHECK(badge_thumbnail.size() == QSize(28, 7));
  const auto badge_image = badge_thumbnail.toImage();
  const auto inside = badge_image.pixelColor(20, 3);
  const auto outside = badge_image.pixelColor(3, 3);
  CHECK(inside == QColor(badge_fill.red(), badge_fill.green(), badge_fill.blue()));
  CHECK((outside == QColor(204, 204, 204) || outside == QColor(255, 255, 255)));
  save_widget_artifact("ui_layer_thumbnail_document_preview", window);

  // Growing the canvas reshapes every tile even though no layer revision moved,
  // and the Banner stops covering the document, so checkerboard appears beside
  // it. Counted rather than sampled: the anchor the dialog restores is not this
  // test's business, only that both now show up.
  accept_canvas_size_dialog(160, 160);
  require_action(window, "imageCanvasSizeAction")->trigger();
  QApplication::processEvents();
  const auto grown = thumbnail_pixmap(QStringLiteral("Banner"), QStringLiteral("layerContentThumbnail"));
  CHECK(grown.size() == QSize(28, 28));
  const auto grown_image = grown.toImage();
  int grown_fill_pixels = 0;
  int grown_checkerboard_pixels = 0;
  for (int y = 1; y + 1 < grown_image.height(); ++y) {
    for (int x = 1; x + 1 < grown_image.width(); ++x) {
      const auto color = grown_image.pixelColor(x, y);
      if (color == QColor(fill.red(), fill.green(), fill.blue())) {
        ++grown_fill_pixels;
      }
      if (color == QColor(204, 204, 204) || color == QColor(255, 255, 255)) {
        ++grown_checkerboard_pixels;
      }
    }
  }
  CHECK(grown_fill_pixels > 100);
  CHECK(grown_checkerboard_pixels > 100);

  // A square document still fills the whole slot.
  patchy::Document square(64, 64, patchy::PixelFormat::rgba8());
  square.add_pixel_layer("Square",
                         solid_pixels(64, 64, patchy::PixelFormat::rgba8(), QColor(40, 110, 230, 255)));
  window.add_document_session(std::move(square), QStringLiteral("Square"));
  QApplication::processEvents();
  CHECK(thumbnail_pixmap(QStringLiteral("Square"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 28));
}

// GitHub issue 514: every content and mask slot carries a 1 px ring in
// layer_thumbnail_outline, so a white, transparent or letterboxed tile still reads
// as the same square as the rest. The active target keeps its 2 px accent border
// instead, and folder glyphs get no ring. Checked in Dark and Light.
void ui_layer_thumbnail_slots_draw_outline_ring() {
  SettingsValueRestorer restore_zoom(QStringLiteral("view/zoomLayerThumbnailsToContent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("view/zoomLayerThumbnailsToContent"), false);
    settings.sync();
  }
  ColorSchemeRestorer restore_scheme;

  // 4:1, so the content tile is a 28x7 strip in its square slot (the issue's case).
  constexpr std::int32_t kWidth = 160;
  constexpr std::int32_t kHeight = 40;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  patchy::Layer white(document.allocate_layer_id(), "White",
                      solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  patchy::PixelBuffer mask_pixels(kWidth, kHeight, patchy::PixelFormat::gray8());
  mask_pixels.clear(255);
  white.set_mask(patchy::LayerMask{patchy::Rect{0, 0, kWidth, kHeight}, std::move(mask_pixels), 255, false});
  document.add_layer(std::move(white));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Clear",
                                   solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0))));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Active",
                                   solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(),
                                                QColor(40, 110, 230, 255))));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Thumbnail Ring"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Active")),
                             QItemSelectionModel::ClearAndSelect);
  QApplication::processEvents();

  const auto label_for = [layer_list](const QString& layer_name, const QString& object_name) -> QLabel* {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, layer_name));
    return row != nullptr ? row->findChild<QLabel*>(object_name) : nullptr;
  };
  const auto ring_is = [](QLabel* label, const QColor& color, int width) {
    CHECK(label != nullptr);
    if (label == nullptr) {
      return false;
    }
    const auto image = label->grab().toImage();
    const int w = image.width();
    const int h = image.height();
    bool ok = w > 4 && h > 4;
    for (int inset = 0; ok && inset < width; ++inset) {
      for (const auto point : {QPoint(inset, h / 2), QPoint(w - 1 - inset, h / 2), QPoint(w / 2, inset),
                               QPoint(w / 2, h - 1 - inset), QPoint(inset, inset)}) {
        if (image.pixelColor(point).rgb() != color.rgb()) {
          fprintf(stderr, "  %s at (%d,%d): %s, wanted %s\n", label->objectName().toUtf8().constData(), point.x(),
                  point.y(), image.pixelColor(point).name().toUtf8().constData(), color.name().toUtf8().constData());
          ok = false;
          break;
        }
      }
    }
    return ok;
  };

  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(scheme);
    QApplication::processEvents();
    const auto& palette = patchy::ui::theme();
    auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
    CHECK(panel != nullptr);
    if (panel != nullptr) {
      save_widget_artifact(scheme == patchy::ui::ColorSchemePreference::Dark ? "ui_layer_thumbnail_ring_dark"
                                                                             : "ui_layer_thumbnail_ring_light",
                           *panel);
    }
    auto* active = label_for(QStringLiteral("Active"), QStringLiteral("layerContentThumbnail"));
    CHECK(active != nullptr && active->property("layerTargetActive").toBool());
    CHECK(ring_is(label_for(QStringLiteral("White"), QStringLiteral("layerContentThumbnail")),
                  palette.layer_thumbnail_outline, 1));
    CHECK(ring_is(label_for(QStringLiteral("White"), QStringLiteral("layerMaskThumbnail")),
                  palette.layer_thumbnail_outline, 1));
    CHECK(ring_is(label_for(QStringLiteral("Clear"), QStringLiteral("layerContentThumbnail")),
                  palette.layer_thumbnail_outline, 1));
    // The selected slot keeps its 2 px accent border; the ring does not show through.
    CHECK(ring_is(active, palette.accent_bright, 2));
    // A folder glyph is an icon, not a tile: no ring.
    auto* folder = label_for(QStringLiteral("Folder"), QStringLiteral("layerContentThumbnail"));
    CHECK(folder != nullptr && !folder->property("layerThumbnailSlot").toBool());
    if (folder != nullptr) {
      CHECK(folder->grab().toImage().pixelColor(0, folder->height() / 2).rgb() !=
            palette.layer_thumbnail_outline.rgb());
    }
  }
}

// GitHub issue 386: the Thumbnail Size submenu (None, Small, Medium, Large) resizes every row's
// content and mask tiles and the row height, redraws folder and adjustment glyphs at the new
// size, and is remembered for the next window. Since #481 the row menu offers it only at None,
// where no thumbnail is left to right-click.
void ui_layer_thumbnail_size_menu_resizes_rows_and_persists() {
  SettingsValueRestorer restore_size{QString::fromLatin1(patchy::ui::kLayerThumbnailSizeSettingsKey)};
  SettingsValueRestorer restore_zoom(QStringLiteral("view/zoomLayerThumbnailsToContent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QLatin1String(patchy::ui::kLayerThumbnailSizeSettingsKey));
    settings.setValue(QStringLiteral("view/zoomLayerThumbnailsToContent"), false);
    settings.sync();
  }
  const auto make_document = [] {
    patchy::Document document(96, 96, patchy::PixelFormat::rgba8());
    patchy::PixelBuffer sky(96, 96, patchy::PixelFormat::rgba8());
    for (int y = 0; y < 96; ++y) {
      for (int x = 0; x < 96; ++x) {
        auto* px = sky.pixel(x, y);
        px[0] = static_cast<std::uint8_t>(60 + y);
        px[1] = static_cast<std::uint8_t>(110 + x);
        px[2] = 230;
        px[3] = 255;
      }
    }
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Sky", std::move(sky)));
    patchy::Layer sun(document.allocate_layer_id(), "Sun",
                      solid_pixels(40, 40, patchy::PixelFormat::rgba8(), QColor(250, 200, 40)));
    sun.set_bounds(patchy::Rect{48, 8, 40, 40});
    patchy::PixelBuffer sun_mask(40, 40, patchy::PixelFormat::gray8());
    for (int y = 0; y < 40; ++y) {
      for (int x = 0; x < 40; ++x) {
        const auto dx = x - 20;
        const auto dy = y - 20;
        *sun_mask.pixel(x, y) = dx * dx + dy * dy <= 18 * 18 ? 255 : 0;
      }
    }
    sun.set_mask(patchy::LayerMask{patchy::Rect{48, 8, 40, 40}, std::move(sun_mask), 0, false});
    document.add_layer(std::move(sun));
    patchy::Layer folder(document.allocate_layer_id(), "Hills", patchy::LayerKind::Group);
    patchy::Layer hill(document.allocate_layer_id(), "Hill",
                       solid_pixels(96, 30, patchy::PixelFormat::rgba8(), QColor(60, 150, 70)));
    hill.set_bounds(patchy::Rect{0, 66, 96, 30});
    folder.add_child(std::move(hill));
    document.add_layer(std::move(folder));
    patchy::Layer levels(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
    patchy::AdjustmentSettings settings;
    settings.kind = patchy::AdjustmentKind::Levels;
    settings.levels = patchy::LevelsAdjustment{20, 230, 110};
    patchy::configure_adjustment_layer(levels, settings);
    document.add_layer(std::move(levels));
    return document;
  };

  struct Expected {
    const char* action;
    const char* token;
    int tile;
    int mask_tile;
    int row_height;
    const char* artifact;
  };
  const std::array<Expected, 4> sizes{{
      {"layerThumbnailSizeLargeAction", "large", 48, 48, 60, "issue386_layers_large"},
      {"layerThumbnailSizeSmallAction", "small", 20, 20, 36, "issue386_layers_small"},
      {"layerThumbnailSizeNoneAction", "none", 0, 20, 36, "issue386_layers_none"},
      {"layerThumbnailSizeMediumAction", "medium", 28, 28, 44, "issue386_layers_medium"},
  }};

  {
    auto&& [window, canvas] = ShownWindowFixture{};
    window.add_document_session(make_document(), QStringLiteral("Thumbnail Sizes"));
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock"));
    CHECK(layer_list != nullptr && layers_dock != nullptr);
    const auto row_widget = [layer_list](const char* name) {
      auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(name)));
      CHECK(row != nullptr);
      return row;
    };
    const auto pixmap_size = [&](const char* layer_name, const char* label_name) {
      auto* label = row_widget(layer_name)->findChild<QLabel*>(QString::fromLatin1(label_name));
      return label != nullptr ? label->pixmap(Qt::ReturnByValue).size() : QSize();
    };

    // Medium is the default and is today's 28 px tile in a 44 px row.
    CHECK(pixmap_size("Sky", "layerContentThumbnail") == QSize(28, 28));
    CHECK(require_layer_item(*layer_list, QStringLiteral("Sky"))->sizeHint().height() == 44);
    save_widget_artifact("issue386_layers_default", *layers_dock);

    // The row menu's sizes, if it ends with the submenu, and the checked one.
    const auto read_row_menu_sizes = [&] {
      std::pair<QStringList, QString> seen;
      QTimer::singleShot(0, guarded([&] {
        for (auto* widget : QApplication::topLevelWidgets()) {
          auto* menu = qobject_cast<QMenu*>(widget);
          if (menu == nullptr || !menu->isVisible()) {
            continue;
          }
          CHECK(menu->objectName() == QStringLiteral("layerContextMenu"));
          if (auto* size_menu = menu->findChild<QMenu*>(QStringLiteral("layerThumbnailSizeMenu"));
              size_menu != nullptr && menu->actions().contains(size_menu->menuAction())) {
            CHECK(menu->actions().back() == size_menu->menuAction());
            for (auto* action : size_menu->actions()) {
              seen.first << action->text().remove(QLatin1Char('&'));
              if (action->isChecked()) {
                seen.second = action->objectName();
              }
            }
          }
          menu->close();
          return;
        }
      }));
      // Sky has no mask, so at None its row center stays off every thumbnail.
      const auto point = layer_list->visualItemRect(require_layer_item(*layer_list, QStringLiteral("Sky"))).center();
      QContextMenuEvent context_event(QContextMenuEvent::Mouse, point, layer_list->viewport()->mapToGlobal(point));
      QApplication::sendEvent(layer_list->viewport(), &context_event);
      QApplication::processEvents();
      return seen;
    };
    // Medium: the row menu leaves Thumbnail Size to the thumbnail's own menu (#481).
    CHECK(read_row_menu_sizes().first.isEmpty());

    for (const auto& expected : sizes) {
      auto* action = require_action(window, expected.action);
      action->trigger();
      QApplication::processEvents();
      CHECK(action->isChecked());
      CHECK(patchy::ui::app_settings()
                .value(QLatin1String(patchy::ui::kLayerThumbnailSizeSettingsKey))
                .toString() == QLatin1String(expected.token));
      auto* sky_content = row_widget("Sky")->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
      if (expected.tile == 0) {
        CHECK(sky_content == nullptr);
        CHECK(row_widget("Hills")->findChild<QLabel*>(QStringLiteral("layerContentThumbnail")) == nullptr);
      } else {
        CHECK(sky_content != nullptr && sky_content->size() == QSize(expected.tile + 2, expected.tile + 2));
        // Square document: every tile is square. Glyphs are redrawn at the size, not scaled.
        CHECK(pixmap_size("Sky", "layerContentThumbnail") == QSize(expected.tile, expected.tile));
        CHECK(pixmap_size("Sun", "layerContentThumbnail") == QSize(expected.tile, expected.tile));
        CHECK(pixmap_size("Hills", "layerContentThumbnail") == QSize(expected.tile, expected.tile));
        CHECK(pixmap_size("Levels", "layerContentThumbnail") == QSize(expected.tile, expected.tile));
      }
      CHECK(pixmap_size("Sun", "layerMaskThumbnail") == QSize(expected.mask_tile, expected.mask_tile));
      // With no thumbnails the row menu ends with the submenu, so a size can be picked again.
      const auto row_menu = read_row_menu_sizes();
      if (expected.tile == 0) {
        CHECK(row_menu.first == (QStringList{QStringLiteral("None"), QStringLiteral("Small"),
                                             QStringLiteral("Medium"), QStringLiteral("Large")}));
        CHECK(row_menu.second == QLatin1String(expected.action));
      } else {
        CHECK(row_menu.first.isEmpty());
      }
      for (const auto* name : {"Sky", "Sun", "Hills", "Levels"}) {
        auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
        CHECK(item->sizeHint().height() == expected.row_height);
        auto* main_row = row_widget(name)->findChild<QWidget*>(QStringLiteral("layerMainRow"));
        CHECK(main_row != nullptr && main_row->height() == expected.row_height);
        CHECK(layer_list->visualItemRect(item).height() == expected.row_height);
      }
      save_widget_artifact(expected.artifact, *layers_dock);
    }
    require_action(window, "layerThumbnailSizeLargeAction")->trigger();
    QApplication::processEvents();
  }

  // A new window starts at the saved size.
  auto&& [reopened, canvas] = ShownWindowFixture{};
  reopened.add_document_session(make_document(), QStringLiteral("Thumbnail Sizes Again"));
  QApplication::processEvents();
  auto* layer_list = reopened.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(require_action(reopened, "layerThumbnailSizeLargeAction")->isChecked());
  auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Sky")));
  auto* content = row != nullptr ? row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail")) : nullptr;
  CHECK(content != nullptr && content->pixmap(Qt::ReturnByValue).size() == QSize(48, 48));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Sky"))->sizeHint().height() == 60);
}

void ui_layer_thumbnails_zoom_to_content_preference() {
  SettingsValueRestorer restore_zoom(QStringLiteral("view/zoomLayerThumbnailsToContent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("view/zoomLayerThumbnailsToContent"), true);
    settings.sync();
  }

  constexpr std::int32_t kWideWidth = 160;
  constexpr std::int32_t kWideHeight = 40;
  const QColor fill(210, 60, 40, 255);
  const QColor badge_fill(40, 190, 90, 255);

  patchy::Document document(kWideWidth, kWideHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Banner",
                           solid_pixels(kWideWidth, kWideHeight, patchy::PixelFormat::rgba8(), fill));
  document.add_layer(patchy::Layer(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group));

  // The 40x30 badge parked on the right, with a full-coverage mask: in zoomed
  // mode the row's tiles take the badge's own 4:3 shape, not the document's.
  patchy::Layer badge(document.allocate_layer_id(), "Badge",
                      solid_pixels(40, 30, patchy::PixelFormat::rgba8(), badge_fill));
  badge.set_bounds(patchy::Rect{100, 5, 40, 30});
  patchy::PixelBuffer badge_mask(40, 30, patchy::PixelFormat::gray8());
  badge_mask.clear(255);
  badge.set_mask(patchy::LayerMask{patchy::Rect{100, 5, 40, 30}, std::move(badge_mask), 255, false});
  document.add_layer(std::move(badge));

  // A canvas-sized buffer whose visible pixels are a 20x10 sticker: the crop
  // must trim the transparent slack, not stop at the declared bounds.
  patchy::PixelBuffer sticker_pixels(kWideWidth, kWideHeight, patchy::PixelFormat::rgba8());
  for (int y = 12; y < 22; ++y) {
    for (int x = 30; x < 50; ++x) {
      auto* px = sticker_pixels.pixel(x, y);
      px[0] = 40;
      px[1] = 80;
      px[2] = 220;
      px[3] = 255;
    }
  }
  document.add_layer(
      patchy::Layer(document.allocate_layer_id(), "Sticker", std::move(sticker_pixels)));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Zoomed Thumbnails"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto thumbnail_pixmap = [layer_list](const QString& layer_name, const QString& thumbnail_name) {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, layer_name));
    CHECK(row != nullptr);
    auto* label = row->findChild<QLabel*>(thumbnail_name);
    CHECK(label != nullptr);
    return label->pixmap(Qt::ReturnByValue);
  };

  // Badge: its own aspect (40x30 -> 28x21), nothing but its color inside the
  // frame, and the mask tile shares the shape so the row stays consistent.
  const auto badge_thumbnail =
      thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerContentThumbnail"));
  CHECK(badge_thumbnail.size() == QSize(28, 21));
  const auto badge_image = badge_thumbnail.toImage();
  int badge_fill_pixels = 0;
  for (int y = 1; y + 1 < badge_image.height(); ++y) {
    for (int x = 1; x + 1 < badge_image.width(); ++x) {
      if (badge_image.pixelColor(x, y) ==
          QColor(badge_fill.red(), badge_fill.green(), badge_fill.blue())) {
        ++badge_fill_pixels;
      }
    }
  }
  CHECK(badge_fill_pixels == (badge_image.width() - 2) * (badge_image.height() - 2));
  CHECK(thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerMaskThumbnail")).size() ==
        QSize(28, 21));

  // Sticker: alpha-trimmed to 20x10 (28x14 tile), not the 160x40 buffer.
  CHECK(thumbnail_pixmap(QStringLiteral("Sticker"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 14));

  // A canvas-sized opaque layer crops to itself, so its tile keeps the
  // document's 4:1 shape; the folder glyph stays a square icon.
  CHECK(thumbnail_pixmap(QStringLiteral("Banner"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 7));
  CHECK(thumbnail_pixmap(QStringLiteral("Assets"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 28));
  save_widget_artifact("ui_layer_thumbnail_zoom_to_content", window);

  // Unchecking the preference reverts to document mapping without a restart:
  // accepting the dialog clears the pixmap cache and rebuilds the rows.
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    auto* check = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesZoomLayerThumbnailsCheck"));
    CHECK(check != nullptr);
    CHECK(check->isChecked());
    check->setChecked(false);
    saw_dialog = true;
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 7));
  CHECK(thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerMaskThumbnail")).size() ==
        QSize(28, 7));
  auto settings = patchy::ui::app_settings();
  CHECK(!settings.value(QStringLiteral("view/zoomLayerThumbnailsToContent"), true).toBool());

  // The thumbnail menu's bounds pair (#481) follows the preference and sets it back: the
  // layer-content entry zooms again, saves, and the Preferences check shows it.
  auto* zoom_action = require_action(window, "layerThumbnailBoundsLayerAction");
  auto* document_action = require_action(window, "layerThumbnailBoundsDocumentAction");
  CHECK(document_action->isChecked() && !zoom_action->isChecked());
  zoom_action->trigger();
  QApplication::processEvents();
  CHECK(zoom_action->isChecked() && !document_action->isChecked());
  CHECK(thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 21));
  CHECK(patchy::ui::app_settings().value(QStringLiteral("view/zoomLayerThumbnailsToContent"), false).toBool());
  bool saw_checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    auto* check = dialog != nullptr
                      ? dialog->findChild<QCheckBox*>(QStringLiteral("preferencesZoomLayerThumbnailsCheck"))
                      : nullptr;
    saw_checked = check != nullptr && check->isChecked();
    if (dialog != nullptr) {
      dialog->reject();
    }
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_checked);
  document_action->trigger();
  QApplication::processEvents();
  CHECK(thumbnail_pixmap(QStringLiteral("Badge"), QStringLiteral("layerContentThumbnail")).size() ==
        QSize(28, 7));
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("view/zoomLayerThumbnailsToContent"), true).toBool());
}

void ui_layer_drag_drops_child_above_parent_folder() {
  patchy::Document document(80, 60, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(80, 60, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  patchy::Layer folder(document.allocate_layer_id(), "Folder 1", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Paint Layer",
                                 solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 90, 220))));
  patchy::Layer levels(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  settings.levels = patchy::LevelsAdjustment{20, 230, 110};
  patchy::configure_adjustment_layer(levels, settings);
  folder.add_child(std::move(levels));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Child Above Folder"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* levels_item = require_layer_item(*layer_list, QStringLiteral("Levels"));
  CHECK(levels_item->data(patchy::ui::kLayerDepthRole).toInt() == 1);
  const auto levels_id = static_cast<patchy::LayerId>(levels_item->data(patchy::ui::kLayerIdRole).toULongLong());
  const auto levels_rect = layer_list->visualItemRect(levels_item);

  send_layer_drop(*layer_list, QPoint(2, levels_rect.top() + 4), {levels_id});
  process_events_for(1);

  levels_item = require_layer_item(*layer_list, QStringLiteral("Levels"));
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  auto* paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  CHECK(layer_list->row(levels_item) == 0);
  CHECK(layer_list->row(folder_item) == 1);
  CHECK(levels_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
  CHECK(folder_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
  CHECK(paint_item->data(patchy::ui::kLayerDepthRole).toInt() == 1);
}

void ui_layer_drag_multiselect_drops_children_above_parent_folder() {
  patchy::Document document(80, 60, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(80, 60, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  patchy::Layer folder(document.allocate_layer_id(), "Folder 1", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Paint Layer",
                                 solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 90, 220))));
  patchy::Layer levels(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  patchy::configure_adjustment_layer(levels, settings);
  folder.add_child(std::move(levels));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Multi Child Above Folder"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* levels_item = require_layer_item(*layer_list, QStringLiteral("Levels"));
  auto* paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  const auto levels_id = static_cast<patchy::LayerId>(levels_item->data(patchy::ui::kLayerIdRole).toULongLong());
  const auto paint_id = static_cast<patchy::LayerId>(paint_item->data(patchy::ui::kLayerIdRole).toULongLong());
  const auto levels_rect = layer_list->visualItemRect(levels_item);

  send_layer_drop(*layer_list, QPoint(2, levels_rect.top() + 4), {levels_id, paint_id});
  process_events_for(1);

  levels_item = require_layer_item(*layer_list, QStringLiteral("Levels"));
  paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  CHECK(layer_list->row(levels_item) == 0);
  CHECK(layer_list->row(paint_item) == 1);
  CHECK(layer_list->row(folder_item) == 2);
  CHECK(levels_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
  CHECK(paint_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
  CHECK(folder_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
}

void ui_layer_drag_folder_header_crack_drops_inside_folder() {
  patchy::Document document(80, 60, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(80, 60, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  patchy::Layer folder(document.allocate_layer_id(), "Folder 1", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Paint Layer",
                                 solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 90, 220))));
  document.add_layer(std::move(folder));
  patchy::Layer hue_saturation(document.allocate_layer_id(), "Hue/Saturation", patchy::LayerKind::Adjustment);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::HueSaturation;
  settings.hue_saturation = patchy::HueSaturationAdjustment{25, 20, 0};
  patchy::configure_adjustment_layer(hue_saturation, settings);
  document.add_layer(std::move(hue_saturation));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Folder Crack Drop"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* hue_item = require_layer_item(*layer_list, QStringLiteral("Hue/Saturation"));
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  const auto hue_id = static_cast<patchy::LayerId>(hue_item->data(patchy::ui::kLayerIdRole).toULongLong());
  const auto folder_rect = layer_list->visualItemRect(folder_item);

  send_layer_drop(*layer_list, QPoint(folder_rect.center().x(), folder_rect.bottom() - 2), {hue_id});
  process_events_for(1);

  folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  hue_item = require_layer_item(*layer_list, QStringLiteral("Hue/Saturation"));
  auto* paint_item = require_layer_item(*layer_list, QStringLiteral("Paint Layer"));
  CHECK(layer_list->row(folder_item) == 0);
  CHECK(layer_list->row(hue_item) == 1);
  CHECK(layer_list->row(paint_item) == 2);
  CHECK(hue_item->data(patchy::ui::kLayerDepthRole).toInt() == 1);
  CHECK(paint_item->data(patchy::ui::kLayerDepthRole).toInt() == 1);
}

void ui_layer_drag_shows_insertion_and_folder_drop_previews() {
  patchy::Document document(80, 60, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(80, 60, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  patchy::Layer folder(document.allocate_layer_id(), "Folder 1", patchy::LayerKind::Group);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Paint Layer",
                                 solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(40, 90, 220))));
  patchy::Layer levels(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  patchy::configure_adjustment_layer(levels, settings);
  folder.add_child(std::move(levels));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Layer Drop Preview"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* levels_item = require_layer_item(*layer_list, QStringLiteral("Levels"));
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  const auto levels_id = static_cast<patchy::LayerId>(levels_item->data(patchy::ui::kLayerIdRole).toULongLong());
  const auto blue_pixels = [](const QImage& image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const auto color = image.pixelColor(x, y);
        if (color.blue() > 190 && color.green() > 115 && color.red() < 95) {
          ++count;
        }
      }
    }
    return count;
  };

  send_layer_drag_move(*layer_list, layer_list->visualItemRect(folder_item).center(), {levels_id});
  process_events_for(1);
  const auto folder_preview = layer_list->viewport()->grab().toImage();
  CHECK(blue_pixels(folder_preview) > 30);

  const auto levels_rect = layer_list->visualItemRect(levels_item);
  send_layer_drag_move(*layer_list, QPoint(2, levels_rect.top() + 4), {levels_id});
  process_events_for(1);
  const auto insertion_preview = layer_list->viewport()->grab().toImage();
  CHECK(blue_pixels(insertion_preview) > 30);
  send_layer_drag_leave(*layer_list);
}

void ui_layer_list_scrolls_with_wheel_and_drag_autoscroll() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  for (int index = 0; index < 24; ++index) {
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Scrollable " + std::to_string(index + 1),
                                     solid_pixels(6, 6, patchy::PixelFormat::rgba8(), QColor(20, 80, 180))));
  }

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Layer Scroll Drag"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* scroll = layer_list->verticalScrollBar();
  CHECK(scroll != nullptr);
  CHECK(scroll->maximum() > 0);
  scroll->setValue(0);
  QApplication::processEvents();

  auto* top_item = layer_list->item(0);
  CHECK(top_item != nullptr);
  auto* top_name = layer_list->itemWidget(top_item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(top_name != nullptr);
  send_wheel(*top_name, top_name->rect().center(), -120);
  CHECK(scroll->value() > 0);

  scroll->setValue(0);
  QApplication::processEvents();
  qApp->installEventFilter(layer_list);
  const auto list_global_position = layer_list->viewport()->mapToGlobal(layer_list->viewport()->rect().center());
  send_wheel(window, window.mapFromGlobal(list_global_position), -120);
  qApp->removeEventFilter(layer_list);
  CHECK(scroll->value() > 0);

  scroll->setValue(0);
  QApplication::processEvents();
  const auto id = static_cast<patchy::LayerId>(top_item->data(patchy::ui::kLayerIdRole).toULongLong());
  send_layer_drag_enter(*layer_list, QPoint(layer_list->viewport()->width() / 2, layer_list->viewport()->height() - 3),
                        {id});
  send_layer_drag_move(*layer_list, QPoint(layer_list->viewport()->width() / 2, layer_list->viewport()->height() - 3),
                       {id});
  process_events_for(320);
  CHECK(scroll->value() > 0);
  const auto scroll_after_auto = scroll->value();
  send_wheel(*top_name, top_name->rect().center(), -120);
  CHECK(scroll->value() > scroll_after_auto);
  send_layer_drag_leave(*layer_list);
}

void ui_layer_list_pixel_wheel_scrolls_in_row_steps() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  for (int index = 0; index < 24; ++index) {
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Pixel Scroll " + std::to_string(index + 1),
                                     solid_pixels(6, 6, patchy::PixelFormat::rgba8(), QColor(20, 80, 180))));
  }

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Layer Pixel Scroll"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* scroll = layer_list->verticalScrollBar();
  CHECK(scroll != nullptr);
  CHECK(scroll->maximum() > 5);
  scroll->setValue(0);
  QApplication::processEvents();

  auto* top_item = layer_list->item(0);
  CHECK(top_item != nullptr);
  const auto row_height = layer_list->visualItemRect(top_item).height();
  CHECK(row_height > 0);
  auto* top_name = layer_list->itemWidget(top_item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(top_name != nullptr);

  // One browser wheel notch arrives as a ~120 px pixelDelta on wasm; it must
  // step a few rows, not jump the scrollbar's whole range.
  send_pixel_wheel(*top_name, top_name->rect().center(), -120);
  CHECK(scroll->value() == 120 / row_height);

  // Sub-row trackpad deltas accumulate across events instead of being dropped.
  const auto half_row = row_height / 2;
  for (int repeat = 0; repeat < 6; ++repeat) {
    send_pixel_wheel(*top_name, top_name->rect().center(), -half_row);
  }
  CHECK(scroll->value() == (120 + 6 * half_row) / row_height);
}

void ui_layer_list_edge_click_selects_without_scrolling() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  for (int index = 0; index < 24; ++index) {
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Edge Click " + std::to_string(index + 1),
                                     solid_pixels(6, 6, patchy::PixelFormat::rgba8(), QColor(20, 80, 180))));
  }

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Layer Edge Click"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  layer_list->setFixedHeight(170);
  QApplication::processEvents();

  auto* scroll = layer_list->verticalScrollBar();
  CHECK(scroll != nullptr);
  CHECK(scroll->maximum() > 4);
  scroll->setValue(3);
  QApplication::processEvents();

  QListWidgetItem* target_item = nullptr;
  QRect target_visible_rect;
  const auto viewport_rect = layer_list->viewport()->rect();
  for (int row = layer_list->count() - 1; row >= 0; --row) {
    auto* item = layer_list->item(row);
    if (item == nullptr || item->isSelected()) {
      continue;
    }
    const auto visible_rect = layer_list->visualItemRect(item).intersected(viewport_rect);
    if (visible_rect.isValid() && visible_rect.bottom() >= viewport_rect.bottom() - 6) {
      target_item = item;
      target_visible_rect = visible_rect;
      break;
    }
  }
  CHECK(target_item != nullptr);
  auto* row_widget = layer_list->itemWidget(target_item);
  CHECK(row_widget != nullptr);

  const auto scroll_before = scroll->value();
  const auto viewport_click =
      QPoint(std::min(target_visible_rect.left() + 80, viewport_rect.right() - 24), target_visible_rect.center().y());
  const auto row_click = row_widget->mapFrom(layer_list->viewport(), viewport_click);
  send_mouse(*row_widget, QEvent::MouseButtonPress, row_click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*row_widget, QEvent::MouseButtonRelease, row_click, Qt::LeftButton, Qt::NoButton);
  process_events_for(120);

  CHECK(scroll->value() == scroll_before);
  CHECK(target_item->isSelected());
  CHECK(layer_list->currentItem() == target_item);
}

// GitHub issue 594: a Shift-click range runs from the layer last clicked, and nothing
// between the click and the Shift-click (a rebuild, a moved current row, a pointer that
// moves a pixel while the button is down) adds rows outside it.
void ui_layer_shift_click_range_starts_at_the_clicked_layer() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  for (int index = 0; index < 6; ++index) {
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Range " + std::to_string(index + 1),
                                     solid_pixels(6, 6, patchy::PixelFormat::rgba8(), QColor(20, 80, 180))));
  }

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Layer Shift Range"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  QApplication::processEvents();

  const auto name_label = [&](const QString& name) {
    auto* item = require_layer_item(*layer_list, name);
    auto* label = layer_list->itemWidget(item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
    CHECK(label != nullptr);
    return label;
  };
  const auto click = [&](const QString& name, Qt::KeyboardModifiers modifiers, bool jitter = false) {
    auto* label = name_label(name);
    const auto center = label->rect().center();
    send_mouse(*label, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, modifiers);
    if (jitter) {
      // A hand on a mouse or touchpad moves a pixel or two during the click.
      send_mouse(*label, QEvent::MouseMove, center + QPoint(2, 1), Qt::NoButton, Qt::LeftButton, modifiers);
      send_mouse(*label, QEvent::MouseMove, center + QPoint(3, 2), Qt::NoButton, Qt::LeftButton, modifiers);
    }
    send_mouse(*label, QEvent::MouseButtonRelease, center + (jitter ? QPoint(3, 2) : QPoint()), Qt::LeftButton,
               Qt::NoButton, modifiers);
    process_events_for(30);
  };
  const auto selected_names = [&] {
    QStringList names;
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->isSelected()) {
        names << layer_list->item(row)->text();
      }
    }
    return names;
  };
  const QStringList range_4_to_2{QStringLiteral("Range 4"), QStringLiteral("Range 3"), QStringLiteral("Range 2")};

  // The current row drifts above the clicked layer between the two clicks.
  click(QStringLiteral("Range 4"), Qt::NoModifier);
  CHECK(selected_names() == QStringList{QStringLiteral("Range 4")});
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Range 6")),
                             QItemSelectionModel::NoUpdate);
  click(QStringLiteral("Range 2"), Qt::ShiftModifier);
  CHECK(selected_names() == range_4_to_2);

  // A rebuild between the click and the Shift-click.
  click(QStringLiteral("Range 4"), Qt::NoModifier);
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  process_events_for(30);
  click(QStringLiteral("Range 2"), Qt::ShiftModifier);
  CHECK(selected_names() == range_4_to_2);

  // The pointer moves while the Shift-click's button is down: the base view must not
  // start a drag-selection sweep from a press position it never saw.
  click(QStringLiteral("Range 4"), Qt::NoModifier);
  click(QStringLiteral("Range 2"), Qt::ShiftModifier, /*jitter=*/true);
  CHECK(selected_names() == range_4_to_2);

  // A second Shift-click ranges from the same anchor, not from the first Shift target.
  click(QStringLiteral("Range 1"), Qt::ShiftModifier);
  CHECK(selected_names() == (QStringList{QStringLiteral("Range 4"), QStringLiteral("Range 3"),
                                         QStringLiteral("Range 2"), QStringLiteral("Range 1")}));
  click(QStringLiteral("Range 5"), Qt::ShiftModifier);
  CHECK(selected_names() == (QStringList{QStringLiteral("Range 5"), QStringLiteral("Range 4")}));

  // A Ctrl-click sets the anchor too; Ctrl+Shift adds its range and keeps the rest.
  click(QStringLiteral("Range 6"), Qt::NoModifier);
  click(QStringLiteral("Range 2"), Qt::ControlModifier);
  CHECK(selected_names() == (QStringList{QStringLiteral("Range 6"), QStringLiteral("Range 2")}));
  click(QStringLiteral("Range 1"), Qt::ControlModifier | Qt::ShiftModifier, /*jitter=*/true);
  CHECK(selected_names() ==
        (QStringList{QStringLiteral("Range 6"), QStringLiteral("Range 2"), QStringLiteral("Range 1")}));

  // A selection made elsewhere (here the Move tool's single-layer reveal path) replaces the
  // anchor: the next Shift-click ranges from the newly selected layer.
  click(QStringLiteral("Range 1"), Qt::NoModifier);
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Range 5")),
                             QItemSelectionModel::ClearAndSelect);
  process_events_for(30);
  click(QStringLiteral("Range 3"), Qt::ShiftModifier);
  CHECK(selected_names() ==
        (QStringList{QStringLiteral("Range 5"), QStringLiteral("Range 4"), QStringLiteral("Range 3")}));
}

void ui_layer_new_folder_button_groups_dropped_layers() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* folder_button = window.findChild<QPushButton*>(QStringLiteral("layerNewFolderButton"));
  CHECK(layer_list != nullptr);
  CHECK(folder_button != nullptr);

  require_action(window, "layerNewAction")->trigger();
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  auto* layer3 = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  auto* layer4 = require_layer_item(*layer_list, QStringLiteral("Layer 4"));
  const std::vector<patchy::LayerId> ids{
      static_cast<patchy::LayerId>(layer4->data(patchy::ui::kLayerIdRole).toULongLong()),
      static_cast<patchy::LayerId>(layer3->data(patchy::ui::kLayerIdRole).toULongLong())};

  send_layer_button_drop(*folder_button, ids);

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder 1"));
  layer4 = require_layer_item(*layer_list, QStringLiteral("Layer 4"));
  layer3 = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  CHECK(layer_list->row(folder_item) == 0);
  CHECK(layer_list->row(layer4) == 1);
  CHECK(layer_list->row(layer3) == 2);
  CHECK(folder_item->data(patchy::ui::kLayerDepthRole).toInt() == 0);
  CHECK(layer4->data(patchy::ui::kLayerDepthRole).toInt() == 1);
  CHECK(layer3->data(patchy::ui::kLayerDepthRole).toInt() == 1);
}

void ui_layer_action_buttons_accept_multiselect_drops() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* new_button = window.findChild<QPushButton*>(QStringLiteral("layerNewButton"));
  auto* duplicate_button = window.findChild<QPushButton*>(QStringLiteral("layerDuplicateButton"));
  auto* delete_button = window.findChild<QPushButton*>(QStringLiteral("layerDeleteButton"));
  CHECK(layer_list != nullptr);
  CHECK(new_button != nullptr);
  CHECK(duplicate_button != nullptr);
  CHECK(delete_button != nullptr);

  require_action(window, "layerNewAction")->trigger();
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  auto* layer3 = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  auto* layer4 = require_layer_item(*layer_list, QStringLiteral("Layer 4"));
  const std::vector<patchy::LayerId> ids{
      static_cast<patchy::LayerId>(layer4->data(patchy::ui::kLayerIdRole).toULongLong()),
      static_cast<patchy::LayerId>(layer3->data(patchy::ui::kLayerIdRole).toULongLong())};
  const auto count_before = layer_list->count();

  send_layer_button_drop(*new_button, ids);
  CHECK(layer_list->count() == count_before + 2);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 4 copy")) != nullptr);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 3 copy")) != nullptr);

  send_layer_button_drop(*duplicate_button, ids);
  CHECK(layer_list->count() == count_before + 4);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 4 copy 2")) != nullptr);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 3 copy 2")) != nullptr);

  send_layer_button_drop(*delete_button, ids);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Layer 4")) == nullptr);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Layer 3")) == nullptr);
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 4")) != nullptr);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Layer 3")) != nullptr);
}

// The Layers panel footer's Add Layer Mask button: enabled only for exactly
// one selected layer that can take a new mask, and it adds the mask.
void ui_layer_add_mask_button_tracks_selection_and_adds_mask() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* mask_button = window.findChild<QPushButton*>(QStringLiteral("layerAddMaskButton"));
  CHECK(layer_list != nullptr);
  CHECK(mask_button != nullptr);
  CHECK(!mask_button->toolTip().isEmpty());

  require_action(window, "layerNewAction")->trigger();
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  auto* layer3 = require_layer_item(*layer_list, QStringLiteral("Layer 3"));
  auto* layer4 = require_layer_item(*layer_list, QStringLiteral("Layer 4"));
  const auto layer4_id = static_cast<patchy::LayerId>(layer4->data(patchy::ui::kLayerIdRole).toULongLong());

  // One selected pixel layer without a mask: enabled.
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer4);
  layer4->setSelected(true);
  QApplication::processEvents();
  CHECK(mask_button->isEnabled());

  // Two selected layers: enabled, and one click masks both in one undo step (local-029).
  const auto layer3_id = static_cast<patchy::LayerId>(layer3->data(patchy::ui::kLayerIdRole).toULongLong());
  layer3->setSelected(true);
  QApplication::processEvents();
  CHECK(mask_button->isEnabled());
  mask_button->click();
  QApplication::processEvents();
  {
    const auto& both = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
    CHECK(both.find_layer(layer3_id) != nullptr && both.find_layer(layer3_id)->mask().has_value());
    CHECK(both.find_layer(layer4_id) != nullptr && both.find_layer(layer4_id)->mask().has_value());
    CHECK(!mask_button->isEnabled());
    patchy::ui::MainWindowTestAccess::undo(window);
    QApplication::processEvents();
    CHECK(!both.find_layer(layer3_id)->mask().has_value());
    CHECK(!both.find_layer(layer4_id)->mask().has_value());
  }

  layer_list->clearSelection();
  layer4 = require_layer_item(*layer_list, QStringLiteral("Layer 4"));
  layer_list->setCurrentItem(layer4);
  layer4->setSelected(true);
  QApplication::processEvents();
  CHECK(mask_button->isEnabled());

  mask_button->click();
  QApplication::processEvents();
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto* masked = doc.find_layer(layer4_id);
  CHECK(masked != nullptr && masked->mask().has_value());
  // The layer has its mask now, so there is nothing left to add.
  CHECK(!mask_button->isEnabled());

  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(doc.find_layer(layer4_id) != nullptr && !doc.find_layer(layer4_id)->mask().has_value());
  CHECK(mask_button->isEnabled());

  // A pixel-locked layer cannot take a mask.
  auto* lock_all = window.findChild<QToolButton*>(QStringLiteral("layerLockAllButton"));
  CHECK(lock_all != nullptr);
  lock_all->click();
  QApplication::processEvents();
  CHECK(!mask_button->isEnabled());
}

// GitHub issue 400: Alt-click on the footer's Add Layer Mask button adds a hide-all mask, or
// with a selection a mask that hides the selection; a plain click still reveals. One undo step.
void ui_layer_add_mask_button_alt_click_hides_all_or_selection() {
  using Access = patchy::ui::MainWindowTestAccess;
  patchy::Document document(40, 30, patchy::PixelFormat::rgba8());
  const auto layer_id =
      document.add_pixel_layer("Paint", solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(220, 90, 40))).id();
  document.set_active_layer(layer_id);
  auto&& [window, fixture_canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Alt Mask"));
  QApplication::processEvents();
  auto* mask_button = window.findChild<QPushButton*>(QStringLiteral("layerAddMaskButton"));
  CHECK(mask_button != nullptr);
  if (mask_button == nullptr) {
    return;
  }
  const auto& doc = std::as_const(Access::document(window));
  const auto mask_value = [&doc, layer_id](int x, int y) {
    const auto& mask = *doc.find_layer(layer_id)->mask();
    const auto local_x = x - mask.bounds.x;
    const auto local_y = y - mask.bounds.y;
    if (local_x < 0 || local_y < 0 || local_x >= mask.pixels.width() || local_y >= mask.pixels.height()) {
      return static_cast<int>(mask.default_color);
    }
    return static_cast<int>(std::lround(patchy::coverage_at(mask.pixels, local_x, local_y) * 255.0F));
  };
  const auto has_mask = [&doc, layer_id] {
    const auto* layer = doc.find_layer(layer_id);
    return layer != nullptr && layer->mask().has_value();
  };
  CHECK(mask_button->isEnabled());

  // Alt-click, no selection: hide all.
  const auto history = Access::active_session_undo_depth(window);
  QTest::mouseClick(mask_button, Qt::LeftButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(has_mask());
  CHECK(Access::active_session_undo_depth(window) == history + 1);
  if (has_mask()) {
    CHECK(doc.find_layer(layer_id)->mask()->default_color == 0);
    CHECK(mask_value(0, 0) == 0 && mask_value(20, 15) == 0 && mask_value(39, 29) == 0);
  }
  Access::undo(window);
  QApplication::processEvents();
  CHECK(!has_mask());

  // A plain click after it reveals all, as before.
  QTest::mouseClick(mask_button, Qt::LeftButton, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(has_mask());
  if (has_mask()) {
    CHECK(doc.find_layer(layer_id)->mask()->default_color == 255);
    CHECK(mask_value(0, 0) == 255 && mask_value(20, 15) == 255);
  }
  Access::undo(window);
  QApplication::processEvents();
  CHECK(!has_mask());

  // Alt-click with a selection: the selection is hidden, the rest revealed.
  patchy::PixelBuffer coverage(doc.width(), doc.height(), patchy::PixelFormat::gray8());
  coverage.clear(0);
  const QRect selected(10, 8, 12, 9);
  for (int y = selected.top(); y <= selected.bottom(); ++y) {
    std::memset(coverage.pixel(selected.left(), y), 255, static_cast<std::size_t>(selected.width()));
  }
  require_canvas(window)->apply_grayscale_to_selection(coverage);
  QApplication::processEvents();
  QTest::mouseClick(mask_button, Qt::LeftButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(has_mask());
  if (has_mask()) {
    CHECK(mask_value(15, 12) == 0 && mask_value(10, 8) == 0 && mask_value(21, 16) == 0);
    CHECK(mask_value(9, 8) == 255 && mask_value(22, 16) == 255 && mask_value(0, 0) == 255 &&
          mask_value(39, 29) == 255);
  }
}

// GitHub issue 447: Ctrl-click (Command-click on macOS) on Add Layer Mask adds a vector mask,
// Ctrl+Alt a hide-all one; plain and Alt clicks still add raster masks. The tooltip says so.
void ui_layer_add_mask_button_ctrl_click_adds_vector_mask() {
  using Access = patchy::ui::MainWindowTestAccess;
  patchy::Document document(40, 30, patchy::PixelFormat::rgba8());
  const auto layer_id =
      document.add_pixel_layer("Paint", solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(220, 90, 40))).id();
  document.set_active_layer(layer_id);
  auto&& [window, fixture_canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Mask"));
  QApplication::processEvents();
  auto* mask_button = window.findChild<QPushButton*>(QStringLiteral("layerAddMaskButton"));
  CHECK(mask_button != nullptr);
  if (mask_button == nullptr) {
    return;
  }
  CHECK(mask_button->toolTip().startsWith(QStringLiteral("Add Layer Mask\n")));
  CHECK(mask_button->toolTip().contains(
      patchy::ui::resolve_modifier_names(QStringLiteral("%CTRL%-click to add a vector mask"))));
  CHECK(mask_button->toolTip().contains(
      patchy::ui::resolve_modifier_names(QStringLiteral("%ALT%-click to hide the layer or the selection"))));
  const auto& doc = std::as_const(Access::document(window));
  const auto layer = [&doc, layer_id] { return doc.find_layer(layer_id); };
  const auto click = [&](Qt::KeyboardModifiers modifiers) {
    QTest::mouseClick(mask_button, Qt::LeftButton, modifiers);
    QApplication::processEvents();
  };
  const auto undo = [&] {
    Access::undo(window);
    QApplication::processEvents();
    CHECK(layer()->vector_mask() == nullptr && !layer()->mask().has_value());
  };
  CHECK(mask_button->isEnabled());
  const auto history = Access::active_session_undo_depth(window);

  // Ctrl-click: a reveal-all vector mask, one undo step, no raster mask.
  click(Qt::ControlModifier);
  CHECK(layer()->vector_mask() != nullptr && !layer()->vector_mask()->inverted);
  CHECK(!layer()->mask().has_value());
  CHECK(Access::active_session_undo_depth(window) == history + 1);
  undo();

  // Ctrl+Alt-click: a hide-all vector mask.
  click(Qt::ControlModifier | Qt::AltModifier);
  CHECK(layer()->vector_mask() != nullptr && layer()->vector_mask()->inverted);
  CHECK(!layer()->mask().has_value());
  undo();

  // A plain click still adds a reveal-all layer mask, Alt-click a hide-all one.
  click(Qt::NoModifier);
  CHECK(layer()->mask().has_value() && layer()->mask()->default_color == 255);
  CHECK(layer()->vector_mask() == nullptr);
  undo();
  click(Qt::AltModifier);
  CHECK(layer()->mask().has_value() && layer()->mask()->default_color == 0);
  CHECK(layer()->vector_mask() == nullptr);
}

// The Layers panel with a footer button's menu open, drawn where Qt places it at the bottom of
// a window: above the button.
QImage layer_footer_menu_shot(QWidget& panel, QToolButton& button, QMenu& menu) {
  menu.popup(button.mapToGlobal(QPoint(0, button.height())));
  QApplication::processEvents();
  CHECK(menu.isVisible());
  const auto panel_image = panel.grab().toImage();
  const auto menu_image = menu.grab().toImage();
  menu.hide();
  QApplication::processEvents();
  const QRect button_rect(button.mapTo(&panel, QPoint()), button.size());
  const auto ratio = panel_image.devicePixelRatio();
  const auto menu_size = (QSizeF(menu_image.size()) / menu_image.devicePixelRatio()).toSize();
  const auto menu_top = button_rect.top() - menu_size.height();
  const auto lift = std::max(0, -menu_top);
  const QSize composed_size(std::max(panel.width(), button_rect.left() + menu_size.width()), panel.height() + lift);
  QImage composed((QSizeF(composed_size) * ratio).toSize(), QImage::Format_ARGB32_Premultiplied);
  composed.setDevicePixelRatio(ratio);
  composed.fill(panel_image.pixelColor(0, 0));
  {
    QPainter painter(&composed);
    painter.drawImage(QPoint(0, lift), panel_image);
    painter.drawImage(QPoint(button_rect.left(), menu_top + lift), menu_image);
  }
  return composed;
}

// GitHub issue 94: the Layers panel footer's Layer Styles button. Its menu holds
// Edit Layer Styles... and every effect in the dialog's own order, and it is
// enabled while a selected layer can take styles (not locked).
void ui_layer_styles_button_tracks_selection_and_lists_effects() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Badge", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(220, 90, 40)));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Styles Button"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* styles_button = window.findChild<QToolButton*>(QStringLiteral("layerStylesButton"));
  CHECK(layer_list != nullptr);
  CHECK(styles_button != nullptr);
  CHECK(!styles_button->toolTip().isEmpty());
  CHECK(!styles_button->icon().isNull());
  CHECK(styles_button->property("layerActionButton").toBool());
  CHECK(styles_button->popupMode() == QToolButton::InstantPopup);
  CHECK(styles_button->focusPolicy() == Qt::NoFocus);

  auto* menu = styles_button->menu();
  CHECK(menu != nullptr);
  CHECK(menu->objectName() == QStringLiteral("layerStylesButtonMenu"));
  const auto actions = menu->actions();
  const std::array<std::pair<const char*, const char*>, 10> effects{{
      {"layerStylesBevelEmbossAction", "Bevel && Emboss..."},
      {"layerStylesStrokeAction", "Stroke..."},
      {"layerStylesInnerShadowAction", "Inner Shadow..."},
      {"layerStylesInnerGlowAction", "Inner Glow..."},
      {"layerStylesSatinAction", "Satin..."},
      {"layerStylesColorOverlayAction", "Color Overlay..."},
      {"layerStylesGradientOverlayAction", "Gradient Overlay..."},
      {"layerStylesPatternOverlayAction", "Pattern Overlay..."},
      {"layerStylesOuterGlowAction", "Outer Glow..."},
      {"layerStylesDropShadowAction", "Drop Shadow..."},
  }};
  CHECK(actions.size() == static_cast<qsizetype>(effects.size() + 4));
  // GitHub issue 756: the saved and imported styles first, the Layer > Layer Style action.
  CHECK(actions[0] == require_action(window, "layerStylePresetsAction"));
  CHECK(actions[0]->text() == QStringLiteral("Style Presets..."));
  CHECK(actions[1]->isSeparator());
  // Then the full dialog, through the same action as Layer > Edit Layer Styles...
  CHECK(actions[2] == require_action(window, "layerBlendingOptionsAction"));
  CHECK(actions[3]->isSeparator());
  for (std::size_t index = 0; index < effects.size(); ++index) {
    const auto* action = actions[static_cast<qsizetype>(index + 4)];
    CHECK(action->objectName() == QLatin1String(effects[index].first));
    CHECK(action->text() == QLatin1String(effects[index].second));
  }

  // The active layer can take styles.
  auto* badge = require_layer_item(*layer_list, QStringLiteral("Badge"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(badge);
  badge->setSelected(true);
  QApplication::processEvents();
  CHECK(styles_button->isEnabled());

  // The footer with its menu open: the issue's AFTER picture.
  auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
  CHECK(panel != nullptr);
  save_image_artifact("ui_layer_styles_button_menu", layer_footer_menu_shot(*panel, *styles_button, *menu));

  // Two selected layers still take styles together.
  require_layer_item(*layer_list, QStringLiteral("Background"))->setSelected(true);
  QApplication::processEvents();
  CHECK(styles_button->isEnabled());

  // A locked layer cannot.
  layer_list->clearSelection();
  badge = require_layer_item(*layer_list, QStringLiteral("Badge"));
  layer_list->setCurrentItem(badge);
  badge->setSelected(true);
  QApplication::processEvents();
  auto* lock_all = window.findChild<QToolButton*>(QStringLiteral("layerLockAllButton"));
  CHECK(lock_all != nullptr);
  lock_all->click();
  QApplication::processEvents();
  CHECK(!styles_button->isEnabled());
  lock_all->click();
  QApplication::processEvents();
  CHECK(styles_button->isEnabled());
}

// GitHub issue 803: every entry of the Layers panel's New Fill or Adjustment Layer and Layer
// Styles menus has an icon. A fill entry shows a tile filled the way its layer will be, an
// adjustment entry the symbol its layer's thumbnail shows, a style entry a mark of Patchy's own
// that follows the theme. Layer > New Fill Layer and Layer > New Adjustment Layer carry the same
// icons (shown there on every platform but macOS, whose menu bar stays without icons).
void ui_layer_panel_button_menus_show_icons() {
  ColorSchemeRestorer restore_scheme(patchy::ui::ColorSchemePreference::Dark);
  patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Badge", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(220, 90, 40)));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Menu Icons"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
  auto* adjustment_button = window.findChild<QToolButton*>(QStringLiteral("layerNewAdjustmentButton"));
  auto* styles_button = window.findChild<QToolButton*>(QStringLiteral("layerStylesButton"));
  CHECK(layer_list != nullptr);
  CHECK(panel != nullptr);
  CHECK(adjustment_button != nullptr);
  CHECK(styles_button != nullptr);
  auto* adjustment_menu = adjustment_button->menu();
  auto* styles_menu = styles_button->menu();
  CHECK(adjustment_menu != nullptr);
  CHECK(styles_menu != nullptr);
  auto* badge = require_layer_item(*layer_list, QStringLiteral("Badge"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(badge);
  badge->setSelected(true);
  QApplication::processEvents();
  CHECK(styles_button->isEnabled());

  // Both menus open in both themes: the issue's pictures.
  for (const auto preference : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(preference);
    const std::string label = preference == patchy::ui::ColorSchemePreference::Light ? "light" : "dark";
    save_image_artifact("ui_layer_menu_icons_803_adjustments_" + label,
                        layer_footer_menu_shot(*panel, *adjustment_button, *adjustment_menu));
    save_image_artifact("ui_layer_menu_icons_803_styles_" + label,
                        layer_footer_menu_shot(*panel, *styles_button, *styles_menu));
    // Layer > New Adjustment Layer, the menu bar's own submenu.
    auto* menu_bar_menu =
        qobject_cast<QMenu*>(require_action(window, "layerNewLevelsAdjustmentAction")->parent());
    CHECK(menu_bar_menu != nullptr);
    menu_bar_menu->popup(window.mapToGlobal(QPoint(40, 60)));
    QApplication::processEvents();
    CHECK(menu_bar_menu->isVisible());
    save_image_artifact("ui_layer_menu_icons_803_menu_bar_adjustments_" + label, menu_bar_menu->grab().toImage());
    menu_bar_menu->hide();
    QApplication::processEvents();
  }
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);

  const auto entries_of = [](const QMenu& menu) {
    QList<QAction*> entries;
    for (auto* action : menu.actions()) {
      if (!action->isSeparator()) {
        entries.push_back(action);
      }
    }
    return entries;
  };
  const auto icon_image = [](const QAction* action, QIcon::Mode mode = QIcon::Normal, qreal ratio = 1.0) {
    return action->icon().pixmap(QSize(16, 16), ratio, mode).toImage().convertToFormat(QImage::Format_ARGB32);
  };
  const auto inked_pixels = [](const QImage& image) {
    int inked = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        inked += qAlpha(image.pixel(x, y)) > 60 ? 1 : 0;
      }
    }
    return inked;
  };
  const auto check_entries_have_distinct_icons = [&](const QList<QAction*>& entries) {
    for (qsizetype index = 0; index < entries.size(); ++index) {
      const auto* action = entries[index];
      CHECK(!action->icon().isNull());
      const auto image = icon_image(action);
      CHECK(image.size() == QSize(16, 16));
      // A mark with some body, not a stray dot.
      CHECK(inked_pixels(image) >= 30);
      // Sharp on a scaled screen: drawn at the device size, not stretched.
      const auto doubled = action->icon().pixmap(QSize(16, 16), 2.0);
      CHECK(doubled.size() == QSize(32, 32));
      CHECK(qFuzzyCompare(doubled.devicePixelRatio(), 2.0));
      // A disabled entry's icon looks disabled.
      CHECK(icon_image(action, QIcon::Disabled) != image);
      for (qsizetype other = index + 1; other < entries.size(); ++other) {
        CHECK(icon_image(entries[other]) != image);
      }
    }
  };

  // The fill layers, a separator, then the adjustments, each with its own icon, always shown.
  const auto adjustment_entries = entries_of(*adjustment_menu);
  const std::array<const char*, 21> menu_bar_names{
      "layerNewSolidColorFillAction",          "layerNewGradientFillAction",
      "layerNewPatternFillAction",             "layerNewBrightnessContrastAdjustmentAction",
      "layerNewLevelsAdjustmentAction",        "layerNewCurvesAdjustmentAction",
      "layerNewHueSaturationAdjustmentAction", "layerNewColorBalanceAdjustmentAction",
      "layerNewInvertAdjustmentAction",        "layerNewPosterizeAdjustmentAction",
      "layerNewThresholdAdjustmentAction",     "layerNewExposureAdjustmentAction",
      "layerNewVibranceAdjustmentAction",      "layerNewChannelMixerAdjustmentAction",
      "layerNewPhotoFilterAdjustmentAction",   "layerNewGradientMapAdjustmentAction",
      "layerNewBlackWhiteAdjustmentAction",    "layerNewColorLookupAdjustmentAction",
      "layerNewSelectiveColorAdjustmentAction", "layerNewClarityAdjustmentAction",
      "layerNewGrainAdjustmentAction"};
  CHECK(adjustment_entries.size() == static_cast<qsizetype>(menu_bar_names.size()));
  check_entries_have_distinct_icons(adjustment_entries);
  for (qsizetype index = 0; index < adjustment_entries.size(); ++index) {
    CHECK(adjustment_entries[index]->isIconVisibleInMenu());
    // Layer > New Fill Layer and Layer > New Adjustment Layer: the same entry, the same icon.
    auto* menu_bar_action = require_action(window, menu_bar_names[static_cast<std::size_t>(index)]);
    CHECK(menu_bar_action->text() == adjustment_entries[index]->text());
    CHECK(!menu_bar_action->icon().isNull());
    CHECK(icon_image(menu_bar_action) == icon_image(adjustment_entries[index]));
#ifdef Q_OS_MACOS
    CHECK(!menu_bar_action->isIconVisibleInMenu());
#else
    CHECK(menu_bar_action->isIconVisibleInMenu());
#endif
  }
  // The rest of the menu bar still lists its commands without icons.
  CHECK(!require_action(window, "layerRasterizeAction")->isIconVisibleInMenu());
  CHECK(!require_action(window, "layerStylePresetsAction")->isIconVisibleInMenu());

  // Style Presets..., Edit Layer Styles... and the ten effects.
  const auto style_entries = entries_of(*styles_menu);
  CHECK(style_entries.size() == 12);
  check_entries_have_distinct_icons(style_entries);
  auto* presets_action = require_action(window, "layerStylePresetsAction");
  auto* blending_action = require_action(window, "layerBlendingOptionsAction");
  CHECK(style_entries[0] == presets_action);
  CHECK(style_entries[1] == blending_action);
  for (qsizetype index = 2; index < style_entries.size(); ++index) {
    CHECK(style_entries[index]->isIconVisibleInMenu());
  }
  // The two shared actions show their icons while this menu is open, also after another menu
  // hid them (the row menu hides Edit Layer Styles...'s), and get their setting back when it
  // closes.
  CHECK(!presets_action->isIconVisibleInMenu());
  blending_action->setIconVisibleInMenu(false);
  styles_menu->popup(styles_button->mapToGlobal(QPoint(0, styles_button->height())));
  QApplication::processEvents();
  CHECK(styles_menu->isVisible());
  CHECK(presets_action->isIconVisibleInMenu());
  CHECK(blending_action->isIconVisibleInMenu());
  styles_menu->hide();
  QApplication::processEvents();
  CHECK(!presets_action->isIconVisibleInMenu());
  CHECK(!blending_action->isIconVisibleInMenu());

  // The style and fill icons are drawn from theme roles when painted: a theme change redraws
  // them with no setIcon call.
  QList<QAction*> themed_entries = style_entries;
  themed_entries.removeAll(blending_action);
  themed_entries.append(adjustment_entries.mid(0, 3));
  QList<QImage> dark_images;
  for (const auto* action : themed_entries) {
    dark_images.push_back(icon_image(action));
  }
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Light);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light);
  const auto ink = patchy::ui::theme().icon_ink;
  for (qsizetype index = 0; index < themed_entries.size(); ++index) {
    const auto light_image = icon_image(themed_entries[index]);
    CHECK(light_image != dark_images[index]);
    CHECK(inked_pixels(light_image) >= 30);
  }
  // In Light the marks are dark ink: the Drop Shadow chip's middle is the theme's icon ink.
  const auto drop_shadow = icon_image(require_action(window, "layerStylesDropShadowAction"));
  const QColor chip = drop_shadow.pixelColor(5, 5);
  CHECK(std::abs(chip.red() - ink.red()) <= 2);
  CHECK(std::abs(chip.green() - ink.green()) <= 2);
  CHECK(std::abs(chip.blue() - ink.blue()) <= 2);
}

// GitHub issue 94: an effect entry in the footer's Layer Styles menu opens the
// one Layer Style dialog on that effect, turned on; OK keeps it, Cancel leaves
// the layer as it was, and an existing turned-off effect is turned on rather
// than duplicated.
// GitHub issue 354: every button in a panel footer (Layers, Channels, Paths) is flat at
// rest, like the Layers footer's adjustment and styles QToolButtons, and shows its outline
// only on hover. Saves each footer at rest over the same footer with one button hovered,
// Dark and Light, for the issue's pictures.
void ui_panel_footer_buttons_outline_only_on_hover() {
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restore(scheme);
    const std::string scheme_name = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    document.add_pixel_layer("Layer 1", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(220, 90, 40)));
    auto&& [window, canvas] = ShownWindowFixture{};
    window.add_document_session(std::move(document), QStringLiteral("Footer Buttons"));
    QApplication::processEvents();

    const auto check_footer = [&](const char* bar_name, QWidget* bar, const char* property, int expected_count,
                                  const QString& hover_name) {
      CHECK(bar != nullptr);
      if (bar == nullptr) {
        return;
      }
      std::vector<QAbstractButton*> buttons;
      QRect footer_rect;
      for (auto* button : bar->findChildren<QAbstractButton*>()) {
        if (button->property(property).toBool() && button->isVisibleTo(bar)) {
          buttons.push_back(button);
          footer_rect |= QRect(button->mapTo(bar, QPoint()), button->size());
        }
      }
      CHECK(static_cast<int>(buttons.size()) == expected_count);
      auto* hovered_button = bar->findChild<QAbstractButton*>(hover_name);
      CHECK(hovered_button != nullptr);
      if (buttons.empty() || hovered_button == nullptr) {
        return;
      }
      footer_rect = footer_rect.adjusted(-4, -4, 4, 4).intersected(bar->rect());
      const auto rest = bar->grab(footer_rect).toImage();
      // The hovered look, drawn by the button's own (style sheet) style with the
      // mouse-over state set: a pointer simulated offscreen does not reliably reach the
      // button once earlier tests have run.
      const auto paint_hovered = [&](QImage& image) {
        QPainter painter(&image);
        painter.translate(hovered_button->mapTo(bar, QPoint()) - footer_rect.topLeft());
        painter.setClipRect(hovered_button->rect());
        painter.fillRect(hovered_button->rect(), image.pixelColor(QPoint(0, 0)));
        auto* style = hovered_button->style();
        if (auto* tool_button = qobject_cast<QToolButton*>(hovered_button); tool_button != nullptr) {
          QStyleOptionToolButton option;
          option.initFrom(tool_button);
          option.state |= QStyle::State_MouseOver | QStyle::State_Raised;
          option.subControls = QStyle::SC_ToolButton;
          option.icon = tool_button->icon();
          option.iconSize = tool_button->iconSize();
          option.toolButtonStyle = tool_button->toolButtonStyle();
          style->drawComplexControl(QStyle::CC_ToolButton, &option, &painter, tool_button);
        } else {
          QStyleOptionButton option;
          option.initFrom(hovered_button);
          option.state |= QStyle::State_MouseOver | QStyle::State_Raised;
          option.icon = hovered_button->icon();
          option.iconSize = hovered_button->iconSize();
          style->drawControl(QStyle::CE_PushButton, &option, &painter, hovered_button);
        }
      };
      auto hovered = rest.copy();
      hovered.setDevicePixelRatio(rest.devicePixelRatio());
      paint_hovered(hovered);

      const auto ratio = rest.devicePixelRatio();
      QImage composed(QSize(rest.width(), rest.height() * 2), QImage::Format_ARGB32_Premultiplied);
      composed.setDevicePixelRatio(ratio);
      {
        QPainter painter(&composed);
        painter.drawImage(QPoint(0, 0), rest);
        painter.drawImage(QPointF(0, rest.height() / ratio), hovered);
      }
      save_image_artifact(std::string("ui_issue_354_") + bar_name + "_footer_" + scheme_name, composed);

      // The left border column of a button against the panel just beside it.
      const auto pixel_at = [&](const QImage& image, QPoint bar_point) {
        const auto local = bar_point - footer_rect.topLeft();
        return image.pixelColor(QPoint(static_cast<int>(local.x() * ratio), static_cast<int>(local.y() * ratio)));
      };
      for (auto* button : buttons) {
        const auto edge = button->mapTo(bar, QPoint(0, button->height() / 2));
        const auto beside = edge - QPoint(2, 0);
        if (!footer_rect.contains(beside)) {
          continue;
        }
        const auto edge_color = pixel_at(rest, edge);
        const auto beside_color = pixel_at(rest, beside);
        if (edge_color != beside_color) {
          std::fprintf(stderr, "  %s %s at rest: edge %s, beside %s\n", bar_name, qPrintable(button->objectName()),
                       qPrintable(edge_color.name()), qPrintable(beside_color.name()));
        }
        CHECK(edge_color == beside_color);
      }
      const auto hover_edge = hovered_button->mapTo(bar, QPoint(0, hovered_button->height() / 2));
      if (pixel_at(hovered, hover_edge) == pixel_at(rest, hover_edge)) {
        std::fprintf(stderr, "  %s hovered edge unchanged: %s\n", bar_name,
                     qPrintable(pixel_at(hovered, hover_edge).name()));
      }
      CHECK(pixel_at(hovered, hover_edge) != pixel_at(rest, hover_edge));
    };

    auto* layers_panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
    check_footer("layers", layers_panel, "layerActionButton", 8, QStringLiteral("layerNewButton"));
    check_footer("channels", window.findChild<QWidget*>(QStringLiteral("channelActionBar")), "channelActionButton", 6,
                 QStringLiteral("channelNewButton"));
    check_footer("paths", window.findChild<QWidget*>(QStringLiteral("pathsActionBar")), "channelActionButton", 6,
                 QStringLiteral("pathsNewButton"));
  }
}

void ui_layer_styles_menu_entry_opens_dialog_on_effect() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Badge", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(220, 90, 40)));
  const auto badge_id = document.layers().back().id();
  patchy::LayerStroke stroke;
  stroke.enabled = false;
  document.find_layer(badge_id)->layer_style().strokes.push_back(stroke);
  document.set_active_layer(badge_id);
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Styles Menu"));
  QApplication::processEvents();

  auto* styles_button = window.findChild<QToolButton*>(QStringLiteral("layerStylesButton"));
  CHECK(styles_button != nullptr && styles_button->menu() != nullptr);
  CHECK(styles_button->isEnabled());
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto badge_style = [&]() -> const patchy::LayerStyle& {
    const auto* layer = doc.find_layer(badge_id);
    CHECK(layer != nullptr);
    return layer->layer_style();
  };

  struct Seen {
    bool found{false};
    QString current_label;
    QString current_page;
    bool checked{false};
  };
  // Triggers a menu entry. The dialog is read, then closed before any CHECK
  // runs, so a failure can never leave it open.
  const auto run_entry = [&](const char* action_name, const char* check_name, bool accept,
                             const char* artifact = nullptr) {
    QAction* entry = nullptr;
    for (auto* action : styles_button->menu()->actions()) {
      if (action->objectName() == QLatin1String(action_name)) {
        entry = action;
      }
    }
    CHECK(entry != nullptr);
    Seen seen;
    QTimer::singleShot(0, [&seen, check_name, accept, artifact] {
      for (auto* widget : QApplication::topLevelWidgets()) {
        auto* dialog = qobject_cast<QDialog*>(widget);
        if (dialog == nullptr || dialog->objectName() != QStringLiteral("patchyLayerStyleDialog") ||
            !dialog->isVisible()) {
          continue;
        }
        seen.found = true;
        auto* categories = dialog->findChild<QListWidget*>(QStringLiteral("layerStyleCategoryList"));
        auto* stack = dialog->findChild<QStackedWidget*>(QStringLiteral("layerStyleOptionsStack"));
        if (categories != nullptr && categories->currentItem() != nullptr) {
          seen.current_label = categories->currentItem()->text();
        }
        if (stack != nullptr && stack->currentWidget() != nullptr) {
          seen.current_page = stack->currentWidget()->objectName();
        }
        if (check_name != nullptr) {
          auto* check = dialog->findChild<QCheckBox*>(QLatin1String(check_name));
          seen.checked = check != nullptr && check->isChecked();
        }
        if (artifact != nullptr) {
          QApplication::processEvents();
          save_image_artifact(artifact, dialog->grab().toImage());
        }
        if (accept) {
          dialog->accept();
        } else {
          dialog->reject();
        }
        return;
      }
    });
    entry->trigger();
    QApplication::processEvents();
    CHECK(seen.found);
    return seen;
  };

  // Drop Shadow: opens on its page, ticked; OK adds one enabled drop shadow.
  auto seen = run_entry("layerStylesDropShadowAction", "layerStyleDropShadowCategoryCheck", true);
  CHECK(seen.current_label == QStringLiteral("Drop Shadow"));
  CHECK(seen.current_page == QStringLiteral("layerStyleDropShadowPage"));
  CHECK(seen.checked);
  CHECK(badge_style().drop_shadows.size() == 1U);
  CHECK(badge_style().drop_shadows.front().enabled);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(badge_style().drop_shadows.empty());

  // Cancel leaves the turned-off stroke as it was.
  seen = run_entry("layerStylesStrokeAction", "layerStyleStrokeCategoryCheck", false);
  CHECK(seen.current_label == QStringLiteral("Stroke"));
  CHECK(seen.current_page == QStringLiteral("layerStyleStrokePage"));
  CHECK(seen.checked);
  CHECK(badge_style().strokes.size() == 1U);
  CHECK(!badge_style().strokes.front().enabled);

  // OK turns that stroke on instead of adding a second one.
  seen = run_entry("layerStylesStrokeAction", "layerStyleStrokeCategoryCheck", true);
  CHECK(seen.checked);
  CHECK(badge_style().strokes.size() == 1U);
  CHECK(badge_style().strokes.front().enabled);

  // Bevel & Emboss (not stackable) opens on its page too.
  seen = run_entry("layerStylesBevelEmbossAction", "layerStyleBevelEmbossCategoryCheck", false);
  CHECK(seen.current_page == QStringLiteral("layerStyleBevelEmbossPage"));
  CHECK(seen.checked);
  CHECK(badge_style().bevels.empty());

  // Edit Layer Styles... opens the dialog on Blending Options, nothing turned on.
  seen = run_entry("layerBlendingOptionsAction", nullptr, false);
  CHECK(seen.current_page == QStringLiteral("layerStyleBlendingPage"));

  // Style Presets... (GitHub issue 756) opens it on the saved and imported styles; Cancel
  // leaves the style as it was.
  seen = run_entry("layerStylePresetsAction", nullptr, false, "ui_layer_styles_menu_style_presets_dialog");
  CHECK(seen.current_label == QStringLiteral("Style Presets"));
  CHECK(seen.current_page == QStringLiteral("layerStyleStylesPage"));
  CHECK(badge_style().strokes.size() == 1U);
  CHECK(badge_style().drop_shadows.empty());
}

// GitHub issue 244: Layer > Color and the row's context menu label the selected
// layers (groups too) in one undo step, and a labeled row shows a strip down its
// left edge in the label's theme role, inside the row's left margin.
void ui_layer_color_labels_menu_undo_and_row_strip() {
  patchy::Document document(96, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(96, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Inside",
                                solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(40, 90, 200))));
  document.add_layer(std::move(group));
  document.add_pixel_layer("Badge", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(220, 90, 40)));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Colors"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto label_of = [&](const char* name) {
    const patchy::Layer* found = nullptr;
    const std::function<void(const std::vector<patchy::Layer>&)> walk = [&](const std::vector<patchy::Layer>& layers) {
      for (const auto& layer : layers) {
        if (layer.name() == name) {
          found = &layer;
        }
        walk(layer.children());
      }
    };
    walk(doc.layers());
    CHECK(found != nullptr);
    return found != nullptr ? found->color_label() : patchy::LayerColorLabel{0xffffU};
  };
  const auto strip_of = [&](const char* name) -> QWidget* {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(name)));
    CHECK(row != nullptr);
    return row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowColorStrip")) : nullptr;
  };
  const auto select_only = [&](std::initializer_list<const char*> names) {
    layer_list->clearSelection();
    bool first = true;
    for (const auto* name : names) {
      auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
      if (first) {
        layer_list->setCurrentItem(item);
        first = false;
      }
      item->setSelected(true);
    }
    QApplication::processEvents();
  };

  // Layer > Color: None, a separator, then the eleven colors in Photoshop's hue order (#635).
  auto* color_menu = window.findChild<QMenu*>(QStringLiteral("layerColorMenu"));
  CHECK(color_menu != nullptr);
  CHECK(color_menu->menuAction()->menuRole() == QAction::NoRole);
  const std::array<const char*, 12> names{{"layerColorNoneAction", "layerColorRedAction", "layerColorOrangeAction",
                                           "layerColorYellowAction", "layerColorGreenAction", "layerColorSeafoamAction",
                                           "layerColorBlueAction", "layerColorIndigoAction", "layerColorMagentaAction",
                                           "layerColorFuchsiaAction", "layerColorVioletAction", "layerColorGrayAction"}};
  const auto actions = color_menu->actions();
  CHECK(actions.size() == 13);
  CHECK(actions[1]->isSeparator());
  for (std::size_t index = 0; index < names.size(); ++index) {
    auto* action = actions[static_cast<qsizetype>(index == 0 ? 0 : index + 1)];
    CHECK(action->objectName() == QLatin1String(names[index]));
    CHECK(action->isCheckable());
    CHECK(action->menuRole() == QAction::NoRole);
    CHECK(index == 0 || !action->icon().isNull());
  }
  auto* red = require_action(window, "layerColorRedAction");
  auto* blue = require_action(window, "layerColorBlueAction");
  auto* none = require_action(window, "layerColorNoneAction");

  // One layer: labeled, its strip painted in the theme role, inside the margin.
  select_only({"Badge"});
  CHECK(strip_of("Badge") == nullptr);
  const auto undo_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  red->trigger();
  QApplication::processEvents();
  CHECK(label_of("Badge") == patchy::kLayerColorRed);
  CHECK(label_of("Background") == patchy::kLayerColorNone);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth + 1);
  auto* strip = strip_of("Badge");
  CHECK(strip != nullptr);
  CHECK(strip->property("layerColor").toString() == QStringLiteral("red"));
  auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Badge")));
  auto* eye = row->findChild<QWidget*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(eye != nullptr);
  CHECK(strip->x() == 0 && strip->width() <= 4 && strip->height() >= 40);
  CHECK(strip->geometry().right() < eye->mapTo(strip->parentWidget(), QPoint()).x());
  const auto row_image = row->grab().toImage();
  const auto painted = row_image.pixelColor(QPoint(1, row->height() / 2) * row_image.devicePixelRatio());
  CHECK(painted.rgb() == patchy::ui::theme().layer_color_red.rgb());
  CHECK(strip_of("Background") == nullptr);
  // The selection's label is the checked entry.
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  emit color_menu->aboutToShow();
  CHECK(red->isChecked() && !none->isChecked());

  // Undo takes the label off again; redo brings it back.
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(label_of("Badge") == patchy::kLayerColorNone);
  CHECK(strip_of("Badge") == nullptr);

  // A group and a layer together, from the row's context menu.
  select_only({"Folder", "Background"});
  bool saw_color_menu = false;
  bool saw_blue = false;
  QTimer::singleShot(0, [&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("layerContextMenu")) {
        continue;
      }
      if (auto* submenu = menu->findChild<QMenu*>(QStringLiteral("layerContextColorMenu")); submenu != nullptr) {
        saw_color_menu = true;
        saw_blue = submenu->actions().contains(blue);
      }
      menu->close();
      return;
    }
  });
  const auto context_point = layer_list->visualItemRect(require_layer_item(*layer_list, QStringLiteral("Folder"))).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  layer_list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(layer_list->viewport(), &context_event);
  QApplication::processEvents();
  CHECK(saw_color_menu);
  CHECK(saw_blue);
  select_only({"Folder", "Background"});
  blue->trigger();
  QApplication::processEvents();
  CHECK(label_of("Folder") == patchy::kLayerColorBlue);
  CHECK(label_of("Background") == patchy::kLayerColorBlue);
  CHECK(label_of("Inside") == patchy::kLayerColorNone);
  CHECK(strip_of("Folder") != nullptr && strip_of("Background") != nullptr);

  // A mixed selection checks nothing; None clears every selected label.
  select_only({"Folder", "Badge"});
  emit color_menu->aboutToShow();
  CHECK(!blue->isChecked() && !none->isChecked());
  none->trigger();
  QApplication::processEvents();
  CHECK(label_of("Folder") == patchy::kLayerColorNone);
  CHECK(label_of("Background") == patchy::kLayerColorBlue);
}

// GitHub issue 635: Photoshop 2024's Seafoam, Indigo, Magenta and Fuchsia (lclr 8 to 11) show
// as row strips in their theme roles, check in Layer > Color, and can be set; an index past
// them still shows as no color.
void ui_layer_color_labels_photoshop_2024_colors() {
  struct Entry {
    const char* name;
    patchy::LayerColorLabel label;
    const char* id;
    const char* action;
    QColor patchy::ui::ThemePalette::* role;
  };
  const std::array<Entry, 4> entries{{
      {"Seafoam", patchy::kLayerColorSeafoam, "seafoam", "layerColorSeafoamAction",
       &patchy::ui::ThemePalette::layer_color_seafoam},
      {"Indigo", patchy::kLayerColorIndigo, "indigo", "layerColorIndigoAction",
       &patchy::ui::ThemePalette::layer_color_indigo},
      {"Magenta", patchy::kLayerColorMagenta, "magenta", "layerColorMagentaAction",
       &patchy::ui::ThemePalette::layer_color_magenta},
      {"Fuchsia", patchy::kLayerColorFuchsia, "fuchsia", "layerColorFuchsiaAction",
       &patchy::ui::ThemePalette::layer_color_fuchsia},
  }};
  patchy::Document document(96, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(96, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  for (const auto& entry : entries) {
    document.add_pixel_layer(entry.name, solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(60, 60, 60)))
        .set_color_label(entry.label);
  }
  document.add_pixel_layer("Future", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(60, 60, 60)))
      .set_color_label(12U);
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Photoshop 2024 Colors"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* color_menu = window.findChild<QMenu*>(QStringLiteral("layerColorMenu"));
  CHECK(color_menu != nullptr);
  if (layer_list == nullptr || color_menu == nullptr) {
    return;
  }
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto row_of = [&](const char* name) {
    return layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(name)));
  };
  const auto label_of = [&](const char* name) {
    const auto found = std::find_if(doc.layers().begin(), doc.layers().end(),
                                    [&](const patchy::Layer& layer) { return layer.name() == name; });
    CHECK(found != doc.layers().end());
    return found != doc.layers().end() ? found->color_label() : patchy::LayerColorLabel{0xffffU};
  };
  const auto select_only = [&](const char* name) {
    layer_list->clearSelection();
    auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
    layer_list->setCurrentItem(item);
    item->setSelected(true);
    QApplication::processEvents();
  };
  for (const auto& entry : entries) {
    auto* row = row_of(entry.name);
    CHECK(row != nullptr);
    auto* strip = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowColorStrip")) : nullptr;
    CHECK(strip != nullptr);
    if (strip == nullptr) {
      continue;
    }
    CHECK(strip->property("layerColor").toString() == QLatin1String(entry.id));
    const auto row_image = row->grab().toImage();
    const auto painted = row_image.pixelColor(QPoint(1, row->height() / 2) * row_image.devicePixelRatio());
    CHECK(painted.rgb() == (patchy::ui::theme().*entry.role).rgb());
    // The menu checks the selected layer's color.
    select_only(entry.name);
    emit color_menu->aboutToShow();
    CHECK(require_action(window, entry.action)->isChecked());
    CHECK(!require_action(window, "layerColorNoneAction")->isChecked());
  }
  // An index past Fuchsia keeps its value but shows no strip and checks None.
  auto* future_row = row_of("Future");
  CHECK(future_row != nullptr &&
        future_row->findChild<QWidget*>(QStringLiteral("layerRowColorStrip")) == nullptr);
  select_only("Future");
  emit color_menu->aboutToShow();
  CHECK(require_action(window, "layerColorNoneAction")->isChecked());
  CHECK(label_of("Future") == 12U);

  // Each new action sets its label as one undo step.
  for (const auto& entry : entries) {
    select_only("Future");
    const auto undo_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
    require_action(window, entry.action)->trigger();
    QApplication::processEvents();
    CHECK(label_of("Future") == entry.label);
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth + 1);
    auto* row = row_of("Future");
    auto* strip = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowColorStrip")) : nullptr;
    CHECK(strip != nullptr && strip->property("layerColor").toString() == QLatin1String(entry.id));
  }
}

// GitHub issue 635's after shot: one layer per color in the Layers panel beside the open
// Layer > Color menu (artifacts issue635_layers_panel, issue635_color_menu, issue635_after).
void ui_layer_color_labels_issue_shots() {
  const std::array<std::pair<const char*, patchy::LayerColorLabel>, 11> layers{{
      {"Gray", patchy::kLayerColorGray},       {"Violet", patchy::kLayerColorViolet},
      {"Fuchsia", patchy::kLayerColorFuchsia}, {"Magenta", patchy::kLayerColorMagenta},
      {"Indigo", patchy::kLayerColorIndigo},   {"Blue", patchy::kLayerColorBlue},
      {"Seafoam", patchy::kLayerColorSeafoam}, {"Green", patchy::kLayerColorGreen},
      {"Yellow", patchy::kLayerColorYellow},   {"Orange", patchy::kLayerColorOrange},
      {"Red", patchy::kLayerColorRed},
  }};
  patchy::Document document(240, 160, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(240, 160, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  for (const auto& [name, label] : layers) {
    document.add_pixel_layer(name, solid_pixels(240, 160, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)))
        .set_color_label(label);
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  window.resize(1280, 1000);
  window.add_document_session(std::move(document), QStringLiteral("Layer Colors"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
  auto* color_menu = window.findChild<QMenu*>(QStringLiteral("layerColorMenu"));
  CHECK(layer_list != nullptr && panel != nullptr && color_menu != nullptr);
  if (layer_list == nullptr || panel == nullptr || color_menu == nullptr) {
    return;
  }
  layer_list->clearSelection();
  auto* item = require_layer_item(*layer_list, QStringLiteral("Indigo"));
  layer_list->setCurrentItem(item);
  item->setSelected(true);
  QApplication::processEvents();
  auto panel_image = capture_widget_artifact("issue635_layers_panel", *panel);
  color_menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  CHECK(color_menu->isVisible());
  auto menu_image = capture_widget_artifact("issue635_color_menu", *color_menu);
  color_menu->close();
  QApplication::processEvents();
  CHECK(!panel_image.isNull() && !menu_image.isNull());
  if (panel_image.isNull() || menu_image.isNull()) {
    return;
  }
  // Side by side: the menu, then the panel, on the window background.
  constexpr int kGap = 12;
  panel_image.setDevicePixelRatio(1.0);
  menu_image.setDevicePixelRatio(1.0);
  QImage sheet(menu_image.width() + panel_image.width() + kGap * 3,
               std::max(menu_image.height(), panel_image.height()) + kGap * 2, QImage::Format_ARGB32_Premultiplied);
  sheet.fill(patchy::ui::theme().window_bg);
  QPainter painter(&sheet);
  painter.drawImage(kGap, kGap, menu_image);
  painter.drawImage(menu_image.width() + kGap * 2, kGap, panel_image);
  painter.end();
  CHECK(sheet.save(QString::fromStdString((std::filesystem::path("test-artifacts") / "issue635_after.png").string())));
}

// GitHub issue 276: a right-click on a row's eye opens Photoshop's short color menu (None,
// then the eleven colors: the Layer > Color actions) instead of the layer menu. It labels
// the selected layers in one undo step; an unselected row's eye selects that row first.
void ui_layer_eye_right_click_opens_color_menu() {
  patchy::Document document(96, 64, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Base", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Middle", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(40, 90, 200)));
  document.add_pixel_layer("Top", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(220, 90, 40)));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Colors"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto label_of = [&](const char* name) {
    for (const auto& layer : doc.layers()) {
      if (layer.name() == name) {
        return layer.color_label();
      }
    }
    CHECK(false);
    return patchy::LayerColorLabel{0xffffU};
  };
  const auto select_only = [&](std::initializer_list<const char*> names) {
    layer_list->clearSelection();
    bool first = true;
    for (const auto* name : names) {
      auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
      if (first) {
        layer_list->setCurrentItem(item);
        first = false;
      }
      item->setSelected(true);
    }
    QApplication::processEvents();
  };
  // Right-clicks the eye of `row_name` and picks `pick` (an action objectName) from the menu
  // that opens; returns that menu's objectName and its action names.
  const auto right_click_eye = [&](const char* row_name, const char* pick) {
    std::pair<QString, QStringList> seen;
    QTimer::singleShot(0, [&seen, pick] {
      for (auto* widget : QApplication::topLevelWidgets()) {
        auto* menu = qobject_cast<QMenu*>(widget);
        if (menu == nullptr || !menu->isVisible()) {
          continue;
        }
        seen.first = menu->objectName();
        QAction* chosen = nullptr;
        for (auto* action : menu->actions()) {
          seen.second.push_back(action->isSeparator() ? QStringLiteral("-") : action->objectName());
          if (action->objectName() == QLatin1String(pick)) {
            chosen = action;
          }
          if (action->objectName().startsWith(QStringLiteral("layerColor")) &&
              action->objectName() != QStringLiteral("layerColorNoneAction") &&
              (action->icon().isNull() || !action->isIconVisibleInMenu())) {
            seen.second.push_back(QStringLiteral("no swatch"));
          }
        }
        if (chosen != nullptr) {
          menu->setActiveAction(chosen);
          save_widget_artifact("issue276_eye_color_menu", *menu);
          QTest::keyClick(menu, Qt::Key_Return);
        } else {
          menu->close();
        }
        return;
      }
    });
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(row_name)));
    CHECK(row != nullptr);
    auto* eye = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerVisibilityCheck")) : nullptr;
    CHECK(eye != nullptr);
    if (eye != nullptr) {
      const auto local = eye->rect().center();
      QContextMenuEvent context_event(QContextMenuEvent::Mouse, local, eye->mapToGlobal(local));
      QApplication::sendEvent(eye, &context_event);
    }
    QApplication::processEvents();
    return seen;
  };

  select_only({"Top", "Middle"});
  const auto undo_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto seen = right_click_eye("Middle", "layerColorRedAction");
  CHECK(seen.first == QStringLiteral("layerEyeColorMenu"));
  CHECK(seen.second == (QStringList{QStringLiteral("layerEyeToggleThisAction"), QStringLiteral("layerEyeIsolateAction"),
                                    QStringLiteral("-"), QStringLiteral("layerEyeShowAllAction"),
                                    QStringLiteral("layerEyeHideAllAction"), QStringLiteral("-"),
                                    QStringLiteral("layerColorNoneAction"), QStringLiteral("-"),
                                    QStringLiteral("layerColorRedAction"), QStringLiteral("layerColorOrangeAction"),
                                    QStringLiteral("layerColorYellowAction"), QStringLiteral("layerColorGreenAction"),
                                    QStringLiteral("layerColorSeafoamAction"), QStringLiteral("layerColorBlueAction"),
                                    QStringLiteral("layerColorIndigoAction"), QStringLiteral("layerColorMagentaAction"),
                                    QStringLiteral("layerColorFuchsiaAction"), QStringLiteral("layerColorVioletAction"),
                                    QStringLiteral("layerColorGrayAction")}));
  CHECK(label_of("Top") == patchy::kLayerColorRed);
  CHECK(label_of("Middle") == patchy::kLayerColorRed);
  CHECK(label_of("Base") == patchy::kLayerColorNone);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth + 1);
  // The layers stay visible: a right-click never toggles the eye.
  CHECK(std::all_of(doc.layers().begin(), doc.layers().end(), [](const patchy::Layer& layer) { return layer.visible(); }));

  // An unselected row's eye: that row alone takes the color.
  const auto green = right_click_eye("Base", "layerColorGreenAction");
  CHECK(green.first == QStringLiteral("layerEyeColorMenu"));
  CHECK(label_of("Base") == patchy::kLayerColorGreen);
  CHECK(label_of("Top") == patchy::kLayerColorRed);
  save_widget_artifact("issue276_layers_after_eye_colors", *window.findChild<QWidget*>(QStringLiteral("layersDock")));

  // The rest of the row still opens the layer menu.
  const auto row_menu = [&] {
    QString name;
    QTimer::singleShot(0, [&name] {
      for (auto* widget : QApplication::topLevelWidgets()) {
        if (auto* menu = qobject_cast<QMenu*>(widget); menu != nullptr && menu->isVisible()) {
          name = menu->objectName();
          menu->close();
          return;
        }
      }
    });
    const auto point = layer_list->visualItemRect(require_layer_item(*layer_list, QStringLiteral("Top"))).center();
    QContextMenuEvent context_event(QContextMenuEvent::Mouse, point, layer_list->viewport()->mapToGlobal(point));
    QApplication::sendEvent(layer_list->viewport(), &context_event);
    QApplication::processEvents();
    return name;
  }();
  CHECK(row_menu == QStringLiteral("layerContextMenu"));
  // The row menu hides the shared actions' icons; the eye menu still shows its swatches.
  const auto after_row_menu = right_click_eye("Top", "layerColorNoneAction");
  CHECK(after_row_menu.first == QStringLiteral("layerEyeColorMenu"));
  CHECK(!after_row_menu.second.contains(QStringLiteral("no swatch")));
  CHECK(label_of("Top") == patchy::kLayerColorNone);
}

// GitHub issue 244: the reporter's sample in the Layers panel, Dark and Light, for
// the issue's before and after pictures, and every sample row's strip. The
// "before" pictures came from this test without the strip checks on an older build.
void ui_issue_244_sample_layers_panel_shots_if_available() {
  const auto path =
      patchy::test::local_fixtures_root() / "psd" / "issue-244" / "Test - Layer Lock.psd";
  patchy::test::skip_unless_exists(path);
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restore(scheme);
    auto&& [window, canvas] = ShownWindowFixture{};
    patchy::ui::MainWindowTestAccess::open_document_path(window, patchy::ui::to_qstring(path));
    QApplication::processEvents();
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr && layer_list->count() == 5);
    for (const auto& [name, color] : std::array<std::pair<const char*, const char*>, 5>{{
             {"Full Lock", "blue"},
             {"Transparent Pixel Lock", "red"},
             {"Lock Image Pixels", "orange"},
             {"Lock Position", "yellow"},
             {"Prevent Auto Nesting", "green"},
         }}) {
      auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(name)));
      auto* strip = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowColorStrip")) : nullptr;
      CHECK(strip != nullptr && strip->property("layerColor").toString() == QLatin1String(color));
    }
    auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
    CHECK(panel != nullptr);
    save_widget_artifact(std::string("ui_issue_244_layers_panel_") +
                             (scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light"),
                         *panel);
  }
}

// GitHub issue 246: the same sample's "Prevent Auto Nesting" layer opens with the lock. Its
// row shows the badge, the right-click Lock submenu shows the registered action checked, and
// a resave keeps lspf 0x8 for the Photoshop open check
// (test-artifacts/issue_246_sample_resaved.psd).
const patchy::Layer* top_level_layer_named(const patchy::Document& document, const char* name) {
  const auto& layers = document.layers();
  const auto found = std::find_if(layers.begin(), layers.end(),
                                  [name](const patchy::Layer& layer) { return layer.name() == name; });
  return found != layers.end() ? &*found : nullptr;
}

void ui_issue_246_sample_prevent_auto_nesting_if_available() {
  const auto path =
      patchy::test::local_fixtures_root() / "psd" / "issue-244" / "Test - Layer Lock.psd";
  patchy::test::skip_unless_exists(path);
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::open_document_path(window, patchy::ui::to_qstring(path));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 5);
  auto* item = require_layer_item(*layer_list, QStringLiteral("Prevent Auto Nesting"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(item);
  item->setSelected(true);
  QApplication::processEvents();
  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* layer = top_level_layer_named(document, "Prevent Auto Nesting");
  CHECK(layer != nullptr && patchy::layer_lock_flags(*layer) == patchy::kLayerLockArtboardAutonest);
  auto* row = layer_list->itemWidget(item);
  const auto badges = row != nullptr ? row->findChildren<QLabel*>(QStringLiteral("layerLockBadge")) : QList<QLabel*>{};
  CHECK(badges.size() == 1);
  CHECK(!badges.isEmpty() &&
        badges.front()->toolTip() == QStringLiteral("Auto-nesting into and out of artboards prevented"));
  // Not an editing lock: none of the Layers panel lock buttons is on.
  for (const char* name :
       {"layerLockTransparentButton", "layerLockPixelsButton", "layerLockPositionButton", "layerLockAllButton"}) {
    auto* button = window.findChild<QToolButton*>(QLatin1String(name));
    CHECK(button != nullptr && !button->isChecked());
  }
  auto* action = require_action(window, "layerPreventAutoNestingAction");
  CHECK(action->isChecked());
  if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
    save_widget_artifact("issue_246_layers_panel_badge", *panel);
  }

  bool saw_context_entry = false;
  bool context_entry_checked = false;
  QTimer::singleShot(0, [&] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("layerContextMenu")) {
        continue;
      }
      for (auto* lock_menu : menu->findChildren<QMenu*>()) {
        if (!lock_menu->actions().contains(action)) {
          continue;
        }
        saw_context_entry = true;
        context_entry_checked = action->isCheckable() && action->isChecked();
        lock_menu->popup(menu->geometry().topRight());
        QApplication::processEvents();
        save_widget_artifact("issue_246_context_lock_menu", *lock_menu);
        lock_menu->hide();
      }
      menu->close();
      return;
    }
  });
  const auto context_point = layer_list->visualItemRect(item).center();
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, context_point,
                                  layer_list->viewport()->mapToGlobal(context_point));
  QApplication::sendEvent(layer_list->viewport(), &context_event);
  QApplication::processEvents();
  CHECK(saw_context_entry);
  CHECK(context_entry_checked);

  // Set in Patchy on "Lock Position": the row gains the badge and the save writes 0x4 | 0x8.
  auto* position_item = require_layer_item(*layer_list, QStringLiteral("Lock Position"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(position_item);
  position_item->setSelected(true);
  QApplication::processEvents();
  CHECK(!action->isChecked());
  action->trigger();
  QApplication::processEvents();
  CHECK(action->isChecked());
  auto* position_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Lock Position")));
  CHECK(position_row != nullptr && position_row->findChildren<QLabel*>(QStringLiteral("layerLockBadge")).size() == 2);

  ensure_artifact_dir();
  const auto saved_path =
      QDir(QStringLiteral("test-artifacts")).absoluteFilePath(QStringLiteral("issue_246_sample_resaved.psd"));
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, saved_path));
  const auto saved = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(saved_path));
  const auto* saved_layer = top_level_layer_named(saved, "Prevent Auto Nesting");
  CHECK(saved_layer != nullptr && patchy::layer_lock_flags(*saved_layer) == patchy::kLayerLockArtboardAutonest);
  const auto* full = top_level_layer_named(saved, "Full Lock");
  CHECK(full != nullptr && patchy::layer_locks_all(*full) && !patchy::layer_prevents_auto_nesting(*full));
  const auto* position = top_level_layer_named(saved, "Lock Position");
  CHECK(position != nullptr &&
        patchy::layer_lock_flags(*position) == (patchy::kLayerLockPosition | patchy::kLayerLockArtboardAutonest));
}

// Photoshop saves its Background with lspf 0xd (transparency, position and Prevent
// Auto-Nesting) and shows it one lock icon: the row keeps its two lock badges and draws no
// auto-nesting badge, though the lock is kept and the action shows it (GitHub issue 246).
// Another layer with 0x8 still shows the badge.
void ui_psd_background_hides_prevent_auto_nesting_badge() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto psd_path = temp.filePath(QStringLiteral("background-0xd.psd"));
  {
    patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
    auto& background = document.add_pixel_layer(
        "Background", solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    patchy::set_layer_lock_flags(background, patchy::kLayerLockTransparentPixels);
    auto& nesting = document.add_pixel_layer("Nesting",
                                             solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(40, 90, 200)));
    patchy::set_layer_lock_flags(nesting, patchy::kLayerLockTransparentPixels);
    auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
    // Records run bottom to top: the first lspf is the Background's, the last the top layer's.
    const std::array<std::uint8_t, 8> tag{'8', 'B', 'I', 'M', 'l', 's', 'p', 'f'};
    const auto first = std::search(bytes.begin(), bytes.end(), tag.begin(), tag.end());
    const auto last = std::find_end(bytes.begin(), bytes.end(), tag.begin(), tag.end());
    CHECK(first != bytes.end() && last != bytes.end() && first != last);
    const auto write_value = [&bytes](std::vector<std::uint8_t>::iterator at, std::uint32_t value) {
      const auto offset = static_cast<std::size_t>(std::distance(bytes.begin(), at)) + 12U;
      for (std::size_t index = 0; index < 4U; ++index) {
        bytes[offset + index] = static_cast<std::uint8_t>(value >> (24U - 8U * index));
      }
    };
    write_value(first, 0xDU);
    write_value(last, 0x8U);
    QFile file(psd_path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size())) ==
          static_cast<qint64>(bytes.size()));
  }

  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 2);
  const auto badge_tips = [layer_list](const char* name) {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QLatin1String(name)));
    QStringList tips;
    if (row != nullptr) {
      for (const auto* badge : row->findChildren<QLabel*>(QStringLiteral("layerLockBadge"))) {
        tips << badge->toolTip();
      }
    }
    return tips;
  };
  // The Background's one padlock (GitHub issue 274) stands for its auto-nest bit too.
  const auto background_tips = badge_tips("Background");
  CHECK(background_tips.size() == 1);
  CHECK(background_tips.size() == 1 && background_tips.front().startsWith(QStringLiteral("Background")));
  CHECK(badge_tips("Nesting") == QStringList{QStringLiteral("Auto-nesting into and out of artboards prevented")});

  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* background = top_level_layer_named(document, "Background");
  CHECK(background != nullptr && patchy::layer_prevents_auto_nesting(*background));
  auto* item = require_layer_item(*layer_list, QStringLiteral("Background"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(item);
  item->setSelected(true);
  QApplication::processEvents();
  CHECK(require_action(window, "layerPreventAutoNestingAction")->isChecked());
  if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
    save_widget_artifact("issue_246_background_badges", *panel);
  }
}

void ui_layer_folders_expand_and_contract_children() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Nested 1",
                                   solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Nested 2",
                                   solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 80, 220))));
  document.add_layer(std::move(group));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Folder Disclosure"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto find_layer_item = [layer_list](const QString& text) -> QListWidgetItem* {
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->text() == text) {
        return layer_list->item(row);
      }
    }
    return nullptr;
  };

  CHECK(layer_list->count() == 4);
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  CHECK(folder_item->data(Qt::UserRole + 3).toBool());
  CHECK(find_layer_item(QStringLiteral("Nested 1")) != nullptr);
  CHECK(find_layer_item(QStringLiteral("Nested 2")) != nullptr);
  auto* folder_widget = layer_list->itemWidget(folder_item);
  CHECK(folder_widget != nullptr);
  auto* disclosure = folder_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
  CHECK(disclosure != nullptr);
  CHECK(disclosure->isChecked());
  CHECK(disclosure->arrowType() == Qt::DownArrow);

  disclosure->click();
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);
  CHECK(find_layer_item(QStringLiteral("Nested 1")) == nullptr);
  CHECK(find_layer_item(QStringLiteral("Nested 2")) == nullptr);
  folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  CHECK(!folder_item->data(Qt::UserRole + 3).toBool());
  folder_widget = layer_list->itemWidget(folder_item);
  CHECK(folder_widget != nullptr);
  disclosure = folder_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
  CHECK(disclosure != nullptr);
  CHECK(!disclosure->isChecked());
  CHECK(disclosure->arrowType() == Qt::RightArrow);

  disclosure->click();
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(layer_list->count() == 4);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Nested 1"))->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Nested 2"))->data(Qt::UserRole + 1).toInt() == 1);
  folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  CHECK(folder_item->data(Qt::UserRole + 3).toBool());
  save_widget_artifact("ui_layer_folder_expand_contract", window);
}

void ui_layer_folders_open_with_saved_expansion_state() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));

  patchy::Layer closed_group(document.allocate_layer_id(), "Closed Folder", patchy::LayerKind::Group);
  closed_group.metadata()[patchy::kLayerMetadataGroupExpanded] = "false";
  closed_group.add_child(patchy::Layer(document.allocate_layer_id(), "Closed Child",
                                          solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
  document.add_layer(std::move(closed_group));

  patchy::Layer open_group(document.allocate_layer_id(), "Open Folder", patchy::LayerKind::Group);
  open_group.metadata()[patchy::kLayerMetadataGroupExpanded] = "true";
  open_group.add_child(patchy::Layer(document.allocate_layer_id(), "Open Child",
                                        solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 80, 220))));
  document.add_layer(std::move(open_group));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Saved Folder State"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto find_layer_item = [layer_list](const QString& text) -> QListWidgetItem* {
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->text() == text) {
        return layer_list->item(row);
      }
    }
    return nullptr;
  };

  auto* open_item = require_layer_item(*layer_list, QStringLiteral("Open Folder"));
  auto* closed_item = require_layer_item(*layer_list, QStringLiteral("Closed Folder"));
  CHECK(open_item->data(Qt::UserRole + 3).toBool());
  CHECK(!closed_item->data(Qt::UserRole + 3).toBool());
  CHECK(find_layer_item(QStringLiteral("Open Child")) != nullptr);
  CHECK(find_layer_item(QStringLiteral("Closed Child")) == nullptr);

  auto* closed_widget = layer_list->itemWidget(closed_item);
  CHECK(closed_widget != nullptr);
  auto* closed_disclosure = closed_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
  CHECK(closed_disclosure != nullptr);
  CHECK(closed_disclosure->arrowType() == Qt::RightArrow);
  save_widget_artifact("ui_layer_folder_saved_state", window);
}

// Issue 179: opening or closing a folder is panel state, so like Photoshop it does not mark
// the document modified, but every layered save writes the folders as the panel shows them
// (PSD section divider 1 open / 2 closed, the Aseprite "collapsed" flag), a plain Save of
// the unmodified document included.
void ui_layer_folder_toggle_saves_without_marking_modified() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto psd_path = temp.filePath(QStringLiteral("folders.psd"));
  {
    patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background",
                             solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    patchy::Layer closed_group(document.allocate_layer_id(), "Closed Folder", patchy::LayerKind::Group);
    patchy::set_layer_group_expanded(closed_group, false);
    closed_group.add_child(patchy::Layer(document.allocate_layer_id(), "Closed Child",
                                         solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
    document.add_layer(std::move(closed_group));
    patchy::Layer open_group(document.allocate_layer_id(), "Open Folder", patchy::LayerKind::Group);
    open_group.add_child(patchy::Layer(document.allocate_layer_id(), "Open Child",
                                       solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 80, 220))));
    document.add_layer(std::move(open_group));
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(psd_path));
  }

  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  QApplication::processEvents();
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  // Rows are rebuilt on every toggle, so refetch the disclosure button per click.
  auto click_disclosure = [layer_list](const QString& name) {
    auto* row_widget = layer_list->itemWidget(require_layer_item(*layer_list, name));
    CHECK(row_widget != nullptr);
    auto* disclosure = row_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
    CHECK(disclosure != nullptr);
    disclosure->click();
    QApplication::processEvents();
    QApplication::processEvents();
  };
  CHECK(!require_layer_item(*layer_list, QStringLiteral("Closed Folder"))->data(Qt::UserRole + 3).toBool());
  CHECK(require_layer_item(*layer_list, QStringLiteral("Open Folder"))->data(Qt::UserRole + 3).toBool());
  click_disclosure(QStringLiteral("Closed Folder"));
  click_disclosure(QStringLiteral("Open Folder"));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Closed Folder"))->data(Qt::UserRole + 3).toBool());
  CHECK(!require_layer_item(*layer_list, QStringLiteral("Open Folder"))->data(Qt::UserRole + 3).toBool());
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));

  const auto group_expanded = [](const patchy::Document& document, const std::string& name) {
    for (const auto& layer : document.layers()) {
      if (layer.name() == name) {
        CHECK(layer.kind() == patchy::LayerKind::Group);
        return patchy::layer_group_expanded(layer);
      }
    }
    CHECK(false);
    return false;
  };
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  const auto saved = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(psd_path));
  CHECK(group_expanded(saved, "Closed Folder"));
  CHECK(!group_expanded(saved, "Open Folder"));

  const auto aseprite_path = temp.filePath(QStringLiteral("folders.aseprite"));
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, aseprite_path));
  const auto aseprite = patchy::aseprite::DocumentIo::read_file(patchy::ui::to_filesystem_path(aseprite_path));
  CHECK(group_expanded(aseprite, "Closed Folder"));
  CHECK(!group_expanded(aseprite, "Open Folder"));

  // A reopened file shows the folders as they were saved.
  auto&& [reopened, reopened_canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::open_document_path(reopened, psd_path);
  QApplication::processEvents();
  auto* reopened_list = reopened.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(reopened_list != nullptr);
  CHECK(require_layer_item(*reopened_list, QStringLiteral("Closed Folder"))->data(Qt::UserRole + 3).toBool());
  CHECK(require_layer_item(*reopened_list, QStringLiteral("Closed Child")) != nullptr);
  CHECK(!require_layer_item(*reopened_list, QStringLiteral("Open Folder"))->data(Qt::UserRole + 3).toBool());
}

// An empty folder's arrow works like any other (GitHub issue 229): a PSD's closed empty
// folder opens, an open one closes, Alt and Ctrl+Alt clicks keep their scope, and the
// state saves to PSD.
void ui_layer_empty_folder_disclosure_toggles_and_saves() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto psd_path = temp.filePath(QStringLiteral("empty-folders.psd"));
  {
    patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background",
                             solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    patchy::Layer closed_group(document.allocate_layer_id(), "Closed Empty", patchy::LayerKind::Group);
    patchy::set_layer_group_expanded(closed_group, false);
    document.add_layer(std::move(closed_group));
    document.add_layer(patchy::Layer(document.allocate_layer_id(), "Open Empty", patchy::LayerKind::Group));
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, patchy::ui::to_filesystem_path(psd_path));
  }

  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  // Rows are rebuilt on every toggle, so refetch the disclosure button per click.
  const auto disclosure_of = [layer_list](const QString& name) {
    auto* row_widget = layer_list->itemWidget(require_layer_item(*layer_list, name));
    CHECK(row_widget != nullptr);
    auto* disclosure = row_widget == nullptr
                           ? nullptr
                           : row_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
    CHECK(disclosure != nullptr);
    return disclosure;
  };
  const auto click_disclosure = [&disclosure_of](const QString& name, Qt::KeyboardModifiers modifiers) {
    auto* disclosure = disclosure_of(name);
    if (disclosure == nullptr) {
      return;
    }
    CHECK(disclosure->isEnabled());
    const auto center = disclosure->rect().center();
    send_mouse(*disclosure, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*disclosure, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
    QApplication::processEvents();
  };
  const auto collapsed = [layer_list](const QString& name) {
    return !require_layer_item(*layer_list, name)->data(patchy::ui::kLayerGroupExpandedRole).toBool();
  };

  CHECK(collapsed(QStringLiteral("Closed Empty")));
  CHECK(!collapsed(QStringLiteral("Open Empty")));
  for (const auto& name : {QStringLiteral("Closed Empty"), QStringLiteral("Open Empty")}) {
    auto* disclosure = disclosure_of(name);
    CHECK(disclosure != nullptr && disclosure->isEnabled());
  }
  CHECK(disclosure_of(QStringLiteral("Closed Empty"))->toolTip().startsWith(QStringLiteral("Expand folder")));
  CHECK(disclosure_of(QStringLiteral("Open Empty"))->toolTip().startsWith(QStringLiteral("Collapse folder")));

  click_disclosure(QStringLiteral("Closed Empty"), Qt::NoModifier);
  save_widget_artifact("issue_229_empty_folder_arrows", *layer_list);
  CHECK(!collapsed(QStringLiteral("Closed Empty")));
  CHECK(disclosure_of(QStringLiteral("Closed Empty"))->arrowType() == Qt::DownArrow);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Folder expanded"));
  click_disclosure(QStringLiteral("Open Empty"), Qt::AltModifier);
  CHECK(collapsed(QStringLiteral("Open Empty")));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Folder and nested folders collapsed"));
  // Ctrl+Alt sets every folder to the clicked empty folder's new state.
  click_disclosure(QStringLiteral("Open Empty"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(!collapsed(QStringLiteral("Open Empty")));
  CHECK(!collapsed(QStringLiteral("Closed Empty")));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("All folders expanded"));
  click_disclosure(QStringLiteral("Closed Empty"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(collapsed(QStringLiteral("Open Empty")));
  CHECK(collapsed(QStringLiteral("Closed Empty")));
  click_disclosure(QStringLiteral("Closed Empty"), Qt::NoModifier);
  CHECK(!collapsed(QStringLiteral("Closed Empty")));
  CHECK(collapsed(QStringLiteral("Open Empty")));

  const auto group_expanded = [](const patchy::Document& document, const std::string& name) {
    for (const auto& layer : document.layers()) {
      if (layer.name() == name) {
        CHECK(layer.kind() == patchy::LayerKind::Group);
        CHECK(layer.children().empty());
        return patchy::layer_group_expanded(layer);
      }
    }
    CHECK(false);
    return false;
  };
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  const auto saved = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(psd_path));
  CHECK(group_expanded(saved, "Closed Empty"));
  CHECK(!group_expanded(saved, "Open Empty"));

  auto&& [reopened, reopened_canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::open_document_path(reopened, psd_path);
  QApplication::processEvents();
  auto* reopened_list = reopened.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(reopened_list != nullptr);
  if (reopened_list != nullptr) {
    // Saved the other way round from how the file came in.
    CHECK(require_layer_item(*reopened_list, QStringLiteral("Closed Empty"))
              ->data(patchy::ui::kLayerGroupExpandedRole)
              .toBool());
    CHECK(!require_layer_item(*reopened_list, QStringLiteral("Open Empty"))
               ->data(patchy::ui::kLayerGroupExpandedRole)
               .toBool());
  }
}

void ui_layer_folder_alt_click_toggles_nested_folders() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer outer(document.allocate_layer_id(), "Outer Folder", patchy::LayerKind::Group);
  patchy::Layer inner(document.allocate_layer_id(), "Inner Folder", patchy::LayerKind::Group);
  inner.add_child(patchy::Layer(document.allocate_layer_id(), "Inner Child",
                                solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
  outer.add_child(std::move(inner));
  outer.add_child(patchy::Layer(document.allocate_layer_id(), "Outer Leaf",
                                solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 80, 220))));
  document.add_layer(std::move(outer));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Alt Click Folder Branch"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto find_layer_item = [layer_list](const QString& text) -> QListWidgetItem* {
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->text() == text) {
        return layer_list->item(row);
      }
    }
    return nullptr;
  };
  // Rows are rebuilt on every toggle, so refetch the disclosure button per click.
  auto click_disclosure = [layer_list](const QString& name, Qt::KeyboardModifiers modifiers) {
    auto* item = require_layer_item(*layer_list, name);
    auto* row_widget = layer_list->itemWidget(item);
    CHECK(row_widget != nullptr);
    auto* disclosure = row_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
    CHECK(disclosure != nullptr);
    const auto center = disclosure->rect().center();
    send_mouse(*disclosure, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*disclosure, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
    QApplication::processEvents();
  };

  CHECK(layer_list->count() == 5);

  // Alt+click collapses the folder and every folder nested inside it.
  click_disclosure(QStringLiteral("Outer Folder"), Qt::AltModifier);
  CHECK(layer_list->count() == 2);
  CHECK(find_layer_item(QStringLiteral("Inner Folder")) == nullptr);
  CHECK(window.statusBar()->currentMessage() ==
        QStringLiteral("Folder and nested folders collapsed"));

  // A plain click expands only the clicked folder; the nested one stays collapsed.
  click_disclosure(QStringLiteral("Outer Folder"), Qt::NoModifier);
  CHECK(layer_list->count() == 4);
  auto* inner_item = require_layer_item(*layer_list, QStringLiteral("Inner Folder"));
  CHECK(!inner_item->data(Qt::UserRole + 3).toBool());
  CHECK(find_layer_item(QStringLiteral("Inner Child")) == nullptr);
  CHECK(find_layer_item(QStringLiteral("Outer Leaf")) != nullptr);

  // Alt+click on the collapsed branch expands the folder and everything nested.
  click_disclosure(QStringLiteral("Outer Folder"), Qt::NoModifier);
  CHECK(layer_list->count() == 2);
  click_disclosure(QStringLiteral("Outer Folder"), Qt::AltModifier);
  CHECK(layer_list->count() == 5);
  inner_item = require_layer_item(*layer_list, QStringLiteral("Inner Folder"));
  CHECK(inner_item->data(Qt::UserRole + 3).toBool());
  CHECK(find_layer_item(QStringLiteral("Inner Child")) != nullptr);
  CHECK(window.statusBar()->currentMessage() ==
        QStringLiteral("Folder and nested folders expanded"));
  save_widget_artifact("ui_layer_folder_alt_click_nested", window);
}

// Opening and closing a folder adds and removes that folder's rows alone (the issue 859
// follow-up): every other row keeps its widget, and with it its thumbnails, and the selection and
// the scroll position stay.
void ui_layer_folder_toggle_keeps_the_other_rows() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  const auto child = [&document](const std::string& name) {
    return patchy::Layer(document.allocate_layer_id(), name,
                         solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  };
  patchy::Layer lower(document.allocate_layer_id(), "Lower", patchy::LayerKind::Group);
  for (int index = 1; index <= 4; ++index) {
    lower.add_child(child("Low " + std::to_string(index)));
  }
  document.add_layer(std::move(lower));
  patchy::Layer upper(document.allocate_layer_id(), "Upper", patchy::LayerKind::Group);
  for (int index = 1; index <= 30; ++index) {
    upper.add_child(child("Up " + std::to_string(index)));
  }
  patchy::Layer inner(document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  inner.add_child(child("Deep"));
  upper.add_child(std::move(inner));
  document.add_layer(std::move(upper));
  document.add_layer(child("Top 1"));
  document.add_layer(child("Top 2"));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Folder Toggle Rows"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  layer_list->setFixedHeight(220);
  QApplication::processEvents();

  const auto names = [layer_list] {
    QStringList listed;
    for (int row = 0; row < layer_list->count(); ++row) {
      listed << layer_list->item(row)->text();
    }
    return listed;
  };
  const auto widgets = [layer_list] {
    std::map<QString, QWidget*> found;
    for (int row = 0; row < layer_list->count(); ++row) {
      found[layer_list->item(row)->text()] = layer_list->itemWidget(layer_list->item(row));
    }
    return found;
  };
  const auto selected = [layer_list] {
    QStringList listed;
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->isSelected()) {
        listed << layer_list->item(row)->text();
      }
    }
    return listed;
  };
  const auto disclosure_of = [layer_list](const QString& name) {
    auto* row_widget = layer_list->itemWidget(require_layer_item(*layer_list, name));
    CHECK(row_widget != nullptr);
    auto* disclosure = row_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
    CHECK(disclosure != nullptr);
    return disclosure;
  };
  const auto click = [&](const QString& name, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    auto* disclosure = disclosure_of(name);
    const auto center = disclosure->rect().center();
    send_mouse(*disclosure, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*disclosure, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, modifiers);
    CHECK(process_events_until([&] {
      const auto built = widgets();
      return std::ranges::all_of(built, [](const auto& row) { return row.second != nullptr; });
    }));
    QApplication::processEvents();
  };

  const auto open_names = names();
  CHECK(open_names.size() == 41);
  QStringList upper_closed;
  for (const auto& name : open_names) {
    if (!name.startsWith(QStringLiteral("Up ")) && name != QStringLiteral("Inner") && name != QStringLiteral("Deep")) {
      upper_closed << name;
    }
  }
  const auto rebuilds = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window);

  // Two rows selected outside the folder; the folder closes and opens.
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Top 1")));
  require_layer_item(*layer_list, QStringLiteral("Top 2"))->setSelected(true);
  QApplication::processEvents();
  const QStringList two{QStringLiteral("Top 2"), QStringLiteral("Top 1")};
  CHECK(selected() == two);
  const auto widgets_before = widgets();
  click(QStringLiteral("Upper"));
  CHECK(names() == upper_closed);
  CHECK(!disclosure_of(QStringLiteral("Upper"))->isChecked());
  CHECK(disclosure_of(QStringLiteral("Upper"))->arrowType() == Qt::RightArrow);
  CHECK(disclosure_of(QStringLiteral("Upper"))->toolTip().startsWith(QStringLiteral("Expand folder")));
  CHECK(!require_layer_item(*layer_list, QStringLiteral("Upper"))->data(Qt::UserRole + 3).toBool());
  CHECK(require_layer_item(*layer_list, QStringLiteral("Upper"))->toolTip().contains(QStringLiteral("Collapsed")));
  CHECK(selected() == two);
  for (const auto& [name, widget] : widgets()) {
    CHECK(widget == widgets_before.at(name));
  }
  click(QStringLiteral("Upper"));
  CHECK(names() == open_names);
  CHECK(disclosure_of(QStringLiteral("Upper"))->isChecked());
  CHECK(disclosure_of(QStringLiteral("Upper"))->arrowType() == Qt::DownArrow);
  CHECK(!require_layer_item(*layer_list, QStringLiteral("Upper"))->toolTip().contains(QStringLiteral("Collapsed")));
  CHECK(selected() == two);
  for (const auto& [name, widget] : widgets()) {
    if (upper_closed.contains(name)) {
      CHECK(widget == widgets_before.at(name));
    }
  }
  CHECK(require_layer_item(*layer_list, QStringLiteral("Up 7"))->data(Qt::UserRole + 1).toInt() == 1);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Deep"))->data(Qt::UserRole + 1).toInt() == 2);

  // Scrolled down, a folder below the one that stays open keeps the view where it is.
  auto* scroll = layer_list->verticalScrollBar();
  layer_list->scrollToItem(require_layer_item(*layer_list, QStringLiteral("Up 3")), QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  const int scrolled = scroll->value();
  CHECK(scrolled > 0);
  click(QStringLiteral("Lower"));
  CHECK(names().size() == open_names.size() - 4);
  CHECK(scroll->value() == std::min(scrolled, scroll->maximum()));
  click(QStringLiteral("Lower"));
  CHECK(names() == open_names);
  CHECK(scroll->value() <= scrolled && scroll->value() > 0);

  // The active layer's row goes with its folder and comes back selected.
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Low 2")));
  QApplication::processEvents();
  const auto active = patchy::ui::MainWindowTestAccess::document(window).active_layer_id();
  click(QStringLiteral("Lower"));
  CHECK(selected().isEmpty());
  CHECK(patchy::ui::MainWindowTestAccess::document(window).active_layer_id() == active);
  click(QStringLiteral("Lower"));
  CHECK(selected() == QStringList{QStringLiteral("Low 2")});
  CHECK(layer_list->currentItem() == require_layer_item(*layer_list, QStringLiteral("Low 2")));

  // With the nested folder: Alt-click closes both, a plain click then opens the outer one alone.
  click(QStringLiteral("Upper"), Qt::AltModifier);
  CHECK(names() == upper_closed);
  click(QStringLiteral("Upper"));
  auto inner_closed = open_names;
  inner_closed.removeAll(QStringLiteral("Deep"));
  CHECK(names() == inner_closed);
  CHECK(disclosure_of(QStringLiteral("Inner"))->arrowType() == Qt::RightArrow);
  click(QStringLiteral("Inner"));
  CHECK(names() == open_names);
  // Ctrl+Alt-click sets every folder.
  click(QStringLiteral("Lower"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(names() == (QStringList{QStringLiteral("Top 2"), QStringLiteral("Top 1"), QStringLiteral("Upper"),
                                QStringLiteral("Lower"), QStringLiteral("Background")}));
  click(QStringLiteral("Lower"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(names() == open_names);

  CHECK(patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window) == rebuilds);
  save_widget_artifact("ui_layer_folder_toggle_keeps_the_other_rows", window);
}

void ui_layer_folder_ctrl_alt_click_toggles_all_folders() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer first(document.allocate_layer_id(), "First Folder", patchy::LayerKind::Group);
  patchy::Layer inner(document.allocate_layer_id(), "Inner Folder", patchy::LayerKind::Group);
  inner.add_child(patchy::Layer(document.allocate_layer_id(), "Inner Child",
                                solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
  first.add_child(std::move(inner));
  first.add_child(patchy::Layer(document.allocate_layer_id(), "First Leaf",
                                solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 80, 220))));
  document.add_layer(std::move(first));
  patchy::Layer second(document.allocate_layer_id(), "Second Folder", patchy::LayerKind::Group);
  second.add_child(patchy::Layer(document.allocate_layer_id(), "Second Leaf",
                                 solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 180, 80))));
  document.add_layer(std::move(second));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Ctrl Alt Click All Folders"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto find_layer_item = [layer_list](const QString& text) -> QListWidgetItem* {
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->item(row)->text() == text) {
        return layer_list->item(row);
      }
    }
    return nullptr;
  };
  // Rows are rebuilt on every toggle, so refetch the disclosure button per click.
  auto click_disclosure = [layer_list](const QString& name, Qt::KeyboardModifiers modifiers) {
    auto* item = require_layer_item(*layer_list, name);
    auto* row_widget = layer_list->itemWidget(item);
    CHECK(row_widget != nullptr);
    auto* disclosure = row_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
    CHECK(disclosure != nullptr);
    const auto center = disclosure->rect().center();
    send_mouse(*disclosure, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*disclosure, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
    QApplication::processEvents();
  };

  CHECK(layer_list->count() == 7);

  // Ctrl+Alt+click collapses every folder in the document, the sibling
  // folder included.
  click_disclosure(QStringLiteral("First Folder"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(layer_list->count() == 3);
  auto* second_item = require_layer_item(*layer_list, QStringLiteral("Second Folder"));
  CHECK(!second_item->data(Qt::UserRole + 3).toBool());
  CHECK(find_layer_item(QStringLiteral("Inner Folder")) == nullptr);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("All folders collapsed"));

  // Ctrl+Alt+click on the collapsed folder expands everything again.
  click_disclosure(QStringLiteral("First Folder"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(layer_list->count() == 7);
  auto* inner_item = require_layer_item(*layer_list, QStringLiteral("Inner Folder"));
  CHECK(inner_item->data(Qt::UserRole + 3).toBool());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("All folders expanded"));

  // Mixed state: the clicked folder's toggled state wins. First Folder is
  // expanded, so Ctrl+Alt still collapses all even though Second Folder
  // already is.
  click_disclosure(QStringLiteral("Second Folder"), Qt::NoModifier);
  CHECK(layer_list->count() == 6);
  click_disclosure(QStringLiteral("First Folder"), Qt::ControlModifier | Qt::AltModifier);
  CHECK(layer_list->count() == 3);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("All folders collapsed"));
  save_widget_artifact("ui_layer_folder_ctrl_alt_click_all", window);
}

void ui_layer_thumbnail_double_click_zooms_canvas_to_layer() {
  patchy::Document document(800, 600, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(800, 600, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer badge(document.allocate_layer_id(), "Badge",
                      solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  badge.set_bounds(patchy::Rect{600, 100, 40, 30});
  document.add_layer(std::move(badge));
  patchy::Layer folder(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group);
  patchy::Layer first_child(document.allocate_layer_id(), "First",
                            solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(40, 80, 220)));
  first_child.set_bounds(patchy::Rect{100, 200, 40, 30});
  folder.add_child(std::move(first_child));
  patchy::Layer second_child(document.allocate_layer_id(), "Second",
                             solid_pixels(40, 30, patchy::PixelFormat::rgba8(), QColor(40, 180, 80)));
  second_child.set_bounds(patchy::Rect{300, 400, 40, 30});
  folder.add_child(std::move(second_child));
  document.add_layer(std::move(folder));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Thumbnail Zoom"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);

  auto double_click_thumbnail = [layer_list](const QString& name) {
    // The press can rebuild the row, so refetch the label per event, the
    // click_layer_row_thumbnail pattern.
    click_layer_row_thumbnail(*layer_list, name, QStringLiteral("layerContentThumbnail"));
    auto* item = require_layer_item(*layer_list, name);
    auto* row = layer_list->itemWidget(item);
    CHECK(row != nullptr);
    auto* thumbnail = row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
    CHECK(thumbnail != nullptr);
    send_double_click(*thumbnail, thumbnail->rect().center());
    QApplication::processEvents();
  };

  const auto zoom_before = canvas->zoom();
  double_click_thumbnail(QStringLiteral("Badge"));
  CHECK(canvas->zoom() > zoom_before);
  // zoom_to_document_rect centers the rect: the layer's center lands at the
  // center of the view area (the canvas less its rulers and scroll bars).
  const auto view_center = canvas->view_content_rect().center().toPoint();
  const auto badge_center = canvas->widget_position_for_document_point(QPoint(620, 115));
  CHECK(std::abs(badge_center.x() - view_center.x()) <= 2);
  CHECK(std::abs(badge_center.y() - view_center.y()) <= 2);

  // A folder zooms to its children's union (center of (100,200)-(340,430)).
  double_click_thumbnail(QStringLiteral("Assets"));
  const auto union_center = canvas->widget_position_for_document_point(QPoint(220, 315));
  CHECK(std::abs(union_center.x() - view_center.x()) <= 2);
  CHECK(std::abs(union_center.y() - view_center.y()) <= 2);
  save_widget_artifact("ui_layer_thumbnail_double_click_zoom", window);
}

namespace {

QLabel* require_layer_row_label(QListWidget& layer_list, const QString& layer_name, const QString& label_name) {
  auto* item = require_layer_item(layer_list, layer_name);
  auto* row = layer_list.itemWidget(item);
  CHECK(row != nullptr);
  auto* label = row->findChild<QLabel*>(label_name);
  CHECK(label != nullptr);
  return label;
}

QLineEdit* find_inline_rename_edit(QListWidget& layer_list) {
  return layer_list.findChild<QLineEdit*>(QStringLiteral("layerRowNameEdit"));
}

// The name label is stretched across the row; only its text extent renames.
QPoint name_text_center(const QLabel& name) {
  return QPoint(std::max(2, name.fontMetrics().horizontalAdvance(name.text()) / 2), name.height() / 2);
}

}  // namespace

// Photoshop's split: a double-click on the name edits it in place (Return
// commits as one undo step, Escape cancels, focus loss commits), while a
// double-click on the rest of the row still opens the layer's editor dialog.
void ui_layer_row_name_double_click_renames_inline() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Sketch", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(40, 80, 220)));
  const auto sketch_id = *document.active_layer_id();

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Inline Rename"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto layer_name = [&doc, sketch_id] {
    return QString::fromStdString(std::as_const(doc).find_layer(sketch_id)->name());
  };
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  // Return commits.
  auto* name = require_layer_row_label(*layer_list, QStringLiteral("Sketch"), QStringLiteral("layerRowName"));
  const auto name_height = name->height();
  const auto row_height = layer_list->visualItemRect(require_layer_item(*layer_list, QStringLiteral("Sketch"))).height();
  send_double_click(*name, name_text_center(*name));
  auto* edit = find_inline_rename_edit(*layer_list);
  CHECK(edit != nullptr);
  CHECK(edit->text() == QStringLiteral("Sketch"));
  CHECK(edit->selectedText() == QStringLiteral("Sketch"));
  // The editor takes the label's slot: same height, so the row does not move.
  CHECK(edit->height() == std::max(name_height, edit->fontMetrics().height() + 2));
  CHECK(layer_list->visualItemRect(require_layer_item(*layer_list, QStringLiteral("Sketch"))).height() == row_height);
  CHECK(!name->isVisible());
  save_widget_artifact("ui_layer_row_name_inline_rename_editor", window);
  edit->setText(QStringLiteral("  Line art  "));
  send_key(*edit, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  CHECK(layer_name() == QStringLiteral("Line art"));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Line art")) != nullptr);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);

  // Escape cancels without an undo entry.
  name = require_layer_row_label(*layer_list, QStringLiteral("Line art"), QStringLiteral("layerRowName"));
  send_double_click(*name, name_text_center(*name));
  edit = find_inline_rename_edit(*layer_list);
  CHECK(edit != nullptr);
  edit->setText(QStringLiteral("Discarded"));
  send_key(*edit, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  CHECK(layer_name() == QStringLiteral("Line art"));
  CHECK(name->isVisible());
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  // The list keeps its own Escape (deselect all layers) out of the editor's
  // Escape: the row stays selected.
  CHECK(require_layer_item(*layer_list, QStringLiteral("Line art"))->isSelected());

  // Focus loss commits (the click-elsewhere case), keyed by layer id so a
  // click that selects another row still renames the edited one.
  send_double_click(*name, name_text_center(*name));
  edit = find_inline_rename_edit(*layer_list);
  CHECK(edit != nullptr);
  edit->setText(QStringLiteral("Inks"));
  // The commit rebuilds the rows between press and release, so the label is
  // refetched per event (the click_layer_row_thumbnail pattern).
  auto* background_name =
      require_layer_row_label(*layer_list, QStringLiteral("Background"), QStringLiteral("layerRowName"));
  send_mouse(*background_name, QEvent::MouseButtonPress, background_name->rect().center(), Qt::LeftButton,
             Qt::LeftButton, Qt::NoModifier);
  layer_list->setFocus();
  QApplication::processEvents();
  background_name =
      require_layer_row_label(*layer_list, QStringLiteral("Background"), QStringLiteral("layerRowName"));
  send_mouse(*background_name, QEvent::MouseButtonRelease, background_name->rect().center(), Qt::LeftButton,
             Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  CHECK(layer_name() == QStringLiteral("Inks"));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Background"))->isSelected());
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 2);

  // An unchanged commit records nothing.
  name = require_layer_row_label(*layer_list, QStringLiteral("Inks"), QStringLiteral("layerRowName"));
  send_double_click(*name, name_text_center(*name));
  edit = find_inline_rename_edit(*layer_list);
  CHECK(edit != nullptr);
  send_key(*edit, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 2);

  patchy::ui::MainWindowTestAccess::undo(window);
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(layer_name() == QStringLiteral("Sketch"));

  // The rest of the row keeps the editor dialog: the details line, and the
  // stretched name label's empty space right of the text.
  const auto expect_style_dialog = [&](QWidget& target, QPoint position) {
    bool saw_style_dialog = false;
    QTimer::singleShot(0, [&] {
      if (auto* dialog = find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")); dialog != nullptr) {
        saw_style_dialog = true;
        dialog->reject();
      }
    });
    send_double_click(target, position);
    QApplication::processEvents();
    CHECK(saw_style_dialog);
    CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  };
  auto* details = require_layer_row_label(*layer_list, QStringLiteral("Sketch"), QStringLiteral("layerRowDetails"));
  expect_style_dialog(*details, details->rect().center());
  name = require_layer_row_label(*layer_list, QStringLiteral("Sketch"), QStringLiteral("layerRowName"));
  CHECK(name->width() > name->fontMetrics().horizontalAdvance(name->text()) + 40);
  expect_style_dialog(*name, QPoint(name->width() - 4, name->height() / 2));
}

// A shape row's double-click opens Layer Style like every other row (layer
// styles apply to shapes too); Shape Appearance stays on the vector badge.
void ui_layer_shape_row_double_click_opens_layer_style() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(400, 300)));
  QApplication::processEvents();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto shape_id = doc.active_layer_id();
  CHECK(shape_id.has_value());
  CHECK(patchy::layer_is_vector_shape(*std::as_const(doc).find_layer(*shape_id)));

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* item = layer_list->currentItem();
  CHECK(item != nullptr);
  auto* details = layer_list->itemWidget(item)->findChild<QLabel*>(QStringLiteral("layerRowDetails"));
  CHECK(details != nullptr);
  bool saw_style_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    CHECK(find_top_level_dialog(QStringLiteral("shapeAppearanceDialog")) == nullptr);
    if (auto* dialog = find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")); dialog != nullptr) {
      saw_style_dialog = true;
      dialog->reject();
    }
  }));
  send_double_click(*details, details->rect().center());
  QApplication::processEvents();
  CHECK(saw_style_dialog);
}

// GitHub issue 134: the row badges (fx, smart object, vector) are centered on
// the row, not seated on its second text line.
void ui_layer_row_badges_center_on_the_row() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(400, 300)));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* item = layer_list->currentItem();
  CHECK(item != nullptr);
  auto* row = layer_list->itemWidget(item);
  CHECK(row != nullptr);
  auto* badge = row->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton"));
  auto* main_row = row->findChild<QWidget*>(QStringLiteral("layerMainRow"));
  CHECK(badge != nullptr && main_row != nullptr);
  if (badge == nullptr || main_row == nullptr) {
    return;
  }
  const auto badge_center = badge->mapTo(main_row, badge->rect().center());
  const int row_center = main_row->rect().center().y();
  CHECK(std::abs(badge_center.y() - row_center) <= 2);
}

// The vector badge owns its clicks: a real press is not a row drag start, and
// a double-click on it never falls through to the row's Layer Style editor
// (regression: double-clicking the badge opened Layer Style, September 2026).
// The stay-open Shape Appearance window while it is showing (GitHub issue 694), else null.
QDialog* shape_appearance_window_open(patchy::ui::MainWindow& window) {
  auto* shown = window.findChild<QDialog*>(QStringLiteral("shapeAppearanceWindow"));
  return shown != nullptr && shown->isVisible() ? shown : nullptr;
}

void ui_layer_vector_badge_double_click_opens_shape_appearance() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(400, 300)));
  QApplication::processEvents();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto shape_id = doc.active_layer_id();
  CHECK(shape_id.has_value());
  CHECK(patchy::layer_is_vector_shape(*std::as_const(doc).find_layer(*shape_id)));

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* item = layer_list->currentItem();
  CHECK(item != nullptr);
  auto* badge = layer_list->itemWidget(item)->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton"));
  CHECK(badge != nullptr);

  // The badge opens the stay-open Shape Appearance window one timer tick after its release
  // (GitHub issue 694: a window, not a dialog loop).
  const auto window_shown = [&] {
    return process_events_until([&] { return shape_appearance_window_open(window) != nullptr; }, 2000);
  };

  // A real double-click arrives as press, release, double-click, release.
  const auto center = badge->rect().center();
  send_mouse(*badge, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  CHECK(badge->isDown());
  send_mouse(*badge, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  CHECK(window_shown());
  CHECK(find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")) == nullptr);
  if (auto* shown = shape_appearance_window_open(window); shown != nullptr) {
    shown->reject();
  }
  QApplication::processEvents();
  CHECK(shape_appearance_window_open(window) == nullptr);

  send_double_click(*badge, center);
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  send_mouse(*badge, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  CHECK(window_shown());
  CHECK(find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")) == nullptr);
}

// Fill layers are not shapes in the UI (GitHub issue 580 follow-up): a Gradient Fill layer from
// Layer > New Fill Layer or the Gradient tool's Fill Layer mode has no vector badge, its content
// thumbnail opens its fill settings, and that dialog shows no Stroke or Edge controls, keeps a
// stroke the layer already carries, and is titled "Fill Layer Settings" (#582 follow-up).
void ui_fill_layer_row_opens_fill_settings_without_shape_controls() {
  VectorSettingsGuard settings_guard;
  SettingsValueRestorer saved_gradient_mode(QStringLiteral("tools/gradientMode"));
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  QString title;
  bool fill_only = false;
  bool stroke_shown = true;
  bool edge_shown = true;
  int kinds = 0;
  const auto inspect_and = [&](bool accept) {
    return guarded([&, accept] {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      title = dialog->windowTitle();
      fill_only = dialog->property("fillLayerSettings").toBool();
      auto* stroke = dialog->findChild<QWidget*>(QStringLiteral("shapeStrokeWidthSpin"));
      auto* feather = dialog->findChild<QWidget*>(QStringLiteral("shapeFeatherSpin"));
      auto* kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
      stroke_shown = stroke != nullptr && stroke->isVisibleTo(dialog);
      edge_shown = feather != nullptr && feather->isVisibleTo(dialog);
      kinds = kind != nullptr ? kind->count() : 0;
      if (accept && !title.isEmpty() && dialog->property("savedArtifact").isNull()) {
        dialog->setProperty("savedArtifact", true);
        save_widget_artifact("ui_fill_layer_settings_dialog", *dialog);
      }
      if (accept) {
        dialog->accept();
      } else {
        dialog->reject();
      }
    });
  };

  QTimer::singleShot(0, inspect_and(true));
  require_action(window, "layerNewGradientFillAction")->trigger();
  // The layer is made at once and the stay-open settings window opens on it (GitHub #714
  // follow-up); the checks below are on the modal dialog's rows for that layer.
  if (auto* panel = window.findChild<QDialog*>(QStringLiteral("shapeAppearanceWindow")); panel != nullptr) {
    panel->close();
  }
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(title == QStringLiteral("Fill Layer Settings"));
  CHECK(fill_only);
  CHECK(!stroke_shown);
  CHECK(!edge_shown);
  CHECK(kinds == 3);  // Solid Color, Gradient, Pattern: No Fill would empty the layer
  const auto fill_id = *document.active_layer_id();
  CHECK(patchy::layer_is_fill_layer(*std::as_const(document).find_layer(fill_id)));
  const auto row_for = [&](patchy::LayerId id) -> QWidget* {
    for (int row = 0; row < layer_list->count(); ++row) {
      auto* item = layer_list->item(row);
      if (item->data(patchy::ui::kLayerIdRole).toULongLong() == id) {
        return layer_list->itemWidget(item);
      }
    }
    return nullptr;
  };
  auto* row = row_for(fill_id);
  CHECK(row != nullptr);
  CHECK(row != nullptr && row->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton")) == nullptr);
  CHECK(row != nullptr && row->findChild<QToolButton*>(QStringLiteral("layerFillBadgeButton")) != nullptr);

  // A stroke the layer carries (a PSD can) stays as it is through the fill settings.
  {
    auto* layer = document.find_layer(fill_id);
    auto content = *std::as_const(*layer).vector_shape();
    content.stroke.enabled = true;
    content.stroke.width = 12.0;
    layer->set_vector_shape(std::move(content));
  }
  // The thumbnail opens the stay-open window one tick after its double-click (GitHub issue
  // 694): the same Fill-only rows, titled Fill Layer Settings.
  auto* thumbnail = row != nullptr ? row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail")) : nullptr;
  CHECK(thumbnail != nullptr);
  if (thumbnail != nullptr) {
    send_double_click(*thumbnail, thumbnail->rect().center());
  }
  CHECK(process_events_until([&] { return shape_appearance_window_open(window) != nullptr; }, 2000));
  auto* fill_window = shape_appearance_window_open(window);
  CHECK(fill_window != nullptr);
  if (fill_window == nullptr) {
    return;
  }
  CHECK(fill_window->windowTitle() == QStringLiteral("Fill Layer Settings"));
  CHECK(fill_window->property("fillLayerSettings").toBool());
  auto* window_stroke = fill_window->findChild<QWidget*>(QStringLiteral("shapeStrokeWidthSpin"));
  auto* window_feather = fill_window->findChild<QWidget*>(QStringLiteral("shapeFeatherSpin"));
  auto* window_kind = fill_window->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
  CHECK(window_stroke != nullptr && !window_stroke->isVisibleTo(fill_window));
  CHECK(window_feather != nullptr && !window_feather->isVisibleTo(fill_window));
  CHECK(window_kind != nullptr && window_kind->count() == 3);
  save_widget_artifact("ui_fill_layer_settings_window", *fill_window);
  CHECK(find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")) == nullptr);
  // An edit there leaves the stroke the layer carries alone.
  auto* window_angle = fill_window->findChild<QSpinBox*>(QStringLiteral("shapeGradientAngleSpin"));
  CHECK(window_angle != nullptr);
  if (window_angle != nullptr) {
    window_angle->setValue(window_angle->value() == 40 ? 50 : 40);
  }
  const auto* kept = std::as_const(document).find_layer(fill_id)->vector_shape();
  CHECK(std::abs(kept->fill.gradient.angle_degrees - (window_angle != nullptr ? window_angle->value() : 0)) < 1e-6);
  CHECK(kept->stroke.enabled && std::abs(kept->stroke.width - 12.0) < 1e-6);
  fill_window->reject();
  QApplication::processEvents();

  // The Gradient tool's Fill Layer mode makes the same kind of row.
  canvas->set_tool(patchy::ui::CanvasTool::Gradient);
  canvas->set_gradient_tool_mode(patchy::ui::GradientToolMode::FillLayer);
  document.set_active_layer(std::as_const(document).layers().front().id());
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(400, 300)));
  QApplication::processEvents();
  const auto dragged_id = *document.active_layer_id();
  CHECK(dragged_id != fill_id);
  CHECK(patchy::layer_is_fill_layer(*std::as_const(document).find_layer(dragged_id)));
  auto* dragged_row = row_for(dragged_id);
  CHECK(dragged_row != nullptr &&
        dragged_row->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton")) == nullptr);
  if (auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock")); layers_dock != nullptr) {
    save_widget_artifact("ui_fill_layer_rows", *layers_dock);
  }
  canvas->set_gradient_tool_mode(patchy::ui::GradientToolMode::Pixels);
}

// GitHub #582 follow-up: the fill-only dialog has one fixed title, "Fill Layer Settings", for
// every fill type, and its section shows no "Fill" heading; a shape layer's dialog keeps the
// "Shape Appearance" title and its "Fill" section heading. In both, Preview sits in the button
// row, left of Reset.
void ui_fill_layer_settings_title_and_fill_label_by_mode() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};

  QString title;
  QString fill_heading = QStringLiteral("unset");
  bool fill_group_shown = false;
  bool fill_only = false;
  bool preview_left_of_reset = false;
  const auto inspect = [&](bool switch_to_pattern) {
    return guarded([&, switch_to_pattern] {
      auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* group = dialog->findChild<QGroupBox*>(QStringLiteral("shapeFillGroup"));
      CHECK(group != nullptr);
      fill_only = dialog->property("fillLayerSettings").toBool();
      fill_heading = group != nullptr ? group->title() : QStringLiteral("missing");
      fill_group_shown = group != nullptr && group->isVisibleTo(dialog);
      // Preview sits in the button row, left of Reset (#582 follow-up).
      auto* preview = dialog->findChild<QCheckBox*>(QStringLiteral("shapeAppearancePreviewCheck"));
      auto* reset = dialog->findChild<QPushButton*>(QStringLiteral("shapeAppearanceResetButton"));
      CHECK(preview != nullptr);
      CHECK(reset != nullptr);
      if (preview != nullptr && reset != nullptr) {
        const QRect preview_rect(preview->mapTo(dialog, QPoint(0, 0)), preview->size());
        const QRect reset_rect(reset->mapTo(dialog, QPoint(0, 0)), reset->size());
        preview_left_of_reset = preview_rect.right() < reset_rect.left() &&
                                std::abs(preview_rect.center().y() - reset_rect.center().y()) <= 4;
      }
      if (!switch_to_pattern) {
        save_widget_artifact("ui_shape_appearance_preview_in_button_row", *dialog);
      }
      if (switch_to_pattern) {
        // The title stays put when the fill type changes.
        auto* kind = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillKindCombo"));
        CHECK(kind != nullptr);
        if (kind != nullptr) {
          kind->setCurrentIndex(kind->findText(QStringLiteral("Pattern")));
        }
        QApplication::processEvents();
        save_widget_artifact("ui_fill_layer_settings_title_and_no_fill_label", *dialog);
      }
      title = dialog->windowTitle();
      dialog->reject();
    });
  };

  // New Gradient Fill stages the layer and opens the fill-only dialog: accept it.
  QTimer::singleShot(0, [] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog")); dialog != nullptr) {
      dialog->accept();
    }
  });
  require_action(window, "layerNewGradientFillAction")->trigger();
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(patchy::layer_is_fill_layer(*std::as_const(document).find_layer(*document.active_layer_id())));

  // The modal dialog (what New Fill Layer shows) on that layer.
  QTimer::singleShot(0, inspect(true));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(title == QStringLiteral("Fill Layer Settings"));
  CHECK(fill_only);
  CHECK(fill_heading.isEmpty());
  CHECK(fill_group_shown);
  CHECK(preview_left_of_reset);
  preview_left_of_reset = false;

  // The command opens the stay-open window (GitHub issue 694), titled the same way, in its
  // window title and in the title bar it draws; its Fill section has no heading either.
  require_action(window, "layerShapeAppearanceAction")->trigger();
  QApplication::processEvents();
  auto* stay_open = shape_appearance_window_open(window);
  CHECK(stay_open != nullptr);
  if (stay_open == nullptr) {
    return;
  }
  const auto drawn_title = [stay_open] {
    auto* label = stay_open->findChild<QLabel*>(QStringLiteral("dialogChromeTitleLabel"));
    return label != nullptr ? label->text() : QString();
  };
  const auto window_fill_heading = [stay_open] {
    auto* group = stay_open->findChild<QGroupBox*>(QStringLiteral("shapeFillGroup"));
    return group != nullptr ? group->title() : QStringLiteral("missing");
  };
  CHECK(stay_open->windowTitle() == QStringLiteral("Fill Layer Settings"));
  CHECK(drawn_title() == QStringLiteral("Fill Layer Settings"));
  CHECK(stay_open->property("fillLayerSettings").toBool());
  CHECK(window_fill_heading().isEmpty());

  // A shape layer drawn over the fill keeps the Shape Appearance title and the Fill heading.
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(100, 100)),
       canvas->widget_position_for_document_point(QPoint(400, 300)));
  QApplication::processEvents();
  CHECK(!patchy::layer_is_fill_layer(*std::as_const(document).find_layer(*document.active_layer_id())));
  // The open window follows the new shape: its title and heading change with it.
  CHECK(stay_open->windowTitle() == QStringLiteral("Shape Appearance"));
  CHECK(drawn_title() == QStringLiteral("Shape Appearance"));
  CHECK(!stay_open->property("fillLayerSettings").toBool());
  CHECK(window_fill_heading() == QStringLiteral("Fill"));
  title.clear();
  QTimer::singleShot(0, inspect(false));
  patchy::ui::MainWindowTestAccess::edit_active_shape_appearance(window);
  QApplication::processEvents();
  CHECK(title == QStringLiteral("Shape Appearance"));
  CHECK(!fill_only);
  CHECK(fill_heading == QStringLiteral("Fill"));
  CHECK(fill_group_shown);
  CHECK(preview_left_of_reset);
}

// GitHub #607: a fill layer's row double-click and its fill badge open the fill settings, as an
// adjustment row opens its own dialog; a double-click on the name still renames the layer.
void ui_fill_layer_row_double_click_and_badge_open_fill_settings() {
  VectorSettingsGuard settings_guard;
  auto&& [window, canvas] = ShownWindowFixture{};
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  QTimer::singleShot(0, [] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog")); dialog != nullptr) {
      dialog->accept();
    }
  });
  require_action(window, "layerNewGradientFillAction")->trigger();
  QApplication::processEvents();
  const auto fill_id = *document.active_layer_id();
  CHECK(patchy::layer_is_fill_layer(*std::as_const(document).find_layer(fill_id)));
  const auto fill_row = [&]() -> QWidget* {
    for (int row = 0; row < layer_list->count(); ++row) {
      auto* item = layer_list->item(row);
      if (item->data(patchy::ui::kLayerIdRole).toULongLong() == fill_id) {
        return layer_list->itemWidget(item);
      }
    }
    return nullptr;
  };
  CHECK(fill_row() != nullptr);
  if (fill_row() == nullptr) {
    return;
  }
  CHECK(fill_row()->findChild<QToolButton*>(QStringLiteral("layerVectorBadgeButton")) == nullptr);
  if (auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock")); layers_dock != nullptr) {
    save_widget_artifact("ui_fill_layer_row_fill_badge", *layers_dock);
  }

  // Both open the stay-open window (GitHub issue 694) as the fill settings, the badge one
  // tick after its click; neither opens Layer Style. The window is closed in between.
  const auto opened_fill_settings = [&] {
    const bool shown = process_events_until([&] { return shape_appearance_window_open(window) != nullptr; }, 2000);
    auto* settings = shape_appearance_window_open(window);
    const bool fill_settings = shown && settings != nullptr && settings->property("fillLayerSettings").toBool() &&
                               settings->windowTitle() == QStringLiteral("Fill Layer Settings");
    if (settings != nullptr) {
      settings->reject();
    }
    QApplication::processEvents();
    return fill_settings;
  };

  auto* details = fill_row()->findChild<QLabel*>(QStringLiteral("layerRowDetails"));
  CHECK(details != nullptr);
  if (details != nullptr) {
    send_double_click(*details, details->rect().center());
    CHECK(opened_fill_settings());
  }
  CHECK(find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")) == nullptr);

  auto* badge = fill_row()->findChild<QToolButton*>(QStringLiteral("layerFillBadgeButton"));
  CHECK(badge != nullptr);
  if (badge != nullptr) {
    const auto center = badge->rect().center();
    send_mouse(*badge, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    CHECK(badge->isDown());
    send_mouse(*badge, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    CHECK(opened_fill_settings());
  }
  CHECK(find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")) == nullptr);

  // The name keeps renaming in place.
  auto* name = fill_row()->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(name != nullptr);
  if (name != nullptr) {
    send_double_click(*name, name_text_center(*name));
    auto* edit = find_inline_rename_edit(*layer_list);
    CHECK(edit != nullptr);
    if (edit != nullptr) {
      send_key(*edit, Qt::Key_Escape);
    }
    QApplication::processEvents();
  }
  CHECK(shape_appearance_window_open(window) == nullptr);
  CHECK(find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog")) == nullptr);
}

// Layer ids restart per document: a commit whose focus loss went to another
// document's tab is dropped rather than renaming that document's same-id layer.
void ui_layer_inline_rename_drops_commit_after_document_switch() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  const auto background_id = *document.active_layer_id();

  patchy::ui::MainWindow window;
  show_window(window);  // Untitled-1: its Background shares layer id 1.
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  CHECK(tabs->count() == 1);
  auto& untitled = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(std::as_const(untitled).find_layer(background_id) != nullptr);
  const auto untitled_name = std::as_const(untitled).find_layer(background_id)->name();
  window.add_document_session(std::move(document), QStringLiteral("Second"));
  QApplication::processEvents();
  CHECK(tabs->currentIndex() == 1);

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* name = require_layer_row_label(*layer_list, QStringLiteral("Background"), QStringLiteral("layerRowName"));
  send_double_click(*name, name_text_center(*name));
  auto* edit = find_inline_rename_edit(*layer_list);
  CHECK(edit != nullptr);
  edit->setText(QStringLiteral("Wrong document"));
  // Focus loss queues the commit; the tab switch lands before it runs.
  layer_list->setFocus();
  tabs->setCurrentIndex(0);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  auto& active = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(&active == &untitled);
  CHECK(std::as_const(active).find_layer(background_id)->name() == untitled_name);
  tabs->setCurrentIndex(1);
  QApplication::processEvents();
  CHECK(std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(background_id)->name() ==
        "Background");
  CHECK(require_layer_item(*layer_list, QStringLiteral("Background")) != nullptr);
}

// Rename Layer (F2 by default) edits in place when the active layer's row is on
// screen and it is the only selected layer; a multi-selection or a filtered-out
// row falls back to the rename dialog.
void ui_layer_rename_hotkey_enters_inline_edit() {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Alpha", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(40, 80, 220)));
  document.add_pixel_layer("Beta", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(220, 80, 40)));
  const auto beta_id = *document.active_layer_id();

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Rename Hotkey"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* rename = require_action(window, "layerRenameAction");
  CHECK(rename->shortcut() == QKeySequence(Qt::Key_F2));
  CHECK(require_hotkey_action(window, QStringLiteral("layer.rename")) == rename);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  rename->trigger();
  QApplication::processEvents();
  auto* edit = find_inline_rename_edit(*layer_list);
  CHECK(edit != nullptr);
  CHECK(edit->text() == QStringLiteral("Beta"));
  // A second F2 while editing keeps the same editor instead of restarting it.
  rename->trigger();
  QApplication::processEvents();
  CHECK(find_inline_rename_edit(*layer_list) == edit);
  edit->setText(QStringLiteral("Gamma"));
  send_key(*edit, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(QString::fromStdString(std::as_const(doc).find_layer(beta_id)->name()) == QStringLiteral("Gamma"));

  // Two selected rows: the dialog.
  auto* gamma_item = require_layer_item(*layer_list, QStringLiteral("Gamma"));
  auto* alpha_item = require_layer_item(*layer_list, QStringLiteral("Alpha"));
  layer_list->setCurrentItem(gamma_item);
  gamma_item->setSelected(true);
  alpha_item->setSelected(true);
  QApplication::processEvents();
  bool saw_dialog = false;
  QTimer::singleShot(0, [&] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("patchyRenameLayerDialog")); dialog != nullptr) {
      saw_dialog = true;
      dialog->reject();
    }
  });
  rename->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);

  // The active row hidden by the name filter: the dialog again.
  layer_list->clearSelection();
  layer_list->setCurrentItem(gamma_item);
  gamma_item->setSelected(true);
  QApplication::processEvents();
  auto* filter = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(filter != nullptr);
  filter->setText(QStringLiteral("Alpha"));
  QApplication::processEvents();
  CHECK(doc.active_layer_id() == beta_id);
  saw_dialog = false;
  QTimer::singleShot(0, [&] {
    if (auto* dialog = find_top_level_dialog(QStringLiteral("patchyRenameLayerDialog")); dialog != nullptr) {
      saw_dialog = true;
      dialog->reject();
    }
  });
  rename->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(find_inline_rename_edit(*layer_list) == nullptr);
  filter->clear();
  QApplication::processEvents();
}

void ui_move_auto_select_reveals_layers_in_collapsed_folders() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer group(document.allocate_layer_id(), "Collapsed Folder", patchy::LayerKind::Group);
  group.metadata()[patchy::kLayerMetadataGroupExpanded] = "false";
  auto child = patchy::Layer(document.allocate_layer_id(), "Hidden Child",
                                solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 80, 220)));
  const auto child_id = child.id();
  child.set_bounds(patchy::Rect{12, 12, 12, 12});
  group.add_child(std::move(child));
  document.add_layer(std::move(group));
  document.set_active_layer(child_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Reveal Collapsed Auto Select"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Collapsed Folder"))->data(Qt::UserRole + 3).toBool() == false);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Hidden Child")) == nullptr);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  const auto click = canvas->widget_position_for_document_point(QPoint(16, 16));
  send_mouse(*canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();

  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Collapsed Folder"));
  auto* child_item = require_layer_item(*layer_list, QStringLiteral("Hidden Child"));
  CHECK(folder_item->data(Qt::UserRole + 3).toBool());
  CHECK(child_item->isSelected());
  CHECK(layer_list->currentItem() == child_item);
  CHECK(layer_list->visualItemRect(child_item).intersects(layer_list->viewport()->rect()));
  save_widget_artifact("ui_auto_select_reveals_collapsed_folder", window);
}

void ui_folder_visibility_preserves_layer_panel_scroll() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(64, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer group(document.allocate_layer_id(), "Scrollable Folder", patchy::LayerKind::Group);
  for (int index = 0; index < 42; ++index) {
    auto child = patchy::Layer(
        document.allocate_layer_id(), "Child " + std::to_string(index + 1),
        solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40 + index * 3 % 180, 80, 220, 255)));
    child.set_bounds(patchy::Rect{index % 16, index % 16, 8, 8});
    group.add_child(std::move(child));
  }
  document.add_layer(std::move(group));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Panel Scroll"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  layer_list->setFixedHeight(180);
  QApplication::processEvents();
  auto* scroll = layer_list->verticalScrollBar();
  CHECK(scroll != nullptr);
  CHECK(scroll->maximum() > 0);
  scroll->setValue(scroll->maximum() / 2);
  QApplication::processEvents();
  const auto scroll_before = scroll->value();
  CHECK(scroll_before > 0);

  QListWidgetItem* folder_item = nullptr;
  for (int row = 0; row < layer_list->count(); ++row) {
    if (layer_list->item(row)->text() == QStringLiteral("Scrollable Folder")) {
      folder_item = layer_list->item(row);
      break;
    }
  }
  CHECK(folder_item != nullptr);
  auto* folder_widget = layer_list->itemWidget(folder_item);
  CHECK(folder_widget != nullptr);
  auto* visibility = folder_widget->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(visibility != nullptr);
  visibility->click();
  QApplication::processEvents();
  CHECK(std::abs(scroll->value() - scroll_before) <= 1);

  folder_item = nullptr;
  for (int row = 0; row < layer_list->count(); ++row) {
    if (layer_list->item(row)->text() == QStringLiteral("Scrollable Folder")) {
      folder_item = layer_list->item(row);
      break;
    }
  }
  CHECK(folder_item != nullptr);
  folder_widget = layer_list->itemWidget(folder_item);
  CHECK(folder_widget != nullptr);
  visibility = folder_widget->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(visibility != nullptr);
  visibility->click();
  QApplication::processEvents();
  CHECK(std::abs(scroll->value() - scroll_before) <= 1);
}

void ui_layer_row_selected_highlight_paints() {
  // Pins the painted row visuals: the selected-layer highlight silently never
  // rendered for a long time (the plain-QWidget containers inside each row
  // matched the theme's global QWidget rule and painted opaque #262626 over
  // the row background), leaving selection marked only by a 1px item border
  // leak. The rows now paint through app-stylesheet rules keyed on the
  // layerRowSelected/layerRowGroup dynamic properties, with the inner
  // containers forced transparent.
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Red Layer",
                           solid_pixels(64, 64, patchy::PixelFormat::rgb8(), QColor(200, 40, 40)));
  document.add_pixel_layer("Blue Layer",
                           solid_pixels(64, 64, patchy::PixelFormat::rgb8(), QColor(40, 40, 200)));
  patchy::Layer group(document.allocate_layer_id(), "Highlight Folder", patchy::LayerKind::Group);
  auto child = patchy::Layer(document.allocate_layer_id(), "Folder Child",
                             solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(40, 200, 40, 255)));
  group.add_child(std::move(child));
  document.add_layer(std::move(group));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Row Highlight"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* selected_item = require_layer_item(*layer_list, QStringLiteral("Blue Layer"));
  layer_list->setCurrentItem(selected_item, QItemSelectionModel::ClearAndSelect);
  QApplication::processEvents();
  CHECK(selected_item->isSelected());

  const auto row_background = [layer_list](const QString& name) {
    auto* item = require_layer_item(*layer_list, name);
    auto* row_widget = layer_list->itemWidget(item);
    CHECK(row_widget != nullptr);
    const auto image = row_widget->grab().toImage();
    // Top-right corner of the row: inside the layout's top margin, clear of
    // the visibility button, thumbnails, labels, and the bottom divider.
    return image.pixelColor(image.width() - 6, 2);
  };
  save_widget_artifact("ui_layer_row_selected_highlight", *layer_list);
  CHECK(row_background(QStringLiteral("Blue Layer")) == QColor(0x2d, 0x4c, 0x6d));
  CHECK(row_background(QStringLiteral("Red Layer")) == QColor(0x24, 0x26, 0x28));
  CHECK(row_background(QStringLiteral("Highlight Folder")) == QColor(0x29, 0x2d, 0x31));

  // The selected row also gets the blue bottom edge.
  auto* selected_row = layer_list->itemWidget(selected_item);
  CHECK(selected_row != nullptr);
  const auto selected_image = selected_row->grab().toImage();
  CHECK(selected_image.pixelColor(selected_image.width() - 6, selected_image.height() - 1) ==
        QColor(0x4f, 0x91, 0xca));

  save_widget_artifact("ui_layer_row_selected_highlight", *layer_list);
}

void ui_layer_fill_opacity_control_updates_active_layer() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* fill = window.findChild<QSpinBox*>(QStringLiteral("layerFillOpacitySpin"));
  CHECK(fill != nullptr);
  CHECK(fill->isEnabled());
  fill->setValue(37);
  QMetaObject::invokeMethod(fill, "editingFinished", Qt::DirectConnection);
  QApplication::processEvents();
  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.active_layer_id().has_value());
  const auto* layer = document.find_layer(*document.active_layer_id());
  CHECK(layer != nullptr);
  CHECK(std::abs(layer->fill_opacity() - 0.37F) < 0.001F);
}

// The width a layout gives a widget it does not stretch: its hint within its own limits.
// A blend row item's natural width as the row counts it: Opacity and Fill (grow widgets, issue
// 680 follow-up) at their measured width with their "Opacity: " and "Fill: " labels, whether
// the row shows them right now or has dropped them (issue 693 follow-up); the rest at their
// layout hints.
int layout_item_width(QWidget& widget) {
  if (const auto* spin = qobject_cast<const QSpinBox*>(&widget); spin != nullptr) {
    return patchy::ui::toolbar_spinbox_width_with_prefix(spin, true);
  }
  return QWidgetItem(&widget).sizeHint().width();
}

// The same without the labels: what Opacity and Fill need once the row has dropped them.
int unlabelled_item_width(const QSpinBox& spin) {
  return patchy::ui::toolbar_spinbox_width_with_prefix(&spin, false);
}

// Lets the Layers panel rows take their new width. Qt resizes a combo box whose entries changed
// to its natural width from a 20 ms timer, past the layout, and only the layout request posted
// with it narrows the box again. Without the flush, that timer in the last of the passes leaves
// the blend mode box measured over Opacity.
void settle_panel_rows(int passes) {
  for (int pass = 0; pass < passes; ++pass) {
    QApplication::processEvents();
  }
  QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
}

// GitHub issue 96: until the user picks a width, the right column opens at
// the narrowest width its panels fit without scrolling, so a long translated
// row leaves no gap beside the footer buttons. Polish wrapped the blend row
// there; since GitHub issue 693 the blend mode box narrows and the row holds
// one line whenever its narrowest form fits, with its labels or (the 693
// follow-up) without them.
void ui_right_dock_opens_at_content_width_without_gap() {
  auto& manager = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&manager] { manager.set_language(QStringLiteral("en"), false); });
  CHECK(manager.set_language(QStringLiteral("pl"), false));
  auto&& [window, canvas] = ShownWindowFixture{};
  settle_panel_rows(2);
  QWidget* dock = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* palette_dock = patchy::ui::MainWindowTestAccess::panel_section(window, QStringLiteral("paletteDock"));
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("layerBlendModeCombo"));
  auto* opacity = window.findChild<QSpinBox*>(QStringLiteral("layerOpacitySpin"));
  auto* filter_button = window.findChild<QToolButton*>(QStringLiteral("layerFilterButton"));
  auto* delete_button = window.findChild<QPushButton*>(QStringLiteral("layerDeleteButton"));
  auto* layers_page = window.findChild<QWidget*>(QStringLiteral("layersDock"));
  auto* overflow =
      layers_page != nullptr ? layers_page->findChild<QScrollArea*>(QStringLiteral("rightDockOverflowScroll")) : nullptr;
  auto* fill = window.findChild<QSpinBox*>(QStringLiteral("layerFillOpacitySpin"));
  CHECK(dock != nullptr && palette_dock != nullptr && combo != nullptr && opacity != nullptr && fill != nullptr);
  CHECK(filter_button != nullptr && delete_button != nullptr && overflow != nullptr);
  CHECK(dock->width() == patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window));
  CHECK(palette_dock->width() == dock->width());
  CHECK(!overflow->horizontalScrollBar()->isVisible());
  const auto row_room = filter_button->geometry().right() + 1 - combo->x();
  const auto one_line_minimum =
      combo->minimumSizeHint().width() + layout_item_width(*opacity) + layout_item_width(*fill) + 12;
  const auto unlabelled_minimum =
      combo->minimumSizeHint().width() + unlabelled_item_width(*opacity) + unlabelled_item_width(*fill) + 12;
  if (unlabelled_minimum <= row_room) {
    CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
    CHECK(fill->geometry().center().y() == opacity->geometry().center().y());
    // The labels show wherever the labelled row fits, and only there.
    CHECK(patchy::ui::toolbar_spinbox_prefix_dropped(opacity) == (one_line_minimum > row_room));
    CHECK(patchy::ui::toolbar_spinbox_prefix_dropped(fill) == patchy::ui::toolbar_spinbox_prefix_dropped(opacity));
  } else {
    CHECK(opacity->y() > combo->geometry().bottom());
  }
  CHECK(combo->width() >= combo->minimumSizeHint().width());
  CHECK(fill->geometry().right() <= filter_button->geometry().right());
  // The footer buttons reach the panel's right inset (the right edge of the
  // filter menu button that ends the name filter row), with no dead strip after them.
  CHECK(std::abs(delete_button->geometry().right() - filter_button->geometry().right()) <= 8);
  save_widget_artifact("ui_right_dock_opens_at_content_width_pl", *dock);
}

// GitHub issue 96: Opacity and Fill wrap under the blend combo when the stack
// is narrower than the one-line row, so long translated prefixes (Russian
// "Непрозрачность:", Polish "Wypełnienie:") no longer hold the right dock
// wider than the rest of the panel needs. Since GitHub issue 693 the blend mode
// box narrows first, and since its follow-up Opacity and Fill then drop those
// prefixes, so the row wraps only where it does not fit one line even without
// them. At the opening width Russian, which wrapped, now holds one line without
// its prefixes; no stock language wraps at any width the panel reaches, so the
// wrap itself is checked last, with fields given a wide floor.
void ui_layer_blend_row_wraps_in_narrow_panel() {
  auto& manager = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&manager] { manager.set_language(QStringLiteral("en"), false); });
  for (const auto& code : {QStringLiteral("ru"), QStringLiteral("pl"), QStringLiteral("en")}) {
    CHECK(manager.set_language(code, false));
    auto&& [window, canvas] = ShownWindowFixture{};
    QApplication::processEvents();
    QWidget* dock = patchy::ui::MainWindowTestAccess::panel_column(window);
    auto* combo = window.findChild<QComboBox*>(QStringLiteral("layerBlendModeCombo"));
    auto* opacity = window.findChild<QSpinBox*>(QStringLiteral("layerOpacitySpin"));
    auto* fill = window.findChild<QSpinBox*>(QStringLiteral("layerFillOpacitySpin"));
    auto* filter = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
    auto* filter_button = window.findChild<QToolButton*>(QStringLiteral("layerFilterButton"));
    CHECK(dock != nullptr && combo != nullptr && opacity != nullptr && fill != nullptr && filter != nullptr);
    CHECK(filter_button != nullptr);
    // The row at its natural widths, and with the blend mode box at its narrowest.
    const auto one_line_width = layout_item_width(*combo) + layout_item_width(*opacity) + layout_item_width(*fill) + 12;
    const auto one_line_minimum =
        combo->minimumSizeHint().width() + layout_item_width(*opacity) + layout_item_width(*fill) + 12;
    // The same once Opacity and Fill have dropped their prefixes.
    const auto unlabelled_minimum =
        combo->minimumSizeHint().width() + unlabelled_item_width(*opacity) + unlabelled_item_width(*fill) + 12;
    const auto prefixes_dropped = [opacity, fill] {
      CHECK(patchy::ui::toolbar_spinbox_prefix_dropped(fill) == patchy::ui::toolbar_spinbox_prefix_dropped(opacity));
      CHECK(opacity->prefix().isEmpty() == patchy::ui::toolbar_spinbox_prefix_dropped(opacity));
      CHECK(fill->prefix().isEmpty() == opacity->prefix().isEmpty());
      return patchy::ui::toolbar_spinbox_prefix_dropped(opacity);
    };

    const auto content_minimum = patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window);
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, content_minimum);
    settle_panel_rows(2);
    CHECK(dock->width() == content_minimum);
    // The name filter row (the field and the filter menu button after it)
    // stretches to the panel's right inset, the edge every row must stay inside.
    const auto content_right = filter_button->geometry().right();
    const auto content_width = content_right + 1 - combo->x();
    const auto dropped = one_line_minimum > content_width && unlabelled_minimum <= content_width;
    const auto wrapped = unlabelled_minimum > content_width;
    std::cout << "[INFO] " << code.toStdString() << ": blend row " << one_line_width << " px, narrowest "
              << one_line_minimum << " px, without prefixes " << unlabelled_minimum << " px, room " << content_width
              << " px at the opening width; blend mode box " << combo->x() << " to " << combo->geometry().right()
              << " (minimum " << combo->minimumSizeHint().width() << "), Opacity " << opacity->x() << " to "
              << opacity->geometry().right() << ", Fill " << fill->x() << " to " << fill->geometry().right() << '\n';
#ifdef Q_OS_WIN
    // Russian misses one line with its prefixes by a few pixels: pinned where the release fonts are.
    if (code == QStringLiteral("ru")) {
      CHECK(dropped);
    }
    if (code == QStringLiteral("en")) {
      CHECK(!dropped && !wrapped);
    }
#endif
    CHECK(prefixes_dropped() == dropped);
    if (wrapped) {
      CHECK(opacity->y() > combo->geometry().bottom());
      CHECK(opacity->x() == combo->x());
      CHECK(fill->y() == opacity->y());
    } else {
      CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
      CHECK(fill->geometry().center().y() == opacity->geometry().center().y());
      CHECK(opacity->x() > combo->geometry().right());
    }
    CHECK(combo->geometry().right() <= content_right);
    CHECK(fill->geometry().right() <= content_right);
    CHECK(filter->y() > fill->geometry().bottom());
    save_widget_artifact("ui_layer_blend_row_wraps_" + code.toStdString(), *dock);

    // The panel's compact width: too narrow for the prefixes in every language and font, so
    // they are dropped there and the row holds one line; it would wrap only if even that
    // did not fit, Opacity under the blend mode box at its full width.
    const auto compact = patchy::ui::MainWindowTestAccess::right_dock_compact_width(window);
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, compact);
    settle_panel_rows(3);
    const auto compact_right = filter_button->geometry().right();
    const auto compact_room = compact_right + 1 - combo->x();
    const auto compact_wrapped = unlabelled_minimum > compact_room;
    CHECK(prefixes_dropped() == (one_line_minimum > compact_room && !compact_wrapped));
    if (code != QStringLiteral("en")) {
      CHECK(one_line_minimum > compact_room);
    }
#ifdef Q_OS_WIN
    CHECK(!compact_wrapped);
    CHECK(prefixes_dropped());
#endif
    if (compact_wrapped) {
      CHECK(opacity->y() > combo->geometry().bottom());
      CHECK(opacity->x() == combo->x());
      CHECK(fill->y() >= opacity->y());
      CHECK(combo->width() == std::min(layout_item_width(*combo), compact_room));
    } else {
      CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
      CHECK(fill->geometry().center().y() == opacity->geometry().center().y());
      CHECK(opacity->x() > combo->geometry().right());
      CHECK(fill->geometry().right() == compact_right);
    }
    CHECK(combo->geometry().right() <= compact_right);
    CHECK(fill->geometry().right() <= compact_right);
    CHECK(filter->y() > fill->geometry().bottom());
    save_widget_artifact("ui_layer_blend_row_compact_" + code.toStdString(), *dock);

    // Wide enough for the whole row: one line with the prefixes back.
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(
        window, content_minimum + std::max(0, one_line_width - content_width) + 40);
    settle_panel_rows(2);
    const auto wide_right = filter_button->geometry().right();
    CHECK(!prefixes_dropped());
    CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
    CHECK(fill->geometry().center().y() == opacity->geometry().center().y());
    CHECK(opacity->x() > combo->geometry().right());
    CHECK(fill->geometry().right() <= wide_right);
    CHECK(filter->y() > combo->geometry().bottom());

    // The wrap itself (GitHub issues 96 and 199): fields too wide for one line even without
    // their prefixes (a floor no prefix changes) go under the blend mode box at the compact
    // width, Fill beside or under Opacity, and keep their prefixes there.
    patchy::ui::configure_toolbar_spinbox(opacity, 180);
    patchy::ui::configure_toolbar_spinbox(fill, 180);
    opacity->updateGeometry();
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, compact);
    settle_panel_rows(4);
    const auto wrapped_right = filter_button->geometry().right();
    CHECK(combo->minimumSizeHint().width() + unlabelled_item_width(*opacity) + unlabelled_item_width(*fill) + 12 >
          wrapped_right + 1 - combo->x());
    CHECK(!prefixes_dropped());
    CHECK(opacity->y() > combo->geometry().bottom());
    CHECK(opacity->x() == combo->x());
    CHECK(fill->y() >= opacity->y());
    CHECK(combo->width() == std::min(layout_item_width(*combo), wrapped_right + 1 - combo->x()));
    CHECK(combo->geometry().right() <= wrapped_right);
    CHECK(fill->geometry().right() <= wrapped_right);
    CHECK(filter->y() > fill->geometry().bottom());
    save_widget_artifact("ui_layer_blend_row_wraps_wide_fields_" + code.toStdString(), *dock);
  }
}

// GitHub issue 199: below the width the column opens at, the Layers panel
// rows wrap instead of clipping: the footer buttons narrow and then wrap one
// at a time (#213 follow-up), Opacity and Fill drop their prefixes to stay beside the blend
// mode box (#693 follow-up; they wrapped under it before), and the name filter takes a line of its
// own. The compact width (every row wrapped) sits far under the opening width,
// and there every control is whole, apart, and inside the panel, with no
// sideways scroll. Narrower than that the panel scrolls sideways.
void ui_layer_panel_compact_width_keeps_controls_whole() {
  auto& manager = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&manager] { manager.set_language(QStringLiteral("en"), false); });
  for (const auto& code : {QStringLiteral("en"), QStringLiteral("ru"), QStringLiteral("pl")}) {
    CHECK(manager.set_language(code, false));
    auto&& [window, canvas] = ShownWindowFixture{};
    patchy::Document document(320, 240, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    document.add_pixel_layer("Sky", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(90, 150, 220)));
    document.add_pixel_layer("Hills", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(70, 140, 60)));
    window.add_document_session(std::move(document), QStringLiteral("Compact Layers"));
    QApplication::processEvents();
    QWidget* column = patchy::ui::MainWindowTestAccess::panel_column(window);
    auto* layers_page = window.findChild<QWidget*>(QStringLiteral("layersDock"));
    auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
    auto* overflow =
        layers_page != nullptr ? layers_page->findChild<QScrollArea*>(QStringLiteral("rightDockOverflowScroll")) : nullptr;
    auto* new_button = window.findChild<QPushButton*>(QStringLiteral("layerNewButton"));
    auto* delete_button = window.findChild<QPushButton*>(QStringLiteral("layerDeleteButton"));
    CHECK(column != nullptr && panel != nullptr && overflow != nullptr);
    CHECK(new_button != nullptr && delete_button != nullptr);

    const auto opening = patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window);
    const auto compact = patchy::ui::MainWindowTestAccess::right_dock_compact_width(window);
    std::cout << "[INFO] " << code.toStdString() << ": Layers column opens at " << opening << " px, compact width "
              << compact << " px\n";
    CHECK(compact <= opening - 90);
    if (code == QStringLiteral("en")) {
      CHECK(compact <= 270);
    }

    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, compact);
    // Three passes: each wrapped row re-requests the layout once after the pass
    // that wrapped it.
    settle_panel_rows(3);
    CHECK(column->width() == compact);
    CHECK(!overflow->horizontalScrollBar()->isVisible());
    CHECK(panel->width() == overflow->viewport()->width());
    // The footer wrapped rather than squeezing its buttons under the compact width.
    CHECK(delete_button->y() > new_button->geometry().bottom());

    struct Control {
      const char* name;
      bool natural_width;  // laid out at its own width hint, never narrower
    };
    const std::array<Control, 17> controls{{
        {"layerBlendModeCombo", true},     {"layerOpacitySpin", true},         {"layerFillOpacitySpin", true},
        {"layerLockTransparentButton", true}, {"layerLockPixelsButton", true}, {"layerLockPositionButton", true},
        {"layerLockAllButton", true},      {"layerNameFilterEdit", false},     {"layerList", false},
        {"layerNewButton", false},         {"layerNewFolderButton", false},    {"layerNewAdjustmentButton", false},
        {"layerStylesButton", false},      {"layerAddMaskButton", false},      {"layerDuplicateButton", false},
        {"layerAnimationButton", false},   {"layerDeleteButton", false},
    }};
    std::vector<QRect> rects;
    for (const auto& control : controls) {
      auto* widget = panel->findChild<QWidget*>(QLatin1String(control.name));
      CHECK(widget != nullptr);
      CHECK(widget->isVisible());
      const QRect rect(widget->mapTo(panel, QPoint()), widget->size());
      if (!panel->rect().contains(rect)) {
        std::cout << "[INFO] " << control.name << " leaves the panel: " << rect.x() << "," << rect.y() << " "
                  << rect.width() << "x" << rect.height() << " in " << panel->width() << "x" << panel->height()
                  << "\n";
      }
      CHECK(panel->rect().contains(rect));
      if (control.natural_width) {
        // Opacity and Fill are sized for their text by configure_toolbar_spinbox (their minimum
        // width, with or without the prefix the row may have dropped), not by Qt's own hint.
        // The blend mode box may be narrowed, down to its minimum, to keep the row on one line
        // (GitHub issue 693); before the labels could drop the row wrapped here and it kept its hint.
        const auto natural = qobject_cast<QAbstractSpinBox*>(widget) != nullptr
                                 ? widget->minimumWidth()
                                 : qobject_cast<QComboBox*>(widget) != nullptr
                                       ? widget->minimumSizeHint().width()
                                       : std::min(widget->sizeHint().width(), widget->maximumWidth());
        CHECK(rect.width() >= natural);
      }
      if (auto* spin = qobject_cast<QSpinBox*>(widget); spin != nullptr) {
        // The whole value shows, clear of the popup chevron.
        auto* editor = spin->findChild<QLineEdit*>();
        CHECK(editor != nullptr);
        const auto margins = editor->textMargins();
        CHECK(editor->fontMetrics().horizontalAdvance(editor->text()) <=
              editor->contentsRect().width() - margins.left() - margins.right() - 4);
        CHECK(rect.width() >= patchy::ui::toolbar_spinbox_width_with_prefix(spin, !spin->prefix().isEmpty()));
      }
      if (auto* button = qobject_cast<QAbstractButton*>(widget); button != nullptr) {
        CHECK(rect.width() >= button->iconSize().width() + 4);
      }
      for (const auto& other : rects) {
        CHECK(!rect.intersects(other));
      }
      rects.push_back(rect);
    }
    auto* filter = panel->findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
    auto* layer_list = panel->findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(filter != nullptr && layer_list != nullptr);
    CHECK(filter->width() >= 90);
    CHECK(layer_list->height() >= 48);
    save_widget_artifact("ui_layer_panel_compact_width_" + code.toStdString(), *column);

    // Narrower than the compact width the panel keeps it and scrolls sideways.
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, compact - 20);
    settle_panel_rows(3);
    CHECK(overflow->horizontalScrollBar()->isVisible());

    // Back at the opening width, the footer is one row of full-width buttons.
    patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, opening);
    settle_panel_rows(3);
    CHECK(!overflow->horizontalScrollBar()->isVisible());
    CHECK(delete_button->y() == new_button->y());
    CHECK(delete_button->width() == delete_button->maximumWidth());
    // The name filter is back beside the Lock buttons.
    auto* lock_all = panel->findChild<QWidget*>(QStringLiteral("layerLockAllButton"));
    CHECK(lock_all != nullptr);
    CHECK(std::abs(filter->geometry().center().y() - lock_all->geometry().center().y()) <= 1);
  }
}

// GitHub issue 693: in a column narrower than the one-line row the blend mode box gives up
// width before Opacity and Fill wrap under it, so the three share a line at the reporter's
// 346 px column and at the 293 px of #680's screenshot. The box never gets narrower than
// the default mode's name needs; a longer name ends in "..." there, its tooltip gives the
// whole name, and the open list keeps every name whole. At the opening width the row is
// what it was: the box as wide as its longest name. Where even the narrowest box does not
// fit beside the labelled fields (German at these widths), Opacity and Fill drop their
// "Opacity: " and "Fill: " labels and the row still holds one line (issue 693 follow-up).
void ui_layer_blend_row_stays_on_one_line_in_narrow_panel() {
  using Access = patchy::ui::MainWindowTestAccess;
  auto& manager = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&manager] { manager.set_language(QStringLiteral("en"), false); });
  for (const auto& code : {QStringLiteral("en"), QStringLiteral("de")}) {
    CHECK(manager.set_language(code, false));
    auto&& [window, canvas] = ShownWindowFixture{};
    patchy::Document document(320, 240, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_pixels(320, 240, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    document.add_pixel_layer("Sky", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(90, 150, 220)));
    document.add_pixel_layer("Hills", solid_pixels(320, 240, patchy::PixelFormat::rgba8(), QColor(70, 140, 60)));
    window.add_document_session(std::move(document), QStringLiteral("Narrow Layers"));
    QApplication::processEvents();
    auto* layers_page = window.findChild<QWidget*>(QStringLiteral("layersDock"));
    auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
    auto* overflow =
        layers_page != nullptr ? layers_page->findChild<QScrollArea*>(QStringLiteral("rightDockOverflowScroll")) : nullptr;
    auto* combo = dynamic_cast<patchy::ui::PopupAwareComboBox*>(
        window.findChild<QComboBox*>(QStringLiteral("layerBlendModeCombo")));
    auto* opacity = window.findChild<QSpinBox*>(QStringLiteral("layerOpacitySpin"));
    auto* fill = window.findChild<QSpinBox*>(QStringLiteral("layerFillOpacitySpin"));
    auto* filter = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
    auto* filter_button = window.findChild<QToolButton*>(QStringLiteral("layerFilterButton"));
    CHECK(panel != nullptr && overflow != nullptr && combo != nullptr && opacity != nullptr && fill != nullptr);
    CHECK(filter != nullptr && filter_button != nullptr);
    const auto settle = [] { settle_panel_rows(3); };
    const auto normal_name = patchy::ui::blend_mode_name(patchy::BlendMode::Normal);
    const auto long_name = patchy::ui::blend_mode_name(patchy::BlendMode::LinearDodge);

    // The opening width: the box is as wide as before the row could narrow, its longest
    // name plus the slack of a scroll bar and 8 px, and shows every name whole.
    const auto opening = Access::right_dock_content_minimum_width(window);
    Access::set_right_dock_stack_width(window, opening + 80);
    settle();
    const auto natural = combo->width();
    const auto scroll_extent = combo->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, combo);
    CHECK(natural == combo->longest_entry_box_width() + scroll_extent + 8);
    CHECK(natural == combo->sizeHint().width());
    combo->setCurrentIndex(combo->findData(static_cast<int>(patchy::BlendMode::LinearDodge)));
    QApplication::processEvents();
    CHECK(combo->displayed_text() == long_name);
    CHECK(combo->hover_text() == combo->toolTip());
    CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
    CHECK(opacity->x() == combo->geometry().right() + 1 + 6);
    combo->setCurrentIndex(combo->findData(static_cast<int>(patchy::BlendMode::Normal)));
    QApplication::processEvents();

    const auto shrink_minimum = combo->minimumSizeHint().width();
    CHECK(shrink_minimum < natural);
    CHECK(patchy::ui::combo_box_text_room(*combo, shrink_minimum) >= combo->fontMetrics().horizontalAdvance(normal_name));
    // Opacity and Fill as the row counts them (their measured minimum widths, not the bare hints).
    const auto opacity_width = layout_item_width(*opacity);
    const auto fill_width = layout_item_width(*fill);
    const auto one_line_minimum = shrink_minimum + opacity_width + fill_width + 12;
    // The same once the fields have dropped their labels.
    const auto unlabelled_minimum =
        shrink_minimum + unlabelled_item_width(*opacity) + unlabelled_item_width(*fill) + 12;

    for (const int width : {346, 293}) {
      Access::set_right_dock_stack_width(window, width);
      settle();
      const auto content_right = filter_button->mapTo(panel, QPoint(filter_button->width() - 1, 0)).x();
      const auto content_width = content_right + 1 - combo->x();
      const bool fits = one_line_minimum <= content_width;
      std::cout << "[INFO] " << code.toStdString() << " column " << width << ": row room " << content_width
                << " px, narrowest one-line row " << one_line_minimum << " px (blend box at least "
                << shrink_minimum << " px), blend box " << combo->width() << " of " << natural << " px\n";
      // English keeps one line at both of the issue's widths. The 293 px one has only a
      // few pixels to spare, so it is pinned where the release fonts are (Windows).
      if (code == QStringLiteral("en") && width == 346) {
        CHECK(fits);
      }
#ifdef Q_OS_WIN
      if (code == QStringLiteral("en")) {
        CHECK(fits);
      }
#endif
      CHECK(!overflow->horizontalScrollBar()->isVisible());
      // The labels show exactly where the labelled row fits; both fields agree.
      const bool dropped = patchy::ui::toolbar_spinbox_prefix_dropped(opacity);
      CHECK(patchy::ui::toolbar_spinbox_prefix_dropped(fill) == dropped);
      CHECK(dropped == (!fits && unlabelled_minimum <= content_width));
      CHECK(opacity->prefix().isEmpty() == dropped && fill->prefix().isEmpty() == dropped);
      // Opacity and Fill are never narrowed, clipped or hidden; spare width widens them.
      CHECK(opacity->isVisible() && fill->isVisible());
      CHECK(opacity->width() >= (dropped ? unlabelled_item_width(*opacity) : opacity_width));
      CHECK(fill->width() >= (dropped ? unlabelled_item_width(*fill) : fill_width));
      CHECK(fill->geometry().right() <= content_right);
      CHECK(combo->geometry().right() <= content_right);
      CHECK(combo->width() >= shrink_minimum);
      CHECK(filter->y() > fill->geometry().bottom());
      if (fits) {
        CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
        CHECK(fill->geometry().center().y() == opacity->geometry().center().y());
        CHECK(opacity->x() == combo->geometry().right() + 1 + 6);
        CHECK(fill->x() == opacity->geometry().right() + 1 + 6);
        CHECK(combo->width() == std::min(natural, content_width - opacity->width() - fill->width() - 12));
        // The row ends where the filter row does (issue 680 follow-up).
        CHECK(fill->geometry().right() == content_right);
        CHECK(combo->displayed_text() == normal_name);
      } else if (dropped) {
        // Too narrow for the smallest box beside the labelled fields: without the labels the
        // row holds one line and ends where the filter row does.
        CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
        CHECK(fill->geometry().center().y() == opacity->geometry().center().y());
        CHECK(opacity->x() == combo->geometry().right() + 1 + 6);
        CHECK(fill->x() == opacity->geometry().right() + 1 + 6);
        CHECK(combo->width() == std::min(natural, content_width - opacity->width() - fill->width() - 12));
        CHECK(fill->geometry().right() == content_right);
      } else {
        // Too narrow even without the labels: the row wraps as before (#96, #199).
        CHECK(opacity->y() > combo->geometry().bottom());
        CHECK(opacity->x() == combo->x());
      }
      if (code == QStringLiteral("en") && width == 293 && fits) {
        // A long mode name in the narrowed box.
        combo->setCurrentIndex(combo->findData(static_cast<int>(patchy::BlendMode::LinearDodge)));
        QApplication::processEvents();
        const auto shown = combo->displayed_text();
        CHECK(shown != long_name);
        CHECK(shown.endsWith(QChar(0x2026)));
        CHECK(combo->fontMetrics().horizontalAdvance(shown) <= patchy::ui::combo_box_text_room(*combo));
        CHECK(combo->currentText() == long_name);
        CHECK(combo->hover_text() == combo->toolTip() + QLatin1Char('\n') + long_name);
        // The open list is wider than the box: every entry shows whole.
        combo->showPopup();
        QApplication::processEvents();
        auto* list = combo->view();
        CHECK(list->isVisible());
        CHECK(list->window()->width() > combo->width());
        for (int row = 0; row < combo->count(); ++row) {
          CHECK(patchy::ui::combo_list_entry_width(*combo, row) <= list->viewport()->width());
        }
        combo->hidePopup();
        QApplication::processEvents();
      }
      save_widget_artifact("ui_layer_blend_row_one_line_" + code.toStdString() + "_" + std::to_string(width), *panel);
      combo->setCurrentIndex(combo->findData(static_cast<int>(patchy::BlendMode::Normal)));
      QApplication::processEvents();
    }

    // Wide again: the box takes its full width back.
    Access::set_right_dock_stack_width(window, opening + 80);
    settle();
    CHECK(combo->width() == natural);
    CHECK(std::abs(opacity->geometry().center().y() - combo->geometry().center().y()) <= 1);
    CHECK(!patchy::ui::toolbar_spinbox_prefix_dropped(opacity) && !patchy::ui::toolbar_spinbox_prefix_dropped(fill));
  }
}

patchy::Document make_name_filter_document() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer group(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group);
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Hero",
                                solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
  document.add_layer(std::move(group));
  return document;
}

void ui_layer_filter_shows_matching_rows_and_ancestor_folders() {
  auto document = make_name_filter_document();
  const auto background_id = document.layers()[0].id();
  document.set_active_layer(background_id);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Layer Name Filter"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);
  CHECK(filter_edit->isEnabled());
  CHECK(layer_list->count() == 3);

  filter_edit->setText(QStringLiteral("hero"));
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Hero")) != nullptr);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Assets")) != nullptr);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Background")) == nullptr);
  // The filtered-out active layer stays active in the document; the list just
  // shows no selection.
  CHECK(layer_list->selectedItems().isEmpty());
  const auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(doc.active_layer_id() == background_id);

  filter_edit->clear();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Background")) != nullptr);
  save_widget_artifact("ui_layer_name_filter", window);
}

void ui_layer_filter_reveals_matches_inside_collapsed_folders() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::Layer group(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group);
  group.metadata()[patchy::kLayerMetadataGroupExpanded] = "false";
  group.add_child(patchy::Layer(document.allocate_layer_id(), "Hero",
                                solid_pixels(8, 8, patchy::PixelFormat::rgba8(), QColor(220, 40, 40))));
  document.add_layer(std::move(group));

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Filter Collapsed Folder"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);
  CHECK(layer_list->count() == 2);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Hero")) == nullptr);

  filter_edit->setText(QStringLiteral("hero"));
  QApplication::processEvents();
  CHECK(require_layer_item(*layer_list, QStringLiteral("Hero")) != nullptr);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Assets"))
            ->data(patchy::ui::kLayerGroupExpandedRole)
            .toBool());

  filter_edit->clear();
  QApplication::processEvents();
  CHECK(find_layer_item(*layer_list, QStringLiteral("Hero")) == nullptr);
  CHECK(!require_layer_item(*layer_list, QStringLiteral("Assets"))
             ->data(patchy::ui::kLayerGroupExpandedRole)
             .toBool());
}

void ui_layer_filter_reapplies_after_layer_rename() {
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(make_name_filter_document(), QStringLiteral("Filter Rename"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);

  filter_edit->setText(QStringLiteral("hero"));
  QApplication::processEvents();
  auto* hero_item = require_layer_item(*layer_list, QStringLiteral("Hero"));
  const auto hero_id = static_cast<patchy::LayerId>(hero_item->data(patchy::ui::kLayerIdRole).toULongLong());
  CHECK(layer_list->count() == 2);

  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  doc.find_layer(hero_id)->set_name("Sky");
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  CHECK(layer_list->count() == 0);

  doc.find_layer(hero_id)->set_name("Hero");
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Hero")) != nullptr);
}

void ui_layer_filter_blocks_layer_drag_reorder() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Red Layer",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(220, 40, 40)));
  document.add_pixel_layer("Green Layer",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(40, 180, 80)));
  document.add_pixel_layer("Blue Sky",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(40, 90, 220)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Filter Drag Block"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);

  filter_edit->setText(QStringLiteral("layer"));
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Red Layer"));
  const auto red_id = static_cast<patchy::LayerId>(red_item->data(patchy::ui::kLayerIdRole).toULongLong());
  auto* green_item = require_layer_item(*layer_list, QStringLiteral("Green Layer"));
  const auto green_rect = layer_list->visualItemRect(green_item);

  send_layer_drop(*layer_list, QPoint(2, green_rect.top() + 2), {red_id});
  process_events_for(1);
  const auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(doc.layers()[0].name() == "Red Layer");
  CHECK(doc.layers()[1].name() == "Green Layer");
  CHECK(doc.layers()[2].name() == "Blue Sky");
  CHECK(layer_list->count() == 2);

  // Control: the same drop reorders once the filter is cleared.
  filter_edit->clear();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  const auto top_rect = layer_list->visualItemRect(layer_list->item(0));
  send_layer_drop(*layer_list, QPoint(2, top_rect.top() + 2), {red_id});
  process_events_for(1);
  CHECK(layer_list->row(require_layer_item(*layer_list, QStringLiteral("Red Layer"))) == 0);
}

void ui_layer_filter_persists_across_document_tabs() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(tabs != nullptr);
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);

  window.add_document_session(make_name_filter_document(), QStringLiteral("Filter Tab A"));
  QApplication::processEvents();
  auto* hero_canvas = tabs->currentWidget();

  patchy::Document boat_document(48, 48, patchy::PixelFormat::rgb8());
  boat_document.add_pixel_layer("Boat",
                                solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(40, 90, 220)));
  window.add_document_session(std::move(boat_document), QStringLiteral("Filter Tab B"));
  QApplication::processEvents();
  auto* boat_canvas = tabs->currentWidget();

  filter_edit->setText(QStringLiteral("hero"));
  QApplication::processEvents();
  CHECK(layer_list->count() == 0);

  tabs->setCurrentWidget(hero_canvas);
  QApplication::processEvents();
  CHECK(filter_edit->text() == QStringLiteral("hero"));
  CHECK(layer_list->count() == 2);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Hero")) != nullptr);

  tabs->setCurrentWidget(boat_canvas);
  QApplication::processEvents();
  CHECK(filter_edit->text() == QStringLiteral("hero"));
  CHECK(layer_list->count() == 0);
}

void ui_layer_filter_empty_match_keeps_document_state() {
  auto document = make_name_filter_document();
  const auto background_id = document.layers()[0].id();
  document.set_active_layer(background_id);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Filter Empty Match"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);

  filter_edit->setText(QStringLiteral("zzz"));
  QApplication::processEvents();
  CHECK(layer_list->count() == 0);
  const auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(doc.active_layer_id() == background_id);

  filter_edit->clear();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  CHECK(layer_list->currentItem() != nullptr);
  CHECK(static_cast<patchy::LayerId>(
            layer_list->currentItem()->data(patchy::ui::kLayerIdRole).toULongLong()) == background_id);
}

void ui_layer_filter_reveal_clears_filter_for_hidden_target() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  const auto background_id = document.layers()[0].id();
  patchy::Layer group(document.allocate_layer_id(), "Assets", patchy::LayerKind::Group);
  auto boat = patchy::Layer(document.allocate_layer_id(), "Boat",
                            solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40, 80, 220)));
  boat.set_bounds(patchy::Rect{12, 12, 12, 12});
  group.add_child(std::move(boat));
  document.add_layer(std::move(group));
  document.set_active_layer(background_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Filter Reveal Target"));
  QApplication::processEvents();

  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);

  filter_edit->setText(QStringLiteral("background"));
  QApplication::processEvents();
  CHECK(layer_list->count() == 1);
  CHECK(find_layer_item(*layer_list, QStringLiteral("Boat")) == nullptr);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  const auto click = canvas->widget_position_for_document_point(QPoint(16, 16));
  send_mouse(*canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();

  CHECK(filter_edit->text().isEmpty());
  auto* boat_item = require_layer_item(*layer_list, QStringLiteral("Boat"));
  CHECK(boat_item->isSelected());
  CHECK(layer_list->currentItem() == boat_item);
}

void ui_layer_filter_drag_attempt_reports_error_without_selection_sweep() {
  patchy::Document document(48, 48, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Red Layer",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(220, 40, 40)));
  document.add_pixel_layer("Green Layer",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(40, 180, 80)));
  document.add_pixel_layer("Blue Sky",
                           solid_pixels(48, 48, patchy::PixelFormat::rgb8(), QColor(40, 90, 220)));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Filter Drag Feedback"));
  show_window(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* filter_edit = window.findChild<QLineEdit*>(QStringLiteral("layerNameFilterEdit"));
  CHECK(layer_list != nullptr);
  CHECK(filter_edit != nullptr);

  filter_edit->setText(QStringLiteral("layer"));
  QApplication::processEvents();
  CHECK(layer_list->count() == 2);

  auto* green_item = require_layer_item(*layer_list, QStringLiteral("Green Layer"));
  auto* green_name = layer_list->itemWidget(green_item)->findChild<QLabel*>(QStringLiteral("layerRowName"));
  CHECK(green_name != nullptr);
  const auto press_point = green_name->rect().center();
  send_mouse(*green_name, QEvent::MouseButtonPress, press_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*green_name, QEvent::MouseMove, press_point + QPoint(0, 60), Qt::NoButton, Qt::LeftButton);
  CHECK(window.statusBar()->currentMessage() ==
        QStringLiteral("Clear the layer name filter to reorder layers"));

  // The button is still down; the leftover moves the platform would deliver to
  // the viewport must not turn into a drag-selection sweep across the rows.
  auto* red_item = require_layer_item(*layer_list, QStringLiteral("Red Layer"));
  const auto red_center = layer_list->visualItemRect(red_item).center();
  send_mouse(*layer_list->viewport(), QEvent::MouseMove, red_center, Qt::NoButton, Qt::LeftButton);
  send_mouse(*layer_list->viewport(), QEvent::MouseButtonRelease, red_center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(layer_list->selectedItems().size() <= 1);
  CHECK(!red_item->isSelected());

  const auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(doc.layers()[0].name() == "Red Layer");
  CHECK(doc.layers()[1].name() == "Green Layer");
  CHECK(doc.layers()[2].name() == "Blue Sky");
}

// Bottom-to-top: Background, Folder [Child A visible, Child B hidden], Top Layer.
struct EyeTestLayerIds {
  patchy::LayerId background{0};
  patchy::LayerId folder{0};
  patchy::LayerId child_a{0};
  patchy::LayerId child_b{0};
  patchy::LayerId top{0};
};

EyeTestLayerIds build_eye_test_document(patchy::Document& document, bool folder_visible = true,
                                        bool child_b_visible = false) {
  EyeTestLayerIds ids;
  ids.background = document
                       .add_pixel_layer("Background",
                                        solid_pixels(64, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)))
                       .id();
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  ids.folder = group.id();
  group.set_visible(folder_visible);
  auto child_a = patchy::Layer(document.allocate_layer_id(), "Child A",
                               solid_pixels(16, 16, patchy::PixelFormat::rgba8(), QColor(40, 80, 220)));
  ids.child_a = child_a.id();
  group.add_child(std::move(child_a));
  auto child_b = patchy::Layer(document.allocate_layer_id(), "Child B",
                               solid_pixels(16, 16, patchy::PixelFormat::rgba8(), QColor(220, 80, 40)));
  child_b.set_visible(child_b_visible);
  ids.child_b = child_b.id();
  group.add_child(std::move(child_b));
  document.add_layer(std::move(group));
  ids.top = document
                .add_pixel_layer("Top Layer",
                                 solid_pixels(64, 64, patchy::PixelFormat::rgba8(), QColor(60, 200, 90)))
                .id();
  return ids;
}

QToolButton* layer_row_eye_button(QListWidget& layer_list, const QString& layer_name) {
  auto* item = require_layer_item(layer_list, layer_name);
  auto* row_widget = layer_list.itemWidget(item);
  CHECK(row_widget != nullptr);
  auto* eye = row_widget != nullptr
                  ? row_widget->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"))
                  : nullptr;
  CHECK(eye != nullptr);
  return eye;
}

// A real press/release pair on the eye (not QToolButton::click), so the list's
// Alt-isolate / sweep interception runs. The deferred handlers rebuild rows, so
// callers must re-fetch widgets afterwards.
void click_layer_row_eye(QListWidget& layer_list, const QString& layer_name,
                         Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  auto* eye = layer_row_eye_button(layer_list, layer_name);
  if (eye == nullptr) {
    return;
  }
  const auto center = eye->rect().center();
  send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, modifiers);
  send_mouse(*eye, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, modifiers);
  QApplication::processEvents();
  QApplication::processEvents();
}

bool document_layer_visible(patchy::Document& document, patchy::LayerId id) {
  const auto* layer = std::as_const(document).find_layer(id);
  CHECK(layer != nullptr);
  return layer != nullptr && layer->visible();
}

void ui_layer_eye_alt_click_isolates_and_restores() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Isolate"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  click_layer_row_eye(*layer_list, QStringLiteral("Top Layer"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(!document_layer_visible(doc, ids.background));
  CHECK(!document_layer_visible(doc, ids.folder));
  CHECK(!document_layer_visible(doc, ids.child_a));
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Top Layer"))->checkState() == Qt::Checked);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Background"))->checkState() == Qt::Unchecked);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Folder"))->checkState() == Qt::Unchecked);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Hid other layers"));
  save_widget_artifact("ui_layer_eye_alt_click_isolated", window);

  click_layer_row_eye(*layer_list, QStringLiteral("Top Layer"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(document_layer_visible(doc, ids.background));
  CHECK(document_layer_visible(doc, ids.folder));
  CHECK(document_layer_visible(doc, ids.child_a));
  // Child B was hidden before the isolation and must come back hidden.
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Background"))->checkState() == Qt::Checked);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Restored layer visibility"));
}

void ui_layer_eye_alt_click_folder_isolates_group() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Isolate Folder"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  click_layer_row_eye(*layer_list, QStringLiteral("Folder"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.folder));
  // The isolated folder's contents keep their own flags.
  CHECK(document_layer_visible(doc, ids.child_a));
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(!document_layer_visible(doc, ids.background));
  CHECK(!document_layer_visible(doc, ids.top));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Hid other layers"));

  click_layer_row_eye(*layer_list, QStringLiteral("Folder"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.folder));
  CHECK(document_layer_visible(doc, ids.child_a));
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(document_layer_visible(doc, ids.background));
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Restored layer visibility"));
}

void ui_layer_eye_alt_click_reisolate_keeps_original_snapshot() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Reisolate"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  click_layer_row_eye(*layer_list, QStringLiteral("Top Layer"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(!document_layer_visible(doc, ids.background));

  // Alt-clicking another eye while isolated switches the isolation target.
  click_layer_row_eye(*layer_list, QStringLiteral("Background"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.background));
  CHECK(!document_layer_visible(doc, ids.top));
  CHECK(!document_layer_visible(doc, ids.folder));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Hid other layers"));

  // The restore still returns to the true pre-isolation state, not to the
  // intermediate only-Top-visible state.
  click_layer_row_eye(*layer_list, QStringLiteral("Background"), Qt::AltModifier);
  CHECK(document_layer_visible(doc, ids.background));
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(document_layer_visible(doc, ids.folder));
  CHECK(document_layer_visible(doc, ids.child_a));
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Restored layer visibility"));
}

void ui_layer_eye_alt_click_after_external_change_starts_fresh() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Fresh Isolate"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  click_layer_row_eye(*layer_list, QStringLiteral("Top Layer"), Qt::AltModifier);
  CHECK(!document_layer_visible(doc, ids.background));

  // A manual visibility change invalidates the stored isolation snapshot.
  click_layer_row_eye(*layer_list, QStringLiteral("Background"));
  CHECK(document_layer_visible(doc, ids.background));

  click_layer_row_eye(*layer_list, QStringLiteral("Top Layer"), Qt::AltModifier);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Hid other layers"));
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(!document_layer_visible(doc, ids.background));

  // The restore returns to the state captured at the fresh isolation (Top and
  // Background visible, the folder still hidden from the first isolation).
  click_layer_row_eye(*layer_list, QStringLiteral("Top Layer"), Qt::AltModifier);
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Restored layer visibility"));
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(document_layer_visible(doc, ids.background));
  CHECK(!document_layer_visible(doc, ids.folder));
  CHECK(!document_layer_visible(doc, ids.child_a));
}

void ui_layer_eye_sweep_sets_crossed_rows_to_first_state() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  std::vector<patchy::LayerId> ids;
  ids.push_back(document
                    .add_pixel_layer("Keep Layer",
                                     solid_pixels(64, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)))
                    .id());
  for (const auto* name : {"Row Four", "Row Three", "Row Two", "Row One"}) {
    ids.push_back(document
                      .add_pixel_layer(name, solid_pixels(64, 64, patchy::PixelFormat::rgba8(),
                                                          QColor(40, 80, 220)))
                      .id());
  }

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Sweep"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* viewport = layer_list->viewport();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto selected_before = layer_list->selectedItems().size();
  auto* current_before = layer_list->currentItem();

  const auto sweep_over = [&](const QString& start_name, std::initializer_list<const char*> crossed) {
    auto* eye = layer_row_eye_button(*layer_list, start_name);
    if (eye == nullptr) {
      return;
    }
    const auto center = eye->rect().center();
    const auto column_x = viewport->mapFromGlobal(eye->mapToGlobal(center)).x();
    send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
    QApplication::processEvents();
    QApplication::processEvents();
    auto last_position = QPoint(column_x, 0);
    for (const auto* name : crossed) {
      auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
      last_position = QPoint(column_x, layer_list->visualItemRect(item).center().y());
      send_mouse(*viewport, QEvent::MouseMove, last_position, Qt::NoButton, Qt::LeftButton);
      QApplication::processEvents();
      QApplication::processEvents();
    }
    send_mouse(*viewport, QEvent::MouseButtonRelease, last_position, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
  };

  // Downward sweep from the top row hides every crossed eye.
  sweep_over(QStringLiteral("Row One"), {"Row Two", "Row Three", "Row Four"});
  CHECK(!document_layer_visible(doc, ids[4]));
  CHECK(!document_layer_visible(doc, ids[3]));
  CHECK(!document_layer_visible(doc, ids[2]));
  CHECK(!document_layer_visible(doc, ids[1]));
  CHECK(document_layer_visible(doc, ids[0]));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Row Three"))->checkState() == Qt::Unchecked);
  // The press-drag must not rubber-band rows into the selection.
  CHECK(layer_list->selectedItems().size() == selected_before);
  CHECK(layer_list->currentItem() == current_before);

  // Upward sweep from a hidden eye shows everything it crosses again.
  sweep_over(QStringLiteral("Row Four"), {"Row Three", "Row Two", "Row One"});
  CHECK(document_layer_visible(doc, ids[4]));
  CHECK(document_layer_visible(doc, ids[3]));
  CHECK(document_layer_visible(doc, ids[2]));
  CHECK(document_layer_visible(doc, ids[1]));
  CHECK(document_layer_visible(doc, ids[0]));
  CHECK(layer_list->selectedItems().size() == selected_before);
}

void ui_layer_eye_sweep_skips_disabled_and_off_column() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document, /*folder_visible=*/false, /*child_b_visible=*/true);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Sweep Skips"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* viewport = layer_list->viewport();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  // Children of the hidden folder have dimmed eyes (local-085); a sweep that starts
  // outside the folder leaves their stored flags alone.
  auto* eye = layer_row_eye_button(*layer_list, QStringLiteral("Background"));
  CHECK(eye != nullptr);
  auto center = eye->rect().center();
  auto column_x = viewport->mapFromGlobal(eye->mapToGlobal(center)).x();
  send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(!document_layer_visible(doc, ids.background));
  auto* child_a_item = require_layer_item(*layer_list, QStringLiteral("Child A"));
  const auto child_a_y = layer_list->visualItemRect(child_a_item).center().y();
  send_mouse(*viewport, QEvent::MouseMove, QPoint(column_x, child_a_y), Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  send_mouse(*viewport, QEvent::MouseButtonRelease, QPoint(column_x, child_a_y), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(document_layer_visible(doc, ids.child_a));
  CHECK(document_layer_visible(doc, ids.child_b));
  CHECK(!document_layer_visible(doc, ids.folder));

  // A drag that strays out of the eye column stops toggling: the folder row is
  // crossed at thumbnail x and its (enabled) eye must not flip.
  eye = layer_row_eye_button(*layer_list, QStringLiteral("Background"));
  CHECK(eye != nullptr);
  center = eye->rect().center();
  column_x = viewport->mapFromGlobal(eye->mapToGlobal(center)).x();
  send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(document_layer_visible(doc, ids.background));
  auto* folder_item = require_layer_item(*layer_list, QStringLiteral("Folder"));
  const auto off_column = QPoint(column_x + 60, layer_list->visualItemRect(folder_item).center().y());
  send_mouse(*viewport, QEvent::MouseMove, off_column, Qt::NoButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  send_mouse(*viewport, QEvent::MouseButtonRelease, off_column, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!document_layer_visible(doc, ids.folder));
  CHECK(document_layer_visible(doc, ids.background));
}

// A layer row part's rectangle in the list viewport's coordinates.
QRect layer_row_widget_rect_in_viewport(QListWidget& layer_list, const QString& layer_name,
                                        const QString& object_name) {
  auto* item = require_layer_item(layer_list, layer_name);
  auto* row_widget = layer_list.itemWidget(item);
  auto* part = row_widget != nullptr ? row_widget->findChild<QWidget*>(object_name) : nullptr;
  CHECK(part != nullptr);
  if (part == nullptr) {
    return {};
  }
  return {layer_list.viewport()->mapFromGlobal(part->mapToGlobal(QPoint(0, 0))), part->size()};
}

// Sends a mouse event to the widget Qt would deliver it to at `viewport_pos`.
void send_layer_list_mouse(QListWidget& layer_list, QPoint viewport_pos, QEvent::Type type,
                           Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  auto* viewport = layer_list.viewport();
  auto* target = viewport->childAt(viewport_pos);
  if (target == nullptr) {
    target = viewport;
  }
  send_mouse(*target, type, target->mapFrom(viewport, viewport_pos), Qt::LeftButton, buttons, modifiers);
}

void click_layer_list_at(QListWidget& layer_list, QPoint viewport_pos) {
  send_layer_list_mouse(layer_list, viewport_pos, QEvent::MouseButtonPress, Qt::LeftButton);
  send_mouse(*layer_list.viewport(), QEvent::MouseButtonRelease, viewport_pos, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
}

// local-076: the eye's click area is its whole column, not just the small button: the
// main line's full height, from the row's left edge to just past the eye, at every
// folder depth and on folder rows. The thumbnail beside it still selects the row.
void ui_layer_eye_column_press_toggles_like_the_eye() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Column"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  // A diagnostic picture for the card: the rows with the old hit zone (the button) on the
  // left and the new one (the column) on the right, at 2x.
  {
    const auto first = layer_list->visualItemRect(layer_list->item(0));
    const auto last = layer_list->visualItemRect(layer_list->item(layer_list->count() - 1));
    const QRect area(0, first.top(), std::min(layer_list->viewport()->width(), 220), last.bottom() - first.top() + 1);
    const auto rows = layer_list->viewport()->grab(area).toImage();
    QImage picture(rows.width() * 4 + 8, rows.height() * 2 + 36, QImage::Format_ARGB32_Premultiplied);
    picture.fill(QColor(40, 40, 40));
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (int panel = 0; panel < 2; ++panel) {
      const auto origin = QPoint(panel * (rows.width() * 2 + 8), 36);
      painter.drawImage(QRect(origin, rows.size() * 2), rows);
      painter.setPen(Qt::white);
      painter.drawText(QRect(origin.x(), 0, rows.width() * 2, 36), Qt::AlignCenter,
                       panel == 0 ? QStringLiteral("Before: the button") : QStringLiteral("After: the eye column"));
      for (int i = 0; i < layer_list->count(); ++i) {
        auto* row_widget = layer_list->itemWidget(layer_list->item(i));
        auto* eye_widget =
            row_widget != nullptr ? row_widget->findChild<QWidget*>(QStringLiteral("layerVisibilityCheck")) : nullptr;
        auto* main_widget =
            row_widget != nullptr ? row_widget->findChild<QWidget*>(QStringLiteral("layerMainRow")) : nullptr;
        if (eye_widget == nullptr || main_widget == nullptr) {
          continue;
        }
        const auto in_viewport = [&](QWidget* part) {
          return QRect(layer_list->viewport()->mapFromGlobal(part->mapToGlobal(QPoint(0, 0))), part->size());
        };
        auto zone = in_viewport(eye_widget);
        if (panel == 1) {
          const auto main_row = in_viewport(main_widget);
          zone = QRect(QPoint(main_row.left(), main_row.top()), QPoint(zone.right() + 2, main_row.bottom()));
        }
        zone.translate(-area.topLeft());
        const QRect scaled(origin + zone.topLeft() * 2, zone.size() * 2);
        const QColor color = panel == 0 ? QColor(255, 80, 80) : QColor(80, 220, 120);
        painter.fillRect(scaled, QColor(color.red(), color.green(), color.blue(), 90));
        painter.setPen(QPen(color, 1));
        painter.drawRect(scaled.adjusted(0, 0, -1, -1));
      }
    }
    painter.end();
    save_image_artifact("ui_layer_eye_column_local_076_hit_zones", picture);
  }

  struct Case {
    const char* name;
    patchy::LayerId id;
  };
  for (const auto& row : {Case{"Top Layer", ids.top}, Case{"Child A", ids.child_a}, Case{"Folder", ids.folder}}) {
    const auto name = QString::fromLatin1(row.name);
    const auto eye = layer_row_widget_rect_in_viewport(*layer_list, name, QStringLiteral("layerVisibilityCheck"));
    const auto main_row = layer_row_widget_rect_in_viewport(*layer_list, name, QStringLiteral("layerMainRow"));
    CHECK(main_row.height() > eye.height() + 8);  // there is room above and below the button
    // Each point is outside the button and inside the column; each press toggles.
    const QPoint points[] = {
        {eye.center().x(), main_row.top() + 1},     // above the eye
        {eye.center().x(), main_row.bottom() - 1},  // below it
        {eye.left() - 3, eye.center().y()},         // left of it
        {eye.right() + 2, eye.center().y()},        // right of it
    };
    auto expected = document_layer_visible(doc, row.id);
    for (const auto& point : points) {
      CHECK(!eye.contains(point));
      click_layer_list_at(*layer_list, point);
      expected = !expected;
      CHECK(document_layer_visible(doc, row.id) == expected);
    }
    CHECK(document_layer_visible(doc, row.id));  // an even number of toggles
  }

  // Rapid clicks in the column arrive as press/double-click pairs: both toggle.
  {
    const auto eye =
        layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Top Layer"), QStringLiteral("layerVisibilityCheck"));
    const auto main_row =
        layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Top Layer"), QStringLiteral("layerMainRow"));
    const QPoint below(eye.center().x(), main_row.bottom() - 1);
    click_layer_list_at(*layer_list, below);
    CHECK(!document_layer_visible(doc, ids.top));
    send_layer_list_mouse(*layer_list, below, QEvent::MouseButtonDblClick, Qt::LeftButton);
    send_mouse(*layer_list->viewport(), QEvent::MouseButtonRelease, below, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(document_layer_visible(doc, ids.top));
  }

  // The eye's tooltip shows over the whole column.
  {
    const auto eye_button = layer_row_eye_button(*layer_list, QStringLiteral("Background"));
    const auto eye =
        layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Background"), QStringLiteral("layerVisibilityCheck"));
    const auto main_row =
        layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Background"), QStringLiteral("layerMainRow"));
    const QPoint above(eye.center().x(), main_row.top() + 1);
    auto* target = layer_list->viewport()->childAt(above);
    CHECK(target != nullptr && target != eye_button);
    if (target != nullptr && eye_button != nullptr) {
      QToolTip::hideText();
      const auto local = target->mapFrom(layer_list->viewport(), above);
      QHelpEvent help(QEvent::ToolTip, local, target->mapToGlobal(local));
      QApplication::sendEvent(target, &help);
      QApplication::processEvents();
      CHECK(!eye_button->toolTip().isEmpty());
      CHECK(QToolTip::isVisible());
      CHECK(QToolTip::text() == eye_button->toolTip());
      QToolTip::hideText();
    }
  }

  // A press that starts in the column above the eye sweeps down it like one on the eye.
  {
    const auto eye =
        layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Top Layer"), QStringLiteral("layerVisibilityCheck"));
    const auto main_row =
        layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Top Layer"), QStringLiteral("layerMainRow"));
    const QPoint start(eye.left() - 3, main_row.top() + 1);
    send_layer_list_mouse(*layer_list, start, QEvent::MouseButtonPress, Qt::LeftButton);
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(!document_layer_visible(doc, ids.top));
    const QPoint over_folder(start.x(),
                             layer_list->visualItemRect(require_layer_item(*layer_list, QStringLiteral("Folder")))
                                 .center()
                                 .y());
    send_mouse(*layer_list->viewport(), QEvent::MouseMove, over_folder, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    QApplication::processEvents();
    send_mouse(*layer_list->viewport(), QEvent::MouseButtonRelease, over_folder, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(!document_layer_visible(doc, ids.folder));
    CHECK(document_layer_visible(doc, ids.background));
  }

  // The thumbnail just past the column selects its row and leaves the eye alone.
  {
    const auto thumbnail = layer_row_widget_rect_in_viewport(*layer_list, QStringLiteral("Background"),
                                                             QStringLiteral("layerContentThumbnail"));
    click_layer_list_at(*layer_list, thumbnail.center());
    CHECK(document_layer_visible(doc, ids.background));
    CHECK(layer_list->currentItem() == require_layer_item(*layer_list, QStringLiteral("Background")));
  }
}

// GitHub issue 407: a sweep that leaves the list's bottom edge keeps it scrolling
// and hides every row that scrolls under the pointer; swept rows never flip back
// when the drag reverses over them, and a plain click still toggles one eye.
void ui_layer_eye_sweep_autoscrolls_past_the_list_edge() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgb8());
  const auto background_id =
      document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)))
          .id();
  std::vector<patchy::LayerId> ids;
  constexpr int kLayerCount = 24;
  for (int index = 0; index < kLayerCount; ++index) {
    const auto name = QStringLiteral("Layer %1").arg(index + 1, 2, 10, QLatin1Char('0')).toStdString();
    patchy::Layer layer(document.allocate_layer_id(), name,
                        solid_pixels(12, 12, patchy::PixelFormat::rgba8(), QColor(40 + index * 8, 90, 220 - index * 6)));
    layer.set_bounds(patchy::Rect{(index % 8) * 18 + 6, (index / 8) * 36 + 10, 12, 12});
    ids.push_back(layer.id());
    document.add_layer(std::move(layer));
  }

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Sweep Scroll"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  layer_list->setFixedHeight(200);
  QApplication::processEvents();
  auto* viewport = layer_list->viewport();
  auto* scroll = layer_list->verticalScrollBar();
  CHECK(scroll != nullptr);
  CHECK(scroll->maximum() > 0);
  scroll->setValue(scroll->minimum());
  QApplication::processEvents();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto selected_before = layer_list->selectedItems().size();

  auto* eye = layer_row_eye_button(*layer_list, QStringLiteral("Layer 24"));
  CHECK(eye != nullptr);
  const auto center = eye->rect().center();
  const auto column_x = viewport->mapFromGlobal(eye->mapToGlobal(center)).x();
  const auto row_y = [&](const char* name) {
    return layer_list->visualItemRect(require_layer_item(*layer_list, QString::fromLatin1(name))).center().y();
  };
  const auto move_to = [&](QPoint position) {
    send_mouse(*viewport, QEvent::MouseMove, position, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    QApplication::processEvents();
  };
  send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(!document_layer_visible(doc, ids[23]));

  // Down two rows, back up over them, then on: the swept rows stay hidden.
  move_to(QPoint(column_x, row_y("Layer 22")));
  move_to(QPoint(column_x, row_y("Layer 23")));
  CHECK(!document_layer_visible(doc, ids[22]));
  CHECK(!document_layer_visible(doc, ids[21]));
  CHECK(document_layer_visible(doc, ids[20]));

  // Past the bottom edge, drifting sideways off the column: the list scrolls to
  // its end and every row it brings under the pointer is hidden.
  const QPoint below(column_x + 30, viewport->height() + 24);
  move_to(below);
  for (int tick = 0; tick < 100 && scroll->value() < scroll->maximum(); ++tick) {
    QTest::qWait(50);
  }
  QTest::qWait(50);
  QApplication::processEvents();
  CHECK(scroll->value() == scroll->maximum());
  send_mouse(*viewport, QEvent::MouseButtonRelease, below, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  for (const auto id : ids) {
    CHECK(!document_layer_visible(doc, id));
  }
  // The Background row is the last row; it was crossed too.
  CHECK(!document_layer_visible(doc, background_id));
  CHECK(layer_list->selectedItems().size() == selected_before);
  CHECK(QWidget::mouseGrabber() == nullptr);

  // The release stopped the scrolling.
  scroll->setValue(scroll->minimum());
  QTest::qWait(200);
  CHECK(scroll->value() == scroll->minimum());

  // A plain click still toggles exactly one eye.
  click_layer_row_eye(*layer_list, QStringLiteral("Layer 22"));
  CHECK(document_layer_visible(doc, ids[21]));
  CHECK(!document_layer_visible(doc, ids[20]));
  CHECK(!document_layer_visible(doc, ids[22]));
}

// GitHub issue 407 pictures: a short stack before and after one press-drag down
// the eye column (Dark).
void ui_layer_eye_sweep_issue_407_shots() {
  patchy::Document document(240, 160, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(240, 160, patchy::PixelFormat::rgb8(), QColor(236, 236, 236)));
  const std::array<QColor, 5> colors{QColor(220, 70, 60), QColor(240, 170, 40), QColor(70, 170, 90),
                                     QColor(60, 120, 220), QColor(150, 80, 200)};
  for (int index = 0; index < 5; ++index) {
    patchy::Layer layer(document.allocate_layer_id(), "Shape " + std::to_string(index + 1),
                        solid_pixels(70, 70, patchy::PixelFormat::rgba8(), colors[index]));
    layer.set_bounds(patchy::Rect{12 + index * 36, 20 + (index % 2) * 50, 70, 70});
    document.add_layer(std::move(layer));
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
  window.add_document_session(std::move(document), QStringLiteral("Eye Sweep"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* viewport = layer_list->viewport();
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  canvas->force_refresh();
  QApplication::processEvents();
  save_widget_artifact("ui_layer_eye_sweep_issue_407_before", window);

  auto* eye = layer_row_eye_button(*layer_list, QStringLiteral("Shape 5"));
  CHECK(eye != nullptr);
  const auto center = eye->rect().center();
  const auto column_x = viewport->mapFromGlobal(eye->mapToGlobal(center)).x();
  send_mouse(*eye, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  QApplication::processEvents();
  QPoint last(column_x, 0);
  for (const auto* name : {"Shape 4", "Shape 3", "Shape 2"}) {
    last = QPoint(column_x,
                  layer_list->visualItemRect(require_layer_item(*layer_list, QString::fromLatin1(name))).center().y());
    send_mouse(*viewport, QEvent::MouseMove, last, Qt::NoButton, Qt::LeftButton);
    QApplication::processEvents();
    QApplication::processEvents();
  }
  send_mouse(*viewport, QEvent::MouseButtonRelease, last, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  int hidden = 0;
  for (const auto& layer : std::as_const(doc).layers()) {
    hidden += layer.visible() ? 0 : 1;
  }
  CHECK(hidden == 4);
  canvas->force_refresh();
  QApplication::processEvents();
  save_widget_artifact("ui_layer_eye_sweep_issue_407_after", window);
}

// A stack with a group, a clipped layer and a masked layer for the row-spacing checks and the
// issue 397 follow-up pictures (Seth, October 25: the eye, clip badge and thumbnail sat too
// far apart).
patchy::Document make_layer_row_spacing_document() {
  patchy::Document document(96, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background", solid_pixels(96, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  document.add_pixel_layer("Base Shape", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(60, 120, 220)));
  auto& clipped = document.add_pixel_layer("Clipped Color",
                                           solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(230, 90, 40)));
  clipped.set_clipped(true);
  auto& masked =
      document.add_pixel_layer("Masked Layer", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(70, 170, 90)));
  patchy::PixelBuffer mask_pixels(96, 64, patchy::PixelFormat::gray8());
  mask_pixels.clear(255);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 48; ++x) {
      *mask_pixels.pixel(x, y) = 0;
    }
  }
  masked.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 96, 64}, std::move(mask_pixels), 0, false});
  patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
  for (const auto* name : {"Child Two", "Child One"}) {
    group.add_child(patchy::Layer(document.allocate_layer_id(), name,
                                  solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(150, 80, 200))));
  }
  document.add_layer(std::move(group));
  return document;
}

QRect layer_row_part_rect(QListWidget& layer_list, const char* row_name, const char* part) {
  auto* row = layer_list.itemWidget(require_layer_item(layer_list, QString::fromLatin1(row_name)));
  CHECK(row != nullptr);
  auto* widget = row != nullptr ? row->findChild<QWidget*>(QString::fromLatin1(part)) : nullptr;
  CHECK(widget != nullptr);
  if (widget == nullptr) {
    return {};
  }
  return QRect(widget->mapTo(layer_list.viewport(), QPoint()), widget->size());
}

// The eye, the clip badge and the thumbnail sit close together, and the click targets keep
// their size. A document with a folder gives every row the (small) arrow slot so thumbnails
// line up, and a child sits one 16 px step right of its folder (issue 386 follow-up). Saves
// the issue 397 follow-up pictures in Dark and Light.
void ui_layer_row_spacing_keeps_eye_clip_and_thumbnail_close() {
  SettingsValueRestorer thumbnail_size_setting(QString::fromLatin1(patchy::ui::kLayerThumbnailSizeSettingsKey));
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restore(scheme);
    const std::string scheme_name = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    auto&& [window, canvas] = ShownWindowFixture{};
    patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
    window.add_document_session(make_layer_row_spacing_document(), QStringLiteral("Row Spacing"));
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock"));
    CHECK(layers_dock != nullptr);
    if (layers_dock != nullptr) {
      save_widget_artifact("ui_layer_row_spacing_" + scheme_name, *layers_dock);
    }

    for (const auto* size_action : {"layerThumbnailSizeSmallAction", "layerThumbnailSizeLargeAction",
                                    "layerThumbnailSizeMediumAction"}) {
      require_action(window, size_action)->trigger();
      QApplication::processEvents();
      const auto eye = layer_row_part_rect(*layer_list, "Base Shape", "layerVisibilityCheck");
      const auto base_thumbnail = layer_row_part_rect(*layer_list, "Base Shape", "layerContentThumbnail");
      const auto clip = layer_row_part_rect(*layer_list, "Clipped Color", "layerClippingBadgeButton");
      const auto clipped_thumbnail = layer_row_part_rect(*layer_list, "Clipped Color", "layerContentThumbnail");
      const auto folder_arrow = layer_row_part_rect(*layer_list, "Group", "layerFolderDisclosureButton");
      const auto folder_thumbnail = layer_row_part_rect(*layer_list, "Group", "layerContentThumbnail");
      const auto child_thumbnail = layer_row_part_rect(*layer_list, "Child One", "layerContentThumbnail");
      const auto masked_thumbnail = layer_row_part_rect(*layer_list, "Masked Layer", "layerContentThumbnail");
      const auto mask_thumbnail = layer_row_part_rect(*layer_list, "Masked Layer", "layerMaskThumbnail");
      // Click targets keep their size.
      CHECK(eye.width() >= 22 && eye.height() >= 22);
      CHECK(folder_arrow.width() >= 12 && folder_arrow.width() <= 14);
      CHECK(folder_arrow.height() >= 20);
      // A plain row's thumbnail follows the eye past the arrow slot, in the folder's column.
      CHECK(base_thumbnail.left() - eye.right() - 1 <= 6 + 14 + 6);
      CHECK(base_thumbnail.left() == folder_thumbnail.left());
      CHECK(masked_thumbnail.left() == base_thumbnail.left());
      // The clip badge takes that slot and centers on the base thumbnail below it.
      CHECK(clip.left() == base_thumbnail.left());
      CHECK(std::abs(clip.center().x() - base_thumbnail.center().x()) <= 1);
      CHECK(clipped_thumbnail.left() - clip.right() - 1 <= 6);
      // The folder arrow follows the eye; the children sit one step past the folder glyph.
      CHECK(folder_arrow.left() - eye.right() - 1 <= 6);
      CHECK(child_thumbnail.left() == folder_thumbnail.left() + 16);
      // The mask still follows its content thumbnail.
      CHECK(mask_thumbnail.left() > masked_thumbnail.right());
      CHECK(mask_thumbnail.left() - masked_thumbnail.right() - 1 <= 30);
    }
  }
}

// GitHub issue 386 follow-up (philipzae's mockups): content thumbnails sit in one column per
// nesting depth whatever the row carries (arrow, mask, link, adjustment glyph), a child's
// column is one 16 px step right of its folder's, masks and names line up per depth too, and a
// clipped row's badge takes its depth's thumbnail column (#397). Holds at every Thumbnail Size;
// a document without folders keeps the eye and thumbnail close. Saves the before/after pictures
// and the footer with the Animation Preview icon.
patchy::Document make_layer_column_document() {
  patchy::Document document(96, 64, patchy::PixelFormat::rgb8());
  const auto masked_layer = [&](const char* name, QColor color) {
    patchy::Layer layer(document.allocate_layer_id(), name, solid_pixels(96, 64, patchy::PixelFormat::rgba8(), color));
    patchy::PixelBuffer mask(96, 64, patchy::PixelFormat::gray8());
    mask.clear(255);
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 40; ++x) {
        *mask.pixel(x, y) = 0;
      }
    }
    layer.set_mask(patchy::LayerMask{patchy::Rect{0, 0, 96, 64}, std::move(mask), 0, false});
    return layer;
  };
  document.add_pixel_layer("Sky", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(90, 150, 230)));
  document.add_layer(masked_layer("Sun", QColor(250, 200, 40)));
  patchy::Layer outer(document.allocate_layer_id(), "Outer", patchy::LayerKind::Group);
  outer.add_child(patchy::Layer(document.allocate_layer_id(), "Mid Base",
                                solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(60, 150, 70))));
  patchy::Layer clipped(document.allocate_layer_id(), "Clipped Color",
                        solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(230, 90, 40)));
  clipped.set_clipped(true);
  outer.add_child(std::move(clipped));
  outer.add_child(masked_layer("Mid Masked", QColor(150, 80, 200)));
  patchy::Layer inner(document.allocate_layer_id(), "Inner", patchy::LayerKind::Group);
  inner.add_child(patchy::Layer(document.allocate_layer_id(), "Deep Plain",
                                solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(200, 200, 90))));
  inner.add_child(masked_layer("Deep Masked", QColor(40, 170, 170)));
  outer.add_child(std::move(inner));
  document.add_layer(std::move(outer));
  patchy::Layer levels(document.allocate_layer_id(), "Levels", patchy::LayerKind::Adjustment);
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Levels;
  settings.levels = patchy::LevelsAdjustment{20, 230, 110};
  patchy::configure_adjustment_layer(levels, settings);
  document.add_layer(std::move(levels));
  return document;
}

void ui_layer_rows_line_up_thumbnails_by_depth() {
  SettingsValueRestorer thumbnail_size_setting(QString::fromLatin1(patchy::ui::kLayerThumbnailSizeSettingsKey));
  ColorSchemeRestorer restore(patchy::ui::ColorSchemePreference::Dark);
  auto&& [window, canvas] = ShownWindowFixture{};
  patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
  // Tall enough that the pictures show every row at Large.
  window.resize(window.width(), 1180);
  window.add_document_session(make_layer_column_document(), QStringLiteral("Layer Columns"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock"));
  CHECK(layer_list != nullptr && layers_dock != nullptr);
  if (layer_list == nullptr || layers_dock == nullptr) {
    return;
  }
  const auto left_of = [&](const char* row_name, const char* part) {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QString::fromLatin1(row_name)));
    auto* widget = row != nullptr ? row->findChild<QWidget*>(QString::fromLatin1(part)) : nullptr;
    return widget != nullptr && widget->isVisible() ? widget->mapTo(layer_list->viewport(), QPoint()).x() : -1;
  };
  struct Row {
    const char* name;
    int depth;
    bool masked;
    bool clipped;
  };
  const std::array<Row, 10> rows{{
      {"Levels", 0, false, false},
      {"Outer", 0, false, false},
      {"Inner", 1, false, false},
      {"Deep Masked", 2, true, false},
      {"Deep Plain", 2, false, false},
      {"Mid Masked", 1, true, false},
      {"Clipped Color", 1, false, true},
      {"Mid Base", 1, false, false},
      {"Sun", 0, true, false},
      {"Sky", 0, false, false},
  }};
  constexpr int kStep = 16;
  struct Size {
    const char* action;
    const char* artifact;
    bool thumbnails;
  };
  for (const auto& size : {Size{"layerThumbnailSizeMediumAction", "issue386_columns_medium", true},
                           Size{"layerThumbnailSizeLargeAction", "issue386_columns_large", true},
                           Size{"layerThumbnailSizeSmallAction", "issue386_columns_small", true},
                           Size{"layerThumbnailSizeNoneAction", "issue386_columns_none", false}}) {
    require_action(window, size.action)->trigger();
    QApplication::processEvents();
    save_widget_artifact(size.artifact, *layers_dock);
    const auto thumbnail_column = size.thumbnails ? left_of("Sky", "layerContentThumbnail") : -1;
    const auto mask_column = left_of("Sun", "layerMaskThumbnail");
    const auto name_column = left_of("Sky", "layerRowName");
    CHECK(mask_column > 0 && name_column > 0);
    for (const auto& row : rows) {
      const auto shift = row.depth * kStep;
      if (size.thumbnails) {
        const auto first_tile = row.clipped ? left_of(row.name, "layerClippingBadgeButton")
                                            : left_of(row.name, "layerContentThumbnail");
        if (first_tile != thumbnail_column + shift) {
          fprintf(stderr, "  %s %s: first tile at %d, column %d\n", size.action, row.name, first_tile,
                  thumbnail_column + shift);
        }
        CHECK(first_tile == thumbnail_column + shift);
      }
      if (row.masked) {
        CHECK(left_of(row.name, "layerMaskThumbnail") == mask_column + shift);
      } else if (!row.clipped) {
        // Plain rows (folders and the adjustment included) start their names in one column per depth.
        if (left_of(row.name, "layerRowName") != name_column + shift) {
          fprintf(stderr, "  %s %s: name at %d, column %d\n", size.action, row.name, left_of(row.name, "layerRowName"),
                  name_column + shift);
        }
        CHECK(left_of(row.name, "layerRowName") == name_column + shift);
      }
    }
    // The folder arrows step with their folders and stay a usable, small target.
    CHECK(left_of("Inner", "layerFolderDisclosureButton") == left_of("Outer", "layerFolderDisclosureButton") + kStep);
    auto* outer_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Outer")));
    auto* arrow = outer_row != nullptr ? outer_row->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"))
                                       : nullptr;
    CHECK(arrow != nullptr && arrow->width() >= 12 && arrow->width() <= 14 && arrow->height() >= 20);
  }
  require_action(window, "layerThumbnailSizeMediumAction")->trigger();
  QApplication::processEvents();

  // The Animation Preview button's film icon is an authored SVG like its footer neighbors.
  CHECK(QFile::exists(QStringLiteral(":/patchy/icons/film.svg")));
  auto* animation_button = window.findChild<QAbstractButton*>(QStringLiteral("layerAnimationButton"));
  CHECK(animation_button != nullptr && !animation_button->icon().isNull());
  save_widget_artifact("issue386_layers_footer", *layers_dock);

  // Without folders nothing reserves the arrow slot: the thumbnail follows the eye (#397).
  patchy::Document flat(96, 64, patchy::PixelFormat::rgb8());
  flat.add_pixel_layer("Flat One", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(90, 150, 230)));
  flat.add_pixel_layer("Flat Two", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(230, 150, 90)));
  window.add_document_session(std::move(flat), QStringLiteral("Flat Columns"));
  QApplication::processEvents();
  const auto eye_left = left_of("Flat One", "layerVisibilityCheck");
  const auto flat_thumbnail = left_of("Flat One", "layerContentThumbnail");
  CHECK(eye_left >= 0 && flat_thumbnail - (eye_left + 22) <= 6);
  CHECK(left_of("Flat Two", "layerContentThumbnail") == flat_thumbnail);
}

// GitHub issue 397: the clipping badge's bent arrow comes in from the right, turns
// down and points at the base layer below the row, in Dark and Light; the row badge
// uses that glyph and centers on the base row's thumbnail at every thumbnail size.
void ui_layer_clip_badge_arrow_points_down() {
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restore(scheme);
    const std::string scheme_name = scheme == patchy::ui::ColorSchemePreference::Dark ? "dark" : "light";
    patchy::Document document(96, 64, patchy::PixelFormat::rgb8());
    document.add_pixel_layer("Background", solid_pixels(96, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
    document.add_pixel_layer("Base Shape", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(60, 120, 220)));
    auto& clipped = document.add_pixel_layer("Clipped Color",
                                             solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(230, 90, 40)));
    clipped.set_clipped(true);
    auto&& [window, canvas] = ShownWindowFixture{};
    window.add_document_session(std::move(document), QStringLiteral("Clipping Arrow"));
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(layer_list != nullptr);
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Clipped Color")));
    CHECK(row != nullptr);
    auto* badge = row != nullptr ? row->findChild<QToolButton*>(QStringLiteral("layerClippingBadgeButton")) : nullptr;
    CHECK(badge != nullptr);
    if (badge != nullptr) {
      CHECK(badge->icon().name() == QStringLiteral("clip"));
    }
    save_widget_artifact("ui_layer_clip_badge_issue_397_" + scheme_name, *layer_list);
    if (scheme == patchy::ui::ColorSchemePreference::Dark) {
      SettingsValueRestorer thumbnail_size_setting(QString::fromLatin1(patchy::ui::kLayerThumbnailSizeSettingsKey));
      auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock"));
      CHECK(layers_dock != nullptr);
      if (layers_dock != nullptr) {
        save_widget_artifact("ui_layer_clip_badge_issue_397_dock", *layers_dock);
      }
      for (const auto* size_action : {"layerThumbnailSizeSmallAction", "layerThumbnailSizeLargeAction",
                                      "layerThumbnailSizeMediumAction"}) {
        require_action(window, size_action)->trigger();
        QApplication::processEvents();
        auto* clipped_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Clipped Color")));
        auto* base_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Base Shape")));
        CHECK(clipped_row != nullptr && base_row != nullptr);
        auto* clip = clipped_row->findChild<QToolButton*>(QStringLiteral("layerClippingBadgeButton"));
        auto* base_thumbnail = base_row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
        CHECK(clip != nullptr && base_thumbnail != nullptr);
        const auto clip_center = clip->mapTo(layer_list->viewport(), clip->rect().center()).x();
        const auto thumbnail_center =
            base_thumbnail->mapTo(layer_list->viewport(), base_thumbnail->rect().center()).x();
        CHECK(clip->width() == base_thumbnail->width());
        CHECK(std::abs(clip_center - thumbnail_center) <= 1);
      }
    }

    const auto glyph = patchy::ui::simple_icon(QStringLiteral("clip"), &patchy::ui::ThemePalette::layer_clip_badge)
                           .pixmap(QSize(32, 32))
                           .toImage()
                           .convertToFormat(QImage::Format_ARGB32);
    CHECK(glyph.width() == 32);
    const auto inked = [&](int x, int y) { return qAlpha(glyph.pixel(x, y)) >= 96; };
    // The arm comes in from the right, the stem drops in the left half, and both
    // arrowhead wings rise from the tip: the head points down.
    CHECK(inked(19, 8));
    CHECK(inked(11, 15));
    CHECK(inked(11, 20));
    CHECK(inked(13, 18));
    CHECK(inked(9, 18));
    // No arm on the left, and nothing of a sideways head beside the stem's foot.
    CHECK(!inked(8, 8));
    CHECK(!inked(19, 15));
    CHECK(!inked(20, 17));
    CHECK(!inked(18, 20));
    // The base layer's edge stays under the tip, centered in the glyph.
    CHECK(inked(15, 24));
    CHECK(inked(7, 24) == inked(24, 24));
  }
}

// Right-clicks `target` at `local` and picks the action named `pick` from the menu that
// opens (empty: close it). Returns the menu's objectName and the picked action's text;
// the menu's deferred handlers have run when it returns.
std::pair<QString, QString> right_click_and_pick(QWidget& target, QPoint local, const char* pick,
                                                 const std::string& artifact = {}) {
  std::pair<QString, QString> seen;
  QTimer::singleShot(0, [&seen, pick, artifact] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || !menu->isVisible()) {
        continue;
      }
      seen.first = menu->objectName();
      QAction* chosen = nullptr;
      for (auto* action : menu->actions()) {
        if (pick != nullptr && action->objectName() == QLatin1String(pick)) {
          chosen = action;
        }
      }
      if (chosen != nullptr) {
        seen.second = chosen->text();
        menu->setActiveAction(chosen);
        if (!artifact.empty()) {
          save_widget_artifact(artifact, *menu);
        }
        QTest::keyClick(menu, Qt::Key_Return);
      } else {
        menu->close();
      }
      return;
    }
  });
  QContextMenuEvent context_event(QContextMenuEvent::Mouse, local, target.mapToGlobal(local));
  QApplication::sendEvent(&target, &context_event);
  QApplication::processEvents();
  QApplication::processEvents();
  return seen;
}

// GitHub issue 407 follow-up: the eye column's right-click menu sets this layer, all
// other layers (the Alt-click isolate, restored by a second use), or every layer, groups
// included, outside history.
void ui_layer_eye_menu_sets_this_other_and_all_layers() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Menu"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  const auto undo_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto pick_on_eye = [&](const char* row_name, const char* pick, const std::string& artifact = {}) {
    layer_list->scrollToItem(require_layer_item(*layer_list, QString::fromLatin1(row_name)));
    QApplication::processEvents();
    auto* eye = layer_row_eye_button(*layer_list, QString::fromLatin1(row_name));
    CHECK(eye != nullptr);
    return right_click_and_pick(*eye, eye->rect().center(), pick, artifact);
  };

  // This layer: the label follows the state.
  auto seen = pick_on_eye("Top Layer", "layerEyeToggleThisAction");
  CHECK(seen.first == QStringLiteral("layerEyeColorMenu"));
  CHECK(seen.second == QStringLiteral("Hide This Layer"));
  CHECK(!document_layer_visible(doc, ids.top));
  CHECK(document_layer_visible(doc, ids.background));
  seen = pick_on_eye("Top Layer", "layerEyeToggleThisAction");
  CHECK(seen.second == QStringLiteral("Show This Layer"));
  CHECK(document_layer_visible(doc, ids.top));

  // A group: its own flag only, the children keep theirs and their eyes dim (local-085).
  seen = pick_on_eye("Folder", "layerEyeToggleThisAction");
  CHECK(seen.second == QStringLiteral("Hide This Layer"));
  CHECK(!document_layer_visible(doc, ids.folder));
  CHECK(document_layer_visible(doc, ids.child_a));
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(layer_row_eye_button(*layer_list, QStringLiteral("Child A"))->property("layerEyeDimmed").toBool());
  (void)pick_on_eye("Folder", "layerEyeToggleThisAction");
  CHECK(document_layer_visible(doc, ids.folder));
  CHECK(!layer_row_eye_button(*layer_list, QStringLiteral("Child A"))->property("layerEyeDimmed").toBool());

  // All other layers, then the same entry again restores the earlier state.
  seen = pick_on_eye("Top Layer", "layerEyeIsolateAction");
  CHECK(seen.second == QStringLiteral("Show/Hide All Other Layers"));
  CHECK(document_layer_visible(doc, ids.top));
  CHECK(!document_layer_visible(doc, ids.background));
  CHECK(!document_layer_visible(doc, ids.folder));
  CHECK(!document_layer_visible(doc, ids.child_a));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Hid other layers"));
  (void)pick_on_eye("Top Layer", "layerEyeIsolateAction");
  CHECK(document_layer_visible(doc, ids.background));
  CHECK(document_layer_visible(doc, ids.folder));
  CHECK(document_layer_visible(doc, ids.child_a));
  CHECK(!document_layer_visible(doc, ids.child_b));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Restored layer visibility"));

  // Hide All Layers hides every layer at every depth; Show All Layers shows them all,
  // the child that started hidden included.
  seen = pick_on_eye("Child A", "layerEyeHideAllAction");
  CHECK(seen.second == QStringLiteral("Hide All Layers"));
  for (const auto id : {ids.top, ids.folder, ids.child_a, ids.child_b, ids.background}) {
    CHECK(!document_layer_visible(doc, id));
  }
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Hid all layers"));
  seen = pick_on_eye("Background", "layerEyeShowAllAction", "ui_layer_eye_menu_issue_407");
  CHECK(seen.second == QStringLiteral("Show All Layers"));
  for (const auto id : {ids.top, ids.folder, ids.child_a, ids.child_b, ids.background}) {
    CHECK(document_layer_visible(doc, id));
  }
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Showed all layers"));
  // Like eye clicks, none of it is history.
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth);
}

// The eye menu opens from the eye and from the color-label strip left of it; the rest of
// the row keeps the layer menu.
void ui_layer_eye_menu_opens_from_eye_column_only() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  const auto ids = build_eye_test_document(document);
  document.find_layer(ids.top)->set_color_label(patchy::kLayerColorRed);

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Menu Column"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);
  auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Top Layer")));
  CHECK(row != nullptr);
  auto* main_row = row->findChild<QWidget*>(QStringLiteral("layerMainRow"));
  auto* strip = row->findChild<QWidget*>(QStringLiteral("layerRowColorStrip"));
  CHECK(main_row != nullptr && strip != nullptr);

  // The color strip at the row's left edge.
  const auto strip_point = strip->geometry().center();
  auto seen = right_click_and_pick(*main_row, strip_point, "layerEyeToggleThisAction");
  CHECK(seen.first == QStringLiteral("layerEyeColorMenu"));
  CHECK(!document_layer_visible(doc, ids.top));

  // The name keeps the layer menu; the thumbnail opens its own menu (#432), not the eye menu.
  row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Top Layer")));
  auto* name = row->findChild<QWidget*>(QStringLiteral("layerRowName"));
  auto* thumbnail = row->findChild<QWidget*>(QStringLiteral("layerContentThumbnail"));
  CHECK(name != nullptr && thumbnail != nullptr);
  seen = right_click_and_pick(*name, name->rect().center(), nullptr);
  CHECK(seen.first == QStringLiteral("layerContextMenu"));
  seen = right_click_and_pick(*thumbnail, thumbnail->rect().center(), nullptr);
  CHECK(seen.first == QStringLiteral("layerThumbnailMenu"));
  CHECK(!document_layer_visible(doc, ids.top));
}

void ui_layer_eye_sweep_survives_folder_row_rebuild() {
  // Each worker render sleeps this long first: a press that waited for one would take at
  // least that, so the press bound is half of it.
  constexpr qint64 kEyeSweepRenderDelayMs = 4000;
  // The other three variants skip the elapsed bound and run with a shorter delay that still
  // keeps the render pending through the press and sweep, so their processing-overlay count
  // (any GUI wait on a render shows the overlay at a 1-pixel threshold) still proves the
  // press and sweep never waited; each settle then costs 1 s, not 4.
  constexpr qint64 kEyeSweepPendingOnlyDelayMs = 1000;
  EnvironmentVariableRestorer restore_delay{"PATCHY_PROCESSING_RENDER_TEST_DELAY_MS"};
  EnvironmentVariableRestorer restore_threshold{"PATCHY_PROCESSING_OVERLAY_MIN_PIXELS"};
  for (const bool collapsed : {false, true}) {
    for (const auto* start_name : {"Folder", "Top Layer"}) {
      patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
      const auto ids = build_eye_test_document(document, /*folder_visible=*/true, /*child_b_visible=*/true);

      patchy::ui::MainWindow window;
      show_window(window);
      // These rows need the Layers list's height, which the expanded Color panel takes in the
      // 780 px test window.
      patchy::ui::MainWindowTestAccess::panel_column(window)->set_panel_expanded(QStringLiteral("colorDock"), false);
      window.add_document_session(std::move(document), QStringLiteral("Eye Sweep Rebuild"));
      QApplication::processEvents();

      auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
      CHECK(layer_list != nullptr);
      auto* viewport = layer_list->viewport();
      auto& doc = patchy::ui::MainWindowTestAccess::document(window);
      if (collapsed) {
        auto* folder_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Folder")));
        auto* disclosure = folder_row->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
        CHECK(disclosure != nullptr);
        disclosure->click();
        QApplication::processEvents();
        QApplication::processEvents();
      }
      CHECK(layer_list->count() == (collapsed ? 3 : 5));
      auto* canvas = require_canvas(window);
      canvas->force_refresh();
      const auto overlays_before = canvas->render_cache_diagnostics().processing_overlays_shown;
      const bool timed_variant = !collapsed && QString::fromLatin1(start_name) == QStringLiteral("Folder");
      qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS",
              QByteArray::number(timed_variant ? kEyeSweepRenderDelayMs : kEyeSweepPendingOnlyDelayMs));
      qputenv("PATCHY_PROCESSING_OVERLAY_MIN_PIXELS", QByteArray("1"));
      const auto selected_before = layer_list->selectedItems().size();
      const auto current_id_before = layer_list->currentItem()->data(Qt::UserRole).toULongLong();

      // Use Qt's window event routing, including its implicit mouse grab. Sending
      // moves straight to the viewport hides the lost grab when a folder toggle
      // rebuilds and destroys the pressed eye button.
      auto* window_handle = window.windowHandle();
      CHECK(window_handle != nullptr);
      auto* eye = layer_row_eye_button(*layer_list, QString::fromLatin1(start_name));
      QPointer<QToolButton> pressed_eye = eye;
      CHECK(eye != nullptr);
      const auto center = eye->rect().center();
      const auto column_x = viewport->mapFromGlobal(eye->mapToGlobal(center)).x();
      const auto press_started = std::chrono::steady_clock::now();
      QTest::mousePress(window_handle, Qt::LeftButton, Qt::NoModifier, eye->mapTo(&window, center));
      QApplication::processEvents();
      QApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      const auto press_ms = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - press_started).count();
      if (timed_variant) {
        CHECK(press_ms < kEyeSweepRenderDelayMs / 2);  // the press never waited for the injected render
      }

      QPoint last_position(column_x, 0);
      for (const auto* name : {"Folder", "Child B", "Child A", "Background"}) {
        if (collapsed && (QString::fromLatin1(name) == QStringLiteral("Child A") ||
                          QString::fromLatin1(name) == QStringLiteral("Child B"))) {
          continue;
        }
        auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
        last_position = QPoint(column_x, layer_list->visualItemRect(item).center().y());
        QTest::mouseMove(window_handle, viewport->mapTo(&window, last_position));
        QApplication::processEvents();
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      }
      // Releasing outside the list must also retire the sweep's explicit grab.
      QTest::mouseRelease(window_handle, Qt::LeftButton, Qt::NoModifier, QPoint(10, 10));
      QApplication::processEvents();

      CHECK(pressed_eye.isNull());
      CHECK(QWidget::mouseGrabber() == nullptr);
      CHECK(!document_layer_visible(doc, ids.folder));
      // The now-disabled children were skipped; the enabled Background eye adopted
      // the sweep state.
      CHECK(document_layer_visible(doc, ids.child_a));
      CHECK(document_layer_visible(doc, ids.child_b));
      CHECK(!document_layer_visible(doc, ids.background));
      CHECK(document_layer_visible(doc, ids.top) == (QString::fromLatin1(start_name) == QStringLiteral("Folder")));
      CHECK(layer_list->selectedItems().size() == selected_before);
      CHECK(layer_list->currentItem()->data(Qt::UserRole).toULongLong() == current_id_before);
      save_widget_artifact("ui_layer_eye_sweep_after_folder_rebuild", window);

      // Sweep upward through the group to show the rows again, with the same real
      // event routing. A plain hover after release must leave the eyes alone.
      eye = layer_row_eye_button(*layer_list, QStringLiteral("Background"));
      QTest::mousePress(window_handle, Qt::LeftButton, Qt::NoModifier, eye->mapTo(&window, eye->rect().center()));
      for (const auto* name : {"Folder", "Top Layer"}) {
        auto* item = require_layer_item(*layer_list, QString::fromLatin1(name));
        last_position = QPoint(column_x, layer_list->visualItemRect(item).center().y());
        QTest::mouseMove(window_handle, viewport->mapTo(&window, last_position));
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      }
      QTest::mouseRelease(window_handle, Qt::LeftButton, Qt::NoModifier, viewport->mapTo(&window, last_position));
      QTest::mouseMove(window_handle, viewport->mapTo(&window, QPoint(column_x, viewport->height() - 1)));
      CHECK(QWidget::mouseGrabber() == nullptr);
      CHECK(document_layer_visible(doc, ids.top));
      CHECK(document_layer_visible(doc, ids.folder));
      CHECK(document_layer_visible(doc, ids.background));
      CHECK(document_layer_visible(doc, ids.child_a));
      CHECK(document_layer_visible(doc, ids.child_b));
      CHECK(layer_list->selectedItems().size() == selected_before);
      CHECK(layer_list->currentItem()->data(Qt::UserRole).toULongLong() == current_id_before);
      CHECK(canvas->render_cache_diagnostics().processing_overlays_shown == overlays_before);
      qputenv("PATCHY_PROCESSING_RENDER_TEST_DELAY_MS", QByteArray("0"));
      CHECK(process_events_until([canvas] { return canvas->render_settled(); }, 60000));
      const auto settled_image = render_widget_image(*canvas);
      canvas->force_refresh();
      CHECK(images_equal_rgba(settled_image, render_widget_image(*canvas)));
    }
  }
}

void ui_layer_eye_double_click_toggles_each_click() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgb8());
  document.add_pixel_layer("Background",
                           solid_pixels(64, 64, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  const auto blink_id = document
                            .add_pixel_layer("Blink Layer",
                                             solid_pixels(64, 64, patchy::PixelFormat::rgba8(),
                                                          QColor(40, 80, 220)))
                            .id();

  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Eye Double Click"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto& doc = patchy::ui::MainWindowTestAccess::document(window);

  click_layer_row_eye(*layer_list, QStringLiteral("Blink Layer"));
  CHECK(!document_layer_visible(doc, blink_id));

  // Rapid clicking turns the second press into a double-click; it must still
  // toggle like a press.
  auto* eye = layer_row_eye_button(*layer_list, QStringLiteral("Blink Layer"));
  CHECK(eye != nullptr);
  const auto center = eye->rect().center();
  send_mouse(*eye, QEvent::MouseButtonDblClick, center, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*eye, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(document_layer_visible(doc, blink_id));
  CHECK(require_layer_item(*layer_list, QStringLiteral("Blink Layer"))->checkState() == Qt::Checked);
}

// Canvas-driven layer activation must not rebuild the Layers panel when the
// target row already exists: every Move-tool auto-select click reconstructed
// every row widget (about 5 s on a 2000-layer document, September 2026). Only
// a collapsed ancestor or a name filter that has to clear changes the row set,
// and those still rebuild. Covers both entry points: the single activation
// (reveal_layer_in_layer_list) and the rectangle/multi selection
// (select_layers_in_layer_list).
void ui_move_auto_select_click_keeps_existing_layer_rows() {
  patchy::Document document(160, 120, patchy::PixelFormat::rgba8());
  auto& background =
      document.add_pixel_layer("Background", solid_pixels(160, 120, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::set_layer_locks_position(background, true);
  patchy::Layer group(document.allocate_layer_id(), "Folder", patchy::LayerKind::Group);
  patchy::Layer nested_1(document.allocate_layer_id(), "Nested 1",
                         solid_pixels(18, 18, patchy::PixelFormat::rgba8(), QColor(220, 40, 40)));
  nested_1.set_bounds(patchy::Rect{20, 20, 18, 18});
  group.add_child(std::move(nested_1));
  patchy::Layer nested_2(document.allocate_layer_id(), "Nested 2",
                         solid_pixels(18, 18, patchy::PixelFormat::rgba8(), QColor(40, 90, 220)));
  nested_2.set_bounds(patchy::Rect{65, 20, 18, 18});
  group.add_child(std::move(nested_2));
  document.add_layer(std::move(group));
  patchy::Layer solo(document.allocate_layer_id(), "Solo",
                     solid_pixels(18, 18, patchy::PixelFormat::rgba8(), QColor(40, 180, 90)));
  solo.set_bounds(patchy::Rect{110, 70, 18, 18});
  const auto solo_id = solo.id();
  document.add_layer(std::move(solo));
  document.set_active_layer(solo_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Auto Select Keeps Rows"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(true);
  canvas->set_show_transform_controls(false);
  canvas->set_snap_enabled(false);

  const auto row_widgets = [layer_list] {
    std::vector<QWidget*> widgets;
    for (int row = 0; row < layer_list->count(); ++row) {
      widgets.push_back(layer_list->itemWidget(layer_list->item(row)));
    }
    return widgets;
  };
  const auto click = [&](QPoint document_point) {
    const auto position = canvas->widget_position_for_document_point(document_point);
    send_mouse(*canvas, QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    QApplication::processEvents();
  };

  // Every row exists: the click activates the layer without a rebuild.
  CHECK(layer_list->count() == 5);
  const auto before_click = row_widgets();
  click(QPoint(74, 29));
  CHECK(row_widgets() == before_click);
  auto* nested_2_item = require_layer_item(*layer_list, QStringLiteral("Nested 2"));
  CHECK(nested_2_item->isSelected());
  CHECK(layer_list->currentItem() == nested_2_item);
  CHECK(canvas->active_layer_document_rect() == QRect(65, 20, 18, 18));

  // Collapse the folder, then click a hidden child: its row must come back,
  // which is the one case that still rebuilds.
  auto* folder_widget = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Folder")));
  CHECK(folder_widget != nullptr);
  auto* disclosure = folder_widget->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
  CHECK(disclosure != nullptr);
  disclosure->click();
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(layer_list->count() == 3);
  click(QPoint(29, 29));
  CHECK(layer_list->count() == 5);
  auto* nested_1_item = require_layer_item(*layer_list, QStringLiteral("Nested 1"));
  CHECK(nested_1_item->isSelected());
  CHECK(layer_list->currentItem() == nested_1_item);
  CHECK(canvas->active_layer_document_rect() == QRect(20, 20, 18, 18));

  // A Ctrl-drag rectangle over existing rows selects them without a rebuild.
  const auto before_rectangle = row_widgets();
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(10, 10)),
       canvas->widget_position_for_document_point(QPoint(90, 45)), Qt::ControlModifier);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(row_widgets() == before_rectangle);
  CHECK(require_layer_item(*layer_list, QStringLiteral("Nested 1"))->isSelected());
  CHECK(require_layer_item(*layer_list, QStringLiteral("Nested 2"))->isSelected());
}

// Row masks keep rows from painting over the scroll bars. They used to be
// mapped through the scroll bar's container, which is not an ancestor of the
// rows, so Qt warned once per row on every scroll and resize (140k formatted
// stderr writes in one short session on a 2000-layer document, September
// 2026); the pass now maps through global coordinates and touches only rows
// inside the viewport.
void ui_layer_list_row_masks_map_scroll_bars_without_warnings() {
  patchy::Document document(64, 64, patchy::PixelFormat::rgba8());
  for (int index = 0; index < 60; ++index) {
    document.add_pixel_layer("Row " + std::to_string(index),
                             solid_pixels(64, 64, patchy::PixelFormat::rgba8(), QColor(index * 4, 80, 120)));
  }
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Row Masks"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  CHECK(layer_list->count() == 60);
  auto* scroll_bar = layer_list->verticalScrollBar();
  CHECK(scroll_bar != nullptr);
  CHECK(scroll_bar->maximum() > scroll_bar->minimum());

  static int map_from_warnings = 0;
  static QtMessageHandler previous_handler = nullptr;
  map_from_warnings = 0;
  previous_handler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context,
                                               const QString& message) {
    if (message.contains(QStringLiteral("mapFrom"))) {
      ++map_from_warnings;
    }
    if (previous_handler != nullptr) {
      previous_handler(type, context, message);
    }
  });
  const auto restore_handler = qScopeGuard([] { qInstallMessageHandler(previous_handler); });

  scroll_bar->setValue((scroll_bar->minimum() + scroll_bar->maximum()) / 2);
  QApplication::processEvents();
  QApplication::processEvents();
  layer_list->resize(layer_list->width() - 8, layer_list->height());
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(map_from_warnings == 0);

  // Visible rows under the bar are masked away from it (rows beside a bar
  // that does not overlay them simply have nothing to mask).
  auto* viewport = layer_list->viewport();
  CHECK(viewport != nullptr);
  const QRect scroll_rect(viewport->mapFromGlobal(scroll_bar->mapToGlobal(QPoint(0, 0))), scroll_bar->size());
  for (int row = 0; row < layer_list->count(); ++row) {
    auto* row_widget = layer_list->itemWidget(layer_list->item(row));
    if (row_widget == nullptr) {
      continue;
    }
    const auto row_rect = row_widget->geometry();
    if (!row_rect.intersects(viewport->rect()) || !row_rect.intersects(scroll_rect)) {
      continue;
    }
    const auto probe = row_rect.intersected(scroll_rect).center() - row_rect.topLeft();
    CHECK(!row_widget->mask().isEmpty());
    CHECK(!row_widget->mask().contains(probe));
  }
}

// A document with one layer per lock (GitHub issues 483, 484), above a Background.
patchy::Document make_lock_rows_document(
    patchy::LayerLockFlags background_flags = patchy::kLayerLockTransparentPixels | patchy::kLayerLockPosition) {
  patchy::Document document(64, 48, patchy::PixelFormat::rgb8());
  auto& background = document.add_pixel_layer(
      "Background", solid_pixels(64, 48, patchy::PixelFormat::rgb8(), QColor(245, 245, 245)));
  patchy::set_layer_lock_flags(background, background_flags);
  const auto add = [&document](const char* name, patchy::LayerLockFlags flags, QColor color) -> patchy::Layer& {
    auto& layer = document.add_pixel_layer(name, solid_pixels(64, 48, patchy::PixelFormat::rgba8(), color));
    patchy::set_layer_lock_flags(layer, flags);
    return layer;
  };
  add("Plain", patchy::kLayerLockNone, QColor(200, 60, 60));
  add("Transparent", patchy::kLayerLockTransparentPixels, QColor(60, 160, 60));
  add("Image", patchy::kLayerLockImagePixels, QColor(60, 90, 200));
  add("Position", patchy::kLayerLockPosition, QColor(220, 180, 40));
  add("Two", patchy::kLayerLockTransparentPixels | patchy::kLayerLockPosition, QColor(160, 60, 200));
  add("Nesting", patchy::kLayerLockArtboardAutonest, QColor(40, 180, 200));
  add("Everything", patchy::kLayerLockAll, QColor(120, 120, 120));
  patchy::Layer folder(document.allocate_layer_id(), "Locked Folder", patchy::LayerKind::Group);
  patchy::set_layer_lock_flags(folder, patchy::kLayerLockAll);
  folder.add_child(patchy::Layer(document.allocate_layer_id(), "Inside",
                                 solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(240, 120, 40))));
  document.add_layer(std::move(folder));
  return document;
}

// GitHub issue 483: a row's tooltip names its locks on one line, "Locked: ...", for every lock
// (the folder's locks pass to its children), and the old per-lock lines are gone. The Background
// says "Locked: Background" and adds only an Image lock (#483 follow-up).
void ui_layer_row_tooltip_names_every_lock() {
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(make_lock_rows_document(), QStringLiteral("Lock Tooltips"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  const auto tip = [layer_list](const char* name) {
    return require_layer_item(*layer_list, QLatin1String(name))->toolTip();
  };
  const auto lock_lines = [&tip](const char* name) {
    // Every line after the name that mentions a lock.
    QStringList lines = tip(name).split(QLatin1Char('\n')).mid(1);
    lines.removeIf([](const QString& line) { return !line.contains(QStringLiteral("ock")); });
    return lines;
  };
  CHECK(lock_lines("Plain").isEmpty());
  CHECK(lock_lines("Transparent") == QStringList{QStringLiteral("Locked: Transparent")});
  CHECK(lock_lines("Image") == QStringList{QStringLiteral("Locked: Image")});
  CHECK(lock_lines("Position") == QStringList{QStringLiteral("Locked: Position")});
  CHECK(lock_lines("Two") == QStringList{QStringLiteral("Locked: Transparent, Position")});
  CHECK(lock_lines("Nesting") == QStringList{QStringLiteral("Locked: Auto-nesting")});
  CHECK(lock_lines("Everything") == QStringList{QStringLiteral("Locked: All")});
  CHECK(lock_lines("Background") == QStringList{QStringLiteral("Locked: Background")});
  // A folder's lock reaches the rows inside it.
  CHECK(lock_lines("Locked Folder") == QStringList{QStringLiteral("Locked: All")});
  for (int index = 0; index < layer_list->count(); ++index) {
    if (layer_list->item(index)->text() == QStringLiteral("Inside")) {
      CHECK(lock_lines("Inside") == QStringList{QStringLiteral("Locked: All")});
    }
  }
  CHECK(tip("Everything").startsWith(QStringLiteral("Everything\n100% opacity\nLocked: All")));

  // A Background with every lock, auto-nest included, names only the Image lock beside itself.
  window.add_document_session(make_lock_rows_document(patchy::kLayerLockStoredFlags),
                              QStringLiteral("Background Locks"));
  QApplication::processEvents();
  CHECK(lock_lines("Background") == QStringList{QStringLiteral("Locked: Background, Image")});
  CHECK(lock_lines("Transparent") == QStringList{QStringLiteral("Locked: Transparent")});
}

// GitHub issue 484: the lock buttons' icons share one height, a 14 px glyph in a 16 px icon with
// 5 px between the glyph and the 1 px border, in Dark and Light. Saves the lock row at 100% and
// 200% and the panel (badges included) in both schemes.
void ui_layer_lock_buttons_share_one_icon_height() {
  ColorSchemeRestorer restore_scheme;
  // Checked once both schemes are saved, so a failure still leaves both shots.
  std::vector<int> heights;
  for (const auto& [preference, label] :
       {std::pair{patchy::ui::ColorSchemePreference::Dark, "dark"},
        std::pair{patchy::ui::ColorSchemePreference::Light, "light"}}) {
    ColorSchemeRestorer::apply(preference);
    auto&& [window, canvas] = ShownWindowFixture{};
    window.add_document_session(make_lock_rows_document(), QStringLiteral("Lock Icons"));
    QApplication::processEvents();
    auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel"));
    CHECK(layer_list != nullptr && panel != nullptr);
    if (layer_list == nullptr || panel == nullptr) {
      return;
    }
    // Select a partly locked row so one button shows checked.
    auto* two = require_layer_item(*layer_list, QStringLiteral("Two"));
    layer_list->clearSelection();
    layer_list->setCurrentItem(two);
    two->setSelected(true);
    QApplication::processEvents();
    const std::array<const char*, 4> names{"layerLockTransparentButton", "layerLockPixelsButton",
                                           "layerLockPositionButton", "layerLockAllButton"};
    QRect row_rect;
    for (const auto* name : names) {
      auto* button = window.findChild<QToolButton*>(QLatin1String(name));
      CHECK(button != nullptr);
      if (button != nullptr) {
        row_rect = row_rect.united(QRect(button->mapTo(panel, QPoint(0, 0)), button->size()));
      }
    }
    row_rect = QRect(0, row_rect.top() - 4, row_rect.right() + 12, row_rect.height() + 8);
    const auto panel_shot = panel->grab();
    const auto scale = panel_shot.devicePixelRatio();
    const QRect scaled(QPoint(qRound(row_rect.left() * scale), qRound(row_rect.top() * scale)),
                       QSize(qRound(row_rect.width() * scale), qRound(row_rect.height() * scale)));
    save_image_artifact(std::string("issue484_lock_row_") + label, panel_shot.copy(scaled).toImage());
    // The same row painted at 200%, as a 2x screen shows it.
    QPixmap row_200(row_rect.size() * 2);
    row_200.setDevicePixelRatio(2.0);
    row_200.fill(Qt::transparent);
    panel->render(&row_200, QPoint(), QRegion(row_rect));
    save_image_artifact(std::string("issue484_lock_row_200_") + label, row_200.toImage());
    save_widget_artifact(std::string("issue484_layers_panel_") + label, *panel);

    // Every icon's ink spans 14 rows of its 16 px render, and the icon sits centered in the
    // 26 px button (24 inside its border), so the glyph is 5 px from the border.
    for (const auto* name : names) {
      auto* button = window.findChild<QToolButton*>(QLatin1String(name));
      if (button == nullptr) {
        continue;
      }
      CHECK(button->iconSize() == QSize(16, 16));
      const auto image = button->icon().pixmap(button->iconSize(), 1.0).toImage();
      QRect ink;
      for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
          if (image.pixelColor(x, y).alpha() > 96) {
            ink = ink.united(QRect(x, y, 1, 1));
          }
        }
      }
      constexpr int kBorder = 1;
      const int offset = (button->height() - button->iconSize().height()) / 2;
      const int pad_top = offset + ink.top() - kBorder;
      const int pad_bottom = button->height() - kBorder - (offset + ink.bottom() + 1);
      const int pad_left = offset + ink.left() - kBorder;
      const int pad_right = button->width() - kBorder - (offset + ink.right() + 1);
      heights.push_back(ink.height());
      std::printf("[INFO] %s icon: %d x %d px of %d, padding %d/%d/%d/%d\n", name, ink.width(), ink.height(),
                  image.height(), pad_top, pad_right, pad_bottom, pad_left);
      CHECK(pad_top == 5 && pad_bottom == 5);
      // The square glyphs fill the width too; the padlock is narrower than it is tall.
      if (QLatin1String(name) != QLatin1String("layerLockAllButton")) {
        CHECK(pad_left == 5 && pad_right == 5);
      }
    }
  }
  CHECK(heights.size() == 8U);
  for (const auto height : heights) {
    CHECK(height == 14);
  }
}

// GitHub issue 484 follow-up: the lock glyphs are pixel art on whole device pixels. Every pixel
// is fully inked or empty (no antialiased fringe, the pencil's diagonals and the shackle's
// rounded top included) at 100%, 150% and 200% for the 16 px button icons and the 14 px row
// badges. The glyphs are 14 px tall in a 16 px button icon and 11 px in a 14 px badge. Saves
// every render, and a 6x copy.
void ui_layer_lock_icons_land_on_whole_pixels() {
  ColorSchemeRestorer restore_scheme;
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
  const std::array<const char*, 5> kinds{"transparent", "pixels", "position", "autonest", "all"};
  const std::array<qreal, 3> ratios{1.0, 1.5, 2.0};
  const std::array<int, 2> sizes{16, 14};
  struct Render {
    QString kind;
    int size = 0;
    qreal ratio = 1.0;
    QImage image;
  };
  std::vector<Render> renders;
  int strip_width = 4;
  int strip_height = 4;
  for (const auto size : sizes) {
    int row_width = 4;
    int row_height = 0;
    for (const auto ratio : ratios) {
      for (const auto* kind : kinds) {
        const auto icon = patchy::ui::layer_lock_icon(QLatin1String(kind), &patchy::ui::ThemePalette::icon_ink);
        auto image = icon.pixmap(QSize(size, size), ratio).toImage().convertToFormat(QImage::Format_ARGB32);
        row_width += image.width() + 4;
        row_height = std::max(row_height, image.height());
        renders.push_back({QLatin1String(kind), size, ratio, std::move(image)});
      }
      row_width += 8;
    }
    strip_width = std::max(strip_width, row_width);
    strip_height += row_height + 4;
  }
  QImage strip(strip_width, strip_height, QImage::Format_ARGB32);
  strip.fill(patchy::ui::theme().panel_bg);
  {
    QPainter painter(&strip);
    int x = 4;
    int y = 4;
    int row_height = 0;
    int last_size = renders.empty() ? 0 : renders.front().size;
    qreal last_ratio = renders.empty() ? 1.0 : renders.front().ratio;
    for (const auto& render : renders) {
      if (render.size != last_size) {
        x = 4;
        y += row_height + 4;
        row_height = 0;
      } else if (render.ratio != last_ratio) {
        x += 8;
      }
      last_size = render.size;
      last_ratio = render.ratio;
      auto image = render.image;
      image.setDevicePixelRatio(1.0);
      painter.drawImage(QPoint(x, y), image);
      x += image.width() + 4;
      row_height = std::max(row_height, image.height());
    }
  }
  save_image_artifact("issue484_lock_icons_scales", strip);
  save_image_artifact("issue484_lock_icons_scales_x6",
                      strip.scaled(strip.size() * 6, Qt::IgnoreAspectRatio, Qt::FastTransformation));

  const auto bounds = [](const QImage& image, int min_alpha) {
    QRect box;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (qAlpha(image.pixel(x, y)) >= min_alpha) {
          box = box.united(QRect(x, y, 1, 1));
        }
      }
    }
    return box;
  };
  for (const auto& render : renders) {
    const auto ink = bounds(render.image, 1);
    const auto solid = bounds(render.image, 255);
    std::printf("[INFO] %s %d px at %.1fx: ink %dx%d at (%d,%d), opaque %dx%d at (%d,%d)\n",
                qPrintable(render.kind), render.size, render.ratio, ink.width(), ink.height(), ink.x(), ink.y(),
                solid.width(), solid.height(), solid.x(), solid.y());
    int partial = 0;
    for (int y = 0; y < render.image.height(); ++y) {
      for (int x = 0; x < render.image.width(); ++x) {
        const int alpha = qAlpha(render.image.pixel(x, y));
        partial += alpha != 0 && alpha != 255 ? 1 : 0;
      }
    }
    if (partial != 0) {
      std::printf("[INFO] %s %d px at %.1fx: %d partly covered pixels\n", qPrintable(render.kind), render.size,
                  render.ratio, partial);
    }
    CHECK(partial == 0);
    CHECK(!ink.isEmpty() && ink == solid);
    const int expected = render.size == 16 ? 14 : 11;
    if (render.ratio == 1.0) {
      CHECK(ink.height() == expected);
    }
    if (render.ratio == 2.0) {
      CHECK(ink.height() == 2 * expected);
    }
  }
}

// GitHub issue 480: with Ctrl (Cmd on macOS) held over a thumbnail that a Ctrl-click loads as a
// selection, the thumbnail shows the selection cursor; it follows Ctrl presses and releases
// while the pointer rests there, and nothing else in the row takes it.
void ui_layer_thumbnail_ctrl_hover_shows_selection_cursor() {
  patchy::Document document(80, 60, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Paper", solid_pixels(80, 60, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer spot(document.allocate_layer_id(), "Spot",
                     solid_pixels(20, 20, patchy::PixelFormat::rgba8(), QColor(200, 40, 40)));
  spot.set_bounds(patchy::Rect{10, 10, 20, 20});
  patchy::PixelBuffer mask(20, 20, patchy::PixelFormat::gray8());
  mask.clear(255);
  spot.set_mask(patchy::LayerMask{patchy::Rect{10, 10, 20, 20}, std::move(mask), 0, false});
  document.add_layer(std::move(spot));
  auto&& [window, canvas] = ShownWindowFixture{};
  window.add_document_session(std::move(document), QStringLiteral("Selection Cursor"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Spot")));
  auto* content = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerContentThumbnail")) : nullptr;
  auto* mask_thumbnail = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerMaskThumbnail")) : nullptr;
  auto* name = row != nullptr ? row->findChild<QWidget*>(QStringLiteral("layerRowName")) : nullptr;
  CHECK(content != nullptr && mask_thumbnail != nullptr && name != nullptr);
  if (content == nullptr || mask_thumbnail == nullptr || name == nullptr) {
    return;
  }
  const auto has_selection_cursor = [](const QWidget* widget) {
    return widget->testAttribute(Qt::WA_SetCursor) && widget->cursor().shape() == Qt::BitmapCursor;
  };
  const auto hover = [](QWidget* widget, Qt::KeyboardModifiers modifiers) {
    const QPointF local = QRectF(widget->rect()).center();
    QMouseEvent move(QEvent::MouseMove, local, widget->mapToGlobal(local), Qt::NoButton, Qt::NoButton, modifiers);
    QApplication::sendEvent(widget, &move);
    QApplication::processEvents();
  };
  const auto key = [&window](QEvent::Type type, Qt::KeyboardModifiers modifiers, int which = Qt::Key_Control) {
    QKeyEvent event(type, which, modifiers);
    QApplication::sendEvent(&window, &event);
    QApplication::processEvents();
  };
  // The badge a Ctrl-click's combine shows (#525): 0 none, 1 add, 2 subtract, 3 intersect.
  const auto shows = [](const QWidget* widget, int operation) {
    return widget->testAttribute(Qt::WA_SetCursor) &&
           widget->cursor().pixmap().toImage() ==
               patchy::ui::load_selection_pointer_cursor(operation).pixmap().toImage();
  };

  // A plain hover leaves the pointer alone; Ctrl turns it into the selection cursor.
  hover(content, Qt::NoModifier);
  CHECK(!has_selection_cursor(content));
  hover(content, Qt::ControlModifier);
  CHECK(has_selection_cursor(content));
  // The panel with the cursor drawn where it rests (its hotspot on the thumbnail's center).
  if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
    auto shot = panel->grab().toImage();
    const auto cursor = content->cursor();
    const auto at = content->mapTo(panel, content->rect().center()) - cursor.hotSpot();
    {
      QPainter painter(&shot);
      painter.drawPixmap(at, cursor.pixmap());
    }
    const QRect crop(0, std::max(0, at.y() - 60), shot.width(), std::min(shot.height(), 150));
    save_image_artifact("issue480_selection_cursor", shot.copy(crop));
  }
  // Releasing Ctrl with the pointer still there restores the normal cursor, pressing it again
  // brings the hint back, without a mouse move.
  QCursor::setPos(content->mapToGlobal(content->rect().center()));
  QApplication::processEvents();  // the platform's own move, with no modifiers
  key(QEvent::KeyRelease, Qt::NoModifier);
  CHECK(!has_selection_cursor(content));
  key(QEvent::KeyPress, Qt::ControlModifier);
  CHECK(has_selection_cursor(content));
  CHECK(shows(content, 0));
  // Shift, Alt and Shift+Alt with Ctrl show the add, subtract and intersect badges (#525),
  // following the keys without a mouse move.
  key(QEvent::KeyPress, Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_Shift);
  CHECK(shows(content, 1));
  if (auto* panel = window.findChild<QWidget*>(QStringLiteral("layersPanel")); panel != nullptr) {
    auto shot = panel->grab().toImage();
    const auto cursor = content->cursor();
    const auto at = content->mapTo(panel, content->rect().center()) - cursor.hotSpot();
    {
      QPainter painter(&shot);
      painter.drawPixmap(at, cursor.pixmap());
    }
    const QRect crop(0, std::max(0, at.y() - 60), shot.width(), std::min(shot.height(), 150));
    save_image_artifact("issue525_layers_add_cursor", shot.copy(crop));
  }
  key(QEvent::KeyPress, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier, Qt::Key_Alt);
  CHECK(shows(content, 3));
  key(QEvent::KeyRelease, Qt::ControlModifier | Qt::AltModifier, Qt::Key_Shift);
  CHECK(shows(content, 2));
  key(QEvent::KeyRelease, Qt::ControlModifier, Qt::Key_Alt);
  CHECK(shows(content, 0));
  hover(content, Qt::ControlModifier | Qt::ShiftModifier);
  CHECK(shows(content, 1));
  hover(content, Qt::ShiftModifier);
  CHECK(!has_selection_cursor(content));
  hover(content, Qt::ControlModifier);
  // The four cursors side by side at three times their size, for the issue replies.
  {
    QImage strip(4 * 96 + 5 * 8, 96 + 16, QImage::Format_ARGB32_Premultiplied);
    strip.fill(QColor(118, 124, 132));
    QPainter painter(&strip);
    for (int operation = 0; operation < 4; ++operation) {
      painter.drawPixmap(QRect(8 + operation * 104, 8, 96, 96),
                         patchy::ui::load_selection_pointer_cursor(operation).pixmap());
    }
    painter.end();
    save_image_artifact("issue525_selection_cursors", strip);
  }
  // The mask thumbnail loads too; the name does not.
  hover(mask_thumbnail, Qt::ControlModifier);
  CHECK(has_selection_cursor(mask_thumbnail) && !has_selection_cursor(content));
  hover(name, Qt::ControlModifier);
  CHECK(!has_selection_cursor(name) && !has_selection_cursor(mask_thumbnail));
  // Ctrl pressed away from the thumbnails changes nothing.
  QCursor::setPos(name->mapToGlobal(name->rect().center()));
  QApplication::processEvents();
  key(QEvent::KeyPress, Qt::ControlModifier);
  CHECK(!has_selection_cursor(content) && !has_selection_cursor(name));
  key(QEvent::KeyRelease, Qt::NoModifier);
}

}  // namespace

std::vector<patchy::test::TestCase> layer_panel_organization_tests_animation_part();
std::vector<patchy::test::TestCase> layer_panel_organization_tests_cross_document_part();
std::vector<patchy::test::TestCase> layer_panel_organization_tests_files_as_layers_part();

std::vector<patchy::test::TestCase> layer_panel_organization_tests() {
  std::vector<patchy::test::TestCase> tests{
      {"ui_tab_switch_layers_follow_the_canvas_after_tab_reorder",
       ui_tab_switch_layers_follow_the_canvas_after_tab_reorder},
      {"ui_tab_switch_builds_layer_rows_in_view_first", ui_tab_switch_builds_layer_rows_in_view_first},
      {"ui_new_layer_defaults_and_multiselect_layers_work", ui_new_layer_defaults_and_multiselect_layers_work},
      {"ui_ungroup_layers_releases_children_in_order_and_undoes",
       ui_ungroup_layers_releases_children_in_order_and_undoes},
      {"ui_merge_down_repeatedly_collapses_to_one_layer", ui_merge_down_repeatedly_collapses_to_one_layer},
      {"ui_merge_down_preserves_transparent_pixels", ui_merge_down_preserves_transparent_pixels},
      {"ui_merge_down_rasterizes_text_target", ui_merge_down_rasterizes_text_target},
      {"ui_merge_down_flattens_single_folder_in_place", ui_merge_down_flattens_single_folder_in_place},
      {"ui_merge_down_discards_hidden_layers", ui_merge_down_discards_hidden_layers},
      {"ui_merge_down_flattens_entire_psd_to_single_layer", ui_merge_down_flattens_entire_psd_to_single_layer},
      {"ui_merge_down_merges_multiple_folders", ui_merge_down_merges_multiple_folders},
      {"ui_merge_down_merges_layers_across_folders", ui_merge_down_merges_layers_across_folders},
      {"ui_new_layer_button_inserts_above_selected_layer", ui_new_layer_button_inserts_above_selected_layer},
      {"ui_document_default_layer_selection_skips_folder",
       ui_document_default_layer_selection_skips_folder},
      {"ui_document_with_only_folders_opens_with_no_layer_selected",
       ui_document_with_only_folders_opens_with_no_layer_selected},
      {"ui_duplicate_layer_copies_text_and_folder_trees", ui_duplicate_layer_copies_text_and_folder_trees},
      {"ui_duplicate_layer_inserts_copies_above_source", ui_duplicate_layer_inserts_copies_above_source},
      {"ui_duplicate_layer_adds_rows_without_rebuilding_the_panel", ui_duplicate_layer_adds_rows_without_rebuilding_the_panel},
      {"ui_delete_layer_activates_the_layer_below", ui_delete_layer_activates_the_layer_below},
      {"ui_copy_paste_layer_panel_copies_layers_and_folder_trees",
       ui_copy_paste_layer_panel_copies_layers_and_folder_trees},
      {"ui_layer_rows_toggle_visibility_and_drag_reorder", ui_layer_rows_toggle_visibility_and_drag_reorder},
      {"ui_layer_folders_create_with_drag_drop_affordances", ui_layer_folders_create_with_drag_drop_affordances},
      {"ui_layer_panel_mixed_folder_visual_cleanup", ui_layer_panel_mixed_folder_visual_cleanup},
      {"ui_layer_thumbnails_preview_the_whole_document", ui_layer_thumbnails_preview_the_whole_document},
      {"ui_layer_thumbnail_slots_draw_outline_ring", ui_layer_thumbnail_slots_draw_outline_ring},
      {"ui_layer_thumbnail_size_menu_resizes_rows_and_persists",
       ui_layer_thumbnail_size_menu_resizes_rows_and_persists},
      {"ui_layer_thumbnails_zoom_to_content_preference", ui_layer_thumbnails_zoom_to_content_preference},
      {"ui_layer_drag_drops_child_above_parent_folder", ui_layer_drag_drops_child_above_parent_folder},
      {"ui_layer_drag_multiselect_drops_children_above_parent_folder",
       ui_layer_drag_multiselect_drops_children_above_parent_folder},
      {"ui_layer_drag_folder_header_crack_drops_inside_folder",
       ui_layer_drag_folder_header_crack_drops_inside_folder},
      {"ui_layer_drag_shows_insertion_and_folder_drop_previews",
       ui_layer_drag_shows_insertion_and_folder_drop_previews},
      {"ui_layer_list_scrolls_with_wheel_and_drag_autoscroll",
       ui_layer_list_scrolls_with_wheel_and_drag_autoscroll},
      {"ui_layer_list_pixel_wheel_scrolls_in_row_steps", ui_layer_list_pixel_wheel_scrolls_in_row_steps},
      {"ui_layer_list_edge_click_selects_without_scrolling",
       ui_layer_list_edge_click_selects_without_scrolling},
      {"ui_layer_shift_click_range_starts_at_the_clicked_layer",
       ui_layer_shift_click_range_starts_at_the_clicked_layer},
      {"ui_layer_new_folder_button_groups_dropped_layers",
       ui_layer_new_folder_button_groups_dropped_layers},
      {"ui_layer_action_buttons_accept_multiselect_drops", ui_layer_action_buttons_accept_multiselect_drops},
      {"ui_layer_add_mask_button_tracks_selection_and_adds_mask",
       ui_layer_add_mask_button_tracks_selection_and_adds_mask},
      {"ui_layer_add_mask_button_alt_click_hides_all_or_selection",
       ui_layer_add_mask_button_alt_click_hides_all_or_selection},
      {"ui_layer_add_mask_button_ctrl_click_adds_vector_mask", ui_layer_add_mask_button_ctrl_click_adds_vector_mask},
      {"ui_layer_styles_button_tracks_selection_and_lists_effects",
       ui_layer_styles_button_tracks_selection_and_lists_effects},
      {"ui_layer_panel_button_menus_show_icons", ui_layer_panel_button_menus_show_icons},
      {"ui_layer_styles_menu_entry_opens_dialog_on_effect", ui_layer_styles_menu_entry_opens_dialog_on_effect},
      {"ui_panel_footer_buttons_outline_only_on_hover", ui_panel_footer_buttons_outline_only_on_hover},
      {"ui_layer_color_labels_menu_undo_and_row_strip", ui_layer_color_labels_menu_undo_and_row_strip},
      {"ui_layer_eye_right_click_opens_color_menu", ui_layer_eye_right_click_opens_color_menu},
      {"ui_layer_color_labels_photoshop_2024_colors", ui_layer_color_labels_photoshop_2024_colors},
      {"ui_layer_color_labels_issue_shots", ui_layer_color_labels_issue_shots},
      {"ui_issue_244_sample_layers_panel_shots_if_available",
       ui_issue_244_sample_layers_panel_shots_if_available},
      {"ui_issue_246_sample_prevent_auto_nesting_if_available",
       ui_issue_246_sample_prevent_auto_nesting_if_available},
      {"ui_psd_background_hides_prevent_auto_nesting_badge", ui_psd_background_hides_prevent_auto_nesting_badge},
      {"ui_layer_folders_expand_and_contract_children", ui_layer_folders_expand_and_contract_children},
      {"ui_layer_folders_open_with_saved_expansion_state", ui_layer_folders_open_with_saved_expansion_state},
      {"ui_layer_folder_toggle_saves_without_marking_modified", ui_layer_folder_toggle_saves_without_marking_modified},
      {"ui_layer_empty_folder_disclosure_toggles_and_saves", ui_layer_empty_folder_disclosure_toggles_and_saves},
      {"ui_move_auto_select_reveals_layers_in_collapsed_folders",
       ui_move_auto_select_reveals_layers_in_collapsed_folders},
      {"ui_folder_visibility_preserves_layer_panel_scroll", ui_folder_visibility_preserves_layer_panel_scroll},
      {"ui_layer_fill_opacity_control_updates_active_layer",
       ui_layer_fill_opacity_control_updates_active_layer},
      {"ui_layer_blend_row_wraps_in_narrow_panel", ui_layer_blend_row_wraps_in_narrow_panel},
      {"ui_layer_blend_row_stays_on_one_line_in_narrow_panel",
       ui_layer_blend_row_stays_on_one_line_in_narrow_panel},
      {"ui_layer_panel_compact_width_keeps_controls_whole", ui_layer_panel_compact_width_keeps_controls_whole},
      {"ui_right_dock_opens_at_content_width_without_gap", ui_right_dock_opens_at_content_width_without_gap},
      {"ui_layer_filter_shows_matching_rows_and_ancestor_folders",
       ui_layer_filter_shows_matching_rows_and_ancestor_folders},
      {"ui_layer_filter_reveals_matches_inside_collapsed_folders",
       ui_layer_filter_reveals_matches_inside_collapsed_folders},
      {"ui_layer_filter_reapplies_after_layer_rename", ui_layer_filter_reapplies_after_layer_rename},
      {"ui_layer_filter_blocks_layer_drag_reorder", ui_layer_filter_blocks_layer_drag_reorder},
      {"ui_layer_filter_persists_across_document_tabs", ui_layer_filter_persists_across_document_tabs},
      {"ui_layer_filter_empty_match_keeps_document_state",
       ui_layer_filter_empty_match_keeps_document_state},
      {"ui_layer_filter_reveal_clears_filter_for_hidden_target",
       ui_layer_filter_reveal_clears_filter_for_hidden_target},
      {"ui_layer_filter_drag_attempt_reports_error_without_selection_sweep",
       ui_layer_filter_drag_attempt_reports_error_without_selection_sweep},
      {"ui_layer_row_selected_highlight_paints", ui_layer_row_selected_highlight_paints},
      {"ui_layer_folder_alt_click_toggles_nested_folders",
       ui_layer_folder_alt_click_toggles_nested_folders},
      {"ui_layer_folder_toggle_keeps_the_other_rows", ui_layer_folder_toggle_keeps_the_other_rows},
      {"ui_layer_folder_ctrl_alt_click_toggles_all_folders",
       ui_layer_folder_ctrl_alt_click_toggles_all_folders},
      {"ui_layer_thumbnail_double_click_zooms_canvas_to_layer",
       ui_layer_thumbnail_double_click_zooms_canvas_to_layer},
      {"ui_layer_row_name_double_click_renames_inline", ui_layer_row_name_double_click_renames_inline},
      {"ui_layer_rename_hotkey_enters_inline_edit", ui_layer_rename_hotkey_enters_inline_edit},
      {"ui_layer_inline_rename_drops_commit_after_document_switch",
       ui_layer_inline_rename_drops_commit_after_document_switch},
      {"ui_layer_shape_row_double_click_opens_layer_style", ui_layer_shape_row_double_click_opens_layer_style},
      {"ui_layer_row_badges_center_on_the_row", ui_layer_row_badges_center_on_the_row},
      {"ui_fill_layer_row_opens_fill_settings_without_shape_controls",
       ui_fill_layer_row_opens_fill_settings_without_shape_controls},
      {"ui_fill_layer_settings_title_and_fill_label_by_mode", ui_fill_layer_settings_title_and_fill_label_by_mode},
      {"ui_fill_layer_row_double_click_and_badge_open_fill_settings",
       ui_fill_layer_row_double_click_and_badge_open_fill_settings},
      {"ui_layer_vector_badge_double_click_opens_shape_appearance",
       ui_layer_vector_badge_double_click_opens_shape_appearance},
      {"ui_layer_eye_alt_click_isolates_and_restores", ui_layer_eye_alt_click_isolates_and_restores},
      {"ui_layer_eye_alt_click_folder_isolates_group", ui_layer_eye_alt_click_folder_isolates_group},
      {"ui_layer_eye_alt_click_reisolate_keeps_original_snapshot",
       ui_layer_eye_alt_click_reisolate_keeps_original_snapshot},
      {"ui_layer_eye_alt_click_after_external_change_starts_fresh",
       ui_layer_eye_alt_click_after_external_change_starts_fresh},
      {"ui_layer_eye_sweep_sets_crossed_rows_to_first_state",
       ui_layer_eye_sweep_sets_crossed_rows_to_first_state},
      {"ui_layer_eye_sweep_skips_disabled_and_off_column", ui_layer_eye_sweep_skips_disabled_and_off_column},
      {"ui_layer_eye_column_press_toggles_like_the_eye", ui_layer_eye_column_press_toggles_like_the_eye},
      {"ui_layer_eye_sweep_survives_folder_row_rebuild", ui_layer_eye_sweep_survives_folder_row_rebuild},
      {"ui_layer_eye_sweep_autoscrolls_past_the_list_edge", ui_layer_eye_sweep_autoscrolls_past_the_list_edge},
      {"ui_layer_eye_sweep_issue_407_shots", ui_layer_eye_sweep_issue_407_shots},
      {"ui_layer_clip_badge_arrow_points_down", ui_layer_clip_badge_arrow_points_down},
      {"ui_layer_rows_line_up_thumbnails_by_depth", ui_layer_rows_line_up_thumbnails_by_depth},
      {"ui_layer_row_spacing_keeps_eye_clip_and_thumbnail_close",
       ui_layer_row_spacing_keeps_eye_clip_and_thumbnail_close},
      {"ui_layer_eye_menu_sets_this_other_and_all_layers", ui_layer_eye_menu_sets_this_other_and_all_layers},
      {"ui_layer_eye_menu_opens_from_eye_column_only", ui_layer_eye_menu_opens_from_eye_column_only},
      {"ui_layer_eye_double_click_toggles_each_click", ui_layer_eye_double_click_toggles_each_click},
      {"ui_move_auto_select_click_keeps_existing_layer_rows",
       ui_move_auto_select_click_keeps_existing_layer_rows},
      {"ui_layer_list_row_masks_map_scroll_bars_without_warnings",
       ui_layer_list_row_masks_map_scroll_bars_without_warnings},
      {"ui_layer_row_tooltip_names_every_lock", ui_layer_row_tooltip_names_every_lock},
      {"ui_layer_lock_buttons_share_one_icon_height", ui_layer_lock_buttons_share_one_icon_height},
      {"ui_layer_lock_icons_land_on_whole_pixels", ui_layer_lock_icons_land_on_whole_pixels},
      {"ui_layer_thumbnail_ctrl_hover_shows_selection_cursor",
       ui_layer_thumbnail_ctrl_hover_shows_selection_cursor},
  };
  auto animation_part = layer_panel_organization_tests_animation_part();
  tests.insert(tests.end(), animation_part.begin(), animation_part.end());
  auto cross_document_part = layer_panel_organization_tests_cross_document_part();
  tests.insert(tests.end(), cross_document_part.begin(), cross_document_part.end());
  auto files_as_layers_part = layer_panel_organization_tests_files_as_layers_part();
  tests.insert(tests.end(), files_as_layers_part.begin(), files_as_layers_part.end());
  return tests;
}
