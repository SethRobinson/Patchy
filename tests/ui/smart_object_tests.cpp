#include "core/psd_source_colors.hpp"
#include <QScrollBar>
#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "ui/qt_paths.hpp"
#include "core/adjustment_layer.hpp"
#include "core/artboard.hpp"
#include "core/layer_metadata.hpp"
#include "core/smart_filter_effects.hpp"
#include "core/smart_object.hpp"
#include "core/pixel_depth.hpp"
#include "core/vector_shape.hpp"
#include "ui/missing_links_dialog.hpp"
#include "ui/network_link_trust.hpp"
#include "ui/smart_object_render.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/pattern_library.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "ui/brush_tip_library.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/binary_le.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/svg_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/script_engine.hpp"
#include "ui/qt_paths.hpp"
#include "unicode_path_names.hpp"
#include "ui/app_settings.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QScopeGuard>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QMenu>
#include <QMessageBox>
#include <QIODevice>
#include <QPixmap>
#include <QTabBar>
#include <QTabWidget>
#include <QFileDialog>
#include <QLineEdit>
#include <QTimer>
#include <QToolTip>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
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

void ui_layer_fx_and_smart_badges_stay_visible_in_narrow_panel() {
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);

  const auto long_name = QStringLiteral(
      "Placed artwork with an intentionally long layer name that must yield space to its badges");
  layer->set_name(long_name.toStdString());
  layer->set_blend_mode(patchy::BlendMode::LinearDodge);
  patchy::PixelBuffer mask_pixels(document.width(), document.height(), patchy::PixelFormat::gray8());
  mask_pixels.clear(255);
  layer->set_mask(patchy::LayerMask{patchy::Rect{0, 0, document.width(), document.height()},
                                    std::move(mask_pixels), 0, true});
  patchy::LayerDropShadow shadow;
  shadow.enabled = true;
  shadow.opacity = 0.75F;
  shadow.distance = 4.0F;
  shadow.size = 3.0F;
  layer->layer_style().drop_shadows.push_back(shadow);

  QWidget* layers_dock = patchy::ui::MainWindowTestAccess::panel_column(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layers_dock != nullptr);
  CHECK(layer_list != nullptr);
  const int narrow_width = patchy::ui::MainWindowTestAccess::right_dock_content_minimum_width(window);
  patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, narrow_width);
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  CHECK(layers_dock->width() == narrow_width);

  auto* item = require_layer_item(*layer_list, long_name);
  auto* row = layer_list->itemWidget(item);
  CHECK(row != nullptr);
  auto* name = row->findChild<QLabel*>(QStringLiteral("layerRowName"));
  auto* details = row->findChild<QLabel*>(QStringLiteral("layerRowDetails"));
  auto* fx_badge = row->findChild<QToolButton*>(QStringLiteral("layerFxBadgeButton"));
  auto* smart_badge = row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton"));
  CHECK(name != nullptr);
  CHECK(details != nullptr);
  CHECK(fx_badge != nullptr);
  CHECK(smart_badge != nullptr);

  const auto assert_badges_visible = [&] {
    layer_list->scrollToItem(item, QAbstractItemView::EnsureVisible);
    layer_list->horizontalScrollBar()->setValue(layer_list->horizontalScrollBar()->minimum());
    QApplication::processEvents();
    auto* viewport = layer_list->viewport();
    CHECK(viewport != nullptr);
    const QRect fx_rect(fx_badge->mapTo(viewport, QPoint()), fx_badge->size());
    const QRect smart_rect(smart_badge->mapTo(viewport, QPoint()), smart_badge->size());
    CHECK(fx_badge->isEnabled());
    CHECK(smart_badge->isEnabled());
    CHECK(viewport->rect().contains(fx_rect));
    CHECK(viewport->rect().contains(smart_rect));
    CHECK(!fx_rect.intersects(smart_rect));
    CHECK(fx_rect.right() < smart_rect.left());
    auto* fx_hit = viewport->childAt(fx_rect.center());
    auto* smart_hit = viewport->childAt(smart_rect.center());
    CHECK(fx_hit == fx_badge || (fx_hit != nullptr && fx_badge->isAncestorOf(fx_hit)));
    CHECK(smart_hit == smart_badge || (smart_hit != nullptr && smart_badge->isAncestorOf(smart_hit)));
  };

  assert_badges_visible();
  CHECK(name->text() == long_name);
  // The long name must elide; the shorter details line may fit since the rows tightened (#397).
  CHECK(name->fontMetrics().horizontalAdvance(name->text()) > name->width());
  patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, narrow_width + 180);
  QApplication::processEvents();
  assert_badges_visible();
  patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, narrow_width);
  QApplication::processEvents();
  CHECK(layers_dock->width() == narrow_width);
  assert_badges_visible();
  save_widget_artifact("ui_layer_fx_smart_badges_narrow_panel", *layers_dock);
  // At the compact width, the panel's rows wrapped (GitHub issue 199), the badges still show.
  const int compact_width = patchy::ui::MainWindowTestAccess::right_dock_compact_width(window);
  patchy::ui::MainWindowTestAccess::set_right_dock_stack_width(window, compact_width);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(layers_dock->width() == compact_width);
  assert_badges_visible();
  save_widget_artifact("ui_layer_fx_smart_badges_compact_panel", *layers_dock);
}

// The smart-object badge is a clickable icon button on the row's details line (it
// replaced the old "smart" text): clicking it opens the smart object's contents,
// exactly like Edit Smart Object Contents (row double-click opens layer styles).
void ui_layer_smart_object_badge_button_opens_contents() {
  patchy::ui::MainWindow window;
  show_window(window);
  open_smart_object_fixture(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto tab_count_before = tabs->count();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("small")));
  CHECK(row != nullptr);
  auto* smart_badge = row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton"));
  CHECK(smart_badge != nullptr);
  CHECK(!smart_badge->property("smartObjectLinked").toBool());
  CHECK(smart_badge->toolTip().contains(QStringLiteral("Smart object")));
  auto* details = row->findChild<QLabel*>(QStringLiteral("layerRowDetails"));
  CHECK(details != nullptr);
  CHECK(!details->text().contains(QStringLiteral("smart")));

  send_mouse(*smart_badge, QEvent::MouseButtonPress, smart_badge->rect().center(), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*smart_badge, QEvent::MouseButtonRelease, smart_badge->rect().center(), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  CHECK(tabs->tabText(tabs->currentIndex()).contains(QStringLiteral("small.png (embedded in")));
}

// A hidden layer's badges stay clickable and only look dimmed (GitHub issue 230):
// the smart-object badge of a hidden layer still opens its contents.
void ui_layer_hidden_smart_object_badge_opens_contents() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(tabs != nullptr);
  CHECK(layer_list != nullptr);
  const auto smart_badge_for_row = [&] {
    auto* row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("small")));
    CHECK(row != nullptr);
    return row == nullptr ? nullptr : row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton"));
  };

  auto* shown_badge = smart_badge_for_row();
  CHECK(shown_badge != nullptr);
  if (shown_badge == nullptr) {
    return;
  }
  CHECK(!shown_badge->property("layerRowBadgeDimmed").toBool());
  const auto shown_image = shown_badge->grab().toImage();
  save_widget_artifact("ui_layer_shown_smart_object_badge_row", *layer_list);

  // The eye updates the row in place: the same badge dims and stays enabled.
  auto* eye = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("small")))
                  ->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck"));
  CHECK(eye != nullptr);
  if (eye == nullptr) {
    return;
  }
  eye->click();
  QApplication::processEvents();
  CHECK(!layer->visible());
  CHECK(smart_badge_for_row() == shown_badge);
  CHECK(shown_badge->isEnabled());
  CHECK(shown_badge->property("layerRowBadgeDimmed").toBool());
  // The dimmed badge paints differently from the visible layer's badge.
  CHECK(shown_badge->grab().toImage() != shown_image);

  // A rebuilt row keeps the hidden layer's badge enabled and dimmed too.
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  auto* smart_badge = smart_badge_for_row();
  CHECK(smart_badge != nullptr);
  if (smart_badge == nullptr) {
    return;
  }
  CHECK(smart_badge->isEnabled());
  CHECK(smart_badge->property("layerRowBadgeDimmed").toBool());
  save_widget_artifact("ui_layer_hidden_smart_object_badge_row", *layer_list);

  const auto tab_count_before = tabs->count();
  send_mouse(*smart_badge, QEvent::MouseButtonPress, smart_badge->rect().center(), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*smart_badge, QEvent::MouseButtonRelease, smart_badge->rect().center(), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
}

// The content thumbnail's tooltip names what the row holds (GitHub issue 232):
// smart objects and shape layers say so instead of the generic "Layer thumbnail".
void ui_layer_thumbnail_tooltip_names_smart_object_and_shape_layers() {
  patchy::ui::MainWindow window;
  show_window(window);
  open_smart_object_fixture(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  const auto thumbnail_tooltip = [layer_list](patchy::LayerId id) {
    for (int index = 0; index < layer_list->count(); ++index) {
      auto* item = layer_list->item(index);
      if (item->data(Qt::UserRole).toULongLong() != static_cast<qulonglong>(id)) {
        continue;
      }
      auto* row = layer_list->itemWidget(item);
      auto* thumbnail = row == nullptr ? nullptr : row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
      return thumbnail == nullptr ? QString() : thumbnail->toolTip();
    }
    return QString();
  };
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  bool saw_pixel_layer = false;
  for (const auto& layer : document.layers()) {
    if (patchy::layer_is_smart_object(layer)) {
      CHECK(thumbnail_tooltip(layer.id()) == QStringLiteral("Smart object thumbnail"));
    } else if (layer.kind() == patchy::LayerKind::Pixel && !layer.mask().has_value()) {
      CHECK(thumbnail_tooltip(layer.id()) == QStringLiteral("Layer thumbnail"));
      saw_pixel_layer = true;
    }
  }
  CHECK(saw_pixel_layer);
  // Review capture: the smart object's row with its thumbnail tooltip drawn under it.
  if (auto* smart_item = require_layer_item(*layer_list, QStringLiteral("small")); smart_item != nullptr) {
    auto* thumbnail = layer_list->itemWidget(smart_item)->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
    CHECK(thumbnail != nullptr);
    if (thumbnail != nullptr) {
      QToolTip::showText(thumbnail->mapToGlobal(thumbnail->rect().center()), thumbnail->toolTip(), thumbnail);
      QApplication::processEvents();
      QWidget* tip = nullptr;
      for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->inherits("QTipLabel") && widget->isVisible()) {
          tip = widget;
        }
      }
      CHECK(tip != nullptr);
      if (tip != nullptr) {
        save_stacked_artifact("issue_232_thumbnail_tooltip",
                              {layer_list->grab().toImage(), tip->grab().toImage()});
      }
      QToolTip::hideText();
    }
  }

  auto* canvas = require_canvas(window);
  canvas->set_tool(patchy::ui::CanvasTool::Rectangle);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(4, 4)),
       canvas->widget_position_for_document_point(QPoint(20, 16)));
  QApplication::processEvents();
  const auto shape_id = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).active_layer_id();
  CHECK(shape_id.has_value());
  if (!shape_id.has_value()) {
    return;
  }
  const auto* shape = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(*shape_id);
  if (shape == nullptr || !patchy::layer_is_vector_shape(*shape)) {
    patchy::test::ui::print_shape_drag_state(window, *canvas, "thumbnail tooltip");
  }
  CHECK(shape != nullptr && patchy::layer_is_vector_shape(*shape));
  CHECK(thumbnail_tooltip(*shape_id) == QStringLiteral("Shape layer thumbnail"));
}

// "Convert to Normal Layer (Rasterize)" in the Smart Objects menus is a
// discoverable alias for Rasterize: it demotes the smart object to a plain
// pixel layer while keeping its rendered pixels.
void ui_smart_object_to_normal_layer_action_rasterizes() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* smart_layer = document.find_layer(layer_id);
  CHECK(smart_layer != nullptr);
  CHECK(patchy::layer_is_smart_object(*smart_layer));
  const auto pixels_before = smart_layer->pixels();

  auto* to_normal = require_action(window, "layerSmartObjectToNormalAction");
  CHECK(to_normal->text().contains(QStringLiteral("Convert to Normal Layer")));
  to_normal->trigger();
  QApplication::processEvents();

  const auto* rasterized = document.find_layer(layer_id);
  CHECK(rasterized != nullptr);
  CHECK(!patchy::layer_is_smart_object(*rasterized));
  CHECK(rasterized->pixels().width() == pixels_before.width());
  CHECK(rasterized->pixels().height() == pixels_before.height());

  // The layer row lost its smart-object badge after the conversion.
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  for (int i = 0; i < layer_list->count(); ++i) {
    auto* row = layer_list->itemWidget(layer_list->item(i));
    CHECK(row == nullptr ||
          row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton")) == nullptr);
  }
}

// A right-click on the smart object badge (#474) opens the Layer > Smart Objects commands for that
// row, with their own names and enabled states; it neither opens the contents (the left click) nor
// the row's menu.
void ui_layer_smart_object_badge_right_click_opens_smart_object_menu() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(tabs != nullptr && layer_list != nullptr);
  const auto tab_count_before = tabs->count();
  // Another row is the selected, active one first (rows rebuild, so items are looked up afresh).
  const auto select_other_row = [&] {
    auto* smart_item = require_layer_item(*layer_list, QStringLiteral("small"));
    auto* other_item = layer_list->item(layer_list->row(smart_item) == 0 ? 1 : 0);
    CHECK(other_item != nullptr);
    layer_list->clearSelection();
    layer_list->setCurrentItem(other_item);
    other_item->setSelected(true);
    QApplication::processEvents();
    CHECK(std::as_const(document).active_layer_id() != layer_id);
  };
  select_other_row();

  const auto badge_menu = [&](const char* pick, const std::string& artifact = {}) {
    return right_click_layer_row_widget(*layer_list, QStringLiteral("small"),
                                        QStringLiteral("layerSmartObjectBadgeButton"), QString::fromLatin1(pick),
                                        artifact);
  };
  auto seen = badge_menu("", "issue474_smart_object_badge_menu");
  CHECK(seen.name == QStringLiteral("layerSmartObjectBadgeMenu"));
  CHECK(seen.actions ==
        (QStringList{QStringLiteral("layerSmartObjectReplaceAction"), QStringLiteral("-"),
                     QStringLiteral("layerSmartObjectUpdateAction"), QStringLiteral("layerSmartObjectRelinkAction"),
                     QStringLiteral("layerSmartObjectEmbedAction"), QStringLiteral("-"),
                     QStringLiteral("layerSmartObjectToLayersAction"), QStringLiteral("layerSmartObjectToNormalAction"),
                     QStringLiteral("-"), QStringLiteral("layerSmartObjectExportAction")}));
  CHECK(seen.texts.value(0) == QStringLiteral("Replace Smart Object Contents..."));
  CHECK(seen.texts.value(7) == QStringLiteral("Convert to Normal Layer (Rasterize)"));
  // Embedded: Replace, Convert to Normal Layer and Export are on; the linked-file entries are off.
  CHECK(seen.enabled.value(0) && !seen.enabled.value(2) && !seen.enabled.value(3) && !seen.enabled.value(4));
  CHECK(seen.enabled.value(7) && seen.enabled.value(9));
  CHECK(std::as_const(document).active_layer_id() == layer_id);
  CHECK(require_layer_item(*layer_list, QStringLiteral("small"))->isSelected());
  CHECK(layer_list->selectedItems().size() == 1);
  CHECK(tabs->count() == tab_count_before);  // the right click did not open the contents

  // Linked: Update, Relink and Embed turn on, and Embed Linked acts on the row.
  ensure_artifact_dir();
  const auto linked_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-badge-menu.png")))
          .absoluteFilePath();
  convert_fixture_source_to_external(window, layer_id, linked_path);
  patchy::ui::MainWindowTestAccess::refresh_layer_ui(window);
  QApplication::processEvents();
  CHECK(patchy::smart_object_lock_reason(*std::as_const(document).find_layer(layer_id)) == "external");
  select_other_row();
  seen = badge_menu("layerSmartObjectEmbedAction");
  CHECK(seen.enabled.value(2) && seen.enabled.value(3) && seen.enabled.value(4));
  CHECK(patchy::smart_object_lock_reason(*std::as_const(document).find_layer(layer_id)).empty());

  // Convert to Normal Layer from the badge rasterizes that layer.
  select_other_row();
  badge_menu("layerSmartObjectToNormalAction");
  const auto* rasterized = std::as_const(document).find_layer(layer_id);
  CHECK(rasterized != nullptr && !patchy::layer_is_smart_object(*rasterized));
  CHECK(tabs->count() == tab_count_before);
}

// Painting on a smart object pops the paint prompt (paintSmartObjectMessageBox)
// instead of the old status-bar refusal. Rasterize demotes just the painted
// layer in one undo step; the triggering press is consumed (the modal swallowed
// its release), so the user strokes again on the now-plain layer.
void ui_smart_object_paint_prompt_rasterize_choice() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(230, 20, 20));
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  const QPoint stroke_document_point(48, 48);  // inside the placed content
  const auto before_stroke = canvas_pixel(*canvas, stroke_document_point);
  const auto stroke_widget_point = canvas->widget_position_for_document_point(stroke_document_point);
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("paintSmartObjectMessageBox")));
    CHECK(box != nullptr);
    if (box == nullptr) {
      return;
    }
    saw_dialog = true;
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::DestructiveRole) {
        button->click();
        return;
      }
    }
    CHECK(false);
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, stroke_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, stroke_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(saw_dialog);

  const auto* rasterized = document.find_layer(layer_id);
  CHECK(rasterized != nullptr);
  CHECK(!patchy::layer_is_smart_object(*rasterized));
  CHECK(color_close(canvas_pixel(*canvas, stroke_document_point), before_stroke, 0));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Paint again")));

  // A second stroke lands now that the layer is a plain pixel layer.
  send_mouse(*canvas, QEvent::MouseButtonPress, stroke_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, stroke_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(!color_close(canvas_pixel(*canvas, stroke_document_point), before_stroke, 0));

  // Undo the stroke, then the rasterize: the smart object comes back.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  const auto* restored = document.find_layer(layer_id);
  CHECK(restored != nullptr);
  CHECK(patchy::layer_is_smart_object(*restored));
}

// The prompt's Edit Contents button opens the embedded source as a child tab,
// exactly like the badge click, leaving the smart object and its pixels alone.
void ui_smart_object_paint_prompt_edit_contents_choice() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(230, 20, 20));
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto tab_count_before = tabs->count();

  const QPoint stroke_document_point(48, 48);
  const auto before_stroke = canvas_pixel(*canvas, stroke_document_point);
  const auto stroke_widget_point = canvas->widget_position_for_document_point(stroke_document_point);
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("paintSmartObjectMessageBox")));
    CHECK(box != nullptr);
    if (box == nullptr) {
      return;
    }
    saw_dialog = true;
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::AcceptRole) {
        button->click();
        return;
      }
    }
    CHECK(false);
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, stroke_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, stroke_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(saw_dialog);

  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  const auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  CHECK(patchy::layer_is_smart_object(*layer));
  CHECK(color_close(canvas_pixel(*canvas, stroke_document_point), before_stroke, 0));
}

// Cancel (and Esc, which lands on the same button) leaves everything untouched.
void ui_smart_object_paint_prompt_cancel_choice() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(230, 20, 20));
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto tab_count_before = tabs->count();
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  const QPoint stroke_document_point(48, 48);
  const auto before_stroke = canvas_pixel(*canvas, stroke_document_point);
  const auto stroke_widget_point = canvas->widget_position_for_document_point(stroke_document_point);
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("paintSmartObjectMessageBox")));
    CHECK(box != nullptr);
    if (box == nullptr) {
      return;
    }
    saw_dialog = true;
    auto* cancel = box->button(QMessageBox::Cancel);
    CHECK(cancel != nullptr);
    cancel->click();
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, stroke_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, stroke_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(saw_dialog);

  const auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  CHECK(patchy::layer_is_smart_object(*layer));
  CHECK(color_close(canvas_pixel(*canvas, stroke_document_point), before_stroke, 0));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before);
  CHECK(tabs->count() == tab_count_before);
}

// Preview-locked smart objects (warp, filters, ...) can't open their contents,
// so the prompt omits Edit Contents and offers only Rasterize / Cancel.
void ui_smart_object_paint_prompt_locked_omits_edit_contents() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  layer->metadata()[patchy::kLayerMetadataSmartObjectLock] = "warp";
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();

  const QPoint stroke_document_point(48, 48);
  const auto stroke_widget_point = canvas->widget_position_for_document_point(stroke_document_point);
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("paintSmartObjectMessageBox")));
    CHECK(box != nullptr);
    if (box == nullptr) {
      return;
    }
    saw_dialog = true;
    bool has_rasterize = false;
    for (auto* button : box->buttons()) {
      CHECK(box->buttonRole(button) != QMessageBox::AcceptRole);
      has_rasterize = has_rasterize || box->buttonRole(button) == QMessageBox::DestructiveRole;
    }
    CHECK(has_rasterize);
    auto* cancel = box->button(QMessageBox::Cancel);
    CHECK(cancel != nullptr);
    cancel->click();
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, stroke_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, stroke_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(saw_dialog);

  const auto* untouched = document.find_layer(layer_id);
  CHECK(untouched != nullptr);
  CHECK(patchy::layer_is_smart_object(*untouched));
  CHECK(patchy::smart_object_lock_reason(*untouched) == "warp");
}

// Linked (external-file) smart objects get their own badge icon and tooltip so
// they read differently from embedded ones in the panel.
void ui_layer_smart_object_badge_shows_linked_variant() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Embedded",
                           solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(200, 60, 60, 255)));
  document.add_pixel_layer("Linked", solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(60, 200, 60, 255)));
  patchy::SmartObjectPlacement placement;
  placement.uuid = "11111111-2222-3333-4444-555555555555";
  placement.transform = {0.0, 0.0, 32.0, 0.0, 32.0, 32.0, 0.0, 32.0};
  placement.width = 32.0;
  placement.height = 32.0;
  patchy::set_layer_smart_object_metadata(document.layers().front(), placement, "placed-embedded", "SoLd", "",
                                          patchy::kSmartObjectRasterStatusPhotoshop);
  patchy::set_layer_smart_object_metadata(document.layers().back(), placement, "placed-linked", "SoLd", "external",
                                          patchy::kSmartObjectRasterStatusPhotoshop);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Smart Badges"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* embedded_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Embedded")));
  auto* linked_row = layer_list->itemWidget(require_layer_item(*layer_list, QStringLiteral("Linked")));
  CHECK(embedded_row != nullptr);
  CHECK(linked_row != nullptr);
  auto* embedded_badge = embedded_row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton"));
  auto* linked_badge = linked_row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton"));
  CHECK(embedded_badge != nullptr);
  CHECK(linked_badge != nullptr);
  CHECK(!embedded_badge->property("smartObjectLinked").toBool());
  CHECK(linked_badge->property("smartObjectLinked").toBool());
  CHECK(embedded_badge->toolTip().contains(QStringLiteral("Smart object")));
  CHECK(linked_badge->toolTip().contains(QStringLiteral("Linked smart object")));

  // Both icons render real (non-empty) art -- a typo'd qrc alias renders empty
  // silently -- and the linked variant is visually distinct from the embedded one.
  const auto embedded_image = embedded_badge->icon().pixmap(QSize(16, 16)).toImage();
  const auto linked_image = linked_badge->icon().pixmap(QSize(16, 16)).toImage();
  const auto opaque_pixels = [](const QImage& image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (image.pixelColor(x, y).alpha() > 32) {
          ++count;
        }
      }
    }
    return count;
  };
  CHECK(opaque_pixels(embedded_image) > 20);
  CHECK(opaque_pixels(linked_image) > 20);
  CHECK(embedded_image != linked_image);
  save_widget_artifact("ui_layer_smart_object_badge_linked_variant", window);
}

// GitHub issue 266: clicking a row's smart-object badge on a linked smart object whose
// file is missing reports the error on the status bar, and the Layers panel must stay
// where it was: the row is under the pointer, so centering it moved the list out from
// under the button. A document long enough to scroll, the linked row scrolled to the top
// edge of the viewport, then a user-style click on its badge: the scroll value, the row
// widget and the badge's position are all unchanged afterwards.
void ui_layer_smart_object_badge_click_keeps_panel_scroll() {
  patchy::Document document(32, 32, patchy::PixelFormat::rgba8());
  for (int index = 0; index < 24; ++index) {
    document.add_pixel_layer("Filler " + std::to_string(index),
                             solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(60, 60, 200, 255)));
  }
  document.add_pixel_layer("Linked", solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(60, 200, 60, 255)));
  for (int index = 24; index < 27; ++index) {
    document.add_pixel_layer("Filler " + std::to_string(index),
                             solid_pixels(32, 32, patchy::PixelFormat::rgba8(), QColor(60, 60, 200, 255)));
  }
  patchy::SmartObjectPlacement placement;
  placement.uuid = "11111111-2222-3333-4444-666666666666";
  placement.transform = {0.0, 0.0, 32.0, 0.0, 32.0, 32.0, 0.0, 32.0};
  placement.width = 32.0;
  placement.height = 32.0;
  patchy::Layer* linked_layer = nullptr;
  for (auto& layer : document.layers()) {
    if (layer.name() == "Linked") {
      linked_layer = &layer;
    }
  }
  CHECK(linked_layer != nullptr);
  patchy::set_layer_smart_object_metadata(*linked_layer, placement, "placed-linked-missing", "SoLd", "external",
                                          patchy::kSmartObjectRasterStatusPhotoshop);
  patchy::SmartObjectSource missing;
  missing.kind = patchy::SmartObjectSourceKind::ExternalFile;
  missing.uuid = placement.uuid;
  missing.filename = "nowhere.png";
  missing.filetype = "png ";
  missing.external_original_path =
      QDir::toNativeSeparators(QFileInfo(QStringLiteral("test-artifacts/so-missing-266/nowhere.png")).absoluteFilePath())
          .toStdString();
  missing.external_rel_path = "so-missing-266/nowhere.png";
  document.metadata().smart_objects.add_external(missing);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Badge Scroll"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* scroll_bar = layer_list->verticalScrollBar();
  CHECK(scroll_bar != nullptr);
  auto* item = require_layer_item(*layer_list, QStringLiteral("Linked"));
  layer_list->scrollToItem(item, QAbstractItemView::PositionAtTop);
  QApplication::processEvents();
  // The list is long enough to scroll either way from here: rows above and below.
  CHECK(scroll_bar->value() > scroll_bar->minimum());
  CHECK(scroll_bar->value() < scroll_bar->maximum());
  const auto scroll_before = scroll_bar->value();
  QPointer<QWidget> row = layer_list->itemWidget(item);
  CHECK(row != nullptr);
  QPointer<QToolButton> badge = row->findChild<QToolButton*>(QStringLiteral("layerSmartObjectBadgeButton"));
  CHECK(badge != nullptr);
  const auto badge_global_before = badge->mapToGlobal(badge->rect().center());

  click_widget_like_a_user(*layer_list->viewport(),
                           layer_list->viewport()->mapFromGlobal(badge_global_before));
  for (int pass = 0; pass < 4; ++pass) {
    QApplication::processEvents();  // the badge handler and the status error are deferred
  }

  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("not found")));
  CHECK(scroll_bar->value() == scroll_before);
  CHECK(row != nullptr && badge != nullptr);  // no rebuild: the pointer is still over the same button
  CHECK(badge->mapToGlobal(badge->rect().center()) == badge_global_before);
  CHECK(badge->rect().contains(badge->mapFromGlobal(badge_global_before)));
  save_widget_artifact("ui_layer_smart_object_badge_click_keeps_panel_scroll", window);
}

