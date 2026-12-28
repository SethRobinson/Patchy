// The Foreground and Background Color windows have no button row: every pick applies at once, so
// the title bar's X and Esc are what closes them, and the window is shorter by the row. The Text
// Color window keeps its OK (GitHub issue 371) and the picker other dialogs open keeps OK and
// Cancel, both at the height they had. Enter in a field commits the field and presses nothing.
// docs/right-docks-color-panel.md, "Color windows' buttons".
#include "core/document.hpp"
#include "core/pixel_depth.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/color_panel.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/main_window.hpp"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QColor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QLayout>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QSpinBox>
#include <QString>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;
using namespace patchy::test::ui::scripting_support;
using patchy::ui::HdrColorControls;
using patchy::ui::MainWindowTestAccess;

// The windows open on the Hue Cube tab with empty custom colors, whatever ran before, and
// leave the color settings as they were.
class ColorWindowSettings {
public:
  ColorWindowSettings() {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("colorPanel/lastTab"), 0);
    settings.sync();
  }

private:
  SettingsGroupRestorer color_panel_{QStringLiteral("colorPanel")};
  SettingsGroupRestorer position_{QStringLiteral("dialogPositions/patchyColorDialog")};
  SettingsValueRestorer foreground_{QStringLiteral("tools/foregroundColor")};
  SettingsValueRestorer background_{QStringLiteral("tools/backgroundColor")};
};

// The content margin of the dialog chrome (install_dark_dialog_chrome).
constexpr int kChromeMargin = 12;

QDialog* open_window(patchy::ui::MainWindow& window, const char* button_name) {
  auto* button = window.findChild<QAbstractButton*>(QLatin1String(button_name));
  CHECK(button != nullptr);
  if (button == nullptr) {
    return nullptr;
  }
  button->click();
  QApplication::processEvents();
  QApplication::processEvents();
  auto* dialog = find_top_level_dialog(QStringLiteral("patchyColorDialog"));
  CHECK(dialog != nullptr && dialog->isVisible());
  return dialog;
}

void drop_closed_windows() {
  QApplication::processEvents();
  QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QApplication::processEvents();
}

QRect in_window(const QDialog& dialog, const QWidget& widget) {
  return {widget.mapTo(&dialog, QPoint(0, 0)), widget.size()};
}

// Where the picker and every named part of it sit in the window.
std::vector<std::pair<QString, QRect>> picker_parts(const QDialog& dialog) {
  std::vector<std::pair<QString, QRect>> parts;
  const auto* picker = dialog.findChild<QWidget*>(QStringLiteral("patchyAdvancedColorPicker"));
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return parts;
  }
  parts.emplace_back(picker->objectName(), in_window(dialog, *picker));
  for (const auto* child : picker->findChildren<QWidget*>()) {
    if (child->objectName().startsWith(QStringLiteral("patchy")) && child->isVisibleTo(picker)) {
      parts.emplace_back(child->objectName(), in_window(dialog, *child));
    }
  }
  return parts;
}

void print_window(const char* label, const QDialog& dialog) {
  const auto* picker = dialog.findChild<QWidget*>(QStringLiteral("patchyAdvancedColorPicker"));
  const auto* buttons = dialog.findChild<QDialogButtonBox*>();
  std::printf("[INFO] %s: window %dx%d, picker %dx%d ending at %d, button row %d px high\n", label, dialog.width(),
              dialog.height(), picker != nullptr ? picker->width() : 0, picker != nullptr ? picker->height() : 0,
              picker != nullptr ? in_window(dialog, *picker).bottom() : 0, buttons != nullptr ? buttons->height() : 0);
  std::fflush(stdout);
}

// Top-level windows that show, the screen pick's overlay among them.
int visible_windows() {
  int count = 0;
  for (const auto* widget : QApplication::topLevelWidgets()) {
    count += widget->isVisible() ? 1 : 0;
  }
  return count;
}

// The overlay Pick Screen Color covers the screen with, or null.
QWidget* screen_pick_overlay() {
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->isVisible() && widget->testAttribute(Qt::WA_TranslucentBackground) &&
        widget->windowFlags().testFlag(Qt::WindowStaysOnTopHint) && widget->objectName().isEmpty()) {
      return widget;
    }
  }
  return nullptr;
}

