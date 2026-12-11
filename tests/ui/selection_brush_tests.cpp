// The Selection Brush (GitHub issue 801; docs/selection-brush.md): a brush in the Lasso
// flyout that paints selection coverage. These tests drive the real tool through the canvas:
// the flyout and its options, strokes that add and subtract as one undo step each, the soft
// edge, the tint shown while a stroke is painted, queued moves and the stored options.
#include "core/document_depth.hpp"
#include "local_psd_fixtures.hpp"
#include "ui/qt_paths.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/main_window_shared.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTest>
#include <QToolButton>

#include <cstdint>
#include <iostream>
#include <list>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasTool;
using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;
using SelectionMode = patchy::ui::CanvasWidget::SelectionMode;

constexpr const char* kSelectionBrushSettingsKeys[] = {
    "tools/selectionBrushSize", "tools/selectionBrushHardness", "tools/selectionBrushOverlayColor",
    "tools/selectionBrushOverlayOpacity", "tools/selectionBrushOpacity", "tools/activeTool"};

std::list<SettingsValueRestorer> clear_selection_brush_settings() {
  std::list<SettingsValueRestorer> restorers;
  auto settings = patchy::ui::app_settings();
  for (const char* key : kSelectionBrushSettingsKeys) {
    restorers.emplace_back(QString::fromLatin1(key));
    settings.remove(QLatin1String(key));
  }
  settings.sync();
  return restorers;
}

patchy::Document white_document(int width, int height) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Art", solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  return document;
}

QPoint widget_point(const CanvasWidget& canvas, QPoint document_point) {
  return canvas.widget_position_for_document_point(document_point);
}

// One left-button stroke through `points` (document pixels), with `modifiers` held throughout.
void paint_stroke(CanvasWidget& canvas, const std::vector<QPoint>& points,
                  Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  send_mouse(canvas, QEvent::MouseButtonPress, widget_point(canvas, points.front()), Qt::LeftButton, Qt::LeftButton,
             modifiers);
  for (std::size_t index = 1; index < points.size(); ++index) {
    send_mouse(canvas, QEvent::MouseMove, widget_point(canvas, points[index]), Qt::NoButton, Qt::LeftButton,
               modifiers);
  }
  send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(canvas, points.back()), Qt::LeftButton, Qt::NoButton,
             modifiers);
  QApplication::processEvents();
}

void wait_for_render(CanvasWidget& canvas) {
  for (int wait = 0; wait < 200 && !canvas.render_settled(); ++wait) {
    canvas.repaint();
    QApplication::processEvents();
  }
}

QString last_history_label(patchy::ui::MainWindow& window) {
  auto* list = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  CHECK(list != nullptr);
  if (list == nullptr || list->count() == 0) {
    return {};
  }
  return list->item(list->count() - 1)->text();
}

int history_count(patchy::ui::MainWindow& window) {
  auto* list = window.findChild<QListWidget*>(QStringLiteral("historyList"));
  return list == nullptr ? 0 : list->count();
}

void post_move(QWidget& widget, QPoint position) {
  QApplication::postEvent(&widget, new QMouseEvent(QEvent::MouseMove, QPointF(position),
                                                   QPointF(widget.mapToGlobal(position)), Qt::NoButton,
                                                   Qt::LeftButton, Qt::NoModifier));
}

void deliver_move(QWidget& widget, QPoint position) {
  QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(widget.mapToGlobal(position)), Qt::NoButton,
                    Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&widget, &event);
}

// The tool joins the Lasso group after the Magnetic Lasso, with its own permanent command
// id and no key of its own; Shift+L reaches it.
void ui_selection_brush_is_in_the_lasso_flyout() {
  auto&& [window, canvas] = ShownWindowFixture{};
  auto* lasso_button = window.findChild<QToolButton*>(QStringLiteral("lassoToolButton"));
  CHECK(lasso_button != nullptr && lasso_button->menu() != nullptr);
  if (lasso_button == nullptr || lasso_button->menu() == nullptr) {
    return;
  }
  auto* selection_brush = require_action(window, "toolSelectionBrushAction");
  auto* magnetic = require_action(window, "toolMagneticLassoAction");
  const auto actions = lasso_button->menu()->actions();
  CHECK(actions.contains(selection_brush));
  CHECK(actions.indexOf(selection_brush) == actions.indexOf(magnetic) + 1);
  CHECK(!selection_brush->icon().isNull());
  CHECK(selection_brush->shortcut().isEmpty());
  CHECK(selection_brush->text().contains(QStringLiteral("Selection Brush")));

  const auto* command = window.hotkey_registry().find_command(QStringLiteral("tools.selection_brush"));
  CHECK(command != nullptr);
  if (command != nullptr) {
    CHECK(command->action == selection_brush);
    CHECK(command->category == QStringLiteral("tools"));
  }
  CHECK(patchy::ui::tool_hotkey_id(CanvasTool::SelectionBrush) == QStringLiteral("tools.selection_brush"));

  selection_brush->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == CanvasTool::SelectionBrush);
  CHECK(lasso_button->defaultAction() == selection_brush);
  // The tool has Add and Subtract only, and starts on Add.
  CHECK(canvas->selection_mode() == SelectionMode::Add);

  // Shift+L walks the group: Lasso, Polygonal, Magnetic, Selection Brush, and around.
  require_action(window, "toolLassoAction")->trigger();
  QApplication::processEvents();
  for (const auto expected : {CanvasTool::PolygonLasso, CanvasTool::MagneticLasso, CanvasTool::SelectionBrush,
                              CanvasTool::Lasso}) {
    QTest::keyClick(canvas, Qt::Key_L, Qt::ShiftModifier);
    QApplication::processEvents();
    CHECK(canvas->tool() == expected);
  }

  // The flyout as the card shows it.
  selection_brush->trigger();
  QApplication::processEvents();
  auto* menu = lasso_button->menu();
  menu->popup(lasso_button->mapToGlobal(QPoint(lasso_button->width() + 2, 0)));
  QApplication::processEvents();
  (void)capture_widget_artifact("ui_selection_brush_lasso_flyout", *menu);
  menu->close();
  QApplication::processEvents();
}

