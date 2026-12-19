// Script canvas windows (src/ui/script_canvas_window.cpp, docs/scripting.md): the wheel,
// held buttons on moves, fixed and resizable sizes, position, moveTo, onMove and
// rememberPosition (GitHub issues 790, 791, 792), keys that never run Patchy's hotkeys,
// onClose, app.discardChanges, patchy.ui.unattended, and the bundled scripts that use them
// (the games and Patchy Suite Core).
#include "core/document.hpp"
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/script_canvas_window.hpp"
#include "ui/script_engine.hpp"
#include "ui/script_folders.hpp"
#include "ui/ui_test_access.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QScreen>
#include <QSettings>
#include <QTest>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {
using namespace patchy::test::ui;
using namespace patchy::test::ui::scripting_support;

void pump(int ms) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < ms) {
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
  }
}

QDialog* canvas_dialog(patchy::ui::MainWindow& window) {
  return window.findChild<QDialog*>(QStringLiteral("scriptCanvasWindowDialog"));
}

QWidget* canvas_surface(QDialog* dialog) {
  return dialog != nullptr ? dialog->findChild<QWidget*>(QStringLiteral("scriptCanvasSurface")) : nullptr;
}

bool send_wheel(QWidget* target, QPointF position, QPoint angle_delta, QPoint pixel_delta = {}) {
  QWheelEvent event(position, target->mapToGlobal(position), pixel_delta, angle_delta, Qt::NoButton,
                    Qt::NoModifier, Qt::NoScrollPhase, false);
  return QApplication::sendEvent(target, &event);
}

void send_mouse(QWidget* target, QEvent::Type type, QPointF position, Qt::MouseButton button,
                Qt::MouseButtons buttons) {
  QMouseEvent event(type, position, target->mapToGlobal(position), button, buttons, Qt::NoModifier);
  QApplication::sendEvent(target, &event);
}

// Prints the run's console lines that contain `needle` (diagnostics for a failed check).
void print_backlog(patchy::ui::MainWindow& window, const QString& needle) {
  for (const auto& line : window.script_engine_host().message_backlog()) {
    if (line.contains(needle)) {
      std::cerr << "  backlog: " << line.toStdString() << '\n';
    }
  }
}

QString position_key(const QString& script_id, const QString& title) {
  return patchy::ui::script_window_position_key(script_id, title);
}

// The settings key is a persisted identifier: its form never changes.
void ui_script_canvas_window_position_key_is_stable() {
  CHECK(position_key(QStringLiteral("Games/pong.js"), QStringLiteral("Patchy Pong")) ==
        QStringLiteral("scriptWindowPositions/Games%2Fpong.js|Patchy%20Pong"));
  CHECK(position_key(QStringLiteral("a|b"), QStringLiteral("c/d")) ==
        QStringLiteral("scriptWindowPositions/a%7Cb|c%2Fd"));
}

// #790: the wheel reaches onWheel in wheel steps, summed per pass, and is consumed.
void ui_script_canvas_window_wheel_reports_steps() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 160, height: 120, title: 'Wheel'});
    win.onWheel = function (x, y, dx, dy) {
      console.log('wheel=' + x + ',' + y + ',' + dx + ',' + dy + ' ctrl=' + win.isKeyDown('Control'));
    };
    win.onKeyDown = function (key) { console.log('key=' + key); };
  )JS"));
  CHECK(host.run_active());
  auto* surface = canvas_surface(canvas_dialog(window));
  CHECK(surface != nullptr);
  if (surface == nullptr) {
    host.stop_active_run();
    wait_for_run_end(host);
    return;
  }
  CHECK(send_wheel(surface, QPointF(30, 40), QPoint(0, 120)));  // consumed
  pump(80);
  CHECK(backlog_contains(window, QStringLiteral("wheel=30,40,0,1 ctrl=false")));
  // Two half notches in one pass arrive as one call.
  send_wheel(surface, QPointF(50, 60), QPoint(0, 60));
  send_wheel(surface, QPointF(52, 60), QPoint(0, 60));
  pump(80);
  CHECK(backlog_contains(window, QStringLiteral("wheel=52,60,0,1 ctrl=false")));
  CHECK(!backlog_contains(window, QStringLiteral("wheel=50,60")));
  // Sideways and toward the user, with Control held.
  QTest::keyPress(surface, Qt::Key_Control);
  send_wheel(surface, QPointF(10, 10), QPoint(-120, -240));
  pump(80);
  QTest::keyRelease(surface, Qt::Key_Control);
  CHECK(backlog_contains(window, QStringLiteral("wheel=10,10,-1,-2 ctrl=true")));
  // A device that reports only pixels counts 50 per step.
  send_wheel(surface, QPointF(5, 5), QPoint(), QPoint(0, 25));
  pump(80);
  CHECK(backlog_contains(window, QStringLiteral("wheel=5,5,0,0.5 ctrl=false")));
  host.stop_active_run();
  wait_for_run_end(host);
}