void ui_cmyk_smart_object_content_edits_keep_native_saves() {
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::set_deep_editing_override(true);
  struct RestoreDepth { ~RestoreDepth() { patchy::set_deep_editing_override(std::nullopt); } } restore_depth;
  for (const auto& name : {"smart-gradient", "smart-filtered-8", "smart-gradient-16"}) {
    patchy::ui::MainWindow window;
    show_window(window);
    const auto path = patchy::test::committed_psd_fixture_path(std::string("cmyk-render/") + name + ".psd");
    patchy::ui::MainWindowTestAccess::open_document_path(window, patchy::ui::to_qstring(path));
    auto& parent = patchy::ui::MainWindowTestAccess::document(window);
    const auto found = std::find_if(std::as_const(parent).layers().begin(), std::as_const(parent).layers().end(),
        [](const auto& layer) { return patchy::layer_is_smart_object(layer); });
    CHECK(found != std::as_const(parent).layers().end());
    const auto id = found->id();
    const bool filtered = found->smart_filter_stack() != nullptr;
    parent.set_active_layer(id);
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
    CHECK(tabs != nullptr);
    const auto parent_index = tabs->currentIndex();
    patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
    QApplication::processEvents();
    CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
    auto& child = patchy::ui::MainWindowTestAccess::document(window);
    CHECK(child.layers().size() == 1);
    child.layers().front().set_pixels(solid_pixels(child.width(), child.height(),
        patchy::PixelFormat::rgba8(), QColor(20, 200, 40, 255)));
    child.layers().front().set_bounds(patchy::Rect::from_size(child.width(), child.height()));
    patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();
    CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
    tabs->setCurrentIndex(parent_index);
    QApplication::processEvents();
    const auto& edited = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
    CHECK(edited.find_layer(id)->psd_native_colors() != nullptr);
    ensure_artifact_dir();
    for (const bool large : {false, true}) {
      patchy::psd::WriteOptions options;
      options.large_document = large;
      const auto output = std::filesystem::path("test-artifacts") /
          (std::string("ui_cmyk_edited_") + name + (large ? ".psb" : ".psd"));
      patchy::psd::DocumentIo::write_layered_rgb8_file(edited, output, options);
      patchy::psd::ReadOptions read;
      read.keep_bit_depth = true;
      const auto reopened = patchy::psd::DocumentIo::read_file(output, read);
      CHECK(reopened.metadata().psd_native_color_space != nullptr);
      CHECK(reopened.metadata().psd_native_color_space->mode == 4);
      const auto placed = std::find_if(reopened.layers().begin(), reopened.layers().end(),
          [](const auto& layer) { return patchy::layer_is_smart_object(layer); });
      CHECK(placed != reopened.layers().end());
      CHECK((placed->smart_filter_stack() != nullptr) == filtered);
      if (filtered) CHECK(reopened.metadata().smart_filter_effects.find_unique(
          patchy::smart_object_placed_uuid(*placed))->native_color_space != nullptr);
    }
  }
}

// Export Smart Object Contents writes the embedded file to a Unicode path through a sibling
// temporary and a rename: an existing, longer file at the target is replaced whole, with no
// stale tail left from an in-place truncating write.
void ui_smart_object_export_contents_writes_unicode_path_atomically() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  document.set_active_layer(layer_id);
  const auto* source =
      document.metadata().smart_objects.find(patchy::smart_object_source_uuid(*document.find_layer(layer_id)));
  CHECK(source != nullptr && source->file_bytes != nullptr);
  if (source == nullptr || source->file_bytes == nullptr) {
    return;
  }
  const auto expected = *source->file_bytes;

  const auto dir = std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"smart object export"));
  const auto target = dir / (patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem) += ".psb");
  {
    std::ofstream stale(target, std::ios::binary);
    const std::string filler(expected.size() + 4096U, 'x');
    stale.write(filler.data(), static_cast<std::streamsize>(filler.size()));
  }
  const auto target_path = patchy::ui::to_qstring(target);
  when_dialog_visible(QStringLiteral("exportSmartObjectContentsFileDialog"), [target_path](QDialog& dialog) {
    auto* files = qobject_cast<QFileDialog*>(&dialog);
    CHECK(files != nullptr);
    if (files == nullptr) {
      dialog.reject();
      return;
    }
    files->selectFile(target_path);
    // selectFile leaves a focused name field alone; type the name too (as the Export for Web test does).
    if (auto* name = files->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")); name != nullptr) {
      name->setText(target_path);
    }
    // The target exists, so the dialog asks to replace it from inside accept(); armed first,
    // this answers Yes from that question's event loop.
    QTimer::singleShot(0, [] {
      for (auto* widget : QApplication::topLevelWidgets()) {
        if (auto* box = qobject_cast<QMessageBox*>(widget); box != nullptr && box->isVisible()) {
          for (auto* button : box->buttons()) {
            const auto role = box->buttonRole(button);
            if (role == QMessageBox::YesRole || role == QMessageBox::AcceptRole) {
              button->click();
              return;
            }
          }
        }
      }
    });
    static_cast<QDialog*>(files)->accept();
    if (files->isVisible()) {
      CHECK(false);
      files->reject();
    }
  });
  require_action(window, "layerSmartObjectExportAction")->trigger();
  QApplication::processEvents();

  std::ifstream written(target, std::ios::binary);
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(written)), std::istreambuf_iterator<char>());
  if (bytes != expected) {
    std::cerr << "export wrote " << bytes.size() << " bytes, expected " << expected.size() << "; status: "
              << window.statusBar()->currentMessage().toStdString() << std::endl;
  }
  CHECK(bytes == expected);
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Exported smart object contents")));
  std::size_t leftovers = 0;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.path() != target) {
      ++leftovers;
    }
  }
  CHECK(leftovers == 0U);
}

void ui_smart_object_edit_contents_commit_rerenders_parent() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto parent_tab_index = tabs->currentIndex();
  const auto tab_count_before = tabs->count();
  auto& parent_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto uuid = patchy::smart_object_source_uuid(*parent_document.find_layer(layer_id));
  const auto placed_uuid =
      patchy::smart_object_placed_uuid(*parent_document.find_layer(layer_id));
  const auto* source = parent_document.metadata().smart_objects.find(uuid);
  CHECK(source != nullptr && source->file_bytes != nullptr);
  const auto original_bytes = source->file_bytes;
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  const auto original_center = [&]() -> std::array<std::uint8_t, 4> {
    const auto& pixels = parent_document.find_layer(layer_id)->pixels();
    const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
    CHECK(px != nullptr);
    return {px[0], px[1], px[2], px[3]};
  }();

  // Double-clicking a smart object's row opens the LAYER STYLES dialog like any
  // other layer (the badge button / Smart Objects menus open the contents), so
  // the double-click must NOT spawn a child tab.
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->currentItem() != nullptr);
  const auto row_center = layer_list->visualItemRect(layer_list->currentItem()).center();
  bool saw_style_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog"));
    CHECK(dialog != nullptr);
    saw_style_dialog = true;
    dialog->reject();
  }));
  QMouseEvent double_click(QEvent::MouseButtonDblClick, QPointF(row_center),
                           layer_list->viewport()->mapToGlobal(row_center), Qt::LeftButton, Qt::LeftButton,
                           Qt::NoModifier);
  QApplication::sendEvent(layer_list->viewport(), &double_click);
  QApplication::processEvents();
  CHECK(saw_style_dialog);
  CHECK(tabs->count() == tab_count_before);

  // Edit Smart Object Contents opens the contents as a linked child tab.
  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  CHECK(tabs->tabText(tabs->currentIndex()).contains(QStringLiteral("small.png (embedded in")));
  CHECK(patchy::ui::MainWindowTestAccess::document(window).width() == 32);
  CHECK(patchy::ui::MainWindowTestAccess::document(window).height() == 24);

  // Focus-if-open: reopening from the parent focuses the existing child tab.
  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));

  // Edit the child (fill green) and commit with Save; the child marks clean.
  auto& child_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(!child_document.layers().empty());
  auto& child_layer = child_document.layers().front();
  child_layer.set_pixels(solid_pixels(32, 24, patchy::PixelFormat::rgba8(), QColor(20, 200, 40, 255)));
  child_layer.set_bounds(patchy::Rect{0, 0, 32, 24});
  patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));

  // The parent preview re-rendered from the committed bytes, as ONE undo step.
  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  auto& parent_after = patchy::ui::MainWindowTestAccess::document(window);
  const auto* committed_layer = parent_after.find_layer(layer_id);
  CHECK(committed_layer != nullptr);
  const auto& committed_pixels = committed_layer->pixels();
  const auto* center_px = committed_pixels.pixel(committed_pixels.width() / 2, committed_pixels.height() / 2);
  CHECK(center_px != nullptr);
  CHECK(center_px[0] < 60 && center_px[1] > 150 && center_px[2] < 80);
  const auto raster_status = std::as_const(*committed_layer).metadata().find(
      patchy::kLayerMetadataSmartObjectRasterStatus);
  CHECK(raster_status != std::as_const(*committed_layer).metadata().end() &&
        raster_status->second == patchy::kSmartObjectRasterStatusPatchy);
  const auto refreshed_uuid = patchy::smart_object_source_uuid(*committed_layer);
  const auto refreshed_placed_uuid =
      patchy::smart_object_placed_uuid(*committed_layer);
  CHECK(refreshed_uuid != uuid);
  CHECK(refreshed_placed_uuid != placed_uuid);
  CHECK(parent_after.metadata().smart_objects.find(uuid) == nullptr);
  const auto* source_after =
      parent_after.metadata().smart_objects.find(refreshed_uuid);
  CHECK(source_after != nullptr && source_after->file_bytes != nullptr);
  CHECK(source_after->file_bytes != original_bytes);
  CHECK(source_after->dirty);
  // E4 acceptance artifact: Photoshop must open this, edit its contents, and resave
  // clean (verified by the COM gate; see docs/smart-objects.md).
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      parent_after, std::filesystem::path("test-artifacts/ui_smart_object_committed.psd"));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));

  // Undo restores both the preview and the embedded bytes (snapshots share the
  // original payload, so pointer equality holds).
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  auto& parent_undone = patchy::ui::MainWindowTestAccess::document(window);
  const auto* undone_source = parent_undone.metadata().smart_objects.find(uuid);
  CHECK(undone_source != nullptr);
  CHECK(undone_source->file_bytes == original_bytes);
  const auto* undone_layer = parent_undone.find_layer(layer_id);
  CHECK(undone_layer != nullptr);
  const auto& undone_pixels = undone_layer->pixels();
  const auto* undone_px = undone_pixels.pixel(undone_pixels.width() / 2, undone_pixels.height() / 2);
  CHECK(undone_px != nullptr);
  CHECK(undone_px[0] == original_center[0] && undone_px[1] == original_center[1] &&
        undone_px[2] == original_center[2] && undone_px[3] == original_center[3]);
  // The still-open child must follow parent history across UUID replacements.
  patchy::ui::MainWindowTestAccess::redo(window);
  patchy::ui::MainWindowTestAccess::undo(window);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);

}

void ui_smart_object_locked_refusal_and_parent_close_prompt() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto tab_count_before = tabs->count();  // a fresh window may hold an Untitled tab too
  const auto parent_tab_index = tabs->currentIndex();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // A preview-locked smart object refuses Edit Contents with an explanation.
  auto* layer = document.find_layer(layer_id);
  CHECK(layer != nullptr);
  layer->metadata()[patchy::kLayerMetadataSmartObjectLock] = "filters";
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Smart Filters")));
  layer->metadata().erase(patchy::kLayerMetadataSmartObjectLock);

  // Editable again: open the child, then close the PARENT tab. The children prompt
  // appears; accepting it closes the child first, then the parent.
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before + 1);
  int close_poll_attempts = 0;
  bool saw_children_prompt = false;
  QTimer close_poller;
  QObject::connect(&close_poller, &QTimer::timeout, [&close_poll_attempts, &saw_children_prompt, &close_poller] {
    if (++close_poll_attempts > 500) {
      close_poller.stop();
      return;
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box != nullptr && box->objectName() == QStringLiteral("closeSmartObjectChildrenMessageBox") &&
          box->isVisible()) {
        saw_children_prompt = true;
        box->button(QMessageBox::Yes)->click();
        close_poller.stop();
        return;
      }
    }
  });
  close_poller.start(10);
  const bool closed = patchy::ui::MainWindowTestAccess::close_document_tab(window, parent_tab_index);
  QApplication::processEvents();
  close_poller.stop();
  CHECK(closed);
  CHECK(saw_children_prompt);
  CHECK(tabs->count() == tab_count_before - 1);  // child and parent both gone
}

void ui_smart_object_replace_contents_repoints_shared_layers() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto old_uuid = patchy::smart_object_source_uuid(*document.find_layer(layer_id));
  const auto* old_source = document.metadata().smart_objects.find(old_uuid);
  CHECK(old_source != nullptr && old_source->file_bytes != nullptr);
  const auto original_bytes = old_source->file_bytes;

  // Duplicate the layer: both instances share the source uuid (Photoshop's rule).
  require_action(window, "layerDuplicateAction")->trigger();
  QApplication::processEvents();
  std::vector<patchy::LayerId> shared_ids;
  std::array<double, 2> centers_x{};
  std::array<double, 2> centers_y{};
  for (const auto& candidate : std::as_const(document).layers()) {
    if (patchy::layer_is_smart_object(candidate) && patchy::smart_object_source_uuid(candidate) == old_uuid) {
      const auto placement = patchy::smart_object_placement_from_layer(candidate);
      CHECK(placement.has_value());
      CHECK(shared_ids.size() < 2U);
      centers_x[shared_ids.size()] =
          (placement->transform[0] + placement->transform[2] + placement->transform[4] + placement->transform[6]) /
          4.0;
      centers_y[shared_ids.size()] =
          (placement->transform[1] + placement->transform[3] + placement->transform[5] + placement->transform[7]) /
          4.0;
      shared_ids.push_back(candidate.id());
    }
  }
  CHECK(shared_ids.size() == 2U);

  // Author a 10x8 blue replacement png.
  ensure_artifact_dir();
  const auto replacement_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-replacement.png")))
          .absoluteFilePath();
  QImage replacement(10, 8, QImage::Format_RGBA8888);
  replacement.fill(QColor(30, 60, 220, 255));
  CHECK(replacement.save(replacement_path));

  // Qt-authored pngs carry a pHYs density chunk, and the E5 rule preserves the
  // content-inch map, so the expected quad size scales by old_dpi/new_dpi. Derive
  // the density exactly as the replace path does (the absolute rule is pinned by
  // smart_object_rescaled_placement_matches_photoshop_replace_rule in test_main).
  const double replacement_dpi = [&] {
    QFile replacement_file(replacement_path);
    CHECK(replacement_file.open(QIODevice::ReadOnly));
    const auto raw = replacement_file.readAll();
    patchy::SmartObjectSource probe;
    probe.kind = patchy::SmartObjectSourceKind::Embedded;
    probe.filename = "so-replacement.png";
    probe.filetype = "png ";
    probe.file_bytes = std::make_shared<const std::vector<std::uint8_t>>(raw.begin(), raw.end());
    return patchy::ui::smart_object_source_dpi(probe);
  }();
  const double expected_width = 10.0 * 72.0 / replacement_dpi;
  const double expected_height = 8.0 * 72.0 / replacement_dpi;

  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  document.set_active_layer(shared_ids.back());
  patchy::ui::MainWindowTestAccess::replace_smart_object_contents_with_path(window, replacement_path);
  QApplication::processEvents();

  // Every layer that referenced the old uuid repointed to ONE fresh element; the old
  // element is gone; names swapped the old stem for the new one; each quad kept its
  // own center at the new 10x8 content size (E5 semantics).
  CHECK(document.metadata().smart_objects.find(old_uuid) == nullptr);
  std::string new_uuid;
  for (std::size_t i = 0; i < shared_ids.size(); ++i) {
    const auto* updated = document.find_layer(shared_ids[i]);
    CHECK(updated != nullptr);
    CHECK(patchy::layer_is_smart_object(*updated));
    const auto uuid = patchy::smart_object_source_uuid(*updated);
    CHECK(!uuid.empty() && uuid != old_uuid);
    if (new_uuid.empty()) {
      new_uuid = uuid;
    }
    CHECK(uuid == new_uuid);
    CHECK(updated->name().rfind("so-replacement", 0) == 0);
    CHECK(patchy::layer_smart_object_block_dirty(*updated));
    const auto placement = patchy::smart_object_placement_from_layer(*updated);
    CHECK(placement.has_value());
    CHECK(placement->width == 10.0 && placement->height == 8.0);
    CHECK(std::abs(placement->transform[2] - placement->transform[0] - expected_width) < 1e-6);
    CHECK(std::abs(placement->transform[7] - placement->transform[1] - expected_height) < 1e-6);
    const auto center_x =
        (placement->transform[0] + placement->transform[2] + placement->transform[4] + placement->transform[6]) / 4.0;
    const auto center_y =
        (placement->transform[1] + placement->transform[3] + placement->transform[5] + placement->transform[7]) / 4.0;
    CHECK(std::abs(center_x - centers_x[i]) < 1e-9);
    CHECK(std::abs(center_y - centers_y[i]) < 1e-9);
    const auto& pixels = updated->pixels();
    const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
    CHECK(px != nullptr);
    CHECK(px[2] > 150 && px[0] < 90);  // blue replacement rendered
  }
  const auto* new_source = document.metadata().smart_objects.find(new_uuid);
  CHECK(new_source != nullptr);
  CHECK(new_source->filename == "so-replacement.png");
  CHECK(new_source->filetype == "png ");
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);
  // E4 acceptance artifact: a replaced (fresh uuid, regenerated SoLd, pruned old
  // element) document Photoshop must open and resave clean.
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts/ui_smart_object_replaced.psd"));

  // One undo restores the old element, uuids, and names.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  auto& undone_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* restored_source = undone_document.metadata().smart_objects.find(old_uuid);
  CHECK(restored_source != nullptr);
  CHECK(restored_source->file_bytes == original_bytes);
  const auto* restored_layer = undone_document.find_layer(layer_id);
  CHECK(restored_layer != nullptr);
  CHECK(restored_layer->name() == "small");
  CHECK(patchy::smart_object_source_uuid(*restored_layer) == old_uuid);
}

void ui_smart_object_nested_contents_edit_commits_up_the_chain() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto base_tab_count = tabs->count();  // a fresh window may hold an Untitled tab too
  const auto parent_tab_index = tabs->currentIndex();

  // Embed the fixture PSD itself as the contents: the smart object now contains a
  // document that carries its own smart object (nested by construction).
  const auto fixture_path = QString::fromStdWString(
      patchy::test::committed_psd_fixture_path("photoshop-place-embedded-png.psd").wstring());
  patchy::ui::MainWindowTestAccess::replace_smart_object_contents_with_path(window, fixture_path);
  QApplication::processEvents();
  auto& parent_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* replaced = parent_document.find_layer(layer_id);
  CHECK(replaced != nullptr);
  const auto* nested_source =
      parent_document.metadata().smart_objects.find(patchy::smart_object_source_uuid(*replaced));
  CHECK(nested_source != nullptr);
  CHECK(nested_source->filetype == "8BPS");

  // Open the child (the embedded PSD), then the grandchild (its embedded png).
  parent_document.set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == base_tab_count + 1);
  const auto child_tab_index = tabs->currentIndex();
  auto& child_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(child_document.width() == 96 && child_document.height() == 96);
  const patchy::Layer* child_smart = nullptr;
  for (const auto& candidate : std::as_const(child_document).layers()) {
    if (patchy::layer_is_smart_object(candidate)) {
      child_smart = &candidate;
    }
  }
  CHECK(child_smart != nullptr);
  const auto child_smart_id = child_smart->id();
  child_document.set_active_layer(child_smart_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == base_tab_count + 2);
  auto& grandchild_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(grandchild_document.width() == 32 && grandchild_document.height() == 24);

  // Commit the grandchild (fill magenta): the CHILD re-renders and marks modified.
  auto& grandchild_layer = grandchild_document.layers().front();
  grandchild_layer.set_pixels(solid_pixels(32, 24, patchy::PixelFormat::rgba8(), QColor(220, 20, 200, 255)));
  grandchild_layer.set_bounds(patchy::Rect{0, 0, 32, 24});
  patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  tabs->setCurrentIndex(child_tab_index);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  {
    auto& refreshed_child = patchy::ui::MainWindowTestAccess::document(window);
    const auto* refreshed_smart = refreshed_child.find_layer(child_smart_id);
    CHECK(refreshed_smart != nullptr);
    const auto& pixels = refreshed_smart->pixels();
    const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
    CHECK(px != nullptr);
    CHECK(px[0] > 150 && px[1] < 90 && px[2] > 150);  // magenta
  }

  // Commit the child: the ROOT document re-renders through the nested chain.
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  auto& root_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* root_layer = root_document.find_layer(layer_id);
  CHECK(root_layer != nullptr);
  bool found_magenta = false;
  const auto& root_pixels = root_layer->pixels();
  for (std::int32_t y = 0; y < root_pixels.height() && !found_magenta; ++y) {
    for (std::int32_t x = 0; x < root_pixels.width() && !found_magenta; ++x) {
      const auto* px = root_pixels.pixel(x, y);
      if (px != nullptr && px[3] > 200 && px[0] > 150 && px[1] < 90 && px[2] > 150) {
        found_magenta = true;
      }
    }
  }
  CHECK(found_magenta);
  // E4 acceptance artifact: PSD-in-PSD nesting Photoshop must open and resave clean.
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      root_document, std::filesystem::path("test-artifacts/ui_smart_object_nested.psd"));
}

void ui_smart_object_convert_composites_identically_and_undoes() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::Document built(64, 48, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("base", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  patchy::Layer red(built.allocate_layer_id(), "red",
                    solid_pixels(16, 12, patchy::PixelFormat::rgba8(), QColor(220, 30, 30, 255)));
  red.set_bounds(patchy::Rect{8, 6, 16, 12});
  built.add_layer(std::move(red));
  patchy::Layer blue(built.allocate_layer_id(), "blue",
                     solid_pixels(10, 8, patchy::PixelFormat::rgba8(), QColor(30, 60, 220, 255)));
  blue.set_bounds(patchy::Rect{20, 10, 10, 8});
  built.add_layer(std::move(blue));
  window.add_document_session(std::move(built), QStringLiteral("Convert"));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(document, true);

  // Select the two content layers (rows are top-to-bottom: blue, red, base).
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 3);
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer_list->item(0));
  layer_list->item(0)->setSelected(true);
  layer_list->item(1)->setSelected(true);
  QApplication::processEvents();
  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();

  CHECK(document.layers().size() == 2U);
  const auto& smart = document.layers().back();
  CHECK(patchy::layer_is_smart_object(smart));
  CHECK(patchy::smart_object_lock_reason(smart).empty());
  CHECK(smart.name() == "blue");  // the topmost selected layer keeps its slot and name
  const auto placement = patchy::smart_object_placement_from_layer(smart);
  CHECK(placement.has_value());
  CHECK(placement->transform[0] == 8.0 && placement->transform[1] == 6.0);
  CHECK(placement->transform[4] == 30.0 && placement->transform[5] == 18.0);
  CHECK(placement->width == 22.0 && placement->height == 12.0);
  const auto* source = document.metadata().smart_objects.find(placement->uuid);
  CHECK(source != nullptr && source->filetype == "8BPB" && source->file_bytes != nullptr);
  const auto child = patchy::psd::DocumentIo::read({source->file_bytes->data(), source->file_bytes->size()});
  CHECK(child.width() == 22 && child.height() == 12);
  CHECK(child.layers().size() == 2U);
  const bool has_authored_sold =
      std::any_of(smart.unknown_psd_blocks().begin(), smart.unknown_psd_blocks().end(),
                  [](const patchy::UnknownPsdBlock& block) { return block.key == "SoLd"; });
  CHECK(has_authored_sold);
  const auto after = patchy::ui::qimage_from_document(document, true);
  CHECK(before == after);  // the preview composites pixel-identically

  // E4 acceptance artifact: a Patchy-AUTHORED smart object Photoshop must accept.
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts/ui_smart_object_converted.psd"));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 3U);
}

// Masked layers away from the canvas origin: a linked mask and an unlinked one both
// land in the child document shifted exactly once, so the converted layer composites
// identically. The linked mask used to shift twice (by hand, then again inside
// translate_moved_layer_metadata), which moved it off its layer.
void ui_smart_object_convert_keeps_masks_in_place() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::Document built(96, 64, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("base", solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  const auto add_masked = [&built](const char* name, QColor color, patchy::Rect bounds, patchy::Rect mask_bounds,
                                   bool linked) {
    patchy::Layer layer(built.allocate_layer_id(), name,
                        solid_pixels(bounds.width, bounds.height, patchy::PixelFormat::rgba8(), color));
    layer.set_bounds(bounds);
    patchy::LayerMask mask;
    mask.bounds = mask_bounds;
    mask.pixels = patchy::PixelBuffer(mask_bounds.width, mask_bounds.height, patchy::PixelFormat::gray8());
    mask.pixels.clear(255);
    mask.default_color = 0;
    layer.set_mask(std::move(mask));
    patchy::set_layer_mask_linked(layer, linked);
    built.add_layer(std::move(layer));
  };
  // The red layer shows its left half, the blue one its top half.
  add_masked("linked", QColor(220, 30, 30, 255), patchy::Rect{30, 20, 40, 30}, patchy::Rect{30, 20, 20, 30}, true);
  add_masked("unlinked", QColor(30, 60, 220, 255), patchy::Rect{60, 8, 20, 20}, patchy::Rect{60, 8, 20, 10}, false);
  window.add_document_session(std::move(built), QStringLiteral("ConvertMasked"));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto before = patchy::ui::qimage_from_document(document, true);
  CHECK(before.pixelColor(35, 30).red() > 200 && before.pixelColor(35, 30).green() < 60);  // red, inside its mask
  CHECK(before.pixelColor(60, 30) == QColor(255, 255, 255, 255));                           // red, masked out

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 3);
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer_list->item(0));
  layer_list->item(0)->setSelected(true);
  layer_list->item(1)->setSelected(true);
  QApplication::processEvents();
  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();

  CHECK(document.layers().size() == 2U);
  const auto& smart = document.layers().back();
  CHECK(patchy::layer_is_smart_object(smart));
  const auto placement = patchy::smart_object_placement_from_layer(smart);
  CHECK(placement.has_value());
  if (!placement.has_value()) {
    return;
  }
  const auto origin_x = static_cast<int>(placement->transform[0]);
  const auto origin_y = static_cast<int>(placement->transform[1]);
  CHECK(origin_x > 0 && origin_y > 0);  // the child origin is off the canvas origin, so a second shift would show
  const auto* source = document.metadata().smart_objects.find(placement->uuid);
  CHECK(source != nullptr && source->file_bytes != nullptr);
  if (source == nullptr || source->file_bytes == nullptr) {
    return;
  }
  const auto child = patchy::psd::DocumentIo::read({source->file_bytes->data(), source->file_bytes->size()});
  CHECK(child.layers().size() == 2U);
  for (const auto& layer : child.layers()) {
    const bool linked = layer.name() == "linked";
    const auto expected_layer = linked ? patchy::Rect{30, 20, 40, 30} : patchy::Rect{60, 8, 20, 20};
    const auto expected_mask = linked ? patchy::Rect{30, 20, 20, 30} : patchy::Rect{60, 8, 20, 10};
    CHECK(layer.bounds().x == expected_layer.x - origin_x && layer.bounds().y == expected_layer.y - origin_y);
    CHECK(layer.mask().has_value());
    if (layer.mask().has_value()) {
      CHECK(layer.mask()->bounds.x == expected_mask.x - origin_x);
      CHECK(layer.mask()->bounds.y == expected_mask.y - origin_y);
    }
    CHECK(patchy::layer_mask_linked(layer) == linked);
  }
  CHECK(patchy::ui::qimage_from_document(document, true) == before);
}