// The options bar: Add and Subtract (no New, no Intersect), Size, Hardness, and the overlay's
// color and opacity. The fields drive the canvas, and the bracket keys step them.
void ui_selection_brush_options_bar_drives_the_tool() {
  const auto restorers = clear_selection_brush_settings();
  auto&& [window, canvas] = ShownWindowFixture{};
  require_action(window, "toolSelectionBrushAction")->trigger();
  QApplication::processEvents();

  auto* add = require_action(window, "selectionAddModeAction");
  auto* subtract = require_action(window, "selectionSubtractModeAction");
  auto* fresh = require_action(window, "selectionNewModeAction");
  auto* intersect = require_action(window, "selectionIntersectModeAction");
  CHECK(add->isVisible());
  CHECK(subtract->isVisible());
  CHECK(!fresh->isVisible());
  CHECK(!intersect->isVisible());
  CHECK(add->isChecked());

  auto* size = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"));
  auto* size_slider = window.findChild<QSlider*>(QStringLiteral("selectionBrushSizeSlider"));
  auto* hardness = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"));
  auto* overlay_color = window.findChild<QPushButton*>(QStringLiteral("selectionBrushOverlayColorButton"));
  auto* overlay_opacity = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"));
  CHECK(size != nullptr && size_slider != nullptr && hardness != nullptr && overlay_color != nullptr &&
        overlay_opacity != nullptr);
  if (size == nullptr || size_slider == nullptr || hardness == nullptr || overlay_color == nullptr ||
      overlay_opacity == nullptr) {
    return;
  }
  for (QWidget* widget : std::initializer_list<QWidget*>{size, hardness, overlay_color, overlay_opacity}) {
    CHECK(widget->isVisible());
  }
  // The defaults: a hard 40 px brush and Quick Mask's red at 50%.
  CHECK(size->value() == 40);
  CHECK(hardness->value() == 100);
  CHECK(overlay_opacity->value() == 50);
  CHECK(canvas->selection_brush_overlay_color() == QColor(255, 0, 0));

  size->setValue(90);
  hardness->setValue(40);
  overlay_opacity->setValue(70);
  QApplication::processEvents();
  CHECK(canvas->selection_brush_size() == 90);
  CHECK(canvas->selection_brush_hardness() == 40);
  CHECK(canvas->selection_brush_overlay_opacity() == 70);

  // ] and [ step the tool's own Size, as they do the other brushes', and leave the Brush's.
  const auto brush_size_before = canvas->brush_size();
  require_action(window, "brushLargerAction")->trigger();
  QApplication::processEvents();
  CHECK(size->value() > 90);
  CHECK(canvas->selection_brush_size() == size->value());
  require_action(window, "brushSmallerAction")->trigger();
  QApplication::processEvents();
  CHECK(size->value() == 90);
  CHECK(canvas->brush_size() == brush_size_before);
  // Shift+] and Shift+[ step the Hardness to the next quarter.
  require_action(window, "brushHarderAction")->trigger();
  QApplication::processEvents();
  CHECK(hardness->value() == 50);
  require_action(window, "brushSofterAction")->trigger();
  require_action(window, "brushSofterAction")->trigger();
  QApplication::processEvents();
  CHECK(hardness->value() == 0);
  CHECK(canvas->selection_brush_hardness() == 0);

  // The Subtract button sets the tool's mode; the Add button sets it back.
  subtract->trigger();
  QApplication::processEvents();
  CHECK(canvas->selection_mode() == SelectionMode::Subtract);
  add->trigger();
  QApplication::processEvents();
  CHECK(canvas->selection_mode() == SelectionMode::Add);

  // Another selection tool keeps its own bar: no Selection Brush fields there.
  require_action(window, "toolLassoAction")->trigger();
  QApplication::processEvents();
  CHECK(!size->isVisible());
  CHECK(!hardness->isVisible());
  CHECK(!overlay_color->isVisible());
  CHECK(fresh->isVisible());

  require_action(window, "toolSelectionBrushAction")->trigger();
  QApplication::processEvents();
  size->setValue(60);
  hardness->setValue(100);
  overlay_opacity->setValue(50);
  QApplication::processEvents();
  (void)capture_widget_artifact("ui_selection_brush_options_bar", window);
}