// #790 side bug: a move reports every held button as a mask; press and release the one button.
void ui_script_canvas_window_mouse_move_reports_held_buttons() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 160, height: 120, title: 'Mouse'});
    win.onMouseDown = function (x, y, b) { console.log('down=' + x + ',' + y + ',' + b); };
    win.onMouseMove = function (x, y, b) { console.log('move=' + x + ',' + y + ',' + b); };
    win.onMouseUp = function (x, y, b) { console.log('up=' + x + ',' + y + ',' + b); };
  )JS"));
  CHECK(host.run_active());
  auto* surface = canvas_surface(canvas_dialog(window));
  CHECK(surface != nullptr);
  if (surface != nullptr) {
    send_mouse(surface, QEvent::MouseButtonPress, QPointF(10, 10), Qt::LeftButton, Qt::LeftButton);
    send_mouse(surface, QEvent::MouseMove, QPointF(12, 10), Qt::NoButton, Qt::LeftButton);
    send_mouse(surface, QEvent::MouseButtonPress, QPointF(12, 10), Qt::RightButton,
               Qt::LeftButton | Qt::RightButton);
    send_mouse(surface, QEvent::MouseMove, QPointF(14, 11), Qt::NoButton,
               Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    send_mouse(surface, QEvent::MouseButtonRelease, QPointF(14, 11), Qt::LeftButton,
               Qt::RightButton | Qt::MiddleButton);
    send_mouse(surface, QEvent::MouseMove, QPointF(15, 12), Qt::NoButton, Qt::NoButton);
    pump(30);
    CHECK(backlog_contains(window, QStringLiteral("down=10,10,1")));
    CHECK(backlog_contains(window, QStringLiteral("move=12,10,1")));
    CHECK(backlog_contains(window, QStringLiteral("down=12,10,2")));
    CHECK(backlog_contains(window, QStringLiteral("move=14,11,7")));
    CHECK(backlog_contains(window, QStringLiteral("up=14,11,1")));
    CHECK(backlog_contains(window, QStringLiteral("move=15,12,0")));
  }
  host.stop_active_run();
  wait_for_run_end(host);
}

// #791: without resizable the window is exactly the surface and cannot be resized.
void ui_script_canvas_window_is_fixed_size_by_default() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 120, height: 90, title: 'Fixed'});
    console.log('resizable=' + win.resizable);
    win.onResize = function (w, h) { console.log('resize=' + w + ',' + h); };
  )JS"));
  CHECK(host.run_active());
  auto* dialog = canvas_dialog(window);
  auto* surface = canvas_surface(dialog);
  CHECK(surface != nullptr);
  if (surface != nullptr) {
    pump(30);
    CHECK(dialog->minimumSize() == dialog->maximumSize());
    CHECK(surface->size() == QSize(120, 90));
    const QSize before = dialog->size();
    dialog->resize(before + QSize(200, 150));
    pump(60);
    CHECK(dialog->size() == before);
    CHECK(surface->size() == QSize(120, 90));
    CHECK(backlog_contains(window, QStringLiteral("resizable=false")));
    CHECK(!backlog_contains(window, QStringLiteral("resize=")));
  }
  host.stop_active_run();
  wait_for_run_end(host);
}

// #791: a resizable surface follows the window, keeps its old pixels at the top left, and
// onResize reports each settled size (never below the minimum).
void ui_script_canvas_window_resizable_follows_window() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 160, height: 120, title: 'Sizes', resizable: true});
    win.graphics.fillRect(0, 0, 10, 10, '#ff0000');
    win.present();
    win.onResize = function (w, h) { console.log('resize=' + w + ',' + h + ' size=' + win.width + 'x' + win.height); };
  )JS"));
  CHECK(host.run_active());
  auto* dialog = canvas_dialog(window);
  auto* surface = canvas_surface(dialog);
  CHECK(surface != nullptr);
  if (surface != nullptr) {
    pump(50);
    CHECK(surface->size() == QSize(160, 120));
    CHECK(!backlog_contains(window, QStringLiteral("resize=")));  // not at creation
    dialog->resize(300, 200);
    pump(80);
    CHECK(surface->size() == QSize(300, 200));
    CHECK(backlog_contains(window, QStringLiteral("resize=300,200 size=300x200")));
    const QImage image = host.active_canvas_window_image();
    CHECK(image.size() == QSize(300, 200));
    CHECK(image.pixelColor(5, 5) == QColor(0xff, 0, 0));
    CHECK(image.pixelColor(250, 150) == QColor(0, 0, 0));
    dialog->resize(20, 20);
    pump(80);
    CHECK(backlog_contains(window, QStringLiteral("resize=64,64 size=64x64")));
  }
  host.stop_active_run();
  wait_for_run_end(host);
}

