// The Selection Brush (GitHub issue 801; docs/selection-brush.md): a brush in the Lasso
// flyout that paints selection coverage. These tests drive the real tool through the canvas:
// the flyout and its options, strokes that add and subtract as one undo step each, the soft
// edge, the tint shown while a stroke is painted, the marching ants drawn with it, the tint
// tiles a move patches, queued moves and the stored options.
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
#include <QBrush>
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

#include <algorithm>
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

// The selected coverage stays tinted through release. Another tool shows the outline alone.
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

// The marching ants' ink within `radius` pixels of `center`: the dark underlay and the light
// dash. Nothing else in the frames below is that dark or that light.
struct AntsInk {
  bool dark{false};
  bool light{false};
};

// A release traces the new outline on a worker; the ants on screen stay until it lands.
void wait_for_selection_outline(CanvasWidget& canvas) {
  QElapsedTimer timer;
  timer.start();
  while (canvas.selection_outline_tracing_for_testing() && timer.elapsed() < 5000) {
    QTest::qWait(5);
  }
  CHECK(!canvas.selection_outline_tracing_for_testing());
}

AntsInk ants_ink_near(const QImage& frame, QPoint center, int radius) {
  AntsInk ink;
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const QPoint at = center + QPoint(dx, dy);
      if (!frame.rect().contains(at)) {
        continue;
      }
      const QColor color(frame.pixel(at));
      ink.dark = ink.dark || (color.red() < 70 && color.green() < 70 && color.blue() < 70);
      ink.light = ink.light || (color.red() > 235 && color.green() > 235 && color.blue() > 235);
    }
  }
  return ink;
}

