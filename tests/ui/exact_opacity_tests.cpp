// Exact alpha in the Opacity fields (GitHub issue 891, docs/tool-options.md "Exact alpha"): "#FE"
// typed in the painting tools' Opacity, the shape tools' Pixels-mode copy of it or the Layers
// panel's means alpha 254, which no whole percentage gives. Covers the value type, the field
// (typing, display, what replaces an exact value and what must not round it), strokes, layers
// through PNG, PSD and undo, and the stored tool settings.
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/curved_slider.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/opacity_spin_box.hpp"
#include "ui/opacity_value.hpp"
#include "ui/qt_paths.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindow;
using patchy::ui::OpacitySpinBox;
using patchy::ui::OpacityValue;
using Access = patchy::ui::MainWindowTestAccess;

OpacitySpinBox& require_opacity(QWidget& window, const char* name) {
  auto* spin = window.findChild<OpacitySpinBox*>(QString::fromLatin1(name));
  if (spin == nullptr) {
    throw std::runtime_error(std::string("no Opacity field ") + name);
  }
  return *spin;
}

QLineEdit& editor_of(OpacitySpinBox& spin) {
  auto* editor = spin.findChild<QLineEdit*>();
  if (editor == nullptr) {
    throw std::runtime_error("the field has no editor");
  }
  return *editor;
}

// Types over the whole field, key by key, and leaves it uncommitted.
void type_over(OpacitySpinBox& spin, const QString& text) {
  spin.setFocus(Qt::TabFocusReason);
  QApplication::processEvents();
  spin.selectAll();
  QTest::keyClicks(&spin, text);
  QApplication::processEvents();
}

void enter(OpacitySpinBox& spin, const QString& text) {
  type_over(spin, text);
  send_key(spin, Qt::Key_Return);
  QApplication::processEvents();
}

int layer_byte(MainWindow& window, patchy::LayerId id) {
  const auto* layer = std::as_const(Access::document(window)).find_layer(id);
  return layer != nullptr ? static_cast<int>(std::lround(layer->opacity() * 255.0F)) : -1;
}

void ui_exact_opacity_value_keeps_whole_percentages() {
  int exact = 0;
  for (int percent = 0; percent <= 100; ++percent) {
    const auto value = OpacityValue::from_percent(percent);
    CHECK(!value.is_exact() && value.percent() == percent);
    // What the integer percentage computed before the type existed.
    CHECK(value.alpha() == static_cast<int>(std::round(255.0 * static_cast<double>(percent) / 100.0)));
    CHECK(value.unit() == static_cast<float>(percent) / 100.0F);
    CHECK(OpacityValue::from_alpha(value.alpha()) == value);
    CHECK(OpacityValue::from_unit(static_cast<float>(percent) / 100.0F) == value);
    CHECK(OpacityValue::from_unit(static_cast<float>(value.alpha()) / 255.0F) == value);
    CHECK(OpacityValue::from_fractional_percent(percent) == value);
    for (const double scale : {0.0, 0.004, 0.25, 0.5, 0.999, 1.0}) {
      CHECK(value.scaled(scale) ==
            OpacityValue::from_percent(std::clamp(static_cast<int>(std::lround(static_cast<double>(percent) * scale)),
                                                  percent > 0 ? 1 : 0, 100)));
    }
    for (const int byte : {0, 1, 127, 254, 255}) {
      CHECK(value.apply_to_byte(byte) == (byte * percent + 50) / 100);
    }
  }
  for (int alpha = 0; alpha <= 255; ++alpha) {
    const auto value = OpacityValue::from_alpha(alpha);
    exact += value.is_exact() ? 1 : 0;
    CHECK(value.alpha() == alpha);
    CHECK(std::lround(value.unit() * 255.0F) == alpha);
    CHECK(OpacityValue::from_unit(static_cast<float>(alpha) / 255.0F) == value);
    CHECK(OpacityValue::from_fractional_percent(value.fractional_percent()) == value);
    CHECK(value.apply_to_byte(255) == alpha);
    CHECK(value.is_zero() == (alpha == 0) && value.is_opaque() == (alpha == 255));
    CHECK(value.stepped(0) == value);
    CHECK(value.scaled(1.0) == value);
    if (value.is_exact()) {
      // One step lands on the percentage beside it, on either side.
      const auto up = value.stepped(1);
      const auto down = value.stepped(-1);
      CHECK(!up.is_exact() && !down.is_exact());
      CHECK(down.alpha() < alpha && alpha < up.alpha());
      CHECK(up.percent() == down.percent() + 1);
    }
  }
  CHECK(exact == 256 - 101);
}