// A stroke adds to the selection, an Alt stroke and a Subtract stroke take away, and each is
// one undo step named after the tool. The selection only changes on release.
void ui_selection_brush_adds_and_subtracts_one_undo_step_per_stroke() {
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(white_document(400, 300), QStringLiteral("Selection Brush"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  require_action(window, "toolSelectionBrushAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->tool() == CanvasTool::SelectionBrush);
  canvas->set_selection_brush_size(41);
  canvas->set_selection_brush_hardness(100);
  auto* undo_action = require_action_by_text(window, QStringLiteral("Undo"));
  auto* redo_action = require_action_by_text(window, QStringLiteral("Redo"));
  CHECK(!canvas->has_selection());
  const auto history_before = history_count(window);

  // With nothing selected, the first stroke starts a selection.
  send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(*canvas, QPoint(80, 100)), Qt::LeftButton,
             Qt::LeftButton);
  CHECK(canvas->selection_brush_stroke_active());
  send_mouse(*canvas, QEvent::MouseMove, widget_point(*canvas, QPoint(200, 100)), Qt::NoButton, Qt::LeftButton);
  CHECK(!canvas->has_selection());  // the stroke is committed on release
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(*canvas, QPoint(200, 100)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  CHECK(!canvas->selection_brush_stroke_active());
  CHECK(canvas->has_selection());
  CHECK(history_count(window) == history_before + 1);
  CHECK(last_history_label(window) == QStringLiteral("Selection Brush"));
  // Exactly where the stroke went: the capsule, a 20 px radius around the path.
  CHECK(canvas->selection_alpha_at(QPoint(80, 100)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 118)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 82)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 124)) == 0);
  CHECK(canvas->selection_alpha_at(QPoint(62, 100)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(56, 100)) == 0);
  CHECK(canvas->selection_alpha_at(QPoint(224, 100)) == 0);
  CHECK(canvas->selection_alpha_at(QPoint(300, 220)) == 0);
  // A hard brush leaves a hard selection.
  CHECK(!canvas->selection_has_partial_alpha());

  // A second stroke adds: both strokes are selected, and it is one more step.
  paint_stroke(*canvas, {QPoint(140, 100), QPoint(140, 220)});
  CHECK(history_count(window) == history_before + 2);
  CHECK(last_history_label(window) == QStringLiteral("Selection Brush"));
  CHECK(canvas->selection_alpha_at(QPoint(80, 100)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 220)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 160)) == 255);

  // Alt held at the press subtracts; the tool's own mode stays Add.
  paint_stroke(*canvas, {QPoint(140, 60), QPoint(140, 140)}, Qt::AltModifier);
  CHECK(canvas->selection_mode() == SelectionMode::Add);
  CHECK(history_count(window) == history_before + 3);
  CHECK(canvas->selection_alpha_at(QPoint(140, 100)) == 0);
  CHECK(canvas->selection_alpha_at(QPoint(140, 130)) == 0);
  CHECK(canvas->selection_alpha_at(QPoint(80, 100)) == 255);   // the first stroke's start stays
  CHECK(canvas->selection_alpha_at(QPoint(200, 100)) == 255);  // and its end
  CHECK(canvas->selection_alpha_at(QPoint(140, 220)) == 255);  // and the second stroke's end

  // One Undo per stroke, each restoring exactly the stroke before it.
  undo_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->selection_alpha_at(QPoint(140, 100)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 220)) == 255);
  undo_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->selection_alpha_at(QPoint(140, 100)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 220)) == 0);
  undo_action->trigger();
  QApplication::processEvents();
  CHECK(!canvas->has_selection());
  redo_action->trigger();
  QApplication::processEvents();
  CHECK(canvas->has_selection());
  CHECK(canvas->selection_alpha_at(QPoint(140, 100)) == 255);
  CHECK(canvas->selection_alpha_at(QPoint(140, 220)) == 0);

  // The Subtract mode subtracts without a key, and a click is a dab.
  canvas->set_selection_mode(SelectionMode::Subtract);
  paint_stroke(*canvas, {QPoint(80, 100), QPoint(80, 100)});
  CHECK(canvas->selection_alpha_at(QPoint(80, 100)) == 0);
  CHECK(canvas->selection_alpha_at(QPoint(200, 100)) == 255);
  // Shift adds while the tool's mode is Subtract.
  paint_stroke(*canvas, {QPoint(300, 60), QPoint(330, 60)}, Qt::ShiftModifier);
  CHECK(canvas->selection_alpha_at(QPoint(315, 60)) == 255);
  canvas->set_selection_mode(SelectionMode::Add);

  // Subtracting everything leaves no selection; a subtract stroke with nothing selected
  // changes nothing and records no step.
  canvas->clear_selection();
  QApplication::processEvents();
  const auto steps = history_count(window);
  paint_stroke(*canvas, {QPoint(100, 100), QPoint(160, 100)}, Qt::AltModifier);
  CHECK(canvas->has_selection());  // Alt has nothing to subtract from, so the stroke adds
  canvas->set_selection_mode(SelectionMode::Subtract);
  canvas->clear_selection();
  QApplication::processEvents();
  const auto steps_before_empty_subtract = history_count(window);
  paint_stroke(*canvas, {QPoint(100, 100), QPoint(160, 100)});
  CHECK(!canvas->has_selection());
  CHECK(history_count(window) == steps_before_empty_subtract);
  CHECK(steps_before_empty_subtract >= steps);
  canvas->set_selection_mode(SelectionMode::Add);

  // Esc during a stroke drops it: the selection is as it was and nothing is recorded.
  paint_stroke(*canvas, {QPoint(60, 60), QPoint(90, 60)});
  const auto before_cancel = canvas->selection_as_grayscale();
  const auto steps_before_cancel = history_count(window);
  send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(*canvas, QPoint(200, 200)), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, widget_point(*canvas, QPoint(260, 220)), Qt::NoButton, Qt::LeftButton);
  QTest::keyClick(canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->selection_brush_stroke_active());
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(*canvas, QPoint(260, 220)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  CHECK(history_count(window) == steps_before_cancel);
  const auto after_cancel = canvas->selection_as_grayscale();
  CHECK(std::equal(before_cancel.data().begin(), before_cancel.data().end(), after_cancel.data().begin(),
                   after_cancel.data().end()));
}

