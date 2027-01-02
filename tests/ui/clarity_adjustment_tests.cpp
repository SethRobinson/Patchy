// The Clarity adjustment in the window (GitHub issue 895): its dialog, and a canvas that shows
// the same picture as a full render after anything below a Clarity layer changed.

#include "core/adjustment_layer.hpp"
#include "core/clarity.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/pixel_depth.hpp"
#include "formats/document_flatten.hpp"
#include "render/compositor.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

namespace {

using namespace patchy::test::ui;

const auto kDialogName = QStringLiteral("patchyClarityDialog");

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

patchy::AdjustmentSettings clarity_settings(int clarity) {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::Clarity;
  settings.clarity.clarity = clarity;
  return settings;
}

patchy::LayerId add_clarity(patchy::Document& document, int clarity, const char* name = "Clarity") {
  patchy::Layer layer(document.allocate_layer_id(), name, patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(layer, clarity_settings(clarity));
  const auto id = layer.id();
  document.add_layer(std::move(layer));
  return id;
}

patchy::Document scene_document(std::int32_t width, std::int32_t height) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Picture", scene_pixels(width, height));
  return document;
}

std::optional<int> top_clarity(const patchy::Document& document) {
  const auto settings = patchy::adjustment_settings_from_layer(document.layers().back());
  return settings.has_value() && settings->kind == patchy::AdjustmentKind::Clarity ? std::optional(settings->clarity.clarity)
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
  left.save(QStringLiteral("test-artifacts/ui_clarity_shown.png"));
  right.save(QStringLiteral("test-artifacts/ui_clarity_expected.png"));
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

// The dialog opens at 50, previews live, and its value comes back when the layer is edited.
void ui_clarity_dialog_makes_and_edits_a_layer() {
  patchy::ui::MainWindow window;
  window.add_document_session(scene_document(240, 160), QStringLiteral("Clarity"));
  show_window(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto before = full_render(document);

  with_dialog(window, "layerNewClarityAdjustmentAction", [&](QDialog& dialog) {
    auto& spin = require_child<QSpinBox>(dialog, "clarityAmountSpin");
    auto& slider = require_child<QSlider>(dialog, "clarityAmountSlider");
    CHECK(dialog.findChildren<QSlider*>().size() == 1);
    CHECK(spin.minimum() == -100 && spin.maximum() == 100 && spin.value() == 50 && slider.value() == 50);
    CHECK(process_events_until([&] { return top_clarity(document) == 50; }, 3000));
    slider.setValue(-35);
    CHECK(spin.value() == -35);
    spin.setValue(80);
    CHECK(slider.value() == 80);
    CHECK(process_events_until([&] { return top_clarity(document) == 80; }, 3000));
    auto& preview = require_child<QCheckBox>(dialog, "clarityPreviewCheck");
    preview.setChecked(false);
    CHECK(process_events_until([&] { return full_render(document) == before; }, 3000));
    preview.setChecked(true);
    save_widget_artifact("ui_clarity_dialog", dialog);
  }, /*accept=*/false);
  CHECK(document.layers().size() == 1U);

  with_dialog(window, "layerNewClarityAdjustmentAction",
              [](QDialog& dialog) { require_child<QSpinBox>(dialog, "clarityAmountSpin").setValue(80); });
  CHECK(document.layers().size() == 2U && top_clarity(document) == 80);
  CHECK(document.layers().back().name() == "Clarity");
  CHECK(difference(full_render(document), before, before.rect()) > 8);
  auto* summary = window.findChild<QLabel*>(QStringLiteral("activeLayerAdjustmentLabel"));
  CHECK(summary != nullptr);
  CHECK((summary->text() + summary->toolTip()).contains(QStringLiteral("Clarity")));
  CHECK((summary->text() + summary->toolTip()).contains(QStringLiteral("80")));
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  save_widget_artifact("ui_clarity_layers_panel", *layer_list);

  with_dialog(window, "layerEditAdjustmentAction", [](QDialog& dialog) {
    CHECK(require_child<QSpinBox>(dialog, "clarityAmountSpin").value() == 80);
    require_child<QSpinBox>(dialog, "clarityAmountSpin").setValue(-60);
  }, /*accept=*/false);
  CHECK(top_clarity(document) == 80);
  with_dialog(window, "layerEditAdjustmentAction",
              [](QDialog& dialog) { require_child<QSpinBox>(dialog, "clarityAmountSpin").setValue(-60); });
  CHECK(top_clarity(document) == -60);
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
  CHECK(top_clarity(document) == 80);
}

// Painting below a Clarity layer, moving a layer below it, hiding one and undoing: afterwards
// the canvas shows the full render, next to the change as well as on it. Small canvases refresh
// at once, large ones in the background.
void ui_clarity_canvas_follows_changes_below() {
  struct Case {
    std::int32_t width;
    std::int32_t height;
    bool stacked;
    patchy::BitDepth depth;
    int brush;
  };
  for (const auto& entry :
       {Case{320, 240, false, patchy::BitDepth::UInt8, 90}, Case{320, 240, true, patchy::BitDepth::UInt16, 90},
        Case{320, 240, false, patchy::BitDepth::Float32, 90}, Case{2300, 1700, true, patchy::BitDepth::UInt8, 400}}) {
    auto source = scene_document(entry.width, entry.height);
    patchy::Layer box(source.allocate_layer_id(), "Box",
                      solid_pixels(120, 90, patchy::PixelFormat::rgba8(), QColor(250, 240, 220)));
    box.set_bounds(patchy::Rect::from_size(120, 90));
    source.add_layer(std::move(box));
    const auto picture_id = source.layers().front().id();
    const auto box_id = source.layers().back().id();
    add_clarity(source, 100);
    if (entry.stacked) {
      add_clarity(source, -70, "Second");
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
    const QRect sky(130, 1, 180, 107);  // beside the box, up to the stroke's edge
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
    CHECK(difference(painted, first, sky) > 0);  // the blur reaches past the stroke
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
    // Above and right of the box, as far as the blur reaches, clear of the Move tool's handles.
    for (const QRect& beside : {QRect(92, 1, 52, 99), QRect(148, 1, 160, 200)}) {
      CHECK(same_picture("box moved", on_screen(canvas, document), full_render(document), beside));
    }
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
void ui_clarity_partial_repaints_match_the_whole_picture() {
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto document = scene_document(610, 420);
    add_clarity(document, 90);
    add_clarity(document, -50, "Second");
    patchy::convert_document_depth(document, depth);
    const auto whole = patchy::ui::qimage_from_document(document, true);
    for (const QRect patch :
         {QRect(0, 0, 33, 17), QRect(201, 137, 90, 64), QRect(609, 419, 1, 1), QRect(7, 230, 590, 3)}) {
      CHECK(patchy::ui::qimage_from_document_rect(document, patch, true) == whole.copy(patch));
    }
  }
}

// Image > Adjustments > Clarity writes the layer's result into the pixels at every depth. A
// selection limits where it goes, not what the blur reads, and a small layer gets the blur
// of the document it is in.
void ui_clarity_applies_to_pixels_as_the_layer_does() {
  const patchy::GrainCanvas canvas{240, 160, 0};
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto source = scene_document(240, 160);
    add_clarity(source, 70);
    patchy::convert_document_depth(source, depth);
    auto applied = std::as_const(source).layers().front().pixels();
    patchy::ui::apply_adjustment_settings_to_pixels(applied, patchy::Rect::from_size(240, 160),
                                                    patchy::ui::FilterSelection{}, clarity_settings(70), canvas);
    const auto expected = depth == patchy::BitDepth::UInt8 ? patchy::flatten_document_rgba8(source)
                                                           : patchy::Compositor{}.flatten_rgba_deep(source);
    double worst = 0.0;
    for (std::int32_t y = 0; y < 160; ++y) {
      for (std::int32_t x = 0; x < 240; ++x) {
        const auto a = patchy::load_pixel(applied.format(), std::as_const(applied).pixel(x, y));
        const auto b = patchy::load_pixel(expected.format(), expected.pixel(x, y));
        for (std::size_t channel = 0; channel < 3U; ++channel) {
          worst = std::max(worst, std::abs(static_cast<double>(a[channel]) - static_cast<double>(b[channel])));
        }
      }
    }
    CHECK(worst <= (depth == patchy::BitDepth::UInt8 ? 0.0 : 0.02));
  }

  patchy::ui::MainWindow window;
  window.add_document_session(scene_document(240, 160), QStringLiteral("Direct"));
  show_window(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto before = document.layers().front().pixels();
  auto expected = before;
  patchy::ui::apply_adjustment_settings_to_pixels(expected, patchy::Rect::from_size(240, 160),
                                                  patchy::ui::FilterSelection{}, clarity_settings(70), canvas);
  const auto apply = [&window] {
    with_dialog(window, "imageAdjustClarityAction", [](QDialog& dialog) {
      CHECK(require_child<QSpinBox>(dialog, "clarityAmountSpin").value() == 50);
      require_child<QSpinBox>(dialog, "clarityAmountSpin").setValue(70);
    });
  };
  apply();
  CHECK(document.layers().size() == 1U);
  CHECK(std::ranges::equal(document.layers().front().pixels().data(), std::as_const(expected).data()));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == 1);
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
  CHECK(std::ranges::equal(document.layers().front().pixels().data(), before.data()));

  patchy::PixelBuffer coverage(100, 160, patchy::PixelFormat::gray8());
  coverage.clear(255);
  require_canvas(window)->set_selection_from_coverage(QRect(0, 0, 100, 160), coverage);
  apply();
  const auto& after = document.layers().front().pixels();
  bool selected_alone = true;
  for (std::int32_t y = 0; y < 160; ++y) {
    selected_alone = selected_alone && std::equal(after.pixel(0, y), after.pixel(0, y) + 400, std::as_const(expected).pixel(0, y)) &&
                     std::equal(after.pixel(100, y), after.pixel(100, y) + 560, before.pixel(100, y));
  }
  CHECK(selected_alone);
}

// Merging a Clarity layer down leaves the picture as it was.
void ui_clarity_merges_down_as_it_looked() {
  auto source = scene_document(240, 160);
  const auto clarity_id = add_clarity(source, 90);
  source.set_active_layer(clarity_id);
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

std::vector<patchy::test::TestCase> clarity_adjustment_ui_tests() {
  return {
      {"ui_clarity_dialog_makes_and_edits_a_layer", ui_clarity_dialog_makes_and_edits_a_layer},
      {"ui_clarity_canvas_follows_changes_below", ui_clarity_canvas_follows_changes_below},
      {"ui_clarity_partial_repaints_match_the_whole_picture", ui_clarity_partial_repaints_match_the_whole_picture},
      {"ui_clarity_applies_to_pixels_as_the_layer_does", ui_clarity_applies_to_pixels_as_the_layer_does},
      {"ui_clarity_merges_down_as_it_looked", ui_clarity_merges_down_as_it_looked},
  };
}