void ui_exact_opacity_field_reads_hex_and_percentages() {
  QWidget panel;
  auto* row = new QHBoxLayout(&panel);
  auto* spin = new OpacitySpinBox(&panel);
  auto* other = new QLineEdit(&panel);
  patchy::ui::configure_toolbar_spinbox(spin, 52);
  row->addWidget(spin);
  row->addWidget(other);
  panel.show();
  panel.activateWindow();
  QApplication::processEvents();
  std::vector<OpacityValue> seen;
  QObject::connect(spin, &OpacitySpinBox::opacity_changed, &panel, [&seen](OpacityValue value) { seen.push_back(value); });
  auto& editor = editor_of(*spin);

  struct Case {
    const char* typed;
    int alpha;
    const char* shown;
  };
  const Case cases[] = {
      {"#FE", 254, "#FE"}, {"50", 128, "50%"},  {"#fd", 253, "#FD"},  {"50%", 128, "50%"}, {"#FF", 255, "100%"},
      {"#1", 1, "#01"},    {"#00", 0, "0%"},    {"#80", 128, "50%"},  {"#7f", 127, "#7F"}, {"#fc", 252, "99%"},
      {"100", 255, "100%"}, {"#FE%", 254, "#FE"}, {"0", 0, "0%"},
  };
  for (const auto& entry : cases) {
    enter(*spin, QString::fromLatin1(entry.typed));
    if (spin->opacity().alpha() != entry.alpha || editor.text() != QString::fromLatin1(entry.shown)) {
      std::printf("  typed %s: alpha %d, shown %s\n", entry.typed, spin->opacity().alpha(), qPrintable(editor.text()));
    }
    CHECK(spin->opacity() == OpacityValue::from_alpha(entry.alpha));
    CHECK(editor.text() == QString::fromLatin1(entry.shown));
    CHECK(!seen.empty() && seen.back() == spin->opacity());
  }

  // The text stays as typed until it is committed, and the value follows it. The percent sign
  // leaves with the "#" and is back with the percentage.
  enter(*spin, QStringLiteral("50"));
  type_over(*spin, QStringLiteral("#5"));
  CHECK(editor.text() == QStringLiteral("#5"));
  editor.setCursorPosition(0);
  send_key(*spin, Qt::Key_Delete);
  CHECK(editor.text() == QStringLiteral("5%"));
  CHECK(spin->opacity() == OpacityValue::from_percent(5));
  type_over(*spin, QStringLiteral("#fe"));
  CHECK(editor.text() == QStringLiteral("#fe"));
  CHECK(spin->opacity().alpha() == 254);
  // Leaving the field commits it, as Enter does.
  other->setFocus(Qt::TabFocusReason);
  QApplication::processEvents();
  CHECK(editor.text() == QStringLiteral("#FE"));
  CHECK(spin->opacity().alpha() == 254);

  // Neither a visit nor Enter without a change rounds it.
  spin->setFocus(Qt::TabFocusReason);
  QApplication::processEvents();
  other->setFocus(Qt::TabFocusReason);
  QApplication::processEvents();
  CHECK(spin->opacity().alpha() == 254 && editor.text() == QStringLiteral("#FE"));
  spin->setFocus(Qt::TabFocusReason);
  send_key(*spin, Qt::Key_Return);
  send_key(*spin, Qt::Key_Return);
  CHECK(spin->opacity().alpha() == 254 && editor.text() == QStringLiteral("#FE"));

  // Characters that make no value are not taken; "#" alone goes back to what was there.
  for (const char* typed : {"#", "#G", "#%", "x"}) {
    enter(*spin, QString::fromLatin1(typed));
    CHECK(spin->opacity().alpha() == 254);
    CHECK(editor.text() == QStringLiteral("#FE"));
  }
  enter(*spin, QStringLiteral("#FEA"));  // the third digit is refused
  CHECK(spin->opacity().alpha() == 254 && editor.text() == QStringLiteral("#FE"));
  enter(*spin, QStringLiteral("FE"));  // no mark, no hex
  CHECK(spin->opacity().alpha() == 254);

  // 100% typed over #FE, which both round to 100: the change is seen.
  seen.clear();
  enter(*spin, QStringLiteral("100"));
  CHECK(spin->opacity().is_opaque() && editor.text() == QStringLiteral("100%"));
  CHECK(!seen.empty() && seen.back().is_opaque());

  // Each exact value fits the 52 px field beside its chevron.
  const auto margins = editor.textMargins();
  const int room = editor.contentsRect().width() - margins.left() - margins.right() - 4;
  int widest = 0;
  for (int alpha = 0; alpha <= 255; ++alpha) {
    spin->set_opacity(OpacityValue::from_alpha(alpha));
    CHECK(editor.text() == patchy::ui::opacity_text(OpacityValue::from_alpha(alpha)));
    widest = std::max(widest, editor.fontMetrics().horizontalAdvance(editor.text()));
  }
  std::printf("  widest text %d px of %d\n", widest, room);
  CHECK(widest <= room);
}