void cancel_screen_pick() {
  if (auto* overlay = screen_pick_overlay(); overlay != nullptr) {
    send_key(*overlay, Qt::Key_Escape);
  }
  QApplication::processEvents();
}

QStringList custom_colors(const QDialog& dialog) {
  QStringList colors;
  for (const auto* swatch : dialog.findChildren<QPushButton*>(QStringLiteral("patchyCustomColorSwatch"))) {
    colors << swatch->toolTip();
  }
  return colors;
}

void ui_color_window_has_no_button_row() {
  const ColorWindowSettings color_settings;
  auto&& [window, canvas] = ShownWindowFixture{};
  canvas->set_primary_color(QColor(0x2f, 0x7d, 0xd8));
  canvas->set_secondary_color(QColor(0xe0, 0x90, 0x30));

  // The picker a dialog opens: OK and Cancel, 640 x 450 or as high as its rows need.
  QSize request_size;
  int button_row = 0;
  std::vector<std::pair<QString, QRect>> request_parts;
  QTimer::singleShot(0, &window, guarded([&] {
    auto* request = patchy::ui::open_color_picker_dialog();
    CHECK(request != nullptr);
    const auto close_request = qScopeGuard([request] { request->reject(); });
    QApplication::processEvents();
    print_window("request picker", *request);
    save_widget_artifact("ui_color_window_request", *request);
    const auto* buttons = request->findChild<QDialogButtonBox*>();
    CHECK(buttons != nullptr);
    CHECK(buttons->standardButtons() == (QDialogButtonBox::Ok | QDialogButtonBox::Cancel));
    request_size = request->size();
    button_row = buttons->height() + buttons->parentWidget()->layout()->spacing();
    CHECK(request_size == QSize(640, 450).expandedTo(request->minimumSizeHint().expandedTo(request->minimumSize())));
    request_parts = picker_parts(*request);
  }));
  (void)patchy::ui::request_patchy_color(&window, QColor(0x2f, 0x7d, 0xd8), QStringLiteral("Color Overlay"));
  CHECK(button_row > 0 && !request_parts.empty());

  for (const char* target : {"foreground", "background"}) {
    const std::string name(target);
    const auto button_name = name + "ColorButton";
    for (const bool by_escape : {true, false}) {
      QPointer<QDialog> dialog = open_window(window, button_name.c_str());
      if (dialog == nullptr) {
        return;
      }
      auto* picker =
          dialog->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
      CHECK(picker != nullptr);
      picker->setCurrentColor(QColor(0x2f, 0x7d, 0xd8));
      QApplication::processEvents();
      print_window(target, *dialog);
      if (by_escape) {
        save_widget_artifact("ui_color_window_" + name, *dialog);
      }
      // No button row, and the window is shorter by exactly it.
      CHECK(dialog->findChild<QDialogButtonBox*>() == nullptr);
      CHECK(dialog->size() == QSize(request_size.width(), request_size.height() - button_row));
      // The picker ends at the window's margin: no empty strip is left under it.
      auto* content = dialog->findChild<QWidget*>(QStringLiteral("dialogChromeContent"));
      CHECK(content != nullptr);
      CHECK(in_window(*dialog, *picker).bottom() == in_window(*dialog, *content).bottom() - kChromeMargin);
      // Every part of the picker is where it is in the taller window, at the same size.
      const auto parts = picker_parts(*dialog);
      CHECK(parts.size() == request_parts.size());
      for (std::size_t index = 0; index < std::min(parts.size(), request_parts.size()); ++index) {
        if (parts[index] != request_parts[index]) {
          std::printf("[INFO] %s moved: y %d height %d, was y %d height %d\n",
                      parts[index].first.toUtf8().constData(), parts[index].second.y(), parts[index].second.height(),
                      request_parts[index].second.y(), request_parts[index].second.height());
          std::fflush(stdout);
        }
        CHECK(parts[index] == request_parts[index]);
      }
      // A pick applies at once, and closing keeps it.
      const QColor pick = by_escape ? QColor(30, 170, 60) : QColor(200, 40, 90);
      picker->setCurrentColor(pick);
      QApplication::processEvents();
      const auto applied = [&] { return name == "foreground" ? canvas->primary_color() : canvas->secondary_color(); };
      CHECK(applied().rgb() == pick.rgb());
      if (by_escape) {
        auto* edit = dialog->findChild<QLineEdit*>(QStringLiteral("patchyColorHtmlEdit"));
        CHECK(edit != nullptr);
        send_key(*edit, Qt::Key_Escape);
      } else {
        auto* close = dialog->findChild<QToolButton*>(QStringLiteral("dialogChromeCloseButton"));
        CHECK(close != nullptr);
        close->click();
      }
      drop_closed_windows();
      CHECK(dialog == nullptr);
      CHECK(applied().rgb() == pick.rgb());
      if (dialog != nullptr) {
        dialog->close();
        drop_closed_windows();
      }
    }
  }

  // The Text Color window: OK alone, at the request picker's height.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  QPointer<QDialog> text = open_window(window, "textColorButton");
  if (text == nullptr) {
    return;
  }
  print_window("text", *text);
  save_widget_artifact("ui_color_window_text", *text);
  const auto* buttons = text->findChild<QDialogButtonBox*>();
  CHECK(buttons != nullptr && buttons->standardButtons() == QDialogButtonBox::Ok);
  CHECK(text->size() == request_size);
  if (buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr) {
    buttons->button(QDialogButtonBox::Ok)->click();
    drop_closed_windows();
    CHECK(text == nullptr);
  }
}

