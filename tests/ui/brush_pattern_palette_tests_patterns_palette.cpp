#include "ui/curved_slider.hpp"
#include <QClipboard>
#include <QScrollBar>

#include "ui/canvas_widget.hpp"
#include "core/pattern_presets.hpp"
#include "core/palette.hpp"
#include "core/palette_presets.hpp"
#include "ui/palette_panel.hpp"
#include "ui/pattern_library.hpp"
#include "ui/localization.hpp"
#include "ui/brush_tip_library.hpp"
#include "ui/brush_automation.hpp"
#include "ui/brush_tip_manager_dialog.hpp"
#include "ui/brush_tip_picker.hpp"
#include "ui/color_panel.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/fill_dialog.hpp"
#include "ui/layer_style_dialog.hpp"
#include "ui/shape_appearance_dialog.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/image_document_io.hpp"
#include "ui/image_save_options_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/app_settings.hpp"
#include "psd/pat_reader.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_patterns.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDataStream>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QMimeData>
#include <QMessageBox>
#include <QIODevice>
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QScrollArea>
#include <QSlider>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOptionComboBox>
#include <QStyleOptionSpinBox>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidget>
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
#include <thread>
#include <utility>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "brush_pattern_palette_test_support.hpp"

namespace {

using namespace patchy::test::ui;

void ui_brush_tip_paints_and_erases_with_bitmap_stamp() {
  clear_brush_tip_test_state();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);

  auto& library = window.brush_tip_library();
  const auto tip_id = library.add_tip(QStringLiteral("Test Bar"), make_bar_tip_image(), 0.25);
  CHECK(!tip_id.isEmpty());
  window.set_active_brush_tip(tip_id, false);
  CHECK(canvas->has_brush_tip());
  CHECK(canvas->brush_tip_id() == tip_id);

  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(220, 30, 40));
  canvas->set_brush_size(16);
  canvas->set_brush_softness(0);  // hard stamp: this test checks exact tip semantics
  const auto stamp_widget = canvas->widget_position_for_document_point(QPoint(100, 60));
  drag(*canvas, stamp_widget, stamp_widget);
  QApplication::processEvents();

  const auto document_color = [canvas](QPoint document_point) {
    const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
    return QColor(image.pixel(canvas->widget_position_for_document_point(document_point)));
  };

  // The bar tip paints a 16px-wide, 4px-tall band centered on the click; above/below stay white.
  CHECK(color_close(document_color(QPoint(100, 60)), QColor(220, 30, 40), 90));
  CHECK(color_close(document_color(QPoint(104, 60)), QColor(220, 30, 40), 90));
  CHECK(color_close(document_color(QPoint(100, 72)), QColor(255, 255, 255), 20));
  CHECK(color_close(document_color(QPoint(100, 48)), QColor(255, 255, 255), 20));

  // The eraser shares the bitmap tip: erasing at the same spot restores the white background.
  require_action_by_text(window, QStringLiteral("Eraser"))->trigger();
  canvas->set_brush_size(16);
  canvas->set_brush_softness(0);
  drag(*canvas, stamp_widget, stamp_widget);
  QApplication::processEvents();
  CHECK(color_close(document_color(QPoint(100, 60)), QColor(255, 255, 255), 20));
  save_widget_artifact("ui_brush_tip_stamp_and_erase", *canvas);
}

void ui_brush_tip_abr_import_populates_library_and_picker() {
  clear_brush_tip_test_state();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);

  auto& library = window.brush_tip_library();
  QString error;
  QStringList warnings;
  const auto fixture =
      QString::fromStdString(patchy::test::committed_abr_fixture_path("myer-settlement-brushes.abr").string());
  const auto first_id = library.import_abr(fixture, error, warnings);
  CHECK(!first_id.isEmpty());
  CHECK(error.isEmpty());
  CHECK(warnings.isEmpty());
  CHECK(library.entries().size() == 148);
  const auto* first_entry = library.find_entry(first_id);
  CHECK(first_entry != nullptr);
  CHECK(first_entry->name == QStringLiteral("Individual Tree 001"));
  CHECK(first_entry->size == QSize(36, 36));
  CHECK(!first_entry->thumbnail.isNull());

  window.set_active_brush_tip(first_id, false);
  CHECK(canvas->has_brush_tip());
  CHECK(canvas->brush_tip_id() == first_id);
  auto* picker = window.findChild<patchy::ui::BrushTipPicker*>(QStringLiteral("brushTipPicker"));
  CHECK(picker != nullptr);
  CHECK(picker->current_tip_id() == first_id);

  // Painting with the imported tip marks the canvas (tree silhouette, not a round blob).
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(20, 20, 20));
  canvas->set_brush_size(64);
  const auto stamp_widget = canvas->widget_position_for_document_point(QPoint(200, 150));
  drag(*canvas, stamp_widget, stamp_widget);
  QApplication::processEvents();
  const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
  int dark_samples = 0;
  int total_samples = 0;
  for (int y = 110; y <= 190; ++y) {
    for (int x = 160; x <= 240; ++x) {
      const auto widget_point = canvas->widget_position_for_document_point(QPoint(x, y));
      if (!image.rect().contains(widget_point)) {
        continue;
      }
      ++total_samples;
      if (QColor(image.pixel(widget_point)).lightness() < 128) {
        ++dark_samples;
      }
    }
  }
  CHECK(total_samples > 0);
  CHECK(dark_samples > 100);               // the stamp landed
  CHECK(dark_samples < total_samples / 2); // and it is sparse, unlike a filled round dab
  save_widget_artifact("ui_brush_tip_abr_import_stamp", *canvas);

  // Removing the active tip falls back to the procedural round brush.
  CHECK(library.remove_tip(first_id));
  QApplication::processEvents();
  CHECK(!canvas->has_brush_tip());
  CHECK(picker->current_tip_id() == patchy::ui::builtin_round_brush_tip_id());
}

void ui_brush_tip_define_from_image_uses_inverted_luminance() {
  clear_brush_tip_test_state();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);

  // Paint a black blob on the white document, then capture it as a tip: dark pixels must become
  // coverage, white background must stay clear.
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(0, 0, 0));
  canvas->set_brush_size(40);
  const auto blob_widget = canvas->widget_position_for_document_point(QPoint(512, 384));
  drag(*canvas, blob_widget, blob_widget);
  QApplication::processEvents();

  const auto mask = window.capture_brush_tip_define_source();
  CHECK(!mask.isNull());
  CHECK(mask.size() == QSize(1024, 768));  // no selection: the whole document
  const auto gray = mask.convertToFormat(QImage::Format_Grayscale8);
  CHECK(gray.pixelColor(512, 384).red() > 200);  // blob center = strong coverage
  CHECK(gray.pixelColor(50, 50).red() == 0);     // white background = no coverage

  auto& library = window.brush_tip_library();
  const auto tip_id = library.add_tip(QStringLiteral("Defined Blob"), mask, 0.25);
  CHECK(!tip_id.isEmpty());
  const auto* entry = library.find_entry(tip_id);
  CHECK(entry != nullptr);
  // The stored tip is cropped to the blob, far smaller than the full document.
  CHECK(entry->size.width() < 80);
  CHECK(entry->size.height() < 80);
  CHECK(entry->size.width() >= 30);
}

void ui_brush_tip_softness_feathers_stroke_and_size_reaches_1024() {
  clear_brush_tip_test_state();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);

  // The options-bar size controls must allow the full configured brush-size range.
  auto* size_spin = window.findChild<QSpinBox*>(QStringLiteral("brushSizeSpin"));
  auto* size_slider = window.findChild<QSlider*>(QStringLiteral("brushSizeSlider"));
  CHECK(size_spin != nullptr && size_spin->maximum() == patchy::ui::kMaxBrushSize);
  CHECK(size_slider != nullptr && size_slider->maximum() == patchy::ui::kCurvedSliderPositions);
  size_spin->setValue(patchy::ui::kMaxBrushSize);
  CHECK(canvas->brush_size() == patchy::ui::kMaxBrushSize);
  CHECK(size_slider->value() == patchy::ui::kCurvedSliderPositions);
  CHECK(patchy::ui::slider_value(*size_slider) == patchy::ui::kMaxBrushSize);
  size_spin->setValue(32);

  auto& library = window.brush_tip_library();
  const auto square = [] {
    QImage mask(16, 16, QImage::Format_Grayscale8);
    mask.fill(255);
    return mask;
  }();
  const auto tip_id = library.add_tip(QStringLiteral("Solid"), square, 0.25);
  CHECK(!tip_id.isEmpty());
  window.set_active_brush_tip(tip_id, false);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(0, 0, 0));
  canvas->set_brush_size(32);

  const auto document_color = [canvas](QPoint document_point) {
    const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
    return QColor(image.pixel(canvas->widget_position_for_document_point(document_point)));
  };

  // Hard stamp: 8px outside the 32px square's edge stays white.
  canvas->set_brush_softness(0);
  const auto hard_center = canvas->widget_position_for_document_point(QPoint(100, 100));
  drag(*canvas, hard_center, hard_center);
  QApplication::processEvents();
  CHECK(color_close(document_color(QPoint(100, 100)), QColor(0, 0, 0), 60));
  CHECK(color_close(document_color(QPoint(124, 100)), QColor(255, 255, 255), 12));

  // Soft stamp elsewhere: mid-feather now carries gray coverage instead of a hard edge.
  canvas->set_brush_softness(100);
  const auto soft_center = canvas->widget_position_for_document_point(QPoint(300, 100));
  drag(*canvas, soft_center, soft_center);
  QApplication::processEvents();
  CHECK(color_close(document_color(QPoint(300, 100)), QColor(0, 0, 0), 60));
  const auto feathered = document_color(QPoint(318, 100));
  CHECK(feathered.lightness() > 40 && feathered.lightness() < 245);
  clear_brush_tip_test_state();
}

std::vector<std::uint8_t> collect_document_pixel_bytes(const patchy::Document& document) {
  std::vector<std::uint8_t> bytes;
  const std::function<void(const std::vector<patchy::Layer>&)> walk = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      if (layer.kind() == patchy::LayerKind::Group) {
        walk(layer.children());
        continue;
      }
      const auto& pixels = layer.pixels();
      const auto channels = pixels.format().channels;
      for (std::int32_t y = 0; y < pixels.height(); ++y) {
        for (std::int32_t x = 0; x < pixels.width(); ++x) {
          const auto* px = pixels.pixel(x, y);
          for (std::uint16_t channel = 0; channel < channels; ++channel) {
            bytes.push_back(px[channel]);
          }
        }
      }
    }
  };
  walk(document.layers());
  return bytes;
}

void ui_palette_panel_click_sets_foreground_and_chip_tracks_mode() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette_revision = 901;
  document.palette_editing() = editing;
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();

  auto* grid = window.findChild<QWidget*>(QStringLiteral("paletteSwatchGrid"));
  CHECK(grid != nullptr);
  CHECK(grid->isVisibleTo(grid->parentWidget()));

  // Cell 2 center: 12 cells per row, 18px cells with a 2px gap.
  const QPoint cell(2 * 20 + 9, 9);
  send_mouse(*grid, QEvent::MouseButtonPress, cell, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto expected = preset->colors[2];
  CHECK(canvas->primary_color() == QColor(expected.red, expected.green, expected.blue));

  auto* chip = window.findChild<QToolButton*>(QStringLiteral("paletteModeChip"));
  CHECK(chip != nullptr);
  CHECK(!chip->isHidden());
  CHECK(chip->text().contains(QStringLiteral("16")));
  CHECK(require_action_by_text(window, QStringLiteral("Snap Image to Palette"))->isEnabled());

  // Artifact from a standalone panel: the docked one can be squeezed flat by the
  // other right-area docks on the small offscreen screen.
  patchy::ui::PalettePanel standalone_panel;
  standalone_panel.set_palette(std::vector<patchy::RgbColor>(preset->colors.begin(), preset->colors.end()), true);
  standalone_panel.resize(standalone_panel.sizeHint().expandedTo(QSize(260, 200)));
  save_widget_artifact("ui_palette_panel", standalone_panel);

  // Leaving palette mode hides the chip and disables the snap commands. The
  // white background is off the PICO-8 palette, so the keep-look prompt
  // appears; restore the original colors to keep this test about the chip.
  QTimer::singleShot(0, guarded([&] {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("convertToRgbKeepLookMessageBox")));
    CHECK(box != nullptr);
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QMessageBox::DestructiveRole) {
        button->click();
        return;
      }
    }
    CHECK(false);
  }));
  require_action_by_text(window, QStringLiteral("RGB Color"))->trigger();
  QApplication::processEvents();
  CHECK(!document.palette_editing().has_value());
  CHECK(chip->isHidden());
  CHECK(!require_action_by_text(window, QStringLiteral("Snap Image to Palette"))->isEnabled());
  // The palette stays attached for a lossless round trip back to indexed mode.
  CHECK(document.indexed_palette().has_value());
  CHECK(document.indexed_palette()->colors.size() == 16);
}

// Menu-command edits (Layer > Fill, Edit > Stroke, Cut, Clear) build their EditOptions in
// MainWindow, not in the canvas tool factory; in palette mode they must snap like a tool
// edit does. An off-palette foreground filled through the menu lands on its nearest
// palette color.
void ui_palette_mode_menu_fill_snaps_to_palette() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors = {patchy::RgbColor{0, 0, 0}, patchy::RgbColor{255, 255, 255},
                            patchy::RgbColor{255, 0, 0}};
  editing.palette_revision = 902;
  document.palette_editing() = editing;
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();

  canvas->set_primary_color(QColor(200, 30, 20));
  require_action(window, "layerFillForegroundAction")->trigger();
  QApplication::processEvents();
  const auto active = document.active_layer_id();
  CHECK(active.has_value());
  if (!active.has_value()) {
    return;
  }
  const auto* layer = std::as_const(document).find_layer(*active);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto bounds = layer->bounds();
  const auto x = document.width() / 2 - bounds.x;
  const auto y = document.height() / 2 - bounds.y;
  const auto* px = layer->pixels().pixel(x, y);
  CHECK(px[0] == 255 && px[1] == 0 && px[2] == 0 && px[3] == 255);
}

void ui_palette_panel_scrolls_large_palette_in_place() {
  // The swatch grid reports its full height as a hard minimum, so a 256-color
  // palette (22 rows) must scroll inside the panel's scroll well instead of
  // inflating the panel's own minimum height.
  patchy::ui::PalettePanel panel;
  std::vector<patchy::RgbColor> colors;
  for (int index = 0; index < 256; ++index) {
    colors.push_back(patchy::RgbColor{static_cast<std::uint8_t>(index),
                                      static_cast<std::uint8_t>(255 - index),
                                      static_cast<std::uint8_t>(index / 2)});
  }
  panel.set_palette(colors, true);
  panel.resize(260, 300);
  panel.show();
  QApplication::processEvents();

  auto* scroll = panel.findChild<QScrollArea*>(QStringLiteral("paletteScrollArea"));
  auto* grid = panel.findChild<QWidget*>(QStringLiteral("paletteSwatchGrid"));
  auto* empty_hint = panel.findChild<QLabel*>(QStringLiteral("paletteEmptyHint"));
  CHECK(scroll != nullptr);
  CHECK(grid != nullptr);
  CHECK(empty_hint != nullptr);
  CHECK(scroll->isVisibleTo(&panel));
  CHECK(!empty_hint->isVisibleTo(&panel));
  CHECK(panel.minimumSizeHint().height() <= 300);
  CHECK(grid->height() > scroll->viewport()->height());
  CHECK(scroll->verticalScrollBar()->maximum() > 0);

  panel.set_palette({}, false);
  QApplication::processEvents();
  CHECK(!scroll->isVisibleTo(&panel));
  CHECK(empty_hint->isVisibleTo(&panel));
}

