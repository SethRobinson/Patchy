// The right column's Color panel (GitHub issue 365; docs/right-docks-color-panel.md, "Color panel"):
// a click in its field or hue strip sets the foreground, Alt at the press sets the
// background for the whole drag, the panel follows color changes made elsewhere, the
// Window menu and patchy.ui reach it, and a saved layout from before it keeps its panels.
// Alt over the field, the hue strip or a Palette swatch shows the background cursor, and an
// Alt-click on a Palette swatch sets the background. The view menu switches to RGB or HSB
// sliders, which set the foreground, follow it, and are remembered (GitHub issue 404), and
// to CMYK sliders in the working CMYK space (the issue's follow-up). A drag in the field
// keeps its per-move work small: no gradient re-render, no settings write until the
// release (GitHub issue 464). The Wheel view (GitHub issue 865) picks like the cube, Alt and
// right button included, follows the foreground and is remembered; beside it sit the hex field
// and H, S, B, as boxes, then as sliders, then with R, G, B, as the panel gets wider (GitHub
// issue 870). The row under the cube shows the foreground as hex and R, G,
// B, and typing, Ctrl+V or a number sets it (GitHub issue 577). In the Foreground Color window
// a right-click or right-drag sets the background like Alt (GitHub issue 639).
#include "color/color_management.hpp"
#include "core/document.hpp"
#include "core/palette_presets.hpp"
#include "core/pixel_depth.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/color_dock_panel.hpp"
#include "ui/color_field_widgets.hpp"
#include "ui/color_panel.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/panel_column.hpp"
#include "ui/theme_palette.hpp"
#include "ui/tool_cursors.hpp"
#include "ui/tool_palette_footer.hpp"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QColor>
#include <QContextMenuEvent>
#include <QDataStream>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QStatusBar>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "color_picker_test_support.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;
using namespace patchy::test::ui::scripting_support;
using patchy::ui::ColorDockPanel;
using patchy::ui::MainWindowTestAccess;

const QString kColorPanel = QStringLiteral("colorDock");

ColorDockPanel* open_color_panel(patchy::ui::MainWindow& window) {
  MainWindowTestAccess::show_panel(window, kColorPanel);
  QApplication::processEvents();
  QApplication::processEvents();
  auto* panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"));
  CHECK(panel != nullptr);
  if (panel != nullptr) {
    CHECK(panel->field()->isVisible());
    CHECK(panel->field()->width() >= 40 && panel->field()->height() >= 40);
    CHECK(panel->hue_strip()->isVisible());
  }
  return panel;
}

// The color the field maps a point to, the picker window's mapping: saturation across,
// value down, both snapping to the ends within 2 px.
QColor field_color_at(int hue, QPoint point, QSize size) {
  const auto max_x = std::max(1, size.width() - 1);
  const auto max_y = std::max(1, size.height() - 1);
  const int saturation = point.x() <= 2 ? 0 : (point.x() >= max_x - 2 ? 255 : patchy::ui::rounded_scaled_channel(point.x(), max_x, 255));
  const int value =
      point.y() <= 2 ? 255 : (point.y() >= max_y - 2 ? 0 : 255 - patchy::ui::rounded_scaled_channel(point.y(), max_y, 255));
  return QColor::fromHsv(hue, saturation, value);
}

// The hue bar's highest hue is at its top (GitHub issue 873).
int strip_hue_at(int y, int height) {
  const int last = std::max(1, height - 1);
  return patchy::ui::rounded_scaled_channel(last - y, last, 359);
}

void click(QWidget& widget, QPoint point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  send_mouse(widget, QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, modifiers);
  send_mouse(widget, QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, modifiers);
  QApplication::processEvents();
}

bool shows_background_cursor(const QWidget& widget);

void ui_color_panel_click_sets_foreground_and_alt_sets_background() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  auto* field = panel->field();
  auto* strip = panel->hue_strip();
  const auto background_before = canvas->secondary_color();

  // A plain click sets the foreground to the color under the pointer; the background stays.
  const QPoint first(field->width() * 3 / 4, field->height() / 3);
  const auto first_expected = field_color_at(panel->hue(), first, field->size());
  click(*field, first);
  CHECK(canvas->primary_color().rgb() == first_expected.rgb());
  CHECK(canvas->secondary_color().rgb() == background_before.rgb());
  CHECK(panel->foreground_chip()->color().rgb() == first_expected.rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Foreground color changed"));

  // Alt at the press sets the background, and the foreground stays put.
  const auto hue = panel->hue();
  const QPoint second(field->width() / 4, field->height() / 2);
  const auto second_expected = field_color_at(hue, second, field->size());
  send_mouse(*field, QEvent::MouseButtonPress, second, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  QApplication::processEvents();
  CHECK(canvas->secondary_color().rgb() == second_expected.rgb());
  CHECK(canvas->primary_color().rgb() == first_expected.rgb());
  CHECK(panel->background_chip()->color().rgb() == second_expected.rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Background color changed"));
  // Alt released mid-drag: the drag keeps setting the background, as the Pick tool's does.
  const QPoint third(field->width() / 2, field->height() * 3 / 4);
  const auto third_expected = field_color_at(hue, third, field->size());
  send_mouse(*field, QEvent::MouseMove, third, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(canvas->secondary_color().rgb() == third_expected.rgb());
  CHECK(canvas->primary_color().rgb() == first_expected.rgb());
  send_mouse(*field, QEvent::MouseButtonRelease, third, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  // The field still shows the foreground.
  CHECK(panel->hue() == hue);
  CHECK(field_color_at(panel->hue(), first, field->size()).rgb() ==
        QColor::fromHsv(panel->hue(), panel->saturation(), panel->value()).rgb());

  // The hue strip: Alt-click gives the background that hue at full strength...
  const int alt_y = strip->height() / 3;
  click(*strip, QPoint(strip->width() / 2, alt_y), Qt::AltModifier);
  CHECK(canvas->secondary_color().rgb() == QColor::fromHsv(strip_hue_at(alt_y, strip->height()), 255, 255).rgb());
  CHECK(canvas->primary_color().rgb() == first_expected.rgb());
  // ...and a plain click turns the foreground's hue, keeping its saturation and value.
  const auto saturation = panel->saturation();
  const auto value = panel->value();
  const int plain_y = strip->height() * 2 / 3;
  const auto background_after_alt = canvas->secondary_color();
  click(*strip, QPoint(strip->width() / 2, plain_y));
  const auto turned = QColor::fromHsv(strip_hue_at(plain_y, strip->height()), saturation, value);
  CHECK(canvas->primary_color().rgb() == turned.rgb());
  CHECK(canvas->secondary_color().rgb() == background_after_alt.rgb());
  CHECK(panel->hue() == strip_hue_at(plain_y, strip->height()));
  save_widget_artifact("ui_color_panel_before_right_pick", *panel);
  // Right-button picks share the Alt target, including a whole drag on either surface.
  for (auto* surface : {static_cast<QWidget*>(field), static_cast<QWidget*>(strip)}) {
    const auto foreground = canvas->primary_color();
    const auto hue_before = panel->hue();
    const QPoint start(surface->width() / 3, surface->height() / 3);
    const QPoint end(surface->width() * 2 / 3, surface->height() * 2 / 3);
    const auto expected_at = [&](QPoint point) {
      return surface == field ? field_color_at(hue_before, point, surface->size())
                              : QColor::fromHsv(strip_hue_at(point.y(), surface->height()), 255, 255);
    };
    send_mouse(*surface, QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
    QApplication::processEvents();
    CHECK(canvas->secondary_color().rgb() == expected_at(start).rgb());
    CHECK(panel->picking());
    CHECK(shows_background_cursor(*surface));
    send_mouse(*surface, QEvent::MouseMove, end, Qt::NoButton, Qt::RightButton);
    QApplication::processEvents();
    CHECK(canvas->secondary_color().rgb() == expected_at(end).rgb());
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    CHECK(panel->background_chip()->color().rgb() == expected_at(end).rgb());
    CHECK(panel->hue() == hue_before);
    send_mouse(*surface, QEvent::MouseButtonRelease, end, Qt::RightButton, Qt::NoButton);
    CHECK(!panel->picking());
    CHECK(!shows_background_cursor(*surface));
  }
  save_widget_artifact("ui_color_panel_after_right_pick", *panel);
  const auto background_after_right = canvas->secondary_color();
  // The new plain press is a foreground pick again, even right after a background drag.
  const QPoint fourth(field->width() / 3, field->height() / 4);
  const auto fourth_expected = field_color_at(panel->hue(), fourth, field->size());
  click(*field, fourth);
  CHECK(canvas->primary_color().rgb() == fourth_expected.rgb());
  CHECK(canvas->secondary_color().rgb() == background_after_right.rgb());

  if (auto* column = MainWindowTestAccess::panel_column(window); column != nullptr) {
    save_widget_artifact("ui_color_panel_in_column", *column);
  }
  save_widget_artifact("ui_color_panel", *MainWindowTestAccess::panel_section(window, kColorPanel));
}

void ui_color_panel_follows_color_changes_elsewhere() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  const auto check_pair = [&] {
    CHECK(panel->foreground_chip()->color().rgb() == canvas->primary_color().rgb());
    CHECK(panel->background_chip()->color().rgb() == canvas->secondary_color().rgb());
  };
  check_pair();
  click(*panel->field(), QPoint(panel->field()->width() * 3 / 4, panel->field()->height() / 4));
  check_pair();

  // The tool palette's Swap and Default commands, which the panel's glyphs also trigger.
  const auto foreground = canvas->primary_color();
  const auto background = canvas->secondary_color();
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == background.rgb());
  CHECK(canvas->secondary_color().rgb() == foreground.rgb());
  check_pair();
  auto* swap_glyph = window.findChild<QAbstractButton*>(QStringLiteral("colorPanelSwapButton"));
  CHECK(swap_glyph != nullptr && swap_glyph->isVisible() && swap_glyph->isEnabled());
  if (swap_glyph == nullptr) {
    return;
  }
  swap_glyph->click();
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == foreground.rgb());
  check_pair();
  auto* default_glyph = window.findChild<QAbstractButton*>(QStringLiteral("colorPanelDefaultButton"));
  CHECK(default_glyph != nullptr && default_glyph->isVisible());
  if (default_glyph == nullptr) {
    return;
  }
  default_glyph->click();
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
  CHECK(canvas->secondary_color().rgb() == QColor(Qt::white).rgb());
  check_pair();

  // The foreground chip opens the Foreground Color window; a pick there moves the
  // panel's chip and field.
  panel->foreground_chip()->click();
  QApplication::processEvents();
  auto* dialog = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr && dialog->isVisible());
  if (dialog == nullptr) {
    return;
  }
  CHECK(dialog->property("patchy.colorTarget").toString() == QStringLiteral("foreground"));
  auto* hue_slider = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  CHECK(hue_slider != nullptr && plane != nullptr);
  if (hue_slider == nullptr || plane == nullptr) {
    return;
  }
  click(*plane, QPoint(plane->width() - 1, 0));  // full saturation and value
  click(*hue_slider, QPoint(4, hue_slider->height() * 2 / 3));
  const auto picked = canvas->primary_color();
  CHECK(picked.hsvSaturation() == 255 && picked.value() == 255);
  check_pair();
  CHECK(panel->hue() == picked.hsvHue());
  CHECK(panel->saturation() == 255 && panel->value() == 255);

  // A pick in the panel moves the open window's color with it.
  click(*panel->field(), QPoint(panel->field()->width() / 2, panel->field()->height() / 2));
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(picker != nullptr);
  if (picker != nullptr) {
    CHECK(picker->currentColor().rgb() == canvas->primary_color().rgb());
  }
  // An Alt pick sets the background and leaves the Foreground window alone.
  const auto window_color = picker != nullptr ? picker->currentColor() : QColor();
  click(*panel->field(), QPoint(4, panel->field()->height() - 6), Qt::AltModifier);
  CHECK(canvas->secondary_color().rgb() != QColor(Qt::white).rgb());
  if (picker != nullptr) {
    CHECK(picker->currentColor().rgb() == window_color.rgb());
  }
  check_pair();
  dialog->close();
  QApplication::processEvents();
}

void ui_color_panel_window_menu_and_script_name() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr && column->has_panel(kColorPanel));
  if (column == nullptr) {
    return;
  }
  // First launch: open, expanded and in front of Palette in a tab group at the top.
  CHECK(column->panel_visible(kColorPanel));
  CHECK(column->panel_expanded(kColorPanel));
  CHECK(column->section_order().first() == kColorPanel);
  CHECK(column->section_panel_ids(kColorPanel) == (QStringList{kColorPanel, QStringLiteral("paletteDock")}));
  CHECK(column->panel_in_front(kColorPanel));
  CHECK(column->title_label(kColorPanel)->text() == QStringLiteral("Color"));

  auto* entry = require_action(window, "windowPanelColorAction");
  CHECK(entry->text().remove(QLatin1Char('&')) == QStringLiteral("Color"));
  CHECK(entry->menuRole() == QAction::NoRole);
  // Like every panel entry: an open panel in front closes, a closed one opens expanded.
  entry->trigger();
  QApplication::processEvents();
  CHECK(!column->panel_visible(kColorPanel));
  CHECK(!entry->isChecked());
  entry->trigger();
  QApplication::processEvents();
  CHECK(column->panel_visible(kColorPanel));
  CHECK(column->panel_expanded(kColorPanel));
  CHECK(entry->isChecked());

  CHECK(run_script(window, QStringLiteral(R"JS(
    patchy.ui.closePanel('color');
    var before = patchy.ui.panelState('color');
    console.log('before=' + before.open);
    patchy.ui.expandPanel('color');
    var after = patchy.ui.panelState('color');
    console.log('after=' + after.open + ',' + after.expanded);
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("before=false")));
  CHECK(backlog_contains(window, QStringLiteral("after=true,true")));
  CHECK(column->panel_visible(kColorPanel));
  CHECK(column->panel_expanded(kColorPanel));
}

// A layout saved by a version without the Color panel (layout version 2) keeps every
// choice it records; the Color panel joins it collapsed, above Palette.
void ui_panel_layout_from_before_color_panel_keeps_its_panels() {
  const QStringList keys = {QStringLiteral("window/panelLayoutVersion"), QStringLiteral("window/hiddenPanels"),
                            QStringLiteral("window/collapsedPanels"), QStringLiteral("window/frontPanel"),
                            QStringLiteral("window/panelColumnWidth"), QStringLiteral("window/panelSplitterState"),
                            QStringLiteral("window/panelOrder"), QStringLiteral("window/panelGroups")};
  std::vector<std::unique_ptr<SettingsValueRestorer>> restorers;
  for (const auto& key : keys) {
    restorers.push_back(std::make_unique<SettingsValueRestorer>(key));
  }
  patchy::ui::MainWindow window;
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  // The heights of the five sections a version 2 column had, as its splitter saved them.
  QByteArray old_heights;
  {
    QSplitter splitter(Qt::Vertical);
    splitter.setChildrenCollapsible(false);
    splitter.setHandleWidth(column->splitter()->handleWidth());
    for (int index = 0; index < 5; ++index) {
      splitter.addWidget(new QWidget(&splitter));
    }
    splitter.resize(300, 700);
    splitter.setSizes({400, 24, 160, 24, 24});
    old_heights = splitter.saveState();
  }
  {
    auto settings = patchy::ui::app_settings();
    for (const auto& key : keys) {
      settings.remove(key);
    }
    settings.setValue(QStringLiteral("window/panelLayoutVersion"), 2);
    settings.setValue(QStringLiteral("window/hiddenPanels"), QStringList{QStringLiteral("historyDock")});
    settings.setValue(QStringLiteral("window/collapsedPanels"),
                      QStringList{QStringLiteral("historyDock"), QStringLiteral("propertiesDock"),
                                  QStringLiteral("paletteDock")});
    settings.setValue(QStringLiteral("window/frontPanel"), QStringLiteral("channelsDock"));
    settings.setValue(QStringLiteral("window/panelOrder"),
                      QStringList{QStringLiteral("layersDock"), QStringLiteral("historyDock"),
                                  QStringLiteral("infoDock"), QStringLiteral("propertiesDock"),
                                  QStringLiteral("paletteDock")});
    settings.setValue(QStringLiteral("window/panelSplitterState"), old_heights);
    settings.sync();
  }
  // Read before the first show, as the constructor does on a desktop.
  MainWindowTestAccess::read_panel_layout(window);
  show_window(window);
  CHECK(column->section_order() == (QStringList{QStringLiteral("layersDock"), QStringLiteral("historyDock"),
                                                QStringLiteral("infoDock"), QStringLiteral("propertiesDock"),
                                                kColorPanel, QStringLiteral("paletteDock"),
                                                QStringLiteral("assetsDock"), QStringLiteral("glyphsDock")}));
  // The Assets and Glyphs panels, which that record does not know either, stay closed at the end.
  CHECK(!column->panel_visible(QStringLiteral("assetsDock")));
  CHECK(!column->panel_visible(QStringLiteral("glyphsDock")));
  CHECK(!column->panel_visible(QStringLiteral("historyDock")));
  CHECK(column->panel_in_front(QStringLiteral("channelsDock")));
  CHECK(column->panel_expanded(QStringLiteral("infoDock")));
  CHECK(!column->panel_expanded(QStringLiteral("propertiesDock")));
  CHECK(column->panel_visible(kColorPanel));
  CHECK(!column->panel_expanded(kColorPanel));
  // Collapsed, the new section is exactly its title row, like the other collapsed ones.
  CHECK(column->section_widget(kColorPanel)->height() ==
        column->section_widget(QStringLiteral("paletteDock"))->height());
  CHECK(column->section_widget(kColorPanel)->isVisible());
  // The record has no tab order: the group keeps the default one.
  CHECK(column->section_panel_ids(QStringLiteral("layersDock")) ==
        (QStringList{QStringLiteral("layersDock"), QStringLiteral("channelsDock"), QStringLiteral("pathsDock")}));
  // Saving writes the current version, which a later launch reads as is.
  MainWindowTestAccess::write_panel_layout(window);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("window/panelLayoutVersion")).toInt() == 6);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("window/panelGroups")).toStringList() ==
        QStringList{QStringLiteral("layersDock,channelsDock,pathsDock")});
  CHECK(patchy::ui::app_settings().value(QStringLiteral("window/panelOrder")).toStringList().contains(kColorPanel));
}

// The background cursor (the Pick tool's, eyedropper_target_cursor(true)) over a widget.
bool shows_background_cursor(const QWidget& widget) {
  const auto expected = patchy::ui::eyedropper_target_cursor(true);
  return widget.cursor().shape() == Qt::BitmapCursor && widget.cursor().hotSpot() == expected.hotSpot() &&
         widget.cursor().pixmap().cacheKey() == expected.pixmap().cacheKey();
}

void send_key(QWidget& receiver, QEvent::Type type, int key, Qt::KeyboardModifiers modifiers) {
  QKeyEvent event(type, key, modifiers);
  QApplication::sendEvent(&receiver, &event);
  QApplication::processEvents();
}

void hover(QWidget& widget, QPoint point, Qt::KeyboardModifiers modifiers) {
  QEnterEvent enter(QPointF(point), QPointF(widget.mapTo(widget.window(), point)),
                    QPointF(widget.mapToGlobal(point)));
  QApplication::sendEvent(&widget, &enter);
  send_mouse(widget, QEvent::MouseMove, point, Qt::NoButton, Qt::NoButton, modifiers);
  QApplication::processEvents();
}