// With no button to answer the window, QDialog would hand Enter to the first push button it
// finds (Pick Screen Color).
void ui_color_window_enter_commits_the_field_and_presses_nothing() {
  const ColorWindowSettings color_settings;
  auto&& [window, canvas] = ShownWindowFixture{};
  for (const char* target : {"foreground", "background"}) {
    const std::string name(target);
    QPointer<QDialog> dialog = open_window(window, (name + "ColorButton").c_str());
    if (dialog == nullptr) {
      return;
    }
    const auto applied = [&] { return name == "foreground" ? canvas->primary_color() : canvas->secondary_color(); };
    const auto custom = custom_colors(*dialog);
    CHECK(custom.size() == 16);
    const int windows = visible_windows();
    const auto check_only_committed = [&](const char* where, QColor expected) {
      const bool open = dialog != nullptr && dialog->isVisible();
      const bool picking = screen_pick_overlay() != nullptr;
      std::printf("[INFO] %s, Enter in %s: %s, window %s, screen pick %s\n", target, where,
                  applied().name().toUtf8().constData(), open ? "open" : "closed", picking ? "started" : "not started");
      std::fflush(stdout);
      CHECK(applied().rgb() == expected.rgb());
      CHECK(open);
      CHECK(!picking);
      CHECK(visible_windows() == windows);
      if (picking) {
        cancel_screen_pick();
      }
      CHECK(!open || custom_colors(*dialog) == custom);
    };

    auto* edit = dialog->findChild<QLineEdit*>(QStringLiteral("patchyColorHtmlEdit"));
    auto* red = dialog->findChild<QSpinBox*>(QStringLiteral("patchyColorRedSpin"));
    auto* cyan = dialog->findChild<QSpinBox*>(QStringLiteral("patchyColorCyanSpin"));
    auto* screen = dialog->findChild<QPushButton*>(QStringLiteral("patchyPickScreenColorButton"));
    auto* add_custom = dialog->findChild<QPushButton*>(QStringLiteral("patchySetCustomColorButton"));
    CHECK(edit != nullptr && red != nullptr && cyan != nullptr && screen != nullptr && add_custom != nullptr);
    if (edit == nullptr || red == nullptr || cyan == nullptr || screen == nullptr || add_custom == nullptr) {
      return;
    }
    // Pure green cannot print, so the gamut warning is up while Enter is pressed.
    for (const char* hex : {"#336699", "#00FF00"}) {
      edit->setFocus(Qt::MouseFocusReason);
      edit->selectAll();
      QTest::keyClicks(edit, QString::fromLatin1(hex));
      send_key(*edit, Qt::Key_Return);
      check_only_committed("HTML", QColor(QLatin1String(hex)));
    }
    red->setFocus(Qt::MouseFocusReason);
    red->selectAll();
    QTest::keyClicks(red, QStringLiteral("200"));
    send_key(*red, Qt::Key_Return);
    check_only_committed("Red", QColor(200, 255, 0));
    CHECK(red->value() == 200);
    // The keypad's Enter is the same key to the window.
    red->selectAll();
    QTest::keyClicks(red, QStringLiteral("0"));
    send_key(*red, Qt::Key_Enter, Qt::KeypadModifier);
    check_only_committed("Red (keypad)", QColor(0, 255, 0));
    cyan->setFocus(Qt::MouseFocusReason);
    cyan->selectAll();
    QTest::keyClicks(cyan, QStringLiteral("10"));
    const auto inked = applied();
    send_key(*cyan, Qt::Key_Return);
    check_only_committed("C", inked);
    CHECK(cyan->value() == 10);

    // No button wears the outline that says Enter presses it.
    for (const auto* button : dialog->findChildren<QPushButton*>()) {
      CHECK(!button->isDefault());
    }
    // A button reached with Tab still answers Enter (Space pans the canvas from here).
    screen->setFocus(Qt::TabFocusReason);
    send_key(*screen, Qt::Key_Return);
    CHECK(screen_pick_overlay() != nullptr);
    cancel_screen_pick();
    CHECK(screen_pick_overlay() == nullptr);
    add_custom->setFocus(Qt::TabFocusReason);
    send_key(*add_custom, Qt::Key_Return);
    CHECK(custom_colors(*dialog).front().compare(applied().name(), Qt::CaseInsensitive) == 0);
    CHECK(dialog != nullptr && dialog->isVisible());
    if (dialog != nullptr) {
      dialog->close();
    }
    drop_closed_windows();
  }
}