void ui_convert_to_indexed_dialog_converts_and_undoes() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Paint an off-palette red blob first so the conversion has real work to do.
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(203, 47, 58));
  canvas->set_brush_size(30);
  canvas->set_brush_softness(100);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(60, 60)),
       canvas->widget_position_for_document_point(QPoint(180, 90)));
  QApplication::processEvents();

  const auto rgb_bytes = collect_document_pixel_bytes(document);

  const std::function<void(int)> drive_dialog = [&](int attempts) {
    QTimer::singleShot(0, guarded([&, attempts] {
      auto* dialog = find_top_level_dialog(QStringLiteral("paletteConvertDialog"));
      if (dialog == nullptr) {
        if (attempts > 0) {
          drive_dialog(attempts - 1);
        }
        return;
      }
      auto* source = dialog->findChild<QComboBox*>(QStringLiteral("paletteConvertSourceCombo"));
      CHECK(source != nullptr);
      // The document has no palette yet, so "Current palette" is unavailable: it says why,
      // and in the open list it reads as disabled (its text dimmer than an enabled row's),
      // not as a row that looks pickable but ignores clicks. The offscreen platform paints the
      // list through QComboMenuDelegate, which dims disabled rows by itself; the native styles
      // use QComboBoxDelegate, which needs the theme's `QComboBox QAbstractItemView::item:disabled`
      // rule, so PATCHY_UI_TEST_PLATFORM=windows is the run that catches a regression there.
      const auto current_row = source->findText(QStringLiteral("Current palette"));
      CHECK(current_row >= 0);
      if (auto* model = qobject_cast<QStandardItemModel*>(source->model()); model != nullptr && current_row >= 0) {
        CHECK(!model->item(current_row)->isEnabled());
        CHECK(model->item(current_row)->toolTip().contains(QStringLiteral("Palette panel")));
      }
      source->showPopup();
      QApplication::processEvents();
      if (auto* view = source->view(); view != nullptr && current_row >= 1) {
        const auto shot = view->viewport()->grab().toImage();
        const qreal scale = shot.devicePixelRatio();
        // The strongest text contrast in a row: how far its most distinct pixel lies from the
        // row's background color (the pixel at the row's left edge).
        const auto text_contrast = [&](int row) {
          const auto rect = view->visualRect(source->model()->index(row, 0));
          const QPoint origin(static_cast<int>(rect.left() * scale) + 1, static_cast<int>(rect.center().y() * scale));
          const auto background = shot.pixelColor(origin);
          int best = 0;
          for (int y = static_cast<int>(rect.top() * scale); y < static_cast<int>(rect.bottom() * scale); ++y) {
            for (int x = static_cast<int>(rect.left() * scale); x < static_cast<int>(rect.right() * scale); ++x) {
              const auto c = shot.pixelColor(x, y);
              best = std::max(best, std::abs(c.red() - background.red()) + std::abs(c.green() - background.green()) +
                                        std::abs(c.blue() - background.blue()));
            }
          }
          return best;
        };
        const int enabled_contrast = text_contrast(current_row - 1);   // "Exact image colors"
        const int disabled_contrast = text_contrast(current_row);       // "Current palette"
        CHECK(disabled_contrast < enabled_contrast * 3 / 4);
      }
      source->hidePopup();
      const auto pico8_row = source->findText(QStringLiteral("PICO-8"));
      CHECK(pico8_row >= 0);
      source->setCurrentIndex(pico8_row);
      // The spin boxes must show the large - / + dialog buttons (24px), not the
      // native micro arrows (the dialog_spinbox_button_style convention).
      auto* colors_spin = dialog->findChild<QSpinBox*>(QStringLiteral("paletteConvertColorsSpin"));
      CHECK(colors_spin != nullptr);
      QStyleOptionSpinBox spin_option;
      spin_option.initFrom(colors_spin);
      const auto up_rect = colors_spin->style()->subControlRect(QStyle::CC_SpinBox, &spin_option,
                                                                QStyle::SC_SpinBoxUp, colors_spin);
      CHECK(up_rect.width() >= 20);
      CHECK(up_rect.height() >= 20);
      save_widget_artifact("ui_palette_convert_dialog", *dialog);
      auto* buttons = dialog->findChild<QDialogButtonBox*>();
      CHECK(buttons != nullptr);
      buttons->button(QDialogButtonBox::Ok)->click();
    }));
  };
  drive_dialog(5);
  require_action_by_text(window, QStringLiteral("Indexed (Palette)..."))->trigger();
  QApplication::processEvents();

  CHECK(document.palette_editing().has_value());
  CHECK(document.palette_editing()->palette.colors.size() == 16);
  patchy::PaletteLut lut;
  lut.build(document.palette_editing()->palette.colors);
  for (const auto& layer : document.layers()) {
    if (layer.kind() == patchy::LayerKind::Group || layer.kind() == patchy::LayerKind::Adjustment) {
      continue;
    }
    CHECK(patchy::pixels_are_palette_clean(layer.pixels(), lut));
  }
  CHECK(require_action_by_text(window, QStringLiteral("Indexed (Palette)..."))->isChecked());

  // One undo restores both the RGB pixels and the mode flag.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(!document.palette_editing().has_value());
  CHECK(collect_document_pixel_bytes(document) == rgb_bytes);
  CHECK(require_action_by_text(window, QStringLiteral("RGB Color"))->isChecked());

  require_action_by_text(window, QStringLiteral("Redo"))->trigger();
  QApplication::processEvents();
  CHECK(document.palette_editing().has_value());
  save_widget_artifact("ui_palette_convert", *canvas);
}

void ui_indexed_bmp_open_adopts_palette() {
  SettingsValueRestorer policy_restorer(QStringLiteral("imports/adoptIndexedPalette"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("imports/adoptIndexedPalette"), QStringLiteral("always"));
  }

  // A 4-color indexed BMP written through Patchy's own writer.
  patchy::Document source(8, 8, patchy::PixelFormat::rgb8());
  patchy::PixelBuffer pixels(8, 8, patchy::PixelFormat::rgb8());
  const std::array<patchy::RgbColor, 4> colors = {{{0, 0, 0}, {255, 255, 255}, {200, 30, 40}, {40, 60, 200}}};
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      const auto& color = colors[static_cast<std::size_t>((x / 2 + y / 2) % 4)];
      auto* px = pixels.pixel(x, y);
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
    }
  }
  source.add_pixel_layer("Art", std::move(pixels));
  std::filesystem::create_directories("test-artifacts");
  const auto path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("ui_palette_adopt_source.bmp")))
          .absoluteFilePath();
  patchy::bmp::WriteOptions options;
  options.encoding = patchy::bmp::BmpEncoding::Indexed4;
  options.palette_mode = patchy::bmp::BmpPaletteMode::Quantize;
  patchy::bmp::DocumentIo::write_file(source, std::filesystem::path(path.toStdWString()), options);

  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.palette_editing().has_value());
  CHECK(document.palette_editing()->palette.colors.size() == 4);
  auto* chip = window.findChild<QToolButton*>(QStringLiteral("paletteModeChip"));
  CHECK(chip != nullptr);
  CHECK(!chip->isHidden());
}

void ui_indexed_tga_open_adopts_palette() {
  SettingsValueRestorer policy_restorer(QStringLiteral("imports/adoptIndexedPalette"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("imports/adoptIndexedPalette"), QStringLiteral("always"));
  }

  // A 4-color indexed TGA written through Patchy's own palette-mode writer.
  patchy::Document source(8, 8, patchy::PixelFormat::rgb8());
  const std::array<patchy::RgbColor, 4> colors = {{{0, 0, 0}, {255, 255, 255}, {200, 30, 40}, {40, 60, 200}}};
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(colors.begin(), colors.end());
  editing.palette_revision = 1;
  source.palette_editing() = editing;
  patchy::PixelBuffer pixels(8, 8, patchy::PixelFormat::rgb8());
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      const auto& color = colors[static_cast<std::size_t>((x / 2 + y / 2) % 4)];
      auto* px = pixels.pixel(x, y);
      px[0] = color.red;
      px[1] = color.green;
      px[2] = color.blue;
    }
  }
  source.add_pixel_layer("Art", std::move(pixels));
  std::filesystem::create_directories("test-artifacts");
  const auto path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("ui_palette_adopt_source.tga")))
          .absoluteFilePath();
  patchy::tga::DocumentIo::write_file(source, std::filesystem::path(path.toStdWString()));

  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.palette_editing().has_value());
  CHECK(document.palette_editing()->palette.colors.size() == 4);
  const auto* corner = document.layers().front().pixels().pixel(0, 0);
  CHECK(corner[0] == 0);
  const auto* red = document.layers().front().pixels().pixel(4, 0);
  CHECK(red[0] == 200);
}

void ui_palette_mode_bmp_save_defaults_to_exact_indexed() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // No palette mode: the helper returns the stored defaults untouched.
  const auto stored = patchy::ui::load_image_save_option_defaults();
  const auto plain = patchy::ui::MainWindowTestAccess::image_save_defaults(window);
  CHECK(plain.bmp_encoding == stored.bmp_encoding);
  CHECK(plain.bmp_palette_mode == stored.bmp_palette_mode);

  // A 4-color palette defaults to 2-bit exact indexed.
  const auto* gameboy = patchy::find_builtin_palette_preset("gameboy");
  CHECK(gameboy != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(gameboy->colors.begin(), gameboy->colors.end());
  editing.palette_revision = 1;
  document.palette_editing() = editing;
  auto defaults = patchy::ui::MainWindowTestAccess::image_save_defaults(window);
  CHECK(defaults.bmp_encoding == patchy::bmp::BmpEncoding::Indexed2);
  CHECK(defaults.bmp_palette_mode == patchy::bmp::BmpPaletteMode::Exact);

  // A 54-color palette defaults to 8-bit exact indexed.
  const auto* nes = patchy::find_builtin_palette_preset("nes");
  CHECK(nes != nullptr);
  document.palette_editing()->palette.colors.assign(nes->colors.begin(), nes->colors.end());
  document.palette_editing()->palette_revision = 2;
  defaults = patchy::ui::MainWindowTestAccess::image_save_defaults(window);
  CHECK(defaults.bmp_encoding == patchy::bmp::BmpEncoding::Indexed8);
  CHECK(defaults.bmp_palette_mode == patchy::bmp::BmpPaletteMode::Exact);
}

void ui_preferences_indexed_open_policy_persists() {
  SettingsValueRestorer policy_restorer(QStringLiteral("imports/adoptIndexedPalette"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("imports/adoptIndexedPalette"), QStringLiteral("always"));
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("preferencesIndexedOpenCombo"));
    CHECK(combo != nullptr);
    CHECK(combo->currentData().toString() == QStringLiteral("always"));
    const auto ask_index = combo->findData(QStringLiteral("ask"));
    CHECK(ask_index >= 0);
    combo->setCurrentIndex(ask_index);
    saw_dialog = true;
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);

  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("imports/adoptIndexedPalette")).toString() == QStringLiteral("ask"));
}

void ui_palette_panel_swap_copy_paste_and_index_readout() {
  patchy::ui::MainWindow window;
  show_window(window);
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
  auto* count_label = window.findChild<QLabel*>(QStringLiteral("paletteCountLabel"));
  CHECK(count_label != nullptr);
  const auto cell_center = [](int index) { return QPoint((index % 12) * 20 + 9, (index / 12) * 20 + 9); };

  // Clicking a swatch reports its index in the panel readout.
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(2), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(2), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(count_label->text().contains(QStringLiteral("Index 2")));
  const auto original_2 = preset->colors[2];
  const auto original_5 = preset->colors[5];

  // Dragging swatch 2 onto swatch 5 swaps the colors; the selection follows the
  // dragged color to its new index.
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(2), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseMove, cell_center(3), Qt::NoButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseMove, cell_center(5), Qt::NoButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(5), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto& swapped = document.palette_editing()->palette.colors;
  CHECK(patchy::palette_color_key(swapped[2]) == patchy::palette_color_key(original_5));
  CHECK(patchy::palette_color_key(swapped[5]) == patchy::palette_color_key(original_2));
  CHECK(count_label->text().contains(QStringLiteral("Index 5")));

  // Edit > Copy acts on the swatch while focus is inside the panel.
  grid->setFocus();
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Copy"))->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() ==
        QColor(original_2.red, original_2.green, original_2.blue).name());

  // Edit > Paste writes a hex clipboard color into the selected swatch, undoably.
  QApplication::clipboard()->setText(QStringLiteral("#123456"));
  require_action_by_text(window, QStringLiteral("Paste"))->trigger();
  QApplication::processEvents();
  CHECK(patchy::palette_color_key(document.palette_editing()->palette.colors[5]) == 0x123456U);
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(patchy::palette_color_key(document.palette_editing()->palette.colors[5]) ==
        patchy::palette_color_key(original_2));

  // Duplicate colors flag the readout: identical entries cannot be told apart in
  // the artwork, so exports use the first matching index.
  CHECK(!count_label->text().contains(QStringLiteral("duplicates")));
  document.palette_editing()->palette.colors[1] = document.palette_editing()->palette.colors[0];
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  CHECK(count_label->text().contains(QStringLiteral("duplicates")));
}

void ui_color_picker_palette_dropdown_tracks_mode_and_choice() {
  ensure_artifact_dir();
  SettingsValueRestorer choice_restorer(QStringLiteral("palettes/lastPaletteChoice"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("palettes/lastPaletteChoice"));
  }

  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* foreground = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  CHECK(foreground != nullptr);

  // No palette mode and no remembered choice: the picker opens on Basic colors
  // with the Current-palette row disabled (nothing attached).
  foreground->click();
  QApplication::processEvents();
  auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr);
  auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"));
  CHECK(combo != nullptr);
  CHECK(combo->currentData().toString() == QStringLiteral("basic"));
  auto* model = qobject_cast<QStandardItemModel*>(combo->model());
  CHECK(model != nullptr);
  CHECK(!model->item(1)->isEnabled());
  // Basic colors open as the full eight columns at the picker's default size, with
  // no scroll bar: the gutter (issue 137) must never cost the eighth column.
  auto* grid_at_open = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  CHECK(grid_at_open != nullptr);
  if (grid_at_open != nullptr) {
    CHECK(grid_at_open->property("paletteColumns").toInt() == 8);
  }

  // The big built-in palettes are present with their full color counts.
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  CHECK(grid != nullptr);
  const auto vga_row = combo->findData(QStringLiteral("vga256"));
  CHECK(vga_row >= 0);
  combo->setCurrentIndex(vga_row);
  QApplication::processEvents();
  CHECK(grid->property("paletteColorCount").toInt() == 246);
  // The grid keeps a gutter free of the scroll bar beside it (GitHub issue 137).
  {
    const auto gap = grid->property("paletteCellGap").toInt();
    const auto cell = grid->property("paletteCellSize").toInt() + gap;
    const auto columns = grid->property("paletteColumns").toInt();
    CHECK(columns * cell - gap <= grid->width() - 4);
  }
  const auto dink_row = combo->findData(QStringLiteral("dink"));
  CHECK(dink_row >= 0);
  combo->setCurrentIndex(dink_row);
  QApplication::processEvents();
  CHECK(grid->property("paletteColorCount").toInt() == 256);

  // Choosing a preset shows its swatches, a swatch click picks that color, and
  // the choice is remembered (shared with the Palette panel's preset menu).
  const auto pico8_row = combo->findData(QStringLiteral("pico8"));
  CHECK(pico8_row >= 0);
  combo->setCurrentIndex(pico8_row);
  QApplication::processEvents();
  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  CHECK(grid->property("paletteColorCount").toInt() == static_cast<int>(preset->colors.size()));
  const auto cell = grid->property("paletteCellSize").toInt() + grid->property("paletteCellGap").toInt();
  const auto columns = grid->property("paletteColumns").toInt();
  CHECK(cell > 0);
  CHECK(columns >= 2);
  const auto cell_center = [cell, columns](int index) {
    return QPoint((index % columns) * cell + 5, (index / columns) * cell + 5);
  };
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(1), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(1), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const auto expected_preset = preset->colors[1];
  CHECK(canvas->primary_color() == QColor(expected_preset.red, expected_preset.green, expected_preset.blue));
  {
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("palettes/lastPaletteChoice")).toString() == QStringLiteral("pico8"));
  }

  // Palette mode turning on switches the open picker to the current palette and
  // enables the row; a swatch click picks from the document palette.
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors = {patchy::RgbColor{10, 20, 30}, patchy::RgbColor{200, 100, 50},
                            patchy::RgbColor{240, 240, 240}};
  // Far above anything MainWindow::next_palette_revision() hands out during a
  // test run: the paste below edits the palette through the real hook, and a
  // colliding hand-set revision would leave the canvas LUT cache stale.
  editing.palette_revision = 0xFEED0001ULL;
  document.palette_editing() = editing;
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  CHECK(combo->currentData().toString() == QStringLiteral("current"));
  CHECK(model->item(1)->isEnabled());
  CHECK(grid->property("paletteColorCount").toInt() == 3);
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(1), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(1), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->primary_color() == QColor(200, 100, 50));

  // Pasting into the selected cell edits the document palette entry, undoably
  // (the picker routes through MainWindow's apply_palette_entry_color hook).
  CHECK(grid->property("paletteSelectedIndex").toInt() == 1);
  grid->setFocus();
  QApplication::processEvents();
  QApplication::clipboard()->setText(QStringLiteral("#0F4C81"));
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(document.palette_editing().has_value());
  CHECK(patchy::palette_color_key(document.palette_editing()->palette.colors[1]) == 0x0F4C81U);
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(picker != nullptr);
  CHECK(picker->currentColor() == QColor(0x0F, 0x4C, 0x81));
  CHECK(canvas->primary_color() == QColor(0x0F, 0x4C, 0x81));
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(patchy::palette_color_key(document.palette_editing()->palette.colors[1]) == 0xC86432U);
  save_widget_artifact("ui_color_picker_palette_dropdown", *dialog);

  // The mode switch never overwrites the remembered choice: a fresh picker
  // outside palette mode re-opens on the remembered preset.
  dialog->close();
  QApplication::processEvents();
  document.palette_editing().reset();
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  foreground->click();
  QApplication::processEvents();
  dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr);
  combo = dialog->findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"));
  CHECK(combo != nullptr);
  CHECK(combo->currentData().toString() == QStringLiteral("pico8"));
  dialog->close();
  QApplication::processEvents();
}

