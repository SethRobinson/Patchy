#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHash>
#include <QTextBrowser>
#include <QSizeGrip>
#include <QFont>
#include <QLocale>
#include <QTextBlock>
#include <QFontMetricsF>
#include <QTextList>
#include <QTextDocument>
#include <QTextFragment>
#include <memory>
#include <QScrollBar>
#include <QSettings>
#include <QWindow>
#include <QCursor>
#include <QApplicationStateChangeEvent>
#include <QScopeGuard>


#include "ui/recent_file_list.hpp"
#include "ui/blocked_window_cursor.hpp"
#include "ui/spin_box_edit_field_fix.hpp"
#include "ui/wayland_pointer_cursor.hpp"
#include "ui/wayland_popup_anchor.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/missing_fonts_dialog.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/localization.hpp"
#include "ui/app_style.hpp"
#include "ui/theme_file.hpp"
#include "ui/theme_palette.hpp"
#include "ui/app_settings.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/background_workers.hpp"
#include "ui/update_available_dialog.hpp"
#include "ui/update_checker.hpp"
#include "ui/update_installer.hpp"
#include "ui/splash_dialog.hpp"
#include "ui/connector_freshness.hpp"
#include "ui/ai_control_paths.hpp"
#include "ui/appimage_environment.hpp"
#include "ui/mcp_attachment.hpp"
#include "ui/qt_paths.hpp"
#include "ui/dialog_utils.hpp"
#include "unicode_path_names.hpp"
#include "test_harness.hpp"
#include <patchy_version.hpp>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QCollator>
#include <QAbstractItemView>
#include <QComboBox>
#include <QPainter>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QStyleFactory>
#include <QTime>
#include <QTimeZone>
#include <QDialog>
#include <QDragEnterEvent>
#include <QEnterEvent>
#include <QMimeData>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QImage>
#include <QKeyEvent>
#include <QStackedWidget>
#include <QTabWidget>
#include <QLabel>
#include <QPixmap>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QLibraryInfo>
#include <QVersionNumber>
#include <QList>
#include <QAction>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QSizeGrip>
#include <QMenu>
#include <QMouseEvent>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QIODevice>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QStringList>
#include <QDateTime>
#include <QScrollArea>
#include <QPainter>
#include <QToolBar>
#include <QToolButton>
#include <QSizePolicy>
#include <QSpinBox>
#include <QValidator>
#include <QStyle>
#include <QTest>
#include <QTimer>
#include <QAbstractButton>
#include <QUrl>
#include <QVariant>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <array>
#include <cstdint>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <initializer_list>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <map>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include "app_shell_test_support.hpp"

namespace {
using namespace patchy::test::ui::app_shell_support;

struct GuiScaleDialogRun {
  bool saw_dialog{false};
  bool dismissed_message{false};
  int entry_percent{0};
  QString entry_text;
};

// How drive_preferences_gui_scale enters its value: picked from the preset list, or typed.
enum class GuiScaleInput { pick, type };

// An APPDIR that contains this test binary, as the AppImage mount contains patchy.
QByteArray appdir_containing_this_binary();

// One wheel notch down, delivered as the window system delivers it. Qt hands only a
// spontaneous wheel on to the parent widgets (and gives WheelFocus widgets the focus first),
// and sendEvent clears that flag, so this goes through notify() the way QTest's key and
// mouse helpers do.
void send_wheel_notch_down(QWidget& target);

// Opens Preferences, records what the interface-scale combo shows on entry, optionally
// picks or types `percent`, and accepts. A changed scale raises a modal restart/reload
// notice that has to be dismissed before the dialog can finish closing.
GuiScaleDialogRun drive_preferences_gui_scale(patchy::ui::MainWindow& window,
                                              std::optional<int> percent,
                                              GuiScaleInput input = GuiScaleInput::type);

// Drives the Preferences color-scheme combo and returns the dialog result, so the
// persist and cancel tests differ only in how they leave the dialog.
int choose_preferences_color_scheme(patchy::ui::MainWindow& window, const QString& token,
                                    bool accept);

QByteArray appdir_containing_this_binary() {
  auto dir = QDir(QCoreApplication::applicationDirPath());
  dir.cdUp();
  return dir.absolutePath().toUtf8();
}

void send_wheel_notch_down(QWidget& target) {
  const QPointF center(target.width() / 2.0, target.height() / 2.0);
  QWheelEvent wheel(center, target.mapToGlobal(center), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false);
  QSpontaneKeyEvent::setSpontaneous(&wheel);
  qApp->notify(&target, &wheel);
}

GuiScaleDialogRun drive_preferences_gui_scale(patchy::ui::MainWindow& window,
                                              std::optional<int> percent, GuiScaleInput input) {
  GuiScaleDialogRun run;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* spin = dialog->findChild<QSpinBox*>(QStringLiteral("preferencesGuiScaleSpin"));
    auto* presets = dialog->findChild<QToolButton*>(QStringLiteral("preferencesGuiScalePresetsButton"));
    auto* edit = spin != nullptr ? spin->findChild<QLineEdit*>() : nullptr;
    CHECK(spin != nullptr);
    CHECK(presets != nullptr && presets->menu() != nullptr);
    CHECK(edit != nullptr);
    if (spin == nullptr || presets == nullptr || presets->menu() == nullptr || edit == nullptr) {
      dialog->reject();
      return;
    }
    run.entry_text = spin->text();
    run.entry_percent = spin->value();
    run.saw_dialog = true;
    if (percent.has_value()) {
      if (input == GuiScaleInput::pick) {
        QAction* preset = nullptr;
        for (auto* action : presets->menu()->actions()) {
          if (action->data().toInt() == *percent) {
            preset = action;
          }
        }
        CHECK(preset != nullptr);
        if (preset != nullptr) {
          preset->trigger();
        }
        CHECK(spin->value() == *percent);
      } else {
        // Typed the way a user enters an odd value, without the percent sign.
        edit->selectAll();
        QTest::keyClicks(edit, QString::number(*percent));
        CHECK(QString(edit->text()).remove(QLatin1Char('%')).trimmed() == QString::number(*percent));
      }
      QTimer::singleShot(0, guarded([&] {
        auto* message = qobject_cast<QMessageBox*>(
            find_top_level_dialog(QStringLiteral("preferencesInterfaceScaleMessageBox")));
        CHECK(message != nullptr);
        if (message != nullptr) {
          message->accept();
          run.dismissed_message = true;
        }
      }));
    }
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  return run;
}

int choose_preferences_color_scheme(patchy::ui::MainWindow& window, const QString& token,
                                    bool accept) {
  bool saw_dialog = false;
  int result = QDialog::Rejected;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    CHECK(select_preferences_theme(*dialog, token));
    saw_dialog = true;
    result = accept ? QDialog::Accepted : QDialog::Rejected;
    if (accept) {
      dialog->accept();
    } else {
      dialog->reject();
    }
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  return result;
}

// Scoped APPIMAGE/APPDIR for the AppImage tests: what the AppImage runtime sets.
class AppImageEnvironment {
 public:
  AppImageEnvironment(const QByteArray& appimage, const QByteArray& appdir)
      : previous_appimage_(qgetenv("APPIMAGE")), previous_appdir_(qgetenv("APPDIR")),
        had_appimage_(qEnvironmentVariableIsSet("APPIMAGE")), had_appdir_(qEnvironmentVariableIsSet("APPDIR")) {
    qputenv("APPIMAGE", appimage);
    qputenv("APPDIR", appdir);
  }
  ~AppImageEnvironment() {
    restore("APPIMAGE", had_appimage_, previous_appimage_);
    restore("APPDIR", had_appdir_, previous_appdir_);
  }
  AppImageEnvironment(const AppImageEnvironment&) = delete;
  AppImageEnvironment& operator=(const AppImageEnvironment&) = delete;

 private:
  static void restore(const char* name, bool had, const QByteArray& value) {
    if (had) {
      qputenv(name, value);
    } else {
      qunsetenv(name);
    }
  }
  QByteArray previous_appimage_;
  QByteArray previous_appdir_;
  bool had_appimage_;
  bool had_appdir_;
};


// A one-shot HTTP server on the loopback interface. Serves the manifest at /latest_version.json
// and counts those requests. The update prompt also asks for packaging/update_info.json (its
// release notes, GitHub issue 794). Any other file (matched by its last path part) gets the
// response set with set_response, the body set with set_file, a 404 otherwise, or no answer at
// all after hold_other_files (a server that never replies).
class ManifestServer {
 public:
  explicit ManifestServer(QByteArray body) : body_(std::move(body)) {
    CHECK(server_.listen(QHostAddress::LocalHost));
    QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
      while (auto* socket = server_.nextPendingConnection()) {
        auto request = std::make_shared<QByteArray>();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, request] {
          request->append(socket->readAll());
          if (!request->contains("\r\n\r\n")) {
            return;
          }
          auto path = request->left(request->indexOf("\r\n")).split(' ').value(1);
          if (const auto query = path.indexOf('?'); query >= 0) {
            path.truncate(query);
          }
          path = path.mid(path.lastIndexOf('/') + 1);
          if (path != "latest_version.json") {
            ++other_requests_;
            if (hold_other_files_) {
              return;
            }
            if (const auto raw = responses_.constFind(QString::fromLatin1(path)); raw != responses_.constEnd()) {
              socket->write(*raw);
              socket->disconnectFromHost();
              return;
            }
            const auto file = files_.constFind(QString::fromLatin1(path));
            if (file == files_.constEnd()) {
              socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            } else {
              socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\n"
                            "Content-Length: " +
                            QByteArray::number(file->size()) + "\r\n\r\n" + *file);
            }
            socket->disconnectFromHost();
            return;
          }
          ++requests_;
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                        QByteArray::number(body_.size()) + "\r\n\r\n" + body_);
          socket->disconnectFromHost();
        });
        QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      }
    });
  }
  [[nodiscard]] QString manifest_url() const {
    return QStringLiteral("http://127.0.0.1:%1/latest_version.json").arg(server_.serverPort());
  }
  [[nodiscard]] int requests() const { return requests_; }
  [[nodiscard]] int other_requests() const { return other_requests_; }
  void set_file(const QString& name, QByteArray body) { files_.insert(name, std::move(body)); }
  // The whole HTTP response (status line, headers, body) for a file name.
  void set_response(const QString& name, QByteArray response) { responses_.insert(name, std::move(response)); }
  void hold_other_files() { hold_other_files_ = true; }

 private:
  QTcpServer server_;
  QByteArray body_;
  QHash<QString, QByteArray> files_;
  QHash<QString, QByteArray> responses_;
  int requests_{0};
  int other_requests_{0};
  bool hold_other_files_{false};
};


// Scoped PATCHY_UPDATE_MANIFEST_URL override for the request tests below.
class UpdateManifestUrlOverride {
 public:
  explicit UpdateManifestUrlOverride(const QString& url) : previous_(qgetenv("PATCHY_UPDATE_MANIFEST_URL")) {
    qputenv("PATCHY_UPDATE_MANIFEST_URL", url.toUtf8());
  }
  ~UpdateManifestUrlOverride() {
    if (previous_.isEmpty()) {
      qunsetenv("PATCHY_UPDATE_MANIFEST_URL");
    } else {
      qputenv("PATCHY_UPDATE_MANIFEST_URL", previous_);
    }
  }
  UpdateManifestUrlOverride(const UpdateManifestUrlOverride&) = delete;
  UpdateManifestUrlOverride& operator=(const UpdateManifestUrlOverride&) = delete;

 private:
  QByteArray previous_;
};


// GitHub issue 100: Qt 6.11 and 6.12 on Wayland anchor menu bar menus, submenus, QPushButton menus
// and combo lists with an unscaled rectangle, so at a 90% or 125% interface scale they
// open off their item. The filter overrides the anchor through Qt's window property with
// the rectangle Qt computes, scaled. Offscreen runs the filter on any platform: the
// properties it leaves on each popup window are what the Wayland plug-in would read.
void ui_wayland_popup_anchor_fix_scales_qt_anchor_rects() {
  using patchy::ui::scale_popup_anchor_rect;
  using patchy::ui::wayland_popup_anchor_fix_needed;
  CHECK(wayland_popup_anchor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 11, 2), 1.25));
  CHECK(wayland_popup_anchor_fix_needed(QStringLiteral("wayland-egl"), QVersionNumber(6, 11, 0), 0.9));
  CHECK(!wayland_popup_anchor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 8, 3), 1.25));
  CHECK(wayland_popup_anchor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 12, 1), 1.25));
  CHECK(!wayland_popup_anchor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 13, 0), 1.25));
  CHECK(!wayland_popup_anchor_fix_needed(QStringLiteral("xcb"), QVersionNumber(6, 11, 2), 1.25));
  CHECK(!wayland_popup_anchor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 11, 2), 1.0));
  // The rectangles Qt 6.11 sent unscaled in the probe runs (docs/wayland.md).
  CHECK(scale_popup_anchor_rect(QRect(0, 0, 127, 22), 1.25) == QRect(0, 0, 159, 28));
  CHECK(scale_popup_anchor_rect(QRect(41, 0, 46, 19), 0.9) == QRect(37, 0, 41, 17));

  constexpr double kScale = 1.25;
  const char* const property = "_q_waylandPopupAnchorRect";
  QMainWindow window;
  auto* central = new QWidget(&window);
  auto* combo = new QComboBox(central);
  combo->addItems({QStringLiteral("RGB Color"), QStringLiteral("Grayscale"), QStringLiteral("Bitmap")});
  combo->setGeometry(20, 30, 160, 24);
  auto* button = new QPushButton(QStringLiteral("More"), central);
  button->setGeometry(20, 80, 90, 24);
  auto* button_menu = new QMenu(button);
  button_menu->addAction(QStringLiteral("Delete"));
  button->setMenu(button_menu);
  window.setCentralWidget(central);
  window.menuBar()->addMenu(QStringLiteral("File"))->addAction(QStringLiteral("New"));
  QMenu* image = window.menuBar()->addMenu(QStringLiteral("Image"));
  QMenu* mode = image->addMenu(QStringLiteral("Mode"));
  mode->addAction(QStringLiteral("Grayscale"));
  image->addAction(QStringLiteral("Adjustments"));
  window.resize(640, 480);
  window.show();
  QCoreApplication::processEvents();

  QObject* filter = patchy::ui::create_wayland_popup_anchor_filter(kScale, &window);
  qApp->installEventFilter(filter);
  const auto anchor = [property](QWidget* popup) {
    return popup->windowHandle() != nullptr ? popup->windowHandle()->property(property) : QVariant();
  };

  // Menu bar menu: the item's rectangle in window coordinates.
  QMenuBar* bar = window.menuBar();
  bar->setActiveAction(image->menuAction());
  QCoreApplication::processEvents();
  CHECK(image->isVisible());
  const QRect bar_item = bar->actionGeometry(image->menuAction()).translated(bar->mapTo(&window, QPoint(0, 0)));
  CHECK(anchor(image).toRect() == scale_popup_anchor_rect(bar_item, kScale));

  // Submenu: its item's rectangle in the parent menu.
  image->setActiveAction(mode->menuAction());
  QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
  QCoreApplication::sendEvent(image, &right);
  QCoreApplication::processEvents();
  CHECK(mode->isVisible());
  CHECK(anchor(mode).toRect() == scale_popup_anchor_rect(image->actionGeometry(mode->menuAction()), kScale));
  mode->hide();
  image->hide();
  QCoreApplication::processEvents();

  // The same menu as a context menu: Qt sets no anchor there, so neither does the filter.
  mode->popup(window.mapToGlobal(QPoint(300, 200)));
  QCoreApplication::processEvents();
  CHECK(mode->isVisible());
  CHECK(!anchor(mode).isValid());
  mode->hide();

  // Combo box list: the combo's rectangle.
  combo->showPopup();
  QCoreApplication::processEvents();
  QWidget* list_popup = combo->view()->window();
  CHECK(list_popup != &window && list_popup->isVisible());
  CHECK(anchor(list_popup).toRect() ==
        scale_popup_anchor_rect(QRect(combo->mapTo(&window, QPoint(0, 0)), combo->size()), kScale));
  combo->hidePopup();

  // QPushButton menu (the layers panel's adjustment button): the button's rectangle.
  button->showMenu();
  QCoreApplication::processEvents();
  CHECK(button_menu->isVisible());
  CHECK(anchor(button_menu).toRect() ==
        scale_popup_anchor_rect(QRect(button->mapTo(&window, QPoint(0, 0)), button->size()), kScale));
  button_menu->close();

  qApp->removeEventFilter(filter);
}

// GitHub issue 215: before Qt 6.10 the Wayland plug-in applies a cursor change in any
// window to the pointer, so the canvas refreshing its tool cursor behind a dialog put the
// brush cursor over the dialog. The filter re-applies the cursor of the widget under the
// pointer to the window the pointer is in. Offscreen runs the filter on any platform and
// sends the Enter and Leave events Qt sends when the pointer crosses windows; the cursor
// each window holds is what the Wayland plug-in would show.
void ui_wayland_pointer_cursor_fix_keeps_the_dialog_cursor() {
  using patchy::ui::wayland_pointer_cursor_fix_needed;
  CHECK(wayland_pointer_cursor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 8, 3)));
  CHECK(wayland_pointer_cursor_fix_needed(QStringLiteral("wayland-egl"), QVersionNumber(6, 9, 2)));
  CHECK(!wayland_pointer_cursor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 10, 0)));
  CHECK(!wayland_pointer_cursor_fix_needed(QStringLiteral("wayland"), QVersionNumber(6, 11, 2)));
  CHECK(!wayland_pointer_cursor_fix_needed(QStringLiteral("xcb"), QVersionNumber(6, 8, 3)));
  CHECK(!wayland_pointer_cursor_fix_needed(QStringLiteral("windows"), QVersionNumber(6, 8, 3)));

  QWidget window;
  auto* canvas = new QWidget(&window);
  canvas->setGeometry(0, 0, 400, 300);
  window.resize(400, 300);
  QDialog dialog(&window);
  auto* field = new QLabel(QStringLiteral("Replace with"), &dialog);
  field->setGeometry(10, 10, 120, 24);
  field->setCursor(Qt::IBeamCursor);  // before the window exists, so nothing applies it yet
  auto* button = new QPushButton(QStringLiteral("Cancel"), &dialog);
  button->setGeometry(10, 50, 90, 24);
  dialog.resize(200, 100);
  window.show();
  dialog.show();
  QCoreApplication::processEvents();
  QWindow* window_handle = window.windowHandle();
  QWindow* dialog_handle = dialog.windowHandle();
  CHECK(window_handle != nullptr && dialog_handle != nullptr && window_handle != dialog_handle);

  QObject* filter = patchy::ui::create_wayland_pointer_cursor_filter(&window);
  qApp->installEventFilter(filter);
  const auto enter = [](std::initializer_list<QWidget*> path) {
    for (QWidget* widget : path) {
      QEnterEvent event(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
      QCoreApplication::sendEvent(widget, &event);
    }
  };
  const auto leave = [](std::initializer_list<QWidget*> path) {
    for (QWidget* widget : path) {
      QEvent event(QEvent::Leave);
      QCoreApplication::sendEvent(widget, &event);
    }
  };

  // The pointer rests on the dialog's field; the canvas behind it refreshes its tool cursor.
  enter({&dialog, field});
  dialog_handle->unsetCursor();
  CHECK(dialog_handle->cursor().shape() == Qt::ArrowCursor);
  canvas->setCursor(Qt::CrossCursor);
  CHECK(dialog_handle->cursor().shape() == Qt::IBeamCursor);
  // Over the button, which sets no cursor of its own: the arrow, re-sent to the plug-in.
  leave({field});
  enter({button});
  QPixmap brush_tip(17, 17);
  brush_tip.fill(Qt::transparent);
  canvas->setCursor(QCursor(brush_tip, 8, 8));
  CHECK(dialog_handle->cursor().shape() == Qt::ArrowCursor);
  // A disabled widget shows the arrow even when it sets a cursor.
  leave({button});
  enter({field});
  field->setEnabled(false);
  dialog_handle->setCursor(Qt::IBeamCursor);
  canvas->setCursor(Qt::SizeAllCursor);
  CHECK(dialog_handle->cursor().shape() == Qt::ArrowCursor);
  field->setEnabled(true);

  // Back over the canvas: a change in the canvas's own window is Qt's to apply, while a
  // change inside the dialog no longer reaches the dialog's window.
  leave({field, &dialog});
  enter({&window, canvas});
  dialog_handle->unsetCursor();
  canvas->setCursor(Qt::OpenHandCursor);
  CHECK(dialog_handle->cursor().shape() == Qt::ArrowCursor);
  window_handle->unsetCursor();
  button->setCursor(Qt::WaitCursor);
  CHECK(window_handle->cursor().shape() == Qt::OpenHandCursor);

  // The pointer left the application: nothing to re-apply.
  leave({canvas, &window});
  window_handle->unsetCursor();
  button->setCursor(Qt::PointingHandCursor);
  CHECK(window_handle->cursor().shape() == Qt::ArrowCursor);

  qApp->removeEventFilter(filter);
}

// The issue 215 cases on the real dialogs: Missing Fonts and Preferences open modally over a
// document whose canvas shows the brush cursor, the pointer rests on the dialog, and the
// canvas refreshes its brush cursor behind it. Each dialog window starts from the leaked
// cursor and must end with its own arrow.
void ui_wayland_pointer_cursor_fix_covers_preferences_and_missing_fonts() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_brush_size(30);
  QApplication::processEvents();
  QObject* filter = patchy::ui::create_wayland_pointer_cursor_filter(&window);
  qApp->installEventFilter(filter);

  int brush_size = 30;
  int dialogs_checked = 0;
  const auto check_dialog = [&](const QString& object_name, const QString& child_name) {
    auto* dialog = find_top_level_dialog(object_name);
    CHECK(dialog != nullptr && dialog->isModal());
    if (dialog == nullptr) {
      return;
    }
    auto* child = dialog->findChild<QWidget*>(child_name);
    CHECK(child != nullptr && child->isVisible());
    QWindow* handle = dialog->windowHandle();
    CHECK(handle != nullptr && handle != window.windowHandle());
    // Preferences keeps its wait cursor up until its first event-loop turn (local-022), and
    // the fix leaves an application override cursor alone.
    QApplication::processEvents();
    CHECK(QApplication::overrideCursor() == nullptr);
    if (child != nullptr && handle != nullptr) {
      for (QWidget* widget : {static_cast<QWidget*>(dialog), child}) {
        QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
        QCoreApplication::sendEvent(widget, &enter);
      }
      handle->setCursor(Qt::CrossCursor);  // what the plug-in showed after the last leak
      brush_size += 7;
      canvas->set_brush_size(brush_size);
      CHECK(handle->cursor().shape() == Qt::ArrowCursor);
      ++dialogs_checked;
    }
    dialog->reject();
  };

  QTimer::singleShot(0, [&] {
    check_dialog(QStringLiteral("missingFontsDialog"), QStringLiteral("missingFontsIntroLabel"));
  });
  const std::vector<patchy::ui::MissingFontEntry> fonts{
      {QStringLiteral("Anydore"), false, 1, QStringLiteral("Noto Sans")}};
  static_cast<void>(patchy::ui::run_missing_fonts_dialog(&window, fonts, true));
  QApplication::processEvents();

  QTimer::singleShot(0, [&] {
    check_dialog(QStringLiteral("patchyPreferencesDialog"), QStringLiteral("preferencesPageList"));
  });
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(dialogs_checked == 2);
  qApp->removeEventFilter(filter);
}

// GitHub issue 504: with a modal dialog open, the platform still applied the blocked main
// window's cursor (the canvas tool cursor) when the pointer entered it. The filter shows the
// arrow on a window from the moment Qt blocks it, keeps it there when a widget inside changes
// its cursor, and on unblock gives the window the cursor of the widget under the pointer, or
// the one it held before when the pointer is elsewhere.
void ui_blocked_window_cursor_shows_the_arrow_until_unblocked() {
  // Put the pointer back afterwards: a later test reads canvas hover from where it rests.
  const auto restore_pointer = qScopeGuard([pointer = QCursor::pos()] { QCursor::setPos(pointer); });
  QWidget window;
  auto* canvas = new QWidget(&window);
  canvas->setGeometry(0, 0, 200, 300);
  canvas->setCursor(Qt::CrossCursor);
  auto* field = new QLabel(QStringLiteral("Size"), &window);
  field->setGeometry(220, 10, 120, 24);
  field->setCursor(Qt::IBeamCursor);
  window.setGeometry(100, 100, 400, 300);
  window.show();
  QCoreApplication::processEvents();
  QWindow* handle = window.windowHandle();
  CHECK(handle != nullptr);
  if (handle == nullptr) {
    return;
  }
  QObject* filter = patchy::ui::create_blocked_window_cursor_filter(&window);
  qApp->installEventFilter(filter);

  const auto open_modal = [&window](QDialog& dialog) {
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setGeometry(window.geometry().right() + 50, 100, 200, 100);
    dialog.show();
    QCoreApplication::processEvents();
  };

  // The tool cursor the window held when the modal opened; the pointer is on the canvas.
  QCursor::setPos(canvas->mapToGlobal(QPoint(100, 150)));
  handle->setCursor(Qt::CrossCursor);
  {
    QDialog dialog(&window);
    open_modal(dialog);
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    // A widget behind the dialog refreshes its cursor: the window keeps the arrow.
    QPixmap brush_tip(17, 17);
    brush_tip.fill(Qt::transparent);
    canvas->setCursor(QCursor(brush_tip, 8, 8));
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    field->setEnabled(false);
    field->setEnabled(true);
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    // Qt's enter and leave dispatch sets the window's cursor with no widget event.
    handle->setCursor(Qt::CrossCursor);
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    // A nested modal leaves the first block alone, and closing it keeps this window blocked.
    {
      QDialog inner(&dialog);
      open_modal(inner);
      CHECK(handle->cursor().shape() == Qt::ArrowCursor);
      inner.hide();
      QCoreApplication::processEvents();
      CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    }
    // The pointer moved over the label while the window was blocked: its cursor comes back.
    QCursor::setPos(field->mapToGlobal(QPoint(5, 5)));
    dialog.hide();
    QCoreApplication::processEvents();
    CHECK(handle->cursor().shape() == Qt::IBeamCursor);
  }

  // The pointer is outside the window when the modal closes: the cursor it held comes back.
  QCursor::setPos(window.geometry().topLeft() - QPoint(40, 40));
  // (Leaving the label resets the window to its own cursor, as Qt does for any alien widget.)
  QCoreApplication::processEvents();
  handle->setCursor(Qt::SizeAllCursor);
  {
    QDialog dialog(&window);
    open_modal(dialog);
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    dialog.hide();
    QCoreApplication::processEvents();
    CHECK(handle->cursor().shape() == Qt::SizeAllCursor);
  }
  // Unblocked, the filter leaves a widget's cursor change to Qt (the bare event applies nothing).
  handle->setCursor(Qt::CrossCursor);
  QEvent cursor_change(QEvent::CursorChange);
  QCoreApplication::sendEvent(canvas, &cursor_change);
  CHECK(handle->cursor().shape() == Qt::CrossCursor);
  qApp->removeEventFilter(filter);
}

// The issue 504 case on the real window: Preferences open over a document with the brush
// cursor, and the canvas refreshing that cursor behind it.
void ui_blocked_window_cursor_covers_preferences_over_the_canvas() {
  // Put the pointer back afterwards: a later test reads canvas hover from where it rests.
  const auto restore_pointer = qScopeGuard([pointer = QCursor::pos()] { QCursor::setPos(pointer); });
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_brush_size(30);
  QApplication::processEvents();
  QWindow* handle = window.windowHandle();
  CHECK(handle != nullptr);
  if (handle == nullptr) {
    return;
  }
  QObject* filter = patchy::ui::create_blocked_window_cursor_filter(&window);
  qApp->installEventFilter(filter);
  QCursor::setPos(canvas->mapToGlobal(canvas->rect().center()));
  handle->setCursor(canvas->cursor());  // what the platform applied with the pointer on the canvas
  const auto tool_shape = canvas->cursor().shape();
  CHECK(tool_shape != Qt::ArrowCursor);

  bool checked = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr && dialog->isModal());
    if (dialog == nullptr) {
      return;
    }
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    canvas->set_brush_size(41);
    CHECK(handle->cursor().shape() == Qt::ArrowCursor);
    checked = true;
    dialog->reject();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(checked);
  // Preferences closed with the pointer on the canvas: the tool cursor is back.
  CHECK(handle->cursor().shape() == canvas->cursor().shape());
  CHECK(handle->cursor().shape() != Qt::ArrowCursor);
  qApp->removeEventFilter(filter);
}

// The issue 504 and 215 follow-ups (Patchy 1.23 on KDE): with Preferences open over the canvas,
// Alt+Tab away and back put the tool cursor on the main window again (the canvas re-applies
// it when the window is reactivated), and on Qt before 6.10 on Wayland the themes page's wait
// cursor ended with the main window's tool cursor over the dialog. Both filters run as main()
// installs them; the cursor each window holds is what the plug-in shows over it.
void ui_blocked_window_cursor_survives_reactivation_and_tool_switches() {
  // Put the pointer back afterwards: a later test reads canvas hover from where it rests.
  const auto restore_pointer = qScopeGuard([pointer = QCursor::pos()] { QCursor::setPos(pointer); });
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Brush"))->trigger();
  canvas->set_brush_size(30);
  QApplication::processEvents();
  QWindow* handle = window.windowHandle();
  CHECK(handle != nullptr);
  if (handle == nullptr) {
    return;
  }
  QObject* wayland_filter = patchy::ui::create_wayland_pointer_cursor_filter(&window);
  qApp->installEventFilter(wayland_filter);
  QObject* blocked_filter = patchy::ui::create_blocked_window_cursor_filter(&window);
  qApp->installEventFilter(blocked_filter);
  QCursor::setPos(canvas->mapToGlobal(canvas->rect().center()));
  handle->setCursor(canvas->cursor());

  // Counts the cursors the main window sends to the platform.
  class CursorChangeCounter : public QObject {
   public:
    int count = 0;

   protected:
    bool eventFilter(QObject*, QEvent* event) override {
      count += event->type() == QEvent::CursorChange ? 1 : 0;
      return false;
    }
  } main_changes;
  handle->installEventFilter(&main_changes);

  // The checks inside the dialog's event loop are collected: a failing CHECK throws, and Qt
  // aborts on an exception from an event handler.
  bool checked = false;
  std::vector<std::string> failures;
  const auto expect = [&failures](bool ok, const char* what) {
    if (!ok) {
      failures.emplace_back(what);
    }
  };
  QTimer::singleShot(0, [&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    expect(dialog != nullptr && dialog->isModal(), "Preferences is open and modal");
    auto* pages = dialog != nullptr ? preferences_page_list(*dialog) : nullptr;
    QWindow* dialog_handle = dialog != nullptr ? dialog->windowHandle() : nullptr;
    expect(pages != nullptr && dialog_handle != nullptr, "the page list and the dialog window exist");
    if (pages == nullptr || dialog_handle == nullptr) {
      return;
    }
    QApplication::processEvents();  // the opening wait cursor comes down
    expect(handle->cursor().shape() == Qt::ArrowCursor, "arrow once Preferences is up");

    // Alt+Tab away and back with the pointer on the main window.
    for (const auto state : {Qt::ApplicationInactive, Qt::ApplicationActive}) {
      QApplicationStateChangeEvent change(state);
      QCoreApplication::sendEvent(qApp, &change);
    }
    for (const auto type : {QEvent::WindowDeactivate, QEvent::WindowActivate, QEvent::ActivationChange}) {
      QEvent event(type);
      QCoreApplication::sendEvent(&window, &event);
    }
    expect(handle->cursor().shape() == Qt::ArrowCursor, "arrow after Alt+Tab away and back");
    canvas->refresh_tool_cursor();
    expect(handle->cursor().shape() == Qt::ArrowCursor, "arrow after the canvas refreshes its tool cursor");
    // A tool switch behind the dialog, and Qt's enter dispatch giving the window the canvas's
    // cursor with no widget event.
    require_action(window, "toolPathSelectAction")->trigger();
    expect(handle->cursor().shape() == Qt::ArrowCursor, "arrow after a tool switch");
    handle->setCursor(canvas->cursor());
    expect(handle->cursor().shape() == Qt::ArrowCursor, "arrow after Qt gives the window the canvas cursor");

    // The pointer rests on the page list. Opening Colors and Themes fills its list under a
    // wait cursor; restoring it re-applies every window's cursor, and the plug-in showed the
    // last one (the main window's) over the dialog. The dialog's own cursor goes back.
    for (QWidget* widget : {static_cast<QWidget*>(dialog), static_cast<QWidget*>(pages), pages->viewport()}) {
      QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
      QCoreApplication::sendEvent(widget, &enter);
    }
    dialog_handle->setCursor(Qt::CrossCursor);
    expect(select_preferences_page(*dialog, QStringLiteral("Colors and Themes")), "Colors and Themes opens");
    QApplication::processEvents();
    expect(QApplication::overrideCursor() == nullptr, "the wait cursor is down");
    expect(dialog_handle->cursor().shape() == Qt::ArrowCursor, "the dialog cursor is back after the themes page filled");
    // Back from another application with the pointer on the dialog.
    dialog_handle->setCursor(Qt::CrossCursor);
    QApplicationStateChangeEvent active(Qt::ApplicationActive);
    QCoreApplication::sendEvent(qApp, &active);
    expect(dialog_handle->cursor().shape() == Qt::ArrowCursor, "the dialog cursor is back after reactivation");
    // Off the dialog onto the blocked window, which Qt gives no enter: the arrow is sent.
    const int sent_before = main_changes.count;
    for (QWidget* widget : {pages->viewport(), static_cast<QWidget*>(pages), static_cast<QWidget*>(dialog)}) {
      QEvent leave(QEvent::Leave);
      QCoreApplication::sendEvent(widget, &leave);
    }
    expect(main_changes.count > sent_before, "the arrow is sent when the pointer leaves the dialog");
    expect(handle->cursor().shape() == Qt::ArrowCursor, "arrow after leaving the dialog");
    checked = true;
    dialog->reject();
  });
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  for (const auto& failure : failures) {
    std::printf("  failed inside Preferences: %s\n", failure.c_str());
  }
  CHECK(failures.empty());
  CHECK(checked);
  // Preferences closed with the pointer on the canvas: the Path Select cursor is back.
  CHECK(handle->cursor().shape() == canvas->cursor().shape());
  handle->removeEventFilter(&main_changes);
  qApp->removeEventFilter(blocked_filter);
  qApp->removeEventFilter(wayland_filter);
}

// GitHub issue 634 (KDE): with the Rectangular Marquee active, File > Open Recent File showed the
// arrow over the new document's canvas from then on, through every move and drag. The platform's
// enter for the main window arrives as the menu closes, while the Opening progress dialog blocks
// the window, and Qt drops it; the list row that took the click is deleted when the menu
// rebuilds, so Qt had no widget under the pointer to compare moves against and never entered the
// new canvas, and none of its cursor changes reached the window. The pointer position Qt reports
// can be stale on Wayland, so the unblock could not find the canvas either. The filter gives the
// window the enter it missed on its first mouse move after the modal closes. The rule is not the
// marquee's: whichever tool is active gets its cursor back, and File > Open Recent Folder, which
// shows the Open dialog before the Opening dialog, ends the same way (the follow-up to 634).
enum class OpenRecentRoute { file, folder };