// Builds base / red / blue / cover, then converts red + blue into a Smart
// Object named "blue" that sits between base and cover.
patchy::LayerId build_convert_to_layers_smart_object(patchy::ui::MainWindow& window) {
  patchy::Document built(64, 48, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("base", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  patchy::Layer red(built.allocate_layer_id(), "red",
                    solid_pixels(16, 12, patchy::PixelFormat::rgba8(), QColor(220, 30, 30, 255)));
  red.set_bounds(patchy::Rect{8, 6, 16, 12});
  built.add_layer(std::move(red));
  patchy::Layer blue(built.allocate_layer_id(), "blue",
                     solid_pixels(10, 8, patchy::PixelFormat::rgba8(), QColor(30, 60, 220, 255)));
  blue.set_bounds(patchy::Rect{20, 10, 10, 8});
  blue.set_blend_mode(patchy::BlendMode::Multiply);
  built.add_layer(std::move(blue));
  patchy::Layer cover(built.allocate_layer_id(), "cover",
                      solid_pixels(4, 4, patchy::PixelFormat::rgba8(), QColor(20, 180, 60, 255)));
  cover.set_bounds(patchy::Rect{56, 40, 4, 4});
  built.add_layer(std::move(cover));
  window.add_document_session(std::move(built), QStringLiteral("ConvertToLayers"));

  // Rows are top-to-bottom: cover, blue, red, base.
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 4);
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer_list->item(1));
  layer_list->item(1)->setSelected(true);
  layer_list->item(2)->setSelected(true);
  QApplication::processEvents();
  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();
  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.layers().size() == 3U);
  CHECK(patchy::layer_is_smart_object(document.layers()[1]));
  return document.layers()[1].id();
}

// The shared Smart Objects actions (Layer menu and layer context menu): Convert takes any
// layer, the contents commands only a smart object. The Properties panel names a smart
// object as one, not as the pixel layer it is stored as (local-006).
struct SmartObjectActionStates {
  bool convert = false;
  bool edit = false;
  bool replace = false;
  bool update = false;
  bool export_contents = false;
  bool via_copy = false;
  bool to_layers = false;
  bool to_normal = false;
};

SmartObjectActionStates read_smart_object_action_states(patchy::ui::MainWindow& window) {
  SmartObjectActionStates states;
  states.convert = require_action(window, "layerConvertSmartObjectAction")->isEnabled();
  states.edit = require_action(window, "layerSmartObjectEditAction")->isEnabled();
  states.replace = require_action(window, "layerSmartObjectReplaceAction")->isEnabled();
  states.update = require_action(window, "layerSmartObjectUpdateAction")->isEnabled();
  states.export_contents = require_action(window, "layerSmartObjectExportAction")->isEnabled();
  states.via_copy = require_action(window, "layerSmartObjectViaCopyAction")->isEnabled();
  states.to_layers = require_action(window, "layerSmartObjectToLayersAction")->isEnabled();
  states.to_normal = require_action(window, "layerSmartObjectToNormalAction")->isEnabled();
  return states;
}

SmartObjectActionStates layer_menu_smart_object_states(patchy::ui::MainWindow& window) {
  auto* menu = window.findChild<QMenu*>(QStringLiteral("layerSmartObjectsMenu"));
  CHECK(menu != nullptr);
  emit menu->aboutToShow();
  return read_smart_object_action_states(window);
}

// Opens the layer context menu on the first row and reads the Smart Objects submenu.
SmartObjectActionStates context_menu_smart_object_states(patchy::ui::MainWindow& window) {
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() > 0);
  bool saw_menu = false;
  SmartObjectActionStates states;
  int poll_attempts = 0;
  QTimer poller;
  QObject::connect(&poller, &QTimer::timeout, [&] {
    if (++poll_attempts > 500) {
      poller.stop();
      return;
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* menu = qobject_cast<QMenu*>(widget);
      if (menu == nullptr || menu->objectName() != QStringLiteral("layerContextMenu") || !menu->isVisible()) {
        continue;
      }
      auto* smart_menu = menu->findChild<QMenu*>(QStringLiteral("layerContextSmartObjectsMenu"));
      CHECK(smart_menu != nullptr);
      CHECK(smart_menu->actions().contains(require_action(window, "layerSmartObjectEditAction")));
      saw_menu = true;
      states = read_smart_object_action_states(window);
      menu->close();
      poller.stop();
      return;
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
  for (int i = 0; i < 200 && !saw_menu && poll_attempts <= 500; ++i) {
    QApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  poller.stop();
  CHECK(saw_menu);
  return states;
}

void check_pixel_layer_smart_object_states(const SmartObjectActionStates& states) {
  CHECK(states.convert);
  CHECK(!states.edit && !states.replace && !states.update && !states.export_contents);
  CHECK(!states.via_copy && !states.to_layers && !states.to_normal);
}

void check_embedded_smart_object_states(const SmartObjectActionStates& states) {
  CHECK(states.convert);  // a smart object nests inside a new one, as in Photoshop
  CHECK(states.edit && states.replace && states.export_contents && states.via_copy);
  CHECK(states.to_layers && states.to_normal);
  CHECK(!states.update);  // linked smart objects only
}

QString active_layer_properties_text(patchy::ui::MainWindow& window) {
  auto* label = window.findChild<QLabel*>(QStringLiteral("activeLayerInfoLabel"));
  CHECK(label != nullptr);
  return label->text();
}

// Desk shots for local-006: the Properties panel and the Layer > Smart Objects menu.
void save_smart_object_menu_shots(patchy::ui::MainWindow& window, const QString& suffix) {
  ensure_artifact_dir();
  auto* label = window.findChild<QLabel*>(QStringLiteral("activeLayerInfoLabel"));
  CHECK(label != nullptr && label->parentWidget() != nullptr);
  label->parentWidget()->grab().save(QStringLiteral("test-artifacts/local006_properties_%1.png").arg(suffix));
  auto* menu = window.findChild<QMenu*>(QStringLiteral("layerSmartObjectsMenu"));
  CHECK(menu != nullptr);
  menu->popup(window.mapToGlobal(QPoint(40, 40)));
  QApplication::processEvents();
  menu->grab().save(QStringLiteral("test-artifacts/local006_layer_menu_%1.png").arg(suffix));
  menu->hide();
  QApplication::processEvents();
}

// A white base with a small green "Rectangle 1" above it, the top row selected.
void open_rectangle_over_base(patchy::ui::MainWindow& window) {
  patchy::Document built(64, 48, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("base", solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  patchy::Layer rect(built.allocate_layer_id(), "Rectangle 1",
                     solid_pixels(16, 12, patchy::PixelFormat::rgba8(), QColor(170, 250, 20, 255)));
  rect.set_bounds(patchy::Rect{8, 6, 16, 12});
  built.add_layer(std::move(rect));
  window.add_document_session(std::move(built), QStringLiteral("Rectangle"));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 2);
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer_list->item(0));
  layer_list->item(0)->setSelected(true);
  QApplication::processEvents();
}

void ui_smart_object_menu_states_follow_active_layer_kind() {
  patchy::ui::MainWindow window;
  show_window(window);
  open_rectangle_over_base(window);

  // Without any menu shown yet, the menu bar's items already match the pixel layer.
  check_pixel_layer_smart_object_states(read_smart_object_action_states(window));
  check_pixel_layer_smart_object_states(layer_menu_smart_object_states(window));
  check_pixel_layer_smart_object_states(context_menu_smart_object_states(window));
  CHECK(active_layer_properties_text(window).contains(QStringLiteral("Pixel Layer")));

  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(patchy::layer_is_smart_object(document.layers().back()));
  check_embedded_smart_object_states(read_smart_object_action_states(window));
  check_embedded_smart_object_states(layer_menu_smart_object_states(window));
  check_embedded_smart_object_states(context_menu_smart_object_states(window));
  const auto properties = active_layer_properties_text(window);
  CHECK(properties.contains(QStringLiteral("Smart Object")));
  CHECK(!properties.contains(QStringLiteral("Pixel Layer")));
  save_smart_object_menu_shots(window, QStringLiteral("smart_object"));

  // Back on the plain layer, the menu bar drops what the smart object enabled.
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer_list->item(1));
  layer_list->item(1)->setSelected(true);
  QApplication::processEvents();
  check_pixel_layer_smart_object_states(read_smart_object_action_states(window));
  check_pixel_layer_smart_object_states(layer_menu_smart_object_states(window));
  save_smart_object_menu_shots(window, QStringLiteral("pixel_layer"));
}

// Convert to Smart Object on a smart object nests it, as in Photoshop: the new contents
// hold the original smart object and its source, the composite does not change, the
// nesting survives a PSD round trip, and Undo restores the original.
void ui_smart_object_convert_nests_existing_smart_object() {
  patchy::ui::MainWindow window;
  show_window(window);
  open_rectangle_over_base(window);
  auto* convert = require_action(window, "layerConvertSmartObjectAction");
  convert->trigger();
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.layers().size() == 2U);
  const auto inner_uuid = patchy::smart_object_source_uuid(document.layers().back());
  CHECK(!inner_uuid.empty());
  const auto before = patchy::ui::qimage_from_document(document, true);

  CHECK(convert->isEnabled());
  convert->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 2U);
  const auto& outer = document.layers().back();
  CHECK(patchy::layer_is_smart_object(outer));
  CHECK(outer.name() == "Rectangle 1");
  const auto outer_uuid = patchy::smart_object_source_uuid(outer);
  CHECK(!outer_uuid.empty() && outer_uuid != inner_uuid);
  const auto* outer_source = document.metadata().smart_objects.find(outer_uuid);
  CHECK(outer_source != nullptr && outer_source->file_bytes != nullptr);
  const auto check_nested_child = [&inner_uuid](const patchy::SmartObjectSource& source) {
    const auto child = patchy::psd::DocumentIo::read({source.file_bytes->data(), source.file_bytes->size()});
    CHECK(child.width() == 16 && child.height() == 12);
    CHECK(child.layers().size() == 1U);
    CHECK(patchy::layer_is_smart_object(child.layers().front()));
    CHECK(patchy::smart_object_source_uuid(child.layers().front()) == inner_uuid);
    const auto* inner_source = child.metadata().smart_objects.find(inner_uuid);
    CHECK(inner_source != nullptr && inner_source->file_bytes != nullptr);
  };
  check_nested_child(*outer_source);
  CHECK(patchy::ui::qimage_from_document(document, true) == before);

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(document);
  const auto reread = patchy::psd::DocumentIo::read({bytes.data(), bytes.size()});
  CHECK(reread.layers().size() == 2U);
  CHECK(patchy::smart_object_source_uuid(reread.layers().back()) == outer_uuid);
  const auto* reread_source = reread.metadata().smart_objects.find(outer_uuid);
  CHECK(reread_source != nullptr && reread_source->file_bytes != nullptr);
  check_nested_child(*reread_source);
  // E4 acceptance artifact: a converted smart object nested inside another.
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts/ui_smart_object_nested_convert.psd"));

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 2U);
  CHECK(patchy::smart_object_source_uuid(document.layers().back()) == inner_uuid);
  CHECK(patchy::ui::qimage_from_document(document, true) == before);
}

// Layer > Smart Objects > Convert to Layers (GitHub issue 35): the contents'
// layers come back as a folder in the Smart Object's slot, at their exact
// positions and with their own names and blend modes, compositing identically,
// in one undo step.
void ui_smart_object_convert_to_layers_restores_layers_in_place() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto smart_id = build_convert_to_layers_smart_object(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.active_layer_id() == smart_id);
  const auto before = patchy::ui::qimage_from_document(document, true);
  const auto source_uuid = patchy::smart_object_source_uuid(*document.find_layer(smart_id));
  CHECK(document.metadata().smart_objects.find(source_uuid) != nullptr);

  auto* action = require_action(window, "layerSmartObjectToLayersAction");
  CHECK(action->text() == QStringLiteral("Convert to Layers"));
  action->trigger();
  QApplication::processEvents();

  CHECK(document.layers().size() == 3U);
  CHECK(document.layers()[0].name() == "base");
  CHECK(document.layers()[2].name() == "cover");
  const auto& folder = document.layers()[1];
  CHECK(folder.kind() == patchy::LayerKind::Group);
  CHECK(folder.name() == "blue");
  CHECK(folder.blend_mode() == patchy::BlendMode::Normal);  // isolated, like the Smart Object
  CHECK(document.active_layer_id() == folder.id());
  CHECK(folder.children().size() == 2U);
  const auto& red = folder.children()[0];
  const auto& blue = folder.children()[1];
  CHECK(red.name() == "red");
  CHECK(blue.name() == "blue");  // no "copy" suffix although the Smart Object had the name
  const auto same_rect = [](patchy::Rect a, patchy::Rect b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
  };
  CHECK(same_rect(red.bounds(), patchy::Rect{8, 6, 16, 12}));
  CHECK(same_rect(blue.bounds(), patchy::Rect{20, 10, 10, 8}));
  CHECK(blue.blend_mode() == patchy::BlendMode::Multiply);
  CHECK(!patchy::layer_is_smart_object(red) && !patchy::layer_is_smart_object(blue));
  const auto after = patchy::ui::qimage_from_document(document, true);
  CHECK(before == after);
  // The orphaned source stays in the store, like Rasterize leaves it.
  CHECK(document.metadata().smart_objects.find(source_uuid) != nullptr);

  // The layered result must open in Photoshop like any other Patchy PSD, so the
  // writer leaves the unreferenced element (and its emptied lnk2) out.
  ensure_artifact_dir();
  const std::filesystem::path artifact("test-artifacts/ui_smart_object_converted_to_layers.psd");
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, artifact);
  {
    std::ifstream stream(artifact, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    CHECK(patchy::psd::DocumentIo::read({bytes.data(), bytes.size()}).metadata().smart_objects.empty());
  }

  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 3U);
  CHECK(patchy::layer_is_smart_object(document.layers()[1]));
  CHECK(document.metadata().smart_objects.find(source_uuid) != nullptr);

  // Not a Smart Object: refused without touching the document.
  auto& base = document.layers()[0];
  document.set_active_layer(base.id());
  action->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 3U);
  CHECK(patchy::layer_is_smart_object(document.layers()[1]));
}

// Rasterize and Delete keep the now-unreferenced source in the store (Photoshop
// keeps orphans too, and Undo brings the layer back), but the PSD writer leaves
// a Patchy-authored element nothing references out of the file: Photoshop 2026
// refuses to open such a file ("program error"; docs/smart-objects.md).
void ui_smart_object_orphaned_source_is_not_written() {
  ensure_artifact_dir();
  for (const auto* action_name : {"layerSmartObjectToNormalAction", "layerDeleteAction"}) {
    patchy::ui::MainWindow window;
    show_window(window);
    const auto smart_id = build_convert_to_layers_smart_object(window);
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    const auto source_uuid = patchy::smart_object_source_uuid(*document.find_layer(smart_id));
    require_action(window, action_name)->trigger();
    QApplication::processEvents();
    const auto* remaining = document.find_layer(smart_id);
    CHECK(remaining == nullptr || !patchy::layer_is_smart_object(*remaining));
    CHECK(document.metadata().smart_objects.find(source_uuid) != nullptr);

    const auto artifact = std::filesystem::path("test-artifacts") /
                          (std::string("ui_smart_object_orphan_") +
                           (std::string_view(action_name) == "layerDeleteAction" ? "deleted" : "rasterized") + ".psd");
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, artifact);
    std::ifstream stream(artifact, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    CHECK(!bytes.empty());
    const auto reread = patchy::psd::DocumentIo::read({bytes.data(), bytes.size()});
    CHECK(reread.metadata().smart_objects.find(source_uuid) == nullptr);
    CHECK(reread.metadata().smart_objects.empty());  // no empty lnk2 block either
    CHECK(document.metadata().smart_objects.find(source_uuid) != nullptr);  // writing never mutates

    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
    const auto* restored = document.find_layer(smart_id);
    CHECK(restored != nullptr && patchy::layer_is_smart_object(*restored));
  }
}

// A scaled placement maps the unpacked layers through the same transform the
// preview renders through.
void ui_smart_object_convert_to_layers_follows_scaled_placement() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto smart_id = build_convert_to_layers_smart_object(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  {
    auto* smart = document.find_layer(smart_id);
    CHECK(smart != nullptr);
    auto placement = patchy::smart_object_placement_from_layer(*smart);
    CHECK(placement.has_value());
    // The 22 x 12 contents at twice their size, still anchored at (8, 6).
    placement->transform = {8.0, 6.0, 52.0, 6.0, 52.0, 30.0, 8.0, 30.0};
    patchy::store_smart_object_placement(*smart, *placement);
    patchy::mark_layer_smart_object_block_dirty(*smart);
    CHECK(patchy::ui::refresh_smart_object_layer_preview(
        document, *smart, patchy::ui::CanvasWidget::TransformInterpolation::Bicubic, false));
  }
  const auto before = patchy::ui::qimage_from_document(document, true);

  require_action(window, "layerSmartObjectToLayersAction")->trigger();
  QApplication::processEvents();

  const auto& folder = document.layers()[1];
  CHECK(folder.kind() == patchy::LayerKind::Group);
  CHECK(folder.children().size() == 2U);
  const auto rect_near = [](patchy::Rect actual, patchy::Rect expected) {
    return std::abs(actual.x - expected.x) <= 1 && std::abs(actual.y - expected.y) <= 1 &&
           std::abs(actual.width - expected.width) <= 2 && std::abs(actual.height - expected.height) <= 2;
  };
  // Child (0, 0, 16, 12) and (12, 4, 10, 8) through scale 2 about the origin, then (8, 6).
  CHECK(rect_near(folder.children()[0].bounds(), patchy::Rect{8, 6, 32, 24}));
  CHECK(rect_near(folder.children()[1].bounds(), patchy::Rect{32, 14, 20, 16}));
  const auto after = patchy::ui::qimage_from_document(document, true);
  CHECK(color_close(after.pixelColor(16, 12), before.pixelColor(16, 12), 6));   // red only
  CHECK(color_close(after.pixelColor(36, 22), before.pixelColor(36, 22), 6));   // blue multiplied over red
  CHECK(color_close(after.pixelColor(48, 28), before.pixelColor(48, 28), 6));   // blue only
  CHECK(color_close(after.pixelColor(4, 40), QColor(255, 255, 255), 2));        // untouched base
}

void ui_smart_object_edit_commit_keeps_canvas_transparency() {
  // The July 2026 "transparent parts turn black" repro: convert a shape on a
  // transparent canvas to a smart object, edit the contents, save. The commit decodes
  // the freshly serialized child PSB preferring its stored composite; the pre-fix
  // writer matted that composite onto black (3 channels, no alpha), so every
  // transparent pixel baked into the parent preview as opaque black.
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::Document built(64, 48, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("Background",
                        solid_pixels(64, 48, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  patchy::PixelBuffer shape_pixels(64, 48, patchy::PixelFormat::rgba8());
  shape_pixels.clear(0);
  for (std::int32_t y = 6; y < 18; ++y) {
    for (std::int32_t x = 8; x < 24; ++x) {
      auto* px = shape_pixels.pixel(x, y);
      px[0] = 220;
      px[1] = 30;
      px[2] = 30;
      px[3] = 255;
    }
  }
  patchy::Layer shape(built.allocate_layer_id(), "Paint Layer", std::move(shape_pixels));
  shape.set_bounds(patchy::Rect{0, 0, 64, 48});
  built.add_layer(std::move(shape));
  window.add_document_session(std::move(built), QStringLiteral("Transparent SO"));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto parent_tab_index = tabs->currentIndex();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr && layer_list->count() == 2);
  layer_list->clearSelection();
  layer_list->setCurrentItem(layer_list->item(0));  // the shape row (topmost)
  layer_list->item(0)->setSelected(true);
  QApplication::processEvents();
  require_action(window, "layerConvertSmartObjectAction")->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 2U);
  const auto layer_id = document.layers().back().id();
  CHECK(patchy::layer_is_smart_object(std::as_const(document).layers().back()));

  const auto alpha_at_document_point = [&](const patchy::Layer& layer, std::int32_t doc_x,
                                           std::int32_t doc_y) -> int {
    const auto bounds = layer.bounds();
    const auto* px = layer.pixels().pixel(doc_x - bounds.x, doc_y - bounds.y);
    CHECK(px != nullptr);
    return px[3];
  };
  CHECK(alpha_at_document_point(*std::as_const(document).find_layer(layer_id), 2, 2) == 0);

  // Edit the contents (recolor the shape, keeping its transparent surround) and
  // commit with Save; any content edit triggers the decode-and-re-render.
  document.set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  auto& child_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(!child_document.layers().empty());
  auto& child_layer = child_document.layers().front();
  patchy::PixelBuffer recolored(child_document.width(), child_document.height(), patchy::PixelFormat::rgba8());
  recolored.clear(0);
  for (std::int32_t y = 6; y < 18 && y < recolored.height(); ++y) {
    for (std::int32_t x = 8; x < 24 && x < recolored.width(); ++x) {
      auto* px = recolored.pixel(x, y);
      px[0] = 20;
      px[1] = 200;
      px[2] = 40;
      px[3] = 255;
    }
  }
  child_layer.set_pixels(std::move(recolored));
  child_layer.set_bounds(patchy::Rect{0, 0, child_document.width(), child_document.height()});
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();

  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  auto& parent_after = patchy::ui::MainWindowTestAccess::document(window);
  const auto* committed = std::as_const(parent_after).find_layer(layer_id);
  CHECK(committed != nullptr);
  // THE regression: the transparent surround must stay transparent (it baked to
  // opaque black before the fix)...
  CHECK(alpha_at_document_point(*committed, 2, 2) == 0);
  CHECK(alpha_at_document_point(*committed, 60, 44) == 0);
  // ...while the recolored shape re-rendered opaque.
  const auto bounds = committed->bounds();
  const auto* shape_px = committed->pixels().pixel(12 - bounds.x, 10 - bounds.y);
  CHECK(shape_px != nullptr);
  CHECK(shape_px[3] == 255);
  CHECK(shape_px[0] < 60 && shape_px[1] > 150 && shape_px[2] < 80);
  // The white Background still shows through the surround in the composite.
  const auto composite = patchy::ui::qimage_from_document(parent_after, true);
  CHECK(composite.pixelColor(2, 2).red() > 240 && composite.pixelColor(2, 2).green() > 240);

  // E4-style acceptance artifact: Photoshop must open and resave this cleanly (the
  // child PSB now carries a 4-channel "Transparency" composite).
  ensure_artifact_dir();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      parent_after, std::filesystem::path("test-artifacts/ui_smart_object_transparent_commit.psd"));
}

std::vector<std::uint8_t> read_smart_object_fixture_bytes(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(std::filesystem::file_size(path)));
  stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return bytes;
}

void ui_smart_object_aseprite_animation_renders_first_frame() {
  const auto path = patchy::test::committed_format_fixture_path("aseprite", "aseprite-indexed-frames.aseprite");
  auto bytes = read_smart_object_fixture_bytes(path);
  // The fixture has a transparent corner next to an opaque red pixel in every
  // frame. Move the second cel one pixel left so it would show through frame 1.
  patchy::LittleEndianReader reader(bytes);
  constexpr std::size_t first_frame = 128;
  reader.seek(first_frame);
  const auto second_frame = first_frame + reader.read_u32();
  reader.seek(second_frame + 16 + 4);  // frame header, then chunk size
  CHECK(reader.read_u16() == 0x2005);  // cel chunk
  CHECK(reader.read_u16() == 0);       // first layer
  const auto cel_x = reader.position();
  CHECK(reader.read_u16() == 0);
  bytes[cel_x] = 0xff;
  bytes[cel_x + 1] = 0xff;

  patchy::SmartObjectSource source;
  source.kind = patchy::SmartObjectSourceKind::Embedded;
  source.filename = "frames.aseprite";
  source.file_bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
  const auto image = patchy::ui::decode_smart_object_source_image(source);
  CHECK(image.has_value());
  CHECK(image->size() == QSize(16, 12));
  CHECK(image->pixelColor(0, 0).alpha() == 0);
  CHECK(image->pixelColor(1, 0) == QColor(200, 30, 40));
}

void ui_smart_object_legacy_black_composite_decodes_transparent() {
  // Contents saved by the pre-fix writer (the committed fixture: 3-channel merged
  // composite matted onto black, layered data with real alpha) must decode through
  // the layered-render fallback instead of trusting the opaque composite.
  const auto path = patchy::test::committed_psd_fixture_path("patchy-legacy-black-composite.psb");
  CHECK(std::filesystem::exists(path));
  auto bytes = read_smart_object_fixture_bytes(path);
  CHECK(!bytes.empty());

  patchy::SmartObjectSource source;
  source.kind = patchy::SmartObjectSourceKind::Embedded;
  source.filename = "patchy-legacy-black-composite.psb";
  source.filetype = "8BPB";
  source.file_bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));

  const auto image = patchy::ui::decode_smart_object_source_image(source);
  CHECK(image.has_value());
  CHECK(image->width() == 8 && image->height() == 6);
  CHECK(image->pixelColor(0, 0).alpha() == 0);    // transparent canvas corner, was opaque black
  CHECK(image->pixelColor(3, 2).alpha() == 255);  // the opaque block
  CHECK(image->pixelColor(3, 2).red() > 200);
  CHECK(std::abs(image->pixelColor(5, 3).alpha() - 128) <= 1);  // semi pixel keeps its coverage
}