// #792: x/y place the window, moveTo and a user move report through onMove, and a
// position off every screen comes back onto one.
void ui_script_canvas_window_position_and_move() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* screen = QGuiApplication::primaryScreen();
  CHECK(screen != nullptr);
  if (screen == nullptr) {
    return;
  }
  const QRect available = screen->availableGeometry();
  const QPoint start = available.topLeft() + QPoint(50, 40);
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 120, height: 90, title: 'Place', x: %1, y: %2});
    console.log('created=' + win.x + ',' + win.y + ' screen=' + win.screen + '.');
    win.onMove = function (x, y) { console.log('moved=' + x + ',' + y + ' read=' + win.x + ',' + win.y); };
    // Clicks drive the script (letter keys are tool shortcuts): left moves, right goes off screen.
    win.onMouseDown = function (x, y, b) {
      if (b === 1) { win.moveTo(%3, %4); }
      if (b === 2) { win.moveTo(-50000, -50000); }
    };
  )JS")
                                           .arg(start.x())
                                           .arg(start.y())
                                           .arg(available.left() + 100)
                                           .arg(available.top() + 70));
  CHECK(host.run_active());
  auto* dialog = canvas_dialog(window);
  auto* surface = canvas_surface(dialog);
  CHECK(surface != nullptr);
  if (surface != nullptr) {
    pump(50);
    // The screen's name (the offscreen test platform's screen has an empty one).
    const QString screen_name = dialog->screen() != nullptr ? dialog->screen()->name() : QString();
    print_backlog(window, QStringLiteral("created="));
    CHECK(backlog_contains(
        window, QStringLiteral("created=%1,%2 screen=%3.").arg(start.x()).arg(start.y()).arg(screen_name)));
    CHECK(dialog->pos() == start);
    CHECK(!backlog_contains(window, QStringLiteral("moved=")));  // the placement is not a move
    send_mouse(surface, QEvent::MouseButtonPress, QPointF(5, 5), Qt::LeftButton, Qt::LeftButton);
    pump(80);
    const QPoint moved = available.topLeft() + QPoint(100, 70);
    CHECK(backlog_contains(window, QStringLiteral("moved=%1,%2 read=%1,%2").arg(moved.x()).arg(moved.y())));
    // A user drag: several moves in one pass report once, at the end.
    dialog->move(available.topLeft() + QPoint(150, 100));
    dialog->move(available.topLeft() + QPoint(160, 110));
    pump(80);
    CHECK(backlog_contains(window, QStringLiteral("moved=%1,%2")
                                       .arg(available.left() + 160)
                                       .arg(available.top() + 110)));
    CHECK(!backlog_contains(window, QStringLiteral("moved=%1,%2")
                                        .arg(available.left() + 150)
                                        .arg(available.top() + 100)));
    send_mouse(surface, QEvent::MouseButtonPress, QPointF(5, 5), Qt::RightButton, Qt::RightButton);
    pump(80);
    CHECK(available.contains(dialog->frameGeometry().topLeft()));
    CHECK(backlog_contains(window, QStringLiteral("moved=%1,%2").arg(dialog->x()).arg(dialog->y())));
  }
  host.stop_active_run();
  wait_for_run_end(host);
}

void run_remembering_script(patchy::ui::MainWindow& window, const QString& options, const QString& keys = {}) {
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 120, height: 90, title: 'Remember', rememberPosition: true%1});
    console.log('opened=' + win.x + ',' + win.y);
    win.onMouseDown = function (x, y, b) { if (b === 1) { win.moveTo(%2); } if (b === 2) { win.close(); } };
  )JS")
                                           .arg(options, keys.isEmpty() ? QStringLiteral("0, 0") : keys));
  CHECK(host.run_active());
  auto* surface = canvas_surface(canvas_dialog(window));
  CHECK(surface != nullptr);
  pump(50);
  if (surface != nullptr) {
    if (!keys.isEmpty()) {
      send_mouse(surface, QEvent::MouseButtonPress, QPointF(5, 5), Qt::LeftButton, Qt::LeftButton);
      pump(50);
    }
    send_mouse(surface, QEvent::MouseButtonPress, QPointF(5, 5), Qt::RightButton, Qt::RightButton);
  }
  wait_for_run_end(host);
  print_backlog(window, QStringLiteral("opened="));
  print_backlog(window, QStringLiteral("rror"));
  CHECK(!host.run_active());
}