void check_tool_cursor_returns_after_open_recent(const QString& tool_text, OpenRecentRoute route) {
  // Put the pointer back afterwards: a later test reads canvas hover from where it rests.
  const auto restore_pointer = qScopeGuard([pointer = QCursor::pos()] { QCursor::setPos(pointer); });
  ensure_artifact_dir();
  const bool folder = route == OpenRecentRoute::folder;
  const auto dir = QFileInfo(folder ? QStringLiteral("test-artifacts/issue634-recent-folder")
                                    : QStringLiteral("test-artifacts"))
                       .absoluteFilePath();
  CHECK(QDir().mkpath(dir));
  const auto first_path = dir + QStringLiteral("/issue634-first.png");
  const auto second_path = dir + QStringLiteral("/issue634-second.png");
  for (const auto& path : {first_path, second_path}) {
    QImage image(160, 120, QImage::Format_RGB32);
    image.fill(QColor(200, 200, 200));
    CHECK(image.save(path));
  }
  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  SettingsValueRestorer last_open_directory_restorer(QStringLiteral("lastOpenDirectory"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), QStringList{second_path, first_path});
    settings.setValue(QStringLiteral("recentFolders"), QStringList{dir});
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window_empty(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, first_path);
  QApplication::processEvents();
  require_action_by_text(window, tool_text)->trigger();
  QApplication::processEvents();
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr && tabs->count() == 1);
  QWindow* handle = window.windowHandle();
  CHECK(handle != nullptr);
  if (tabs == nullptr || handle == nullptr) {
    return;
  }
  QObject* filter = patchy::ui::create_blocked_window_cursor_filter(&window);
  qApp->installEventFilter(filter);
  const auto remove_filter = qScopeGuard([filter] { qApp->removeEventFilter(filter); });

  // Mouse events reach each window as the platform delivers them, with no enter or leave of
  // their own (QTest adds those when the pointer changes windows). The pointer position Qt
  // reports stays outside the window, as a stale Wayland position can.
  const auto send_mouse = [](QWindow* target, QEvent::Type type, QPoint point, Qt::MouseButton button,
                             Qt::MouseButtons buttons) {
    QMouseEvent event(type, QPointF(point), QPointF(point), QPointF(target->mapToGlobal(point)), button, buttons,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(target, &event);
  };
  QCursor::setPos(window.geometry().topLeft() - QPoint(40, 40));
  QApplication::processEvents();

  // The pointer enters the window over the canvas: the tool's cursor shows.
  auto* first_canvas = require_canvas(window);
  const QPoint canvas_point = first_canvas->mapTo(&window, first_canvas->rect().center());
  QEnterEvent enter_main(canvas_point, canvas_point, window.mapToGlobal(canvas_point));
  QCoreApplication::sendEvent(handle, &enter_main);
  send_mouse(handle, QEvent::MouseMove, canvas_point, Qt::NoButton, Qt::NoButton);
  const auto tool_shape = first_canvas->cursor().shape();
  CHECK(tool_shape != Qt::ArrowCursor);
  CHECK(handle->cursor().shape() == tool_shape);

  // File > Open Recent File (or Folder): the pointer leaves for the menu and clicks the other
  // file's row (or the folder's).
  const auto prefix = folder ? QStringLiteral("fileOpenRecentFolder") : QStringLiteral("fileOpenRecent");
  auto* recent_menu = window.findChild<QMenu*>(prefix + QStringLiteral("Menu"));
  CHECK(recent_menu != nullptr);
  auto* list =
      recent_menu != nullptr ? recent_menu->findChild<QListWidget*>(prefix + QStringLiteral("List")) : nullptr;
  CHECK(list != nullptr && list->count() > 0);
  if (list == nullptr || list->count() == 0) {
    return;
  }
  // Counts the times the Open and Opening dialogs block the main window.
  class BlockCounter : public QObject {
   public:
    int count = 0;

   protected:
    bool eventFilter(QObject*, QEvent* event) override {
      count += event->type() == QEvent::WindowBlocked ? 1 : 0;
      return false;
    }
  } blocks;
  handle->installEventFilter(&blocks);
  QEvent leave_main(QEvent::Leave);
  QCoreApplication::sendEvent(handle, &leave_main);
  recent_menu->popup(window.mapToGlobal(canvas_point - QPoint(40, 40)));
  QApplication::processEvents();
  QWindow* menu_handle = recent_menu->windowHandle();
  CHECK(menu_handle != nullptr && recent_menu->isVisible());
  if (menu_handle == nullptr) {
    return;
  }
  // Opening the first file put it on top; the second file's row opens a new document, and the
  // folder's row shows the Open dialog in that folder.
  const auto row_path = folder ? dir : second_path;
  QListWidgetItem* target_row = nullptr;
  for (int row = 0; row < list->count(); ++row) {
    if (QFileInfo(list->item(row)->data(patchy::ui::kRecentPathRole).toString()).absoluteFilePath() ==
        QFileInfo(row_path).absoluteFilePath()) {
      target_row = list->item(row);
    }
  }
  CHECK(target_row != nullptr);
  if (target_row == nullptr) {
    return;
  }
  // The Open dialog: the pointer enters it and picks the second file; the closing dialog's window
  // reports the leave, and the main window's enter that follows is dropped while a dialog still
  // blocks it (the Open dialog until it hides, then the Opening dialog).
  bool picked = false;
  QTimer picker;
  picker.setInterval(10);
  QObject::connect(&picker, &QTimer::timeout, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    if (dialog == nullptr || !dialog->isVisible()) {
      return;
    }
    picker.stop();
    CHECK(QFileInfo(dialog->directory().absolutePath()) == QFileInfo(dir));
    QWindow* dialog_handle = dialog->windowHandle();
    CHECK(dialog_handle != nullptr);
    const QPoint inside(dialog->width() / 2, dialog->height() / 2);
    if (dialog_handle != nullptr) {
      QEnterEvent enter_dialog(inside, inside, dialog->mapToGlobal(inside));
      QCoreApplication::sendEvent(dialog_handle, &enter_dialog);
      send_mouse(dialog_handle, QEvent::MouseMove, inside, Qt::NoButton, Qt::NoButton);
    }
    auto* name_edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
    CHECK(name_edit != nullptr);
    if (name_edit != nullptr) {
      name_edit->setText(QFileInfo(second_path).fileName());
    }
    QApplication::processEvents();
    picked = true;
    static_cast<QDialog*>(dialog)->accept();
    if (dialog_handle != nullptr) {
      QEvent leave_dialog(QEvent::Leave);
      QCoreApplication::sendEvent(dialog_handle, &leave_dialog);
    }
  }));
  if (folder) {
    picker.start();
  }
  const QPoint row_point = list->viewport()->mapTo(recent_menu, list->visualItemRect(target_row).center());
  QEnterEvent enter_menu(row_point, row_point, recent_menu->mapToGlobal(row_point));
  QCoreApplication::sendEvent(menu_handle, &enter_menu);
  send_mouse(menu_handle, QEvent::MouseMove, row_point, Qt::NoButton, Qt::NoButton);
  send_mouse(menu_handle, QEvent::MouseButtonPress, row_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(menu_handle, QEvent::MouseButtonRelease, row_point, Qt::LeftButton, Qt::NoButton);
  CHECK(!recent_menu->isVisible());
  // The closed menu's window reports the leave. The main window's enter follows while the
  // Opening dialog blocks it, so Qt drops it (no event here).
  QEvent leave_menu(QEvent::Leave);
  QCoreApplication::sendEvent(menu_handle, &leave_menu);

  QElapsedTimer opening;
  opening.start();
  while (tabs->count() < 2 && opening.elapsed() < 20000) {
    QApplication::processEvents(QEventLoop::AllEvents, 20);
  }
  QApplication::processEvents();
  handle->removeEventFilter(&blocks);
  picker.stop();
  CHECK(picked == folder);
  CHECK(tabs->count() == 2);
  CHECK(blocks.count > (folder ? 1 : 0));
  CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::active_session_path(window)) == QFileInfo(second_path));
  auto* canvas = require_canvas(window);
  CHECK(canvas != first_canvas);

  // The user moves over the new canvas and drags: the tool's cursor shows, and the canvas's
  // later cursor changes reach the window.
  send_mouse(handle, QEvent::MouseMove, canvas_point + QPoint(6, 4), Qt::NoButton, Qt::NoButton);
  send_mouse(handle, QEvent::MouseMove, canvas_point + QPoint(12, 8), Qt::NoButton, Qt::NoButton);
  CHECK(canvas->underMouse());
  CHECK(canvas->cursor().shape() == tool_shape);
  CHECK(handle->cursor().shape() == tool_shape);
  send_mouse(handle, QEvent::MouseButtonPress, canvas_point + QPoint(12, 8), Qt::LeftButton, Qt::LeftButton);
  send_mouse(handle, QEvent::MouseMove, canvas_point + QPoint(40, 30), Qt::NoButton, Qt::LeftButton);
  CHECK(handle->cursor().shape() == canvas->cursor().shape());
  CHECK(handle->cursor().shape() != Qt::ArrowCursor);
  send_mouse(handle, QEvent::MouseButtonRelease, canvas_point + QPoint(40, 30), Qt::LeftButton, Qt::NoButton);
  canvas->setCursor(Qt::SizeAllCursor);
  CHECK(handle->cursor().shape() == Qt::SizeAllCursor);
  canvas->refresh_tool_cursor();
  CHECK(handle->cursor().shape() == canvas->cursor().shape());
}

void ui_blocked_window_cursor_returns_after_open_recent_file() {
  check_tool_cursor_returns_after_open_recent(QStringLiteral("Marquee"), OpenRecentRoute::file);
}

void ui_blocked_window_cursor_returns_after_open_recent_file_with_brush() {
  check_tool_cursor_returns_after_open_recent(QStringLiteral("Brush"), OpenRecentRoute::file);
}

void ui_blocked_window_cursor_returns_after_open_recent_folder_with_brush() {
  check_tool_cursor_returns_after_open_recent(QStringLiteral("Brush"), OpenRecentRoute::folder);
}

void ui_recent_history_checks_in_background_and_skips_network_paths() {
  ensure_artifact_dir();
  const auto live_file = QFileInfo(QStringLiteral("test-artifacts/recent-bg-live.png")).absoluteFilePath();
  const auto missing_file = QFileInfo(QStringLiteral("test-artifacts/recent-bg-missing.png")).absoluteFilePath();
  const auto live_folder = QFileInfo(QStringLiteral("test-artifacts/recent-bg-dir")).absoluteFilePath();
  const auto missing_folder = QFileInfo(QStringLiteral("test-artifacts/recent-bg-dir-missing")).absoluteFilePath();
  const auto network_file = QStringLiteral("//192.0.2.1/share/recent-bg.psd");
  const auto network_folder = QStringLiteral("//192.0.2.1/share");
  {
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(QColor(60, 120, 180));
    CHECK(image.save(live_file));
  }
  QFile::remove(missing_file);
  CHECK(QDir().mkpath(live_folder));
  remove_test_scratch_dir(missing_folder);

  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  const QStringList stored_files{network_file, missing_file, live_file};
  const QStringList stored_folders{network_folder, missing_folder, live_folder};
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("recentFiles"), stored_files);
    settings.setValue(QStringLiteral("recentFolders"), stored_folders);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  auto* files_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentMenu"));
  auto* folders_menu = window.findChild<QMenu*>(QStringLiteral("fileOpenRecentFolderMenu"));
  CHECK(files_menu != nullptr);
  CHECK(folders_menu != nullptr);
  auto* file_menu = qobject_cast<QMenu*>(files_menu->parent());
  CHECK(file_menu != nullptr);
  const auto listed = [](QMenu* menu) { return recent_menu_paths(*menu); };

  CHECK(process_events_until([&] {
    return listed(files_menu) == QStringList({network_file, live_file}) &&
           listed(folders_menu) == QStringList({network_folder, live_folder});
  }));

  // Opening the File menu rereads the lists without touching the disk.
  QElapsedTimer timer;
  timer.start();
  emit file_menu->aboutToShow();
  CHECK(timer.elapsed() < patchy::test::time_budget_ms(1000));
  CHECK(listed(files_menu) == QStringList({network_file, live_file}));
  CHECK(listed(folders_menu) == QStringList({network_folder, live_folder}));

  // Hidden entries stay stored, so an unplugged drive's entries come back.
  auto settings = patchy::ui::app_settings();
  settings.sync();
  CHECK(settings.value(QStringLiteral("recentFiles")).toStringList() == stored_files);
  CHECK(settings.value(QStringLiteral("recentFolders")).toStringList() == stored_folders);
}

void ui_open_dialog_hides_name_filter_details() {
  patchy::ui::MainWindow window;
  show_window(window);

  // The Open dialog lists one row per format so every supported filetype is readable;
  // the all-formats row alone summarizes (its ~50 patterns overflow the native
  // dropdown). The dialog runs with HideNameFilterDetails and each row embeds its
  // visible patterns in the display name ("TIFF Image (*.tif *.tiff)"): a "*." token
  // must survive stripping or the Windows 11 dialog re-appends the full pattern spec.
  bool saw_open_dialog = false;
  QStringList filters;
  QStringList displayed;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    CHECK(dialog != nullptr);
    CHECK(dialog->testOption(QFileDialog::HideNameFilterDetails));
    filters = dialog->nameFilters();
    CHECK(!filters.isEmpty());
    CHECK(filters.first().contains(QStringLiteral("*.psd")));
    CHECK(filters.first().contains(QStringLiteral("*.tif")));
    CHECK(filters.first().contains(QStringLiteral("*.jxl")));
    auto* type_combo = dialog->findChild<QComboBox*>(QStringLiteral("fileTypeCombo"));
    CHECK(type_combo != nullptr);
    for (int i = 0; i < type_combo->count(); ++i) {
      displayed.push_back(type_combo->itemText(i));
    }
    CHECK(displayed.size() > 10);
    CHECK(displayed.first().contains(QStringLiteral("*.psd")));
    CHECK(!displayed.first().contains(QStringLiteral("*.tif")));
    CHECK(displayed.contains(QStringLiteral("Photoshop Document (*.psd *.psb *.psdt)")));
    // A template opens from the Photoshop row; its own row is a Save As type only.
    CHECK(filters.first().contains(QStringLiteral("*.psdt")));
    CHECK(displayed.filter(QStringLiteral("Photoshop Template")).isEmpty());
    CHECK(displayed.contains(QStringLiteral("TIFF Image (*.tif *.tiff)")));
    CHECK(displayed.contains(QStringLiteral("JPEG XL Image (*.jxl)")));
    CHECK(displayed.contains(QStringLiteral("Affinity Document (*.af *.afphoto *.afdesign *.afpub)")));
    CHECK(displayed.last() == QStringLiteral("All Files (*.*)"));
    saw_open_dialog = true;
    dialog->reject();
  }));
  require_action(window, "fileOpenAction")->trigger();
  CHECK(saw_open_dialog);
  // Checked outside the dialog callback: a failing CHECK throws, and a throw inside the
  // event loop crashes the suite instead of reporting.
  CHECK(displayed.contains(QStringLiteral("Portable Anymap Image (*.pbm *.pgm *.ppm *.pnm)")));
  // A row with many extensions shows a short hint, never the whole list: the Camera Raw
  // row's 27 patterns made GNOME's type dropdown as wide as the screen and hid its
  // scrollbar at the far edge, so the rows below the tenth looked absent (GitHub issue
  // 270). The machine-read spec behind the hint still carries every extension.
  int raw_rows = 0;
  for (int i = 0; i < displayed.size(); ++i) {
    CHECK(displayed[i].size() <= 72);
    if (!displayed[i].startsWith(QStringLiteral("Camera Raw Image"))) {
      continue;
    }
    ++raw_rows;
    CHECK(displayed[i] == QStringLiteral("Camera Raw Image (*.dng *.cr2 *.cr3 *.crw *.nef *.nrw and more)"));
    CHECK(i < filters.size());
    CHECK(filters[i].startsWith(displayed[i]));
    CHECK(filters[i].contains(QStringLiteral("*.x3f")));
    CHECK(filters[i].endsWith(QStringLiteral("*.x3f)")));
  }
  CHECK(raw_rows == 1);

  // Save As filters are one short entry per format; their extension details stay visible.
  bool saw_save_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    CHECK(dialog != nullptr);
    CHECK(!dialog->testOption(QFileDialog::HideNameFilterDetails));
    saw_save_dialog = true;
    dialog->reject();
  }));
  require_action(window, "fileSaveAsAction")->trigger();
  CHECK(saw_save_dialog);
}

// The Open dialog's type list leads with the all-formats row, then every format row A to
// Z by its translated name, and ends with All Files (GitHub issue 270). Save As keeps
// the registry order, Photoshop Document first.
void ui_open_dialog_lists_formats_alphabetically() {
  patchy::ui::MainWindow window;
  show_window(window);

  bool saw_open_dialog = false;
  QStringList displayed;
  QTimer::singleShot(0, [&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    if (dialog == nullptr) {
      return;
    }
    if (auto* type_combo = dialog->findChild<QComboBox*>(QStringLiteral("fileTypeCombo"))) {
      for (int i = 0; i < type_combo->count(); ++i) {
        displayed.push_back(type_combo->itemText(i));
      }
      // Review capture: the dialog with its type list open.
      type_combo->showPopup();
      QApplication::processEvents();
      QImage shot = dialog->grab().toImage();
      if (auto* popup = type_combo->view()->window(); popup != nullptr && popup->isVisible()) {
        const auto popup_shot = popup->grab().toImage();
        const auto offset = dialog->mapFromGlobal(popup->mapToGlobal(QPoint(0, 0)));
        const auto bounds = QRect(QPoint(0, 0), shot.size()).united(QRect(offset, popup_shot.size()));
        QImage combined(bounds.size(), QImage::Format_ARGB32_Premultiplied);
        combined.fill(Qt::transparent);
        QPainter painter(&combined);
        painter.drawImage(-bounds.topLeft(), shot);
        painter.drawImage(offset - bounds.topLeft(), popup_shot);
        painter.end();
        shot = combined;
      }
      type_combo->hidePopup();
      ensure_artifact_dir();
      shot.save(QStringLiteral("test-artifacts/open_dialog_type_list.png"));
    }
    saw_open_dialog = true;
    dialog->reject();
  });
  require_action(window, "fileOpenAction")->trigger();
  CHECK(saw_open_dialog);
  CHECK(displayed.size() > 10);
  if (displayed.size() <= 10) {
    return;
  }
  CHECK(displayed.first().startsWith(QStringLiteral("Supported Files")));
  CHECK(displayed.last() == QStringLiteral("All Files (*.*)"));
  const auto format_rows = displayed.mid(1, displayed.size() - 2);
  QCollator collator;
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  for (qsizetype i = 1; i < format_rows.size(); ++i) {
    if (collator.compare(format_rows[i - 1], format_rows[i]) > 0) {
      std::fprintf(stderr, "out of order: '%s' before '%s'\n", qPrintable(format_rows[i - 1]),
                   qPrintable(format_rows[i]));
    }
    CHECK(collator.compare(format_rows[i - 1], format_rows[i]) <= 0);
  }
  // Spot checks that do not lean on the collator: Affinity leads, the JPEG family sits
  // together, Photoshop follows PDF.
  CHECK(format_rows.first().startsWith(QStringLiteral("Affinity Document")));
  const auto index_of = [&](const QString& prefix) {
    for (qsizetype i = 0; i < format_rows.size(); ++i) {
      if (format_rows[i].startsWith(prefix)) {
        return i;
      }
    }
    return qsizetype{-1};
  };
  CHECK(index_of(QStringLiteral("JPEG Image")) >= 0);
  CHECK(index_of(QStringLiteral("JPEG Image")) < index_of(QStringLiteral("JPEG XL Image")));
  CHECK(index_of(QStringLiteral("Bitmap Image")) < index_of(QStringLiteral("Camera Raw Image")));
  CHECK(index_of(QStringLiteral("Photoshop Document")) > index_of(QStringLiteral("PDF Document")) ||
        index_of(QStringLiteral("PDF Document")) < 0);
  CHECK(index_of(QStringLiteral("WebP Image")) > index_of(QStringLiteral("TIFF Image")));

  // Save As is untouched: Photoshop Document stays first.
  bool saw_save_dialog = false;
  QStringList save_filters;
  QTimer::singleShot(0, [&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    if (dialog == nullptr) {
      return;
    }
    save_filters = dialog->nameFilters();
    saw_save_dialog = true;
    dialog->reject();
  });
  require_action(window, "fileSaveAsAction")->trigger();
  CHECK(saw_save_dialog);
  CHECK(!save_filters.isEmpty());
  CHECK(!save_filters.isEmpty() && save_filters.first().startsWith(QStringLiteral("Photoshop Document")));
}

// A cancelled File > Open still remembers the folder it was showing, so the next Open
// starts there (GitHub issue 183).
void ui_open_dialog_cancel_remembers_the_folder() {
  ensure_artifact_dir();
  SettingsValueRestorer last_open_directory_restorer(QStringLiteral("lastOpenDirectory"));
  const auto start = QFileInfo(QStringLiteral("test-artifacts")).absoluteFilePath();
  const auto browsed = start + QStringLiteral("/open-cancel-folder");
  CHECK(QDir().mkpath(browsed));
  patchy::ui::app_settings().setValue(QStringLiteral("lastOpenDirectory"), start);

  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);
  bool answered = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    dialog->setDirectory(browsed);
    QApplication::processEvents();
    answered = true;
    dialog->reject();
  }));
  require_action(window, "fileOpenAction")->trigger();
  QApplication::processEvents();
  CHECK(answered);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before);
  auto settings = patchy::ui::app_settings();
  settings.sync();
  CHECK(QFileInfo(settings.value(QStringLiteral("lastOpenDirectory")).toString()).absoluteFilePath() ==
        QFileInfo(browsed).absoluteFilePath());
}

void ui_open_dialog_opens_every_selected_file() {
  // File > Open is multi-select: every picked file opens as its own document in
  // dialog order and the last one ends up active, the same loop a multi-file
  // drop runs.
  ensure_artifact_dir();
  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  SettingsValueRestorer recent_folders_restorer(QStringLiteral("recentFolders"));
  SettingsValueRestorer last_open_directory_restorer(QStringLiteral("lastOpenDirectory"));
  const auto dir = QFileInfo(QStringLiteral("test-artifacts")).absoluteFilePath();
  const QStringList names{QStringLiteral("open-multi-a.png"), QStringLiteral("open-multi-b.png")};
  QStringList paths;
  for (const auto& name : names) {
    QImage image(48, 32, QImage::Format_RGB32);
    image.fill(QColor(90, 150, 210));
    paths.push_back(dir + QLatin1Char('/') + name);
    CHECK(image.save(paths.back()));
  }

  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);
  QStringList picked;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("openFileDialog")));
    CHECK(dialog != nullptr);
    CHECK(dialog->fileMode() == QFileDialog::ExistingFiles);
    dialog->setDirectory(dir);
    // Qt's typed form for several files: "a" "b" (the widget dialog parses the quotes).
    auto* name_edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
    CHECK(name_edit != nullptr);
    name_edit->setText(QStringLiteral("\"%1\" \"%2\"").arg(names[0], names[1]));
    QApplication::processEvents();
    picked = dialog->selectedFiles();
    static_cast<QDialog*>(dialog)->accept();
  }));
  require_action(window, "fileOpenAction")->trigger();
  QApplication::processEvents();

  CHECK(picked.size() == 2);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before + 2);
  if (!picked.isEmpty()) {
    CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::active_session_path(window)).absoluteFilePath() ==
          QFileInfo(picked.last()).absoluteFilePath());
  }
  // Every opened file went through the recent-files bookkeeping, not only the last.
  QStringList recent;
  {
    auto settings = patchy::ui::app_settings();
    settings.sync();
    for (const auto& entry : settings.value(QStringLiteral("recentFiles")).toStringList()) {
      recent.push_back(QFileInfo(entry).absoluteFilePath());
    }
  }
  for (const auto& path : paths) {
    CHECK(recent.contains(QFileInfo(path).absoluteFilePath()));
  }
}

// Windows ARM64 (docs/auto-update.md): an ARM64 build reads only the "windows-arm64" entry;
// an x64 build emulated on an ARM64 PC prefers it, so its next update is the native build,
// and falls back to "windows" while the manifest has no ARM64 entry.
void update_platform_prefers_windows_arm64_on_arm64_pcs() {
  using patchy::ui::windows_update_platforms;
  const auto arm64 = QStringLiteral("windows-arm64");
  const auto x64 = QStringLiteral("windows");
  CHECK(windows_update_platforms(false, false) == QStringList{x64});
  CHECK(windows_update_platforms(false, true) == (QStringList{arm64, x64}));
  CHECK(windows_update_platforms(true, true) == QStringList{arm64});
  CHECK(windows_update_platforms(true, false) == QStringList{arm64});
#if defined(Q_OS_WIN)
  CHECK(!patchy::ui::current_update_platforms().isEmpty());
#if defined(Q_PROCESSOR_ARM_64)
  CHECK(patchy::ui::current_update_platforms() == QStringList{arm64});
#else
  CHECK(patchy::ui::current_update_platforms().back() == x64);
#endif
  CHECK(patchy::ui::current_update_platform() == patchy::ui::current_update_platforms().front());
#endif

  const QByteArray both = R"({"platforms": {
    "windows": {"version": "0.2", "download_url": "https://rtsoft.com/patchy/PatchyWindowsInstaller.exe",
                "installer_url": "https://rtsoft.com/v0.2/PatchyWindowsInstaller.exe", "installer_size": 100,
                "installer_sha256": "0000000000000000000000000000000000000000000000000000000000000001"},
    "windows-arm64": {"version": "0.2",
                "download_url": "https://rtsoft.com/patchy/PatchyWindowsArm64Installer.exe",
                "installer_url": "https://rtsoft.com/v0.2/PatchyWindowsArm64Installer.exe", "installer_size": 200,
                "installer_sha256": "0000000000000000000000000000000000000000000000000000000000000002"}
  }})";
  const auto emulated = patchy::ui::inspect_update_manifest(both, windows_update_platforms(false, true),
                                                            QStringLiteral("0.1"));
  CHECK(emulated.status == patchy::ui::UpdateCheckStatus::UpdateAvailable);
  CHECK(emulated.update.has_value());
  if (emulated.update.has_value()) {
    CHECK(emulated.update->platform == arm64);
    CHECK(emulated.update->installer_url ==
          QUrl(QStringLiteral("https://rtsoft.com/v0.2/PatchyWindowsArm64Installer.exe")));
    CHECK(emulated.update->installer_size == 200);
    CHECK(patchy::ui::update_has_installer(*emulated.update));
  }
  const auto native_x64 =
      patchy::ui::inspect_update_manifest(both, windows_update_platforms(false, false), QStringLiteral("0.1"));
  CHECK(native_x64.update.has_value() && native_x64.update->platform == x64 &&
        native_x64.update->installer_size == 100);
  // The same version on both sides is no update, even though it would change architecture.
  CHECK(patchy::ui::inspect_update_manifest(both, windows_update_platforms(false, true), QStringLiteral("0.2")).status ==
        patchy::ui::UpdateCheckStatus::NoUpdateAvailable);

  const QByteArray x64_only = R"({"platforms": {
    "windows": {"version": "0.2", "download_url": "https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"}
  }})";
  const auto fallback =
      patchy::ui::inspect_update_manifest(x64_only, windows_update_platforms(false, true), QStringLiteral("0.1"));
  CHECK(fallback.update.has_value() && fallback.update->platform == x64);
  // An ARM64 build never falls back to the x64 installer.
  const auto arm64_build =
      patchy::ui::inspect_update_manifest(x64_only, windows_update_platforms(true, true), QStringLiteral("0.1"));
  CHECK(arm64_build.status == patchy::ui::UpdateCheckStatus::MissingPlatform);
  CHECK(arm64_build.platform == arm64);
  CHECK(!arm64_build.update.has_value());
}

// Intel Macs (docs/auto-update.md): an x86_64 build reads only the "macos-x64" entry, so a
// manifest whose "macos" entry names the Apple silicon dmg never offers it that file.
void update_platform_keeps_intel_macs_off_the_apple_silicon_dmg() {
  using patchy::ui::mac_update_platforms;
  const auto arm64 = QStringLiteral("macos");
  const auto x64 = QStringLiteral("macos-x64");
  CHECK(mac_update_platforms(false) == QStringList{arm64});
  CHECK(mac_update_platforms(true) == QStringList{x64});
#if defined(Q_OS_MACOS)
#if defined(Q_PROCESSOR_X86_64)
  CHECK(patchy::ui::current_update_platforms() == QStringList{x64});
#else
  CHECK(patchy::ui::current_update_platforms() == QStringList{arm64});
#endif
#endif

  const QByteArray arm64_only = R"({"platforms": {
    "macos": {"version": "0.2", "download_url": "https://rtsoft.com/patchy/PatchyMacOS.dmg"}
  }})";
  const auto apple_silicon =
      patchy::ui::inspect_update_manifest(arm64_only, mac_update_platforms(false), QStringLiteral("0.1"));
  CHECK(apple_silicon.update.has_value() && apple_silicon.update->platform == arm64);
  const auto intel = patchy::ui::inspect_update_manifest(arm64_only, mac_update_platforms(true), QStringLiteral("0.1"));
  CHECK(intel.status == patchy::ui::UpdateCheckStatus::MissingPlatform);
  CHECK(intel.platform == x64);
  CHECK(!intel.update.has_value());

  const QByteArray both = R"({"platforms": {
    "macos": {"version": "0.2", "download_url": "https://rtsoft.com/patchy/PatchyMacOS.dmg"},
    "macos-x64": {"version": "0.2", "download_url": "https://rtsoft.com/patchy/PatchyMacOSIntel.dmg"}
  }})";
  const auto intel_entry =
      patchy::ui::inspect_update_manifest(both, mac_update_platforms(true), QStringLiteral("0.1"));
  CHECK(intel_entry.update.has_value() && intel_entry.update->platform == x64);
  if (intel_entry.update.has_value()) {
    CHECK(intel_entry.update->download_url == QUrl(QStringLiteral("https://rtsoft.com/patchy/PatchyMacOSIntel.dmg")));
  }
}

// Save dialogs: the file name follows the picked file type, and the picked type wins over
// a typed extension of another listed type (GitHub issue 651).
const QStringList& save_name_test_filters() {
  static const QStringList filters{
      QStringLiteral("Photoshop Document (*.psd)"), QStringLiteral("PNG Image (*.png)"),
      QStringLiteral("JPEG Image (*.jpg *.jpeg)"), QStringLiteral("TIFF Image (*.tif *.tiff)"),
      QStringLiteral("GIMP Image (*.xcf *.xcf.gz)")};
  return filters;
}

void save_name_for_picked_filter_follows_the_picked_type() {
  using patchy::ui::save_name_for_picked_filter;
  const auto& filters = save_name_test_filters();
  const auto& psd = filters[0];
  const auto& png = filters[1];
  const auto& jpeg = filters[2];
  const auto& tiff = filters[3];
  const auto& xcf = filters[4];
  const auto rename = [&](const char* name, const QString& filter) {
    return save_name_for_picked_filter(QString::fromUtf8(name), filter, filters);
  };

  CHECK(rename("Test.png", jpeg) == QStringLiteral("Test.jpg"));
  CHECK(rename("Test.jpg", png) == QStringLiteral("Test.png"));
  CHECK(rename("Test.png", psd) == QStringLiteral("Test.psd"));
  CHECK(rename("C:/work/Test.png", jpeg) == QStringLiteral("C:/work/Test.jpg"));
  CHECK(rename("C:\\work\\Test.png", jpeg) == QStringLiteral("C:\\work\\Test.jpg"));
  CHECK(rename("/home/me/my.photos/Test.png", tiff) == QStringLiteral("/home/me/my.photos/Test.tif"));
  // Capitals stay capitals; mixed case takes the row's spelling.
  CHECK(rename("Test.PNG", jpeg) == QStringLiteral("Test.JPG"));
  CHECK(rename("Test.Png", jpeg) == QStringLiteral("Test.jpg"));
  // The user's variant stays when the picked row already lists it.
  CHECK(rename("Test.jpeg", jpeg) == QStringLiteral("Test.jpeg"));
  CHECK(rename("Test.JPEG", jpeg) == QStringLiteral("Test.JPEG"));
  CHECK(rename("Test.TIFF", tiff) == QStringLiteral("Test.TIFF"));
  CHECK(rename("Test.jpeg", tiff) == QStringLiteral("Test.tif"));
  CHECK(rename("Test.tiff", jpeg) == QStringLiteral("Test.jpg"));
  // Two-part extensions are one extension; unlisted ones are left alone.
  CHECK(rename("art.xcf.gz", png) == QStringLiteral("art.png"));
  CHECK(rename("art.png", xcf) == QStringLiteral("art.xcf"));
  CHECK(rename("art.xcf.gz", xcf) == QStringLiteral("art.xcf.gz"));
  CHECK(rename("notes.tar.gz", jpeg) == QStringLiteral("notes.tar.gz"));
  CHECK(rename("photo.final", jpeg) == QStringLiteral("photo.final"));
  CHECK(rename("Test", jpeg) == QStringLiteral("Test"));
  CHECK(rename("", jpeg).isEmpty());
  // A name that is only an extension, or an extension only in the folder, is no extension.
  CHECK(rename(".png", jpeg) == QStringLiteral(".png"));
  CHECK(rename("C:/shots.png/Test", jpeg) == QStringLiteral("C:/shots.png/Test"));

  // Catch-all rows keep the name as typed.
  const QStringList with_catch_all{QStringLiteral("All Supported (*.psd *.png *.jpg *.jpeg)"), psd, png, jpeg,
                                   QStringLiteral("All Files (*)"), QStringLiteral("Anything (*.*)")};
  for (const auto& row : {with_catch_all[0], with_catch_all[4], with_catch_all[5]}) {
    CHECK(save_name_for_picked_filter(QStringLiteral("Test.png"), row, with_catch_all) == QStringLiteral("Test.png"));
  }
  CHECK(save_name_for_picked_filter(QStringLiteral("Test.png"), jpeg, with_catch_all) == QStringLiteral("Test.jpg"));
  // A row whose list also holds another row's extension is still one type.
  const QStringList overlapping{png, QStringLiteral("Animated PNG (*.apng *.png)"), jpeg};
  CHECK(save_name_for_picked_filter(QStringLiteral("Test.jpg"), overlapping[1], overlapping) ==
        QStringLiteral("Test.apng"));
  CHECK(save_name_for_picked_filter(QStringLiteral("Test.png"), overlapping[1], overlapping) ==
        QStringLiteral("Test.png"));
  // Hidden-details rows ("Name (hint) (patterns)") read the last pattern list; Qt's
  // semicolon spelling works too.
  const QStringList open_style{QStringLiteral("PNG Image (*.png) (*.png)"),
                               QStringLiteral("JPEG Image (*.jpg and more) (*.jpg;*.jpeg)")};
  CHECK(save_name_for_picked_filter(QStringLiteral("Test.png"), open_style[1], open_style) ==
        QStringLiteral("Test.jpg"));

  // Unicode names keep every character but the extension.
  const auto stem = QString::fromUtf8(patchy::test::utf8_string(patchy::test::kUnicodeCombinedStem));
  const auto folder = QString::fromUtf8(patchy::test::utf8_string(patchy::test::kUnicodeDirName));
  CHECK(save_name_for_picked_filter(folder + QLatin1Char('/') + stem + QStringLiteral(".png"), jpeg, filters) ==
        folder + QLatin1Char('/') + stem + QStringLiteral(".jpg"));
}

// Picks a row of Qt's own file dialog the way a click on its type list does.
void pick_save_dialog_type_row(QFileDialog& dialog, qsizetype row) {
  auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("fileTypeCombo"));
  CHECK(combo != nullptr);
  if (combo == nullptr || row < 0 || row >= combo->count()) {
    CHECK(false);
    return;
  }
  const auto index = static_cast<int>(row);
  combo->setCurrentIndex(index);
  emit combo->activated(index);
  emit combo->textActivated(combo->itemText(index));
  QApplication::processEvents();
}

QString save_dialog_name_text(QFileDialog& dialog) {
  auto* edit = dialog.findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
  CHECK(edit != nullptr);
  return edit == nullptr ? QString() : edit->text();
}

void set_save_dialog_name_text(QFileDialog& dialog, const QString& text) {
  auto* edit = dialog.findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
  CHECK(edit != nullptr);
  if (edit != nullptr) {
    edit->setText(text);
  }
}

QString save_name_test_folder(std::u8string_view leaf) {
  const auto folder = patchy::test::unicode_artifact_dir(leaf);
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  CHECK(!error);
  return patchy::ui::to_qstring(std::filesystem::absolute(folder));
}

void ui_save_dialog_name_follows_the_picked_type() {
  const auto folder = save_name_test_folder(u8"save-name-follows-type");
  const auto filters = save_name_test_filters();
  QString png_filter = filters[1];
  QStringList seen;
  when_dialog_visible(QStringLiteral("saveNameFollowsTypeDialog"), [&](QDialog& shown) {
    auto& dialog = static_cast<QFileDialog&>(shown);
    set_save_dialog_name_text(dialog, QStringLiteral("Test.png"));
    pick_save_dialog_type_row(dialog, 2);  // JPEG
    seen << save_dialog_name_text(dialog);
    pick_save_dialog_type_row(dialog, 1);  // PNG
    seen << save_dialog_name_text(dialog);
    pick_save_dialog_type_row(dialog, 3);  // TIFF
    seen << save_dialog_name_text(dialog);
    // Qt's dialog would make this photo.jpg by itself: an unlisted extension stays.
    set_save_dialog_name_text(dialog, QStringLiteral("photo.final"));
    pick_save_dialog_type_row(dialog, 2);
    seen << save_dialog_name_text(dialog);
    set_save_dialog_name_text(dialog, QStringLiteral("Test"));
    pick_save_dialog_type_row(dialog, 0);
    seen << save_dialog_name_text(dialog);
    // A PNG name typed with JPEG picked saves as JPEG under a .jpg name.
    pick_save_dialog_type_row(dialog, 2);
    set_save_dialog_name_text(dialog, QStringLiteral("Typed.png"));
    static_cast<QDialog&>(dialog).accept();  // QFileDialog::accept is protected
  });
  const auto path = patchy::ui::get_save_file_name(nullptr, QStringLiteral("Save As"),
                                                   folder + QStringLiteral("/Start.psd"),
                                                   filters.join(QStringLiteral(";;")), &png_filter,
                                                   QStringLiteral("saveNameFollowsTypeDialog"));
  CHECK(seen == (QStringList{QStringLiteral("Test.jpg"), QStringLiteral("Test.png"), QStringLiteral("Test.tif"),
                             QStringLiteral("photo.final"), QStringLiteral("Test")}));
  CHECK(QFileInfo(path).fileName() == QStringLiteral("Typed.jpg"));
  CHECK(QFileInfo(path).absolutePath() == QFileInfo(folder).absoluteFilePath());
  CHECK(png_filter == filters[2]);
}