void ui_smart_object_psbtest_repro_decodes_transparent_if_available() {
  // Seth's actual July 2026 repro file: a Convert-to-Smart-Object child saved by the
  // pre-fix writer whose composite turned the parent's transparent parts black.
  const auto path = patchy::test::local_psd_fixture_path("PSBtest/Paint Layer.psb");
  patchy::test::skip_unless_exists(path);
  auto bytes = read_smart_object_fixture_bytes(path);
  CHECK(!bytes.empty());

  patchy::SmartObjectSource source;
  source.kind = patchy::SmartObjectSourceKind::Embedded;
  source.filename = "Paint Layer.psb";
  source.filetype = "8BPB";
  source.file_bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));

  const auto image = patchy::ui::decode_smart_object_source_image(source);
  CHECK(image.has_value());
  bool any_transparent = false;
  bool any_opaque = false;
  for (int y = 0; y < image->height(); ++y) {
    for (int x = 0; x < image->width(); ++x) {
      const auto alpha = image->pixelColor(x, y).alpha();
      any_transparent = any_transparent || alpha == 0;
      any_opaque = any_opaque || alpha == 255;
    }
  }
  CHECK(any_transparent);  // the painted shape's surround, black before the fix
  CHECK(any_opaque);       // the shape itself
}

void ui_smart_object_place_embedded_centers_and_fits() {
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::Document built(100, 80, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("base", solid_pixels(100, 80, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  built.print_settings().horizontal_ppi = 72.0;
  built.print_settings().vertical_ppi = 72.0;
  window.add_document_session(std::move(built), QStringLiteral("Place"));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  ensure_artifact_dir();
  const auto small_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-place-small.png")))
          .absoluteFilePath();
  QImage small_image(20, 10, QImage::Format_RGBA8888);
  small_image.fill(QColor(20, 200, 40, 255));
  small_image.setDotsPerMeterX(2835);  // ~72 dpi, so physical size == pixel size
  small_image.setDotsPerMeterY(2835);
  CHECK(small_image.save(small_path));
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, small_path);
  QApplication::processEvents();
  CHECK(document.layers().size() == 2U);
  const auto placement = patchy::smart_object_placement_from_layer(document.layers().back());
  CHECK(placement.has_value());
  // Smaller than the canvas: placed at its physical size, centered (the png carries
  // its own density, so allow sub-pixel slack around the nominal 20x10).
  const auto center_x = (placement->transform[0] + placement->transform[4]) / 2.0;
  const auto center_y = (placement->transform[1] + placement->transform[5]) / 2.0;
  CHECK(std::abs(center_x - 50.0) < 0.01 && std::abs(center_y - 40.0) < 0.01);
  CHECK(std::abs(placement->transform[4] - placement->transform[0] - 20.0) < 1.0);
  CHECK(placement->width == 20.0 && placement->height == 10.0);
  CHECK(document.metadata().smart_objects.find(placement->uuid) != nullptr);

  const auto large_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-place-large.png")))
          .absoluteFilePath();
  QImage large_image(200, 160, QImage::Format_RGBA8888);
  large_image.fill(QColor(220, 30, 30, 255));
  large_image.setDotsPerMeterX(2835);
  large_image.setDotsPerMeterY(2835);
  CHECK(large_image.save(large_path));
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, large_path);
  QApplication::processEvents();
  CHECK(document.layers().size() == 3U);
  const auto fitted = patchy::smart_object_placement_from_layer(document.layers().back());
  CHECK(fitted.has_value());
  // Larger than the canvas: scaled down to fit, centered (200x160 into 100x80 = 0.5).
  CHECK(std::abs(fitted->transform[0] - 0.0) < 0.5 && std::abs(fitted->transform[1] - 0.0) < 0.5);
  CHECK(std::abs(fitted->transform[4] - 100.0) < 0.5 && std::abs(fitted->transform[5] - 80.0) < 0.5);
  CHECK(fitted->width == 200.0 && fitted->height == 160.0);
  // E4 acceptance artifact: Patchy-AUTHORED placed smart objects PS must accept.
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts/ui_smart_object_placed.psd"));
}

void ui_smart_object_via_copy_diverges_and_transform_rerenders() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto parent_tab_index = tabs->currentIndex();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto original_uuid = patchy::smart_object_source_uuid(*document.find_layer(layer_id));

  // New Smart Object via Copy: the element clones under a FRESH uuid (E8), so the
  // copy stops tracking the original's contents.
  require_action(window, "layerSmartObjectViaCopyAction")->trigger();
  QApplication::processEvents();
  const patchy::Layer* copy_layer = nullptr;
  for (const auto& candidate : std::as_const(document).layers()) {
    if (patchy::layer_is_smart_object(candidate) && candidate.id() != layer_id) {
      copy_layer = &candidate;
    }
  }
  CHECK(copy_layer != nullptr);
  const auto copy_id = copy_layer->id();
  const auto copy_uuid = patchy::smart_object_source_uuid(*copy_layer);
  CHECK(!copy_uuid.empty() && copy_uuid != original_uuid);
  const auto* original_source = document.metadata().smart_objects.find(original_uuid);
  const auto* copy_source = document.metadata().smart_objects.find(copy_uuid);
  CHECK(original_source != nullptr && copy_source != nullptr);
  CHECK(copy_source->file_bytes != nullptr && *copy_source->file_bytes == *original_source->file_bytes);

  // Editing the ORIGINAL's contents leaves the via-copy layer untouched.
  document.set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  auto& child_document = patchy::ui::MainWindowTestAccess::document(window);
  auto& child_layer = child_document.layers().front();
  // Magenta: a color the fixture's own artwork cannot plausibly contain.
  child_layer.set_pixels(solid_pixels(32, 24, patchy::PixelFormat::rgba8(), QColor(220, 20, 200, 255)));
  child_layer.set_bounds(patchy::Rect{0, 0, 32, 24});
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  auto& parent_after = patchy::ui::MainWindowTestAccess::document(window);
  const auto& original_pixels = parent_after.find_layer(layer_id)->pixels();
  const auto* original_px = original_pixels.pixel(original_pixels.width() / 2, original_pixels.height() / 2);
  CHECK(original_px != nullptr);
  CHECK(original_px[0] > 150 && original_px[1] < 90 && original_px[2] > 150);  // re-rendered magenta
  const auto& copy_pixels = parent_after.find_layer(copy_id)->pixels();
  const auto* copy_px = copy_pixels.pixel(copy_pixels.width() / 2, copy_pixels.height() / 2);
  CHECK(copy_px != nullptr);
  CHECK(!(copy_px[0] > 150 && copy_px[1] < 90 && copy_px[2] > 150));  // the copy did NOT change

  // Free transform re-renders through the quad: double the copy's size about its
  // reference and check the placement + pixels followed crisply. Select through the
  // LIST so the canvas selection follows (document set_active_layer alone doesn't).
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* copy_item = require_layer_item(*layer_list, QStringLiteral("small copy"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(copy_item);
  copy_item->setSelected(true);
  QApplication::processEvents();
  CHECK(parent_after.active_layer_id() == copy_id);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  const auto before_placement = patchy::smart_object_placement_from_layer(*parent_after.find_layer(copy_id));
  CHECK(before_placement.has_value());
  CHECK(canvas->begin_free_transform());
  const auto controls = canvas->transform_controls_state();
  CHECK(controls.has_value());
  CHECK(canvas->set_transform_controls_state(controls->reference_position, 200.0, 200.0, 0.0));
  QApplication::processEvents();
  canvas->finish_free_transform();
  QApplication::processEvents();
  const auto* transformed = parent_after.find_layer(copy_id);
  CHECK(transformed != nullptr);
  const auto after_placement = patchy::smart_object_placement_from_layer(*transformed);
  CHECK(after_placement.has_value());
  const auto before_width = before_placement->transform[2] - before_placement->transform[0];
  const auto after_width = after_placement->transform[2] - after_placement->transform[0];
  CHECK(std::abs(after_width - before_width * 2.0) < 0.6);
  CHECK(patchy::layer_smart_object_block_dirty(*transformed));
  const auto raster_status =
      std::as_const(*transformed).metadata().find(patchy::kLayerMetadataSmartObjectRasterStatus);
  CHECK(raster_status != std::as_const(*transformed).metadata().end() &&
        raster_status->second == patchy::kSmartObjectRasterStatusPatchy);
  // The re-rendered pixels track the doubled quad.
  CHECK(std::abs(static_cast<double>(transformed->bounds().width) - after_width) < 2.0);
}

void ui_smart_object_image_size_scales_placement_and_rerenders() {
  // Photoshop resizes a document containing smart objects without asking for a
  // rasterize first, so Patchy does too: the placement quad rides the resize and the
  // preview comes back from the full-resolution source instead of staying the
  // bilinear-scaled pixels the resize left behind.
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  const auto before =
      patchy::smart_object_placement_from_layer(*std::as_const(document).find_layer(layer_id));
  CHECK(before.has_value());
  const auto old_width = document.width();
  const auto old_height = document.height();

  accept_image_size_dialog(old_width * 2, old_height * 2);
  require_action(window, "imageSizeAction")->trigger();
  QApplication::processEvents();
  CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral("Rasterize")));
  CHECK(document.width() == old_width * 2 && document.height() == old_height * 2);

  const auto* resized = std::as_const(document).find_layer(layer_id);
  CHECK(resized != nullptr);
  const auto after = patchy::smart_object_placement_from_layer(*resized);
  CHECK(after.has_value());
  for (std::size_t i = 0; i < 8U; ++i) {
    CHECK(std::abs(after->transform[i] - before->transform[i] * 2.0) < 1e-9);
  }
  // The CONTENT is untouched: only where it lands moved, so the source stays the same
  // pixel size and density and the layer stays non-destructive.
  CHECK(after->width == before->width && after->height == before->height);
  CHECK(after->resolution == before->resolution);
  CHECK(after->uuid == before->uuid);
  CHECK(patchy::layer_smart_object_block_dirty(*resized));
  const auto& metadata = std::as_const(*resized).metadata();
  const auto raster_status = metadata.find(patchy::kLayerMetadataSmartObjectRasterStatus);
  CHECK(raster_status != metadata.end() &&
        raster_status->second == patchy::kSmartObjectRasterStatusPatchy);

  // Byte-compare against a direct render of the embedded source through the scaled
  // quad: that is what "re-rendered, not resampled" means.
  const auto* source = std::as_const(document).metadata().smart_objects.find(after->uuid);
  CHECK(source != nullptr);
  const auto source_image = patchy::ui::decode_smart_object_source_image(*source);
  CHECK(source_image.has_value());
  const auto expected = patchy::ui::render_smart_object_pixels(*source_image, *after,
                                                               canvas->transform_interpolation());
  CHECK(expected.has_value());
  const auto bounds = resized->bounds();
  CHECK(bounds.x == expected->bounds.x && bounds.y == expected->bounds.y);
  CHECK(bounds.width == expected->bounds.width && bounds.height == expected->bounds.height);
  const auto& pixels = std::as_const(*resized).pixels();
  bool pixels_match = pixels.format().channels == 4 && pixels.width() == expected->image.width() &&
                      pixels.height() == expected->image.height();
  for (std::int32_t y = 0; pixels_match && y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      const auto* actual = pixels.pixel(x, y);
      const auto sample = expected->image.pixelColor(x, y);
      if (actual[0] != sample.red() || actual[1] != sample.green() || actual[2] != sample.blue() ||
          actual[3] != sample.alpha()) {
        pixels_match = false;
        break;
      }
    }
  }
  CHECK(pixels_match);

  // Canvas Size is the same gate: the quad translates by the anchor offset.
  const auto quad_before_canvas = after->transform;
  accept_canvas_size_dialog(document.width() + 40, document.height() + 20);
  require_action(window, "imageCanvasSizeAction")->trigger();
  QApplication::processEvents();
  CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral("Rasterize")));
  const auto shifted =
      patchy::smart_object_placement_from_layer(*std::as_const(document).find_layer(layer_id));
  CHECK(shifted.has_value());
  for (std::size_t i = 0; i < 8U; i += 2U) {
    CHECK(std::abs(shifted->transform[i] - (quad_before_canvas[i] + 20.0)) < 1e-9);
    CHECK(std::abs(shifted->transform[i + 1U] - (quad_before_canvas[i + 1U] + 10.0)) < 1e-9);
  }

  // The regenerated SoLd has to carry the new quad, or a resave puts the placed
  // content back where it was before the resize.
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(std::as_const(document));
  const auto reread = patchy::psd::DocumentIo::read(bytes);
  const patchy::Layer* reread_layer = nullptr;
  for (const auto& candidate : std::as_const(reread).layers()) {
    if (patchy::layer_is_smart_object(candidate)) {
      reread_layer = &candidate;
    }
  }
  CHECK(reread_layer != nullptr);
  const auto saved = patchy::smart_object_placement_from_layer(*reread_layer);
  CHECK(saved.has_value());
  for (std::size_t i = 0; i < 8U; ++i) {
    CHECK(std::abs(saved->transform[i] - shifted->transform[i]) < 1e-6);
  }
}

void ui_smart_object_external_edit_from_disk_saves_and_refreshes_parent() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto parent_tab_index = tabs->currentIndex();
  auto& parent_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto uuid = patchy::smart_object_source_uuid(*parent_document.find_layer(layer_id));

  // Synthesize a LINKED smart object: write the embedded png to disk, then convert
  // the source to an ExternalFile reference pointing at it.
  ensure_artifact_dir();
  const auto linked_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-linked.png")))
          .absoluteFilePath();
  {
    auto* source = parent_document.metadata().smart_objects.find(uuid);
    CHECK(source != nullptr && source->file_bytes != nullptr);
    QFile out(linked_path);
    CHECK(out.open(QIODevice::WriteOnly));
    out.write(reinterpret_cast<const char*>(source->file_bytes->data()),
              static_cast<qint64>(source->file_bytes->size()));
    out.close();
    source->kind = patchy::SmartObjectSourceKind::ExternalFile;
    source->file_bytes = nullptr;
    source->original_element_bytes = nullptr;
    source->external_original_path = QDir::toNativeSeparators(linked_path).toStdString();
    source->filename = "so-linked.png";
    auto* layer = parent_document.find_layer(layer_id);
    CHECK(layer != nullptr);
    layer->metadata()[patchy::kLayerMetadataSmartObjectLock] = "external";
  }
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  // Edit Contents opens the real file from disk as a linked child tab.
  parent_document.set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  auto& child_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(child_document.width() == 32 && child_document.height() == 24);

  // Edit and save: the png on disk changes AND the parent preview re-renders.
  auto& child_layer = child_document.layers().front();
  child_layer.set_pixels(solid_pixels(child_document.width(), child_document.height(),
                                      patchy::PixelFormat::rgba8(), QColor(220, 20, 200, 255)));
  child_layer.set_bounds(patchy::Rect{0, 0, child_document.width(), child_document.height()});
  patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();

  const QImage saved_on_disk(linked_path);
  CHECK(!saved_on_disk.isNull());
  const auto disk_color = saved_on_disk.pixelColor(saved_on_disk.width() / 2, saved_on_disk.height() / 2);
  CHECK(disk_color.red() > 150 && disk_color.green() < 90 && disk_color.blue() > 150);

  const auto renamed_path = patchy::ui::to_qstring(std::filesystem::absolute(
      std::filesystem::path("test-artifacts") /
      (patchy::test::unicode_path_piece(patchy::test::kUnicodePathStems[0]) += ".psd")));
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.unattended = true;
  options.args = {QStringLiteral("target=") + renamed_path};
  CHECK(host.run_source(QStringLiteral("if (!app.activeDocument.saveAs(patchy.args.target)) throw Error('save failed');"),
                        std::move(options)));
  CHECK(process_events_until([&] { return !host.run_active(); }, 5000));
  CHECK(!host.last_run_had_error());
  CHECK(QFileInfo::exists(renamed_path));

  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  auto& parent_after = patchy::ui::MainWindowTestAccess::document(window);
  const auto* refreshed = parent_after.find_layer(layer_id);
  CHECK(refreshed != nullptr);
  const auto& pixels = refreshed->pixels();
  const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
  CHECK(px != nullptr);
  CHECK(px[0] > 150 && px[1] < 90 && px[2] > 150);  // magenta re-render
  CHECK(patchy::smart_object_lock_reason(*refreshed) == "external");  // still linked
  const auto* source_after = parent_after.metadata().smart_objects.find(uuid);
  CHECK(source_after != nullptr);
  CHECK(source_after->kind == patchy::SmartObjectSourceKind::ExternalFile);
  CHECK(source_after->dirty);
  CHECK(source_after->filename == QFileInfo(renamed_path).fileName().toStdString());
  CHECK(source_after->filetype == "8BPS");
  CHECK(QDir::fromNativeSeparators(QString::fromStdString(source_after->external_original_path)) ==
        QDir::fromNativeSeparators(renamed_path));
  CHECK(source_after->external_file_size > 0U);
  CHECK(source_after->external_mod_year >= 2026);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 2);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
}

void ui_smart_object_update_content_rereads_linked_file() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  ensure_artifact_dir();
  const auto linked_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-update.png")))
          .absoluteFilePath();
  convert_fixture_source_to_external(window, layer_id, linked_path);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  // Someone else edits the linked file on disk...
  QImage replacement(32, 24, QImage::Format_RGBA8888);
  replacement.fill(QColor(220, 20, 200, 255));
  CHECK(replacement.save(linked_path));

  // ...and Update Smart Object Content pulls it in.
  document.set_active_layer(layer_id);
  QApplication::processEvents();
  require_action(window, "layerSmartObjectUpdateAction")->trigger();
  QApplication::processEvents();

  const auto* refreshed = document.find_layer(layer_id);
  CHECK(refreshed != nullptr);
  const auto& pixels = refreshed->pixels();
  const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
  CHECK(px != nullptr);
  CHECK(px[0] > 150 && px[1] < 90 && px[2] > 150);  // magenta from disk
  const auto uuid = patchy::smart_object_source_uuid(*refreshed);
  const auto* source = document.metadata().smart_objects.find(uuid);
  CHECK(source != nullptr && source->dirty);
  CHECK(source->external_file_size == static_cast<std::uint64_t>(QFileInfo(linked_path).size()));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);
}

void ui_smart_object_stale_linked_file_noticed_on_open() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  ensure_artifact_dir();
  const auto linked_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-stale.png")))
          .absoluteFilePath();
  convert_fixture_source_to_external(window, layer_id, linked_path);

  // Save the parent with the freshly stamped link data (exercises the liFE writer),
  // then change the linked file so the stored size no longer matches.
  const auto parent_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-stale-parent.psd")))
          .absoluteFilePath();
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      patchy::ui::MainWindowTestAccess::document(window), patchy::ui::to_filesystem_path(parent_path));
  QImage bigger(64, 48, QImage::Format_RGBA8888);
  bigger.fill(QColor(20, 200, 40, 255));
  CHECK(bigger.save(linked_path));

  patchy::ui::MainWindowTestAccess::open_document_path(window, parent_path);
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("changed on disk")));
}

void ui_smart_object_relink_and_embed_linked_work() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto layer_id = open_smart_object_fixture(window);
  ensure_artifact_dir();
  const auto original_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-relink-a.png")))
          .absoluteFilePath();
  convert_fixture_source_to_external(window, layer_id, original_path);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  // PS's stem-rename rule applies when the layer name tracks the source name.
  document.find_layer(layer_id)->set_name("so-relink-a");
  const auto uuid = patchy::smart_object_source_uuid(*document.find_layer(layer_id));
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  // Relink to a different-size file: paths rewrite, the quad rescales (E5 rule), the
  // element uuid stays, and the layer re-renders from the new target.
  const auto relink_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("so-relink-b.png")))
          .absoluteFilePath();
  QImage replacement(10, 8, QImage::Format_RGBA8888);
  replacement.fill(QColor(30, 60, 220, 255));
  replacement.setDotsPerMeterX(2835);
  replacement.setDotsPerMeterY(2835);
  CHECK(replacement.save(relink_path));
  document.set_active_layer(layer_id);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::relink_smart_object_contents_with_path(window, relink_path);
  QApplication::processEvents();

  const auto* relinked = document.find_layer(layer_id);
  CHECK(relinked != nullptr);
  const auto relinked_uuid = patchy::smart_object_source_uuid(*relinked);
  CHECK(!relinked_uuid.empty() && relinked_uuid != uuid);  // PS assigns a fresh uuid (E14)
  CHECK(document.metadata().smart_objects.find(uuid) == nullptr);  // old element pruned
  CHECK(relinked->name().rfind("so-relink-b", 0) == 0);            // stem renamed
  CHECK(patchy::smart_object_lock_reason(*relinked) == "external");
  const auto placement = patchy::smart_object_placement_from_layer(*relinked);
  CHECK(placement.has_value());
  CHECK(placement->width == 10.0 && placement->height == 8.0);
  const auto* source = document.metadata().smart_objects.find(relinked_uuid);
  CHECK(source != nullptr && source->dirty);
  CHECK(source->filename == "so-relink-b.png");
  CHECK(source->external_rel_path.find("so-relink-b.png") != std::string::npos);
  CHECK(source->external_file_size == static_cast<std::uint64_t>(QFileInfo(relink_path).size()));
  const auto& pixels = relinked->pixels();
  const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
  CHECK(px != nullptr && px[2] > 150 && px[0] < 90);  // blue from the new target
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);
  // E4 acceptance artifact: a Patchy-authored linked (liFE) element PS must resolve.
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts/ui_smart_object_relinked.psd"));

  // Embed Linked pulls the bytes in under ANOTHER fresh uuid (E13): kind flips, the
  // lock clears, and Edit Contents then opens an embedded child tab.
  require_action(window, "layerSmartObjectEmbedAction")->trigger();
  QApplication::processEvents();
  const auto embedded_uuid = patchy::smart_object_source_uuid(*document.find_layer(layer_id));
  CHECK(!embedded_uuid.empty() && embedded_uuid != relinked_uuid);
  const auto* embedded_source = document.metadata().smart_objects.find(embedded_uuid);
  CHECK(embedded_source != nullptr);
  CHECK(embedded_source->kind == patchy::SmartObjectSourceKind::Embedded);
  CHECK(embedded_source->file_bytes != nullptr && !embedded_source->file_bytes->empty());
  const auto* unlocked = document.find_layer(layer_id);
  CHECK(unlocked != nullptr);
  CHECK(patchy::smart_object_lock_reason(*unlocked).empty());
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 2);

  // E4 acceptance artifact: the embed-linked output PS must open and resave clean.
  patchy::psd::DocumentIo::write_layered_rgb8_file(
      document, std::filesystem::path("test-artifacts/ui_smart_object_embedded.psd"));

  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto tab_count_before = tabs->count();
  document.set_active_layer(layer_id);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(tabs->count() == tab_count_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
}

// --- Place Linked and the smart-object script API -------------------------------

// A fresh folder for one linked-placement test (the links point at files inside it).
QString linked_test_dir(const QString& leaf) {
  ensure_artifact_dir();
  const auto dir =
      QFileInfo(QStringLiteral("test-artifacts/so-linked")).absoluteFilePath() + QLatin1Char('/') + leaf;
  remove_test_scratch_dir(dir);
  CHECK(QDir().mkpath(dir));
  return dir;
}

void write_linked_test_file(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  CHECK(file.write(bytes) == bytes.size());
}

// A 64 x 32 SVG: a filled circle on a transparent canvas. `padding` changes the byte
// size, which is how a rewrite within the same second still reads as changed.
QByteArray linked_test_svg(const char* fill, const char* padding = "") {
  return QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"64\" height=\"32\" viewBox=\"0 0 64 32\">"
                        "<circle cx=\"32\" cy=\"16\" r=\"12\" fill=\"%1\"/></svg>%2\n")
      .arg(QLatin1String(fill), QLatin1String(padding))
      .toUtf8();
}

QString write_linked_test_png(const QString& path, QColor color, int width = 40, int height = 20) {
  QImage image(width, height, QImage::Format_RGBA8888);
  image.fill(color);
  image.setDotsPerMeterX(2835);  // ~72 dpi, so physical size == pixel size
  image.setDotsPerMeterY(2835);
  CHECK(image.save(path));
  return path;
}

void add_linked_test_document(patchy::ui::MainWindow& window, int width, int height) {
  patchy::Document built(width, height, patchy::PixelFormat::rgba8());
  built.add_pixel_layer("base", solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  built.print_settings().horizontal_ppi = 72.0;
  built.print_settings().vertical_ppi = 72.0;
  window.add_document_session(std::move(built), QStringLiteral("Linked"));
}

// A path as a JavaScript string literal (JSON quoting keeps every character).
QString js_string(const QString& text) {
  return QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact)).chopped(1).mid(1);
}

bool run_smart_object_script(patchy::ui::MainWindow& window, const QString& source) {
  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("smart-object-test");
  options.unattended = true;
  (void)host.run_source(source, std::move(options));
  CHECK(process_events_until([&] { return !host.run_active(); }, 30000));
  QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
  return !host.last_run_had_error();
}

bool smart_object_backlog_contains(patchy::ui::MainWindow& window, const QString& needle) {
  for (const auto& line : window.script_engine_host().message_backlog()) {
    if (line.contains(needle)) {
      return true;
    }
  }
  return false;
}

std::vector<const patchy::SmartObjectSource*> linked_sources(const patchy::Document& document) {
  std::vector<const patchy::SmartObjectSource*> sources;
  for (const auto& block : document.metadata().smart_objects.blocks) {
    for (const auto& source : block.sources) {
      if (source.kind == patchy::SmartObjectSourceKind::ExternalFile) {
        sources.push_back(&source);
      }
    }
  }
  return sources;
}

std::vector<const patchy::Layer*> linked_layers(const patchy::Document& document) {
  std::vector<const patchy::Layer*> layers;
  for (const auto& layer : document.layers()) {
    if (patchy::layer_is_smart_object(layer) && patchy::smart_object_lock_reason(layer) == "external") {
      layers.push_back(&layer);
    }
  }
  return layers;
}

bool layer_has_block(const patchy::Layer& layer, std::string_view key) {
  const auto& blocks = layer.unknown_psd_blocks();
  return std::any_of(blocks.begin(), blocks.end(),
                     [key](const patchy::UnknownPsdBlock& block) { return block.key == key; });
}

// The opaque pixel in the middle of a layer's buffer, as a QColor.
QColor layer_center_color(const patchy::Layer& layer) {
  const auto& pixels = layer.pixels();
  const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
  CHECK(px != nullptr);
  return QColor(px[0], px[1], px[2], pixels.format().channels >= 4 ? px[3] : 255);
}