void ui_exact_opacity_is_replaced_by_the_percentage_controls() {
  auto&& [window, canvas] = ShownWindowFixture{};
  require_action(window, "toolBrushAction")->trigger();
  QApplication::processEvents();
  auto& spin = require_opacity(window, "brushOpacitySpin");
  auto& editor = editor_of(spin);
  const auto exact = OpacityValue::from_alpha(254);
  const auto hold_exact = [&] {
    enter(spin, QStringLiteral("#FE"));
    CHECK(spin.opacity() == exact && canvas->brush_opacity_value() == exact);
    CHECK(editor.text() == QStringLiteral("#FE"));
  };
  const auto holds_percent = [&](int percent) {
    const bool holds = spin.opacity() == OpacityValue::from_percent(percent) &&
                       canvas->brush_opacity_value() == OpacityValue::from_percent(percent) &&
                       editor.text() == QStringLiteral("%1%").arg(percent);
    if (!holds) {
      std::printf("  wanted %d%%: field %s, canvas alpha %d\n", percent, qPrintable(editor.text()),
                  canvas->brush_opacity_value().alpha());
    }
    return holds;
  };

  // Arrow keys and the wheel step to the percentage beside it.
  hold_exact();
  send_key(spin, Qt::Key_Up);
  CHECK(holds_percent(100));
  hold_exact();
  send_key(spin, Qt::Key_Down);
  CHECK(holds_percent(99));
  hold_exact();
  send_wheel(spin, spin.rect().center(), 120);
  CHECK(holds_percent(100));

  // Esc puts back the exact value the edit began on, over a value and over unfinished text.
  hold_exact();
  canvas->setFocus();
  QApplication::processEvents();
  type_over(spin, QStringLiteral("30"));
  CHECK(canvas->brush_opacity() == 30);
  send_key(spin, Qt::Key_Escape);
  CHECK(spin.opacity() == exact && canvas->brush_opacity_value() == exact && editor.text() == QStringLiteral("#FE"));
  canvas->setFocus();
  QApplication::processEvents();
  type_over(spin, QStringLiteral("#"));
  send_key(spin, Qt::Key_Escape);
  CHECK(spin.opacity() == exact && editor.text() == QStringLiteral("#FE"));

  // The popup: End on a slider that already stands at 100, a drag, and the 100% button.
  auto* action = window.findChild<QAction*>(QStringLiteral("brushOpacityPopupAction"));
  CHECK(action != nullptr);
  const auto open_popup = [&] {
    action->trigger();
    QApplication::processEvents();
    auto* popup = window.findChild<QFrame*>(QStringLiteral("brushOpacityPopup"));
    CHECK(popup != nullptr && popup->isVisible());
    return popup;
  };
  hold_exact();
  auto* popup = open_popup();
  auto* slider = popup->findChild<QSlider*>(QStringLiteral("brushOpacityPopupSlider"));
  CHECK(slider != nullptr);
  CHECK(slider->value() == 100);
  CHECK(spin.opacity() == exact);  // opening it changes nothing
  send_key(*slider, Qt::Key_End);
  CHECK(holds_percent(100));
  spin.set_opacity(exact);
  patchy::ui::set_slider_to_value(*slider, 40);
  QApplication::processEvents();
  CHECK(holds_percent(40));
  spin.set_opacity(exact);
  QPushButton* full = nullptr;
  for (auto* button : popup->findChildren<QPushButton*>()) {
    if (button->text() == QStringLiteral("100%")) {
      full = button;
    }
  }
  CHECK(full != nullptr);
  if (full != nullptr) {
    full->click();
  }
  CHECK(holds_percent(100));
  popup->close();
  QApplication::processEvents();

  // A drag on the label leaves #FE for the percentages, and comes back to it where it began.
  hold_exact();
  QLabel* label = nullptr;
  for (auto* candidate : window.findChildren<QLabel*>()) {
    if (candidate->isVisible() && candidate->text() == QStringLiteral("Opacity") &&
        candidate->property("optionLabel").toBool()) {
      label = candidate;
    }
  }
  CHECK(label != nullptr);
  if (label != nullptr) {
    const auto origin = label->rect().center();
    send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*label, QEvent::MouseMove, origin - QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
    CHECK(holds_percent(70));
    send_mouse(*label, QEvent::MouseMove, origin, Qt::NoButton, Qt::LeftButton);
    CHECK(spin.opacity() == exact && editor.text() == QStringLiteral("#FE"));
    send_mouse(*label, QEvent::MouseMove, origin + QPoint(30, 0), Qt::NoButton, Qt::LeftButton);
    CHECK(holds_percent(100));
    send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(30, 0), Qt::LeftButton, Qt::NoButton);
  }

  // A number key on the canvas: 0 is 100%, the percentage #FE rounds to.
  hold_exact();
  canvas->setFocus();
  send_key(*canvas, Qt::Key_0);
  CHECK(holds_percent(100));

  // A brush preset sets its own percentage.
  hold_exact();
  auto* presets = window.findChild<QComboBox*>(QStringLiteral("brushPresetCombo"));
  CHECK(presets != nullptr);
  if (presets != nullptr) {
    presets->setCurrentIndex(presets->findData(QStringLiteral("square")));
    QApplication::processEvents();
  }
  CHECK(holds_percent(100));

  // The shape tools' Pixels-mode field is the same setting.
  auto& mirror = require_opacity(window, "shapePixelOpacitySpin");
  hold_exact();
  CHECK(mirror.opacity() == exact);
  mirror.set_opacity(OpacityValue::from_alpha(253));
  CHECK(spin.opacity().alpha() == 253 && canvas->brush_opacity_value().alpha() == 253);
  spin.set_opacity(OpacityValue{});
  CHECK(mirror.opacity().is_opaque());
}