void ui_save_dialog_asks_before_replacing_the_renamed_file() {
  const auto folder = save_name_test_folder(u8"save-name-replace");
  const auto taken = folder + QStringLiteral("/Taken.jpg");
  {
    QFile file(taken);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write("not a real jpeg") > 0);
  }
  const auto filters = save_name_test_filters();
  const auto run = [&](QMessageBox::StandardButton answer, QString* reopened_name, bool* asked) {
    int step = 0;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, guarded([&] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveNameReplaceDialog")));
      if (step == 0 || step == 2) {
        if (dialog == nullptr || !dialog->isVisible()) {
          return;
        }
        if (step == 2) {
          *reopened_name = save_dialog_name_text(*dialog);
          step = 3;
          dialog->reject();
          return;
        }
        pick_save_dialog_type_row(*dialog, 2);  // JPEG
        set_save_dialog_name_text(*dialog, QStringLiteral("Taken.png"));
        step = 1;
        static_cast<QDialog*>(dialog)->accept();  // QFileDialog::accept is protected
        return;
      }
      if (step == 1) {
        auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveReplaceRenamedFileMessageBox")));
        if (box == nullptr || !box->isVisible()) {
          return;
        }
        *asked = box->text().contains(QStringLiteral("Taken.jpg"));
        step = 2;
        box->button(answer)->click();
      }
    }));
    poll.start();
    auto path = patchy::ui::get_save_file_name(nullptr, QStringLiteral("Save As"), folder + QStringLiteral("/Start.psd"),
                                               filters.join(QStringLiteral(";;")), nullptr,
                                               QStringLiteral("saveNameReplaceDialog"));
    poll.stop();
    return path;
  };

  // No goes back to the dialog with the new name; cancelling there saves nothing.
  QString reopened;
  bool asked = false;
  CHECK(run(QMessageBox::No, &reopened, &asked).isEmpty());
  CHECK(asked);
  CHECK(reopened == QStringLiteral("Taken.jpg"));

  // Yes takes the renamed file.
  asked = false;
  const auto replaced = run(QMessageBox::Yes, &reopened, &asked);
  CHECK(asked);
  CHECK(QFileInfo(replaced).fileName() == QStringLiteral("Taken.jpg"));
}

// File > Save As on a real document: picking JPEG turns Test.png into Test.jpg.
void ui_save_as_name_follows_the_picked_type() {
  auto&& [window, canvas] = ShownWindowFixture{};
  QStringList seen;
  bool saw_dialog = false;
  when_dialog_visible(QStringLiteral("saveAsFileDialog"), [&](QDialog& shown) {
    auto& dialog = static_cast<QFileDialog&>(shown);
    const auto filters = dialog.nameFilters();
    qsizetype jpeg_row = -1;
    qsizetype png_row = -1;
    for (qsizetype i = 0; i < filters.size(); ++i) {
      if (filters[i].startsWith(QStringLiteral("JPEG Image ("))) {
        jpeg_row = i;
      } else if (filters[i].startsWith(QStringLiteral("PNG Image ("))) {
        png_row = i;
      }
    }
    CHECK(jpeg_row >= 0);
    CHECK(png_row >= 0);
    set_save_dialog_name_text(dialog, QStringLiteral("Test.png"));
    pick_save_dialog_type_row(dialog, jpeg_row);
    seen << save_dialog_name_text(dialog);
    pick_save_dialog_type_row(dialog, png_row);
    seen << save_dialog_name_text(dialog);
    saw_dialog = true;
    dialog.reject();
  });
  require_action(window, "fileSaveAsAction")->trigger();
  CHECK(saw_dialog);
  CHECK(seen == (QStringList{QStringLiteral("Test.jpg"), QStringLiteral("Test.png")}));
}

// A Photoshop template (.psdt, GitHub issue 767) is a PSD inside. It opens as an untitled
// document named after the template: no file path, not modified, Save goes to Save As
// with a .psd name, the template's bytes stay as they were, and opening it again gives
// another document. Save As offers Photoshop Template; a document saved as one stays tied
// to that file, Revert included.
void ui_photoshop_template_opens_untitled_and_saves() {
  using Access = patchy::ui::MainWindowTestAccess;
  SettingsValueRestorer recent_files_restorer(QStringLiteral("recentFiles"));
  const auto folder = save_name_test_folder(u8"psdt");
  const auto stem = patchy::ui::to_qstring(patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem));
  const auto source_psd = QDir(folder).filePath(QStringLiteral("source.psd"));
  const auto template_path = QDir(folder).filePath(stem + QStringLiteral(" poster.psdt"));
  const auto saved_template = QDir(folder).filePath(stem + QStringLiteral(" saved.psdt"));
  for (const auto& stale : {source_psd, template_path, saved_template}) {
    QFile::remove(stale);
  }
  std::size_t layer_count = 0;
  {
    patchy::ui::MainWindow writer;
    Access::create_document(writer, 40, 30);
    patchy::PixelBuffer pixels(40, 30, patchy::PixelFormat::rgba8());
    pixels.clear(128);
    Access::document(writer).add_pixel_layer("Top", std::move(pixels));
    layer_count = std::as_const(Access::document(writer)).layers().size();
    CHECK(layer_count > 1U);  // layered, so Save As suggests a PSD
    CHECK(Access::save_document_to_path(writer, source_psd));
  }
  CHECK(QFile::copy(source_psd, template_path));
  const auto file_bytes = [](const QString& path) {
    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    return file.readAll();
  };
  const auto template_bytes = file_bytes(template_path);
  CHECK(template_bytes.startsWith("8BPS"));

  CHECK(patchy::ui::MainWindow::openable_file_extensions().contains(QStringLiteral("psdt")));

  auto&& [window, canvas] = ShownWindowFixture{};
  const auto before = Access::session_count(window);
  {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(template_path)});
    QDragEnterEvent enter(drag_event_position(QPoint(50, 50)), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    CHECK(Access::accept_open_file_drag(window, &enter));
  }

  // What the Save As dialog shows when Save or Save As opens it; the dialog is cancelled.
  struct SaveAsDialog {
    bool shown{false};
    QString name;
    QString picked_type;
    QStringList types;
  };
  const auto cancelled_save_dialog = [&](const std::function<bool()>& start, bool capture_types = false) {
    SaveAsDialog seen;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, guarded([&] {
      auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
      if (dialog == nullptr || !dialog->isVisible()) {
        return;
      }
      poll.stop();
      seen.shown = true;
      const auto selected = dialog->selectedFiles();
      seen.name = selected.isEmpty() ? QString() : QFileInfo(selected.first()).fileName();
      seen.picked_type = dialog->selectedNameFilter();
      seen.types = dialog->nameFilters();
      if (auto* type_combo = dialog->findChild<QComboBox*>(QStringLiteral("fileTypeCombo"));
          capture_types && type_combo != nullptr) {
        // Review capture: the open type list alone (the dialog around it shows folders).
        type_combo->showPopup();
        QApplication::processEvents();
        if (auto* popup = type_combo->view()->window(); popup != nullptr && popup->isVisible()) {
          ensure_artifact_dir();
          popup->grab().save(QStringLiteral("test-artifacts/save_as_template_type_list.png"));
        }
        type_combo->hidePopup();
      }
      dialog->reject();
    }));
    poll.start();
    CHECK(!start());
    poll.stop();
    return seen;
  };

  // Open: a new untitled document named after the template.
  Access::open_document_path(window, template_path);
  QApplication::processEvents();
  CHECK(Access::session_count(window) == before + 1U);
  CHECK(Access::active_session_path(window).isEmpty());
  CHECK(Access::active_session_title(window) == stem + QStringLiteral(" poster"));
  CHECK(!Access::active_session_is_modified(window));
  CHECK(std::as_const(Access::document(window)).width() == 40);
  CHECK(std::as_const(Access::document(window)).layers().size() == layer_count);
  CHECK(!require_action(window, "fileRevertAction")->isEnabled());
  {
    // The template is in the recent list, so it can be opened again from there.
    auto settings = patchy::ui::app_settings();
    settings.sync();
    const auto recent = settings.value(QStringLiteral("recentFiles")).toStringList();
    CHECK(std::any_of(recent.cbegin(), recent.cend(), [&](const QString& entry) {
      return QFileInfo(entry) == QFileInfo(template_path);
    }));
  }

  // Save asks for a name, suggesting a PSD; the template keeps its bytes.
  const auto save = cancelled_save_dialog([&] { return Access::save_document(window); }, /*capture_types*/ true);
  CHECK(save.shown);
  CHECK(save.name == stem + QStringLiteral(" poster.psd"));
  CHECK(save.picked_type.startsWith(QStringLiteral("Photoshop Document (")));
  CHECK(save.types.size() > 2);
  if (save.types.size() > 2) {
    CHECK(save.types[0] == QStringLiteral("Photoshop Document (*.psd *.psb)"));
    CHECK(save.types[1] == QStringLiteral("Photoshop Template (*.psdt)"));
  }
  CHECK(file_bytes(template_path) == template_bytes);
  CHECK(Access::active_session_path(window).isEmpty());

  // Opening the template again is a second new document, not a jump to the first.
  Access::open_document_path_as_user(window, template_path);
  QApplication::processEvents();
  CHECK(Access::session_count(window) == before + 2U);
  CHECK(Access::active_session_path(window).isEmpty());

  // Save As with Photoshop Template picked: the name takes .psdt, also one typed without
  // an extension, and the document is then that file.
  bool saw_dialog = false;
  QStringList names;
  when_dialog_visible(QStringLiteral("saveAsFileDialog"), [&](QDialog& shown) {
    auto& dialog = static_cast<QFileDialog&>(shown);
    saw_dialog = true;
    set_save_dialog_name_text(dialog, QStringLiteral("Typed.psd"));
    pick_save_dialog_type_row(dialog, 1);
    names << save_dialog_name_text(dialog);
    pick_save_dialog_type_row(dialog, 0);
    names << save_dialog_name_text(dialog);
    pick_save_dialog_type_row(dialog, 1);
    set_save_dialog_name_text(dialog, QDir::toNativeSeparators(saved_template.left(saved_template.size() - 5)));
    shown.accept();
  });
  require_action(window, "fileSaveAsAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);
  CHECK(names == (QStringList{QStringLiteral("Typed.psdt"), QStringLiteral("Typed.psd")}));
  CHECK(QFileInfo::exists(saved_template));
  CHECK(QFileInfo(Access::active_session_path(window)) == QFileInfo(saved_template));
  CHECK(Access::active_session_title(window) == QFileInfo(saved_template).fileName());
  CHECK(!Access::active_session_is_modified(window));
  const auto saved_bytes = file_bytes(saved_template);
  CHECK(saved_bytes.startsWith(QByteArray("8BPS\x00\x01", 6)));  // a PSD, version 1

  // Save now writes the template in place, and Save As starts on the template type.
  {
    bool dialog_seen = false;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, [&] {
      if (auto* dialog = find_top_level_dialog(QStringLiteral("saveAsFileDialog")); dialog != nullptr) {
        dialog_seen = true;
        static_cast<QDialog*>(dialog)->reject();
      }
    });
    poll.start();
    CHECK(Access::save_document(window));
    poll.stop();
    CHECK(!dialog_seen);
  }
  const auto save_as = cancelled_save_dialog([&] {
    require_action(window, "fileSaveAsAction")->trigger();
    return false;
  });
  CHECK(save_as.shown);
  CHECK(save_as.name == QFileInfo(saved_template).fileName());
  CHECK(save_as.picked_type == QStringLiteral("Photoshop Template (*.psdt)"));

  // Revert reloads the template into the same document, still tied to the file.
  const auto tied_sessions = Access::session_count(window);
  CHECK(require_action(window, "fileRevertAction")->isEnabled());
  require_action(window, "fileRevertAction")->trigger();
  QApplication::processEvents();
  CHECK(Access::session_count(window) == tied_sessions);
  CHECK(QFileInfo(Access::active_session_path(window)) == QFileInfo(saved_template));

  // The saved template opens like any other: a new untitled document with its layers.
  Access::open_document_path_as_user(window, saved_template);
  QApplication::processEvents();
  CHECK(Access::session_count(window) == tied_sessions + 1U);
  CHECK(Access::active_session_path(window).isEmpty());
  CHECK(Access::active_session_title(window) == stem + QStringLiteral(" saved"));
  CHECK(std::as_const(Access::document(window)).width() == 40);
  CHECK(std::as_const(Access::document(window)).layers().size() == layer_count);
}

void update_manifest_parser_handles_supported_cases() {
  const QByteArray newer_manifest = R"({
    "platforms": {
      "windows": {
        "version": "0.2",
        "download_url": "https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"
      },
      "macos": {
        "version": "0.3.0",
        "download_url": "https://rtsoft.com/patchy/PatchyMacOS.dmg"
      }
    }
  })";
  const auto update = patchy::ui::parse_update_manifest(newer_manifest, QStringLiteral("windows"),
                                                        QStringLiteral("0.1.0"));
  CHECK(update.has_value());
  CHECK(update->platform == QStringLiteral("windows"));
  CHECK(update->version == QStringLiteral("0.2"));
  CHECK(update->download_url == QUrl(QStringLiteral("https://rtsoft.com/patchy/PatchyWindowsInstaller.exe")));
  const auto update_result =
      patchy::ui::inspect_update_manifest(newer_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"));
  CHECK(update_result.status == patchy::ui::UpdateCheckStatus::UpdateAvailable);
  CHECK(update_result.update.has_value());
  CHECK(update_result.latest_version == QStringLiteral("0.2"));
  CHECK(!patchy::ui::update_version_is_newer(QStringLiteral("0.2.0"), QStringLiteral("0.2")));
  CHECK(!patchy::ui::update_version_is_newer(QStringLiteral("0.2"), QStringLiteral("0.2.0")));
  CHECK(patchy::ui::update_version_is_newer(QStringLiteral("0.10"), QStringLiteral("0.2")));
  CHECK(!patchy::ui::update_version_is_newer(QStringLiteral("0.1.0"), QStringLiteral("0.1.0")));
  CHECK(!patchy::ui::update_version_is_newer(QStringLiteral("0.0.9"), QStringLiteral("0.1.0")));

  const QByteArray equal_manifest = R"({
    "platforms": {
      "windows": {
        "version": "0.1.0",
        "download_url": "https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"
      }
    }
  })";
  CHECK(!patchy::ui::parse_update_manifest(equal_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"))
             .has_value());
  const auto equal_result =
      patchy::ui::inspect_update_manifest(equal_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"));
  CHECK(equal_result.status == patchy::ui::UpdateCheckStatus::NoUpdateAvailable);
  CHECK(equal_result.latest_version == QStringLiteral("0.1.0"));
  const QByteArray lower_manifest = R"({
    "platforms": {
      "windows": {
        "version": "0.0.9",
        "download_url": "https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"
      }
    }
  })";
  CHECK(!patchy::ui::parse_update_manifest(lower_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"))
             .has_value());
  CHECK(!patchy::ui::parse_update_manifest(newer_manifest, QStringLiteral("linux"), QStringLiteral("0.1.0"))
             .has_value());
  const auto missing_platform_result =
      patchy::ui::inspect_update_manifest(newer_manifest, QStringLiteral("linux"), QStringLiteral("0.1.0"));
  CHECK(missing_platform_result.status == patchy::ui::UpdateCheckStatus::MissingPlatform);
  // A manifest that does carry a linux entry parses for the linux platform id.
  const QByteArray linux_manifest = R"({
    "platforms": {
      "linux": {
        "version": "0.2",
        "download_url": "https://rtsoft.com/patchy/Patchy.flatpak"
      }
    }
  })";
  const auto linux_update =
      patchy::ui::parse_update_manifest(linux_manifest, QStringLiteral("linux"), QStringLiteral("0.1.0"));
  CHECK(linux_update.has_value());
  CHECK(linux_update->platform == QStringLiteral("linux"));
  CHECK(linux_update->download_url == QUrl(QStringLiteral("https://rtsoft.com/patchy/Patchy.flatpak")));
  CHECK(linux_update->appimage_url.isEmpty());
  // The optional appimage_url (a permanent manifest key) is what an AppImage copy downloads;
  // a malformed one is dropped and the update is still offered.
  const auto with_appimage_url = [](const QString& value) {
    return patchy::ui::parse_update_manifest(QStringLiteral(R"({"platforms": {"linux": {"version": "0.2",
        "download_url": "https://rtsoft.com/patchy/Patchy.flatpak", "appimage_url": %1}}})")
                                                 .arg(value)
                                                 .toUtf8(),
                                             QStringLiteral("linux"), QStringLiteral("0.1.0"));
  };
  const auto appimage_update = with_appimage_url(QStringLiteral("\"https://rtsoft.com/patchy/Patchy.AppImage\""));
  CHECK(appimage_update.has_value());
  CHECK(appimage_update->appimage_url == QUrl(QStringLiteral("https://rtsoft.com/patchy/Patchy.AppImage")));
  const auto bad_appimage_update = with_appimage_url(QStringLiteral("\"not a url\""));
  CHECK(bad_appimage_update.has_value() && bad_appimage_update->appimage_url.isEmpty());

  // The AppImage an AppImage copy installs by itself (permanent keys appimage_install_url,
  // _size, _sha256 and appimage_min_version): all three or none, https, and only from this
  // repository's GitHub releases, since no publisher signature backs it.
  const QString appimage_sha(64, QLatin1Char('c'));
  const auto with_appimage_install = [&appimage_sha](const QString& url, const QString& extra = {}) {
    return patchy::ui::parse_update_manifest(
        QStringLiteral(R"({"platforms": {"linux": {"version": "0.2", "download_url": "https://rtsoft.com/p.flatpak",
            "appimage_install_url": "%1", "appimage_install_size": 1000, "appimage_install_sha256": "%2"%3}}})")
            .arg(url, appimage_sha, extra)
            .toUtf8(),
        QStringLiteral("linux"), QStringLiteral("0.1.0"));
  };
  const auto pinned_release =
      QStringLiteral("https://github.com/SethRobinson/Patchy/releases/download/v0.2/PatchyLinux.AppImage");
  const auto installable = with_appimage_install(pinned_release);
  CHECK(installable.has_value() && patchy::ui::update_has_appimage_install(*installable));
  CHECK(installable.has_value() && installable->appimage_install_url == QUrl(pinned_release));
  CHECK(installable.has_value() && installable->appimage_install_size == 1000);
  CHECK(installable.has_value() && installable->appimage_install_sha256 == appimage_sha.toLatin1());
  CHECK(installable.has_value() && !patchy::ui::update_has_installer(*installable));
  const auto elsewhere = with_appimage_install(QStringLiteral("https://example.com/PatchyLinux.AppImage"));
  CHECK(elsewhere.has_value() && !patchy::ui::update_has_appimage_install(*elsewhere));
  const auto other_repo = with_appimage_install(
      QStringLiteral("https://github.com/someone/Patchy/releases/download/v0.2/PatchyLinux.AppImage"));
  CHECK(other_repo.has_value() && !patchy::ui::update_has_appimage_install(*other_repo));
  const auto switched_off = with_appimage_install(pinned_release, QStringLiteral(R"(, "appimage_min_version": "0.2")"));
  CHECK(switched_off.has_value() && !patchy::ui::update_has_appimage_install(*switched_off));
  const auto still_on = with_appimage_install(pinned_release, QStringLiteral(R"(, "appimage_min_version": "0.1")"));
  CHECK(still_on.has_value() && patchy::ui::update_has_appimage_install(*still_on));
  CHECK(linux_update.has_value() && !patchy::ui::update_has_appimage_install(*linux_update));
  const auto invalid_manifest_result =
      patchy::ui::inspect_update_manifest(QByteArray("{"), QStringLiteral("windows"), QStringLiteral("0.1.0"));
  CHECK(invalid_manifest_result.status == patchy::ui::UpdateCheckStatus::InvalidManifest);
  CHECK(!patchy::ui::parse_update_manifest(QByteArray("{"), QStringLiteral("windows"), QStringLiteral("0.1.0"))
             .has_value());

  const QByteArray empty_url_manifest = R"({
    "platforms": {
      "windows": {
        "version": "0.2.0",
        "download_url": ""
      }
    }
  })";
  CHECK(!patchy::ui::parse_update_manifest(empty_url_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"))
             .has_value());
  const auto empty_url_result =
      patchy::ui::inspect_update_manifest(empty_url_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"));
  CHECK(empty_url_result.status == patchy::ui::UpdateCheckStatus::InvalidDownloadUrl);

  const QByteArray relative_url_manifest = R"({
    "platforms": {
      "windows": {
        "version": "0.2.0",
        "download_url": "PatchyWindowsInstaller.exe"
      }
    }
  })";
  CHECK(!patchy::ui::parse_update_manifest(relative_url_manifest, QStringLiteral("windows"), QStringLiteral("0.1.0"))
             .has_value());

  // The one-click installer fields (docs/auto-update.md) are all or nothing: an entry
  // without them, with one missing, with a non-https URL or with a malformed hash is still
  // an update, offered as a browser download.
  CHECK(!patchy::ui::update_has_installer(*update));
  const auto installer_manifest = [](const QString& extra_fields) {
    return QStringLiteral(R"({"platforms": {"windows": {"version": "0.2",
        "download_url": "https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"%1}}})")
        .arg(extra_fields)
        .toUtf8();
  };
  const auto sha = QStringLiteral("0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef");
  const auto with_installer = patchy::ui::parse_update_manifest(
      installer_manifest(QStringLiteral(R"(, "installer_url": "https://rtsoft.com/v0.2/PatchyWindowsInstaller.exe",
                                           "installer_size": 123456789, "installer_sha256": "%1")")
                             .arg(sha)),
      QStringLiteral("windows"), QStringLiteral("0.1.0"));
  CHECK(with_installer.has_value());
  if (with_installer.has_value()) {
    CHECK(patchy::ui::update_has_installer(*with_installer));
    CHECK(with_installer->installer_url == QUrl(QStringLiteral("https://rtsoft.com/v0.2/PatchyWindowsInstaller.exe")));
    CHECK(with_installer->installer_size == 123456789);
    CHECK(with_installer->installer_sha256 == sha.toLower().toLatin1());
    CHECK(with_installer->download_url == QUrl(QStringLiteral("https://rtsoft.com/patchy/PatchyWindowsInstaller.exe")));
  }
  for (const auto& fields : {
           QStringLiteral(R"(, "installer_url": "https://rtsoft.com/i.exe", "installer_size": 10)"),
           QStringLiteral(R"(, "installer_url": "https://rtsoft.com/i.exe", "installer_sha256": "%1")").arg(sha),
           QStringLiteral(R"(, "installer_size": 10, "installer_sha256": "%1")").arg(sha),
           QStringLiteral(R"(, "installer_url": "http://rtsoft.com/i.exe", "installer_size": 10,
                             "installer_sha256": "%1")").arg(sha),
           QStringLiteral(R"(, "installer_url": "https://rtsoft.com/i.exe", "installer_size": 0,
                             "installer_sha256": "%1")").arg(sha),
           QStringLiteral(R"(, "installer_url": "https://rtsoft.com/i.exe", "installer_size": 10,
                             "installer_sha256": "not-a-hash")"),
       }) {
    const auto partial =
        patchy::ui::parse_update_manifest(installer_manifest(fields), QStringLiteral("windows"), QStringLiteral("0.1.0"));
    CHECK(partial.has_value());
    CHECK(partial.has_value() && !patchy::ui::update_has_installer(*partial));
  }
  // The remote off switch: installer_min_version keeps copies older than it on the browser
  // download (a release whose self-update is broken), while newer ones still install by
  // themselves. A value that does not parse switches self-install off for everyone.
  const auto with_min_version = [&](const QString& min_version, const QString& running) {
    const auto parsed = patchy::ui::parse_update_manifest(
        installer_manifest(QStringLiteral(R"(, "installer_url": "https://rtsoft.com/v9/PatchyWindowsInstaller.exe",
                                             "installer_size": 10, "installer_sha256": "%1",
                                             "installer_min_version": %2)")
                               .arg(sha, min_version))
            .replace("\"version\": \"0.2\"", "\"version\": \"9.0\""),
        QStringLiteral("windows"), running);
    CHECK(parsed.has_value());  // still an update, whatever the switch says
    return parsed.has_value() && patchy::ui::update_has_installer(*parsed);
  };
  CHECK(!with_min_version(QStringLiteral("\"1.11\""), QStringLiteral("1.10")));
  CHECK(!with_min_version(QStringLiteral("\"1.11\""), QStringLiteral("1.9")));
  CHECK(with_min_version(QStringLiteral("\"1.11\""), QStringLiteral("1.11")));
  CHECK(with_min_version(QStringLiteral("\"1.11\""), QStringLiteral("1.12")));
  CHECK(with_min_version(QStringLiteral("\"1.10\""), QStringLiteral("1.10")));
  CHECK(!with_min_version(QStringLiteral("\"never\""), QStringLiteral("1.10")));
  CHECK(!with_min_version(QStringLiteral("\"\""), QStringLiteral("1.10")));
  CHECK(!with_min_version(QStringLiteral("111"), QStringLiteral("1.10")));  // a number, not a version string

  // A manifest chosen through PATCHY_UPDATE_MANIFEST_URL may name an http installer (a
  // local trial of the whole update); the shipped manifest never can (the fourth case above).
  {
    const auto previous = qgetenv("PATCHY_UPDATE_MANIFEST_URL");
    qputenv("PATCHY_UPDATE_MANIFEST_URL", "http://127.0.0.1:1/latest_version.json");
    const auto local = patchy::ui::parse_update_manifest(
        installer_manifest(QStringLiteral(R"(, "installer_url": "http://127.0.0.1:1/i.exe", "installer_size": 10,
                                             "installer_sha256": "%1")")
                               .arg(sha)),
        QStringLiteral("windows"), QStringLiteral("0.1.0"));
    if (previous.isEmpty()) {
      qunsetenv("PATCHY_UPDATE_MANIFEST_URL");
    } else {
      qputenv("PATCHY_UPDATE_MANIFEST_URL", previous);
    }
    CHECK(local.has_value() && patchy::ui::update_has_installer(*local));
  }
}

// main() waits a bounded time for tracked workers at quit and force-exits when
// one is still blocked in the OS: the timed wait must report a running worker,
// then succeed once it finishes, and the count must balance.
void ui_background_worker_wait_is_bounded() {
  std::atomic<bool> release{false};
  std::atomic<bool> finished{false};
  const int before = patchy::ui::tracked_background_worker_count();
  patchy::ui::run_tracked_background_worker([&release, &finished] {
    while (!release.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    finished = true;
  });
  if (patchy::ui::kBackgroundWorkRunsInline) {
    // Ran inline (single-threaded wasm): the worker could not have blocked.
    CHECK(patchy::ui::wait_for_tracked_background_workers(std::chrono::milliseconds(0)));
    return;
  }
  CHECK(patchy::ui::tracked_background_worker_count() == before + 1);
  QElapsedTimer timer;
  timer.start();
  CHECK(!patchy::ui::wait_for_tracked_background_workers(std::chrono::milliseconds(150)));
  CHECK(timer.elapsed() >= 100);
  CHECK(!finished.load());
  release = true;
  CHECK(patchy::ui::wait_for_tracked_background_workers(std::chrono::seconds(10)));
  CHECK(finished.load());
  CHECK(patchy::ui::tracked_background_worker_count() == before);
}

void ui_update_manifest_url_honors_environment_override() {
  {
    const UpdateManifestUrlOverride override(QStringLiteral("http://127.0.0.1:1/custom.json"));
    CHECK(patchy::ui::update_manifest_url() == QUrl(QStringLiteral("http://127.0.0.1:1/custom.json")));
  }
  CHECK(patchy::ui::update_manifest_url().host() == QStringLiteral("raw.githubusercontent.com"));
}

// The request resolves its host on a detached thread and only then talks to the
// server (GitHub issue 48): the whole path, resolver included, must deliver the
// manifest to the owner's thread.
void ui_update_check_fetches_manifest_after_resolving_host() {
  ManifestServer server(R"({"platforms": {"windows": {"version": "9.9", "download_url": "https://rtsoft.com/w.exe"},
                                          "windows-arm64": {"version": "9.9", "download_url": "https://rtsoft.com/wa.exe"},
                                          "macos": {"version": "9.9", "download_url": "https://rtsoft.com/m.dmg"},
                                          "macos-x64": {"version": "9.9", "download_url": "https://rtsoft.com/mx.dmg"},
                                          "linux": {"version": "9.9", "download_url": "https://rtsoft.com/l.flatpak"}}})");
  const UpdateManifestUrlOverride override(server.manifest_url());
  QObject owner;
  std::optional<patchy::ui::UpdateCheckResult> result;
  patchy::ui::request_update_check(&owner, QStringLiteral("0.1.0"),
                                   [&result](patchy::ui::UpdateCheckResult value) { result = std::move(value); });
  CHECK(process_events_until([&] { return result.has_value(); }, 15000));
  CHECK(result.has_value());
  if (result.has_value()) {
    CHECK(result->status == patchy::ui::UpdateCheckStatus::UpdateAvailable);
    CHECK(result->latest_version == QStringLiteral("9.9"));
  }
  CHECK(server.requests() == 1);
}

// An unresolvable host fails the check without a request, and an owner destroyed
// while the resolver is still out never hears back (no dangling post at quit).
void ui_update_check_reports_unresolvable_host_and_drops_destroyed_owner() {
  const UpdateManifestUrlOverride override(QStringLiteral("https://patchy-no-such-host.invalid/latest_version.json"));
  {
    QObject owner;
    std::optional<patchy::ui::UpdateCheckResult> result;
    patchy::ui::request_update_check(&owner, QStringLiteral("0.1.0"),
                                     [&result](patchy::ui::UpdateCheckResult value) { result = std::move(value); });
    CHECK(process_events_until([&] { return result.has_value(); }, 15000));
    if (result.has_value()) {
      CHECK(result->status == patchy::ui::UpdateCheckStatus::NetworkError);
      CHECK(result->http_status == 0);
    }
  }
  {
    bool called = false;
    {
      QObject owner;
      patchy::ui::request_update_check(&owner, QStringLiteral("0.1.0"),
                                       [&called](patchy::ui::UpdateCheckResult) { called = true; });
    }
    process_events_for(500);
    CHECK(!called);
  }
}

void ui_update_available_dialog_warns_to_close_patchy_before_installing() {
  patchy::ui::MainWindow window;
  show_window(window);

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
    CHECK(dialog != nullptr);
    // The install advice is per-platform (installer exe / DMG / Flatpak update).
#if defined(Q_OS_MACOS)
    CHECK(dialog->text().contains(QStringLiteral("drag the new Patchy into Applications")));
#elif defined(Q_OS_LINUX)
    // Installs update from the Patchy Flatpak repository (GitHub issue 28), so the
    // advice is one flatpak command: no bundle download, and --user like every
    // documented install command (no root, GitHub issue 14).
    CHECK(dialog->text().contains(QStringLiteral("flatpak update --user -y com.rtsoft.patchy")));
    CHECK(!dialog->text().contains(QStringLiteral("curl ")));
    CHECK(dialog->findChild<QAbstractButton*>(QStringLiteral("updateCopyCommandButton")) != nullptr);
#else
    CHECK(dialog->text().contains(
        QStringLiteral("Save your work and close Patchy before running the installer.")));
#endif
    // No pinned installer in this update, and the suite is not an installed copy.
    CHECK(dialog->findChild<QAbstractButton*>(QStringLiteral("updateInstallNowButton")) == nullptr);
    saw_dialog = true;
    dialog->reject();
  }));

  // Each platform gets its real download URL (the GitHub latest-release permalink that
  // latest_version.json carries), which is what the Download button opens.
#if defined(Q_OS_LINUX)
  const QUrl download_url(
      QStringLiteral("https://github.com/SethRobinson/Patchy/releases/latest/download/PatchyLinux.flatpak"));
#else
  const QUrl download_url(
      QStringLiteral("https://github.com/SethRobinson/Patchy/releases/latest/download/PatchyWindowsInstaller.exe"));
#endif
  window.show_update_available({QStringLiteral("windows"), QStringLiteral("9.9"), download_url});
  CHECK(saw_dialog);
}

// Only a copy the Windows installer made updates itself: the uninstall entry's
// InstallLocation must name the folder the app runs from.
void update_install_location_matching_ignores_case_and_separators() {
  using patchy::ui::install_location_matches;
  CHECK(install_location_matches(QStringLiteral("C:\\Users\\Me\\AppData\\Local\\Programs\\Patchy"),
                                 QStringLiteral("C:/Users/Me/AppData/Local/Programs/Patchy")));
  CHECK(install_location_matches(QStringLiteral("c:\\apps\\patchy\\"), QStringLiteral("C:/Apps/Patchy")));
  CHECK(!install_location_matches(QStringLiteral("C:\\Apps\\Patchy"), QStringLiteral("C:/Apps/Patchy 2")));
  CHECK(!install_location_matches(QStringLiteral("C:\\Apps"), QStringLiteral("C:/Apps/Patchy")));
  CHECK(!install_location_matches(QString(), QStringLiteral("C:/Apps/Patchy")));
  CHECK(!install_location_matches(QStringLiteral("C:\\Apps\\Patchy"), QString()));
  // The suites never run from an installed copy, so they never start a real update.
#ifdef Q_OS_WIN
  // Asking only reads: it never creates the uninstall entry it looks at (it once left an
  // empty Uninstall\Patchy key on every PC that ran Patchy).
  const auto has_uninstall_entry = [] {
    const QSettings uninstall(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"),
                              QSettings::NativeFormat);
    return uninstall.childGroups().contains(QStringLiteral("Patchy"), Qt::CaseInsensitive);
  };
  const bool entry_before = has_uninstall_entry();
  CHECK(!patchy::ui::installed_copy_can_self_update());
  CHECK(has_uninstall_entry() == entry_before);
#else
  CHECK(!patchy::ui::installed_copy_can_self_update());
#endif
  CHECK(patchy::ui::update_download_folder(QStringLiteral("1.10")).endsWith(QStringLiteral("/patchy-update-1.10")));
  CHECK(patchy::ui::update_download_folder(QStringLiteral("..\\1.10/x")).endsWith(QStringLiteral("/patchy-update-..1.10")));
}

// One-click update (docs/auto-update.md), Windows only: an installed copy offered an update
// with a pinned installer gets "Update Now"; without either, the browser download stays.
void ui_update_available_dialog_offers_one_click_update_for_installed_copy() {
#if defined(Q_OS_WIN)
  patchy::ui::MainWindow window;
  show_window(window);

  patchy::ui::UpdateInfo update{QStringLiteral("windows"), QStringLiteral("9.9"),
                                QUrl(QStringLiteral("https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"))};
  update.installer_url = QUrl(QStringLiteral("https://rtsoft.com/patchy/v9.9/PatchyWindowsInstaller.exe"));
  update.installer_size = 1000;
  update.installer_sha256 = QByteArray(64, 'a');

  const auto shown_with_update_now = [&window](const patchy::ui::UpdateInfo& info, QString* text) {
    bool saw_dialog = false;
    bool update_now = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
      CHECK(dialog != nullptr);
      auto* button = dialog->findChild<QAbstractButton*>(QStringLiteral("updateInstallNowButton"));
      update_now = button != nullptr;
      // Beside Update Now, a button that only downloads the installer (GitHub issue 501);
      // Update Now stays the default.
      auto* installer_only = dialog->findChild<QAbstractButton*>(QStringLiteral("updateDownloadInstallerButton"));
      CHECK((installer_only != nullptr) == update_now);
      if (button != nullptr) {
        CHECK(dialog->defaultButton() == button);
        CHECK(installer_only != nullptr && installer_only->text() == QStringLiteral("Download Installer"));
        (void)capture_widget_artifact("update_available_download_installer", *dialog);
      }
      if (text != nullptr) {
        *text = dialog->text();
      }
      saw_dialog = true;
      dialog->reject();  // never an accept: that would start the download
    }));
    window.show_update_available(info);
    CHECK(saw_dialog);
    return update_now;
  };

  QString text;
  patchy::ui::MainWindowTestAccess::set_self_update_override(window, true);
  CHECK(shown_with_update_now(update, &text));
  CHECK(text.contains(QStringLiteral("Patchy can download the update, close, install it, and start again.")));
  CHECK(!text.contains(QStringLiteral("before running the installer")));

  // The portable zip or a development build: the browser download.
  patchy::ui::MainWindowTestAccess::set_self_update_override(window, false);
  CHECK(!shown_with_update_now(update, &text));
  CHECK(text.contains(QStringLiteral("before running the installer")));

  // An installed copy and a manifest without the installer fields: the same.
  patchy::ui::MainWindowTestAccess::set_self_update_override(window, true);
  CHECK(!shown_with_update_now({QStringLiteral("windows"), QStringLiteral("9.9"), update.download_url}, nullptr));
  CHECK(!patchy::ui::MainWindowTestAccess::update_install_pending(window));
#else
  patchy::test::skip("Windows only (one-click update)");
#endif
}

// What the Download Installer button and the failure boxes open (GitHub issue 501): the file
// itself, the pinned installer when there is one.
void update_direct_download_url_prefers_the_pinned_file() {
  const QUrl page(QStringLiteral("https://github.com/SethRobinson/Patchy/releases/latest/download/PatchyWindowsInstaller.exe"));
  patchy::ui::UpdateInfo update{QStringLiteral("windows"), QStringLiteral("9.9"), page};
  CHECK(patchy::ui::update_direct_download_url(update, false) == page);
  update.installer_url = QUrl(QStringLiteral("https://github.com/SethRobinson/Patchy/releases/download/v9.9/PatchyWindowsInstaller.exe"));
  update.installer_size = 1000;
  update.installer_sha256 = QByteArray(64, 'a');
  CHECK(patchy::ui::update_direct_download_url(update, false) == update.installer_url);
  // Half a pin is no pin: the manifest's download_url.
  auto partial = update;
  partial.installer_sha256.clear();
  CHECK(patchy::ui::update_direct_download_url(partial, false) == page);
  // An AppImage copy: the manifest's AppImage, else the latest-release AppImage.
  CHECK(patchy::ui::update_direct_download_url(update, true) ==
        QUrl(QString::fromLatin1(patchy::ui::kAppImageDownloadUrl)));
  update.appimage_url = QUrl(QStringLiteral("https://example.com/PatchyLinux.AppImage"));
  CHECK(patchy::ui::update_direct_download_url(update, true) == update.appimage_url);
}