// File > Place Linked: the layer references the file instead of holding a copy, the
// link is stamped the way Photoshop stamps it, a second placement of the same file
// shares the element, and the relative path is computed when the document is saved.
void ui_smart_object_place_linked_links_the_file() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* action = require_action(window, "filePlaceLinkedAction");
  CHECK(action->menuRole() == QAction::NoRole);
  CHECK(window.hotkey_registry().find_command(QStringLiteral("file.place_linked")) != nullptr);

  add_linked_test_document(window, 200, 160);
  QApplication::processEvents();
  CHECK(action->isEnabled());
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto dir = linked_test_dir(QStringLiteral("place"));
  const auto art_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == 2U);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("linked smart object")));
  {
    const auto& placed = std::as_const(document).layers().back();
    CHECK(placed.name() == "art");
    CHECK(patchy::layer_is_smart_object(placed));
    CHECK(patchy::smart_object_lock_reason(placed) == "external");
    CHECK(layer_has_block(placed, "SoLE"));
    CHECK(!layer_has_block(placed, "SoLd"));
    CHECK(std::as_const(document).active_layer_id() == placed.id());
    const auto placement = patchy::smart_object_placement_from_layer(placed);
    CHECK(placement.has_value());
    CHECK(placement->width == 40.0 && placement->height == 20.0);
    CHECK(placement->placed_type == 2);
    // Physical size, centered on the 200 x 160 canvas.
    CHECK(std::abs((placement->transform[0] + placement->transform[4]) / 2.0 - 100.0) < 0.01);
    CHECK(std::abs((placement->transform[1] + placement->transform[5]) / 2.0 - 80.0) < 0.01);
    CHECK(std::abs(placement->transform[4] - placement->transform[0] - 40.0) < 1.0);
    const auto color = layer_center_color(placed);
    CHECK(color.green() > 150 && color.red() < 90);

    const auto sources = linked_sources(document);
    CHECK(sources.size() == 1U);
    const auto& source = *sources.front();
    CHECK(source.uuid == placement->uuid);
    CHECK(source.file_bytes == nullptr);  // a reference, never a copy
    CHECK(source.filename == "art.png");
    CHECK(source.filetype == "png ");
    CHECK(source.dirty);
    // The document has no folder yet: the bare name stands in until the first save.
    CHECK(source.external_rel_path == "art.png");
    CHECK(QString::fromStdString(source.external_original_path) == QDir::toNativeSeparators(art_path));
    CHECK(QString::fromStdString(source.external_full_path) ==
          QStringLiteral("file://") + (art_path.startsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) +
              art_path);
    // Photoshop's stamp: UTC, whole seconds, plus the byte size.
    const auto modified = QFileInfo(art_path).lastModified().toUTC();
    CHECK(source.external_mod_year == modified.date().year());
    CHECK(source.external_mod_day == modified.date().day());
    CHECK(source.external_mod_hour == modified.time().hour());
    CHECK(source.external_mod_minute == modified.time().minute());
    CHECK(source.external_mod_seconds == static_cast<double>(modified.time().second()));
    CHECK(source.external_file_size == static_cast<std::uint64_t>(QFileInfo(art_path).size()));
    CHECK(!patchy::ui::smart_object_link_changed_on_disk(source, QFileInfo(art_path)));
  }

  // The same file again: a second layer on the SAME element, its own placed instance.
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  {
    const auto layers = linked_layers(document);
    CHECK(layers.size() == 2U);
    CHECK(linked_sources(document).size() == 1U);
    CHECK(patchy::smart_object_source_uuid(*layers[0]) == patchy::smart_object_source_uuid(*layers[1]));
    CHECK(patchy::smart_object_placed_uuid(*layers[0]) != patchy::smart_object_placed_uuid(*layers[1]));
  }
  // Undo takes the second layer away again, redo-free check of the single step.
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(linked_layers(document).size() == 1U);
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  CHECK(linked_layers(document).size() == 2U);

  // Saving one folder down computes the relative path against the document's folder.
  const auto psd_dir = dir + QStringLiteral("/psd");
  CHECK(QDir().mkpath(psd_dir));
  const auto psd_path = psd_dir + QStringLiteral("/board.psd");
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  CHECK(linked_sources(document).front()->external_rel_path == "../art.png");

  // Reopened from disk: two linked layers on one element, resolved and unchanged.
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  QApplication::processEvents();
  const auto& reopened = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::active_session_path(window)) == QFileInfo(psd_path));
  const auto reopened_layers = linked_layers(reopened);
  CHECK(reopened_layers.size() == 2U);
  const auto reopened_sources = linked_sources(reopened);
  CHECK(reopened_sources.size() == 1U);
  CHECK(reopened_sources.front()->external_rel_path == "../art.png");
  CHECK(reopened_sources.front()->filename == "art.png");
  for (const auto* layer : reopened_layers) {
    CHECK(layer_has_block(*layer, "SoLE"));
    CHECK(patchy::smart_object_source_uuid(*layer) == reopened_sources.front()->uuid);
  }
  const auto resolved = patchy::ui::resolve_smart_object_external_path(*reopened_sources.front(), psd_dir);
  CHECK(resolved.has_value() && QFileInfo(*resolved) == QFileInfo(art_path));
  const auto message = window.statusBar()->currentMessage();
  CHECK(!message.contains(QStringLiteral("changed on disk")));
  CHECK(!message.contains(QStringLiteral("not found")));
}

void ui_linked_layer_transfers_keep_the_source_file() {
  using Access = patchy::ui::MainWindowTestAccess;
  patchy::ui::MainWindow window;
  show_window_empty(window);
  const auto dir = linked_test_dir(QStringLiteral("transfer"));
  const auto a = dir + QStringLiteral("/A");
  const auto b = dir + QStringLiteral("/B");
  CHECK(QDir().mkpath(a) && QDir().mkpath(b));
  const auto art = write_linked_test_png(a + QStringLiteral("/logo.png"), Qt::red);
  write_linked_test_png(b + QStringLiteral("/logo.png"), Qt::blue);
  const auto source_path = a + QStringLiteral("/poster.psd");
  const auto target_path = b + QStringLiteral("/poster.psd");
  add_linked_test_document(window, 80, 60);
  Access::place_linked_file_with_path(window, art);
  CHECK(Access::save_document_to_path(window, source_path));
  const auto layer_id = *Access::document(window).active_layer_id();
  auto* source_canvas = require_canvas(window);
  const auto source_session = Access::session_id_for_canvas(window, source_canvas);

  // These project copies share even the original element UUID. The destination
  // layer must keep its own blue file while the transferred layer uses A's file.
  CHECK(QFile::copy(source_path, target_path));
  Access::open_document_path(window, target_path);
  CHECK(QFileInfo(Access::active_session_path(window)) == QFileInfo(target_path));
  auto* target_canvas = require_canvas(window);
  const auto target_session = Access::session_id_for_canvas(window, target_canvas);
  const auto& target = Access::document(window);
  const auto existing = linked_layers(target).front()->id();
  Access::select_layers(window, {existing}, existing);
  require_action(window, "layerSmartObjectUpdateAction")->trigger();
  CHECK(layer_center_color(*target.find_layer(existing)) == QColor(Qt::blue));
  write_linked_test_png(art, Qt::green);

  enum class Transfer { Duplicate, Paste, Drag };
  for (const auto route : {Transfer::Duplicate, Transfer::Paste, Transfer::Drag}) {
    Access::activate_canvas(window, source_canvas);
    Access::select_layers(window, {layer_id}, layer_id);
    if (route == Transfer::Duplicate) {
      CHECK(Access::duplicate_layers_to_session(window, source_session, {layer_id}, target_session));
    } else if (route == Transfer::Paste) {
      require_action(window, "editCopyAction")->trigger();
      Access::activate_canvas(window, target_canvas);
      require_action(window, "editPasteAction")->trigger();
    } else {
      auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
      CHECK(tabs != nullptr);
      auto* bar = tabs->tabBar();
      bool accepted = false;
      send_layer_drop_to_widget(*bar, bar->tabRect(tabs->indexOf(target_canvas)).center(),
                                {layer_id}, source_session, Qt::NoModifier, &accepted);
      CHECK(accepted);
    }
    CHECK(require_canvas(window) == target_canvas);
    CHECK(linked_layers(target).size() == 2);
    const auto copied = *target.active_layer_id();
    CHECK(copied != existing);
    require_action(window, "layerSmartObjectUpdateAction")->trigger();
    CHECK(layer_center_color(*target.find_layer(copied)) == QColor(Qt::green));
    CHECK(layer_center_color(*target.find_layer(existing)) == QColor(Qt::blue));
    if (route != Transfer::Drag) {
      Access::undo(window);  // Update
      Access::undo(window);  // transfer
      CHECK(linked_layers(target).size() == 1);
    }
  }
  CHECK(Access::save_document_to_path(window, target_path));
  const auto reopened = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(target_path));
  const auto& store = reopened.metadata().smart_objects;
  const auto copies = linked_layers(reopened);
  CHECK(copies.size() == 2);
  const auto* source = store.find(patchy::smart_object_source_uuid(*copies.back()));
  CHECK(source != nullptr && source->external_rel_path == "../A/logo.png");
  CHECK(patchy::ui::resolve_smart_object_external_path(*source, b) == art);
  for (const auto& block : store.blocks) {
    for (const auto& element : block.sources) {
      CHECK(element.kind != patchy::SmartObjectSourceKind::ExternalFile || block.key == "lnkE");
    }
  }
  // A copy of the project tree resolves through its new A directory.
  const auto moved = dir + QStringLiteral("/moved");
  CHECK(QDir().mkpath(moved + QStringLiteral("/A")) && QDir().mkpath(moved + QStringLiteral("/B")));
  const auto moved_art = write_linked_test_png(moved + QStringLiteral("/A/logo.png"), Qt::yellow);
  CHECK(patchy::ui::resolve_smart_object_external_path(*source, moved + QStringLiteral("/B")) == moved_art);

  // An unsaved destination resolves by absolute path until its first Save As.
  Access::activate_canvas(window, source_canvas);
  Access::select_layers(window, {layer_id}, layer_id);
  require_action(window, "editCopyAction")->trigger();
  add_linked_test_document(window, 80, 60);
  require_action(window, "editPasteAction")->trigger();
  const auto& untitled = Access::document(window);
  const auto* unsaved_link = linked_sources(untitled).front();
  CHECK(patchy::ui::resolve_smart_object_external_path(*unsaved_link, {}) == art);
  CHECK(Access::save_document_to_path(window, b + QStringLiteral("/untitled.psd")));
  CHECK(linked_sources(untitled).front()->external_rel_path == "../A/logo.png");

  // Same-folder forks can also share a UUID while their link descriptors name
  // different assets. They require no path rebase, but still need separate IDs.
  const auto fork_path = a + QStringLiteral("/fork.psd");
  CHECK(QFile::copy(source_path, fork_path));
  Access::open_document_path(window, fork_path);
  const auto fork_session = Access::session_id_for_canvas(window, require_canvas(window));
  auto& fork = Access::document(window);
  const auto uuid = linked_sources(fork).front()->uuid;
  const auto other_art = write_linked_test_png(a + QStringLiteral("/alternative.png"), Qt::cyan);
  auto* fork_link = fork.metadata().smart_objects.find(uuid);
  patchy::ui::set_smart_object_link_target(*fork_link, QFileInfo(other_art), a);
  CHECK(Access::save_document_to_path(window, fork_path));
  CHECK(Access::duplicate_layers_to_session(window, source_session, {layer_id}, fork_session));
  const auto fork_layers = linked_layers(fork);
  CHECK(fork_layers.size() == 2);
  const auto& fork_store = std::as_const(fork).metadata().smart_objects;
  const auto* added = fork_store.find(patchy::smart_object_source_uuid(*std::as_const(fork).find_layer(*fork.active_layer_id())));
  CHECK(added != nullptr && added->uuid != uuid);
  CHECK(patchy::ui::resolve_smart_object_external_path(*added, a) == art);
  CHECK(patchy::ui::resolve_smart_object_external_path(*fork_store.find(uuid), a) == other_art);

  // If A's file disappears, Update must report it missing despite B's intact
  // namesake. Restore the fixture so this PSD can also be opened in Photoshop.
  const auto offline = a + QStringLiteral("/offline.png");
  CHECK(QFile::rename(art, offline));
  const auto restore_art = qScopeGuard([&] { QFile::rename(offline, art); });
  CHECK(!patchy::ui::resolve_smart_object_external_path(*source, b).has_value());
  CHECK(patchy::ui::resolve_smart_object_external_path(*source, moved + QStringLiteral("/B")) == moved_art);
}

// An SVG is vector contents: Photoshop's 'SVG ' filetype and Type 1 placement for
// both linked and embedded placements, and a render at the placement's own scale
// instead of a resampled natural-size raster.
// Editing a linked SVG smart object's file (Edit Contents on the linked
// layer): the child is a shape-only document, so Save writes the linked file
// straight back as vectors, with no flatten warning and no Save As redirect,
// and the parent layer re-renders from the rewritten file.
void ui_smart_object_linked_svg_child_saves_vectors_without_warning() {
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 300, 200);
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  const auto parent_tab_index = tabs->currentIndex();
  const auto dir = linked_test_dir(QStringLiteral("svg-child"));
  const auto svg_path = dir + QStringLiteral("/mark.svg");
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, svg_path);
  QApplication::processEvents();
  auto& parent_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(std::as_const(parent_document).layers().size() == 2U);
  const auto layer_id = std::as_const(parent_document).layers().back().id();
  parent_document.set_active_layer(layer_id);

  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::active_session_path(window)) == QFileInfo(svg_path));
  auto& child_document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(child_document.layers().size() == 1U);
  CHECK(patchy::svg::DocumentIo::baked_content(std::as_const(child_document)).empty());

  // Recolor the circle in the child, then plain Save.
  {
    auto& circle = child_document.layers().front();
    CHECK(patchy::layer_is_vector_shape(circle));
    auto content = *circle.vector_shape();
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{0, 0, 255};
    circle.set_vector_shape(std::move(content));
  }
  patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();
  bool flatten_prompt = false;
  bool save_as_dialog = false;
  QTimer::singleShot(0, [&flatten_prompt, &save_as_dialog] {
    if (auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("flattenLayersMessageBox")))) {
      flatten_prompt = true;
      box->button(QMessageBox::Cancel)->click();
    }
    if (auto* dialog = find_top_level_dialog(QStringLiteral("saveAsFileDialog"))) {
      save_as_dialog = true;
      dialog->reject();
    }
  });
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));
  QApplication::processEvents();
  CHECK(!flatten_prompt);
  CHECK(!save_as_dialog);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  {
    QFile file(svg_path);
    CHECK(file.open(QIODevice::ReadOnly));
    const auto text = QString::fromUtf8(file.readAll());
    CHECK(text.contains(QStringLiteral("#0000ff")));
    CHECK(!text.contains(QStringLiteral("<image")));
  }

  // The parent re-rendered its placement from the rewritten file.
  tabs->setCurrentIndex(parent_tab_index);
  QApplication::processEvents();
  auto& parent_after = patchy::ui::MainWindowTestAccess::document(window);
  const auto* refreshed = std::as_const(parent_after).find_layer(layer_id);
  CHECK(refreshed != nullptr);
  const auto& pixels = std::as_const(*refreshed).pixels();
  const auto* px = pixels.pixel(pixels.width() / 2, pixels.height() / 2);
  CHECK(px != nullptr);
  CHECK(px[0] < 60 && px[1] < 60 && px[2] > 200);
  CHECK(patchy::smart_object_lock_reason(*refreshed) == "external");
}

void ui_smart_object_placed_svg_is_vector_contents() {
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 300, 200);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto dir = linked_test_dir(QStringLiteral("svg"));
  const auto svg_path = dir + QStringLiteral("/mark.svg");
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));

  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, svg_path);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == 2U);
  {
    const auto& placed = std::as_const(document).layers().back();
    CHECK(patchy::smart_object_lock_reason(placed) == "external");
    const auto placement = patchy::smart_object_placement_from_layer(placed);
    CHECK(placement.has_value());
    CHECK(placement->placed_type == 1);
    CHECK(placement->width == 64.0 && placement->height == 32.0 && placement->resolution == 72.0);
    const std::array<double, 8> centered{118.0, 84.0, 182.0, 84.0, 182.0, 116.0, 118.0, 116.0};
    CHECK(placement->transform == centered);
    const auto sources = linked_sources(document);
    CHECK(sources.size() == 1U && sources.front()->filetype == "SVG ");
    // The authored block: Type 1, no compInfo, warp bounds = the unscaled placement
    // rectangle in document space (Photoshop's vector shape).
    std::vector<std::uint8_t> payload;
    for (const auto& block : placed.unknown_psd_blocks()) {
      if (block.key == "SoLE") {
        payload = block.payload;
      }
    }
    CHECK(!payload.empty());
    patchy::psd::BigEndianReader reader(payload);
    (void)patchy::psd::read_signature(reader);
    (void)reader.read_u32();
    (void)reader.read_u32();
    const auto descriptor = patchy::psd::read_descriptor(reader);
    CHECK(patchy::psd::descriptor_number(descriptor, "Type") == 1.0);
    CHECK(patchy::psd::descriptor_value(descriptor, "compInfo") == nullptr);
    const auto* warp = patchy::psd::descriptor_object(descriptor, "warp");
    CHECK(warp != nullptr);
    const auto* bounds = patchy::psd::descriptor_object(*warp, "bounds");
    CHECK(bounds != nullptr);
    CHECK(patchy::psd::descriptor_number(*bounds, "Left") == 118.0 &&
          patchy::psd::descriptor_number(*bounds, "Top ") == 84.0 &&
          patchy::psd::descriptor_number(*bounds, "Rght") == 182.0 &&
          patchy::psd::descriptor_number(*bounds, "Btom") == 116.0);
    CHECK(layer_center_color(placed).red() > 200);
  }

  // Embedded: the same vector shape, with the bytes inside the document.
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, svg_path);
  QApplication::processEvents();
  {
    const auto& embedded = std::as_const(document).layers().back();
    CHECK(patchy::smart_object_lock_reason(embedded).empty());
    CHECK(layer_has_block(embedded, "SoLd"));
    const auto placement = patchy::smart_object_placement_from_layer(embedded);
    CHECK(placement.has_value() && placement->placed_type == 1);
    const auto* source = std::as_const(document).metadata().smart_objects.find(placement->uuid);
    CHECK(source != nullptr);
    CHECK(source->kind == patchy::SmartObjectSourceKind::Embedded);
    CHECK(source->filetype == "SVG ");
    CHECK(source->file_bytes != nullptr && !source->file_bytes->empty());
  }

  // Four times the natural size on whole pixels: the layer is the vector render at
  // 256 x 128, not the 64 x 32 raster stretched.
  CHECK(run_smart_object_script(window, QStringLiteral("var l = app.activeDocument.addSmartObject(%1, "
                                                       "{linked: true, x: 10, y: 20, width: 256, name: 'big'});")
                                            .arg(js_string(svg_path))));
  const auto* big = [&]() -> const patchy::Layer* {
    for (const auto& layer : std::as_const(document).layers()) {
      if (layer.name() == "big") {
        return &layer;
      }
    }
    return nullptr;
  }();
  CHECK(big != nullptr);
  const auto big_placement = patchy::smart_object_placement_from_layer(*big);
  CHECK(big_placement.has_value());
  const std::array<double, 8> big_quad{10.0, 20.0, 266.0, 20.0, 266.0, 148.0, 10.0, 148.0};
  CHECK(big_placement->transform == big_quad);
  CHECK(big_placement->width == 64.0 && big_placement->height == 32.0);
  const auto probe = patchy::ui::load_smart_object_file_probe(svg_path);
  CHECK(probe.has_value());
  CHECK(patchy::ui::smart_object_contents_are_vector(*probe));
  const auto vector_image = patchy::ui::render_smart_object_vector_contents(*probe, *big_placement);
  CHECK(vector_image.has_value());
  CHECK(vector_image->width() == 256 && vector_image->height() == 128);
  const auto natural = patchy::ui::decode_smart_object_source_image(*probe);
  CHECK(natural.has_value() && natural->width() == 64 && natural->height() == 32);
  const auto stretched = natural->scaled(256, 128, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  const auto bounds = big->bounds();
  const auto& pixels = big->pixels();
  CHECK(pixels.format().channels == 4);
  std::int64_t vector_error = 0;
  std::int64_t stretched_error = 0;
  for (int y = 0; y < bounds.height; ++y) {
    for (int x = 0; x < bounds.width; ++x) {
      const auto* px = pixels.pixel(x, y);
      const int source_x = bounds.x + x - 10;
      const int source_y = bounds.y + y - 20;
      CHECK(source_x >= 0 && source_x < 256 && source_y >= 0 && source_y < 128);
      vector_error += std::abs(static_cast<int>(px[3]) - vector_image->pixelColor(source_x, source_y).alpha());
      stretched_error += std::abs(static_cast<int>(px[3]) - stretched.pixelColor(source_x, source_y).alpha());
    }
  }
  // Pixel-aligned placement: the vector render lands as it is; the stretched raster
  // has a soft edge all the way round the circle.
  CHECK(vector_error <= static_cast<std::int64_t>(bounds.width) * bounds.height / 50);
  CHECK(stretched_error > vector_error * 10 + 1000);

  // A PNG is raster contents: no vector pass.
  const auto png_path = write_linked_test_png(dir + QStringLiteral("/flat.png"), QColor(1, 2, 3, 255));
  const auto png_probe = patchy::ui::load_smart_object_file_probe(png_path);
  CHECK(png_probe.has_value());
  CHECK(!patchy::ui::smart_object_contents_are_vector(*png_probe));
  CHECK(!patchy::ui::render_smart_object_vector_contents(*png_probe, *big_placement).has_value());
}

// GitHub issue 617: File > Place Embedded and Place Linked share a remembered folder
// (settings key lastPlaceDirectory). Before the first pick they start in File > Open's
// folder; a pick in either dialog makes its folder the next one's start, and leaves
// File > Open's folder alone.
void ui_smart_object_place_dialogs_remember_folder() {
  SettingsValueRestorer place_restorer(QStringLiteral("lastPlaceDirectory"));
  SettingsValueRestorer open_restorer(QStringLiteral("lastOpenDirectory"));
  const auto dir = linked_test_dir(QStringLiteral("place-folder"));
  const auto open_dir = dir + QStringLiteral("/opened");
  const auto art_dir = dir + QStringLiteral("/art");
  CHECK(QDir().mkpath(open_dir));
  CHECK(QDir().mkpath(art_dir));
  const auto art_path = write_linked_test_png(art_dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  patchy::ui::app_settings().remove(QStringLiteral("lastPlaceDirectory"));
  patchy::ui::app_settings().setValue(QStringLiteral("lastOpenDirectory"), open_dir);

  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 200, 160);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layers_before = std::as_const(document).layers().size();

  // Answers the next Place dialog: records its start folder, then picks `pick` (or cancels).
  const auto answer_place_dialog = [](const QString& object_name, const QString& pick, QString& started_in) {
    QTimer::singleShot(0, guarded([object_name, pick, &started_in] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(object_name));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      started_in = QFileInfo(dialog->directory().absolutePath()).absoluteFilePath();
      if (pick.isEmpty()) {
        dialog->reject();
        return;
      }
      dialog->setDirectory(QFileInfo(pick).absolutePath());
      dialog->selectFile(pick);
      static_cast<QDialog*>(dialog)->accept();
    }));
  };

  QString started_in;
  answer_place_dialog(QStringLiteral("placeEmbeddedFileDialog"), art_path, started_in);
  require_action(window, "filePlaceEmbeddedAction")->trigger();
  QApplication::processEvents();
  CHECK(started_in == QFileInfo(open_dir).absoluteFilePath());
  CHECK(std::as_const(document).layers().size() == layers_before + 1);
  CHECK(QFileInfo(patchy::ui::last_place_directory()) == QFileInfo(art_dir));
  CHECK(QFileInfo(patchy::ui::last_open_directory()) == QFileInfo(open_dir));

  // Place Linked starts where Place Embedded picked; a cancel keeps the folder.
  started_in.clear();
  answer_place_dialog(QStringLiteral("placeLinkedFileDialog"), QString(), started_in);
  require_action(window, "filePlaceLinkedAction")->trigger();
  QApplication::processEvents();
  CHECK(started_in == QFileInfo(art_dir).absoluteFilePath());
  CHECK(QFileInfo(patchy::ui::last_place_directory()) == QFileInfo(art_dir));

  // A remembered folder that no longer exists falls back to File > Open's.
  patchy::ui::app_settings().setValue(QStringLiteral("lastPlaceDirectory"), dir + QStringLiteral("/gone"));
  CHECK(QFileInfo(patchy::ui::last_place_directory()) == QFileInfo(open_dir));
}

// GitHub issue 796: Place Embedded and Place Linked pick several files at once. Each
// file becomes its own smart object layer in the order picked, all of them one undo
// step; a file that cannot be placed is reported in one box while the others stay.
void ui_smart_object_place_commands_take_several_files() {
  SettingsValueRestorer place_restorer(QStringLiteral("lastPlaceDirectory"));
  const auto dir = linked_test_dir(QStringLiteral("place-several"));
  write_linked_test_png(dir + QStringLiteral("/one.png"), QColor(220, 30, 30, 255), 40, 20);
  write_linked_test_png(dir + QStringLiteral("/two.png"), QColor(20, 200, 40, 255), 30, 30);
  write_linked_test_png(dir + QStringLiteral("/three.png"), QColor(30, 40, 220, 255), 20, 40);
  {
    // A PNG cut off after its header: the signature reads as PNG, the pixels never decode.
    QFile source(dir + QStringLiteral("/one.png"));
    CHECK(source.open(QIODevice::ReadOnly));
    write_linked_test_file(dir + QStringLiteral("/broken.png"), source.read(40));
  }

  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 200, 160);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layers_before = std::as_const(document).layers().size();

  // Answers the next Place dialog with Qt's typed form for several files: "a" "b".
  const auto answer_place_dialog = [&dir](const QString& object_name, const QStringList& names, QStringList& picked) {
    QTimer::singleShot(0, guarded([object_name, names, &picked, dir] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(object_name));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      CHECK(dialog->fileMode() == QFileDialog::ExistingFiles);
      dialog->setDirectory(dir);
      auto* name_edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
      CHECK(name_edit != nullptr);
      if (name_edit == nullptr) {
        dialog->reject();
        return;
      }
      QStringList quoted;
      for (const auto& name : names) {
        quoted << QLatin1Char('"') + name + QLatin1Char('"');
      }
      name_edit->setText(quoted.join(QLatin1Char(' ')));
      QApplication::processEvents();
      picked = dialog->selectedFiles();
      static_cast<QDialog*>(dialog)->accept();
    }));
  };
  const auto layer_names = [&document, layers_before] {
    QStringList names;
    const auto& layers = std::as_const(document).layers();
    for (std::size_t index = layers_before; index < layers.size(); ++index) {
      names << QString::fromStdString(layers[index].name());
    }
    return names;
  };

  // Place Embedded: three good files and a broken one, in an order that is not alphabetical.
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  QStringList picked;
  bool saw_failure = false;
  QString status_with_box;
  when_dialog_visible(QStringLiteral("placeEmbeddedFailedMessageBox"), [&](QDialog& dialog) {
    saw_failure = true;
    // The count is on the status bar while the box names the file that failed.
    status_with_box = window.statusBar()->currentMessage();
    auto* box = qobject_cast<QMessageBox*>(&dialog);
    CHECK(box != nullptr && box->text().contains(QStringLiteral("broken.png")));
    dialog.accept();
  });
  answer_place_dialog(QStringLiteral("placeEmbeddedFileDialog"),
                      {QStringLiteral("two.png"), QStringLiteral("broken.png"), QStringLiteral("three.png"),
                       QStringLiteral("one.png")},
                      picked);
  require_action(window, "filePlaceEmbeddedAction")->trigger();
  CHECK(process_events_until([&saw_failure] { return saw_failure; }));
  QApplication::processEvents();
  CHECK(picked.size() == 4);
  // The layer stack follows the pick: the first file lowest, the last on top and active.
  CHECK(layer_names() == (QStringList{QStringLiteral("two"), QStringLiteral("three"), QStringLiteral("one")}));
  for (std::size_t index = layers_before; index < std::as_const(document).layers().size(); ++index) {
    const auto& placed = std::as_const(document).layers()[index];
    CHECK(patchy::layer_is_smart_object(placed));
    CHECK(layer_has_block(placed, "SoLd"));
    CHECK(!layer_has_block(placed, "SoLE"));
  }
  CHECK(std::as_const(document).active_layer_id() == std::as_const(document).layers().back().id());
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  CHECK(status_with_box == QStringLiteral("Placed 3 file(s) as smart objects"));
  CHECK(QFileInfo(patchy::ui::last_place_directory()) == QFileInfo(dir));

  // One Undo removes every file of the pick.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before);

  // Place Linked: the same, as linked smart objects.
  picked.clear();
  answer_place_dialog(QStringLiteral("placeLinkedFileDialog"), {QStringLiteral("one.png"), QStringLiteral("two.png")},
                      picked);
  require_action(window, "filePlaceLinkedAction")->trigger();
  QApplication::processEvents();
  CHECK(picked.size() == 2);
  CHECK(layer_names() == (QStringList{QStringLiteral("one"), QStringLiteral("two")}));
  for (std::size_t index = layers_before; index < std::as_const(document).layers().size(); ++index) {
    const auto& placed = std::as_const(document).layers()[index];
    CHECK(patchy::layer_is_smart_object(placed));
    CHECK(patchy::smart_object_lock_reason(placed) == "external");
    CHECK(layer_has_block(placed, "SoLE"));
    CHECK(!layer_has_block(placed, "SoLd"));
  }
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Placed 2 file(s) as linked smart objects"));
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before);
}