// #792: rememberPosition reopens where the window was closed, per script and title, and a
// remembered spot no screen shows any more falls back to x/y.
void ui_script_canvas_window_remembers_position() {
  auto* screen = QGuiApplication::primaryScreen();
  CHECK(screen != nullptr);
  if (screen == nullptr) {
    return;
  }
  const QRect available = screen->availableGeometry();
  // start_script runs with the name "test-script" and no file.
  const QString key = position_key(QStringLiteral("test-script"), QStringLiteral("Remember"));
  patchy::ui::app_settings().remove(key);
  {
    patchy::ui::MainWindow window;
    show_window(window);
    const QPoint target = available.topLeft() + QPoint(140, 110);
    run_remembering_script(window, QStringLiteral(", x: %1, y: %2").arg(available.left() + 60).arg(available.top() + 50),
                           QStringLiteral("%1, %2").arg(target.x()).arg(target.y()));
    CHECK(backlog_contains(window, QStringLiteral("opened=%1,%2").arg(available.left() + 60).arg(available.top() + 50)));
    CHECK(patchy::ui::app_settings().value(key).toPoint() == target);
    // Reopened: the remembered position wins over x/y.
    run_remembering_script(window, QStringLiteral(", x: %1, y: %2").arg(available.left() + 10).arg(available.top() + 10));
    CHECK(backlog_contains(window, QStringLiteral("opened=%1,%2").arg(target.x()).arg(target.y())));
    // A position on a monitor that is gone: x/y apply instead.
    patchy::ui::app_settings().setValue(key, QPoint(available.right() + 50000, available.bottom() + 50000));
    run_remembering_script(window, QStringLiteral(", x: %1, y: %2").arg(available.left() + 30).arg(available.top() + 20));
    CHECK(backlog_contains(window, QStringLiteral("opened=%1,%2").arg(available.left() + 30).arg(available.top() + 20)));
  }
  patchy::ui::app_settings().remove(key);
}

// The bundled games still run: Pong uses the new options (resizable, remembered under its
// path below the scripts folder), Breakout's control pad keeps a fixed window.
void ui_script_canvas_window_bundled_games_run() {
  const QString pong_key = position_key(QStringLiteral("Games/pong.js"), QStringLiteral("Patchy Pong"));
  patchy::ui::app_settings().remove(pong_key);
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto& host = window.script_engine_host();
    CHECK(host.run_file(QDir(patchy::ui::MainWindow::bundled_scripts_directory())
                            .filePath(QStringLiteral("Games/pong.js"))));
    CHECK(host.run_active());
    auto* dialog = canvas_dialog(window);
    auto* surface = canvas_surface(dialog);
    CHECK(surface != nullptr);
    if (surface != nullptr) {
      pump(150);
      CHECK(dialog->minimumSize() != dialog->maximumSize());
      CHECK(surface->size() == QSize(640, 400));
      dialog->resize(500, 300);
      send_wheel(surface, QPointF(100, 100), QPoint(0, -120));
      pump(150);
      CHECK(surface->size() == QSize(500, 300));
      CHECK(host.active_canvas_window_image().size() == QSize(500, 300));
      save_widget_artifact("script_canvas_window_pong_resized", *dialog);
      dialog->close();
    }
    wait_for_run_end(host);
    CHECK(!host.run_active());
    CHECK(!host.last_run_had_error());
    CHECK(patchy::ui::app_settings().contains(pong_key));
  }
  patchy::ui::app_settings().remove(pong_key);
  {
    patchy::ui::MainWindow window;
    show_window(window);
    auto& host = window.script_engine_host();
    CHECK(host.run_file(QDir(patchy::ui::MainWindow::bundled_scripts_directory())
                            .filePath(QStringLiteral("Games/breakout.js"))));
    CHECK(host.run_active());
    auto* dialog = canvas_dialog(window);
    auto* surface = canvas_surface(dialog);
    CHECK(surface != nullptr);
    if (surface != nullptr) {
      pump(150);
      CHECK(dialog->minimumSize() == dialog->maximumSize());
      CHECK(surface->size() == QSize(260, 96));
    }
    host.stop_active_run();
    wait_for_run_end(host);
    CHECK(!host.run_active());
    CHECK(!host.last_run_had_error());
  }
}

using patchy::ui::MainWindowTestAccess;