// A soft brush selects its edge in part, an Add over a soft selection takes the larger value
// per pixel, and a Subtract scales it down. 16 and 32-bit documents select the same pixels.
void ui_selection_brush_soft_edge_selects_partly_at_every_depth() {
  std::vector<std::uint8_t> reference;
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    auto document = white_document(360, 260);
    if (depth != patchy::BitDepth::UInt8) {
      patchy::convert_document_depth(document, depth);
    }
    patchy::ui::MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Soft"));
    QApplication::processEvents();
    auto* canvas = require_canvas(window);
    require_action(window, "toolSelectionBrushAction")->trigger();
    QApplication::processEvents();
    canvas->set_selection_brush_size(81);
    canvas->set_selection_brush_hardness(0);

    paint_stroke(*canvas, {QPoint(120, 130), QPoint(120, 130)});
    CHECK(canvas->has_selection());
    CHECK(canvas->selection_has_partial_alpha());
    CHECK(canvas->selection_alpha_at(QPoint(120, 130)) == 255);
    int previous = 255;
    for (int offset = 0; offset <= 40; ++offset) {
      const int value = canvas->selection_alpha_at(QPoint(120 + offset, 130));
      CHECK(value <= previous);
      previous = value;
    }
    const int halfway = canvas->selection_alpha_at(QPoint(140, 130));
    CHECK(halfway > 100 && halfway < 156);
    CHECK(canvas->selection_alpha_at(QPoint(161, 130)) == 0);

    // A second soft dab beside the first: where they overlap the larger value stays, so the
    // overlap is never more selected than either dab alone made it.
    const int rim_before = canvas->selection_alpha_at(QPoint(150, 130));
    paint_stroke(*canvas, {QPoint(180, 130), QPoint(180, 130)});
    const int rim_after = canvas->selection_alpha_at(QPoint(150, 130));
    CHECK(rim_after == rim_before);  // 30 px from both centers: the same value from each
    CHECK(canvas->selection_alpha_at(QPoint(180, 130)) == 255);

    // A soft subtract below the first dab scales the selection by what the stroke left:
    // its center is cleared, the first dab's center (on the subtract's rim) is untouched,
    // and halfway between, half of a half selected pixel remains.
    const int above_before = canvas->selection_alpha_at(QPoint(120, 110));
    const int between_before = canvas->selection_alpha_at(QPoint(120, 150));
    CHECK(between_before > 100 && between_before < 156);
    paint_stroke(*canvas, {QPoint(120, 170), QPoint(120, 170)}, Qt::AltModifier);
    CHECK(canvas->selection_alpha_at(QPoint(120, 170)) == 0);
    CHECK(canvas->selection_alpha_at(QPoint(120, 130)) == 255);
    CHECK(canvas->selection_alpha_at(QPoint(120, 110)) == above_before);
    const int between_after = canvas->selection_alpha_at(QPoint(120, 150));
    CHECK(between_after > 40 && between_after < 90);
    CHECK(between_after == between_before * (255 - between_before) / 255);

    const auto bytes = canvas->selection_as_grayscale();
    std::vector<std::uint8_t> now(bytes.data().begin(), bytes.data().end());
    if (reference.empty()) {
      reference = std::move(now);
    } else {
      CHECK(now == reference);  // the document's depth changes nothing about the selection
    }
  }
}

