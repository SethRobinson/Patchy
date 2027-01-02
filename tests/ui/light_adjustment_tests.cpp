// Brightness/Contrast's Light version in the window (GitHub issue 894): the version list and
// its sliders, and a canvas that shows the same picture as a full render after anything below
// a Light layer changed.

#include "core/adjustment_layer.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/light_adjustment.hpp"
#include "formats/document_flatten.hpp"
#include "render/light_render.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

namespace {

using namespace patchy::test::ui;

constexpr patchy::LightAdjustment kAllSix{70, 20, -60, 40, 15, -10};
const auto kDialogName = QStringLiteral("patchyBrightnessContrastDialog");

// A bright sky over dark ground, with a little noise so that no two cells are alike.
patchy::PixelBuffer scene_pixels(std::int32_t width, std::int32_t height) {
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const auto down = y * 100 / height;
      const auto noise = (x * 37 + y * 71 + x * y) % 24;
      const bool sky = down < 50 + (x * 100 / width) % 20;
      auto* pixel = pixels.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(sky ? 130 + down + noise / 4 : 30 + down / 3 + noise);
      pixel[1] = static_cast<std::uint8_t>(sky ? 170 + down / 2 + noise / 4 : 42 + down / 3 + noise);
      pixel[2] = static_cast<std::uint8_t>(sky ? 228 + noise / 4 : 20 + down / 4 + noise);
      pixel[3] = 255;
    }
  }
  return pixels;
}

patchy::LayerId add_light(patchy::Document& document, const patchy::LightAdjustment& light,
                          const char* name = "Light") {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast.light = light;
  patchy::Layer layer(document.allocate_layer_id(), name, patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(layer, settings);
  const auto id = layer.id();
  document.add_layer(std::move(layer));
  return id;
}

patchy::Document scene_document(std::int32_t width, std::int32_t height) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Picture", scene_pixels(width, height));
  return document;
}

std::optional<patchy::BrightnessContrastAdjustment> top_settings(const patchy::Document& document) {
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().back());
  return settings.has_value() && settings->kind == patchy::AdjustmentKind::BrightnessContrast
             ? std::optional(settings->brightness_contrast)
             : std::nullopt;
}

template <typename Widget>
Widget& require_child(QDialog& dialog, const char* name) {
  auto* child = dialog.findChild<Widget*>(QString::fromLatin1(name));
  if (child == nullptr) {
    std::cerr << "no " << name << " in the dialog\n";
  }
  CHECK(child != nullptr);
  return *child;
}

// Opens the dialog with `action`, hands it to `work` and presses OK or Cancel.
void with_dialog(patchy::ui::MainWindow& window, const char* action, const std::function<void(QDialog&)>& work,
                 bool accept = true) {
  bool seen = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(kDialogName));
    CHECK(dialog != nullptr);
    work(*dialog);
    process_events_for(80);
    seen = true;
    accept ? dialog->accept() : dialog->reject();
  }));
  require_action(window, action)->trigger();
  QApplication::processEvents();
  CHECK(seen);
}

void choose_version(QDialog& dialog, const char* name) {
  auto& version = require_child<QComboBox>(dialog, "brightnessContrastVersionCombo");
  const auto index = version.findText(QString::fromLatin1(name), Qt::MatchStartsWith);
  CHECK(index >= 0);
  version.setCurrentIndex(index);
  QApplication::processEvents();
}

void set_light(QDialog& dialog, const patchy::LightAdjustment& light) {
  require_child<QDoubleSpinBox>(dialog, "lightExposureSpin").setValue(light.exposure_hundredths / 100.0);
  require_child<QSpinBox>(dialog, "lightContrastSpin").setValue(light.contrast);
  require_child<QSpinBox>(dialog, "lightHighlightsSpin").setValue(light.highlights);
  require_child<QSpinBox>(dialog, "lightShadowsSpin").setValue(light.shadows);
  require_child<QSpinBox>(dialog, "lightWhitesSpin").setValue(light.whites);
  require_child<QSpinBox>(dialog, "lightBlacksSpin").setValue(light.blacks);
}