void ui_color_panel_alt_shows_background_cursor() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  auto* field = panel->field();
  auto* strip = panel->hue_strip();
  const auto field_shape = field->cursor().shape();
  const auto strip_shape = strip->cursor().shape();
  CHECK(field_shape == Qt::CrossCursor);
  CHECK(strip_shape == Qt::PointingHandCursor);
  const QPoint middle(field->width() / 2, field->height() / 2);

  // Alt held on arrival, then released and pressed again over the field: the cursor
  // follows the key itself (sent to the window, which has the focus, not to the field).
  hover(*field, middle, Qt::AltModifier);
  CHECK(shows_background_cursor(*field));
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  CHECK(field->cursor().shape() == field_shape);
  send_key(window, QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
  CHECK(shows_background_cursor(*field));
  send_mouse(*field, QEvent::MouseMove, middle + QPoint(3, 3), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  CHECK(field->cursor().shape() == field_shape);

  // An Alt press keeps the background cursor for its whole drag, Alt released or not.
  send_mouse(*field, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
  CHECK(shows_background_cursor(*field));
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  send_mouse(*field, QEvent::MouseMove, middle + QPoint(5, 0), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  CHECK(shows_background_cursor(*field));
  send_mouse(*field, QEvent::MouseButtonRelease, middle + QPoint(5, 0), Qt::LeftButton, Qt::NoButton,
             Qt::NoModifier);
  QApplication::processEvents();
  CHECK(field->cursor().shape() == field_shape);
  // A plain press keeps the normal cursor even if Alt goes down mid-drag.
  send_mouse(*field, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  send_key(window, QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
  CHECK(field->cursor().shape() == field_shape);
  send_mouse(*field, QEvent::MouseButtonRelease, middle, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
  QApplication::processEvents();
  // Released with Alt still down: the next click would set the background.
  CHECK(shows_background_cursor(*field));
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(field, &leave);
  CHECK(field->cursor().shape() == field_shape);
  // Off the field, Alt changes nothing there.
  send_key(window, QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
  CHECK(field->cursor().shape() == field_shape);
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);

  // The hue strip does the same.
  hover(*strip, QPoint(strip->width() / 2, strip->height() / 2), Qt::AltModifier);
  CHECK(shows_background_cursor(*strip));
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  CHECK(strip->cursor().shape() == strip_shape);

  // The Background Color window, which already edits the background, keeps its cursor.
  panel->background_chip()->click();
  QApplication::processEvents();
  auto* dialog = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr);
  if (dialog != nullptr) {
    auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
    CHECK(plane != nullptr);
    if (plane != nullptr) {
      hover(*plane, QPoint(20, 20), Qt::AltModifier);
      CHECK(plane->cursor().shape() == Qt::CrossCursor);
    }
    dialog->close();
    QApplication::processEvents();
  }
}

void ui_palette_panel_alt_click_sets_background() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto& document = MainWindowTestAccess::document(window);
  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  if (preset == nullptr) {
    return;
  }
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette_revision = 903;
  document.palette_editing() = editing;
  MainWindowTestAccess::refresh_document_info(window);
  QApplication::processEvents();
  auto* grid = window.findChild<QWidget*>(QStringLiteral("paletteSwatchGrid"));
  CHECK(grid != nullptr);
  if (grid == nullptr) {
    return;
  }
  // Cell n center: 12 cells per row, 18 px cells with a 2 px gap.
  const auto cell = [](int index) { return QPoint(index * 20 + 9, 9); };
  const auto color_of = [&](int index) {
    const auto& entry = preset->colors[static_cast<std::size_t>(index)];
    return QColor(entry.red, entry.green, entry.blue);
  };

  const auto normal_shape = grid->cursor().shape();
  CHECK(normal_shape != Qt::BitmapCursor);

  // A plain click sets the foreground, as before.
  const auto background_before = canvas->secondary_color();
  click(*grid, cell(2));
  CHECK(canvas->primary_color().rgb() == color_of(2).rgb());
  CHECK(canvas->secondary_color().rgb() == background_before.rgb());

  // Alt-click sets the background and leaves the foreground.
  click(*grid, cell(5), Qt::AltModifier);
  CHECK(canvas->secondary_color().rgb() == color_of(5).rgb());
  CHECK(canvas->primary_color().rgb() == color_of(2).rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Background color changed"));
  // The Color panel's background chip follows.
  if (auto* panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel")); panel != nullptr) {
    CHECK(panel->background_chip()->color().rgb() == color_of(5).rgb());
  }

  // Released with Alt still down, the grid shows the background cursor; Alt over the
  // swatches shows it too, and releasing the key brings the normal one back.
  CHECK(shows_background_cursor(*grid));
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  CHECK(grid->cursor().shape() == normal_shape);
  hover(*grid, cell(3), Qt::AltModifier);
  CHECK(shows_background_cursor(*grid));
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  CHECK(grid->cursor().shape() == normal_shape);
  CHECK(!shows_background_cursor(*grid));
}

QDialog* open_color_window(patchy::ui::MainWindow& window, const char* chip_name) {
  auto* chip = window.findChild<QAbstractButton*>(QLatin1String(chip_name));
  CHECK(chip != nullptr);
  if (chip == nullptr) {
    return nullptr;
  }
  chip->click();
  QApplication::processEvents();
  auto* dialog = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr && dialog->isVisible());
  return dialog;
}

// The middle of the picker window's palette swatch `index`.
QPoint picker_cell(const QWidget& grid, int index) { return picker_palette_cell(grid, index).center(); }

void ui_color_picker_foreground_window_alt_pick_sets_background() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  CHECK(dialog->property("patchy.colorTarget").toString() == QStringLiteral("foreground"));
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  CHECK(picker != nullptr && grid != nullptr && plane != nullptr);
  if (picker == nullptr || grid == nullptr || plane == nullptr) {
    return;
  }

  // Plain clicks on two swatches set the foreground, as before.
  click(*grid, picker_cell(*grid, 0));
  const auto first = canvas->primary_color();
  click(*grid, picker_cell(*grid, 1));
  const auto second = canvas->primary_color();
  CHECK(first.rgb() != second.rgb());
  // Earlier tests can leave the background on the first swatch's color; start it on one that
  // is neither swatch, so the Alt-click below shows a change.
  for (const auto candidate : {QColor(0x12, 0x34, 0x56), QColor(0x65, 0x43, 0x21)}) {
    if (candidate.rgb() != first.rgb() && candidate.rgb() != second.rgb()) {
      canvas->set_secondary_color(candidate);
      break;
    }
  }
  QApplication::processEvents();
  const auto background_before = canvas->secondary_color();
  CHECK(background_before.rgb() != first.rgb());

  // Alt-click the first swatch: the background takes it; the foreground and the window's
  // own color stay on the second.
  click(*grid, picker_cell(*grid, 0), Qt::AltModifier);
  CHECK(canvas->secondary_color().rgb() == first.rgb());
  CHECK(canvas->primary_color().rgb() == second.rgb());
  CHECK(picker->currentColor().rgb() == second.rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Background color changed"));

  // The Hue Cube field: an Alt-click gives the background the color a plain click there
  // gives the foreground.
  const QPoint spot(plane->width() * 3 / 4, plane->height() / 4);
  click(*plane, spot, Qt::AltModifier);
  const auto alt_picked = canvas->secondary_color();
  CHECK(canvas->primary_color().rgb() == second.rgb());
  CHECK(picker->currentColor().rgb() == second.rgb());
  click(*plane, spot);
  CHECK(canvas->primary_color().rgb() == alt_picked.rgb());
  CHECK(canvas->secondary_color().rgb() == alt_picked.rgb());

  // A custom color: Alt-click sets the background and leaves the slot unselected.
  auto* custom = dialog->findChild<QPushButton*>(QStringLiteral("patchyCustomColorSwatch"));
  CHECK(custom != nullptr);
  if (custom != nullptr) {
    const auto foreground = canvas->primary_color();
    click(*custom, QPoint(custom->width() / 2, custom->height() / 2), Qt::AltModifier);
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    CHECK(picker->currentColor().rgb() == foreground.rgb());
  }

  // Alt over the swatches shows the background cursor here.
  hover(*grid, picker_cell(*grid, 2), Qt::AltModifier);
  CHECK(shows_background_cursor(*grid));
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  CHECK(grid->cursor().shape() == Qt::PointingHandCursor);
  dialog->close();
  QApplication::processEvents();
}

void ui_color_picker_background_window_alt_click_is_a_plain_click() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "backgroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  CHECK(dialog->property("patchy.colorTarget").toString() == QStringLiteral("background"));
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  CHECK(grid != nullptr);
  if (grid == nullptr) {
    return;
  }
  const auto foreground = canvas->primary_color();
  click(*grid, picker_cell(*grid, 1));
  const auto plain = canvas->secondary_color();
  // Alt-click edits the background exactly like a plain click; the foreground stays.
  click(*grid, picker_cell(*grid, 2), Qt::AltModifier);
  const auto alt = canvas->secondary_color();
  click(*grid, picker_cell(*grid, 2));
  CHECK(canvas->secondary_color().rgb() == alt.rgb());
  CHECK(alt.rgb() != plain.rgb());
  CHECK(canvas->primary_color().rgb() == foreground.rgb());
  // No background cursor in this window.
  hover(*grid, picker_cell(*grid, 3), Qt::AltModifier);
  CHECK(!shows_background_cursor(*grid));
  CHECK(grid->cursor().shape() == Qt::PointingHandCursor);
  send_key(window, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
  dialog->close();
  QApplication::processEvents();
}

void right_click(QWidget& widget, QPoint point) {
  send_mouse(widget, QEvent::MouseButtonPress, point, Qt::RightButton, Qt::RightButton);
  send_mouse(widget, QEvent::MouseButtonRelease, point, Qt::RightButton, Qt::NoButton);
  QApplication::processEvents();
}

// A right-button drag from `from` to `to`; `during` runs while the button is still down.
template <typename During>
void right_drag(QWidget& widget, QPoint from, QPoint to, During during) {
  send_mouse(widget, QEvent::MouseButtonPress, from, Qt::RightButton, Qt::RightButton);
  send_mouse(widget, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::RightButton);
  send_mouse(widget, QEvent::MouseMove, to, Qt::NoButton, Qt::RightButton);
  during();
  send_mouse(widget, QEvent::MouseButtonRelease, to, Qt::RightButton, Qt::NoButton);
  QApplication::processEvents();
}

// Shows the picker window's Wheel tab and returns the wheel, laid out.
QWidget* show_wheel_tab(QDialog& dialog) {
  auto* tabs = dialog.findChild<QTabWidget*>(QStringLiteral("patchyColorPickerTabs"));
  auto* wheel = dialog.findChild<QWidget*>(QStringLiteral("patchyColorWheel"));
  CHECK(tabs != nullptr && wheel != nullptr);
  if (tabs == nullptr || wheel == nullptr) {
    return nullptr;
  }
  tabs->setCurrentWidget(wheel->parentWidget());
  QApplication::processEvents();
  CHECK(wheel->isVisible() && wheel->width() >= 80 && wheel->height() >= 80);
  return wheel;
}

// A point on the wheel's hue ring at `degrees` (counter-clockwise from 3 o'clock).
QPoint wheel_ring_point(const QWidget& wheel, double degrees) {
  // The middle of the ring, which narrows below the default size.
  const auto* shared = dynamic_cast<const patchy::ui::ColorWheelWidget*>(&wheel);
  const double radius = shared != nullptr ? (shared->wheel_geometry().outer + shared->wheel_geometry().inner) / 2.0
                                          : std::min(wheel.width(), wheel.height()) / 2.0 - 2.0 - 8.0;
  const double radians = degrees * 3.14159265358979323846 / 180.0;
  return QPoint(static_cast<int>(std::lround(wheel.width() / 2.0 + radius * std::cos(radians))),
                static_cast<int>(std::lround(wheel.height() / 2.0 - radius * std::sin(radians))));
}

// The hue the wheel's ring gives at `point` (ColorWheelWidget's own mapping).
int wheel_hue_at(const QWidget& wheel, QPoint point) {
  double degrees = std::atan2(wheel.height() / 2.0 - point.y(), point.x() - wheel.width() / 2.0) * 180.0 /
                   3.14159265358979323846;
  if (degrees < 0.0) {
    degrees += 360.0;
  }
  return static_cast<int>(std::lround(degrees)) % 360;
}

// GitHub issue 639: in the Foreground Color window a right-click or right-drag does what an
// Alt-click does on the Hue Cube field, hue strip and Wheel, and a right-click does on custom
// colors and read-only palette swatches; the window keeps showing the foreground.
void ui_color_picker_foreground_window_right_pick_sets_background() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  auto* strip = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  auto* add_custom = dialog->findChild<QPushButton*>(QStringLiteral("patchySetCustomColorButton"));
  const auto customs = dialog->findChildren<QPushButton*>(QStringLiteral("patchyCustomColorSwatch"));
  CHECK(picker != nullptr && grid != nullptr && plane != nullptr && strip != nullptr && add_custom != nullptr &&
        !customs.isEmpty());
  if (picker == nullptr || grid == nullptr || plane == nullptr || strip == nullptr || add_custom == nullptr ||
      customs.isEmpty()) {
    return;
  }

  // Read-only swatches (Basic colors): a right-click sets the background.
  click(*grid, picker_cell(*grid, 0));
  const auto first = canvas->primary_color();
  click(*grid, picker_cell(*grid, 1));
  const auto second = canvas->primary_color();
  CHECK(first.rgb() != second.rgb());
  right_click(*grid, picker_cell(*grid, 0));
  CHECK(canvas->secondary_color().rgb() == first.rgb());
  CHECK(canvas->primary_color().rgb() == second.rgb());
  CHECK(picker->currentColor().rgb() == second.rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Background color changed"));

  // The Hue Cube field: a right-click gives the background what a plain click there gives
  // the foreground, and a right-drag follows the pointer with the background cursor shown.
  const QPoint spot(plane->width() * 3 / 4, plane->height() / 4);
  right_click(*plane, spot);
  const auto right_picked = canvas->secondary_color();
  CHECK(right_picked.rgb() != first.rgb());
  CHECK(canvas->primary_color().rgb() == second.rgb());
  CHECK(picker->currentColor().rgb() == second.rgb());
  const QPoint drag_end(plane->width() / 4, plane->height() * 2 / 3);
  bool cursor_during_drag = false;
  right_drag(*plane, QPoint(plane->width() / 2, plane->height() / 2), drag_end,
             [&] { cursor_during_drag = shows_background_cursor(*plane); });
  CHECK(cursor_during_drag);
  CHECK(!shows_background_cursor(*plane));
  const auto dragged = canvas->secondary_color();
  CHECK(dragged.rgb() != right_picked.rgb());
  CHECK(canvas->primary_color().rgb() == second.rgb());
  CHECK(picker->currentColor().rgb() == second.rgb());
  click(*plane, spot);
  CHECK(canvas->primary_color().rgb() == right_picked.rgb());
  click(*plane, drag_end);
  CHECK(canvas->primary_color().rgb() == dragged.rgb());
  const auto foreground = canvas->primary_color();

  // The hue strip: that hue at full strength; a right-drag ends on the release point's hue.
  const QPoint strip_spot(strip->width() / 2, strip->height() / 3);
  right_click(*strip, strip_spot);
  CHECK(canvas->secondary_color().rgb() == QColor::fromHsv(strip_hue_at(strip_spot.y(), strip->height()), 255, 255).rgb());
  CHECK(canvas->primary_color().rgb() == foreground.rgb());
  const QPoint strip_end(strip->width() / 2, strip->height() * 2 / 3);
  right_drag(*strip, strip_spot, strip_end, [] {});
  CHECK(canvas->secondary_color().rgb() == QColor::fromHsv(strip_hue_at(strip_end.y(), strip->height()), 255, 255).rgb());
  CHECK(canvas->primary_color().rgb() == foreground.rgb());
  CHECK(picker->currentColor().rgb() == foreground.rgb());

  // A custom color: a right-click sets the background and leaves the slot unselected.
  click(*grid, picker_cell(*grid, 3));
  const auto third = canvas->primary_color();
  add_custom->click();
  QApplication::processEvents();
  click(*grid, picker_cell(*grid, 1));
  CHECK(canvas->primary_color().rgb() == second.rgb());
  right_click(*customs.front(), QPoint(customs.front()->width() / 2, customs.front()->height() / 2));
  CHECK(canvas->secondary_color().rgb() == third.rgb());
  CHECK(canvas->primary_color().rgb() == second.rgb());
  CHECK(picker->currentColor().rgb() == second.rgb());

  // The Wheel: its ring gives that hue at full strength, a right-drag the release point's hue;
  // the window's own color stays.
  auto* wheel = show_wheel_tab(*dialog);
  if (wheel != nullptr) {
    const QPoint ring_start = wheel_ring_point(*wheel, 0.0);
    const QPoint ring_end = wheel_ring_point(*wheel, 120.0);
    right_click(*wheel, ring_start);
    CHECK(canvas->secondary_color().rgb() == QColor::fromHsv(wheel_hue_at(*wheel, ring_start), 255, 255).rgb());
    CHECK(canvas->primary_color().rgb() == second.rgb());
    bool wheel_cursor = false;
    right_drag(*wheel, ring_start, ring_end, [&] { wheel_cursor = shows_background_cursor(*wheel); });
    CHECK(wheel_cursor);
    CHECK(wheel_hue_at(*wheel, ring_end) != wheel_hue_at(*wheel, ring_start));
    CHECK(canvas->secondary_color().rgb() == QColor::fromHsv(wheel_hue_at(*wheel, ring_end), 255, 255).rgb());
    CHECK(canvas->primary_color().rgb() == second.rgb());
    CHECK(picker->currentColor().rgb() == second.rgb());
    // The inner square: what a plain click there gives the foreground.
    const QPoint inner(wheel->width() / 2 + 6, wheel->height() / 2 - 6);
    right_click(*wheel, inner);
    const auto inner_picked = canvas->secondary_color();
    CHECK(canvas->primary_color().rgb() == second.rgb());
    click(*wheel, inner);
    CHECK(canvas->primary_color().rgb() == inner_picked.rgb());
  }
  dialog->close();
  QApplication::processEvents();
}

// Runs the palette grid's right-click menu at `point` and returns the object names of its
// actions; `trigger` names one to run, and a nonempty `artifact` saves the window with the menu.
QStringList palette_menu_actions(QWidget& grid, QPoint point, const QString& trigger = {},
                                 const std::string& artifact = {}) {
  QStringList names;
  QTimer::singleShot(0, &grid, [&] {
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    if (menu == nullptr) {
      return;
    }
    if (!artifact.empty()) {
      save_window_popup_artifact(artifact, *grid.window(), grid, *menu);
    }
    QAction* chosen = nullptr;
    for (auto* action : menu->actions()) {
      names << action->objectName();
      if (!trigger.isEmpty() && action->objectName() == trigger) {
        chosen = action;
      }
    }
    menu->close();
    if (chosen != nullptr) {
      chosen->trigger();
    }
  });
  QContextMenuEvent context(QContextMenuEvent::Mouse, point, grid.mapToGlobal(point));
  QApplication::sendEvent(&grid, &context);
  QApplication::processEvents();
  return names;
}

// GitHub issue 639: an editable palette (here the document's) keeps its Set Name / Rename
// menu in the Foreground Color window, which adds Set as Background Color; a right press
// there opens the menu and picks nothing. The Background Color window's menu has no entry.
void ui_color_picker_foreground_window_palette_menu_sets_background() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  CHECK(run_script(window, "app.activeDocument.setPalette(['#102030','#a0b0c0','#c04020']);"));
  QApplication::processEvents();
  for (const char* chip : {"foregroundColorButton", "backgroundColorButton"}) {
    const bool foreground_window = QLatin1String(chip) == QLatin1String("foregroundColorButton");
    auto* dialog = open_color_window(window, chip);
    if (dialog == nullptr) {
      return;
    }
    auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"));
    auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
    CHECK(combo != nullptr && grid != nullptr);
    if (combo == nullptr || grid == nullptr) {
      return;
    }
    combo->setCurrentIndex(combo->findData(QStringLiteral("current")));
    QApplication::processEvents();
    CHECK(grid->property("paletteColorCount").toInt() == 3);

    const auto foreground = canvas->primary_color();
    const auto background = canvas->secondary_color();
    right_click(*grid, picker_cell(*grid, 0));
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    CHECK(canvas->secondary_color().rgb() == background.rgb());

    const auto names = palette_menu_actions(*grid, picker_cell(*grid, 2), QStringLiteral("paletteSetBackgroundAction"),
                                            foreground_window ? "issue639_foreground_window_palette_menu"
                                                              : "issue639_background_window_palette_menu");
    CHECK(names.contains(QStringLiteral("paletteRenameAction")));
    CHECK(names.contains(QStringLiteral("paletteSetBackgroundAction")) == foreground_window);
    if (foreground_window) {
      CHECK(names.indexOf(QStringLiteral("paletteSetBackgroundAction")) == 0);
      CHECK(canvas->secondary_color().rgb() == QColor(0xc0, 0x40, 0x20).rgb());
    } else {
      CHECK(canvas->secondary_color().rgb() == background.rgb());
    }
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    dialog->close();
    // The window deletes itself on close: flush that so the next lookup finds the new one.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();
  }
}

// GitHub issue 639: a picker without the background pick (the Background Color window here,
// as Layer Style's color pickers) keeps plain right-click behavior: nothing is picked.
void ui_color_picker_without_background_pick_ignores_right_click() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "backgroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  auto* strip = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  auto* custom = dialog->findChild<QPushButton*>(QStringLiteral("patchyCustomColorSwatch"));
  CHECK(picker != nullptr && grid != nullptr && plane != nullptr && strip != nullptr && custom != nullptr);
  if (picker == nullptr || grid == nullptr || plane == nullptr || strip == nullptr || custom == nullptr) {
    return;
  }
  click(*grid, picker_cell(*grid, 2));
  const auto foreground = canvas->primary_color();
  const auto background = canvas->secondary_color();
  const auto unchanged = [&] {
    return canvas->primary_color().rgb() == foreground.rgb() && canvas->secondary_color().rgb() == background.rgb() &&
           picker->currentColor().rgb() == background.rgb();
  };
  right_click(*grid, picker_cell(*grid, 5));
  CHECK(unchanged());
  right_drag(*plane, QPoint(plane->width() / 3, plane->height() / 3), QPoint(plane->width() * 2 / 3, plane->height() / 2),
             [] {});
  CHECK(unchanged());
  CHECK(!shows_background_cursor(*plane));
  right_drag(*strip, QPoint(strip->width() / 2, strip->height() / 4), QPoint(strip->width() / 2, strip->height() / 2),
             [] {});
  CHECK(unchanged());
  right_click(*custom, QPoint(custom->width() / 2, custom->height() / 2));
  CHECK(unchanged());
  if (auto* wheel = show_wheel_tab(*dialog); wheel != nullptr) {
    right_drag(*wheel, wheel_ring_point(*wheel, 0.0), wheel_ring_point(*wheel, 120.0), [] {});
    CHECK(unchanged());
    right_click(*wheel, QPoint(wheel->width() / 2, wheel->height() / 2));
    CHECK(unchanged());
  }
  // The read-only grid has no menu here either.
  CHECK(palette_menu_actions(*grid, picker_cell(*grid, 1)).isEmpty());
  dialog->close();
  QApplication::processEvents();
}

// The brightness of a pixel's darkest channel: high only on the markers' white lines where the
// color under them is saturated or dark.
int darkest_channel(QRgb pixel) { return std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)}); }

// The center of the plane's crosshair, searched for around `near` (a saturated spot).
QPointF crosshair_center(QWidget& plane, QPoint near) {
  const auto image = plane.grab().toImage();
  QRect lines;
  for (int y = std::max(1, near.y() - 14); y <= std::min(image.height() - 2, near.y() + 14); ++y) {
    for (int x = std::max(1, near.x() - 14); x <= std::min(image.width() - 2, near.x() + 14); ++x) {
      if (darkest_channel(image.pixel(x, y)) > 90) {
        lines |= QRect(x, y, 1, 1);
      }
    }
  }
  return lines.isEmpty() ? QPointF(-100.0, -100.0) : QRectF(lines).center() - QPointF(0.5, 0.5);
}

// The row of the hue bar's marker line, or -100.
double hue_marker_row(QWidget& strip) {
  const auto image = strip.grab().toImage();
  int first = -1;
  int last = -1;
  for (int y = 1; y < image.height() - 1; ++y) {
    if (darkest_channel(image.pixel(image.width() / 2, y)) > 90) {
      first = first < 0 ? y : first;
      last = y;
    }
  }
  return first < 0 ? -100.0 : (first + last) / 2.0;
}

// The panel section's divider dragged to `height`; the panel below gives or takes the rest.
void drag_section_to(patchy::ui::PanelColumn& column, QWidget& section, int height) {
  auto* splitter = column.splitter();
  const int index = splitter->indexOf(&section);
  auto sizes = splitter->sizes();
  CHECK(index >= 0 && index + 1 < sizes.size());
  sizes[index + 1] += sizes[index] - height;
  sizes[index] = height;
  splitter->setSizes(sizes);
  QApplication::processEvents();
}