void ui_palette_panel_copy_hex_and_updates_open_picker() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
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
  auto* copy_button = window.findChild<QToolButton*>(QStringLiteral("paletteCopyHexButton"));
  CHECK(copy_button != nullptr);
  const auto cell_center = [](int index) { return QPoint((index % 12) * 20 + 9, (index / 12) * 20 + 9); };

  // The readout's Copy button copies the selected swatch's hex code.
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(2), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(2), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(copy_button->isEnabled());
  QApplication::clipboard()->setText(QString());
  copy_button->click();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() ==
        QColor(preset->colors[2].red, preset->colors[2].green, preset->colors[2].blue).name());

  // Clicking a swatch while a transient request picker is open (the layer-style
  // "Choose color" shape) pushes the color into the picker and fires its live
  // callback, so the requesting dialog updates too.
  QColor live_color;
  bool drove_picker = false;
  QTimer::singleShot(0, guarded([&] {
    auto* request_dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
    CHECK(request_dialog != nullptr);
    send_mouse(*grid, QEvent::MouseButtonPress, cell_center(5), Qt::LeftButton, Qt::LeftButton);
    send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(5), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    auto* picker =
        request_dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
    CHECK(picker != nullptr);
    const QColor expected(preset->colors[5].red, preset->colors[5].green, preset->colors[5].blue);
    CHECK(picker->currentColor() == expected);
    CHECK(live_color == expected);
    drove_picker = true;
    request_dialog->reject();
  }));
  const auto result = patchy::ui::request_patchy_color(&window, QColor(1, 2, 3), QStringLiteral("Overlay Color"),
                                                       [&live_color](QColor color) { live_color = color; });
  CHECK(drove_picker);
  CHECK(!result.has_value());

  // The persistent Foreground color panel mirrors palette clicks as well.
  auto* foreground = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  CHECK(foreground != nullptr);
  foreground->click();
  QApplication::processEvents();
  auto* panel_dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(panel_dialog != nullptr);
  auto* panel_picker =
      panel_dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(panel_picker != nullptr);
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(7), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(7), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  const QColor expected_panel(preset->colors[7].red, preset->colors[7].green, preset->colors[7].blue);
  CHECK(panel_picker->currentColor() == expected_panel);
  CHECK(canvas->primary_color() == expected_panel);
  panel_dialog->close();
  QApplication::processEvents();

  // The Text Color panel with no session open: a swatch click recolors the selected text
  // layer, exactly as picking in the panel itself does (GitHub issue 61).
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint text_document_point(96, 96);
  const auto text_widget_point = canvas->widget_position_for_document_point(text_document_point);
  send_mouse(*canvas, QEvent::MouseButtonPress, text_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, text_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  editor->insertPlainText(QStringLiteral("Swatch"));
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  const auto active_text_layer = std::as_const(document).active_layer_id();
  CHECK(active_text_layer.has_value());
  const auto text_layer_id = active_text_layer.value_or(0);

  const QColor swatch_color(preset->colors[8].red, preset->colors[8].green, preset->colors[8].blue);
  const auto layer_has_swatch_ink = [&document, text_layer_id, swatch_color] {
    const auto* layer = std::as_const(document).find_layer(text_layer_id);
    CHECK(layer != nullptr);
    if (layer == nullptr) {
      return false;
    }
    const auto& pixels = layer->pixels();
    for (int y = 0; y < pixels.height(); ++y) {
      for (int x = 0; x < pixels.width(); ++x) {
        const auto pixel = pixels.pixel(x, y);
        if (pixel[3] == 255 && pixel[0] == swatch_color.red() && pixel[1] == swatch_color.green() &&
            pixel[2] == swatch_color.blue()) {
          return true;
        }
      }
    }
    return false;
  };
  CHECK(!layer_has_swatch_ink());

  auto* text_color = window.findChild<QToolButton*>(QStringLiteral("textColorButton"));
  CHECK(text_color != nullptr);
  text_color->click();
  QApplication::processEvents();
  auto* text_panel = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(text_panel != nullptr);
  const auto undo_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(8), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(8), Qt::LeftButton, Qt::NoButton);
  process_events_for(400);  // the no-session apply waits for the picker to settle
  CHECK(layer_has_swatch_ink());
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth + 1);
  text_panel->close();
  QApplication::processEvents();

  // Panel closed: a swatch click with the Type tool still recolors the selected text layer,
  // and a click with another tool leaves it alone.
  const auto ink_count = [&document, text_layer_id](QColor color) {
    const auto* layer = std::as_const(document).find_layer(text_layer_id);
    int count = 0;
    if (layer != nullptr) {
      const auto& pixels = layer->pixels();
      for (int y = 0; y < pixels.height(); ++y) {
        for (int x = 0; x < pixels.width(); ++x) {
          const auto pixel = pixels.pixel(x, y);
          count += pixel[3] == 255 && pixel[0] == color.red() && pixel[1] == color.green() &&
                   pixel[2] == color.blue();
        }
      }
    }
    return count;
  };
  const QColor closed_color(preset->colors[12].red, preset->colors[12].green, preset->colors[12].blue);
  const QColor other_tool_color(preset->colors[14].red, preset->colors[14].green, preset->colors[14].blue);
  CHECK(find_top_level_dialog(QStringLiteral("patchyColorDialog")) == nullptr);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  QApplication::processEvents();
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(14), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(14), Qt::LeftButton, Qt::NoButton);
  process_events_for(400);
  CHECK(canvas->primary_color() == other_tool_color);
  CHECK(ink_count(other_tool_color) == 0);
  CHECK(ink_count(swatch_color) > 0);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  CHECK(std::as_const(document).active_layer_id() == active_text_layer);
  send_mouse(*grid, QEvent::MouseButtonPress, cell_center(12), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, cell_center(12), Qt::LeftButton, Qt::NoButton);
  process_events_for(400);
  CHECK(ink_count(closed_color) > 0);
  CHECK(ink_count(swatch_color) == 0);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_depth + 2);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
}

void ui_convert_to_indexed_preview_zoom_and_pan() {
  ensure_artifact_dir();
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Texture at the document center so panning visibly shifts the zoomed preview.
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(203, 47, 58));
  canvas->set_brush_size(40);
  const QPoint center(document.width() / 2, document.height() / 2);
  drag(*canvas, canvas->widget_position_for_document_point(center + QPoint(-50, -20)),
       canvas->widget_position_for_document_point(center + QPoint(50, 20)));
  QApplication::processEvents();

  bool drove_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("paletteConvertDialog"));
    CHECK(dialog != nullptr);
    auto* preview = dialog->findChild<QWidget*>(QStringLiteral("paletteConvertPreview"));
    CHECK(preview != nullptr);
    CHECK(preview->property("previewFitMode").toBool());
    auto* zoom_label = dialog->findChild<QLabel*>(QStringLiteral("paletteConvertZoomLabel"));
    CHECK(zoom_label != nullptr);
    CHECK(zoom_label->text().contains(QStringLiteral("%")));

    auto* zoom_fit = dialog->findChild<QPushButton*>(QStringLiteral("paletteConvertZoomFit"));
    auto* zoom_100 = dialog->findChild<QPushButton*>(QStringLiteral("paletteConvertZoom100"));
    auto* zoom_in = dialog->findChild<QPushButton*>(QStringLiteral("paletteConvertZoomIn"));
    auto* zoom_out = dialog->findChild<QPushButton*>(QStringLiteral("paletteConvertZoomOut"));
    CHECK(zoom_fit != nullptr);
    CHECK(zoom_100 != nullptr);
    CHECK(zoom_in != nullptr);
    CHECK(zoom_out != nullptr);

    zoom_100->click();
    QApplication::processEvents();
    CHECK(!preview->property("previewFitMode").toBool());
    CHECK(preview->property("previewZoomPercent").toInt() == 100);
    zoom_in->click();
    QApplication::processEvents();
    CHECK(preview->property("previewZoomPercent").toInt() == 150);

    // Dragging pans the zoomed view: the rendered pixels shift.
    const auto before = preview->grab().toImage();
    drag(*preview, QPoint(preview->width() / 2, preview->height() / 2),
         QPoint(preview->width() / 2 - 60, preview->height() / 2 - 40));
    QApplication::processEvents();
    const auto after = preview->grab().toImage();
    CHECK(before != after);
    CHECK(preview->property("previewZoomPercent").toInt() == 150);

    zoom_out->click();
    QApplication::processEvents();
    CHECK(preview->property("previewZoomPercent").toInt() == 100);
    zoom_fit->click();
    QApplication::processEvents();
    CHECK(preview->property("previewFitMode").toBool());
    save_widget_artifact("ui_palette_convert_zoom", *dialog);
    drove_dialog = true;
    dialog->reject();
  }));
  require_action(window, "imageModeIndexedAction")->trigger();
  QApplication::processEvents();
  CHECK(drove_dialog);
  CHECK(!document.palette_editing().has_value());
}

void ui_convert_to_rgb_prompts_to_keep_palettized_look() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // Two-color palette, then write an off-palette red block straight into the
  // active layer's pixels — the way an advisory operation (filter, adjustment,
  // paste) drifts a palette-mode document off its palette. The canvas displays
  // it snapped to black; the pixels secretly stay red.
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors = {patchy::RgbColor{0, 0, 0}, patchy::RgbColor{255, 255, 255}};
  editing.palette_revision = 903;
  document.palette_editing() = editing;
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  auto* layer = document.find_layer(*layer_id);
  CHECK(layer != nullptr);
  auto& pixels = layer->pixels();
  CHECK(pixels.format().channels == 4);
  for (std::int32_t y = 30; y < 90; ++y) {
    for (std::int32_t x = 40; x < 120; ++x) {
      auto* px = pixels.pixel(x, y);
      px[0] = 200;
      px[1] = 40;
      px[2] = 60;
      px[3] = 255;
    }
  }
  canvas->document_changed();
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  const auto dirty_bytes = collect_document_pixel_bytes(document);

  const auto click_prompt_button = [&](QMessageBox::ButtonRole role) {
    auto* box =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("convertToRgbKeepLookMessageBox")));
    CHECK(box != nullptr);
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == role) {
        button->click();
        return;
      }
    }
    CHECK(false);
  };

  // Keep Palettized Look: the snapped display colors become the pixels ((200,
  // 40, 60) is nearer black than white), in the same undo step as the mode
  // change.
  QTimer::singleShot(0, [&] { click_prompt_button(QMessageBox::AcceptRole); });
  require_action_by_text(window, QStringLiteral("RGB Color"))->trigger();
  QApplication::processEvents();
  CHECK(!document.palette_editing().has_value());
  {
    auto* converted = document.find_layer(*layer_id);
    CHECK(converted != nullptr);
    const auto* px = converted->pixels().pixel(50, 40);
    CHECK(px[0] == 0);
    CHECK(px[1] == 0);
    CHECK(px[2] == 0);
    CHECK(px[3] == 255);
  }

  // One undo restores palette mode and the off-palette pixels.
  require_action_by_text(window, QStringLiteral("Undo"))->trigger();
  QApplication::processEvents();
  CHECK(document.palette_editing().has_value());
  CHECK(collect_document_pixel_bytes(document) == dirty_bytes);

  // Restore Original Colors: the lossless exit — pixels stay byte-identical.
  QTimer::singleShot(0, [&] { click_prompt_button(QMessageBox::DestructiveRole); });
  require_action_by_text(window, QStringLiteral("RGB Color"))->trigger();
  QApplication::processEvents();
  CHECK(!document.palette_editing().has_value());
  CHECK(collect_document_pixel_bytes(document) == dirty_bytes);

  // A palette-clean document never prompts: converting is silent and lossless.
  patchy::DocumentPaletteEditing clean_editing;
  clean_editing.palette.colors = {patchy::RgbColor{0, 0, 0}, patchy::RgbColor{255, 255, 255},
                                  patchy::RgbColor{200, 40, 60}};
  clean_editing.palette_revision = 904;
  document.palette_editing() = clean_editing;
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  bool prompt_seen = false;
  QTimer::singleShot(0, [&] {
    if (auto* box =
            qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("convertToRgbKeepLookMessageBox")))) {
      prompt_seen = true;
      box->reject();
    }
  });
  require_action_by_text(window, QStringLiteral("RGB Color"))->trigger();
  QApplication::processEvents();
  CHECK(!prompt_seen);
  CHECK(!document.palette_editing().has_value());
  CHECK(collect_document_pixel_bytes(document) == dirty_bytes);
}