// The window grows for the 32-bit controls and comes back to the size it had, whichever
// document it was opened in, and the picker stays in place at the size it has at that depth.
void ui_hdr_color_window_height_follows_the_document_depth() {
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  const ColorWindowSettings color_settings;
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 900);
  const auto set_depth = [&window](int bits) {
    CHECK(run_script(window, QStringLiteral("var doc = app.newDocument(32, 24); doc.convertBitDepth(%1);").arg(bits)));
    QApplication::processEvents();
    QApplication::processEvents();
  };
  set_depth(8);
  auto* canvas = require_canvas(window);
  canvas->set_primary_color(QColor(0x2f, 0x7d, 0xd8));

  QSize plain_size;
  QSize deep_size;
  QRect plain_picker;
  QRect deep_picker;
  int deep_least_width = 0;
  for (const bool opened_deep : {false, true}) {
    set_depth(opened_deep ? 32 : 8);
    QPointer<QDialog> dialog = open_window(window, "foregroundColorButton");
    if (dialog == nullptr) {
      return;
    }
    auto* hdr = dialog->findChild<HdrColorControls*>();
    auto* picker = dialog->findChild<QWidget*>(QStringLiteral("patchyAdvancedColorPicker"));
    auto* content = dialog->findChild<QWidget*>(QStringLiteral("dialogChromeContent"));
    CHECK(hdr != nullptr && picker != nullptr && content != nullptr);
    if (hdr == nullptr || picker == nullptr || content == nullptr) {
      return;
    }
    bool deep = opened_deep;
    for (int step = 0; step < 4; ++step, deep = !deep) {
      if (step > 0) {
        set_depth(deep ? 32 : 8);
      }
      const std::string label = std::string(opened_deep ? "opened at 32 bits" : "opened at 8 bits") + ", step " +
                                std::to_string(step) + (deep ? " (32)" : " (8)");
      print_window(label.c_str(), *dialog);
      CHECK(hdr->isVisibleTo(dialog) == deep);
      const QRect picker_area = in_window(*dialog, *picker);
      auto& expected = deep ? deep_size : plain_size;
      auto& expected_picker = deep ? deep_picker : plain_picker;
      if (expected.isEmpty()) {
        expected = dialog->size();
        expected_picker = picker_area;
      }
      CHECK(dialog->size() == expected);
      CHECK(picker_area == expected_picker);
      if (deep) {
        deep_least_width = dialog->minimumSizeHint().width();
        // Under the picker, inside the chrome's margins, with nothing below.
        const auto area = in_window(*dialog, *hdr);
        CHECK(area.left() == picker_area.left() && area.right() == picker_area.right());
        CHECK(area.top() == picker_area.bottom() + 1 + content->layout()->spacing());
        CHECK(area.bottom() == in_window(*dialog, *content).bottom() - kChromeMargin);
        CHECK(hdr->height() >= hdr->minimumSizeHint().height());
        if (step == 0) {
          hdr->intensity_spin()->setValue(1.7);
          QApplication::processEvents();
          save_widget_artifact("ui_color_window_32_bit", *dialog);
        }
      }
    }
    dialog->close();
    drop_closed_windows();
  }
  // Wider only where the interface font makes the controls need it.
  CHECK(deep_size.width() == std::max(plain_size.width(), deep_least_width) && deep_size.height() > plain_size.height());
  // The controls take none of the picker's room.
  CHECK(deep_picker.topLeft() == plain_picker.topLeft() &&
        deep_picker.width() - plain_picker.width() == deep_size.width() - plain_size.width());
  CHECK(deep_picker.height() >= plain_picker.height());

  // A window the user made taller gives the controls room out of what it has, and gets it back.
  set_depth(8);
  QPointer<QDialog> dialog = open_window(window, "foregroundColorButton");
  if (dialog == nullptr) {
    return;
  }
  const QSize tall(deep_size.width() + 40, deep_size.height() + 60);
  dialog->resize(tall);
  QApplication::processEvents();
  set_depth(32);
  CHECK(dialog->size() == tall);
  set_depth(8);
  CHECK(dialog->size() == tall);
  // Taller than it opens but too short for the controls: it grows, then goes back to that height.
  const QSize between(plain_size.width(), plain_size.height() + 30);
  dialog->resize(between);
  QApplication::processEvents();
  set_depth(32);
  CHECK(dialog->height() >= deep_size.height());
  set_depth(8);
  print_window("30 px taller, after a 32-bit document", *dialog);
  CHECK(dialog->size() == between);
  // Controls that need more width than the window has, as with a wide interface font: it widens
  // for them and goes back.
  auto* hdr = dialog->findChild<HdrColorControls*>();
  CHECK(hdr != nullptr);
  if (hdr != nullptr) {
    const int own_minimum = hdr->minimumWidth();
    hdr->setMinimumWidth(plain_size.width() + 40);
    set_depth(32);
    CHECK(dialog->width() > between.width());
    set_depth(8);
    print_window("after wide 32-bit controls", *dialog);
    CHECK(dialog->size() == between);
    hdr->setMinimumWidth(own_minimum);
  }

  // Enter in the Intensity commits it and presses nothing.
  set_depth(32);
  if (hdr != nullptr) {
    auto* intensity = hdr->intensity_spin();
    intensity->setFocus(Qt::MouseFocusReason);
    intensity->selectAll();
    QTest::keyClicks(intensity, QStringLiteral("1.5"));
    send_key(*intensity, Qt::Key_Return);
    CHECK(std::abs(require_canvas(window)->paint_intensity().foreground - 1.5) < 1e-9);
    CHECK(screen_pick_overlay() == nullptr);
    cancel_screen_pick();
  }
  CHECK(dialog != nullptr && dialog->isVisible());
  if (dialog != nullptr) {
    dialog->close();
  }
  drop_closed_windows();
}