// The center of a placed smart object's quad, in document pixels.
QPointF placed_quad_center(const patchy::Layer& layer) {
  const auto placement = patchy::smart_object_placement_from_layer(layer);
  CHECK(placement.has_value());
  return QPointF((placement->transform[0] + placement->transform[4]) / 2.0,
                 (placement->transform[1] + placement->transform[5]) / 2.0);
}

bool near_point(QPointF point, double x, double y) {
  return std::abs(point.x() - x) < 0.01 && std::abs(point.y() - y) < 0.01;
}

// GitHub issue 814: File > Place Embedded and Place Linked center what they place on the
// bounding rectangle of the selection, an irregular one included, every file of a pick on
// the same point, with the size rules unchanged. No selection (and an inverted one, whose
// bounds are the canvas) keeps the canvas center; doc.addSmartObject never follows the
// selection; the view's rotation and an artboard under the selection change nothing.
void ui_smart_object_place_centers_on_selection() {
  const auto dir = linked_test_dir(QStringLiteral("place-on-selection"));
  const auto art = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(220, 30, 30, 255), 40, 20);
  const auto tall = write_linked_test_png(dir + QStringLiteral("/tall.png"), QColor(30, 40, 220, 255), 20, 40);
  const auto big = write_linked_test_png(dir + QStringLiteral("/big.png"), QColor(20, 200, 40, 255), 800, 600);
  const auto mark = dir + QStringLiteral("/mark.svg");
  write_linked_test_file(mark, linked_test_svg("#0a7a3c"));

  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 400, 300);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  const auto layers_before = std::as_const(document).layers().size();
  const auto top = [&document]() -> const patchy::Layer& { return std::as_const(document).layers().back(); };
  const auto placed_width = [&top] {
    const auto placement = patchy::smart_object_placement_from_layer(top());
    CHECK(placement.has_value());
    return placement->transform[4] - placement->transform[0];
  };

  // An ellipse away from the canvas center (200, 150): pixels 220..340 by 40..120, so its
  // bounds center on the half pixel (280.5, 80.5).
  patchy::PixelBuffer coverage(400, 300, patchy::PixelFormat::gray8());
  coverage.clear(0);
  for (int y = 40; y <= 120; ++y) {
    for (int x = 220; x <= 340; ++x) {
      const double dx = (x + 0.5 - 280.5) / 60.5;
      const double dy = (y + 0.5 - 80.5) / 40.5;
      if (dx * dx + dy * dy <= 1.0) {
        coverage.pixel(x, y)[0] = 255;
      }
    }
  }
  canvas->apply_grayscale_to_selection(coverage);
  QApplication::processEvents();
  CHECK(canvas->selected_document_rect() == QRect(220, 40, 121, 81));

  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, art);
  QApplication::processEvents();
  save_widget_artifact("smart_object_place_centers_on_selection", *canvas);
  CHECK(std::as_const(document).layers().size() == layers_before + 1);
  CHECK(near_point(placed_quad_center(top()), 280.5, 80.5));
  CHECK(std::abs(placed_width() - 40.0) < 1.0);  // its physical size, as without a selection
  CHECK(layer_has_block(top(), "SoLd"));
  // The selection stays as it was.
  CHECK(canvas->selected_document_rect() == QRect(220, 40, 121, 81));

  // A second region far from the first: the bounds of both decide, pixels 220..359 by
  // 40..200, center (290, 120.5).
  for (int y = 150; y <= 200; ++y) {
    for (int x = 310; x <= 359; ++x) {
      coverage.pixel(x, y)[0] = 255;
    }
  }
  canvas->apply_grayscale_to_selection(coverage);
  QApplication::processEvents();
  const QRect bounds(220, 40, 140, 161);
  CHECK(canvas->selected_document_rect() == bounds);

  // Place Linked, vector contents.
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, mark);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before + 2);
  CHECK(near_point(placed_quad_center(top()), 290.0, 120.5));
  CHECK(std::abs(placed_width() - 64.0) < 0.01);
  CHECK(layer_has_block(top(), "SoLE"));

  // Several files in one pick: each centers on that point, and one Undo removes them all.
  for (const bool linked : {false, true}) {
    const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
    patchy::ui::MainWindowTestAccess::place_files_with_paths(window, {art, tall}, linked);
    QApplication::processEvents();
    const auto& layers = std::as_const(document).layers();
    CHECK(layers.size() == layers_before + 4);
    CHECK(layers[layers.size() - 2].name() == "art" && layers.back().name() == "tall");
    CHECK(near_point(placed_quad_center(layers[layers.size() - 2]), 290.0, 120.5));
    CHECK(near_point(placed_quad_center(layers.back()), 290.0, 120.5));
    CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
    require_action_by_text(window, QStringLiteral("Undo"))->trigger();
    QApplication::processEvents();
    CHECK(std::as_const(document).layers().size() == layers_before + 2);
    CHECK(canvas->selected_document_rect() == bounds);
  }

  // A file larger than the canvas still fits the canvas (800 x 600 into 400 x 300), and its
  // center goes to the selection, so it hangs over the canvas edge: no clamp.
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, big);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before + 3);
  CHECK(near_point(placed_quad_center(top()), 290.0, 120.5));
  CHECK(std::abs(placed_width() - 400.0) < 0.5);

  // A rotated view: the placement is document pixels, so nothing moves.
  canvas->set_view_rotation(30.0);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, tall);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before + 4);
  CHECK(near_point(placed_quad_center(top()), 290.0, 120.5));
  canvas->set_view_rotation(0.0);
  QApplication::processEvents();

  // doc.addSmartObject keeps its canvas center whatever is selected.
  CHECK(run_smart_object_script(
      window, QStringLiteral("app.activeDocument.addSmartObject(%1, {name: 'scripted'});").arg(js_string(art))));
  CHECK(top().name() == "scripted");
  CHECK(near_point(placed_quad_center(top()), 200.0, 150.0));
  CHECK(canvas->selected_document_rect() == bounds);

  // Select > Inverse: the bounds are the whole canvas, so the file lands at its center.
  canvas->invert_selection();
  QApplication::processEvents();
  CHECK(canvas->selected_document_rect() == QRect(0, 0, 400, 300));
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, art);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before + 6);
  CHECK(near_point(placed_quad_center(top()), 200.0, 150.0));

  // No selection: the canvas center, as before.
  canvas->clear_selection();
  QApplication::processEvents();
  CHECK(!canvas->selected_document_rect().has_value());
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, mark);
  QApplication::processEvents();
  CHECK(std::as_const(document).layers().size() == layers_before + 7);
  CHECK(near_point(placed_quad_center(top()), 200.0, 150.0));

  // A selection on an artboard (the right half of a second document): still the bounds'
  // center in document pixels, the layer on top at the root as without a selection.
  patchy::Document boards(400, 300, patchy::PixelFormat::rgba8());
  boards.add_pixel_layer("base", solid_pixels(400, 300, patchy::PixelFormat::rgba8(), QColor(255, 255, 255, 255)));
  boards.print_settings().horizontal_ppi = 72.0;
  boards.print_settings().vertical_ppi = 72.0;
  boards.add_layer(patchy::make_artboard_group(boards.allocate_layer_id(), "Board", patchy::Rect{200, 0, 200, 300}));
  window.add_document_session(std::move(boards), QStringLiteral("Boards"));
  QApplication::processEvents();
  auto& board_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* board_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(board_canvas != nullptr && board_canvas != canvas);
  CHECK(std::as_const(board_document).layers().size() == 2U);
  patchy::PixelBuffer board_coverage(400, 300, patchy::PixelFormat::gray8());
  board_coverage.clear(0);
  for (int y = 30; y < 90; ++y) {
    for (int x = 250; x < 350; ++x) {
      board_coverage.pixel(x, y)[0] = 255;
    }
  }
  board_canvas->apply_grayscale_to_selection(board_coverage);
  QApplication::processEvents();
  CHECK(board_canvas->selected_document_rect() == QRect(250, 30, 100, 60));
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, art);
  QApplication::processEvents();
  const auto& board_layers = std::as_const(board_document).layers();
  CHECK(board_layers.size() == 3U);
  CHECK(patchy::layer_is_smart_object(board_layers.back()));
  CHECK(near_point(placed_quad_center(board_layers.back()), 300.0, 60.0));
}

// GitHub issue 620: Edit Contents on embedded contents Patchy can't re-encode (an SVG)
// offers Edit in Default App. The copy is written under the element's own name and
// watched; each save re-embeds the bytes and re-renders the layer as one undo step,
// an undo is followed by the next save, and closing the document deletes the copy.
// The element has a Unicode name (AGENTS.md: every new file entry point).
void ui_smart_object_edit_in_default_app_reembeds_saves() {
  patchy::ui::MainWindow window;
  show_window(window);
  window.set_cli_automation_mode(false);
  add_linked_test_document(window, 300, 200);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto dir = linked_test_dir(QStringLiteral("edit-default-app"));
  // A Unicode element name: the temp copy is written and read back under it.
  const auto svg_name =
      patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodePathStems[2])) +
      QStringLiteral(".svg");
  const auto svg_path = dir + QLatin1Char('/') + svg_name;
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, svg_path);
  QApplication::processEvents();
  const auto layer_id = std::as_const(document).layers().back().id();
  const auto center = [&] {
    const auto* layer = std::as_const(document).find_layer(layer_id);
    CHECK(layer != nullptr);
    return layer != nullptr ? layer_center_color(*layer) : QColor();
  };
  const auto current_source = [&]() -> const patchy::SmartObjectSource* {
    const auto* layer = std::as_const(document).find_layer(layer_id);
    return layer != nullptr
               ? std::as_const(document).metadata().smart_objects.find(patchy::smart_object_source_uuid(*layer))
               : nullptr;
  };
  const auto embedded_bytes = [&] {
    const auto* source = current_source();
    CHECK(source != nullptr && source->file_bytes != nullptr);
    return source != nullptr && source->file_bytes != nullptr
               ? QByteArray(reinterpret_cast<const char*>(source->file_bytes->data()),
                            static_cast<qsizetype>(source->file_bytes->size()))
               : QByteArray();
  };
  CHECK(center().red() > 200 && center().blue() < 60);
  CHECK(current_source() != nullptr &&
        patchy::ui::classify_smart_object_contents(*current_source()) ==
            patchy::ui::SmartObjectContentsFormat::ReadOnly);

  // Edit Contents asks; Cancel leaves everything as it was.
  bool saw_box = false;
  QTimer::singleShot(0, guarded([&] {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("editSmartObjectInDefaultAppMessageBox")));
    CHECK(box != nullptr);
    if (box == nullptr) {
      return;
    }
    saw_box = true;
    auto* edit_button = box->findChild<QPushButton*>(QStringLiteral("editSmartObjectInDefaultAppButton"));
    CHECK(edit_button != nullptr);
    CHECK(box->findChild<QPushButton*>(QStringLiteral("editSmartObjectExportButton")) != nullptr);
    CHECK(box->defaultButton() == edit_button);
    (void)capture_widget_artifact("ui_smart_object_edit_in_default_app_prompt", *box);
    box->button(QMessageBox::Cancel)->click();
  }));
  const auto undo_depth_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  patchy::ui::MainWindowTestAccess::open_smart_object_contents(window);
  QApplication::processEvents();
  CHECK(saw_box);
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_smart_object_child(window));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before);

  // The copy carries the element's name and bytes; an unchanged file applies nothing.
  const auto edit_path = patchy::ui::MainWindowTestAccess::start_external_smart_object_edit(window);
  CHECK(!edit_path.isEmpty());
  CHECK(QFileInfo(edit_path).fileName() == svg_name);
  CHECK(QFileInfo(edit_path).absolutePath() != QFileInfo(svg_path).absolutePath());
  {
    QFile file(edit_path);
    CHECK(file.open(QIODevice::ReadOnly));
    CHECK(file.readAll() == embedded_bytes());
  }
  CHECK(!patchy::ui::MainWindowTestAccess::apply_external_smart_object_edit(window, edit_path));

  // A save re-embeds the new bytes and re-renders: one undo step.
  write_linked_test_file(edit_path, linked_test_svg("#0000ff"));
  CHECK(patchy::ui::MainWindowTestAccess::apply_external_smart_object_edit(window, edit_path));
  CHECK(embedded_bytes() == linked_test_svg("#0000ff"));
  CHECK(center().blue() > 200 && center().red() < 60);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth_before + 1);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  CHECK(!patchy::ui::MainWindowTestAccess::apply_external_smart_object_edit(window, edit_path));

  // Undo brings the red element back; the next save still finds it.
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(center().red() > 200);
  write_linked_test_file(edit_path, linked_test_svg("#00ff00"));
  CHECK(patchy::ui::MainWindowTestAccess::apply_external_smart_object_edit(window, edit_path));
  CHECK(center().green() > 200 && center().red() < 60);

  // The watcher picks up a save on its own.
  write_linked_test_file(edit_path, linked_test_svg("#0000ff", " "));
  CHECK(process_events_until([&] { return center().blue() > 200; }, 10000));
  CHECK(embedded_bytes() == linked_test_svg("#0000ff", " "));

  // Closing the document stops the edit and deletes the copy.
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  bool discarded = false;
  QTimer::singleShot(0, guarded([&] {
    auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveChangesMessageBox")));
    CHECK(box != nullptr);
    if (box != nullptr) {
      discarded = true;
      box->button(QMessageBox::Discard)->click();
    }
  }));
  CHECK(patchy::ui::MainWindowTestAccess::close_document_tab(window, tabs->currentIndex()));
  QApplication::processEvents();
  CHECK(discarded);
  CHECK(!QFileInfo::exists(edit_path));
  CHECK(!QFileInfo::exists(QFileInfo(edit_path).absolutePath()));
  CHECK(!patchy::ui::MainWindowTestAccess::apply_external_smart_object_edit(window, edit_path));
}

// The acceptance scenario, scripted: a new document, one SVG placed linked three
// times at different sizes plus a text layer, saved next to the SVG, reopened, and
// read back as three linked layers on one source. Changing the SVG on disk and
// running one update changes all three renders.
void ui_script_smart_object_linked_round_trip_and_update() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto dir = linked_test_dir(QStringLiteral("script-round-trip"));
  const auto svg_path = dir + QStringLiteral("/logo.svg");
  const auto psd_path = dir + QStringLiteral("/board.psd");
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));

  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var svg = %1, psd = %2;
    var doc = app.newDocument(600, 400);
    var natural = 64 * doc.resolution / 72;
    var a = doc.addSmartObject(svg, {linked: true, x: 10, y: 10, width: 128});
    var b = doc.addSmartObject(svg, {linked: true, x: 200, y: 40, scale: 0.5});
    var c = doc.addSmartObject(svg, {linked: true, x: 450, y: 300, height: 16, name: 'small mark'});
    var t = doc.addTextLayer('Patchy', {size: 24, x: 20, y: 300});
    function info(layer) {
      var so = layer.getSmartObject();
      if (so === null) throw new Error(layer.name + ' is not a smart object');
      return so;
    }
    function near(actual, expected, what) {
      if (Math.abs(actual - expected) > 0.001) throw new Error(what + ': ' + actual + ' != ' + expected);
    }
    if (!a.isSmartObject || !b.isSmartObject || !c.isSmartObject) throw new Error('isSmartObject');
    if (t.isSmartObject || t.getSmartObject() !== null) throw new Error('text layer reads as a smart object');
    if (a.name !== 'logo' || c.name !== 'small mark') throw new Error('names ' + a.name + ', ' + c.name);
    if (doc.activeLayer.id !== t.id) throw new Error('active layer');
    var ia = info(a), ib = info(b), ic = info(c);
    if (!ia.linked || !ib.linked || !ic.linked) throw new Error('not linked');
    if (ia.sourceId === '' || ia.sourceId !== ib.sourceId || ia.sourceId !== ic.sourceId) throw new Error('sources differ');
    if (ia.fileName !== 'logo.svg' || ia.width !== 64 || ia.height !== 32 || ia.resolution !== 72) throw new Error('contents');
    if (ia.missing || ia.changed) throw new Error('fresh link flagged');
    if (ia.path !== svg) throw new Error('path ' + ia.path);
    if (ia.relativePath !== 'logo.svg') throw new Error('unsaved relativePath ' + ia.relativePath);
    near(ia.quad[0], 10, 'a.x'); near(ia.quad[1], 10, 'a.y'); near(ia.quad[2] - ia.quad[0], 128, 'a.width');
    near(ia.quad[7] - ia.quad[1], 64, 'a.height');
    near(ib.quad[0], 200, 'b.x'); near(ib.quad[2] - ib.quad[0], natural * 0.5, 'b.width');
    near(ic.quad[7] - ic.quad[1], 16, 'c.height'); near(ic.quad[2] - ic.quad[0], 32, 'c.width');
    if (!doc.saveAs(psd)) throw new Error('save failed');
    if (info(a).relativePath !== 'logo.svg') throw new Error('saved relativePath ' + info(a).relativePath);
    doc.close();

    var re = app.open(psd);
    var linked = [];
    for (var i = 0; i < re.layers.length; i++) {
      var layer = re.layers[i];
      if (layer.isSmartObject && layer.getSmartObject().linked) linked.push(layer);
    }
    if (linked.length !== 3) throw new Error('linked layers after reopen: ' + linked.length);
    var first = info(linked[0]);
    for (var j = 0; j < linked.length; j++) {
      var so = info(linked[j]);
      if (so.sourceId !== first.sourceId) throw new Error('reopened sources differ');
      if (so.missing || so.changed) throw new Error('reopened link flagged');
      if (so.fileName !== 'logo.svg' || so.relativePath !== 'logo.svg' || so.path !== svg) throw new Error('reopened link ' + so.path);
    }
    var texts = 0;
    for (var k = 0; k < re.layers.length; k++) { if (re.layers[k].isText) texts++; }
    if (texts !== 1) throw new Error('text layers after reopen: ' + texts);
    console.log('round-trip-ok');
  )JS")
                                            .arg(js_string(svg_path), js_string(psd_path))));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("round-trip-ok")));
  CHECK(QFileInfo::exists(psd_path));

  // The reopened document is active. Its three layers are red circles.
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::active_session_path(window)) == QFileInfo(psd_path));
  {
    const auto layers = linked_layers(document);
    CHECK(layers.size() == 3U);
    for (const auto* layer : layers) {
      const auto color = layer_center_color(*layer);
      CHECK(color.red() > 200 && color.blue() < 60 && color.alpha() == 255);
    }
    CHECK(linked_sources(document).size() == 1U);
  }

  // Someone edits the SVG. One update call refreshes all three layers in one undo step.
  write_linked_test_file(svg_path, linked_test_svg("#0000ff", "<!-- edited -->"));
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var linked = [];
    for (var i = 0; i < doc.layers.length; i++) {
      if (doc.layers[i].isSmartObject) linked.push(doc.layers[i]);
    }
    if (linked.length !== 3) throw new Error('linked layers: ' + linked.length);
    if (!linked[0].getSmartObject().changed) throw new Error('the edit was not noticed');
    var refreshed = linked[1].updateSmartObject();
    if (refreshed !== 3) throw new Error('refreshed ' + refreshed);
    for (var j = 0; j < linked.length; j++) {
      if (linked[j].getSmartObject().changed) throw new Error('still flagged after the update');
    }
    console.log('update-ok');
  )JS")));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("update-ok")));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  {
    const auto layers = linked_layers(document);
    CHECK(layers.size() == 3U);
    for (const auto* layer : layers) {
      const auto color = layer_center_color(*layer);
      CHECK(color.blue() > 200 && color.red() < 60 && color.alpha() == 255);
    }
  }
  // Undo brings all three red circles back.
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  for (const auto* layer : linked_layers(document)) {
    CHECK(layer_center_color(*layer).red() > 200);
  }
}

// doc.addSmartObject placement options and refusals, and the read-only layer state.
void ui_script_smart_object_options_and_errors() {
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 300, 200);
  const auto dir = linked_test_dir(QStringLiteral("script-options"));
  const auto png_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  const auto missing_path = dir + QStringLiteral("/missing.png");
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var png = %1, missing = %2;
    var doc = app.activeDocument;
    var base = doc.layers[0];
    function quadOf(layer) { return layer.getSmartObject().quad; }
    function near(actual, expected, what) {
      if (Math.abs(actual - expected) > 0.6) throw new Error(what + ': ' + actual + ' != ' + expected);
    }
    // Default: embedded, physical size, centered, on top and active.
    var e = doc.addSmartObject(png);
    var so = e.getSmartObject();
    if (so.linked || so.path !== '' || so.relativePath !== '' || so.missing || so.changed) throw new Error('embedded state');
    if (so.fileName !== 'art.png' || so.width !== 40 || so.height !== 20) throw new Error('embedded contents');
    if (e.name !== 'art' || doc.activeLayer.id !== e.id || doc.layers[doc.layers.length - 1].id !== e.id) throw new Error('embedded layer');
    near(so.quad[0], 130, 'default x'); near(so.quad[1], 90, 'default y');
    near(so.quad[4], 170, 'default right'); near(so.quad[5], 110, 'default bottom');
    // scale multiplies the physical size and stays centered.
    var s = quadOf(doc.addSmartObject(png, {scale: 2}));
    near(s[0], 110, 'scale x'); near(s[2] - s[0], 80, 'scale width'); near(s[7] - s[1], 40, 'scale height');
    // An explicit size wins over scale; x and y are the top-left corner.
    var w = quadOf(doc.addSmartObject(png, {width: 100, height: 10, x: -5, y: 7, scale: 9}));
    near(w[0], -5, 'size x'); near(w[1], 7, 'size y'); near(w[4], 95, 'size right'); near(w[5], 17, 'size bottom');
    // Each embedded placement holds its own copy.
    if (doc.layers[doc.layers.length - 1].getSmartObject().sourceId === so.sourceId) throw new Error('embedded sources shared');

    var count = doc.layers.length;
    function refuses(what, call) {
      var threw = false;
      try { call(); } catch (error) { threw = true; }
      if (!threw) throw new Error(what + ' was accepted');
      if (doc.layers.length !== count) throw new Error(what + ' changed the document');
    }
    refuses('a missing file', function () { doc.addSmartObject(missing, {linked: true}); });
    refuses('an empty path', function () { doc.addSmartObject(''); });
    refuses('an unknown option', function () { doc.addSmartObject(png, {size: 10}); });
    refuses('a text width', function () { doc.addSmartObject(png, {width: 'wide'}); });
    refuses('a NaN scale', function () { doc.addSmartObject(png, {scale: NaN}); });
    refuses('a zero scale', function () { doc.addSmartObject(png, {scale: 0}); });
    refuses('a negative height', function () { doc.addSmartObject(png, {height: -4}); });
    refuses('a huge width', function () { doc.addSmartObject(png, {width: 40000}); });
    refuses('non-object options', function () { doc.addSmartObject(png, 5); });
    refuses('updating an embedded smart object', function () { e.updateSmartObject(); });
    refuses('updating a pixel layer', function () { base.updateSmartObject(); });
    if (base.isSmartObject || base.getSmartObject() !== null) throw new Error('pixel layer state');
    console.log('options-ok');
  )JS")
                                            .arg(js_string(png_path), js_string(missing_path))));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("options-ok")));
  // Every placement of the run rides one undo step.
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(document.layers().size() == 4U);
  CHECK(linked_sources(document).empty());
}

// A linked file that is gone: the open reports it, the layer keeps its stored
// preview, update refuses with the reason, saving keeps the link, and Relink to
// File (which accepts SVG) repairs it.
// Polls for the Missing Linked Files dialog and hands it to `act` (which must close it).
void handle_missing_links_dialog(QWidget& window, std::function<void(QDialog&)> act,
                                 std::shared_ptr<int> seen, int attempts = 100) {
  // A negative check may end while still polling. Cancel its callbacks when this test's window closes.
  QTimer::singleShot(20, &window, [&window, act = std::move(act), seen, attempts]() mutable {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingLinksDialog"));
    if (dialog == nullptr || !dialog->isVisible()) {
      if (attempts > 0) {
        handle_missing_links_dialog(window, std::move(act), seen, attempts - 1);
      }
      return;
    }
    ++*seen;
    act(*dialog);
  });
}