void ui_color_picker_file_palette_clipboard_and_drop() {
  ensure_artifact_dir();
  SettingsValueRestorer choice_restorer(QStringLiteral("palettes/lastPaletteChoice"));
  SettingsValueRestorer file_restorer(QStringLiteral("palettes/lastPaletteFile"));

  // A small .gpl on disk stands in for the user's own palette file.
  const auto palette_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("ui_picker_palette.gpl")))
          .absoluteFilePath();
  {
    QFile file(palette_path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("GIMP Palette\nName: PickerTest\n#\n171 18 205\tc0\n68 85 102\tc1\n119 136 153\tc2\n");
  }
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("palettes/lastPaletteChoice"), QStringLiteral("file"));
    settings.setValue(QStringLiteral("palettes/lastPaletteFile"), palette_path);
  }

  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* foreground = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  CHECK(foreground != nullptr);
  foreground->click();
  QApplication::processEvents();
  auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr);
  auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"));
  CHECK(combo != nullptr);

  // The remembered palette file reloads quietly, the dropdown shows it, and the
  // Load/Save action rows are present.
  CHECK(combo->currentData().toString() == QStringLiteral("file"));
  CHECK(combo->currentText().contains(QStringLiteral("ui_picker_palette.gpl")));
  CHECK(combo->findData(QStringLiteral("load")) >= 0);
  CHECK(combo->findData(QStringLiteral("save")) >= 0);
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  CHECK(grid != nullptr);
  CHECK(grid->property("paletteColorCount").toInt() == 3);

  const auto cell = grid->property("paletteCellSize").toInt() + grid->property("paletteCellGap").toInt();
  send_mouse(*grid, QEvent::MouseButtonPress, QPoint(cell + 5, 5), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, QPoint(cell + 5, 5), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->primary_color() == QColor(68, 85, 102));

  // Edit > Copy with focus inside the picker copies the current color as hex.
  grid->setFocus();
  QApplication::processEvents();
  require_action(window, "editCopyAction")->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() == QStringLiteral("#445566"));

  // Edit > Paste applies a clipboard hex color to the picker (and the callback
  // pushes it to the foreground color).
  QApplication::clipboard()->setText(QStringLiteral("#AB12CD"));
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(picker != nullptr);
  CHECK(picker->currentColor() == QColor(0xAB, 0x12, 0xCD));
  CHECK(canvas->primary_color() == QColor(0xAB, 0x12, 0xCD));

  // Without picker focus the same action keeps its canvas meaning: the picker
  // color must not change. Activate the main window so app focus really leaves
  // the picker dialog (offscreen keeps the dialog active otherwise).
  window.activateWindow();
  canvas->setFocus();
  QApplication::processEvents();
  CHECK(QApplication::focusWidget() == canvas);
  QApplication::clipboard()->setText(QStringLiteral("#0F0E0D"));
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(picker->currentColor() == QColor(0xAB, 0x12, 0xCD));

  // Dropping a color onto a custom slot writes and selects that slot (drags
  // carry the standard color mime).
  auto custom_swatches = picker->findChildren<QPushButton*>(QStringLiteral("patchyCustomColorSwatch"));
  CHECK(custom_swatches.size() == 16);
  auto* slot = custom_swatches.front();
  CHECK(slot->acceptDrops());
  // Real drops always begin with a DragEnter: QApplication registers the drop
  // target there and routes the following Drop to it (a bare synthetic Drop
  // event is silently discarded).
  const auto send_color_drop = [](QWidget* target, const QMimeData& mime, QPoint position = QPoint(5, 5)) {
    QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &enter);
    QDropEvent drop(QPointF(position), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &drop);
    QApplication::processEvents();
  };
  {
    QMimeData mime;
    mime.setColorData(QColor(119, 136, 153));
    send_color_drop(slot, mime);
  }
  CHECK(slot->toolTip() == QStringLiteral("#778899"));

  // Edit > Cut with the slot selected copies its color and empties the slot
  // (the dialog must be the active window again for focus to land in it).
  dialog->activateWindow();
  slot->setFocus();
  QApplication::processEvents();
  CHECK(QApplication::focusWidget() == slot);
  require_action(window, "editCutAction")->trigger();
  QApplication::processEvents();
  CHECK(QApplication::clipboard()->text() == QStringLiteral("#778899"));
  CHECK(slot->toolTip() == QStringLiteral("#FFFFFF"));

  // Dropping a color (hex-text form) onto the current-color preview selects it.
  auto* preview = picker->findChild<QFrame*>(QStringLiteral("patchyColorPreview"));
  CHECK(preview != nullptr);
  {
    QMimeData mime;
    mime.setText(QStringLiteral("#112233"));
    send_color_drop(preview, mime);
  }
  CHECK(picker->currentColor() == QColor(0x11, 0x22, 0x33));

  // "Set Custom Color" writes the current color into the chosen slot.
  custom_swatches[2]->click();
  QApplication::processEvents();
  picker->setCurrentColor(QColor(0x65, 0x43, 0x21));
  auto* set_custom = picker->findChild<QPushButton*>(QStringLiteral("patchySetCustomColorButton"));
  CHECK(set_custom != nullptr);
  CHECK(set_custom->isEnabled());
  set_custom->click();
  QApplication::processEvents();
  CHECK(custom_swatches[2]->toolTip() == QStringLiteral("#654321"));

  // Paste with a custom slot focused writes the clipboard color into that slot.
  custom_swatches[3]->setFocus();
  QApplication::processEvents();
  CHECK(QApplication::focusWidget() == custom_swatches[3]);
  QApplication::clipboard()->setText(QStringLiteral("#224466"));
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(custom_swatches[3]->toolTip() == QStringLiteral("#224466"));
  CHECK(picker->currentColor() == QColor(0x22, 0x44, 0x66));

  // The loaded file palette is editable: dropping a color onto a cell rewrites
  // that entry, and paste with a cell selected does the same.
  const auto grid_cell = grid->property("paletteCellSize").toInt() + grid->property("paletteCellGap").toInt();
  {
    QMimeData mime;
    mime.setColorData(QColor(0x0A, 0x0B, 0x0C));
    send_color_drop(grid, mime, QPoint(2 * grid_cell + 5, 5));
  }
  send_mouse(*grid, QEvent::MouseButtonPress, QPoint(2 * grid_cell + 5, 5), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, QPoint(2 * grid_cell + 5, 5), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(picker->currentColor() == QColor(0x0A, 0x0B, 0x0C));

  send_mouse(*grid, QEvent::MouseButtonPress, QPoint(grid_cell + 5, 5), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, QPoint(grid_cell + 5, 5), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(grid->property("paletteSelectedIndex").toInt() == 1);
  grid->setFocus();
  QApplication::processEvents();
  QApplication::clipboard()->setText(QStringLiteral("#31415F"));
  require_action(window, "editPasteAction")->trigger();
  QApplication::processEvents();
  CHECK(picker->currentColor() == QColor(0x31, 0x41, 0x5F));
  send_mouse(*grid, QEvent::MouseButtonPress, QPoint(5, 5), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, QPoint(5, 5), Qt::LeftButton, Qt::NoButton);
  send_mouse(*grid, QEvent::MouseButtonPress, QPoint(grid_cell + 5, 5), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*grid, QEvent::MouseButtonRelease, QPoint(grid_cell + 5, 5), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(picker->currentColor() == QColor(0x31, 0x41, 0x5F));

  save_widget_artifact("ui_color_picker_file_palette", *dialog);
  dialog->close();
  QApplication::processEvents();
}

void ui_palette_mode_display_quantizes_layer_styles() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette.colors.push_back(patchy::RgbColor{255, 255, 255});
  editing.palette_revision = 1;
  document.palette_editing() = editing;
  patchy::PaletteLut lut;
  lut.build(editing.palette.colors);

  // Palette-clean content plus DELIBERATELY off-palette live effects: a teal
  // stroke and a translucent purple color overlay. Both render at composite
  // time, so only display quantization can keep the canvas palette-true.
  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  auto* layer = document.find_layer(*layer_id);
  CHECK(layer != nullptr);
  auto& pixels = layer->pixels();
  const auto bounds = layer->bounds();
  const auto fill_color = preset->colors[8];
  for (int y = 70; y <= 130; ++y) {
    for (int x = 60; x <= 180; ++x) {
      auto* px = pixels.pixel(x - bounds.x, y - bounds.y);
      px[0] = fill_color.red;
      px[1] = fill_color.green;
      px[2] = fill_color.blue;
      px[3] = 255;
    }
  }
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.color = patchy::RgbColor{37, 199, 201};
  stroke.size = 8.0F;
  layer->layer_style().strokes.push_back(stroke);
  patchy::LayerColorOverlay overlay;
  overlay.enabled = true;
  overlay.color = patchy::RgbColor{123, 45, 210};
  overlay.opacity = 0.6F;
  layer->layer_style().color_overlays.push_back(overlay);

  canvas->set_zoom_centered(1.0);
  canvas->document_changed();
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();

  const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
  int checked = 0;
  for (int doc_y = 55; doc_y <= 145; doc_y += 3) {
    for (int doc_x = 45; doc_x <= 195; doc_x += 3) {
      const auto widget_point = canvas->widget_position_for_document_point(QPoint(doc_x, doc_y));
      if (!image.rect().contains(widget_point)) {
        continue;
      }
      const auto color = QColor(image.pixel(widget_point));
      CHECK(lut.contains(patchy::RgbColor{static_cast<std::uint8_t>(color.red()),
                                          static_cast<std::uint8_t>(color.green()),
                                          static_cast<std::uint8_t>(color.blue())}));
      ++checked;
    }
  }
  CHECK(checked > 200);

  // Back in RGB mode the effects show their true full colors again.
  require_action_by_text(window, QStringLiteral("RGB Color"))->trigger();
  QApplication::processEvents();
  const auto rgb_image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
  bool found_off_palette = false;
  for (int doc_y = 55; doc_y <= 145 && !found_off_palette; ++doc_y) {
    for (int doc_x = 45; doc_x <= 195 && !found_off_palette; ++doc_x) {
      const auto widget_point = canvas->widget_position_for_document_point(QPoint(doc_x, doc_y));
      if (!rgb_image.rect().contains(widget_point)) {
        continue;
      }
      const auto color = QColor(rgb_image.pixel(widget_point));
      found_off_palette = !lut.contains(patchy::RgbColor{static_cast<std::uint8_t>(color.red()),
                                                         static_cast<std::uint8_t>(color.green()),
                                                         static_cast<std::uint8_t>(color.blue())});
    }
  }
  CHECK(found_off_palette);
  save_widget_artifact("ui_palette_display_quantized", *canvas);
}

void ui_png8_export_round_trips_indexed() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  const auto* preset = patchy::find_builtin_palette_preset("gameboy");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette_revision = 1;
  document.palette_editing() = editing;
  patchy::ui::MainWindowTestAccess::refresh_document_info(window);

  std::filesystem::create_directories("test-artifacts");
  const auto path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("ui_palette_export.png")))
          .absoluteFilePath();
  patchy::ui::write_flat_image_file(document, path, QStringLiteral("png"), patchy::ui::ImageSaveOptions{});

  QImageReader reader(path);
  const auto image = reader.read();
  CHECK(!image.isNull());
  // Palette-mode PNG export writes a color-type-3 palette PNG carrying the
  // document palette in order.
  CHECK(image.format() == QImage::Format_Indexed8);
  CHECK(image.colorCount() == 4);
  for (int index = 0; index < 4; ++index) {
    const auto& expected = preset->colors[static_cast<std::size_t>(index)];
    CHECK(image.color(index) == qRgba(expected.red, expected.green, expected.blue, 255));
  }

  // Converting to RGB restores plain RGBA PNG export.
  document.palette_editing().reset();
  const auto rgb_path =
      QFileInfo(QDir(QStringLiteral("test-artifacts")).filePath(QStringLiteral("ui_palette_export_rgb.png")))
          .absoluteFilePath();
  patchy::ui::write_flat_image_file(document, rgb_path, QStringLiteral("png"), patchy::ui::ImageSaveOptions{});
  QImageReader rgb_reader(rgb_path);
  CHECK(rgb_reader.read().format() != QImage::Format_Indexed8);
}

void ui_palette_mode_brush_stroke_writes_only_palette_colors() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  // PICO-8 plus pure white, so the untouched startup background counts as clean.
  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette.colors.push_back(patchy::RgbColor{255, 255, 255});
  editing.palette_revision = 1;
  document.palette_editing() = editing;
  patchy::PaletteLut lut;
  lut.build(editing.palette.colors);

  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_primary_color(QColor(211, 32, 41));  // off-palette red
  const auto primary = canvas->primary_color();
  CHECK(lut.contains(patchy::RgbColor{static_cast<std::uint8_t>(primary.red()),
                                      static_cast<std::uint8_t>(primary.green()),
                                      static_cast<std::uint8_t>(primary.blue())}));

  // A big soft brush through the stroke-snapshot compositor (the common paint
  // path, which bypasses core write_pixel) must still write hard palette pixels.
  canvas->set_brush_size(24);
  canvas->set_brush_softness(100);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(40, 80)),
       canvas->widget_position_for_document_point(QPoint(200, 120)));
  QApplication::processEvents();

  const auto layer_id = document.active_layer_id();
  CHECK(layer_id.has_value());
  const auto* layer = document.find_layer(*layer_id);
  CHECK(layer != nullptr);
  CHECK(patchy::pixels_are_palette_clean(layer->pixels(), lut));

  const auto bounds = layer->bounds();
  const auto* center = layer->pixels().pixel(120 - bounds.x, 100 - bounds.y);
  CHECK(center[0] == primary.red());
  CHECK(center[1] == primary.green());
  CHECK(center[2] == primary.blue());
  if (layer->pixels().format().channels >= 4) {
    CHECK(center[3] == 255);
  }

  // Mixer Brush uses the same canvas-side writer, including its hard palette snap.
  require_action_by_text(window, QStringLiteral("Mixer Brush"))->trigger();
  canvas->set_mixer_wet(100);
  canvas->set_mixer_load(100);
  canvas->set_mixer_mix(75);
  canvas->set_mixer_flow(100);
  canvas->set_brush_size(18);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(120, 100)),
       canvas->widget_position_for_document_point(QPoint(230, 100)));
  QApplication::processEvents();
  CHECK(patchy::pixels_are_palette_clean(document.find_layer(*layer_id)->pixels(), lut));

  // A soft eraser pass over the stroke keeps the layer palette-clean too.
  require_action_by_text(window, QStringLiteral("Eraser"))->trigger();
  canvas->set_brush_size(20);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(80, 80)),
       canvas->widget_position_for_document_point(QPoint(160, 120)));
  QApplication::processEvents();
  CHECK(patchy::pixels_are_palette_clean(document.find_layer(*layer_id)->pixels(), lut));

  // Local adjustment brushes are a separate write path. Their partially
  // adjusted RGB result must snap back to a palette color too.
  require_action(window, "toolDodgeAction")->trigger();
  canvas->set_brush_size(18);
  canvas->set_brush_softness(60);
  canvas->set_local_adjustment_strength(43);
  canvas->set_local_tone_range(patchy::ui::CanvasWidget::LocalToneRange::Midtones);
  drag(*canvas, canvas->widget_position_for_document_point(QPoint(90, 92)),
       canvas->widget_position_for_document_point(QPoint(150, 108)));
  QApplication::processEvents();
  CHECK(patchy::pixels_are_palette_clean(document.find_layer(*layer_id)->pixels(), lut));

  save_widget_artifact("ui_palette_mode_stroke", *canvas);
}

void ui_brush_tip_manager_folder_rows_fit_thumbnails() {
  clear_brush_tip_test_state();
  patchy::ui::MainWindow window;
  show_window(window);
  auto& library = window.brush_tip_library();
  QString first_id;
  for (int index = 0; index < 5; ++index) {
    const auto id = library.add_tip(QStringLiteral("Tip %1").arg(index + 1), make_bar_tip_image(), 0.25,
                                    QStringLiteral("Folder A"));
    CHECK(!id.isEmpty());
    if (first_id.isEmpty()) {
      first_id = id;
    }
  }

  // The manager is modal: measure the open dialog from a queued callback, then close it.
  int measured_tip_rows = 0;
  int short_tip_rows = 0;
  bool saw_dialog = false;
  QTimer::singleShot(0, [&] {
    QDialog* dialog = nullptr;
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() == QStringLiteral("brushTipManagerDialog")) {
        dialog = qobject_cast<QDialog*>(widget);
      }
    }
    if (dialog == nullptr) {
      return;
    }
    saw_dialog = true;
    QApplication::processEvents();
    auto* tree = dialog->findChild<QTreeWidget*>(QStringLiteral("brushTipManagerTree"));
    if (tree != nullptr) {
      for (int top = 0; top < tree->topLevelItemCount(); ++top) {
        auto* folder_item = tree->topLevelItem(top);
        for (int child = 0; child < folder_item->childCount(); ++child) {
          const auto rect = tree->visualItemRect(folder_item->child(child));
          ++measured_tip_rows;
          if (rect.height() < 44) {
            ++short_tip_rows;
          }
        }
      }
    }
    save_widget_artifact("ui_brush_tip_manager_dialog", *dialog);
    dialog->reject();
  });
  patchy::ui::request_brush_tip_manager(&window, library, first_id, {}, {});

  CHECK(saw_dialog);
  CHECK(measured_tip_rows == 5);
  CHECK(short_tip_rows == 0);  // every tip row must have room for its 40px thumbnail
  clear_brush_tip_test_state();
}

void ui_pattern_library_imports_pat_and_persists_folders() {
  clear_pattern_test_state();
  patchy::ui::PatternLibrary library(pattern_test_storage_dir());
  QString error;
  QStringList warnings;
  const auto fixture = QString::fromStdString(
      patchy::test::committed_format_fixture_path("pat", "hue.pat").string());
  const auto first_storage_id = library.import_pat(fixture, error, warnings);
  CHECK(!first_storage_id.isEmpty());
  CHECK(error.isEmpty());
  CHECK(warnings.isEmpty());
  CHECK(library.entries().size() == 1);
  const auto* entry = library.find_entry(first_storage_id);
  CHECK(entry != nullptr);
  CHECK(entry->name == QStringLiteral("hue"));
  CHECK(entry->folder == QStringLiteral("hue"));
  CHECK(entry->size == QSize(100, 100));
  CHECK(!entry->id.isEmpty());
  CHECK(entry->id != entry->storage_id);
  const auto original_pattern_id = entry->id;
  const auto resource = library.resource(original_pattern_id);
  CHECK(resource.has_value());
  CHECK(resource->provenance == patchy::PatternProvenance::Authored);
  const auto resource_by_storage_id = library.resource_for_entry(first_storage_id);
  CHECK(resource_by_storage_id.has_value());
  CHECK(resource_by_storage_id->id == resource->id);
  CHECK(resource_by_storage_id->name == resource->name);
  CHECK(!library.resource_for_entry(QStringLiteral("missing-storage-id")).has_value());
  const auto* top_left = resource->tile.pixel(0, 0);
  CHECK(top_left[0] == 255 && top_left[1] == 167 && top_left[2] == 0 && top_left[3] == 255);
  const auto* bottom_left = resource->tile.pixel(0, 99);
  CHECK(bottom_left[0] == 255 && bottom_left[1] == 0 && bottom_left[2] == 198 &&
        bottom_left[3] == 10);

  const auto reimported_storage_id = library.import_pat(fixture, error, warnings);
  CHECK(reimported_storage_id == first_storage_id);
  CHECK(error.isEmpty());
  CHECK(warnings.isEmpty());
  CHECK(library.entries().size() == 1);  // same Photoshop id and pixels deduplicate

  CHECK(library.rename_pattern(first_storage_id, QStringLiteral("Hue Wheel")));
  CHECK(library.set_pattern_folder(first_storage_id, QStringLiteral("Color Tests")));
  const auto duplicate_storage_id = library.duplicate_pattern(first_storage_id);
  CHECK(!duplicate_storage_id.isEmpty());
  const auto* duplicate = library.find_entry(duplicate_storage_id);
  CHECK(duplicate != nullptr);
  CHECK(duplicate->id != original_pattern_id);
  CHECK(duplicate->folder == QStringLiteral("Color Tests"));

  patchy::ui::PatternLibrary reloaded(pattern_test_storage_dir());
  CHECK(reloaded.entries().size() == 2);
  CHECK(reloaded.find_entry(first_storage_id) != nullptr);
  CHECK(reloaded.find_entry(first_storage_id)->name == QStringLiteral("Hue Wheel"));
  CHECK(reloaded.find_entry(first_storage_id)->folder == QStringLiteral("Color Tests"));

  int changed_signals = 0;
  QObject::connect(&library, &patchy::ui::PatternLibrary::changed, &library,
                   [&changed_signals] { ++changed_signals; });
  CHECK(library.remove_patterns({first_storage_id, duplicate_storage_id}) == 2);
  CHECK(changed_signals == 1);
  patchy::ui::PatternLibrary empty_reload(pattern_test_storage_dir());
  CHECK(empty_reload.entries().empty());
  clear_pattern_test_state();
}