// The document as the canvas shows it now, at 100% with its corner in view.
QImage on_screen(patchy::ui::CanvasWidget& canvas, const patchy::Document& document) {
  const auto corner = canvas.widget_position_for_document_point(QPoint(0, 0));
  CHECK(corner.x() >= 0 && corner.y() >= 0);
  const auto shown = canvas.grab().toImage().convertToFormat(QImage::Format_RGB32);
  return shown.copy(QRect(corner, QSize(document.width(), document.height())).intersected(shown.rect()));
}

// The largest difference between two pictures over `area`.
int difference(const QImage& left, const QImage& right, QRect area) {
  int worst = 0;
  area = area.intersected(left.rect()).intersected(right.rect());
  CHECK(!area.isEmpty());
  for (int y = area.top(); y <= area.bottom(); ++y) {
    for (int x = area.left(); x <= area.right(); ++x) {
      const auto a = left.pixel(x, y);
      const auto b = right.pixel(x, y);
      worst = std::max({worst, std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                        std::abs(qBlue(a) - qBlue(b))});
    }
  }
  return worst;
}

// Whether two pictures agree to a level over `area`; says where they do not.
bool same_picture(const char* when, const QImage& left, const QImage& right, QRect area, int allowed = 1) {
  const auto apart = difference(left, right, area);
  if (apart <= allowed) {
    return true;
  }
  area = area.intersected(left.rect()).intersected(right.rect());
  int count = 0;
  QRect where;
  for (int y = area.top(); y <= area.bottom(); ++y) {
    for (int x = area.left(); x <= area.right(); ++x) {
      if (const QRect pixel(x, y, 1, 1); difference(left, right, pixel) > allowed) {
        ++count;
        where = where.united(pixel);
      }
    }
  }
  std::cerr << when << ": " << count << " pixels up to " << apart << " levels apart, within " << where.x() << ','
            << where.y() << ' ' << where.width() << 'x' << where.height() << '\n';
  left.save(QStringLiteral("test-artifacts/ui_light_shown.png"));
  right.save(QStringLiteral("test-artifacts/ui_light_expected.png"));
  return false;
}

QImage full_render(const patchy::Document& document) {
  return patchy::ui::qimage_from_document(document, true).convertToFormat(QImage::Format_RGB32);
}

// Shows the canvas at 100% from the document's corner and waits for its frame.
void settle(patchy::ui::CanvasWidget& canvas) {
  QApplication::processEvents();
  CHECK(process_events_until([&canvas] {
    canvas.repaint();
    return canvas.render_settled();
  }, 20000));
  canvas.repaint();
}