// The selected coverage stays tinted through release. Another tool shows the outline.
void ui_selection_brush_shows_overlay_while_painting() {
  const auto restorers = clear_selection_brush_settings();
  // White, with one colored block the stroke runs onto (the sampled points stay on white).
  patchy::Document document(2400, 1800, patchy::PixelFormat::rgba8());
  auto pixels = solid_pixels(2400, 1800, patchy::PixelFormat::rgba8(), QColor(Qt::white));
  fill_pixel_rect(pixels, QRect(900, 350, 900, 700), QColor(64, 132, 196));
  fill_pixel_rect(pixels, QRect(1080, 520, 540, 360), QColor(240, 196, 72));
  document.add_pixel_layer("Art", std::move(pixels));
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Overlay"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  require_action(window, "toolSelectionBrushAction")->trigger();
  QApplication::processEvents();
  canvas->set_zoom(0.25);  // the whole canvas in view
  QApplication::processEvents();
  // Through the options bar, so the bar in the captures shows the brush that painted.
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"))->setValue(240);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(100);
  QApplication::processEvents();
  CHECK(canvas->selection_brush_size() == 240);
  wait_for_render(*canvas);

  const QPoint inside(700, 600);
  const QPoint outside(1900, 1500);
  const auto pixel = [canvas](QPoint document_point) {
    const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    const auto at = widget_point(*canvas, document_point) * image.devicePixelRatio();
    CHECK(image.rect().contains(at));
    return image.rect().contains(at) ? image.pixelColor(at) : QColor();
  };
  const auto plain = pixel(inside);
  CHECK(plain.red() > 240 && plain.green() > 240 && plain.blue() > 240);
  CHECK(canvas->selection_brush_overlay_pixels() == 0);

  send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(*canvas, QPoint(500, 600)), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, widget_point(*canvas, QPoint(900, 600)), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, widget_point(*canvas, QPoint(1100, 900)), Qt::NoButton, Qt::LeftButton);
  CHECK(canvas->selection_brush_stroke_active());
  // Quick Mask's red at 50% over white.
  const auto tinted = pixel(inside);
  CHECK(tinted.red() > 240);
  CHECK(tinted.green() > 100 && tinted.green() < 160);
  CHECK(tinted.blue() > 100 && tinted.blue() < 160);
  const auto untouched = pixel(outside);
  CHECK(untouched.red() > 240 && untouched.green() > 240 && untouched.blue() > 240);
  // A stroke on an empty selection allocates tiles only around its path.
  CHECK(canvas->selection_brush_overlay_pixels() > 0);
  CHECK(canvas->selection_brush_overlay_pixels() < 2400LL * 1800LL * 3 / 4);
  CHECK(!canvas->has_selection());
  (void)capture_widget_artifact("ui_selection_brush_overlay_while_painting", window);

  send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(*canvas, QPoint(1100, 900)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->has_selection());
  CHECK(!canvas->selection_brush_stroke_active());
  const auto after = pixel(inside);
  CHECK(after == tinted);
  (void)capture_widget_artifact("ui_selection_brush_result_with_tint", window);
  require_action(window, "toolLassoAction")->trigger();
  CHECK(pixel(inside) == plain);
  (void)capture_widget_artifact("ui_selection_brush_result_with_outline", window);
  require_action(window, "toolSelectionBrushAction")->trigger();
  CHECK(pixel(inside) == tinted);

  // The overlay takes the color and opacity the options give it.
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(100);
  canvas->set_selection_brush_overlay(QColor(0, 0, 255), 100);
  send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(*canvas, QPoint(1700, 500)), Qt::LeftButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, widget_point(*canvas, QPoint(1900, 500)), Qt::NoButton, Qt::LeftButton);
  const auto blue = pixel(QPoint(1800, 500));
  CHECK(blue.red() < 20 && blue.green() < 20 && blue.blue() > 235);
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(*canvas, QPoint(1900, 500)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
}

// Follow the same document points across a bend, including a release beyond the last move.
void ui_selection_brush_path_through_release() {
  const auto restorers = clear_selection_brush_settings();
  for (const bool fit : {true, false}) {
    auto document = white_document(1200, 900);
    patchy::ui::MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Selection"));
    auto* canvas = require_canvas(window);
    require_action(window, "toolSelectionBrushAction")->trigger();
    if (fit) {
      canvas->fit_to_view();
    } else {
      canvas->set_zoom(1.0);
    }
    QApplication::processEvents();
    window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(100);
    window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(100);
    wait_for_render(*canvas);
    const QPoint start(500, 410), bend(555, 465), last(620, 415), end(642, 420);
    for (const bool subtract : {false, true}) {
      window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"))->setValue(subtract ? 20 : 40);
      const auto modifiers = subtract ? Qt::AltModifier : Qt::NoModifier;
      const auto at = [&](QPoint point) { return widget_point(*canvas, point); };
      const auto pixel = [&](QPoint point) {
        const auto image = canvas->grab().toImage();
        return image.pixelColor(at(point) * image.devicePixelRatio());
      };
      const auto start_screen = at(start), end_screen = at(end);
      const auto cursor = canvas->cursor();
      CHECK(!cursor.pixmap().isNull());
      CHECK((cursor.hotSpot() - cursor.pixmap().rect().center()).manhattanLength() <= 2);
      send_mouse(*canvas, QEvent::MouseButtonPress, start_screen, Qt::LeftButton, Qt::LeftButton, modifiers);
      send_mouse(*canvas, QEvent::MouseMove, at(bend), Qt::NoButton, Qt::LeftButton, modifiers);
      send_mouse(*canvas, QEvent::MouseMove, at(last), Qt::NoButton, Qt::LeftButton, modifiers);
      CHECK(canvas->selection_brush_stroke_active());
      CHECK(at(start) == start_screen);
      CHECK(at(end) == end_screen);
      for (QPoint point : {start, bend, last}) {
        CHECK(subtract ? pixel(point).green() > 245 : pixel(point).green() < 10);
      }
      CHECK(pixel(QPoint(540, 395)).green() > 245);
      if (fit && subtract) {
        (void)capture_widget_artifact("ui_selection_brush_subtract_drag", window);
      }
      // The release adds a short final segment at the far end. Every rendered pixel
      // around the first bend, including its edge, should stay exactly where it was.
      const QRect bend_box(at(start - QPoint(25, 25)), at(bend + QPoint(20, 25)));
      const auto drag_image = canvas->grab(bend_box.normalized()).toImage();
      send_mouse(*canvas, QEvent::MouseButtonRelease, end_screen, Qt::LeftButton, Qt::NoButton, modifiers);
      CHECK(canvas->grab(bend_box.normalized()).toImage() == drag_image);
      for (QPoint point : {start, bend, last, end}) {
        CHECK(canvas->selection_alpha_at(point) == (subtract ? 0 : 255));
        CHECK(subtract ? pixel(point).green() > 245 : pixel(point).green() < 10);
      }
      CHECK(at(start) == start_screen);
      CHECK(at(end) == end_screen);
      CHECK(canvas->selection_alpha_at(QPoint(540, 395)) == 0);
      if (fit && subtract) {
        (void)capture_widget_artifact("ui_selection_brush_subtract_result", window);
      }
    }
  }
}