// GitHub issue 823: the tool shows the selection's marching ants together with the tint, on
// the report's setup (a 5001 x 4000 picture at 21%, Size 763, Hardness 88%, overlay red 75%).
// The ants are there when the tool is picked, stay while a stroke is painted, and follow the
// result of every Add and Subtract stroke at its release.
void ui_selection_brush_shows_marching_ants_with_the_tint() {
  const auto restorers = clear_selection_brush_settings();
  constexpr int kWidth = 5001;
  constexpr int kHeight = 4000;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  {
    // A stand-in for a photo: no pixel as dark or as light as the ants.
    QImage art(kWidth, kHeight, QImage::Format_RGBA8888);
    QPainter painter(&art);
    QLinearGradient sky(0, 0, 0, kHeight);
    sky.setColorAt(0.0, QColor(96, 132, 168));
    sky.setColorAt(1.0, QColor(112, 124, 92));
    painter.fillRect(art.rect(), sky);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(92, 128, 72));
    painter.drawRoundedRect(QRect(2380, 1010, 180, 420), 60, 60);
    QRadialGradient pumpkin(QPointF(2300, 2100), 1150);
    pumpkin.setColorAt(0.0, QColor(232, 150, 60));
    pumpkin.setColorAt(1.0, QColor(196, 104, 40));
    painter.setBrush(pumpkin);
    painter.drawEllipse(QRect(1400, 1300, 2100, 1700));
    painter.end();
    patchy::PixelBuffer pixels(kWidth, kHeight, patchy::PixelFormat::rgba8());
    for (int y = 0; y < kHeight; ++y) {
      const auto row = pixels.row(y);
      std::copy_n(art.constScanLine(y), row.size(), row.begin());
    }
    document.add_pixel_layer("Photo", std::move(pixels));
  }
  patchy::ui::MainWindow window;
  window.resize(1600, 1000);
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Pumpkin"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  // The pumpkin's left half, selected before the tool is picked.
  QImage base(1000, 1700, QImage::Format_Grayscale8);
  base.fill(0);
  {
    QPainter mask(&base);
    mask.setPen(Qt::NoPen);
    mask.setBrush(Qt::white);
    mask.drawEllipse(QRect(0, 0, 2100, 1700));
  }
  canvas->apply_selection_mask(QRect(1400, 1300, 1000, 1700), base, SelectionMode::Replace, QStringLiteral("Base"));
  require_action(window, "toolSelectionBrushAction")->trigger();
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"))->setValue(763);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(88);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(75);
  canvas->center_view_on_document_point(QPointF(kWidth / 2.0, kHeight / 2.0), 0.21);
  QApplication::processEvents();
  wait_for_render(*canvas);

  // The ants march: with the tool active the dash timer repaints the canvas. (Checked first:
  // the pinned dash phases below stop the timer.)
  {
    PaintCounterFilter counter;
    canvas->installEventFilter(&counter);
    QTest::qWait(400);
    canvas->removeEventFilter(&counter);
    CHECK(counter.paint_events >= 2);
  }

  const auto frame = [canvas] { return canvas->grab().toImage().convertToFormat(QImage::Format_RGB32); };
  const auto at = [canvas](QPoint document_point) { return widget_point(*canvas, document_point); };
  // A point of the outline shows the dark underlay at every dash phase and the light dash at
  // some; a point off the outline shows neither.
  const auto outlined = [&](QPoint document_point) {
    bool dark_always = true;
    bool light_once = false;
    for (int offset = 0; offset < 8; ++offset) {
      canvas->set_selection_dash_offset_for_testing(offset);
      const auto image = frame();
      const auto ink = ants_ink_near(image, at(document_point) * image.devicePixelRatio(), 4);
      dark_always = dark_always && ink.dark;
      light_once = light_once || ink.light;
    }
    return dark_always && light_once;
  };
  const auto plain = [&](QPoint document_point) {
    const auto image = frame();
    const auto ink = ants_ink_near(image, at(document_point) * image.devicePixelRatio(), 4);
    return !ink.dark && !ink.light;
  };
  const auto tinted = [&](QPoint document_point) {
    const auto image = frame();
    const QColor color(image.pixel(at(document_point) * image.devicePixelRatio()));
    return color.red() > 215 && color.green() < 70 && color.blue() < 50;
  };

  // Before a stroke: the tint and the ants of the selection made with another tool.
  const QPoint base_left(1400, 2150);     // the ellipse's leftmost point
  const QPoint base_cut(2400, 2150);      // on the straight right edge of the half ellipse
  const QPoint base_inside(1900, 2150);
  const QPoint outside(3900, 1500);
  CHECK(tinted(base_inside));
  CHECK(plain(base_inside));
  CHECK(plain(outside));
  CHECK(outlined(base_left));
  CHECK(outlined(base_cut));
  (void)capture_widget_artifact("ui_selection_brush_ants_before_stroke", window);

  // An Add stroke over the pumpkin's right half. The tip's edge fades over the last 12% of
  // its radius, and the outline runs where the coverage crosses one half: at 94% of it.
  const int reach = 381 * 94 / 100;
  const QPoint add_start(2300, 2150);
  const QPoint add_end(3150, 2150);
  send_mouse(*canvas, QEvent::MouseButtonPress, at(add_start), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(2700, 2150)), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, at(add_end), Qt::NoButton, Qt::LeftButton);
  CHECK(canvas->selection_brush_stroke_active());
  CHECK(tinted(QPoint(2700, 2150)));
  // While the stroke is painted the committed outline stays where it was.
  CHECK(outlined(base_left));
  CHECK(outlined(QPoint(2400, 1500)));  // the cut edge above the stroke
  (void)capture_widget_artifact("ui_selection_brush_ants_while_painting", window);
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(add_end), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  wait_for_selection_outline(*canvas);
  CHECK(canvas->has_selection());
  // After the release the outline follows the stroke: along its top edge, not through the
  // part of the old cut edge the stroke covered.
  CHECK(outlined(QPoint(2725, 2150 - reach)));
  CHECK(outlined(QPoint(2725, 2150 + reach)));
  CHECK(plain(QPoint(2400, 2000)));
  CHECK(tinted(QPoint(2400, 2000)));
  CHECK(outlined(base_left));
  CHECK(plain(outside));
  (void)capture_widget_artifact("ui_selection_brush_ants_after_stroke", window);

  // A Subtract stroke down the left side: the outline moves to the cut.
  const QPoint cut_start(1500, 1500);
  const QPoint cut_end(1500, 2800);
  send_mouse(*canvas, QEvent::MouseButtonPress, at(cut_start), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(1500, 2150)), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseMove, at(cut_end), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(cut_end), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  wait_for_selection_outline(*canvas);
  CHECK(canvas->selection_alpha_at(base_left + QPoint(40, 0)) == 0);
  CHECK(plain(base_left));
  CHECK(outlined(QPoint(1500 + reach, 2150)));
  (void)capture_widget_artifact("ui_selection_brush_ants_after_subtract", window);

  // View > Extras off hides both, as on every selection tool.
  canvas->set_extras_visible(false);
  CHECK(plain(QPoint(1500 + reach, 2150)));
  CHECK(!tinted(QPoint(2700, 2150)));
  canvas->set_extras_visible(true);
  CHECK(outlined(QPoint(1500 + reach, 2150)));
  // The overlay at 0% leaves the ants alone.
  canvas->set_selection_brush_overlay(Qt::red, 0);
  CHECK(!tinted(QPoint(2700, 2150)));
  CHECK(outlined(QPoint(1500 + reach, 2150)));
}