// After a one-click update the installer hands Patchy the AI apps still running the
// previous connector; the note names them and the version now installed.
void ui_update_connector_restart_notice_names_the_apps() {
  patchy::ui::MainWindow window;
  show_window(window);
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog =
        qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("updateConnectorNoticeMessageBox")));
    CHECK(dialog != nullptr);
    if (dialog != nullptr) {
      CHECK(dialog->text().contains(QStringLiteral("Claude, Codex")));
      CHECK(dialog->text().contains(QStringLiteral(PATCHY_VERSION)));
      CHECK(dialog->text().contains(QStringLiteral("Restart them")));
      saw_dialog = true;
      dialog->accept();
    }
  }));
  window.show_connector_restart_notice({QStringLiteral("Claude"), QStringLiteral("Codex")});
  CHECK(saw_dialog);
  // Nothing to name: no dialog at all.
  window.show_connector_restart_notice({});
  CHECK(find_top_level_dialog(QStringLiteral("updateConnectorNoticeMessageBox")) == nullptr);
}

// A connector an update left behind notices that another file now sits at its path
// (ui/connector_freshness.hpp); one that is still current adds nothing to its replies.
void connector_update_notice_reports_a_replaced_executable() {
  QTemporaryDir dir;
  CHECK(dir.isValid());
  const auto path = dir.filePath(QStringLiteral("patchy-mcp.exe"));
  const auto write = [&path](const QByteArray& bytes) {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size());
  };
  write("version one");
  const patchy::ui::ReplacedFileWatch watch(path);
  CHECK(!watch.replaced());
  // The update: the running file is renamed aside and a new one takes its name.
  CHECK(QFile::rename(path, path + QStringLiteral(".old-20260101000000")));
  CHECK(watch.replaced());
  write("version two, a different size");
  CHECK(watch.replaced());
  // A path with no file at the start never reports a replacement.
  const patchy::ui::ReplacedFileWatch absent(dir.filePath(QStringLiteral("absent.exe")));
  CHECK(!absent.replaced());

  // This test binary has not been replaced: no notice, and replies stay as they were.
  patchy::ui::watch_running_executable();
  CHECK(patchy::ui::connector_update_notice().isEmpty());
  QJsonObject structured{{QStringLiteral("version"), QStringLiteral("1")}};
  QJsonArray content;
  CHECK(!patchy::ui::add_connector_update_notice(structured, content));
  CHECK(structured.size() == 1 && content.isEmpty());

  // The connector's own update check words its finding for the assistant; nothing is
  // reported until a check has found a newer version.
  CHECK(patchy::ui::connector_update_available().isEmpty());
  const auto available = patchy::ui::connector_update_available_message(QStringLiteral("9.9"));
  CHECK(available.contains(QStringLiteral("Patchy 9.9 is available")));
  // The address is fixed in the code: nothing a manifest says reaches the assistant as text.
  CHECK(available.contains(QStringLiteral("https://github.com/SethRobinson/Patchy/releases/latest")));
  CHECK(available.contains(QStringLiteral("open the Patchy app")));
}

// An AppImage runs from a new /tmp/.mount_* directory each launch (docs/appimage.md), so
// the user-visible path is the .AppImage file, and only when this executable really lives
// in the mount: an AppImage'd program that starts a native Patchy leaves its own APPIMAGE
// and APPDIR behind. The attach socket then stops depending on the mount, or the user's
// Patchy and an assistant's `<file> patchy-mcp --attach` would never meet.
void appimage_environment_names_the_appimage_file() {
  CHECK(patchy::ui::appimage_file_path().isEmpty());
  CHECK(patchy::ui::user_visible_executable_path() == QCoreApplication::applicationFilePath());
  const auto plain_endpoint = patchy::ui::mcp_attachment_endpoint();
  {
    const AppImageEnvironment env("/home/someone/Apps/PatchyLinux.AppImage", appdir_containing_this_binary());
#ifdef Q_OS_LINUX
    CHECK(patchy::ui::appimage_file_path() == QStringLiteral("/home/someone/Apps/PatchyLinux.AppImage"));
    CHECK(patchy::ui::user_visible_executable_path() == QStringLiteral("/home/someone/Apps/PatchyLinux.AppImage"));
    const auto identity = (QDir::homePath() + QStringLiteral("\nappimage")).toUtf8();
    CHECK(patchy::ui::mcp_attachment_endpoint() ==
          QStringLiteral("PatchyMcp-") +
              QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex().left(32)));
    CHECK(patchy::ui::mcp_attachment_endpoint() != plain_endpoint);
    patchy::ui::AiControlPaths paths = patchy::ui::resolve_ai_control_paths();
    CHECK(paths.appimage_path == QStringLiteral("/home/someone/Apps/PatchyLinux.AppImage"));
#else
    // Windows and macOS have no AppImages; a stray APPIMAGE changes nothing.
    CHECK(patchy::ui::appimage_file_path().isEmpty());
    CHECK(patchy::ui::mcp_attachment_endpoint() == plain_endpoint);
#endif
  }
  {
    // Another program's AppImage: this binary is not under its APPDIR.
    QTemporaryDir elsewhere;
    CHECK(elsewhere.isValid());
    const AppImageEnvironment env("/home/someone/Apps/Other.AppImage", elsewhere.path().toUtf8());
    CHECK(patchy::ui::appimage_file_path().isEmpty());
    CHECK(patchy::ui::mcp_attachment_endpoint() == plain_endpoint);
  }
  {
    const AppImageEnvironment env("relative/PatchyLinux.AppImage", appdir_containing_this_binary());
    CHECK(patchy::ui::appimage_file_path().isEmpty());
  }
}

// An AppImage copy is one file the user replaces: its update prompt names that file, opens
// the AppImage download (the manifest's appimage_url, else the GitHub permalink), and
// offers no flatpak command.
void ui_update_available_dialog_offers_appimage_download() {
#if defined(Q_OS_LINUX)
  const AppImageEnvironment env("/home/someone/Apps/PatchyLinux.AppImage", appdir_containing_this_binary());
  patchy::ui::MainWindow window;
  show_window(window);

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
    CHECK(dialog != nullptr);
    CHECK(dialog->text().contains(QStringLiteral("replace this file")));
    CHECK(dialog->text().contains(QStringLiteral("/home/someone/Apps/PatchyLinux.AppImage")));
    CHECK(!dialog->text().contains(QStringLiteral("flatpak")));
    CHECK(dialog->findChild<QAbstractButton*>(QStringLiteral("updateCopyCommandButton")) == nullptr);
    CHECK(dialog->defaultButton() != nullptr &&
          dialog->defaultButton()->objectName() == QStringLiteral("updateDownloadButton"));
    saw_dialog = true;
    dialog->reject();
  }));
  window.show_update_available({QStringLiteral("linux"), QStringLiteral("9.9"),
                                QUrl(QStringLiteral(
                                    "https://github.com/SethRobinson/Patchy/releases/latest/download/PatchyLinux.flatpak"))});
  CHECK(saw_dialog);
#else
  patchy::test::skip("Linux only (AppImage update prompt)");
#endif
}

// A Homebrew cask install (docs/auto-update.md, "Homebrew on macOS") is Patchy.app directly in
// an applications folder plus the cask's Caskroom/patchy folder under a Homebrew prefix.
// Anything less (no cask folder, another cask, the bundle elsewhere or renamed) is a dmg copy.
void update_homebrew_cask_detection_needs_the_cask_folder_and_the_moved_app() {
  CHECK(patchy::ui::homebrew_upgrade_command() == QStringLiteral("brew upgrade --cask patchy"));
  const auto root = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"homebrew-cask")));
  CHECK(remove_test_scratch_dir(root));  // a clean tree, whatever an earlier run left
  const QDir dir(root);
  CHECK(dir.mkpath(QStringLiteral("brew/Caskroom/patchy/1.56")));
  CHECK(dir.mkpath(QStringLiteral("other-brew/Caskroom/some-other-app")));
  CHECK(dir.mkpath(QStringLiteral("empty-brew")));
  CHECK(dir.mkpath(QStringLiteral("file-brew/Caskroom")));
  {
    QFile not_a_folder(dir.filePath(QStringLiteral("file-brew/Caskroom/patchy")));
    CHECK(not_a_folder.open(QIODevice::WriteOnly));
  }
  CHECK(dir.mkpath(QStringLiteral("Applications/Patchy.app/Contents/MacOS")));
  CHECK(dir.mkpath(QStringLiteral("Applications/Patchy 2.app/Contents/MacOS")));
  CHECK(dir.mkpath(QStringLiteral("Downloads/Patchy.app/Contents/MacOS")));

  const auto brew = dir.filePath(QStringLiteral("brew"));
  const auto applications = dir.filePath(QStringLiteral("Applications"));
  const auto bundle = dir.filePath(QStringLiteral("Applications/Patchy.app"));
  const QStringList no_cask{dir.filePath(QStringLiteral("empty-brew")), dir.filePath(QStringLiteral("other-brew")),
                            dir.filePath(QStringLiteral("file-brew"))};
  using patchy::ui::homebrew_cask_owns_app;
  CHECK(homebrew_cask_owns_app(bundle, {brew}, {applications}));
  // Either standard prefix may hold the cask; the first missing one does not matter.
  CHECK(homebrew_cask_owns_app(bundle, no_cask + QStringList{brew}, {QStringLiteral("/nowhere"), applications}));
  // Separators, a trailing separator and the applications folder's letter case do not matter.
  // The prefix keeps its case: its Caskroom folder is looked up on disk, and the Linux run of
  // this suite has a case-sensitive file system.
  CHECK(homebrew_cask_owns_app(QDir::toNativeSeparators(bundle) + QStringLiteral("/"),
                               {QDir::toNativeSeparators(brew) + QStringLiteral("/")}, {applications.toLower()}));
  CHECK(!homebrew_cask_owns_app(bundle, no_cask, {applications}));
  CHECK(!homebrew_cask_owns_app(bundle, {}, {applications}));
  CHECK(!homebrew_cask_owns_app(bundle, {QString(), QStringLiteral("  ")}, {applications}));
  CHECK(!homebrew_cask_owns_app(bundle, {brew}, {}));
  CHECK(!homebrew_cask_owns_app(bundle, {brew}, {QString()}));
  CHECK(!homebrew_cask_owns_app(dir.filePath(QStringLiteral("Downloads/Patchy.app")), {brew}, {applications}));
  CHECK(!homebrew_cask_owns_app(dir.filePath(QStringLiteral("Applications/Patchy 2.app")), {brew}, {applications}));
  CHECK(!homebrew_cask_owns_app(dir.filePath(QStringLiteral("Applications/Missing.app")), {brew}, {applications}));
  CHECK(!homebrew_cask_owns_app(QString(), {brew}, {applications}));
  // This suite runs from a build tree, never a cask's Patchy.app.
  CHECK(!patchy::ui::running_copy_installed_by_homebrew());
  CHECK(remove_test_scratch_dir(root));
}

// The macOS prompt for a Homebrew copy shows the brew command with Copy Command as its
// default and keeps Download as the fallback; a dmg copy keeps the drag-to-Applications advice.
void ui_update_available_dialog_offers_brew_upgrade_for_homebrew_copy() {
#if defined(Q_OS_MACOS)
  patchy::ui::MainWindow window;
  show_window(window);
  const patchy::ui::UpdateInfo update{
      QStringLiteral("macos"), QStringLiteral("9.9"),
      QUrl(QStringLiteral("https://github.com/SethRobinson/Patchy/releases/latest/download/PatchyMacOS.dmg"))};
  const auto show = [&](bool homebrew) {
    patchy::ui::MainWindowTestAccess::set_homebrew_install_override(window, homebrew);
    bool saw_dialog = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = qobject_cast<patchy::ui::UpdateAvailableDialog*>(
          find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* copy = dialog->findChild<QAbstractButton*>(QStringLiteral("updateCopyCommandButton"));
      auto* download = dialog->findChild<QAbstractButton*>(QStringLiteral("updateDownloadButton"));
      CHECK(download != nullptr);
      if (homebrew) {
        CHECK(dialog->text().contains(QStringLiteral("installed with Homebrew")));
        CHECK(dialog->text().contains(QStringLiteral("brew upgrade --cask patchy")));
        CHECK(!dialog->text().contains(QStringLiteral("drag the new Patchy")));
        CHECK(copy != nullptr && dialog->defaultButton() == copy);
        (void)capture_widget_artifact("update_available_homebrew", *dialog);
      } else {
        CHECK(dialog->text().contains(QStringLiteral("drag the new Patchy into Applications")));
        CHECK(!dialog->text().contains(QStringLiteral("brew")));
        CHECK(copy == nullptr);
        CHECK(dialog->defaultButton() == download);
      }
      saw_dialog = true;
      dialog->reject();
    }));
    window.show_update_available(update);
    CHECK(saw_dialog);
  };
  show(true);
  show(false);
#else
  patchy::test::skip("macOS only (Homebrew update prompt)");
#endif
}

// The AppImage half of a one-click update (docs/auto-update.md, "AppImage"): the download is
// checked once more and renamed over the running file, which only then holds the new bytes;
// a damaged or missing download leaves the running file alone.
void update_appimage_replacement_checks_and_renames() {
  QTemporaryDir dir;
  CHECK(dir.isValid());
  const auto target = dir.filePath(QStringLiteral("PatchyLinux.AppImage"));
  const QByteArray old_bytes(4000, 'o');
  const QByteArray new_bytes(6000, 'n');
  const auto write = [](const QString& path, const QByteArray& bytes) {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size());
  };
  const auto read = [](const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  write(target, old_bytes);
  CHECK(patchy::ui::appimage_can_be_replaced(target));
  CHECK(!patchy::ui::appimage_can_be_replaced(dir.filePath(QStringLiteral("absent.AppImage"))));
  CHECK(!patchy::ui::appimage_can_be_replaced(QString()));

  const auto name = patchy::ui::appimage_update_download_name(target, QStringLiteral("9.9"));
  CHECK(name == QStringLiteral(".PatchyLinux.AppImage.update-9.9"));
  CHECK(patchy::ui::appimage_update_download_name(target, QStringLiteral("../9.9/x")) ==
        QStringLiteral(".PatchyLinux.AppImage.update-..9.9"));
  const auto downloaded = dir.filePath(name);
  const auto sha = QCryptographicHash::hash(new_bytes, QCryptographicHash::Sha256).toHex();

  patchy::ui::UpdateInstallerLaunch launch{downloaded, {}, 0, new_bytes.size(), sha, {}, target};
  CHECK(patchy::ui::replace_appimage(launch).failure == patchy::ui::UpdateLaunchFailure::InstallerMissing);
  write(downloaded, new_bytes);
  auto wrong = launch;
  wrong.expected_sha256 = QByteArray(64, '0');
  CHECK(patchy::ui::replace_appimage(wrong).failure == patchy::ui::UpdateLaunchFailure::ChecksumMismatch);
  CHECK(read(target) == old_bytes);
  CHECK(QFileInfo::exists(downloaded));

  CHECK(patchy::ui::replace_appimage(launch).started());
  CHECK(read(target) == new_bytes);
  CHECK(!QFileInfo::exists(downloaded));
#ifdef Q_OS_LINUX
  CHECK(QFileInfo(target).isExecutable());
#endif

  // A leftover download (an update cancelled at the save prompt) goes once that version runs;
  // nothing else in the folder is touched.
  write(downloaded, new_bytes);
  const auto unrelated = dir.filePath(QStringLiteral(".PatchyLinux.AppImage.update-9.8"));
  write(unrelated, old_bytes);
  patchy::ui::remove_appimage_update_download(target, QStringLiteral("9.9"));
  CHECK(!QFileInfo::exists(downloaded));
  CHECK(QFileInfo::exists(unrelated));
  CHECK(QFileInfo::exists(target));
}

// The whole AppImage one-click path on Linux, from the prompt: Update Now downloads the
// pinned AppImage beside the running file, the save prompt can still keep Patchy open, and a
// settled close hands the replacement over (captured here, then applied for real).
void ui_update_one_click_replaces_appimage_on_close() {
#if defined(Q_OS_LINUX)
  QTemporaryDir apps;
  CHECK(apps.isValid());
  const auto appimage = apps.filePath(QStringLiteral("PatchyLinux.AppImage"));
  {
    QFile running(appimage);
    CHECK(running.open(QIODevice::WriteOnly) && running.write(QByteArray(3000, 'o')) == 3000);
  }
  QByteArray new_bytes;
  for (int i = 0; i < 150000; ++i) {
    new_bytes.append(static_cast<char>(i % 239));
  }
  QTemporaryDir source_dir;
  CHECK(source_dir.isValid());
  const auto source_path = source_dir.filePath(QStringLiteral("PatchyLinux.AppImage"));
  {
    QFile source(source_path);
    CHECK(source.open(QIODevice::WriteOnly) && source.write(new_bytes) == new_bytes.size());
  }
  const AppImageEnvironment env(appimage.toUtf8(), appdir_containing_this_binary());
  CHECK(patchy::ui::appimage_file_path() == appimage);

  patchy::ui::UpdateInfo update{QStringLiteral("linux"), QStringLiteral("9.9"),
                                QUrl(QStringLiteral("https://rtsoft.com/patchy/PatchyLinux.flatpak"))};
  update.appimage_install_url = QUrl::fromLocalFile(source_path);
  update.appimage_install_size = new_bytes.size();
  update.appimage_install_sha256 = QCryptographicHash::hash(new_bytes, QCryptographicHash::Sha256).toHex();
  const auto downloaded = apps.filePath(QStringLiteral(".PatchyLinux.AppImage.update-9.9"));

  patchy::ui::MainWindow window;
  show_window(window);
  std::vector<patchy::ui::UpdateInstallerLaunch> launches;
  patchy::ui::MainWindowTestAccess::set_update_installer_launcher(
      window, [&](const patchy::ui::UpdateInstallerLaunch& launch) {
        launches.push_back(launch);
        return patchy::ui::UpdateLaunchResult{};
      });
  int exit_requests = 0;
  patchy::ui::MainWindowTestAccess::set_application_exit_hook(window, [&] { ++exit_requests; });

  bool prompt_answered = false;
  bool saw_update_now = false;
  auto save_answer = QMessageBox::Cancel;
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &window, [&] {
    if (auto* save = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveChangesMessageBox")))) {
      save->button(save_answer)->click();
      return;
    }
    if (prompt_answered) {
      return;
    }
    if (auto* prompt = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")))) {
      prompt_answered = true;
      CHECK(prompt->text().contains(QStringLiteral("replace this AppImage")));
      CHECK(prompt->findChild<QAbstractButton*>(QStringLiteral("updateCopyCommandButton")) == nullptr);
      auto* update_now = prompt->findChild<QAbstractButton*>(QStringLiteral("updateInstallNowButton"));
      saw_update_now = update_now != nullptr;
      auto* appimage_only = prompt->findChild<QAbstractButton*>(QStringLiteral("updateDownloadInstallerButton"));
      CHECK(appimage_only != nullptr && appimage_only->text() == QStringLiteral("Download AppImage"));
      CHECK(prompt->defaultButton() == update_now);
      if (update_now != nullptr) {
        update_now->click();
      } else {
        prompt->reject();
      }
    }
  });
  const auto run_update = [&] {
    prompt_answered = false;
    driver.start(10);
    window.show_update_available(update);
    process_events_for(200);
    driver.stop();
    CHECK(prompt_answered);
  };

  // Unsaved work and Cancel at the save prompt: Patchy stays open, the download is kept.
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  save_answer = QMessageBox::Cancel;
  run_update();
  CHECK(saw_update_now);
  CHECK(launches.empty());
  CHECK(window.isVisible());
  CHECK(QFileInfo(downloaded).size() == new_bytes.size());
  CHECK(exit_requests == 0);

  // Settled: the replacement is handed over for this file, the window closes, and the
  // application exit is requested once.
  save_answer = QMessageBox::Discard;
  run_update();
  CHECK(launches.size() == 1);
  CHECK(!window.isVisible());
  CHECK(exit_requests == 1);
  if (launches.size() == 1) {
    const auto& launch = launches.front();
    CHECK(launch.appimage_target == appimage);
    CHECK(QFileInfo(launch.installer_path) == QFileInfo(downloaded));
    CHECK(launch.wait_process_id == QCoreApplication::applicationPid());
    CHECK(launch.expected_size == new_bytes.size());
    // The real replacement (launch_update_installer would also start the relaunch waiter).
    CHECK(patchy::ui::replace_appimage(launch).started());
    QFile replaced(appimage);
    CHECK(replaced.open(QIODevice::ReadOnly) && replaced.readAll() == new_bytes);
  }

  // A read-only folder cannot take the rename: the prompt falls back to the download.
  const AppImageEnvironment readonly_env("/usr/bin/PatchyLinux.AppImage", appdir_containing_this_binary());
  patchy::ui::MainWindow second;
  show_window(second);
  bool saw_download_prompt = false;
  QTimer::singleShot(0, guarded([&] {
    auto* prompt = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
    CHECK(prompt != nullptr);
    if (prompt != nullptr) {
      saw_download_prompt =
          prompt->findChild<QAbstractButton*>(QStringLiteral("updateInstallNowButton")) == nullptr &&
          prompt->findChild<QAbstractButton*>(QStringLiteral("updateDownloadButton")) != nullptr;
      prompt->reject();
    }
  }));
  second.show_update_available(update);
  CHECK(saw_download_prompt);
#else
  patchy::test::skip("Linux only (AppImage one-click update)");
#endif
}

// The installer is checked again at the moment it is started: its pinned checksum, and for a
// signed Patchy the same Authenticode publisher. A file that fails either is never run.
void update_installer_is_checked_again_before_it_runs() {
  QTemporaryDir dir;
  CHECK(dir.isValid());
  const auto path = dir.filePath(QStringLiteral("PatchyWindowsInstaller.exe"));
  const QByteArray bytes(50000, 'i');
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
  }
  const auto sha = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
  CHECK(patchy::ui::file_matches_checksum(path, bytes.size(), sha));
  CHECK(patchy::ui::file_matches_checksum(path, bytes.size(), sha.toUpper()));
  CHECK(!patchy::ui::file_matches_checksum(path, bytes.size() + 1, sha));
  CHECK(!patchy::ui::file_matches_checksum(path, bytes.size(), QByteArray(64, '0')));
  CHECK(!patchy::ui::file_matches_checksum(path, 0, {}));
  CHECK(!patchy::ui::file_matches_checksum(dir.filePath(QStringLiteral("absent.exe")), bytes.size(), sha));

  using patchy::ui::FileSignature;
  using patchy::ui::installer_signer_acceptable;
  const FileSignature unsigned_file{};
  const FileSignature publisher{true, QStringLiteral("Seth A. Robinson")};
  const FileSignature someone_else{true, QStringLiteral("Someone Else")};
  CHECK(installer_signer_acceptable(publisher, publisher));
  CHECK(!installer_signer_acceptable(publisher, someone_else));
  CHECK(!installer_signer_acceptable(publisher, unsigned_file));
  // A development build has no publisher to compare with; the checksum still applies.
  CHECK(installer_signer_acceptable(unsigned_file, unsigned_file));
  CHECK(installer_signer_acceptable(unsigned_file, someone_else));

  // A swapped or damaged file is refused before anything is started.
  patchy::ui::UpdateInstallerLaunch launch{path, dir.path(), QCoreApplication::applicationPid(), bytes.size(),
                                           QByteArray(64, '0')};
#if defined(Q_OS_WIN)
  CHECK(patchy::ui::launch_update_installer(launch).failure == patchy::ui::UpdateLaunchFailure::ChecksumMismatch);
  launch.installer_path = dir.filePath(QStringLiteral("absent.exe"));
  CHECK(patchy::ui::launch_update_installer(launch).failure == patchy::ui::UpdateLaunchFailure::InstallerMissing);
#else
  CHECK(!patchy::ui::launch_update_installer(launch).started());
#endif
#if defined(Q_OS_WIN)
  // Real signatures: Qt's DLL beside the suite is signed, the suite itself and the stand-in are not.
  const auto qt_signature = patchy::ui::file_signature(
      QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("Qt6Core.dll")));
  CHECK(qt_signature.valid);
  CHECK(qt_signature.signer.contains(QStringLiteral("Qt Company")));
  CHECK(!patchy::ui::file_signature(QCoreApplication::applicationFilePath()).valid);
  CHECK(!patchy::ui::file_signature(path).valid);
#endif
}

// The whole one-click path with a file:// stand-in for the installer and the launch
// captured: a wrong checksum never reaches the installer, a cancelled save prompt or a
// launch that fails leaves Patchy open, and a settled close hands over exactly once.
void ui_update_one_click_downloads_installer_and_hands_over_on_close() {
#if defined(Q_OS_WIN)
  const auto root = patchy::ui::to_qstring(
      std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"one-click-update")));
  QDir(root).mkpath(QStringLiteral("source"));
  QByteArray installer_bytes;
  for (int i = 0; i < 180000; ++i) {
    installer_bytes.append(static_cast<char>(i % 241));
  }
  const auto source_path = QDir(root).filePath(QStringLiteral("source/PatchyWindowsInstaller.exe"));
  {
    QFile source(source_path);
    CHECK(source.open(QIODevice::WriteOnly) && source.write(installer_bytes) == installer_bytes.size());
  }
  const auto download_folder = QDir(root).filePath(QStringLiteral("download"));
  const auto downloaded_path = QDir(download_folder).filePath(QStringLiteral("PatchyWindowsInstaller.exe"));

  patchy::ui::UpdateInfo update{QStringLiteral("windows"), QStringLiteral("9.9"),
                                QUrl(QStringLiteral("https://rtsoft.com/patchy/PatchyWindowsInstaller.exe"))};
  update.installer_url = QUrl::fromLocalFile(source_path);
  update.installer_size = installer_bytes.size();
  update.installer_sha256 = QCryptographicHash::hash(installer_bytes, QCryptographicHash::Sha256).toHex();

  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::set_self_update_override(window, true);
  patchy::ui::MainWindowTestAccess::set_update_download_folder(window, download_folder);
  std::vector<patchy::ui::UpdateInstallerLaunch> launches;
  bool launcher_starts = true;
  patchy::ui::MainWindowTestAccess::set_update_installer_launcher(
      window, [&](const patchy::ui::UpdateInstallerLaunch& launch) {
        launches.push_back(launch);
        return launcher_starts
                   ? patchy::ui::UpdateLaunchResult{}
                   : patchy::ui::UpdateLaunchResult{patchy::ui::UpdateLaunchFailure::NotSigned,
                                                    QStringLiteral("Seth A. Robinson"), {}};
      });
  // A settled close ends the event loop itself (Qt's posted quit can be cancelled by a window
  // shown in the meantime); here the request is counted instead of ending the suite.
  int exit_requests = 0;
  patchy::ui::MainWindowTestAccess::set_application_exit_hook(window, [&] { ++exit_requests; });

  // Answers each dialog of one run as it appears.
  bool prompt_answered = false;
  bool saw_failure = false;
  bool saw_save_prompt = false;
  QString install_failure_text;
  auto save_answer = QMessageBox::Cancel;
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &window, [&] {
    if (auto* failure =
            qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("updateDownloadFailedMessageBox")))) {
      saw_failure = true;
      failure->reject();  // never the Download button: it opens a browser
      return;
    }
    if (auto* refused =
            qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("updateInstallFailedMessageBox")))) {
      install_failure_text = refused->text();
      refused->reject();  // never the Download button: it opens a browser
      return;
    }
    if (auto* save = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("saveChangesMessageBox")))) {
      saw_save_prompt = true;
      save->button(save_answer)->click();
      return;
    }
    if (prompt_answered) {
      return;
    }
    if (auto* prompt = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")))) {
      prompt_answered = true;
      auto* update_now = prompt->findChild<QAbstractButton*>(QStringLiteral("updateInstallNowButton"));
      CHECK(update_now != nullptr);
      if (update_now != nullptr) {
        update_now->click();
      } else {
        prompt->reject();
      }
    }
  });
  const auto run_update = [&](const patchy::ui::UpdateInfo& info) {
    prompt_answered = false;
    saw_failure = false;
    saw_save_prompt = false;
    install_failure_text.clear();
    driver.start(10);
    window.show_update_available(info);
    process_events_for(200);  // a refused installer is reported once the close event is over
    driver.stop();
    CHECK(prompt_answered);
  };

  // A download that does not match the manifest's checksum: reported, nothing kept.
  auto wrong = update;
  wrong.installer_sha256 = QCryptographicHash::hash(QByteArray("something else"), QCryptographicHash::Sha256).toHex();
  run_update(wrong);
  CHECK(saw_failure);
  CHECK(launches.empty());
  CHECK(window.isVisible());
  CHECK(!QFileInfo::exists(downloaded_path));

  // Unsaved work and Cancel at the save prompt: Patchy stays open, nothing is launched.
  require_action(window, "layerNewAction")->trigger();
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  save_answer = QMessageBox::Cancel;
  run_update(update);
  CHECK(!saw_failure);
  CHECK(saw_save_prompt);
  CHECK(launches.empty());
  CHECK(window.isVisible());
  CHECK(!patchy::ui::MainWindowTestAccess::update_install_pending(window));
  CHECK(exit_requests == 0);
  {
    QFile downloaded(downloaded_path);
    CHECK(downloaded.open(QIODevice::ReadOnly) && downloaded.readAll() == installer_bytes);
  }

  // The installer cannot be started: Patchy stays open instead of quitting un-updated.
  save_answer = QMessageBox::Discard;
  launcher_starts = false;
  run_update(update);
  CHECK(saw_save_prompt);
  CHECK(launches.size() == 1);
  CHECK(window.isVisible());
  CHECK(!patchy::ui::MainWindowTestAccess::update_install_pending(window));
  // And says why, not only that it failed.
  CHECK(install_failure_text.contains(QStringLiteral("The update was not installed.")));
  CHECK(install_failure_text.contains(QStringLiteral("is not signed by Seth A. Robinson")));
  CHECK(exit_requests == 0);

  // Settled: the installer gets this copy's folder and process id, the window closes, and
  // the application exit is requested exactly once.
  launcher_starts = true;
  run_update(update);
  CHECK(launches.size() == 2);
  if (launches.size() == 2) {
    CHECK(QFileInfo(launches.back().installer_path) == QFileInfo(downloaded_path));
    CHECK(launches.back().install_dir == QCoreApplication::applicationDirPath());
    CHECK(launches.back().wait_process_id == QCoreApplication::applicationPid());
    CHECK(launches.back().expected_size == installer_bytes.size());
    CHECK(launches.back().expected_sha256 == update.installer_sha256);
    // A launch that fails offers the installer file itself in the browser (GitHub issue 501).
    CHECK(launches.back().browser_download_url == update.installer_url);
  }
  CHECK(!window.isVisible());
  CHECK(exit_requests == 1);
#else
  patchy::test::skip("Windows only (one-click update)");
#endif
}

void ui_update_preference_defaults_startup_check_setting_to_enabled() {
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("updates/checkOnStartup"));
    settings.sync();
  }

  auto settings = patchy::ui::app_settings();
  CHECK(!settings.contains(QStringLiteral("updates/checkOnStartup")));
  CHECK(settings.value(QStringLiteral("updates/checkOnStartup"), true).toBool());
}

void ui_update_preference_persists_startup_check_setting() {
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), false);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);
    settings.sync();
  }

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    auto* check = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesCheckForUpdatesCheck"));
    CHECK(check != nullptr);
    CHECK(check->isChecked());
    check->setChecked(false);
    saw_dialog = true;
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);

  auto settings = patchy::ui::app_settings();
  CHECK(!settings.value(QStringLiteral("updates/checkOnStartup"), true).toBool());
}

// A store build (CMake PATCHY_STORE_BUILD) and PATCHY_NO_UPDATE_CHECK=1 share one switch:
// no startup request leaves the machine and Preferences offers no setting for it.
void ui_update_checks_can_be_switched_off() {
  CHECK(patchy::ui::update_checks_available());
  const EnvironmentVariableRestorer restore_switch("PATCHY_NO_UPDATE_CHECK");
  qputenv("PATCHY_NO_UPDATE_CHECK", "1");
  CHECK(!patchy::ui::update_checks_available());

  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);
    settings.sync();
  }
  ManifestServer server(R"({"platforms": {"windows": {"version": "9.9", "download_url": "https://rtsoft.com/w.exe"},
                                          "windows-arm64": {"version": "9.9", "download_url": "https://rtsoft.com/wa.exe"},
                                          "macos": {"version": "9.9", "download_url": "https://rtsoft.com/m.dmg"},
                                          "macos-x64": {"version": "9.9", "download_url": "https://rtsoft.com/mx.dmg"},
                                          "linux": {"version": "9.9", "download_url": "https://rtsoft.com/l.flatpak"}}})");
  const UpdateManifestUrlOverride override(server.manifest_url());

  patchy::ui::MainWindow window;
  show_window(window);
  window.begin_startup_update_check();
  process_events_for(500);
  CHECK(server.requests() == 0);
  CHECK(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")) == nullptr);

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    CHECK(dialog->findChild<QCheckBox*>(QStringLiteral("preferencesCheckForUpdatesCheck")) == nullptr);
    saw_dialog = true;
    dialog->accept();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(saw_dialog);

  // Accepting Preferences without the checkbox leaves the stored choice alone.
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("updates/checkOnStartup"), false).toBool());
}

// A manifest that offers `version` on every platform, for the About dialog tests below.
QByteArray about_update_manifest(const char* version) {
  return QByteArray(R"({"platforms": {"windows": {"version": "V", "download_url": "https://rtsoft.com/w.exe"},
                                       "windows-arm64": {"version": "V", "download_url": "https://rtsoft.com/wa.exe"},
                                       "macos": {"version": "V", "download_url": "https://rtsoft.com/m.dmg"},
                                       "macos-x64": {"version": "V", "download_url": "https://rtsoft.com/mx.dmg"},
                                       "linux": {"version": "V", "download_url": "https://rtsoft.com/l.flatpak"}}})")
      .replace("V", version);
}

// Opens Help > About's dialog against the manifest at `manifest_url`, waits until the result
// label contains `expected_text`, hands the dialog and its Update button to `inspect`, and
// closes it unless `inspect` already did. Returns how often `open_update` ran.
int run_about_dialog_update_check(const QString& manifest_url, const QString& expected_text, bool with_callback,
                                  const std::function<void(QDialog&, QPushButton&)>& inspect,
                                  std::optional<patchy::ui::UpdateInfo>* requested = nullptr,
                                  const char* result_name = "splashStatus") {
  const UpdateManifestUrlOverride override(manifest_url);
  bool inspected = false;
  when_dialog_visible(QStringLiteral("patchySplashScreen"), [&](QDialog& dialog) {
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("splashStatus"));
    auto* button = dialog.findChild<QPushButton*>(QStringLiteral("splashUpdateButton"));
    CHECK(status != nullptr);
    CHECK(button != nullptr);
    auto* result = dialog.findChild<QLabel*>(QString::fromLatin1(result_name));
    CHECK(result != nullptr);
    // Hidden while the check is still out, whatever it will answer. A loopback manifest can
    // answer before this callback first runs, especially on macOS and Linux.
    if (!result->text().contains(expected_text)) {
      CHECK(status->isVisible());
      CHECK(status->text() == QStringLiteral("Checking for updates..."));
      CHECK(button->isHidden());
    }
    const bool answered =
        process_events_until([&] { return result->text().contains(expected_text); }, 20000);
    if (!answered) {
      fprintf(stderr, "  About result stayed \"%s\", expected \"%s\"\n", qPrintable(result->text()),
              qPrintable(expected_text));
    }
    CHECK(answered);
    CHECK(result->isVisible());
    inspect(dialog, *button);
    inspected = true;
    if (dialog.isVisible()) {
      dialog.accept();
    }
  });
  int calls = 0;
  if (with_callback) {
    patchy::ui::show_about_splash(nullptr, [&](const patchy::ui::UpdateInfo& update) {
      ++calls;
      if (requested != nullptr) {
        *requested = update;
      }
      // The About dialog is gone before the update prompt would open: that prompt can
      // close Patchy to install, which must not happen under a modal dialog.
      CHECK(find_top_level_dialog(QStringLiteral("patchySplashScreen")) == nullptr);
    });
  } else {
    patchy::ui::show_about_splash();
  }
  CHECK(inspected);
  return calls;
}