void ui_pattern_library_aggregates_parser_warnings() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto fixture = QString::fromStdString(
      patchy::test::committed_format_fixture_path("pat", "hue.pat").string());
  QFile source(fixture);
  CHECK(source.open(QIODevice::ReadOnly));
  auto bytes = source.readAll();
  CHECK(bytes.size() > 10);
  // Keep the valid first record but claim a second one. The reader imports the
  // first and reports the missing/trailing second record as a parser warning.
  bytes[6] = 0;
  bytes[7] = 0;
  bytes[8] = 0;
  bytes[9] = 2;
  const auto warning_fixture = directory.filePath(QStringLiteral("warning.pat"));
  QFile destination(warning_fixture);
  CHECK(destination.open(QIODevice::WriteOnly));
  CHECK(destination.write(bytes) == bytes.size());
  destination.close();

  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  QString error;
  QStringList warnings;
  CHECK(!library.import_pat(warning_fixture, error, warnings).isEmpty());
  CHECK(error.isEmpty());
  CHECK(warnings == QStringList{QStringLiteral(
                        "Some pattern data was skipped or repaired because it is unsupported or damaged.")});
}

// GitHub issue 271: Photoshop's own .pat sets name each pattern with a localization key
// ("$$$/Presets/Patterns/Patterns_pat/TieDye=Tie Dye"); the library lists its English
// default instead of the key.
void ui_pattern_library_import_reads_photoshop_preset_names() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const patchy::PatternResource preset{"eeeeeeee-0000-0000-0000-000000000271",
                                       "$$$/Presets/Patterns/Patterns_pat/TieDye=Tie Dye",
                                       solid_pixels(4, 4, patchy::PixelFormat::rgba8(), QColor(200, 60, 160))};
  // A standalone .pat is "8BPT", version 1, a count, then the records a Patt block
  // stores behind a length prefix.
  const auto block = patchy::psd::serialize_patterns_block(std::span(&preset, 1U));
  CHECK(block.size() > 4U);
  const auto record_length = (std::size_t{block[0]} << 24U) | (std::size_t{block[1]} << 16U) |
                             (std::size_t{block[2]} << 8U) | std::size_t{block[3]};
  CHECK(record_length + 4U <= block.size());
  QByteArray bytes("8BPT\x00\x01\x00\x00\x00\x01", 10);
  bytes.append(reinterpret_cast<const char*>(block.data()) + 4, static_cast<qsizetype>(record_length));
  const auto path = directory.filePath(QStringLiteral("Patterns.pat"));
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  CHECK(file.write(bytes) == bytes.size());
  file.close();

  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  QString error;
  QStringList warnings;
  CHECK(!library.import_pat(path, error, warnings).isEmpty());
  CHECK(error.isEmpty());
  CHECK(warnings.isEmpty());
  const auto* entry = library.find_entry_by_pattern_id(QString::fromStdString(preset.id));
  CHECK(entry != nullptr);
  CHECK(entry->name == QStringLiteral("Tie Dye"));
  CHECK(patchy::ui::pattern_library_entry_display_name(*entry) == QStringLiteral("Tie Dye"));
}

void ui_pattern_library_reimport_deduplicates_remapped_source_id() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  const auto fixture = QString::fromStdString(
      patchy::test::committed_format_fixture_path("pat", "hue.pat").string());
  const auto source_id = QStringLiteral("e7f7ad0e-6537-0b48-a350-1a98c4160671");
  const auto occupying_storage = library.add_pattern(
      QStringLiteral("Different Pixels"),
      solid_pixels(2, 2, patchy::PixelFormat::rgba8(), QColor(10, 20, 30, 255)),
      QStringLiteral("Existing"), source_id);
  CHECK(!occupying_storage.isEmpty());

  QString error;
  QStringList warnings;
  const auto remapped_storage = library.import_pat(fixture, error, warnings);
  CHECK(!remapped_storage.isEmpty());
  CHECK(remapped_storage != occupying_storage);
  CHECK(error.isEmpty());
  CHECK(warnings.size() == 1);
  CHECK(library.entries().size() == 2);
  const auto* remapped = library.find_entry(remapped_storage);
  CHECK(remapped != nullptr);
  CHECK(remapped->id != source_id);
  CHECK(remapped->source_id == source_id);

  warnings.clear();
  CHECK(library.import_pat(fixture, error, warnings) == remapped_storage);
  CHECK(error.isEmpty() && warnings.isEmpty());
  CHECK(library.entries().size() == 2);

  patchy::ui::PatternLibrary reloaded(directory.filePath(QStringLiteral("library")));
  const auto* persisted = reloaded.find_entry(remapped_storage);
  CHECK(persisted != nullptr && persisted->source_id == source_id);
  CHECK(reloaded.import_pat(fixture, error, warnings) == remapped_storage);
  CHECK(error.isEmpty() && warnings.isEmpty());
  CHECK(reloaded.entries().size() == 2);
}

// Names are data (docs/localization.md, "Right-to-left languages"): a translated default such
// as "Pattern 7" reaches the library wrapped in a direction isolate (U+2067 ... U+2069) in
// Hebrew and Arabic. The library stores the name and the folder without it.
void ui_pattern_library_names_carry_no_direction_isolates() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto library_dir = directory.filePath(QStringLiteral("library"));
  const QString name = QString::fromUtf8("תבנית 7");
  const QString renamed = QString::fromUtf8("תבנית 8");
  const QString folder = QString::fromUtf8("ברירות מחדל");
  const QString moved = QString::fromUtf8("תיקייה");
  const auto isolated = [](const QString& text) -> QString {
    return QString(QChar(0x2067)) + text + QString(QChar(0x2069));
  };
  const auto has_isolate = [](const QString& text) {
    return text.contains(QChar(0x2067)) || text.contains(QChar(0x2069));
  };
  QString storage_id;
  QString copy_id;
  {
    patchy::ui::PatternLibrary library(library_dir);
    storage_id = library.add_pattern(
        isolated(name), solid_pixels(2, 2, patchy::PixelFormat::rgba8(), QColor(10, 20, 30, 255)), isolated(folder));
    CHECK(!storage_id.isEmpty());
    const auto* added = library.find_entry(storage_id);
    CHECK(added != nullptr);
    CHECK(added->name == name);
    CHECK(added->folder == folder);

    CHECK(library.rename_pattern(storage_id, isolated(renamed)));
    CHECK(library.set_pattern_folder(storage_id, isolated(moved)));
    const auto* edited = library.find_entry(storage_id);
    CHECK(edited != nullptr);
    CHECK(edited->name == renamed);
    CHECK(edited->folder == moved);

    // The copy's name is built from a translated pattern around the original's name.
    copy_id = library.duplicate_pattern(storage_id);
    CHECK(!copy_id.isEmpty());
    const auto* copy = library.find_entry(copy_id);
    CHECK(copy != nullptr);
    CHECK(!has_isolate(copy->name));
    CHECK(copy->name.contains(renamed));
    CHECK(copy->folder == moved);
  }
  // What the sidecars hold, read back by a fresh library over the same storage.
  patchy::ui::PatternLibrary reloaded(library_dir);
  CHECK(reloaded.entries().size() == 2);
  for (const auto& entry : reloaded.entries()) {
    CHECK(!has_isolate(entry.name));
    CHECK(!has_isolate(entry.folder));
    CHECK(entry.name.contains(renamed));
    CHECK(entry.folder == moved);
  }
  CHECK(reloaded.find_entry(storage_id) != nullptr);
  CHECK(reloaded.find_entry(storage_id)->name == renamed);
}

void ui_pattern_library_rejects_oversized_pat_before_read() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  // 512 MiB since GitHub issue 741 (32 MiB before), shared with the core reader.
  const auto limit = static_cast<qint64>(patchy::psd::kMaxPatFileBytes);
  CHECK(limit == 512LL * 1024LL * 1024LL);
  const auto oversized_path = directory.filePath(QStringLiteral("oversized.pat"));
  QFile oversized(oversized_path);
  CHECK(oversized.open(QIODevice::WriteOnly));
  CHECK(oversized.resize(limit + 1LL));
  oversized.close();

  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  QString error;
  QStringList warnings;
  int steps = 0;
  CHECK(library
            .import_pat(oversized_path, error, warnings,
                        [&steps](int, int) {
                          ++steps;
                          return true;
                        })
            .isEmpty());
  CHECK(error == QStringLiteral("\"oversized.pat\" is too large to import safely."));
  CHECK(steps == 0);  // refused from its size alone, before the read
  CHECK(warnings.isEmpty());
  CHECK(library.entries().empty());

  // The limit is inclusive: a file of exactly that size passes the size check and is read
  // (then turned down as not a PAT file, since it is all zeros).
  CHECK(QFile::resize(oversized_path, limit));
  CHECK(library.import_pat(oversized_path, error, warnings).isEmpty());
  CHECK(error.contains(QStringLiteral("is not a supported Photoshop PAT file")));
  CHECK(library.entries().empty());
}

// A standalone .pat holding `patterns`: "8BPT", version 1, a count, then the records a
// Patt block stores behind a length prefix.
[[nodiscard]] QByteArray issue_741_pat_bytes(std::span<const patchy::PatternResource> patterns) {
  QByteArray bytes("8BPT\x00\x01", 6);
  const auto count = static_cast<std::uint32_t>(patterns.size());
  for (const auto shift : {24U, 16U, 8U, 0U}) {
    bytes.append(static_cast<char>((count >> shift) & 0xFFU));
  }
  for (const auto& pattern : patterns) {
    const auto block = patchy::psd::serialize_patterns_block(std::span(&pattern, 1U));
    CHECK(block.size() > 4U);
    const auto record_length = (std::size_t{block[0]} << 24U) | (std::size_t{block[1]} << 16U) |
                               (std::size_t{block[2]} << 8U) | std::size_t{block[3]};
    CHECK(record_length + 4U <= block.size());
    bytes.append(reinterpret_cast<const char*>(block.data()) + 4, static_cast<qsizetype>(record_length));
  }
  return bytes;
}

[[nodiscard]] QString issue_741_write_file(const QTemporaryDir& directory, const QString& name,
                                           const QByteArray& bytes) {
  const auto path = directory.filePath(name);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  CHECK(file.write(bytes) == bytes.size());
  file.close();
  return path;
}

// GitHub issue 741: a .pat past the old 32 MiB file limit and the old 16 million pixel
// total imports whole and reads back pixel for pixel.
void ui_pattern_library_imports_pat_past_the_old_limits() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  constexpr int kExtent = 2048;
  constexpr int kCount = 5;
  std::vector<patchy::PatternResource> patterns;
  for (int index = 0; index < kCount; ++index) {
    patterns.push_back({"74100000-0000-4000-8000-00000000010" + std::to_string(index + 1),
                        "Large " + std::to_string(index + 1),
                        solid_pixels(kExtent, kExtent, patchy::PixelFormat::rgba8(),
                                     QColor(20 + 40 * index, 90, 220 - 30 * index))});
  }
  const auto bytes = issue_741_pat_bytes(patterns);
  CHECK(bytes.size() > 32LL * 1024LL * 1024LL);
  CHECK(static_cast<qint64>(kCount) * kExtent * kExtent > 16LL * 1024LL * 1024LL);
  const auto path = issue_741_write_file(directory, QStringLiteral("Large.pat"), bytes);

  const auto library_dir = directory.filePath(QStringLiteral("library"));
  std::vector<std::pair<int, int>> steps;
  {
    patchy::ui::PatternLibrary library(library_dir);
    QString error;
    QStringList warnings;
    CHECK(!library
               .import_pat(path, error, warnings,
                           [&steps](int done, int total) {
                             steps.emplace_back(done, total);
                             return true;
                           })
               .isEmpty());
    CHECK(error.isEmpty());
    CHECK(warnings.isEmpty());
    CHECK(library.entries().size() == static_cast<std::size_t>(kCount));
  }
  // Once before the read, then once before each pattern is stored.
  CHECK(steps == (std::vector<std::pair<int, int>>{{0, 0}, {0, 5}, {1, 5}, {2, 5}, {3, 5}, {4, 5}}));

  patchy::ui::PatternLibrary reloaded(library_dir);
  CHECK(reloaded.entries().size() == static_cast<std::size_t>(kCount));
  for (const auto& pattern : patterns) {
    const auto* entry = reloaded.find_entry_by_pattern_id(QString::fromStdString(pattern.id));
    CHECK(entry != nullptr);
    CHECK(entry->folder == QStringLiteral("Large"));
    CHECK(entry->size == QSize(kExtent, kExtent));
  }
  const auto last = reloaded.resource(QString::fromStdString(patterns.back().id));
  CHECK(last.has_value());
  CHECK(std::equal(last->tile.data().begin(), last->tile.data().end(), patterns.back().tile.data().begin()));
}

// The step callback can stop an import between two patterns, or before the read.
void ui_pattern_library_import_stops_from_its_step() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  std::vector<patchy::PatternResource> patterns;
  for (int index = 0; index < 3; ++index) {
    patterns.push_back({"74100000-0000-4000-8000-00000000020" + std::to_string(index + 1),
                        "Small " + std::to_string(index + 1),
                        solid_pixels(4, 4, patchy::PixelFormat::rgba8(), QColor(60 * index, 120, 30))});
  }
  const auto path = issue_741_write_file(directory, QStringLiteral("Small.pat"), issue_741_pat_bytes(patterns));

  // Stopped when two of the three are stored: those two stay, with no error.
  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  int changed = 0;
  QObject::connect(&library, &patchy::ui::PatternLibrary::changed, &library, [&changed] { ++changed; });
  QString error;
  QStringList warnings;
  const auto first = library.import_pat(path, error, warnings, [](int done, int) { return done < 2; });
  CHECK(!first.isEmpty());
  CHECK(error.isEmpty());
  CHECK(library.entries().size() == 2U);
  CHECK(library.find_entry_by_pattern_id(QString::fromStdString(patterns[1].id)) != nullptr);
  CHECK(library.find_entry_by_pattern_id(QString::fromStdString(patterns[2].id)) == nullptr);
  CHECK(changed == 1);

  // Stopped before the file is read: nothing is imported, and that is not an error.
  patchy::ui::PatternLibrary untouched(directory.filePath(QStringLiteral("untouched")));
  CHECK(untouched.import_pat(path, error, warnings, [](int, int) { return false; }).isEmpty());
  CHECK(error.isEmpty());
  CHECK(untouched.entries().empty());
  // Stopped after the read, before the first pattern: the same.
  CHECK(untouched.import_pat(path, error, warnings, [](int, int total) { return total == 0; }).isEmpty());
  CHECK(error.isEmpty());
  CHECK(untouched.entries().empty());
}

