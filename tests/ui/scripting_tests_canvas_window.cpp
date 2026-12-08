// Script canvas windows (src/ui/script_canvas_window.cpp, docs/scripting.md): the wheel,
// held buttons on moves, fixed and resizable sizes, position, moveTo, onMove and
// rememberPosition (GitHub issues 790, 791, 792), and the bundled games that use them.
#include "scripting_test_support.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"
#include "ui/script_canvas_window.hpp"
#include "ui/script_engine.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QScreen>
#include <QSettings>
#include <QTest>
#include <QWheelEvent>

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
  };
}