// GitHub issue 257: opening a document whose linked smart object file is missing shows the
// Missing Linked Files dialog (Photoshop's "Cannot locate linked assets"), one row per missing
// file naming the layers placed from it and the stored path, with Relink... per row and
// Continue. Continue keeps the stored preview; Relink... runs the Relink to File flow. The
// dialog's "Don't show" box turns it off for later opens; the status bar note stays.
void ui_smart_object_missing_linked_files_dialog_lists_and_relinks() {
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingLinksDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingLinksDialog"), true);
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 200, 160);
  const auto dir = linked_test_dir(QStringLiteral("missing-dialog"));
  const auto art_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  const auto psd_path = dir + QStringLiteral("/parent.psd");
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  // Hand-test copies: a PSD whose linked file is missing, plus that file under another name
  // to relink to (build\issue-shots\test-files on the desk).
  QFile::remove(QStringLiteral("test-artifacts/missing-link.psd"));
  QFile::remove(QStringLiteral("test-artifacts/missing-link-source.png"));
  CHECK(QFile::copy(psd_path, QStringLiteral("test-artifacts/missing-link.psd")));
  CHECK(QFile::copy(art_path, QStringLiteral("test-artifacts/missing-link-source.png")));
  CHECK(QFile::remove(art_path));

  auto seen = std::make_shared<int>(0);
  handle_missing_links_dialog(
      window, [&art_path](QDialog& dialog) {
        auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingLinkName0"));
        auto* detail = dialog.findChild<QLabel*>(QStringLiteral("missingLinkDetail0"));
        auto* path = dialog.findChild<QLabel*>(QStringLiteral("missingLinkPath0"));
        auto* relink = dialog.findChild<QPushButton*>(QStringLiteral("missingLinkRelinkButton0"));
        auto* dont_show = dialog.findChild<QCheckBox*>(QStringLiteral("missingLinksDontShowCheck"));
        auto* continue_button = dialog.findChild<QPushButton*>(QStringLiteral("missingLinksContinueButton"));
        CHECK(name != nullptr && name->text() == QStringLiteral("art.png"));
        CHECK(detail != nullptr && detail->text().contains(QStringLiteral("\"art\"")));  // the placed layer's name
        CHECK(path != nullptr && path->text() == QDir::toNativeSeparators(art_path));
        CHECK(relink != nullptr && relink->isEnabled());
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingLinkName1")) == nullptr);
        CHECK(dont_show != nullptr && !dont_show->isChecked());
        CHECK(continue_button != nullptr && continue_button->isDefault());
        save_widget_artifact("ui_smart_object_missing_linked_files_dialog", dialog);
        if (continue_button != nullptr) {
          continue_button->click();
        } else {
          dialog.reject();
        }
      },
      seen);
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  process_events_for(100);
  CHECK(*seen == 1);
  // Continue: the stored preview and the status bar note stay.
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("was not found")));
  save_widget_artifact("ui_smart_object_missing_linked_files_after_continue", window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layers = linked_layers(document);
  CHECK(layers.size() == 1U);
  const auto layer_id = layers.front()->id();
  CHECK(layer_center_color(*layers.front()).green() > 150);
  const auto uuid = patchy::smart_object_source_uuid(*layers.front());
  CHECK(document.metadata().smart_objects.find(uuid) != nullptr);

  // The dialog's Relink... runs the relink flow for the row's layers: a fresh element, the
  // layer re-rendered from the new file, one undo step. A refused relink reports nothing.
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  CHECK(!patchy::ui::MainWindowTestAccess::relink_missing_smart_object_source(window, "no-such-element",
                                                                              art_path)
             .has_value());
  const auto replacement_path = write_linked_test_png(dir + QStringLiteral("/art2.png"), QColor(30, 60, 220, 255));
  const auto relinked_name =
      patchy::ui::MainWindowTestAccess::relink_missing_smart_object_source(window, uuid, replacement_path);
  QApplication::processEvents();
  CHECK(relinked_name.has_value() && *relinked_name == QStringLiteral("art2.png"));
  CHECK(document.metadata().smart_objects.find(uuid) == nullptr);
  const auto* relinked = document.find_layer(layer_id);
  CHECK(relinked != nullptr && patchy::smart_object_lock_reason(*relinked) == "external");
  CHECK(relinked != nullptr && layer_center_color(*relinked).blue() > 150);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before + 1);
  // Nothing is missing now: the command path says so instead of showing the dialog.
  patchy::ui::MainWindowTestAccess::show_missing_linked_files_dialog(window);
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("no missing linked files")));

  // The dialog itself: a row's Relink... reports the new name and disables; "Don't show"
  // comes back inverted as show_on_open.
  {
    std::vector<patchy::ui::MissingLinkEntry> entries(2);
    entries[0].source_uuid = "a";
    entries[0].file_name = QStringLiteral("one.png");
    entries[0].stored_path = QStringLiteral("D:\\art\\one.png");
    entries[0].layer_names = {QStringLiteral("Hero"), QStringLiteral("Hero copy")};
    entries[1].source_uuid = "b";
    entries[1].file_name = QStringLiteral("two.svg");
    entries[1].stored_path = QStringLiteral("D:\\art\\two.svg");
    entries[1].layer_names = {QStringLiteral("Logo")};
    int relink_calls = 0;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("missingLinksDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* detail0 = dialog->findChild<QLabel*>(QStringLiteral("missingLinkDetail0"));
      CHECK(detail0 != nullptr && detail0->text().contains(QStringLiteral("2 layers")) &&
            detail0->text().contains(QStringLiteral("Hero copy")));
      auto* relink0 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkRelinkButton0"));
      auto* relink1 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkRelinkButton1"));
      CHECK(relink0 != nullptr && relink1 != nullptr);
      relink1->click();  // refused: stays enabled, nothing counted
      CHECK(relink1->isEnabled());
      relink0->click();
      CHECK(!relink0->isEnabled());
      CHECK(detail0 != nullptr && detail0->text().contains(QStringLiteral("Relinked to new-one.png")));
      auto* path0 = dialog->findChild<QLabel*>(QStringLiteral("missingLinkPath0"));
      CHECK(path0 != nullptr && !path0->isVisible());
      dialog->findChild<QCheckBox*>(QStringLiteral("missingLinksDontShowCheck"))->setChecked(true);
      dialog->findChild<QPushButton*>(QStringLiteral("missingLinksContinueButton"))->click();
    }));
    const auto result = patchy::ui::run_missing_links_dialog(
        &window, entries, true, [&relink_calls](const patchy::ui::MissingLinkEntry& entry) -> std::optional<QString> {
          ++relink_calls;
          if (entry.source_uuid == std::string("a")) {
            return QStringLiteral("new-one.png");
          }
          return std::nullopt;
        });
    CHECK(relink_calls == 2);
    CHECK(result.relinked == 1);
    CHECK(!result.show_on_open);
  }

  // Turned off through the open-time dialog: the next open stays quiet.
  CHECK(QFile::remove(replacement_path));
  handle_missing_links_dialog(
      window, [](QDialog& dialog) {
        dialog.findChild<QCheckBox*>(QStringLiteral("missingLinksDontShowCheck"))->setChecked(true);
        dialog.findChild<QPushButton*>(QStringLiteral("missingLinksContinueButton"))->click();
      },
      seen);
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  process_events_for(100);
  CHECK(*seen == 2);
  CHECK(!patchy::ui::app_settings().value(QStringLiteral("imports/showMissingLinksDialog"), true).toBool());
  handle_missing_links_dialog(window, [](QDialog& dialog) { dialog.reject(); }, seen, 10);
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  process_events_for(400);
  CHECK(*seen == 2);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("was not found")));
}

// Network links (docs/smart-object-editing.md, "Network links"): a linked file on a network
// server is followed only when the server is allowed or the document came from it; local paths
// and mapped drives always are. Nothing here reaches a real server: every path that would be
// stat'ed is refused first.
void ui_smart_object_network_link_needs_an_allowed_server() {
  SettingsValueRestorer restorer(QStringLiteral("imports/allowedLinkServers"));
  const auto previous = patchy::ui::allowed_network_link_servers();
  const auto restore = qScopeGuard([&previous] { patchy::ui::set_allowed_network_link_servers(previous); });
  patchy::ui::set_allowed_network_link_servers({});

  QString blocked;
  CHECK(patchy::ui::network_link_path_allowed(QStringLiteral("D:/art/logo.png"), QString()));
  CHECK(patchy::ui::network_link_path_allowed(QStringLiteral("Z:/mapped/logo.png"), QStringLiteral("D:/art")));
  CHECK(!patchy::ui::network_link_path_allowed(QStringLiteral("//Patchy-Test-Nas/share/logo.png"),
                                               QStringLiteral("D:/art"), &blocked));
  CHECK(blocked == QStringLiteral("patchy-test-nas"));
  // A document opened from the server may follow links back to it.
  CHECK(patchy::ui::network_link_path_allowed(QStringLiteral("//patchy-test-nas/share/logo.png"),
                                              QStringLiteral("\\\\PATCHY-TEST-NAS\\projects")));
  blocked.clear();
  CHECK(!patchy::ui::network_link_path_allowed(QStringLiteral("\\\\.\\pipe\\patchy"), QString(), &blocked));
  CHECK(blocked.isEmpty());

  // The resolver skips every candidate on the server and reports it.
  const auto dir = linked_test_dir(QStringLiteral("network-link"));
  patchy::SmartObjectSource source;
  source.kind = patchy::SmartObjectSourceKind::ExternalFile;
  source.filename = "patchy-network-art.png";
  source.external_rel_path = "//patchy-test-nas/share/patchy-network-art.png";
  source.external_original_path = "\\\\patchy-test-nas\\share\\patchy-network-art.png";
  source.external_full_path = "file://patchy-test-nas/share/patchy-network-art.png";
  blocked.clear();
  CHECK(!patchy::ui::resolve_smart_object_external_path(source, dir, &blocked).has_value());
  CHECK(blocked == QStringLiteral("patchy-test-nas"));
  // A local copy beside the document still resolves through the bare file name.
  const auto local = write_linked_test_png(dir + QStringLiteral("/patchy-network-art.png"), QColor(10, 20, 30, 255));
  source.external_rel_path = "//patchy-test-nas/share/patchy-network-art.png";
  blocked.clear();
  const auto resolved = patchy::ui::resolve_smart_object_external_path(source, dir, &blocked);
  CHECK(resolved.has_value() && QFileInfo(*resolved) == QFileInfo(local));
  CHECK(blocked == QStringLiteral("patchy-test-nas"));
  CHECK(QFile::remove(local));

  // Allowing stores the server (lower case, once) and lets its paths through.
  patchy::ui::allow_network_link_server(QStringLiteral("\\\\Patchy-Test-Nas\\share\\x.png"));
  patchy::ui::allow_network_link_server(QStringLiteral("patchy-test-nas"));
  patchy::ui::allow_network_link_server(QStringLiteral("D:/local/path.png"));
  CHECK(patchy::ui::allowed_network_link_servers() == QStringList{QStringLiteral("patchy-test-nas")});
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/allowedLinkServers")).toStringList() ==
        QStringList{QStringLiteral("patchy-test-nas")});
  CHECK(patchy::ui::network_link_path_allowed(QStringLiteral("//patchy-test-nas/share/logo.png"), QString()));
  CHECK(patchy::ui::network_link_server_display_name(QStringLiteral("nas")) ==
        QDir::toNativeSeparators(QStringLiteral("//nas")));

  // The dialog: Allow Server stores the server once, then rechecks every row on it.
  {
    std::vector<patchy::ui::MissingLinkEntry> entries(3);
    for (int i = 0; i < 3; ++i) {
      entries[static_cast<std::size_t>(i)].source_uuid = std::string(1, static_cast<char>('a' + i));
      entries[static_cast<std::size_t>(i)].file_name = QStringLiteral("art%1.png").arg(i);
      entries[static_cast<std::size_t>(i)].layer_names = {QStringLiteral("Layer %1").arg(i)};
    }
    entries[0].blocked_server = QStringLiteral("srv");
    entries[1].blocked_server = QStringLiteral("srv");
    entries[2].blocked_server = QStringLiteral("other");
    QStringList allowed_calls;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("missingLinksDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* server0 = dialog->findChild<QLabel*>(QStringLiteral("missingLinkServer0"));
      CHECK(server0 != nullptr &&
            server0->text().contains(patchy::ui::network_link_server_display_name(QStringLiteral("srv"))));
      auto* allow0 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkAllowServerButton0"));
      auto* allow1 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkAllowServerButton1"));
      auto* allow2 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkAllowServerButton2"));
      CHECK(allow0 != nullptr && allow1 != nullptr && allow2 != nullptr);
      save_widget_artifact("ui_smart_object_missing_links_network_server", *dialog);
      if (allow0 != nullptr) {
        allow0->click();
      }
      CHECK(allow0 != nullptr && !allow0->isEnabled());
      CHECK(allow1 != nullptr && !allow1->isEnabled());
      CHECK(allow2 != nullptr && allow2->isEnabled());
      CHECK(server0 != nullptr && server0->text().startsWith(QStringLiteral("Found on")));
      auto* relink0 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkRelinkButton0"));
      auto* relink1 = dialog->findChild<QPushButton*>(QStringLiteral("missingLinkRelinkButton1"));
      CHECK(relink0 != nullptr && !relink0->isEnabled());
      CHECK(relink1 != nullptr && relink1->isEnabled());
      auto* server1 = dialog->findChild<QLabel*>(QStringLiteral("missingLinkServer1"));
      CHECK(server1 != nullptr && server1->text().startsWith(QStringLiteral("Not found on")));
      dialog->findChild<QPushButton*>(QStringLiteral("missingLinksContinueButton"))->click();
    }));
    const auto result = patchy::ui::run_missing_links_dialog(
        nullptr, entries, true,
        [](const patchy::ui::MissingLinkEntry&) -> std::optional<QString> { return std::nullopt; },
        [&allowed_calls](const QString& server) { allowed_calls.push_back(server); },
        [](const patchy::ui::MissingLinkEntry& entry) { return entry.source_uuid == std::string("a"); });
    CHECK(allowed_calls == QStringList{QStringLiteral("srv")});
    CHECK(result.allowed_servers == QStringList{QStringLiteral("srv")});
    CHECK(result.relinked == 0);
  }
}

// Opening a PSD whose link names a server that is not allowed: the file is not looked for
// there, the status bar names the server, and the Missing Linked Files dialog offers Allow
// Server for the row.
void ui_smart_object_open_reports_a_link_on_a_server_that_is_not_allowed() {
  SettingsValueRestorer show_restorer(QStringLiteral("imports/showMissingLinksDialog"));
  SettingsValueRestorer servers_restorer(QStringLiteral("imports/allowedLinkServers"));
  const auto previous = patchy::ui::allowed_network_link_servers();
  const auto restore = qScopeGuard([&previous] { patchy::ui::set_allowed_network_link_servers(previous); });
  patchy::ui::set_allowed_network_link_servers({});
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingLinksDialog"), true);
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 120, 90);
  const auto dir = linked_test_dir(QStringLiteral("network-open"));
  const auto art_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(200, 40, 40, 255));
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  for (auto& block : patchy::ui::MainWindowTestAccess::document(window).metadata().smart_objects.blocks) {
    for (auto& source : block.sources) {
      if (source.kind == patchy::SmartObjectSourceKind::ExternalFile) {
        source.filename = "patchy-network-only.png";
        source.external_rel_path = "//patchy-test-nas/share/patchy-network-only.png";
        source.external_original_path = "\\\\patchy-test-nas\\share\\patchy-network-only.png";
        source.external_full_path = "file://patchy-test-nas/share/patchy-network-only.png";
        source.dirty = true;
      }
    }
  }
  const auto psd_path = dir + QStringLiteral("/parent.psd");
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  CHECK(QFile::remove(art_path));

  auto seen = std::make_shared<int>(0);
  handle_missing_links_dialog(
      window, [](QDialog& dialog) {
        auto* allow = dialog.findChild<QPushButton*>(QStringLiteral("missingLinkAllowServerButton0"));
        auto* server = dialog.findChild<QLabel*>(QStringLiteral("missingLinkServer0"));
        CHECK(allow != nullptr && allow->isEnabled());
        CHECK(server != nullptr && server->text().contains(QStringLiteral("patchy-test-nas")));
        dialog.findChild<QPushButton*>(QStringLiteral("missingLinksContinueButton"))->click();
      },
      seen);
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  process_events_for(100);
  CHECK(*seen == 1);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("network server")));
  CHECK(patchy::ui::allowed_network_link_servers().isEmpty());
}

// GitHub issue 257 follow-up: a successful relink makes the chosen file's folder the next relink
// dialog's starting folder, for this app session only (a fresh window starts at the usual
// folder; nothing is written to settings). A refused relink leaves it alone.
void ui_smart_object_relink_remembers_folder_for_the_session() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto default_start = patchy::ui::MainWindowTestAccess::relink_dialog_initial_path(window);
  add_linked_test_document(window, 200, 160);
  const auto dir = linked_test_dir(QStringLiteral("relink-folder"));
  const auto art_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::relink_dialog_initial_path(window) == default_start);

  // A refused relink (no such file; its "Relink failed" box is dismissed) changes nothing.
  auto failed_boxes = std::make_shared<int>(0);
  const std::function<void(int)> dismiss_failed_box = [&dismiss_failed_box, failed_boxes](int attempts) {
    QTimer::singleShot(20, [&dismiss_failed_box, failed_boxes, attempts] {
      auto* box = find_top_level_dialog(QStringLiteral("relinkSmartObjectFailedMessageBox"));
      if (box == nullptr || !box->isVisible()) {
        if (attempts > 0) {
          dismiss_failed_box(attempts - 1);
        }
        return;
      }
      ++*failed_boxes;
      box->reject();
    });
  };
  dismiss_failed_box(100);
  patchy::ui::MainWindowTestAccess::relink_smart_object_contents_with_path(window,
                                                                           dir + QStringLiteral("/nowhere/none.png"));
  process_events_for(100);
  CHECK(*failed_boxes == 1);
  CHECK(patchy::ui::MainWindowTestAccess::relink_dialog_initial_path(window) == default_start);

  const auto other_dir = dir + QStringLiteral("/elsewhere");
  CHECK(QDir().mkpath(other_dir));
  const auto relink_path = write_linked_test_png(other_dir + QStringLiteral("/art2.png"), QColor(30, 60, 220, 255));
  patchy::ui::MainWindowTestAccess::relink_smart_object_contents_with_path(window, relink_path);
  QApplication::processEvents();
  CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::relink_dialog_initial_path(window)) == QFileInfo(other_dir));

  // Per app session: another window (a fresh process in practice) starts at the usual folder.
  patchy::ui::MainWindow fresh;
  show_window(fresh);
  CHECK(patchy::ui::MainWindowTestAccess::relink_dialog_initial_path(fresh) == default_start);
}

// GitHub issue 257, the reporter's file: ag-psd's animation-timeline test PSD links an mp3 the
// reader cannot find. Opening it lists the link in the Missing Linked Files dialog.
// The Missing Linked Files dialog has the same automation gate as the Missing Fonts one:
// a CLI/connector-mode open with the preference on opens the document, keeps the stored
// preview, and shows no modal (a scripted open would otherwise hang on it).
void ui_unattended_open_skips_the_missing_links_dialog() {
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingLinksDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingLinksDialog"), true);
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 200, 160);
  const auto dir = linked_test_dir(QStringLiteral("missing-unattended"));
  const auto art_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  const auto psd_path = dir + QStringLiteral("/parent.psd");
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  CHECK(QFile::remove(art_path));

  auto seen = std::make_shared<int>(0);
  handle_missing_links_dialog(window, [](QDialog& dialog) { dialog.reject(); }, seen, 40);
  window.set_cli_automation_mode(true);
  const auto tabs_before = patchy::ui::MainWindowTestAccess::document_tab_count(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  process_events_for(300);
  window.set_cli_automation_mode(false);
  CHECK(*seen == 0);
  CHECK(patchy::ui::MainWindowTestAccess::document_tab_count(window) == tabs_before + 1);
  const auto layers = linked_layers(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(layers.size() == 1U);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/showMissingLinksDialog"), true).toBool());
}

void ui_timeline_audio_resolves_unicode_siblings_and_checks_network_trust() {
  const auto dir = linked_test_dir(QStringLiteral("timeline-audio-paths"));
  const auto name = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem)) +
                    QStringLiteral(".mp3");
  patchy::psd::TimelineAudioLink link;
  link.name = name.toStdString();
  link.full_path = "file://patchy-timeline-audio.invalid/share/" + link.name;
  link.relative_path = link.full_path;
  CHECK(!patchy::ui::allowed_network_link_servers().contains(QStringLiteral("patchy-timeline-audio.invalid")));
  QString blocked_server;
  CHECK(!patchy::ui::timeline_audio_file_found(link, dir, &blocked_server));
  CHECK(blocked_server == QStringLiteral("patchy-timeline-audio.invalid"));
  QFile sibling(QDir(dir).filePath(name));
  CHECK(sibling.open(QIODevice::WriteOnly));
  sibling.close();
  blocked_server.clear();
  CHECK(patchy::ui::timeline_audio_file_found(link, dir, &blocked_server));
  CHECK(blocked_server.isEmpty());
}

void ui_smart_object_ag_psd_animation_timeline_reports_missing_link_if_available() {
  const auto psd_path = patchy::ui::to_qstring(
      patchy::test::local_format_fixture_path("ag-psd/animation-timeline", "src.psd"));
  if (!QFileInfo::exists(psd_path)) {
    patchy::test::skip("optional fixture missing: " +
                       patchy::test::fixture_display_path(patchy::ui::to_filesystem_path(psd_path)));
  }
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingLinksDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingLinksDialog"), true);
  patchy::ui::MainWindow window;
  show_window(window);
  auto seen = std::make_shared<int>(0);
  handle_missing_links_dialog(
      window, [](QDialog& dialog) {
        auto* name = dialog.findChild<QLabel*>(QStringLiteral("missingLinkName0"));
        auto* detail = dialog.findChild<QLabel*>(QStringLiteral("missingLinkDetail0"));
        CHECK(name != nullptr && name->text() == QStringLiteral("output.mp3"));
        CHECK(detail != nullptr && detail->text().contains(QStringLiteral("Used by timeline audio")));
        CHECK(dialog.findChild<QLabel*>(QStringLiteral("missingLinkName1")) == nullptr);
        const auto* relink = dialog.findChild<QPushButton*>(QStringLiteral("missingLinkRelinkButton0"));
        CHECK(relink == nullptr || !relink->isVisible());
        save_widget_artifact("ui_smart_object_ag_psd_missing_links_dialog", dialog);
        dialog.findChild<QPushButton*>(QStringLiteral("missingLinksContinueButton"))->click();
      },
      seen);
  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  process_events_for(200);
  CHECK(*seen == 1);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("was not found")));
  const auto& doc = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(doc.layers().size() == 2);
  for (const auto& layer : doc.layers()) {
    CHECK(patchy::layer_is_smart_object(layer));
    const auto* source = doc.metadata().smart_objects.find(patchy::smart_object_source_uuid(layer));
    CHECK(source != nullptr && source->kind == patchy::SmartObjectSourceKind::Embedded);
    CHECK(source->filename == layer.name() + ".psb");
    CHECK(source->file_bytes != nullptr && !source->file_bytes->empty());
  }
  // Photoshop finds the clip next to a relocated PSD. Presence is all the notice needs.
  const auto dir = linked_test_dir(QStringLiteral("timeline-audio"));
  QFile audio(dir + QStringLiteral("/output.mp3"));
  CHECK(audio.open(QIODevice::WriteOnly));
  audio.close();
  CHECK(patchy::ui::missing_timeline_audio_files(doc, dir).empty());
}

void ui_smart_object_missing_linked_file_is_reported_and_relinks() {
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 200, 160);
  const auto dir = linked_test_dir(QStringLiteral("missing"));
  const auto art_path = write_linked_test_png(dir + QStringLiteral("/art.png"), QColor(20, 200, 40, 255));
  const auto psd_path = dir + QStringLiteral("/parent.psd");
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, art_path);
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path));
  CHECK(QFile::remove(art_path));

  patchy::ui::MainWindowTestAccess::open_document_path(window, psd_path);
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("was not found")));
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  patchy::LayerId layer_id = 0;
  {
    const auto layers = linked_layers(document);
    CHECK(layers.size() == 1U);
    layer_id = layers.front()->id();
    CHECK(layer_center_color(*layers.front()).green() > 150);  // the stored preview
    const auto sources = linked_sources(document);
    CHECK(sources.size() == 1U);
    CHECK(!patchy::ui::resolve_smart_object_external_path(*sources.front(), dir).has_value());
  }

  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var layer = null;
    for (var i = 0; i < doc.layers.length; i++) { if (doc.layers[i].isSmartObject) layer = doc.layers[i]; }
    var so = layer.getSmartObject();
    if (!so.linked || !so.missing || so.changed) throw new Error('missing state');
    if (so.path !== %1) throw new Error('stored path ' + so.path);
    if (so.relativePath !== 'art.png') throw new Error('relativePath ' + so.relativePath);
    var message = '';
    try { layer.updateSmartObject(); } catch (error) { message = String(error); }
    if (message.indexOf('not found') < 0) throw new Error('update message: ' + message);
    console.log('missing-ok');
  )JS")
                                            .arg(js_string(art_path))));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("missing-ok")));

  // The menu command refuses the same way and leaves the document alone.
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  document.set_active_layer(layer_id);
  QApplication::processEvents();
  require_action(window, "layerSmartObjectUpdateAction")->trigger();
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("was not found")));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before);

  // Saving with the file still missing keeps the link exactly as stored.
  const auto resaved_path = dir + QStringLiteral("/resaved.psd");
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, resaved_path));
  {
    const auto resaved = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(resaved_path));
    const auto sources = linked_sources(resaved);
    CHECK(sources.size() == 1U);
    CHECK(sources.front()->filename == "art.png");
    CHECK(sources.front()->external_rel_path == "art.png");
    CHECK(QString::fromStdString(sources.front()->external_original_path) == QDir::toNativeSeparators(art_path));
    CHECK(linked_layers(resaved).size() == 1U);
  }

  // Relink to File takes an SVG: the link becomes vector contents and renders again.
  const auto svg_path = dir + QStringLiteral("/mark.svg");
  write_linked_test_file(svg_path, linked_test_svg("#0000ff"));
  document.set_active_layer(layer_id);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::relink_smart_object_contents_with_path(window, svg_path);
  QApplication::processEvents();
  const auto* relinked = std::as_const(document).find_layer(layer_id);
  CHECK(relinked != nullptr);
  CHECK(patchy::smart_object_lock_reason(*relinked) == "external");
  const auto placement = patchy::smart_object_placement_from_layer(*relinked);
  CHECK(placement.has_value());
  CHECK(placement->placed_type == 1);
  CHECK(placement->width == 64.0 && placement->height == 32.0);
  const auto sources = linked_sources(document);
  CHECK(sources.size() == 1U);
  CHECK(sources.front()->filename == "mark.svg" && sources.front()->filetype == "SVG ");
  CHECK(sources.front()->external_rel_path == "mark.svg");
  CHECK(layer_center_color(*relinked).blue() > 200);
}

// Photoshop 2026's own linked placement (scripts\dev\smart-objects\ps-capture-linked.ps1):
// its stamp is UTC, so the untouched file must read as unchanged in any time zone,
// and the link resolves beside the document and one folder up.
// --- Geometry operations re-render linked placements from their files -----------