void ui_pattern_library_delete_requires_tile_removal() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  QString error;
  QStringList warnings;
  const auto fixture = QString::fromStdString(
      patchy::test::committed_format_fixture_path("pat", "hue.pat").string());
  const auto storage_id = library.import_pat(fixture, error, warnings);
  CHECK(!storage_id.isEmpty());

  const auto tile_path = library.storage_dir() + QStringLiteral("/") + storage_id +
                         QStringLiteral(".png");
  const auto sidecar_path = library.storage_dir() + QStringLiteral("/") + storage_id +
                            QStringLiteral(".json");
  CHECK(QFile::remove(tile_path));
  CHECK(QFile::remove(sidecar_path));
  // Directories at the file paths provide a cross-platform removal failure.
  CHECK(QDir().mkpath(tile_path));
  CHECK(QDir().mkpath(sidecar_path));

  int changed_signals = 0;
  QObject::connect(&library, &patchy::ui::PatternLibrary::changed, &library,
                   [&changed_signals] { ++changed_signals; });
  CHECK(!library.remove_pattern(storage_id));
  CHECK(library.find_entry(storage_id) != nullptr);
  CHECK(changed_signals == 0);

  CHECK(remove_test_scratch_dir(tile_path));
  CHECK(library.remove_pattern(storage_id));
  CHECK(library.find_entry(storage_id) == nullptr);
  CHECK(changed_signals == 1);
  CHECK(QFileInfo(sidecar_path).isDir());  // sidecar cleanup is deliberately best-effort
}

// The startup preloads (docs/startup-performance.md) read and seed the libraries on a worker
// thread and the window adopts the result. What it adopts must equal what the constructor
// builds on the GUI thread, and the files the worker wrote must read back the same.
bool same_pixel_tiles(const patchy::PixelBuffer& a, const patchy::PixelBuffer& b) {
  if (a.width() != b.width() || a.height() != b.height() || a.format() != b.format()) {
    return false;
  }
  for (std::int32_t y = 0; y < a.height(); ++y) {
    const auto row_a = a.row(y);
    const auto row_b = b.row(y);
    if (row_a.size() != row_b.size() || std::memcmp(row_a.data(), row_b.data(), row_a.size()) != 0) {
      return false;
    }
  }
  return true;
}

void ui_pattern_library_off_thread_load_matches_direct_load() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto worker_dir = directory.filePath(QStringLiteral("worker"));
  patchy::ui::PatternLibraryLoad load;
  std::thread worker([&load, &worker_dir] {
    load = patchy::ui::PatternLibrary::load_off_gui_thread(
        worker_dir, [](patchy::ui::PatternLibrary& library) { return library.restore_default_patterns(0); });
  });
  worker.join();
  const auto prepared = load.prepared;
  CHECK(prepared > 0);
  const std::unique_ptr<patchy::ui::PatternLibrary> adopted(patchy::ui::PatternLibrary::from_load(std::move(load)));
  patchy::ui::PatternLibrary direct(directory.filePath(QStringLiteral("direct")));
  CHECK(direct.restore_default_patterns(0) == prepared);
  const patchy::ui::PatternLibrary reread(worker_dir);

  const auto same = [](const patchy::ui::PatternLibrary& a, const patchy::ui::PatternLibrary& b) {
    CHECK(a.entries().size() == b.entries().size());
    for (std::size_t index = 0; index < a.entries().size(); ++index) {
      const auto& x = a.entries()[index];
      const auto& y = b.entries()[index];
      CHECK(x.id == y.id);
      CHECK(x.source_id == y.source_id);
      CHECK(x.name == y.name);
      CHECK(x.folder == y.folder);
      CHECK(x.size == y.size);
      CHECK(!x.thumbnail.isNull());
      CHECK(x.thumbnail.toImage() == y.thumbnail.toImage());
      const auto tile_x = a.resource(x.id);
      const auto tile_y = b.resource(y.id);
      CHECK(tile_x.has_value() && tile_y.has_value());
      CHECK(same_pixel_tiles(tile_x->tile, tile_y->tile));
    }
  };
  same(*adopted, direct);
  same(*adopted, reread);
  CHECK(adopted->default_patterns_match_factory());
}

// A quit stops the startup seeding between two patterns (background_workers.hpp): the
// restore ends where `stop` says, every pattern written so far is whole on disk, the set is
// not reported complete, and a later restore adds exactly the rest.
void ui_default_pattern_restore_stops_between_patterns() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto folder = directory.filePath(QStringLiteral("patterns"));
  int asked = 0;
  // No separate full restore to count the set: the second restore below must complete it
  // (default_patterns_match_factory) and add exactly what was missing (entries == 3 + its count).
  {
    patchy::ui::PatternLibrary library(folder);
    const int first = library.restore_default_patterns(0, [&asked] { return ++asked > 3; });
    CHECK(first == 3);
    CHECK(!library.has_all_default_patterns_introduced_after(0));
  }
  {
    // On disk: three patterns, each with its tile and its sidecar.
    const QDir dir(folder);
    CHECK(dir.entryList({QStringLiteral("*.png")}, QDir::Files).size() == 3);
    CHECK(dir.entryList({QStringLiteral("*.json")}, QDir::Files).size() == 3);
    patchy::ui::PatternLibrary reopened(folder);
    CHECK(reopened.entries().size() == 3U);
    const int rest = reopened.restore_default_patterns(0);
    CHECK(rest > 1);  // the full set has more than four patterns
    CHECK(reopened.entries().size() == static_cast<std::size_t>(3 + rest));
    CHECK(reopened.has_all_default_patterns_introduced_after(0));
    CHECK(reopened.default_patterns_match_factory());
  }
}

// A language switch rebuilds the Pattern Stamp list with translated names. Switching
// before the startup preload has landed must still list every pattern (the switch adopts
// the preload), not leave the list empty until the worker's adoption arrives.
void ui_pattern_stamp_list_fills_on_language_switch_before_preload_lands() {
  auto& manager = patchy::ui::LocalizationManager::instance();
  const auto original = manager.current_language();
  // A fresh profile, as the build-time translation check runs: the window's worker seeds
  // the factory set itself.
  clear_pattern_test_state();
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("patterns/defaultPatternsVersion"), 0);
    settings.sync();
  }
  patchy::ui::MainWindowTestAccess::hold_pattern_preload(true);
  const auto restore = qScopeGuard([&] {
    patchy::ui::MainWindowTestAccess::hold_pattern_preload(false);
    manager.set_language(original, false);
    QApplication::processEvents();
    clear_pattern_test_state();
  });
  CHECK(manager.set_language(QStringLiteral("en"), false));
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("patternStampPatternCombo"));
  CHECK(combo != nullptr);
  process_events_for(100);
  // The worker is held: nothing adopted, nothing listed yet.
  CHECK(!patchy::ui::MainWindowTestAccess::pattern_library_adopted(window));
  CHECK(combo->count() == 0);

  CHECK(manager.set_language(QStringLiteral("de"), false));
  for (int pass = 0; pass < 3; ++pass) {
    QApplication::processEvents();
  }
  CHECK(patchy::ui::MainWindowTestAccess::pattern_library_adopted(window));
  const auto& entries = window.pattern_library().entries();
  CHECK(!entries.empty());
  CHECK(static_cast<std::size_t>(combo->count()) == entries.size());
  for (std::size_t index = 0; index < entries.size(); ++index) {
    CHECK(combo->itemText(static_cast<int>(index)) == patchy::ui::pattern_library_entry_display_name(entries[index]));
  }
}

// GitHub issue 271: the Pattern Stamp list holds the whole library. It opens as a
// scrolling list of at most kLongListPopupRows rows on every style, never Fusion's menu
// sized to every row (which ran off a Wayland screen).
void ui_pattern_stamp_list_popup_scrolls_on_every_style() {
  patchy::ui::MainWindow window;
  show_window_empty(window);
  auto* combo = window.findChild<QComboBox*>(QStringLiteral("patternStampPatternCombo"));
  CHECK(combo != nullptr);
  CHECK(combo->maxVisibleItems() == patchy::ui::kLongListPopupRows);
  std::unique_ptr<QStyle> fusion(QStyleFactory::create(QStringLiteral("Fusion")));
  CHECK(fusion != nullptr);
  const auto restore_style = qScopeGuard([combo] { combo->setStyle(nullptr); });
  for (auto* style : {fusion.get(), static_cast<QStyle*>(nullptr)}) {
    combo->setStyle(style);
    QStyleOptionComboBox option;
    option.initFrom(combo);
    option.editable = false;
    CHECK(combo->style()->styleHint(QStyle::SH_ComboBox_Popup, &option, combo) == 0);
  }
}

void ui_brush_tip_library_off_thread_load_matches_direct_load() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  const auto worker_dir = directory.filePath(QStringLiteral("worker"));
  const auto seed = [](patchy::ui::BrushTipLibrary& library) {
    library.restore_default_tips(0);
    library.apply_default_tip_dynamics();
  };
  patchy::ui::BrushTipLibraryLoad load;
  std::thread worker([&load, &worker_dir, &seed] {
    load = patchy::ui::BrushTipLibrary::load_off_gui_thread(worker_dir, seed);
  });
  worker.join();
  // The signature covers the seeded files, so the automation library below needs no reload.
  CHECK(load.loaded_signature == patchy::ui::preset_storage_signature(worker_dir));
  const std::unique_ptr<patchy::ui::BrushTipLibrary> adopted(patchy::ui::BrushTipLibrary::from_load(std::move(load)));
  patchy::ui::BrushTipLibrary direct(directory.filePath(QStringLiteral("direct")));
  seed(direct);
  const patchy::ui::BrushTipLibrary reread(worker_dir);
  CHECK(!adopted->entries().empty());

  // Thumbnails are compared against the direct build only: a reread makes them from the decoded
  // PNG, the seeding from the generated tip, which the old code never promised to match.
  const auto same = [](const patchy::ui::BrushTipLibrary& a, const patchy::ui::BrushTipLibrary& b,
                       bool same_thumbnails) {
    CHECK(a.entries().size() == b.entries().size());
    for (std::size_t index = 0; index < a.entries().size(); ++index) {
      const auto& x = a.entries()[index];
      const auto& y = b.entries()[index];
      CHECK(x.name == y.name);
      CHECK(x.folder == y.folder);
      CHECK(x.spacing == y.spacing);
      CHECK(x.base_angle_degrees == y.base_angle_degrees);
      CHECK(x.base_roundness == y.base_roundness);
      CHECK(patchy::ui::brush_dynamics_to_json(x.dynamics) == patchy::ui::brush_dynamics_to_json(y.dynamics));
      CHECK(x.tool_flow_percent == y.tool_flow_percent);
      CHECK(x.tool_airbrush == y.tool_airbrush);
      CHECK(x.size == y.size);
      CHECK(!x.thumbnail.isNull());
      CHECK(!same_thumbnails || x.thumbnail.toImage() == y.thumbnail.toImage());
      const auto tip_x = a.tip(x.id);
      const auto tip_y = b.tip(y.id);
      CHECK(tip_x != nullptr && tip_y != nullptr);
      CHECK(tip_x->width == tip_y->width && tip_x->height == tip_y->height && tip_x->mask == tip_y->mask);
    }
  };
  same(*adopted, direct, true);
  same(*adopted, reread, false);

  // The automation library's first refresh used to reload every tip right after the library
  // had read them; it must not, yet a later edit by another process still reloads.
  int reloads = 0;
  QObject::connect(adopted.get(), &patchy::ui::BrushTipLibrary::changed, [&reloads] { ++reloads; });
  patchy::ui::BrushAutomationLibrary automation(*adopted, nullptr, directory.filePath(QStringLiteral("presets")));
  CHECK(reloads == 0);
  const auto renamed_id = adopted->entries().front().id;
  {
    QFile sidecar(QDir(worker_dir).filePath(renamed_id + QStringLiteral(".json")));
    CHECK(sidecar.open(QIODevice::ReadOnly));
    auto object = QJsonDocument::fromJson(sidecar.readAll()).object();
    sidecar.close();
    object.insert(QStringLiteral("name"), QStringLiteral("Renamed Elsewhere"));
    CHECK(sidecar.open(QIODevice::WriteOnly | QIODevice::Truncate));
    CHECK(sidecar.write(QJsonDocument(object).toJson()) > 0);
  }
  automation.refresh();
  CHECK(reloads == 1);
  const auto* renamed = adopted->find_entry(renamed_id);
  CHECK(renamed != nullptr && renamed->name == QStringLiteral("Renamed Elsewhere"));
}

void ui_default_patterns_seed_once_and_restore() {
  clear_pattern_test_state();
  clear_brush_tip_test_state();
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("patterns/defaultPatternsVersion"), 0);
    settings.sync();
  }

  const auto presets = patchy::builtin_pattern_presets();
  const auto photo_presets = patchy::photo_pattern_presets();
  const auto total = presets.size() + photo_presets.size();
  QString deleted_pattern_id;
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto& library = window.pattern_library();
    CHECK(library.entries().size() == total);
    CHECK(library.has_all_default_patterns_introduced_after(0));
    CHECK(library.default_patterns_match_factory());
    CHECK(library.folders() == (QStringList{patchy::ui::default_patterns_folder_name(),
                                            patchy::ui::photo_patterns_folder_name()}));
    for (const auto& preset : presets) {
      const auto* entry =
          library.find_entry_by_pattern_id(QString::fromLatin1(preset.id));
      CHECK(entry != nullptr);
      CHECK(entry->folder == patchy::ui::default_patterns_folder_name());
      CHECK(entry->name == QString::fromLatin1(preset.english_name));
    }
    for (const auto& preset : photo_presets) {
      const auto* entry =
          library.find_entry_by_pattern_id(QString::fromLatin1(preset.id));
      CHECK(entry != nullptr);
      CHECK(entry->folder == patchy::ui::photo_patterns_folder_name());
      CHECK(entry->name == QString::fromLatin1(preset.english_name));
      CHECK(entry->size == QSize(512, 512));
    }
    const auto first = library.entries().front();
    deleted_pattern_id = first.id;
    CHECK(library.remove_pattern(first.storage_id));
    CHECK(library.entries().size() == total - 1);
    CHECK(!library.has_all_default_patterns_introduced_after(0));
    CHECK(!library.default_patterns_match_factory());
    CHECK(library.has_all_default_patterns_introduced_after(
        patchy::ui::kDefaultPatternsVersion));
  }
  CHECK(patchy::ui::app_settings()
            .value(QStringLiteral("patterns/defaultPatternsVersion"))
            .toInt() == patchy::ui::kDefaultPatternsVersion);

  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto& library = window.pattern_library();
    CHECK(library.entries().size() == total - 1);
    CHECK(library.find_entry_by_pattern_id(deleted_pattern_id) == nullptr);
    CHECK(!library.has_all_default_patterns_introduced_after(0));
    CHECK(library.restore_default_patterns() == 1);
    CHECK(library.entries().size() == total);
    CHECK(library.find_entry_by_pattern_id(deleted_pattern_id) != nullptr);
    CHECK(library.has_all_default_patterns_introduced_after(0));
    CHECK(library.default_patterns_match_factory());
    CHECK(library.restore_default_patterns() == 0);
    CHECK(library.reset_default_patterns_to_factory() == 0);
  }
  clear_pattern_test_state();
  clear_brush_tip_test_state();
}