// A hue bar, in the panel or in a color window: 19 px of color inside a 1 px border, red, purple,
// blue, cyan, green, yellow and red from the top. A click sets the hue painted under it and the
// marker lands there; with the right button or Alt it is the background's, at full strength.
void check_hue_bar(QWidget& strip, const patchy::ui::CanvasWidget& canvas, const char* where) {
  const int last = strip.height() - 1;
  const QPoint center(strip.width() / 2, 0);
  const auto at = [&](int y) { return QPoint(center.x(), y); };
  const auto painted = [&strip](int x, int y) { return strip.grab().toImage().pixelColor(x, y); };
  // The marker at the bottom, out of the way of the colors.
  click(strip, at(last));
  std::printf("[INFO] %s hue bar %dx%d: hue %d at the top, %d in the middle, %d near the bottom\n", where, strip.width(),
              strip.height(), painted(center.x(), 1).hsvHue(), painted(center.x(), last / 2).hsvHue(),
              painted(center.x(), last - 4).hsvHue());
  CHECK(strip.width() == 21);
  const int row = last / 3;
  const QColor border(26, 26, 26);
  CHECK(painted(0, row).rgb() == border.rgb() && painted(20, row).rgb() == border.rgb());
  for (int x = 1; x <= 19; ++x) {
    CHECK(painted(x, row).hsvSaturation() == 255 && painted(x, row).value() == 255);
  }
  // Purple, blue, cyan, green and yellow, a sixth of the bar apart, under the top's red.
  const int step = static_cast<int>(std::ceil(360.0 / last)) + 1;
  for (int sixth = 1; sixth <= 5; ++sixth) {
    CHECK(std::abs(painted(center.x(), last * sixth / 6).hsvHue() - (360 - 60 * sixth)) <= step);
  }
  CHECK(painted(center.x(), 1).hsvHue() >= 359 - 2 * step);

  for (const int y : {0, last / 6, last / 3, last / 2, last * 3 / 4, last}) {
    click(strip, at(y));
    CHECK(std::abs(canvas.primary_color().hsvHue() - strip_hue_at(y, strip.height())) <= 1);
    if (y > 2 && y < last - 2) {
      CHECK(std::abs(hue_marker_row(strip) - y) <= 1.5);
    }
  }
  // The background takes the painted color, and the foreground's marker stays.
  click(strip, at(last * 3 / 4));
  const auto foreground = canvas.primary_color();
  for (const int y : {last / 4, last / 2}) {
    const auto under = painted(center.x(), y);
    click(strip, at(y), Qt::AltModifier);
    CHECK(canvas.secondary_color().rgb() == under.rgb());
    const auto other = painted(center.x(), y + 9);
    right_click(strip, at(y + 9));
    CHECK(canvas.secondary_color().rgb() == other.rgb());
    CHECK(canvas.primary_color().rgb() == foreground.rgb() && std::abs(hue_marker_row(strip) - last * 3 / 4) <= 1.5);
  }
  // A drag past an end stops at that end's hue.
  send_mouse(strip, QEvent::MouseButtonPress, at(last / 2), Qt::LeftButton, Qt::LeftButton);
  send_mouse(strip, QEvent::MouseMove, at(-30), Qt::NoButton, Qt::LeftButton);
  CHECK(canvas.primary_color().hsvHue() == 359);
  send_mouse(strip, QEvent::MouseMove, at(last + 30), Qt::NoButton, Qt::LeftButton);
  CHECK(canvas.primary_color().hsvHue() == 0);
  send_mouse(strip, QEvent::MouseButtonRelease, at(last + 30), Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
}

// GitHub issue 873: the Color panel's hue bar and the color windows' one are the same, and run the
// way the panel's upright Hue slider does. The wheel keeps its own direction.
void ui_color_hue_bar_width_and_direction() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  const QString tab_key = QStringLiteral("colorPanel/lastTab");
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(tab_key, 0);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 1000);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(panel != nullptr && column != nullptr);
  auto* section = column->section_widget(kColorPanel);
  const auto set_hex = [&](const char* hex) {
    panel->hex_edit()->setText(QString::fromLatin1(hex));
    CHECK(QMetaObject::invokeMethod(panel->hex_edit(), "editingFinished", Qt::DirectConnection));
    QApplication::processEvents();
  };
  set_hex("2F7DD8");
  drag_section_to(*column, *section, 280);
  save_widget_artifact("ui_color_hue_bar_panel", *section);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  CHECK(dialog != nullptr);
  const auto close_dialog = qScopeGuard([dialog] { dialog->close(); });
  auto* strip = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  CHECK(strip != nullptr && plane != nullptr);
  save_widget_artifact("ui_color_hue_bar_window", *dialog);

  // Strong colors, so a hue survives the canvas's 8-bit RGB.
  click(*plane, QPoint(plane->width() - 1, 0));
  check_hue_bar(*strip, *canvas, "Color window");
  check_hue_bar(*panel->hue_strip(), *canvas, "Color panel");

  // The upright Hue slider agrees with the bar, end for end.
  click(*panel->hue_strip(), QPoint(4, 0));
  const int bar_top = panel->hue();
  auto parts = panel->parts();
  parts.sliders = {false, true, false};
  parts.orientation = patchy::ui::ColorPanelOrientation::Vertical;
  panel->set_parts(parts);
  QApplication::processEvents();
  auto* track = panel->wheel_channel_track(ColorDockPanel::Channel::Hue);
  CHECK(track->isVisible());
  click(*track, QPoint(track->width() / 2, track->height() - 1));
  CHECK(panel->hue() == 0);
  click(*track, QPoint(track->width() / 2, 0));
  CHECK(panel->hue() == bar_top && bar_top == 359);

  // The wheel's ring still runs counter-clockwise from red at 3 o'clock.
  parts.control = patchy::ui::ColorPanelControl::Wheel;
  panel->set_parts(parts);
  QApplication::processEvents();
  for (const double degrees : {30.0, 90.0, 200.0}) {
    click(*panel->wheel(), wheel_ring_point(*panel->wheel(), degrees));
    CHECK(std::abs(panel->hue() - degrees) <= 2.0);
  }
}

// The picker's color plane and hue bar cover their tab page: plane, gap, bar, no space left.
void check_hue_cube_fills_page(QDialog& dialog) {
  auto* tabs = dialog.findChild<QTabWidget*>(QStringLiteral("patchyColorPickerTabs"));
  auto* plane = dialog.findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  auto* strip = dialog.findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  CHECK(tabs != nullptr && plane != nullptr && strip != nullptr);
  auto* page = tabs->widget(0);
  CHECK(tabs->currentIndex() == 0 && plane->parentWidget() == page && strip->parentWidget() == page);
  const auto area = page->layout()->contentsRect();
  const auto plane_box = plane->geometry();
  const auto strip_box = strip->geometry();
  CHECK(plane_box.topLeft() == area.topLeft() && plane_box.bottom() == area.bottom());
  CHECK(strip_box.topRight() == area.topRight() && strip_box.bottom() == area.bottom());
  CHECK(strip_box.width() == patchy::ui::HueSliderWidget::kDefaultWidth);
  CHECK(strip_box.left() - plane_box.right() - 1 == page->layout()->spacing());
  CHECK(plane_box.width() >= patchy::ui::ColorPlaneWidget::kDefaultSize);
  CHECK(plane_box.height() >= patchy::ui::ColorPlaneWidget::kDefaultSize);
  // Neither runs past the window's edge.
  CHECK(plane->visibleRegion().boundingRect() == plane->rect());
  CHECK(strip->visibleRegion().boundingRect() == strip->rect());
}

// GitHub issue 873: the color windows' first tab is called Hue Cube, like the Color panel's
// view, and its plane and hue bar fill the tab at the opening size, larger, and back at the
// smallest size. Picks at the edges, a drag past them, a right-click and the markers follow
// the size.
void ui_color_picker_hue_cube_tab_fills_its_page() {
  const QString tab_key = QStringLiteral("colorPanel/lastTab");
  SettingsValueRestorer tab_setting(tab_key);
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(tab_key, 0);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  auto* tabs = dialog->findChild<QTabWidget*>(QStringLiteral("patchyColorPickerTabs"));
  auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
  auto* strip = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  CHECK(picker != nullptr && tabs != nullptr && plane != nullptr && strip != nullptr);
  const QSize opening = dialog->size();
  const QSize smallest = dialog->minimumSizeHint().expandedTo(dialog->minimumSize());
  std::printf("[INFO] color window opens at %dx%d, smallest %dx%d; plane %dx%d, bar %dx%d\n", opening.width(),
              opening.height(), smallest.width(), smallest.height(), plane->width(), plane->height(), strip->width(),
              strip->height());
  std::fflush(stdout);
  picker->setCurrentColor(QColor(0x2f, 0x7d, 0xd8));
  QApplication::processEvents();
  save_widget_artifact("ui_color_picker_hue_cube_opening", *dialog);
  dialog->resize(960, 700);
  QApplication::processEvents();
  save_widget_artifact("ui_color_picker_hue_cube_large", *dialog);
  dialog->resize(opening);
  QApplication::processEvents();

  CHECK(tabs->tabText(0) == QStringLiteral("Hue Cube"));
  CHECK(tabs->tabText(1) == QStringLiteral("Wheel"));
  CHECK(tabs->tabText(2) == QStringLiteral("Sliders"));
  // 640 x 418, or as high as the window's rows need with the fonts in use.
  CHECK(opening == QSize(640, 418).expandedTo(smallest));

  for (const QSize size : {opening, QSize(960, 700), smallest}) {
    dialog->resize(size);
    QApplication::processEvents();
    CHECK(dialog->size() == size);
    check_hue_cube_fills_page(*dialog);
    const int right = plane->width() - 1;
    const int bottom = plane->height() - 1;

    // The hue bar's ends and middle.
    click(*plane, QPoint(right, 0));
    click(*strip, QPoint(4, 0));
    CHECK(canvas->primary_color().hsvHue() == 359);
    click(*strip, QPoint(4, strip->height() - 1));
    CHECK(canvas->primary_color().hsvHue() == 0);
    const int hue_row = strip->height() * 3 / 5;
    click(*strip, QPoint(4, hue_row));
    const int hue = strip_hue_at(hue_row, strip->height());
    CHECK(std::abs(canvas->primary_color().hsvHue() - hue) <= 1);
    CHECK(std::abs(hue_marker_row(*strip) - hue_row) <= 2.0);

    // The plane's corners, and a spot near the far right edge, close to full saturation.
    click(*plane, QPoint(0, 0));
    CHECK(canvas->primary_color().rgb() == QColor(Qt::white).rgb());
    click(*plane, QPoint(right, bottom));
    CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
    click(*plane, QPoint(0, bottom));
    CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
    click(*plane, QPoint(right, 0));
    CHECK(canvas->primary_color().hsvSaturation() == 255 && canvas->primary_color().value() == 255);
    const QPoint near_edge(right - 6, plane->height() / 3);
    click(*plane, near_edge);
    CHECK(canvas->primary_color().hsvSaturation() >= 245 && canvas->primary_color().hsvSaturation() < 255);
    CHECK(canvas->primary_color().rgb() == field_color_at(hue, near_edge, plane->size()).rgb());

    // The crosshair is drawn where the click was, within one of the 256 steps.
    const QPoint spot(plane->width() * 4 / 5, plane->height() / 2);
    click(*plane, spot);
    CHECK(canvas->primary_color().rgb() == field_color_at(hue, spot, plane->size()).rgb());
    const auto cross = crosshair_center(*plane, spot);
    const double step = plane->width() / 256.0;
    CHECK(std::abs(cross.x() - spot.x()) <= step + 1.0 && std::abs(cross.y() - spot.y()) <= step + 1.0);

    // A drag past the top right corner stops at the corner's color.
    send_mouse(*plane, QEvent::MouseButtonPress, spot, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*plane, QEvent::MouseMove, QPoint(right + 60, -40), Qt::NoButton, Qt::LeftButton);
    CHECK(canvas->primary_color().hsvSaturation() == 255 && canvas->primary_color().value() == 255);
    send_mouse(*plane, QEvent::MouseButtonRelease, QPoint(right + 60, -40), Qt::LeftButton, Qt::NoButton);

    // A right-click near the far edge sets the background and leaves the foreground.
    const auto foreground = canvas->primary_color();
    right_click(*plane, near_edge);
    CHECK(canvas->secondary_color().rgb() == field_color_at(hue, near_edge, plane->size()).rgb());
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
  }
  dialog->close();
  QApplication::processEvents();

  // The window the other color buttons open (Fill, layer styles, adjustments) is the same,
  // and taller by its row of OK and Cancel.
  bool request_checked = false;
  QTimer::singleShot(0, &window, guarded([&] {
    auto* request = patchy::ui::open_color_picker_dialog();
    CHECK(request != nullptr && request->isVisible());
    const auto close_request = qScopeGuard([request] { request->reject(); });
    QApplication::processEvents();
    save_widget_artifact("ui_color_picker_hue_cube_request", *request);
    const auto* buttons = request->findChild<QDialogButtonBox*>();
    CHECK(buttons != nullptr);
    CHECK(request->size() ==
          opening + QSize(0, buttons->height() + buttons->parentWidget()->layout()->spacing()));
    check_hue_cube_fills_page(*request);
    auto* request_plane = request->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
    auto* request_picker = request->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
    CHECK(request_plane != nullptr && request_picker != nullptr);
    click(*request_plane, QPoint(request_plane->width() - 7, 0));
    CHECK(request_picker->currentColor().hsvSaturation() >= 245);
    CHECK(request_picker->currentColor().value() == 255);
    request_checked = true;
  }));
  (void)patchy::ui::request_patchy_color(&window, QColor(40, 90, 200), QStringLiteral("Color Overlay"));
  CHECK(request_checked);

  // In every language all three tabs show without scroll arrows, at the opening and the
  // smallest size, and at the opening size each name shows whole. Brazilian Portuguese is the
  // exception: its Wheel and Sliders names alone nearly fill the row, so names are shortened.
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  for (const auto& language : languages.available_languages()) {
    CHECK(languages.set_language(language.code, false));
    QTimer::singleShot(0, &window, guarded([&] {
      auto* request = patchy::ui::open_color_picker_dialog();
      CHECK(request != nullptr);
      const auto close_request = qScopeGuard([request] { request->reject(); });
      QApplication::processEvents();
      auto* bar = request->findChild<QTabWidget*>(QStringLiteral("patchyColorPickerTabs"))->tabBar();
      if (language.code == QStringLiteral("ru")) {
        save_widget_artifact("ui_color_picker_hue_cube_ru", *request);
      }
      const QSize least = request->minimumSizeHint().expandedTo(request->minimumSize());
      // Wider than in English only where the number rows' labels need it.
      const QSize language_opening = request->size();
      CHECK(language_opening == QSize(640, 450).expandedTo(least));
      for (const QSize size : {language_opening, least}) {
        request->resize(size);
        QApplication::processEvents();
        if (language.code == QStringLiteral("de") || language.code == QStringLiteral("pt_BR")) {
          save_widget_artifact("ui_color_picker_hue_cube_" + language.code.toStdString() +
                                   (size == language_opening ? "_opening" : "_smallest"),
                               *request);
        }
        const int tabs_end = bar->tabRect(bar->count() - 1).right();
        int whole_names = 0;
        for (int index = 0; index < bar->count(); ++index) {
          whole_names +=
              bar->tabRect(index).width() >= bar->fontMetrics().horizontalAdvance(bar->tabText(index)) + 28 ? 1 : 0;
        }
        std::printf("[INFO] %s: window %dx%d, tabs end at %d of %d, %d names whole\n",
                    language.code.toUtf8().constData(), request->width(), request->height(), tabs_end,
                    bar->parentWidget()->width(), whole_names);
        std::fflush(stdout);
        CHECK(tabs_end < bar->parentWidget()->width());
        for (const auto* arrow : bar->findChildren<QToolButton*>()) {
          CHECK(!arrow->isVisible());
        }
        CHECK(whole_names == bar->count() || size == least || language.code == QStringLiteral("pt_BR"));
        check_hue_cube_fills_page(*request);
      }
    }));
    (void)patchy::ui::request_patchy_color(&window, QColor(40, 90, 200), QStringLiteral("Color Overlay"));
  }
}

// What the number rows under a color window's tabs have to show: the text beside each box
// (direct children of the picker column, the color's name aside) and the boxes themselves.
struct PickerFooter {
  QList<QLabel*> labels;
  QList<QWidget*> fields;
};

PickerFooter picker_footer(QDialog& dialog) {
  PickerFooter footer;
  auto* column = dialog.findChild<QWidget*>(QStringLiteral("patchyColorPickerColumn"));
  CHECK(column != nullptr);
  for (auto* label : column->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (label->objectName() != QStringLiteral("patchyColorNameLabel")) {
      footer.labels.push_back(label);
    }
  }
  for (const char* name : {"patchyColorHueSpin", "patchyColorSaturationSpin", "patchyColorValueSpin",
                           "patchyColorRedSpin", "patchyColorGreenSpin", "patchyColorBlueSpin", "patchyColorHtmlEdit",
                           "patchyColorCyanSpin", "patchyColorMagentaSpin", "patchyColorYellowSpin",
                           "patchyColorBlackSpin"}) {
    auto* field = column->findChild<QWidget*>(QLatin1String(name), Qt::FindDirectChildrenOnly);
    CHECK(field != nullptr);
    footer.fields.push_back(field);
  }
  CHECK(footer.labels.size() == footer.fields.size());
  return footer;
}

// Each label shows its whole text, and each box is as wide as it needs, inside the picker, and
// clear of every other label and box. Returns how many of these fail, printing each.
int cut_picker_footer_parts(QDialog& dialog, const std::string& where) {
  auto* picker = dialog.findChild<QWidget*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(picker != nullptr);
  const auto footer = picker_footer(dialog);
  int cut = 0;
  const auto report = [&](const QWidget* widget, const QString& text, const char* what, int has, int needs) {
    ++cut;
    std::printf("[INFO] %s: %s \"%s\" %s: %d of %d\n", where.c_str(), widget->metaObject()->className(),
                text.toUtf8().constData(), what, has, needs);
  };
  const auto in_picker = [picker](const QWidget* widget) {
    return QRect(widget->mapTo(picker, QPoint(0, 0)), widget->size());
  };
  QList<QWidget*> parts = footer.fields;
  for (auto* label : footer.labels) {
    parts.push_back(label);
    CHECK(!label->text().isEmpty());
    const int needs = label->fontMetrics().horizontalAdvance(label->text());
    if (label->contentsRect().width() < needs) {
      report(label, label->text(), "is cut", label->contentsRect().width(), needs);
    }
  }
  for (auto* field : footer.fields) {
    if (field->width() < field->minimumWidth()) {
      report(field, field->objectName(), "is narrow", field->width(), field->minimumWidth());
    }
  }
  for (auto* part : parts) {
    const auto box = in_picker(part);
    if (!picker->rect().contains(box) || part->visibleRegion().boundingRect() != part->rect()) {
      report(part, part->objectName(), "ends outside", box.right() + 1, picker->width());
    }
    for (auto* other : parts) {
      if (other != part && box.intersects(in_picker(other))) {
        report(part, part->objectName(), "runs into another", box.right() + 1, in_picker(other).left());
      }
    }
  }
  std::fflush(stdout);
  return cut;
}