void ui_selection_brush_strength_and_visibility() {
  const auto restorers = clear_selection_brush_settings();
  auto document = white_document(440, 300);
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Soft selection"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1);
  QImage alpha(100, 80, QImage::Format_Grayscale8);
  alpha.fill(96);
  canvas->apply_selection_mask(QRect(120, 110, 100, 80), alpha, SelectionMode::Replace, QStringLiteral("Base"));
  require_action(window, "toolSelectionBrushAction")->trigger();
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"))->setValue(80);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(50);
  auto* opacity = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOpacitySpin"));
  CHECK(opacity != nullptr);
  opacity->setValue(50);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(100);
  wait_for_render(*canvas);
  const auto green = [&](QPoint p) {
    const auto image = canvas->grab().toImage();
    return image.pixelColor(widget_point(*canvas, p) * image.devicePixelRatio()).green();
  };
  const QPoint center(225, 150), edge(255, 150), base(150, 150);
  CHECK(green(base) == 159);
  opacity->setValue(0);
  const auto history = history_count(window);
  paint_stroke(*canvas, {center});
  CHECK(history_count(window) == history);
  CHECK(canvas->selection_alpha_at(center) == 0);
  opacity->setValue(50);
  paint_stroke(*canvas, {center});
  CHECK(canvas->selection_alpha_at(center) == 128);
  CHECK(canvas->selection_alpha_at(edge) > 0 && canvas->selection_alpha_at(edge) < 128);
  CHECK(green(edge) == 255 - canvas->selection_alpha_at(edge));
  (void)capture_widget_artifact("ui_selection_brush_soft_result", window);
  canvas->set_selection_brush_overlay(Qt::red, 0);
  CHECK(green(center) == 255);
  CHECK(canvas->selection_alpha_at(center) == 128);
  paint_stroke(*canvas, {center}, Qt::AltModifier);
  CHECK(canvas->selection_alpha_at(center) == 128 * 127 / 255);
  canvas->set_selection_brush_overlay(Qt::red, 100);
  canvas->set_view_rotation(30);
  CHECK(green(base) == 159);
  CHECK(green(center) == 255 - canvas->selection_alpha_at(center));
  canvas->set_view_rotation(0);
  canvas->set_extras_visible(false);
  CHECK(green(base) == 255);
  require_action(window, "toolLassoAction")->trigger();
  CHECK(!canvas->selection_edges_drawn());
  canvas->set_extras_visible(true);
  CHECK(canvas->selection_edges_drawn());
}

void ui_selection_brush_large_photo_preview() {
  const auto restorers = clear_selection_brush_settings();
  const auto file = patchy::test::local_format_fixture_path("selection", "801-selection-8000x6000.jpg");
  patchy::test::skip_unless_exists(file);
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::open_document_path(window, patchy::ui::to_qstring(file));
  auto* canvas = require_canvas(window);
  CHECK(MainWindowTestAccess::document(window).width() == 8000);
  QImage base(5800, 4400, QImage::Format_Grayscale8);
  base.fill(0);
  {
    QPainter mask(&base);
    mask.setPen(Qt::NoPen);
    mask.setBrush(Qt::white);
    mask.drawEllipse(QRect(1450, 1700, 1550, 1560));
    mask.setBrush(QColor(128, 128, 128));
    mask.drawEllipse(QRect(4950, 1220, 700, 700));
  }
  canvas->apply_selection_mask(QRect(540, 700, base.width(), base.height()), base, SelectionMode::Replace,
                               QStringLiteral("Base"));
  require_action(window, "toolSelectionBrushAction")->trigger();
  auto* size = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"));
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(60);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOpacitySpin"))->setValue(75);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(70);
  for (const bool fit : {true, false}) {
    if (fit) {
      canvas->fit_to_view();
    } else {
      canvas->center_view_on_document_point(QPointF(4000, 3000), 1.0);
    }
    size->setValue(fit ? 420 : 64);
    QApplication::processEvents();
    wait_for_render(*canvas);
    const QPoint center(4000, 3000);
    const QPoint start = center + (fit ? QPoint(-900, -300) : QPoint(-90, -35));
    const QPoint end = center + (fit ? QPoint(300, -400) : QPoint(70, -40));
    for (const bool subtract : {false, true}) {
      const auto modifiers = subtract ? Qt::AltModifier : Qt::NoModifier;
      const auto at = [&](QPoint p) { return widget_point(*canvas, p); };
      CHECK(canvas->rect().contains(at(start)) && canvas->rect().contains(at(end)));
      send_mouse(*canvas, QEvent::MouseButtonPress, at(start), Qt::LeftButton, Qt::LeftButton, modifiers);
      QElapsedTimer timer;
      timer.start();
      send_mouse(*canvas, QEvent::MouseMove, at(center), Qt::NoButton, Qt::LeftButton, modifiers);
      send_mouse(*canvas, QEvent::MouseMove, at(end), Qt::NoButton, Qt::LeftButton, modifiers);
      const auto drag_ms = timer.restart();
      send_mouse(*canvas, QEvent::MouseButtonRelease, at(end), Qt::LeftButton, Qt::NoButton, modifiers);
      canvas->repaint();
      const auto release_ms = timer.elapsed();
      std::cout << "[TIMING] Selection Brush " << (fit ? "fit" : "100%") << (subtract ? " Subtract" : " Add")
                << " two moves=" << drag_ms << " ms release and repaint=" << release_ms << " ms\n";
      if (fit && !subtract) {
        (void)capture_widget_artifact("ui_selection_brush_large_photo_result", *canvas);
      }
      CHECK(canvas->selection_alpha_at(center) == (subtract ? 47 : 191));
    }
  }
}