void ui_pattern_library_imports_image_files() {
  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));

  // An RGBA image with distinct pixels and partial alpha round-trips exactly.
  QImage image(7, 5, QImage::Format_RGBA8888);
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      image.setPixelColor(x, y, QColor(x * 30, y * 40, 90, x == 3 && y == 2 ? 128 : 255));
    }
  }
  const auto png_path = directory.filePath(QStringLiteral("Mossy Rock.png"));
  CHECK(image.save(png_path, "PNG"));

  QString error;
  QStringList warnings;
  const auto storage_id = library.import_image(png_path, error, warnings);
  CHECK(!storage_id.isEmpty());
  CHECK(error.isEmpty());
  CHECK(warnings.isEmpty());
  const auto* entry = library.find_entry(storage_id);
  CHECK(entry != nullptr);
  CHECK(entry->name == QStringLiteral("Mossy Rock"));
  CHECK(entry->folder.isEmpty());  // image imports land ungrouped
  CHECK(entry->size == QSize(7, 5));
  const auto resource = library.resource_for_entry(storage_id);
  CHECK(resource.has_value());
  CHECK(resource->tile.width() == 7);
  CHECK(resource->tile.height() == 5);
  bool pixels_match = true;
  for (int y = 0; y < 5 && pixels_match; ++y) {
    for (int x = 0; x < 7 && pixels_match; ++x) {
      const auto* px = resource->tile.pixel(x, y);
      const auto expected = image.pixelColor(x, y);
      pixels_match = px[0] == expected.red() && px[1] == expected.green() &&
                     px[2] == expected.blue() && px[3] == expected.alpha();
    }
  }
  CHECK(pixels_match);
  CHECK(resource->tile.pixel(3, 2)[3] == 128);  // alpha preserved

  // Read through a fresh library so the PNG and sidecar on disk, rather than
  // the importing instance's tile cache, carry the same name and straight-alpha pixels.
  patchy::ui::PatternLibrary reloaded(library.storage_dir());
  const auto* reloaded_entry = reloaded.find_entry(storage_id);
  CHECK(reloaded_entry != nullptr);
  CHECK(reloaded_entry->name == QStringLiteral("Mossy Rock"));
  CHECK(reloaded_entry->folder.isEmpty());
  CHECK(reloaded_entry->size == QSize(7, 5));
  const auto reloaded_resource = reloaded.resource_for_entry(storage_id);
  CHECK(reloaded_resource.has_value());
  bool reloaded_pixels_match = true;
  for (int y = 0; y < image.height() && reloaded_pixels_match; ++y) {
    for (int x = 0; x < image.width() && reloaded_pixels_match; ++x) {
      const auto* px = reloaded_resource->tile.pixel(x, y);
      const auto expected = image.pixelColor(x, y);
      reloaded_pixels_match = px[0] == expected.red() && px[1] == expected.green() &&
                              px[2] == expected.blue() && px[3] == expected.alpha();
    }
  }
  CHECK(reloaded_pixels_match);

  // A second import of the same file adds a new entry (no id-based dedup for images).
  const auto second = library.import_image(png_path, error, warnings);
  CHECK(!second.isEmpty());
  CHECK(second != storage_id);
  CHECK(library.entries().size() == 2);
  CHECK(library.find_entry(storage_id)->id != library.find_entry(second)->id);

  // A non-image file reports a per-file error and adds nothing.
  const auto text_path = directory.filePath(QStringLiteral("notes.txt"));
  {
    QFile file(text_path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write("not an image");
  }
  CHECK(library.import_image(text_path, error, warnings).isEmpty());
  CHECK(error.contains(QStringLiteral("notes.txt")));
  CHECK(library.entries().size() == 2);

  // Header-only BMPs prove dimension guards run before the decoder tries to
  // allocate or rejects the deliberately missing pixel payload.
  const auto write_header_only_bmp = [&](const QString& file_name, qint32 width, qint32 height) {
    QByteArray bmp_header;
    QDataStream stream(&bmp_header, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    CHECK(stream.writeRawData("BM", 2) == 2);
    stream << quint32(54) << quint16(0) << quint16(0) << quint32(54);
    stream << quint32(40) << width << height << quint16(1) << quint16(24);
    stream << quint32(0) << quint32(0) << qint32(0) << qint32(0) << quint32(0) << quint32(0);
    const auto path = directory.filePath(file_name);
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(bmp_header) == bmp_header.size());
    return path;
  };

  // Reject a declared >8 Mpx raster from its header.
  const auto oversized_path =
      write_header_only_bmp(QStringLiteral("oversized.bmp"), 4096, 2049);
  CHECK(library.import_image(oversized_path, error, warnings).isEmpty());
  CHECK(error.contains(QStringLiteral("8 million")));
  CHECK(library.entries().size() == 2);

  // A thin image can stay below the pixel budget while exceeding the maximum
  // dimension that Patchy's PSD Patt writer can preserve.
  const auto too_wide_path =
      write_header_only_bmp(QStringLiteral("too-wide.bmp"), 30001, 1);
  CHECK(library.import_image(too_wide_path, error, warnings).isEmpty());
  CHECK(error.contains(QStringLiteral("30,000")));
  CHECK(library.entries().size() == 2);

  // Animated formats import frame one and make that loss explicit.
  const auto gif_path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("gif", "pillow-animated.gif").wstring());
  CHECK(QFileInfo::exists(gif_path));
  const auto gif_storage_id = library.import_image(gif_path, error, warnings);
  CHECK(!gif_storage_id.isEmpty());
  CHECK(error.isEmpty());
  CHECK(warnings.join(QLatin1Char('\n')).contains(QStringLiteral("first frame"),
                                                  Qt::CaseInsensitive));
  const auto* gif_entry = library.find_entry(gif_storage_id);
  CHECK(gif_entry != nullptr);
  CHECK(gif_entry->size == QSize(32, 24));
  CHECK(library.entries().size() == 3);
}

// The store Define Pattern uses: an image already in memory, under import_image's limits.
void ui_pattern_library_adds_images_from_memory() {
  using Size = patchy::ui::PatternLibrary::ImagePatternSize;
  CHECK(patchy::ui::PatternLibrary::image_pattern_size(QSize(4096, 2048)) == Size::Fits);
  CHECK(patchy::ui::PatternLibrary::image_pattern_size(QSize(4096, 2049)) == Size::TooManyPixels);
  CHECK(patchy::ui::PatternLibrary::image_pattern_size(QSize(30000, 1)) == Size::Fits);
  CHECK(patchy::ui::PatternLibrary::image_pattern_size(QSize(30001, 1)) == Size::TooWideOrTall);
  CHECK(patchy::ui::PatternLibrary::image_pattern_size(QSize(1, 30001)) == Size::TooWideOrTall);
  CHECK(patchy::ui::PatternLibrary::image_pattern_size(QSize()) == Size::Fits);

  QTemporaryDir directory;
  CHECK(directory.isValid());
  patchy::ui::PatternLibrary library(directory.filePath(QStringLiteral("library")));
  int announced = 0;
  QObject::connect(&library, &patchy::ui::PatternLibrary::changed, [&announced] { ++announced; });

  // Premultiplied ARGB in: the stored tile is straight RGBA with the alpha kept.
  QImage image(6, 4, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  {
    QPainter painter(&image);
    painter.fillRect(QRect(0, 0, 3, 4), QColor(200, 40, 20));
    painter.fillRect(QRect(3, 0, 2, 4), QColor(20, 40, 200, 128));
  }
  QString error = QStringLiteral("stale");
  const auto storage_id = library.add_image(QStringLiteral("  Brick  "), image, error);
  CHECK(!storage_id.isEmpty());
  CHECK(error.isEmpty());
  CHECK(announced == 1);
  const auto* entry = library.find_entry(storage_id);
  CHECK(entry != nullptr);
  if (entry == nullptr) {
    return;
  }
  CHECK(entry->name == QStringLiteral("Brick"));
  CHECK(entry->folder.isEmpty());
  CHECK(entry->size == QSize(6, 4));
  CHECK(!entry->id.isEmpty());
  const auto resource = library.resource_for_entry(storage_id);
  CHECK(resource.has_value());
  if (resource.has_value()) {
    const auto* red = resource->tile.pixel(1, 1);
    CHECK(red[0] == 200 && red[1] == 40 && red[2] == 20 && red[3] == 255);
    const auto* blue = resource->tile.pixel(4, 2);
    CHECK(blue[3] == 128);
    CHECK(std::abs(blue[2] - 200) <= 2 && std::abs(blue[0] - 20) <= 2);
    CHECK(resource->tile.pixel(5, 0)[3] == 0);
  }

  // The same image again is a second pattern with its own id.
  const auto second = library.add_image(QStringLiteral("Brick"), image, error);
  CHECK(!second.isEmpty() && second != storage_id);
  CHECK(library.find_entry(second)->id != library.find_entry(storage_id)->id);
  CHECK(library.entries().size() == 2);

  // Nothing to store, and an image past the pixel cap: an error and no entry. The bits of the
  // oversized image are never touched, so its pages are not committed.
  CHECK(library.add_image(QStringLiteral("Nothing"), QImage(), error).isEmpty());
  CHECK(error.contains(QStringLiteral("Nothing")));
  const QImage oversized(4096, 2049, QImage::Format_Grayscale8);
  CHECK(!oversized.isNull());
  CHECK(library.add_image(QStringLiteral("Huge"), oversized, error).isEmpty());
  CHECK(error.contains(QStringLiteral("8 million")) && error.contains(QStringLiteral("Huge")));
  const QImage too_wide(30001, 1, QImage::Format_Grayscale8);
  CHECK(library.add_image(QStringLiteral("Ribbon"), too_wide, error).isEmpty());
  CHECK(error.contains(QStringLiteral("30,000")));
  CHECK(library.entries().size() == 2);
  CHECK(announced == 2);

  patchy::ui::PatternLibrary reloaded(library.storage_dir());
  CHECK(reloaded.entries().size() == 2);
  CHECK(reloaded.find_entry(storage_id) != nullptr);
}

// GitHub issue 747: Edit > Define New Preset > Define Pattern... makes a library pattern from
// the visible composite, transparency kept: the whole canvas, or the selection's bounding
// rectangle. Cancel and an area past the limits add nothing, and the pattern is on disk.
void ui_define_pattern_from_document_and_selection() {
  using Access = patchy::ui::MainWindowTestAccess;
  clear_pattern_test_state();
  patchy::ui::save_fill_dialog_settings(patchy::ui::FillDialogSettings{});
  const auto cleanup = qScopeGuard([] {
    patchy::ui::save_fill_dialog_settings(patchy::ui::FillDialogSettings{});
    clear_pattern_test_state();
  });
  const QColor sky(70, 130, 200);
  const QColor sun(250, 200, 40);
  constexpr int kWidth = 64;
  constexpr int kHeight = 48;
  QString whole_storage_id;
  {
    patchy::ui::MainWindow window;
    show_window(window);
    // Two layers: a blue one with a clear corner, and a yellow square on the layer above.
    patchy::Document source(kWidth, kHeight, patchy::PixelFormat::rgba8());
    auto lower = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), sky);
    fill_pixel_rect(lower, QRect(48, 32, 16, 16), QColor(Qt::transparent));
    source.add_pixel_layer("Sky", std::move(lower));
    auto upper = solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(Qt::transparent));
    fill_pixel_rect(upper, QRect(8, 8, 24, 24), sun);
    source.add_pixel_layer("Sun", std::move(upper));
    window.add_document_session(std::move(source), QStringLiteral("Define pattern"));
    QApplication::processEvents();
    auto* canvas = require_canvas(window);
    canvas->set_zoom(4.0);
    auto& library = window.pattern_library();
    auto* action = require_action(window, "editDefinePatternAction");
    CHECK(action->isEnabled());
    CHECK(action->text() == QStringLiteral("Define Pattern..."));
    auto* stamp_combo = window.findChild<QComboBox*>(QStringLiteral("patternStampPatternCombo"));
    CHECK(stamp_combo != nullptr);
    const auto entries_before = library.entries().size();
    const auto undo_depth = Access::active_session_undo_depth(window);
    const auto files_on_disk = [] {
      return QDir(pattern_test_storage_dir()).entryList(QDir::Files).size();
    };
    const auto files_before = files_on_disk();

    // Answers the name prompt: a null name cancels it.
    const auto answer_prompt = [&](const QString& name, const char* artifact = nullptr) {
      when_dialog_visible(QStringLiteral("definePatternDialog"), [name, artifact](QDialog& dialog) {
        auto* name_edit = dialog.findChild<QLineEdit*>(QStringLiteral("definePatternNameEdit"));
        CHECK(name_edit != nullptr);
        if (name_edit == nullptr || name.isNull()) {
          dialog.reject();
          return;
        }
        CHECK(name_edit->text().startsWith(QStringLiteral("Pattern ")));
        CHECK(name_edit->selectedText() == name_edit->text());
        name_edit->setText(name);
        QApplication::processEvents();
        if (artifact != nullptr) {
          save_widget_artifact(artifact, dialog);
        }
        dialog.accept();
      });
      action->trigger();
      QApplication::processEvents();
    };
    const auto entry_named = [&library](const QString& name) -> const patchy::ui::PatternLibraryEntry* {
      for (const auto& entry : library.entries()) {
        if (entry.name == name) {
          return &entry;
        }
      }
      return nullptr;
    };
    const auto tile_color = [](const patchy::PixelBuffer& tile, int x, int y) {
      const auto* px = tile.pixel(x, y);
      return QColor(px[0], px[1], px[2], px[3]);
    };

    // Cancel: the library and its folder are as they were.
    answer_prompt(QString());
    CHECK(library.entries().size() == entries_before);
    CHECK(files_on_disk() == files_before);

    // No selection: the whole canvas, both layers composited, the clear corner still clear.
    answer_prompt(QStringLiteral("Whole Canvas"), "issue_747_define_pattern_dialog");
    CHECK(library.entries().size() == entries_before + 1);
    const auto* whole = entry_named(QStringLiteral("Whole Canvas"));
    CHECK(whole != nullptr);
    if (whole == nullptr) {
      return;
    }
    whole_storage_id = whole->storage_id;
    const auto whole_pattern_id = whole->id;
    CHECK(whole->size == QSize(kWidth, kHeight));
    CHECK(whole->folder.isEmpty());
    {
      const auto resource = library.resource_for_entry(whole_storage_id);
      CHECK(resource.has_value());
      if (resource.has_value()) {
        CHECK(tile_color(resource->tile, 2, 2) == sky);
        CHECK(tile_color(resource->tile, 20, 20) == sun);
        CHECK(tile_color(resource->tile, 40, 40) == sky);
        CHECK(tile_color(resource->tile, 56, 40).alpha() == 0);
      }
    }
    // It is the Pattern Stamp's pattern now, and the document took no history step.
    if (stamp_combo != nullptr) {
      CHECK(stamp_combo->currentData().toString() == whole_pattern_id);
      CHECK(stamp_combo->currentText() == QStringLiteral("Whole Canvas"));
    }
    CHECK(Access::active_session_undo_depth(window) == undo_depth);

    // A selection: its bounding rectangle only. An ellipse inside (24,16) 16x12 gives that
    // rectangle whole: the corners outside the ellipse are part of the tile.
    {
      patchy::PixelBuffer coverage(kWidth, kHeight, patchy::PixelFormat::gray8());
      coverage.clear(0);
      for (int y = 16; y < 28; ++y) {
        for (int x = 24; x < 40; ++x) {
          const double dx = (x + 0.5 - 32.0) / 8.0;
          const double dy = (y + 0.5 - 22.0) / 6.0;
          coverage.pixel(x, y)[0] = dx * dx + dy * dy <= 1.0 ? 255 : 0;
        }
      }
      canvas->apply_grayscale_to_selection(coverage);
      QApplication::processEvents();
      CHECK(canvas->selected_document_rect() == std::optional<QRect>(QRect(24, 16, 16, 12)));
    }
    answer_prompt(QStringLiteral("Selected Part"));
    const auto* part = entry_named(QStringLiteral("Selected Part"));
    CHECK(part != nullptr);
    if (part == nullptr) {
      return;
    }
    const auto part_pattern_id = part->id;
    CHECK(part->size == QSize(16, 12));
    {
      const auto resource = library.resource_for_entry(part->storage_id);
      CHECK(resource.has_value());
      if (resource.has_value()) {
        // Document x 24..31 is the yellow square, 32..39 the blue layer under it.
        CHECK(tile_color(resource->tile, 0, 0) == sun);
        CHECK(tile_color(resource->tile, 7, 11) == sun);
        CHECK(tile_color(resource->tile, 8, 0) == sky);
        CHECK(tile_color(resource->tile, 15, 11) == sky);
      }
    }

    // An empty name keeps the default one.
    const auto default_name = QStringLiteral("Pattern %1").arg(library.entries().size() + 1);
    answer_prompt(QStringLiteral("   "));
    CHECK(entry_named(default_name) != nullptr);
    CHECK(library.entries().size() == entries_before + 3);
    CHECK(Access::active_session_undo_depth(window) == undo_depth);

    // Every other pattern picker reads the same library. Layer Style lists the new patterns
    // for Pattern Overlay and for Bevel Texture.
    {
      patchy::Document styled(96, 72, patchy::PixelFormat::rgba8());
      patchy::Layer styled_layer(styled.allocate_layer_id(), "Styled",
                                 solid_pixels(48, 36, patchy::PixelFormat::rgba8(), sky));
      int combos_checked = 0;
      QTimer::singleShot(0, guarded([&] {
        auto* dialog = find_top_level_dialog(QStringLiteral("patchyLayerStyleDialog"));
        CHECK(dialog != nullptr);
        if (dialog == nullptr) {
          return;
        }
        for (const auto* combo_name :
             {"layerStylePatternOverlayPatternCombo", "layerStyleBevelTexturePatternCombo"}) {
          auto* combo = dialog->findChild<QComboBox*>(QString::fromLatin1(combo_name));
          CHECK(combo != nullptr);
          if (combo != nullptr) {
            CHECK(combo->findData(whole_pattern_id) >= 0);
            CHECK(combo->findData(part_pattern_id) >= 0);
            ++combos_checked;
          }
        }
        QTimer::singleShot(0, dialog, [dialog] { dialog->reject(); });
      }));
      (void)patchy::ui::request_layer_style_settings(nullptr, styled_layer, {}, &styled.metadata().patterns,
                                                     &library);
      CHECK(combos_checked == 2);
    }
    // Shape Appearance takes them as a fill and as a stroke.
    {
      patchy::PatternStore no_document_patterns;
      patchy::ui::ShapeAppearanceSettings initial;
      initial.fill.kind = patchy::VectorFillKind::Pattern;
      initial.fill.pattern_id = whole_pattern_id.toStdString();
      initial.fill.pattern_name = "Whole Canvas";
      initial.stroke.enabled = true;
      initial.stroke.width = 4;
      initial.stroke.content.kind = patchy::VectorFillKind::Pattern;
      initial.stroke.content.pattern_id = part_pattern_id.toStdString();
      initial.stroke.content.pattern_name = "Selected Part";
      bool checked = false;
      QTimer::singleShot(0, guarded([&] {
        auto* dialog = find_top_level_dialog(QStringLiteral("shapeAppearanceDialog"));
        CHECK(dialog != nullptr);
        if (dialog == nullptr) {
          return;
        }
        auto* fill = dialog->findChild<QComboBox*>(QStringLiteral("shapeFillPatternCombo"));
        auto* stroke = dialog->findChild<QComboBox*>(QStringLiteral("shapeStrokePatternCombo"));
        CHECK(fill != nullptr && stroke != nullptr);
        if (fill != nullptr && stroke != nullptr) {
          CHECK(fill->currentData().toString() == whole_pattern_id);
          CHECK(stroke->currentData().toString() == part_pattern_id);
          CHECK(fill->findData(part_pattern_id) >= 0);
          checked = true;
        }
        dialog->reject();
      }));
      (void)patchy::ui::request_shape_appearance_settings(nullptr, {}, initial, {}, nullptr, &library,
                                                          &no_document_patterns, {}, {});
      CHECK(checked);
    }
    // Fill Path offers them: a work path from the selection, then Paths > Fill Path.
    {
      QTimer::singleShot(0, guarded([&] {
        auto* dialog = find_top_level_dialog(QStringLiteral("makeWorkPathDialog"));
        CHECK(dialog != nullptr);
        if (dialog != nullptr) {
          dialog->accept();
        }
      }));
      require_action(window, "pathFromSelectionAction")->trigger();
      QApplication::processEvents();
      CHECK(std::as_const(Access::document(window)).work_path() != nullptr);
      if (auto* paths_list = window.findChild<QListWidget*>(QStringLiteral("pathsList"));
          paths_list != nullptr && paths_list->count() > 0) {
        paths_list->setCurrentRow(0);
        QApplication::processEvents();
      }
      bool listed = false;
      when_dialog_visible(QStringLiteral("fillPathDialog"), [&](QDialog& dialog) {
        auto* pattern = dialog.findChild<QComboBox*>(QStringLiteral("fillPathPatternCombo"));
        CHECK(pattern != nullptr);
        if (pattern != nullptr) {
          const int index = pattern->findData(whole_pattern_id);
          listed = index >= 0 && pattern->findData(part_pattern_id) >= 0;
          if (index >= 0) {
            CHECK(pattern->itemText(index) == QStringLiteral("Whole Canvas"));
          }
        }
        dialog.reject();
      });
      require_action(window, "pathFillAction")->trigger();
      QApplication::processEvents();
      CHECK(listed);
    }

    // The new patterns repeat: Edit > Fill lists them, and filling a white page three tiles
    // wide and high with the whole-canvas one repeats it, the clear corner showing the page.
    patchy::Document page(kWidth * 3, kHeight * 3, patchy::PixelFormat::rgba8());
    const auto page_layer =
        page.add_pixel_layer("Page", solid_pixels(kWidth * 3, kHeight * 3, patchy::PixelFormat::rgba8(), Qt::white))
            .id();
    window.add_document_session(std::move(page), QStringLiteral("Pattern page"));
    QApplication::processEvents();
    canvas = require_canvas(window);
    canvas->set_zoom(2.0);
    when_dialog_visible(QStringLiteral("patchyFillDialog"), [&](QDialog& dialog) {
      auto* contents = dialog.findChild<QComboBox*>(QStringLiteral("editFillContentsCombo"));
      auto* pattern = dialog.findChild<QComboBox*>(QStringLiteral("editFillPatternCombo"));
      CHECK(contents != nullptr && pattern != nullptr);
      if (contents == nullptr || pattern == nullptr) {
        dialog.reject();
        return;
      }
      contents->setCurrentIndex(contents->findData(QStringLiteral("pattern")));
      CHECK(pattern->findData(part_pattern_id) >= 0);
      const int index = pattern->findData(whole_pattern_id);
      CHECK(index >= 0);
      pattern->setCurrentIndex(index);
      CHECK(pattern->itemText(index) == QStringLiteral("Whole Canvas"));
      QApplication::processEvents();
      save_widget_artifact("issue_747_define_pattern_in_fill_dialog", dialog);
      dialog.accept();
    });
    require_action(window, "editFillAction")->trigger();
    QApplication::processEvents();
    {
      const auto& doc = std::as_const(Access::document(window));
      const auto* layer = doc.find_layer(page_layer);
      CHECK(layer != nullptr);
      if (layer != nullptr) {
        const auto page_color = [&](int x, int y) { return tile_color(layer->pixels(), x, y); };
        for (int tile_y = 0; tile_y < 3; ++tile_y) {
          for (int tile_x = 0; tile_x < 3; ++tile_x) {
            const int left = tile_x * kWidth;
            const int top = tile_y * kHeight;
            CHECK(page_color(left + 2, top + 2) == sky);
            CHECK(page_color(left + 20, top + 20) == sun);
            CHECK(page_color(left + 40, top + 40) == sky);
            CHECK(page_color(left + 56, top + 40) == QColor(Qt::white));
          }
        }
      }
    }
    QApplication::processEvents();
    save_widget_artifact("issue_747_define_pattern_filled_page", *canvas);

    // Past the limits: a message with the size, no name prompt, nothing added. The canvas
    // sizes are only numbers here: one small layer, and nothing is rendered.
    struct TooLarge {
      QSize size;
      QString limit;
    };
    for (const auto& too_large : {TooLarge{QSize(4096, 2049), QStringLiteral("8 million")},
                                  TooLarge{QSize(30001, 16), QStringLiteral("30,000")}}) {
      const auto size = too_large.size;
      const auto limit = too_large.limit;
      patchy::Document big(size.width(), size.height(), patchy::PixelFormat::rgba8());
      big.add_layer(patchy::Layer(big.allocate_layer_id(), "Dot",
                                  solid_pixels(16, 16, patchy::PixelFormat::rgba8(), sun)));
      window.add_document_session(std::move(big), QStringLiteral("Too large"));
      QApplication::processEvents();
      const auto count = library.entries().size();
      bool warned = false;
      when_dialog_visible(QStringLiteral("definePatternTooLargeMessageBox"), [&](QDialog& dialog) {
        auto* box = qobject_cast<QMessageBox*>(&dialog);
        CHECK(box != nullptr);
        if (box != nullptr) {
          CHECK(box->text().contains(limit));
          CHECK(box->text().contains(QStringLiteral("%1 x %2").arg(size.width()).arg(size.height())));
          warned = true;
        }
        dialog.accept();
      });
      action->trigger();
      QApplication::processEvents();
      CHECK(warned);
      CHECK(find_top_level_dialog(QStringLiteral("definePatternDialog")) == nullptr);
      CHECK(library.entries().size() == count);

      // The limits are the tile's, not the document's: a selected corner of it is fine.
      canvas = require_canvas(window);
      patchy::PixelBuffer corner_coverage(16, 16, patchy::PixelFormat::gray8());
      corner_coverage.clear(255);
      canvas->set_selection_from_coverage(QRect(0, 0, 16, 16), corner_coverage);
      QApplication::processEvents();
      CHECK(canvas->selected_document_rect() == std::optional<QRect>(QRect(0, 0, 16, 16)));
      const auto corner_name = QStringLiteral("Corner %1").arg(size.width());
      answer_prompt(corner_name);
      const auto* corner = entry_named(corner_name);
      CHECK(corner != nullptr);
      if (corner != nullptr) {
        CHECK(corner->size == QSize(16, 16));
      }
    }
  }

  // A fresh library reads the defined pattern back from disk: name, size, pixels.
  patchy::ui::PatternLibrary reloaded(pattern_test_storage_dir());
  const auto* entry = reloaded.find_entry(whole_storage_id);
  CHECK(entry != nullptr);
  if (entry != nullptr) {
    CHECK(entry->name == QStringLiteral("Whole Canvas"));
    CHECK(entry->size == QSize(kWidth, kHeight));
    const auto resource = reloaded.resource_for_entry(whole_storage_id);
    CHECK(resource.has_value());
    if (resource.has_value()) {
      const auto* px = resource->tile.pixel(20, 20);
      CHECK(QColor(px[0], px[1], px[2], px[3]) == sun);
      CHECK(resource->tile.pixel(56, 40)[3] == 0);
    }
  }
}