// The About dialog reports a newer version; its Update button (shown only then) closes the
// dialog and hands that update to the caller, who opens the normal update prompt.
void ui_about_dialog_update_button_hands_over_the_newer_version() {
  ManifestServer server(about_update_manifest("9.9"));
  std::optional<patchy::ui::UpdateInfo> requested;
  const int calls = run_about_dialog_update_check(
      server.manifest_url(), QStringLiteral("Update available"), true,
      [](QDialog& dialog, QPushButton& button) {
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("splashStatus"));
        auto* close = dialog.findChild<QPushButton*>(QStringLiteral("splashCloseButton"));
        CHECK(status != nullptr && status->text() == QStringLiteral("Update available: Patchy 9.9."));
        CHECK(close != nullptr);
        CHECK(!button.isHidden());
        CHECK(button.isVisible());
        CHECK(button.text() == QStringLiteral("Update..."));
        QApplication::processEvents();
        // Under the status line and left of Close, at its full size; the status line fits
        // on one line, and the dialog still holds its content at the fixed width.
        CHECK(button.width() >= button.sizeHint().width());
        CHECK(button.height() >= button.sizeHint().height());
        CHECK(status->geometry().bottom() < button.geometry().top());
        CHECK(status->height() < 2 * status->fontMetrics().lineSpacing());
        CHECK(button.geometry().right() < close->geometry().left());
        CHECK(button.geometry().top() == close->geometry().top());
        CHECK(dialog.rect().contains(button.geometry()));
        CHECK(dialog.height() >= dialog.layout()->totalHeightForWidth(dialog.width()));
        save_widget_artifact("ui_about_dialog_update_button", dialog);
        button.click();
        CHECK(!dialog.isVisible());
      },
      &requested);
  CHECK(server.requests() == 1);
  CHECK(calls == 1);
  CHECK(requested.has_value());
  if (requested.has_value()) {
    CHECK(requested->version == QStringLiteral("9.9"));
    CHECK(requested->download_url.isValid());
  }
}

// No button when there is nothing to install, when the check failed, when the caller cannot
// open the update prompt, and when update checks are off (a store build's switch).
void ui_about_dialog_update_button_stays_hidden_without_an_update() {
  const auto expect_hidden = [](QDialog&, QPushButton& button) { CHECK(button.isHidden()); };
  {
    ManifestServer server(about_update_manifest(PATCHY_VERSION));
    CHECK(run_about_dialog_update_check(
              server.manifest_url(), QStringLiteral("Up to date"), true,
              [](QDialog& dialog, QPushButton& button) {
                CHECK(button.isHidden());
                auto* status = dialog.findChild<QLabel*>(QStringLiteral("splashStatus"));
                CHECK(status->isHidden());
                auto* version = dialog.findChild<QLabel*>(QStringLiteral("splashVersion"));
                CHECK(version->text().startsWith(QStringLiteral("Version ")));
                CHECK(version->text().endsWith(QStringLiteral("Up to date")));
                // Use example paths in the screenshot saved for review.
                dialog.findChild<QLabel*>(QStringLiteral("splashSettingsPath"))->setText(
                    QDir::toNativeSeparators(QStringLiteral("C:/Users/Example/Settings/Patchy.ini")));
                dialog.findChild<QLabel*>(QStringLiteral("splashDataPath"))->setText(
                    QDir::toNativeSeparators(QStringLiteral("C:/Users/Example/AppData/Roaming/RTsoft/Patchy")));
                if (auto* plugins = dialog.findChild<QLabel*>(QStringLiteral("splashPluginsPath"))) {
                  plugins->setText(QDir::toNativeSeparators(QStringLiteral("C:/Program Files/Patchy/plugins")));
                }
                dialog.layout()->activate();
                save_widget_artifact("ui_about_dialog_current", dialog);
              },
              nullptr, "splashVersion") == 0);
    CHECK(server.requests() == 1);
  }
  {
    // Nothing listens on this loopback port: a NetworkError.
    CHECK(run_about_dialog_update_check(QStringLiteral("http://127.0.0.1:1/latest_version.json"),
                                        QStringLiteral("Update check failed"), true, expect_hidden) == 0);
  }
  {
    ManifestServer server(about_update_manifest("9.9"));
    CHECK(run_about_dialog_update_check(server.manifest_url(), QStringLiteral("Update available"), false,
                                        expect_hidden) == 0);
  }
  {
    const EnvironmentVariableRestorer restore_switch("PATCHY_NO_UPDATE_CHECK");
    qputenv("PATCHY_NO_UPDATE_CHECK", "1");
    ManifestServer server(about_update_manifest("9.9"));
    CHECK(run_about_dialog_update_check(server.manifest_url(), QStringLiteral("Patchy is ready."), true,
                                        [&](QDialog&, QPushButton& button) {
                                          process_events_for(300);
                                          CHECK(button.isHidden());
                                        }) == 0);
    CHECK(server.requests() == 0);
  }
}

// Help > About's Update button opens the same prompt as the startup check, after the About
// dialog has closed. It is an explicit request, so a version the user chose not to be asked
// about at startup still opens it, and the stored choice is left alone.
void ui_about_update_button_opens_the_update_prompt_for_a_skipped_version() {
  SettingsValueRestorer restore_skipped(QStringLiteral("updates/skippedVersion"));
  patchy::ui::set_stored_update_skipped_version(QStringLiteral("9.9"));
  ManifestServer server(about_update_manifest("9.9"));
  const UpdateManifestUrlOverride override(server.manifest_url());
  patchy::ui::MainWindow window;
  show_window(window);

  bool saw_prompt = false;
  when_dialog_visible(QStringLiteral("patchySplashScreen"), [&](QDialog& about) {
    auto* button = about.findChild<QPushButton*>(QStringLiteral("splashUpdateButton"));
    CHECK(button != nullptr);
    CHECK(process_events_until([&] { return !button->isHidden(); }, 20000));
    when_dialog_visible(QStringLiteral("updateAvailableMessageBox"), [&](QDialog& prompt) {
      CHECK(find_top_level_dialog(QStringLiteral("patchySplashScreen")) == nullptr);
      auto* box = qobject_cast<patchy::ui::UpdateAvailableDialog*>(&prompt);
      CHECK(box != nullptr);
      CHECK(box->text().contains(QStringLiteral("Patchy 9.9 is available")));
      CHECK(prompt.parentWidget() == &window);
      saw_prompt = true;
      prompt.reject();
    });
    button->click();
  });
  require_action(window, "helpAboutAction")->trigger();
  CHECK(saw_prompt);
  CHECK(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")) == nullptr);
  CHECK(patchy::ui::stored_update_skipped_version() == QStringLiteral("9.9"));
}

// GitHub issue 551: Preferences sets what opening a GIMP file does with text layers painted on
// after their text was set (imports/xcfPaintedTextLayers), "Ask every time" first.
void ui_preferences_xcf_painted_text_combo_saves_the_choice() {
  SettingsValueRestorer policy(QStringLiteral("imports/xcfPaintedTextLayers"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/xcfPaintedTextLayers"));
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/true, [](QDialog& dialog) {
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesXcfPaintedTextCombo"));
    CHECK(combo != nullptr);
    if (combo == nullptr) {
      return;
    }
    CHECK(combo->count() == 4);
    CHECK(combo->currentData().toString() == QStringLiteral("ask"));
    QStringList values;
    for (int index = 0; index < combo->count(); ++index) {
      values << combo->itemData(index).toString();
    }
    CHECK((values == QStringList{QStringLiteral("ask"), QStringLiteral("pixels"), QStringLiteral("text"),
                                 QStringLiteral("copies")}));
    combo->setCurrentIndex(combo->findData(QStringLiteral("copies")));
  });
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/xcfPaintedTextLayers")).toString() ==
        QStringLiteral("copies"));
}

// GitHub issue 664: Preferences sets how an interactive open of a multi-page TIFF opens its
// pages (imports/tiffPagesOpen), "Ask every time" first.
void ui_preferences_tiff_pages_combo_saves_the_choice() {
  SettingsValueRestorer policy(QStringLiteral("imports/tiffPagesOpen"));
  patchy::ui::app_settings().remove(QStringLiteral("imports/tiffPagesOpen"));
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/true, [](QDialog& dialog) {
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesTiffPagesCombo"));
    CHECK(combo != nullptr);
    if (combo == nullptr) {
      return;
    }
    CHECK(combo->currentData().toString() == QStringLiteral("ask"));
    QStringList values;
    for (int index = 0; index < combo->count(); ++index) {
      values << combo->itemData(index).toString();
    }
    CHECK((values == QStringList{QStringLiteral("ask"), QStringLiteral("layers"), QStringLiteral("documents"),
                                 QStringLiteral("first")}));
    combo->setCurrentIndex(combo->findData(QStringLiteral("first")));
    // Visual record: the row in the Application page.
    CHECK(select_preferences_page(dialog, QStringLiteral("Application")));
    dialog.resize(std::max(dialog.width(), 900), dialog.height());
    for (auto* parent = combo->parentWidget(); parent != nullptr; parent = parent->parentWidget()) {
      if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
        scroll->ensureWidgetVisible(combo, 50, 150);
        break;
      }
    }
    QApplication::processEvents();
    ensure_artifact_dir();
    dialog.grab().save(QStringLiteral("test-artifacts/preferences-tiff-pages-combo.png"));
  });
  CHECK(patchy::ui::app_settings().value(QStringLiteral("imports/tiffPagesOpen")).toString() ==
        QStringLiteral("first"));
  // The saved answer shows when Preferences opens again.
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesTiffPagesCombo"));
    CHECK(combo != nullptr && combo->currentData().toString() == QStringLiteral("first"));
  });
}

// GitHub issue 92: a wheel that passes over a Preferences dropdown or number field scrolls
// the page and leaves the setting alone; only a control with keyboard focus takes the wheel.
void ui_preferences_wheel_over_unfocused_control_scrolls_the_page() {
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* page = preferences_current_page(dialog);
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesIndexedOpenCombo"));
    CHECK(page != nullptr && combo != nullptr);
    if (page == nullptr || combo == nullptr) {
      return;
    }
    dialog.resize(dialog.minimumSize());
    QApplication::processEvents();
    auto* scroll = page->findChild<QScrollArea*>(QStringLiteral("preferencesTabScroll"));
    CHECK(scroll != nullptr);
    if (scroll == nullptr) {
      return;
    }
    auto* bar = scroll->verticalScrollBar();
    CHECK(bar->maximum() > 0);
    bar->setValue(0);

    // A real wheel focuses a WheelFocus widget before delivery, so the policy matters too
    // (macOS combo boxes start at TabFocus, which the guard leaves alone).
    CHECK(combo->focusPolicy() != Qt::WheelFocus && (combo->focusPolicy() & Qt::TabFocus) != 0);
    combo->clearFocus();
    CHECK(combo->count() > 1);
    combo->setCurrentIndex(0);
    send_wheel_notch_down(*combo);
    CHECK(combo->currentIndex() == 0);
    CHECK(bar->value() > 0);

    // With keyboard focus the wheel is the control's again.
    combo->setFocus();
    QApplication::processEvents();
    CHECK(combo->hasFocus());
    // (macOS combo boxes never take the wheel; the style says so.)
    if (combo->style()->styleHint(QStyle::SH_ComboBox_AllowWheelScrolling, nullptr, combo) != 0) {
      const int scrolled = bar->value();
      send_wheel_notch_down(*combo);
      CHECK(combo->currentIndex() == 1);
      CHECK(bar->value() == scrolled);
    }
    combo->clearFocus();

    // The interface-scale field (GitHub issue 333) and spin boxes on the other tabs are
    // covered by the same guard.
    auto* scale_spin = dialog.findChild<QAbstractSpinBox*>(QStringLiteral("preferencesGuiScaleSpin"));
    CHECK(scale_spin != nullptr);
    if (scale_spin != nullptr) {
      CHECK(scale_spin->focusPolicy() != Qt::WheelFocus && (scale_spin->focusPolicy() & Qt::TabFocus) != 0);
      const auto before = scale_spin->text();
      send_wheel_notch_down(*scale_spin);
      CHECK(scale_spin->text() == before);
    }
    auto* spin = dialog.findChild<QAbstractSpinBox*>(QStringLiteral("preferencesGridSpacingSpin"));
    CHECK(spin != nullptr);
    if (spin != nullptr) {
      CHECK(spin->focusPolicy() != Qt::WheelFocus && (spin->focusPolicy() & Qt::TabFocus) != 0);
      const auto before = spin->text();
      send_wheel_notch_down(*spin);
      CHECK(spin->text() == before);
    }
  });
}

// GitHub issue 158: the recent-files filter matches the file name, so "jpg" lists
// the JPEGs even when every file sits under a folder called JPG; ".jpg" / "*.jpg"
// filter by extension and a token with a slash still matches the folder path.
void ui_recent_filter_matches_file_names_and_extensions() {
  using patchy::ui::recent_filter_tokens;
  using patchy::ui::recent_path_matches;
  const QString photo = QStringLiteral("/mnt/jay/JPG/jpg-zip/002/photo.jpg");
  const QString scan = QStringLiteral("/mnt/jay/JPG/jpg-zip/002/scan.PNG");
  const QString beta = QStringLiteral("C:/work/Beta Shots/final.psd");
  CHECK(recent_path_matches(photo, recent_filter_tokens(QStringLiteral("jpg"))));
  CHECK(!recent_path_matches(scan, recent_filter_tokens(QStringLiteral("jpg"))));
  CHECK(recent_path_matches(scan, recent_filter_tokens(QStringLiteral(".png"))));
  CHECK(recent_path_matches(scan, recent_filter_tokens(QStringLiteral("*.png"))));
  CHECK(!recent_path_matches(photo, recent_filter_tokens(QStringLiteral(".png"))));
  CHECK(recent_path_matches(beta, recent_filter_tokens(QStringLiteral("FINAL"))));
  CHECK(!recent_path_matches(beta, recent_filter_tokens(QStringLiteral("beta"))));  // folder, not name
  CHECK(recent_path_matches(beta, recent_filter_tokens(QStringLiteral("shots/"))));  // a slash reaches the folder
  CHECK(recent_path_matches(photo, recent_filter_tokens(QStringLiteral("pho .jpg"))));  // every token must hold
  CHECK(!recent_path_matches(photo, recent_filter_tokens(QStringLiteral("pho .png"))));
  CHECK(recent_path_matches(photo, recent_filter_tokens(QString())));
}

void ui_preferences_dialog_resizes_and_remembers_its_size() {
  SettingsValueRestorer restore_size(QStringLiteral("preferences/dialogSize"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/dialogSize"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);

  QSize target;
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    CHECK(dialog.findChild<QSizeGrip*>(QStringLiteral("preferencesSizeGrip")) != nullptr);
    auto* tabs = dialog.findChild<QWidget*>(QStringLiteral("preferencesPageStack"));
    CHECK(tabs != nullptr);
    if (tabs == nullptr) {
      return;
    }
    CHECK(dialog.maximumHeight() > dialog.minimumHeight());
    const auto entry_size = dialog.size();
    dialog.resize(dialog.minimumSize());
    QApplication::processEvents();
    const int small_tabs_height = tabs->height();
    // Taller only: a restored size is kept inside the screen.
    target = dialog.minimumSize() + QSize(0, 90);
    CHECK(target != entry_size);
    dialog.resize(target);
    QApplication::processEvents();
    CHECK(dialog.size() == target);
    CHECK(tabs->height() > small_tabs_height);
  });
  CHECK(target.isValid());
  CHECK(patchy::ui::stored_preferences_dialog_size() == target);

  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) { CHECK(dialog.size() == target); });
}

// local-022: Preferences shows the wait cursor from the menu click until the dialog is up,
// and a Hotkeys or Colors and Themes start page fills in after the dialog shows, under a
// "Loading..." note, instead of holding the window back.
void ui_preferences_open_shows_busy_cursor_and_fills_start_page_after_showing() {
  SettingsValueRestorer restore_page(QStringLiteral("preferences/lastPage"));
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(QApplication::overrideCursor() == nullptr);
  const auto loading_note = [](QDialog& dialog) {
    return dialog.findChild<QLabel*>(QStringLiteral("preferencesLoadingNote"));
  };

  patchy::ui::set_stored_preferences_last_page(QStringLiteral("application"));
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    // Still up for the dialog's first turn of its event loop, then gone.
    CHECK(QApplication::overrideCursor() != nullptr &&
          QApplication::overrideCursor()->shape() == Qt::WaitCursor);
    CHECK(loading_note(dialog) == nullptr);
    QApplication::processEvents();
    CHECK(QApplication::overrideCursor() == nullptr);
  });
  CHECK(QApplication::overrideCursor() == nullptr);

  patchy::ui::set_stored_preferences_last_page(QStringLiteral("hotkeys"));
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    auto* note = loading_note(dialog);
    CHECK(note != nullptr);
    CHECK(note != nullptr && note->isVisible() && note->text() == QStringLiteral("Loading..."));
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("hotkeyEditorPanel")) == nullptr);
    save_widget_artifact("preferences_hotkeys_loading", dialog);
    wait_for_preferences_start_page(dialog);
    CHECK(dialog.findChild<QWidget*>(QStringLiteral("hotkeyEditorPanel")) != nullptr);
    CHECK(dialog.findChild<QPushButton*>(QStringLiteral("hotkeyChip.file.new.0")) != nullptr);
    CHECK(QApplication::overrideCursor() == nullptr);
  });
  CHECK(QApplication::overrideCursor() == nullptr);

  patchy::ui::set_stored_preferences_last_page(QStringLiteral("themes"));
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    auto* theme_list = dialog.findChild<QListWidget*>(QStringLiteral("preferencesThemeList"));
    CHECK(theme_list != nullptr);
    CHECK(loading_note(dialog) != nullptr);
    wait_for_preferences_start_page(dialog);
    CHECK(theme_list != nullptr && preferences_theme_row(*theme_list, QStringLiteral("dark")) >= 0);
    CHECK(QApplication::overrideCursor() == nullptr);
  });
  CHECK(QApplication::overrideCursor() == nullptr);

  // A dialog closed before its start page was built closes cleanly, cursor restored.
  patchy::ui::set_stored_preferences_last_page(QStringLiteral("hotkeys"));
  run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) { CHECK(loading_note(dialog) != nullptr); });
  CHECK(QApplication::overrideCursor() == nullptr);
}

// GitHub issue 451: the pages are listed down the left, the arrow keys move through them,
// and the dialog reopens on the page it was closed on (Hotkeys when asked for it).
void ui_preferences_presets_page_opens_each_manager() {
  // Seth, October 28, 2026 (GitHub issue 485): a Presets page with one button per preset
  // manager, in Edit > Presets' order and groups, opening the same dialogs over Preferences.
  SettingsValueRestorer restore_page(QStringLiteral("preferences/lastPage"));
  patchy::ui::MainWindow window;
  show_window(window);
  ColorSchemeRestorer restore_scheme;
  const std::vector<std::pair<const char*, QString>> dialogs{
      {"preferencesPresetsStylesButton", QStringLiteral("styleManagerDialog")},
      {"preferencesPresetsContoursButton", QStringLiteral("contourManagerDialog")},
      {"preferencesPresetsBrushTipsButton", QStringLiteral("brushTipManagerDialog")},
      {"preferencesPresetsSavedBrushesButton", QStringLiteral("brushPresetManager")},
      {"preferencesPresetsGradientsButton", QStringLiteral("gradientManagerDialog")},
      {"preferencesPresetsPatternsButton", QStringLiteral("patternManagerDialog")},
      {"preferencesPresetsCustomShapesButton", QStringLiteral("customShapeManagerDialog")},
      {"preferencesPresetsStrokePresetsButton", QStringLiteral("strokePresetManagerDialog")}};
  for (const auto preference :
       {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer::apply(preference);
    const bool dark = preference == patchy::ui::ColorSchemePreference::Dark;
    run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
      // The last page of the list (Seth, October 28, 2026).
      auto* list = preferences_page_list(dialog);
      CHECK(list != nullptr && list->count() > 0 &&
            list->item(list->count() - 1)->data(Qt::UserRole).toString() == QStringLiteral("presets"));
      CHECK(select_preferences_page(dialog, QStringLiteral("Presets")));
      QApplication::processEvents();
      auto* page = preferences_current_page(dialog);
      CHECK(page != nullptr);
      if (page == nullptr) {
        return;
      }
      // One button per entry, labelled like the menu, top to bottom in menu order, all one width.
      const auto& entries = patchy::ui::MainWindow::preset_manager_entries();
      CHECK(entries.size() == dialogs.size());
      int previous_y = -1;
      int width = -1;
      for (std::size_t index = 0; index < entries.size(); ++index) {
        auto* button = dialog.findChild<QPushButton*>(QLatin1String(entries[index].button_object_name));
        auto* action = window.findChild<QAction*>(QLatin1String(entries[index].action_object_name));
        CHECK(button != nullptr && action != nullptr);
        if (button == nullptr || action == nullptr) {
          continue;
        }
        CHECK(page->isAncestorOf(button));
        CHECK(QLatin1String(entries[index].button_object_name) == QLatin1String(dialogs[index].first));
        CHECK(button->text() == action->text());
        const auto y = button->mapTo(page, QPoint(0, 0)).y();
        CHECK(y > previous_y);
        previous_y = y;
        CHECK(width < 0 || button->width() == width);
        width = button->width();
      }
      (void)capture_widget_artifact(dark ? "ui_preferences_presets_page_dark" : "ui_preferences_presets_page_light",
                                    dialog);
      if (!dark) {
        return;
      }
      // Each button opens its manager as a child of Preferences.
      for (const auto& [button_name, dialog_name] : dialogs) {
        auto* button = dialog.findChild<QPushButton*>(QLatin1String(button_name));
        if (button == nullptr) {
          continue;
        }
        bool opened = false;
        QTimer::singleShot(0, [&, name = dialog_name] {
          auto* manager = qobject_cast<QDialog*>(find_top_level_dialog(name));
          opened = manager != nullptr && manager->parentWidget() == &dialog;
          if (manager != nullptr) {
            manager->reject();
          }
        });
        button->click();
        QApplication::processEvents();
        CHECK(opened);
      }
    });
  }
  // The remembered page is its id, so the move to the bottom reopens Presets.
  CHECK(patchy::ui::stored_preferences_last_page() == QStringLiteral("presets"));
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* list = preferences_page_list(dialog);
    CHECK(list != nullptr && list->currentItem() != nullptr &&
          list->currentItem()->text() == QStringLiteral("Presets"));
  });
}

// GitHub #773: Preferences' OK is as wide as its Cancel, in English and in German, where
// Abbrechen makes Cancel much wider than OK. No call in the dialog does it: every button box
// is evened by the shared dialog path (equalize_dialog_button_widths, src/ui/dialog_utils.hpp).
void ui_preferences_ok_matches_cancel_width() {
  SettingsValueRestorer restore_page(QStringLiteral("preferences/lastPage"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/lastPage"));
    settings.sync();
  }
  LanguageRestorer language_restorer;
  patchy::ui::MainWindow window;
  show_window(window);
  for (const auto* language : {"en", "de"}) {
    CHECK(patchy::ui::LocalizationManager::instance().set_language(QString::fromLatin1(language), false));
    QApplication::processEvents();
    bool checked = false;
    run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
      QApplication::processEvents();
      auto* buttons = dialog.findChild<QDialogButtonBox*>(QStringLiteral("preferencesButtonBox"));
      CHECK(buttons != nullptr);
      if (buttons == nullptr) {
        return;
      }
      auto* ok = buttons->button(QDialogButtonBox::Ok);
      auto* cancel = buttons->button(QDialogButtonBox::Cancel);
      CHECK(ok != nullptr && cancel != nullptr);
      if (ok == nullptr || cancel == nullptr) {
        return;
      }
      // Saved before the checks, so a failing run still leaves the picture of the uneven row.
      save_widget_artifact(std::string("issue_773_preferences_buttons_") + language, dialog);
      CHECK(ok->width() == cancel->width());
      CHECK(ok->width() >= std::max(ok->sizeHint().width(), cancel->sizeHint().width()));
      CHECK(dialog_button_row_problems(dialog).isEmpty());
      checked = true;
    });
    CHECK(checked);
  }
}

void ui_preferences_page_list_switches_pages_and_remembers_the_last() {
  SettingsValueRestorer restore_page(QStringLiteral("preferences/lastPage"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/lastPage"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* list = preferences_page_list(dialog);
    auto* stack = dialog.findChild<QStackedWidget*>(QStringLiteral("preferencesPageStack"));
    CHECK(list != nullptr && stack != nullptr);
    if (list == nullptr || stack == nullptr) {
      return;
    }
    CHECK(dialog.findChild<QTabWidget*>() == nullptr);
    CHECK(list->count() == stack->count());
    CHECK(list->currentRow() == 0);
    CHECK(stack->currentIndex() == 0);
    // The list starts with the focus, so Down and Up step through the pages.
    CHECK(dialog.focusWidget() == list);
    list->setFocus();
    QTest::keyClick(list, Qt::Key_Down);
    QApplication::processEvents();
    CHECK(list->currentRow() == 1);
    CHECK(stack->currentIndex() == 1);
    QTest::keyClick(list, Qt::Key_Up);
    QApplication::processEvents();
    CHECK(stack->currentIndex() == 0);
    CHECK(select_preferences_page(dialog, QStringLiteral("Pen")));
    CHECK(stack->currentWidget()->isAncestorOf(
        dialog.findChild<QWidget*>(QStringLiteral("preferencesPenEnabledCheck"))));
  });
  CHECK(patchy::ui::stored_preferences_last_page() == QStringLiteral("pen"));
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* list = preferences_page_list(dialog);
    CHECK(list != nullptr && list->currentItem() != nullptr);
    if (list != nullptr && list->currentItem() != nullptr) {
      CHECK(list->currentItem()->text() == QStringLiteral("Pen"));
    }
    CHECK(preferences_current_page(dialog) != nullptr &&
          preferences_current_page(dialog)->isAncestorOf(
              dialog.findChild<QWidget*>(QStringLiteral("preferencesPenEnabledCheck"))));
  });
  // A stored id no page has any more falls back to the first page.
  patchy::ui::set_stored_preferences_last_page(QStringLiteral("noSuchPage"));
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* list = preferences_page_list(dialog);
    CHECK(list != nullptr && list->currentRow() == 0);
  });
}

// GitHub issue 92: the frameless Preferences dialog resizes by its corner grip, its pages
// grow with it, and the size comes back the next time it opens.
// GitHub issue 146: the interval combos take the width of their longest entry, so
// "Every 2 weeks" and "10 minute(s)" never elide in the field or its popup.
void ui_preferences_interval_combos_fit_their_longest_entry() {
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    int seen = 0;
    for (const auto* name : {"preferencesUpdateCheckIntervalCombo", "preferencesRecoveryIntervalCombo"}) {
      auto* combo = dialog.findChild<QComboBox*>(QString::fromLatin1(name));
      if (combo == nullptr) {
        continue;  // the update combo is absent in builds without update checks
      }
      ++seen;
      CHECK(combo->sizeAdjustPolicy() == QComboBox::AdjustToContents);
      const QFontMetrics metrics(combo->font());
      int longest = 0;
      for (int i = 0; i < combo->count(); ++i) {
        longest = std::max(longest, metrics.horizontalAdvance(combo->itemText(i)));
      }
      CHECK(combo->width() >= longest);
    }
    CHECK(seen >= 1);
  });
}

// Desk card local-024: the toolbar icon size has its own form row right under Interface
// scale (beside the scale field it wrapped badly in a narrowed dialog), each field the buddy
// of its own form label. In every shipped language both rows fit the default width and the
// minimum width with every control whole and on one line.
void ui_preferences_toolbar_icon_size_row_under_interface_scale() {
  SettingsValueRestorer restore_size(QStringLiteral("preferences/dialogSize"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/dialogSize"));
    settings.sync();
  }
  auto& manager = patchy::ui::LocalizationManager::instance();
  patchy::ui::MainWindow window;
  show_window(window);
  for (const auto& language : manager.languages()) {
    CHECK(manager.set_language(language.code, false));
    QApplication::processEvents();
    run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
      auto* row = dialog.findChild<QWidget*>(QStringLiteral("preferencesInterfaceScaleRow"));
      auto* scale = dialog.findChild<QSpinBox*>(QStringLiteral("preferencesGuiScaleSpin"));
      auto* presets = dialog.findChild<QToolButton*>(QStringLiteral("preferencesGuiScalePresetsButton"));
      auto* icons = dialog.findChild<QComboBox*>(QStringLiteral("preferencesToolbarIconSizeCombo"));
      auto* icons_label = dialog.findChild<QLabel*>(QStringLiteral("preferencesToolbarIconSizeLabel"));
      CHECK(row != nullptr);
      CHECK(scale != nullptr);
      CHECK(presets != nullptr);
      CHECK(icons != nullptr);
      CHECK(icons_label != nullptr);
      if (row == nullptr || scale == nullptr || presets == nullptr || icons == nullptr || icons_label == nullptr) {
        return;
      }
      CHECK(scale->parentWidget() == row);
      CHECK(presets->parentWidget() == row);
      CHECK(icons->parentWidget() != row);
      CHECK(icons_label->buddy() == icons);
      auto* form = qobject_cast<QFormLayout*>(row->parentWidget()->layout());
      CHECK(form != nullptr);
      if (form == nullptr) {
        return;
      }
      auto* row_label = qobject_cast<QLabel*>(form->labelForField(row));
      CHECK(row_label != nullptr && row_label->buddy() == scale);
      CHECK(form->labelForField(icons) == icons_label);
      // The very next form row after Interface scale.
      int scale_index = -1;
      int icons_index = -1;
      QFormLayout::ItemRole role{};
      form->getWidgetPosition(row, &scale_index, &role);
      form->getWidgetPosition(icons, &icons_index, &role);
      CHECK(scale_index >= 0 && icons_index == scale_index + 1);
      const auto settle = [] {
        for (int pass = 0; pass < 4; ++pass) {
          QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
          QApplication::processEvents();
        }
      };
      const auto check_layout = [&](const char* width_name) {
        const auto top_of = [&](const QWidget* widget) { return widget->mapTo(&dialog, QPoint(0, 0)); };
        // Below the scale row, label and combo on one line, nothing squeezed.
        CHECK(top_of(icons).y() >= top_of(row).y() + row->height());
        CHECK(std::abs((top_of(icons_label).y() + icons_label->height() / 2) -
                       (top_of(icons).y() + icons->height() / 2)) <= 2);
        CHECK(top_of(icons_label).x() + icons_label->width() <= top_of(icons).x());
        // The combo starts in the field column, lined up with the scale field.
        CHECK(top_of(icons).x() == top_of(scale).x());
        CHECK(icons_label->width() >= icons_label->sizeHint().width());
        CHECK(icons->width() >= icons->sizeHint().width());
        CHECK(scale->width() >= scale->sizeHint().width());
        CHECK(scale->geometry().right() < presets->geometry().left());
        CHECK(std::abs(scale->geometry().center().y() - presets->geometry().center().y()) <= 1);
        std::printf("  %s %s: dialog %d, scale row %d (hint %d), label %d (hint %d), icons %d (hint %d), x %d/%d\n",
                    qPrintable(language.code), width_name, dialog.width(), row->width(), row->sizeHint().width(),
                    icons_label->width(), icons_label->sizeHint().width(), icons->width(), icons->sizeHint().width(),
                    top_of(icons).x(), top_of(scale).x());
      };
      check_layout("default");
      const bool capture = language.code == QStringLiteral("en") || language.code == QStringLiteral("de") ||
                           language.code == QStringLiteral("es") || language.code == QStringLiteral("fr") ||
                           language.code == QStringLiteral("ru");
      if (capture) {
        const auto image =
            capture_widget_artifact("preferences_interface_scale_row_" + language.code.toStdString(), dialog);
        // The row container is transparent: the empty space right of the scale field matches
        // the panel in the gap just above the row, not the global QWidget background.
        const auto probe = row->mapTo(&dialog, QPoint(row->width() - 4, row->height() / 2));
        const auto above = row->mapTo(&dialog, QPoint(row->width() - 4, -2));
        CHECK(!image.isNull());
        if (!image.isNull()) {
          CHECK(image.pixelColor(probe) == image.pixelColor(above));
        }
      }
      const auto default_size = dialog.size();
      dialog.resize(dialog.minimumWidth(), default_size.height());
      settle();
      check_layout("narrow");
      if (capture) {
        (void)capture_widget_artifact("preferences_interface_scale_row_narrow_" + language.code.toStdString(),
                                      dialog);
      }
      dialog.resize(default_size);
      settle();
    });
  }
  CHECK(manager.set_language(QStringLiteral("en"), false));
}

// GitHub issue 451 (follow-up): the dialog's minimum width, page list included, stays near
// 750 px in every shipped language, nothing on any page is clipped at that width, and on a
// wide dialog the combo boxes and spin boxes keep a compact width instead of running to the
// page's right edge.
void ui_preferences_minimum_width_fits_and_fields_stay_compact() {
  SettingsValueRestorer restore_size(QStringLiteral("preferences/dialogSize"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/dialogSize"));
    settings.sync();
  }
  // Every problem in every language is reported, not only the first.
  const auto expect = [](bool ok, const std::string& message) {
    if (!ok) {
      patchy::test::report_failure(message);
    }
  };
  // A page built on its first visit (Hotkeys) lays out over several posted layout requests.
  const auto settle = [] {
    for (int pass = 0; pass < 6; ++pass) {
      QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      QApplication::processEvents();
    }
  };
  auto& manager = patchy::ui::LocalizationManager::instance();
  patchy::ui::MainWindow window;
  show_window(window);
  for (const auto& language : manager.languages()) {
    CHECK(manager.set_language(language.code, false));
    QApplication::processEvents();
    const auto lang = language.code.toStdString();
    run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
      auto* list = preferences_page_list(dialog);
      CHECK(list != nullptr);
      if (list == nullptr) {
        return;
      }
      expect(dialog.minimumWidth() <= 760, lang + ": minimum width " + std::to_string(dialog.minimumWidth()));
      dialog.resize(dialog.minimumWidth(), 700);
      settle();
      for (int row = 0; row < list->count(); ++row) {
        list->setCurrentRow(row);
        settle();
        auto* page = preferences_current_page(dialog);
        auto* scroll = page != nullptr ? page->findChild<QScrollArea*>() : nullptr;
        auto* content = scroll != nullptr ? scroll->widget() : nullptr;
        CHECK(content != nullptr);
        if (content == nullptr) {
          continue;
        }
        const auto where = lang + " / " + list->item(row)->text().toStdString() + ": ";
        // The pages never scroll sideways, so content wider than the viewport is cut off.
        expect(content->minimumSizeHint().width() <= scroll->viewport()->width(),
                  where + "content needs " + std::to_string(content->minimumSizeHint().width()) + " px, has " +
                      std::to_string(scroll->viewport()->width()));
        for (auto* widget : content->findChildren<QWidget*>()) {
          if (!widget->isVisibleTo(content) || widget->width() <= 0) {
            continue;
          }
          const auto name = where + widget->metaObject()->className() + " " + widget->objectName().toStdString();
          const int right = widget->mapTo(scroll->viewport(), QPoint(widget->width(), 0)).x();
          expect(right <= scroll->viewport()->width(), name + " ends past the page's right edge");
          if (auto* label = qobject_cast<QLabel*>(widget);
              label != nullptr && !label->text().isEmpty() && label->pixmap().isNull()) {
            if (label->wordWrap()) {
              expect(label->heightForWidth(label->width()) <= label->height(),
                     name + " '" + label->text().left(40).toStdString() + "' is cut off: needs " +
                         std::to_string(label->heightForWidth(label->width())) + " px at " +
                         std::to_string(label->width()) + ", has " + std::to_string(label->height()));
            } else if (label->textFormat() != Qt::RichText) {
              expect(label->fontMetrics().horizontalAdvance(label->text()) <= label->width(),
                        name + " '" + label->text().toStdString() + "' is cut off");
            }
          } else if (auto* button = qobject_cast<QAbstractButton*>(widget);
                     button != nullptr && !button->text().isEmpty()) {
            if (button->hasHeightForWidth()) {
              expect(button->heightForWidth(button->width()) <= button->height(),
                        name + " '" + button->text().toStdString() + "' is cut off");
            } else {
              expect(button->sizeHint().width() <= button->width(),
                     name + " '" + button->text().toStdString() + "' is cut off: needs " +
                         std::to_string(button->sizeHint().width()) + " px, has " + std::to_string(button->width()));
            }
          } else if (auto* combo = qobject_cast<QComboBox*>(widget); combo != nullptr) {
            expect(combo->minimumSizeHint().width() <= combo->width(),
                   name + " is squeezed: needs " + std::to_string(combo->minimumSizeHint().width()) + " px, has " +
                       std::to_string(combo->width()) + " (max " + std::to_string(combo->maximumWidth()) + ")");
          }
        }
      }
      // Wide: the fields keep their size.
      dialog.resize(1500, 700);
      settle();
      for (int row = 0; row < list->count(); ++row) {
        list->setCurrentRow(row);
        settle();
        auto* page = preferences_current_page(dialog);
        if (page == nullptr) {
          continue;
        }
        const auto where = lang + " / " + list->item(row)->text().toStdString() + ": ";
        for (auto* combo : page->findChildren<QComboBox*>()) {
          if (combo->isVisibleTo(page)) {
            expect(combo->width() <= 340, where + combo->objectName().toStdString() + " is " +
                                                 std::to_string(combo->width()) + " px wide");
          }
        }
        for (auto* spin : page->findChildren<QAbstractSpinBox*>()) {
          // 200 px, or the field's own width where its widest value needs more (the grid
          // spacing's three decimals and unit in Russian on Linux fonts).
          if (spin->isVisibleTo(page)) {
            expect(spin->width() <= std::max(200, spin->sizeHint().width()),
                   where + spin->objectName().toStdString() + " is " + std::to_string(spin->width()) +
                       " px wide (hint " + std::to_string(spin->sizeHint().width()) + ")");
          }
        }
      }
      if (language.code == QStringLiteral("en") || language.code == QStringLiteral("de")) {
        dialog.resize(dialog.minimumWidth(), 700);
        for (const auto& [page_row, tag] : {std::pair{0, "application"}, std::pair{1, "themes"}, std::pair{3, "metadata"},
                                                  std::pair{7, "hotkeys"}}) {
          list->setCurrentRow(page_row);
          settle();
          (void)capture_widget_artifact("preferences_min_width_" + std::string(tag) + "_" + lang, dialog);
        }
        dialog.resize(1200, 700);
        list->setCurrentRow(0);
        settle();
        (void)capture_widget_artifact("preferences_wide_application_" + lang, dialog);
      }
    });
  }
  CHECK(manager.set_language(QStringLiteral("en"), false));
}