void ui_exact_opacity_strokes_paint_the_typed_alpha() {
  constexpr int kSize = 96;
  const auto paint = [](CanvasTool tool, QColor layer_color, OpacityValue opacity, int strokes) {
    patchy::Document document(kSize, kSize, patchy::PixelFormat::rgba8());
    const auto layer_id =
        document.add_pixel_layer("Paint", solid_pixels(kSize, kSize, patchy::PixelFormat::rgba8(), layer_color)).id();
    CanvasWidget canvas;
    canvas.resize(192, 192);
    canvas.set_document(&document);
    canvas.set_zoom(1.0);
    canvas.set_primary_color(QColor(200, 30, 30));
    canvas.set_brush_size(24);
    canvas.set_brush_softness(0);
    canvas.set_tool(tool);
    canvas.set_brush_opacity(opacity);
    canvas.show();
    QApplication::processEvents();
    const auto from = canvas.widget_position_for_document_point(QPoint(24, 48));
    const auto to = canvas.widget_position_for_document_point(QPoint(72, 48));
    for (int stroke = 0; stroke < strokes; ++stroke) {
      send_mouse(canvas, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
      for (int step = 1; step <= 6; ++step) {
        send_mouse(canvas, QEvent::MouseMove, QPoint(from.x() + (to.x() - from.x()) * step / 6, from.y()), Qt::NoButton,
                   Qt::LeftButton);
      }
      send_mouse(canvas, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
    }
    // The alpha of the stroke's interior, -1 when it is not one value.
    const auto& pixels = std::as_const(document).find_layer(layer_id)->pixels();
    const int alpha = pixels.pixel(48, 48)[3];
    for (int y = 42; y <= 54; ++y) {
      for (int x = 28; x <= 68; ++x) {
        if (pixels.pixel(x, y)[3] != alpha) {
          return -1;
        }
      }
    }
    return alpha;
  };

  for (const auto tool : {CanvasTool::Brush, CanvasTool::Line}) {
    for (const int alpha : {1, 127, 253, 254}) {
      const int painted = paint(tool, Qt::transparent, OpacityValue::from_alpha(alpha), 1);
      std::printf("  tool %d at #%02X paints %d\n", static_cast<int>(tool), alpha, painted);
      CHECK(painted == alpha);
    }
    CHECK(paint(tool, Qt::transparent, OpacityValue::from_percent(99), 1) == 252);
    CHECK(paint(tool, Qt::transparent, OpacityValue{}, 1) == 255);
  }
  // The Eraser takes the same amount away.
  CHECK(paint(CanvasTool::Eraser, Qt::white, OpacityValue::from_alpha(254), 1) == 1);
  CHECK(paint(CanvasTool::Eraser, Qt::white, OpacityValue::from_alpha(253), 1) == 2);
  CHECK(paint(CanvasTool::Eraser, Qt::white, OpacityValue{}, 1) == 0);
  // Clone Stamp lays its opaque source down at it: the left strip cloned onto the empty right.
  {
    patchy::Document document(kSize, kSize, patchy::PixelFormat::rgba8());
    auto pixels = solid_pixels(kSize, kSize, patchy::PixelFormat::rgba8(), Qt::transparent);
    fill_pixel_rect(pixels, QRect(0, 0, 40, kSize), QColor(20, 120, 220));
    const auto layer_id = document.add_pixel_layer("Paint", std::move(pixels)).id();
    CanvasWidget canvas;
    canvas.resize(192, 192);
    canvas.set_document(&document);
    canvas.set_zoom(1.0);
    canvas.set_brush_size(16);
    canvas.set_brush_softness(0);
    canvas.set_tool(CanvasTool::Clone);
    canvas.set_brush_opacity(OpacityValue::from_alpha(254));
    canvas.show();
    QApplication::processEvents();
    const auto source = canvas.widget_position_for_document_point(QPoint(20, 48));
    send_mouse(canvas, QEvent::MouseButtonPress, source, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
    send_mouse(canvas, QEvent::MouseButtonRelease, source, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
    const auto target = canvas.widget_position_for_document_point(QPoint(70, 48));
    send_mouse(canvas, QEvent::MouseButtonPress, target, Qt::LeftButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseMove, target + QPoint(2, 0), Qt::NoButton, Qt::LeftButton);
    send_mouse(canvas, QEvent::MouseButtonRelease, target + QPoint(2, 0), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    const auto& cloned = std::as_const(document).find_layer(layer_id)->pixels();
    CHECK(cloned.pixel(70, 48)[3] == 254 && cloned.pixel(74, 50)[3] == 254);
    CHECK(cloned.pixel(20, 48)[3] == 255);
  }
  // A second stroke adds to the first, as at any opacity: only one stroke keeps 254.
  const int twice = paint(CanvasTool::Brush, Qt::transparent, OpacityValue::from_alpha(254), 2);
  std::printf("  two strokes at #FE paint %d\n", twice);
  CHECK(twice == 255);
}

void ui_exact_opacity_layer_survives_export_psd_and_undo() {
  QTemporaryDir folder;
  CHECK(folder.isValid());
  const auto psd_path = folder.filePath(QStringLiteral("exact.psd"));
  {
    patchy::Document document(32, 24, patchy::PixelFormat::rgba8());
    const auto lower =
        document.add_pixel_layer("Lower", solid_pixels(32, 24, patchy::PixelFormat::rgba8(), Qt::transparent)).id();
    const auto upper =
        document.add_pixel_layer("Upper", solid_pixels(32, 24, patchy::PixelFormat::rgba8(), QColor(200, 30, 30))).id();
    document.set_active_layer(upper);
    MainWindow window;
    window.add_document_session(std::move(document), QStringLiteral("Exact"));
    show_window(window);
    auto& spin = require_opacity(window, "layerOpacitySpin");
    auto& editor = editor_of(spin);
    const auto undo_depth = Access::active_session_undo_depth(window);

    enter(spin, QStringLiteral("#FE"));
    CHECK(layer_byte(window, upper) == 254);
    CHECK(editor.text() == spin.prefix() + QStringLiteral("#FE"));
    CHECK(Access::active_session_undo_depth(window) == undo_depth + 1);

    // Enter again, a visit, and another layer and back: the value stays and undo gets nothing.
    send_key(spin, Qt::Key_Return);
    spin.clearFocus();
    QApplication::processEvents();
    Access::select_layers(window, {lower}, lower);
    QApplication::processEvents();
    CHECK(editor.text() == spin.prefix() + QStringLiteral("100%"));
    Access::select_layers(window, {upper}, upper);
    QApplication::processEvents();
    CHECK(editor.text() == spin.prefix() + QStringLiteral("#FE"));
    CHECK(layer_byte(window, upper) == 254 && layer_byte(window, lower) == 255);
    CHECK(Access::active_session_undo_depth(window) == undo_depth + 1);

    Access::undo(window);
    QApplication::processEvents();
    CHECK(layer_byte(window, upper) == 255 && spin.opacity().is_opaque());
    Access::redo(window);
    QApplication::processEvents();
    CHECK(layer_byte(window, upper) == 254 && spin.opacity().alpha() == 254);

    // The PNG file itself.
    const auto png_path = folder.filePath(QStringLiteral("exact.png"));
    CHECK(Access::export_document_to_path(window, png_path, {}));
    const QImage png(png_path);
    CHECK(png.size() == QSize(32, 24));
    CHECK(png.hasAlphaChannel());
    bool all_exact = !png.isNull();
    for (int y = 0; y < png.height(); ++y) {
      for (int x = 0; x < png.width(); ++x) {
        all_exact = all_exact && png.pixelColor(x, y) == QColor(200, 30, 30, 254);
      }
    }
    CHECK(all_exact);
    CHECK(Access::save_document_to_path(window, psd_path));
  }
  {
    MainWindow window;
    show_window(window);
    Access::open_document_path(window, psd_path);
    QApplication::processEvents();
    const auto& layers = std::as_const(Access::document(window)).layers();
    CHECK(layers.size() == 2);
    CHECK(layer_byte(window, layers.back().id()) == 254);
    Access::select_layers(window, {layers.back().id()}, layers.back().id());
    QApplication::processEvents();
    CHECK(require_opacity(window, "layerOpacitySpin").opacity().alpha() == 254);
  }
  // Every byte a PSD layer record can hold comes back, whole percentages as percentages.
  patchy::Document document(4, 4, patchy::PixelFormat::rgba8());
  for (int percent = 0; percent <= 100; ++percent) {
    document.add_pixel_layer("P", solid_pixels(4, 4, patchy::PixelFormat::rgba8(), Qt::white))
        .set_opacity(static_cast<float>(percent) / 100.0F);
  }
  document.add_pixel_layer("FD", solid_pixels(4, 4, patchy::PixelFormat::rgba8(), Qt::white))
      .set_opacity(OpacityValue::from_alpha(253).unit());
  const auto bytes_path = patchy::ui::to_filesystem_path(folder.filePath(QStringLiteral("bytes.psd")));
  patchy::psd::DocumentIo::write_layered_rgb8_file(document, bytes_path);
  const auto reopened = patchy::psd::DocumentIo::read_file(bytes_path);
  CHECK(reopened.layers().size() == 102);
  for (std::size_t index = 0; index < reopened.layers().size(); ++index) {
    const auto value = OpacityValue::from_unit(reopened.layers()[index].opacity());
    CHECK(value == (index <= 100 ? OpacityValue::from_percent(static_cast<int>(index)) : OpacityValue::from_alpha(253)));
  }
}

void ui_exact_opacity_restores_for_brush_and_eraser_apart() {
  const auto setting = [](const char* key) { return patchy::ui::app_settings().value(QLatin1String(key)); };
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto& spin = require_opacity(window, "brushOpacitySpin");
    require_action(window, "toolBrushAction")->trigger();
    enter(spin, QStringLiteral("#FE"));
    require_action(window, "toolEraserAction")->trigger();
    QApplication::processEvents();
    CHECK(!canvas->brush_opacity_value().is_exact());
    enter(spin, QStringLiteral("#7F"));
    // Each tool shows its own again.
    require_action(window, "toolBrushAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->brush_opacity_value().alpha() == 254 && spin.opacity().alpha() == 254);
    Access::save_tool_settings(window);
    // The keys older builds read hold valid percentages.
    CHECK(setting("tools/brushOpacity").toInt() == 100 && setting("tools/brushOpacityAlpha").toInt() == 254);
    CHECK(setting("tools/eraserOpacity").toInt() == 50 && setting("tools/eraserOpacityAlpha").toInt() == 127);
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    auto& spin = require_opacity(window, "brushOpacitySpin");
    CHECK(canvas->brush_opacity_value().alpha() == 254 && spin.opacity().alpha() == 254);
    require_action(window, "toolEraserAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->brush_opacity_value().alpha() == 127 && spin.opacity().alpha() == 127);
    // A percentage drops the exact key.
    enter(spin, QStringLiteral("70"));
    Access::save_tool_settings(window);
    CHECK(setting("tools/eraserOpacity").toInt() == 70);
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("tools/eraserOpacityAlpha")));
    CHECK(setting("tools/brushOpacityAlpha").toInt() == 254);
  }
  // An older build changed the percentage and left the exact key: the percentage counts. So does
  // it beside an unreadable key.
  for (const auto& stale : {QVariant(254), QVariant(QStringLiteral("junk")), QVariant(999)}) {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/brushOpacity"), 40);
    settings.setValue(QStringLiteral("tools/brushOpacityAlpha"), stale);
    settings.setValue(QStringLiteral("tools/activeTool"), QStringLiteral("tools.brush"));
    settings.sync();
    auto&& [window, canvas] = ShownWindowFixture{};
    CHECK(canvas->brush_opacity_value() == OpacityValue::from_percent(40));
  }
}

// The issue's pictures: the options bar and the Layers panel holding #FE, with the texts clear of
// the fields' chevrons at the panel's widths.
void ui_exact_opacity_shows_in_the_options_bar_and_layers_panel() {
  patchy::Document document(320, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background art", solid_pixels(320, 200, patchy::PixelFormat::rgba8(), QColor(40, 90, 160)));
  auto square = solid_pixels(320, 200, patchy::PixelFormat::rgba8(), Qt::transparent);
  fill_pixel_rect(square, QRect(60, 40, 200, 120), QColor(200, 30, 30));
  const auto id = document.add_pixel_layer("Red square", std::move(square)).id();
  document.set_active_layer(id);
  MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Exact Opacity"));
  show_window(window);
  window.resize(1400, 860);
  require_action(window, "toolBrushAction")->trigger();
  auto& brush = require_opacity(window, "brushOpacitySpin");
  auto& layer = require_opacity(window, "layerOpacitySpin");
  enter(brush, QStringLiteral("#FE"));
  enter(layer, QStringLiteral("#FE"));
  require_canvas(window)->setFocus();
  QApplication::processEvents();
  for (auto* spin : {&brush, &layer}) {
    auto& editor = editor_of(*spin);
    CHECK(editor.text().endsWith(QStringLiteral("#FE")));
    CHECK(spin->toolTip().contains(QStringLiteral("#FE")));
    const auto margins = editor.textMargins();
    CHECK(editor.fontMetrics().horizontalAdvance(editor.text()) <=
          editor.contentsRect().width() - margins.left() - margins.right() - 4);
  }
  auto* options_bar = window.findChild<QToolBar*>(QStringLiteral("Options"));
  auto* layers_dock = window.findChild<QWidget*>(QStringLiteral("layersDock"));
  CHECK(options_bar != nullptr && layers_dock != nullptr);
  if (options_bar != nullptr && layers_dock != nullptr) {
    save_widget_artifact("issue_891_options_bar", *options_bar);
    save_widget_artifact("issue_891_layers_panel", *layers_dock);
  }
  save_widget_artifact("issue_891_window", window);
}

}  // namespace

std::vector<patchy::test::TestCase> exact_opacity_tests() {
  return {
      {"ui_exact_opacity_value_keeps_whole_percentages", ui_exact_opacity_value_keeps_whole_percentages},
      {"ui_exact_opacity_field_reads_hex_and_percentages", ui_exact_opacity_field_reads_hex_and_percentages},
      {"ui_exact_opacity_is_replaced_by_the_percentage_controls",
       ui_exact_opacity_is_replaced_by_the_percentage_controls},
      {"ui_exact_opacity_strokes_paint_the_typed_alpha", ui_exact_opacity_strokes_paint_the_typed_alpha},
      {"ui_exact_opacity_layer_survives_export_psd_and_undo", ui_exact_opacity_layer_survives_export_psd_and_undo},
      {"ui_exact_opacity_restores_for_brush_and_eraser_apart", ui_exact_opacity_restores_for_brush_and_eraser_apart},
      {"ui_exact_opacity_shows_in_the_options_bar_and_layers_panel",
       ui_exact_opacity_shows_in_the_options_bar_and_layers_panel},
  };
}