// The Wayland drag rule: queued moves coalesce, every point stays on the stroke's path, and
// the selection equals the one the same moves make sent one by one.
void ui_selection_brush_stroke_coalesces_queued_moves_and_keeps_its_path() {
  struct Result {
    std::vector<std::uint8_t> bytes;
    int coalesced{0};
  };
  const auto paint = [](bool queued) {
    auto document = white_document(700, 500);
    CanvasWidget canvas;
    canvas.resize(480, 360);
    canvas.set_document(&document);
    canvas.set_zoom(0.5);
    canvas.set_drag_move_coalescing_for_testing(queued ? CanvasWidget::DragMoveCoalescing::AllMoves
                                                       : CanvasWidget::DragMoveCoalescing::Off);
    canvas.show();
    QApplication::processEvents();
    canvas.set_tool(CanvasTool::SelectionBrush);
    canvas.set_selection_mode(SelectionMode::Add);
    canvas.set_selection_brush_size(31);
    canvas.set_selection_brush_hardness(60);
    // A zigzag: a stroke that kept only the latest queued point would cut its corners.
    std::vector<QPoint> path;
    for (int index = 0; index <= 60; ++index) {
      path.emplace_back(60 + index * 9, index % 2 == 0 ? 120 : 380);
    }
    wait_for_render(canvas);
    const auto before = canvas.render_cache_diagnostics();
    send_mouse(canvas, QEvent::MouseButtonPress, widget_point(canvas, path.front()), Qt::LeftButton, Qt::LeftButton);
    for (std::size_t index = 1; index < path.size(); ++index) {
      const auto position = widget_point(canvas, path[index]);
      if (queued) {
        post_move(canvas, position);
        if (index % 9 == 0) {
          QApplication::processEvents();
        }
      } else {
        deliver_move(canvas, position);
      }
    }
    QApplication::processEvents();
    QApplication::processEvents();
    send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(canvas, path.back()), Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    Result result;
    CHECK(canvas.has_selection());
    const auto bytes = canvas.selection_as_grayscale();
    result.bytes.assign(bytes.data().begin(), bytes.data().end());
    result.coalesced = canvas.render_cache_diagnostics().drag_moves_coalesced - before.drag_moves_coalesced;
    return result;
  };
  const auto sent = paint(false);
  const auto queued = paint(true);
  CHECK(sent.coalesced == 0);
  CHECK(queued.coalesced > 20);
  CHECK(!sent.bytes.empty());
  CHECK(sent.bytes == queued.bytes);
}

// Size, Hardness and the overlay are stored and come back on the next launch.
void ui_selection_brush_options_persist_across_windows() {
  const auto restorers = clear_selection_brush_settings();
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    require_action(window, "toolSelectionBrushAction")->trigger();
    QApplication::processEvents();
    auto* size = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"));
    auto* hardness = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"));
    auto* overlay_opacity = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"));
    CHECK(size != nullptr && hardness != nullptr && overlay_opacity != nullptr);
    if (size == nullptr || hardness == nullptr || overlay_opacity == nullptr) {
      return;
    }
    window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOpacitySpin"))->setValue(37);
    size->setValue(133);
    hardness->setValue(35);
    overlay_opacity->setValue(80);
    QApplication::processEvents();
    canvas->set_selection_brush_overlay(QColor(20, 200, 90), 80);
    MainWindowTestAccess::save_tool_settings(window);
    auto settings = patchy::ui::app_settings();
    CHECK(settings.value(QStringLiteral("tools/activeTool")).toString() == QStringLiteral("tools.selection_brush"));
    CHECK(settings.value(QStringLiteral("tools/selectionBrushSize")).toInt() == 133);
    CHECK(settings.value(QStringLiteral("tools/selectionBrushHardness")).toInt() == 35);
    CHECK(settings.value(QStringLiteral("tools/selectionBrushOverlayOpacity")).toInt() == 80);
    CHECK(settings.value(QStringLiteral("tools/selectionBrushOverlayColor")).toString() == QStringLiteral("#14c85a"));
  }
  {
    auto&& [window, canvas] = ShownWindowFixture{};
    CHECK(canvas->tool() == CanvasTool::SelectionBrush);
    CHECK(canvas->selection_brush_opacity() == 37);
    CHECK(canvas->selection_brush_size() == 133);
    CHECK(canvas->selection_brush_hardness() == 35);
    CHECK(canvas->selection_brush_overlay_opacity() == 80);
    CHECK(canvas->selection_brush_overlay_color() == QColor(20, 200, 90));
    auto* size = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"));
    auto* hardness = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"));
    auto* overlay_opacity = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"));
    CHECK(size != nullptr && size->value() == 133);
    CHECK(hardness != nullptr && hardness->value() == 35);
    CHECK(overlay_opacity != nullptr && overlay_opacity->value() == 80);
    // A second document in the same window paints with the same values.
    window.add_document_session(white_document(200, 200), QStringLiteral("Second"));
    QApplication::processEvents();
    auto* second = require_canvas(window);
    CHECK(second != canvas);
    CHECK(second->selection_brush_size() == 133);
    CHECK(second->selection_brush_hardness() == 35);
    CHECK(second->selection_brush_overlay_color() == QColor(20, 200, 90));
  }
  {
    // A malformed store falls back to the defaults.
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/selectionBrushSize"), QStringLiteral("huge"));
    settings.setValue(QStringLiteral("tools/selectionBrushHardness"), 900);
    settings.setValue(QStringLiteral("tools/selectionBrushOverlayColor"), QStringLiteral("not a color"));
    settings.setValue(QStringLiteral("tools/selectionBrushOverlayOpacity"), QStringLiteral("x"));
    settings.sync();
    auto&& [window, canvas] = ShownWindowFixture{};
    (void)window;
    CHECK(canvas->selection_brush_size() == 40);
    CHECK(canvas->selection_brush_hardness() == 100);
    CHECK(canvas->selection_brush_overlay_opacity() == 50);
    CHECK(canvas->selection_brush_overlay_color() == QColor(255, 0, 0));
  }
}