// The version list: new layers start at Pre-2026, each version shows its own sliders, and the
// values of the others wait until the dialog closes.
void ui_light_version_list_makes_and_edits_a_layer() {
  patchy::ui::MainWindow window;
  window.add_document_session(scene_document(240, 160), QStringLiteral("Light"));
  show_window(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto before = patchy::flatten_document_rgba8(document);

  with_dialog(window, "layerNewBrightnessContrastAdjustmentAction", [&](QDialog& dialog) {
    auto& version = require_child<QComboBox>(dialog, "brightnessContrastVersionCombo");
    CHECK(version.count() == 3);
    CHECK(version.itemText(0).startsWith(QStringLiteral("Light")));
    CHECK(version.itemText(1) == QStringLiteral("Pre-2026") && version.itemText(2) == QStringLiteral("Pre-2007"));
    CHECK(version.currentIndex() == 1);
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("brightnessContrastUseLegacyCheck")) == nullptr);
    auto& brightness = require_child<QSpinBox>(dialog, "brightnessContrastBrightnessSpin");
    auto& exposure = require_child<QDoubleSpinBox>(dialog, "lightExposureSpin");
    CHECK(brightness.isVisible() && !exposure.isVisible());
    brightness.setValue(30);

    choose_version(dialog, "Light");
    CHECK(!brightness.isVisible() && exposure.isVisible());
    CHECK(exposure.minimum() == -5.0 && exposure.maximum() == 5.0 && exposure.decimals() == 2);
    for (const char* name : {"lightContrastSpin", "lightHighlightsSpin", "lightShadowsSpin", "lightWhitesSpin",
                             "lightBlacksSpin"}) {
      const auto& spin = require_child<QSpinBox>(dialog, name);
      CHECK(spin.isVisible() && spin.minimum() == -100 && spin.maximum() == 100 && spin.value() == 0);
    }
    // The Exposure slider and its field follow each other, and typed hundredths stay.
    auto& slider = require_child<QSlider>(dialog, "lightExposureSlider");
    slider.setValue(125);
    CHECK(exposure.value() == 1.25);
    exposure.setValue(0.37);
    CHECK(slider.value() == 37 && exposure.value() == 0.37);
    set_light(dialog, kAllSix);
    // The live preview draws on a layer on top of the document.
    CHECK(process_events_until(
        [&] { return top_settings(document).has_value() && top_settings(document)->light == kAllSix; }, 3000));
    CHECK(dialog.findChild<QLabel*>(QStringLiteral("lightNoEffectLabel")) == nullptr);
    save_widget_artifact("ui_light_dialog", dialog);

    // Away and back: Light's sliders, and the 30 set first, are still there.
    choose_version(dialog, "Pre-2007");
    CHECK(brightness.value() == 30 && brightness.maximum() == 100);
    choose_version(dialog, "Light");
    CHECK(require_child<QSpinBox>(dialog, "lightHighlightsSpin").value() == kAllSix.highlights);
  });
  CHECK(document.layers().size() == 2U);
  CHECK(top_settings(document).has_value() && top_settings(document)->light == kAllSix);
  auto expected = before;
  patchy::apply_light_to_pixels(expected, kAllSix);
  CHECK(std::ranges::equal(patchy::flatten_document_rgba8(document).data(), std::as_const(expected).data()));
  if (auto* summary = window.findChild<QLabel*>(QStringLiteral("activeLayerAdjustmentLabel")); summary != nullptr) {
    CHECK((summary->text() + summary->toolTip()).contains(QStringLiteral("0.70")) ||
          (summary->text() + summary->toolTip()).contains(QStringLiteral("0.7")));
  }

  // Editing reopens on Light with its values. Cancel leaves them, OK stores the version chosen.
  with_dialog(window, "layerEditAdjustmentAction", [&](QDialog& dialog) {
    CHECK(require_child<QComboBox>(dialog, "brightnessContrastVersionCombo").currentIndex() == 0);
    CHECK(require_child<QDoubleSpinBox>(dialog, "lightExposureSpin").value() == 0.7);
    CHECK(require_child<QSpinBox>(dialog, "lightBlacksSpin").value() == kAllSix.blacks);
    require_child<QSpinBox>(dialog, "lightBlacksSpin").setValue(-80);
  }, /*accept=*/false);
  CHECK(top_settings(document)->light == kAllSix);
  with_dialog(window, "layerEditAdjustmentAction", [&](QDialog& dialog) {
    choose_version(dialog, "Pre-2026");
    CHECK(require_child<QSpinBox>(dialog, "brightnessContrastBrightnessSpin").value() == 0);
    require_child<QSpinBox>(dialog, "brightnessContrastContrastSpin").setValue(40);
  });
  CHECK(!top_settings(document)->light.has_value() && top_settings(document)->contrast == 40);
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
  CHECK(top_settings(document)->light == kAllSix);
}