// GitHub issue 834 follow-up: the ants follow a stroke while it is painted, on the report's
// setup (5001 x 4000 at 21%, Size 763, Hardness 88%). The press lays its plane around the first
// dab, not over the canvas. The marching-ants tick hands what the stroke painted to a worker,
// which folds it into the result and traces it: the paint never retraces the committed outline
// during the stroke, and the live outline equals the one the release commits (the pixels at
// least half selected). An Add stroke, a Subtract stroke, and an Add stroke at 100%.
void ui_selection_brush_ants_follow_the_stroke_while_painting() {
  const auto restorers = clear_selection_brush_settings();
  constexpr int kWidth = 5001;
  constexpr int kHeight = 4000;
  patchy::Document document(kWidth, kHeight, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Photo",
                           solid_pixels(kWidth, kHeight, patchy::PixelFormat::rgba8(), QColor(128, 128, 128)));
  patchy::ui::MainWindow window;
  window.resize(1600, 1000);
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Live ants"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  require_action(window, "toolSelectionBrushAction")->trigger();
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"))->setValue(763);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(88);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(75);
  canvas->set_selection_mode(SelectionMode::Add);
  canvas->center_view_on_document_point(QPointF(kWidth / 2.0, kHeight / 2.0), 0.21);
  QApplication::processEvents();
  wait_for_render(*canvas);

  const auto at = [canvas](QPoint document_point) { return widget_point(*canvas, document_point); };
  // Waits for the live outline to catch up with everything painted so far.
  const auto live_until = [canvas](const auto& condition) {
    QElapsedTimer timer;
    timer.start();
    while (!(canvas->selection_brush_live_outline_settled_for_testing() && condition()) && timer.elapsed() < 5000) {
      QTest::qWait(10);
    }
    return canvas->selection_brush_live_outline_settled_for_testing() && condition();
  };
  // The dark underlay of the ants shows at every dash phase on the outline; nothing else in
  // these frames (gray, the red tint) is that dark.
  const auto ants_at = [canvas](QPoint document_point) {
    const auto image = canvas->grab().toImage().convertToFormat(QImage::Format_RGB32);
    return ants_ink_near(image, widget_point(*canvas, document_point) * image.devicePixelRatio(), 4).dark;
  };
  // The live region against the committed selection, on a grid over `area`: the ants run
  // around the pixels at least half selected.
  const auto live_matches_commit = [canvas](const QRegion& live, QRect area) {
    int mismatches = 0;
    for (int y = area.top(); y <= area.bottom(); y += 7) {
      for (int x = area.left(); x <= area.right(); x += 7) {
        if ((canvas->selection_alpha_at(QPoint(x, y)) >= 128) != live.contains(QPoint(x, y))) {
          ++mismatches;
        }
      }
    }
    return mismatches;
  };
  const int reach = 381 * 94 / 100;  // where the 88% tip's coverage crosses one half

  // An Add stroke on an empty selection. The press's plane holds the first dab and little more.
  const QPoint add_start(1500, 2000);
  const QPoint add_end(3100, 2000);
  send_mouse(*canvas, QEvent::MouseButtonPress, at(add_start), Qt::LeftButton, Qt::LeftButton);
  const auto plane = canvas->selection_brush_stroke_plane_for_testing();
  CHECK(plane.contains(QRect(add_start - QPoint(381, 381), QSize(763, 763))));
  CHECK(static_cast<std::int64_t>(plane.width()) * plane.height() * 8 < std::int64_t{kWidth} * kHeight);
  const auto traces_before = canvas->selection_outline_trace_count_for_testing();
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(2300, 2000)), Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, at(add_end), Qt::NoButton, Qt::LeftButton);
  CHECK(live_until([&] { return canvas->selection_brush_live_region_for_testing().contains(add_end); }));
  CHECK(canvas->selection_brush_live_traces_for_testing() >= 1);
  CHECK(ants_at(QPoint(2300, 2000 - reach)));
  CHECK(ants_at(QPoint(2300, 2000 + reach)));
  CHECK(!ants_at(QPoint(2300, 2000)));
  CHECK(canvas->selection_outline_trace_count_for_testing() == traces_before);
  CHECK(!canvas->has_selection());  // the selection itself changes at release
  (void)capture_widget_artifact("ui_selection_brush_live_ants_add", window);
  auto live = canvas->selection_brush_live_region_for_testing();
  // The release commits; its first repaint keeps the live ants and the new outline is traced
  // on a worker, so a stroke pressed right after it does not wait for the trace.
  const auto background_before = canvas->selection_outline_background_traces_for_testing();
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(add_end), Qt::LeftButton, Qt::NoButton);
  CHECK(canvas->selection_outline_tracing_for_testing());
  canvas->repaint();
  CHECK(canvas->selection_outline_trace_count_for_testing() == traces_before);
  CHECK(ants_at(QPoint(2300, 2000 - reach)));
  QApplication::processEvents();
  wait_for_selection_outline(*canvas);
  CHECK(canvas->selection_outline_background_traces_for_testing() == background_before + 1);
  CHECK(ants_at(QPoint(2300, 2000 - reach)));
  CHECK(!ants_at(QPoint(2300, 2000)));
  CHECK(!canvas->selection_brush_live_outline_shown_for_testing());
  CHECK(canvas->has_selection());
  CHECK(live_matches_commit(live, QRect(1000, 1500, 2600, 1000)) == 0);
  // The tint tiles the stroke drew stay at the release: they equal tiles built from the commit.
  const auto kept_equals_rebuilt = [canvas] {
    canvas->set_selection_outline_hidden_for_testing(true);
    const auto kept = canvas->grab().toImage();
    canvas->clear_selection_brush_tiles_for_testing();
    const auto rebuilt = canvas->grab().toImage();
    canvas->set_selection_outline_hidden_for_testing(false);
    return kept == rebuilt;
  };
  CHECK(kept_equals_rebuilt());

  // A Subtract stroke across it: the live outline opens at the cut before the release.
  const QPoint cut_start(2300, 1400);
  const QPoint cut_end(2300, 2600);
  CHECK(!ants_at(QPoint(2300 - reach, 2000)));
  send_mouse(*canvas, QEvent::MouseButtonPress, at(cut_start), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseMove, at(QPoint(2300, 2000)), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  send_mouse(*canvas, QEvent::MouseMove, at(cut_end), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
  CHECK(live_until([&] {
    const auto region = canvas->selection_brush_live_region_for_testing();
    return !region.contains(QPoint(2300, 2000)) && region.contains(QPoint(1300, 2000));
  }));
  CHECK(ants_at(QPoint(2300 - reach, 2000)));
  CHECK(ants_at(QPoint(2300 + reach, 2000)));
  CHECK(canvas->selection_alpha_at(QPoint(2300, 2000)) == 255);  // still committed as before
  (void)capture_widget_artifact("ui_selection_brush_live_ants_subtract", window);
  live = canvas->selection_brush_live_region_for_testing();
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(cut_end), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  wait_for_selection_outline(*canvas);
  CHECK(ants_at(QPoint(2300 - reach, 2000)));
  CHECK(canvas->selection_alpha_at(QPoint(2300, 2000)) == 0);
  CHECK(live_matches_commit(live, QRect(1000, 1500, 2600, 1000)) == 0);
  CHECK(kept_equals_rebuilt());

  // At 100% the outline is traced in document space; the result is the same region.
  canvas->center_view_on_document_point(QPointF(2300, 2000), 1.0);
  QApplication::processEvents();
  wait_for_render(*canvas);
  const QPoint join_start(2300, 1700);
  const QPoint join_end(2300, 2300);
  send_mouse(*canvas, QEvent::MouseButtonPress, at(join_start), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, at(join_end), Qt::NoButton, Qt::LeftButton);
  CHECK(live_until([&] { return canvas->selection_brush_live_region_for_testing().contains(QPoint(2300, 2000)); }));
  live = canvas->selection_brush_live_region_for_testing();
  send_mouse(*canvas, QEvent::MouseButtonRelease, at(join_end), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(live_matches_commit(live, QRect(1800, 1200, 1000, 1600)) == 0);
}

// Ctrl+H (View > Extras) hid the selection edges, and with them the tool's tint: the next
// Selection Brush press shows them again, as a press of the marquees, the lassos and the
// other selection tools does (local-082). Otherwise the stroke paints a selection nobody
// sees. Extras itself stays off, so the next Ctrl+H hides the edges again; View > Show >
// Selection Edges unticked keeps them hidden, as it does for those tools.
void ui_selection_brush_press_shows_hidden_selection_edges() {
  const auto restorers = clear_selection_brush_settings();
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(white_document(600, 400), QStringLiteral("Edges"));
  QApplication::processEvents();
  auto* canvas = require_canvas(window);
  require_action(window, "toolSelectionBrushAction")->trigger();
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushSizeSpin"))->setValue(60);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushHardnessSpin"))->setValue(100);
  window.findChild<QSpinBox*>(QStringLiteral("selectionBrushOverlayOpacitySpin"))->setValue(75);
  canvas->set_selection_mode(SelectionMode::Add);
  QApplication::processEvents();
  wait_for_render(*canvas);
  const auto tinted = [canvas](QPoint document_point) {
    const auto color = canvas_pixel(*canvas, document_point);
    return color.red() > 200 && color.green() < 130 && color.blue() < 130;
  };
  const auto white = [canvas](QPoint document_point) {
    return color_close(canvas_pixel(*canvas, document_point), Qt::white, 2);
  };

  paint_stroke(*canvas, {QPoint(120, 150), QPoint(260, 150)});
  CHECK(canvas->has_selection());
  CHECK(canvas->selection_edges_visible());
  CHECK(tinted(QPoint(190, 150)));
  (void)capture_widget_artifact("ui_selection_brush_edges_shown", window);

  send_key(*canvas, Qt::Key_H, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(!canvas->selection_edges_visible());
  CHECK(!canvas->extras_visible());
  CHECK(canvas->has_selection());
  CHECK(white(QPoint(190, 150)));
  (void)capture_widget_artifact("ui_selection_brush_edges_hidden", window);

  // The press itself brings them back: the selection painted before and the new dab.
  send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(*canvas, QPoint(380, 260)), Qt::LeftButton,
             Qt::LeftButton);
  CHECK(canvas->selection_brush_stroke_active());
  CHECK(canvas->selection_edges_visible());
  CHECK(tinted(QPoint(190, 150)));
  CHECK(tinted(QPoint(380, 260)));
  send_mouse(*canvas, QEvent::MouseMove, widget_point(*canvas, QPoint(470, 260)), Qt::NoButton, Qt::LeftButton);
  CHECK(tinted(QPoint(440, 260)));
  (void)capture_widget_artifact("ui_selection_brush_edges_back_while_painting", window);
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(*canvas, QPoint(470, 260)), Qt::LeftButton,
             Qt::NoButton);
  QApplication::processEvents();
  CHECK(canvas->selection_edges_visible());
  CHECK(canvas->selection_alpha_at(QPoint(440, 260)) == 255);
  CHECK(tinted(QPoint(190, 150)));
  CHECK(tinted(QPoint(440, 260)));
  // Extras stays off, so the next Ctrl+H hides the edges again and the one after it brings
  // every extra back (toggle_extras_visible).
  CHECK(!canvas->extras_visible());
  send_key(*canvas, Qt::Key_H, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(!canvas->selection_edges_visible());
  CHECK(!canvas->extras_visible());
  CHECK(white(QPoint(440, 260)));

  // A Subtract press shows them too.
  send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(*canvas, QPoint(120, 150)), Qt::LeftButton,
             Qt::LeftButton, Qt::AltModifier);
  CHECK(canvas->selection_edges_visible());
  CHECK(tinted(QPoint(440, 260)));
  send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(*canvas, QPoint(120, 150)), Qt::LeftButton,
             Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(canvas->selection_alpha_at(QPoint(120, 150)) == 0);
  CHECK(canvas->selection_edges_visible());
  send_key(*canvas, Qt::Key_H, Qt::ControlModifier);
  send_key(*canvas, Qt::Key_H, Qt::ControlModifier);
  QApplication::processEvents();
  CHECK(canvas->selection_edges_visible());
  CHECK(canvas->extras_visible());

  // View > Show > Selection Edges unticked is the user's standing choice: a press leaves it.
  canvas->set_show_selection_edges(false);
  paint_stroke(*canvas, {QPoint(300, 80), QPoint(360, 80)});
  CHECK(canvas->selection_alpha_at(QPoint(330, 80)) == 255);
  CHECK(!canvas->selection_edges_drawn());
  CHECK(white(QPoint(330, 80)));
  canvas->set_show_selection_edges(true);
  CHECK(tinted(QPoint(330, 80)));
}