void ui_brush_tip_folders_and_bulk_delete() {
  clear_brush_tip_test_state();
  patchy::ui::MainWindow window;
  show_window(window);
  auto& library = window.brush_tip_library();

  // Imported sets land in a folder named after the file.
  QString error;
  QStringList warnings;
  const auto fixture =
      QString::fromStdString(patchy::test::committed_abr_fixture_path("myer-settlement-brushes.abr").string());
  const auto first_id = library.import_abr(fixture, error, warnings);
  CHECK(!first_id.isEmpty());
  CHECK(library.entries().size() == 148);
  CHECK(library.folders() == QStringList{QStringLiteral("myer-settlement-brushes")});
  CHECK(library.find_entry(first_id)->folder == QStringLiteral("myer-settlement-brushes"));

  const auto loose_id = library.add_tip(QStringLiteral("Loose"), make_bar_tip_image(), 0.25);
  CHECK(!loose_id.isEmpty());
  CHECK(library.find_entry(loose_id)->folder.isEmpty());
  // Ungrouped tips sort ahead of foldered ones.
  CHECK(library.entries().front().id == loose_id);

  // Moving between folders rewrites the sidecar and regroups.
  CHECK(library.set_tip_folder(loose_id, QStringLiteral("My Set")));
  CHECK(library.find_entry(loose_id)->folder == QStringLiteral("My Set"));
  CHECK(library.folders().contains(QStringLiteral("My Set")));

  // Bulk delete removes everything in one changed() notification.
  int changed_signals = 0;
  QObject::connect(&library, &patchy::ui::BrushTipLibrary::changed, &window, [&changed_signals] {
    ++changed_signals;
  });
  QStringList doomed;
  for (const auto& entry : library.entries()) {
    if (entry.folder == QStringLiteral("myer-settlement-brushes")) {
      doomed.append(entry.id);
    }
  }
  CHECK(doomed.size() == 148);
  CHECK(library.remove_tips(doomed) == 148);
  CHECK(changed_signals == 1);
  CHECK(library.entries().size() == 1);
  CHECK(library.folders() == QStringList{QStringLiteral("My Set")});

  // The removal is durable: a fresh library sees the same state.
  patchy::ui::BrushTipLibrary reloaded(brush_tip_test_storage_dir());
  CHECK(reloaded.entries().size() == 1);
  CHECK(reloaded.find_entry(loose_id) != nullptr);
  clear_brush_tip_test_state();
}

}  // namespace

std::vector<patchy::test::TestCase> brush_pattern_palette_tests_part1() {
  return {
      {"ui_brush_tip_paints_and_erases_with_bitmap_stamp", ui_brush_tip_paints_and_erases_with_bitmap_stamp},
      {"ui_brush_tip_abr_import_populates_library_and_picker",
       ui_brush_tip_abr_import_populates_library_and_picker},
      {"ui_brush_tip_define_from_image_uses_inverted_luminance",
       ui_brush_tip_define_from_image_uses_inverted_luminance},
      {"ui_brush_tip_folders_and_bulk_delete", ui_brush_tip_folders_and_bulk_delete},
      {"ui_brush_tip_manager_folder_rows_fit_thumbnails", ui_brush_tip_manager_folder_rows_fit_thumbnails},
      {"ui_pattern_library_imports_pat_and_persists_folders",
       ui_pattern_library_imports_pat_and_persists_folders},
      {"ui_pattern_library_aggregates_parser_warnings",
       ui_pattern_library_aggregates_parser_warnings},
      {"ui_pattern_library_import_reads_photoshop_preset_names",
       ui_pattern_library_import_reads_photoshop_preset_names},
      {"ui_pattern_library_reimport_deduplicates_remapped_source_id",
       ui_pattern_library_reimport_deduplicates_remapped_source_id},
      {"ui_pattern_library_names_carry_no_direction_isolates",
       ui_pattern_library_names_carry_no_direction_isolates},
      {"ui_pattern_library_rejects_oversized_pat_before_read",
       ui_pattern_library_rejects_oversized_pat_before_read},
      {"ui_pattern_library_imports_pat_past_the_old_limits",
       ui_pattern_library_imports_pat_past_the_old_limits},
      {"ui_pattern_library_import_stops_from_its_step", ui_pattern_library_import_stops_from_its_step},
      {"ui_pattern_library_delete_requires_tile_removal",
       ui_pattern_library_delete_requires_tile_removal},
      {"ui_pattern_library_imports_image_files", ui_pattern_library_imports_image_files},
      {"ui_pattern_library_adds_images_from_memory", ui_pattern_library_adds_images_from_memory},
      {"ui_define_pattern_from_document_and_selection", ui_define_pattern_from_document_and_selection},
      {"ui_default_patterns_seed_once_and_restore", ui_default_patterns_seed_once_and_restore},
      {"ui_pattern_library_off_thread_load_matches_direct_load",
       ui_pattern_library_off_thread_load_matches_direct_load},
      {"ui_default_pattern_restore_stops_between_patterns", ui_default_pattern_restore_stops_between_patterns},
      {"ui_pattern_stamp_list_popup_scrolls_on_every_style",
       ui_pattern_stamp_list_popup_scrolls_on_every_style},
      {"ui_pattern_stamp_list_fills_on_language_switch_before_preload_lands",
       ui_pattern_stamp_list_fills_on_language_switch_before_preload_lands},
      {"ui_brush_tip_library_off_thread_load_matches_direct_load",
       ui_brush_tip_library_off_thread_load_matches_direct_load},
      {"ui_brush_tip_softness_feathers_stroke_and_size_reaches_1024",
       ui_brush_tip_softness_feathers_stroke_and_size_reaches_1024},
      {"ui_palette_panel_click_sets_foreground_and_chip_tracks_mode",
       ui_palette_panel_click_sets_foreground_and_chip_tracks_mode},
      {"ui_palette_mode_menu_fill_snaps_to_palette", ui_palette_mode_menu_fill_snaps_to_palette},
      {"ui_palette_panel_scrolls_large_palette_in_place", ui_palette_panel_scrolls_large_palette_in_place},
      {"ui_convert_to_indexed_dialog_converts_and_undoes", ui_convert_to_indexed_dialog_converts_and_undoes},
      {"ui_convert_to_indexed_preview_zoom_and_pan", ui_convert_to_indexed_preview_zoom_and_pan},
      {"ui_convert_to_rgb_prompts_to_keep_palettized_look", ui_convert_to_rgb_prompts_to_keep_palettized_look},
      {"ui_color_picker_file_palette_clipboard_and_drop", ui_color_picker_file_palette_clipboard_and_drop},
      {"ui_color_picker_palette_dropdown_tracks_mode_and_choice",
       ui_color_picker_palette_dropdown_tracks_mode_and_choice},
      {"ui_palette_panel_copy_hex_and_updates_open_picker", ui_palette_panel_copy_hex_and_updates_open_picker},
      {"ui_indexed_bmp_open_adopts_palette", ui_indexed_bmp_open_adopts_palette},
      {"ui_indexed_tga_open_adopts_palette", ui_indexed_tga_open_adopts_palette},
      {"ui_png8_export_round_trips_indexed", ui_png8_export_round_trips_indexed},
      {"ui_palette_mode_display_quantizes_layer_styles", ui_palette_mode_display_quantizes_layer_styles},
      {"ui_palette_panel_swap_copy_paste_and_index_readout", ui_palette_panel_swap_copy_paste_and_index_readout},
      {"ui_palette_mode_bmp_save_defaults_to_exact_indexed", ui_palette_mode_bmp_save_defaults_to_exact_indexed},
      {"ui_preferences_indexed_open_policy_persists", ui_preferences_indexed_open_policy_persists},
      {"ui_palette_mode_brush_stroke_writes_only_palette_colors",
       ui_palette_mode_brush_stroke_writes_only_palette_colors},
  };
}