// The first byte (red) of the top-left pixel of the layer named `name`, or -1.
int layer_red(patchy::ui::MainWindow& window, const char* name) {
  const auto* layer = layer_named(MainWindowTestAccess::document(window), name);
  if (layer == nullptr || std::as_const(*layer).pixels().empty()) {
    return -1;
  }
  return std::as_const(*layer).pixels().data()[0];
}

// A document with a red layer "Red" on top, made by a finished script run (one History state).
void open_document_with_red_layer(patchy::ui::MainWindow& window) {
  MainWindowTestAccess::create_document(window, 64, 48);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var red = doc.addLayer('Red');
    red.fill('#ff0000');
    doc.activeLayer = red;
  )JS")));
  CHECK(layer_red(window, "Red") == 255);
}

// local-091: every main window hotkey is an application shortcut, so Delete in a script
// window ran Edit > Clear on the document behind it, Tab hid the panels and P picked the Pen
// tool. Plain and Shift keys now reach the script's onKeyDown and never a hotkey.
void ui_script_canvas_window_keys_never_run_hotkeys() {
  patchy::ui::MainWindow window;
  show_window(window);
  open_document_with_red_layer(window);
  auto* canvas = MainWindowTestAccess::canvas(window);
  CHECK(canvas != nullptr);
  if (canvas == nullptr) {
    return;
  }
  canvas->set_tool(patchy::ui::CanvasTool::Move);
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto label = MainWindowTestAccess::current_history_label(window);
  CHECK(!window.panels_hidden());
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 160, height: 120, title: 'Keys'});
    win.onKeyDown = function (key) { console.log('down=' + key); };
    win.onKeyUp = function (key) { console.log('up=' + key); };
  )JS"));
  CHECK(host.run_active());
  auto* dialog = canvas_dialog(window);
  auto* surface = canvas_surface(dialog);
  CHECK(surface != nullptr);
  if (surface == nullptr) {
    host.stop_active_run();
    wait_for_run_end(host);
    return;
  }
  QTest::keyClick(surface, Qt::Key_Delete);
  QTest::keyClick(surface, Qt::Key_Tab);
  QTest::keyClick(surface, Qt::Key_P);
  QTest::keyClick(surface, Qt::Key_P, Qt::ShiftModifier);
  pump(80);
  CHECK(backlog_contains(window, QStringLiteral("down=Del")));
  CHECK(backlog_contains(window, QStringLiteral("up=Del")));
  CHECK(backlog_contains(window, QStringLiteral("down=Tab")));
  CHECK(backlog_contains(window, QStringLiteral("down=P")));
  CHECK(layer_red(window, "Red") == 255);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(MainWindowTestAccess::current_history_label(window) == label);
  CHECK(!window.panels_hidden());
  CHECK(canvas->tool() == patchy::ui::CanvasTool::Move);
  if (!backlog_contains(window, QStringLiteral("down=Del"))) {
    print_backlog(window, QStringLiteral("down="));
  }
  dialog->close();
  wait_for_run_end(host);
  CHECK(!host.last_run_had_error());
}

// local-092: onClose runs after the title-bar X and after close() from script code, before the
// run ends, and can still edit the document: here it removes the run's helper layer.
void ui_script_canvas_window_on_close_cleans_up() {
  patchy::ui::MainWindow window;
  show_window(window);
  MainWindowTestAccess::create_document(window, 64, 48);
  const auto layers_before = MainWindowTestAccess::document(window).layers().size();
  const QString script = QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var helper = doc.addLayer('(helper)');
    var win = patchy.ui.createCanvas({width: 120, height: 80, title: 'Close'});
    win.onClose = function () {
      console.log('onClose ran');
      helper.remove();
    };
    if (patchy.args.selfClose === 'yes') {
      setTimeout(function () { win.close(); console.log('after close()'); }, 30);
    }
  )JS");
  // The title-bar X (QDialog::close from outside script code).
  {
    auto& host = start_script(window, script);
    CHECK(host.run_active());
    auto* dialog = canvas_dialog(window);
    CHECK(dialog != nullptr);
    CHECK(layer_named(MainWindowTestAccess::document(window), "(helper)") != nullptr);
    if (dialog != nullptr) {
      dialog->close();
    }
    wait_for_run_end(host);
    CHECK(!host.run_active());
    CHECK(!host.last_run_had_error());
    CHECK(backlog_contains(window, QStringLiteral("onClose ran")));
    CHECK(layer_named(MainWindowTestAccess::document(window), "(helper)") == nullptr);
    CHECK(MainWindowTestAccess::document(window).layers().size() == layers_before);
  }
  // close() inside a timer callback: onClose waits until that callback has returned.
  {
    auto& host = window.script_engine_host();
    patchy::ui::ScriptEngineHost::RunOptions options;
    options.name = QStringLiteral("test-script");
    options.args = {QStringLiteral("selfClose=yes")};
    (void)host.run_source(script, std::move(options));
    wait_for_run_end(host);
    CHECK(!host.run_active());
    CHECK(!host.last_run_had_error());
    const auto backlog = window.script_engine_host().message_backlog();
    const auto last_line_with = [&backlog](const QString& needle) {
      for (auto i = backlog.size() - 1; i >= 0; --i) {
        if (backlog.at(i).contains(needle)) {
          return i;
        }
      }
      return qsizetype{-1};
    };
    const auto after_close = last_line_with(QStringLiteral("after close()"));
    const auto closed = last_line_with(QStringLiteral("onClose ran"));
    CHECK(after_close >= 0);
    CHECK(closed > after_close);
    CHECK(layer_named(MainWindowTestAccess::document(window), "(helper)") == nullptr);
    CHECK(MainWindowTestAccess::document(window).layers().size() == layers_before);
  }
}