// Painting below a Light layer, moving a layer below it and undoing either: while it lasts the
// rest of the frame keeps still, and afterwards the canvas shows the full render. Small
// canvases refresh at once, large ones in the background; one document has two Light layers.
void ui_light_canvas_follows_changes_below() {
  struct Case {
    std::int32_t width;
    std::int32_t height;
    bool stacked;
    patchy::BitDepth depth;
    int brush;
  };
  for (const auto& entry :
       {Case{320, 240, false, patchy::BitDepth::UInt8, 90}, Case{320, 240, true, patchy::BitDepth::UInt16, 90},
        Case{2300, 1700, true, patchy::BitDepth::UInt8, 400}}) {
    auto source = scene_document(entry.width, entry.height);
    patchy::Layer box(source.allocate_layer_id(), "Box",
                      solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(250, 240, 220)));
    box.set_bounds(patchy::Rect::from_size(120, 90));
    source.add_layer(std::move(box));
    const auto picture_id = source.layers().front().id();
    const auto box_id = source.layers().back().id();
    add_light(source, kAllSix);
    if (entry.stacked) {
      add_light(source, {-30, 25, 30, -20, 20, 10}, "Second");
    }
    patchy::convert_document_depth(source, entry.depth);
    source.set_active_layer(picture_id);
    patchy::ui::MainWindow window;
    window.add_document_session(std::move(source), QStringLiteral("Below"));
    show_window(window);
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    auto& canvas = *require_canvas(window);
    canvas.center_view_on_document_point(QPointF(160, 120), 1.0);  // the corner in view
    settle(canvas);
    // Inside the canvas's frame line and short of its scroll bars.
    const QRect all(1, 1, std::min(entry.width - 2, 500), std::min(entry.height - 2, 390));
    CHECK(same_picture("opened", on_screen(canvas, document), full_render(document), all));

    // A wide white stroke below the box.
    require_action_by_text(window, QStringLiteral("Brush"))->trigger();
    canvas.set_primary_color(QColor(255, 255, 255));
    canvas.set_brush_size(entry.brush);
    canvas.set_brush_softness(0);
    const auto first = on_screen(canvas, document);
    const QPoint from(60, 110 + entry.brush / 2);
    const QPoint to(260, 110 + entry.brush / 2);
    const QRect sky(130, 1, 180, 89);  // beside the box and above the stroke
    send_mouse(canvas, QEvent::MouseButtonPress, canvas.widget_position_for_document_point(from), Qt::LeftButton,
               Qt::LeftButton);
    for (int step = 1; step <= 10; ++step) {
      send_mouse(canvas, QEvent::MouseMove, canvas.widget_position_for_document_point(from + (to - from) * step / 10),
                 Qt::NoButton, Qt::LeftButton);
      process_events_for(5);
    }
    CHECK(same_picture("during the stroke", on_screen(canvas, document), first, sky, 0));
    send_mouse(canvas, QEvent::MouseButtonRelease, canvas.widget_position_for_document_point(to), Qt::LeftButton,
               Qt::NoButton);
    settle(canvas);
    const auto painted = full_render(document);
    CHECK(difference(painted, first, sky) > 0);  // the sky follows the brighter picture
    CHECK(same_picture("after the stroke, sky", on_screen(canvas, document), painted, sky));
    const QRect ground(1, 100, 55, 100);  // clear of the brush cursor
    CHECK(same_picture("after the stroke, ground", on_screen(canvas, document), painted, ground));

    require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
    settle(canvas);
    CHECK(same_picture("undone", on_screen(canvas, document), first, sky));

    // The box moved: from the corner onto the ground, then back.
    auto* list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
    CHECK(list != nullptr);
    list->clearSelection();
    list->setCurrentItem(require_layer_item(*list, QStringLiteral("Box")));
    QApplication::processEvents();
    CHECK(std::as_const(document).active_layer_id() == box_id);
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    canvas.set_auto_select_layer(false);
    drag(canvas, canvas.widget_position_for_document_point(QPoint(40, 40)),
         canvas.widget_position_for_document_point(QPoint(60, 150)));
    settle(canvas);
    CHECK(std::as_const(document).find_layer(box_id)->bounds().y >= 100);
    CHECK(same_picture("box moved", on_screen(canvas, document), full_render(document), sky));
    require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
    settle(canvas);
    CHECK(same_picture("box moved back", on_screen(canvas, document), first, sky));

    // Hiding a layer below is such a change too.
    document.find_layer(box_id)->set_visible(false);
    canvas.document_changed();
    settle(canvas);
    CHECK(same_picture("box hidden", on_screen(canvas, document), full_render(document), sky));
  }
}

// Any part of the picture rendered alone is the same part of the whole.
void ui_light_partial_repaints_match_the_whole_picture() {
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16}) {
    auto document = scene_document(610, 420);
    add_light(document, kAllSix);
    add_light(document, {0, 0, 50, -50, 0, 0}, "Second");
    patchy::convert_document_depth(document, depth);
    const auto whole = patchy::ui::qimage_from_document(document, true);
    for (const QRect patch :
         {QRect(0, 0, 33, 17), QRect(201, 137, 90, 64), QRect(609, 419, 1, 1), QRect(7, 230, 590, 3)}) {
      CHECK(patchy::ui::qimage_from_document_rect(document, patch, true) == whole.copy(patch));
    }
  }
}