// The Foreground, Background or Text Color window that shows, or null.
QDialog* showing_color_window() {
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->isVisible() && widget->objectName() == QStringLiteral("patchyColorDialog")) {
      return qobject_cast<QDialog*>(widget);
    }
  }
  return nullptr;
}

QString color_window_target() {
  const auto* dialog = showing_color_window();
  return dialog != nullptr ? dialog->property("patchy.colorTarget").toString() : QString();
}

// Window > Foreground Color opens and closes the window a click on the foreground chip opens, from
// the menu or from a key the user gave it, pressed on the canvas or in the window itself (GitHub
// issue 886). The check mark follows the window however it opens or closes.
void ui_foreground_color_command_opens_and_closes_the_window() {
  ColorWindowSettings settings;
  SettingsGroupRestorer hotkeys(QStringLiteral("hotkeys"));
  // The key as Preferences > Hotkeys stores it.
  patchy::ui::app_settings().setValue(QStringLiteral("hotkeys/window.foreground_color"), QStringLiteral("F9"));
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* action = require_action(window, "windowForegroundColorAction");
  const auto* command = window.hotkey_registry().find_command(QStringLiteral("window.foreground_color"));
  CHECK(command != nullptr && command->action == action);
  CHECK(command != nullptr && command->default_shortcuts.isEmpty());
  CHECK(action->text().remove(QLatin1Char('&')) == QStringLiteral("Foreground Color"));
  CHECK(action->menuRole() == QAction::NoRole);
  CHECK(action->shortcuts() == QList<QKeySequence>{QKeySequence(Qt::Key_F9)});

  // A key event for the native window, so it goes where the keyboard focus is and through the
  // shortcut handling a real key press meets.
  const auto press = [](QWidget& top_level, Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QTest::keyClick(top_level.windowHandle(), key, modifiers);
    QApplication::processEvents();
  };
  const auto press_on_canvas = [&](Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    window.activateWindow();
    canvas->setFocus();
    QApplication::processEvents();
    press(window, key, modifiers);
  };
  const auto press_in_window = [&](Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    auto* dialog = showing_color_window();
    CHECK(dialog != nullptr);
    if (dialog != nullptr) {
      CHECK(QApplication::activeWindow() == dialog);
      press(*dialog, key, modifiers);
    }
  };
  const auto click = [&window](const char* button_name) {
    auto* button = window.findChild<QAbstractButton*>(QLatin1String(button_name));
    CHECK(button != nullptr);
    if (button != nullptr) {
      button->click();
    }
    QApplication::processEvents();
  };
  const auto opened = [&] {
    return process_events_until([] { return color_window_target() == QStringLiteral("foreground"); }) &&
           action->isChecked() && action->isEnabled();
  };
  const auto closed = [&] {
    const bool gone = process_events_until([] { return showing_color_window() == nullptr; });
    drop_closed_windows();
    return gone && !action->isChecked();
  };

  CHECK(action->isCheckable() && !action->isChecked() && action->isEnabled());
  CHECK(showing_color_window() == nullptr);

  // From the canvas, then in the window, which has the keyboard; then from the canvas both times.
  press_on_canvas(Qt::Key_F9);
  CHECK(opened());
  process_events_for(30);
  CHECK(QApplication::focusWidget() != nullptr &&
        QApplication::focusWidget()->objectName() == QStringLiteral("patchyColorHtmlEdit"));
  press_in_window(Qt::Key_F9);
  CHECK(closed());
  press_on_canvas(Qt::Key_F9);
  CHECK(opened());
  press_on_canvas(Qt::Key_F9);
  CHECK(closed());

  // With the keyboard in one of its fields. The next open is on the tab and at the place it had.
  press_on_canvas(Qt::Key_F9);
  CHECK(opened());
  QPoint place;
  if (auto* dialog = showing_color_window(); dialog != nullptr) {
    auto* tabs = dialog->findChild<QTabWidget*>();
    CHECK(tabs != nullptr && tabs->count() == 3 && tabs->currentIndex() == 0);
    if (tabs != nullptr) {
      tabs->setCurrentIndex(1);
    }
    process_events_for(30);  // the window has settled where it opens
    dialog->move(dialog->screen()->availableGeometry().topLeft() + QPoint(37, 23));
    QApplication::processEvents();
    place = dialog->pos();
    auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("patchyColorHtmlEdit"));
    CHECK(field != nullptr);
    if (field != nullptr) {
      field->setFocus();
      CHECK(field->hasFocus());
    }
  }
  press_in_window(Qt::Key_F9);
  CHECK(closed());
  press_on_canvas(Qt::Key_F9);
  CHECK(opened());
  if (auto* dialog = showing_color_window(); dialog != nullptr) {
    const auto* tabs = dialog->findChild<QTabWidget*>();
    CHECK(tabs != nullptr && tabs->currentIndex() == 1);
    process_events_for(30);
    CHECK(dialog->pos() == place);
  }

  // Esc and the title bar's X clear the check mark; a chip click sets it and never closes.
  press_in_window(Qt::Key_Escape);
  CHECK(closed());
  click("foregroundColorButton");
  CHECK(opened());
  auto* chip_window = showing_color_window();
  click("foregroundColorButton");
  CHECK(opened());
  CHECK(showing_color_window() == chip_window);
  if (chip_window != nullptr) {
    chip_window->close();
  }
  CHECK(closed());

  // The Background Color window takes its place, and the command takes it back.
  action->trigger();
  CHECK(opened());
  click("backgroundColorButton");
  CHECK(color_window_target() == QStringLiteral("background"));
  CHECK(!action->isChecked() && action->isEnabled());
  drop_closed_windows();
  CHECK(color_window_target() == QStringLiteral("background"));
  action->trigger();
  CHECK(!action->isChecked());  // the window's state, not the pick's own flip
  CHECK(opened());
  drop_closed_windows();
  CHECK(opened());
  action->trigger();
  CHECK(closed());

  // A key that types a character closes the window too, whichever tab it opens on: the picker
  // holds the keyboard then, where the HTML field has it otherwise (GitHub issue 68).
  const QKeySequence typed(Qt::SHIFT | Qt::Key_Y);
  for (const auto& other : window.hotkey_registry().commands()) {
    CHECK(other.action == nullptr || !other.action->shortcuts().contains(typed));
  }
  action->setShortcuts({typed});
  for (int tab = 0; tab < 3; ++tab) {
    patchy::ui::app_settings().setValue(QStringLiteral("colorPanel/lastTab"), tab);
    press_on_canvas(Qt::Key_Y, Qt::ShiftModifier);
    CHECK(opened());
    process_events_for(30);
    auto* focused = QApplication::focusWidget();
    CHECK(focused != nullptr && focused->objectName() == QStringLiteral("patchyAdvancedColorPicker"));
    press_in_window(Qt::Key_Y, Qt::ShiftModifier);
    CHECK(closed());
  }
  action->setShortcuts({QKeySequence(Qt::Key_F9)});

  // The window stays when the last document closes: the command can still close it, and is
  // unavailable from then on until a document opens.
  press_on_canvas(Qt::Key_F9);
  CHECK(opened());
  require_action(window, "fileCloseAllAction")->trigger();
  QApplication::processEvents();
  CHECK(MainWindowTestAccess::session_count(window) == 0);
  CHECK(opened());
  if (auto* dialog = showing_color_window(); dialog != nullptr) {
    press(*dialog, Qt::Key_F9);
  }
  CHECK(closed());
  CHECK(!action->isEnabled());
  press(window, Qt::Key_F9);
  process_events_for(50);
  CHECK(showing_color_window() == nullptr && !action->isChecked());
  window.add_document_session(patchy::Document(64, 48, patchy::PixelFormat::rgba8()), QStringLiteral("Again"));
  QApplication::processEvents();
  CHECK(action->isEnabled() && !action->isChecked());
}

}  // namespace

std::vector<patchy::test::TestCase> color_window_tests() {
  return {
      {"ui_color_window_has_no_button_row", ui_color_window_has_no_button_row},
      {"ui_color_window_enter_commits_the_field_and_presses_nothing",
       ui_color_window_enter_commits_the_field_and_presses_nothing},
      {"ui_hdr_color_window_height_follows_the_document_depth", ui_hdr_color_window_height_follows_the_document_depth},
      {"ui_foreground_color_command_opens_and_closes_the_window",
       ui_foreground_color_command_opens_and_closes_the_window},
  };
}