// The number rows under the tabs stay whole in every language, at the opening size and at the
// smallest size the window allows, in the Foreground Color window and in the window the other
// color buttons open: long words (Russian, Brazilian Portuguese, Polish) used to be cut and to
// push the C, M, Y and K boxes out of the window, and at the smallest size every language was.
void ui_color_picker_number_rows_fit_in_every_language() {
  SettingsValueRestorer tab_setting(QStringLiteral("colorPanel/lastTab"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  int cut = 0;
  int windows = 0;
  const auto check_window = [&](QDialog& dialog, const std::string& code, const char* kind) {
    auto* picker = dialog.findChild<QWidget*>(QStringLiteral("patchyAdvancedColorPicker"));
    CHECK(picker != nullptr);
    QApplication::processEvents();
    const QSize opening = dialog.size();
    for (const bool smallest : {false, true}) {
      if (smallest) {
        dialog.resize(1, 1);
        QApplication::processEvents();
      }
      const std::string size = smallest ? "smallest" : "opening";
      // 640 x 450, 32 less without a button row, or as large as the window's rows need in
      // this language.
      const bool has_buttons = dialog.findChild<QDialogButtonBox*>() != nullptr;
      CHECK(!smallest || opening == QSize(640, has_buttons ? 450 : 418).expandedTo(dialog.size()));
      const auto width_of = [&](const char* name) {
        return dialog.findChild<QWidget*>(QLatin1String(name))->minimumSizeHint().width();
      };
      std::printf("[INFO] %s %s %s: window %dx%d, picker %d, contents ask for %d (swatches %d, right column %d, tabs %d)\n",
                  code.c_str(), kind, size.c_str(), dialog.width(), dialog.height(), picker->width(),
                  picker->layout()->minimumSize().width(), width_of("patchyColorSwatchColumn"),
                  width_of("patchyColorPickerColumn"), width_of("patchyColorPickerTabs"));
      save_widget_artifact("ui_color_picker_number_rows_" + code + "_" + kind + "_" + size, dialog);
      cut += cut_picker_footer_parts(dialog, code + " " + kind + " " + size);
    }
    // The window still grows and comes back.
    dialog.resize(opening + QSize(200, 100));
    QApplication::processEvents();
    CHECK(dialog.size() == opening + QSize(200, 100));
    cut += cut_picker_footer_parts(dialog, code + " " + kind + " larger");
    ++windows;
  };
  const auto available = languages.available_languages();
  CHECK(available.size() >= 14);
  for (const auto& language : available) {
    CHECK(languages.set_language(language.code, false));
    const auto code = language.code.toStdString();
    auto* dialog = open_color_window(window, "foregroundColorButton");
    CHECK(dialog != nullptr);
    check_window(*dialog, code, "foreground");
    dialog->close();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QTimer::singleShot(0, &window, guarded([&] {
      auto* request = patchy::ui::open_color_picker_dialog();
      CHECK(request != nullptr);
      const auto close_request = qScopeGuard([request] { request->reject(); });
      check_window(*request, code, "request");
    }));
    (void)patchy::ui::request_patchy_color(&window, QColor(40, 90, 200), QStringLiteral("Color Overlay"));
  }
  CHECK(windows == 2 * static_cast<int>(available.size()));

  // A remembered palette file with a long name leaves the window's width to the rows.
  SettingsValueRestorer choice_setting(QStringLiteral("palettes/lastPaletteChoice"));
  SettingsValueRestorer file_setting(QStringLiteral("palettes/lastPaletteFile"));
  QDir().mkpath(QStringLiteral("test-artifacts"));
  const auto palette_path =
      QFileInfo(QStringLiteral("test-artifacts/ui_color_picker_number_rows_%1.gpl").arg(QString(90, QLatin1Char('W'))))
          .absoluteFilePath();
  {
    QFile file(palette_path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write("GIMP Palette\nName: Long\n#\n255 0 0 Red\n0 0 255 Blue\n");
  }
  const auto remove_palette = qScopeGuard([&palette_path] { QFile::remove(palette_path); });
  CHECK(languages.set_language(QStringLiteral("en"), false));
  auto* plain = open_color_window(window, "foregroundColorButton");
  CHECK(plain != nullptr);
  const QSize plain_opening = plain->size();
  const QSize plain_least = plain->minimumSizeHint();
  plain->close();
  QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("palettes/lastPaletteChoice"), QStringLiteral("file"));
    settings.setValue(QStringLiteral("palettes/lastPaletteFile"), palette_path);
    settings.sync();
  }
  auto* named = open_color_window(window, "foregroundColorButton");
  CHECK(named != nullptr);
  auto* combo = named->findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"));
  CHECK(combo != nullptr && combo->currentText().contains(QStringLiteral("WWWW")));
  save_widget_artifact("ui_color_picker_number_rows_long_palette_name", *named);
  CHECK(named->size() == plain_opening && named->minimumSizeHint() == plain_least);
  cut += cut_picker_footer_parts(*named, "long palette name");
  named->close();
  QApplication::processEvents();
  CHECK(cut == 0);
}

using View = ColorDockPanel::View;
using Channel = ColorDockPanel::Channel;
const QString kColorPanelViewKey = QStringLiteral("colorPanel/view");

// The value a click at `x` on a channel track sets.
int track_value_at(QWidget& track, Channel channel, int x) {
  return patchy::ui::rounded_scaled_channel(std::clamp(x, 0, track.width() - 1), std::max(1, track.width() - 1),
                                            ColorDockPanel::channel_maximum(channel));
}

int checked_view_count(const ColorDockPanel& panel) {
  int checked = 0;
  for (const auto view : {View::HueCube, View::RgbSliders, View::HsbSliders, View::CmykSliders, View::Wheel}) {
    checked += panel.view_action(view)->isChecked() ? 1 : 0;
  }
  return checked;
}

int percent_of(int byte_value) { return static_cast<int>(std::lround(byte_value * 100.0 / 255.0)); }

void ui_color_panel_view_menu_switches_views() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* panel = open_color_panel(window);
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (panel == nullptr || column == nullptr) {
    return;
  }
  // The Hue Cube is the default; the gear at the right end of the panel's title row lists
  // the views as its quick layouts (the rest of its menu: ui_color_panel_settings_menu_states).
  CHECK(panel->view() == View::HueCube);
  CHECK(panel->view_action(View::HueCube)->isChecked());
  CHECK(checked_view_count(*panel) == 1);
  auto* button = panel->settings_button();
  CHECK(button->isVisible() && button->isEnabled());
  CHECK(button->popupMode() == QToolButton::InstantPopup);
  CHECK(button->menu() != nullptr);
  auto* views = button->menu() != nullptr ? button->menu()->findChild<QMenu*>(QStringLiteral("colorPanelQuickLayoutsMenu"))
                                          : nullptr;
  CHECK(views != nullptr);
  if (views != nullptr) {
    const auto entries = views->actions();
    CHECK(entries.size() == 5);
    if (entries.size() == 5) {
      CHECK(entries[0]->text() == QStringLiteral("Hue Cube"));
      CHECK(entries[1]->text() == QStringLiteral("RGB Sliders"));
      CHECK(entries[2]->text() == QStringLiteral("HSV Sliders"));
      CHECK(entries[3]->text() == QStringLiteral("CMYK Sliders"));
      CHECK(entries[4]->text() == QStringLiteral("Wheel"));
    }
  }
  CHECK(button->toolTip() == QStringLiteral("Color panel settings"));
  // In the Color panel's own title row, below the tab bar, at its right end; the row keeps
  // the height of the other title rows.
  auto* title = window.findChild<QWidget*>(QStringLiteral("colorDockTitle"));
  CHECK(title != nullptr && button->parentWidget() == title);
  if (title != nullptr) {
    CHECK(button->geometry().right() >= title->width() - 12);
    CHECK(title->rect().contains(button->geometry()));
    auto* palette_title = window.findChild<QWidget*>(QStringLiteral("paletteDockTitle"));
    CHECK(palette_title != nullptr && title->sizeHint().height() == palette_title->sizeHint().height());
  }
  auto* tabs = column->tab_bar(kColorPanel);
  CHECK(tabs != nullptr && !tabs->isAncestorOf(button));
  // Nothing is left under the pair, and the right-click menu no longer lists the views.
  CHECK(!panel->isAncestorOf(button));
  CHECK(panel->findChild<QWidget*>(QStringLiteral("colorPanelViewButton")) == nullptr);
  if (title != nullptr) {
    bool saw_menu = false;
    QTimer::singleShot(0, guarded([&] {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      CHECK(menu != nullptr);
      if (menu == nullptr) {
        return;
      }
      saw_menu = true;
      CHECK(menu->objectName() == QStringLiteral("panelHeaderMenu"));
      for (const auto view : {View::HueCube, View::RgbSliders, View::HsbSliders, View::CmykSliders, View::Wheel}) {
        CHECK(!menu->actions().contains(panel->view_action(view)));
      }
      menu->close();
    }));
    const QPoint position(title->width() / 3, title->height() / 2);
    QContextMenuEvent event(QContextMenuEvent::Mouse, position, title->mapToGlobal(position));
    QApplication::sendEvent(title, &event);
    QApplication::processEvents();
    CHECK(saw_menu);
  }
  auto* section = column->section_widget(kColorPanel);
  const int cube_height = section->height();
  // A strong color, so every track shows a range.
  click(*panel->hue_strip(), QPoint(panel->hue_strip()->width() / 2, panel->hue_strip()->height() / 2));
  click(*panel->field(), QPoint(panel->field()->width() * 4 / 5, panel->field()->height() / 5));

  // RGB Sliders, picked from the gear's menu: three rows of track and number, the cube
  // hidden, and the section shorter.
  if (views != nullptr && views->actions().size() == 5) {
    views->actions()[1]->trigger();
  }
  QApplication::processEvents();
  CHECK(panel->view() == View::RgbSliders);
  CHECK(checked_view_count(*panel) == 1);
  CHECK(!panel->field()->isVisible());
  for (const auto channel : {Channel::Red, Channel::Green, Channel::Blue}) {
    CHECK(panel->channel_track(channel)->isVisible());
    CHECK(panel->channel_spin(channel)->isVisible());
    CHECK(panel->channel_spin(channel)->maximum() == 255);
  }
  CHECK(!panel->channel_track(Channel::Hue)->isVisible());
  const int rgb_height = section->height();
  CHECK(rgb_height < cube_height);
  // The rows fit: the last number box ends inside the panel.
  auto* blue = panel->channel_spin(Channel::Blue);
  CHECK(blue->mapTo(panel, QPoint(0, blue->height())).y() <= panel->height());
  save_widget_artifact("ui_color_panel_rgb_sliders", *section);

  // HSV Sliders: degrees and percent.
  panel->view_action(View::HsbSliders)->trigger();
  QApplication::processEvents();
  CHECK(panel->view() == View::HsbSliders);
  CHECK(checked_view_count(*panel) == 1);
  CHECK(panel->channel_track(Channel::Hue)->isVisible());
  CHECK(!panel->channel_track(Channel::Red)->isVisible());
  CHECK(panel->channel_spin(Channel::Hue)->maximum() == 359);
  CHECK(panel->channel_spin(Channel::Saturation)->maximum() == 100);
  CHECK(panel->channel_spin(Channel::Brightness)->maximum() == 100);
  CHECK(section->height() < cube_height);
  save_widget_artifact("ui_color_panel_hsb_sliders", *section);

  // CMYK Sliders: four rows of ink percent, all of them inside the panel, which grows by
  // the fourth row (taller than the cube's 170 with offscreen's tall number boxes).
  const int hsb_height = section->height();
  if (views != nullptr && views->actions().size() == 5) {
    views->actions()[3]->trigger();
  }
  QApplication::processEvents();
  CHECK(panel->view() == View::CmykSliders);
  CHECK(checked_view_count(*panel) == 1);
  for (const auto channel : {Channel::Cyan, Channel::Magenta, Channel::Yellow, Channel::Black}) {
    CHECK(panel->channel_track(channel)->isVisible());
    CHECK(panel->channel_spin(channel)->isVisible());
    CHECK(panel->channel_spin(channel)->maximum() == 100);
    CHECK(panel->channel_spin(channel)->suffix() == panel->channel_spin(Channel::Saturation)->suffix());
  }
  CHECK(!panel->channel_track(Channel::Hue)->isVisible());
  CHECK(section->height() > hsb_height);
  auto* black = panel->channel_spin(Channel::Black);
  CHECK(black->mapTo(panel, QPoint(0, black->height())).y() <= panel->height());
  save_widget_artifact("ui_color_panel_cmyk_sliders", *section);
  if (views != nullptr) {
    views->adjustSize();
    save_widget_artifact("ui_color_panel_view_menu", *views);
  }

  // Back to the cube: it takes its preferred height back.
  panel->view_action(View::HueCube)->trigger();
  QApplication::processEvents();
  CHECK(panel->view() == View::HueCube);
  CHECK(panel->field()->isVisible() && panel->hue_strip()->isVisible());
  CHECK(section->height() > rgb_height);
  save_widget_artifact("ui_color_panel_hue_cube", *section);
}

void ui_color_panel_sliders_set_foreground() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  panel->set_view(View::RgbSliders);
  QApplication::processEvents();
  const auto background = canvas->secondary_color();

  // A click on the red track sets red only.
  auto* red = panel->channel_track(Channel::Red);
  const int red_x = red->width() * 3 / 4;
  const int red_value = track_value_at(*red, Channel::Red, red_x);
  click(*red, QPoint(red_x, red->height() / 2));
  CHECK(canvas->primary_color().rgb() == QColor(red_value, 0, 0).rgb());
  CHECK(panel->channel_spin(Channel::Red)->value() == red_value);
  CHECK(canvas->secondary_color().rgb() == background.rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Foreground color changed"));
  // A drag follows the pointer.
  const int drag_x = red->width() / 4;
  send_mouse(*red, QEvent::MouseButtonPress, QPoint(red->width() / 2, 4), Qt::LeftButton, Qt::LeftButton,
             Qt::NoModifier);
  send_mouse(*red, QEvent::MouseMove, QPoint(drag_x, 4), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*red, QEvent::MouseButtonRelease, QPoint(drag_x, 4), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  const int dragged = track_value_at(*red, Channel::Red, drag_x);
  CHECK(canvas->primary_color().red() == dragged);
  // A number sets its channel.
  panel->channel_spin(Channel::Green)->setValue(200);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(dragged, 200, 0).rgb());
  panel->channel_spin(Channel::Blue)->setValue(40);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(dragged, 200, 40).rgb());
  CHECK(canvas->secondary_color().rgb() == background.rgb());
  // The cube shows the same foreground, to its 8-bit HSV's precision.
  const auto cube = QColor::fromHsv(panel->hue(), panel->saturation(), panel->value());
  CHECK(std::abs(cube.red() - dragged) <= 2 && std::abs(cube.green() - 200) <= 2 && std::abs(cube.blue() - 40) <= 2);

  // HSB: the hue track turns the hue, keeping saturation and brightness.
  panel->set_view(View::HsbSliders);
  QApplication::processEvents();
  panel->channel_spin(Channel::Saturation)->setValue(80);
  panel->channel_spin(Channel::Brightness)->setValue(60);
  QApplication::processEvents();
  auto* hue = panel->channel_track(Channel::Hue);
  const int hue_x = hue->width() / 3;
  const int hue_value = track_value_at(*hue, Channel::Hue, hue_x);
  click(*hue, QPoint(hue_x, hue->height() / 2));
  const auto saturation = panel->saturation();
  const auto value = panel->value();
  CHECK(canvas->primary_color().rgb() == QColor::fromHsv(hue_value, saturation, value).rgb());
  CHECK(panel->channel_spin(Channel::Hue)->value() == hue_value);
  CHECK(panel->channel_spin(Channel::Saturation)->value() == 80);
  CHECK(panel->channel_spin(Channel::Brightness)->value() == 60);
  // Saturation 0 gives a gray and keeps the hue; back up, the same hue returns.
  panel->channel_spin(Channel::Saturation)->setValue(0);
  QApplication::processEvents();
  const auto gray = canvas->primary_color();
  CHECK(gray.red() == gray.green() && gray.green() == gray.blue());
  CHECK(panel->channel_spin(Channel::Hue)->value() == hue_value);
  panel->channel_spin(Channel::Saturation)->setValue(80);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor::fromHsv(hue_value, saturation, value).rgb());
  // Brightness 0 gives black and keeps hue and saturation.
  panel->channel_spin(Channel::Brightness)->setValue(0);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
  CHECK(panel->channel_spin(Channel::Hue)->value() == hue_value);
  CHECK(panel->channel_spin(Channel::Saturation)->value() == 80);
  panel->channel_spin(Channel::Brightness)->setValue(60);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor::fromHsv(hue_value, saturation, value).rgb());
  // An RGB edit that lands on a gray keeps the hue too.
  panel->set_view(View::RgbSliders);
  QApplication::processEvents();
  panel->channel_spin(Channel::Red)->setValue(90);
  panel->channel_spin(Channel::Green)->setValue(90);
  QApplication::processEvents();
  const auto hue_before_gray = panel->hue();
  panel->channel_spin(Channel::Blue)->setValue(90);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(90, 90, 90).rgb());
  CHECK(panel->hue() == hue_before_gray);
  CHECK(canvas->secondary_color().rgb() == background.rgb());
}

void ui_color_panel_sliders_follow_color_changes_elsewhere() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  panel->set_view(View::RgbSliders);
  QApplication::processEvents();
  const auto shows = [&](QColor color) {
    return panel->channel_spin(Channel::Red)->value() == color.red() &&
           panel->channel_spin(Channel::Green)->value() == color.green() &&
           panel->channel_spin(Channel::Blue)->value() == color.blue();
  };
  int picks = 0;
  QObject::connect(panel, &ColorDockPanel::color_picked, panel, [&picks] { ++picks; });
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  CHECK(shows(QColor(Qt::black)));
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(Qt::white).rgb());
  CHECK(shows(QColor(Qt::white)));
  // A pick in the Foreground Color window moves the sliders.
  panel->foreground_chip()->click();
  QApplication::processEvents();
  auto* dialog = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr && dialog->isVisible());
  if (dialog != nullptr) {
    auto* plane = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane"));
    auto* hue_slider = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
    CHECK(plane != nullptr && hue_slider != nullptr);
    if (plane != nullptr && hue_slider != nullptr) {
      click(*hue_slider, QPoint(4, hue_slider->height() / 3));
      click(*plane, QPoint(plane->width() * 2 / 3, plane->height() / 3));
      CHECK(canvas->primary_color().rgb() != QColor(Qt::white).rgb());
      CHECK(shows(canvas->primary_color()));
      panel->set_view(View::HsbSliders);
      QApplication::processEvents();
      const auto picked = canvas->primary_color();
      CHECK(panel->channel_spin(Channel::Hue)->value() == picked.hsvHue());
      CHECK(panel->channel_spin(Channel::Saturation)->value() == percent_of(picked.hsvSaturation()));
      CHECK(panel->channel_spin(Channel::Brightness)->value() == percent_of(picked.value()));
    }
    dialog->close();
    QApplication::processEvents();
  }
  // Showing a color is never a pick of its own: no feedback loop.
  CHECK(picks == 0);
  // A pick in the cube shows in the sliders.
  panel->set_view(View::HueCube);
  QApplication::processEvents();
  click(*panel->field(), QPoint(panel->field()->width() / 2, panel->field()->height() / 2));
  CHECK(picks == 1);
  panel->set_view(View::RgbSliders);
  QApplication::processEvents();
  CHECK(shows(canvas->primary_color()));
}

void ui_color_panel_view_persists() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* panel = open_color_panel(window);
    if (panel == nullptr) {
      return;
    }
    panel->view_action(View::HsbSliders)->trigger();
    QApplication::processEvents();
    CHECK(patchy::ui::app_settings().value(kColorPanelViewKey).toString() == QStringLiteral("hsbSliders"));
  }
  {
    patchy::ui::MainWindow window;
    show_window(window);
    MainWindowTestAccess::show_panel(window, kColorPanel);
    QApplication::processEvents();
    auto* panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"));
    CHECK(panel != nullptr);
    if (panel == nullptr) {
      return;
    }
    CHECK(panel->view() == View::HsbSliders);
    CHECK(panel->view_action(View::HsbSliders)->isChecked());
    CHECK(checked_view_count(*panel) == 1);
    CHECK(!panel->field()->isVisible());
    CHECK(panel->channel_track(Channel::Hue)->isVisible());
    // Opened in a slider view, the panel is shorter than the cube's preferred height.
    auto* column = MainWindowTestAccess::panel_column(window);
    CHECK(column != nullptr && column->section_widget(kColorPanel)->height() < 170);
    panel->view_action(View::RgbSliders)->trigger();
    QApplication::processEvents();
    CHECK(patchy::ui::app_settings().value(kColorPanelViewKey).toString() == QStringLiteral("rgbSliders"));
  }
  // CMYK Sliders is remembered too.
  CHECK(ColorDockPanel::view_from_token(QStringLiteral("cmykSliders")) == View::CmykSliders);
  CHECK(ColorDockPanel::view_token(View::CmykSliders) == QStringLiteral("cmykSliders"));
  // An unknown value opens the Hue Cube.
  patchy::ui::app_settings().remove(QStringLiteral("colorPanel"));
  patchy::ui::app_settings().setValue(kColorPanelViewKey, QStringLiteral("brightnessCube"));
  {
    patchy::ui::MainWindow window;
    auto* panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"));
    CHECK(panel != nullptr && panel->view() == View::HueCube);
  }
}

// The color the wheel's square maps a point (in the wheel's coordinates) to.
QColor wheel_square_color_at(const patchy::ui::ColorWheelWidget& wheel, int hue, QPoint point) {
  const auto square = wheel.wheel_geometry().square;
  const QPoint local(std::clamp(point.x() - square.left(), 0, std::max(1, square.width() - 1)),
                     std::clamp(point.y() - square.top(), 0, std::max(1, square.height() - 1)));
  return field_color_at(hue, local, square.size());
}

// A point in the wheel's square at fractions of its width and height.
QPoint wheel_square_point(const patchy::ui::ColorWheelWidget& wheel, double x, double y) {
  const auto square = wheel.wheel_geometry().square;
  return square.topLeft() + QPoint(static_cast<int>(square.width() * x), static_cast<int>(square.height() * y));
}