// Image > Adjustments > Brightness/Contrast runs the layer's own versions on the pixels, and a
// selection limits where the result goes, not what the sliders read.
void ui_light_applies_to_pixels_as_the_layer_does() {
  patchy::ui::MainWindow window;
  window.add_document_session(scene_document(240, 160), QStringLiteral("Direct"));
  show_window(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto before = document.layers().front().pixels();
  auto expected = before;
  patchy::apply_light_to_pixels(expected, kAllSix);

  with_dialog(window, "imageAdjustBrightnessContrastAction", [](QDialog& dialog) {
    const auto& version = require_child<QComboBox>(dialog, "brightnessContrastVersionCombo");
    CHECK(version.currentText() == QStringLiteral("Pre-2026"));
    choose_version(dialog, "Light");
    set_light(dialog, kAllSix);
  });
  CHECK(document.layers().size() == 1U);
  CHECK(std::ranges::equal(document.layers().front().pixels().data(), std::as_const(expected).data()));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == 1);
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
  CHECK(std::ranges::equal(document.layers().front().pixels().data(), before.data()));

  patchy::PixelBuffer coverage(100, 160, patchy::PixelFormat::gray8());
  coverage.clear(255);
  require_canvas(window)->set_selection_from_coverage(QRect(0, 0, 100, 160), coverage);
  with_dialog(window, "imageAdjustBrightnessContrastAction", [](QDialog& dialog) {
    choose_version(dialog, "Light");
    set_light(dialog, kAllSix);
  });
  const auto& after = document.layers().front().pixels();
  CHECK(std::equal(after.pixel(20, 120), after.pixel(20, 120) + 3, std::as_const(expected).pixel(20, 120)));
  CHECK(std::equal(after.pixel(200, 120), after.pixel(200, 120) + 3, before.pixel(200, 120)));
}

// 32-bit documents have no Light: new layers do not offer it, a layer that has it says so, and
// its sliders survive the dialog.
void ui_light_is_not_offered_in_32_bit_documents() {
  auto source = scene_document(64, 48);
  const auto light_id = add_light(source, kAllSix);
  patchy::convert_document_depth(source, patchy::BitDepth::Float32);
  source.set_active_layer(light_id);
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(source), QStringLiteral("32-bit"));
  show_window(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  with_dialog(window, "layerEditAdjustmentAction", [](QDialog& dialog) {
    CHECK(require_child<QComboBox>(dialog, "brightnessContrastVersionCombo").count() == 3);
    CHECK(require_child<QLabel>(dialog, "lightNoEffectLabel").isVisible());
    CHECK(require_child<QSpinBox>(dialog, "lightShadowsSpin").value() == kAllSix.shadows);
    save_widget_artifact("ui_light_dialog_32_bit", dialog);
  });
  CHECK(top_settings(std::as_const(document))->light == kAllSix);
  with_dialog(window, "layerNewBrightnessContrastAdjustmentAction", [](QDialog& dialog) {
    const auto& version = require_child<QComboBox>(dialog, "brightnessContrastVersionCombo");
    CHECK(version.count() == 2 && version.itemText(0) == QStringLiteral("Pre-2026"));
    CHECK(dialog.findChild<QLabel*>(QStringLiteral("lightNoEffectLabel")) == nullptr);
  }, /*accept=*/false);
}

// Merging a Light layer down leaves the picture as it was: the merge reads the same picture
// the layer read.
void ui_light_merges_down_as_it_looked() {
  auto source = scene_document(240, 160);
  const auto light_id = add_light(source, kAllSix);
  source.set_active_layer(light_id);
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(source), QStringLiteral("Merge"));
  show_window(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto before = full_render(document);
  require_hotkey_action(window, QStringLiteral("layer.merge_down"))->trigger();
  QApplication::processEvents();
  CHECK(document.layers().size() == 1U);
  CHECK(difference(full_render(document), before, before.rect()) <= 1);
}

}  // namespace

std::vector<patchy::test::TestCase> light_adjustment_ui_tests() {
  return {
      {"ui_light_version_list_makes_and_edits_a_layer", ui_light_version_list_makes_and_edits_a_layer},
      {"ui_light_canvas_follows_changes_below", ui_light_canvas_follows_changes_below},
      {"ui_light_partial_repaints_match_the_whole_picture", ui_light_partial_repaints_match_the_whole_picture},
      {"ui_light_applies_to_pixels_as_the_layer_does", ui_light_applies_to_pixels_as_the_layer_does},
      {"ui_light_is_not_offered_in_32_bit_documents", ui_light_is_not_offered_in_32_bit_documents},
      {"ui_light_merges_down_as_it_looked", ui_light_merges_down_as_it_looked},
  };
}