namespace {

// Compares a layer's pixel bytes with a fresh render of it from its source through
// its current placement: what "re-rendered, not resampled" means for a linked layer.
bool layer_pixels_match_fresh_render(const patchy::Document& document, const patchy::Layer& layer,
                                     const QString& document_dir,
                                     patchy::ui::CanvasWidget::TransformInterpolation interpolation) {
  const auto expected =
      patchy::ui::render_smart_object_layer_preview(document, layer, interpolation, nullptr, document_dir);
  if (!expected.has_value()) {
    return false;
  }
  const auto& pixels = layer.pixels();
  const auto& fresh = expected->rendered.pixels;
  if (layer.bounds().x != expected->rendered.bounds.x || layer.bounds().y != expected->rendered.bounds.y ||
      pixels.width() != fresh.width() || pixels.height() != fresh.height() || pixels.format() != fresh.format()) {
    return false;
  }
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    if (std::memcmp(pixels.row(y).data(), fresh.row(y).data(), static_cast<std::size_t>(pixels.width()) * 4U) != 0) {
      return false;
    }
  }
  return true;
}

// A 256 x 64 png of 4 px vertical stripes alternating red and blue at 72 dpi: finer
// than a 32 px wide placement's preview can hold, so a layer rendered from the old
// preview and one rendered from the file differ at every other stripe.
QString write_striped_test_png(const QString& path) {
  QImage image(256, 64, QImage::Format_RGBA8888);
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      image.setPixelColor(x, y, ((x / 4) % 2 == 0) ? QColor(255, 0, 0, 255) : QColor(0, 0, 255, 255));
    }
  }
  image.setDotsPerMeterX(2835);
  image.setDotsPerMeterY(2835);
  CHECK(image.save(path));
  return path;
}

}  // namespace

// doc.resizeImage re-renders a linked SVG and an embedded one from their sources, so
// a placement scaled by Image Size carries the same bytes a fresh placement at the
// new size does (crisp edges from the vector file, not the resampled old preview).
// The untouched file must not read as changed afterwards.
void ui_script_smart_object_image_size_rerenders_linked_and_embedded() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto dir = linked_test_dir(QStringLiteral("image-size"));
  const auto svg_path = dir + QStringLiteral("/logo.svg");
  const auto psd_path = dir + QStringLiteral("/board.psd");
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));

  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var svg = %1, psd = %2;
    var doc = app.newDocument(300, 200);
    var linked = doc.addSmartObject(svg, {linked: true, x: 10, y: 10, width: 64, name: 'linked'});
    var embedded = doc.addSmartObject(svg, {x: 100, y: 10, width: 64, name: 'embedded'});
    if (!doc.saveAs(psd)) throw new Error('save failed');
    function block(layer) {
      var p = layer.getPixels();
      return {x: p.x, y: p.y, width: p.width, height: p.height, data: new Uint8Array(p.data)};
    }
    function softRatio(b) {
      var soft = 0, covered = 0;
      for (var i = 3; i < b.data.length; i += 4) {
        if (b.data[i] > 0) { covered++; if (b.data[i] < 255) soft++; }
      }
      return soft / covered;
    }
    function sameBytes(a, b, what) {
      if (a.x !== b.x || a.y !== b.y || a.width !== b.width || a.height !== b.height) {
        throw new Error(what + ': geometry ' + [a.x, a.y, a.width, a.height] + ' vs ' + [b.x, b.y, b.width, b.height]);
      }
      for (var i = 0; i < a.data.length; i++) {
        if (a.data[i] !== b.data[i]) throw new Error(what + ': byte ' + i + ' differs');
      }
    }
    var softBefore = softRatio(block(linked));

    doc.resizeImage(1200, 800);

    var so = linked.getSmartObject();
    if (so.missing) throw new Error('link lost');
    if (so.changed) throw new Error('resize flagged the untouched file as changed');
    if (Math.abs(so.quad[0] - 40) > 0.001 || Math.abs(so.quad[2] - so.quad[0] - 256) > 0.001) throw new Error('quad ' + so.quad);
    if (so.width !== 64 || so.height !== 32) throw new Error('contents size changed ' + so.width + 'x' + so.height);
    // Fresh placements at the resized geometry are the reference: same file, same quad.
    var freshLinked = doc.addSmartObject(svg, {linked: true, x: 40, y: 40, width: 256, name: 'fresh linked'});
    var freshEmbedded = doc.addSmartObject(svg, {x: 400, y: 40, width: 256, name: 'fresh embedded'});
    sameBytes(block(linked), block(freshLinked), 'linked after resize');
    sameBytes(block(embedded), block(freshEmbedded), 'embedded after resize');
    var softAfter = softRatio(block(linked));
    if (!(softAfter < softBefore)) throw new Error('edges did not sharpen: ' + softBefore + ' -> ' + softAfter);
    console.log('image-size-ok');
  )JS")
                                            .arg(js_string(svg_path), js_string(psd_path))));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("image-size-ok")));

  // Both re-rendered layers are Patchy rasters with dirty placement blocks, as
  // Image Size leaves an embedded one.
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  for (const auto* name : {"linked", "embedded"}) {
    const patchy::Layer* layer = nullptr;
    for (const auto& candidate : std::as_const(document).layers()) {
      if (candidate.name() == name) {
        layer = &candidate;
      }
    }
    CHECK(layer != nullptr);
    CHECK(patchy::layer_smart_object_block_dirty(*layer));
    const auto& metadata = layer->metadata();
    const auto status = metadata.find(patchy::kLayerMetadataSmartObjectRasterStatus);
    CHECK(status != metadata.end() && status->second == patchy::kSmartObjectRasterStatusPatchy);
  }
  CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral("not found")));
}

// A linked raster file re-renders from its full-resolution pixels: a 256 px wide png
// placed 32 px wide and then resized four times shows stripes the 32 px preview
// could never hold.
void ui_script_smart_object_linked_raster_rerenders_from_full_resolution() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto dir = linked_test_dir(QStringLiteral("image-size-raster"));
  const auto png_path = write_striped_test_png(dir + QStringLiteral("/stripes.png"));

  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var png = %1;
    var doc = app.newDocument(200, 100);
    var layer = doc.addSmartObject(png, {linked: true, x: 8, y: 8, width: 32});
    var so = layer.getSmartObject();
    if (!so.linked || so.width !== 256 || so.height !== 64) throw new Error('contents ' + so.width + 'x' + so.height);
    doc.resizeImage(800, 400);
    so = layer.getSmartObject();
    if (so.changed || so.missing) throw new Error('resize flagged the link');
    var p = layer.getPixels();
    if (p.width !== 128 || p.height !== 32) throw new Error('layer size ' + p.width + 'x' + p.height);
    var d = new Uint8Array(p.data);
    function rgb(x, y) { var i = (y * p.width + x) * 4; return [d[i], d[i + 1], d[i + 2], d[i + 3]]; }
    // 4 px source stripes are 2 px wide at this scale: x 0..1 red, x 2..3 blue, ...
    var red = rgb(0, 16), blue = rgb(2, 16), red2 = rgb(4, 16);
    if (!(red[0] > 200 && red[2] < 60 && red[3] === 255)) throw new Error('x0 ' + red);
    if (!(blue[2] > 200 && blue[0] < 60 && blue[3] === 255)) throw new Error('x2 ' + blue);
    if (!(red2[0] > 200 && red2[2] < 60)) throw new Error('x4 ' + red2);
    console.log('raster-ok');
  )JS")
                                            .arg(js_string(png_path))));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("raster-ok")));
}

// A linked file that is gone keeps the resampled preview the resize produced: the
// placement still scales, nothing throws, the link still reads as missing, and the
// status bar names the file.
void ui_script_smart_object_missing_linked_file_keeps_preview_on_image_size() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto dir = linked_test_dir(QStringLiteral("image-size-missing"));
  const auto svg_path = dir + QStringLiteral("/logo.svg");
  const auto psd_path = dir + QStringLiteral("/board.psd");
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));
  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var doc = app.newDocument(300, 200);
    doc.addSmartObject(%1, {linked: true, x: 10, y: 10, width: 64});
    if (!doc.saveAs(%2)) throw new Error('save failed');
    doc.close();
  )JS")
                                            .arg(js_string(svg_path), js_string(psd_path))));
  CHECK(QFile::remove(svg_path));

  CHECK(run_smart_object_script(window, QStringLiteral(R"JS(
    var doc = app.open(%1);
    var layer = doc.findLayer('logo');
    if (!layer.getSmartObject().missing) throw new Error('the removed file still resolves');
    var before = layer.bounds;
    var centerBefore = (function () { var p = layer.getPixels(); var d = new Uint8Array(p.data);
      var i = ((p.height >> 1) * p.width + (p.width >> 1)) * 4; return [d[i], d[i + 1], d[i + 2], d[i + 3]]; })();
    doc.resizeImage(600, 400);
    layer = doc.findLayer('logo');
    var so = layer.getSmartObject();
    if (!so.missing) throw new Error('missing flag lost');
    if (Math.abs(so.quad[0] - 20) > 0.001 || Math.abs(so.quad[2] - so.quad[0] - 128) > 0.001) throw new Error('quad ' + so.quad);
    var after = layer.bounds;
    if (Math.abs(after.width - before.width * 2) > 1 || Math.abs(after.height - before.height * 2) > 1) {
      throw new Error('bounds ' + JSON.stringify(before) + ' -> ' + JSON.stringify(after));
    }
    var p = layer.getPixels();
    var d = new Uint8Array(p.data);
    var i = ((p.height >> 1) * p.width + (p.width >> 1)) * 4;
    if (!(d[i] > 200 && d[i + 2] < 60 && d[i + 3] === 255)) throw new Error('resampled preview lost: ' + [d[i], d[i + 1], d[i + 2], d[i + 3]] + ' was ' + centerBefore);
    console.log('missing-ok');
  )JS")
                                            .arg(js_string(psd_path))));
  CHECK(smart_object_backlog_contains(window, QStringLiteral("missing-ok")));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("logo.svg")));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("not found")));
}

// Free Transform and Warp on a linked SVG re-render from the file like an embedded
// placement does (the vector rasterizes at the new scale); once the file is gone the
// transform keeps its resampled pixels and reports the file, and Warp refuses.
void ui_smart_object_free_transform_and_warp_rerender_linked_svg() {
  patchy::ui::MainWindow window;
  show_window(window);
  add_linked_test_document(window, 300, 200);
  QApplication::processEvents();
  const auto dir = linked_test_dir(QStringLiteral("free-transform"));
  const auto svg_path = dir + QStringLiteral("/logo.svg");
  write_linked_test_file(svg_path, linked_test_svg("#ff0000"));
  patchy::ui::MainWindowTestAccess::place_linked_file_with_path(window, svg_path);
  QApplication::processEvents();

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(std::as_const(document).layers().size() == 2U);
  const auto layer_id = std::as_const(document).layers().back().id();
  CHECK(patchy::smart_object_lock_reason(*std::as_const(document).find_layer(layer_id)) == "external");
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  auto* item = require_layer_item(*layer_list, QStringLiteral("logo"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(item);
  item->setSelected(true);
  QApplication::processEvents();
  auto* canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  // The document has no folder: links resolve through their absolute path.
  const QString document_dir;

  // Scale 3x: the placement triples and the pixels are a fresh vector render.
  const auto before = patchy::smart_object_placement_from_layer(*std::as_const(document).find_layer(layer_id));
  CHECK(before.has_value());
  CHECK(canvas->begin_free_transform());
  const auto controls = canvas->transform_controls_state();
  CHECK(controls.has_value());
  CHECK(canvas->set_transform_controls_state(controls->reference_position, 300.0, 300.0, 0.0));
  QApplication::processEvents();
  canvas->finish_free_transform();
  QApplication::processEvents();
  {
    const auto* transformed = std::as_const(document).find_layer(layer_id);
    CHECK(transformed != nullptr);
    const auto after = patchy::smart_object_placement_from_layer(*transformed);
    CHECK(after.has_value());
    CHECK(std::abs((after->transform[2] - after->transform[0]) - (before->transform[2] - before->transform[0]) * 3.0) <
          0.6);
    CHECK(patchy::smart_object_lock_reason(*transformed) == "external");
    const auto& metadata = transformed->metadata();
    const auto status = metadata.find(patchy::kLayerMetadataSmartObjectRasterStatus);
    CHECK(status != metadata.end() && status->second == patchy::kSmartObjectRasterStatusPatchy);
    CHECK(layer_pixels_match_fresh_render(std::as_const(document), *transformed, document_dir,
                                          canvas->transform_interpolation()));
    CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral("not found")));
  }

  // Warp bakes the linked contents through a preset mesh; the layer stays linked.
  CHECK(canvas->begin_warp_transform());
  CHECK(canvas->warp_transform_active());
  canvas->apply_warp_style_preset(QStringLiteral("warpArc"), 50.0);
  canvas->finish_warp_transform();
  QApplication::processEvents();
  CHECK(!canvas->warp_transform_active());
  {
    const auto* warped = std::as_const(document).find_layer(layer_id);
    CHECK(warped != nullptr);
    const auto warp = patchy::smart_object_warp_from_layer(*warped);
    CHECK(warp.has_value() && !warp->mesh_xs.empty());
    CHECK(patchy::smart_object_lock_reason(*warped) == "external");
    CHECK(!warped->pixels().empty());
    CHECK(layer_pixels_match_fresh_render(std::as_const(document), *warped, document_dir,
                                          canvas->transform_interpolation()));
  }
  patchy::ui::MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(!patchy::smart_object_warp_from_layer(*std::as_const(document).find_layer(layer_id)).has_value());

  // The file disappears: a transform keeps the resampled pixels and names the file.
  // (Undo rebuilt the layer list, so select the row again before transforming.)
  CHECK(QFile::remove(svg_path));
  item = require_layer_item(*layer_list, QStringLiteral("logo"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(item);
  item->setSelected(true);
  QApplication::processEvents();
  CHECK(std::as_const(document).active_layer_id() == layer_id);
  const auto bounds_before_missing = std::as_const(document).find_layer(layer_id)->bounds();
  CHECK(canvas->begin_free_transform());
  const auto controls_missing = canvas->transform_controls_state();
  CHECK(controls_missing.has_value());
  CHECK(canvas->set_transform_controls_state(controls_missing->reference_position, 50.0, 50.0, 0.0));
  QApplication::processEvents();
  canvas->finish_free_transform();
  QApplication::processEvents();
  {
    const auto* halved = std::as_const(document).find_layer(layer_id);
    CHECK(halved != nullptr);
    // The resampled fallback alpha-trims to the visible circle: radius 12 at 3x is a
    // 72 px disc, so half of it is 36 px (the vector render above kept the whole
    // 192 x 96 artwork rect).
    CHECK(bounds_before_missing.width == 192);
    CHECK(std::abs(halved->bounds().width - 36) <= 2 && std::abs(halved->bounds().height - 36) <= 2);
    CHECK(!halved->pixels().empty());
    CHECK(patchy::smart_object_lock_reason(*halved) == "external");
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("logo.svg")));
    CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("not found")));
  }
  CHECK(!canvas->begin_warp_transform());
  CHECK(!canvas->warp_transform_active());
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("not found")));
}

void ui_smart_object_photoshop_linked_capture_resolves_if_available() {
  const auto dir = QFileInfo(patchy::ui::to_qstring(patchy::test::local_psd_fixture_path("ps2026_linked/linked_svg.psd")))
                        .absolutePath();
  const auto psd_path = dir + QStringLiteral("/linked_svg.psd");
  const auto svg_path = dir + QStringLiteral("/logo.svg");
  if (!QFileInfo::exists(psd_path) || !QFileInfo::exists(svg_path)) {
    patchy::test::skip("optional fixture missing: " +
                       patchy::test::fixture_display_path(patchy::ui::to_filesystem_path(psd_path)) +
                       " (with logo.svg)");
  }
  const auto document = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(psd_path));
  const auto sources = linked_sources(document);
  CHECK(sources.size() == 1U);
  const auto resolved = patchy::ui::resolve_smart_object_external_path(*sources.front(), dir);
  CHECK(resolved.has_value() && QFileInfo(*resolved) == QFileInfo(svg_path));
  CHECK(!patchy::ui::smart_object_link_changed_on_disk(*sources.front(), QFileInfo(svg_path)));

  const auto parent = patchy::psd::DocumentIo::read_file(
      patchy::ui::to_filesystem_path(dir + QStringLiteral("/sub/linked_svg_parent.psd")));
  const auto parent_sources = linked_sources(parent);
  CHECK(parent_sources.size() == 1U);
  const auto parent_resolved =
      patchy::ui::resolve_smart_object_external_path(*parent_sources.front(), dir + QStringLiteral("/sub"));
  CHECK(parent_resolved.has_value() && QFileInfo(*parent_resolved) == QFileInfo(svg_path));

  // Photoshop's render against Patchy's vector render of the same link, for the flat
  // logo and for the folded one (edit.svg after the capture's update: gradients in
  // userSpaceOnUse units inside scaled and translated groups).
  const auto compare_render = [&](const QString& psd_name, const QString& svg_name, double minimum_width) {
    const auto capture_path = dir + QLatin1Char('/') + psd_name;
    const auto linked_path = dir + QLatin1Char('/') + svg_name;
    if (!QFileInfo::exists(capture_path) || !QFileInfo::exists(linked_path)) {
      std::cout << "  note: optional fixture missing: "
                << patchy::test::fixture_display_path(patchy::ui::to_filesystem_path(capture_path)) << '\n';
      return;
    }
    const auto capture = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(capture_path));
    const auto probe = patchy::ui::load_smart_object_file_probe(linked_path);
    CHECK(probe.has_value());
    bool compared = false;
    for (const auto* layer : linked_layers(capture)) {
      const auto placement = patchy::smart_object_placement_from_layer(*layer);
      CHECK(placement.has_value() && placement->placed_type == 1);
      if (placement->transform[2] - placement->transform[0] < minimum_width) {
        continue;
      }
      const auto vector_image = patchy::ui::render_smart_object_vector_contents(*probe, *placement);
      CHECK(vector_image.has_value());
      const auto bounds = layer->bounds();
      const auto& pixels = layer->pixels();
      CHECK(pixels.format().channels == 4);
      const int left = static_cast<int>(std::lround(placement->transform[0]));
      const int top = static_cast<int>(std::lround(placement->transform[1]));
      std::int64_t error = 0;
      for (int y = 0; y < bounds.height; ++y) {
        for (int x = 0; x < bounds.width; ++x) {
          const auto* px = pixels.pixel(x, y);
          const auto ours = vector_image->pixelColor(bounds.x + x - left, bounds.y + y - top);
          error += std::abs(static_cast<int>(px[3]) - ours.alpha());
          for (int channel = 0; channel < 3; ++channel) {
            const int theirs = px[channel];
            const int mine = channel == 0 ? ours.red() : channel == 1 ? ours.green() : ours.blue();
            error += std::abs(theirs - mine) * px[3] / 255;
          }
        }
      }
      // Two independent rasterizers: a level or two of edge antialiasing per pixel.
      CHECK(error < static_cast<std::int64_t>(bounds.width) * bounds.height * 3);
      compared = true;
    }
    CHECK(compared);
  };
  compare_render(QStringLiteral("linked_svg.psd"), QStringLiteral("logo.svg"), 100.0);
  compare_render(QStringLiteral("linked_svg_update.psd"), QStringLiteral("edit.svg"), 1000.0);
}

}  // namespace

std::vector<patchy::test::TestCase> smart_object_tests() {
  return {
      {"ui_cmyk_smart_object_content_edits_keep_native_saves", ui_cmyk_smart_object_content_edits_keep_native_saves},
      {"ui_layer_fx_and_smart_badges_stay_visible_in_narrow_panel",
       ui_layer_fx_and_smart_badges_stay_visible_in_narrow_panel},
      {"ui_layer_smart_object_badge_button_opens_contents", ui_layer_smart_object_badge_button_opens_contents},
      {"ui_layer_smart_object_badge_right_click_opens_smart_object_menu",
       ui_layer_smart_object_badge_right_click_opens_smart_object_menu},
      {"ui_layer_hidden_smart_object_badge_opens_contents", ui_layer_hidden_smart_object_badge_opens_contents},
      {"ui_layer_thumbnail_tooltip_names_smart_object_and_shape_layers",
       ui_layer_thumbnail_tooltip_names_smart_object_and_shape_layers},
      {"ui_smart_object_to_normal_layer_action_rasterizes", ui_smart_object_to_normal_layer_action_rasterizes},
      {"ui_smart_object_paint_prompt_rasterize_choice", ui_smart_object_paint_prompt_rasterize_choice},
      {"ui_smart_object_paint_prompt_edit_contents_choice", ui_smart_object_paint_prompt_edit_contents_choice},
      {"ui_smart_object_paint_prompt_cancel_choice", ui_smart_object_paint_prompt_cancel_choice},
      {"ui_smart_object_paint_prompt_locked_omits_edit_contents",
       ui_smart_object_paint_prompt_locked_omits_edit_contents},
      {"ui_layer_smart_object_badge_shows_linked_variant", ui_layer_smart_object_badge_shows_linked_variant},
      {"ui_layer_smart_object_badge_click_keeps_panel_scroll", ui_layer_smart_object_badge_click_keeps_panel_scroll},
      {"ui_smart_object_edit_contents_commit_rerenders_parent",
       ui_smart_object_edit_contents_commit_rerenders_parent},
      {"ui_smart_object_export_contents_writes_unicode_path_atomically",
       ui_smart_object_export_contents_writes_unicode_path_atomically},
      {"ui_smart_object_locked_refusal_and_parent_close_prompt",
       ui_smart_object_locked_refusal_and_parent_close_prompt},
      {"ui_smart_object_replace_contents_repoints_shared_layers",
       ui_smart_object_replace_contents_repoints_shared_layers},
      {"ui_smart_object_nested_contents_edit_commits_up_the_chain",
       ui_smart_object_nested_contents_edit_commits_up_the_chain},
      {"ui_smart_object_convert_composites_identically_and_undoes",
       ui_smart_object_convert_composites_identically_and_undoes},
      {"ui_smart_object_convert_keeps_masks_in_place", ui_smart_object_convert_keeps_masks_in_place},
      {"ui_smart_object_menu_states_follow_active_layer_kind",
       ui_smart_object_menu_states_follow_active_layer_kind},
      {"ui_smart_object_convert_nests_existing_smart_object", ui_smart_object_convert_nests_existing_smart_object},
      {"ui_smart_object_edit_commit_keeps_canvas_transparency",
       ui_smart_object_edit_commit_keeps_canvas_transparency},
      {"ui_smart_object_aseprite_animation_renders_first_frame", ui_smart_object_aseprite_animation_renders_first_frame},
      {"ui_smart_object_legacy_black_composite_decodes_transparent",
       ui_smart_object_legacy_black_composite_decodes_transparent},
      {"ui_smart_object_psbtest_repro_decodes_transparent_if_available",
       ui_smart_object_psbtest_repro_decodes_transparent_if_available},
      {"ui_smart_object_place_embedded_centers_and_fits", ui_smart_object_place_embedded_centers_and_fits},
      {"ui_smart_object_convert_to_layers_restores_layers_in_place",
       ui_smart_object_convert_to_layers_restores_layers_in_place},
      {"ui_smart_object_convert_to_layers_follows_scaled_placement",
       ui_smart_object_convert_to_layers_follows_scaled_placement},
      {"ui_smart_object_orphaned_source_is_not_written", ui_smart_object_orphaned_source_is_not_written},
      {"ui_smart_object_via_copy_diverges_and_transform_rerenders",
       ui_smart_object_via_copy_diverges_and_transform_rerenders},
      {"ui_smart_object_image_size_scales_placement_and_rerenders",
       ui_smart_object_image_size_scales_placement_and_rerenders},
      {"ui_smart_object_external_edit_from_disk_saves_and_refreshes_parent",
       ui_smart_object_external_edit_from_disk_saves_and_refreshes_parent},
      {"ui_smart_object_update_content_rereads_linked_file",
       ui_smart_object_update_content_rereads_linked_file},
      {"ui_smart_object_stale_linked_file_noticed_on_open",
       ui_smart_object_stale_linked_file_noticed_on_open},
      {"ui_smart_object_relink_and_embed_linked_work", ui_smart_object_relink_and_embed_linked_work},
      {"ui_smart_object_missing_linked_files_dialog_lists_and_relinks",
       ui_smart_object_missing_linked_files_dialog_lists_and_relinks},
      {"ui_smart_object_network_link_needs_an_allowed_server", ui_smart_object_network_link_needs_an_allowed_server},
      {"ui_smart_object_open_reports_a_link_on_a_server_that_is_not_allowed",
       ui_smart_object_open_reports_a_link_on_a_server_that_is_not_allowed},
      {"ui_unattended_open_skips_the_missing_links_dialog", ui_unattended_open_skips_the_missing_links_dialog},
      {"ui_smart_object_relink_remembers_folder_for_the_session",
       ui_smart_object_relink_remembers_folder_for_the_session},
      {"ui_timeline_audio_resolves_unicode_siblings_and_checks_network_trust",
       ui_timeline_audio_resolves_unicode_siblings_and_checks_network_trust},
      {"ui_smart_object_ag_psd_animation_timeline_reports_missing_link_if_available",
       ui_smart_object_ag_psd_animation_timeline_reports_missing_link_if_available},
      {"ui_smart_object_place_linked_links_the_file", ui_smart_object_place_linked_links_the_file},
      {"ui_smart_object_placed_svg_is_vector_contents", ui_smart_object_placed_svg_is_vector_contents},
      {"ui_linked_layer_transfers_keep_the_source_file", ui_linked_layer_transfers_keep_the_source_file},
      {"ui_smart_object_place_dialogs_remember_folder", ui_smart_object_place_dialogs_remember_folder},
      {"ui_smart_object_place_commands_take_several_files", ui_smart_object_place_commands_take_several_files},
      {"ui_smart_object_place_centers_on_selection", ui_smart_object_place_centers_on_selection},
      {"ui_smart_object_edit_in_default_app_reembeds_saves", ui_smart_object_edit_in_default_app_reembeds_saves},
      {"ui_smart_object_linked_svg_child_saves_vectors_without_warning",
       ui_smart_object_linked_svg_child_saves_vectors_without_warning},
      {"ui_script_smart_object_linked_round_trip_and_update",
       ui_script_smart_object_linked_round_trip_and_update},
      {"ui_script_smart_object_options_and_errors", ui_script_smart_object_options_and_errors},
      {"ui_smart_object_missing_linked_file_is_reported_and_relinks",
       ui_smart_object_missing_linked_file_is_reported_and_relinks},
      {"ui_script_smart_object_image_size_rerenders_linked_and_embedded",
       ui_script_smart_object_image_size_rerenders_linked_and_embedded},
      {"ui_script_smart_object_linked_raster_rerenders_from_full_resolution",
       ui_script_smart_object_linked_raster_rerenders_from_full_resolution},
      {"ui_script_smart_object_missing_linked_file_keeps_preview_on_image_size",
       ui_script_smart_object_missing_linked_file_keeps_preview_on_image_size},
      {"ui_smart_object_free_transform_and_warp_rerender_linked_svg",
       ui_smart_object_free_transform_and_warp_rerender_linked_svg},
      {"ui_smart_object_photoshop_linked_capture_resolves_if_available",
       ui_smart_object_photoshop_linked_capture_resolves_if_available},
  };
}