// The cursor is a brush circle of the tool's Size, and Alt+right-drag sets Size and Hardness.
void ui_selection_brush_alt_right_drag_sets_size_and_hardness() {
  auto&& [window, canvas] = ShownWindowFixture{};
  require_action(window, "toolSelectionBrushAction")->trigger();
  QApplication::processEvents();
  auto* size = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"));
  auto* hardness = window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"));
  CHECK(size != nullptr && hardness != nullptr);
  if (size == nullptr || hardness == nullptr) {
    return;
  }
  size->setValue(40);
  hardness->setValue(100);
  QApplication::processEvents();
  const auto brush_size_before = canvas->brush_size();
  const auto brush_softness_before = canvas->brush_softness();
  const auto origin = canvas->rect().center();
  send_mouse(*canvas, QEvent::MouseButtonPress, origin, Qt::RightButton, Qt::RightButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseMove, origin + QPoint(40, 50), Qt::NoButton, Qt::RightButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, origin + QPoint(40, 50), Qt::RightButton, Qt::NoButton,
             Qt::AltModifier);
  QApplication::processEvents();
  CHECK(canvas->selection_brush_size() > 40);       // dragged right: larger
  CHECK(canvas->selection_brush_hardness() == 100);  // dragged down: harder, already at the top
  CHECK(size->value() == canvas->selection_brush_size());
  send_mouse(*canvas, QEvent::MouseButtonPress, origin, Qt::RightButton, Qt::RightButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseMove, origin + QPoint(0, -100), Qt::NoButton, Qt::RightButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, origin + QPoint(0, -100), Qt::RightButton, Qt::NoButton,
             Qt::AltModifier);
  QApplication::processEvents();
  CHECK(canvas->selection_brush_hardness() < 100);  // dragged up: softer
  CHECK(hardness->value() == canvas->selection_brush_hardness());
  // The Brush family's own Size and Soft are untouched.
  CHECK(canvas->brush_size() == brush_size_before);
  CHECK(canvas->brush_softness() == brush_softness_before);
  // No stroke began: the gesture never selects.
  CHECK(!canvas->has_selection());
}

}  // namespace

std::vector<patchy::test::TestCase> selection_brush_ui_tests() {
  return {
      {"ui_selection_brush_is_in_the_lasso_flyout", ui_selection_brush_is_in_the_lasso_flyout},
      {"ui_selection_brush_options_bar_drives_the_tool", ui_selection_brush_options_bar_drives_the_tool},
      {"ui_selection_brush_adds_and_subtracts_one_undo_step_per_stroke",
       ui_selection_brush_adds_and_subtracts_one_undo_step_per_stroke},
      {"ui_selection_brush_soft_edge_selects_partly_at_every_depth",
       ui_selection_brush_soft_edge_selects_partly_at_every_depth},
      {"ui_selection_brush_shows_overlay_while_painting", ui_selection_brush_shows_overlay_while_painting},
      {"ui_selection_brush_strength_and_visibility", ui_selection_brush_strength_and_visibility},
      {"ui_selection_brush_large_photo_preview", ui_selection_brush_large_photo_preview},
      {"ui_selection_brush_path_through_release", ui_selection_brush_path_through_release},
      {"ui_selection_brush_stroke_coalesces_queued_moves_and_keeps_its_path",
       ui_selection_brush_stroke_coalesces_queued_moves_and_keeps_its_path},
      {"ui_selection_brush_options_persist_across_windows", ui_selection_brush_options_persist_across_windows},
      {"ui_selection_brush_alt_right_drag_sets_size_and_hardness",
       ui_selection_brush_alt_right_drag_sets_size_and_hardness},
  };
}