// GitHub issue 865: the Wheel view. A press on the ring turns the hue, one in the square sets
// saturation and value, live on every move of a drag; Alt or the right button sets the
// background; the wheel follows the foreground set elsewhere and keeps its picks through a
// resize; the view is the fifth quick layout and is remembered. The hex field and H, S and B
// sliders sit in a column right of the wheel, which stays as tall as the view (GitHub issue
// 870); a narrow panel hides their letters, then clips the column; typing there moves the
// markers, a wheel drag updates the fields.
void ui_color_panel_wheel_view_picks_and_follows() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto* canvas = require_canvas(window);
    auto* panel = open_color_panel(window);
    auto* column = MainWindowTestAccess::panel_column(window);
    CHECK(column != nullptr);
    if (panel == nullptr || column == nullptr) {
      return;
    }
    auto* section = column->section_widget(kColorPanel);
    const int cube_height = section->height();
    auto* wheel = panel->wheel();
    CHECK(wheel != nullptr && !wheel->isVisible());
    auto* button = panel->settings_button();
    auto* views = button->menu() != nullptr ? button->menu()->findChild<QMenu*>(QStringLiteral("colorPanelQuickLayoutsMenu"))
                                            : nullptr;
    CHECK(views != nullptr && views->actions().size() == 5);
    if (views == nullptr || views->actions().size() != 5) {
      return;
    }
    views->actions()[4]->trigger();
    QApplication::processEvents();
    CHECK(panel->view() == View::Wheel);
    CHECK(panel->view_action(View::Wheel)->isChecked());
    CHECK(checked_view_count(*panel) == 1);
    CHECK(patchy::ui::app_settings().value(kColorPanelViewKey).toString() == QStringLiteral("wheel"));
    CHECK(!panel->field()->isVisible() && !panel->hue_strip()->isVisible());
    CHECK(wheel->isVisible() && wheel->width() >= 40 && wheel->height() >= 40);
    CHECK(wheel->objectName() == QStringLiteral("colorPanelWheel"));
    // It opens taller than the cube, for a larger wheel (GitHub issue 870).
    CHECK(panel->height() == panel->fitted_height());
    CHECK(section->height() > cube_height);
    const auto geometry = wheel->wheel_geometry();
    CHECK(geometry.outer > geometry.inner && geometry.inner > 0.0);
    CHECK(wheel->rect().contains(geometry.square));
    // The wheel is a square at the left, as tall as the view at the default panel size; the
    // cube's hex field and H, S and B sliders are in a column to its right, # on top, their
    // letters shown, inside the view. R, G and B are off it.
    auto* hex = panel->hex_edit();
    auto* red = panel->cube_rgb_spin(Channel::Red);
    auto* hue_spin = panel->wheel_channel_spin(Channel::Hue);
    auto* saturation_spin = panel->wheel_channel_spin(Channel::Saturation);
    auto* brightness_spin = panel->wheel_channel_spin(Channel::Brightness);
    auto* page = wheel->parentWidget();
    auto* hex_row = window.findChild<QWidget*>(QStringLiteral("colorPanelHexRow"));
    auto* hue_label = window.findChild<QLabel*>(QStringLiteral("colorPanelWheelHueLabel"));
    CHECK(hex_row != nullptr && hue_label != nullptr);
    if (hex_row == nullptr || hue_label == nullptr) {
      return;
    }
    CHECK(page->objectName() == QStringLiteral("colorPanelViews"));
    CHECK(page->isAncestorOf(hex) && hex_row->parentWidget() == page);
    // The wheel and the column form one block, centered across the view when it is wider
    // than the block (the #865 follow-up); with no room to spare both margins are 0.
    const auto block_centered = [&] {
      const int left = wheel->x();
      const int right = page->width() - (hex_row->x() + hex_row->width());
      return left >= 0 && right >= 0 && std::abs(left - right) <= 1;
    };
    CHECK(wheel->y() == 0);
    CHECK(block_centered());
    CHECK(wheel->height() == page->height() && wheel->width() == wheel->height());
    CHECK(wheel->height() >= 80);
    CHECK(hex->isVisible() && !red->isVisible() && hue_label->isVisible());
    CHECK(panel->wheel_channel_track(Channel::Hue)->isVisible());
    const auto box_in_page = [&](QWidget* box) { return QRect(box->mapTo(page, QPoint(0, 0)), box->size()); };
    int previous_top = -1;
    const std::array<QWidget*, 4> boxes = {hex, hue_spin, saturation_spin, brightness_spin};
    for (auto* box : boxes) {
      CHECK(box->isVisible());
      const auto rect = box_in_page(box);
      CHECK(rect.left() > wheel->geometry().right());
      CHECK(rect.right() < page->width() && rect.top() >= 0 && rect.bottom() < page->height());
      CHECK(rect.top() > previous_top);
      previous_top = rect.top();
    }
    CHECK(hex_row->x() - wheel->geometry().right() <= 12);
    CHECK(geometry.square.width() >= 40 && geometry.square.height() >= 40);
    const auto shows_foreground = [&] {
      const auto color = canvas->primary_color();
      return hex->text() == color.name(QColor::HexRgb).mid(1).toUpper() && red->value() == color.red() &&
             panel->cube_rgb_spin(Channel::Green)->value() == color.green() &&
             panel->cube_rgb_spin(Channel::Blue)->value() == color.blue() && hue_spin->value() == panel->hue() &&
             saturation_spin->value() == percent_of(panel->saturation()) &&
             brightness_spin->value() == percent_of(panel->value());
    };
    CHECK(shows_foreground());
    CHECK(!wheel->toolTip().isEmpty() && wheel->toolTip() == panel->field()->toolTip());
    if (auto* menu = button->menu(); menu != nullptr) {
      menu->adjustSize();
      save_widget_artifact("ui_color_panel_wheel_menu", *menu);
    }

    // A click on the ring turns the hue and keeps saturation and value.
    const QPoint square_start = wheel_square_point(*wheel, 0.8, 0.2);
    click(*wheel, square_start);
    const auto first = wheel_square_color_at(*wheel, panel->hue(), square_start);
    CHECK(canvas->primary_color().rgb() == first.rgb());
    const auto saturation = panel->saturation();
    const auto value = panel->value();
    const QPoint ring = wheel_ring_point(*wheel, 120.0);
    const int ring_hue = wheel_hue_at(*wheel, ring);
    const auto background_before = canvas->secondary_color();
    click(*wheel, ring);
    CHECK(panel->hue() == ring_hue);
    CHECK(canvas->primary_color().rgb() == QColor::fromHsv(ring_hue, saturation, value).rgb());
    CHECK(canvas->secondary_color().rgb() == background_before.rgb());
    CHECK(panel->foreground_chip()->color().rgb() == canvas->primary_color().rgb());
    CHECK(window.statusBar()->currentMessage() == QStringLiteral("Foreground color changed"));

    // A drag in the square is live: every move sets the foreground; the hue stays.
    const QPoint drag_from = wheel_square_point(*wheel, 0.3, 0.3);
    const QPoint drag_to = wheel_square_point(*wheel, 0.7, 0.6);
    send_mouse(*wheel, QEvent::MouseButtonPress, drag_from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::processEvents();
    CHECK(panel->picking());
    CHECK(canvas->primary_color().rgb() == wheel_square_color_at(*wheel, ring_hue, drag_from).rgb());
    const QPoint drag_mid = (drag_from + drag_to) / 2;
    send_mouse(*wheel, QEvent::MouseMove, drag_mid, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::processEvents();
    CHECK(canvas->primary_color().rgb() == wheel_square_color_at(*wheel, ring_hue, drag_mid).rgb());
    // The row follows the drag move by move.
    CHECK(shows_foreground());
    // A move past the square's edge stays in the square (the press owns the drag).
    send_mouse(*wheel, QEvent::MouseMove, wheel_ring_point(*wheel, 300.0), Qt::NoButton, Qt::LeftButton,
               Qt::NoModifier);
    QApplication::processEvents();
    CHECK(panel->hue() == ring_hue);
    send_mouse(*wheel, QEvent::MouseMove, drag_to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    send_mouse(*wheel, QEvent::MouseButtonRelease, drag_to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::processEvents();
    CHECK(!panel->picking());
    const auto dragged = wheel_square_color_at(*wheel, ring_hue, drag_to);
    CHECK(canvas->primary_color().rgb() == dragged.rgb());
    CHECK(panel->hue() == ring_hue);
    CHECK(shows_foreground());
    // A drag around the ring turns the hue on every move.
    const QPoint ring_from = wheel_ring_point(*wheel, 200.0);
    const QPoint ring_to = wheel_ring_point(*wheel, 250.0);
    send_mouse(*wheel, QEvent::MouseButtonPress, ring_from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    send_mouse(*wheel, QEvent::MouseMove, ring_to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::processEvents();
    CHECK(panel->hue() == wheel_hue_at(*wheel, ring_to));
    CHECK(canvas->primary_color().rgb() ==
          QColor::fromHsv(wheel_hue_at(*wheel, ring_to), panel->saturation(), panel->value()).rgb());
    send_mouse(*wheel, QEvent::MouseButtonRelease, ring_to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::processEvents();
    const auto foreground = canvas->primary_color();
    const int hue = panel->hue();

    // Alt on the ring: the background takes that hue at full strength; the foreground stays.
    const QPoint alt_ring = wheel_ring_point(*wheel, 30.0);
    click(*wheel, alt_ring, Qt::AltModifier);
    CHECK(canvas->secondary_color().rgb() == QColor::fromHsv(wheel_hue_at(*wheel, alt_ring), 255, 255).rgb());
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    CHECK(panel->hue() == hue);
    CHECK(window.statusBar()->currentMessage() == QStringLiteral("Background color changed"));
    // An Alt drag in the square sets the background for the whole drag, Alt released or not.
    const QPoint alt_from = wheel_square_point(*wheel, 0.2, 0.7);
    const QPoint alt_to = wheel_square_point(*wheel, 0.6, 0.4);
    send_mouse(*wheel, QEvent::MouseButtonPress, alt_from, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
    QApplication::processEvents();
    CHECK(canvas->secondary_color().rgb() == wheel_square_color_at(*wheel, hue, alt_from).rgb());
    CHECK(shows_background_cursor(*wheel));
    send_mouse(*wheel, QEvent::MouseMove, alt_to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::processEvents();
    CHECK(canvas->secondary_color().rgb() == wheel_square_color_at(*wheel, hue, alt_to).rgb());
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    send_mouse(*wheel, QEvent::MouseButtonRelease, alt_to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::processEvents();
    CHECK(!shows_background_cursor(*wheel));
    CHECK(panel->hue() == hue);
    CHECK(QColor::fromHsv(panel->hue(), panel->saturation(), panel->value()).rgb() == foreground.rgb());
    // The row keeps showing the foreground through a background pick, as under the cube.
    CHECK(shows_foreground());
    // The right button does the same.
    const QPoint right_point = wheel_square_point(*wheel, 0.9, 0.9);
    right_click(*wheel, right_point);
    CHECK(canvas->secondary_color().rgb() == wheel_square_color_at(*wheel, hue, right_point).rgb());
    CHECK(canvas->primary_color().rgb() == foreground.rgb());
    // Alt over the wheel shows the background cursor before any press.
    hover(*wheel, wheel_square_point(*wheel, 0.5, 0.5), Qt::AltModifier);
    CHECK(shows_background_cursor(*wheel));
    hover(*wheel, wheel_square_point(*wheel, 0.5, 0.5), Qt::NoModifier);
    CHECK(!shows_background_cursor(*wheel));

    // A press in a corner, outside the ring, picks nothing.
    const auto pair_before_corner = std::make_pair(canvas->primary_color().rgb(), canvas->secondary_color().rgb());
    click(*wheel, QPoint(1, 1));
    CHECK(std::make_pair(canvas->primary_color().rgb(), canvas->secondary_color().rgb()) == pair_before_corner);
    CHECK(!panel->picking());

    // Typing a hex value in the row sets the foreground and moves the wheel's markers.
    hex->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    const auto before_typing = wheel->grab().toImage();
    hex->selectAll();
    QTest::keyClicks(hex, QStringLiteral("33CC66"));
    const QColor typed(0x33, 0xCC, 0x66);
    CHECK(canvas->primary_color().rgb() == typed.rgb());
    CHECK(panel->hue() == typed.hsvHue() && panel->saturation() == typed.hsvSaturation() &&
          panel->value() == typed.value());
    CHECK(wheel->grab().toImage() != before_typing);
    QTest::keyClick(hex, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(shows_foreground());
    // So does an H value.
    const auto before_hue = wheel->grab().toImage();
    hue_spin->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    hue_spin->selectAll();
    QTest::keyClicks(hue_spin, QStringLiteral("62"));
    QTest::keyClick(hue_spin, Qt::Key_Return);
    QApplication::processEvents();
    const auto with_hue = QColor::fromHsv(62, typed.hsvSaturation(), typed.value()).toRgb();
    CHECK(canvas->primary_color().rgb() == with_hue.rgb());
    CHECK(panel->hue() == 62 && panel->saturation() == typed.hsvSaturation() && panel->value() == typed.value());
    CHECK(wheel->grab().toImage() != before_hue);
    CHECK(shows_foreground());
    hue_spin->clearFocus();
    QApplication::processEvents();
    save_widget_artifact("ui_color_panel_wheel_typed", *section);

    // A narrower panel: the column gives way before the wheel goes below a usable size (96 px,
    // or the view's height when shorter). First the letters hide and the boxes keep their
    // minimum width, then the column is clipped; the wheel never overlaps the column.
    const int page_height = page->height();
    const int usable = std::min(page_height, 96);
    int field_minimum = 0;
    for (auto* box : boxes) {
      field_minimum = std::max({field_minimum, box->minimumSizeHint().width(), box->minimumWidth()});
    }
    const QSize panel_size = panel->size();
    const int page_margin = panel_size.width() - page->width();
    const auto narrow_to = [&](int page_width) {
      panel->resize(page_width + page_margin, panel_size.height());
      QApplication::processEvents();
      CHECK(page->width() == page_width);
      CHECK(wheel->height() == usable && wheel->width() == usable);
      CHECK(hex_row->x() > wheel->geometry().right());
      CHECK(!wheel->geometry().intersects(hex_row->geometry()));
    };
    narrow_to(usable + 8 + field_minimum);
    CHECK(!hue_label->isVisible());
    CHECK(hex_row->width() == field_minimum);
    CHECK(box_in_page(hex).right() < page->width() && box_in_page(brightness_spin).right() < page->width());
    save_widget_artifact("ui_color_panel_wheel_narrow", *section);
    narrow_to(usable + 8 + field_minimum / 2);
    CHECK(!hue_label->isVisible());
    CHECK(hex_row->width() == field_minimum / 2);
    save_widget_artifact("ui_color_panel_wheel_narrowest", *section);
    // Back to its width: the letters and the full column return, the color unchanged.
    panel->resize(panel_size);
    QApplication::processEvents();
    CHECK(page->width() == panel_size.width() - page_margin);
    CHECK(hue_label->isVisible() && wheel->height() == page_height);
    CHECK(canvas->primary_color().rgb() == with_hue.rgb());
    // A wide panel (about 510 px): the block sits in the middle with equal margins, the
    // column at its widest, the wheel as tall as the view; a click still picks where it lands.
    panel->resize(510 + page_margin, panel_size.height());
    QApplication::processEvents();
    save_widget_artifact("ui_color_panel_wheel_wide", *panel);
    CHECK(page->width() == 510);
    CHECK(wheel->height() == page_height && wheel->y() == 0);
    CHECK(hex_row->width() == 300 && hue_label->isVisible() && red->isVisible());
    CHECK(wheel->x() > 0);
    CHECK(hex_row->x() - wheel->geometry().right() <= 12);
    CHECK(block_centered());
    const QPoint wide_ring = wheel_ring_point(*wheel, 160.0);
    CHECK(page->childAt(wheel->mapTo(page, wide_ring)) == wheel);
    click(*wheel, wide_ring);
    CHECK(panel->hue() == wheel_hue_at(*wheel, wide_ring));
    const QPoint wide_square = wheel_square_point(*wheel, 0.4, 0.5);
    click(*wheel, wide_square);
    CHECK(canvas->primary_color().rgb() == wheel_square_color_at(*wheel, panel->hue(), wide_square).rgb());
    panel->resize(panel_size);
    QApplication::processEvents();
    CHECK(block_centered());
    // Put the color the next steps expect back.
    hex->setFocus(Qt::OtherFocusReason);
    hex->selectAll();
    QTest::keyClicks(hex, with_hue.name(QColor::HexRgb).mid(1).toUpper());
    QTest::keyClick(hex, Qt::Key_Return);
    hex->clearFocus();
    QApplication::processEvents();
    CHECK(canvas->primary_color().rgb() == with_hue.rgb());

    // A change made elsewhere moves the markers: Swap gives the panel the old background.
    const auto shown_before = wheel->grab().toImage();
    const auto swapped = canvas->secondary_color();
    require_action(window, "colorSwapAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->primary_color().rgb() == swapped.rgb());
    CHECK(panel->hue() == swapped.hsvHue());
    CHECK(panel->saturation() == swapped.hsvSaturation() && panel->value() == swapped.value());
    CHECK(wheel->grab().toImage() != shown_before);
    save_widget_artifact("ui_color_panel_wheel", *section);

    // A resize keeps the color and maps the ring at the new size: no drift.
    const auto shown = std::make_tuple(panel->hue(), panel->saturation(), panel->value());
    const auto old_size = wheel->size();
    window.resize(window.width(), window.height() - 120);
    QApplication::processEvents();
    column->refit_panel_height(kColorPanel);
    QApplication::processEvents();
    CHECK(std::make_tuple(panel->hue(), panel->saturation(), panel->value()) == shown);
    CHECK(canvas->primary_color().rgb() == swapped.rgb());
    if (wheel->size() == old_size) {
      wheel->resize(old_size.width() - 20, old_size.height() - 20);
      QApplication::processEvents();
    }
    const QPoint resized_ring = wheel_ring_point(*wheel, 75.0);
    click(*wheel, resized_ring);
    CHECK(panel->hue() == wheel_hue_at(*wheel, resized_ring));
  }
  // Restarted, the panel opens on the Wheel.
  CHECK(patchy::ui::app_settings().value(kColorPanelViewKey).toString() == QStringLiteral("wheel"));
  CHECK(ColorDockPanel::view_from_token(QStringLiteral("wheel")) == View::Wheel);
  CHECK(ColorDockPanel::view_token(View::Wheel) == QStringLiteral("wheel"));
  {
    patchy::ui::MainWindow window;
    show_window(window);
    MainWindowTestAccess::show_panel(window, kColorPanel);
    QApplication::processEvents();
    auto* panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"));
    CHECK(panel != nullptr);
    if (panel == nullptr) {
      return;
    }
    CHECK(panel->view() == View::Wheel);
    CHECK(panel->view_action(View::Wheel)->isChecked());
    CHECK(checked_view_count(*panel) == 1);
    CHECK(panel->wheel()->isVisible() && !panel->field()->isVisible());
    CHECK(panel->hex_edit()->isVisible() && panel->wheel()->parentWidget()->isAncestorOf(panel->hex_edit()));
    CHECK(panel->hex_edit()->mapTo(panel, QPoint(0, 0)).x() >
          panel->wheel()->mapTo(panel, QPoint(panel->wheel()->width(), 0)).x());
    // Back to the cube from the menu: the row goes back under the cube, in one line.
    panel->view_action(View::HueCube)->trigger();
    QApplication::processEvents();
    CHECK(panel->view() == View::HueCube && panel->field()->isVisible() && !panel->wheel()->isVisible());
    CHECK(panel->hex_edit()->isVisible());
    CHECK(panel->hex_edit()->mapTo(panel, QPoint(0, 0)).y() >=
          panel->field()->mapTo(panel, QPoint(0, panel->field()->height())).y());
    const auto middle_y = [&](QWidget* box) { return box->mapTo(panel, QPoint(0, box->height() / 2)).y(); };
    CHECK(std::abs(middle_y(panel->cube_rgb_spin(Channel::Blue)) - middle_y(panel->hex_edit())) <= 2);
    CHECK(patchy::ui::app_settings().value(kColorPanelViewKey).toString() == QStringLiteral("hueCube"));
  }
}

// The Wheel view's widgets and what its layout must hold at any size (GitHub issue 870).
struct WheelViewParts {
  explicit WheelViewParts(ColorDockPanel& color_panel)
      : panel(color_panel),
        wheel(*color_panel.wheel()),
        page(*wheel.parentWidget()),
        hex(*color_panel.hex_edit()),
        hex_label(*color_panel.findChild<QLabel*>(QStringLiteral("colorPanelHexLabel"))),
        hex_row(*color_panel.findChild<QWidget*>(QStringLiteral("colorPanelHexRow"))) {}

  // Which form the column beside the wheel has.
  enum Form { kBoxes, kTracksUnderBoxes, kSliders, kSlidersWithRgb };
  [[nodiscard]] Form form() const {
    const auto* track = panel.wheel_channel_track(Channel::Hue);
    const bool under_box = track->y() > panel.wheel_channel_spin(Channel::Hue)->geometry().bottom();
    const bool rgb = panel.cube_rgb_spin(Channel::Red)->isVisible();
    CHECK(!rgb || (track->isVisible() && !under_box));
    if (!track->isVisible()) {
      return kBoxes;
    }
    return under_box ? kTracksUnderBoxes : (rgb ? kSlidersWithRgb : kSliders);
  }

  [[nodiscard]] QRect in_page(const QWidget& widget) const {
    return {widget.mapTo(&page, QPoint(0, 0)), widget.size()};
  }

  // Every row is there, inside the page and as tall as its text needs, a track that shows is
  // large enough to drag, and nothing touches anything else.
  void check_layout(const std::string& context) const {
    std::vector<QRect> rects{wheel.geometry()};
    const auto add = [&](const QWidget* widget) {
      if (widget != nullptr && widget->isVisible()) {
        rects.push_back(in_page(*widget));
      }
    };
    add(&hex_label);
    add(&hex);
    for (const auto channel : {Channel::Red, Channel::Green, Channel::Blue}) {
      add(panel.cube_rgb_spin(channel));
    }
    for (const char* name : {"colorPanelCubeRedLabel", "colorPanelCubeGreenLabel", "colorPanelCubeBlueLabel",
                             "colorPanelWheelHueLabel", "colorPanelWheelSaturationLabel",
                             "colorPanelWheelBrightnessLabel"}) {
      add(panel.findChild<QLabel*>(QString::fromLatin1(name)));
    }
    bool good = hex.isVisible() && wheel.width() == wheel.height();
    for (const auto channel : {Channel::Hue, Channel::Saturation, Channel::Brightness}) {
      const auto* spin = panel.wheel_channel_spin(channel);
      good = good && spin->isVisible() && spin->height() >= spin->fontMetrics().height();
      add(spin);
      const auto* track = panel.wheel_channel_track(channel);
      good = good && track->isVisible() == panel.wheel_channel_track(Channel::Hue)->isVisible();
      good = good && (!track->isVisible() || (track->width() >= 60 && track->height() >= 10));
      if (form() == kTracksUnderBoxes) {
        // Right under its own box, and as wide.
        good = good && track->x() == spin->x() && track->width() == spin->width() &&
               track->y() - spin->geometry().bottom() <= 3;
      }
      add(track);
    }
    for (std::size_t i = 0; i < rects.size(); ++i) {
      good = good && page.rect().contains(rects[i]) && !rects[i].isEmpty();
      for (std::size_t j = i + 1; j < rects.size(); ++j) {
        good = good && !rects[i].intersects(rects[j]);
      }
    }
    if (!good) {
      std::printf("[INFO] %s: page %dx%d, form %d\n", context.c_str(), page.width(), page.height(), form());
      for (const auto& rect : rects) {
        std::printf("[INFO]   %d,%d %dx%d\n", rect.x(), rect.y(), rect.width(), rect.height());
      }
    }
    CHECK(good);
  }

  ColorDockPanel& panel;
  QWidget& wheel;
  QWidget& page;
  QLineEdit& hex;
  QLabel& hex_label;
  QWidget& hex_row;
};

// GitHub issue 870: the room beside the wheel picks the column's form. H, S and B sliders at
// the default width, from a 60 px track on; R, G and B on the hex line once they fit there; the
// tracks under the boxes where a larger wheel or a narrower panel leaves less room; boxes only
// on a panel both narrow and short. The wheel keeps its size through every form but on a panel
// too narrow for it, each form starts at one size whichever way the panel is dragged, sliders
// stay as it gets wider or taller, and nothing overlaps or is clipped at any height from the
// smallest to the largest. Captures: ui_color_panel_wheel_<form>.png.
void ui_color_panel_wheel_view_adapts_to_its_width() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 900);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (panel == nullptr || column == nullptr) {
    return;
  }
  const QColor color(0xC8, 0xCC, 0x66);
  panel->hex_edit()->setText(QStringLiteral("C8CC66"));
  CHECK(QMetaObject::invokeMethod(panel->hex_edit(), "editingFinished", Qt::DirectConnection));
  panel->view_action(View::Wheel)->trigger();
  QApplication::processEvents();
  const WheelViewParts parts(*panel);
  auto* section = column->section_widget(kColorPanel);
  const int default_width = column->width();
  const int wheel_size = parts.wheel.width();
  CHECK(parts.wheel.height() == parts.page.height());

  // The column at its default width: letters, tracks and boxes in line.
  std::printf("[INFO] Default column %d px: section %d px tall, wheel %d px, form %d, track %d px\n", default_width,
              section->height(), wheel_size, parts.form(), panel->wheel_channel_track(Channel::Hue)->width());
  CHECK(parts.form() == WheelViewParts::kSliders);
  CHECK(parts.hex_label.isVisible());
  parts.check_layout("default width");
  save_widget_artifact("ui_color_panel_wheel_default", *section);

  // From the narrowest column to a wide one and back, one pixel at a time: each form starts at
  // one width, the same one both ways, and the wheel keeps its size but where it has to give
  // the boxes room.
  const QSize panel_size = panel->size();
  const int narrowest = panel_size.width() - default_width + 280;
  constexpr int kWidest = 560;
  std::vector<int> forms;
  bool wheel_kept = true;
  for (int width = narrowest; width <= kWidest; ++width) {
    panel->resize(width, panel_size.height());
    QApplication::processEvents();
    forms.push_back(parts.form());
    const int side = parts.wheel.width();
    wheel_kept = wheel_kept && parts.wheel.height() == side &&
                 (side == wheel_size || (side < wheel_size && parts.form() == WheelViewParts::kTracksUnderBoxes &&
                                         width < panel_size.width()));
    if (width == narrowest) {
      std::printf("[INFO] Narrowest panel %d px: wheel %d px, form %d, track %d px\n", width, side, parts.form(),
                  panel->wheel_channel_track(Channel::Hue)->width());
    }
  }
  CHECK(wheel_kept);
  CHECK(std::is_sorted(forms.begin(), forms.end()));
  CHECK(forms.front() == WheelViewParts::kTracksUnderBoxes && forms.back() == WheelViewParts::kSlidersWithRgb);
  bool same_both_ways = true;
  for (int width = kWidest; width >= narrowest; --width) {
    panel->resize(width, panel_size.height());
    QApplication::processEvents();
    same_both_ways = same_both_ways && parts.form() == forms[static_cast<std::size_t>(width - narrowest)];
  }
  CHECK(same_both_ways);
  const auto first_width = [&](int form) {
    return narrowest + static_cast<int>(std::lower_bound(forms.begin(), forms.end(), form) - forms.begin());
  };
  const int slider_width = first_width(WheelViewParts::kSliders);
  const int rgb_width = first_width(WheelViewParts::kSlidersWithRgb);
  std::printf("[INFO] Slider rows from %d px, R, G, B from %d px\n", slider_width, rgb_width);
  CHECK(slider_width < panel_size.width() && rgb_width > panel_size.width());
  // The slider rows start as soon as a track gets its 60 px, not later.
  panel->resize(slider_width, panel_size.height());
  QApplication::processEvents();
  CHECK(panel->wheel_channel_track(Channel::Hue)->width() == 60);

  // The real column at each form, with the block centered and the fields in line.
  const auto show_at = [&](int width, WheelViewParts::Form form, const char* artifact) {
    MainWindowTestAccess::set_right_dock_stack_width(window, width);
    QApplication::processEvents();
    CHECK(column->width() == width);
    CHECK(parts.form() == form);
    CHECK(parts.wheel.width() == wheel_size);
    parts.check_layout(artifact);
    const int left = parts.wheel.x();
    const int right = parts.page.width() - (parts.hex_row.x() + parts.hex_row.width());
    CHECK(left >= 0 && std::abs(left - right) <= 1);
    for (const auto channel : {Channel::Hue, Channel::Saturation, Channel::Brightness}) {
      CHECK(parts.in_page(*panel->wheel_channel_track(channel)).left() == parts.in_page(parts.hex).left());
      CHECK(parts.in_page(*panel->wheel_channel_spin(channel)).right() ==
            parts.hex_row.x() + parts.hex_row.width() - 1);
    }
    save_widget_artifact(artifact, *section);
  };
  show_at(slider_width + 4, WheelViewParts::kSliders, "ui_color_panel_wheel_sliders");
  CHECK(parts.in_page(parts.hex).right() == parts.hex_row.x() + parts.hex_row.width() - 1);
  show_at(rgb_width + 6, WheelViewParts::kSlidersWithRgb, "ui_color_panel_wheel_sliders_rgb");
  const int narrow_track = panel->wheel_channel_track(Channel::Hue)->width();
  const int narrow_hex = parts.hex.width();
  show_at(620, WheelViewParts::kSlidersWithRgb, "ui_color_panel_wheel_sliders_widest");
  // The extra width went to the tracks and the hex field, up to a limit.
  CHECK(panel->wheel_channel_track(Channel::Hue)->width() > narrow_track);
  CHECK(parts.hex.width() > narrow_hex);
  CHECK(parts.hex_row.width() == 300 && parts.wheel.x() > 0);
  CHECK(canvas->primary_color().rgb() == color.rgb());

  // The cube and back at this width: the hex line is the cube's again, then the wheel's.
  panel->view_action(View::HueCube)->trigger();
  QApplication::processEvents();
  CHECK(panel->field()->isVisible() && !parts.wheel.isVisible());
  CHECK(parts.hex_label.isVisible() && panel->cube_rgb_spin(Channel::Blue)->isVisible());
  CHECK(parts.hex_row.width() == panel->field()->parentWidget()->width());
  panel->view_action(View::Wheel)->trigger();
  QApplication::processEvents();
  CHECK(parts.form() == WheelViewParts::kSlidersWithRgb);
  parts.check_layout("back on the wheel");
  // From the narrow wheel, whose hex line has no R, G, B, the cube shows them.
  MainWindowTestAccess::set_right_dock_stack_width(window, default_width);
  QApplication::processEvents();
  CHECK(parts.form() == WheelViewParts::kSliders && !panel->cube_rgb_spin(Channel::Red)->isVisible());
  panel->view_action(View::HueCube)->trigger();
  QApplication::processEvents();
  CHECK(panel->cube_rgb_spin(Channel::Red)->isVisible() && panel->cube_rgb_spin(Channel::Blue)->isVisible());
  panel->view_action(View::Wheel)->trigger();
  QApplication::processEvents();

  // Other heights: the wheel is as tall as the view, and the room it leaves decides, so a
  // taller panel needs more width for the slider rows and a shorter one less.
  const int margins = panel_size.height() - parts.page.height();
  const int lowest_page = panel->findChild<QWidget*>(QStringLiteral("colorPanelParts"))->minimumSizeHint().height();
  int previous_slider_width = 0;
  for (const int page_height : {lowest_page, 96, 130, wheel_size, 206}) {
    int sliders_from = 0;
    bool had_tracks = false;
    for (int width = narrowest; width <= 640; width += 5) {
      panel->resize(width, page_height + margins);
      QApplication::processEvents();
      const auto context = "page height " + std::to_string(page_height) + ", panel " + std::to_string(width);
      parts.check_layout(context);
      const auto form = parts.form();
      // Only a panel too narrow for the boxes makes the wheel smaller.
      CHECK(parts.wheel.height() == page_height || form <= WheelViewParts::kTracksUnderBoxes);
      if (sliders_from == 0 && form >= WheelViewParts::kSliders) {
        sliders_from = width;
      }
      CHECK(!had_tracks || form != WheelViewParts::kBoxes);
      had_tracks = had_tracks || form != WheelViewParts::kBoxes;
    }
    std::printf("[INFO] Page %d px tall: slider rows from about %d px\n", page_height, sliders_from);
    CHECK(sliders_from >= previous_slider_width);
    previous_slider_width = sliders_from;
  }
  // The divider under the panel dragged down and up at one width: tracks that show stay as the
  // wheel grows, at the default width at every height, and each height has one form.
  for (int width = narrowest; width <= panel_size.width() + 40; width += 7) {
    std::vector<int> down;
    for (int page_height = lowest_page; page_height <= 206; page_height += 2) {
      panel->resize(width, page_height + margins);
      QApplication::processEvents();
      parts.check_layout("panel " + std::to_string(width) + ", page height " + std::to_string(page_height));
      down.push_back(parts.form());
      CHECK(down.size() < 2 || down[down.size() - 2] == WheelViewParts::kBoxes ||
            down.back() != WheelViewParts::kBoxes);
    }
    CHECK(down.back() != WheelViewParts::kBoxes);
    CHECK(width < panel_size.width() || down.front() != WheelViewParts::kBoxes);
    if (width == narrowest) {
      const auto tracks_from = std::find_if(down.begin(), down.end(), [](int form) { return form != 0; });
      std::printf("[INFO] Panel %d px wide: tracks from a page about %d px tall\n", width,
                  lowest_page + 2 * static_cast<int>(tracks_from - down.begin()));
    }
    for (int index = static_cast<int>(down.size()) - 1; index >= 0; --index) {
      panel->resize(width, lowest_page + 2 * index + margins);
      QApplication::processEvents();
      CHECK(parts.form() == down[static_cast<std::size_t>(index)]);
    }
  }
  panel->resize(panel_size);
  QApplication::processEvents();

  // The real column at its narrowest: tracks under the boxes at the opening height, boxes only
  // once it is dragged short.
  MainWindowTestAccess::set_right_dock_stack_width(window, 280);
  QApplication::processEvents();
  CHECK(column->width() == 280);
  CHECK(parts.form() == WheelViewParts::kTracksUnderBoxes);
  parts.check_layout("narrowest column");
  save_widget_artifact("ui_color_panel_wheel_narrow_column", *section);
  drag_section_to(*column, *section, 170);
  CHECK(parts.form() == WheelViewParts::kBoxes);
  parts.check_layout("narrowest column, short");
  save_widget_artifact("ui_color_panel_wheel_boxes", *section);
}

// GitHub issue 870: the Wheel view opens at its own height, for a wheel of 156 px, and gives it
// back to the other panels on a view change. A height set by dragging stays, and is there again
// when the wheel is, down to the smallest, where the four rows still fit. The 32-bit row goes under
// the view.
void ui_color_panel_wheel_view_height() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 1000);
  auto* panel = open_color_panel(window);
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (panel == nullptr || column == nullptr) {
    return;
  }
  auto* section = column->section_widget(kColorPanel);
  const int default_width = column->width();
  const int cube_height = section->height();
  CHECK(cube_height == 170);
  const auto show_view = [&](View view) {
    panel->view_action(view)->trigger();
    QApplication::processEvents();
  };
  show_view(View::Wheel);
  const WheelViewParts parts(*panel);
  std::printf("[INFO] Cube %d px, Wheel %d px\n", cube_height, section->height());
  const int wheel_height = section->height();
  CHECK(parts.wheel.height() == 156 && parts.wheel.width() == 156);
  CHECK(wheel_height > cube_height && wheel_height <= 280);
  CHECK(panel->height() == panel->fitted_height());
  show_view(View::HueCube);
  CHECK(section->height() == cube_height);
  show_view(View::HsbSliders);
  CHECK(section->height() < cube_height);
  show_view(View::Wheel);
  CHECK(section->height() == wheel_height);

  const auto drag_to = [&](int height) { drag_section_to(*column, *section, height); };
  // Back to the height it had before, and to the smallest it takes.
  drag_to(170);
  CHECK(section->height() == std::max(170, section->minimumSizeHint().height()));
  parts.check_layout("dragged to 170");
  save_widget_artifact("ui_color_panel_wheel_short", *section);
  const int dragged = section->height();
  // A resize of the column keeps a dragged height.
  MainWindowTestAccess::set_right_dock_stack_width(window, 420);
  QApplication::processEvents();
  CHECK(section->height() == dragged);
  parts.check_layout("dragged to 170, wider");
  drag_to(60);
  std::printf("[INFO] Smallest section %d px, wheel %d px\n", section->height(), parts.wheel.height());
  parts.check_layout("smallest");
  CHECK(section->height() <= dragged);
  drag_to(400);
  CHECK(section->height() == 280);
  parts.check_layout("tallest, wider");
  // The largest wheel at the default width keeps its sliders, under the boxes.
  MainWindowTestAccess::set_right_dock_stack_width(window, default_width);
  QApplication::processEvents();
  CHECK(section->height() == 280 && parts.wheel.height() == parts.page.height());
  std::printf("[INFO] Tallest section: wheel %d px, form %d, track %d px\n", parts.wheel.height(), parts.form(),
              panel->wheel_channel_track(Channel::Hue)->width());
  CHECK(parts.wheel.height() > 200);
  CHECK(parts.form() == WheelViewParts::kTracksUnderBoxes);
  parts.check_layout("tallest");
  panel->hex_edit()->setText(QStringLiteral("C8CC66"));
  CHECK(QMetaObject::invokeMethod(panel->hex_edit(), "editingFinished", Qt::DirectConnection));
  save_widget_artifact("ui_color_panel_wheel_tallest", *section);
  // The cube, never dragged, opens at its own height, and the wheel comes back as it was left.
  show_view(View::HueCube);
  CHECK(section->height() == cube_height);
  show_view(View::Wheel);
  CHECK(section->height() == 280);
  drag_to(wheel_height);
  CHECK(section->height() == wheel_height);

  // With the title rows hidden the section gives up the row, and the wheel keeps its size.
  auto* titles = require_action(window, "windowShowPanelTitlesAction");
  titles->trigger();
  QApplication::processEvents();
  CHECK(section->height() < wheel_height && parts.wheel.height() == 156);
  titles->trigger();
  QApplication::processEvents();
  CHECK(section->height() == wheel_height && parts.wheel.height() == 156);

  // A 32-bit document's controls under the view: the section grows for them up to its cap, and
  // the wheel gives only what is missing.
  CHECK(run_script(window, QStringLiteral("app.newDocument(64, 48).convertBitDepth(32);")));
  QApplication::processEvents();
  auto* hdr = panel->hdr_controls();
  CHECK(hdr->isVisible());
  CHECK(section->height() > wheel_height && section->height() <= 280);
  std::printf("[INFO] 32-bit: section %d px, wheel %d px, controls %d px\n", section->height(), parts.wheel.height(),
              hdr->height());
  CHECK(parts.wheel.height() == 156 || section->height() == 280);
  CHECK(parts.wheel.height() >= 130);
  parts.check_layout("32-bit");
  CHECK(hdr->mapTo(panel, QPoint(0, 0)).y() >= parts.page.mapTo(panel, QPoint(0, parts.page.height())).y());
  CHECK(hdr->mapTo(panel, QPoint(0, hdr->height())).y() <= panel->height());
  save_widget_artifact("ui_color_panel_wheel_32bit", *section);
}

// GitHub issue 870: H, S and V beside the wheel set the foreground as the HSV Sliders view's do
// (degrees and percent, a gray keeps its hue, black keeps hue and saturation, a track drag
// leaves the settings write to its release) at every size with tracks, the default one first,
// and so do R, G and B on the hex line of a wide panel. All of them follow the foreground, and
// showing one is never a pick.
void ui_color_panel_wheel_view_rows_set_foreground() {
  const QString foreground_key = QStringLiteral("tools/foregroundColor");
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  SettingsValueRestorer foreground_setting(foreground_key);
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 900);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  panel->view_action(View::Wheel)->trigger();
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  const WheelViewParts parts(*panel);
  const auto background = canvas->secondary_color();
  int picks = 0;
  QObject::connect(panel, &ColorDockPanel::color_picked, panel, [&picks] { ++picks; });
  auto* hue = panel->wheel_channel_spin(Channel::Hue);
  auto* saturation = panel->wheel_channel_spin(Channel::Saturation);
  auto* brightness = panel->wheel_channel_spin(Channel::Brightness);
  CHECK(hue->maximum() == 359 && saturation->maximum() == 100 && brightness->maximum() == 100);
  CHECK(hue->suffix() == panel->channel_spin(Channel::Hue)->suffix());
  CHECK(saturation->suffix() == panel->channel_spin(Channel::Saturation)->suffix());
  CHECK(!panel->wheel_channel_spin(Channel::Red)->isVisible() && !panel->wheel_channel_track(Channel::Cyan)->isVisible());
  const auto shows_foreground = [&] {
    const auto color = canvas->primary_color();
    bool same = parts.hex.text() == color.name(QColor::HexRgb).mid(1).toUpper();
    for (const auto channel : {Channel::Red, Channel::Green, Channel::Blue}) {
      same = same && panel->cube_rgb_spin(channel)->value() == panel->channel_value(channel);
    }
    for (const auto channel : {Channel::Hue, Channel::Saturation, Channel::Brightness}) {
      // The HSV Sliders view's own widgets show the same numbers.
      same = same && panel->wheel_channel_spin(channel)->value() == panel->channel_value(channel) &&
             panel->channel_spin(channel)->value() == panel->channel_value(channel);
    }
    return same && QColor(panel->channel_value(Channel::Red), panel->channel_value(Channel::Green),
                          panel->channel_value(Channel::Blue)).rgb() == color.rgb();
  };

  // The boxes at the default width; a typed number applies as it is typed.
  CHECK(parts.form() == WheelViewParts::kSliders);
  hue->setValue(200);
  CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
  CHECK(hue->value() == 200);
  brightness->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  brightness->selectAll();
  QTest::keyClicks(brightness, QStringLiteral("80"));
  CHECK(panel->value() == 204);
  saturation->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  saturation->selectAll();
  QTest::keyClicks(saturation, QStringLiteral("60"));
  QTest::keyClick(saturation, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor::fromHsv(200, 153, 204).rgb());
  CHECK(shows_foreground());
  QTest::keyClick(saturation, Qt::Key_Up);
  CHECK(saturation->value() == 61);
  saturation->setValue(60);
  // Tab goes from the hex field down the rows, past the R, G, B boxes that are not there.
  parts.hex.setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  QTest::keyClick(&parts.hex, Qt::Key_Tab);
  CHECK(hue->hasFocus());
  hue->clearFocus();
  QApplication::processEvents();

  // A gray keeps its hue; black keeps hue and saturation.
  const auto strong = canvas->primary_color();
  saturation->setValue(0);
  const auto gray = canvas->primary_color();
  CHECK(gray.red() == gray.green() && gray.green() == gray.blue());
  CHECK(hue->value() == 200 && shows_foreground());
  saturation->setValue(60);
  CHECK(canvas->primary_color().rgb() == strong.rgb());
  brightness->setValue(0);
  CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
  CHECK(hue->value() == 200 && saturation->value() == 60);
  brightness->setValue(80);
  CHECK(canvas->primary_color().rgb() == strong.rgb());

  // Each track pressed and dragged, from and to these eighths of its width.
  int finished = 0;
  QObject::connect(panel, &ColorDockPanel::pick_finished, panel, [&finished] { ++finished; });
  const auto drag_tracks = [&](int from_eighth, int to_eighth) {
    for (const auto channel : {Channel::Hue, Channel::Saturation, Channel::Brightness}) {
      auto* track = panel->wheel_channel_track(channel);
      const auto stored = patchy::ui::app_settings().value(foreground_key).toString();
      CHECK(stored == canvas->primary_color().name(QColor::HexRgb));
      const auto before = track->grab().toImage();
      const int from = track->width() * from_eighth / 8;
      const int to = track->width() * to_eighth / 8;
      send_mouse(*track, QEvent::MouseButtonPress, QPoint(from, 6), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      CHECK(panel->picking());
      CHECK(panel->channel_value(channel) == track_value_at(*track, channel, from));
      send_mouse(*track, QEvent::MouseMove, QPoint(to, 6), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
      QApplication::processEvents();
      CHECK(panel->channel_value(channel) == track_value_at(*track, channel, to));
      CHECK(canvas->primary_color().rgb() ==
            QColor::fromHsv(panel->hue(), panel->saturation(), panel->value()).rgb());
      // Nothing is written before the release.
      CHECK(patchy::ui::app_settings().value(foreground_key).toString() == stored);
      const int finished_before = finished;
      send_mouse(*track, QEvent::MouseButtonRelease, QPoint(to, 6), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
      QApplication::processEvents();
      CHECK(!panel->picking() && finished == finished_before + 1);
      CHECK(patchy::ui::app_settings().value(foreground_key).toString() ==
            canvas->primary_color().name(QColor::HexRgb));
      CHECK(track->grab().toImage() != before);
      CHECK(shows_foreground());
    }
  };
  // The default width at the opening height, then with the largest wheel, whose tracks are
  // under the boxes; then a panel wide enough for R, G, B.
  drag_tracks(2, 5);
  auto* column = MainWindowTestAccess::panel_column(window);
  CHECK(column != nullptr);
  if (column == nullptr) {
    return;
  }
  drag_section_to(*column, *column->section_widget(kColorPanel), 280);
  CHECK(parts.form() == WheelViewParts::kTracksUnderBoxes);
  drag_tracks(6, 3);
  MainWindowTestAccess::set_right_dock_stack_width(window, 560);
  QApplication::processEvents();
  CHECK(parts.form() == WheelViewParts::kSlidersWithRgb);
  CHECK(shows_foreground());
  drag_tracks(2, 5);
  // Alt does nothing on a track: the background stays.
  auto* hue_track = panel->wheel_channel_track(Channel::Hue);
  click(*hue_track, QPoint(hue_track->width() / 3, 6), Qt::AltModifier);
  CHECK(panel->hue() == track_value_at(*hue_track, Channel::Hue, hue_track->width() / 3));
  CHECK(canvas->secondary_color().rgb() == background.rgb());

  // R, G and B on the hex line: a typed number applies on Return, as under the cube.
  auto* green = panel->cube_rgb_spin(Channel::Green);
  panel->cube_rgb_spin(Channel::Red)->setValue(200);
  panel->cube_rgb_spin(Channel::Blue)->setValue(40);
  green->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  green->selectAll();
  const auto before_green = canvas->primary_color();
  QTest::keyClicks(green, QStringLiteral("100"));
  CHECK(canvas->primary_color().rgb() == before_green.rgb());
  QTest::keyClick(green, Qt::Key_Return);
  QApplication::processEvents();
  const QColor from_rgb(200, 100, 40);
  CHECK(canvas->primary_color().rgb() == from_rgb.rgb());
  CHECK(panel->hue() == from_rgb.hsvHue() && shows_foreground());
  CHECK(canvas->secondary_color().rgb() == background.rgb());
  green->clearFocus();

  // A change made elsewhere shows in every field and is no pick.
  const int picks_before = picks;
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == background.rgb());
  CHECK(shows_foreground());
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == from_rgb.rgb());
  CHECK(shows_foreground());
  CHECK(picks == picks_before);
  // A pick on the wheel moves the sliders, and one in the HSV Sliders view the wheel's rows.
  click(parts.wheel, wheel_ring_point(parts.wheel, 120.0));
  CHECK(hue->value() == panel->hue() && shows_foreground());
  panel->set_view(View::HsbSliders);
  QApplication::processEvents();
  panel->channel_spin(Channel::Hue)->setValue(300);
  panel->channel_spin(Channel::Saturation)->setValue(40);
  panel->set_view(View::Wheel);
  QApplication::processEvents();
  CHECK(hue->value() == 300 && saturation->value() == 40 && shows_foreground());
}

// The inks the Color Picker window shows for `color`, in the working CMYK space.
std::array<int, 4> picker_inks(QColor color) {
  const auto ink = patchy::working_cmyk_space()->cmyk_from_rgb(
      {static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
       static_cast<std::uint8_t>(color.blue())});
  return {static_cast<int>(std::lround(ink.cyan)), static_cast<int>(std::lround(ink.magenta)),
          static_cast<int>(std::lround(ink.yellow)), static_cast<int>(std::lround(ink.black))};
}

QColor color_of_inks(const std::array<int, 4>& inks) {
  const auto rgb = patchy::working_cmyk_space()->rgb_from_cmyk(
      {static_cast<double>(inks[0]), static_cast<double>(inks[1]), static_cast<double>(inks[2]),
       static_cast<double>(inks[3])});
  return QColor(rgb.red, rgb.green, rgb.blue);
}

std::array<int, 4> shown_inks(const ColorDockPanel& panel) {
  return {panel.channel_spin(Channel::Cyan)->value(), panel.channel_spin(Channel::Magenta)->value(),
          panel.channel_spin(Channel::Yellow)->value(), panel.channel_spin(Channel::Black)->value()};
}

// The #404 follow-up: the CMYK sliders show the Color Picker window's numbers, set the
// foreground through the working space, keep inks as set, and follow changes elsewhere.
void ui_color_panel_cmyk_sliders_set_foreground() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  panel->set_view(View::CmykSliders);
  QApplication::processEvents();
  const auto background = canvas->secondary_color();
  int picks = 0;
  QObject::connect(panel, &ColorDockPanel::color_picked, panel, [&picks] { ++picks; });
  CHECK(shown_inks(*panel) == picker_inks(QColor(Qt::black)));

  // Numbers set the inks, and the foreground is the color they print as.
  const std::array<int, 4> typed{30, 30, 30, 30};
  panel->channel_spin(Channel::Cyan)->setValue(typed[0]);
  panel->channel_spin(Channel::Magenta)->setValue(typed[1]);
  panel->channel_spin(Channel::Yellow)->setValue(typed[2]);
  panel->channel_spin(Channel::Black)->setValue(typed[3]);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == color_of_inks(typed).rgb());
  // The inks stay as typed, whatever RGB would convert back to.
  CHECK(shown_inks(*panel) == typed);
  CHECK(canvas->secondary_color().rgb() == background.rgb());
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Foreground color changed"));

  // A click on the magenta track sets magenta only.
  auto* magenta = panel->channel_track(Channel::Magenta);
  const int magenta_x = magenta->width() * 4 / 5;
  const int magenta_value = track_value_at(*magenta, Channel::Magenta, magenta_x);
  click(*magenta, QPoint(magenta_x, magenta->height() / 2));
  const std::array<int, 4> clicked{typed[0], magenta_value, typed[2], typed[3]};
  CHECK(shown_inks(*panel) == clicked);
  CHECK(canvas->primary_color().rgb() == color_of_inks(clicked).rgb());
  // The track shows the color each magenta level gives, the others held.
  CHECK(panel->channel_color(Channel::Magenta, 0).rgb() == color_of_inks({typed[0], 0, typed[2], typed[3]}).rgb());
  // A drag on the black track follows the pointer.
  auto* black = panel->channel_track(Channel::Black);
  const int drag_x = black->width() / 5;
  send_mouse(*black, QEvent::MouseButtonPress, QPoint(black->width() / 2, 4), Qt::LeftButton, Qt::LeftButton,
             Qt::NoModifier);
  send_mouse(*black, QEvent::MouseMove, QPoint(drag_x, 4), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  send_mouse(*black, QEvent::MouseButtonRelease, QPoint(drag_x, 4), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  const std::array<int, 4> dragged{typed[0], magenta_value, typed[2], track_value_at(*black, Channel::Black, drag_x)};
  CHECK(shown_inks(*panel) == dragged);
  CHECK(canvas->primary_color().rgb() == color_of_inks(dragged).rgb());
  const int own_picks = picks;
  CHECK(own_picks > 0);

  // A color from elsewhere shows as the picker window's numbers, and is no pick.
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(shown_inks(*panel) == picker_inks(canvas->primary_color()));
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(shown_inks(*panel) == picker_inks(canvas->primary_color()));
  panel->set_view(View::HueCube);
  QApplication::processEvents();
  click(*panel->field(), QPoint(panel->field()->width() * 2 / 3, panel->field()->height() / 3));
  panel->set_view(View::CmykSliders);
  QApplication::processEvents();
  CHECK(shown_inks(*panel) == picker_inks(canvas->primary_color()));
  CHECK(picks == own_picks + 1);
  // The Foreground Color window shows the same numbers.
  panel->foreground_chip()->click();
  QApplication::processEvents();
  auto* dialog = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr);
  if (dialog != nullptr) {
    const std::array<const char*, 4> names{"patchyColorCyanSpin", "patchyColorMagentaSpin", "patchyColorYellowSpin",
                                           "patchyColorBlackSpin"};
    for (std::size_t index = 0; index < names.size(); ++index) {
      auto* spin = dialog->findChild<QSpinBox*>(QLatin1String(names[index]));
      CHECK(spin != nullptr && spin->value() == shown_inks(*panel)[index]);
    }
    dialog->close();
    QApplication::processEvents();
  }
}

// GitHub issue 464: a drag in the field sets the foreground on every move, but no move
// renders the field's gradient again (its hue does not change), writes the settings file
// or restyles the gradient preview; the release writes the pair once.
void ui_color_panel_field_drag_keeps_per_move_work_small() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  const QString foreground_key = QStringLiteral("tools/foregroundColor");
  SettingsValueRestorer foreground_setting(foreground_key);
  // The release check needs the default foreground-to-background gradient; an earlier test
  // can leave custom stops chosen.
  SettingsValueRestorer custom_stops_setting(QStringLiteral("tools/gradientUseCustomStops"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/gradientUseCustomStops"), false);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  auto* field = panel->field();
  auto* gradient_preview = window.findChild<QWidget*>(QStringLiteral("gradientPreviewButton"));
  CHECK(gradient_preview != nullptr);
  click(*panel->hue_strip(), QPoint(4, panel->hue_strip()->height() / 3));
  click(*field, QPoint(field->width() / 2, field->height() / 2));
  (void)field->grab();
  const auto renders = field->plane_render_count();
  const auto stored_before = patchy::ui::app_settings().value(foreground_key).toString();
  CHECK(stored_before == canvas->primary_color().name(QColor::HexRgb));
  const auto preview_style_before = gradient_preview != nullptr ? gradient_preview->styleSheet() : QString();

  const QPoint start(field->width() / 5, field->height() / 5);
  send_mouse(*field, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(panel->picking());
  constexpr int kMoves = 40;
  bool every_move_applied = true;
  QPoint last = start;
  for (int step = 1; step <= kMoves; ++step) {
    last = QPoint(field->width() / 5 + (field->width() * 3 / 5) * step / kMoves,
                  field->height() / 5 + (field->height() * 3 / 5) * step / kMoves);
    send_mouse(*field, QEvent::MouseMove, last, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::processEvents();
    (void)field->grab();
    const auto expected = field_color_at(panel->hue(), last, field->size());
    every_move_applied = every_move_applied && canvas->primary_color().rgb() == expected.rgb() &&
                         panel->foreground_chip()->color().rgb() == expected.rgb();
  }
  CHECK(every_move_applied);
  // The crosshair is where the pointer is, to the field's 8-bit saturation and value.
  const double marker_x = panel->saturation() / 255.0 * std::max(1, field->width() - 1);
  const double marker_y = (255 - panel->value()) / 255.0 * std::max(1, field->height() - 1);
  CHECK(std::abs(marker_x - last.x()) <= 1.0 && std::abs(marker_y - last.y()) <= 1.0);
  CHECK(field->plane_render_count() == renders);
  CHECK(patchy::ui::app_settings().value(foreground_key).toString() == stored_before);
  if (gradient_preview != nullptr) {
    CHECK(gradient_preview->styleSheet() == preview_style_before);
  }

  send_mouse(*field, QEvent::MouseButtonRelease, last, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
  CHECK(!panel->picking());
  CHECK(patchy::ui::app_settings().value(foreground_key).toString() == canvas->primary_color().name(QColor::HexRgb));
  if (gradient_preview != nullptr) {
    // The default gradient runs from the foreground, so its preview follows at the release.
    CHECK(gradient_preview->styleSheet() != preview_style_before);
  }
  // A hue change renders the gradient again, once.
  click(*panel->hue_strip(), QPoint(4, panel->hue_strip()->height() * 2 / 3));
  (void)field->grab();
  CHECK(field->plane_render_count() == renders + 1);
}

// GitHub issue 609: a drag in the Foreground Color window's Hue Cube field or hue strip sets
// the foreground on every move, like the Color panel's field (issue 464), but no move writes
// the settings file or restyles the gradient preview, and a field drag never renders the
// field's gradient again; the release writes the pair once. Prints the time per move.
void ui_color_picker_window_drag_keeps_per_move_work_small() {
  const QString foreground_key = QStringLiteral("tools/foregroundColor");
  SettingsValueRestorer foreground_setting(foreground_key);
  SettingsValueRestorer custom_stops_setting(QStringLiteral("tools/gradientUseCustomStops"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("tools/gradientUseCustomStops"), false);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  auto* plane = dynamic_cast<patchy::ui::ColorPlaneWidget*>(dialog->findChild<QWidget*>(QStringLiteral("patchyColorPlane")));
  auto* strip = dialog->findChild<QWidget*>(QStringLiteral("patchyHueSlider"));
  auto* gradient_preview = window.findChild<QWidget*>(QStringLiteral("gradientPreviewButton"));
  CHECK(plane != nullptr && strip != nullptr && gradient_preview != nullptr);
  if (plane == nullptr || strip == nullptr || gradient_preview == nullptr) {
    return;
  }
  click(*strip, QPoint(4, strip->height() / 3));
  click(*plane, QPoint(plane->width() / 2, plane->height() / 2));
  (void)plane->grab();
  CHECK(patchy::ui::app_settings().value(foreground_key).toString() == canvas->primary_color().name(QColor::HexRgb));

  // Drags `surface` from `from` to `to` in kMoves moves: did every move reach the
  // foreground, was nothing stored or restyled before the release, and did the release
  // store the pair and restyle the preview. Checked once the window is closed (a failed
  // CHECK with the window open would tear it down inside MainWindow's destructor).
  constexpr int kMoves = 60;
  struct DragResult {
    bool every_move_applied{true};
    bool nothing_stored{true};
    bool release_stored{false};
    bool release_restyled{false};
  };
  const auto drag = [&](QWidget& surface, QPoint from, QPoint to, const char* label) {
    DragResult result;
    const auto stored_before = patchy::ui::app_settings().value(foreground_key).toString();
    const auto preview_style_before = gradient_preview->styleSheet();
    send_mouse(surface, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::processEvents();
    QElapsedTimer timer;
    timer.start();
    QColor previous = canvas->primary_color();
    for (int step = 1; step <= kMoves; ++step) {
      const QPoint point(from.x() + (to.x() - from.x()) * step / kMoves, from.y() + (to.y() - from.y()) * step / kMoves);
      send_mouse(surface, QEvent::MouseMove, point, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
      QApplication::processEvents();
      (void)surface.grab();
      result.every_move_applied = result.every_move_applied && canvas->primary_color().rgb() != previous.rgb();
      previous = canvas->primary_color();
      result.nothing_stored = result.nothing_stored &&
                              patchy::ui::app_settings().value(foreground_key).toString() == stored_before &&
                              gradient_preview->styleSheet() == preview_style_before;
    }
    const auto elapsed_ms = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
    std::printf("[INFO] %s drag: %.3f ms per move (%d moves)\n", label, elapsed_ms / kMoves, kMoves);
    std::fflush(stdout);
    send_mouse(surface, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::processEvents();
    result.release_stored =
        patchy::ui::app_settings().value(foreground_key).toString() == canvas->primary_color().name(QColor::HexRgb);
    // The default gradient runs from the foreground, so its preview follows at the release.
    result.release_restyled = gradient_preview->styleSheet() != preview_style_before;
    return result;
  };

  const auto renders = plane->plane_render_count();
  const auto field_drag = drag(*plane, QPoint(plane->width() / 6, plane->height() / 6),
                               QPoint(plane->width() * 5 / 6, plane->height() * 5 / 6), "Hue Cube field");
  (void)plane->grab();
  const auto field_renders = plane->plane_render_count() - renders;
  const auto strip_drag =
      drag(*strip, QPoint(strip->width() / 2, 4), QPoint(strip->width() / 2, strip->height() - 5), "Hue strip");
  dialog->close();
  QApplication::processEvents();
  for (const auto& result : {field_drag, strip_drag}) {
    CHECK(result.every_move_applied);
    CHECK(result.nothing_stored);
    CHECK(result.release_stored);
    CHECK(result.release_restyled);
  }
  CHECK(field_renders == 0);

  // The picker alone, in a CMYK profile where the saturated corner is out of gamut (the
  // warning shows on most moves): what the picker itself costs per move.
  const auto previous_space = patchy::working_cmyk_space();
  const auto restore_space = qScopeGuard([&previous_space] {
    patchy::set_working_cmyk_space(previous_space);
    patchy::ui::refresh_color_picker_cmyk_fields();
  });
  patchy::set_working_cmyk_space(patchy::CmykWorkingSpace::from_icc_profile(
      patchy::ui::bundled_cmyk_profile(), patchy::RenderingIntent::RelativeColorimetric, true));
  {
    patchy::ui::PatchyColorPicker picker(QColor(40, 40, 200));
    picker.resize(640, 400);
    picker.show();
    QApplication::processEvents();
    auto* own_plane = dynamic_cast<patchy::ui::ColorPlaneWidget*>(picker.findChild<QWidget*>(QStringLiteral("patchyColorPlane")));
    auto* warning = picker.findChild<QPushButton*>(QStringLiteral("patchyColorGamutWarningButton"));
    CHECK(own_plane != nullptr && warning != nullptr);
    if (own_plane != nullptr && warning != nullptr) {
      const QPoint from(own_plane->width() / 2, own_plane->height() / 8);
      const QPoint to(own_plane->width() - 4, own_plane->height() / 3);
      send_mouse(*own_plane, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      QApplication::processEvents();
      QElapsedTimer timer;
      timer.start();
      int warned = 0;
      for (int step = 1; step <= kMoves; ++step) {
        const QPoint point(from.x() + (to.x() - from.x()) * step / kMoves, from.y() + (to.y() - from.y()) * step / kMoves);
        send_mouse(*own_plane, QEvent::MouseMove, point, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::processEvents();
        (void)picker.grab();
        warned += warning->isVisible() ? 1 : 0;
      }
      std::printf("[INFO] Picker alone, Hue Cube field drag: %.3f ms per move (%d moves, %d with the gamut warning)\n",
                  static_cast<double>(timer.nsecsElapsed()) / 1.0e6 / kMoves, kMoves, warned);
      std::fflush(stdout);
      CHECK(warned > 0);
      send_mouse(*own_plane, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
      QApplication::processEvents();
    }
  }
}

// GitHub issue 577: the hex field takes typed and pasted values ("#RRGGBB" or "RRGGBB"),
// short forms and names on Return, and the R, G, B boxes take numbers; each sets the
// foreground once and leaves the background alone. A "#" label sits before the field,
// which shows and copies bare digits and drops a typed or pasted "#" (the follow-up).
void ui_color_panel_hex_and_rgb_fields_set_foreground() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  panel->set_view(View::HueCube);
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  auto* hex = panel->hex_edit();
  auto* red = panel->cube_rgb_spin(Channel::Red);
  auto* green = panel->cube_rgb_spin(Channel::Green);
  auto* blue = panel->cube_rgb_spin(Channel::Blue);
  CHECK(hex != nullptr && red != nullptr && green != nullptr && blue != nullptr);
  if (hex == nullptr || red == nullptr || green == nullptr || blue == nullptr) {
    return;
  }
  CHECK(hex->isVisible() && red->isVisible() && green->isVisible() && blue->isVisible());
  CHECK(hex->text() == QStringLiteral("000000"));
  auto* hex_label = panel->findChild<QLabel*>(QStringLiteral("colorPanelHexLabel"));
  CHECK(hex_label != nullptr);
  if (hex_label != nullptr) {
    CHECK(hex_label->isVisible());
    CHECK(hex_label->text() == QStringLiteral("#"));
    CHECK(hex_label->buddy() == hex);
    // Just left of the field, on its row.
    CHECK(hex_label->geometry().right() < hex->geometry().left());
    CHECK(hex->geometry().left() - hex_label->geometry().right() <= 12);
    CHECK(hex_label->geometry().top() < hex->geometry().bottom() &&
          hex_label->geometry().bottom() > hex->geometry().top());
  }
  const auto background = canvas->secondary_color();
  int picks = 0;
  QObject::connect(panel, &ColorDockPanel::color_picked, panel, [&picks] { ++picks; });
  const auto shows = [&](QColor color) {
    return hex->text() == color.name(QColor::HexRgb).mid(1).toUpper() && red->value() == color.red() &&
           green->value() == color.green() && blue->value() == color.blue();
  };

  // Typing: a whole value applies as its last digit lands, without rewriting the text typed.
  hex->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  CHECK(hex->hasFocus());
  hex->selectAll();
  QTest::keyClicks(hex, QStringLiteral("1a2B3"));
  CHECK(canvas->primary_color().rgb() == QColor(Qt::black).rgb());
  CHECK(picks == 0);
  QTest::keyClicks(hex, QStringLiteral("c"));
  const QColor typed(0x1A, 0x2B, 0x3C);
  CHECK(canvas->primary_color().rgb() == typed.rgb());
  CHECK(picks == 1);
  CHECK(hex->text() == QStringLiteral("1a2B3c"));
  CHECK(red->value() == typed.red() && green->value() == typed.green() && blue->value() == typed.blue());
  QTest::keyClick(hex, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(hex->text() == QStringLiteral("1A2B3C"));
  CHECK(picks == 1);
  // Copying the field gives the bare digits.
  hex->selectAll();
  QTest::keyClick(hex, Qt::Key_C, Qt::ControlModifier);
  CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("1A2B3C"));
  CHECK(window.statusBar()->currentMessage() == QStringLiteral("Foreground color changed"));

  // Ctrl+V over the selected value replaces it and applies, with or without the "#".
  QGuiApplication::clipboard()->setText(QStringLiteral("#336699"));
  hex->selectAll();
  QTest::keyClick(hex, Qt::Key_V, Qt::ControlModifier);
  CHECK(canvas->primary_color().rgb() == QColor(0x33, 0x66, 0x99).rgb());
  CHECK(hex->text() == QStringLiteral("336699"));
  QGuiApplication::clipboard()->setText(QStringLiteral("C0FFEE"));
  hex->selectAll();
  QTest::keyClick(hex, Qt::Key_V, Qt::ControlModifier);
  CHECK(canvas->primary_color().rgb() == QColor(0xC0, 0xFF, 0xEE).rgb());
  QTest::keyClick(hex, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(shows(QColor(0xC0, 0xFF, 0xEE)));
  CHECK(picks == 3);

  // Short forms and names apply on Return; text that names no color brings the value back.
  hex->selectAll();
  QTest::keyClicks(hex, QStringLiteral("#f80"));
  CHECK(hex->text() == QStringLiteral("f80"));
  CHECK(canvas->primary_color().rgb() == QColor(0xC0, 0xFF, 0xEE).rgb());
  // A "#" typed among the digits comes out with the caret kept in place.
  QTest::keyClick(hex, Qt::Key_Left);
  QTest::keyClicks(hex, QStringLiteral("#"));
  CHECK(hex->text() == QStringLiteral("f80"));
  CHECK(hex->cursorPosition() == 2);
  QTest::keyClick(hex, Qt::Key_End);
  QTest::keyClick(hex, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(0xFF, 0x88, 0x00).rgb());
  hex->selectAll();
  QTest::keyClicks(hex, QStringLiteral("navy"));
  QTest::keyClick(hex, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(0, 0, 128).rgb());
  CHECK(shows(QColor(0, 0, 128)));
  const auto picks_before_junk = picks;
  hex->selectAll();
  QTest::keyClicks(hex, QStringLiteral("zz"));
  QTest::keyClick(hex, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(0, 0, 128).rgb());
  CHECK(shows(QColor(0, 0, 128)));
  CHECK(picks == picks_before_junk);

  // A number box: a typed number applies on Return, an arrow key at once.
  green->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  green->selectAll();
  QTest::keyClicks(green, QStringLiteral("200"));
  CHECK(canvas->primary_color().rgb() == QColor(0, 0, 128).rgb());
  QTest::keyClick(green, Qt::Key_Return);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(0, 200, 128).rgb());
  CHECK(shows(QColor(0, 200, 128)));
  CHECK(picks == picks_before_junk + 1);
  QTest::keyClick(green, Qt::Key_Up);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(0, 201, 128).rgb());
  red->setValue(90);
  blue->setValue(90);
  green->setValue(90);
  QApplication::processEvents();
  CHECK(canvas->primary_color().rgb() == QColor(90, 90, 90).rgb());
  CHECK(shows(QColor(90, 90, 90)));
  CHECK(canvas->secondary_color().rgb() == background.rgb());
  // The cube shows the same foreground.
  CHECK(QColor::fromHsv(panel->hue(), panel->saturation(), panel->value()).rgb() == QColor(90, 90, 90).rgb());
  hex->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  hex->selectAll();
  QTest::keyClicks(hex, QStringLiteral("#3366CC"));
  QTest::keyClick(hex, Qt::Key_Return);
  hex->clearFocus();
  QApplication::processEvents();
  CHECK(shows(QColor(0x33, 0x66, 0xCC)));
  if (auto* section = MainWindowTestAccess::panel_section(window, kColorPanel); section != nullptr) {
    save_widget_artifact("ui_color_panel_hex_rgb_row", *section);
  }
}

// GitHub issue 577: the hex field and R, G, B boxes follow the foreground set anywhere else,
// and showing it never comes back as a pick.
void ui_color_panel_hex_and_rgb_fields_follow_the_foreground() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* panel = open_color_panel(window);
  if (panel == nullptr) {
    return;
  }
  panel->set_view(View::HueCube);
  QApplication::processEvents();
  auto* hex = panel->hex_edit();
  CHECK(hex != nullptr);
  if (hex == nullptr) {
    return;
  }
  const auto shows = [&](QColor color) {
    return hex->text() == color.name(QColor::HexRgb).mid(1).toUpper() &&
           panel->cube_rgb_spin(Channel::Red)->value() == color.red() &&
           panel->cube_rgb_spin(Channel::Green)->value() == color.green() &&
           panel->cube_rgb_spin(Channel::Blue)->value() == color.blue();
  };
  int picks = 0;
  QObject::connect(panel, &ColorDockPanel::color_picked, panel, [&picks] { ++picks; });
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  CHECK(shows(QColor(Qt::black)));
  require_action(window, "colorSwapAction")->trigger();
  QApplication::processEvents();
  CHECK(shows(QColor(Qt::white)));
  // The Foreground Color window's HTML field.
  panel->foreground_chip()->click();
  QApplication::processEvents();
  auto* dialog = window.findChild<QDialog*>(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr && dialog->isVisible());
  if (dialog != nullptr) {
    auto* html = dialog->findChild<QLineEdit*>(QStringLiteral("patchyColorHtmlEdit"));
    CHECK(html != nullptr);
    if (html != nullptr) {
      html->setText(QStringLiteral("#123456"));
      CHECK(QMetaObject::invokeMethod(html, "editingFinished", Qt::DirectConnection));
      QApplication::processEvents();
      CHECK(canvas->primary_color().rgb() == QColor(0x12, 0x34, 0x56).rgb());
      CHECK(shows(QColor(0x12, 0x34, 0x56)));
    }
    dialog->close();
    QApplication::processEvents();
  }
  // The RGB Sliders view.
  panel->set_view(View::RgbSliders);
  QApplication::processEvents();
  CHECK(picks == 0);
  panel->channel_spin(Channel::Red)->setValue(77);
  QApplication::processEvents();
  CHECK(picks == 1);
  panel->set_view(View::HueCube);
  QApplication::processEvents();
  CHECK(shows(canvas->primary_color()));
  CHECK(canvas->primary_color().red() == 77);
  // A pick in the field.
  click(*panel->field(), QPoint(panel->field()->width() / 3, panel->field()->height() / 3));
  CHECK(picks == 2);
  CHECK(shows(canvas->primary_color()));
  // A new value from elsewhere replaces text left in a focused field.
  hex->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  hex->selectAll();
  QTest::keyClicks(hex, QStringLiteral("#12"));
  require_action(window, "colorDefaultAction")->trigger();
  QApplication::processEvents();
  CHECK(shows(QColor(Qt::black)));
  CHECK(picks == 2);
}

// `window` as a screen at `scale` paints it. At a fractional scale the widgets sit at
// fractional device offsets, as they do on a 125% or 150% display.
QImage render_window_at_scale(QWidget& window, qreal scale) {
  QImage image((QSizeF(window.size()) * scale).toSize().expandedTo(QSize(1, 1)),
               QImage::Format_ARGB32_Premultiplied);
  image.setDevicePixelRatio(scale);
  image.fill(Qt::transparent);
  window.render(&image);
  return image;
}

// One device row or column through a swatch: `count` pixels from `from`, each named
// o (outside the cell), f (the frame color) or s (the swatch's own color). A frame that
// fits its cell reads outside, frame, swatch, frame, outside; `lead` and `trail` are then
// the frame's thickness on the two sides, and -1 otherwise.
std::string walk_swatch(const QImage& image, QPoint from, QPoint step, int count, QRgb frame, QRgb fill, int& lead,
                        int& trail) {
  std::vector<std::pair<char, int>> runs;
  for (int i = 0; i < count; ++i) {
    const QPoint point = from + step * i;
    char kind = 'o';
    if (image.rect().contains(point)) {
      const QRgb pixel = image.pixel(point);
      kind = pixel == frame ? 'f' : (pixel == fill ? 's' : 'o');
    }
    if (!runs.empty() && runs.back().first == kind) {
      ++runs.back().second;
    } else {
      runs.emplace_back(kind, 1);
    }
  }
  std::string text;
  std::string kinds;
  for (const auto& [kind, length] : runs) {
    kinds += kind;
    text += kind + std::to_string(length) + ' ';
  }
  const bool fits = kinds == "ofsfo";
  lead = fits ? runs[1].second : -1;
  trail = fits ? runs[3].second : -1;
  return text;
}

struct SwatchFrameCase {
  const char* label;
  QRect cell;  // in the grid's coordinates
  QColor frame;
  int width;  // the frame's thickness at 100%
};

// Renders `window` at 100% to 200% and checks every case's frame: it starts at the cell's
// edge on all four sides (no swatch color outside it) and is the same thickness on each
// (GitHub issue 730: the ring sat up and left of its swatch). Saves the grid at each scale
// as `<name>_<percent>.png`.
void check_swatch_frames(const std::string& name, QWidget& window, QWidget& grid,
                         const std::vector<SwatchFrameCase>& cases) {
  const auto mismatch = capture_theme_mismatch(window);
  if (!mismatch.isEmpty()) {
    patchy::test::report_failure("capture '" + name + "' is not themed: " + mismatch.toStdString());
    return;
  }
  const QPoint origin = grid.mapTo(&window, QPoint(0, 0));
  for (const qreal scale : {1.0, 1.25, 1.5, 1.75, 2.0}) {
    const QImage image = render_window_at_scale(window, scale);
    const auto percent = std::to_string(qRound(scale * 100));
    const auto device = [&](int logical) { return static_cast<int>(std::floor(logical * scale)); };
    const auto device_end = [&](int logical) { return static_cast<int>(std::ceil(logical * scale)); };
    for (const auto& item : cases) {
      const QRect cell = item.cell.translated(origin);
      const QPoint center(qRound((cell.x() + cell.width() / 2.0) * scale),
                          qRound((cell.y() + cell.height() / 2.0) * scale));
      const QRgb fill = image.pixel(center);
      const QRgb frame = item.frame.rgb();
      int left = 0;
      int right = 0;
      int top = 0;
      int bottom = 0;
      const int x0 = device(cell.x() - 1);
      const int y0 = device(cell.y() - 1);
      const auto across = walk_swatch(image, QPoint(x0, center.y()), QPoint(1, 0),
                                      device_end(cell.x() + cell.width() + 1) - x0, frame, fill, left, right);
      const auto down = walk_swatch(image, QPoint(center.x(), y0), QPoint(0, 1),
                                    device_end(cell.y() + cell.height() + 1) - y0, frame, fill, top, bottom);
      const bool whole_scale = scale == std::floor(scale);
      const bool good = left >= 1 && left == right && left == top && left == bottom &&
                        (!whole_scale || left == qRound(item.width * scale));
      if (!good) {
        patchy::test::report_failure(name + " at " + percent + "%: the " + item.label +
                                     " swatch's frame does not fit its cell (across: " + across + "| down: " + down +
                                     ")");
      }
    }
    const QRect shown = QRect(origin, grid.size()).adjusted(-6, -6, 6, 6).intersected(window.rect());
    save_image_artifact(name + "_" + percent,
                        image.copy(QRect(device(shown.x()), device(shown.y()), device_end(shown.width()),
                                         device_end(shown.height()))));
  }
}

void ui_color_picker_swatch_ring_fits_its_cell_at_every_scale() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  const auto close = qScopeGuard([dialog] {
    dialog->close();
    QApplication::processEvents();
  });
  auto* combo = dialog->findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"));
  auto* grid = dialog->findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"));
  CHECK(combo != nullptr && grid != nullptr);
  if (combo == nullptr || grid == nullptr) {
    return;
  }
  combo->setCurrentIndex(combo->findData(QStringLiteral("basic")));
  QApplication::processEvents();
  const int columns = grid->property("paletteColumns").toInt();
  CHECK(columns >= 5 && grid->property("paletteColorCount").toInt() >= 2 * columns);
  const auto cell = [&](int index) { return picker_palette_cell(*grid, index); };
  // The second row of Basic colors holds the saturated ones: yellow is selected (the
  // swatch in the report), cyan is under the pointer and green is left plain.
  const int selected = columns + 2;
  const int plain = columns + 3;
  const int hovered = columns + 4;
  click(*grid, cell(selected).center());
  hover(*grid, cell(hovered).center(), Qt::NoModifier);
  CHECK(grid->property("paletteSelectedIndex").toInt() == selected);
  const auto& palette = patchy::ui::theme();
  check_swatch_frames("ui_color_picker_swatch_ring", *dialog, *grid,
                      {{"selected", cell(selected), palette.accent_pressed_bg, 2},
                       {"hovered", cell(hovered), palette.accent_ring, 2},
                       {"plain", cell(plain), palette.swatch_border, 1}});
}

// The first row of the picker window's palette as it is painted: each swatch's left edge and
// the pixel after its right edge, in the grid's coordinates. Row 8 crosses the first row at
// both swatch sizes, and only swatches are painted on the empty image.
std::vector<std::pair<int, int>> painted_swatch_columns(QWidget& grid) {
  QImage image(grid.size().expandedTo(QSize(1, 9)), QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  grid.render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
  std::vector<std::pair<int, int>> columns;
  bool inside = false;
  for (int x = 0; x < image.width(); ++x) {
    const bool painted = qAlpha(image.pixel(x, 8)) != 0;
    if (painted && !inside) {
      columns.emplace_back(x, x + 1);
    } else if (painted) {
      columns.back().second = x + 1;
    }
    inside = painted;
  }
  return columns;
}

struct SwatchColumnParts {
  QWidget* column{nullptr};
  QComboBox* list{nullptr};
  QScrollArea* scroll{nullptr};
  QWidget* grid{nullptr};
  QPushButton* pick{nullptr};
  QList<QPushButton*> customs;

  explicit SwatchColumnParts(QDialog& dialog)
      : column(dialog.findChild<QWidget*>(QStringLiteral("patchyColorSwatchColumn"))),
        list(dialog.findChild<QComboBox*>(QStringLiteral("patchyColorPaletteCombo"))),
        scroll(dialog.findChild<QScrollArea*>(QStringLiteral("patchyColorPaletteScroll"))),
        grid(dialog.findChild<QWidget*>(QStringLiteral("patchyColorPaletteGrid"))),
        pick(dialog.findChild<QPushButton*>(QStringLiteral("patchyPickScreenColorButton"))),
        customs(dialog.findChildren<QPushButton*>(QStringLiteral("patchyCustomColorSwatch"))) {
    CHECK(column != nullptr && list != nullptr && scroll != nullptr && grid != nullptr && pick != nullptr);
    CHECK(customs.size() == 16);
  }

  void show_palette(const char* id) const {
    const int row = list->findData(QLatin1String(id));
    CHECK(row >= 0);
    list->setCurrentIndex(row);
    settle();
  }

  // The scroll area answers a new height with a posted layout request, which can post another.
  static void settle() {
    for (int pass = 0; pass < 3; ++pass) {
      QApplication::processEvents();
    }
  }

  [[nodiscard]] bool has_bar() const { return scroll->verticalScrollBar()->isVisible(); }
  [[nodiscard]] int left_in_column(const QWidget& widget) const { return widget.mapTo(column, QPoint(0, 0)).x(); }
  [[nodiscard]] int right_in_column(const QWidget& widget) const { return left_in_column(widget) + widget.width(); }
};

// Without a scroll bar the swatches go from edge to edge, over the custom colors below them.
void check_swatches_fill_the_column(const SwatchColumnParts& parts) {
  const auto columns = painted_swatch_columns(*parts.grid);
  const int offset = parts.left_in_column(*parts.grid);
  CHECK(!parts.has_bar());
  CHECK(columns.size() >= 2);
  std::printf("[INFO] %s: %zu columns from %d to %d; list %d to %d, button %d to %d\n",
              parts.list->currentText().toUtf8().constData(), columns.size(), offset + columns.front().first,
              offset + columns.back().second, parts.left_in_column(*parts.list), parts.right_in_column(*parts.list),
              parts.left_in_column(*parts.pick), parts.right_in_column(*parts.pick));
  std::fflush(stdout);
  CHECK(offset + columns.front().first == parts.left_in_column(*parts.list));
  CHECK(offset + columns.back().second == parts.right_in_column(*parts.list));
  CHECK(offset + columns.back().second == parts.right_in_column(*parts.pick));
  int narrowest = columns[1].first - columns[0].second;
  int widest = narrowest;
  for (std::size_t i = 0; i < columns.size(); ++i) {
    CHECK(columns[i].second - columns[i].first == columns[0].second - columns[0].first);
    if (i > 0) {
      narrowest = std::min(narrowest, columns[i].first - columns[i - 1].second);
      widest = std::max(widest, columns[i].first - columns[i - 1].second);
    }
  }
  CHECK(widest - narrowest <= 1);
}

// Beside the scroll bar they keep their fixed spacing and the 4 px gutter (GitHub issue 137).
void check_swatches_keep_the_gutter(const SwatchColumnParts& parts, int size, int gap) {
  const auto columns = painted_swatch_columns(*parts.grid);
  CHECK(parts.has_bar());
  CHECK(parts.grid->width() + parts.scroll->verticalScrollBar()->width() == parts.scroll->width());
  CHECK(columns.size() >= 2);
  for (std::size_t i = 0; i < columns.size(); ++i) {
    CHECK(columns[i].first == static_cast<int>(i) * (size + gap));
    CHECK(columns[i].second == columns[i].first + size);
  }
  CHECK(columns.back().second <= parts.grid->width() - 4);
}

// The color window's swatches line up with the palette list above and the button below them
// when the palette needs no scroll bar, and leave the bar its gutter when it does (GitHub
// issue 873). Painting and picking use the same columns, and the number of columns never
// depends on the bar, so a window height has one layout whichever way it was reached.
void ui_color_picker_swatches_fill_their_column() {
  SettingsValueRestorer choice_setting(QStringLiteral("palettes/lastPaletteChoice"));
  SettingsValueRestorer tab_setting(QStringLiteral("colorPanel/lastTab"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("palettes/lastPaletteChoice"), QStringLiteral("basic"));
    settings.setValue(QStringLiteral("colorPanel/lastTab"), 0);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* dialog = open_color_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  const auto close = qScopeGuard([dialog] {
    dialog->close();
    QApplication::processEvents();
  });
  const SwatchColumnParts parts(*dialog);
  auto* picker = dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(picker != nullptr);
  picker->setCurrentColor(QColor(0x2f, 0x7d, 0xd8));
  SwatchColumnParts::settle();
  const QSize opening = dialog->size();
  save_widget_artifact("ui_color_picker_swatches_basic", *dialog);
  parts.show_palette("nes");
  save_widget_artifact("ui_color_picker_swatches_nes", *dialog);
  parts.show_palette("basic");

  // Basic colors: eight columns, each right over the custom color below it.
  check_swatches_fill_the_column(parts);
  const auto basic = painted_swatch_columns(*parts.grid);
  CHECK(basic.size() == 8);
  for (int i = 0; i < 8; ++i) {
    CHECK(parts.left_in_column(*parts.customs[i]) == parts.left_in_column(*parts.grid) + basic[static_cast<std::size_t>(i)].first);
  }

  // Every swatch of the second row (the saturated hues) picks its own color at both edges,
  // and the space between two swatches picks nothing.
  const std::array<QRgb, 8> hues{qRgb(255, 0, 0),    qRgb(255, 128, 0), qRgb(255, 255, 0), qRgb(0, 255, 0),
                                 qRgb(96, 255, 255), qRgb(0, 0, 255),   qRgb(128, 0, 128), qRgb(255, 18, 254)};
  const int second_row = 24 + 5 + 12;
  for (std::size_t i = 0; i < hues.size(); ++i) {
    click(*parts.grid, QPoint(basic[i].first, second_row));
    CHECK(canvas->primary_color().rgb() == hues[i]);
    picker->setCurrentColor(QColor(1, 2, 3));
    click(*parts.grid, QPoint(basic[i].second - 1, second_row));
    CHECK(canvas->primary_color().rgb() == hues[i]);
    CHECK(parts.grid->property("paletteSelectedIndex").toInt() == 8 + static_cast<int>(i));
    if (i + 1 < hues.size()) {
      const auto before = canvas->primary_color().rgb();
      click(*parts.grid, QPoint(basic[i].second, second_row));
      click(*parts.grid, QPoint(basic[i + 1].first - 1, second_row));
      CHECK(canvas->primary_color().rgb() == before);
    }
  }

  // Long palettes: the bar and its gutter, at both swatch sizes. Basic colors spread again
  // after each, and the window keeps its size.
  parts.show_palette("nes");
  check_swatches_keep_the_gutter(parts, 24, 5);
  CHECK(painted_swatch_columns(*parts.grid).size() == 8);
  parts.show_palette("basic");
  CHECK(painted_swatch_columns(*parts.grid) == basic);
  parts.show_palette("vga256");
  check_swatches_keep_the_gutter(parts, 16, 3);
  const auto small_columns = painted_swatch_columns(*parts.grid).size();
  parts.show_palette("basic");
  CHECK(painted_swatch_columns(*parts.grid) == basic);
  CHECK(dialog->size() == opening);

  // A palette shorter than one row keeps the full row's places.
  CHECK(run_script(window, "app.activeDocument.setPalette(['#102030','#a0b0c0','#c04020']);"));
  SwatchColumnParts::settle();
  parts.show_palette("current");
  CHECK(parts.grid->property("paletteColorCount").toInt() == 3);
  const std::vector<std::pair<int, int>> first_three(basic.begin(), basic.begin() + 3);
  CHECK(painted_swatch_columns(*parts.grid) == first_three);
  click(*parts.grid, QPoint(basic[2].second - 1, 12));
  CHECK(canvas->primary_color().rgb() == qRgb(0xc0, 0x40, 0x20));

  // In a window tall enough they lose the bar and spread too, with as many columns; around
  // the height where that happens, growing and shrinking show the same thing.
  for (const char* id : {"nes", "vga256"}) {
    const bool small_cells = QLatin1String(id) == QLatin1String("vga256");
    dialog->resize(opening);
    parts.show_palette(id);
    const int fits = dialog->height() + parts.grid->minimumHeight() - parts.scroll->height();
    CHECK(fits > opening.height());
    std::vector<std::pair<bool, std::vector<std::pair<int, int>>>> growing;
    for (int height = fits - 4; height <= fits + 4; ++height) {
      dialog->resize(opening.width(), height);
      SwatchColumnParts::settle();
      CHECK(parts.has_bar() == (height < fits));
      if (parts.has_bar()) {
        check_swatches_keep_the_gutter(parts, small_cells ? 16 : 24, small_cells ? 3 : 5);
      } else {
        check_swatches_fill_the_column(parts);
      }
      growing.emplace_back(parts.has_bar(), painted_swatch_columns(*parts.grid));
      CHECK(growing.back().second.size() == (small_cells ? small_columns : basic.size()));
    }
    save_widget_artifact(std::string("ui_color_picker_swatches_tall_") + id, *dialog);
    for (int height = fits + 4; height >= fits - 4; --height) {
      dialog->resize(opening.width(), height);
      SwatchColumnParts::settle();
      CHECK(growing.back() == std::make_pair(parts.has_bar(), painted_swatch_columns(*parts.grid)));
      growing.pop_back();
    }
  }
  dialog->resize(opening);
  parts.show_palette("basic");
  CHECK(painted_swatch_columns(*parts.grid) == basic);
}

// The same in every language, whatever the length of the button names around the swatches:
// they reach the column's edges, and Basic colors keep their eight hues to a row.
void ui_color_picker_swatches_fill_their_column_in_every_language() {
  SettingsValueRestorer choice_setting(QStringLiteral("palettes/lastPaletteChoice"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("palettes/lastPaletteChoice"), QStringLiteral("basic"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  const auto available = languages.available_languages();
  CHECK(available.size() >= 14);
  for (const auto& language : available) {
    CHECK(languages.set_language(language.code, false));
    auto* dialog = open_color_window(window, "foregroundColorButton");
    CHECK(dialog != nullptr);
    SwatchColumnParts::settle();
    const SwatchColumnParts parts(*dialog);
    std::printf("[INFO] %s: ", language.code.toUtf8().constData());
    check_swatches_fill_the_column(parts);
    CHECK(painted_swatch_columns(*parts.grid).size() == 8);
    dialog->close();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }
}

void ui_palette_panel_swatch_ring_fits_its_cell_at_every_scale() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& document = MainWindowTestAccess::document(window);
  const auto* preset = patchy::find_builtin_palette_preset("pico8");
  CHECK(preset != nullptr);
  if (preset == nullptr) {
    return;
  }
  patchy::DocumentPaletteEditing editing;
  editing.palette.colors.assign(preset->colors.begin(), preset->colors.end());
  editing.palette_revision = 904;
  document.palette_editing() = editing;
  MainWindowTestAccess::refresh_document_info(window);
  MainWindowTestAccess::show_panel(window, QStringLiteral("paletteDock"));
  QApplication::processEvents();
  QApplication::processEvents();
  auto* grid = window.findChild<QWidget*>(QStringLiteral("paletteSwatchGrid"));
  CHECK(grid != nullptr && grid->isVisible());
  if (grid == nullptr || !grid->isVisible()) {
    return;
  }
  // 12 cells per row, 18 px cells with a 2 px gap. Swatch 8 (red) is clicked, which
  // selects it; swatch 10 (yellow) is left plain.
  const auto cell = [](int index) { return QRect(index * 20, 0, 18, 18); };
  click(*grid, cell(8).center());
  check_swatch_frames("ui_palette_panel_swatch_ring", window, *grid,
                      {{"selected", cell(8), patchy::ui::theme().accent_pressed_bg, 2},
                       {"plain", cell(10), QColor(20, 22, 26), 1}});
}

}  // namespace

std::vector<patchy::test::TestCase> color_dock_panel_tests() {
  return {
      {"ui_color_panel_click_sets_foreground_and_alt_sets_background",
       ui_color_panel_click_sets_foreground_and_alt_sets_background},
      {"ui_color_panel_follows_color_changes_elsewhere", ui_color_panel_follows_color_changes_elsewhere},
      {"ui_color_panel_window_menu_and_script_name", ui_color_panel_window_menu_and_script_name},
      {"ui_panel_layout_from_before_color_panel_keeps_its_panels",
       ui_panel_layout_from_before_color_panel_keeps_its_panels},
      {"ui_color_panel_alt_shows_background_cursor", ui_color_panel_alt_shows_background_cursor},
      {"ui_palette_panel_alt_click_sets_background", ui_palette_panel_alt_click_sets_background},
      {"ui_color_picker_foreground_window_alt_pick_sets_background",
       ui_color_picker_foreground_window_alt_pick_sets_background},
      {"ui_color_picker_background_window_alt_click_is_a_plain_click",
       ui_color_picker_background_window_alt_click_is_a_plain_click},
      {"ui_color_picker_foreground_window_right_pick_sets_background",
       ui_color_picker_foreground_window_right_pick_sets_background},
      {"ui_color_picker_foreground_window_palette_menu_sets_background",
       ui_color_picker_foreground_window_palette_menu_sets_background},
      {"ui_color_picker_without_background_pick_ignores_right_click",
       ui_color_picker_without_background_pick_ignores_right_click},
      {"ui_color_picker_hue_cube_tab_fills_its_page", ui_color_picker_hue_cube_tab_fills_its_page},
      {"ui_color_hue_bar_width_and_direction", ui_color_hue_bar_width_and_direction},
      {"ui_color_picker_number_rows_fit_in_every_language", ui_color_picker_number_rows_fit_in_every_language},
      {"ui_color_panel_view_menu_switches_views", ui_color_panel_view_menu_switches_views},
      {"ui_color_panel_sliders_set_foreground", ui_color_panel_sliders_set_foreground},
      {"ui_color_panel_sliders_follow_color_changes_elsewhere",
       ui_color_panel_sliders_follow_color_changes_elsewhere},
      {"ui_color_panel_view_persists", ui_color_panel_view_persists},
      {"ui_color_panel_wheel_view_picks_and_follows", ui_color_panel_wheel_view_picks_and_follows},
      {"ui_color_panel_wheel_view_adapts_to_its_width", ui_color_panel_wheel_view_adapts_to_its_width},
      {"ui_color_panel_wheel_view_height", ui_color_panel_wheel_view_height},
      {"ui_color_panel_wheel_view_rows_set_foreground", ui_color_panel_wheel_view_rows_set_foreground},
      {"ui_color_panel_cmyk_sliders_set_foreground", ui_color_panel_cmyk_sliders_set_foreground},
      {"ui_color_panel_field_drag_keeps_per_move_work_small", ui_color_panel_field_drag_keeps_per_move_work_small},
      {"ui_color_picker_window_drag_keeps_per_move_work_small", ui_color_picker_window_drag_keeps_per_move_work_small},
      {"ui_color_panel_hex_and_rgb_fields_set_foreground", ui_color_panel_hex_and_rgb_fields_set_foreground},
      {"ui_color_panel_hex_and_rgb_fields_follow_the_foreground",
       ui_color_panel_hex_and_rgb_fields_follow_the_foreground},
      {"ui_color_picker_swatch_ring_fits_its_cell_at_every_scale",
       ui_color_picker_swatch_ring_fits_its_cell_at_every_scale},
      {"ui_color_picker_swatches_fill_their_column", ui_color_picker_swatches_fill_their_column},
      {"ui_color_picker_swatches_fill_their_column_in_every_language",
       ui_color_picker_swatches_fill_their_column_in_every_language},
      {"ui_palette_panel_swatch_ring_fits_its_cell_at_every_scale",
       ui_palette_panel_swatch_ring_fits_its_cell_at_every_scale},
  };
}