// GitHub issue 526: no Preferences combo is narrower than 90 px (Grid style's "Lines" and
// "Dots" made a tiny box), at the default width and the minimum width, in every shipped
// language; a combo that needs more keeps its own width. Every page is captured in English,
// German, French, Russian, Japanese and Simplified Chinese for a look over the layouts.
void ui_preferences_combos_keep_a_minimum_width() {
  SettingsValueRestorer restore_size(QStringLiteral("preferences/dialogSize"));
  SettingsValueRestorer restore_page(QStringLiteral("preferences/lastPage"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/dialogSize"));
    settings.sync();
  }
  constexpr int kMinimumComboWidth = 90;
  // Offscreen runs see no system fonts: without these the CJK captures show empty boxes.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::JapaneseGothic);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::ChineseUi);
  const auto expect = [](bool ok, const std::string& message) {
    if (!ok) {
      patchy::test::report_failure(message);
    }
  };
  const auto settle = [] {
    for (int pass = 0; pass < 6; ++pass) {
      QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      QApplication::processEvents();
    }
  };
  const QStringList captured_languages{QStringLiteral("en"), QStringLiteral("de"), QStringLiteral("fr"),
                                       QStringLiteral("ru"), QStringLiteral("ja"), QStringLiteral("zh_CN")};
  auto& manager = patchy::ui::LocalizationManager::instance();
  patchy::ui::MainWindow window;
  show_window(window);
  int checked = 0;
  bool saw_grid_style = false;
  for (const auto& language : manager.languages()) {
    CHECK(manager.set_language(language.code, false));
    QApplication::processEvents();
    const auto lang = language.code.toStdString();
    run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
      auto* list = preferences_page_list(dialog);
      CHECK(list != nullptr);
      if (list == nullptr) {
        return;
      }
      const auto default_size = dialog.size();
      for (const auto* width_name : {"default", "minimum"}) {
        if (std::string(width_name) == "minimum") {
          dialog.resize(dialog.minimumWidth(), default_size.height());
        }
        settle();
        for (int row = 0; row < list->count(); ++row) {
          list->setCurrentRow(row);
          settle();
          auto* page = preferences_current_page(dialog);
          if (page == nullptr) {
            continue;
          }
          const auto where = lang + " " + width_name + " / " + list->item(row)->text().toStdString() + " / ";
          for (auto* combo : page->findChildren<QComboBox*>()) {
            if (!combo->isVisibleTo(page)) {
              continue;
            }
            ++checked;
            saw_grid_style = saw_grid_style || combo->objectName() == QStringLiteral("preferencesGridStyleCombo");
            expect(combo->width() >= kMinimumComboWidth,
                   where + combo->objectName().toStdString() + " is " + std::to_string(combo->width()) + " px wide");
            expect(combo->width() >= combo->minimumSizeHint().width(),
                   where + combo->objectName().toStdString() + " is squeezed: " + std::to_string(combo->width()) +
                       " px, needs " + std::to_string(combo->minimumSizeHint().width()));
          }
          if (std::string(width_name) == "default" && captured_languages.contains(language.code)) {
            const auto key = list->item(row)->data(Qt::UserRole).toString().toStdString();
            const auto shot =
                capture_widget_artifact("preferences_page_" + std::to_string(row) + "_" + key + "_" + lang, dialog);
            // The plug-in folder buttons' row is transparent: right of Remove it matches the
            // panel beside the row, not the global QWidget background (a dark band before).
            if (auto* buttons = page->findChild<QWidget*>(QStringLiteral("preferencesPluginFolderButtons"));
                buttons != nullptr && buttons->isVisibleTo(page) && !shot.isNull()) {
              const auto inside = buttons->mapTo(&dialog, QPoint(buttons->width() - 4, buttons->height() / 2));
              const auto beside = buttons->mapTo(&dialog, QPoint(-4, buttons->height() / 2));
              expect(shot.pixelColor(inside) == shot.pixelColor(beside),
                     where + "the plug-in folder buttons' row has its own background");
            }
            // The whole page, the part below the fold included.
            if (auto* scroll = page->findChild<QScrollArea*>(); scroll != nullptr && scroll->widget() != nullptr) {
              (void)capture_widget_artifact(
                  "preferences_page_content_" + std::to_string(row) + "_" + key + "_" + lang, *scroll->widget());
            }
          }
        }
      }
      dialog.resize(default_size);
      settle();
    });
  }
  CHECK(manager.set_language(QStringLiteral("en"), false));
  CHECK(saw_grid_style);
  CHECK(checked > 0);
}

// GitHub issue 489: an open combo list shows every entry whole. Every combo on every
// Preferences page is opened and each row of its list must fit the list's width, in English
// and the longer German and Russian, under the suite's style (Fusion: the list is a menu) and
// the Windows styles (a list view) when Qt finds them: a release ships the styles plug-in, a
// development build does not, so set QT_PLUGIN_PATH to the Qt kit's plugins folder to run
// those. Captures show the lists the issue's screenshots show, open over the dialog.
void ui_preferences_combo_lists_fit_their_entries() {
  SettingsValueRestorer restore_size(QStringLiteral("preferences/dialogSize"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/dialogSize"));
    settings.sync();
  }
  const auto expect = [](bool ok, const std::string& message) {
    if (!ok) {
      patchy::test::report_failure(message);
    }
  };
  const auto settle = [] {
    for (int pass = 0; pass < 4; ++pass) {
      QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      QApplication::processEvents();
    }
  };
  // The dialog with the open list painted where it sits on screen, cropped around the list.
  // Not save_window_popup_artifact: Qt's list window keeps its unthemed frame color, which
  // that helper's theme check refuses.
  const auto capture_open_list = [](const std::string& name, QDialog& dialog, QComboBox& combo, QWidget& popup) {
    auto shot = dialog.grab().toImage();
    const auto origin = dialog.mapToGlobal(QPoint(0, 0));
    const auto popup_position = popup.mapToGlobal(QPoint(0, 0)) - origin;
    {
      QPainter painter(&shot);
      painter.drawPixmap(popup_position, popup.grab());
    }
    const auto crop = QRect(combo.mapToGlobal(QPoint(0, 0)) - origin, combo.size())
                          .united(QRect(popup_position, popup.size()))
                          .adjusted(-220, -14, 48, 14)
                          .intersected(shot.rect());
    save_image_artifact(name, shot.copy(crop));
  };
  const std::map<QString, std::string> captured_combos = {
      {QStringLiteral("preferencesToolFlyoutOpenCombo"), "tool_groups"},
      {QStringLiteral("preferencesUpdateCheckIntervalCombo"), "update_interval"},
      {QStringLiteral("preferencesRecoveryIntervalCombo"), "recovery_interval"},
      {QStringLiteral("preferencesToolbarIconSizeCombo"), "icon_size"},
  };
  QStringList style_keys{QString()};  // the suite's own style first
  for (const auto& key : {QStringLiteral("windows11"), QStringLiteral("windowsvista")}) {
    if (QStyleFactory::keys().contains(key, Qt::CaseInsensitive)) {
      style_keys.append(key);
    }
  }
  auto& manager = patchy::ui::LocalizationManager::instance();
  int checked = 0;
  for (const auto& style_key : style_keys) {
    if (!style_key.isEmpty()) {
      QApplication::setStyle(new patchy::ui::AppStyle(QStyleFactory::create(style_key)));
    }
    const auto style_name = style_key.isEmpty() ? std::string("suite") : style_key.toStdString();
    {
      patchy::ui::MainWindow window;
      show_window(window);
      for (const auto& code : {QStringLiteral("en"), QStringLiteral("de"), QStringLiteral("ru")}) {
        CHECK(manager.set_language(code, false));
        QApplication::processEvents();
        const auto lang = code.toStdString();
        run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
          auto* list = preferences_page_list(dialog);
          CHECK(list != nullptr);
          if (list == nullptr) {
            return;
          }
          settle();
          for (int row = 0; row < list->count(); ++row) {
            list->setCurrentRow(row);
            settle();
            auto* page = preferences_current_page(dialog);
            if (page == nullptr) {
              continue;
            }
            for (auto* combo : page->findChildren<QComboBox*>()) {
              if (!combo->isVisibleTo(page) || combo->count() == 0) {
                continue;
              }
              ++checked;
              const auto where = style_name + " / " + lang + " / " + list->item(row)->text().toStdString() + " / " +
                                 combo->objectName().toStdString() + ": ";
              combo->showPopup();
              settle();
              auto* view = combo->view();
              auto* popup = view->window();
              expect(popup->isVisible(), where + "the list did not open");
              const int room = view->viewport()->width();
              for (int item = 0; item < combo->count(); ++item) {
                const auto index = view->model()->index(item, combo->modelColumn(), view->rootIndex());
                if (combo->itemText(item).isEmpty()) {
                  continue;  // a separator
                }
                // Checked as each style draws the row at its real width: a menu-style row
                // (Fusion) fits when the size the style asks for the text's size fits; a list
                // row (the Windows styles) when the text fits the style's text rectangle less
                // its text margins.
                const auto item_text = combo->itemText(item);
                const int text = std::max(combo->fontMetrics().horizontalAdvance(item_text),
                                          view->fontMetrics().horizontalAdvance(item_text));
                auto* delegate = view->itemDelegateForIndex(index);
                QStyleOptionViewItem option;
                option.initFrom(view);
                option.font = view->font();
                int needs = 0;
                int has = room;
                if (qobject_cast<QStyledItemDelegate*>(delegate) != nullptr) {
                  option.widget = view;
                  option.text = item_text;
                  option.features |= QStyleOptionViewItem::HasDisplay;
                  option.rect = view->visualRect(index);
                  needs = text;
                  has = view->style()->subElementRect(QStyle::SE_ItemViewItemText, &option, view).width() -
                        2 * (view->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, view) + 1);
                } else {
                  option.rect = QRect(0, 0, text, combo->fontMetrics().height());
                  needs = delegate->sizeHint(option, index).width();
                }
                expect(needs <= has && text < room, where + "'" + item_text.toStdString() + "' needs " +
                                                        std::to_string(needs) + " px of " + std::to_string(has) +
                                                        " (text " + std::to_string(text) + ", list " +
                                                        std::to_string(room) + ")");
              }
              if (const auto found = captured_combos.find(combo->objectName());
                  found != captured_combos.end() && (code == QStringLiteral("en") || code == QStringLiteral("de"))) {
                capture_open_list("preferences_combo_list_" + found->second + "_" + lang + "_" + style_name, dialog,
                                  *combo, *popup);
              }
              combo->hidePopup();
              settle();
            }
          }
        });
      }
      CHECK(manager.set_language(QStringLiteral("en"), false));
    }
    if (!style_key.isEmpty()) {
      QApplication::setStyle(new patchy::ui::AppStyle);
    }
  }
  CHECK(checked > 0);
}

// GitHub issue 144: Preferences answers Photoshop's Ctrl+K off macOS (Cmd+, there).
void ui_preferences_hotkey_is_ctrl_k_off_macos() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* action = require_hotkey_action(window, QStringLiteral("file.preferences"));
#ifdef Q_OS_MACOS
  CHECK(action->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_Comma));
#else
  CHECK(action->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_K));
#endif
}

// GitHub issue 526 follow-up: the 90 px minimum holds for the Application page's combos
// (Toolbar icon size is a Fixed-size field whose own width is about 67 px) when a custom
// theme is active as Preferences opens and after the theme changes while it is open.
void ui_preferences_combos_keep_a_minimum_width_across_theme_changes() {
  SettingsValueRestorer restore_size(QStringLiteral("preferences/dialogSize"));
  SettingsValueRestorer restore_page(QStringLiteral("preferences/lastPage"));
  ColorSchemeRestorer restore_active;
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/dialogSize"));
    settings.setValue(QStringLiteral("preferences/lastPage"), QStringLiteral("application"));
    settings.sync();
  }
  constexpr int kMinimumComboWidth = 90;
  const auto settle = [] {
    for (int pass = 0; pass < 6; ++pass) {
      QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
      QApplication::processEvents();
    }
  };
  const auto check_combos = [&](QDialog& dialog, const std::string& when) {
    settle();
    for (const auto* name : {"preferencesToolbarIconSizeCombo", "preferencesToolFlyoutOpenCombo",
                             "preferencesLanguageCombo"}) {
      auto* combo = dialog.findChild<QComboBox*>(QLatin1String(name));
      CHECK(combo != nullptr);
      if (combo == nullptr) {
        continue;
      }
      if (combo->width() < kMinimumComboWidth) {
        patchy::test::report_failure(when + ": " + name + " is " + std::to_string(combo->width()) + " px wide");
      }
    }
  };
  patchy::ui::CustomTheme gray;
  gray.base = patchy::ui::ColorScheme::Dark;
  gray.palette = patchy::ui::dark_palette();
  gray.palette.window_bg = QColor(82, 82, 82);
  patchy::ui::ThemeManager::instance().set_custom_theme(QStringLiteral("gray-526.patchytheme"), gray,
                                                        /*persist=*/false);
  QApplication::processEvents();
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/false, [&](QDialog& dialog) {
    check_combos(dialog, "custom theme at open");
    ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Light);
    check_combos(dialog, "after Light");
    ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
    check_combos(dialog, "after Dark");
    patchy::ui::ThemeManager::instance().set_custom_theme(QStringLiteral("gray-526.patchytheme"), gray,
                                                          /*persist=*/false);
    check_combos(dialog, "after custom theme");
  });
  patchy::ui::ThemeManager::instance().clear_custom_theme(/*persist=*/false);
}

// GitHub issue 92: the interval gate of the startup update check, without any network.
void ui_update_check_interval_gates_the_startup_check() {
  using patchy::ui::startup_update_check_due;
  constexpr qint64 kDay = 24 * 60 * 60;
  constexpr qint64 kNow = 1'800'000'000;

  constexpr qint64 kHour = 60 * 60;
  // kNow is 08:00 UTC; the gate counts calendar days in the given zone (GitHub issue 189).
  const QTimeZone utc(QTimeZone::UTC);
  CHECK(QDateTime::fromSecsSinceEpoch(kNow, utc).time() == QTime(8, 0));

  // Every launch is the default and always due.
  CHECK(patchy::ui::kDefaultUpdateCheckIntervalDays == 0);
  CHECK(startup_update_check_due(0, kNow - 1, kNow, utc));
  CHECK(startup_update_check_due(0, kNow, kNow, utc));
  for (const int days : {1, 7, 14, 30}) {
    CHECK(!startup_update_check_due(days, kNow - 1, kNow, utc));
    // Earlier on the same day, or that many days back but still not that many dates.
    CHECK(!startup_update_check_due(days, kNow - 8 * kHour, kNow, utc));
    CHECK(!startup_update_check_due(days, kNow - (days - 1) * kDay - 8 * kHour, kNow, utc));
    // The last minute of the day `days` dates back is enough, even short of days * 24 h.
    CHECK(startup_update_check_due(days, kNow - (days - 1) * kDay - 8 * kHour - 60, kNow, utc));
    CHECK(startup_update_check_due(days, kNow - days * kDay, kNow, utc));
    // Never checked, or a record from the future (the clock moved back).
    CHECK(startup_update_check_due(days, 0, kNow, utc));
    CHECK(startup_update_check_due(days, kNow + kDay, kNow, utc));
  }
  // Daily: a check at 23:00 the evening before makes a 07:00 launch due, a check at 01:00
  // the same morning does not. The day boundary is the user's own: 07:00 UTC the same day
  // is 16:00 in UTC+9, the same date as kNow (17:00 there), but 23:00 UTC the day before
  // is 08:00 there, so UTC+9 still calls it today.
  CHECK(startup_update_check_due(1, kNow - 9 * kHour, kNow - kHour, utc));
  CHECK(!startup_update_check_due(1, kNow - 7 * kHour, kNow - kHour, utc));
  const auto tokyo = QTimeZone::fromSecondsAheadOfUtc(9 * 60 * 60);
  CHECK(!startup_update_check_due(1, kNow - kHour, kNow, tokyo));
  CHECK(!startup_update_check_due(1, kNow - 9 * kHour, kNow, tokyo));
  CHECK(startup_update_check_due(1, kNow - 9 * kHour, kNow, utc));

  for (const int days : patchy::ui::kUpdateCheckIntervalDays) {
    CHECK(patchy::ui::normalize_update_check_interval_days(days) == days);
  }
  CHECK(patchy::ui::normalize_update_check_interval_days(1) == 1);
  CHECK(patchy::ui::normalize_update_check_interval_days(5) == 0);
  CHECK(patchy::ui::normalize_update_check_interval_days(-7) == 0);

  SettingsValueRestorer restore_interval(QStringLiteral("updates/checkIntervalDays"));
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("updates/checkIntervalDays"));
    settings.sync();
  }
  CHECK(patchy::ui::stored_update_check_interval_days() == 0);

  using patchy::ui::update_prompt_wanted;
  CHECK(update_prompt_wanted(QStringLiteral("9.9"), QString()));
  CHECK(update_prompt_wanted(QStringLiteral("9.9"), QStringLiteral("not a version")));
  CHECK(!update_prompt_wanted(QStringLiteral("9.9"), QStringLiteral("9.9")));
  CHECK(!update_prompt_wanted(QStringLiteral("9.8"), QStringLiteral("9.9")));
  CHECK(update_prompt_wanted(QStringLiteral("9.10"), QStringLiteral("9.9")));
}

// The startup check against a loopback manifest: skipped inside the interval, run and
// recorded once it has passed, and always run on "every launch".
void ui_update_startup_check_honors_stored_interval() {
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  SettingsValueRestorer restore_interval(QStringLiteral("updates/checkIntervalDays"));
  SettingsValueRestorer restore_last_check(QStringLiteral("updates/lastCheckSecsSinceEpoch"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);
    settings.sync();
  }
  // Nothing newer, so no prompt opens.
  ManifestServer server(R"({"platforms": {"windows": {"version": "0.0.1", "download_url": "https://rtsoft.com/w.exe"},
                                          "windows-arm64": {"version": "0.0.1", "download_url": "https://rtsoft.com/wa.exe"},
                                          "macos": {"version": "0.0.1", "download_url": "https://rtsoft.com/m.dmg"},
                                          "macos-x64": {"version": "0.0.1", "download_url": "https://rtsoft.com/mx.dmg"},
                                          "linux": {"version": "0.0.1", "download_url": "https://rtsoft.com/l.flatpak"}}})");
  const UpdateManifestUrlOverride override(server.manifest_url());
  patchy::ui::MainWindow window;
  show_window(window);

  constexpr qint64 kDay = 24 * 60 * 60;
  const auto now = QDateTime::currentSecsSinceEpoch();

  patchy::ui::set_stored_update_check_interval_days(7);
  patchy::ui::set_stored_update_last_check_secs(now - 3600);
  window.begin_startup_update_check();
  process_events_for(500);
  CHECK(server.requests() == 0);
  CHECK(patchy::ui::stored_update_last_check_secs() == now - 3600);

  patchy::ui::set_stored_update_last_check_secs(now - 8 * kDay);
  window.begin_startup_update_check();
  CHECK(process_events_until([&] { return patchy::ui::stored_update_last_check_secs() >= now; }, 15000));
  CHECK(server.requests() == 1);

  // Daily: a check already made today waits for tomorrow, one two days back runs.
  patchy::ui::set_stored_update_check_interval_days(1);
  patchy::ui::set_stored_update_last_check_secs(QDateTime::currentSecsSinceEpoch());
  const auto checked_today = patchy::ui::stored_update_last_check_secs();
  window.begin_startup_update_check();
  process_events_for(500);
  CHECK(server.requests() == 1);
  patchy::ui::set_stored_update_last_check_secs(checked_today - 2 * kDay);
  window.begin_startup_update_check();
  CHECK(process_events_until([&] { return patchy::ui::stored_update_last_check_secs() >= checked_today; }, 15000));
  CHECK(server.requests() == 2);

  // The record is fresh now, but "every launch" checks regardless.
  patchy::ui::set_stored_update_check_interval_days(0);
  window.begin_startup_update_check();
  CHECK(process_events_until([&] { return server.requests() == 3; }, 15000));
}

// GitHub issue 189: "Daily" sits between "Every launch" and "Weekly", for people who start
// Patchy several times a day. The capture shows the row and the open list.
void ui_update_preference_offers_daily_interval() {
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  SettingsValueRestorer restore_interval(QStringLiteral("updates/checkIntervalDays"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);
    settings.remove(QStringLiteral("updates/checkIntervalDays"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);

  run_preferences_dialog(window, /*accept=*/true, [](QDialog& dialog) {
    auto* row = dialog.findChild<QWidget*>(QStringLiteral("preferencesUpdateCheckRow"));
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesUpdateCheckIntervalCombo"));
    CHECK(row != nullptr && combo != nullptr);
    if (row == nullptr || combo == nullptr) {
      return;
    }
    QList<QImage> strips;
    auto* group = row->parentWidget();
    strips << (group != nullptr ? group->grab(QRect(0, std::max(0, row->y() - 30), group->width(), row->height() + 60))
                                : row->grab())
                  .toImage();
    combo->view()->setMinimumWidth(combo->view()->sizeHintForColumn(0) + 24);
    combo->showPopup();
    QApplication::processEvents();
    strips << combo->view()->window()->grab().toImage();
    combo->hidePopup();
    QApplication::processEvents();
    save_stacked_artifact("issue189_update_check_interval", strips);
    const auto daily = combo->findData(1);
    CHECK(daily == 1);
    if (daily >= 0) {
      CHECK(combo->itemText(daily) == QStringLiteral("Daily"));
      combo->setCurrentIndex(daily);
    }
  });
  CHECK(patchy::ui::stored_update_check_interval_days() == 1);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("updates/checkIntervalDays")).toInt() == 1);
}

void ui_update_preference_persists_check_interval() {
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  SettingsValueRestorer restore_interval(QStringLiteral("updates/checkIntervalDays"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);
    settings.remove(QStringLiteral("updates/checkIntervalDays"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);

  run_preferences_dialog(window, /*accept=*/true, [](QDialog& dialog) {
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesUpdateCheckIntervalCombo"));
    CHECK(combo != nullptr);
    if (combo == nullptr) {
      return;
    }
    // Every launch stays the default; the stored value is the day count, never an index.
    CHECK(combo->isEnabled());
    CHECK(combo->currentData().toInt() == 0);
    CHECK(combo->currentText() == QStringLiteral("Every launch"));
    QList<int> days;
    for (int index = 0; index < combo->count(); ++index) {
      days.push_back(combo->itemData(index).toInt());
    }
    CHECK(days == QList<int>({0, 1, 7, 14, 30}));
    combo->setCurrentIndex(combo->findData(14));
  });
  CHECK(patchy::ui::stored_update_check_interval_days() == 14);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("updates/checkIntervalDays")).toInt() == 14);

  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesUpdateCheckIntervalCombo"));
    auto* check = dialog.findChild<QCheckBox*>(QStringLiteral("preferencesCheckForUpdatesCheck"));
    CHECK(combo != nullptr && check != nullptr);
    if (combo == nullptr || check == nullptr) {
      return;
    }
    CHECK(combo->currentData().toInt() == 14);
    check->setChecked(false);
    CHECK(!combo->isEnabled());
  });
}

// Release notes in the update prompt (GitHub issue 794) come from packaging/update_info.json
// beside the manifest's folder: {"format": 1, "releases": [{"version", "date", "notes": {"en"}}]}.
QByteArray update_info_test_json() {
  return QByteArrayLiteral(
      R"({"format": 1, "releases": [
  {"version": "9.9", "date": "2099-01-02",
   "notes": {"en": "- **Ninth.** Notes for nine nine. ([Issue 1](https://github.com/SethRobinson/Patchy/issues/1))\n- **Fixes.** A relative [doc link](docs/auto-update.md).\n- A picture ![x](file:///C:/Windows/win.ini) and <b>raw html</b>.",
             "de": "- Neun."}},
  {"version": "9.8", "date": "2099-01-01", "notes": {"en": "- Eight."}},
  {"version": "9.7", "date": "2098-12-01", "notes": {"en": "- Seven."}},
  {"version": "9.6", "notes": {"en": "- Six, no date."}},
  {"version": "1.0", "date": "2020-06-01", "notes": {"en": "- Old."}}
]})");
}

// PATCHY_TEST_CAPTURE_HOLD_MS (test-only; docs/auto-update.md, "Tests"): the update prompt's
// capture tests keep their dialog open that long after their own capture, at the size it opens
// at, so an outside tool can grab the real window with its frame on a native platform
// (PATCHY_UI_TEST_PLATFORM=windows). 0, the default, holds nothing.
int update_prompt_capture_hold_ms() {
  return std::max(0, qEnvironmentVariableIntValue("PATCHY_TEST_CAPTURE_HOLD_MS"));
}

QStringList release_note_versions(const std::vector<patchy::ui::ReleaseNotesSection>& sections) {
  QStringList versions;
  for (const auto& section : sections) {
    versions.push_back(section.version);
  }
  return versions;
}

std::vector<patchy::ui::ReleaseNotesSection> parse_info(const char* json, const char* language = "en") {
  return patchy::ui::parse_update_info(QByteArray(json), QString::fromLatin1(language));
}

// The file's shape, and every way it can be broken: a broken file gives nothing, a broken entry
// is skipped and the rest kept, unknown keys and a newer "format" are read as far as understood.
void ui_update_info_parses_and_skips_what_it_cannot_use() {
  const auto good = patchy::ui::parse_update_info(update_info_test_json(), QStringLiteral("en"));
  CHECK(release_note_versions(good) ==
        (QStringList{QStringLiteral("9.9"), QStringLiteral("9.8"), QStringLiteral("9.7"), QStringLiteral("9.6"),
                     QStringLiteral("1.0")}));
  CHECK(good.size() == 5 && good[0].date == QDate(2099, 1, 2) && good[0].markdown.startsWith(QStringLiteral("- **Ninth.**")));
  CHECK(good.size() == 5 && !good[3].date.isValid());  // no date: the heading shows none

  // Nothing usable in the body at all.
  for (const char* broken : {"", "   ", "not json", "{\"releases\": [", "[]", "[{\"version\": \"1.0\"}]", "{}", "null", "42",
                             "{\"releases\": {}}", "{\"releases\": \"1.0\"}", "{\"releases\": null}", "{\"releases\": []}",
                             "{\"Releases\": [{\"version\": \"1.0\", \"notes\": {\"en\": \"x\"}}]}"}) {
    CHECK(parse_info(broken).empty());
  }
  // Invalid UTF-8 in the body: QJsonDocument refuses it.
  CHECK(patchy::ui::parse_update_info(QByteArray("{\"releases\": [{\"version\": \"1.0\", \"notes\": {\"en\": \"\xff\xfe\"}}]}"),
                                      QStringLiteral("en"))
            .empty());

  // One bad entry is skipped; the rest stay.
  const auto mixed = parse_info(R"({"releases": [
      5, "text", null, [],
      {"notes": {"en": "no version"}},
      {"version": 1.5, "notes": {"en": "a number"}},
      {"version": "next", "notes": {"en": "not a version"}},
      {"version": "", "notes": {"en": "empty version"}},
      {"version": "2.9"},
      {"version": "2.8", "notes": "a string"},
      {"version": "2.7", "notes": {"en": 5}},
      {"version": "2.6", "notes": {"en": "   "}},
      {"version": "2.5", "notes": {"fr": "no English"}},
      {"version": "2.4", "date": "2026-13-45", "notes": {"en": "a bad date"}},
      {"version": "2.3", "date": 20261209, "notes": {"en": "a number for a date"}},
      {"version": "v2.2", "date": "2026-12-09", "notes": {"en": "first 2.2"}},
      {"version": "2.2", "date": "2026-12-10", "notes": {"en": "second 2.2"}},
      {"version": "2.10", "date": "2026-12-11", "notes": {"en": "out of order"}, "future_key": {"x": 1}}
    ], "future": true})");
  CHECK(release_note_versions(mixed) ==
        (QStringList{QStringLiteral("2.4"), QStringLiteral("2.3"), QStringLiteral("2.2"), QStringLiteral("2.10")}));
  CHECK(mixed.size() == 4 && !mixed[0].date.isValid() && !mixed[1].date.isValid());
  CHECK(mixed.size() == 4 && mixed[2].markdown == QStringLiteral("first 2.2") && mixed[2].date == QDate(2026, 12, 9));

  // A later format with more keys still reads.
  const auto newer = parse_info(R"({"format": 7, "channels": ["beta"], "releases": [
      {"version": "3.0", "date": "2027-01-01", "notes": {"en": "Three.", "en-x-rich": {"blocks": []}}, "size": 12}]})");
  CHECK(release_note_versions(newer) == QStringList{QStringLiteral("3.0")});

  // Sorting and the range happen in the selection: an unsorted file still lists newest first.
  const auto selection = patchy::ui::select_release_notes(mixed, QStringLiteral("2.1"), QStringLiteral("2.10"));
  CHECK(release_note_versions(selection.sections) ==
        (QStringList{QStringLiteral("2.10"), QStringLiteral("2.4"), QStringLiteral("2.3"), QStringLiteral("2.2")}));
}

// Each release's notes in the UI language: the full tag (pt-BR), then the base (pt), then "en".
void ui_update_info_takes_the_ui_language_then_english() {
  const char* json = R"({"releases": [
      {"version": "1.3", "notes": {"en": "English 1.3", "pt-BR": "Brasil 1.3", "pt": "Portugal 1.3", "de": "Deutsch 1.3"}},
      {"version": "1.2", "notes": {"en": "English 1.2", "PT": "Portugal 1.2"}},
      {"version": "1.1", "notes": {"en": "English 1.1", "zh-CN": "Chinese 1.1"}},
      {"version": "1.0", "notes": {"pt-BR": "Brasil only"}}]})";
  const auto markdown = [](const std::vector<patchy::ui::ReleaseNotesSection>& sections) {
    QStringList texts;
    for (const auto& section : sections) {
      texts.push_back(section.markdown);
    }
    return texts;
  };
  CHECK(markdown(parse_info(json, "pt_BR")) == (QStringList{QStringLiteral("Brasil 1.3"), QStringLiteral("Portugal 1.2"),
                                                             QStringLiteral("English 1.1"), QStringLiteral("Brasil only")}));
  CHECK(markdown(parse_info(json, "pt-BR")) == markdown(parse_info(json, "pt_BR")));
  CHECK(markdown(parse_info(json, "de")) ==
        (QStringList{QStringLiteral("Deutsch 1.3"), QStringLiteral("English 1.2"), QStringLiteral("English 1.1")}));
  CHECK(markdown(parse_info(json, "zh_CN")) ==
        (QStringList{QStringLiteral("English 1.3"), QStringLiteral("English 1.2"), QStringLiteral("Chinese 1.1")}));
  // English, an empty tag and an unknown one all read "en"; 1.0 has no English and is skipped.
  for (const char* language : {"en", "", "xx-YY"}) {
    CHECK(release_note_versions(parse_info(json, language)) ==
          (QStringList{QStringLiteral("1.3"), QStringLiteral("1.2"), QStringLiteral("1.1")}));
  }
}

void ui_update_release_notes_selects_newer_versions_newest_first() {
  using patchy::ui::ReleaseNotesSection;
  using patchy::ui::select_release_notes;
  const auto section = [](const char* version, QDate date) {
    return ReleaseNotesSection{QString::fromLatin1(version), date, QStringLiteral("- Notes.")};
  };
  // The file as written: newest first, the 10 newest releases.
  std::vector<ReleaseNotesSection> file;
  for (int minor = 49; minor >= 40; --minor) {
    file.push_back(section(QStringLiteral("1.%1").arg(minor).toLatin1().constData(), QDate(2026, 12, 1)));
  }

  // Installed 1.45, latest 1.49: 1.49 to 1.46, newest first; the file reaches back to 1.45.
  auto selection = select_release_notes(file, QStringLiteral("1.45"), QStringLiteral("1.49"));
  CHECK(release_note_versions(selection.sections) ==
        (QStringList{QStringLiteral("1.49"), QStringLiteral("1.48"), QStringLiteral("1.47"), QStringLiteral("1.46")}));
  CHECK(!selection.more_versions);

  // Nothing newer than the installed version: nothing to show.
  CHECK(select_release_notes(file, QStringLiteral("1.49"), QStringLiteral("1.49")).sections.empty());
  CHECK(select_release_notes(file, QStringLiteral("1.50"), QStringLiteral("1.49")).sections.empty());
  // Notes for a version newer than the manifest's are not offered yet.
  CHECK(release_note_versions(select_release_notes(file, QStringLiteral("1.46"), QStringLiteral("1.48")).sections) ==
        (QStringList{QStringLiteral("1.48"), QStringLiteral("1.47")}));
  // Installed 1.39: the file's oldest, 1.40, is the very next version, so nothing is missing.
  selection = select_release_notes(file, QStringLiteral("1.39"), QStringLiteral("1.49"));
  CHECK(selection.sections.size() == 10 && !selection.more_versions);
  // Installed 1.30: versions between it and 1.40 are not in the file.
  selection = select_release_notes(file, QStringLiteral("1.30"), QStringLiteral("1.49"));
  CHECK(selection.sections.size() == 10 && selection.more_versions);
  // A repeated version keeps its first entry; out of order input is sorted.
  const std::vector<ReleaseNotesSection> shuffled{section("1.47", QDate(2026, 1, 1)), section("1.49", QDate()),
                                                  section("1.47", QDate(2026, 1, 2)), section("1.48", QDate())};
  selection = select_release_notes(shuffled, QStringLiteral("1.46"), QStringLiteral("1.49"));
  CHECK(release_note_versions(selection.sections) ==
        (QStringList{QStringLiteral("1.49"), QStringLiteral("1.48"), QStringLiteral("1.47")}));
  CHECK(selection.sections.size() == 3 && selection.sections[2].date == QDate(2026, 1, 1));

  // More than ten newer versions: the newest ten, and a pointer to the rest.
  std::vector<ReleaseNotesSection> many;
  for (int minor = 30; minor >= 10; --minor) {
    many.push_back(ReleaseNotesSection{QStringLiteral("1.%1").arg(minor), QDate(), QStringLiteral("x")});
  }
  selection = select_release_notes(many, QStringLiteral("1.10"), QStringLiteral("1.30"));
  CHECK(selection.sections.size() == static_cast<std::size_t>(patchy::ui::kReleaseNotesMaxVersions));
  CHECK(!selection.sections.empty() && selection.sections.front().version == QStringLiteral("1.30") &&
        selection.sections.back().version == QStringLiteral("1.21"));
  CHECK(selection.more_versions);

  // The dialog's Markdown: one "Version N - date" heading per version, the date in the UI's
  // language, and the pointer to the full notes when versions are missing.
  patchy::ui::ReleaseNotesResult result;
  result.loaded = true;
  result.selection = select_release_notes(
      std::vector<ReleaseNotesSection>{section("1.49", QDate(2026, 12, 8)), section("1.48", QDate())},
      QStringLiteral("1.40"), QStringLiteral("1.49"));
  const auto english = patchy::ui::release_notes_markdown(result, QLocale(QStringLiteral("en")));
  CHECK(english.indexOf(QStringLiteral("### Version 1.49 - December 8, 2026")) == 0);
  CHECK(english.contains(QStringLiteral("### Version 1.48\n")));
  CHECK(english.endsWith(QStringLiteral("Older versions are in the full release notes.")));
  CHECK(patchy::ui::release_notes_markdown(result, QLocale(QStringLiteral("de")))
            .startsWith(QStringLiteral("### Version 1.49 - 8. Dezember 2026")));
  CHECK(patchy::ui::release_notes_markdown(patchy::ui::ReleaseNotesResult{}, QLocale(QStringLiteral("en"))).isEmpty());
}

// The heading's date: the UI language's long date without the weekday.
void ui_update_release_notes_date_follows_the_ui_language() {
  const QDate date(2026, 12, 9);  // a Wednesday
  const auto en = patchy::ui::release_notes_date_text(date, QLocale(QStringLiteral("en")));
  CHECK(en == QStringLiteral("December 9, 2026"));
  CHECK(patchy::ui::release_notes_date_text(date, QLocale(QStringLiteral("de"))) == QStringLiteral("9. Dezember 2026"));
  const auto ja = patchy::ui::release_notes_date_text(date, QLocale(QStringLiteral("ja")));
  CHECK(ja.contains(QStringLiteral("2026")) && ja.contains(QStringLiteral("12")) && ja.contains(QStringLiteral("9")));
  for (const auto& language : {QStringLiteral("en"), QStringLiteral("de"), QStringLiteral("fr"), QStringLiteral("ja"),
                               QStringLiteral("ru"), QStringLiteral("ar"), QStringLiteral("he"), QStringLiteral("ko"),
                               QStringLiteral("zh_CN"), QStringLiteral("pt_BR")}) {
    const QLocale locale(language);
    const auto text = patchy::ui::release_notes_date_text(date, locale);
    CHECK(!text.isEmpty());
    CHECK(!text.contains(locale.dayName(3, QLocale::LongFormat)));  // no weekday
    CHECK(!text.trimmed().endsWith(QLatin1Char(',')) && !text.trimmed().startsWith(QLatin1Char(',')));
  }
  CHECK(patchy::ui::release_notes_date_text(QDate(), QLocale(QStringLiteral("en"))).isEmpty());
}

