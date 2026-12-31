// Picking alpha with a color (GitHub issue 891, docs/pick-tool.md "Alpha and Pick Opacity"): the
// Info panel and the status bar show a pixel's alpha, and Pick Opacity on the Pick tool's bar makes
// a foreground pick set the painting tools' Opacity to it. Covers which tools and picks set it, the
// Layer and Size choices, a drag over one color, 16 and 32-bit documents, the pen button's pick and
// the stored setting.
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/layer.hpp"
#include "core/pixel_buffer.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_types.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/modifier_names.hpp"
#include "ui/opacity_spin_box.hpp"
#include "ui/opacity_value.hpp"
#include "ui/panel_column.hpp"
#include "ui/tool_modifier_style.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QPointingDevice>
#include <QPushButton>
#include <QStatusBar>
#include <QTabletEvent>
#include <QToolBar>
#include <QWidget>

#include <array>
#include <cstdio>
#include <memory>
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

const QColor kRed(200, 30, 30);
const QColor kBlue(20, 60, 180);

// Middles of the swatches of swatch_document, by the alpha they hold.
constexpr QPoint k255(8, 20);
constexpr QPoint k254(24, 20);
constexpr QPoint k128(40, 20);
constexpr QPoint k0(56, 20);

// One red layer whose 16 pixel wide columns hold alpha 255, 254, 128 and 0.
patchy::Document swatch_document() {
  patchy::Document document(64, 40, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(64, 40, patchy::PixelFormat::rgba8(), Qt::transparent);
  const std::array<int, 3> alphas{255, 254, 128};
  for (int column = 0; column < 3; ++column) {
    fill_pixel_rect(pixels, QRect(column * 16, 0, 16, 40),
                    QColor(kRed.red(), kRed.green(), kRed.blue(), alphas[static_cast<std::size_t>(column)]));
  }
  document.set_active_layer(document.add_pixel_layer("Swatches", std::move(pixels)).id());
  return document;
}

struct PickWindow {
  std::unique_ptr<MainWindow> window{std::make_unique<MainWindow>()};
  CanvasWidget* canvas{nullptr};

  explicit PickWindow(patchy::Document document = swatch_document()) {
    window->add_document_session(std::move(document), QStringLiteral("Swatches"));
    show_window(*window);
    window->resize(1400, 860);
    canvas = require_canvas(*window);
    canvas->set_zoom(8.0);
    QApplication::processEvents();
  }

  void tool(const char* action) const {
    require_action(*window, action)->trigger();
    QApplication::processEvents();
  }

  [[nodiscard]] QCheckBox& check() const {
    auto* box = window->findChild<QCheckBox*>(QStringLiteral("eyedropperPicksOpacityCheck"));
    if (box == nullptr) {
      throw std::runtime_error("no Pick Opacity checkbox");
    }
    return *box;
  }

  [[nodiscard]] OpacitySpinBox& field() const {
    auto* spin = window->findChild<OpacitySpinBox*>(QStringLiteral("brushOpacitySpin"));
    if (spin == nullptr) {
      throw std::runtime_error("no Opacity field");
    }
    return *spin;
  }

  [[nodiscard]] QPoint at(QPoint document_point) const {
    return canvas->widget_position_for_document_point(document_point) + QPoint(3, 3);
  }

  void pick(QPoint document_point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) const {
    send_mouse(*canvas, QEvent::MouseButtonPress, at(document_point), Qt::LeftButton, Qt::LeftButton, modifiers);
    send_mouse(*canvas, QEvent::MouseButtonRelease, at(document_point), Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::processEvents();
  }

  [[nodiscard]] QString status() const { return window->statusBar()->currentMessage(); }
  [[nodiscard]] OpacityValue opacity() const { return canvas->brush_opacity_value(); }
  void set_percent(int percent) const { field().set_opacity(OpacityValue::from_percent(percent)); }
};

void check_opacity(const PickWindow& f, OpacityValue expected, const char* what) {
  if (f.opacity() != expected || f.field().opacity() != expected) {
    std::fprintf(stderr, "  %s: canvas alpha %d, field alpha %d, expected %d\n", what, f.opacity().alpha(),
                 f.field().opacity().alpha(), expected.alpha());
  }
  CHECK(f.opacity() == expected);
  CHECK(f.field().opacity() == expected);
}

QVariant stored(const char* key) {
  auto settings = patchy::ui::app_settings();
  settings.sync();
  return settings.value(QLatin1String(key));
}

void ui_pick_opacity_sets_the_brush_opacity() {
  PickWindow f;
  f.tool("toolBrushAction");
  CHECK(!f.check().isVisible());
  f.tool("toolPickAction");
  CHECK(f.check().isVisible() && !f.check().isChecked());
  CHECK(f.check().text() == QStringLiteral("Pick Opacity"));

  // Off: the message names the alpha, and Opacity stays.
  f.pick(k254);
  CHECK(color_close(f.canvas->primary_color(), kRed, 1) && f.canvas->primary_color().alpha() == 255);
  CHECK(f.status().contains(QStringLiteral("Picked color")));
  CHECK(f.status().contains(QStringLiteral("Alpha: 254 (#FE)")));
  check_opacity(f, OpacityValue::from_percent(100), "checkbox off");

  f.check().click();
  f.pick(k254);
  check_opacity(f, OpacityValue::from_alpha(254), "alpha 254");
  CHECK(f.canvas->primary_color().alpha() == 255);
  f.tool("toolBrushAction");
  CHECK(f.field().isVisible() && f.field().text() == QStringLiteral("#FE"));
  check_opacity(f, OpacityValue::from_alpha(254), "back on the Brush");
  save_widget_artifact("issue_891_fu_brush_bar", *f.window->findChild<QToolBar*>(QStringLiteral("Options")));

  f.tool("toolPickAction");
  save_widget_artifact("issue_891_fu_pick_bar", *f.window->findChild<QToolBar*>(QStringLiteral("Options")));
  f.pick(k128);
  check_opacity(f, OpacityValue::from_percent(50), "alpha 128");
  CHECK(!f.opacity().is_exact());
  // A fully transparent spot says so and leaves Opacity alone.
  f.pick(k0);
  CHECK(f.status().contains(QStringLiteral("Alpha: 0 (#00)")));
  check_opacity(f, OpacityValue::from_percent(50), "alpha 0");
  f.pick(k255);
  CHECK(f.status().contains(QStringLiteral("Alpha: 255 (#FF)")));
  check_opacity(f, OpacityValue::from_percent(100), "alpha 255");

  // A background pick says the alpha and leaves Opacity alone, by Alt or by the bar's choice.
  f.canvas->set_secondary_color(QColor(1, 2, 3));
  f.pick(k254, Qt::AltModifier);
  CHECK(color_close(f.canvas->secondary_color(), kRed, 1));
  CHECK(f.status().contains(QStringLiteral("Picked background color")));
  CHECK(f.status().contains(QStringLiteral("Alpha: 254 (#FE)")));
  check_opacity(f, OpacityValue::from_percent(100), "Alt+click background");
  auto* background = f.window->findChild<QPushButton*>(QStringLiteral("eyedropperSetsBackgroundButton"));
  CHECK(background != nullptr);
  if (background != nullptr) {
    background->click();
    f.pick(k254);
    check_opacity(f, OpacityValue::from_percent(100), "background click");
    f.pick(k254, Qt::AltModifier);  // the foreground this time
    check_opacity(f, OpacityValue::from_alpha(254), "Alt+click foreground");
  }
}

// The erasers keep an Opacity of their own, whatever tool was active before the pick.
void ui_pick_opacity_leaves_the_erasers_alone() {
  PickWindow f;
  f.tool("toolPickAction");
  f.check().click();
  f.tool("toolEraserAction");
  f.set_percent(40);
  f.tool("toolPickAction");
  f.pick(k254);
  f.tool("toolBrushAction");
  check_opacity(f, OpacityValue::from_alpha(254), "Brush after Eraser, Pick");
  f.tool("toolEraserAction");
  check_opacity(f, OpacityValue::from_percent(40), "Eraser after the pick");
  // Alt+click with the Eraser takes the color only.
  f.canvas->set_primary_color(QColor(1, 2, 3));
  f.pick(k128, Qt::AltModifier);
  CHECK(color_close(f.canvas->primary_color(), kRed, 2));
  CHECK(f.status().contains(QStringLiteral("Alpha: 128 (#80)")));
  check_opacity(f, OpacityValue::from_percent(40), "Eraser Alt+click");
  f.tool("toolBrushAction");
  check_opacity(f, OpacityValue::from_alpha(254), "Brush after the Eraser's Alt+click");
}

// Alt+click sets Opacity in the tools whose bar shows the Brush's, and nowhere else.
void ui_pick_opacity_alt_click_follows_the_tool() {
  struct Case {
    const char* action;
    int vector_mode;  // the Line's Mode row; -1 for a tool without one
    bool sets;
  };
  PickWindow f;
  f.tool("toolPickAction");
  f.check().click();
  auto* mode = f.window->findChild<QComboBox*>(QStringLiteral("vectorModeCombo"));
  CHECK(mode != nullptr);
  if (mode == nullptr) {
    return;
  }
  for (const auto& test : std::vector<Case>{{"toolBrushAction", -1, true},
                                            {"toolPatternStampAction", -1, true},
                                            {"toolLineAction", 2, true},
                                            {"toolLineAction", 0, false},
                                            {"toolEraserAction", -1, false},
                                            {"toolBackgroundEraserAction", -1, false},
                                            {"toolMagicEraserAction", -1, false},
                                            {"toolGradientAction", -1, false},
                                            {"toolFillAction", -1, false},
                                            {"toolSmudgeAction", -1, false},
                                            {"toolMixerBrushAction", -1, false},
                                            {"toolColorReplacementAction", -1, false}}) {
    f.tool(test.action);
    if (test.vector_mode >= 0) {
      mode->setCurrentIndex(test.vector_mode);
      QApplication::processEvents();
      CHECK(f.field().isVisible() == test.sets);
    }
    f.set_percent(70);
    f.canvas->set_primary_color(QColor(1, 2, 3));
    f.pick(k254, Qt::AltModifier);
    CHECK(color_close(f.canvas->primary_color(), kRed, 1));
    check_opacity(f, test.sets ? OpacityValue::from_alpha(254) : OpacityValue::from_percent(70), test.action);
  }
  mode->setCurrentIndex(0);
  f.tool("toolBrushAction");
}

// The tooltip names the key the shortcut set gives the painting tools' pick, from the start.
void ui_pick_opacity_tooltip_names_the_pick_key() {
  const auto saved = patchy::ui::active_tool_modifier_style();
  SettingsValueRestorer modifiers(QStringLiteral("hotkeySets/toolModifiers"));
  for (const auto* style : {"patchy", "gimp", "krita"}) {
    patchy::ui::app_settings().setValue(QStringLiteral("hotkeySets/toolModifiers"), QString::fromLatin1(style));
    PickWindow f;
    const bool alt = std::string_view(style) == "patchy";
    const auto tip = f.check().toolTip();
    CHECK(tip.contains((alt ? patchy::ui::alt_key_name() : patchy::ui::ctrl_key_name()) + QStringLiteral("+click")));
    CHECK(!tip.contains(QLatin1Char('%')));
    f.tool("toolPickAction");
    f.check().setChecked(true);
    f.tool("toolBrushAction");
    f.pick(k254, alt ? Qt::AltModifier : Qt::ControlModifier);
    check_opacity(f, OpacityValue::from_alpha(254), style);
  }
  patchy::ui::set_active_tool_modifier_style(saved);
}

// The alpha comes from where the color does: the Layer choice and the Size square.
void ui_pick_opacity_reads_the_layer_choice_and_the_square() {
  auto document = swatch_document();
  const auto swatches = document.active_layer_id();
  patchy::Document stacked(64, 40, patchy::PixelFormat::rgba8());
  stacked.add_pixel_layer("Blue", solid_pixels(64, 40, patchy::PixelFormat::rgba8(), kBlue));
  auto& top = stacked.add_pixel_layer("Swatches", document.find_layer(*swatches)->pixels());
  const auto top_id = top.id();
  stacked.set_active_layer(top_id);
  PickWindow f(std::move(stacked));
  f.tool("toolPickAction");
  f.check().click();
  auto* layers = f.window->findChild<QComboBox*>(QStringLiteral("eyedropperSampleLayersCombo"));
  auto* size = f.window->findChild<QComboBox*>(QStringLiteral("eyedropperSampleSizeCombo"));
  CHECK(layers != nullptr && size != nullptr);
  if (layers == nullptr || size == nullptr) {
    return;
  }
  f.set_percent(70);
  f.pick(k254);  // All Layers: opaque over the blue layer
  check_opacity(f, OpacityValue::from_percent(100), "All Layers");
  layers->setCurrentIndex(0);
  f.pick(k254);
  CHECK(f.canvas->primary_color() == kRed);
  check_opacity(f, OpacityValue::from_alpha(254), "Current Layer");
  f.pick(k0);  // nothing on this layer: neither the color nor Opacity changes
  CHECK(f.canvas->primary_color() == kRed);
  check_opacity(f, OpacityValue::from_alpha(254), "Current Layer, transparent");

  // The mean over the square: 3 by 3 on the edge of the 128 swatch is two columns of 128 and
  // one of 0, and the color is still the red alone.
  size->setCurrentIndex(size->findData(3));
  f.pick(QPoint(47, 20));
  CHECK(f.canvas->primary_color() == kRed);
  CHECK(f.status().contains(QStringLiteral("Alpha: 85 (#55)")));
  check_opacity(f, OpacityValue::from_alpha(85), "3 by 3, Current Layer");
  // Clipped at the document's corner: only the pixels inside count.
  f.pick(QPoint(0, 0));
  check_opacity(f, OpacityValue::from_percent(100), "3 by 3, corner");
  layers->setCurrentIndex(1);  // Current & Below has the blue layer under it
  f.set_percent(70);
  f.pick(QPoint(47, 20));
  check_opacity(f, OpacityValue::from_percent(100), "3 by 3, Current & Below");
  size->setCurrentIndex(0);

  // The layer's own opacity and mask count in Current Layer.
  layers->setCurrentIndex(0);
  auto* layer = Access::document(*f.window).find_layer(top_id);
  CHECK(layer != nullptr);
  if (layer != nullptr) {
    layer->set_opacity(254.0F / 255.0F);
    f.pick(k255);
    check_opacity(f, OpacityValue::from_alpha(254), "layer opacity");
    layer->set_opacity(1.0F);
    patchy::PixelBuffer mask(64, 40, patchy::PixelFormat::gray8());
    mask.clear(64);
    layer->set_mask(patchy::LayerMask{patchy::Rect{0, 0, 64, 40}, std::move(mask), 255, false});
    f.pick(k255);
    check_opacity(f, OpacityValue::from_alpha(64), "layer mask");
  }
}

// One layer alone: an averaged square of the merged image keeps its transparency, and Opacity on
// its edge to nothing is the mean, not the painted pixels' own.
void ui_pick_opacity_averages_the_merged_alpha() {
  PickWindow f;
  f.tool("toolPickAction");
  f.check().click();
  auto* size = f.window->findChild<QComboBox*>(QStringLiteral("eyedropperSampleSizeCombo"));
  CHECK(size != nullptr);
  if (size == nullptr) {
    return;
  }
  size->setCurrentIndex(size->findData(3));
  f.pick(QPoint(47, 20));
  CHECK(color_close(f.canvas->primary_color(), kRed, 1));
  check_opacity(f, OpacityValue::from_alpha(85), "3 by 3, All Layers");
  f.pick(k0);
  check_opacity(f, OpacityValue::from_alpha(85), "3 by 3, transparent");
}

// A drag over one color with several alphas: each move updates the message and Opacity, and the
// settings file is written once, after the release (GitHub #478).
void ui_pick_opacity_follows_a_drag_over_one_color() {
  PickWindow f;
  f.tool("toolPickAction");
  f.check().click();
  auto* layers = f.window->findChild<QComboBox*>(QStringLiteral("eyedropperSampleLayersCombo"));
  CHECK(layers != nullptr);
  if (layers == nullptr) {
    return;
  }
  layers->setCurrentIndex(0);  // the layer's exact bytes: the same red at every alpha
  f.set_percent(70);
  Access::save_tool_settings(*f.window);
  process_events_for(300);
  CHECK(stored("tools/brushOpacity").toInt() == 70);
  int colors = 0;
  f.canvas->set_color_picked_callback([&](QColor color) {
    ++colors;
    CHECK(color == kRed);
  });
  const auto move = [&](QPoint point) {
    send_mouse(*f.canvas, QEvent::MouseMove, f.at(point), Qt::NoButton, Qt::LeftButton);
    process_events_for(300);  // longer than the settings debounce
  };
  send_mouse(*f.canvas, QEvent::MouseButtonPress, f.at(k255), Qt::LeftButton, Qt::LeftButton);
  QApplication::processEvents();
  check_opacity(f, OpacityValue::from_percent(100), "press");
  move(k254);
  CHECK(f.status().contains(QStringLiteral("Alpha: 254 (#FE)")));
  check_opacity(f, OpacityValue::from_alpha(254), "first move");
  move(k128);
  CHECK(f.status().contains(QStringLiteral("Alpha: 128 (#80)")));
  check_opacity(f, OpacityValue::from_percent(50), "second move");
  CHECK(stored("tools/brushOpacity").toInt() == 70);
  move(k254);
  CHECK(stored("tools/brushOpacity").toInt() == 70 && !stored("tools/brushOpacityAlpha").isValid());
  send_mouse(*f.canvas, QEvent::MouseButtonRelease, f.at(k254), Qt::LeftButton, Qt::NoButton);
  process_events_for(400);
  CHECK(colors == 1);  // the panels heard of the color once
  check_opacity(f, OpacityValue::from_alpha(254), "release");
  CHECK(stored("tools/brushOpacity").toInt() == 100 && stored("tools/brushOpacityAlpha").toInt() == 254);
}

// 16 and 32-bit documents keep the exact alpha, whatever the Layer and Size choices.
void ui_pick_opacity_reads_deep_documents() {
  for (const auto depth : {patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto document = swatch_document();
    patchy::convert_document_depth(document, depth);
    PickWindow f(std::move(document));
    f.tool("toolPickAction");
    f.check().setChecked(true);  // the first window stored it on
    auto* layers = f.window->findChild<QComboBox*>(QStringLiteral("eyedropperSampleLayersCombo"));
    auto* size = f.window->findChild<QComboBox*>(QStringLiteral("eyedropperSampleSizeCombo"));
    auto* info = f.window->findChild<QLabel*>(QStringLiteral("canvasInfoLabel"));
    CHECK(layers != nullptr && size != nullptr && info != nullptr);
    if (layers == nullptr || size == nullptr || info == nullptr) {
      return;
    }
    for (const int choice : {2, 1, 0}) {
      layers->setCurrentIndex(choice);
      const auto what = std::to_string(static_cast<int>(depth)) + " depth, choice " + std::to_string(choice);
      f.set_percent(70);
      f.pick(k254);
      CHECK(color_close(f.canvas->primary_color(), kRed, 1));
      check_opacity(f, OpacityValue::from_alpha(254), (what + ", 254").c_str());
      f.pick(k128);
      check_opacity(f, OpacityValue::from_percent(50), (what + ", 128").c_str());
      f.pick(k0);
      check_opacity(f, OpacityValue::from_percent(50), (what + ", 0").c_str());
      size->setCurrentIndex(size->findData(3));
      f.pick(QPoint(47, 20));
      check_opacity(f, OpacityValue::from_alpha(85), (what + ", 3 by 3").c_str());
      size->setCurrentIndex(0);
    }
    send_mouse(*f.canvas, QEvent::MouseMove, f.at(k254), Qt::NoButton, Qt::NoButton);
    CHECK(info->text().contains(QStringLiteral("Alpha: 254 (#FE)")));
  }
}

// The pen button's Pick Color action follows the same rules.
void ui_pick_opacity_applies_to_the_pen_button_pick() {
  PickWindow f;
  f.tool("toolPickAction");
  f.check().click();
  const auto pen_pick = [&](QPoint point) {
    f.canvas->set_primary_color(QColor(1, 2, 3));
    send_tablet(*f.canvas, QEvent::TabletPress, f.at(point), 1.0, Qt::MiddleButton, Qt::MiddleButton);
    send_tablet(*f.canvas, QEvent::TabletRelease, f.at(point), 0.0, Qt::MiddleButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(color_close(f.canvas->primary_color(), kRed, 1));
  };
  f.tool("toolBrushAction");
  f.set_percent(70);
  pen_pick(k254);
  check_opacity(f, OpacityValue::from_alpha(254), "pen, Brush");
  process_events_for(400);
  CHECK(stored("tools/brushOpacityAlpha").toInt() == 254);
  f.tool("toolEraserAction");
  f.set_percent(40);
  pen_pick(k254);
  check_opacity(f, OpacityValue::from_percent(40), "pen, Eraser");
  // The pen's cursor over the window is the application's (update_pen_cursor_override): end it, or
  // every later test finds an override cursor.
  const auto& pen = tablet_test_device(QPointingDevice::PointerType::Pen, QInputDevice::Capability::Pressure);
  const QPointF position(f.at(k254));
  QTabletEvent leave(QEvent::TabletLeaveProximity, &pen, position, position, 0.0, 0.0F, 0.0F, 0.0F, 0.0, 0.0F,
                     Qt::NoModifier, Qt::NoButton, Qt::NoButton);
  QApplication::sendEvent(qApp, &leave);
  CHECK(QApplication::overrideCursor() == nullptr);
}

void ui_pick_opacity_setting_restores_on_the_next_launch() {
  {
    PickWindow f;
    f.tool("toolPickAction");
    CHECK(!f.check().isChecked());
    f.check().click();
    CHECK(stored("tools/eyedropperPicksOpacity").toBool());
  }
  {
    PickWindow f;
    f.tool("toolPickAction");
    CHECK(f.check().isChecked());
    f.pick(k254);
    check_opacity(f, OpacityValue::from_alpha(254), "next launch");
    // A second document keeps the choice.
    f.window->add_document_session(swatch_document(), QStringLiteral("Second"));
    QApplication::processEvents();
    f.canvas = require_canvas(*f.window);
    f.canvas->set_zoom(8.0);
    QApplication::processEvents();
    f.pick(k128);
    check_opacity(f, OpacityValue::from_percent(50), "second document");
    f.check().click();
    CHECK(!stored("tools/eyedropperPicksOpacity").toBool());
  }
  // An unreadable key is off.
  patchy::ui::app_settings().setValue(QStringLiteral("tools/eyedropperPicksOpacity"), QStringLiteral("junk"));
  PickWindow f;
  CHECK(!f.check().isChecked());
}

// The Info panel's lines, the alpha among them, fit the panel: 8-bit, a palette document whose
// color has a name, and 32 bits, which has the most lines. The shots are the issue's pictures.
void ui_info_panel_shows_the_alpha() {
  for (const char* kind : {"8bit", "palette", "32bit"}) {
    auto document = swatch_document();
    if (std::string_view(kind) == "palette") {
      patchy::DocumentPaletteEditing editing;
      editing.palette.colors = {patchy::RgbColor{200, 30, 30}, patchy::RgbColor{20, 60, 180}};
      editing.palette.names = {"Brick red", "Blue"};
      document.palette_editing() = editing;
    } else if (std::string_view(kind) == "32bit") {
      patchy::convert_document_depth(document, patchy::BitDepth::Float32);
    }
    PickWindow f(std::move(document));
    auto* column = Access::panel_column(*f.window);
    column->set_panel_expanded(QStringLiteral("infoDock"), true);
    QApplication::processEvents();
    process_events_for(50);
    auto* info = f.window->findChild<QLabel*>(QStringLiteral("canvasInfoLabel"));
    auto* section = column->section_widget(QStringLiteral("infoDock"));
    CHECK(info != nullptr && section != nullptr);
    if (info == nullptr || section == nullptr) {
      return;
    }
    send_mouse(*f.canvas, QEvent::MouseMove, f.at(k254), Qt::NoButton, Qt::NoButton);
    process_events_for(50);
    save_widget_artifact(std::string("issue_891_fu_info_panel_") + kind, *section);
    std::printf("  %s: label %d px of %d needed, section %d px\n", kind, info->height(),
                info->heightForWidth(info->width()), section->height());
    CHECK(info->text().contains(QStringLiteral("Alpha: 254 (#FE)")));
    CHECK(info->heightForWidth(info->width()) <= info->height());
    CHECK(info->mapTo(section, QPoint(0, info->height())).y() <= section->height());
    send_mouse(*f.canvas, QEvent::MouseMove, f.at(k0), Qt::NoButton, Qt::NoButton);
    CHECK(info->text().contains(QStringLiteral("Alpha: 0 (#00)")));
  }
}

}  // namespace

std::vector<patchy::test::TestCase> pick_opacity_tests() {
  return {
      {"ui_pick_opacity_sets_the_brush_opacity", ui_pick_opacity_sets_the_brush_opacity},
      {"ui_pick_opacity_leaves_the_erasers_alone", ui_pick_opacity_leaves_the_erasers_alone},
      {"ui_pick_opacity_alt_click_follows_the_tool", ui_pick_opacity_alt_click_follows_the_tool},
      {"ui_pick_opacity_tooltip_names_the_pick_key", ui_pick_opacity_tooltip_names_the_pick_key},
      {"ui_pick_opacity_reads_the_layer_choice_and_the_square",
       ui_pick_opacity_reads_the_layer_choice_and_the_square},
      {"ui_pick_opacity_averages_the_merged_alpha", ui_pick_opacity_averages_the_merged_alpha},
      {"ui_pick_opacity_follows_a_drag_over_one_color", ui_pick_opacity_follows_a_drag_over_one_color},
      {"ui_pick_opacity_reads_deep_documents", ui_pick_opacity_reads_deep_documents},
      {"ui_pick_opacity_applies_to_the_pen_button_pick", ui_pick_opacity_applies_to_the_pen_button_pick},
      {"ui_pick_opacity_setting_restores_on_the_next_launch", ui_pick_opacity_setting_restores_on_the_next_launch},
      {"ui_info_panel_shows_the_alpha", ui_info_panel_shows_the_alpha},
  };
}