// The lag fix of GitHub issue 823: a move redraws only what it changed. The tint tiles on
// screen are patched in place (none is built twice during a stroke, however often the tip
// passes over it), and a patched tile equals the one built whole from the selection and the
// stroke: at 25% (tiles in screen pixels), 100% and 300% (document pixels) and on a turned
// view, over a soft and a hard selection, adding and subtracting.
void ui_selection_brush_moves_patch_the_tint_instead_of_rebuilding_it() {
  const auto restorers = clear_selection_brush_settings();
  struct View {
    double zoom;
    double rotation;
  };
  for (const auto& view : {View{0.25, 0.0}, View{1.0, 0.0}, View{3.0, 0.0}, View{0.25, 30.0}}) {
    for (const bool soft_base : {true, false}) {
      auto document = white_document(2400, 1800);
      CanvasWidget canvas;
      canvas.resize(900, 700);
      canvas.set_document(&document);
      canvas.show();
      QApplication::processEvents();
      QImage base(700, 500, QImage::Format_Grayscale8);
      base.fill(0);
      {
        QPainter mask(&base);
        mask.setRenderHint(QPainter::Antialiasing, soft_base);
        mask.setPen(Qt::NoPen);
        mask.setBrush(soft_base ? QColor(150, 150, 150) : QColor(Qt::white));
        mask.drawEllipse(QRect(20, 20, 660, 460));
      }
      canvas.apply_selection_mask(QRect(900, 650, 700, 500), base, SelectionMode::Replace, QStringLiteral("Base"));
      canvas.set_tool(CanvasTool::SelectionBrush);
      canvas.set_selection_mode(SelectionMode::Add);
      // A tip several tiles wide at every zoom here.
      const int size = view.zoom >= 1.0 ? static_cast<int>(420 / view.zoom) : 600;
      canvas.set_selection_brush_size(size);
      canvas.set_selection_brush_hardness(80);
      canvas.set_selection_brush_overlay(QColor(255, 0, 0), 60);
      canvas.center_view_on_document_point(QPointF(1200, 900), view.zoom);
      canvas.set_view_rotation(view.rotation);
      canvas.set_selection_dash_offset_for_testing(0);
      QApplication::processEvents();
      wait_for_render(canvas);
      for (const bool subtract : {false, true}) {
        const auto modifiers = subtract ? Qt::AltModifier : Qt::NoModifier;
        // Back and forth over the same ground: document steps that cross tile borders.
        const double reach = 260.0 / view.zoom;
        const auto point = [&](int index) {
          const int lap = index % 16;
          const double along = (lap < 8 ? lap : 16 - lap) / 8.0;
          return QPoint(static_cast<int>(1200 - reach / 2 + reach * along),
                        static_cast<int>(900 + (index % 3 - 1) * reach / 9));
        };
        send_mouse(canvas, QEvent::MouseButtonPress, widget_point(canvas, point(0)), Qt::LeftButton, Qt::LeftButton,
                   modifiers);
        canvas.repaint();
        const auto builds_before = canvas.selection_brush_tile_builds_for_testing();
        const auto patches_before = canvas.selection_brush_tile_patches_for_testing();
        const auto tiles_before = canvas.selection_brush_overlay_pixels();
        constexpr int kMoves = 48;
        for (int index = 1; index <= kMoves; ++index) {
          send_mouse(canvas, QEvent::MouseMove, widget_point(canvas, point(index)), Qt::NoButton, Qt::LeftButton,
                     modifiers);
          canvas.repaint();
        }
        CHECK(canvas.selection_brush_stroke_active());
        // Every build made a tile the cache did not hold: no tile was built a second time.
        const auto builds = canvas.selection_brush_tile_builds_for_testing() - builds_before;
        const auto new_tiles = (canvas.selection_brush_overlay_pixels() - tiles_before) / (128 * 128);
        CHECK(builds == new_tiles);
        CHECK(builds <= kMoves);
        CHECK(canvas.selection_brush_tile_patches_for_testing() - patches_before > kMoves);
        // What the patches left on screen is what a build from scratch draws.
        const auto patched = canvas.grab().toImage();
        canvas.clear_selection_brush_tiles_for_testing();
        const auto rebuilt = canvas.grab().toImage();
        CHECK(patched == rebuilt);
        if (!soft_base && view.rotation == 0.0 && view.zoom < 1.0) {
          save_widget_artifact(subtract ? "ui_selection_brush_patched_subtract" : "ui_selection_brush_patched_add",
                               canvas);
        }
        send_mouse(canvas, QEvent::MouseButtonRelease, widget_point(canvas, point(kMoves)), Qt::LeftButton,
                   Qt::NoButton, modifiers);
        QApplication::processEvents();
        CHECK(canvas.has_selection());
      }
    }
  }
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
      // The marching ants move to the result at the release (GitHub issue 823), so the
      // tint is compared with the outline left out of both frames.
      const QRect bend_box(at(start - QPoint(25, 25)), at(bend + QPoint(20, 25)));
      canvas->set_selection_outline_hidden_for_testing(true);
      const auto drag_image = canvas->grab(bend_box.normalized()).toImage();
      send_mouse(*canvas, QEvent::MouseButtonRelease, end_screen, Qt::LeftButton, Qt::NoButton, modifiers);
      CHECK(canvas->grab(bend_box.normalized()).toImage() == drag_image);
      wait_for_selection_outline(*canvas);  // the result's ants are traced on a worker
      canvas->set_selection_outline_hidden_for_testing(false);
      CHECK(canvas->grab(bend_box.normalized()).toImage() != drag_image);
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
      {"ui_selection_brush_shows_marching_ants_with_the_tint", ui_selection_brush_shows_marching_ants_with_the_tint},
      {"ui_selection_brush_ants_follow_the_stroke_while_painting",
       ui_selection_brush_ants_follow_the_stroke_while_painting},
      {"ui_selection_brush_press_shows_hidden_selection_edges",
       ui_selection_brush_press_shows_hidden_selection_edges},
      {"ui_selection_brush_moves_patch_the_tint_instead_of_rebuilding_it",
       ui_selection_brush_moves_patch_the_tint_instead_of_rebuilding_it},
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