void ui_update_release_notes_url_follows_the_manifest() {
  {
    const EnvironmentVariableRestorer restore("PATCHY_UPDATE_MANIFEST_URL");
    qunsetenv("PATCHY_UPDATE_MANIFEST_URL");
    CHECK(patchy::ui::release_notes_url() ==
          QUrl(QStringLiteral("https://raw.githubusercontent.com/SethRobinson/Patchy/main/packaging/update_info.json")));
  }
  const UpdateManifestUrlOverride override(QStringLiteral("http://127.0.0.1:8123/trial/latest_version.json?x=1"));
  CHECK(patchy::ui::release_notes_url() == QUrl(QStringLiteral("http://127.0.0.1:8123/trial/packaging/update_info.json")));
}

// Every way the download can fail ends in "not loaded" within the deadline, never a wait or a
// late call; a redirect on the same server is followed as for the manifest.
void ui_update_release_notes_download_failures_end_in_not_loaded() {
  const auto fetch = [](const QString& manifest_url, int timeout_ms) {
    const UpdateManifestUrlOverride override(manifest_url);
    QObject owner;
    std::optional<patchy::ui::ReleaseNotesResult> result;
    int calls = 0;
    QElapsedTimer timer;
    timer.start();
    patchy::ui::request_release_notes(&owner, QStringLiteral("1.0"), QStringLiteral("9.9"), QStringLiteral("en"),
                                      [&](patchy::ui::ReleaseNotesResult r) {
                                        ++calls;
                                        result = std::move(r);
                                      },
                                      timeout_ms);
    CHECK(process_events_until([&] { return result.has_value(); }, timeout_ms + 5000));
    CHECK(timer.elapsed() < timeout_ms + 2000);
    process_events_for(100);
    CHECK(calls == 1);
    return result.value_or(patchy::ui::ReleaseNotesResult{});
  };
  const auto http = [](int status, const char* reason, const QByteArray& body, const QByteArray& extra = {}) {
    return "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\nConnection: close\r\n" + extra +
           "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
  };

  ManifestServer server(about_update_manifest("9.9"));
  server.set_file(QStringLiteral("good.json"), update_info_test_json());
  const auto url_serving = [&server](const char* name, const QByteArray& response) {
    server.set_response(QStringLiteral("update_info.json"), response);
    (void)name;
    return server.manifest_url();
  };

  // The good file loads (the baseline the failures are measured against).
  CHECK(fetch(url_serving("ok", http(200, "OK", update_info_test_json())), 6000).loaded);
  // A redirect to another path on the same server is followed.
  const auto location = QStringLiteral("Location: http://127.0.0.1:%1/packaging/good.json\r\n")
                            .arg(QUrl(server.manifest_url()).port())
                            .toLatin1();
  CHECK(fetch(url_serving("redirect", http(302, "Found", QByteArray(), location)), 6000).loaded);
  // HTTP errors, an empty body, garbage, a body over the size cap.
  CHECK(!fetch(url_serving("404", http(404, "Not Found", QByteArray("404: Not Found"))), 6000).loaded);
  CHECK(!fetch(url_serving("500", http(500, "Internal Server Error", QByteArray("oops"))), 6000).loaded);
  CHECK(!fetch(url_serving("empty", http(200, "OK", QByteArray())), 6000).loaded);
  CHECK(!fetch(url_serving("html", http(200, "OK", QByteArray("<html><body>Rate limited</body></html>"))), 6000).loaded);
  CHECK(!fetch(url_serving("utf8", http(200, "OK", QByteArray("{\"releases\": [{\"version\": \"9.9\", \"notes\": {\"en\": \"\xc3\x28\"}}]}"))), 6000).loaded);
  QByteArray huge = update_info_test_json();
  huge.replace("Eight.", QByteArray(static_cast<qsizetype>(patchy::ui::kReleaseNotesMaxBytes), 'x'));
  CHECK(!fetch(url_serving("huge", http(200, "OK", huge)), 6000).loaded);
  // A file whose entries are all unusable shows the failure text too.
  CHECK(!fetch(url_serving("unusable", http(200, "OK", QByteArray(R"({"releases": [{"version": "9.9"}, 7]})"))), 6000).loaded);
  // Connection refused (nothing listens on port 1), a host that does not resolve, and a server
  // that never answers (the deadline ends it).
  CHECK(!fetch(QStringLiteral("http://127.0.0.1:1/latest_version.json"), 6000).loaded);
  CHECK(!fetch(QStringLiteral("http://patchy-update-notes-test.invalid/latest_version.json"), 1500).loaded);
  ManifestServer silent(about_update_manifest("9.9"));
  silent.hold_other_files();
  CHECK(!fetch(silent.manifest_url(), 400).loaded);
}

// The notes box shows the downloaded Markdown without raw HTML, and loads no resource at all:
// an image the notes name, a file:// or a UNC path, gives nothing.
void ui_update_release_notes_box_loads_no_resources() {
  patchy::ui::ReleaseNotesBrowser browser;
  for (const auto& name : {QStringLiteral("file:///C:/Windows/win.ini"), QStringLiteral("file://server/share/a.png"),
                           QStringLiteral("//server/share/a.png"), QStringLiteral("https://example.com/a.png"),
                           QStringLiteral("a.png")}) {
    CHECK(browser.loadResource(QTextDocument::ImageResource, QUrl(name)).isNull());
    CHECK(browser.loadResource(QTextDocument::StyleSheetResource, QUrl(name)).isNull());
  }
}

// The prompt opens at once with "Loading release notes...", then shows each newer version
// under its own heading, newest first, with the link to every release and the usual checkbox
// and buttons. update_info.json comes from the manifest's folder on a loopback server.
void ui_update_available_dialog_shows_release_notes() {
  ManifestServer server(about_update_manifest("9.9"));
  server.set_file(QStringLiteral("update_info.json"), update_info_test_json());
  const UpdateManifestUrlOverride override(server.manifest_url());
  patchy::ui::MainWindow window;
  show_window(window);

  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<patchy::ui::UpdateAvailableDialog*>(
        find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    saw_dialog = true;
    auto* notes = dialog->findChild<QTextBrowser*>(QStringLiteral("updateReleaseNotesBrowser"));
    CHECK(notes != nullptr);
    if (notes == nullptr) {
      dialog->reject();
      return;
    }
    CHECK(notes->toPlainText() == QStringLiteral("Loading release notes..."));
    // A UI text size other than 100% sizes the font in pixels, and Qt's Markdown import then
    // gives list items no margin of their own (card local-078): test with such a font.
    auto pixel_font = notes->font();
    pixel_font.setPixelSize(13);
    notes->setFont(pixel_font);
    CHECK(process_events_until([&] { return notes->toPlainText().contains(QStringLiteral("Version 9.9")); }, 15000));
    const auto text = notes->toPlainText();
    const auto v99 = text.indexOf(QStringLiteral("Version 9.9 - January 2, 2099"));
    const auto v98 = text.indexOf(QStringLiteral("Version 9.8 - January 1, 2099"));
    const auto v97 = text.indexOf(QStringLiteral("Version 9.7 - December 1, 2098"));
    const auto v96 = text.indexOf(QStringLiteral("Version 9.6\n"));
    CHECK(v99 >= 0 && v98 > v99 && v97 > v98 && v96 > v97);
    CHECK(text.contains(QStringLiteral("Notes for nine nine.")));
    CHECK(!text.contains(QStringLiteral("Version 1.0")));
    CHECK(!text.contains(QStringLiteral("Older versions")));  // the file reaches back past 1.49
    CHECK(server.other_requests() == 1);                      // update_info.json, nothing else
    // Raw HTML is not markup: no bold run comes from <b>.
    for (auto block = notes->document()->begin(); block != notes->document()->end(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        if (it.fragment().text().contains(QStringLiteral("raw html"))) {
          CHECK(it.fragment().charFormat().fontWeight() <= QFont::Normal);
        }
      }
    }
    // Each list item has about half a line below it; the lines of a wrapped item keep theirs.
    const qreal item_gap = std::round(QFontMetricsF(notes->document()->defaultFont()).lineSpacing() *
                                      patchy::ui::kReleaseNotesListItemGap);
    CHECK(item_gap >= 4.0);
    int list_items = 0;
    for (auto block = notes->document()->begin(); block != notes->document()->end(); block = block.next()) {
      if (block.textList() != nullptr) {
        ++list_items;
        CHECK(block.blockFormat().bottomMargin() >= item_gap);
        CHECK(block.blockFormat().lineHeightType() == QTextBlockFormat::SingleHeight);
      }
    }
    CHECK(list_items >= 6);  // three under 9.9, one each under 9.8, 9.7 and 9.6
    // The issue link is a real anchor; links open in the browser, never inside the box.
    CHECK(notes->toHtml().contains(QStringLiteral("https://github.com/SethRobinson/Patchy/issues/1")));
    CHECK(!notes->openLinks() && !notes->openExternalLinks());
    auto* all_notes = dialog->findChild<QLabel*>(QStringLiteral("updateAllReleaseNotesLink"));
    CHECK(all_notes != nullptr && all_notes->isVisible() &&
          all_notes->text().contains(QStringLiteral("https://github.com/SethRobinson/Patchy/releases")) &&
          all_notes->text().contains(QStringLiteral("All release notes")));
    auto* skip = dialog->findChild<QCheckBox*>(QStringLiteral("updateSkipVersionCheck"));
    CHECK(skip != nullptr && skip->text() == QStringLiteral("Don't ask again about version 9.9") && !skip->isChecked());
    CHECK(dialog->text().contains(QStringLiteral("Patchy 9.9 is available.")));
    CHECK(dialog->findChild<QAbstractButton*>(QStringLiteral("updateNotNowButton")) != nullptr);
    CHECK(dialog->defaultButton() != nullptr);
    // The resize grip in the bottom-right corner never covers a button.
    if (auto* grip = dialog->findChild<QSizeGrip*>(); grip != nullptr && grip->isVisible()) {
      for (auto* button : dialog->findChildren<QPushButton*>()) {
        if (button->isVisible()) {
          const QRect button_rect(button->mapTo(dialog, QPoint(0, 0)), button->size());
          CHECK(!button_rect.intersects(grip->geometry()));
        }
      }
    }
    (void)capture_widget_artifact("update_available_release_notes", *dialog);
    dialog->reject();
  }));
  window.show_update_available(
      {QStringLiteral("windows"), QStringLiteral("9.9"), QUrl(QStringLiteral("https://rtsoft.com/w.exe"))});
  CHECK(saw_dialog);
}

// No notes (the file is missing, or never arrives): the box says so and the link to every
// release stays. Closing the prompt while the notes are still on their way is safe.
void ui_update_available_dialog_release_notes_failure() {
  {
    ManifestServer server(about_update_manifest("9.9"));  // update_info.json: 404
    const UpdateManifestUrlOverride override(server.manifest_url());
    patchy::ui::MainWindow window;
    show_window(window);
    bool saw_dialog = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("updateAvailableMessageBox"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      saw_dialog = true;
      auto* notes = dialog->findChild<QTextBrowser*>(QStringLiteral("updateReleaseNotesBrowser"));
      CHECK(notes != nullptr);
      if (notes != nullptr) {
        CHECK(process_events_until(
            [&] { return notes->toPlainText() == QStringLiteral("Release notes could not be loaded."); }, 15000));
      }
      auto* all_notes = dialog->findChild<QLabel*>(QStringLiteral("updateAllReleaseNotesLink"));
      CHECK(all_notes != nullptr && all_notes->isVisible());
      (void)capture_widget_artifact("update_available_release_notes_failed", *dialog);
      process_events_for(update_prompt_capture_hold_ms());
      dialog->reject();
    }));
    window.show_update_available(
        {QStringLiteral("windows"), QStringLiteral("9.9"), QUrl(QStringLiteral("https://rtsoft.com/w.exe"))});
    CHECK(saw_dialog);
  }
  {
    // The prompt closes while the request is still open: nothing is called afterwards.
    ManifestServer server(about_update_manifest("9.9"));
    server.hold_other_files();
    const UpdateManifestUrlOverride override(server.manifest_url());
    patchy::ui::MainWindow window;
    show_window(window);
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("updateAvailableMessageBox"));
      CHECK(dialog != nullptr);
      if (dialog != nullptr) {
        CHECK(process_events_until([&] { return server.other_requests() >= 1; }, 10000));
        dialog->reject();
      }
    }));
    window.show_update_available(
        {QStringLiteral("windows"), QStringLiteral("9.9"), QUrl(QStringLiteral("https://rtsoft.com/w.exe"))});
    process_events_for(300);
    CHECK(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")) == nullptr);
  }
}

// The committed packaging/update_info.json is what copies from 1.51 on download: it must read
// with the app's own parser, hold at most 10 releases newest first, each with English notes and
// a date, and its newest must be latest_version.json's version (the release step that bumps the
// manifest writes it; a skipped step or a broken hand edit fails here).
void ui_update_info_committed_file_is_valid() {
  QFile info_file(QStringLiteral(PATCHY_SOURCE_DIR "/packaging/update_info.json"));
  QFile manifest_file(QStringLiteral(PATCHY_SOURCE_DIR "/latest_version.json"));
  CHECK(info_file.open(QIODevice::ReadOnly) && manifest_file.open(QIODevice::ReadOnly));
  const auto bytes = info_file.readAll();
  CHECK(!bytes.startsWith("\xEF\xBB\xBF") && !bytes.contains('\r'));  // UTF-8 without a BOM, LF endings
  const auto raw = QJsonDocument::fromJson(bytes).object();
  CHECK(raw.value(QStringLiteral("format")).toInt() == 1);
  const auto raw_count = raw.value(QStringLiteral("releases")).toArray().size();
  const auto sections = patchy::ui::parse_update_info(bytes, QStringLiteral("en"));
  CHECK(!sections.empty() && static_cast<qsizetype>(sections.size()) == raw_count);  // no entry skipped
  CHECK(sections.size() <= static_cast<std::size_t>(patchy::ui::kReleaseNotesMaxVersions));
  for (std::size_t index = 0; index < sections.size(); ++index) {
    CHECK(sections[index].date.isValid());
    CHECK(!sections[index].markdown.trimmed().isEmpty());
    if (index > 0) {
      CHECK(patchy::ui::update_version_is_newer(sections[index - 1].version, sections[index].version));
    }
  }
  const auto manifest = QJsonDocument::fromJson(manifest_file.readAll()).object();
  // The newest version any platform is offered: a release that changes nothing on one platform
  // leaves that platform's entry at the version before (docs/release-process.md).
  const auto platforms = manifest.value(QStringLiteral("platforms")).toObject();
  QString latest;
  for (const auto& platform : platforms) {
    const auto version = platform.toObject().value(QStringLiteral("version")).toString();
    CHECK(!version.isEmpty());
    if (latest.isEmpty() || patchy::ui::update_version_is_newer(version, latest)) {
      latest = version;
    }
  }
  CHECK(!latest.isEmpty());
  CHECK(!sections.empty() && sections.front().version == latest);
}

// What the prompt looks like with the committed notes, for a copy four releases behind the
// newest one (a capture for review; the checks stay loose because the notes change with every
// release).
void ui_update_available_dialog_capture_with_repository_notes() {
  QFile info_file(QStringLiteral(PATCHY_SOURCE_DIR "/packaging/update_info.json"));
  CHECK(info_file.open(QIODevice::ReadOnly));
  const auto sections = patchy::ui::parse_update_info(info_file.readAll(), QStringLiteral("en"));
  CHECK(sections.size() >= 5);
  if (sections.size() < 5) {
    return;
  }
  const auto latest = sections.front().version;
  const auto installed = sections[4].version;
  patchy::ui::ReleaseNotesResult result;
  result.selection = patchy::ui::select_release_notes(sections, installed, latest);
  result.loaded = !result.selection.sections.empty();
  CHECK(result.selection.sections.size() == 4 && !result.selection.more_versions);

  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::UpdateAvailableDialog dialog(
      QStringLiteral("Patchy %1 is available. You are using version %2.\n\n"
                     "Patchy can download the update, close, install it, and start again. "
                     "You will be asked about unsaved work first.")
          .arg(latest, installed),
      QStringLiteral("Don't ask again about version %1").arg(latest), &window);
  auto* now = dialog.addButton(QStringLiteral("Update Now"), QDialogButtonBox::AcceptRole);
  dialog.addButton(QStringLiteral("Download Installer"), QDialogButtonBox::AcceptRole);
  dialog.addButton(QStringLiteral("Not Now"), QDialogButtonBox::RejectRole);
  dialog.setDefaultButton(now);
  dialog.set_release_notes(result);
  if (update_prompt_capture_hold_ms() == 0) {
    dialog.resize(600, 820);  // tall enough to show more than one version in the capture
  }
  dialog.show();
  process_events_for(100);
  CHECK(dialog.release_notes_browser()->toPlainText().startsWith(QStringLiteral("Version %1").arg(latest)));
  (void)capture_widget_artifact("update_available_release_notes_repository", dialog);
  process_events_for(update_prompt_capture_hold_ms());
  dialog.reject();
}

// "Don't ask again about version X" on the update prompt silences the startup prompt for
// that version only: the start panel still reports it, and a later release asks again.
void ui_update_prompt_skip_version_silences_until_a_newer_one() {
  SettingsValueRestorer restore_update_check(QStringLiteral("updates/checkOnStartup"));
  SettingsValueRestorer restore_interval(QStringLiteral("updates/checkIntervalDays"));
  SettingsValueRestorer restore_last_check(QStringLiteral("updates/lastCheckSecsSinceEpoch"));
  SettingsValueRestorer restore_skipped(QStringLiteral("updates/skippedVersion"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("updates/checkOnStartup"), true);
    settings.setValue(QStringLiteral("updates/checkIntervalDays"), 0);
    settings.remove(QStringLiteral("updates/skippedVersion"));
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);

  // Closes every update prompt that opens, ticking the checkbox when asked to.
  int prompts = 0;
  bool tick_skip = true;
  QTimer closer;
  QObject::connect(&closer, &QTimer::timeout, &closer, [&] {
    auto* dialog = qobject_cast<patchy::ui::UpdateAvailableDialog*>(find_top_level_dialog(QStringLiteral("updateAvailableMessageBox")));
    if (dialog == nullptr) {
      return;
    }
    ++prompts;
    auto* skip = dialog->findChild<QCheckBox*>(QStringLiteral("updateSkipVersionCheck"));
    CHECK(skip != nullptr);
    if (skip != nullptr) {
      CHECK(skip->text() == QStringLiteral("Don't ask again about version %1").arg(prompts == 1 ? QStringLiteral("9.9") : QStringLiteral("9.10")));
      CHECK(!skip->isChecked());
      skip->setChecked(tick_skip);
    }
    dialog->reject();
  });
  closer.start(20);

  window.show_update_available(
      {QStringLiteral("windows"), QStringLiteral("9.9"), QUrl(QStringLiteral("https://rtsoft.com/w.exe"))});
  CHECK(prompts == 1);
  CHECK(patchy::ui::stored_update_skipped_version() == QStringLiteral("9.9"));

  const auto manifest = [](const char* version) {
    return QByteArray(R"({"platforms": {"windows": {"version": "V", "download_url": "https://rtsoft.com/w.exe"},
                                         "windows-arm64": {"version": "V", "download_url": "https://rtsoft.com/wa.exe"},
                                         "macos": {"version": "V", "download_url": "https://rtsoft.com/m.dmg"},
                                         "macos-x64": {"version": "V", "download_url": "https://rtsoft.com/mx.dmg"},
                                         "linux": {"version": "V", "download_url": "https://rtsoft.com/l.flatpak"}}})")
        .replace("V", version);
  };
  {
    ManifestServer server(manifest("9.9"));
    const UpdateManifestUrlOverride override(server.manifest_url());
    window.begin_startup_update_check();
    CHECK(process_events_until([&] { return server.requests() == 1; }, 15000));
    process_events_for(300);
    CHECK(prompts == 1);
    auto* status = window.findChild<QLabel*>(QStringLiteral("startPanelUpdateStatus"));
    CHECK(status != nullptr);
    if (status != nullptr) {
      CHECK(status->text().contains(QStringLiteral("9.9")));
    }
  }
  {
    tick_skip = false;
    ManifestServer server(manifest("9.10"));
    const UpdateManifestUrlOverride override(server.manifest_url());
    window.begin_startup_update_check();
    CHECK(process_events_until([&] { return prompts == 2; }, 15000));
    // Not ticked this time: the stored choice is left alone.
    CHECK(patchy::ui::stored_update_skipped_version() == QStringLiteral("9.9"));
  }
}

void ui_gui_scale_preference_persists_setting() {
  SettingsValueRestorer restore_gui_scale(QStringLiteral("preferences/guiScalePercent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), 100);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  // GitHub issue 333: any whole percent typed in, not only the presets.
  const auto run = drive_preferences_gui_scale(window, 113);
  CHECK(run.saw_dialog);
  CHECK(run.dismissed_message);
  CHECK(run.entry_text == QStringLiteral("100%"));
  CHECK(patchy::ui::stored_gui_scale_percent() == 113);
}

// Preferences > Toolbar icon size (desk card local-005): five named steps on top of the
// interface scale. Each one scales the tool palette's icons, buttons, collapsed column and
// footer from the Normal lengths, the choice is stored as its token, a new window starts at
// the stored size, and OK applies a change live.
void ui_toolbar_icon_size_preference_scales_tool_palette() {
  using patchy::ui::ToolbarIconSize;
  SettingsValueRestorer restore_size(QStringLiteral("preferences/toolbarIconSize"));
  ensure_artifact_dir();

  // The tokens are the stored contract; anything else reads as Normal.
  CHECK(patchy::ui::toolbar_icon_size_token(ToolbarIconSize::Smallest) == QStringLiteral("smallest"));
  CHECK(patchy::ui::toolbar_icon_size_token(ToolbarIconSize::Small) == QStringLiteral("small"));
  CHECK(patchy::ui::toolbar_icon_size_token(ToolbarIconSize::Normal) == QStringLiteral("normal"));
  CHECK(patchy::ui::toolbar_icon_size_token(ToolbarIconSize::Bigger) == QStringLiteral("bigger"));
  CHECK(patchy::ui::toolbar_icon_size_token(ToolbarIconSize::Biggest) == QStringLiteral("biggest"));
  CHECK(patchy::ui::toolbar_icon_size_from_token(QStringLiteral("huge")) == ToolbarIconSize::Normal);
  {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("preferences/toolbarIconSize"));
    settings.sync();
  }
  CHECK(patchy::ui::stored_toolbar_icon_size() == ToolbarIconSize::Normal);

  // Measures one window's palette against the Normal lengths times the size's factor.
  const auto check_palette = [](patchy::ui::MainWindow& window, ToolbarIconSize size) {
    const double factor = patchy::ui::toolbar_icon_size_factor(size);
    auto* palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
    auto* footer = window.findChild<patchy::ui::ToolPaletteFooter*>(QStringLiteral("toolPaletteFooter"));
    auto* brush = window.findChild<QToolButton*>(QStringLiteral("brushToolButton"));
    if (brush == nullptr && palette != nullptr) {
      // Any plain tool button of the palette (not a flyout, footer or extension button).
      for (auto* button : palette->findChildren<QToolButton*>()) {
        if (button->defaultAction() != nullptr && button->defaultAction()->objectName() == QStringLiteral("toolBrushAction")) {
          brush = button;
        }
      }
    }
    auto* marquee = window.findChild<QToolButton*>(QStringLiteral("marqueeToolButton"));
    CHECK(palette != nullptr && footer != nullptr && brush != nullptr && marquee != nullptr);
    if (palette == nullptr || footer == nullptr || brush == nullptr || marquee == nullptr) {
      return;
    }
    const int icon = qRound(20 * factor);
    const int column = qRound(31 * factor) + 12;
    std::printf("  %s: icon %d (want %d), brush %dx%d, palette %d (want %d), footer %dx%d\n",
                qPrintable(patchy::ui::toolbar_icon_size_token(size)), palette->iconSize().width(), icon,
                brush->width(), brush->height(), palette->width(), column, footer->width(), footer->height());
    CHECK(palette->iconSize() == QSize(icon, icon));
    // 31 x 24 content plus 1 px padding and 1 px border on each side at Normal.
    CHECK(brush->width() == qRound(31 * factor) + 4);
    CHECK(brush->height() == qRound(24 * factor) + 4);
    CHECK(marquee->width() == brush->width());
    CHECK(palette->width() == column);
    CHECK(footer->cell_width() == column);
    CHECK(footer->width() == column);
    CHECK(footer->height() == qRound(patchy::ui::ToolPaletteFooter::kHeight * column / 43.0));
    // The well, Quick Mask and the screen mode button stay inside the footer, clear of the
    // palette's right border.
    for (const char* name : {"foregroundColorButton", "backgroundColorButton", "colorSwapButton", "quickMaskButton",
                             "screenModeButton"}) {
      auto* control = footer->findChild<QWidget*>(QString::fromLatin1(name));
      CHECK(control != nullptr);
      if (control != nullptr) {
        const bool inside = footer->rect().adjusted(0, 0, -1, 0).contains(control->geometry());
        if (!inside) {
          std::printf("  %s runs outside the footer\n", name);
        }
        CHECK(inside);
      }
    }
    auto* swatch = footer->findChild<QWidget*>(QStringLiteral("foregroundColorButton"));
    CHECK(swatch != nullptr && swatch->width() == qRound(22 * column / 43.0));
    CHECK(marquee->menu() != nullptr &&
          marquee->menu()->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, marquee->menu()) == icon);
  };
  const auto palette_shot = [](patchy::ui::MainWindow& window) {
    auto* palette = window.findChild<QToolBar*>(QStringLiteral("toolPalette"));
    return palette != nullptr ? palette->grab().toImage() : QImage();
  };

  // A window started at each stored size.
  QList<QImage> shots;
  for (const auto size : patchy::ui::kToolbarIconSizes) {
    patchy::ui::set_stored_toolbar_icon_size(size);
    CHECK(patchy::ui::stored_toolbar_icon_size() == size);
    CHECK(patchy::ui::app_settings().value(QStringLiteral("preferences/toolbarIconSize")).toString() ==
          patchy::ui::toolbar_icon_size_token(size));
    patchy::ui::MainWindow window;
    window.resize(1100, 900);
    show_window(window);
    QApplication::processEvents();
    check_palette(window, size);
    shots << palette_shot(window);
    if (size == ToolbarIconSize::Smallest || size == ToolbarIconSize::Biggest) {
      save_image_artifact("local_005_tool_palette_" + patchy::ui::toolbar_icon_size_token(size).toStdString(),
                          shots.back());
    }
  }
  // Side by side, top-aligned, Smallest to Biggest.
  {
    int width = 0;
    int height = 0;
    for (const auto& shot : shots) {
      width += shot.width() + 12;
      height = std::max(height, shot.height());
    }
    QImage row(width, height, QImage::Format_ARGB32_Premultiplied);
    row.fill(patchy::ui::theme().window_bg);
    QPainter painter(&row);
    int x = 0;
    for (const auto& shot : shots) {
      painter.drawImage(x, 0, shot);
      x += shot.width() + 12;
    }
    painter.end();
    save_image_artifact("local_005_tool_palette_all_sizes", row);
  }

  // Preferences lists the five steps in order with Normal current, and OK applies a pick live.
  patchy::ui::set_stored_toolbar_icon_size(ToolbarIconSize::Normal);
  patchy::ui::MainWindow window;
  window.resize(1100, 900);
  show_window(window);
  check_palette(window, ToolbarIconSize::Normal);
  for (const auto size : {ToolbarIconSize::Biggest, ToolbarIconSize::Smallest, ToolbarIconSize::Normal}) {
    run_preferences_dialog(window, /*accept=*/true, [&](QDialog& dialog) {
      auto* combo = dialog.findChild<QComboBox*>(QStringLiteral("preferencesToolbarIconSizeCombo"));
      CHECK(combo != nullptr);
      if (combo == nullptr) {
        return;
      }
      CHECK(combo->count() == 5);
      QStringList tokens;
      for (int i = 0; i < combo->count(); ++i) {
        tokens << combo->itemData(i).toString();
      }
      CHECK(tokens == QStringList({QStringLiteral("smallest"), QStringLiteral("small"), QStringLiteral("normal"),
                                   QStringLiteral("bigger"), QStringLiteral("biggest")}));
      if (size == ToolbarIconSize::Biggest) {
        CHECK(combo->currentData().toString() == QStringLiteral("normal"));
        CHECK(combo->currentText() == QStringLiteral("Normal"));
        save_widget_artifact("local_005_preferences_toolbar_icon_size", dialog);
      }
      combo->setCurrentIndex(combo->findData(patchy::ui::toolbar_icon_size_token(size)));
    });
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(patchy::ui::stored_toolbar_icon_size() == size);
    check_palette(window, size);
  }
}

// The values below 100% are what let a browser tab match the desktop build's apparent
// size, so keep one of them exercised end to end, picked from the preset list.
void ui_gui_scale_preference_persists_step_below_full_size() {
  SettingsValueRestorer restore_gui_scale(QStringLiteral("preferences/guiScalePercent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), 100);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  const auto run = drive_preferences_gui_scale(window, 75, GuiScaleInput::pick);
  CHECK(run.saw_dialog);
  CHECK(run.dismissed_message);
  CHECK(patchy::ui::stored_gui_scale_percent() == 75);
}

// GitHub issue 333: a stored value that is not a preset shows as typed text, and accepting
// without touching it writes nothing and raises no notice.
void ui_gui_scale_preference_shows_stored_value_off_the_list() {
  SettingsValueRestorer restore_gui_scale(QStringLiteral("preferences/guiScalePercent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), 113);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  const auto run = drive_preferences_gui_scale(window, std::nullopt);
  CHECK(run.saw_dialog);
  CHECK(!run.dismissed_message);
  CHECK(run.entry_text == QStringLiteral("113%"));
  CHECK(patchy::ui::stored_gui_scale_percent() == 113);
}

// A value typed below the range is held short of acceptable and clamps up to the minimum
// when the dialog is accepted, as a stored one would.
void ui_gui_scale_preference_clamps_typed_value_below_range() {
  SettingsValueRestorer restore_gui_scale(QStringLiteral("preferences/guiScalePercent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), 100);
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  const auto run = drive_preferences_gui_scale(window, 49);
  CHECK(run.saw_dialog);
  CHECK(run.dismissed_message);
  CHECK(patchy::ui::stored_gui_scale_percent() == patchy::ui::kMinGuiScalePercent);
}

// GitHub issue 333: the control is a number field (- and + buttons in 5% steps, a percent
// suffix) that takes any whole percent in the range, with or without the percent sign, and
// a drop-down of presets beside it, 80 to 120% in 5% steps among them. Also records the
// dialog (test-artifacts/preferences-gui-scale-field.png) and the open preset list
// (test-artifacts/preferences-gui-scale-list.png) for review.
void ui_gui_scale_preference_lists_presets_and_takes_typed_values() {
  SettingsValueRestorer restore_gui_scale(QStringLiteral("preferences/guiScalePercent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), 100);
    settings.sync();
  }
  patchy::ui::MainWindow window;
  show_window(window);
  run_preferences_dialog(window, /*accept=*/false, [](QDialog& dialog) {
    auto* spin = dialog.findChild<QSpinBox*>(QStringLiteral("preferencesGuiScaleSpin"));
    auto* presets = dialog.findChild<QToolButton*>(QStringLiteral("preferencesGuiScalePresetsButton"));
    CHECK(spin != nullptr);
    CHECK(presets != nullptr);
    if (spin == nullptr || presets == nullptr) {
      return;
    }
    CHECK(spin->minimum() == patchy::ui::kMinGuiScalePercent);
    CHECK(spin->maximum() == patchy::ui::kMaxGuiScalePercent);
    CHECK(spin->singleStep() == 5);
    CHECK(spin->suffix() == QStringLiteral("%"));
    CHECK(spin->buttonSymbols() != QAbstractSpinBox::NoButtons);
    CHECK(spin->sizePolicy().horizontalPolicy() == QSizePolicy::Fixed);
    CHECK(spin->toolTip().contains(QStringLiteral("Type any whole percent")));
    CHECK(spin->text() == QStringLiteral("100%"));

    // The presets, in order, as "N%" entries carrying their percent.
    auto* menu = presets->menu();
    CHECK(menu != nullptr);
    CHECK(presets->popupMode() == QToolButton::InstantPopup);
    CHECK(!presets->toolTip().isEmpty());
    if (menu == nullptr) {
      return;
    }
    const auto actions = menu->actions();
    CHECK(actions.size() == static_cast<qsizetype>(patchy::ui::kGuiScalePresetPercents.size()));
    QList<int> listed;
    for (qsizetype i = 0; i < actions.size(); ++i) {
      const int preset = actions[i]->data().toInt();
      listed << preset;
      CHECK(actions[i]->text() == QString::number(preset) + QStringLiteral("%"));
      if (i > 0) {
        CHECK(preset > listed[i - 1]);
      }
    }
    for (const int preset : {67, 75, 80, 85, 90, 95, 100, 105, 110, 115, 120, 125, 150, 175, 200, 250, 300}) {
      CHECK(listed.contains(preset));
    }
    // Picking one sets the field; opening the list ticks the value the field holds.
    for (auto* action : actions) {
      if (action->data().toInt() == 85) {
        action->trigger();
      }
    }
    CHECK(spin->value() == 85);
    CHECK(spin->text() == QStringLiteral("85%"));
    spin->stepBy(1);
    CHECK(spin->value() == 90);
    spin->stepBy(-2);
    CHECK(spin->value() == 80);

    auto* abstract_spin = static_cast<QAbstractSpinBox*>(spin);
    const auto state_of = [abstract_spin](QString text) {
      int pos = 0;
      return abstract_spin->validate(text, pos);
    };
    CHECK(state_of(QStringLiteral("113")) == QValidator::Acceptable);
    CHECK(state_of(QStringLiteral("113%")) == QValidator::Acceptable);
    CHECK(state_of(QStringLiteral("50")) == QValidator::Acceptable);
    CHECK(state_of(QStringLiteral("300%")) == QValidator::Acceptable);
    CHECK(state_of(QStringLiteral("49")) == QValidator::Intermediate);
    CHECK(state_of(QStringLiteral("301")) == QValidator::Invalid);
    CHECK(state_of(QStringLiteral("abc")) == QValidator::Invalid);
    CHECK(state_of(QStringLiteral("11.5")) == QValidator::Invalid);
    QString short_value = QStringLiteral("49");
    abstract_spin->fixup(short_value);
    CHECK(short_value == QStringLiteral("50%"));

    auto* edit = spin->findChild<QLineEdit*>();
    CHECK(edit != nullptr);
    if (edit == nullptr) {
      return;
    }
    // A typed odd value round trips into the field's value.
    edit->selectAll();
    QTest::keyClicks(edit, QStringLiteral("113"));
    spin->interpretText();
    CHECK(spin->value() == 113);
    CHECK(spin->text() == QStringLiteral("113%"));
    // 301 cannot be typed: the last digit is refused.
    edit->selectAll();
    QTest::keyClicks(edit, QStringLiteral("301"));
    CHECK(QString(edit->text()).remove(QLatin1Char('%')).trimmed() == QStringLiteral("30"));
    // Under the range clamps up when committed.
    spin->interpretText();
    CHECK(spin->value() == patchy::ui::kMinGuiScalePercent);

    // Visual record: the field, then the dialog with the preset list open over it, wide
    // enough that the row sits beside its label.
    spin->setValue(110);
    dialog.resize(std::max(dialog.width(), 900), dialog.height());
    for (auto* parent = spin->parentWidget(); parent != nullptr; parent = parent->parentWidget()) {
      if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
        scroll->ensureWidgetVisible(spin);
        break;
      }
    }
    QApplication::processEvents();
    ensure_artifact_dir();
    dialog.grab().save(QStringLiteral("test-artifacts/preferences-gui-scale-field.png"));
    menu->popup(presets->mapToGlobal(QPoint(0, presets->height())));
    QApplication::processEvents();
    CHECK(menu->isVisible());
    QAction* ticked = nullptr;
    for (auto* action : actions) {
      if (action->isChecked()) {
        CHECK(ticked == nullptr);
        ticked = action;
      }
    }
    CHECK(ticked != nullptr && ticked->data().toInt() == 110);
    if (menu->isVisible()) {
      QPixmap shot = dialog.grab();
      {
        QPainter painter(&shot);
        painter.drawPixmap(dialog.mapFromGlobal(menu->mapToGlobal(QPoint(0, 0))), menu->grab());
      }
      shot.save(QStringLiteral("test-artifacts/preferences-gui-scale-list.png"));
    }
    menu->hide();
    QApplication::processEvents();
  });
}

// A stored value outside the range (a hand-edited ini) must never reach QT_SCALE_FACTOR
// as is: it is clamped to the range, and a non-numeric one falls back to the platform
// default. The combo shows the value startup applies, and accepting without touching
// it writes nothing and raises no notice.
void ui_gui_scale_preference_falls_back_for_unknown_step() {
  SettingsValueRestorer restore_gui_scale(QStringLiteral("preferences/guiScalePercent"));
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), QStringLiteral("large"));
    settings.sync();
  }
  CHECK(patchy::ui::stored_gui_scale_percent() == patchy::ui::kDefaultGuiScalePercent);
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/guiScalePercent"), 30);
    settings.sync();
  }
  CHECK(patchy::ui::stored_gui_scale_percent() == patchy::ui::kMinGuiScalePercent);

  patchy::ui::MainWindow window;
  show_window(window);

  const auto run = drive_preferences_gui_scale(window, std::nullopt);
  CHECK(run.saw_dialog);
  CHECK(!run.dismissed_message);
  CHECK(run.entry_percent == patchy::ui::kMinGuiScalePercent);
  CHECK(run.entry_text == QStringLiteral("50%"));
}

void gui_scale_percent_normalizes_to_offered_steps() {
  // GitHub issue 333: every whole percent in the range is kept, including the old preset
  // steps that existing settings files hold.
  for (const int percent : {50, 67, 75, 90, 100, 113, 125, 150, 175, 199, 200, 257, 300}) {
    CHECK(patchy::ui::normalize_gui_scale_percent(percent) == percent);
  }
  // Out of range clamps to the nearest end; zero or below (a missing or non-numeric
  // value) lands on the platform default.
  CHECK(patchy::ui::normalize_gui_scale_percent(1) == patchy::ui::kMinGuiScalePercent);
  CHECK(patchy::ui::normalize_gui_scale_percent(49) == patchy::ui::kMinGuiScalePercent);
  CHECK(patchy::ui::normalize_gui_scale_percent(301) == patchy::ui::kMaxGuiScalePercent);
  CHECK(patchy::ui::normalize_gui_scale_percent(1000) == patchy::ui::kMaxGuiScalePercent);
  for (const int percent : {-50, 0}) {
    CHECK(patchy::ui::normalize_gui_scale_percent(percent) ==
          patchy::ui::kDefaultGuiScalePercent);
  }
  // The desktop build must start at full size; only the web build shrinks by default.
  CHECK(patchy::ui::kDefaultGuiScalePercent == 100);
}

void ui_color_scheme_preference_persists_setting() {
  SettingsValueRestorer restore_scheme(QStringLiteral("preferences/colorScheme"));
  ColorSchemeRestorer restore_active;

  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Dark);

  choose_preferences_color_scheme(window, QStringLiteral("light"), /*accept=*/true);

  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("preferences/colorScheme")).toString() ==
        QStringLiteral("light"));
  CHECK(patchy::ui::ThemeManager::instance().preference() == patchy::ui::ColorSchemePreference::Light);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light);

  // Unlike interface scale, the scheme applies immediately, so no restart notice
  // may appear. A stray modal here would also hang the rest of the suite.
  CHECK(find_top_level_dialog(QStringLiteral("preferencesInterfaceScaleMessageBox")) == nullptr);
}