// local-093: app.discardChanges() rolls the run's edits back with no "Script" History state and
// the saved document unmodified again; a later edit in the run makes a fresh state, and edits
// made with undo off cannot be rolled back.
void ui_script_discard_changes_leaves_no_history_state() {
  patchy::ui::MainWindow window;
  show_window(window);
  open_document_with_red_layer(window);
  MainWindowTestAccess::mark_active_session_saved(window);
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto label = MainWindowTestAccess::current_history_label(window);
  const auto layers_before = MainWindowTestAccess::document(window).layers().size();
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    doc.activeLayer.fill('#0000ff');
    doc.addLayer('(preview)').fill('#00ff00');
    console.log('layers=' + doc.layers.length);
    console.log('discard=' + app.discardChanges());
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("discard=true")));
  CHECK(layer_red(window, "Red") == 255);
  CHECK(layer_named(MainWindowTestAccess::document(window), "(preview)") == nullptr);
  CHECK(MainWindowTestAccess::document(window).layers().size() == layers_before);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
  CHECK(MainWindowTestAccess::active_session_redo_depth(window) == 0);
  CHECK(MainWindowTestAccess::current_history_label(window) == label);
  CHECK(!MainWindowTestAccess::active_session_is_modified(window));
  // An edit after the discard is the run's one History state again.
  CHECK(run_script(window, QStringLiteral(R"JS(
    var doc = app.activeDocument;
    doc.activeLayer.fill('#0000ff');
    app.discardChanges();
    doc.activeLayer.fill('#000000');
  )JS")));
  CHECK(layer_red(window, "Red") == 0);
  CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
  CHECK(MainWindowTestAccess::current_history_label(window) == QStringLiteral("Script: test-script"));
  CHECK(MainWindowTestAccess::active_session_is_modified(window));
  // With undo off nothing was recorded, so the edit stays.
  CHECK(run_script(window, QStringLiteral(R"JS(
    app.undoEnabled = false;
    app.activeDocument.activeLayer.fill('#ff0000');
    console.log('unrecorded=' + app.discardChanges());
  )JS")));
  CHECK(backlog_contains(window, QStringLiteral("unrecorded=false")));
  CHECK(layer_red(window, "Red") == 255);
}

// Index of the first console line containing `needle` from `from` on, or -1.
qsizetype backlog_index(patchy::ui::MainWindow& window, const QString& needle, qsizetype from = 0) {
  const auto backlog = window.script_engine_host().message_backlog();
  for (auto i = from; i < backlog.size(); ++i) {
    if (backlog.at(i).contains(needle)) {
      return i;
    }
  }
  return -1;
}

// local-099: a key or click that reaches the window while script code is on the stack (here
// onKeyDown("B") pumping events through patchy.ui.present) used to be dropped. It now arrives
// once that code returns, in order, with queued moves coalesced to the latest; isKeyDown sees
// the key at once; and input queued when the window closes never runs.
void ui_script_canvas_window_input_waits_for_busy_script() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& host = start_script(window, QStringLiteral(R"JS(
    var win = patchy.ui.createCanvas({width: 160, height: 120, title: 'Busy'});
    win.onKeyDown = function (key) {
      console.log('down=' + key);
      if (key === 'B' || key === 'C') {
        patchy.ui.present(300);
        console.log('busy done ' + key + ' held=' + win.isKeyDown('X'));
        if (key === 'C') {
          win.close();
        }
      }
    };
    win.onKeyUp = function (key) { console.log('up=' + key); };
    win.onMouseDown = function (x, y, b) { console.log('mdown=' + x + ',' + y + ',' + b); };
    win.onMouseMove = function (x, y, b) { console.log('move=' + x + ',' + y + ',' + b); };
    win.onMouseUp = function (x, y, b) { console.log('mup=' + x + ',' + y + ',' + b); };
    win.onClose = function () { console.log('closed'); };
  )JS"));
  CHECK(host.run_active());
  auto* dialog = canvas_dialog(window);
  auto* surface = canvas_surface(dialog);
  CHECK(surface != nullptr);
  if (surface == nullptr) {
    host.stop_active_run();
    wait_for_run_end(host);
    return;
  }
  // Input sent from inside the busy callback's pump.
  QTimer::singleShot(60, surface, [surface] {
    QTest::keyPress(surface, Qt::Key_X);
    send_mouse(surface, QEvent::MouseButtonPress, QPointF(10, 10), Qt::LeftButton, Qt::LeftButton);
    send_mouse(surface, QEvent::MouseMove, QPointF(11, 10), Qt::NoButton, Qt::LeftButton);
    send_mouse(surface, QEvent::MouseMove, QPointF(12, 10), Qt::NoButton, Qt::LeftButton);
    send_mouse(surface, QEvent::MouseButtonRelease, QPointF(12, 10), Qt::LeftButton, Qt::NoButton);
    QTest::keyPress(surface, Qt::Key_Return);
  });
  QTest::keyPress(surface, Qt::Key_B);  // returns once onKeyDown("B") has
  QTest::keyRelease(surface, Qt::Key_B);
  QTest::keyRelease(surface, Qt::Key_X);
  pump(150);
  const auto busy = backlog_index(window, QStringLiteral("busy done B held=true"));
  CHECK(busy >= 0);
  qsizetype at = busy;
  for (const auto* expected : {"down=X", "mdown=10,10,1", "move=12,10,1", "mup=12,10,1", "down=Return", "up=B",
                               "up=X"}) {
    const auto next = backlog_index(window, QString::fromLatin1(expected), std::max<qsizetype>(at, 0));
    if (next < 0 || next <= at) {
      std::cerr << "  missing or out of order after the busy callback: " << expected << '\n';
      print_backlog(window, QStringLiteral("="));
    }
    CHECK(next > at);
    at = next;
  }
  CHECK(!backlog_contains(window, QStringLiteral("move=11,10")));  // coalesced
  CHECK(host.run_active());

  // A key queued while the window closes from the same busy callback never runs.
  QTimer::singleShot(60, surface, [surface] { QTest::keyClick(surface, Qt::Key_Z); });
  QTest::keyClick(surface, Qt::Key_C);
  wait_for_run_end(host);
  CHECK(!host.run_active());
  CHECK(!host.last_run_had_error());
  CHECK(backlog_contains(window, QStringLiteral("busy done C")));
  CHECK(backlog_contains(window, QStringLiteral("closed")));
  CHECK(!backlog_contains(window, QStringLiteral("down=Z")));
}

bool has_layer_containing(patchy::ui::MainWindow& window, const QString& part) {
  for (const auto& layer : MainWindowTestAccess::document(window).layers()) {
    if (QString::fromStdString(layer.name()).contains(part)) {
      return true;
    }
  }
  return false;
}

// True once a layer whose name contains `part` exists, pumping up to `timeout_ms`.
bool wait_for_layer_containing(patchy::ui::MainWindow& window, const QString& part, int timeout_ms) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeout_ms) {
    if (has_layer_containing(window, part)) {
      return true;
    }
    pump(20);
  }
  return false;
}

// local-097: Patchy Suite Core (Mike Bertrand's suite, bundled in Effects) carries the bundled
// script directives and icon, ends at once in an unattended run (patchy.ui.unattended), and its
// window's X and its Cancel leave the document as before: no preview layers, no History state,
// not modified.
void ui_script_ui_unattended_and_suite_core_finishes() {
  const auto path = QDir(patchy::ui::MainWindow::bundled_scripts_directory())
                        .filePath(QStringLiteral("Effects/patchy-suite-core.js"));
  const auto meta = patchy::ui::read_script_metadata(path);
  CHECK(meta.name == QStringLiteral("Patchy Suite Core"));
  CHECK(meta.author == QStringLiteral("Mike Bertrand"));
  CHECK(!meta.description.isEmpty());
  CHECK(meta.opens_window);
  CHECK(meta.hotkey.isEmpty());  // bundled scripts never ship a shortcut
  const QImage icon(QDir(patchy::ui::MainWindow::bundled_scripts_directory())
                        .filePath(QStringLiteral("Effects/patchy-suite-core.png")));
  CHECK(icon.size() == QSize(128, 128));

  patchy::ui::MainWindow window;
  show_window(window);
  open_document_with_red_layer(window);
  MainWindowTestAccess::mark_active_session_saved(window);
  const auto depth = MainWindowTestAccess::active_session_undo_depth(window);
  const auto label = MainWindowTestAccess::current_history_label(window);
  const auto layers_before = MainWindowTestAccess::document(window).layers().size();
  const auto sessions_before = MainWindowTestAccess::session_count(window);
  auto& host = window.script_engine_host();
  const auto unchanged = [&] {
    CHECK(!has_layer_containing(window, QStringLiteral("(preview)")));
    CHECK(!has_layer_containing(window, QStringLiteral("(helper)")));
    CHECK(MainWindowTestAccess::document(window).layers().size() == layers_before);
    CHECK(MainWindowTestAccess::session_count(window) == sessions_before);
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth);
    CHECK(MainWindowTestAccess::current_history_label(window) == label);
    CHECK(!MainWindowTestAccess::active_session_is_modified(window));
    CHECK(layer_red(window, "Red") == 255);
  };

  CHECK(run_script(window, QStringLiteral("console.log('unattended=' + patchy.ui.unattended);")));
  CHECK(backlog_contains(window, QStringLiteral("unattended=false")));

  // Unattended (--run-script): ends at once and applies nothing.
  CHECK(host.run_file(path, {}, /*unattended=*/true));
  wait_for_run_end(host);
  CHECK(!host.run_active());
  CHECK(!host.last_run_had_error());
  if (host.last_run_had_error()) {
    print_backlog(window, QStringLiteral("rror"));
  }
  CHECK(canvas_dialog(window) == nullptr || !canvas_dialog(window)->isVisible());
  CHECK(backlog_contains(window, QStringLiteral("an unattended run applies nothing")));
  unchanged();

  // The window's X, and then Cancel (Escape), after Shadows & Highlights (key 3) made its layers.
  for (const bool use_escape : {false, true}) {
    CHECK(host.run_file(path));
    CHECK(host.run_active());
    auto* dialog = canvas_dialog(window);
    auto* surface = canvas_surface(dialog);
    CHECK(surface != nullptr);
    if (surface == nullptr) {
      host.stop_active_run();
      wait_for_run_end(host);
      return;
    }
    pump(100);
    QTest::keyClick(surface, Qt::Key_3);
    CHECK(wait_for_layer_containing(window, QStringLiteral("(preview)"), 10000));
    CHECK(MainWindowTestAccess::active_session_undo_depth(window) == depth + 1);
    if (use_escape) {
      QTest::keyClick(surface, Qt::Key_Escape);
    } else {
      dialog->close();
    }
    wait_for_run_end(host);
    CHECK(!host.run_active());
    CHECK(!host.last_run_had_error());
    if (host.last_run_had_error()) {
      print_backlog(window, QStringLiteral("rror"));
    }
    unchanged();
  }
}

}  // namespace