void ui_color_scheme_cancel_restores_entry_scheme() {
  SettingsValueRestorer restore_scheme(QStringLiteral("preferences/colorScheme"));
  ColorSchemeRestorer restore_active;
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
  // Seeded rather than asserted absent: accepting Preferences persists the scheme
  // like every other setting on that page, so any earlier test that accepted the
  // dialog has already written this key.
  {
    auto settings = patchy::ui::app_settings();
    settings.setValue(QStringLiteral("preferences/colorScheme"), QStringLiteral("dark"));
    settings.sync();
  }

  patchy::ui::MainWindow window;
  show_window(window);

  // The combo previews live; closing without accepting has to undo the preview.
  choose_preferences_color_scheme(window, QStringLiteral("light"), /*accept=*/false);
  QApplication::processEvents();

  CHECK(patchy::ui::ThemeManager::instance().preference() == patchy::ui::ColorSchemePreference::Dark);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Dark);
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("preferences/colorScheme")).toString() == QStringLiteral("dark"));
}

// GitHub issue 510: how a Preferences run ends, by the dialog's own buttons or a key.
enum class PreferencesExit { cancel_button, escape_key, ok_button };

struct PreferencesEntryState {
  bool wheel_zooms = false;
  int grid_subdivisions = 0;
  QString language;
  bool saw_dialog = false;
  bool previewed_light = false;
};

// Opens Preferences, changes a checkbox (mouse wheel zoom), a number (grid subdivisions),
// the theme (previewed live) and, unless it ends with OK, the language, then ends the run
// the way `exit` says. Returns what the controls showed on entry.
PreferencesEntryState change_preferences_and_exit(patchy::ui::MainWindow& window, PreferencesExit exit) {
  PreferencesEntryState entry;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* wheel = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesWheelZoomCheck"));
    auto* subdivisions = dialog->findChild<QSpinBox*>(QStringLiteral("preferencesGridSubdivisionsSpin"));
    auto* language = dialog->findChild<QComboBox*>(QStringLiteral("preferencesLanguageCombo"));
    auto* buttons = dialog->findChild<QDialogButtonBox*>(QStringLiteral("preferencesButtonBox"));
    CHECK(wheel != nullptr && subdivisions != nullptr && language != nullptr && buttons != nullptr);
    if (wheel == nullptr || subdivisions == nullptr || language == nullptr || buttons == nullptr) {
      dialog->reject();
      return;
    }
    CHECK(buttons->button(QDialogButtonBox::Ok) != nullptr);
    CHECK(buttons->button(QDialogButtonBox::Cancel) != nullptr);
    entry.saw_dialog = true;
    entry.wheel_zooms = wheel->isChecked();
    entry.grid_subdivisions = subdivisions->value();
    entry.language = language->currentData().toString();
    wheel->setChecked(!entry.wheel_zooms);
    subdivisions->setValue(entry.grid_subdivisions == 7 ? 9 : 7);
    if (exit != PreferencesExit::ok_button && language->count() > 1) {
      language->setCurrentIndex(language->currentIndex() == 0 ? 1 : 0);
    }
    CHECK(select_preferences_theme(*dialog, QStringLiteral("light")));
    entry.previewed_light = patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light;
    if (exit == PreferencesExit::ok_button || exit == PreferencesExit::cancel_button) {
      auto* button =
          buttons->button(exit == PreferencesExit::ok_button ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel);
      if (button != nullptr) {
        if (exit == PreferencesExit::cancel_button) {
          save_widget_artifact("preferences_ok_and_cancel", *dialog);
        }
        button->click();
      } else {
        dialog->reject();
      }
    } else {
      auto* target = dialog->focusWidget() != nullptr ? dialog->focusWidget() : dialog;
      QTest::keyClick(target, Qt::Key_Escape);
    }
    // A key or button that failed to end the run must not hang the suite.
    if (dialog->isVisible()) {
      CHECK(false);
      dialog->reject();
    }
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  CHECK(entry.saw_dialog);
  CHECK(entry.previewed_light);
  return entry;
}

// What a fresh Preferences shows: the settings in effect in the running window.
std::pair<bool, int> preferences_wheel_and_subdivisions(patchy::ui::MainWindow& window) {
  std::pair<bool, int> shown{false, -1};
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("patchyPreferencesDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    if (auto* wheel = dialog->findChild<QCheckBox*>(QStringLiteral("preferencesWheelZoomCheck")); wheel != nullptr) {
      shown.first = wheel->isChecked();
    }
    if (auto* spin = dialog->findChild<QSpinBox*>(QStringLiteral("preferencesGridSubdivisionsSpin")); spin != nullptr) {
      shown.second = spin->value();
    }
    dialog->reject();
  }));
  require_action(window, "filePreferencesAction")->trigger();
  QApplication::processEvents();
  return shown;
}

void seed_preferences_cancel_settings() {
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
  auto settings = patchy::ui::app_settings();
  settings.setValue(QStringLiteral("preferences/colorScheme"), QStringLiteral("dark"));
  settings.setValue(QStringLiteral("input/wheelZooms"), true);
  settings.setValue(QStringLiteral("view/gridSubdivisions"), 4);
  settings.sync();
}

void check_preferences_left_unchanged(PreferencesExit exit) {
  SettingsValueRestorer restore_scheme(QStringLiteral("preferences/colorScheme"));
  SettingsValueRestorer restore_custom(QStringLiteral("preferences/customThemeId"));
  SettingsValueRestorer restore_wheel(QStringLiteral("input/wheelZooms"));
  SettingsValueRestorer restore_subdivisions(QStringLiteral("view/gridSubdivisions"));
  ColorSchemeRestorer restore_active;
  seed_preferences_cancel_settings();
  const auto entry_language = patchy::ui::LocalizationManager::instance().current_language();

  patchy::ui::MainWindow window;
  show_window(window);
  const auto entry = change_preferences_and_exit(window, exit);
  QApplication::processEvents();
  CHECK(entry.wheel_zooms);
  CHECK(entry.grid_subdivisions == 4);
  CHECK(entry.language == entry_language);

  CHECK(patchy::ui::ThemeManager::instance().preference() == patchy::ui::ColorSchemePreference::Dark);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Dark);
  CHECK(patchy::ui::LocalizationManager::instance().current_language() == entry_language);
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("preferences/colorScheme")).toString() == QStringLiteral("dark"));
  CHECK(settings.value(QStringLiteral("input/wheelZooms")).toBool());
  CHECK(settings.value(QStringLiteral("view/gridSubdivisions")).toInt() == 4);
  // The window's own state is untouched too: a new Preferences shows the entry values.
  const auto shown = preferences_wheel_and_subdivisions(window);
  CHECK(shown.first);
  CHECK(shown.second == 4);
}

// GitHub issue 510: Cancel discards every change made in the dialog, the live theme
// preview and a language pick included.
void ui_preferences_cancel_button_discards_changes() {
  check_preferences_left_unchanged(PreferencesExit::cancel_button);
}

void ui_preferences_escape_discards_changes() {
  check_preferences_left_unchanged(PreferencesExit::escape_key);
}

void ui_preferences_ok_button_keeps_changes() {
  SettingsValueRestorer restore_scheme(QStringLiteral("preferences/colorScheme"));
  SettingsValueRestorer restore_custom(QStringLiteral("preferences/customThemeId"));
  SettingsValueRestorer restore_wheel(QStringLiteral("input/wheelZooms"));
  SettingsValueRestorer restore_subdivisions(QStringLiteral("view/gridSubdivisions"));
  ColorSchemeRestorer restore_active;
  seed_preferences_cancel_settings();

  patchy::ui::MainWindow window;
  show_window(window);
  change_preferences_and_exit(window, PreferencesExit::ok_button);
  QApplication::processEvents();

  CHECK(patchy::ui::ThemeManager::instance().preference() == patchy::ui::ColorSchemePreference::Light);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light);
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("preferences/colorScheme")).toString() == QStringLiteral("light"));
  CHECK(!settings.value(QStringLiteral("input/wheelZooms")).toBool());
  CHECK(settings.value(QStringLiteral("view/gridSubdivisions")).toInt() == 7);
  const auto shown = preferences_wheel_and_subdivisions(window);
  CHECK(!shown.first);
  CHECK(shown.second == 7);
}

// GitHub issue 133: the Preferences combo previews a built-in scheme without persisting,
// which already clears the active custom theme; the OK that follows must still clear the
// STORED custom theme id, or the next launch re-applies the old theme over the new scheme.
void ui_color_scheme_commit_after_preview_clears_stored_custom_theme() {
  SettingsValueRestorer restore_scheme(QStringLiteral("preferences/colorScheme"));
  SettingsValueRestorer restore_custom(QStringLiteral("preferences/customThemeId"));
  ColorSchemeRestorer restore_active;
  patchy::ui::CustomTheme custom;
  custom.name = QStringLiteral("Darkest-like");
  custom.base = patchy::ui::ColorScheme::Dark;
  custom.palette = patchy::ui::dark_palette();
  auto& manager = patchy::ui::ThemeManager::instance();
  manager.set_custom_theme(QStringLiteral("bundled:darkest.patchytheme"), custom, /*persist=*/true);
  CHECK(patchy::ui::app_settings().value(QStringLiteral("preferences/customThemeId")).toString() ==
        QStringLiteral("bundled:darkest.patchytheme"));
  // The live preview of a built-in scheme (persist off) clears the active custom theme...
  manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/false);
  CHECK(!manager.active_custom_theme_id().has_value());
  // ...and the commit (persist on) must clear the stored id although none is active now.
  manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/true);
  auto settings = patchy::ui::app_settings();
  CHECK(settings.value(QStringLiteral("preferences/customThemeId")).toString().isEmpty());
  CHECK(settings.value(QStringLiteral("preferences/colorScheme")).toString() == QStringLiteral("light"));
}

void ui_color_scheme_follow_system_tracks_style_hints() {
  SettingsValueRestorer restore_scheme(QStringLiteral("preferences/colorScheme"));
  ColorSchemeRestorer restore_active;

  auto& manager = patchy::ui::ThemeManager::instance();
  manager.set_preference(patchy::ui::ColorSchemePreference::FollowSystem, /*persist=*/false);

  // The offscreen platform reports Qt::ColorScheme::Unknown and never emits
  // colorSchemeChanged, so the system side is driven through the test seam.
  manager.set_system_color_scheme_for_testing(Qt::ColorScheme::Light);
  CHECK(manager.resolved_scheme() == patchy::ui::ColorScheme::Light);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light);

  manager.set_system_color_scheme_for_testing(Qt::ColorScheme::Dark);
  CHECK(manager.resolved_scheme() == patchy::ui::ColorScheme::Dark);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Dark);

  // Unknown under offscreen lands on Patchy's historical Dark on every platform,
  // Linux included, so the Linux suite never starts in Light by accident.
  manager.set_system_color_scheme_for_testing(Qt::ColorScheme::Unknown);
  CHECK(manager.resolved_scheme() == patchy::ui::ColorScheme::Dark);

  // An explicit choice ignores the system entirely.
  manager.set_preference(patchy::ui::ColorSchemePreference::Light, /*persist=*/false);
  manager.set_system_color_scheme_for_testing(Qt::ColorScheme::Dark);
  CHECK(manager.resolved_scheme() == patchy::ui::ColorScheme::Light);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light);
}

// #334: with no desktop color scheme, a desktop Linux session (xcb, wayland)
// follows the system to Light; offscreen and every other platform stay Dark,
// and an explicit report always wins.
void ui_color_scheme_unknown_resolves_light_on_desktop_linux() {
  using patchy::ui::ColorScheme;
  using patchy::ui::resolve_reported_color_scheme;
  const auto unknown = Qt::ColorScheme::Unknown;
  CHECK(resolve_reported_color_scheme(unknown, true, QStringLiteral("xcb")) == ColorScheme::Light);
  CHECK(resolve_reported_color_scheme(unknown, true, QStringLiteral("wayland")) == ColorScheme::Light);
  CHECK(resolve_reported_color_scheme(unknown, true, QStringLiteral("wayland-egl")) == ColorScheme::Light);
  CHECK(resolve_reported_color_scheme(unknown, true, QStringLiteral("offscreen")) == ColorScheme::Dark);
  CHECK(resolve_reported_color_scheme(unknown, true, QStringLiteral("minimal")) == ColorScheme::Dark);
  CHECK(resolve_reported_color_scheme(unknown, false, QStringLiteral("xcb")) == ColorScheme::Dark);
  CHECK(resolve_reported_color_scheme(unknown, false, QStringLiteral("windows")) == ColorScheme::Dark);
  CHECK(resolve_reported_color_scheme(unknown, false, QStringLiteral("cocoa")) == ColorScheme::Dark);
  CHECK(resolve_reported_color_scheme(Qt::ColorScheme::Dark, true, QStringLiteral("xcb")) ==
        ColorScheme::Dark);
  CHECK(resolve_reported_color_scheme(Qt::ColorScheme::Light, false, QStringLiteral("windows")) ==
        ColorScheme::Light);
}

// Exports the full palette, tweaks are not needed to prove fidelity: two
// deliberately-changed roles (one carrying alpha, to prove #RRGGBBAA
// round-trips) are enough, but every role is compared so a role the writer or
// the reader table silently skipped would still show up here.
void ui_theme_file_round_trips_full_palette() {
  auto palette = patchy::ui::dark_palette();
  palette.accent = QColor(0x12, 0x34, 0x56);
  palette.window_bg = QColor(0xAA, 0xBB, 0xCC, 0x80);

  const auto json =
      patchy::ui::serialize_theme_to_json(palette, patchy::ui::ColorScheme::Dark, QStringLiteral("Round Trip"));
  const auto result = patchy::ui::load_theme_from_json(json);

  CHECK(result.error.isEmpty());
  CHECK(result.warnings.isEmpty());
  CHECK(result.theme.has_value());
  CHECK(result.theme->name == QStringLiteral("Round Trip"));
  CHECK(result.theme->base == patchy::ui::ColorScheme::Dark);

  for (const auto& [name, member] : patchy::ui::theme_palette_roles()) {
    const auto original = palette.*member;
    const auto loaded = result.theme->palette.*member;
    if (original.rgba() != loaded.rgba()) {
      fprintf(stderr, "  role \"%s\" did not round-trip\n", QString(name).toUtf8().constData());
    }
    CHECK(original.rgba() == loaded.rgba());
  }
}

// A role the file never mentions keeps the declared base scheme's built-in
// value; only roles actually present in "roles" are overridden.
void ui_theme_file_missing_role_falls_back_to_base() {
  QJsonObject roles;
  roles.insert(QStringLiteral("accent"), QStringLiteral("#123456"));
  QJsonObject object;
  object.insert(QStringLiteral("base"), QStringLiteral("dark"));
  object.insert(QStringLiteral("roles"), roles);
  const auto json = QJsonDocument(object).toJson();

  const auto result = patchy::ui::load_theme_from_json(json);
  CHECK(result.error.isEmpty());
  CHECK(result.theme.has_value());
  CHECK(result.theme->palette.accent == QColor(0x12, 0x34, 0x56));
  CHECK(result.theme->palette.window_bg == patchy::ui::dark_palette().window_bg);
}

// A malformed color is a hard load error naming the offending role, not a
// warning: nothing downstream should ever see a half-loaded custom theme.
void ui_theme_file_invalid_hex_is_a_hard_error() {
  QJsonObject roles;
  roles.insert(QStringLiteral("accent"), QStringLiteral("not-a-color"));
  QJsonObject object;
  object.insert(QStringLiteral("base"), QStringLiteral("dark"));
  object.insert(QStringLiteral("roles"), roles);
  const auto json = QJsonDocument(object).toJson();

  const auto result = patchy::ui::load_theme_from_json(json);
  CHECK(!result.theme.has_value());
  CHECK(!result.error.isEmpty());
  CHECK(result.error.contains(QStringLiteral("accent")));
  CHECK(result.warnings.isEmpty());
}

// An unknown role name is forward-compatibility tolerance, not a failure: a
// theme authored against a newer build (with roles this build never heard of)
// still has to load on this one.
void ui_theme_file_unknown_role_is_a_warning_not_an_error() {
  QJsonObject roles;
  roles.insert(QStringLiteral("accent"), QStringLiteral("#123456"));
  roles.insert(QStringLiteral("totally_not_a_role"), QStringLiteral("#ffffff"));
  QJsonObject object;
  object.insert(QStringLiteral("base"), QStringLiteral("dark"));
  object.insert(QStringLiteral("roles"), roles);
  const auto json = QJsonDocument(object).toJson();

  const auto result = patchy::ui::load_theme_from_json(json);
  CHECK(result.error.isEmpty());
  CHECK(result.theme.has_value());
  CHECK(result.theme->palette.accent == QColor(0x12, 0x34, 0x56));
  CHECK(!result.warnings.isEmpty());
  CHECK(result.warnings.join(QLatin1Char('\n')).contains(QStringLiteral("totally_not_a_role")));
}

// "base" is the one field with no fallback: anything other than the two
// tokens ThemeManager already persists is a hard error, never a guess.
void ui_theme_file_invalid_base_is_a_hard_error() {
  QJsonObject object;
  object.insert(QStringLiteral("base"), QStringLiteral("purple"));
  const auto json = QJsonDocument(object).toJson();

  const auto result = patchy::ui::load_theme_from_json(json);
  CHECK(!result.theme.has_value());
  CHECK(!result.error.isEmpty());
}

// set_custom_theme never routes through apply_resolved_scheme(), whose
// equal-scheme guard would otherwise swallow a custom theme that declares the
// same base as the scheme already active. Assert the generation still bumps,
// theme() reflects the new colors, and the photoshop_style() cache (keyed on
// theme_generation(), not on light/dark) picks the change up.
void ui_custom_theme_applies_over_matching_base_and_bumps_generation() {
  ColorSchemeRestorer restore_active;
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);

  const auto generation_before = patchy::ui::theme_generation();
  const auto style_before = patchy::ui::photoshop_style();

  patchy::ui::CustomTheme custom;
  custom.name = QStringLiteral("Distinctive");
  custom.base = patchy::ui::ColorScheme::Dark;
  custom.palette = patchy::ui::dark_palette();
  custom.palette.window_bg = QColor(1, 2, 3);

  patchy::ui::ThemeManager::instance().set_custom_theme(QStringLiteral("distinctive.patchytheme"), custom,
                                                         /*persist=*/false);

  CHECK(patchy::ui::theme_generation() > generation_before);
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Dark);
  CHECK(patchy::ui::theme().window_bg == QColor(1, 2, 3));
  CHECK(patchy::ui::has_active_custom_palette());

  const auto style_after = patchy::ui::photoshop_style();
  CHECK(!style_after.isEmpty());
  CHECK(!style_after.contains(QLatin1Char('@')));
  CHECK(style_after != style_before);
}

// A built-in and a custom theme are mutually exclusive: choosing a built-in
// scheme always wins, even while a custom theme is active.
void ui_custom_theme_cleared_by_switching_to_a_builtin_scheme() {
  ColorSchemeRestorer restore_active;
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);

  patchy::ui::CustomTheme custom;
  custom.base = patchy::ui::ColorScheme::Dark;
  custom.palette = patchy::ui::dark_palette();
  patchy::ui::ThemeManager::instance().set_custom_theme(QStringLiteral("temp.patchytheme"), custom,
                                                         /*persist=*/false);
  CHECK(patchy::ui::ThemeManager::instance().active_custom_theme_id().has_value());

  patchy::ui::ThemeManager::instance().set_preference(patchy::ui::ColorSchemePreference::Light,
                                                       /*persist=*/false);

  CHECK(!patchy::ui::ThemeManager::instance().active_custom_theme_id().has_value());
  CHECK(!patchy::ui::has_active_custom_palette());
  CHECK(patchy::ui::active_color_scheme() == patchy::ui::ColorScheme::Light);
}

// Qt 6.11.3 (the Flatpak's KDE runtime) gave a style sheet spin box without buttons a 1 px
// text field at x = 0, so every Patchy field showed nothing on Linux. The suite installs the
// application's fix (tests/ui/main.cpp), so these boxes lay out as Qt 6.8 lays them out: inside
// their margins, borders and padding.
void ui_spin_box_edit_field_fix_keeps_styled_fields_readable() {
  QWidget window;
  struct Case {
    const char* sheet;
    int left;
    int right;
  };
  const Case cases[] = {
      {"QSpinBox { border: 1px solid gray; }", 1, 1},
      {"QSpinBox { background: #333; border: 1px solid #111; padding-left: 4px; }", 5, 1},
      {"QSpinBox { border: 2px solid gray; padding: 0 3px 0 6px; }", 8, 5},
      {"QSpinBox { margin: 0 2px; border: 1px solid gray; }", 3, 3},
  };
  std::vector<std::pair<const Case*, QSpinBox*>> spins;
  auto* layout = new QHBoxLayout(&window);
  for (const auto& entry : cases) {
    auto* spin = new QSpinBox(&window);
    spin->setStyleSheet(QString::fromLatin1(entry.sheet));
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setRange(0, 100);
    spin->setFixedWidth(60);
    layout->addWidget(spin);
    spins.emplace_back(&entry, spin);
  }
  window.show();
  QCoreApplication::processEvents();
  for (const auto& [entry, spin] : spins) {
    const auto* editor = spin->findChild<QLineEdit*>();
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      continue;
    }
    if (editor->x() != entry->left || spin->width() - editor->geometry().right() - 1 != entry->right) {
      std::cerr << "  " << entry->sheet << ": editor x " << editor->x() << " width " << editor->width()
                << " in " << spin->width() << " (Qt " << qVersion() << ")\n";
    }
    CHECK(editor->x() == entry->left);
    CHECK(spin->width() - editor->geometry().right() - 1 == entry->right);
    // A box after a resize keeps its field too.
    spin->setFixedWidth(80);
    QCoreApplication::processEvents();
    CHECK(editor->width() == 80 - entry->left - entry->right);
  }
  // The correction only answers the broken layout; Qt 6.8's own field needs none.
  if (QLibraryInfo::version() < QVersionNumber(6, 11)) {
    for (const auto& [entry, spin] : spins) {
      CHECK(patchy::ui::corrected_spin_box_edit_field(*spin).isEmpty());
    }
  }
}

}  // namespace

std::vector<patchy::test::TestCase> app_shell_tests_part2() {
  return {
      {"ui_wayland_popup_anchor_fix_scales_qt_anchor_rects", ui_wayland_popup_anchor_fix_scales_qt_anchor_rects},
      {"ui_wayland_pointer_cursor_fix_keeps_the_dialog_cursor", ui_wayland_pointer_cursor_fix_keeps_the_dialog_cursor},
      {"ui_wayland_pointer_cursor_fix_covers_preferences_and_missing_fonts",
       ui_wayland_pointer_cursor_fix_covers_preferences_and_missing_fonts},
      {"ui_blocked_window_cursor_shows_the_arrow_until_unblocked",
       ui_blocked_window_cursor_shows_the_arrow_until_unblocked},
      {"ui_spin_box_edit_field_fix_keeps_styled_fields_readable", ui_spin_box_edit_field_fix_keeps_styled_fields_readable},
      {"ui_blocked_window_cursor_covers_preferences_over_the_canvas",
       ui_blocked_window_cursor_covers_preferences_over_the_canvas},
      {"ui_blocked_window_cursor_survives_reactivation_and_tool_switches",
       ui_blocked_window_cursor_survives_reactivation_and_tool_switches},
      {"ui_blocked_window_cursor_returns_after_open_recent_file",
       ui_blocked_window_cursor_returns_after_open_recent_file},
      {"ui_blocked_window_cursor_returns_after_open_recent_file_with_brush",
       ui_blocked_window_cursor_returns_after_open_recent_file_with_brush},
      {"ui_blocked_window_cursor_returns_after_open_recent_folder_with_brush",
       ui_blocked_window_cursor_returns_after_open_recent_folder_with_brush},
      {"ui_recent_history_checks_in_background_and_skips_network_paths", ui_recent_history_checks_in_background_and_skips_network_paths},
      {"ui_open_dialog_hides_name_filter_details", ui_open_dialog_hides_name_filter_details},
      {"ui_open_dialog_lists_formats_alphabetically", ui_open_dialog_lists_formats_alphabetically},
      {"ui_open_dialog_opens_every_selected_file", ui_open_dialog_opens_every_selected_file},
      {"ui_open_dialog_cancel_remembers_the_folder", ui_open_dialog_cancel_remembers_the_folder},
      {"save_name_for_picked_filter_follows_the_picked_type", save_name_for_picked_filter_follows_the_picked_type},
      {"ui_save_dialog_name_follows_the_picked_type", ui_save_dialog_name_follows_the_picked_type},
      {"ui_save_dialog_asks_before_replacing_the_renamed_file", ui_save_dialog_asks_before_replacing_the_renamed_file},
      {"ui_save_as_name_follows_the_picked_type", ui_save_as_name_follows_the_picked_type},
      {"ui_photoshop_template_opens_untitled_and_saves", ui_photoshop_template_opens_untitled_and_saves},
      {"update_manifest_parser_handles_supported_cases", update_manifest_parser_handles_supported_cases},
      {"update_platform_prefers_windows_arm64_on_arm64_pcs", update_platform_prefers_windows_arm64_on_arm64_pcs},
      {"update_platform_keeps_intel_macs_off_the_apple_silicon_dmg",
       update_platform_keeps_intel_macs_off_the_apple_silicon_dmg},
      {"ui_background_worker_wait_is_bounded", ui_background_worker_wait_is_bounded},
      {"ui_update_manifest_url_honors_environment_override", ui_update_manifest_url_honors_environment_override},
      {"ui_update_check_fetches_manifest_after_resolving_host", ui_update_check_fetches_manifest_after_resolving_host},
      {"ui_update_check_reports_unresolvable_host_and_drops_destroyed_owner", ui_update_check_reports_unresolvable_host_and_drops_destroyed_owner},
      {"ui_update_available_dialog_warns_to_close_patchy_before_installing", ui_update_available_dialog_warns_to_close_patchy_before_installing},
      {"ui_update_info_parses_and_skips_what_it_cannot_use", ui_update_info_parses_and_skips_what_it_cannot_use},
      {"ui_update_info_takes_the_ui_language_then_english", ui_update_info_takes_the_ui_language_then_english},
      {"ui_update_info_committed_file_is_valid", ui_update_info_committed_file_is_valid},
      {"ui_update_release_notes_selects_newer_versions_newest_first", ui_update_release_notes_selects_newer_versions_newest_first},
      {"ui_update_release_notes_date_follows_the_ui_language", ui_update_release_notes_date_follows_the_ui_language},
      {"ui_update_release_notes_url_follows_the_manifest", ui_update_release_notes_url_follows_the_manifest},
      {"ui_update_release_notes_download_failures_end_in_not_loaded", ui_update_release_notes_download_failures_end_in_not_loaded},
      {"ui_update_release_notes_box_loads_no_resources", ui_update_release_notes_box_loads_no_resources},
      {"ui_update_available_dialog_shows_release_notes", ui_update_available_dialog_shows_release_notes},
      {"ui_update_available_dialog_release_notes_failure", ui_update_available_dialog_release_notes_failure},
      {"ui_update_available_dialog_capture_with_repository_notes", ui_update_available_dialog_capture_with_repository_notes},
      {"update_install_location_matching_ignores_case_and_separators", update_install_location_matching_ignores_case_and_separators},
      {"ui_update_available_dialog_offers_one_click_update_for_installed_copy", ui_update_available_dialog_offers_one_click_update_for_installed_copy},
      {"update_direct_download_url_prefers_the_pinned_file", update_direct_download_url_prefers_the_pinned_file},
      {"ui_update_connector_restart_notice_names_the_apps", ui_update_connector_restart_notice_names_the_apps},
      {"connector_update_notice_reports_a_replaced_executable", connector_update_notice_reports_a_replaced_executable},
      {"appimage_environment_names_the_appimage_file", appimage_environment_names_the_appimage_file},
      {"ui_update_available_dialog_offers_appimage_download", ui_update_available_dialog_offers_appimage_download},
      {"update_appimage_replacement_checks_and_renames", update_appimage_replacement_checks_and_renames},
      {"update_homebrew_cask_detection_needs_the_cask_folder_and_the_moved_app",
       update_homebrew_cask_detection_needs_the_cask_folder_and_the_moved_app},
      {"ui_update_available_dialog_offers_brew_upgrade_for_homebrew_copy",
       ui_update_available_dialog_offers_brew_upgrade_for_homebrew_copy},
      {"ui_update_one_click_replaces_appimage_on_close", ui_update_one_click_replaces_appimage_on_close},
      {"update_installer_is_checked_again_before_it_runs", update_installer_is_checked_again_before_it_runs},
      {"ui_update_one_click_downloads_installer_and_hands_over_on_close", ui_update_one_click_downloads_installer_and_hands_over_on_close},
      {"ui_update_preference_defaults_startup_check_setting_to_enabled", ui_update_preference_defaults_startup_check_setting_to_enabled},
      {"ui_update_preference_persists_startup_check_setting", ui_update_preference_persists_startup_check_setting},
      {"ui_update_checks_can_be_switched_off", ui_update_checks_can_be_switched_off},
      {"ui_about_dialog_update_button_hands_over_the_newer_version",
       ui_about_dialog_update_button_hands_over_the_newer_version},
      {"ui_about_dialog_update_button_stays_hidden_without_an_update",
       ui_about_dialog_update_button_stays_hidden_without_an_update},
      {"ui_about_update_button_opens_the_update_prompt_for_a_skipped_version",
       ui_about_update_button_opens_the_update_prompt_for_a_skipped_version},
      {"ui_preferences_wheel_over_unfocused_control_scrolls_the_page", ui_preferences_wheel_over_unfocused_control_scrolls_the_page},
      {"ui_preferences_xcf_painted_text_combo_saves_the_choice", ui_preferences_xcf_painted_text_combo_saves_the_choice},
      {"ui_preferences_tiff_pages_combo_saves_the_choice", ui_preferences_tiff_pages_combo_saves_the_choice},
      {"ui_recent_filter_matches_file_names_and_extensions", ui_recent_filter_matches_file_names_and_extensions},
      {"ui_preferences_dialog_resizes_and_remembers_its_size", ui_preferences_dialog_resizes_and_remembers_its_size},
      {"ui_preferences_open_shows_busy_cursor_and_fills_start_page_after_showing",
       ui_preferences_open_shows_busy_cursor_and_fills_start_page_after_showing},
      {"ui_preferences_presets_page_opens_each_manager", ui_preferences_presets_page_opens_each_manager},
      {"ui_preferences_ok_matches_cancel_width", ui_preferences_ok_matches_cancel_width},
      {"ui_preferences_page_list_switches_pages_and_remembers_the_last",
       ui_preferences_page_list_switches_pages_and_remembers_the_last},
      {"ui_preferences_interval_combos_fit_their_longest_entry", ui_preferences_interval_combos_fit_their_longest_entry},
      {"ui_preferences_toolbar_icon_size_row_under_interface_scale", ui_preferences_toolbar_icon_size_row_under_interface_scale},
      {"ui_preferences_hotkey_is_ctrl_k_off_macos", ui_preferences_hotkey_is_ctrl_k_off_macos},
      {"ui_preferences_combo_lists_fit_their_entries", ui_preferences_combo_lists_fit_their_entries},
      {"ui_preferences_minimum_width_fits_and_fields_stay_compact",
       ui_preferences_minimum_width_fits_and_fields_stay_compact},
      {"ui_preferences_combos_keep_a_minimum_width", ui_preferences_combos_keep_a_minimum_width},
      {"ui_preferences_combos_keep_a_minimum_width_across_theme_changes",
       ui_preferences_combos_keep_a_minimum_width_across_theme_changes},
      {"ui_update_check_interval_gates_the_startup_check", ui_update_check_interval_gates_the_startup_check},
      {"ui_update_startup_check_honors_stored_interval", ui_update_startup_check_honors_stored_interval},
      {"ui_update_preference_persists_check_interval", ui_update_preference_persists_check_interval},
      {"ui_update_preference_offers_daily_interval", ui_update_preference_offers_daily_interval},
      {"ui_update_prompt_skip_version_silences_until_a_newer_one", ui_update_prompt_skip_version_silences_until_a_newer_one},
      {"ui_gui_scale_preference_persists_setting", ui_gui_scale_preference_persists_setting},
      {"ui_toolbar_icon_size_preference_scales_tool_palette", ui_toolbar_icon_size_preference_scales_tool_palette},
      {"ui_gui_scale_preference_persists_step_below_full_size", ui_gui_scale_preference_persists_step_below_full_size},
      {"ui_gui_scale_preference_falls_back_for_unknown_step", ui_gui_scale_preference_falls_back_for_unknown_step},
      {"ui_gui_scale_preference_shows_stored_value_off_the_list", ui_gui_scale_preference_shows_stored_value_off_the_list},
      {"ui_gui_scale_preference_clamps_typed_value_below_range", ui_gui_scale_preference_clamps_typed_value_below_range},
      {"ui_gui_scale_preference_lists_presets_and_takes_typed_values", ui_gui_scale_preference_lists_presets_and_takes_typed_values},
      {"gui_scale_percent_normalizes_to_offered_steps", gui_scale_percent_normalizes_to_offered_steps},
      {"ui_color_scheme_preference_persists_setting", ui_color_scheme_preference_persists_setting},
      {"ui_color_scheme_cancel_restores_entry_scheme", ui_color_scheme_cancel_restores_entry_scheme},
      {"ui_preferences_cancel_button_discards_changes", ui_preferences_cancel_button_discards_changes},
      {"ui_preferences_escape_discards_changes", ui_preferences_escape_discards_changes},
      {"ui_preferences_ok_button_keeps_changes", ui_preferences_ok_button_keeps_changes},
      {"ui_color_scheme_commit_after_preview_clears_stored_custom_theme", ui_color_scheme_commit_after_preview_clears_stored_custom_theme},
      {"ui_color_scheme_follow_system_tracks_style_hints", ui_color_scheme_follow_system_tracks_style_hints},
      {"ui_color_scheme_unknown_resolves_light_on_desktop_linux",
       ui_color_scheme_unknown_resolves_light_on_desktop_linux},
      {"ui_theme_file_round_trips_full_palette", ui_theme_file_round_trips_full_palette},
      {"ui_theme_file_missing_role_falls_back_to_base", ui_theme_file_missing_role_falls_back_to_base},
      {"ui_theme_file_invalid_hex_is_a_hard_error", ui_theme_file_invalid_hex_is_a_hard_error},
      {"ui_theme_file_unknown_role_is_a_warning_not_an_error", ui_theme_file_unknown_role_is_a_warning_not_an_error},
      {"ui_theme_file_invalid_base_is_a_hard_error", ui_theme_file_invalid_base_is_a_hard_error},
      {"ui_custom_theme_applies_over_matching_base_and_bumps_generation", ui_custom_theme_applies_over_matching_base_and_bumps_generation},
      {"ui_custom_theme_cleared_by_switching_to_a_builtin_scheme", ui_custom_theme_cleared_by_switching_to_a_builtin_scheme},
  };
}