std::vector<patchy::test::TestCase> script_canvas_window_tests() {
  return {
      {"ui_script_canvas_window_position_key_is_stable", ui_script_canvas_window_position_key_is_stable},
      {"ui_script_canvas_window_wheel_reports_steps", ui_script_canvas_window_wheel_reports_steps},
      {"ui_script_canvas_window_mouse_move_reports_held_buttons",
       ui_script_canvas_window_mouse_move_reports_held_buttons},
      {"ui_script_canvas_window_is_fixed_size_by_default", ui_script_canvas_window_is_fixed_size_by_default},
      {"ui_script_canvas_window_resizable_follows_window", ui_script_canvas_window_resizable_follows_window},
      {"ui_script_canvas_window_position_and_move", ui_script_canvas_window_position_and_move},
      {"ui_script_canvas_window_remembers_position", ui_script_canvas_window_remembers_position},
      {"ui_script_canvas_window_bundled_games_run", ui_script_canvas_window_bundled_games_run},
      {"ui_script_canvas_window_keys_never_run_hotkeys", ui_script_canvas_window_keys_never_run_hotkeys},
      {"ui_script_canvas_window_on_close_cleans_up", ui_script_canvas_window_on_close_cleans_up},
      {"ui_script_canvas_window_input_waits_for_busy_script", ui_script_canvas_window_input_waits_for_busy_script},
    {"ui_script_discard_changes_leaves_no_history_state", ui_script_discard_changes_leaves_no_history_state},
      {"ui_script_ui_unattended_and_suite_core_finishes", ui_script_ui_unattended_and_suite_core_finishes},
  };
}
